#include "engine/duckdb_engine.hpp"

#include "core/sql_utils.hpp"
#include "engine/column_profiler.hpp"
#include "engine/join_analyzer.hpp"
#include "engine/type_formatter.hpp"
#include "engine/workspace_store.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <format>
#include <sstream>
#include <string>
#include <thread>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <unistd.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace aurry {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxPrefixMemoEntries = 6;
constexpr int64_t kGiB = 1024LL * 1024LL * 1024LL;
constexpr int64_t kMiB = 1024LL * 1024LL;

uint64_t fnv1a_64(std::string_view sv) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : sv) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

int64_t detect_host_ram_bytes() noexcept {
#if defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 && mem > 0) {
        return static_cast<int64_t>(mem);
    }
#elif defined(__linux__)
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page_sz = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page_sz > 0) {
        return static_cast<int64_t>(pages) * static_cast<int64_t>(page_sz);
    }
#elif defined(_WIN32)
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st) && st.ullTotalPhys > 0) {
        return static_cast<int64_t>(st.ullTotalPhys);
    }
#endif
    return 8LL * kGiB;
}

int64_t parse_memory_spec_bytes(std::string_view spec, int64_t fallback_bytes) noexcept {
    if (spec.empty()) return fallback_bytes;
    size_t p = 0;
    while (p < spec.size() && std::isspace(static_cast<unsigned char>(spec[p]))) ++p;
    double val = 0.0;
    size_t num_start = p;
    while (p < spec.size() && (std::isdigit(static_cast<unsigned char>(spec[p])) || spec[p] == '.')) {
        ++p;
    }
    if (p == num_start) return fallback_bytes;
    auto parsed = engine_internal::parse_double_c_locale(spec.substr(num_start, p - num_start));
    if (!parsed.has_value() || *parsed <= 0.0) return fallback_bytes;
    val = *parsed;
    while (p < spec.size() && std::isspace(static_cast<unsigned char>(spec[p]))) ++p;
    std::string unit;
    while (p < spec.size() && std::isalpha(static_cast<unsigned char>(spec[p]))) {
        unit.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(spec[p]))));
        ++p;
    }
    if (unit == "GB" || unit == "GIB" || unit == "G") {
        return static_cast<int64_t>(val * static_cast<double>(kGiB));
    }
    if (unit == "MB" || unit == "MIB" || unit == "M") {
        return static_cast<int64_t>(val * static_cast<double>(kMiB));
    }
    if (unit == "KB" || unit == "KIB" || unit == "K") {
        return static_cast<int64_t>(val * 1024.0);
    }
    if (unit == "TB" || unit == "TIB" || unit == "T") {
        return static_cast<int64_t>(val * 1024.0 * static_cast<double>(kGiB));
    }
    return static_cast<int64_t>(val);
}

bool is_auto_keyword(std::string_view s) noexcept {
    if (s.size() != 4) return false;
    return std::tolower(static_cast<unsigned char>(s[0])) == 'a' &&
           std::tolower(static_cast<unsigned char>(s[1])) == 'u' &&
           std::tolower(static_cast<unsigned char>(s[2])) == 't' &&
           std::tolower(static_cast<unsigned char>(s[3])) == 'o';
}

Result<EngineMemoryStats> query_memory_stats_on_connection(duckdb::Connection& conn) {
    try {
        auto res = conn.Query(
            "SELECT "
            "COALESCE(SUM(memory_usage_bytes), 0)::BIGINT AS memory_bytes, "
            "COALESCE(SUM(temporary_storage_bytes), 0)::BIGINT AS spill_bytes "
            "FROM duckdb_memory();");
        if (!res) {
            return Error::make(ErrorCode::InternalError, "内存遥测查询未返回结果");
        }
        if (res->HasError()) {
            return engine_internal::translate_duckdb_error(res->GetErrorObject());
        }
        EngineMemoryStats stats;
        if (auto chunk = res->Fetch(); chunk && chunk->size() > 0) {
            auto m = chunk->GetValue(0, 0);
            auto s = chunk->GetValue(1, 0);
            stats.memory_bytes = m.IsNull() ? 0 : m.GetValue<int64_t>();
            stats.spill_bytes = s.IsNull() ? 0 : s.GetValue<int64_t>();
        }
        return stats;
    } catch (const std::exception& ex) {
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

Result<std::vector<SqlCompletionItem>> sql_autocomplete_on_connection(
    duckdb::Connection& conn,
    std::string_view sql_prefix,
    int32_t limit,
    const std::shared_ptr<CancelSlot>& slot = nullptr) {
    const int32_t eff_limit = std::clamp(limit, 1, 200);
    engine_internal::ConnectionCancelGuard guard(slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "补全查询已被取消");
    }
    try {
        // DuckDB 2.0.1 C++ 必须通过 Prepare + $1::VARCHAR 传参，避免 std::string 绑定为 BLOB
        auto prep = conn.Prepare(
            "SELECT suggestion, suggestion_start, suggestion_type, suggestion_score, extra_char "
            "FROM sql_auto_complete($1::VARCHAR) LIMIT " + std::to_string(eff_limit));
        if (slot && slot->is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "补全查询已被取消");
        }
        if (!prep) {
            return Error::make(ErrorCode::InternalError, "SQL 自动补全预编译失败");
        }
        if (prep->HasError()) {
            return engine_internal::translate_duckdb_error(prep->GetErrorObject());
        }
        duckdb::vector<duckdb::Value> args;
        args.push_back(duckdb::Value(std::string(sql_prefix)));
        auto res = prep->Execute(args);
        if (slot && slot->is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "补全查询已被取消");
        }
        if (!res) {
            return Error::make(ErrorCode::InternalError, "SQL 自动补全未返回结果");
        }
        if (res->HasError()) {
            return engine_internal::translate_duckdb_error(res->GetErrorObject());
        }
        std::vector<SqlCompletionItem> items;
        while (auto chunk = res->Fetch()) {
            if (slot && slot->is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "补全查询已被取消");
            }
            for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                auto v_sug = chunk->GetValue(0, r);
                if (v_sug.IsNull()) continue;
                SqlCompletionItem item;
                item.suggestion = v_sug.ToString();
                auto v_start = chunk->GetValue(1, r);
                if (!v_start.IsNull()) {
                    item.suggestion_start = v_start.GetValue<int32_t>();
                }
                auto v_type = chunk->GetValue(2, r);
                if (!v_type.IsNull()) {
                    item.suggestion_type = v_type.ToString();
                }
                auto v_score = chunk->GetValue(3, r);
                if (!v_score.IsNull()) {
                    item.suggestion_score = v_score.GetValue<uint64_t>();
                }
                auto v_extra = chunk->GetValue(4, r);
                if (!v_extra.IsNull()) {
                    item.extra_char = v_extra.ToString();
                }
                // DuckDB sql_auto_complete 会将 extra_char（如空格/点号）拼在 suggestion 末尾，拆离以保证展示词干净
                if (!item.extra_char.empty() && item.suggestion.size() > item.extra_char.size() &&
                    item.suggestion.ends_with(item.extra_char)) {
                    item.suggestion.resize(item.suggestion.size() - item.extra_char.size());
                }
                // 过滤内部元数据表与共享记忆化目录，避免污染用户 SQL 补全列表
                if (item.suggestion.starts_with("_aurry_") ||
                    item.suggestion.starts_with("__aurry_") ||
                    item.suggestion.starts_with("\"_aurry_") ||
                    item.suggestion.starts_with("\"__aurry_")) {
                    continue;
                }
                items.push_back(std::move(item));
            }
        }
        return items;
    } catch (const std::exception& ex) {
        if (slot && slot->is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "补全查询已被取消");
        }
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

