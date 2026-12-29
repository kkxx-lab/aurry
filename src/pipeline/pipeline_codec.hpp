#pragma once

#include "core/json.hpp"
#include "core/pipeline_types.hpp"
#include "core/result.hpp"

namespace aurry {

class PipelineCodec {
public:
    // 完整流水线定义（含全部 8 种步骤规格与递归筛选树）
    [[nodiscard]] static Json pipeline_to_json(const PipelineDef& pipeline);
    [[nodiscard]] static Result<PipelineDef> pipeline_from_json(const Json& json);

    // 单步序列化与校验
    [[nodiscard]] static Json step_to_json(const PipelineStep& step);
    [[nodiscard]] static Result<PipelineStep> step_from_json(const Json& json);

    // 递归筛选条件树
    [[nodiscard]] static Json filter_node_to_json(const FilterNode& node);
    [[nodiscard]] static Result<FilterNode> filter_node_from_json(const Json& json);

    // 维度层级
    [[nodiscard]] static Json hierarchy_to_json(const DimensionHierarchy& hierarchy);
    [[nodiscard]] static Result<DimensionHierarchy> hierarchy_from_json(const Json& json);

    // 钻取状态
    [[nodiscard]] static Json drill_state_to_json(const DrillState& state);
    [[nodiscard]] static Result<DrillState> drill_state_from_json(const Json& json);

    // 通用表对比配置
    [[nodiscard]] static Json diff_spec_to_json(const TableDiffSpec& spec);
    [[nodiscard]] static Result<TableDiffSpec> diff_spec_from_json(const Json& json);

    // 探索性图表与工作表视图状态
    [[nodiscard]] static Json chart_spec_to_json(const ChartSpec& chart);
    [[nodiscard]] static Result<ChartSpec> chart_spec_from_json(const Json& json);

    [[nodiscard]] static Json sheet_view_state_to_json(const SheetViewState& view_state);
    [[nodiscard]] static Result<SheetViewState> sheet_view_state_from_json(const Json& json);

    // SQL 参数定义
    [[nodiscard]] static Json sql_param_to_json(const SqlParamDef& param);
    [[nodiscard]] static Result<SqlParamDef> sql_param_from_json(const Json& json);
};

} // namespace aurry
