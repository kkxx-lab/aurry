#include "engine/duckdb_engine.hpp"

#include "core/sql_utils.hpp"
#include "engine/column_profiler.hpp"
#include "engine/join_analyzer.hpp"
#include "engine/type_formatter.hpp"
#include "engine/workspace_store.hpp"

#include <cctype>
#include <exception>
#include <filesystem>
#include <sstream>
#include <string>

namespace aurry {
namespace {

namespace fs = std::filesystem;

bool looks_read_only_sql(std::string_view sql) {
    size_t i = 0;
    while (i < sql.size()) {
        while (i < sql.size() && std::isspace(static_cast<unsigned char>(sql[i]))) ++i;
        // 跳过前导注释
        if (i + 1 < sql.size() && sql[i] == '-' && sql[i + 1] == '-') {
            i += 2;
            while (i < sql.size() && sql[i] != '\n') ++i;
            continue;
        }
        if (i + 1 < sql.size() && sql[i] == '/' && sql[i + 1] == '*') {
            i += 2;
            while (i + 1 < sql.size() && !(sql[i] == '*' && sql[i + 1] == '/')) ++i;
            if (i + 1 < sql.size()) i += 2;
            continue;
        }
        break;
    }
    std::string word;
    while (i < sql.size() && std::isalpha(static_cast<unsigned char>(sql[i]))) {
        word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(sql[i]))));
        ++i;
    }
    return word == "select" || word == "with" || word == "from" || word == "describe" ||
           word == "show" || word == "explain" || word == "summarize" || word == "values" ||
           word == "pivot" || word == "unpivot" || word == "table";
}

class DuckDbRowAppender final : public IRowAppender {
public:
    DuckDbRowAppender(std::shared_lock<std::shared_mutex> lifecycle_lock,
                      std::unique_lock<std::mutex> write_lock,
                      std::unique_ptr<duckdb::Connection> conn,
                      std::unique_ptr<duckdb::Appender> appender,
                      std::function<void()> on_committed)
        : lifecycle_lock_(std::move(lifecycle_lock)),
          write_lock_(std::move(write_lock)),
          conn_(std::move(conn)),
          appender_(std::move(appender)),
          on_committed_(std::move(on_committed)) {}

    ~DuckDbRowAppender() override {
        if (!finished_) {
            try {
                if (appender_) {
                    appender_->Clear();
                    appender_->Close();
                }
            } catch (...) {
            }
            appender_.reset();
            conn_.reset();
        }
    }

    Result<void> begin_row() override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭，无法继续写入");
        }
        try {
            appender_->BeginRow();
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_null() override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<std::nullptr_t>(nullptr);
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_varchar(std::string_view val) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            const char* ptr = val.data() ? val.data() : "";
            appender_->Append(ptr, static_cast<uint32_t>(val.size()));
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_int64(int64_t val) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<int64_t>(val);
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_double(double val) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<double>(val);
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_bool(bool val) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<bool>(val);
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_date_days(int32_t days_since_epoch) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<duckdb::date_t>(duckdb::date_t(days_since_epoch));
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> append_timestamp_us(int64_t micros_since_epoch) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->Append<duckdb::timestamp_t>(
                duckdb::Timestamp::FromEpochMicroSeconds(micros_since_epoch));
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<void> end_row() override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            appender_->EndRow();
            ++row_count_;
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

    Result<int64_t> finish() override {
        if (finished_) {
            return row_count_;
        }
        finished_ = true;
        try {
            if (appender_) {
                appender_->Flush();
                appender_->Close();
            }
            appender_.reset();
            conn_.reset();
            if (on_committed_) {
                on_committed_();
            }
            write_lock_.unlock();
            lifecycle_lock_.unlock();
            return row_count_;
        } catch (const std::exception& ex) {
            appender_.reset();
            conn_.reset();
            if (write_lock_.owns_lock()) write_lock_.unlock();
            if (lifecycle_lock_.owns_lock()) lifecycle_lock_.unlock();
            return engine_internal::translate_duckdb_error(ex.what());
        }
    }

private:
    std::shared_lock<std::shared_mutex> lifecycle_lock_;
    std::unique_lock<std::mutex> write_lock_;
    std::unique_ptr<duckdb::Connection> conn_;
    std::unique_ptr<duckdb::Appender> appender_;
    std::function<void()> on_committed_;
    int64_t row_count_ = 0;
    bool finished_ = false;
};

} // namespace