Result<SqlVocabulary> fetch_sql_vocabulary_on_connection(
    duckdb::Connection& conn,
    const std::shared_ptr<CancelSlot>& slot = nullptr) {
    engine_internal::ConnectionCancelGuard guard(slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "词法表查询已被取消");
    }
    try {
        SqlVocabulary vocab;
        {
            auto kr = conn.Query(
                "SELECT DISTINCT upper(keyword_name) FROM duckdb_keywords() "
                "WHERE keyword_name IS NOT NULL ORDER BY 1;");
            if (slot && slot->is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "词法表查询已被取消");
            }
            if (!kr) {
                return Error::make(ErrorCode::InternalError, "关键字词表查询未返回结果");
            }
            if (kr->HasError()) {
                return engine_internal::translate_duckdb_error(kr->GetErrorObject());
            }
            while (auto chunk = kr->Fetch()) {
                for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                    auto v = chunk->GetValue(0, r);
                    if (!v.IsNull()) {
                        vocab.keywords.push_back(v.ToString());
                    }
                }
            }
        }
        {
            auto fr = conn.Query(
                "SELECT DISTINCT upper(function_name) FROM duckdb_functions() "
                "WHERE function_name IS NOT NULL "
                "AND function_type IN ('scalar', 'aggregate', 'table', 'macro', 'table_macro') "
                "ORDER BY 1;");
            if (slot && slot->is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "词法表查询已被取消");
            }
            if (!fr) {
                return Error::make(ErrorCode::InternalError, "函数词表查询未返回结果");
            }
            if (fr->HasError()) {
                return engine_internal::translate_duckdb_error(fr->GetErrorObject());
            }
            while (auto chunk = fr->Fetch()) {
                for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                    auto v = chunk->GetValue(0, r);
                    if (!v.IsNull()) {
                        vocab.functions.push_back(v.ToString());
                    }
                }
            }
        }
        return vocab;
    } catch (const std::exception& ex) {
        if (slot && slot->is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "词法表查询已被取消");
        }
        return engine_internal::translate_duckdb_error(ex.what());
    }
}

bool is_read_only_statement(const duckdb::SQLStatement& stmt) {
    switch (stmt.type) {
    case duckdb::StatementType::SELECT_STATEMENT:
        return true;
    case duckdb::StatementType::EXPLAIN_STATEMENT: {
        const auto& explain = stmt.Cast<duckdb::ExplainStatement>();
        return explain.stmt != nullptr && is_read_only_statement(*explain.stmt);
    }
    default:
        return false;
    }
}

bool is_read_only_sql_on_connection(duckdb::Connection& conn, std::string_view sql) {
    try {
        auto stmts = conn.ExtractStatements(std::string(sql), /*apply_invalidation_policy=*/false);
        if (stmts.empty()) {
            return false;
        }
        for (const auto& stmt : stmts) {
            if (!stmt || !is_read_only_statement(*stmt)) {
                return false;
            }
        }
        return true;
    } catch (...) {
        // 解析异常一律保守降级为非只读，确保写锁串行化与脏标记安全
        return false;
    }
}

