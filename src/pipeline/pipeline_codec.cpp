#include "pipeline/pipeline_codec.hpp"

#include <cmath>
#include <string>
#include <string_view>

namespace aurry {
namespace {

constexpr int kMaxFilterDepth = 64;

// --- 严格 JSON 字段提取辅助函数 ---

Result<void> require_object(const Json& j, std::string_view ctx) {
    if (!j.is_object()) {
        return Error::make(ErrorCode::ParseError,
                           std::string(ctx) + "必须为 JSON 对象");
    }
    return Result<void>::ok();
}

Result<std::string> get_string(const Json& obj, std::string_view key,
                               bool required = false, std::string_view fallback = {}) {
    const Json* p = obj.find(key);
    if (!p || p->is_null()) {
        if (required) {
            return Error::make(ErrorCode::ParseError,
                               "缺少必需字符串字段：" + std::string(key));
        }
        return std::string(fallback);
    }
    if (!p->is_string()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期字符串）：" + std::string(key));
    }
    return p->as_string();
}

Result<bool> get_bool(const Json& obj, std::string_view key, bool fallback = false) {
    const Json* p = obj.find(key);
    if (!p || p->is_null()) return fallback;
    if (!p->is_bool()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期布尔值）：" + std::string(key));
    }
    return p->as_bool();
}

Result<int64_t> get_int64(const Json& obj, std::string_view key, int64_t fallback = 0) {
    const Json* p = obj.find(key);
    if (!p || p->is_null()) return fallback;
    if (!p->is_int()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期整数）：" + std::string(key));
    }
    return p->as_int();
}

Result<int32_t> get_int32(const Json& obj, std::string_view key, int32_t fallback = 0) {
    AURRY_TRY(v, get_int64(obj, key, fallback));
    return static_cast<int32_t>(v);
}

Result<double> get_double(const Json& obj, std::string_view key, double fallback = 0.0) {
    const Json* p = obj.find(key);
    if (!p || p->is_null()) return fallback;
    if (!p->is_number()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期数值）：" + std::string(key));
    }
    double v = p->as_double();
    if (!std::isfinite(v)) {
        return Error::make(ErrorCode::ParseError,
                           "数值字段超出有效范围：" + std::string(key));
    }
    return v;
}

Result<std::vector<std::string>> get_string_array(const Json& obj, std::string_view key) {
    std::vector<std::string> out;
    const Json* p = obj.find(key);
    if (!p || p->is_null()) return out;
    if (!p->is_array()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期字符串数组）：" + std::string(key));
    }
    out.reserve(p->as_array().size());
    for (const auto& item : p->as_array()) {
        if (!item.is_string()) {
            return Error::make(ErrorCode::ParseError,
                               "数组元素类型错误（预期字符串）：" + std::string(key));
        }
        out.push_back(item.as_string());
    }
    return out;
}

Json to_string_array(const std::vector<std::string>& items) {
    Json arr = Json::array();
    for (const auto& s : items) arr.push_back(s);
    return arr;
}

// --- 枚举映射 ---

std::string_view step_kind_to_str(StepKind k) {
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

Result<StepKind> step_kind_from_str(std::string_view s) {
    if (s == "column_ops") return StepKind::ColumnOps;
    if (s == "filter") return StepKind::Filter;
    if (s == "compute_window") return StepKind::ComputeWindow;
    if (s == "aggregate_pivot") return StepKind::AggregatePivot;
    if (s == "join_set_op") return StepKind::JoinSetOp;
    if (s == "dedupe_sample") return StepKind::DedupeSample;
    if (s == "sort_slice") return StepKind::SortSlice;
    if (s == "raw_sql") return StepKind::RawSql;
    return Error::make(ErrorCode::ParseError, "不支持的流水线步骤类型：" + std::string(s));
}

std::string_view filter_op_to_str(FilterOp op) {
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

Result<FilterOp> filter_op_from_str(std::string_view s) {
    if (s == "eq") return FilterOp::Eq;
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
    return Error::make(ErrorCode::ParseError, "不支持的筛选运算符：" + std::string(s));
}

std::string_view column_action_to_str(ColumnActionKind k) {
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

Result<ColumnActionKind> column_action_from_str(std::string_view s) {
    if (s == "rename") return ColumnActionKind::Rename;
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
    return Error::make(ErrorCode::ParseError, "不支持的列操作类型：" + std::string(s));
}

std::string_view compute_mode_to_str(ComputeMode m) {
    switch (m) {
        case ComputeMode::Expression: return "expression";
        case ComputeMode::CaseWhen: return "case_when";
        case ComputeMode::Window: return "window";
    }
    return "expression";
}

Result<ComputeMode> compute_mode_from_str(std::string_view s) {
    if (s == "expression") return ComputeMode::Expression;
    if (s == "case_when") return ComputeMode::CaseWhen;
    if (s == "window") return ComputeMode::Window;
    return Error::make(ErrorCode::ParseError, "不支持的派生计算模式：" + std::string(s));
}

std::string_view window_func_to_str(WindowFunc f) {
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

Result<WindowFunc> window_func_from_str(std::string_view s) {
    if (s == "row_number") return WindowFunc::RowNumber;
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
    return Error::make(ErrorCode::ParseError, "不支持的窗口函数：" + std::string(s));
}

std::string_view window_frame_to_str(WindowFrameMode f) {
    switch (f) {
        case WindowFrameMode::Auto: return "auto";
        case WindowFrameMode::UnboundedPrecedingToCurrent: return "unbounded_preceding_to_current";
        case WindowFrameMode::UnboundedPrecedingToUnboundedFollowing:
            return "unbounded_preceding_to_unbounded_following";
        case WindowFrameMode::SlidingRows: return "sliding_rows";
        case WindowFrameMode::RangeInterval: return "range_interval";
    }
    return "auto";
}

Result<WindowFrameMode> window_frame_from_str(std::string_view s) {
    if (s == "auto") return WindowFrameMode::Auto;
    if (s == "unbounded_preceding_to_current") return WindowFrameMode::UnboundedPrecedingToCurrent;
    if (s == "unbounded_preceding_to_unbounded_following") {
        return WindowFrameMode::UnboundedPrecedingToUnboundedFollowing;
    }
    if (s == "sliding_rows") return WindowFrameMode::SlidingRows;
    if (s == "range_interval") return WindowFrameMode::RangeInterval;
    return Error::make(ErrorCode::ParseError, "不支持的窗口帧模式：" + std::string(s));
}

std::string_view agg_mode_to_str(AggregateMode m) {
    switch (m) {
        case AggregateMode::GroupBy: return "group_by";
        case AggregateMode::Pivot: return "pivot";
        case AggregateMode::Unpivot: return "unpivot";
    }
    return "group_by";
}

Result<AggregateMode> agg_mode_from_str(std::string_view s) {
    if (s == "group_by") return AggregateMode::GroupBy;
    if (s == "pivot") return AggregateMode::Pivot;
    if (s == "unpivot") return AggregateMode::Unpivot;
    return Error::make(ErrorCode::ParseError, "不支持的汇总透视模式：" + std::string(s));
}

std::string_view agg_func_to_str(AggFunc f) {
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

Result<AggFunc> agg_func_from_str(std::string_view s) {
    if (s == "count_all") return AggFunc::CountAll;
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
    return Error::make(ErrorCode::ParseError, "不支持的聚合函数：" + std::string(s));
}

std::string_view grouping_mode_to_str(GroupingMode m) {
    switch (m) {
        case GroupingMode::Standard: return "standard";
        case GroupingMode::Rollup: return "rollup";
        case GroupingMode::Cube: return "cube";
        case GroupingMode::GroupingSets: return "grouping_sets";
    }
    return "standard";
}

Result<GroupingMode> grouping_mode_from_str(std::string_view s) {
    if (s == "standard") return GroupingMode::Standard;
    if (s == "rollup") return GroupingMode::Rollup;
    if (s == "cube") return GroupingMode::Cube;
    if (s == "grouping_sets") return GroupingMode::GroupingSets;
    return Error::make(ErrorCode::ParseError, "不支持的分组小计模式：" + std::string(s));
}

std::string_view join_type_to_str(JoinType t) {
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

Result<JoinType> join_type_from_str(std::string_view s) {
    if (s == "inner") return JoinType::Inner;
    if (s == "left") return JoinType::Left;
    if (s == "right") return JoinType::Right;
    if (s == "full") return JoinType::Full;
    if (s == "semi") return JoinType::Semi;
    if (s == "anti") return JoinType::Anti;
    if (s == "asof_left") return JoinType::AsofLeft;
    if (s == "asof_inner") return JoinType::AsofInner;
    return Error::make(ErrorCode::ParseError, "不支持的关联类型：" + std::string(s));
}

std::string_view join_op_to_str(JoinOp op) {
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

Result<JoinOp> join_op_from_str(std::string_view s) {
    if (s == "eq") return JoinOp::Eq;
    if (s == "neq") return JoinOp::Neq;
    if (s == "gt") return JoinOp::Gt;
    if (s == "gte") return JoinOp::Gte;
    if (s == "lt") return JoinOp::Lt;
    if (s == "lte") return JoinOp::Lte;
    return Error::make(ErrorCode::ParseError, "不支持的关联运算符：" + std::string(s));
}

std::string_view set_op_to_str(SetOpType t) {
    switch (t) {
        case SetOpType::UnionAll: return "union_all";
        case SetOpType::UnionDistinct: return "union_distinct";
        case SetOpType::Intersect: return "intersect";
        case SetOpType::Except: return "except";
    }
    return "union_all";
}

Result<SetOpType> set_op_from_str(std::string_view s) {
    if (s == "union_all") return SetOpType::UnionAll;
    if (s == "union_distinct") return SetOpType::UnionDistinct;
    if (s == "intersect") return SetOpType::Intersect;
    if (s == "except") return SetOpType::Except;
    return Error::make(ErrorCode::ParseError, "不支持的集合运算类型：" + std::string(s));
}

std::string_view slice_mode_to_str(SliceMode m) {
    switch (m) {
        case SliceMode::None: return "none";
        case SliceMode::LimitOffset: return "limit_offset";
        case SliceMode::TopN: return "top_n";
        case SliceMode::BottomN: return "bottom_n";
    }
    return "none";
}

Result<SliceMode> slice_mode_from_str(std::string_view s) {
    if (s == "none") return SliceMode::None;
    if (s == "limit_offset") return SliceMode::LimitOffset;
    if (s == "top_n") return SliceMode::TopN;
    if (s == "bottom_n") return SliceMode::BottomN;
    return Error::make(ErrorCode::ParseError, "不支持的切片模式：" + std::string(s));
}

// --- SortSpec ---

Json sort_spec_to_json(const SortSpec& s) {
    Json o = Json::object();
    o.set("column", s.column);
    o.set("ascending", s.ascending);
    o.set("nulls_first", s.nulls_first);
    return o;
}

Result<SortSpec> sort_spec_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "排序项"));
    SortSpec s;
    AURRY_TRY(col, get_string(j, "column", true));
    AURRY_TRY(asc, get_bool(j, "ascending", true));
    AURRY_TRY(nf, get_bool(j, "nulls_first", false));
    s.column = std::move(col);
    s.ascending = asc;
    s.nulls_first = nf;
    return s;
}

Json sort_specs_to_json(const std::vector<SortSpec>& specs) {
    Json arr = Json::array();
    for (const auto& s : specs) arr.push_back(sort_spec_to_json(s));
    return arr;
}

Result<std::vector<SortSpec>> sort_specs_from_json(const Json& obj, std::string_view key) {
    std::vector<SortSpec> out;
    const Json* p = obj.find(key);
    if (!p || p->is_null()) return out;
    if (!p->is_array()) {
        return Error::make(ErrorCode::ParseError,
                           "字段类型错误（预期排序数组）：" + std::string(key));
    }
    out.reserve(p->as_array().size());
    for (const auto& item : p->as_array()) {
        AURRY_TRY(s, sort_spec_from_json(item));
        out.push_back(std::move(s));
    }
    return out;
}

// --- FilterNode 递归 ---

Result<FilterNode> filter_node_from_json_impl(const Json& j, int depth) {
    if (depth > kMaxFilterDepth) {
        return Error::make(ErrorCode::ParseError, "筛选条件树嵌套层级超过最大限制");
    }
    AURRY_TRY_VOID(require_object(j, "筛选节点"));
    AURRY_TRY(ntype, get_string(j, "node_type", true));

    if (ntype == "group") {
        FilterNode node;
        node.is_group = true;
        AURRY_TRY(logic_str, get_string(j, "logic", false, "AND"));
        if (logic_str == "AND" || logic_str == "and") {
            node.logic = LogicOp::And;
        } else if (logic_str == "OR" || logic_str == "or") {
            node.logic = LogicOp::Or;
        } else {
            return Error::make(ErrorCode::ParseError, "不支持的逻辑连接符：" + logic_str);
        }
        AURRY_TRY(neg, get_bool(j, "negate", false));
        node.negate = neg;

        const Json* ch = j.find("children");
        if (ch && !ch->is_null()) {
            if (!ch->is_array()) {
                return Error::make(ErrorCode::ParseError, "筛选组 children 字段必须为数组");
            }
            node.children.reserve(ch->as_array().size());
            for (const auto& child : ch->as_array()) {
                AURRY_TRY(parsed_child, filter_node_from_json_impl(child, depth + 1));
                node.children.push_back(std::move(parsed_child));
            }
        }
        return node;
    }

    if (ntype == "condition") {
        FilterNode node;
        node.is_group = false;
        AURRY_TRY(col, get_string(j, "column", true));
        AURRY_TRY(op_str, get_string(j, "op", true));
        AURRY_TRY(op, filter_op_from_str(op_str));
        AURRY_TRY(c2c, get_bool(j, "compare_to_column", false));
        AURRY_TRY(v1, get_string(j, "value", false));
        AURRY_TRY(v2, get_string(j, "value2", false));
        AURRY_TRY(vals, get_string_array(j, "values"));
        AURRY_TRY(vtype, get_string(j, "value_type", false, "text"));
        AURRY_TRY(cs, get_bool(j, "case_sensitive", false));
        node.column = std::move(col);
        node.op = op;
        node.compare_to_column = c2c;
        node.value = std::move(v1);
        node.value2 = std::move(v2);
        node.values = std::move(vals);
        node.value_type = std::move(vtype);
        node.case_sensitive = cs;
        return node;
    }

    return Error::make(ErrorCode::ParseError, "不支持的筛选节点类型：" + ntype);
}

// --- 8 种步骤规格序列化与反序列化 ---

Json column_ops_to_json(const ColumnOpsSpec& spec) {
    Json o = Json::object();
    o.set("selected_columns", to_string_array(spec.selected_columns));
    o.set("hidden_columns", to_string_array(spec.hidden_columns));
    Json actions = Json::array();
    for (const auto& act : spec.actions) {
        Json a = Json::object();
        a.set("op", column_action_to_str(act.op));
        a.set("column", act.column);
        switch (act.op) {
            case ColumnActionKind::Rename:
                a.set("new_name", act.new_name);
                break;
            case ColumnActionKind::Cast:
                a.set("target_type", act.target_type);
                a.set("safe_try_cast", act.safe_try_cast);
                a.set("clean_numeric", act.clean_numeric);
                a.set("parse_format", act.parse_format);
                break;
            case ColumnActionKind::FillNull:
                a.set("fill_value", act.fill_value);
                a.set("value_type", act.value_type);
                break;
            case ColumnActionKind::Trim:
                a.set("trim_mode", act.trim_mode);
                break;
            case ColumnActionKind::RegexReplace:
                a.set("pattern", act.pattern);
                a.set("replacement", act.replacement);
                a.set("global", act.regex_global);
                break;
            case ColumnActionKind::Split: {
                a.set("delimiter", act.delimiter);
                Json parts = Json::array();
                for (const auto& pt : act.parts) {
                    Json p = Json::object();
                    p.set("index", static_cast<int64_t>(pt.index));
                    p.set("output_column", pt.output_column);
                    parts.push_back(std::move(p));
                }
                a.set("parts", std::move(parts));
                break;
            }
            case ColumnActionKind::Upper:
            case ColumnActionKind::Lower:
            case ColumnActionKind::NullIfBlank:
                break;
            case ColumnActionKind::JsonExtract:
                a.set("json_path", act.json_path);
                a.set("json_extract_as_string", act.json_extract_as_string);
                if (!act.output_column.empty()) {
                    a.set("output_column", act.output_column);
                }
                break;
            case ColumnActionKind::DateTrunc:
                a.set("date_trunc_unit", act.date_trunc_unit);
                if (!act.output_column.empty()) {
                    a.set("output_column", act.output_column);
                }
                break;
            case ColumnActionKind::FillFromColumn:
                a.set("fallback_column", act.fallback_column);
                break;
        }
        actions.push_back(std::move(a));
    }
    o.set("actions", std::move(actions));
    return o;
}

Result<ColumnOpsSpec> column_ops_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "列管理步骤配置"));
    ColumnOpsSpec spec;
    AURRY_TRY(sel, get_string_array(j, "selected_columns"));
    AURRY_TRY(hid, get_string_array(j, "hidden_columns"));
    spec.selected_columns = std::move(sel);
    spec.hidden_columns = std::move(hid);

    const Json* acts = j.find("actions");
    if (acts && !acts->is_null()) {
        if (!acts->is_array()) {
            return Error::make(ErrorCode::ParseError, "列操作 actions 必须为数组");
        }
        for (const auto& item : acts->as_array()) {
            AURRY_TRY_VOID(require_object(item, "列操作项"));
            ColumnAction act;
            AURRY_TRY(op_str, get_string(item, "op", true));
            AURRY_TRY(op, column_action_from_str(op_str));
            AURRY_TRY(col, get_string(item, "column", true));
            act.op = op;
            act.column = std::move(col);

            AURRY_TRY(nn, get_string(item, "new_name", false));
            AURRY_TRY(tt, get_string(item, "target_type", false));
            AURRY_TRY(stc, get_bool(item, "safe_try_cast", true));
            AURRY_TRY(cn, get_bool(item, "clean_numeric", false));
            AURRY_TRY(pf, get_string(item, "parse_format", false));
            AURRY_TRY(fv, get_string(item, "fill_value", false));
            AURRY_TRY(vt, get_string(item, "value_type", false, "text"));
            AURRY_TRY(tm, get_string(item, "trim_mode", false, "both"));
            AURRY_TRY(pat, get_string(item, "pattern", false));
            AURRY_TRY(rep, get_string(item, "replacement", false));
            bool rg = true;
            if (item.contains("global")) {
                AURRY_TRY(g, get_bool(item, "global", true));
                rg = g;
            } else if (item.contains("regex_global")) {
                AURRY_TRY(g, get_bool(item, "regex_global", true));
                rg = g;
            }
            AURRY_TRY(delim, get_string(item, "delimiter", false));
            AURRY_TRY(jpath, get_string(item, "json_path", false));
            AURRY_TRY(jas, get_bool(item, "json_extract_as_string", true));
            AURRY_TRY(ocol, get_string(item, "output_column", false));
            AURRY_TRY(dtu, get_string(item, "date_trunc_unit", false, "day"));
            AURRY_TRY(fbcol, get_string(item, "fallback_column", false));

            if (act.op == ColumnActionKind::Trim &&
                tm != "both" && tm != "left" && tm != "right") {
                return Error::make(ErrorCode::ParseError, "不支持的裁剪方向：" + tm);
            }

            act.new_name = std::move(nn);
            act.target_type = std::move(tt);
            act.safe_try_cast = stc;
            act.clean_numeric = cn;
            act.parse_format = std::move(pf);
            act.fill_value = std::move(fv);
            act.value_type = std::move(vt);
            act.trim_mode = std::move(tm);
            act.pattern = std::move(pat);
            act.replacement = std::move(rep);
            act.regex_global = rg;
            act.delimiter = std::move(delim);
            act.json_path = std::move(jpath);
            act.json_extract_as_string = jas;
            act.output_column = std::move(ocol);
            act.date_trunc_unit = std::move(dtu);
            act.fallback_column = std::move(fbcol);

            const Json* parts = item.find("parts");
            if (parts && !parts->is_null()) {
                if (!parts->is_array()) {
                    return Error::make(ErrorCode::ParseError, "拆分列 parts 必须为数组");
                }
                for (const auto& pj : parts->as_array()) {
                    AURRY_TRY_VOID(require_object(pj, "拆分项"));
                    SplitPartSpec ps;
                    AURRY_TRY(idx, get_int32(pj, "index", 1));
                    AURRY_TRY(out_col, get_string(pj, "output_column", true));
                    if (idx < 1) {
                        return Error::make(ErrorCode::ParseError, "拆分列下标 index 必须 >= 1");
                    }
                    ps.index = idx;
                    ps.output_column = std::move(out_col);
                    act.parts.push_back(std::move(ps));
                }
            }
            spec.actions.push_back(std::move(act));
        }
    }
    return spec;
}

Json filter_spec_to_json(const FilterSpec& spec) {
    Json o = Json::object();
    o.set("root", PipelineCodec::filter_node_to_json(spec.root));
    return o;
}

Result<FilterSpec> filter_spec_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "条件筛选步骤配置"));
    const Json* root = j.find("root");
    if (!root || root->is_null()) {
        return Error::make(ErrorCode::ParseError, "条件筛选步骤缺少 root 节点");
    }
    AURRY_TRY(parsed, PipelineCodec::filter_node_from_json(*root));
    FilterSpec spec;
    spec.root = std::move(parsed);
    return spec;
}

