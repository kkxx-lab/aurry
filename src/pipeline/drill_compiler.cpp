#include "pipeline/drill_compiler.hpp"

#include "core/sql_utils.hpp"
#include "pipeline/sql_compiler.hpp"

#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aurry {
namespace {

std::string_view trim_ascii_ws(std::string_view s) noexcept {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string build_typed_equality_predicate(std::string_view expr_sql,
                                           std::string_view raw_value,
                                           std::optional<LogicalCategory> category) {
    if (category.has_value()) {
        switch (*category) {
            case LogicalCategory::Integer:
            case LogicalCategory::Decimal:
            case LogicalCategory::Float: {
                const auto trimmed = trim_ascii_ws(raw_value);
                if (is_valid_number_literal(trimmed)) {
                    return "(" + std::string(expr_sql) + " = " +
                           format_sql_literal(trimmed, "number") + ")";
                }
                break;
            }
            case LogicalCategory::Boolean: {
                const std::string lit = format_sql_literal(raw_value, "bool");
                if (lit == "TRUE" || lit == "FALSE") {
                    return "(" + std::string(expr_sql) + " = " + lit + ")";
                }
                break;
            }
            case LogicalCategory::Date: {
                const auto trimmed = trim_ascii_ws(raw_value);
                if (!trimmed.empty()) {
                    return "(" + std::string(expr_sql) + " = " +
                           format_sql_literal(trimmed, "date") + ")";
                }
                break;
            }
            case LogicalCategory::Timestamp: {
                const auto trimmed = trim_ascii_ws(raw_value);
                if (!trimmed.empty()) {
                    return "(" + std::string(expr_sql) + " = " +
                           format_sql_literal(trimmed, "timestamp") + ")";
                }
                break;
            }
            case LogicalCategory::Text: {
                return "(" + std::string(expr_sql) + " = " +
                       format_sql_literal(raw_value, "text") + ")";
            }
            case LogicalCategory::Blob:
            case LogicalCategory::Other:
                break;
        }
    }
    return "(CAST(" + std::string(expr_sql) + " AS VARCHAR) = " + quote_literal(raw_value) + ")";
}

Result<std::string> hierarchy_level_expr(const DimensionHierarchy& h, const HierarchyLevel& lvl) {
    if (h.kind == HierarchyKind::ColumnPath) {
        if (lvl.column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "维度层级缺少列名定义");
        }
        return quote_ident(lvl.column);
    }

    // HierarchyKind::DatePart
    std::string col_name = !h.date_column.empty() ? h.date_column : lvl.column;
    if (col_name.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "日期维度层级缺少源日期列名");
    }
    std::string ts = "TRY_CAST(" + quote_ident(col_name) + " AS TIMESTAMP)";
    if (lvl.date_part == "year") {
        return "STRFTIME(" + ts + ", '%Y')";
    }
    if (lvl.date_part == "quarter") {
        return "STRFTIME(" + ts + ", '%Y') || '-Q' || CAST(QUARTER(" + ts + ") AS VARCHAR)";
    }
    if (lvl.date_part == "month") {
        return "STRFTIME(" + ts + ", '%Y-%m')";
    }
    if (lvl.date_part == "day") {
        return "STRFTIME(" + ts + ", '%Y-%m-%d')";
    }
    return Error::make(ErrorCode::InvalidArgument,
                       "不支持的日期层级粒度：" + lvl.date_part);
}

std::optional<uint64_t> parse_uint64_strict(std::string_view s) {
    if (s.empty()) return std::nullopt;
    uint64_t val = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return std::nullopt;
    return val;
}

bool is_rollup_placeholder_text(std::string_view text) noexcept {
    return text == "(小计)" || text == "(总计)" || text == "小计" || text == "总计";
}

std::optional<LogicalCategory> lookup_column_category(
    const std::unordered_map<std::string, LogicalCategory>& column_types,
    const std::string& col) {
    auto it = column_types.find(col);
    if (it != column_types.end()) {
        return it->second;
    }
    return std::nullopt;
}