class DuckDbRowAppender final : public IRowAppender {
public:
    DuckDbRowAppender(std::shared_lock<std::shared_mutex> lifecycle_lock,
                      std::unique_lock<std::timed_mutex> write_lock,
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

    Result<void> append_blob(std::string_view val) override {
        if (finished_ || !appender_) {
            return Error::make(ErrorCode::InvalidArgument, "流式写入器已关闭");
        }
        try {
            const auto* ptr = val.data() ? reinterpret_cast<duckdb::const_data_ptr_t>(val.data())
                                         : reinterpret_cast<duckdb::const_data_ptr_t>("");
            appender_->Append(duckdb::Value::BLOB(ptr, static_cast<duckdb::idx_t>(val.size())));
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
    std::unique_lock<std::timed_mutex> write_lock_;
    std::unique_ptr<duckdb::Connection> conn_;
    std::unique_ptr<duckdb::Appender> appender_;
    std::function<void()> on_committed_;
    int64_t row_count_ = 0;
    bool finished_ = false;
};

} // namespace

DuckDbEngine::DuckDbEngine(EngineConfig config) : config_(std::move(config)) {
    // 宿主机内存感知自适应默认内存上限：clamp(host_ram * 65%, 2GB, 16GB)
    const int64_t host_ram = detect_host_ram_bytes();
    const int64_t auto_bytes = std::clamp<int64_t>((host_ram * 65) / 100, int64_t{2} * kGiB, int64_t{16} * kGiB);
    if (config_.memory_limit.empty() || is_auto_keyword(config_.memory_limit)) {
        effective_memory_limit_bytes_ = auto_bytes;
        const int64_t mb = std::max<int64_t>(512, auto_bytes / kMiB);
        resolved_memory_limit_ = std::to_string(mb) + "MB";
    } else {
        resolved_memory_limit_ = config_.memory_limit;
        effective_memory_limit_bytes_ = parse_memory_spec_bytes(config_.memory_limit, auto_bytes);
    }

    if (config_.threads > 0) {
        resolved_threads_ = config_.threads;
    } else {
        const unsigned hw = std::thread::hardware_concurrency();
        if (hw >= 8) {
            resolved_threads_ = static_cast<int32_t>(hw - 1);
        } else if (hw > 0) {
            resolved_threads_ = static_cast<int32_t>(hw);
        } else {
            resolved_threads_ = 4;
        }
    }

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
        std::lock_guard<std::timed_mutex> write_lock(write_mutex_);
        memo_lifetime_guard_.reset();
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
        // DuckDB 2.0.1 默认自动启用可用磁盘空间 90% 的动态溢写上限（不可传 '%' 单位字符串）
    }
    if (!resolved_memory_limit_.empty()) {
        cfg.SetOptionByName("memory_limit", duckdb::Value(resolved_memory_limit_));
    }
    if (resolved_threads_ > 0) {
        cfg.SetOptionByName("threads", duckdb::Value::BIGINT(resolved_threads_));
    }
    // DuckDB 2.0.1 实机验真高频分析优化项（preserve_insertion_order 为 GLOBAL 选项，启动时锁定 true 保确定性分页）
    cfg.SetOptionByName("preserve_insertion_order", duckdb::Value::BOOLEAN(true));
    cfg.SetOptionByName("default_null_order", duckdb::Value("NULLS_LAST"));
    cfg.SetOptionByName("cache_local_files", duckdb::Value::BOOLEAN(true));
    cfg.SetOptionByName("allocator_background_threads", duckdb::Value::BOOLEAN(true));
    cfg.SetOptionByName("checkpoint_threshold", duckdb::Value("32MB"));
}

void DuckDbEngine::initialize_database_globals(duckdb::Connection& conn) const {
    // parquet_metadata_cache 属于 parquet 扩展后置选项，必须在 DuckDB 实例打开后通过 SQL 设置
    (void)conn.Query("SET GLOBAL parquet_metadata_cache = true;");
    // 跨 6 持久连接共享内存前缀记忆化目录（与 current_database() 和 save_as() 完全物理隔离）
    (void)conn.Query("ATTACH IF NOT EXISTS ':memory:' AS __aurry_memo;");
}

void DuckDbEngine::mark_dirty() {
    mutation_epoch_.fetch_add(1, std::memory_order_acq_rel);
    std::lock_guard<std::mutex> lock(info_mutex_);
    workspace_info_.dirty = true;
}

uint64_t DuckDbEngine::mutation_epoch() const noexcept {
    return mutation_epoch_.load(std::memory_order_acquire);
}

void DuckDbEngine::teardown_locked() {
    if (executor_) {
        executor_->shutdown();
        executor_.reset();
    }
    std::vector<std::string> pending_drops;
    {
        std::lock_guard<std::mutex> ml(memo_mutex_);
        pending_drops.swap(deferred_drop_queue_);
        for (const auto& [qref, _] : retired_memos_) {
            pending_drops.push_back(qref);
        }
        memo_index_.clear();
        memo_lru_.clear();
        retired_memos_.clear();
    }
    if (db_ && !pending_drops.empty()) {
        try {
            duckdb::Connection conn(*db_);
            engine_internal::configure_session_connection(conn);
            for (const auto& qref : pending_drops) {
                (void)conn.Query("DROP TABLE IF EXISTS " + qref + ";");
            }
        } catch (...) {
        }
    }
    db_.reset();
}

Result<void> DuckDbEngine::open_scratch() {
    std::unique_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);

