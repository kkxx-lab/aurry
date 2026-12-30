#include "engine/workspace_store.hpp"

#include "core/json.hpp"
#include "core/sql_utils.hpp"
#include "engine/column_profiler.hpp"
#include "engine/query_executor.hpp"
#include "engine/type_formatter.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace aurry::engine_internal {
namespace {

// ============================================================================
// 枚举 <-> JSON 字符串映射（严格遵循 docs/architecture.md §3.2 / §3.3）
// ============================================================================

std::string filter_op_to_str(FilterOp op) {
    switch (op) {
        case FilterOp::Eq: return "eq";
        case FilterOp::Neq: return "neq";
        case FilterOp::Gt: return "gt";
        case FilterOp::Gte: return "gte";
        case FilterOp::Lt: return "lt";
        case FilterOp::Lte: return "lte";
        case FilterOp::Between: return "between";
        case FilterOp::NotBetween: return "not_between";
        case FilterOp::Contains: return "contains";
        case FilterOp::NotContains: return "not_contains";
        case FilterOp::StartsWith: return "starts_with";
        case FilterOp::EndsWith: return "ends_with";
        case FilterOp::Regex: return "regex";
        case FilterOp::NotRegex: return "not_regex";
        case FilterOp::IsNull: return "is_null";
        case FilterOp::IsNotNull: return "is_not_null";
        case FilterOp::IsBlank: return "is_blank";
        case FilterOp::IsNotBlank: return "is_not_blank";
        case FilterOp::InList: return "in_list";
        case FilterOp::NotInList: return "not_in_list";
    }
    return "eq";
}

FilterOp filter_op_from_str(std::string_view s) {
    if (s == "neq") return FilterOp::Neq;
    if (s == "gt") return FilterOp::Gt;
    if (s == "gte") return FilterOp::Gte;
    if (s == "lt") return FilterOp::Lt;
    if (s == "lte") return FilterOp::Lte;
    if (s == "between") return FilterOp::Between;
    if (s == "not_between") return FilterOp::NotBetween;
    if (s == "contains") return FilterOp::Contains;
    if (s == "not_contains") return FilterOp::NotContains;
    if (s == "starts_with") return FilterOp::StartsWith;
    if (s == "ends_with") return FilterOp::EndsWith;
    if (s == "regex") return FilterOp::Regex;
    if (s == "not_regex") return FilterOp::NotRegex;
    if (s == "is_null") return FilterOp::IsNull;
    if (s == "is_not_null") return FilterOp::IsNotNull;
    if (s == "is_blank") return FilterOp::IsBlank;
    if (s == "is_not_blank") return FilterOp::IsNotBlank;
    if (s == "in_list") return FilterOp::InList;
    if (s == "not_in_list") return FilterOp::NotInList;
    return FilterOp::Eq;
}

std::string step_kind_to_str(StepKind k) {
    switch (k) {
        case StepKind::ColumnOps: return "column_ops";
        case StepKind::Filter: return "filter";
        case StepKind::ComputeWindow: return "compute_window";
        case StepKind::AggregatePivot: return "aggregate_pivot";
        case StepKind::JoinSetOp: return "join_set_op";
        case StepKind::DedupeSample: return "dedupe_sample";
        case StepKind::SortSlice: return "sort_slice";
        case StepKind::RawSql: return "raw_sql";
    }
    return "filter";
}

StepKind step_kind_from_str(std::string_view s) {
    if (s == "column_ops") return StepKind::ColumnOps;
    if (s == "filter") return StepKind::Filter;
    if (s == "compute_window") return StepKind::ComputeWindow;
    if (s == "aggregate_pivot") return StepKind::AggregatePivot;
    if (s == "join_set_op") return StepKind::JoinSetOp;
    if (s == "dedupe_sample") return StepKind::DedupeSample;
    if (s == "sort_slice") return StepKind::SortSlice;
    if (s == "raw_sql") return StepKind::RawSql;
    return StepKind::Filter;
}

std::string col_action_to_str(ColumnActionKind k) {
    switch (k) {
        case ColumnActionKind::Rename: return "rename";
        case ColumnActionKind::Cast: return "cast";
        case ColumnActionKind::FillNull: return "fill_null";
        case ColumnActionKind::Trim: return "trim";
        case ColumnActionKind::RegexReplace: return "regex_replace";
        case ColumnActionKind::Split: return "split";
        case ColumnActionKind::Upper: return "upper";
        case ColumnActionKind::Lower: return "lower";
        case ColumnActionKind::JsonExtract: return "json_extract";
        case ColumnActionKind::DateTrunc: return "date_trunc";
        case ColumnActionKind::NullIfBlank: return "null_if_blank";
        case ColumnActionKind::FillFromColumn: return "fill_from_column";
    }
    return "rename";
}

ColumnActionKind col_action_from_str(std::string_view s) {
    if (s == "cast") return ColumnActionKind::Cast;
    if (s == "fill_null") return ColumnActionKind::FillNull;
    if (s == "trim") return ColumnActionKind::Trim;
    if (s == "regex_replace") return ColumnActionKind::RegexReplace;
    if (s == "split") return ColumnActionKind::Split;
    if (s == "upper") return ColumnActionKind::Upper;
    if (s == "lower") return ColumnActionKind::Lower;
    if (s == "json_extract") return ColumnActionKind::JsonExtract;
    if (s == "date_trunc") return ColumnActionKind::DateTrunc;
    if (s == "null_if_blank") return ColumnActionKind::NullIfBlank;
    if (s == "fill_from_column") return ColumnActionKind::FillFromColumn;
    return ColumnActionKind::Rename;
}

std::string compute_mode_to_str(ComputeMode m) {
    switch (m) {
        case ComputeMode::Expression: return "expression";
        case ComputeMode::CaseWhen: return "case_when";
        case ComputeMode::Window: return "window";
    }
    return "expression";
}

ComputeMode compute_mode_from_str(std::string_view s) {
    if (s == "case_when") return ComputeMode::CaseWhen;
    if (s == "window") return ComputeMode::Window;
    return ComputeMode::Expression;
}

std::string window_func_to_str(WindowFunc f) {
    switch (f) {
        case WindowFunc::RowNumber: return "row_number";
        case WindowFunc::Rank: return "rank";
        case WindowFunc::DenseRank: return "dense_rank";
        case WindowFunc::Ntile: return "ntile";
        case WindowFunc::Sum: return "sum";
        case WindowFunc::Avg: return "avg";
        case WindowFunc::Count: return "count";
        case WindowFunc::Min: return "min";
        case WindowFunc::Max: return "max";
        case WindowFunc::PctOfGroup: return "pct_of_group";
        case WindowFunc::RunningSum: return "running_sum";
        case WindowFunc::Lag: return "lag";
        case WindowFunc::Lead: return "lead";
        case WindowFunc::FirstValue: return "first_value";
        case WindowFunc::LastValue: return "last_value";
        case WindowFunc::CumulativePct: return "cumulative_pct";
        case WindowFunc::PctChange: return "pct_change";
    }
    return "row_number";
}

WindowFunc window_func_from_str(std::string_view s) {
    if (s == "rank") return WindowFunc::Rank;
    if (s == "dense_rank") return WindowFunc::DenseRank;
    if (s == "ntile") return WindowFunc::Ntile;
    if (s == "sum") return WindowFunc::Sum;
    if (s == "avg") return WindowFunc::Avg;
    if (s == "count") return WindowFunc::Count;
    if (s == "min") return WindowFunc::Min;
    if (s == "max") return WindowFunc::Max;
    if (s == "pct_of_group") return WindowFunc::PctOfGroup;
    if (s == "running_sum") return WindowFunc::RunningSum;
    if (s == "lag") return WindowFunc::Lag;
    if (s == "lead") return WindowFunc::Lead;
    if (s == "first_value") return WindowFunc::FirstValue;
    if (s == "last_value") return WindowFunc::LastValue;
    if (s == "cumulative_pct") return WindowFunc::CumulativePct;
    if (s == "pct_change") return WindowFunc::PctChange;
    return WindowFunc::RowNumber;
}

std::string window_frame_to_str(WindowFrameMode f) {
    switch (f) {
        case WindowFrameMode::Auto: return "auto";
        case WindowFrameMode::UnboundedPrecedingToCurrent:
            return "unbounded_preceding_to_current";
        case WindowFrameMode::UnboundedPrecedingToUnboundedFollowing:
            return "unbounded_preceding_to_unbounded_following";
        case WindowFrameMode::SlidingRows:
            return "sliding_rows";
        case WindowFrameMode::RangeInterval:
            return "range_interval";
    }
    return "auto";
}

WindowFrameMode window_frame_from_str(std::string_view s) {
    if (s == "unbounded_preceding_to_current") {
        return WindowFrameMode::UnboundedPrecedingToCurrent;
    }
    if (s == "unbounded_preceding_to_unbounded_following") {
        return WindowFrameMode::UnboundedPrecedingToUnboundedFollowing;
    }
    if (s == "sliding_rows") {
        return WindowFrameMode::SlidingRows;
    }
    if (s == "range_interval") {
        return WindowFrameMode::RangeInterval;
    }
    return WindowFrameMode::Auto;
}

std::string agg_mode_to_str(AggregateMode m) {
    switch (m) {
        case AggregateMode::GroupBy: return "group_by";
        case AggregateMode::Pivot: return "pivot";
        case AggregateMode::Unpivot: return "unpivot";
    }
    return "group_by";
}

AggregateMode agg_mode_from_str(std::string_view s) {
    if (s == "pivot") return AggregateMode::Pivot;
    if (s == "unpivot") return AggregateMode::Unpivot;
    return AggregateMode::GroupBy;
}

std::string agg_func_to_str(AggFunc f) {
    switch (f) {
        case AggFunc::CountAll: return "count_all";
        case AggFunc::Count: return "count";
        case AggFunc::CountDistinct: return "count_distinct";
        case AggFunc::Sum: return "sum";
        case AggFunc::Avg: return "avg";
        case AggFunc::Median: return "median";
        case AggFunc::Min: return "min";
        case AggFunc::Max: return "max";
        case AggFunc::Stddev: return "stddev";
        case AggFunc::Quantile: return "quantile";
        case AggFunc::StringAgg: return "string_agg";
        case AggFunc::ArgMax: return "arg_max";
        case AggFunc::ArgMin: return "arg_min";
    }
    return "count_all";
}

AggFunc agg_func_from_str(std::string_view s) {
    if (s == "count") return AggFunc::Count;
    if (s == "count_distinct") return AggFunc::CountDistinct;
    if (s == "sum") return AggFunc::Sum;
    if (s == "avg") return AggFunc::Avg;
    if (s == "median") return AggFunc::Median;
    if (s == "min") return AggFunc::Min;
    if (s == "max") return AggFunc::Max;
    if (s == "stddev") return AggFunc::Stddev;
    if (s == "quantile") return AggFunc::Quantile;
    if (s == "string_agg") return AggFunc::StringAgg;
    if (s == "arg_max") return AggFunc::ArgMax;
    if (s == "arg_min") return AggFunc::ArgMin;
    return AggFunc::CountAll;
}

std::string grouping_mode_to_str(GroupingMode m) {
    switch (m) {
        case GroupingMode::Standard: return "standard";
        case GroupingMode::Rollup: return "rollup";
        case GroupingMode::Cube: return "cube";
        case GroupingMode::GroupingSets: return "grouping_sets";
    }
    return "standard";
}

GroupingMode grouping_mode_from_str(std::string_view s) {
    if (s == "rollup") return GroupingMode::Rollup;
    if (s == "cube") return GroupingMode::Cube;
    if (s == "grouping_sets") return GroupingMode::GroupingSets;
    return GroupingMode::Standard;
}

std::string join_type_to_str(JoinType t) {
    switch (t) {
        case JoinType::Inner: return "inner";
        case JoinType::Left: return "left";
        case JoinType::Right: return "right";
        case JoinType::Full: return "full";
        case JoinType::Semi: return "semi";
        case JoinType::Anti: return "anti";
        case JoinType::AsofLeft: return "asof_left";
        case JoinType::AsofInner: return "asof_inner";
    }
    return "left";
}

JoinType join_type_from_str(std::string_view s) {
    if (s == "inner") return JoinType::Inner;
    if (s == "right") return JoinType::Right;
    if (s == "full") return JoinType::Full;
    if (s == "semi") return JoinType::Semi;
    if (s == "anti") return JoinType::Anti;
    if (s == "asof_left") return JoinType::AsofLeft;
    if (s == "asof_inner") return JoinType::AsofInner;
    return JoinType::Left;
}

std::string join_op_to_str(JoinOp op) {
    switch (op) {
        case JoinOp::Eq: return "eq";
        case JoinOp::Neq: return "neq";
        case JoinOp::Gt: return "gt";
        case JoinOp::Gte: return "gte";
        case JoinOp::Lt: return "lt";
        case JoinOp::Lte: return "lte";
    }
    return "eq";
}

JoinOp join_op_from_str(std::string_view s) {
    if (s == "neq") return JoinOp::Neq;
    if (s == "gt") return JoinOp::Gt;
    if (s == "gte") return JoinOp::Gte;
    if (s == "lt") return JoinOp::Lt;
    if (s == "lte") return JoinOp::Lte;
    return JoinOp::Eq;
}

std::string set_op_to_str(SetOpType t) {
    switch (t) {
        case SetOpType::UnionAll: return "union_all";
        case SetOpType::UnionDistinct: return "union_distinct";
        case SetOpType::Intersect: return "intersect";
        case SetOpType::Except: return "except";
    }
    return "union_all";
}

SetOpType set_op_from_str(std::string_view s) {
    if (s == "union_distinct") return SetOpType::UnionDistinct;
    if (s == "intersect") return SetOpType::Intersect;
    if (s == "except") return SetOpType::Except;
    return SetOpType::UnionAll;
}

std::string chart_type_to_str(ChartType t) {
    switch (t) {
        case ChartType::Bar: return "bar";
        case ChartType::Line: return "line";
        case ChartType::Scatter: return "scatter";
        case ChartType::Boxplot: return "boxplot";
    }
    return "bar";
}

ChartType chart_type_from_str(std::string_view s) {
    if (s == "line") return ChartType::Line;
    if (s == "scatter") return ChartType::Scatter;
    if (s == "boxplot") return ChartType::Boxplot;
    return ChartType::Bar;
}

// ============================================================================
// 基础辅助序列化 / 反序列化
// ============================================================================

Json str_vec_to_json(const std::vector<std::string>& v) {
    Json arr = Json::array();
    for (const auto& s : v) arr.push_back(Json(s));
    return arr;
}

std::vector<std::string> str_vec_from_json(const Json& j) {
    std::vector<std::string> out;
    if (!j.is_array()) return out;
    for (const auto& item : j.as_array()) {
        out.push_back(item.as_string());
    }
    return out;
}

Json sort_specs_to_json(const std::vector<SortSpec>& specs) {
    Json arr = Json::array();
    for (const auto& s : specs) {
        Json o = Json::object();
        o.set("column", s.column);
        o.set("ascending", s.ascending);
        o.set("nulls_first", s.nulls_first);
        arr.push_back(std::move(o));
    }
    return arr;
}

std::vector<SortSpec> sort_specs_from_json(const Json& j) {
    std::vector<SortSpec> out;
    if (!j.is_array()) return out;
    for (const auto& o : j.as_array()) {
        if (!o.is_object()) continue;
        SortSpec s;
        s.column = o.at_or_null("column").as_string();
        s.ascending = o.at_or_null("ascending").as_bool(true);
        s.nulls_first = o.at_or_null("nulls_first").as_bool(false);
        out.push_back(std::move(s));
    }
    return out;
}

Json filter_node_to_json(const FilterNode& n) {
    Json o = Json::object();
    if (n.is_group) {
        o.set("node_type", "group");
        o.set("logic", n.logic == LogicOp::Or ? "OR" : "AND");
        o.set("negate", n.negate);
        Json ch = Json::array();
        for (const auto& c : n.children) {
            ch.push_back(filter_node_to_json(c));
        }
        o.set("children", std::move(ch));
    } else {
        o.set("node_type", "condition");
        o.set("column", n.column);
        o.set("op", filter_op_to_str(n.op));
        o.set("compare_to_column", n.compare_to_column);
        o.set("value", n.value);
        o.set("value2", n.value2);
        o.set("values", str_vec_to_json(n.values));
        o.set("value_type", n.value_type);
        o.set("case_sensitive", n.case_sensitive);
    }
    return o;
}

FilterNode filter_node_from_json(const Json& j) {
    if (!j.is_object()) {
        return FilterNode::make_group(LogicOp::And, false);
    }
    std::string nt = j.at_or_null("node_type").as_string();
    if (nt == "group" || j.contains("children")) {
        FilterNode n = FilterNode::make_group(
            j.at_or_null("logic").as_string("AND") == "OR" ? LogicOp::Or : LogicOp::And,
            j.at_or_null("negate").as_bool(false));
        const auto& ch = j.at_or_null("children");
        if (ch.is_array()) {
            for (const auto& item : ch.as_array()) {
                n.children.push_back(filter_node_from_json(item));
            }
        }
        return n;
    }
    FilterNode n;
    n.is_group = false;
    n.column = j.at_or_null("column").as_string();
    n.op = filter_op_from_str(j.at_or_null("op").as_string("eq"));
    n.compare_to_column = j.at_or_null("compare_to_column").as_bool(false);
    n.value = j.at_or_null("value").as_string();
    n.value2 = j.at_or_null("value2").as_string();
    n.values = str_vec_from_json(j.at_or_null("values"));
    n.value_type = j.at_or_null("value_type").as_string("text");
    n.case_sensitive = j.at_or_null("case_sensitive").as_bool(false);
    return n;
}

Json pipeline_to_json_internal(const PipelineDef& p) {
    Json root = Json::object();
    root.set("version", p.version);
    root.set("source_relation", p.source_relation);
    Json steps = Json::array();

    for (const auto& st : p.steps) {
        Json s = Json::object();
        s.set("id", st.id);
        s.set("kind", step_kind_to_str(st.kind));
        s.set("label", st.label);
        s.set("enabled", st.enabled);

        Json spec = Json::object();
        if (const auto* co = std::get_if<ColumnOpsSpec>(&st.spec)) {
            spec.set("selected_columns", str_vec_to_json(co->selected_columns));
            spec.set("hidden_columns", str_vec_to_json(co->hidden_columns));
            Json acts = Json::array();
            for (const auto& a : co->actions) {
                Json ao = Json::object();
                ao.set("op", col_action_to_str(a.op));
                ao.set("column", a.column);
                ao.set("new_name", a.new_name);
                ao.set("target_type", a.target_type);
                ao.set("safe_try_cast", a.safe_try_cast);
                ao.set("clean_numeric", a.clean_numeric);
                ao.set("parse_format", a.parse_format);
                ao.set("fill_value", a.fill_value);
                ao.set("value_type", a.value_type);
                ao.set("trim_mode", a.trim_mode);
                ao.set("pattern", a.pattern);
                ao.set("replacement", a.replacement);
                ao.set("global", a.regex_global);
                ao.set("delimiter", a.delimiter);
                Json parts = Json::array();
                for (const auto& pt : a.parts) {
                    Json po = Json::object();
                    po.set("index", pt.index);
                    po.set("output_column", pt.output_column);
                    parts.push_back(std::move(po));
                }
                ao.set("parts", std::move(parts));
                ao.set("json_path", a.json_path);
                ao.set("json_extract_as_string", a.json_extract_as_string);
                ao.set("output_column", a.output_column);
                ao.set("date_trunc_unit", a.date_trunc_unit);
                ao.set("fallback_column", a.fallback_column);
                acts.push_back(std::move(ao));
            }
            spec.set("actions", std::move(acts));
        } else if (const auto* flt = std::get_if<FilterSpec>(&st.spec)) {
            spec.set("root", filter_node_to_json(flt->root));
        } else if (const auto* cw = std::get_if<ComputeWindowSpec>(&st.spec)) {
            Json items = Json::array();
            for (const auto& it : cw->items) {
                Json io = Json::object();
                io.set("output_column", it.output_column);
                io.set("overwrite", it.overwrite);
                io.set("mode", compute_mode_to_str(it.mode));
                io.set("expression", it.expression);
                Json branches = Json::array();
                for (const auto& br : it.case_branches) {
                    Json bo = Json::object();
                    bo.set("when", filter_node_to_json(br.when));
                    bo.set("then_expr", br.then_expr);
                    branches.push_back(std::move(bo));
                }
                io.set("case_branches", std::move(branches));
                io.set("else_expr", it.else_expr);
                io.set("window_func", window_func_to_str(it.window_func));
                io.set("target_column", it.target_column);
                io.set("partition_by", str_vec_to_json(it.partition_by));
                io.set("order_by", sort_specs_to_json(it.order_by));
                io.set("ntile_n", it.ntile_n);
                io.set("offset", it.offset);
                io.set("default_expr", it.default_expr);
                io.set("frame", window_frame_to_str(it.frame));
                io.set("frame_preceding", it.frame_preceding);
                io.set("frame_following", it.frame_following);
                io.set("range_preceding_value", it.range_preceding_value);
                io.set("range_following_value", it.range_following_value);
                io.set("range_unit", it.range_unit);
                items.push_back(std::move(io));
            }
            spec.set("items", std::move(items));
        } else if (const auto* ap = std::get_if<AggregatePivotSpec>(&st.spec)) {
            spec.set("mode", agg_mode_to_str(ap->mode));
            spec.set("group_by", str_vec_to_json(ap->group_by));
            const GroupingMode eff_gm =
                (ap->grouping_mode == GroupingMode::Standard && ap->rollup)
                    ? GroupingMode::Rollup
                    : ap->grouping_mode;
            spec.set("rollup", ap->rollup || eff_gm == GroupingMode::Rollup);
            spec.set("grouping_mode", grouping_mode_to_str(eff_gm));
            Json gsets = Json::array();
            for (const auto& gs : ap->grouping_sets) {
                gsets.push_back(str_vec_to_json(gs));
            }
            spec.set("grouping_sets", std::move(gsets));
            auto serialize_agg = [](const AggSpec& ag) {
                Json ao = Json::object();
                ao.set("func", agg_func_to_str(ag.func));
                ao.set("column", ag.column);
                ao.set("alias", ag.alias);
                ao.set("quantile", ag.quantile);
                ao.set("separator", ag.separator);
                ao.set("distinct", ag.distinct);
                ao.set("order_column", ag.order_column);
                if (ag.filter.has_value()) {
                    ao.set("filter", filter_node_to_json(*ag.filter));
                }
                return ao;
            };
            Json aggs = Json::array();
            for (const auto& ag : ap->aggregations) {
                aggs.push_back(serialize_agg(ag));
            }
            spec.set("aggregations", std::move(aggs));
            if (ap->having.has_value()) {
                spec.set("having", filter_node_to_json(*ap->having));
            } else {
                spec.set("having", Json(nullptr));
            }
            Json piv = Json::object();
            piv.set("row_keys", str_vec_to_json(ap->pivot.row_keys));
            piv.set("pivot_column", ap->pivot.pivot_column);
            piv.set("value_column", ap->pivot.value_column);
            piv.set("agg_func", agg_func_to_str(ap->pivot.agg_func));
            piv.set("in_values", str_vec_to_json(ap->pivot.in_values));
            Json piv_aggs = Json::array();
            for (const auto& ag : ap->pivot.aggregations) {
                piv_aggs.push_back(serialize_agg(ag));
            }
            piv.set("aggregations", std::move(piv_aggs));
            spec.set("pivot", std::move(piv));

            Json unp = Json::object();
            unp.set("unpivot_columns", str_vec_to_json(ap->unpivot.unpivot_columns));
            unp.set("name_column", ap->unpivot.name_column);
            unp.set("value_column", ap->unpivot.value_column);
            unp.set("include_nulls", ap->unpivot.include_nulls);
            spec.set("unpivot", std::move(unp));
        } else if (const auto* js = std::get_if<JoinSetOpSpec>(&st.spec)) {
            spec.set("mode", js->mode == JoinSetMode::SetOp ? "set_op" : "join");
            spec.set("right_source", js->right_source);
            spec.set("join_type", join_type_to_str(js->join_type));
            Json ks = Json::array();
            for (const auto& k : js->keys) {
                Json ko = Json::object();
                ko.set("left_column", k.left_column);
                ko.set("right_column", k.right_column);
                ko.set("null_safe", k.null_safe);
                ko.set("op", join_op_to_str(k.op));
                ks.push_back(std::move(ko));
            }
            spec.set("keys", std::move(ks));
            spec.set("right_prefix", js->right_prefix);
            spec.set("select_right_columns", str_vec_to_json(js->select_right_columns));
            spec.set("set_op", set_op_to_str(js->set_op));
            spec.set("by_name", js->by_name);
        } else if (const auto* ds = std::get_if<DedupeSampleSpec>(&st.spec)) {
            std::string mode_s = "deduplicate";
            if (ds->mode == DedupeSampleMode::FindDuplicates) mode_s = "find_duplicates";
            else if (ds->mode == DedupeSampleMode::Sample) mode_s = "sample";
            spec.set("mode", mode_s);
            spec.set("key_columns", str_vec_to_json(ds->key_columns));
            spec.set("keep", ds->keep == KeepWhich::Last ? "last" : "first");
            spec.set("order_by", sort_specs_to_json(ds->order_by));
            spec.set("dup_output_mode",
                     ds->dup_output_mode == DupOutputMode::FlagAll ? "flag_all" : "isolate_only");
            spec.set("min_dup_count", ds->min_dup_count);
            std::string sm = "random";
            if (ds->sample_method == SampleMethod::Systematic) sm = "systematic";
            else if (ds->sample_method == SampleMethod::Stratified) sm = "stratified";
            spec.set("sample_method", sm);
            spec.set("sample_size_mode",
                     ds->sample_size_mode == SampleSizeMode::Percent ? "percent" : "count");
            spec.set("sample_value", ds->sample_value);
            spec.set("seed", ds->seed);
            spec.set("stratify_columns", str_vec_to_json(ds->stratify_columns));
        } else if (const auto* ss = std::get_if<SortSliceSpec>(&st.spec)) {
            spec.set("sort_keys", sort_specs_to_json(ss->sort_keys));
            std::string sm = "none";
            if (ss->slice_mode == SliceMode::LimitOffset) sm = "limit_offset";
            else if (ss->slice_mode == SliceMode::TopN) sm = "top_n";
            else if (ss->slice_mode == SliceMode::BottomN) sm = "bottom_n";
            spec.set("slice_mode", sm);
            spec.set("limit", ss->limit);
            spec.set("offset", ss->offset);
            spec.set("rank_column", ss->rank_column);
            spec.set("partition_by", str_vec_to_json(ss->partition_by));
        } else if (const auto* rs = std::get_if<RawSqlSpec>(&st.spec)) {
            spec.set("sql", rs->sql);
        }

        s.set("spec", std::move(spec));
        steps.push_back(std::move(s));
    }

    root.set("steps", std::move(steps));
    return root;
}

PipelineDef pipeline_from_json_internal(const Json& j) {
    PipelineDef p;
    if (!j.is_object()) return p;
    p.version = static_cast<int32_t>(j.at_or_null("version").as_int(1));
    p.source_relation = j.at_or_null("source_relation").as_string();
    const auto& steps = j.at_or_null("steps");
    if (!steps.is_array()) return p;

    for (const auto& s : steps.as_array()) {
        if (!s.is_object()) continue;
        PipelineStep st;
        st.id = s.at_or_null("id").as_string();
        st.kind = step_kind_from_str(s.at_or_null("kind").as_string("filter"));
        st.label = s.at_or_null("label").as_string();
        st.enabled = s.at_or_null("enabled").as_bool(true);
        const auto& sp = s.at_or_null("spec");

        switch (st.kind) {
            case StepKind::ColumnOps: {
                ColumnOpsSpec co;
                co.selected_columns = str_vec_from_json(sp.at_or_null("selected_columns"));
                co.hidden_columns = str_vec_from_json(sp.at_or_null("hidden_columns"));
                const auto& acts = sp.at_or_null("actions");
                if (acts.is_array()) {
                    for (const auto& ao : acts.as_array()) {
                        ColumnAction a;
                        a.op = col_action_from_str(ao.at_or_null("op").as_string("rename"));
                        a.column = ao.at_or_null("column").as_string();
                        a.new_name = ao.at_or_null("new_name").as_string();
                        a.target_type = ao.at_or_null("target_type").as_string();
                        a.safe_try_cast = ao.at_or_null("safe_try_cast").as_bool(true);
                        a.clean_numeric = ao.at_or_null("clean_numeric").as_bool(false);
                        a.parse_format = ao.at_or_null("parse_format").as_string();
                        a.fill_value = ao.at_or_null("fill_value").as_string();
                        a.value_type = ao.at_or_null("value_type").as_string("text");
                        a.trim_mode = ao.at_or_null("trim_mode").as_string("both");
                        a.pattern = ao.at_or_null("pattern").as_string();
                        a.replacement = ao.at_or_null("replacement").as_string();
                        a.regex_global = ao.at_or_null("global").as_bool(true);
                        a.delimiter = ao.at_or_null("delimiter").as_string();
                        const auto& pts = ao.at_or_null("parts");
                        if (pts.is_array()) {
                            for (const auto& po : pts.as_array()) {
                                SplitPartSpec ps;
                                ps.index = static_cast<int32_t>(po.at_or_null("index").as_int(1));
                                ps.output_column = po.at_or_null("output_column").as_string();
                                a.parts.push_back(std::move(ps));
                            }
                        }
                        a.json_path = ao.at_or_null("json_path").as_string();
                        a.json_extract_as_string = ao.at_or_null("json_extract_as_string").as_bool(true);
                        a.output_column = ao.at_or_null("output_column").as_string();
                        a.date_trunc_unit = ao.at_or_null("date_trunc_unit").as_string("day");
                        a.fallback_column = ao.at_or_null("fallback_column").as_string();
                        co.actions.push_back(std::move(a));
                    }
                }
                st.spec = std::move(co);
                break;
            }
            case StepKind::Filter: {
                FilterSpec flt;
                flt.root = filter_node_from_json(sp.at_or_null("root"));
                st.spec = std::move(flt);
                break;
            }
            case StepKind::ComputeWindow: {
                ComputeWindowSpec cw;
                const auto& items = sp.at_or_null("items");
                if (items.is_array()) {
                    for (const auto& io : items.as_array()) {
                        ComputeItem it;
                        it.output_column = io.at_or_null("output_column").as_string();
                        it.overwrite = io.at_or_null("overwrite").as_bool(false);
                        it.mode = compute_mode_from_str(io.at_or_null("mode").as_string("expression"));
                        it.expression = io.at_or_null("expression").as_string();
                        const auto& brs = io.at_or_null("case_branches");
                        if (brs.is_array()) {
                            for (const auto& bo : brs.as_array()) {
                                CaseWhenBranch br;
                                br.when = filter_node_from_json(bo.at_or_null("when"));
                                br.then_expr = bo.at_or_null("then_expr").as_string();
                                it.case_branches.push_back(std::move(br));
                            }
                        }
                        it.else_expr = io.at_or_null("else_expr").as_string("NULL");
                        it.window_func =
                            window_func_from_str(io.at_or_null("window_func").as_string("row_number"));
                        it.target_column = io.at_or_null("target_column").as_string();
                        it.partition_by = str_vec_from_json(io.at_or_null("partition_by"));
                        it.order_by = sort_specs_from_json(io.at_or_null("order_by"));
                        it.ntile_n = static_cast<int32_t>(io.at_or_null("ntile_n").as_int(4));
                        it.offset = static_cast<int32_t>(io.at_or_null("offset").as_int(1));
                        it.default_expr = io.at_or_null("default_expr").as_string();
                        it.frame = window_frame_from_str(io.at_or_null("frame").as_string("auto"));
                        it.frame_preceding = static_cast<int32_t>(io.at_or_null("frame_preceding").as_int(6));
                        it.frame_following = static_cast<int32_t>(io.at_or_null("frame_following").as_int(0));
                        it.range_preceding_value =
                            static_cast<int32_t>(io.at_or_null("range_preceding_value").as_int(7));
                        it.range_following_value =
                            static_cast<int32_t>(io.at_or_null("range_following_value").as_int(0));
                        it.range_unit = io.at_or_null("range_unit").as_string("DAY");
                        cw.items.push_back(std::move(it));
                    }
                }
                st.spec = std::move(cw);
                break;
            }
            case StepKind::AggregatePivot: {
                AggregatePivotSpec ap;
                ap.mode = agg_mode_from_str(sp.at_or_null("mode").as_string("group_by"));
                ap.group_by = str_vec_from_json(sp.at_or_null("group_by"));
                ap.rollup = sp.at_or_null("rollup").as_bool(false);
                if (sp.contains("grouping_mode")) {
                    ap.grouping_mode =
                        grouping_mode_from_str(sp.at_or_null("grouping_mode").as_string("standard"));
                } else if (ap.rollup) {
                    ap.grouping_mode = GroupingMode::Rollup;
                }
                if (ap.grouping_mode == GroupingMode::Rollup) {
                    ap.rollup = true;
                }
                const auto& gsets = sp.at_or_null("grouping_sets");
                if (gsets.is_array()) {
                    for (const auto& gs : gsets.as_array()) {
                        ap.grouping_sets.push_back(str_vec_from_json(gs));
                    }
                }
                auto parse_agg = [](const Json& ao) {
                    AggSpec ag;
                    ag.func = agg_func_from_str(ao.at_or_null("func").as_string("count_all"));
                    ag.column = ao.at_or_null("column").as_string();
                    ag.alias = ao.at_or_null("alias").as_string();
                    ag.quantile = ao.at_or_null("quantile").as_double(0.95);
                    ag.separator = ao.at_or_null("separator").as_string(",");
                    ag.distinct = ao.at_or_null("distinct").as_bool(false);
                    ag.order_column = ao.at_or_null("order_column").as_string();
                    const auto& flt = ao.at_or_null("filter");
                    if (flt.is_object()) {
                        ag.filter = filter_node_from_json(flt);
                    }
                    return ag;
                };
                const auto& aggs = sp.at_or_null("aggregations");
                if (aggs.is_array()) {
                    for (const auto& ao : aggs.as_array()) {
                        ap.aggregations.push_back(parse_agg(ao));
                    }
                }
                const auto& hav = sp.at_or_null("having");
                if (hav.is_object()) {
                    ap.having = filter_node_from_json(hav);
                }
                const auto& piv = sp.at_or_null("pivot");
                if (piv.is_object()) {
                    ap.pivot.row_keys = str_vec_from_json(piv.at_or_null("row_keys"));
                    ap.pivot.pivot_column = piv.at_or_null("pivot_column").as_string();
                    ap.pivot.value_column = piv.at_or_null("value_column").as_string();
                    ap.pivot.agg_func = agg_func_from_str(piv.at_or_null("agg_func").as_string("sum"));
                    ap.pivot.in_values = str_vec_from_json(piv.at_or_null("in_values"));
                    const auto& paggs = piv.at_or_null("aggregations");
                    if (paggs.is_array()) {
                        for (const auto& ao : paggs.as_array()) {
                            ap.pivot.aggregations.push_back(parse_agg(ao));
                        }
                    }
                }
                const auto& unp = sp.at_or_null("unpivot");
                if (unp.is_object()) {
                    ap.unpivot.unpivot_columns = str_vec_from_json(unp.at_or_null("unpivot_columns"));
                    ap.unpivot.name_column = unp.at_or_null("name_column").as_string("指标名称");
                    ap.unpivot.value_column = unp.at_or_null("value_column").as_string("指标值");
                    ap.unpivot.include_nulls = unp.at_or_null("include_nulls").as_bool(false);
                }
                st.spec = std::move(ap);
                break;
            }
            case StepKind::JoinSetOp: {
                JoinSetOpSpec js;
                js.mode = sp.at_or_null("mode").as_string("join") == "set_op"
                              ? JoinSetMode::SetOp
                              : JoinSetMode::Join;
                js.right_source = sp.at_or_null("right_source").as_string();
                js.join_type = join_type_from_str(sp.at_or_null("join_type").as_string("left"));
                const auto& ks = sp.at_or_null("keys");
                if (ks.is_array()) {
                    for (const auto& ko : ks.as_array()) {
                        JoinKeyPair kp;
                        kp.left_column = ko.at_or_null("left_column").as_string();
                        kp.right_column = ko.at_or_null("right_column").as_string();
                        kp.null_safe = ko.at_or_null("null_safe").as_bool(false);
                        kp.op = join_op_from_str(ko.at_or_null("op").as_string("eq"));
                        js.keys.push_back(std::move(kp));
                    }
                }
                js.right_prefix = sp.at_or_null("right_prefix").as_string("右_");
                js.select_right_columns = str_vec_from_json(sp.at_or_null("select_right_columns"));
                js.set_op = set_op_from_str(sp.at_or_null("set_op").as_string("union_all"));
                js.by_name = sp.at_or_null("by_name").as_bool(true);
                st.spec = std::move(js);
                break;
            }
            case StepKind::DedupeSample: {
                DedupeSampleSpec ds;
                std::string m = sp.at_or_null("mode").as_string("deduplicate");
                if (m == "find_duplicates") ds.mode = DedupeSampleMode::FindDuplicates;
                else if (m == "sample") ds.mode = DedupeSampleMode::Sample;
                else ds.mode = DedupeSampleMode::Deduplicate;
                ds.key_columns = str_vec_from_json(sp.at_or_null("key_columns"));
                ds.keep = sp.at_or_null("keep").as_string("first") == "last"
                              ? KeepWhich::Last
                              : KeepWhich::First;
                ds.order_by = sort_specs_from_json(sp.at_or_null("order_by"));
                ds.dup_output_mode = sp.at_or_null("dup_output_mode").as_string("isolate_only") == "flag_all"
                                         ? DupOutputMode::FlagAll
                                         : DupOutputMode::IsolateOnly;
                ds.min_dup_count = static_cast<int32_t>(sp.at_or_null("min_dup_count").as_int(2));
                std::string sm = sp.at_or_null("sample_method").as_string("random");
                if (sm == "systematic") ds.sample_method = SampleMethod::Systematic;
                else if (sm == "stratified") ds.sample_method = SampleMethod::Stratified;
                else ds.sample_method = SampleMethod::Random;
                ds.sample_size_mode = sp.at_or_null("sample_size_mode").as_string("count") == "percent"
                                          ? SampleSizeMode::Percent
                                          : SampleSizeMode::Count;
                ds.sample_value = sp.at_or_null("sample_value").as_double(100.0);
                ds.seed = sp.at_or_null("seed").as_int(42);
                ds.stratify_columns = str_vec_from_json(sp.at_or_null("stratify_columns"));
                st.spec = std::move(ds);
                break;
            }
            case StepKind::SortSlice: {
                SortSliceSpec ss;
                ss.sort_keys = sort_specs_from_json(sp.at_or_null("sort_keys"));
                std::string sm = sp.at_or_null("slice_mode").as_string("none");
                if (sm == "limit_offset") ss.slice_mode = SliceMode::LimitOffset;
                else if (sm == "top_n") ss.slice_mode = SliceMode::TopN;
                else if (sm == "bottom_n") ss.slice_mode = SliceMode::BottomN;
                else ss.slice_mode = SliceMode::None;
                ss.limit = sp.at_or_null("limit").as_int(100);
                ss.offset = sp.at_or_null("offset").as_int(0);
                ss.rank_column = sp.at_or_null("rank_column").as_string();
                ss.partition_by = str_vec_from_json(sp.at_or_null("partition_by"));
                st.spec = std::move(ss);
                break;
            }
            case StepKind::RawSql: {
                RawSqlSpec rs;
                rs.sql = sp.at_or_null("sql").as_string();
                st.spec = std::move(rs);
                break;
            }
        }
        p.steps.push_back(std::move(st));
    }
    return p;
}

Json drill_state_to_json_internal(const DrillState& d) {
    Json o = Json::object();
    o.set("active", d.active);
    o.set("hierarchy_id", d.hierarchy_id);
    o.set("current_level", d.current_level);
    Json pf = Json::array();
    for (const auto& f : d.path_filters) {
        Json fo = Json::object();
        fo.set("level_index", f.level_index);
        fo.set("label", f.label);
        fo.set("value", f.value);
        fo.set("is_null", f.is_null);
        pf.push_back(std::move(fo));
    }
    o.set("path_filters", std::move(pf));
    return o;
}

DrillState drill_state_from_json_internal(const Json& j) {
    DrillState d;
    if (!j.is_object()) return d;
    d.active = j.at_or_null("active").as_bool(false);
    d.hierarchy_id = j.at_or_null("hierarchy_id").as_string();
    d.current_level = static_cast<int32_t>(j.at_or_null("current_level").as_int(0));
    const auto& pf = j.at_or_null("path_filters");
    if (pf.is_array()) {
        for (const auto& fo : pf.as_array()) {
            DrillPathFilter f;
            f.level_index = static_cast<int32_t>(fo.at_or_null("level_index").as_int(0));
            f.label = fo.at_or_null("label").as_string();
            f.value = fo.at_or_null("value").as_string();
            f.is_null = fo.at_or_null("is_null").as_bool(false);
            d.path_filters.push_back(std::move(f));
        }
    }
    return d;
}

Json view_state_to_json_internal(const SheetViewState& v) {
    Json o = Json::object();
    o.set("frozen_columns", v.frozen_columns);
    o.set("active_preview_step", v.active_preview_step);
    o.set("show_chart", v.show_chart);
    Json c = Json::object();
    c.set("type", chart_type_to_str(v.chart.type));
    c.set("x_column", v.chart.x_column);
    c.set("y_column", v.chart.y_column);
    c.set("group_column", v.chart.group_column);
    c.set("title", v.chart.title);
    o.set("chart", std::move(c));
    return o;
}

SheetViewState view_state_from_json_internal(const Json& j) {
    SheetViewState v;
    if (!j.is_object()) return v;
    v.frozen_columns = static_cast<int32_t>(j.at_or_null("frozen_columns").as_int(0));
    v.active_preview_step = static_cast<int32_t>(j.at_or_null("active_preview_step").as_int(-1));
    v.show_chart = j.at_or_null("show_chart").as_bool(false);
    const auto& c = j.at_or_null("chart");
    if (c.is_object()) {
        v.chart.type = chart_type_from_str(c.at_or_null("type").as_string("bar"));
        v.chart.x_column = c.at_or_null("x_column").as_string();
        v.chart.y_column = c.at_or_null("y_column").as_string();
        v.chart.group_column = c.at_or_null("group_column").as_string();
        v.chart.title = c.at_or_null("title").as_string();
    }
    return v;
}

Json hierarchy_to_json_internal(const DimensionHierarchy& h) {
    Json o = Json::object();
    o.set("id", h.id);
    o.set("name", h.name);
    o.set("source_relation", h.source_relation);
    o.set("kind", h.kind == HierarchyKind::DatePart ? "date_part" : "column_path");
    o.set("date_column", h.date_column);
    Json lvls = Json::array();
    for (const auto& l : h.levels) {
        Json lo = Json::object();
        lo.set("label", l.label);
        lo.set("column", l.column);
        lo.set("date_part", l.date_part);
        lvls.push_back(std::move(lo));
    }
    o.set("levels", std::move(lvls));
    return o;
}

DimensionHierarchy hierarchy_from_json_internal(const Json& j) {
    DimensionHierarchy h;
    if (!j.is_object()) return h;
    h.id = j.at_or_null("id").as_string();
    h.name = j.at_or_null("name").as_string();
    h.source_relation = j.at_or_null("source_relation").as_string();
    h.kind = j.at_or_null("kind").as_string("column_path") == "date_part"
                 ? HierarchyKind::DatePart
                 : HierarchyKind::ColumnPath;
    h.date_column = j.at_or_null("date_column").as_string();
    const auto& lvls = j.at_or_null("levels");
    if (lvls.is_array()) {
        for (const auto& lo : lvls.as_array()) {
            HierarchyLevel l;
            l.label = lo.at_or_null("label").as_string();
            l.column = lo.at_or_null("column").as_string();
            l.date_part = lo.at_or_null("date_part").as_string();
            h.levels.push_back(std::move(l));
        }
    }
    return h;
}

Json sql_params_to_json_internal(const std::vector<SqlParamDef>& params) {
    Json arr = Json::array();
    for (const auto& p : params) {
        Json o = Json::object();
        o.set("name", p.name);
        o.set("type", p.value_type);
        o.set("value", p.value);
        arr.push_back(std::move(o));
    }
    return arr;
}

std::vector<SqlParamDef> sql_params_from_json_internal(const Json& j) {
    std::vector<SqlParamDef> out;
    if (!j.is_array()) return out;
    for (const auto& o : j.as_array()) {
        if (!o.is_object()) continue;
        SqlParamDef p;
        p.name = o.at_or_null("name").as_string();
        p.value_type = o.at_or_null("type").as_string("text");
        p.value = o.at_or_null("value").as_string();
        out.push_back(std::move(p));
    }
    return out;
}

Result<void> exec_simple(duckdb::Connection& conn, const std::string& sql) {
    auto res = conn.Query(sql);
    if (!res) {
        return Error::make(ErrorCode::InternalError, "数据库执行未返回结果");
    }
    if (res->HasError()) {
        return translate_duckdb_error(res->GetError());
    }
    return Result<void>::ok();
}

Result<void> exec_prepared(duckdb::PreparedStatement& stmt, duckdb::vector<duckdb::Value>& vals) {
    auto res = stmt.Execute(vals);
    if (!res) {
        return Error::make(ErrorCode::InternalError, "预编译语句执行未返回结果");
    }
    if (res->HasError()) {
        return translate_duckdb_error(res->GetError());
    }
    return Result<void>::ok();
}

std::unordered_set<std::string> list_existing_aurry_tables(duckdb::Connection& conn) {
    std::unordered_set<std::string> tables;
    auto res = conn.Query(
        "SELECT table_name FROM duckdb_tables() "
        "WHERE database_name = current_database() AND NOT internal AND NOT temporary "
        "AND table_name LIKE '\\_aurry\\_%' ESCAPE '\\'");
    if (!res || res->HasError()) {
        return tables;
    }
    while (auto chunk = res->Fetch()) {
        for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
            tables.insert(chunk->GetValue(0, r).ToString());
        }
    }
    return tables;
}

