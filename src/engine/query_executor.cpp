#include "engine/query_executor.hpp"

#include "engine/type_formatter.hpp"

#include <algorithm>
#include <chrono>
#include <exception>

namespace aurry::engine_internal {

ConnectionCancelGuard::ConnectionCancelGuard(std::shared_ptr<CancelSlot> slot,
                                             duckdb::Connection* conn)
    : slot_(std::move(slot)) {
    if (!slot_) {
        armed_ = true;
        return;
    }
    std::lock_guard<std::mutex> lock(slot_->mu);
    if (slot_->is_cancelled()) {
        armed_ = false;
        return;
    }
    prev_interrupt_fn_ = std::move(slot_->interrupt_fn);
    prev_progress_fn_ = std::move(slot_->progress_fn);
    slot_->interrupt_fn = [conn]() {
        if (conn) {
            conn->Interrupt();
        }
    };
    slot_->progress_fn = [conn]() -> QueryProgressSnapshot {
        if (!conn || !conn->context) {
            return QueryProgressSnapshot{};
        }
        auto qp = conn->context->GetQueryProgress();
        return QueryProgressSnapshot{
            qp.GetPercentage(),
            qp.GetRowsProcessed(),
            qp.GetTotalRowsToProcess(),
        };
    };
    armed_ = true;
}

ConnectionCancelGuard::~ConnectionCancelGuard() {
    if (slot_ && armed_) {
        std::lock_guard<std::mutex> lock(slot_->mu);
        slot_->interrupt_fn = std::move(prev_interrupt_fn_);
        slot_->progress_fn = std::move(prev_progress_fn_);
    }
}

void run_with_cancel_guard_for_test(
    const std::shared_ptr<CancelSlot>& slot,
    const std::function<void(bool armed)>& body) {
    ConnectionCancelGuard guard(slot, nullptr);
    if (body) {
        body(guard.armed());
    }
}

namespace {

bool is_cancelled(const std::shared_ptr<CancelSlot>& slot) noexcept {
    return slot && slot->is_cancelled();
}

std::vector<ColumnSchema> build_schemas(const duckdb::vector<duckdb::Identifier>& names,
                                        const duckdb::vector<duckdb::LogicalType>& types) {
    std::vector<ColumnSchema> cols;
    const size_t n = std::min(names.size(), types.size());
    cols.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        cols.push_back(make_column_schema(names[i].GetIdentifierName(), types[i]));
    }
    return cols;
}

bool is_dml_statement(duckdb::StatementType st) noexcept {
    return st == duckdb::StatementType::INSERT_STATEMENT ||
           st == duckdb::StatementType::UPDATE_STATEMENT ||
           st == duckdb::StatementType::DELETE_STATEMENT;
}

} // namespace