    try {
        duckdb::DBConfig cfg;
        populate_db_config(cfg);
        auto new_db = std::make_unique<duckdb::DuckDB>(nullptr, &cfg);
        {
            duckdb::Connection init_conn(*new_db);
            engine_internal::configure_session_connection(init_conn);
            initialize_database_globals(init_conn);
            AURRY_TRY_VOID(engine_internal::ensure_internal_tables(init_conn));
        }

        teardown_locked();
        db_ = std::move(new_db);
        executor_ = std::make_unique<engine_internal::QueryExecutor>(*db_);
        mutation_epoch_.fetch_add(1, std::memory_order_acq_rel);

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
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);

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
            initialize_database_globals(check_conn);
        }

        db_ = std::move(new_db);
        executor_ = std::make_unique<engine_internal::QueryExecutor>(*db_);
        mutation_epoch_.fetch_add(1, std::memory_order_acq_rel);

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
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);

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
            initialize_database_globals(verify_conn);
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
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);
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

    const std::string clean_sql = engine_internal::strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "SQL 语句不能为空");
    }

    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    const bool read_only = is_read_only_sql_on_connection(conn, sql);
    std::unique_lock<std::timed_mutex> write_lock(write_mutex_, std::defer_lock);
    if (!read_only) {
        write_lock.lock();
    }

    auto res = engine_internal::execute_query_on_connection(conn, sql, max_rows, nullptr);
    if (!read_only) {
        // 保守标记脏并递增 mutation_epoch_，防止多语句脚本前序修改成功、后续失败后缓存失真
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
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);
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
                return engine_internal::translate_duckdb_error(cur->GetErrorObject());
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
    auto cb = std::make_shared<std::function<void(Result<QueryResultTable>)>>(std::move(on_done));
    const bool replace_same_group = (lane == QueryLane::Interactive);
    return executor_->submit_custom(
        lane, std::move(group_key), replace_same_group,
        [this, sql = std::move(sql), max_rows, cb](duckdb::Connection& conn,
                                                   const std::shared_ptr<CancelSlot>& slot) {
            const std::string clean_sql = engine_internal::strip_trailing_semicolons(sql);
            if (clean_sql.empty()) {
                if (cb && *cb) (*cb)(Error::make(ErrorCode::InvalidArgument, "SQL 语句不能为空"));
                return;
            }
            const bool read_only = is_read_only_sql_on_connection(conn, sql);
            std::unique_lock<std::timed_mutex> write_lock(write_mutex_, std::defer_lock);
            if (!read_only) {
                while (!write_lock.try_lock_for(std::chrono::milliseconds(5))) {
                    if (slot && slot->is_cancelled()) {
                        if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
                        return;
                    }
                }
                if (slot && slot->is_cancelled()) {
                    if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
                    return;
                }
            }
            auto res = engine_internal::execute_query_on_connection(conn, sql, max_rows, slot);
            if (!read_only) {
                // 保守标记脏并递增 mutation_epoch_，防止多语句脚本部分写成功后缓存失真
                mark_dirty();
            }
            if (cb && *cb) {
                (*cb)(std::move(res));
            }
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        });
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

void DuckDbEngine::cancel_prefix(std::string_view prefix) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (executor_) {
        executor_->cancel_prefix(prefix);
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

Result<CatalogSnapshot> DuckDbEngine::fetch_catalog_snapshot() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::fetch_catalog_snapshot_on_connection(conn, mutation_epoch());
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
            return engine_internal::translate_duckdb_error(res->GetErrorObject());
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
    std::string_view sql,
    int32_t max_columns,
    std::optional<int64_t> known_total_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::profile_columns_brief_on_connection(
        conn, sql, max_columns, nullptr, {}, known_total_rows);
}

Result<std::vector<ColumnBriefProfile>> DuckDbEngine::profile_columns_brief_subset(
    std::string_view sql,
    const std::vector<int32_t>& column_indices,
    int32_t max_columns,
    std::optional<int64_t> known_total_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::profile_columns_brief_on_connection(
        conn, sql, max_columns, nullptr, column_indices, known_total_rows);
}

Result<ColumnFullProfile> DuckDbEngine::profile_column_full(
    std::string_view sql,
    std::string_view column_name,
    int32_t top_n,
    std::optional<int64_t> known_total_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::profile_column_full_on_connection(
        conn, sql, column_name, top_n, nullptr, known_total_rows);
}

Result<JoinPreflightReport> DuckDbEngine::analyze_join(
    std::string_view left_sql,
    std::string_view right_relation,
    const std::vector<JoinKeyPair>& keys,
    JoinType join_type) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return engine_internal::analyze_join_on_connection(
        conn, left_sql, right_relation, keys, join_type);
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

