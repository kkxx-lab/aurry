#pragma once

#include "engine/duckdb_headers.hpp"
#include "engine/engine_factory.hpp"
#include "engine/query_executor.hpp"

#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>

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

    // 元数据与模式内省
    Result<std::vector<ColumnSchema>> describe_sql(std::string_view sql) override;
    Result<std::vector<RelationInfo>> list_relations() override;
    Result<int64_t> count_rows(std::string_view sql) override;

    // 列画像、关联预检与执行计划
    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(
        std::string_view sql, int32_t max_columns = 64) override;
    Result<ColumnFullProfile> profile_column_full(
        std::string_view sql, std::string_view column_name, int32_t top_n = 20) override;
    Result<JoinPreflightReport> analyze_join(
        std::string_view left_sql, std::string_view right_relation,
        const std::vector<JoinKeyPair>& keys) override;
    Result<ExplainNode> explain_analyze(std::string_view sql) override;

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
    void populate_db_config(duckdb::DBConfig& cfg) const;
    void mark_dirty();
    void teardown_locked();

    EngineConfig config_;
    std::string temp_dir_;
    bool owns_temp_dir_ = false;

    // 严格全局锁序：db_lifecycle_mutex_ -> write_mutex_ -> info_mutex_
    mutable std::shared_mutex db_lifecycle_mutex_;
    std::mutex write_mutex_;
    mutable std::mutex info_mutex_;

    std::unique_ptr<duckdb::DuckDB> db_;
    std::unique_ptr<engine_internal::QueryExecutor> executor_;
    WorkspaceInfo workspace_info_;
};

} // namespace aurry