Json compute_window_to_json(const ComputeWindowSpec& spec) {
    Json o = Json::object();
    Json items = Json::array();
    for (const auto& it : spec.items) {
        Json j = Json::object();
        j.set("output_column", it.output_column);
        j.set("overwrite", it.overwrite);
        j.set("mode", compute_mode_to_str(it.mode));
        if (it.mode == ComputeMode::Expression) {
            j.set("expression", it.expression);
        } else if (it.mode == ComputeMode::CaseWhen) {
            Json branches = Json::array();
            for (const auto& b : it.case_branches) {
                Json bj = Json::object();
                bj.set("when", PipelineCodec::filter_node_to_json(b.when));
                bj.set("then_expr", b.then_expr);
                branches.push_back(std::move(bj));
            }
            j.set("case_branches", std::move(branches));
            j.set("else_expr", it.else_expr);
        } else {
            j.set("window_func", window_func_to_str(it.window_func));
            j.set("target_column", it.target_column);
            j.set("partition_by", to_string_array(it.partition_by));
            j.set("order_by", sort_specs_to_json(it.order_by));
            j.set("ntile_n", static_cast<int64_t>(it.ntile_n));
            j.set("offset", static_cast<int64_t>(it.offset));
            j.set("default_expr", it.default_expr);
            j.set("frame", window_frame_to_str(it.frame));
            j.set("frame_preceding", static_cast<int64_t>(it.frame_preceding));
            j.set("frame_following", static_cast<int64_t>(it.frame_following));
            if (it.frame == WindowFrameMode::RangeInterval) {
                j.set("range_preceding_value", static_cast<int64_t>(it.range_preceding_value));
                j.set("range_following_value", static_cast<int64_t>(it.range_following_value));
                j.set("range_unit", it.range_unit);
            }
        }
        items.push_back(std::move(j));
    }
    o.set("items", std::move(items));
    return o;
}