bool sql_looks_like_external_view(std::string_view sql) {
    std::string low;
    low.reserve(sql.size());
    for (unsigned char c : sql) {
        low.push_back(static_cast<char>(std::tolower(c)));
    }
    return low.find("read_csv") != std::string::npos ||
           low.find("read_parquet") != std::string::npos ||
           low.find("read_json") != std::string::npos ||
           low.find("parquet_scan") != std::string::npos ||
           low.find("csv_scan") != std::string::npos;
}

LogicalCategory classify_duckdb_type_name(std::string_view raw) noexcept {
    std::string up;
    up.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == '(') break;
        if (!std::isspace(c)) up.push_back(static_cast<char>(std::toupper(c)));
    }
    if (up == "VARCHAR" || up == "TEXT" || up == "STRING" || up == "CHAR" ||
        up == "UUID" || up == "ENUM") {
        return LogicalCategory::Text;
    }
    if (up == "TINYINT" || up == "SMALLINT" || up == "INTEGER" || up == "INT" ||
        up == "BIGINT" || up == "UTINYINT" || up == "USMALLINT" || up == "UINTEGER" ||
        up == "UBIGINT" || up == "HUGEINT" || up == "UHUGEINT" || up == "BIGNUM") {
        return LogicalCategory::Integer;
    }
    if (up == "DECIMAL" || up == "NUMERIC") {
        return LogicalCategory::Decimal;
    }
    if (up == "FLOAT" || up == "DOUBLE" || up == "REAL") {
        return LogicalCategory::Float;
    }
    if (up == "BOOLEAN" || up == "BOOL") {
        return LogicalCategory::Boolean;
    }
    if (up == "DATE") {
        return LogicalCategory::Date;
    }
    if (up.rfind("TIMESTAMP", 0) == 0 || up.rfind("TIME", 0) == 0) {
        return LogicalCategory::Timestamp;
    }
    if (up == "BLOB" || up == "BYTEA" || up == "BIT") {
        return LogicalCategory::Blob;
    }
    return LogicalCategory::Other;
}