DuckDbEngine::DuckDbEngine(EngineConfig config) : config_(std::move(config)) {
    std::error_code ec;
    if (!config_.temp_dir_override.empty()) {
        temp_dir_ = config_.temp_dir_override;
        fs::create_directories(temp_dir_, ec);
        owns_temp_dir_ = false;
    } else {
        auto base = fs::temp_directory_path(ec);
        if (ec || base.empty()) {
            base = "/tmp";
        }
        fs::path spill = base / ("aurry_spill_" + generate_id("ses"));
        fs::create_directories(spill, ec);
        temp_dir_ = spill.string();
        owns_temp_dir_ = true;
    }

    // 构造即就绪一个零摩擦临时内存工作区
    (void)open_scratch();
}

DuckDbEngine::~DuckDbEngine() {
    {
        std::unique_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
        std::lock_guard<std::mutex> write_lock(write_mutex_);
        teardown_locked();
    }
    if (owns_temp_dir_ && !temp_dir_.empty()) {
        std::error_code ec;
        fs::remove_all(temp_dir_, ec);
    }
}

void DuckDbEngine::populate_db_config(duckdb::DBConfig& cfg) const {
    // 100% 离线/气隙安全：严禁自动安装或联网加载外部扩展
    cfg.SetOptionByName("autoinstall_known_extensions", duckdb::Value::BOOLEAN(false));
    cfg.SetOptionByName("autoload_known_extensions", duckdb::Value::BOOLEAN(false));
    if (!temp_dir_.empty()) {
        cfg.SetOptionByName("temp_directory", duckdb::Value(temp_dir_));
    }
    if (!config_.memory_limit.empty()) {
        cfg.SetOptionByName("memory_limit", duckdb::Value(config_.memory_limit));
    }
    if (config_.threads > 0) {
        cfg.SetOptionByName("threads", duckdb::Value::BIGINT(config_.threads));
    }
}

void DuckDbEngine::mark_dirty() {
    std::lock_guard<std::mutex> lock(info_mutex_);
    workspace_info_.dirty = true;
}

void DuckDbEngine::teardown_locked() {
    if (executor_) {
        executor_->shutdown();
        executor_.reset();
    }
    db_.reset();
}

Result<void> DuckDbEngine::open_scratch() {
    std::unique_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);

    try {
        duckdb::DBConfig cfg;
        populate_db_config(cfg);
        auto new_db = std::make_unique<duckdb::DuckDB>(nullptr, &cfg);
        {
            duckdb::Connection init_conn(*new_db);
            engine_internal::configure_session_connection(init_conn);
            AURRY_TRY_VOID(engine_internal::ensure_internal_tables(init_conn));
        }

        teardown_locked();
        db_ = std::move(new_db);
        executor_ = std::make_unique<engine_internal::QueryExecutor>(*db_);

        {
            std::lock_guard<std::mutex> info_lock(info_mutex_);
            workspace_info_ = WorkspaceInfo{true, "", "临时工作区", false};
        }
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return Error::make(ErrorCode::WorkspaceError, "创建临时工作区失败", ex.what());
    }
}

