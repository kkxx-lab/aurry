#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace aurry {

class DrillCompiler {
public:
    // 聚合穿透明细（Drill-Through）：编译 agg_step_index 之前的前缀 CTE，并按点击行分组键值过滤 _pre_agg
    [[nodiscard]] static Result<std::string> compile_drill_through(
        const PipelineDef& pipeline, const DrillThroughRequest& req);

    // 基于 __aurry_memo 记忆化预聚合表编译穿透明细（免去重复执行上游全量流水线）
    [[nodiscard]] static Result<std::string> compile_drill_through_from_memo(
        const PipelineDef& pipeline,
        const DrillThroughRequest& req,
        std::string_view pre_agg_memo_relation);

    // 维度层级下钻 / 上卷（支持 column_path 多列路径与 date_part 年/季/月/日层级）
    [[nodiscard]] static Result<std::string> compile_hierarchy_drill(
        const PipelineDef& pipeline,
        int32_t agg_step_index,
        const DimensionHierarchy& hierarchy,
        const DrillState& state);
};

} // namespace aurry