Result<ComputeWindowSpec> compute_window_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "派生与窗口步骤配置"));
    ComputeWindowSpec spec;
    const Json* items = j.find("items");
    if (items && !items->is_null()) {
        if (!items->is_array()) {
            return Error::make(ErrorCode::ParseError, "派生计算 items 必须为数组");
        }
        for (const auto& ij : items->as_array()) {
            AURRY_TRY_VOID(require_object(ij, "派生计算项"));
            ComputeItem it;
            AURRY_TRY(out_col, get_string(ij, "output_column", true));
            AURRY_TRY(ov, get_bool(ij, "overwrite", false));
            AURRY_TRY(mode_str, get_string(ij, "mode", true));
            AURRY_TRY(mode, compute_mode_from_str(mode_str));
            it.output_column = std::move(out_col);
            it.overwrite = ov;
            it.mode = mode;

            if (mode == ComputeMode::Expression) {
                AURRY_TRY(expr, get_string(ij, "expression", true));
                it.expression = std::move(expr);
            } else if (mode == ComputeMode::CaseWhen) {
                const Json* brs = ij.find("case_branches");
                if (!brs || !brs->is_array()) {
                    return Error::make(ErrorCode::ParseError, "条件分支计算缺少 case_branches 数组");
                }
                for (const auto& bj : brs->as_array()) {
                    AURRY_TRY_VOID(require_object(bj, "CASE WHEN 分支"));
                    const Json* wh = bj.find("when");
                    if (!wh || wh->is_null()) {
                        return Error::make(ErrorCode::ParseError, "CASE WHEN 分支缺少 when 条件");
                    }
                    AURRY_TRY(when_node, PipelineCodec::filter_node_from_json(*wh));
                    AURRY_TRY(then_expr, get_string(bj, "then_expr", true));
                    it.case_branches.push_back(CaseWhenBranch{std::move(when_node), std::move(then_expr)});
                }
                AURRY_TRY(else_expr, get_string(ij, "else_expr", false, "NULL"));
                it.else_expr = std::move(else_expr);
            } else {
                AURRY_TRY(wf_str, get_string(ij, "window_func", true));
                AURRY_TRY(wf, window_func_from_str(wf_str));
                AURRY_TRY(tc, get_string(ij, "target_column", false));
                AURRY_TRY(pb, get_string_array(ij, "partition_by"));
                AURRY_TRY(ob, sort_specs_from_json(ij, "order_by"));
                AURRY_TRY(nn, get_int32(ij, "ntile_n", 4));
                AURRY_TRY(off, get_int32(ij, "offset", 1));
                AURRY_TRY(def_expr, get_string(ij, "default_expr", false));
                AURRY_TRY(fr_str, get_string(ij, "frame", false, "auto"));
                AURRY_TRY(fr, window_frame_from_str(fr_str));
                AURRY_TRY(fp, get_int32(ij, "frame_preceding", 6));
                AURRY_TRY(ff, get_int32(ij, "frame_following", 0));
                if (fp < -1 || ff < -1) {
                    return Error::make(ErrorCode::ParseError,
                                       "滚动窗口行数 frame_preceding/frame_following 不能小于 -1");
                }
                AURRY_TRY(rpv, get_int32(ij, "range_preceding_value", 7));
                AURRY_TRY(rfv, get_int32(ij, "range_following_value", 0));
                if (rpv < -1 || rfv < -1) {
                    return Error::make(ErrorCode::ParseError,
                                       "RANGE 窗口间隔值 range_preceding_value/range_following_value 不能小于 -1");
                }
                AURRY_TRY(ru, get_string(ij, "range_unit", false, "DAY"));
                it.window_func = wf;
                it.target_column = std::move(tc);
                it.partition_by = std::move(pb);
                it.order_by = std::move(ob);
                it.ntile_n = nn;
                it.offset = off;
                it.default_expr = std::move(def_expr);
                it.frame = fr;
                it.frame_preceding = fp;
                it.frame_following = ff;
                it.range_preceding_value = rpv;
                it.range_following_value = rfv;
                it.range_unit = std::move(ru);
            }
            spec.items.push_back(std::move(it));
        }
    }
    return spec;
}