Result<void> DuckDbEngine::open_file(std::string_view aurrydb_path) {
    if (aurrydb_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "工作区文件路径不能为空");
    }

    std::error_code ec;
    fs::path raw_path(aurrydb_path);
    if (!fs::exists(raw_path, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "未找到指定的工作区文件：" + std::string(aurrydb_path));
    }
    if (fs::is_directory(raw_path, ec)) {
        return Error::make(ErrorCode::InvalidArgument, "指定路径为目录而非工作区文件");
    }
    fs::path abs_path = fs::weakly_canonical(raw_path, ec);
    if (ec || abs_path.empty()) {
        abs_path = fs::absolute(raw_path, ec);
    }
    const std::string target_str = abs_path.string();

    std::unique_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);

    bool same_as_current = false;
    {
        std::lock_guard<std::mutex> info_lock(info_mutex_);
        same_as_current = (!workspace_info_.is_scratch && workspace_info_.file_path == target_str);
    }

    try {
        duckdb::DBConfig cfg;
        populate_db_config(cfg);
        std::unique_ptr<duckdb::DuckDB> new_db;

        if (same_as_current) {
            // 重新打开当前已打开文件前需先释放本地文件锁
            teardown_locked();
            new_db = std::make_unique<duckdb::DuckDB>(target_str, &cfg);
        } else {
            // 先试探打开目标文件，失败时完整保留当前活跃工作区不受影响
            new_db = std::make_unique<duckdb::DuckDB>(target_str, &cfg);
            teardown_locked();
        }

        {
            duckdb::Connection check_conn(*new_db);
            engine_internal::configure_session_connection(check_conn);
        }

        db_ = std::move(new_db);
        executor_ = std::make_unique<engine_internal::QueryExecutor>(*db_);

        {
            std::lock_guard<std::mutex> info_lock(info_mutex_);
            workspace_info_.is_scratch = false;
            workspace_info_.file_path = target_str;
            workspace_info_.display_name = abs_path.filename().string();
            workspace_info_.dirty = false;
        }
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return Error::make(ErrorCode::WorkspaceError, "打开工作区文件失败", ex.what());
    }
}