QueryHandle DuckDbEngine::submit_count_rows(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    std::function<void(Result<int64_t>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<int64_t>)>>(std::move(on_done));
    return executor_->submit_custom(
        lane, std::move(group_key), /*replace_same_group=*/true,
        [sql = std::move(sql), cb](duckdb::Connection& conn,
                                   const std::shared_ptr<CancelSlot>& slot) {
            const std::string clean = engine_internal::strip_trailing_semicolons(sql);
            if (clean.empty()) {
                if (cb && *cb) (*cb)(Error::make(ErrorCode::InvalidArgument, "统计行数失败：SQL 不能为空"));
                return;
            }
            const std::string cnt_sql =
                "SELECT COUNT(*)::BIGINT FROM (\n" + clean + "\n) AS _aurry_cnt";
            auto res = engine_internal::execute_query_on_connection(conn, cnt_sql, 1, slot);
            if (!cb || !*cb) return;
            if (!res.has_value()) {
                (*cb)(res.error());
                return;
            }
            int64_t cnt = 0;
            if (!res->rows.empty() && !res->rows[0].empty() && !res->rows[0][0].is_null) {
                try {
                    cnt = std::stoll(res->rows[0][0].text);
                } catch (...) {
                    cnt = 0;
                }
            }
            (*cb)(cnt);
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_describe_sql(
    QueryLane lane,
    std::string group_key,
    std::string sql,
    std::function<void(Result<std::vector<ColumnSchema>>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb =
        std::make_shared<std::function<void(Result<std::vector<ColumnSchema>>)>>(std::move(on_done));
    return executor_->submit_custom(
        lane, std::move(group_key), /*replace_same_group=*/true,
        [sql = std::move(sql), cb](duckdb::Connection& conn,
                                   const std::shared_ptr<CancelSlot>& slot) {
            auto res = engine_internal::describe_sql_on_connection(conn, sql, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_catalog_snapshot(
    std::string group_key,
    std::function<void(Result<CatalogSnapshot>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<CatalogSnapshot>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Interactive, std::move(group_key), /*replace_same_group=*/true,
        [this, cb](duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
            const uint64_t epoch = mutation_epoch();
            auto res = engine_internal::fetch_catalog_snapshot_on_connection(conn, epoch, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "目录快照查询已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_profile_columns_brief_stream(
    std::string group_key,
    std::string sql,
    std::vector<int32_t> priority_columns,
    int32_t max_columns,
    std::function<void(std::vector<ColumnBriefProfile>, bool is_final)> on_batch,
    std::function<void(Error)> on_error,
    std::optional<int64_t> known_total_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_error) on_error(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto batch_cb =
        std::make_shared<std::function<void(std::vector<ColumnBriefProfile>, bool)>>(
            std::move(on_batch));
    auto err_cb = std::make_shared<std::function<void(Error)>>(std::move(on_error));
    return executor_->submit_custom(
        QueryLane::Profile, std::move(group_key), /*replace_same_group=*/true,
        [sql = std::move(sql), priority = std::move(priority_columns), max_columns,
         known_total_rows, batch_cb,
         err_cb](duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
            auto res = engine_internal::profile_columns_brief_stream_on_connection(
                conn, sql, priority, max_columns, slot,
                [batch_cb](std::vector<ColumnBriefProfile> batch, bool is_final) {
                    if (batch_cb && *batch_cb) {
                        (*batch_cb)(std::move(batch), is_final);
                    }
                },
                known_total_rows);
            if (!res.has_value() && err_cb && *err_cb) {
                (*err_cb)(res.error());
            }
        },
        [err_cb]() {
            if (err_cb && *err_cb) {
                (*err_cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
            }
        });
}

QueryHandle DuckDbEngine::submit_profile_column_full(
    std::string group_key,
    std::string sql,
    std::string column_name,
    int32_t top_n,
    std::function<void(Result<ColumnFullProfile>)> on_done,
    std::optional<int64_t> known_total_rows) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<ColumnFullProfile>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Profile, std::move(group_key), /*replace_same_group=*/true,
        [sql = std::move(sql), col = std::move(column_name), top_n, known_total_rows, cb](
            duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
            auto res = engine_internal::profile_column_full_on_connection(
                conn, sql, col, top_n, slot, known_total_rows);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "查询已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_analyze_join(
    std::string group_key,
    std::string left_sql,
    std::string right_relation,
    std::vector<JoinKeyPair> keys,
    std::function<void(Result<JoinPreflightReport>)> on_done,
    JoinType join_type) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb =
        std::make_shared<std::function<void(Result<JoinPreflightReport>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Profile, std::move(group_key), /*replace_same_group=*/true,
        [left = std::move(left_sql), right = std::move(right_relation), keys = std::move(keys),
         join_type, cb](
            duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
            auto res = engine_internal::analyze_join_on_connection(
                conn, left, right, keys, join_type, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "关联预检已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_explain_analyze(
    std::string group_key,
    std::string sql,
    std::function<void(Result<ExplainNode>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<ExplainNode>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Sql, std::move(group_key), /*replace_same_group=*/true,
        [sql = std::move(sql), cb](duckdb::Connection& conn,
                                   const std::shared_ptr<CancelSlot>& slot) {
            auto res = engine_internal::explain_analyze_on_connection(conn, sql, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "执行计划分析已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_ddl(
    std::string group_key,
    std::string sql,
    std::function<void(Result<void>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<void>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::CatalogIo, std::move(group_key), /*replace_same_group=*/false,
        [this, sql = std::move(sql), cb](duckdb::Connection& conn,
                                         const std::shared_ptr<CancelSlot>& slot) {
            const std::string clean = engine_internal::strip_trailing_semicolons(sql);
            if (clean.empty()) {
                if (cb && *cb) (*cb)(Error::make(ErrorCode::InvalidArgument, "DDL 语句不能为空"));
                return;
            }
            engine_internal::ConnectionCancelGuard guard(slot, &conn);
            if (!guard.armed()) {
                if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
                return;
            }
            std::unique_lock<std::timed_mutex> write_lock(write_mutex_, std::defer_lock);
            while (!write_lock.try_lock_for(std::chrono::milliseconds(5))) {
                if (slot && slot->is_cancelled()) {
                    if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
                    return;
                }
            }
            if (slot && slot->is_cancelled()) {
                if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
                return;
            }
            try {
                auto res = conn.Query(sql);
                if (slot && slot->is_cancelled()) {
                    if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
                    return;
                }
                if (!res) {
                    if (cb && *cb) (*cb)(Error::make(ErrorCode::InternalError, "DDL 执行未返回结果"));
                    return;
                }
                for (duckdb::QueryResult* cur = res.get(); cur != nullptr; cur = cur->next.get()) {
                    if (cur->HasError()) {
                        if (cb && *cb) {
                            (*cb)(engine_internal::translate_duckdb_error(cur->GetErrorObject()));
                        }
                        return;
                    }
                }
                mark_dirty();
                if (cb && *cb) (*cb)(Result<void>::ok());
            } catch (const std::exception& ex) {
                if (slot && slot->is_cancelled()) {
                    if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
                } else if (cb && *cb) {
                    (*cb)(engine_internal::translate_duckdb_error(ex.what()));
                }
            }
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "操作已被取消"));
        });
}

Result<EngineMemoryStats> DuckDbEngine::engine_memory_stats() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return query_memory_stats_on_connection(conn);
}

void DuckDbEngine::erase_memo_index_locked(uint64_t hash, std::list<MemoEntry>::iterator entry_it) {
    auto [first, last] = memo_index_.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        if (it->second == entry_it) {
            memo_index_.erase(it);
            return;
        }
    }
}

PrefixMemoPin DuckDbEngine::make_memo_pin(std::string qualified_ref) {
    std::weak_ptr<int> guard = memo_lifetime_guard_;
    std::string ref_copy = qualified_ref;
    return PrefixMemoPin(std::move(qualified_ref), [this, guard = std::move(guard),
                                                    ref = std::move(ref_copy)]() {
        if (auto alive = guard.lock()) {
            release_memo_pin(ref);
        }
    });
}

void DuckDbEngine::flush_deferred_memo_drops_locked(duckdb::Connection& conn) {
    std::vector<std::string> pending;
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        pending.swap(deferred_drop_queue_);
    }
    for (const auto& qref : pending) {
        (void)conn.Query("DROP TABLE IF EXISTS " + qref + ";");
    }
}

void DuckDbEngine::release_memo_pin(const std::string& qualified_ref) {
    bool needs_drop = false;
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        bool found_active = false;
        for (auto& entry : memo_lru_) {
            if (entry.qualified_ref == qualified_ref) {
                if (entry.active_readers > 0) {
                    --entry.active_readers;
                }
                found_active = true;
                break;
            }
        }
        if (!found_active) {
            if (auto rit = retired_memos_.find(qualified_ref); rit != retired_memos_.end()) {
                if (rit->second.active_readers > 0) {
                    --rit->second.active_readers;
                }
                if (rit->second.active_readers == 0) {
                    deferred_drop_queue_.push_back(rit->second.qualified_ref);
                    retired_memos_.erase(rit);
                    needs_drop = true;
                }
            }
        }
    }

    if (!needs_drop) {
        return;
    }

    // 严格遵守全局锁序：db_lifecycle_mutex_(try_to_lock) -> memo_ddl_mutex_ -> memo_mutex_
    // 若 teardown_locked() 正持有独占生命周期锁，则不阻塞，交由 teardown_locked() 统一清理
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_, std::try_to_lock);
    if (!life_lock.owns_lock() || !db_) {
        return;
    }
    std::lock_guard<std::mutex> ddl_lock(memo_ddl_mutex_);
    try {
        duckdb::Connection conn(*db_);
        engine_internal::configure_session_connection(conn);
        flush_deferred_memo_drops_locked(conn);
    } catch (...) {
    }
}

std::optional<std::string> DuckDbEngine::lookup_prefix_memo(std::string_view prefix_sql) const {
    const std::string clean = engine_internal::strip_trailing_semicolons(prefix_sql);
    if (clean.empty()) {
        return std::nullopt;
    }
    const uint64_t hash = fnv1a_64(clean);
    const uint64_t cur_epoch = mutation_epoch();
    std::lock_guard<std::mutex> lock(memo_mutex_);
    auto [first, last] = memo_index_.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        auto entry_it = it->second;
        if (!entry_it->retired && entry_it->epoch == cur_epoch && entry_it->prefix_sql == clean) {
            auto& mutable_lru = const_cast<std::list<MemoEntry>&>(memo_lru_);
            mutable_lru.splice(mutable_lru.begin(), mutable_lru, entry_it);
            return entry_it->qualified_ref;
        }
    }
    return std::nullopt;
}

std::optional<PrefixMemoPin> DuckDbEngine::pin_prefix_memo(std::string_view prefix_sql) {
    const std::string clean = engine_internal::strip_trailing_semicolons(prefix_sql);
    if (clean.empty()) {
        return std::nullopt;
    }
    const uint64_t hash = fnv1a_64(clean);
    const uint64_t cur_epoch = mutation_epoch();
    std::string hit_ref;
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        auto [first, last] = memo_index_.equal_range(hash);
        for (auto it = first; it != last; ++it) {
            auto entry_it = it->second;
            if (!entry_it->retired && entry_it->epoch == cur_epoch && entry_it->prefix_sql == clean) {
                memo_lru_.splice(memo_lru_.begin(), memo_lru_, entry_it);
                ++entry_it->active_readers;
                hit_ref = entry_it->qualified_ref;
                break;
            }
        }
    }
    if (hit_ref.empty()) {
        return std::nullopt;
    }
    return make_memo_pin(std::move(hit_ref));
}

Result<std::string> DuckDbEngine::ensure_prefix_memo_on_connection(
    duckdb::Connection& conn,
    std::string_view prefix_sql,
    const std::shared_ptr<CancelSlot>& slot,
    bool pin_result) {
    const std::string clean = engine_internal::strip_trailing_semicolons(prefix_sql);
    if (clean.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "前缀物化失败：SQL 不能为空");
    }

    const uint64_t hash = fnv1a_64(clean);
    auto try_cache_hit = [&]() -> std::optional<std::string> {
        const uint64_t cur_epoch = mutation_epoch();
        std::lock_guard<std::mutex> lock(memo_mutex_);
        auto [first, last] = memo_index_.equal_range(hash);
        for (auto it = first; it != last; ++it) {
            auto entry_it = it->second;
            if (!entry_it->retired && entry_it->epoch == cur_epoch && entry_it->prefix_sql == clean) {
                memo_lru_.splice(memo_lru_.begin(), memo_lru_, entry_it);
                if (pin_result) {
                    ++entry_it->active_readers;
                }
                return entry_it->qualified_ref;
            }
        }
        return std::nullopt;
    };

    if (auto existing = try_cache_hit(); existing.has_value()) {
        return *existing;
    }

    engine_internal::ConnectionCancelGuard guard(slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "前缀物化已被取消");
    }

    std::lock_guard<std::mutex> ddl_lock(memo_ddl_mutex_);

    // 获取锁后二次检查，避免重复物化同一前缀
    if (auto existing = try_cache_hit(); existing.has_value()) {
        return *existing;
    }

    // 0. 优先清理已解绑（active_readers == 0）的延迟回收表
    flush_deferred_memo_drops_locked(conn);

    const uint64_t start_epoch = mutation_epoch();
    const uint64_t seq = memo_seq_.fetch_add(1, std::memory_order_relaxed) + 1;
    const std::string tbl_name = std::format("m_{:016x}_{}", hash, seq);
    const std::string qualified = "\"__aurry_memo\"." + quote_ident(tbl_name);

    // 1. 收集并清理过期世代条目（有活跃读者时移入 retired_memos_ 延迟释放，绝不在线 DROP）
    std::vector<std::string> to_drop;
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        for (auto it = memo_lru_.begin(); it != memo_lru_.end();) {
            if (it->epoch != start_epoch) {
                erase_memo_index_locked(it->hash, it);
                if (it->active_readers == 0) {
                    to_drop.push_back(it->qualified_ref);
                } else {
                    MemoEntry retired = std::move(*it);
                    retired.retired = true;
                    std::string qref = retired.qualified_ref;
                    retired_memos_.emplace(std::move(qref), std::move(retired));
                }
                it = memo_lru_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const auto& qref : to_drop) {
        (void)conn.Query("DROP TABLE IF EXISTS " + qref + ";");
    }
    to_drop.clear();

    // 2. 25% 内存护栏检查：按 LRU 逐个增量驱逐最旧的未 Pin 记忆表，直至内存低于阈值或无未 Pin 表可驱逐
    const int64_t memo_cap_bytes =
        (effective_memory_limit_bytes_ > 0)
            ? std::max<int64_t>(4LL * kMiB, effective_memory_limit_bytes_ / 4)
            : (256LL * kMiB);
    while (true) {
        auto stats = query_memory_stats_on_connection(conn);
        if (!stats.has_value() || stats->memory_bytes <= memo_cap_bytes) {
            break;
        }
        std::string victim_ref;
        {
            std::lock_guard<std::mutex> lock(memo_mutex_);
            for (auto rit = memo_lru_.rbegin(); rit != memo_lru_.rend(); ++rit) {
                if (rit->active_readers == 0) {
                    auto victim_it = std::next(rit).base();
                    victim_ref = victim_it->qualified_ref;
                    erase_memo_index_locked(victim_it->hash, victim_it);
                    memo_lru_.erase(victim_it);
                    break;
                }
            }
        }
        if (victim_ref.empty()) {
            // 所有缓存表均被活跃读者 Pin 住，保持完整绝不强行 DROP
            break;
        }
        (void)conn.Query("DROP TABLE IF EXISTS " + victim_ref + ";");
    }

    if (slot && slot->is_cancelled()) {
        return Error::make(ErrorCode::Cancelled, "前缀物化已被取消");
    }

    // 3. 在共享内存目录 __aurry_memo 中物化列存前缀表（单调序号后缀彻底隔离哈希冲突与旧世代）
    try {
        (void)conn.Query("ATTACH IF NOT EXISTS ':memory:' AS __aurry_memo;");
        const std::string create_sql =
            "CREATE TABLE " + qualified + " AS (\n" + clean + "\n);";
        auto res = conn.Query(create_sql);
        if (slot && slot->is_cancelled()) {
            (void)conn.Query("DROP TABLE IF EXISTS " + qualified + ";");
            return Error::make(ErrorCode::Cancelled, "前缀物化已被取消");
        }
        if (!res) {
            return Error::make(ErrorCode::InternalError, "前缀物化未返回结果");
        }
        if (res->HasError()) {
            return engine_internal::translate_duckdb_error(res->GetErrorObject());
        }
    } catch (const std::exception& ex) {
        if (slot && slot->is_cancelled()) {
            (void)conn.Query("DROP TABLE IF EXISTS " + qualified + ";");
            return Error::make(ErrorCode::Cancelled, "前缀物化已被取消");
        }
        return engine_internal::translate_duckdb_error(ex.what());
    }

    // 4. 若物化期间发生写变更，立即丢弃过期表绝不发布陈旧数据
    if (mutation_epoch() != start_epoch) {
        (void)conn.Query("DROP TABLE IF EXISTS " + qualified + ";");
        return Error::make(ErrorCode::Cancelled, "工作区已变更，前缀物化自动失效");
    }

    // 5. 写入 LRU 并执行 6 表容量上限驱逐（有活跃读者时移入 retired_memos_ 延迟 DROP）
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        MemoEntry entry;
        entry.hash = hash;
        entry.epoch = start_epoch;
        entry.seq = seq;
        entry.prefix_sql = clean;
        entry.table_name = tbl_name;
        entry.qualified_ref = qualified;
        entry.active_readers = pin_result ? 1 : 0;
        entry.retired = false;

        memo_lru_.push_front(std::move(entry));
        memo_index_.emplace(hash, memo_lru_.begin());

        while (memo_lru_.size() > kMaxPrefixMemoEntries) {
            auto victim_it = std::prev(memo_lru_.end());
            erase_memo_index_locked(victim_it->hash, victim_it);
            if (victim_it->active_readers == 0) {
                to_drop.push_back(victim_it->qualified_ref);
            } else {
                MemoEntry retired = std::move(*victim_it);
                retired.retired = true;
                std::string qref = retired.qualified_ref;
                retired_memos_.emplace(std::move(qref), std::move(retired));
            }
            memo_lru_.erase(victim_it);
        }
    }
    for (const auto& qref : to_drop) {
        (void)conn.Query("DROP TABLE IF EXISTS " + qref + ";");
    }

    return qualified;
}

Result<std::string> DuckDbEngine::ensure_prefix_memo_sync(std::string_view prefix_sql) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return ensure_prefix_memo_on_connection(conn, prefix_sql, nullptr, /*pin_result=*/false);
}

Result<PrefixMemoPin> DuckDbEngine::ensure_prefix_memo_pinned_sync(std::string_view prefix_sql) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    auto res = ensure_prefix_memo_on_connection(conn, prefix_sql, nullptr, /*pin_result=*/true);
    if (!res.has_value()) {
        return res.error();
    }
    return make_memo_pin(std::move(res.value()));
}

QueryHandle DuckDbEngine::submit_ensure_prefix_memo(
    std::string group_key,
    std::string prefix_sql,
    std::function<void(Result<std::string>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<std::string>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::CatalogIo, std::move(group_key), /*replace_same_group=*/true,
        [this, sql = std::move(prefix_sql), cb](duckdb::Connection& conn,
                                                const std::shared_ptr<CancelSlot>& slot) {
            auto res = ensure_prefix_memo_on_connection(conn, sql, slot, /*pin_result=*/false);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "前缀物化已被取消"));
        });
}

QueryHandle DuckDbEngine::submit_ensure_prefix_memo_pinned(
    std::string group_key,
    std::string prefix_sql,
    std::function<void(Result<PrefixMemoPin>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<PrefixMemoPin>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::CatalogIo, std::move(group_key), /*replace_same_group=*/true,
        [this, sql = std::move(prefix_sql), cb](duckdb::Connection& conn,
                                                const std::shared_ptr<CancelSlot>& slot) {
            auto res = ensure_prefix_memo_on_connection(conn, sql, slot, /*pin_result=*/true);
            if (!res.has_value()) {
                if (cb && *cb) (*cb)(res.error());
                return;
            }
            PrefixMemoPin pin = make_memo_pin(std::move(res.value()));
            if (cb && *cb) {
                (*cb)(std::move(pin));
            }
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "前缀物化已被取消"));
        });
}