Result<QueryResultTable> execute_query_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int64_t max_rows,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const auto t0 = std::chrono::steady_clock::now();

    std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "SQL 语句不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    try {
        // 先尝试判定是否为单条语句，以支持 Submit + 流式截断与无竞态取消
        bool use_single_submit = false;
        try {
            auto stmts = conn.ExtractStatements(std::string(sql));
            if (stmts.size() == 1) {
                use_single_submit = true;
            }
        } catch (...) {
            // 语法错误交给后续 Query() 统一产生标准报错
            use_single_submit = false;
        }

        QueryResultTable out;

        if (use_single_submit) {
            auto handle = conn.Submit(std::string(sql));
            if (is_cancelled(cancel_slot)) {
                if (handle && handle->IsOpen()) {
                    handle->Close();
                }
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!handle) {
                return Error::make(ErrorCode::InternalError, "DuckDB 未返回查询结果句柄");
            }
            if (handle->HasError()) {
                return translate_duckdb_error(handle->GetErrorObject());
            }

            const auto stmt_type = handle->GetStatementType();
            const bool can_stream =
                max_rows > 0 &&
                handle->HasBufferedData() &&
                duckdb::StreamsByDefault(stmt_type, *handle, false);

            if (can_stream) {
                duckdb::QueryResultStream<duckdb::ChunkFormat> stream(std::move(handle));
                out.columns = build_schemas(stream.GetNames(), stream.GetTypes());
                while (true) {
                    if (is_cancelled(cancel_slot)) {
                        stream.Close();
                        return Error::make(ErrorCode::Cancelled, "查询已被取消");
                    }
                    auto chunk = stream.Fetch();
                    if (!chunk) {
                        break;
                    }
                    append_chunk_rows(*chunk, out.columns, out.rows, max_rows, out.truncated);
                    if (out.truncated) {
                        stream.Close();
                        break;
                    }
                }
                if (is_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (stream.HasError()) {
                    return translate_duckdb_error(stream.GetErrorObject());
                }
            } else {
                // 非只读语句或全量读取：驱动完成以确保写事务正确提交
                handle->Complete();
                if (is_cancelled(cancel_slot)) {
                    if (handle->IsOpen()) {
                        handle->Close();
                    }
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (handle->HasError()) {
                    return translate_duckdb_error(handle->GetErrorObject());
                }
                out.columns = build_schemas(handle->GetNames(), handle->GetTypes());
                while (auto chunk = handle->Fetch()) {
                    if (is_cancelled(cancel_slot)) {
                        return Error::make(ErrorCode::Cancelled, "查询已被取消");
                    }
                    append_chunk_rows(*chunk, out.columns, out.rows, max_rows, out.truncated);
                    if (out.truncated) {
                        break;
                    }
                }
                if (handle->HasError()) {
                    return translate_duckdb_error(handle->GetErrorObject());
                }
                if (is_dml_statement(stmt_type) && !out.rows.empty() && !out.rows[0].empty() &&
                    out.rows[0][0].numeric_hint.has_value()) {
                    out.affected_rows = static_cast<int64_t>(*out.rows[0][0].numeric_hint);
                }
            }
        } else {
            // 多语句脚本或解析回退：直接调用 Connection::Query()
            auto res = conn.Query(std::string(sql));
            if (is_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!res) {
                return Error::make(ErrorCode::InternalError, "DuckDB 未返回查询结果");
            }
            if (res->HasError()) {
                return translate_duckdb_error(res->GetErrorObject());
            }

            // 多语句可能通过 res->next 链接，遍历到最后一个有效结果
            duckdb::QueryResult* leaf = res.get();
            while (leaf->next) {
                if (leaf->HasError()) {
                    return translate_duckdb_error(leaf->GetErrorObject());
                }
                leaf = leaf->next.get();
            }
            if (leaf->HasError()) {
                return translate_duckdb_error(leaf->GetErrorObject());
            }

            out.columns = build_schemas(leaf->GetNames(), leaf->GetTypes());
            while (auto chunk = leaf->Fetch()) {
                if (is_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                append_chunk_rows(*chunk, out.columns, out.rows, max_rows, out.truncated);
                if (out.truncated) {
                    break;
                }
            }
            if (leaf->HasError()) {
                return translate_duckdb_error(leaf->GetErrorObject());
            }
            if (is_dml_statement(leaf->GetStatementType()) && !out.rows.empty() &&
                !out.rows[0].empty() && out.rows[0][0].numeric_hint.has_value()) {
                out.affected_rows = static_cast<int64_t>(*out.rows[0][0].numeric_hint);
            }
        }

        const auto t1 = std::chrono::steady_clock::now();
        out.elapsed_ms =
            std::chrono::duration<double, std::milli>(t1 - t0).count();
        return out;
    } catch (const std::exception& ex) {
        if (is_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

Result<QueryPage> fetch_page_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int64_t offset,
    int64_t limit,
    bool compute_total,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    if (offset < 0 || limit < 0) {
        return Error::make(ErrorCode::InvalidArgument, "分页参数 offset 与 limit 不能为负数");
    }
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "查询 SQL 不能为空");
    }

    const auto t0 = std::chrono::steady_clock::now();

    std::string page_sql = "SELECT * FROM (\n" + clean_sql +
                           "\n) AS _aurry_page LIMIT " + std::to_string(limit) +
                           " OFFSET " + std::to_string(offset);

    auto page_res = execute_query_on_connection(conn, page_sql, 0, cancel_slot);
    if (!page_res.has_value()) {
        return page_res.error();
    }

    QueryPage page;
    page.columns = std::move(page_res->columns);
    page.rows = std::move(page_res->rows);
    page.offset = offset;
    page.total_rows = -1;

    if (compute_total) {
        if (is_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        // 快速路径：若本页已少于 limit 且非零（或 offset==0 且不足一页），总行数已数学精确已知，免除二次 COUNT(*) 扫描！
        if (limit > 0 && static_cast<int64_t>(page.rows.size()) < limit &&
            (offset == 0 || !page.rows.empty())) {
            page.total_rows = offset + static_cast<int64_t>(page.rows.size());
        } else {
            std::string cnt_sql =
                "SELECT COUNT(*)::BIGINT FROM (\n" + clean_sql + "\n) AS _aurry_cnt";
            auto cnt_res = execute_query_on_connection(conn, cnt_sql, 1, cancel_slot);
            if (!cnt_res.has_value()) {
                return cnt_res.error();
            }
            if (!cnt_res->rows.empty() && !cnt_res->rows[0].empty() && !cnt_res->rows[0][0].is_null) {
                try {
                    page.total_rows = std::stoll(cnt_res->rows[0][0].text);
                } catch (...) {
                    page.total_rows = 0;
                }
            } else {
                page.total_rows = 0;
            }
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    page.elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return page;
}

Result<int64_t> stream_query_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::function<Result<void>(const std::vector<ColumnSchema>&)>& on_schema,
    const std::function<Result<void>(const std::vector<std::vector<CellValue>>&)>& on_chunk,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "SQL 语句不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    try {
        bool use_single_submit = false;
        try {
            auto stmts = conn.ExtractStatements(clean_sql, false);
            if (stmts.size() == 1) {
                use_single_submit = true;
            }
        } catch (...) {
            use_single_submit = false;
        }

        int64_t total_rows = 0;
        std::vector<std::vector<CellValue>> chunk_rows;
        bool truncated = false;

        if (use_single_submit) {
            auto handle = conn.Submit(clean_sql);
            if (is_cancelled(cancel_slot)) {
                if (handle && handle->IsOpen()) handle->Close();
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!handle) {
                return Error::make(ErrorCode::InternalError, "DuckDB 未返回查询结果句柄");
            }
            if (handle->HasError()) {
                return translate_duckdb_error(handle->GetErrorObject());
            }

            const auto stmt_type = handle->GetStatementType();
            const bool can_stream =
                handle->HasBufferedData() &&
                duckdb::StreamsByDefault(stmt_type, *handle, false);

            if (can_stream) {
                duckdb::QueryResultStream<duckdb::ChunkFormat> stream(std::move(handle));
                auto cols = build_schemas(stream.GetNames(), stream.GetTypes());
                if (on_schema) {
                    auto sr = on_schema(cols);
                    if (!sr.has_value()) {
                        stream.Close();
                        return sr.error();
                    }
                }
                while (true) {
                    if (is_cancelled(cancel_slot)) {
                        stream.Close();
                        return Error::make(ErrorCode::Cancelled, "查询已被取消");
                    }
                    auto chunk = stream.Fetch();
                    if (!chunk) {
                        break;
                    }
                    if (chunk->size() == 0) continue;
                    chunk_rows.clear();
                    append_chunk_rows(*chunk, cols, chunk_rows, 0, truncated);
                    total_rows += static_cast<int64_t>(chunk_rows.size());
                    if (on_chunk && !chunk_rows.empty()) {
                        auto cr = on_chunk(chunk_rows);
                        if (!cr.has_value()) {
                            stream.Close();
                            return cr.error();
                        }
                    }
                }
                if (is_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (stream.HasError()) {
                    return translate_duckdb_error(stream.GetErrorObject());
                }
                return total_rows;
            }

            handle->Complete();
            if (is_cancelled(cancel_slot)) {
                if (handle->IsOpen()) handle->Close();
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (handle->HasError()) {
                return translate_duckdb_error(handle->GetErrorObject());
            }
            auto cols = build_schemas(handle->GetNames(), handle->GetTypes());
            if (on_schema) {
                AURRY_TRY_VOID(on_schema(cols));
            }
            while (auto chunk = handle->Fetch()) {
                if (is_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (chunk->size() == 0) continue;
                chunk_rows.clear();
                append_chunk_rows(*chunk, cols, chunk_rows, 0, truncated);
                total_rows += static_cast<int64_t>(chunk_rows.size());
                if (on_chunk && !chunk_rows.empty()) {
                    AURRY_TRY_VOID(on_chunk(chunk_rows));
                }
            }
            if (handle->HasError()) {
                return translate_duckdb_error(handle->GetErrorObject());
            }
            return total_rows;
        }

        auto res = conn.Query(clean_sql);
        if (is_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (!res) {
            return Error::make(ErrorCode::InternalError, "DuckDB 未返回查询结果");
        }
        if (res->HasError()) {
            return translate_duckdb_error(res->GetErrorObject());
        }
        duckdb::QueryResult* leaf = res.get();
        while (leaf->next) {
            if (leaf->HasError()) {
                return translate_duckdb_error(leaf->GetErrorObject());
            }
            leaf = leaf->next.get();
        }
        if (leaf->HasError()) {
            return translate_duckdb_error(leaf->GetErrorObject());
        }
        auto cols = build_schemas(leaf->GetNames(), leaf->GetTypes());
        if (on_schema) {
            AURRY_TRY_VOID(on_schema(cols));
        }
        while (auto chunk = leaf->Fetch()) {
            if (is_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (chunk->size() == 0) continue;
            chunk_rows.clear();
            append_chunk_rows(*chunk, cols, chunk_rows, 0, truncated);
            total_rows += static_cast<int64_t>(chunk_rows.size());
            if (on_chunk && !chunk_rows.empty()) {
                AURRY_TRY_VOID(on_chunk(chunk_rows));
            }
        }
        if (leaf->HasError()) {
            return translate_duckdb_error(leaf->GetErrorObject());
        }
        return total_rows;
    } catch (const std::exception& ex) {
        if (is_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

QueryExecutor::QueryExecutor(duckdb::DuckDB& db) : db_(db) {
    // 4 泳道持久连接线程数：Interactive/Grid=2, Profile=2, Sql=1, CatalogIo=1
    static constexpr std::array<size_t, 4> kLaneThreads = {2, 2, 1, 1};
    for (size_t idx = 0; idx < lanes_.size(); ++idx) {
        lanes_[idx].workers.reserve(kLaneThreads[idx]);
        for (size_t w = 0; w < kLaneThreads[idx]; ++w) {
            lanes_[idx].workers.emplace_back([this, idx]() { worker_loop(idx); });
        }
    }
}

QueryExecutor::~QueryExecutor() {
    shutdown();
}

size_t QueryExecutor::lane_index(QueryLane lane) noexcept {
    switch (lane) {
        case QueryLane::Interactive: return 0; // 等同 QueryLane::Grid
        case QueryLane::Profile: return 1;
        case QueryLane::Sql: return 2;
        case QueryLane::CatalogIo: return 3;
    }
    return 0;
}

QueryHandle QueryExecutor::submit_query(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    int64_t max_rows,
    std::function<void(Result<QueryResultTable>)> on_done) {
    Task task;
    task.group_key = std::move(group_key);
    task.replace_same_group = (lane == QueryLane::Interactive);
    task.slot = std::make_shared<CancelSlot>();
    auto cb = std::make_shared<std::function<void(Result<QueryResultTable>)>>(std::move(on_done));

    task.run = [sql = std::move(sql), max_rows, cb](duckdb::Connection& conn,
                                                    const std::shared_ptr<CancelSlot>& slot) {
        auto res = execute_query_on_connection(conn, sql, max_rows, slot);
        if (cb && *cb) {
            (*cb)(std::move(res));
        }
    };
    task.on_cancelled = [cb]() {
        if (cb && *cb) {
            (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        }
    };
    return enqueue(lane, std::move(task));
}

QueryHandle QueryExecutor::submit_page(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    int64_t offset,
    int64_t limit,
    bool compute_total,
    std::function<void(Result<QueryPage>)> on_done) {
    Task task;
    task.group_key = std::move(group_key);
    task.replace_same_group = (lane == QueryLane::Interactive);
    task.slot = std::make_shared<CancelSlot>();
    auto cb = std::make_shared<std::function<void(Result<QueryPage>)>>(std::move(on_done));

    task.run = [sql = std::move(sql), offset, limit, compute_total, cb](
                   duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
        auto res = fetch_page_on_connection(conn, sql, offset, limit, compute_total, slot);
        if (cb && *cb) {
            (*cb)(std::move(res));
        }
    };
    task.on_cancelled = [cb]() {
        if (cb && *cb) {
            (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        }
    };
    return enqueue(lane, std::move(task));
}

QueryHandle QueryExecutor::submit_custom(
    QueryLane lane,
    std::string group_key,
    bool replace_same_group,
    std::function<void(duckdb::Connection&, const std::shared_ptr<CancelSlot>&)> run,
    std::function<void()> on_cancelled) {
    Task task;
    task.group_key = std::move(group_key);
    task.replace_same_group = replace_same_group;
    task.slot = std::make_shared<CancelSlot>();
    task.run = std::move(run);
    task.on_cancelled = std::move(on_cancelled);
    return enqueue(lane, std::move(task));
}

QueryHandle QueryExecutor::enqueue(QueryLane lane, Task task) {
    const size_t idx = lane_index(lane);
    auto& state = lanes_[idx];
    auto slot = task.slot;

    std::vector<std::shared_ptr<CancelSlot>> to_cancel;
    bool rejected_stopping = false;

    {
        std::lock_guard<std::mutex> lock(state.mu);
        if (state.stopping) {
            rejected_stopping = true;
        } else {
            // 同 group_key 最新优先自动取消旧任务（排队中 + 运行中）
            if (task.replace_same_group && !task.group_key.empty()) {
                auto it = state.group_slots.find(task.group_key);
                if (it != state.group_slots.end()) {
                    to_cancel = it->second;
                }
            }

            state.in_flight.push_back(slot);
            if (!task.group_key.empty()) {
                state.group_slots[task.group_key].push_back(slot);
            }
            state.queue.push_back(std::move(task));
        }
    }

    // 在锁外触发中断，避免与 CancelSlot::mu 发生锁序反转
    for (const auto& old_slot : to_cancel) {
        if (old_slot) {
            old_slot->cancel();
        }
    }

    if (rejected_stopping) {
        slot->cancel();
        if (task.on_cancelled) {
            task.on_cancelled();
        }
        return QueryHandle(std::move(slot));
    }

    state.cv.notify_one();
    return QueryHandle(std::move(slot));
}

void QueryExecutor::cancel_group(std::string_view group_key) {
    if (group_key.empty()) {
        return;
    }
    // 兼容并修复 P0 Bug：精确匹配 group_key 的同时，自动连带取消带 ":" 子后缀的同组任务（如 "sheet_1:init" / "table_diff_grid:p0"）
    const std::string exact_key(group_key);
    const std::string colon_prefix = exact_key + ":";
    std::vector<std::shared_ptr<CancelSlot>> to_cancel;

    for (auto& state : lanes_) {
        std::lock_guard<std::mutex> lock(state.mu);
        for (const auto& [k, slots] : state.group_slots) {
            if (k == exact_key || k.starts_with(colon_prefix)) {
                to_cancel.insert(to_cancel.end(), slots.begin(), slots.end());
            }
        }
    }

    for (const auto& slot : to_cancel) {
        if (slot) {
            slot->cancel();
        }
    }
}

void QueryExecutor::cancel_prefix(std::string_view prefix) {
    if (prefix.empty()) {
        return;
    }
    std::vector<std::shared_ptr<CancelSlot>> to_cancel;

    for (auto& state : lanes_) {
        std::lock_guard<std::mutex> lock(state.mu);
        for (const auto& [k, slots] : state.group_slots) {
            if (k.starts_with(prefix)) {
                to_cancel.insert(to_cancel.end(), slots.begin(), slots.end());
            }
        }
    }

    for (const auto& slot : to_cancel) {
        if (slot) {
            slot->cancel();
        }
    }
}

void QueryExecutor::unregister_slot(LaneState& lane,
                                    const std::string& group_key,
                                    const std::shared_ptr<CancelSlot>& slot) {
    std::lock_guard<std::mutex> lock(lane.mu);
    auto& inflight = lane.in_flight;
    inflight.erase(std::remove(inflight.begin(), inflight.end(), slot), inflight.end());

    if (!group_key.empty()) {
        auto it = lane.group_slots.find(group_key);
        if (it != lane.group_slots.end()) {
            auto& vec = it->second;
            vec.erase(std::remove(vec.begin(), vec.end(), slot), vec.end());
            if (vec.empty()) {
                lane.group_slots.erase(it);
            }
        }
    }
}

void QueryExecutor::worker_loop(size_t idx) {
    // 每个工作线程拥有专属 duckdb::Connection，严禁跨线程共享
    duckdb::Connection conn(db_);
    configure_session_connection(conn);

    auto& state = lanes_[idx];
    while (true) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(state.mu);
            state.cv.wait(lock, [&state]() { return state.stopping || !state.queue.empty(); });
            if (state.queue.empty()) {
                if (state.stopping) {
                    break;
                }
                continue;
            }
            task = std::move(state.queue.front());
            state.queue.pop_front();
        }

        if (task.slot && task.slot->is_cancelled()) {
            if (task.on_cancelled) {
                task.on_cancelled();
            }
        } else if (task.run) {
            task.run(conn, task.slot);
        }

        unregister_slot(state, task.group_key, task.slot);
    }
}

void QueryExecutor::shutdown() {
    if (shut_down_) {
        return;
    }
    shut_down_ = true;

    std::vector<std::shared_ptr<CancelSlot>> to_cancel;
    for (auto& state : lanes_) {
        std::lock_guard<std::mutex> lock(state.mu);
        state.stopping = true;
        to_cancel.insert(to_cancel.end(), state.in_flight.begin(), state.in_flight.end());
    }

    for (const auto& slot : to_cancel) {
        if (slot) {
            slot->cancel();
        }
    }

    for (auto& state : lanes_) {
        state.cv.notify_all();
    }

    for (auto& state : lanes_) {
        for (auto& t : state.workers) {
            if (t.joinable()) {
                t.join();
            }
        }
        state.workers.clear();
    }
}

} // namespace aurry::engine_internal
