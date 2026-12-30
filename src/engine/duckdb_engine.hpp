#pragma once

#include "engine/duckdb_headers.hpp"
#include "engine/engine_factory.hpp"
#include "engine/query_executor.hpp"

#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace aurry {

class DuckDbEngine final : public IQueryEngine {
public:
    explicit DuckDbEngine(EngineConfig config = {});
    ~DuckDbEngine() override;

    DuckDbEngine(const DuckDbEngine&) = delete;
    DuckDbEngine& operator=(const DuckDbEngine&) = delete;

    // 工作区生命周期
    Result<void> open_scratch() override;
    Result<void> open_file(std::string_view aurrydb_path) override;
    Result<void> save_as(std::string_view aurrydb_path) override;
    Result<void> checkpoint() override;
    [[nodiscard]] WorkspaceInfo workspace_info() const override;

    // 同步查询与分页
    Result<QueryResultTable> execute_sync(std::string_view sql, int64_t max_rows = 50000) override;
    Result<void> execute_ddl(std::string_view sql) override;
    Result<QueryPage> fetch_page_sync(std::string_view sql, int64_t offset, int64_t limit,
                                      bool compute_total = false) override;

    // 异步查询与分页
    QueryHandle submit_query(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t max_rows,
        std::function<void(Result<QueryResultTable>)> on_done) override;

    QueryHandle submit_page(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t offset,
        int64_t limit,
        bool compute_total,
        std::function<void(Result<QueryPage>)> on_done) override;

    void cancel_group(std::string_view group_key) override;
    void cancel_prefix(std::string_view prefix) override;
    [[nodiscard]] uint64_t mutation_epoch() const noexcept override;

    // 元数据与模式内省
    Result<std::vector<ColumnSchema>> describe_sql(std::string_view sql) override;
    Result<std::vector<RelationInfo>> list_relations() override;
    Result<int64_t> count_rows(std::string_view sql) override;
    Result<CatalogSnapshot> fetch_catalog_snapshot() override;

    // 列画像、关联预检与执行计划
    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(
        std::string_view sql,
        int32_t max_columns = 64,
        std::optional<int64_t> known_total_rows = std::nullopt) override;
    Result<std::vector<ColumnBriefProfile>> profile_columns_brief_subset(
        std::string_view sql,
        const std::vector<int32_t>& column_indices,
        int32_t max_columns = 64,
        std::optional<int64_t> known_total_rows = std::nullopt) override;
    Result<ColumnFullProfile> profile_column_full(
        std::string_view sql,
        std::string_view column_name,
        int32_t top_n = 20,
        std::optional<int64_t> known_total_rows = std::nullopt) override;
    Result<JoinPreflightReport> analyze_join(
        std::string_view left_sql, std::string_view right_relation,
        const std::vector<JoinKeyPair>& keys,
        JoinType join_type = JoinType::Left) override;
    Result<ExplainNode> explain_analyze(std::string_view sql) override;

    // v5 异步非阻塞反应式提交接口
    QueryHandle submit_count_rows(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        std::function<void(Result<int64_t>)> on_done) override;

    QueryHandle submit_describe_sql(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        std::function<void(Result<std::vector<ColumnSchema>>)> on_done) override;

    QueryHandle submit_catalog_snapshot(
        std::string group_key,
        std::function<void(Result<CatalogSnapshot>)> on_done) override;

    QueryHandle submit_profile_columns_brief_stream(
        std::string group_key,
        std::string sql,
        std::vector<int32_t> priority_columns,
        int32_t max_columns,
        std::function<void(std::vector<ColumnBriefProfile>, bool is_final)> on_batch,
        std::function<void(Error)> on_error = nullptr,
        std::optional<int64_t> known_total_rows = std::nullopt) override;

    QueryHandle submit_profile_column_full(
        std::string group_key,
        std::string sql,
        std::string column_name,
        int32_t top_n,
        std::function<void(Result<ColumnFullProfile>)> on_done,
        std::optional<int64_t> known_total_rows = std::nullopt) override;

    QueryHandle submit_analyze_join(
        std::string group_key,
        std::string left_sql,
        std::string right_relation,
        std::vector<JoinKeyPair> keys,
        std::function<void(Result<JoinPreflightReport>)> on_done,
        JoinType join_type = JoinType::Left) override;

    QueryHandle submit_explain_analyze(
        std::string group_key,
        std::string sql,
        std::function<void(Result<ExplainNode>)> on_done) override;

    QueryHandle submit_ddl(
        std::string group_key,
        std::string sql,
        std::function<void(Result<void>)> on_done) override;

    // DuckDB 实时内存与溢写遥测
    Result<EngineMemoryStats> engine_memory_stats() override;