Result<void> DuckDbEngine::save_as(std::string_view aurrydb_path) {
    if (aurrydb_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标保存路径不能为空");
    }

    std::error_code ec;
    fs::path target_path = fs::absolute(fs::path(aurrydb_path), ec);
    if (ec || target_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标保存路径无效");
    }
    if (target_path.has_parent_path()) {
        fs::create_directories(target_path.parent_path(), ec);
        if (ec) {
            return Error::make(ErrorCode::IoError, "无法创建保存目标目录", ec.message());
        }
    }
    fs::path canonical_target = fs::weakly_canonical(target_path, ec);
    if (ec || canonical_target.empty()) {
        canonical_target = target_path;
    }
    const std::string target_str = canonical_target.string();

    std::unique_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);

    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    bool same_as_current = false;
    {
        std::lock_guard<std::mutex> info_lock(info_mutex_);
        same_as_current = (!workspace_info_.is_scratch && workspace_info_.file_path == target_str);
    }

    // 情况 1：保存到当前已绑定的 .aurrydb 文件，直接 CHECKPOINT 落盘
    if (same_as_current) {
        try {
            duckdb::Connection conn(*db_);
            engine_internal::configure_session_connection(conn);
            auto res = conn.Query("CHECKPOINT;");
            if (res && res->HasError()) {
                return engine_internal::translate_duckdb_error(res->GetError());
            }
            {
                std::lock_guard<std::mutex> info_lock(info_mutex_);
                workspace_info_.dirty = false;
            }
            return Result<void>::ok();
        } catch (const std::exception& ex) {
            return Error::make(ErrorCode::WorkspaceError, "保存当前工作区失败", ex.what());
        }
    }

    // 情况 2：原子安全迁移（同目录临时文件 + COPY FROM DATABASE + CHECKPOINT + DETACH + 原子 rename）
    const fs::path temp_path =
        canonical_target.parent_path() /
        (canonical_target.filename().string() + "." + generate_id("tmp") + ".aurrydb");
    const std::string temp_str = temp_path.string();
    const std::string temp_wal = temp_str + ".wal";

    auto cleanup_temp = [&]() {
        std::error_code rm_ec;
        fs::remove(temp_path, rm_ec);
        fs::remove(temp_wal, rm_ec);
    };

    try {
        {
            duckdb::Connection conn(*db_);
            engine_internal::configure_session_connection(conn);
            AURRY_TRY_VOID(engine_internal::ensure_internal_tables(conn));

            // 获取当前活跃数据库名称（memory 或持久化库名）
            auto db_name_res = conn.Query("SELECT current_database();");
            if (!db_name_res || db_name_res->HasError()) {
                return Error::make(ErrorCode::WorkspaceError, "无法获取当前数据库标识",
                                   db_name_res ? db_name_res->GetError() : "");
            }
            auto name_chunk = db_name_res->Fetch();
            if (!name_chunk || name_chunk->size() == 0) {
                return Error::make(ErrorCode::WorkspaceError, "当前数据库标识为空");
            }
            const std::string src_db = name_chunk->GetValue(0, 0).ToString();
            const std::string dst_alias = "__aurry_save_dst";

            auto attach_res = conn.Query("ATTACH " + quote_literal(temp_str) + " AS " +
                                         quote_ident(dst_alias) + ";");
            if (!attach_res || attach_res->HasError()) {
                cleanup_temp();
                return Error::make(ErrorCode::WorkspaceError, "创建临时保存文件失败",
                                   attach_res ? attach_res->GetError() : "");
            }

            auto copy_res = conn.Query("COPY FROM DATABASE " + quote_ident(src_db) + " TO " +
                                       quote_ident(dst_alias) + ";");
            if (!copy_res || copy_res->HasError()) {
                std::string err_detail = copy_res ? copy_res->GetError() : "";
                (void)conn.Query("DETACH " + quote_ident(dst_alias) + ";");
                cleanup_temp();
                return Error::make(ErrorCode::WorkspaceError, "复制工作区数据到目标文件失败",
                                   std::move(err_detail));
            }

            auto cp_res = conn.Query("CHECKPOINT " + quote_ident(dst_alias) + ";");
            if (!cp_res || cp_res->HasError()) {
                std::string err_detail = cp_res ? cp_res->GetError() : "";
                (void)conn.Query("DETACH " + quote_ident(dst_alias) + ";");
                cleanup_temp();
                return Error::make(ErrorCode::WorkspaceError, "持久化检查点失败",
                                   std::move(err_detail));
            }

            auto detach_res = conn.Query("DETACH " + quote_ident(dst_alias) + ";");
            if (!detach_res || detach_res->HasError()) {
                std::string err_detail = detach_res ? detach_res->GetError() : "";
                cleanup_temp();
                return Error::make(ErrorCode::WorkspaceError, "释放临时目标文件句柄失败",
                                   std::move(err_detail));
            }
        }

        // 确保临时文件已成功生成
        if (!fs::exists(temp_path, ec) || ec) {
            cleanup_temp();
            return Error::make(ErrorCode::IoError, "临时保存文件未生成");
        }

        // 原子替换目标路径（同文件系统 POSIX rename，现有文件绝不损坏）
        fs::rename(temp_path, canonical_target, ec);
        if (ec) {
            cleanup_temp();
            return Error::make(ErrorCode::IoError, "原子写入目标工作区文件失败", ec.message());
        }
        // 清理临时 WAL 或目标旧 WAL（防止新文件重放旧 WAL）
        {
            std::error_code wal_ec;
            fs::remove(temp_wal, wal_ec);
            fs::remove(target_str + ".wal", wal_ec);
        }

        // 无缝切换当前活跃数据库到新保存的 .aurrydb 文件
        duckdb::DBConfig cfg;
        populate_db_config(cfg);
        auto new_db = std::make_unique<duckdb::DuckDB>(target_str, &cfg);
        {
            duckdb::Connection verify_conn(*new_db);
            engine_internal::configure_session_connection(verify_conn);
        }

        teardown_locked();
        db_ = std::move(new_db);
        executor_ = std::make_unique<engine_internal::QueryExecutor>(*db_);

        {
            std::lock_guard<std::mutex> info_lock(info_mutex_);
            workspace_info_.is_scratch = false;
            workspace_info_.file_path = target_str;
            workspace_info_.display_name = canonical_target.filename().string();
            workspace_info_.dirty = false;
        }
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        cleanup_temp();
        return Error::make(ErrorCode::WorkspaceError, "另存工作区失败", ex.what());
    }
}