Json agg_spec_to_json(const AggSpec& a) {
    Json aj = Json::object();
    aj.set("func", agg_func_to_str(a.func));
    aj.set("column", a.column);
    aj.set("alias", a.alias);
    if (a.func == AggFunc::Quantile) {
        aj.set("quantile", a.quantile);
    }
    if (a.func == AggFunc::StringAgg) {
        aj.set("separator", a.separator);
        aj.set("distinct", a.distinct);
    }
    if (a.func == AggFunc::ArgMax || a.func == AggFunc::ArgMin || !a.order_column.empty()) {
        aj.set("order_column", a.order_column);
    }
    if (a.filter.has_value()) {
        aj.set("filter", PipelineCodec::filter_node_to_json(*a.filter));
    }
    return aj;
}

Result<AggSpec> agg_spec_from_json(const Json& aj) {
    AURRY_TRY_VOID(require_object(aj, "聚合指标项"));
    AggSpec a;
    AURRY_TRY(f_str, get_string(aj, "func", true));
    AURRY_TRY(f, agg_func_from_str(f_str));
    AURRY_TRY(col, get_string(aj, "column", false));
    AURRY_TRY(alias, get_string(aj, "alias", false));
    AURRY_TRY(q, get_double(aj, "quantile", 0.95));
    AURRY_TRY(sep, get_string(aj, "separator", false, ","));
    AURRY_TRY(dist, get_bool(aj, "distinct", false));
    AURRY_TRY(ord_col, get_string(aj, "order_column", false));
    if (f == AggFunc::Quantile && (q < 0.0 || q > 1.0)) {
        return Error::make(ErrorCode::ParseError, "分位数 quantile 必须在 [0, 1] 之间");
    }
    if (const Json* flt = aj.find("filter"); flt && !flt->is_null()) {
        AURRY_TRY(fn, PipelineCodec::filter_node_from_json(*flt));
        a.filter = std::move(fn);
    }
    a.func = f;
    a.column = std::move(col);
    a.alias = std::move(alias);
    a.quantile = q;
    a.separator = std::move(sep);
    a.distinct = dist;
    a.order_column = std::move(ord_col);
    return a;
}