Result<std::vector<std::string>> build_drill_through_predicates(
    const PipelineDef& pipeline, const DrillThroughRequest& req) {
    if (req.agg_step_index < 0 ||
        static_cast<size_t>(req.agg_step_index) >= pipeline.steps.size()) {
        return Error::make(ErrorCode::InvalidArgument, "穿透明细指定的聚合步骤下标越界");
    }

    const auto& agg_step = pipeline.steps[static_cast<size_t>(req.agg_step_index)];
    if (agg_step.kind != StepKind::AggregatePivot) {
        return Error::make(ErrorCode::InvalidArgument, "指定步骤不是分组汇总/透视步骤，无法穿透明细");
    }
    const auto* agg_spec = std::get_if<AggregatePivotSpec>(&agg_step.spec);
    if (!agg_spec) {
        return Error::make(ErrorCode::InvalidArgument, "聚合步骤规格数据无效");
    }

    // 判断 ROLLUP / CUBE / GROUPING SETS 中哪些维度处于上卷小计/总计状态，
    // 避免误把上卷 NULL 当作数据真实 NULL
    std::unordered_set<std::string> rolled_up_cols;
    std::optional<uint64_t> rollup_mask;
    for (const auto& [col, val] : req.group_filters) {
        if (col == "_rollup_level" && !val.is_null) {
            rollup_mask = parse_uint64_strict(val.text);
        }
    }

    if (agg_spec->mode == AggregateMode::GroupBy) {
        GroupingMode eff_mode = agg_spec->grouping_mode;
        if (eff_mode == GroupingMode::Standard && agg_spec->rollup) {
            eff_mode = GroupingMode::Rollup;
        }

        const auto effective_group_cols = pipeline::effective_grouping_columns(*agg_spec);
        if (!effective_group_cols.empty()) {
            const size_t k = effective_group_cols.size();
            if (rollup_mask.has_value()) {
                // DuckDB GROUPING_ID(g0, g1, ..., g_{k-1}): 高位对应 g0，低位对应 g_{k-1}
                for (size_t j = 0; j < k; ++j) {
                    size_t bit_pos = k - 1 - j;
                    if (bit_pos < 64 && ((*rollup_mask >> bit_pos) & 1ULL) != 0ULL) {
                        rolled_up_cols.insert(effective_group_cols[j]);
                    }
                }
            } else if (eff_mode == GroupingMode::Rollup ||
                       eff_mode == GroupingMode::Cube ||
                       eff_mode == GroupingMode::GroupingSets) {
                std::unordered_map<std::string, const CellValue*> filter_map;
                for (const auto& [col, val] : req.group_filters) {
                    filter_map[col] = &val;
                }
                if (eff_mode == GroupingMode::Rollup) {
                    // 未传入 _rollup_level 时，按 ROLLUP 后缀上卷语义优雅跳过尾随 NULL 或小计/总计占位符
                    for (size_t j = k; j-- > 0;) {
                        const auto& gcol = effective_group_cols[j];
                        auto it = filter_map.find(gcol);
                        if (it == filter_map.end()) continue;
                        const CellValue& cv = *it->second;
                        if (cv.is_null || is_rollup_placeholder_text(cv.text)) {
                            rolled_up_cols.insert(gcol);
                        } else {
                            // 遇到非空维度后，其左侧任何 NULL 均为数据真实 NULL（非 ROLLUP 上卷）
                            break;
                        }
                    }
                } else {
                    // CUBE / GROUPING SETS 任意维均可独立上卷，无后缀约束
                    for (size_t j = 0; j < k; ++j) {
                        const auto& gcol = effective_group_cols[j];
                        auto it = filter_map.find(gcol);
                        if (it == filter_map.end()) continue;
                        const CellValue& cv = *it->second;
                        if (cv.is_null || is_rollup_placeholder_text(cv.text)) {
                            rolled_up_cols.insert(gcol);
                        }
                    }
                }
            }
        }
    }

    // 构建聚合前明细过滤条件
    std::vector<std::string> predicates;
    for (const auto& [col, val] : req.group_filters) {
        if (col.empty() || col == "_rollup_level") continue;
        if (rolled_up_cols.contains(col)) continue;

        if (val.is_null) {
            predicates.push_back("(" + quote_ident(col) + " IS NULL)");
        } else {
            const auto cat = lookup_column_category(req.column_types, col);
            predicates.push_back(build_typed_equality_predicate(quote_ident(col), val.text, cat));
        }
    }

    if (req.pivot_filter.has_value() && !req.pivot_filter->first.empty()) {
        const auto cat = lookup_column_category(req.column_types, req.pivot_filter->first);
        predicates.push_back(build_typed_equality_predicate(
            quote_ident(req.pivot_filter->first), req.pivot_filter->second, cat));
    }

    if (req.hierarchy.has_value() && !req.hierarchy_filters.empty()) {
        const auto& h = *req.hierarchy;
        for (const auto& pf : req.hierarchy_filters) {
            if (pf.level_index < 0 ||
                static_cast<size_t>(pf.level_index) >= h.levels.size()) {
                return Error::make(ErrorCode::InvalidArgument, "穿透路径中的层级下标越界");
            }
            const auto& lvl = h.levels[static_cast<size_t>(pf.level_index)];
            AURRY_TRY(expr, hierarchy_level_expr(h, lvl));
            if (pf.is_null) {
                predicates.push_back("(" + expr + " IS NULL)");
            } else if (h.kind == HierarchyKind::DatePart) {
                predicates.push_back("(" + expr + " = " + quote_literal(pf.value) + ")");
            } else {
                auto cat = pf.column_category;
                if (!cat.has_value() && !lvl.column.empty()) {
                    cat = lookup_column_category(req.column_types, lvl.column);
                }
                predicates.push_back(build_typed_equality_predicate(expr, pf.value, cat));
            }
        }
    }

    return predicates;
}

} // namespace