std::string sanitize_explain_text(std::string text, const std::string& current_db) {
    auto is_ident_char = [](unsigned char c) noexcept {
        return std::isalnum(c) || c == '_' || c >= 0x80;
    };
    auto is_ident_start = [](unsigned char c) noexcept {
        return std::isalpha(c) || c == '_' || c == '"' || c >= 0x80;
    };
    auto is_boundary_before = [&](size_t pos) noexcept {
        if (pos == 0) return true;
        const unsigned char prev = static_cast<unsigned char>(text[pos - 1]);
        if (is_ident_char(prev)) return false;
        if (prev == '/' || prev == '\\' || prev == '.') return false;
        return true;
    };
    auto is_common_file_or_domain_ext = [](std::string_view token) noexcept {
        static constexpr std::string_view kExts[] = {
            "parquet", "csv", "tsv", "json", "jsonl", "ndjson",
            "xlsx", "xls", "db", "duckdb", "aurrydb", "sqlite",
            "txt", "gz", "zst", "zip", "com", "org", "net", "io",
        };
        std::string lower;
        lower.reserve(token.size());
        for (char c : token) {
            lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        for (std::string_view ext : kExts) {
            if (lower == ext) return true;
        }
        return false;
    };

    struct PrefixRule {
        std::string prefix;
        bool check_filename_ext;
    };
    std::vector<PrefixRule> rules;
    if (!current_db.empty()) {
        rules.push_back({"\"" + current_db + "\".\"main\".", false});
        rules.push_back({"\"" + current_db + "\".main.", false});
        rules.push_back({current_db + ".main.", false});
    }
    rules.push_back({"\"memory\".\"main\".", false});
    rules.push_back({"\"memory\".main.", false});
    rules.push_back({"memory.main.", false});
    rules.push_back({"\"main\".", false});
    rules.push_back({"main.", true});

    std::string out;
    out.reserve(text.size());
    bool in_single_quote = false;
    size_t i = 0;
    while (i < text.size()) {
        const char ch = text[i];
        if (in_single_quote) {
            out.push_back(ch);
            if (ch == '\'') {
                if (i + 1 < text.size() && text[i + 1] == '\'') {
                    out.push_back(text[i + 1]);
                    i += 2;
                    continue;
                }
                in_single_quote = false;
            }
            ++i;
            continue;
        }
        if (ch == '\'') {
            in_single_quote = true;
            out.push_back(ch);
            ++i;
            continue;
        }

        bool stripped = false;
        if (is_boundary_before(i)) {
            const std::string_view rest(text.data() + i, text.size() - i);
            for (const auto& rule : rules) {
                if (rest.starts_with(rule.prefix)) {
                    const size_t after = i + rule.prefix.size();
                    if (after < text.size() &&
                        is_ident_start(static_cast<unsigned char>(text[after]))) {
                        bool skip = false;
                        if (rule.check_filename_ext && text[after] != '"') {
                            size_t tok_end = after;
                            while (tok_end < text.size() &&
                                   is_ident_char(static_cast<unsigned char>(text[tok_end]))) {
                                ++tok_end;
                            }
                            const std::string_view next_tok(text.data() + after, tok_end - after);
                            const bool followed_by_dot =
                                (tok_end < text.size() && text[tok_end] == '.');
                            if (!followed_by_dot && is_common_file_or_domain_ext(next_tok)) {
                                skip = true;
                            }
                        }
                        if (!skip) {
                            i = after;
                            stripped = true;
                            break;
                        }
                    }
                }
            }
        }
        if (!stripped) {
            out.push_back(ch);
            ++i;
        }
    }
    return out;
}

void sanitize_explain_tree(ExplainNode& node, const std::string& current_db) {
    if (!node.extra_info.empty()) {
        node.extra_info = sanitize_explain_text(std::move(node.extra_info), current_db);
    }
    for (auto& child : node.children) {
        sanitize_explain_tree(child, current_db);
    }
}

std::string format_extra_info(const Json& extra) {
    if (extra.is_string()) {
        return extra.as_string();
    }
    if (extra.is_object()) {
        std::ostringstream oss;
        bool first = true;
        for (const auto& [k, v] : extra.as_object()) {
            if (!first) oss << "; ";
            first = false;
            oss << k << ": ";
            if (v.is_string()) {
                oss << v.as_string();
            } else if (v.is_array()) {
                for (size_t i = 0; i < v.as_array().size(); ++i) {
                    if (i > 0) oss << ", ";
                    const auto& elem = v.as_array()[i];
                    oss << (elem.is_string() ? elem.as_string() : elem.dump());
                }
            } else {
                oss << v.dump();
            }
        }
        return oss.str();
    }
    return {};
}

ExplainNode parse_explain_operator(const Json& obj) {
    ExplainNode node;
    if (!obj.is_object()) {
        node.op_name = "UNKNOWN";
        return node;
    }

    if (const auto* n = obj.find("name"); n && n->is_string() && !n->as_string().empty()) {
        node.op_name = n->as_string();
    } else if (const auto* t = obj.find("operator_type"); t && t->is_string()) {
        node.op_name = t->as_string();
    } else if (const auto* t2 = obj.find("type"); t2 && t2->is_string()) {
        node.op_name = t2->as_string();
    } else {
        node.op_name = "OPERATOR";
    }

    if (const auto* ex = obj.find("extra_info"); ex) {
        node.extra_info = format_extra_info(*ex);
    }

    // DuckDB 2.0 JSON timing 单位为秒 -> 转换为毫秒
    if (const auto* tm = obj.find("timing"); tm && tm->is_number()) {
        node.timing_ms = tm->as_double(0.0) * 1000.0;
    } else if (const auto* otm = obj.find("operator_timing"); otm && otm->is_number()) {
        node.timing_ms = otm->as_double(0.0) * 1000.0;
    }

    // DuckDB 2.0 使用 intermediate_rows（扫描算子也可回退 rows_scanned）
    if (const auto* ir = obj.find("intermediate_rows"); ir && ir->is_number()) {
        node.cardinality = ir->as_int(0);
    } else if (const auto* oc = obj.find("operator_cardinality"); oc && oc->is_number()) {
        node.cardinality = oc->as_int(0);
    }
    if (node.cardinality == 0) {
        if (const auto* rs = obj.find("rows_scanned"); rs && rs->is_number() && rs->as_int(0) > 0) {
            node.cardinality = rs->as_int(0);
        }
    }

    if (const auto* ch = obj.find("children"); ch && ch->is_array()) {
        node.children.reserve(ch->as_array().size());
        for (const auto& child : ch->as_array()) {
            node.children.push_back(parse_explain_operator(child));
        }
    }
    return node;
}

} // namespace