void DuckDbEngine::clear_prefix_memos() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    std::lock_guard<std::mutex> ddl_lock(memo_ddl_mutex_);
    std::vector<std::string> to_drop;
    {
        std::lock_guard<std::mutex> lock(memo_mutex_);
        to_drop.swap(deferred_drop_queue_);
        for (auto& entry : memo_lru_) {
            if (entry.active_readers == 0) {
                to_drop.push_back(entry.qualified_ref);
            } else {
                entry.retired = true;
                std::string qref = entry.qualified_ref;
                retired_memos_.emplace(std::move(qref), std::move(entry));
            }
        }
        memo_index_.clear();
        memo_lru_.clear();
    }
    if (!db_ || to_drop.empty()) {
        return;
    }
    try {
        duckdb::Connection conn(*db_);
        engine_internal::configure_session_connection(conn);
        for (const auto& qref : to_drop) {
            (void)conn.Query("DROP TABLE IF EXISTS " + qref + ";");
        }
    } catch (...) {
    }
}

Result<std::vector<SqlCompletionItem>> DuckDbEngine::sql_auto_complete(
    std::string_view sql_prefix, int32_t limit) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return sql_autocomplete_on_connection(conn, sql_prefix, limit, nullptr);
}

QueryHandle DuckDbEngine::submit_sql_autocomplete(
    std::string group_key,
    std::string sql_prefix,
    std::function<void(Result<std::vector<SqlCompletionItem>>)> on_done,
    int32_t limit) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb =
        std::make_shared<std::function<void(Result<std::vector<SqlCompletionItem>>)>>(
            std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Interactive, std::move(group_key), /*replace_same_group=*/true,
        [prefix = std::move(sql_prefix), limit, cb](duckdb::Connection& conn,
                                                    const std::shared_ptr<CancelSlot>& slot) {
            auto res = sql_autocomplete_on_connection(conn, prefix, limit, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "补全查询已被取消"));
        });
}