Json aggregate_pivot_to_json(const AggregatePivotSpec& spec) {
    Json o = Json::object();
    o.set("mode", agg_mode_to_str(spec.mode));
    o.set("group_by", to_string_array(spec.group_by));
    GroupingMode eff_mode = spec.grouping_mode;
    if (eff_mode == GroupingMode::Standard && spec.rollup) {
        eff_mode = GroupingMode::Rollup;
    }
    o.set("rollup", spec.rollup || eff_mode == GroupingMode::Rollup);
    if (eff_mode != GroupingMode::Standard) {
        o.set("grouping_mode", grouping_mode_to_str(eff_mode));
    }
    if (!spec.grouping_sets.empty()) {
        Json gsets = Json::array();
        for (const auto& gs : spec.grouping_sets) {
            gsets.push_back(to_string_array(gs));
        }
        o.set("grouping_sets", std::move(gsets));
    }

    Json aggs = Json::array();
    for (const auto& a : spec.aggregations) {
        aggs.push_back(agg_spec_to_json(a));
    }
    o.set("aggregations", std::move(aggs));
    o.set("having", spec.having.has_value()
                        ? PipelineCodec::filter_node_to_json(*spec.having)
                        : Json(nullptr));

    Json pv = Json::object();
    pv.set("row_keys", to_string_array(spec.pivot.row_keys));
    pv.set("pivot_column", spec.pivot.pivot_column);
    pv.set("value_column", spec.pivot.value_column);
    pv.set("agg_func", agg_func_to_str(spec.pivot.agg_func));
    pv.set("in_values", to_string_array(spec.pivot.in_values));
    if (!spec.pivot.aggregations.empty()) {
        Json pv_aggs = Json::array();
        for (const auto& a : spec.pivot.aggregations) {
            pv_aggs.push_back(agg_spec_to_json(a));
        }
        pv.set("aggregations", std::move(pv_aggs));
    }
    o.set("pivot", std::move(pv));

    Json upv = Json::object();
    upv.set("unpivot_columns", to_string_array(spec.unpivot.unpivot_columns));
    upv.set("name_column", spec.unpivot.name_column);
    upv.set("value_column", spec.unpivot.value_column);
    upv.set("include_nulls", spec.unpivot.include_nulls);
    o.set("unpivot", std::move(upv));
    return o;
}

Result<AggregatePivotSpec> aggregate_pivot_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "分组汇总与透视步骤配置"));
    AggregatePivotSpec spec;
    AURRY_TRY(mode_str, get_string(j, "mode", false, "group_by"));
    AURRY_TRY(mode, agg_mode_from_str(mode_str));
    AURRY_TRY(gb, get_string_array(j, "group_by"));
    AURRY_TRY(rollup, get_bool(j, "rollup", false));
    spec.mode = mode;
    spec.group_by = std::move(gb);
    spec.rollup = rollup;

    if (const Json* gm = j.find("grouping_mode"); gm && !gm->is_null()) {
        AURRY_TRY(gm_str, get_string(j, "grouping_mode", false, "standard"));
        AURRY_TRY(parsed_gm, grouping_mode_from_str(gm_str));
        spec.grouping_mode = parsed_gm;
        if (parsed_gm == GroupingMode::Rollup) {
            spec.rollup = true;
        }
    } else if (spec.rollup) {
        spec.grouping_mode = GroupingMode::Rollup;
    }

    if (const Json* gsets = j.find("grouping_sets"); gsets && !gsets->is_null()) {
        if (!gsets->is_array()) {
            return Error::make(ErrorCode::ParseError, "grouping_sets 必须为二维字符串数组");
        }
        for (const auto& elem : gsets->as_array()) {
            if (!elem.is_array()) {
                return Error::make(ErrorCode::ParseError, "grouping_sets 中每个元素必须为字符串数组");
            }
            std::vector<std::string> one_set;
            one_set.reserve(elem.as_array().size());
            for (const auto& col_item : elem.as_array()) {
                if (!col_item.is_string()) {
                    return Error::make(ErrorCode::ParseError, "grouping_sets 列名必须为字符串");
                }
                one_set.push_back(col_item.as_string());
            }
            spec.grouping_sets.push_back(std::move(one_set));
        }
    }

    const Json* aggs = j.find("aggregations");
    if (aggs && !aggs->is_null()) {
        if (!aggs->is_array()) {
            return Error::make(ErrorCode::ParseError, "聚合指标 aggregations 必须为数组");
        }
        for (const auto& aj : aggs->as_array()) {
            AURRY_TRY(a, agg_spec_from_json(aj));
            spec.aggregations.push_back(std::move(a));
        }
    }

    const Json* hav = j.find("having");
    if (hav && !hav->is_null()) {
        AURRY_TRY(hn, PipelineCodec::filter_node_from_json(*hav));
        spec.having = std::move(hn);
    }

    if (const Json* pv = j.find("pivot"); pv && !pv->is_null()) {
        AURRY_TRY_VOID(require_object(*pv, "透视配置 pivot"));
        AURRY_TRY(rk, get_string_array(*pv, "row_keys"));
        AURRY_TRY(pc, get_string(*pv, "pivot_column", false));
        AURRY_TRY(vc, get_string(*pv, "value_column", false));
        AURRY_TRY(af_str, get_string(*pv, "agg_func", false, "sum"));
        AURRY_TRY(af, agg_func_from_str(af_str));
        AURRY_TRY(inv, get_string_array(*pv, "in_values"));
        spec.pivot.row_keys = std::move(rk);
        spec.pivot.pivot_column = std::move(pc);
        spec.pivot.value_column = std::move(vc);
        spec.pivot.agg_func = af;
        spec.pivot.in_values = std::move(inv);
        if (const Json* pv_aggs = pv->find("aggregations"); pv_aggs && !pv_aggs->is_null()) {
            if (!pv_aggs->is_array()) {
                return Error::make(ErrorCode::ParseError, "透视聚合指标 pivot.aggregations 必须为数组");
            }
            for (const auto& aj : pv_aggs->as_array()) {
                AURRY_TRY(a, agg_spec_from_json(aj));
                spec.pivot.aggregations.push_back(std::move(a));
            }
        }
    }

    if (const Json* upv = j.find("unpivot"); upv && !upv->is_null()) {
        AURRY_TRY_VOID(require_object(*upv, "逆透视配置 unpivot"));
        AURRY_TRY(uc, get_string_array(*upv, "unpivot_columns"));
        AURRY_TRY(nc, get_string(*upv, "name_column", false, "指标名称"));
        AURRY_TRY(vc, get_string(*upv, "value_column", false, "指标值"));
        AURRY_TRY(inc, get_bool(*upv, "include_nulls", false));
        spec.unpivot.unpivot_columns = std::move(uc);
        spec.unpivot.name_column = std::move(nc);
        spec.unpivot.value_column = std::move(vc);
        spec.unpivot.include_nulls = inc;
    }

    return spec;
}

Json join_set_op_to_json(const JoinSetOpSpec& spec) {
    Json o = Json::object();
    o.set("mode", spec.mode == JoinSetMode::Join ? "join" : "set_op");
    o.set("right_source", spec.right_source);
    o.set("join_type", join_type_to_str(spec.join_type));
    Json keys = Json::array();
    for (const auto& k : spec.keys) {
        Json kj = Json::object();
        kj.set("left_column", k.left_column);
        kj.set("right_column", k.right_column);
        kj.set("null_safe", k.null_safe);
        kj.set("op", join_op_to_str(k.op));
        keys.push_back(std::move(kj));
    }
    o.set("keys", std::move(keys));
    o.set("right_prefix", spec.right_prefix);
    o.set("select_right_columns", to_string_array(spec.select_right_columns));
    o.set("set_op", set_op_to_str(spec.set_op));
    o.set("by_name", spec.by_name);
    return o;
}