Result<std::string> DrillCompiler::compile_drill_through(const PipelineDef& pipeline,
                                                         const DrillThroughRequest& req) {
    AURRY_TRY(predicates, build_drill_through_predicates(pipeline, req));

    // 编译聚合步骤之前的全部前缀 CTE
    AURRY_TRY(prefix, pipeline::compile_prefix_ctes(pipeline, req.agg_step_index - 1));

    std::string sql = "WITH\n";
    for (size_t i = 0; i < prefix.cte_blocks.size(); ++i) {
        if (i > 0) sql += ",\n";
        sql += prefix.cte_blocks[i];
    }
    sql += "\nSELECT *\nFROM " + prefix.last_cte;
    if (!predicates.empty()) {
        sql += "\nWHERE ";
        for (size_t i = 0; i < predicates.size(); ++i) {
            if (i > 0) sql += "\n    AND ";
            sql += predicates[i];
        }
    }
    return sql;
}

Result<std::string> DrillCompiler::compile_drill_through_from_memo(
    const PipelineDef& pipeline,
    const DrillThroughRequest& req,
    std::string_view pre_agg_memo_relation) {
    const auto trimmed_memo = trim_ascii_ws(pre_agg_memo_relation);
    if (trimmed_memo.empty()) {
        return compile_drill_through(pipeline, req);
    }
    AURRY_TRY(predicates, build_drill_through_predicates(pipeline, req));

    std::string sql = "SELECT *\nFROM " + pipeline::quote_relation(trimmed_memo);
    if (!predicates.empty()) {
        sql += "\nWHERE ";
        for (size_t i = 0; i < predicates.size(); ++i) {
            if (i > 0) sql += "\n    AND ";
            sql += predicates[i];
        }
    }
    return sql;
}