Result<void> ensure_internal_tables(duckdb::Connection& conn) {
    static const char* const kDdl[] = {
        "CREATE TABLE IF NOT EXISTS _aurry_meta ("
        "  key VARCHAR PRIMARY KEY,"
        "  value VARCHAR NOT NULL,"
        "  updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
        "CREATE TABLE IF NOT EXISTS _aurry_sources ("
        "  id VARCHAR PRIMARY KEY,"
        "  name VARCHAR NOT NULL,"
        "  mode VARCHAR NOT NULL,"
        "  format VARCHAR NOT NULL,"
        "  original_path VARCHAR NOT NULL,"
        "  options_json VARCHAR NOT NULL,"
        "  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
        "CREATE TABLE IF NOT EXISTS _aurry_sheets ("
        "  id VARCHAR PRIMARY KEY,"
        "  name VARCHAR NOT NULL,"
        "  source_relation VARCHAR NOT NULL,"
        "  pipeline_json VARCHAR NOT NULL,"
        "  drill_state_json VARCHAR NOT NULL,"
        "  view_state_json VARCHAR NOT NULL,"
        "  sort_order INTEGER NOT NULL DEFAULT 0,"
        "  updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
        "CREATE TABLE IF NOT EXISTS _aurry_hierarchies ("
        "  id VARCHAR PRIMARY KEY,"
        "  name VARCHAR NOT NULL,"
        "  source_relation VARCHAR NOT NULL,"
        "  definition_json VARCHAR NOT NULL,"
        "  updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
        "CREATE TABLE IF NOT EXISTS _aurry_sql_tabs ("
        "  id VARCHAR PRIMARY KEY,"
        "  title VARCHAR NOT NULL,"
        "  sql_text VARCHAR NOT NULL,"
        "  params_json VARCHAR NOT NULL,"
        "  sort_order INTEGER NOT NULL DEFAULT 0,"
        "  updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
        "CREATE TABLE IF NOT EXISTS _aurry_bookmarks ("
        "  id VARCHAR PRIMARY KEY,"
        "  title VARCHAR NOT NULL,"
        "  target_type VARCHAR NOT NULL,"
        "  target_id VARCHAR NOT NULL,"
        "  payload_json VARCHAR NOT NULL,"
        "  created_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP"
        ");",
    };

    try {
        for (const char* stmt : kDdl) {
            AURRY_TRY_VOID(exec_simple(conn, stmt));
        }
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }
}