Result<JoinSetOpSpec> join_set_op_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "多表关联与集合步骤配置"));
    JoinSetOpSpec spec;
    AURRY_TRY(mode_str, get_string(j, "mode", false, "join"));
    if (mode_str == "join") {
        spec.mode = JoinSetMode::Join;
    } else if (mode_str == "set_op") {
        spec.mode = JoinSetMode::SetOp;
    } else {
        return Error::make(ErrorCode::ParseError, "不支持的关联/集合模式：" + mode_str);
    }

    AURRY_TRY(rs, get_string(j, "right_source", false));
    AURRY_TRY(jt_str, get_string(j, "join_type", false, "left"));
    AURRY_TRY(jt, join_type_from_str(jt_str));
    AURRY_TRY(rp, get_string(j, "right_prefix", false, "右_"));
    AURRY_TRY(src_cols, get_string_array(j, "select_right_columns"));
    AURRY_TRY(so_str, get_string(j, "set_op", false, "union_all"));
    AURRY_TRY(so, set_op_from_str(so_str));
    AURRY_TRY(bn, get_bool(j, "by_name", true));

    spec.right_source = std::move(rs);
    spec.join_type = jt;
    spec.right_prefix = std::move(rp);
    spec.select_right_columns = std::move(src_cols);
    spec.set_op = so;
    spec.by_name = bn;

    const Json* keys = j.find("keys");
    if (keys && !keys->is_null()) {
        if (!keys->is_array()) {
            return Error::make(ErrorCode::ParseError, "关联键 keys 必须为数组");
        }
        for (const auto& kj : keys->as_array()) {
            AURRY_TRY_VOID(require_object(kj, "关联键项"));
            JoinKeyPair kp;
            AURRY_TRY(lc, get_string(kj, "left_column", true));
            AURRY_TRY(rc, get_string(kj, "right_column", true));
            AURRY_TRY(ns, get_bool(kj, "null_safe", false));
            AURRY_TRY(op_str, get_string(kj, "op", false, "eq"));
            AURRY_TRY(op, join_op_from_str(op_str));
            kp.left_column = std::move(lc);
            kp.right_column = std::move(rc);
            kp.null_safe = ns;
            kp.op = op;
            spec.keys.push_back(std::move(kp));
        }
    }
    return spec;
}

Json dedupe_sample_to_json(const DedupeSampleSpec& spec) {
    Json o = Json::object();
    std::string_view m = "deduplicate";
    if (spec.mode == DedupeSampleMode::FindDuplicates) m = "find_duplicates";
    else if (spec.mode == DedupeSampleMode::Sample) m = "sample";
    o.set("mode", m);
    o.set("key_columns", to_string_array(spec.key_columns));
    o.set("keep", spec.keep == KeepWhich::First ? "first" : "last");
    o.set("order_by", sort_specs_to_json(spec.order_by));
    o.set("dup_output_mode",
          spec.dup_output_mode == DupOutputMode::IsolateOnly ? "isolate_only" : "flag_all");
    o.set("min_dup_count", static_cast<int64_t>(spec.min_dup_count));
    std::string_view sm = "random";
    if (spec.sample_method == SampleMethod::Systematic) sm = "systematic";
    else if (spec.sample_method == SampleMethod::Stratified) sm = "stratified";
    o.set("sample_method", sm);
    o.set("sample_size_mode",
          spec.sample_size_mode == SampleSizeMode::Count ? "count" : "percent");
    o.set("sample_value", spec.sample_value);
    o.set("seed", spec.seed);
    o.set("stratify_columns", to_string_array(spec.stratify_columns));
    return o;
}

Result<DedupeSampleSpec> dedupe_sample_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "去重查重与抽样步骤配置"));
    DedupeSampleSpec spec;
    AURRY_TRY(mode_str, get_string(j, "mode", false, "deduplicate"));
    if (mode_str == "deduplicate") spec.mode = DedupeSampleMode::Deduplicate;
    else if (mode_str == "find_duplicates") spec.mode = DedupeSampleMode::FindDuplicates;
    else if (mode_str == "sample") spec.mode = DedupeSampleMode::Sample;
    else return Error::make(ErrorCode::ParseError, "不支持的去重/抽样模式：" + mode_str);

    AURRY_TRY(kc, get_string_array(j, "key_columns"));
    AURRY_TRY(keep_str, get_string(j, "keep", false, "first"));
    if (keep_str == "first") spec.keep = KeepWhich::First;
    else if (keep_str == "last") spec.keep = KeepWhich::Last;
    else return Error::make(ErrorCode::ParseError, "不支持的去重保留策略：" + keep_str);

    AURRY_TRY(ob, sort_specs_from_json(j, "order_by"));
    AURRY_TRY(dom_str, get_string(j, "dup_output_mode", false, "isolate_only"));
    if (dom_str == "isolate_only") spec.dup_output_mode = DupOutputMode::IsolateOnly;
    else if (dom_str == "flag_all") spec.dup_output_mode = DupOutputMode::FlagAll;
    else return Error::make(ErrorCode::ParseError, "不支持的查重输出模式：" + dom_str);

    AURRY_TRY(mdc, get_int32(j, "min_dup_count", 2));
    if (mdc < 1) {
        return Error::make(ErrorCode::ParseError, "最小重复次数 min_dup_count 必须 >= 1");
    }

    AURRY_TRY(sm_str, get_string(j, "sample_method", false, "random"));
    if (sm_str == "random") spec.sample_method = SampleMethod::Random;
    else if (sm_str == "systematic") spec.sample_method = SampleMethod::Systematic;
    else if (sm_str == "stratified") spec.sample_method = SampleMethod::Stratified;
    else return Error::make(ErrorCode::ParseError, "不支持的抽样方法：" + sm_str);

    AURRY_TRY(ssm_str, get_string(j, "sample_size_mode", false, "count"));
    if (ssm_str == "count") spec.sample_size_mode = SampleSizeMode::Count;
    else if (ssm_str == "percent") spec.sample_size_mode = SampleSizeMode::Percent;
    else return Error::make(ErrorCode::ParseError, "不支持的抽样规模类型：" + ssm_str);

    AURRY_TRY(sv, get_double(j, "sample_value", 100.0));
    AURRY_TRY(seed, get_int64(j, "seed", 42));
    AURRY_TRY(sc, get_string_array(j, "stratify_columns"));

    spec.key_columns = std::move(kc);
    spec.order_by = std::move(ob);
    spec.min_dup_count = mdc;
    spec.sample_value = sv;
    spec.seed = seed;
    spec.stratify_columns = std::move(sc);
    return spec;
}

Json sort_slice_to_json(const SortSliceSpec& spec) {
    Json o = Json::object();
    o.set("sort_keys", sort_specs_to_json(spec.sort_keys));
    o.set("slice_mode", slice_mode_to_str(spec.slice_mode));
    o.set("limit", spec.limit);
    o.set("offset", spec.offset);
    o.set("rank_column", spec.rank_column);
    if (!spec.partition_by.empty()) {
        o.set("partition_by", to_string_array(spec.partition_by));
    }
    return o;
}

Result<SortSliceSpec> sort_slice_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "排序与切片步骤配置"));
    SortSliceSpec spec;
    AURRY_TRY(sk, sort_specs_from_json(j, "sort_keys"));
    AURRY_TRY(sm_str, get_string(j, "slice_mode", false, "none"));
    AURRY_TRY(sm, slice_mode_from_str(sm_str));
    AURRY_TRY(lim, get_int64(j, "limit", 100));
    AURRY_TRY(off, get_int64(j, "offset", 0));
    AURRY_TRY(rc, get_string(j, "rank_column", false));
    AURRY_TRY(pb, get_string_array(j, "partition_by"));
    if (lim < 0 || off < 0) {
        return Error::make(ErrorCode::ParseError, "切片 limit 与 offset 不能为负数");
    }
    spec.sort_keys = std::move(sk);
    spec.slice_mode = sm;
    spec.limit = lim;
    spec.offset = off;
    spec.rank_column = std::move(rc);
    spec.partition_by = std::move(pb);
    return spec;
}

Json raw_sql_to_json(const RawSqlSpec& spec) {
    Json o = Json::object();
    o.set("sql", spec.sql);
    return o;
}

Result<RawSqlSpec> raw_sql_from_json(const Json& j) {
    AURRY_TRY_VOID(require_object(j, "原生 SQL 步骤配置"));
    AURRY_TRY(sql, get_string(j, "sql", true));
    return RawSqlSpec{std::move(sql)};
}

} // namespace

// ============================================================================
// PipelineCodec 公共方法实现
// ============================================================================