Result<std::string> DrillCompiler::compile_hierarchy_drill(const PipelineDef& pipeline,
                                                           int32_t agg_step_index,
                                                           const DimensionHierarchy& hierarchy,
                                                           const DrillState& state) {
    if (hierarchy.levels.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "维度层级未定义任何级别");
    }
    if (state.current_level < 0 ||
        static_cast<size_t>(state.current_level) >= hierarchy.levels.size()) {
        return Error::make(ErrorCode::InvalidArgument, "当前钻取层级下标超出维度层级范围");
    }

    const AggregatePivotSpec* agg_spec = nullptr;
    int32_t prefix_cutoff = static_cast<int32_t>(pipeline.steps.size()) - 1;
    if (agg_step_index >= 0) {
        if (static_cast<size_t>(agg_step_index) >= pipeline.steps.size()) {
            return Error::make(ErrorCode::InvalidArgument, "层级钻取指定的聚合步骤下标越界");
        }
        const auto& step = pipeline.steps[static_cast<size_t>(agg_step_index)];
        if (step.kind != StepKind::AggregatePivot) {
            return Error::make(ErrorCode::InvalidArgument, "指定步骤不是分组汇总步骤");
        }
        agg_spec = std::get_if<AggregatePivotSpec>(&step.spec);
        if (!agg_spec) {
            return Error::make(ErrorCode::InvalidArgument, "聚合步骤规格数据无效");
        }
        prefix_cutoff = agg_step_index - 1;
    }

    AURRY_TRY(prefix, pipeline::compile_prefix_ctes(pipeline, prefix_cutoff));

    // 构建路径过滤条件（注入在聚合之前）
    std::vector<std::string> path_preds;
    for (const auto& pf : state.path_filters) {
        if (pf.level_index < 0 ||
            static_cast<size_t>(pf.level_index) >= hierarchy.levels.size()) {
            return Error::make(ErrorCode::InvalidArgument, "钻取路径中的层级下标越界");
        }
        const auto& lvl = hierarchy.levels[static_cast<size_t>(pf.level_index)];
        AURRY_TRY(expr, hierarchy_level_expr(hierarchy, lvl));
        if (pf.is_null) {
            path_preds.push_back("(" + expr + " IS NULL)");
        } else if (hierarchy.kind == HierarchyKind::DatePart) {
            path_preds.push_back("(" + expr + " = " + quote_literal(pf.value) + ")");
        } else {
            path_preds.push_back(build_typed_equality_predicate(expr, pf.value, pf.column_category));
        }
    }

    // 当前层级分组表达式与展示别名
    const auto& cur_lvl = hierarchy.levels[static_cast<size_t>(state.current_level)];
    AURRY_TRY(dim_expr, hierarchy_level_expr(hierarchy, cur_lvl));
    std::string dim_alias = cur_lvl.label;
    if (dim_alias.empty()) {
        dim_alias = !cur_lvl.column.empty() ? cur_lvl.column : cur_lvl.date_part;
    }

    // 保留原聚合步骤的所有聚合指标与 HAVING；若未指定聚合步骤，默认统计记录数
    std::vector<std::string> agg_selects;
    if (agg_spec && !agg_spec->aggregations.empty()) {
        for (const auto& agg : agg_spec->aggregations) {
            AURRY_TRY(expr, pipeline::compile_agg_expr(agg));
            std::string alias = agg.alias.empty() ? pipeline::default_agg_alias(agg) : agg.alias;
            agg_selects.push_back(expr + " AS " + quote_ident(alias));
        }
    } else {
        agg_selects.push_back("COUNT(*) AS \"记录数\"");
    }

    std::string having_sql;
    if (agg_spec && agg_spec->having.has_value()) {
        AURRY_TRY(h, pipeline::compile_filter_node(*agg_spec->having));
        if (!h.empty() && h != "TRUE") {
            having_sql = std::move(h);
        }
    }

    std::string sql = "WITH\n";
    for (size_t i = 0; i < prefix.cte_blocks.size(); ++i) {
        if (i > 0) sql += ",\n";
        sql += prefix.cte_blocks[i];
    }

    std::string agg_source = prefix.last_cte;
    if (!path_preds.empty()) {
        sql += ",\n-- 层级路径预过滤\n_drill_filtered AS (\n    SELECT *\n    FROM " +
               prefix.last_cte + "\n    WHERE ";
        for (size_t i = 0; i < path_preds.size(); ++i) {
            if (i > 0) sql += "\n        AND ";
            sql += path_preds[i];
        }
        sql += "\n)";
        agg_source = "_drill_filtered";
    }

    sql += ",\n-- 层级汇总 [" + pipeline::sanitize_sql_comment(hierarchy.name) +
           " · " + pipeline::sanitize_sql_comment(dim_alias) + "]\n_drill_agg AS (\n"
           "    SELECT\n"
           "        " + dim_expr + " AS " + quote_ident(dim_alias);
    for (const auto& a : agg_selects) {
        sql += ",\n        " + a;
    }
    sql += "\n    FROM " + agg_source + "\n    GROUP BY " + dim_expr;
    if (!having_sql.empty()) {
        sql += "\n    HAVING " + having_sql;
    }
    sql += "\n)\nSELECT * FROM _drill_agg\nORDER BY " + quote_ident(dim_alias) + " ASC NULLS LAST";

    return sql;
}

} // namespace aurry