Result<void> save_workspace_state_on_connection(duckdb::Connection& conn,
                                                const WorkspaceState& state) {
    AURRY_TRY_VOID(ensure_internal_tables(conn));

    auto rollback_and_return = [&conn](Error err) -> Result<void> {
        (void)conn.Query("ROLLBACK;");
        return Result<void>::err(std::move(err));
    };

    try {
        AURRY_TRY_VOID(exec_simple(conn, "BEGIN TRANSACTION;"));

        static const char* const kClear[] = {
            "DELETE FROM _aurry_meta;",
            "DELETE FROM _aurry_sources;",
            "DELETE FROM _aurry_sheets;",
            "DELETE FROM _aurry_hierarchies;",
            "DELETE FROM _aurry_sql_tabs;",
            "DELETE FROM _aurry_bookmarks;",
        };
        for (const char* sql : kClear) {
            auto r = exec_simple(conn, sql);
            if (!r.has_value()) return rollback_and_return(r.error());
        }

        // 1. _aurry_meta
        {
            auto stmt = conn.Prepare("INSERT INTO _aurry_meta (key, value) VALUES (?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(
                    translate_duckdb_error(stmt ? stmt->GetError() : "预编译 _aurry_meta 写入语句失败"));
            }
            const std::vector<std::pair<std::string, std::string>> kvs = {
                {"schema_version", "1"},
                {"workspace_name", state.workspace_name},
                {"theme", "light"},
                {"thousand_sep", state.thousand_sep_enabled ? "1" : "0"},
                {"active_sheet_id", state.active_sheet_id},
            };
            for (const auto& [k, v] : kvs) {
                duckdb::vector<duckdb::Value> args = {duckdb::Value(k), duckdb::Value(v)};
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        // 2. _aurry_sources
        if (!state.sources.empty()) {
            auto stmt = conn.Prepare(
                "INSERT INTO _aurry_sources (id, name, mode, format, original_path, options_json) "
                "VALUES (?, ?, ?, ?, ?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(
                    translate_duckdb_error(stmt ? stmt->GetError() : "预编译 _aurry_sources 写入语句失败"));
            }
            for (const auto& src : state.sources) {
                duckdb::vector<duckdb::Value> args = {
                    duckdb::Value(src.id),
                    duckdb::Value(src.name),
                    duckdb::Value(src.mode),
                    duckdb::Value(src.format),
                    duckdb::Value(src.original_path),
                    duckdb::Value(src.options_json),
                };
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        // 3. _aurry_sheets
        if (!state.sheets.empty()) {
            auto stmt = conn.Prepare(
                "INSERT INTO _aurry_sheets "
                "(id, name, source_relation, pipeline_json, drill_state_json, view_state_json, sort_order) "
                "VALUES (?, ?, ?, ?, ?, ?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(
                    translate_duckdb_error(stmt ? stmt->GetError() : "预编译 _aurry_sheets 写入语句失败"));
            }
            for (const auto& sh : state.sheets) {
                duckdb::vector<duckdb::Value> args = {
                    duckdb::Value(sh.id),
                    duckdb::Value(sh.name),
                    duckdb::Value(sh.pipeline.source_relation),
                    duckdb::Value(pipeline_to_json_internal(sh.pipeline).dump()),
                    duckdb::Value(drill_state_to_json_internal(sh.drill_state).dump()),
                    duckdb::Value(view_state_to_json_internal(sh.view_state).dump()),
                    duckdb::Value::INTEGER(sh.sort_order),
                };
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        // 4. _aurry_hierarchies
        if (!state.hierarchies.empty()) {
            auto stmt = conn.Prepare(
                "INSERT INTO _aurry_hierarchies (id, name, source_relation, definition_json) "
                "VALUES (?, ?, ?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(translate_duckdb_error(
                    stmt ? stmt->GetError() : "预编译 _aurry_hierarchies 写入语句失败"));
            }
            for (const auto& h : state.hierarchies) {
                duckdb::vector<duckdb::Value> args = {
                    duckdb::Value(h.id),
                    duckdb::Value(h.name),
                    duckdb::Value(h.source_relation),
                    duckdb::Value(hierarchy_to_json_internal(h).dump()),
                };
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        // 5. _aurry_sql_tabs
        if (!state.sql_tabs.empty()) {
            auto stmt = conn.Prepare(
                "INSERT INTO _aurry_sql_tabs (id, title, sql_text, params_json, sort_order) "
                "VALUES (?, ?, ?, ?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(
                    translate_duckdb_error(stmt ? stmt->GetError() : "预编译 _aurry_sql_tabs 写入语句失败"));
            }
            for (const auto& tab : state.sql_tabs) {
                duckdb::vector<duckdb::Value> args = {
                    duckdb::Value(tab.id),
                    duckdb::Value(tab.title),
                    duckdb::Value(tab.sql_text),
                    duckdb::Value(sql_params_to_json_internal(tab.params).dump()),
                    duckdb::Value::INTEGER(tab.sort_order),
                };
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        // 6. _aurry_bookmarks
        if (!state.bookmarks.empty()) {
            auto stmt = conn.Prepare(
                "INSERT INTO _aurry_bookmarks (id, title, target_type, target_id, payload_json) "
                "VALUES (?, ?, ?, ?, ?);");
            if (!stmt || stmt->HasError()) {
                return rollback_and_return(translate_duckdb_error(
                    stmt ? stmt->GetError() : "预编译 _aurry_bookmarks 写入语句失败"));
            }
            for (const auto& bm : state.bookmarks) {
                duckdb::vector<duckdb::Value> args = {
                    duckdb::Value(bm.id),
                    duckdb::Value(bm.title),
                    duckdb::Value(bm.target_type),
                    duckdb::Value(bm.target_id),
                    duckdb::Value(bm.payload_json),
                };
                auto r = exec_prepared(*stmt, args);
                if (!r.has_value()) return rollback_and_return(r.error());
            }
        }

        auto c = exec_simple(conn, "COMMIT;");
        if (!c.has_value()) return rollback_and_return(c.error());
        return Result<void>::ok();
    } catch (const std::exception& ex) {
        return rollback_and_return(translate_duckdb_error(ex.what()));
    }
}

Result<WorkspaceState> load_workspace_state_on_connection(duckdb::Connection& conn) {
    WorkspaceState state;
    try {
        const auto existing = list_existing_aurry_tables(conn);
        if (existing.empty()) {
            return state;
        }

        // 1. _aurry_meta
        if (existing.contains("_aurry_meta")) {
            auto r = conn.Query("SELECT key, value FROM _aurry_meta;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        const std::string k = chunk->GetValue(0, i).ToString();
                        const std::string v = chunk->GetValue(1, i).ToString();
                        if (k == "workspace_name") state.workspace_name = v;
                        else if (k == "theme") state.theme = "light";
                        else if (k == "thousand_sep") state.thousand_sep_enabled = (v != "0" && v != "false");
                        else if (k == "active_sheet_id") state.active_sheet_id = v;
                    }
                }
            }
        }

        // 2. _aurry_sources
        if (existing.contains("_aurry_sources")) {
            auto r = conn.Query(
                "SELECT id, name, mode, format, original_path, options_json "
                "FROM _aurry_sources ORDER BY created_at ASC, id ASC;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        SourceDef src;
                        src.id = chunk->GetValue(0, i).ToString();
                        src.name = chunk->GetValue(1, i).ToString();
                        src.mode = chunk->GetValue(2, i).ToString();
                        src.format = chunk->GetValue(3, i).ToString();
                        src.original_path = chunk->GetValue(4, i).ToString();
                        src.options_json = chunk->GetValue(5, i).ToString();
                        state.sources.push_back(std::move(src));
                    }
                }
            }
        }

        // 3. _aurry_sheets
        if (existing.contains("_aurry_sheets")) {
            auto r = conn.Query(
                "SELECT id, name, source_relation, pipeline_json, drill_state_json, view_state_json, sort_order "
                "FROM _aurry_sheets ORDER BY sort_order ASC, id ASC;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        SheetDef sh;
                        sh.id = chunk->GetValue(0, i).ToString();
                        sh.name = chunk->GetValue(1, i).ToString();
                        const std::string src_rel = chunk->GetValue(2, i).ToString();
                        const std::string pipe_s = chunk->GetValue(3, i).ToString();
                        const std::string drill_s = chunk->GetValue(4, i).ToString();
                        const std::string view_s = chunk->GetValue(5, i).ToString();
                        sh.sort_order = chunk->GetValue(6, i).GetValue<int32_t>();

                        if (auto pj = Json::parse(pipe_s); pj.has_value()) {
                            sh.pipeline = pipeline_from_json_internal(*pj);
                        }
                        if (sh.pipeline.source_relation.empty()) {
                            sh.pipeline.source_relation = src_rel;
                        }
                        if (auto dj = Json::parse(drill_s); dj.has_value()) {
                            sh.drill_state = drill_state_from_json_internal(*dj);
                        }
                        if (auto vj = Json::parse(view_s); vj.has_value()) {
                            sh.view_state = view_state_from_json_internal(*vj);
                        }
                        state.sheets.push_back(std::move(sh));
                    }
                }
            }
        }

        // 4. _aurry_hierarchies
        if (existing.contains("_aurry_hierarchies")) {
            auto r = conn.Query(
                "SELECT id, name, source_relation, definition_json "
                "FROM _aurry_hierarchies ORDER BY id ASC;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        DimensionHierarchy h;
                        const std::string def_s = chunk->GetValue(3, i).ToString();
                        if (auto hj = Json::parse(def_s); hj.has_value()) {
                            h = hierarchy_from_json_internal(*hj);
                        }
                        if (h.id.empty()) h.id = chunk->GetValue(0, i).ToString();
                        if (h.name.empty()) h.name = chunk->GetValue(1, i).ToString();
                        if (h.source_relation.empty()) h.source_relation = chunk->GetValue(2, i).ToString();
                        state.hierarchies.push_back(std::move(h));
                    }
                }
            }
        }

        // 5. _aurry_sql_tabs
        if (existing.contains("_aurry_sql_tabs")) {
            auto r = conn.Query(
                "SELECT id, title, sql_text, params_json, sort_order "
                "FROM _aurry_sql_tabs ORDER BY sort_order ASC, id ASC;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        SqlTabDef tab;
                        tab.id = chunk->GetValue(0, i).ToString();
                        tab.title = chunk->GetValue(1, i).ToString();
                        tab.sql_text = chunk->GetValue(2, i).ToString();
                        const std::string params_s = chunk->GetValue(3, i).ToString();
                        if (auto pj = Json::parse(params_s); pj.has_value()) {
                            tab.params = sql_params_from_json_internal(*pj);
                        }
                        tab.sort_order = chunk->GetValue(4, i).GetValue<int32_t>();
                        state.sql_tabs.push_back(std::move(tab));
                    }
                }
            }
        }

        // 6. _aurry_bookmarks
        if (existing.contains("_aurry_bookmarks")) {
            auto r = conn.Query(
                "SELECT id, title, target_type, target_id, payload_json "
                "FROM _aurry_bookmarks ORDER BY created_at ASC, id ASC;");
            if (r && !r->HasError()) {
                while (auto chunk = r->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        BookmarkDef bm;
                        bm.id = chunk->GetValue(0, i).ToString();
                        bm.title = chunk->GetValue(1, i).ToString();
                        bm.target_type = chunk->GetValue(2, i).ToString();
                        bm.target_id = chunk->GetValue(3, i).ToString();
                        bm.payload_json = chunk->GetValue(4, i).ToString();
                        state.bookmarks.push_back(std::move(bm));
                    }
                }
            }
        }

        return state;
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }
}