Json PipelineCodec::filter_node_to_json(const FilterNode& node) {
    Json o = Json::object();
    if (node.is_group) {
        o.set("node_type", "group");
        o.set("logic", node.logic == LogicOp::And ? "AND" : "OR");
        o.set("negate", node.negate);
        Json ch = Json::array();
        for (const auto& c : node.children) {
            ch.push_back(filter_node_to_json(c));
        }
        o.set("children", std::move(ch));
    } else {
        o.set("node_type", "condition");
        o.set("column", node.column);
        o.set("op", filter_op_to_str(node.op));
        o.set("compare_to_column", node.compare_to_column);
        o.set("value", node.value);
        o.set("value2", node.value2);
        o.set("values", to_string_array(node.values));
        o.set("value_type", node.value_type);
        o.set("case_sensitive", node.case_sensitive);
    }
    return o;
}

Result<FilterNode> PipelineCodec::filter_node_from_json(const Json& json) {
    return filter_node_from_json_impl(json, 0);
}

Json PipelineCodec::step_to_json(const PipelineStep& step) {
    Json o = Json::object();
    o.set("id", step.id);
    o.set("kind", step_kind_to_str(step.kind));
    o.set("label", step.label);
    o.set("enabled", step.enabled);

    switch (step.kind) {
        case StepKind::ColumnOps:
            o.set("spec", column_ops_to_json(std::get<ColumnOpsSpec>(step.spec)));
            break;
        case StepKind::Filter:
            o.set("spec", filter_spec_to_json(std::get<FilterSpec>(step.spec)));
            break;
        case StepKind::ComputeWindow:
            o.set("spec", compute_window_to_json(std::get<ComputeWindowSpec>(step.spec)));
            break;
        case StepKind::AggregatePivot:
            o.set("spec", aggregate_pivot_to_json(std::get<AggregatePivotSpec>(step.spec)));
            break;
        case StepKind::JoinSetOp:
            o.set("spec", join_set_op_to_json(std::get<JoinSetOpSpec>(step.spec)));
            break;
        case StepKind::DedupeSample:
            o.set("spec", dedupe_sample_to_json(std::get<DedupeSampleSpec>(step.spec)));
            break;
        case StepKind::SortSlice:
            o.set("spec", sort_slice_to_json(std::get<SortSliceSpec>(step.spec)));
            break;
        case StepKind::RawSql:
            o.set("spec", raw_sql_to_json(std::get<RawSqlSpec>(step.spec)));
            break;
    }
    return o;
}