Result<SqlVocabulary> DuckDbEngine::fetch_sql_vocabulary() {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    return fetch_sql_vocabulary_on_connection(conn, nullptr);
}

QueryHandle DuckDbEngine::submit_sql_vocabulary(
    std::string group_key,
    std::function<void(Result<SqlVocabulary>)> on_done) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!executor_) {
        if (on_done) on_done(Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区"));
        return QueryHandle{};
    }
    auto cb = std::make_shared<std::function<void(Result<SqlVocabulary>)>>(std::move(on_done));
    return executor_->submit_custom(
        QueryLane::Interactive, std::move(group_key), /*replace_same_group=*/true,
        [cb](duckdb::Connection& conn, const std::shared_ptr<CancelSlot>& slot) {
            auto res = fetch_sql_vocabulary_on_connection(conn, slot);
            if (cb && *cb) (*cb)(std::move(res));
        },
        [cb]() {
            if (cb && *cb) (*cb)(Error::make(ErrorCode::Cancelled, "词法表查询已被取消"));
        });
}

Result<int64_t> DuckDbEngine::stream_query(
    std::string_view sql,
    const std::function<Result<void>(const std::vector<ColumnSchema>&)>& on_schema,
    const std::function<Result<void>(const std::vector<std::vector<CellValue>>&)>& on_chunk) {
    std::shared_lock<std::shared_mutex> life_lock(db_lifecycle_mutex_);
    if (!db_) {
        return Error::make(ErrorCode::WorkspaceError, "当前没有打开的工作区");
    }
    const std::string clean_sql = engine_internal::strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "SQL 语句不能为空");
    }
    duckdb::Connection conn(*db_);
    engine_internal::configure_session_connection(conn);
    const bool read_only = is_read_only_sql_on_connection(conn, sql);
    std::unique_lock<std::timed_mutex> write_lock(write_mutex_, std::defer_lock);
    if (!read_only) {
        write_lock.lock();
    }
    auto res = engine_internal::stream_query_on_connection(conn, sql, on_schema, on_chunk, nullptr);
    if (!read_only) {
        // 保守标记脏并递增 mutation_epoch_，防止多语句脚本部分写成功后缓存失真
        mark_dirty();
    }
    return res;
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
    std::unique_lock<std::timed_mutex> write_lock(write_mutex_);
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
    std::lock_guard<std::timed_mutex> write_lock(write_mutex_);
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