Result<std::vector<RelationInfo>> list_relations_on_connection(duckdb::Connection& conn) {
    std::vector<RelationInfo> relations;
    try {
        struct SourceMeta {
            std::string mode;
            std::string original_path;
        };
        std::unordered_map<std::string, SourceMeta> source_map;
        const auto existing_aurry = list_existing_aurry_tables(conn);
        if (existing_aurry.contains("_aurry_sources")) {
            auto sr = conn.Query("SELECT name, mode, original_path FROM _aurry_sources;");
            if (sr && !sr->HasError()) {
                while (auto chunk = sr->Fetch()) {
                    for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                        source_map[chunk->GetValue(0, i).ToString()] = SourceMeta{
                            chunk->GetValue(1, i).ToString(),
                            chunk->GetValue(2, i).ToString(),
                        };
                    }
                }
            }
        }

        // 用户数据表（过滤 _aurry_% 内部表）
        {
            auto tr = conn.Query(
                "SELECT table_name, estimated_size, column_count "
                "FROM duckdb_tables() "
                "WHERE database_name = current_database() AND NOT internal AND NOT temporary "
                "AND table_name NOT LIKE '\\_aurry\\_%' ESCAPE '\\' "
                "ORDER BY table_name ASC;");
            if (!tr) {
                return Error::make(ErrorCode::InternalError, "目录查询未返回结果");
            }
            if (tr->HasError()) {
                return translate_duckdb_error(tr->GetError());
            }
            while (auto chunk = tr->Fetch()) {
                for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                    RelationInfo info;
                    info.name = chunk->GetValue(0, i).ToString();
                    info.kind = RelationKind::Table;
                    auto est = chunk->GetValue(1, i);
                    info.estimated_rows = est.IsNull() ? -1 : est.GetValue<int64_t>();
                    auto cols = chunk->GetValue(2, i);
                    info.column_count = cols.IsNull() ? 0 : static_cast<int32_t>(cols.GetValue<int64_t>());
                    if (auto it = source_map.find(info.name); it != source_map.end()) {
                        info.source_path = it->second.original_path;
                    }
                    relations.push_back(std::move(info));
                }
            }
        }

        // 用户视图（区分普通视图与外部零拷贝链接视图，过滤 _aurry_%）
        {
            auto vr = conn.Query(
                "SELECT view_name, column_count, sql "
                "FROM duckdb_views() "
                "WHERE database_name = current_database() AND NOT internal AND NOT temporary "
                "AND view_name NOT LIKE '\\_aurry\\_%' ESCAPE '\\' "
                "ORDER BY view_name ASC;");
            if (!vr) {
                return Error::make(ErrorCode::InternalError, "视图目录查询未返回结果");
            }
            if (vr->HasError()) {
                return translate_duckdb_error(vr->GetError());
            }
            while (auto chunk = vr->Fetch()) {
                for (duckdb::idx_t i = 0; i < chunk->size(); ++i) {
                    RelationInfo info;
                    info.name = chunk->GetValue(0, i).ToString();
                    info.estimated_rows = -1;
                    auto cols = chunk->GetValue(1, i);
                    info.column_count = cols.IsNull() ? 0 : static_cast<int32_t>(cols.GetValue<int64_t>());
                    const std::string vsql =
                        chunk->GetValue(2, i).IsNull() ? "" : chunk->GetValue(2, i).ToString();

                    if (auto it = source_map.find(info.name); it != source_map.end()) {
                        info.source_path = it->second.original_path;
                        info.kind = (it->second.mode == "external_view")
                                        ? RelationKind::ExternalView
                                        : RelationKind::View;
                    } else if (sql_looks_like_external_view(vsql)) {
                        info.kind = RelationKind::ExternalView;
                    } else {
                        info.kind = RelationKind::View;
                    }
                    relations.push_back(std::move(info));
                }
            }
        }

        return relations;
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }
}