Result<void> DuckDbEngine::checkpoint() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    bool is_scratch = true;
    {
        std::lock_guard<std::mutex> info_lock(info_mutex_);
        is_scratch = workspace_info_.is_scratch;
    }
    if (is_scratch) {
        return Result<void>::ok();
    }

    try {
        duckdb::Connection conn(*db_);
        engine_internal::configure_session_connection(conn);
        auto res = conn.Query("CHECKPOINT;");
        if (res && res->HasError()) {
            return engine_internal::translate_duckdb_error(res->GetError());
        }
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

WorkspaceInfo DuckDbEngine::workspace_info() const {
    std::lock_guard<std::mutex> lock(info_mutex_);
    return workspace_info_;
}

Result<QueryResultTable> DuckDbEngine::execute_sync(std::string_view sql, int64_t max_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    const bool read_only = looks_read_only_sql(sql);
    std::unique_lock<std::mutex> write_lock(write_mutex_, std::defer_lock);
    if (!read_only) {
        write_lock.lock();
    }

    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    auto res = engine_internal::execute_query_on_connection(conn, sql, max_rows, nullptr);
    if (res.has_value() && !read_only) {
        mark_dirty();
    }
    return res;
}

Result<void> DuckDbEngine::execute_ddl(std::string_view sql) {
    const std::string clean = engine_internal::strip_trailing_semicolons(sql);
    if (clean.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "DDL 语句不能为空");
    }

    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    try {
        duckdb::Connection conn(*db_);
        engine_internal::configure_session_connection(conn);
        auto res = conn.Query(std::string(sql));
        if (!res) {
            return Error::make(ErrorCode::InternalError, "DDL 执行未返回结果");
        }
        for (duckdb::QueryResult* cur = res.get(); cur != nullptr; cur = cur->next.get()) {
            if (cur->HasError()) {
                return engine_internal::translate_duckdb_error(cur->GetError());
            }
        }
        mark_dirty();
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

Result<QueryPage> DuckDbEngine::fetch_page_sync(std::string_view sql,
                                                int64_t offset,
                                                int64_t limit,
                                                bool compute_total) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::fetch_page_on_connection(conn, sql, offset, limit, compute_total, nullptr);
}

QueryHandle DuckDbEngine::submit_query(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    int64_t max_rows,
    std::function<void(Result<QueryResultTable>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) {
            on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        }
        return QueryHandle{};
    }
    const bool read_only = looks_read_only_sql(sql);
    auto wrapped_done = [this, read_only, cb = std::move(on_done)](Result<QueryResultTable> res) {
        if (!read_only && res.has_value()) {
            mark_dirty();
        }
        if (cb) {
            cb(std::move(res));
        }
    };
    return executor_->submit_query(lane, std::move(group_key), std::move(sql), max_rows,
                                   std::move(wrapped_done));
}

QueryHandle DuckDbEngine::submit_page(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    int64_t offset,
    int64_t limit,
    bool compute_total,
    std::function<void(Result<QueryPage>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) {
            on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        }
        return QueryHandle{};
    }
    return executor_->submit_page(lane, std::move(group_key), std::move(sql), offset, limit,
                                  compute_total, std::move(on_done));
}

void DuckDbEngine::cancel_group(std::string_view group_key) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (executor_) {
        executor_->cancel_group(group_key);
    }
}

Result<std::vector<ColumnSchema>> DuckDbEngine::describe_sql(std::string_view sql) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::describe_sql_on_connection(conn, sql);
}

Result<std::vector<RelationInfo>> DuckDbEngine::list_relations() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::list_relations_on_connection(conn);
}