Result<PipelineStep> PipelineCodec::step_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "流水线步骤"));
    PipelineStep step;
    AURRY_TRY(id, get_string(json, "id", false));
    AURRY_TRY(kind_str, get_string(json, "kind", true));
    AURRY_TRY(kind, step_kind_from_str(kind_str));
    AURRY_TRY(label, get_string(json, "label", false));
    AURRY_TRY(enabled, get_bool(json, "enabled", true));

    const Json* spec = json.find("spec");
    if (!spec || spec->is_null()) {
        return Error::make(ErrorCode::ParseError, "流水线步骤缺少 spec 配置对象");
    }

    step.id = std::move(id);
    step.kind = kind;
    step.label = std::move(label);
    step.enabled = enabled;

    switch (kind) {
        case StepKind::ColumnOps: {
            AURRY_TRY(s, column_ops_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::Filter: {
            AURRY_TRY(s, filter_spec_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::ComputeWindow: {
            AURRY_TRY(s, compute_window_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::AggregatePivot: {
            AURRY_TRY(s, aggregate_pivot_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::JoinSetOp: {
            AURRY_TRY(s, join_set_op_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::DedupeSample: {
            AURRY_TRY(s, dedupe_sample_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::SortSlice: {
            AURRY_TRY(s, sort_slice_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
        case StepKind::RawSql: {
            AURRY_TRY(s, raw_sql_from_json(*spec));
            step.spec = std::move(s);
            break;
        }
    }
    return step;
}

Json PipelineCodec::pipeline_to_json(const PipelineDef& pipeline) {
    Json o = Json::object();
    o.set("version", static_cast<int64_t>(pipeline.version));
    o.set("source_relation", pipeline.source_relation);
    Json steps = Json::array();
    for (const auto& s : pipeline.steps) {
        steps.push_back(step_to_json(s));
    }
    o.set("steps", std::move(steps));
    return o;
}

Result<PipelineDef> PipelineCodec::pipeline_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "流水线定义"));
    PipelineDef def;
    AURRY_TRY(ver, get_int32(json, "version", 1));
    if (ver != 1) {
        return Error::make(ErrorCode::ParseError,
                           "不支持的流水线协议版本：" + std::to_string(ver));
    }
    AURRY_TRY(src, get_string(json, "source_relation", true));
    def.version = ver;
    def.source_relation = std::move(src);

    const Json* steps = json.find("steps");
    if (steps && !steps->is_null()) {
        if (!steps->is_array()) {
            return Error::make(ErrorCode::ParseError, "流水线 steps 字段必须为数组");
        }
        def.steps.reserve(steps->as_array().size());
        for (const auto& sj : steps->as_array()) {
            AURRY_TRY(st, step_from_json(sj));
            def.steps.push_back(std::move(st));
        }
    }
    return def;
}

Json PipelineCodec::hierarchy_to_json(const DimensionHierarchy& h) {
    Json o = Json::object();
    o.set("id", h.id);
    o.set("name", h.name);
    o.set("source_relation", h.source_relation);
    o.set("kind", h.kind == HierarchyKind::ColumnPath ? "column_path" : "date_part");
    Json lvls = Json::array();
    for (const auto& l : h.levels) {
        Json lj = Json::object();
        lj.set("label", l.label);
        lj.set("column", l.column);
        lj.set("date_part", l.date_part);
        lvls.push_back(std::move(lj));
    }
    o.set("levels", std::move(lvls));
    o.set("date_column", h.date_column);
    return o;
}

Result<DimensionHierarchy> PipelineCodec::hierarchy_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "维度层级定义"));
    DimensionHierarchy h;
    AURRY_TRY(id, get_string(json, "id", false));
    AURRY_TRY(name, get_string(json, "name", true));
    AURRY_TRY(src, get_string(json, "source_relation", false));
    AURRY_TRY(kind_str, get_string(json, "kind", false, "column_path"));
    if (kind_str == "column_path") h.kind = HierarchyKind::ColumnPath;
    else if (kind_str == "date_part") h.kind = HierarchyKind::DatePart;
    else return Error::make(ErrorCode::ParseError, "不支持的维度层级类型：" + kind_str);

    AURRY_TRY(dc, get_string(json, "date_column", false));
    h.id = std::move(id);
    h.name = std::move(name);
    h.source_relation = std::move(src);
    h.date_column = std::move(dc);

    const Json* lvls = json.find("levels");
    if (lvls && !lvls->is_null()) {
        if (!lvls->is_array()) {
            return Error::make(ErrorCode::ParseError, "维度层级 levels 字段必须为数组");
        }
        for (const auto& lj : lvls->as_array()) {
            AURRY_TRY_VOID(require_object(lj, "维度层级项"));
            HierarchyLevel lvl;
            AURRY_TRY(lbl, get_string(lj, "label", false));
            AURRY_TRY(col, get_string(lj, "column", false));
            AURRY_TRY(dp, get_string(lj, "date_part", false));
            if (h.kind == HierarchyKind::DatePart && !dp.empty() &&
                dp != "year" && dp != "quarter" && dp != "month" && dp != "day") {
                return Error::make(ErrorCode::ParseError, "不支持的日期层级粒度：" + dp);
            }
            lvl.label = std::move(lbl);
            lvl.column = std::move(col);
            lvl.date_part = std::move(dp);
            h.levels.push_back(std::move(lvl));
        }
    }
    return h;
}

Json PipelineCodec::drill_state_to_json(const DrillState& state) {
    Json o = Json::object();
    o.set("active", state.active);
    o.set("hierarchy_id", state.hierarchy_id);
    o.set("current_level", static_cast<int64_t>(state.current_level));
    Json filters = Json::array();
    for (const auto& pf : state.path_filters) {
        Json fj = Json::object();
        fj.set("level_index", static_cast<int64_t>(pf.level_index));
        fj.set("label", pf.label);
        fj.set("value", pf.value);
        fj.set("is_null", pf.is_null);
        filters.push_back(std::move(fj));
    }
    o.set("path_filters", std::move(filters));
    return o;
}

Result<DrillState> PipelineCodec::drill_state_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "钻取状态"));
    DrillState s;
    AURRY_TRY(active, get_bool(json, "active", false));
    AURRY_TRY(hid, get_string(json, "hierarchy_id", false));
    AURRY_TRY(cl, get_int32(json, "current_level", 0));
    if (cl < 0) {
        return Error::make(ErrorCode::ParseError, "钻取当前层级 current_level 不能为负数");
    }
    s.active = active;
    s.hierarchy_id = std::move(hid);
    s.current_level = cl;

    const Json* pfs = json.find("path_filters");
    if (pfs && !pfs->is_null()) {
        if (!pfs->is_array()) {
            return Error::make(ErrorCode::ParseError, "钻取路径 path_filters 必须为数组");
        }
        for (const auto& fj : pfs->as_array()) {
            AURRY_TRY_VOID(require_object(fj, "钻取路径筛选项"));
            DrillPathFilter pf;
            AURRY_TRY(li, get_int32(fj, "level_index", 0));
            AURRY_TRY(lbl, get_string(fj, "label", false));
            AURRY_TRY(val, get_string(fj, "value", false));
            AURRY_TRY(isn, get_bool(fj, "is_null", false));
            if (li < 0) {
                return Error::make(ErrorCode::ParseError, "钻取路径 level_index 不能为负数");
            }
            pf.level_index = li;
            pf.label = std::move(lbl);
            pf.value = std::move(val);
            pf.is_null = isn;
            s.path_filters.push_back(std::move(pf));
        }
    }
    return s;
}

Json PipelineCodec::diff_spec_to_json(const TableDiffSpec& spec) {
    Json o = Json::object();
    o.set("left_relation", spec.left_relation);
    o.set("right_relation", spec.right_relation);
    o.set("key_columns", to_string_array(spec.key_columns));
    o.set("compare_columns", to_string_array(spec.compare_columns));
    o.set("numeric_tolerance", spec.numeric_tolerance);
    o.set("ignore_whitespace", spec.ignore_whitespace);
    o.set("ignore_case", spec.ignore_case);
    o.set("status_filter", spec.status_filter);
    if (spec.allow_key_only_diff) {
        o.set("allow_key_only_diff", true);
    }
    return o;
}

Result<TableDiffSpec> PipelineCodec::diff_spec_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "表对比配置"));
    TableDiffSpec spec;
    AURRY_TRY(lr, get_string(json, "left_relation", true));
    AURRY_TRY(rr, get_string(json, "right_relation", true));
    AURRY_TRY(kc, get_string_array(json, "key_columns"));
    AURRY_TRY(cc, get_string_array(json, "compare_columns"));
    AURRY_TRY(tol, get_double(json, "numeric_tolerance", 0.0));
    AURRY_TRY(iw, get_bool(json, "ignore_whitespace", false));
    AURRY_TRY(ic, get_bool(json, "ignore_case", false));
    AURRY_TRY(sf, get_string(json, "status_filter", false));
    AURRY_TRY(key_only, get_bool(json, "allow_key_only_diff", false));
    if (tol < 0.0) {
        return Error::make(ErrorCode::ParseError, "数值容差 numeric_tolerance 不能为负数");
    }
    if (!sf.empty() && sf != "新增" && sf != "删除" && sf != "变更" && sf != "一致") {
        return Error::make(ErrorCode::ParseError, "不支持的对比状态筛选值：" + sf);
    }
    spec.left_relation = std::move(lr);
    spec.right_relation = std::move(rr);
    spec.key_columns = std::move(kc);
    spec.compare_columns = std::move(cc);
    spec.numeric_tolerance = tol;
    spec.ignore_whitespace = iw;
    spec.ignore_case = ic;
    spec.status_filter = std::move(sf);
    spec.allow_key_only_diff = key_only;
    return spec;
}

Json PipelineCodec::chart_spec_to_json(const ChartSpec& chart) {
    Json o = Json::object();
    std::string_view ct = "bar";
    switch (chart.type) {
        case ChartType::Bar: ct = "bar"; break;
        case ChartType::Line: ct = "line"; break;
        case ChartType::Scatter: ct = "scatter"; break;
        case ChartType::Boxplot: ct = "boxplot"; break;
    }
    o.set("type", ct);
    o.set("x_column", chart.x_column);
    o.set("y_column", chart.y_column);
    o.set("group_column", chart.group_column);
    o.set("title", chart.title);
    return o;
}

Result<ChartSpec> PipelineCodec::chart_spec_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "图表配置"));
    ChartSpec c;
    AURRY_TRY(ct_str, get_string(json, "type", false, "bar"));
    if (ct_str == "bar") c.type = ChartType::Bar;
    else if (ct_str == "line") c.type = ChartType::Line;
    else if (ct_str == "scatter") c.type = ChartType::Scatter;
    else if (ct_str == "boxplot") c.type = ChartType::Boxplot;
    else return Error::make(ErrorCode::ParseError, "不支持的图表类型：" + ct_str);

    AURRY_TRY(x, get_string(json, "x_column", false));
    AURRY_TRY(y, get_string(json, "y_column", false));
    AURRY_TRY(g, get_string(json, "group_column", false));
    AURRY_TRY(t, get_string(json, "title", false));
    c.x_column = std::move(x);
    c.y_column = std::move(y);
    c.group_column = std::move(g);
    c.title = std::move(t);
    return c;
}

Json PipelineCodec::sheet_view_state_to_json(const SheetViewState& vs) {
    Json o = Json::object();
    o.set("frozen_columns", static_cast<int64_t>(vs.frozen_columns));
    o.set("active_preview_step", static_cast<int64_t>(vs.active_preview_step));
    o.set("show_chart", vs.show_chart);
    o.set("chart", chart_spec_to_json(vs.chart));
    return o;
}

Result<SheetViewState> PipelineCodec::sheet_view_state_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "工作表视图状态"));
    SheetViewState vs;
    AURRY_TRY(fc, get_int32(json, "frozen_columns", 0));
    AURRY_TRY(aps, get_int32(json, "active_preview_step", -1));
    AURRY_TRY(sc, get_bool(json, "show_chart", false));
    if (fc < 0) {
        return Error::make(ErrorCode::ParseError, "冻结列数 frozen_columns 不能为负数");
    }
    vs.frozen_columns = fc;
    vs.active_preview_step = aps;
    vs.show_chart = sc;
    if (const Json* ch = json.find("chart"); ch && !ch->is_null()) {
        AURRY_TRY(parsed_chart, chart_spec_from_json(*ch));
        vs.chart = std::move(parsed_chart);
    }
    return vs;
}

Json PipelineCodec::sql_param_to_json(const SqlParamDef& param) {
    Json o = Json::object();
    o.set("name", param.name);
    o.set("value_type", param.value_type);
    o.set("value", param.value);
    return o;
}

Result<SqlParamDef> PipelineCodec::sql_param_from_json(const Json& json) {
    AURRY_TRY_VOID(require_object(json, "SQL 参数定义"));
    SqlParamDef p;
    AURRY_TRY(name, get_string(json, "name", true));
    AURRY_TRY(vt, get_string(json, "value_type", false, "text"));
    AURRY_TRY(val, get_string(json, "value", false));
    p.name = std::move(name);
    p.value_type = std::move(vt);
    p.value = std::move(val);
    return p;
}

} // namespace aurry
