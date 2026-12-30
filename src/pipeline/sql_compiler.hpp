#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aurry {

namespace pipeline {

// 安全引用表/视图关系名（支持 schema.table 按段引用，避免文件名含点号误拆）
[[nodiscard]] std::string quote_relation(std::string_view rel);

// 清理 SQL 单行注释中的换行符，防止注释逃逸注入
[[nodiscard]] std::string sanitize_sql_comment(std::string_view text);

// 编译递归筛选条件树（支持全部 20 种运算符、列间对比、LIKE 转义、大小写区分）
[[nodiscard]] Result<std::string> compile_filter_node(const FilterNode& node);

// 编译多列排序子句（支持 reverse=true 用于 Deduplicate KeepWhich::Last）
[[nodiscard]] Result<std::string> compile_sort_specs(const std::vector<SortSpec>& specs,
                                                     bool reverse = false);

// 编译单个聚合函数表达式（全部 11 种聚合函数）
[[nodiscard]] Result<std::string> compile_agg_expr(const AggSpec& agg);

// 为未显式命名的聚合指标生成确定性中文/安全默认别名
[[nodiscard]] std::string default_agg_alias(const AggSpec& agg);

// 解析聚合步骤的有效分组列顺序（统一 SqlCompiler 与 DrillCompiler 对 Rollup / Cube / GroupingSets 的列序与 GROUPING_ID 位序）
[[nodiscard]] std::vector<std::string> effective_grouping_columns(const AggregatePivotSpec& spec);

// 安全格式化浮点数（不依赖 locale，避免科学计数法异常）
[[nodiscard]] std::string format_double_clean(double v);

// 缩进多行 SQL 文本块
[[nodiscard]] std::string indent_lines(std::string_view text, int spaces);

struct PrefixCteResult {
    std::vector<std::string> cte_blocks; // 每个元素为完整 "-- 注释\nname AS (\n...\n)" 块
    std::string last_cte;
    std::vector<std::pair<int32_t, std::string>> step_ctes;
};

// 计算前缀 SQL 的 64-bit 确定性 FNV-1a 哈希，用于 __aurry_memo 记忆化缓存键
[[nodiscard]] uint64_t compute_prefix_hash(std::string_view sql) noexcept;

// 编译源表及下标 <= up_to_step 的所有已启用步骤为 CTE 块列表（供 SqlCompiler 与 DrillCompiler 复用）
[[nodiscard]] Result<PrefixCteResult> compile_prefix_ctes(const PipelineDef& pipeline,
                                                          int32_t up_to_step);

// 从已物化的前缀记忆表（如 "__aurry_memo.m_xxx"）出发，仅编译 (memo_step_index + 1) .. up_to_step
[[nodiscard]] Result<PrefixCteResult> compile_suffix_ctes_from_memo(
    const PipelineDef& pipeline,
    int32_t memo_step_index,
    std::string_view memo_relation,
    int32_t up_to_step);

} // namespace pipeline

class SqlCompiler {
public:
    [[nodiscard]] static Result<CompiledPipeline> compile(
        const PipelineDef& pipeline, int32_t up_to_step = 0x7FFFFFFF);

    // 基于 DuckDB __aurry_memo 前缀记忆表编译后缀步骤，实现 <3ms LivePreview / 排序 / 筛选
    [[nodiscard]] static Result<CompiledPipeline> compile_from_memo(
        const PipelineDef& pipeline,
        int32_t memo_step_index,
        std::string_view memo_relation,
        int32_t up_to_step = 0x7FFFFFFF);
};

} // namespace aurry