Result<int64_t> DuckDbEngine::count_rows(std::string_view sql) {
    const std::string clean = engine_internal::strip_trailing_semicolons(sql);
    if (clean.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "统计行数失败：SQL 不能为空");
    }
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    try {
        duckdb::Connection conn(*db_);
        engine_internal::configure_session_connection(conn);
        auto res = conn.Query("SELECT COUNT(*)::BIGINT FROM (\n" + clean + "\n) AS _aurry_cnt");
        if (!res) {
            return Error::make(ErrorCode::InternalError, "行数统计未返回结果");
        }
        if (res->HasError()) {
            return engine_internal::translate_duckdb_error(res->GetError());
        }
        auto chunk = res->Fetch();
        if (!chunk || chunk->size() == 0) {
            return int64_t{0};
        }
        return chunk->GetValue(0, 0).GetValue<int64_t>();
    } catch (const std::exception& ex) {
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

Result<std::vector<ColumnBriefProfile>> DuckDbEngine::profile_columns_brief(
    std::string_view sql, int32_t max_columns) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::profile_columns_brief_on_connection(conn, sql, max_columns);
}

Result<ColumnFullProfile> DuckDbEngine::profile_column_full(
    std::string_view sql, std::string_view column_name, int32_t top_n) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::profile_column_full_on_connection(conn, sql, column_name, top_n);
}

Result<JoinPreflightReport> DuckDbEngine::analyze_join(
    std::string_view left_sql,
    std::string_view right_relation,
    const std::vector<JoinKeyPair>& keys) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::analyze_join_on_connection(conn, left_sql, right_relation, keys);
}

Result<ExplainNode> DuckDbEngine::explain_analyze(std::string_view sql) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::explain_analyze_on_connection(conn, sql);
}

Result<std::unique_ptr<IRowAppender>> DuckDbEngine::create_appender(
    std::string_view table_name,
    const std::vector<ColumnSchema>& columns,
    bool replace_if_exists) {
    if (table_name.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标表名不能为空");
    }
    if (columns.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "创建写入器失败：至少需要定义一列");
    }

    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::unique_lock<std::mutex> write_lock(write_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }

    try {
        auto conn = std::make_unique<duckdb::Connection>(*db_);
        engine_internal::configure_session_connection(*conn);

        std::ostringstream ddl;
        ddl << (replace_if_exists ? "CREATE OR REPLACE TABLE " : "CREATE TABLE ")
            << quote_ident(table_name) << " (";
        for (size_t i = 0; i < columns.size(); ++i) {
            if (i > 0) ddl << ", ";
            const auto& col = columns[i];
            if (col.name.empty()) {
                return Error::make(ErrorCode::InvalidArgument, "表列定义中存在空列名");
            }
            const std::string col_type =
                col.duckdb_type.empty()
                    ? engine_internal::default_duckdb_type_for_category(col.category)
                    : col.duckdb_type;
            ddl << quote_ident(col.name) << " " << col_type;
        }
        ddl << ");";

        auto create_res = conn->Query(ddl.str());
        if (!create_res) {
            return Error::make(ErrorCode::InternalError, "建表未返回结果");
        }
        if (create_res->HasError()) {
            return engine_internal::translate_duckdb_error(create_res->GetError());
        }

        auto appender = std::make_unique<duckdb::Appender>(
            *conn, duckdb::Identifier(std::string(table_name)));

        std::unique_ptr<IRowAppender> out = std::make_unique<DuckDbRowAppender>(
            std::move(life_lock), std::move(write_lock), std::move(conn), std::move(appender),
            [this]() { mark_dirty(); });
        return out;
    } catch (const std::exception& ex) {
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

Result<WorkspaceState> DuckDbEngine::load_workspace_state() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::load_workspace_state_on_connection(conn);
}

Result<void> DuckDbEngine::save_workspace_state(const WorkspaceState& state) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> write_lock(write_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    auto r = engine_internal::save_workspace_state_on_connection(conn, state);
    if (r.has_value()) {
        mark_dirty();
    }
    return r;
}

std::string DuckDbEngine::temp_directory() const {
    return temp_dir_;
}

std::unique_ptr<IQueryEngine> create_duckdb_engine(const EngineConfig& config) {
    return std::make_unique<DuckDbEngine>(config);
}

} // namespace aurry
