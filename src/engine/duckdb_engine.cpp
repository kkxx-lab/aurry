#include "engine/engine_factory.hpp"

namespace aurry {
namespace {

class StubQueryEngine final : public IQueryEngine {
public:
    Result<void> open_scratch() override { return Result<void>::ok(); }
    Result<void> open_file(std::string_view) override { return not_impl<void>(); }
    Result<void> save_as(std::string_view) override { return not_impl<void>(); }
    Result<void> checkpoint() override { return Result<void>::ok(); }
    WorkspaceInfo workspace_info() const override { return WorkspaceInfo{}; }

    Result<QueryResultTable> execute_sync(std::string_view, int64_t) override { return not_impl<QueryResultTable>(); }
    Result<void> execute_ddl(std::string_view) override { return not_impl<void>(); }
    Result<QueryPage> fetch_page_sync(std::string_view, int64_t, int64_t, bool) override { return not_impl<QueryPage>(); }

    QueryHandle submit_query(QueryLane, std::string, std::string, int64_t,
                             std::function<void(Result<QueryResultTable>)> on_done) override {
        if (on_done) on_done(not_impl<QueryResultTable>());
        return QueryHandle{};
    }
    QueryHandle submit_page(QueryLane, std::string, std::string, int64_t, int64_t, bool,
                            std::function<void(Result<QueryPage>)> on_done) override {
        if (on_done) on_done(not_impl<QueryPage>());
        return QueryHandle{};
    }
    void cancel_group(std::string_view) override {}

    Result<std::vector<ColumnSchema>> describe_sql(std::string_view) override {
        return not_impl<std::vector<ColumnSchema>>();
    }
    Result<std::vector<RelationInfo>> list_relations() override {
        return Result<std::vector<RelationInfo>>::ok({});
    }
    Result<int64_t> count_rows(std::string_view) override { return not_impl<int64_t>(); }
    Result<std::vector<ColumnBriefProfile>> profile_columns_brief(std::string_view, int32_t) override {
        return not_impl<std::vector<ColumnBriefProfile>>();
    }
    Result<ColumnFullProfile> profile_column_full(std::string_view, std::string_view, int32_t) override {
        return not_impl<ColumnFullProfile>();
    }
    Result<JoinPreflightReport> analyze_join(std::string_view, std::string_view,
                                             const std::vector<JoinKeyPair>&) override {
        return not_impl<JoinPreflightReport>();
    }
    Result<ExplainNode> explain_analyze(std::string_view) override { return not_impl<ExplainNode>(); }
    Result<std::unique_ptr<IRowAppender>> create_appender(std::string_view, const std::vector<ColumnSchema>&,
                                                          bool) override {
        return not_impl<std::unique_ptr<IRowAppender>>();
    }
    Result<WorkspaceState> load_workspace_state() override { return Result<WorkspaceState>::ok({}); }
    Result<void> save_workspace_state(const WorkspaceState&) override { return Result<void>::ok(); }
    std::string temp_directory() const override { return "/tmp"; }

private:
    template <typename T>
    static Result<T> not_impl() {
        return Result<T>::err(ErrorCode::InternalError, "引擎模块尚未实现（Phase 1 桩）");
    }
};

} // namespace

std::unique_ptr<IQueryEngine> create_duckdb_engine(const EngineConfig&) {
    return std::make_unique<StubQueryEngine>();
}

} // namespace aurry