    // 共享内存目录 __aurry_memo 流水线前缀列式物化缓存
    [[nodiscard]] std::optional<std::string> lookup_prefix_memo(
        std::string_view prefix_sql) const override;
    [[nodiscard]] std::optional<PrefixMemoPin> pin_prefix_memo(
        std::string_view prefix_sql) override;
    Result<std::string> ensure_prefix_memo_sync(std::string_view prefix_sql) override;
    Result<PrefixMemoPin> ensure_prefix_memo_pinned_sync(std::string_view prefix_sql) override;
    QueryHandle submit_ensure_prefix_memo(
        std::string group_key,
        std::string prefix_sql,
        std::function<void(Result<std::string>)> on_done) override;
    QueryHandle submit_ensure_prefix_memo_pinned(
        std::string group_key,
        std::string prefix_sql,
        std::function<void(Result<PrefixMemoPin>)> on_done) override;
    void clear_prefix_memos() override;

    // DuckDB 原生 autocomplete 补全与完整词法表
    Result<std::vector<SqlCompletionItem>> sql_auto_complete(
        std::string_view sql_prefix, int32_t limit = 40) override;
    QueryHandle submit_sql_autocomplete(
        std::string group_key,
        std::string sql_prefix,
        std::function<void(Result<std::vector<SqlCompletionItem>>)> on_done,
        int32_t limit = 40) override;
    Result<SqlVocabulary> fetch_sql_vocabulary() override;
    QueryHandle submit_sql_vocabulary(
        std::string group_key,
        std::function<void(Result<SqlVocabulary>)> on_done) override;

    // 单次流式游标扫描（消除 XLSX 导出 OFFSET O(N^2) 重扫）
    Result<int64_t> stream_query(
        std::string_view sql,
        const std::function<Result<void>(const std::vector<ColumnSchema>&)>& on_schema,
        const std::function<Result<void>(const std::vector<std::vector<CellValue>>&)>& on_chunk) override;

    // 流式高速写入
    Result<std::unique_ptr<IRowAppender>> create_appender(
        std::string_view table_name,
        const std::vector<ColumnSchema>& columns,
        bool replace_if_exists = true) override;

    // .aurrydb 元数据状态读写
    Result<WorkspaceState> load_workspace_state() override;
    Result<void> save_workspace_state(const WorkspaceState& state) override;

    [[nodiscard]] std::string temp_directory() const override;

private:
    struct MemoEntry {
        uint64_t hash = 0;
        uint64_t epoch = 0;
        uint64_t seq = 0;
        std::string prefix_sql;
        std::string table_name;    // m_<hex16>_<seq>
        std::string qualified_ref; // "__aurry_memo"."m_<hex16>_<seq>"
        size_t active_readers = 0;
        bool retired = false;
    };

    void populate_db_config(duckdb::DBConfig& cfg) const;
    void initialize_database_globals(duckdb::Connection& conn) const;
    Result<std::string> ensure_prefix_memo_on_connection(
        duckdb::Connection& conn,
        std::string_view prefix_sql,
        const std::shared_ptr<CancelSlot>& slot,
        bool pin_result = false);
    PrefixMemoPin make_memo_pin(std::string qualified_ref);
    void release_memo_pin(const std::string& qualified_ref);
    void flush_deferred_memo_drops_locked(duckdb::Connection& conn);
    void erase_memo_index_locked(uint64_t hash, std::list<MemoEntry>::iterator entry_it);
    void mark_dirty();
    void teardown_locked();

    EngineConfig config_;
    std::string resolved_memory_limit_;
    int64_t effective_memory_limit_bytes_ = 0;
    int32_t resolved_threads_ = 0;
    std::string temp_dir_;
    bool owns_temp_dir_ = false;

    // 严格全局锁序：db_lifecycle_mutex_ -> write_mutex_ / memo_ddl_mutex_ -> memo_mutex_ / info_mutex_
    mutable std::shared_mutex db_lifecycle_mutex_;
    std::timed_mutex write_mutex_;
    std::mutex memo_ddl_mutex_;
    mutable std::mutex memo_mutex_;
    mutable std::mutex info_mutex_;

    std::list<MemoEntry> memo_lru_;
    std::unordered_multimap<uint64_t, std::list<MemoEntry>::iterator> memo_index_;
    std::unordered_map<std::string, MemoEntry> retired_memos_;
    std::vector<std::string> deferred_drop_queue_;
    std::atomic<uint64_t> memo_seq_{0};
    std::shared_ptr<int> memo_lifetime_guard_ = std::make_shared<int>(0);

    std::unique_ptr<duckdb::DuckDB> db_;
    std::unique_ptr<engine_internal::QueryExecutor> executor_;
    WorkspaceInfo workspace_info_;
    std::atomic<uint64_t> mutation_epoch_{1};
};

} // namespace aurry
