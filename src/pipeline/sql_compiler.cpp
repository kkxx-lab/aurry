#include "pipeline/pipeline_factory.hpp"

#include "core/sql_utils.hpp"

namespace aurry {
namespace {

class StubPipelineCompiler final : public IPipelineCompiler {
public:
    Result<CompiledPipeline> compile(const PipelineDef& pipeline, int32_t) const override {
        CompiledPipeline out;
        out.final_cte_name = "_src";
        out.sql = "WITH _src AS (SELECT * FROM " + quote_ident(pipeline.source_relation) +
                  ") SELECT * FROM _src";
        return out;
    }

    Result<std::string> compile_drill_through(const PipelineDef&, const DrillThroughRequest&) const override {
        return Error::make(ErrorCode::InternalError, "流水线模块尚未实现（Phase 1 桩）");
    }
    Result<std::string> compile_hierarchy_drill(const PipelineDef&, int32_t, const DimensionHierarchy&,
                                                const DrillState&) const override {
        return Error::make(ErrorCode::InternalError, "流水线模块尚未实现（Phase 1 桩）");
    }
    Result<std::string> compile_table_diff(const TableDiffSpec&) const override {
        return Error::make(ErrorCode::InternalError, "流水线模块尚未实现（Phase 1 桩）");
    }
    Result<std::string> compile_table_diff_summary(const TableDiffSpec&) const override {
        return Error::make(ErrorCode::InternalError, "流水线模块尚未实现（Phase 1 桩）");
    }

    std::string format_sql(std::string_view sql) const override { return std::string(sql); }
    std::vector<SqlStatementSpan> split_statements(std::string_view sql) const override {
        return {SqlStatementSpan{std::string(sql), 0, sql.size()}};
    }
    Result<std::string> substitute_params(std::string_view sql, const std::vector<SqlParamDef>&) const override {
        return std::string(sql);
    }

    Json pipeline_to_json(const PipelineDef&) const override { return Json::object(); }
    Result<PipelineDef> pipeline_from_json(const Json&) const override { return PipelineDef{}; }
    Json hierarchy_to_json(const DimensionHierarchy&) const override { return Json::object(); }
    Result<DimensionHierarchy> hierarchy_from_json(const Json&) const override { return DimensionHierarchy{}; }
    Json drill_state_to_json(const DrillState&) const override { return Json::object(); }
    Result<DrillState> drill_state_from_json(const Json&) const override { return DrillState{}; }
    Json diff_spec_to_json(const TableDiffSpec&) const override { return Json::object(); }
    Result<TableDiffSpec> diff_spec_from_json(const Json&) const override { return TableDiffSpec{}; }
};

} // namespace

std::unique_ptr<IPipelineCompiler> create_pipeline_compiler() {
    return std::make_unique<StubPipelineCompiler>();
}

} // namespace aurry