Result<CatalogSnapshot> fetch_catalog_snapshot_on_connection(
    duckdb::Connection& conn,
    uint64_t mutation_epoch,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
    }
    auto is_cancelled = [&cancel_slot]() noexcept {
        return cancel_slot && cancel_slot->is_cancelled();
    };

    AURRY_TRY(rels, list_relations_on_connection(conn));
    if (is_cancelled()) {
        return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
    }

    CatalogSnapshot snap;
    snap.mutation_epoch = mutation_epoch;
    snap.relations = std::move(rels);

    try {
        // 单次系统表查询拉取全部表与视图列结构，彻底消除 UI N+1 describe_sql 阻塞
        auto col_res = conn.Query(
            "SELECT table_name, column_name, data_type, is_nullable "
            "FROM duckdb_columns() "
            "WHERE database_name = current_database() AND NOT internal AND NOT temporary "
            "AND table_name NOT LIKE '\\_aurry\\_%' ESCAPE '\\' "
            "ORDER BY table_name ASC, column_index ASC;");
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
        }
        if (col_res && !col_res->HasError()) {
            while (auto chunk = col_res->Fetch()) {
                if (is_cancelled()) {
                    return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
                }
                for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                    const std::string tbl = chunk->GetValue(0, r).ToString();
                    const std::string col = chunk->GetValue(1, r).ToString();
                    const std::string dtype = chunk->GetValue(2, r).ToString();
                    const auto nv = chunk->GetValue(3, r);
                    const bool nullable = nv.IsNull() ? true : nv.GetValue<bool>();

                    ColumnSchema schema;
                    schema.name = col;
                    schema.duckdb_type = dtype;
                    schema.category = classify_duckdb_type_name(dtype);
                    schema.nullable = nullable;
                    schema.is_code_like =
                        (schema.category == LogicalCategory::Text ||
                         schema.category == LogicalCategory::Integer) &&
                        is_code_like_column_name(col);
                    snap.schemas_by_relation[tbl].push_back(std::move(schema));
                }
            }
        }

        // 兜底：若存在动态外部视图未出现在 duckdb_columns() 中，仅对缺失项回退 describe_sql
        for (const auto& rel : snap.relations) {
            if (is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
            }
            if (snap.schemas_by_relation.contains(rel.name)) {
                continue;
            }
            auto desc = describe_sql_on_connection(
                conn, "SELECT * FROM " + quote_ident(rel.name) + " LIMIT 0", cancel_slot);
            if (desc.has_value()) {
                snap.schemas_by_relation[rel.name] = std::move(desc.value());
            }
        }

        return snap;
    } catch (const std::exception& ex) {
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "目录快照查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

Result<ExplainNode> explain_analyze_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "执行计划分析失败：SQL 语句不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "执行计划分析已被取消");
    }
    auto is_cancelled = [&cancel_slot]() noexcept {
        return cancel_slot && cancel_slot->is_cancelled();
    };

    try {
        std::string current_db;
        if (auto db_res = conn.Query("SELECT current_database();"); db_res && !db_res->HasError()) {
            if (auto ch = db_res->Fetch(); ch && ch->size() > 0 && !ch->GetValue(0, 0).IsNull()) {
                current_db = ch->GetValue(0, 0).ToString();
            }
        }
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "执行计划分析已被取消");
        }

        const std::string explain_sql = "EXPLAIN (ANALYZE, FORMAT JSON) " + clean_sql;
        auto res = conn.Query(explain_sql);
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "执行计划分析已被取消");
        }
        if (!res) {
            return Error::make(ErrorCode::InternalError, "执行计划查询未返回结果");
        }
        if (res->HasError()) {
            return translate_duckdb_error(res->GetError());
        }

        std::string json_text;
        while (auto chunk = res->Fetch()) {
            if (is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "执行计划分析已被取消");
            }
            for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                for (duckdb::idx_t c = chunk->ColumnCount(); c > 0; --c) {
                    auto v = chunk->GetValue(c - 1, r);
                    if (v.IsNull()) continue;
                    std::string s = v.ToString();
                    size_t p = 0;
                    while (p < s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p;
                    if (p < s.size() && (s[p] == '{' || s[p] == '[')) {
                        json_text = std::move(s);
                        break;
                    }
                }
                if (!json_text.empty()) break;
            }
            if (!json_text.empty()) break;
        }

        if (json_text.empty()) {
            return Error::make(ErrorCode::ParseError, "未能从 EXPLAIN ANALYZE 结果中提取 JSON 执行计划");
        }

        AURRY_TRY(root_json, Json::parse(json_text));
        if (!root_json.is_object()) {
            return Error::make(ErrorCode::ParseError, "执行计划 JSON 根节点格式无效");
        }

        ExplainNode result_node;
        // DuckDB 2.0.1 格式：顶层 "operator" 数组
        if (const auto* ops = root_json.find("operator"); ops && ops->is_array() && !ops->as_array().empty()) {
            if (ops->as_array().size() == 1) {
                result_node = parse_explain_operator(ops->as_array()[0]);
                // 剥离最外层 RESULT_COLLECTOR / EXPLAIN_ANALYZE 包装壳，突出真实物理执行计划树
                while ((result_node.op_name == "RESULT_COLLECTOR" ||
                        result_node.op_name == "EXPLAIN_ANALYZE") &&
                       result_node.children.size() == 1) {
                    ExplainNode next = std::move(result_node.children[0]);
                    result_node = std::move(next);
                }
            } else {
                result_node.op_name = "QUERY";
                if (const auto* q = root_json.find("query"); q && q->is_object()) {
                    result_node.timing_ms = q->at_or_null("total_time").as_double(0.0) * 1000.0;
                    result_node.cardinality = q->at_or_null("total_intermediate_rows").as_int(0);
                }
                for (const auto& op : ops->as_array()) {
                    result_node.children.push_back(parse_explain_operator(op));
                }
            }
        } else {
            // 兼容回退格式：顶层直接为算子节点
            result_node = parse_explain_operator(root_json);
        }

        // 脱敏 <attached_db>.main.<table> 与 memory.main.<table> 前缀
        sanitize_explain_tree(result_node, current_db);
        return result_node;
    } catch (const std::exception& ex) {
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "执行计划分析已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

} // namespace aurry::engine_internal
