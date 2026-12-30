#pragma once

#include "core/types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace aurry {

// ============================================================================
// 通用排序与筛选条件树（复用于 Filter / ComputeWindow CASE / Aggregate HAVING）
// ============================================================================

struct SortSpec {
    std::string column;
    bool ascending = true;
    bool nulls_first = false;
};

enum class FilterOp : uint8_t {
    Eq = 0,
    Neq,
    Gt,
    Gte,
    Lt,
    Lte,
    Between,
    NotBetween,
    Contains,
    NotContains,
    StartsWith,
    EndsWith,
    Regex,
    NotRegex,
    IsNull,
    IsNotNull,
    IsBlank,
    IsNotBlank,
    InList,
    NotInList,
};

enum class LogicOp : uint8_t {
    And = 0,
    Or = 1,
};

struct FilterNode {
    bool is_group = false;
    // Group 字段
    LogicOp logic = LogicOp::And;
    bool negate = false;
    std::vector<FilterNode> children;

    // Condition 字段
    std::string column;
    FilterOp op = FilterOp::Eq;
    bool compare_to_column = false;
    std::string value;
    std::string value2;
    std::vector<std::string> values; // 用于 InList / NotInList（含剪贴板批量粘贴）
    std::string value_type = "text"; // "text" | "number" | "bool" | "date" | "timestamp"
    bool case_sensitive = false;

    static FilterNode make_group(LogicOp l = LogicOp::And, bool neg = false) {
        FilterNode n;
        n.is_group = true;
        n.logic = l;
        n.negate = neg;
        return n;
    }

    static FilterNode make_condition(std::string col, FilterOp op, std::string val = {},
                                     std::string vtype = "text") {
        FilterNode n;
        n.is_group = false;
        n.column = std::move(col);
        n.op = op;
        n.value = std::move(val);
        n.value_type = std::move(vtype);
        return n;
    }
};

// ============================================================================
// 8 大正交零代码 SQL 原语步骤定义
// ============================================================================

enum class StepKind : uint8_t {
    ColumnOps = 0,      // (1) 列管理与清洗
    Filter = 1,         // (2) 条件筛选
    ComputeWindow = 2,  // (3) 派生计算与可视化窗口函数
    AggregatePivot = 3, // (4) 分组汇总与透视/逆透视
    JoinSetOp = 4,      // (5) 多表关联与集合运算
    DedupeSample = 5,   // (6) 去重、查重与可复现抽样
    SortSlice = 6,      // (7) 排序与切片
    RawSql = 7,         // (8) 内联原生 SQL 节点
};

[[nodiscard]] inline std::string_view step_kind_label_zh(StepKind k) noexcept {
    switch (k) {
        case StepKind::ColumnOps: return "列管理与清洗";
        case StepKind::Filter: return "条件筛选";
        case StepKind::ComputeWindow: return "派生与窗口计算";
        case StepKind::AggregatePivot: return "分组汇总与透视";
        case StepKind::JoinSetOp: return "多表关联与集合";
        case StepKind::DedupeSample: return "去重查重与抽样";
        case StepKind::SortSlice: return "排序与切片";
        case StepKind::RawSql: return "原生 SQL 节点";
    }
    return "未知步骤";
}

// --- (1) ColumnOps ---
enum class ColumnActionKind : uint8_t {
    Rename = 0,
    Cast,
    FillNull,
    Trim,
    RegexReplace,
    Split,
    Upper,
    Lower,
    JsonExtract,
    DateTrunc,
    NullIfBlank,
    FillFromColumn,
};

struct SplitPartSpec {
    int32_t index = 1; // 1-based SPLIT_PART 下标
    std::string output_column;
};

struct ColumnAction {
    ColumnActionKind op = ColumnActionKind::Rename;
    std::string column;
    std::string new_name;               // Rename
    std::string target_type;            // Cast (如 DECIMAL(18,2), BIGINT, DATE, VARCHAR)
    bool safe_try_cast = true;          // 默认 TRY_CAST 安全转换
    std::string fill_value;             // FillNull
    std::string value_type = "text";    // FillNull 字面量类型
    std::string trim_mode = "both";     // "both" | "left" | "right"
    std::string pattern;                // RegexReplace
    std::string replacement;            // RegexReplace
    bool regex_global = true;           // RegexReplace 'g' 标志
    std::string delimiter;              // Split
    std::vector<SplitPartSpec> parts;   // Split
    bool clean_numeric = false;         // Cast: 数值转换前自动清理千分位逗号/货币符号/空白/括号负数
    std::string parse_format;           // Cast: 日期/时间解析格式（STRPTIME，为空则按默认转换）
    std::string json_path;              // JsonExtract: JSONPath ($.a.b) 或嵌套 STRUCT/LIST 路径 (a.b[1])
    bool json_extract_as_string = true; // JsonExtract: true -> json_extract_string, false -> json_extract
    std::string output_column;          // JsonExtract / DateTrunc: 可选输出列名（为空或等于 column 则原地替换）
    std::string date_trunc_unit = "day"; // DateTrunc: microsecond/millisecond/second/minute/hour/day/week/month/quarter/year
    std::string fallback_column;        // FillFromColumn: COALESCE 后备列名
};

struct ColumnOpsSpec {
    std::vector<std::string> selected_columns; // 非空时按此顺序仅保留所选列
    std::vector<std::string> hidden_columns;   // 当 selected_columns 为空时使用 EXCLUDE 隐藏
    std::vector<ColumnAction> actions;
};

// --- (2) Filter ---
struct FilterSpec {
    FilterNode root = FilterNode::make_group(LogicOp::And, false);
};

// --- (3) ComputeWindow ---
enum class ComputeMode : uint8_t {
    Expression = 0,
    CaseWhen = 1,
    Window = 2,
};

enum class WindowFunc : uint8_t {
    RowNumber = 0,
    Rank,
    DenseRank,
    Ntile,
    Sum,
    Avg,
    Count,
    Min,
    Max,
    PctOfGroup,
    RunningSum,
    Lag,
    Lead,
    FirstValue,
    LastValue,
    CumulativePct,
    PctChange,
};

enum class WindowFrameMode : uint8_t {
    Auto = 0,
    UnboundedPrecedingToCurrent,
    UnboundedPrecedingToUnboundedFollowing,
    SlidingRows = 3,
    RangeInterval = 4,
};

struct CaseWhenBranch {
    FilterNode when;
    std::string then_expr; // DuckDB 表达式，如 "'高'" 或 "\"amount\" * 0.1"
};

struct ComputeItem {
    std::string output_column;
    bool overwrite = false;
    ComputeMode mode = ComputeMode::Expression;
    // Expression
    std::string expression;
    // CaseWhen
    std::vector<CaseWhenBranch> case_branches;
    std::string else_expr = "NULL";
    // Window
    WindowFunc window_func = WindowFunc::RowNumber;
    std::string target_column;
    std::vector<std::string> partition_by;
    std::vector<SortSpec> order_by;
    int32_t ntile_n = 4;
    int32_t offset = 1;
    std::string default_expr;
    WindowFrameMode frame = WindowFrameMode::Auto;
    int32_t frame_preceding = 6; // SlidingRows: 前 N 行（-1 = UNBOUNDED PRECEDING, 0 = CURRENT ROW）
    int32_t frame_following = 0; // SlidingRows: 后 M 行（-1 = UNBOUNDED FOLLOWING, 0 = CURRENT ROW）
    int32_t range_preceding_value = 7; // RangeInterval: 前 N 单位（-1 = UNBOUNDED PRECEDING, 0 = CURRENT ROW）
    int32_t range_following_value = 0; // RangeInterval: 后 M 单位（-1 = UNBOUNDED FOLLOWING, 0 = CURRENT ROW）
    std::string range_unit = "DAY";    // RangeInterval: MICROSECOND/MILLISECOND/SECOND/MINUTE/HOUR/DAY/WEEK/MONTH/QUARTER/YEAR
};

struct ComputeWindowSpec {
    std::vector<ComputeItem> items;
};

// --- (4) AggregatePivot ---
enum class AggregateMode : uint8_t {
    GroupBy = 0,
    Pivot = 1,
    Unpivot = 2,
};

enum class AggFunc : uint8_t {
    CountAll = 0,
    Count,
    CountDistinct,
    Sum,
    Avg,
    Median,
    Min,
    Max,
    Stddev,
    Quantile,
    StringAgg,
    ArgMax,
    ArgMin,
};

struct AggSpec {
    AggFunc func = AggFunc::CountAll;
    std::string column;
    std::string alias;
    double quantile = 0.95;        // AggFunc::Quantile
    std::string separator = ",";   // AggFunc::StringAgg
    bool distinct = false;         // AggFunc::StringAgg
    std::string order_column = {};                  // AggFunc::ArgMax / AggFunc::ArgMin 排序依据列
    std::optional<FilterNode> filter = std::nullopt; // 可选聚合条件筛选 FILTER (WHERE ...)
};

struct PivotSpec {
    std::vector<std::string> row_keys;
    std::string pivot_column;
    std::string value_column;
    AggFunc agg_func = AggFunc::Sum;
    std::vector<std::string> in_values = {}; // 可选固定列值列表
    std::vector<AggSpec> aggregations = {};  // 多指标透视 USING 列表（非空时优先于单指标 agg_func/value_column）
};

struct UnpivotSpec {
    std::vector<std::string> unpivot_columns;
    std::string name_column = "指标名称";
    std::string value_column = "指标值";
    bool include_nulls = false;
};

enum class GroupingMode : uint8_t {
    Standard = 0,
    Rollup = 1,
    Cube = 2,
    GroupingSets = 3,
};

struct AggregatePivotSpec {
    AggregateMode mode = AggregateMode::GroupBy;
    std::vector<std::string> group_by;
    bool rollup = false; // 向后兼容（grouping_mode == Standard 且 rollup == true 时等价于 Rollup）
    std::vector<AggSpec> aggregations;
    std::optional<FilterNode> having;
    PivotSpec pivot;
    UnpivotSpec unpivot;
    GroupingMode grouping_mode = GroupingMode::Standard;
    std::vector<std::vector<std::string>> grouping_sets;
};

// --- (5) JoinSetOp ---
enum class JoinSetMode : uint8_t {
    Join = 0,
    SetOp = 1,
};

enum class JoinType : uint8_t {
    Inner = 0,
    Left,
    Right,
    Full,
    Semi,
    Anti,
    AsofLeft,  // DuckDB 原生时序最近左连接 (ASOF LEFT JOIN)
    AsofInner, // DuckDB 原生时序最近内连接 (ASOF INNER JOIN)
};

enum class SetOpType : uint8_t {
    UnionAll = 0,
    UnionDistinct,
    Intersect,
    Except,
};

struct JoinSetOpSpec {
    JoinSetMode mode = JoinSetMode::Join;
    std::string right_source;
    JoinType join_type = JoinType::Left;
    std::vector<JoinKeyPair> keys;
    std::string right_prefix = "右_";
    std::vector<std::string> select_right_columns; // 为空表示保留全部右表列
    SetOpType set_op = SetOpType::UnionAll;
    bool by_name = true;
};

// --- (6) DedupeSample ---
enum class DedupeSampleMode : uint8_t {
    Deduplicate = 0,
    FindDuplicates = 1,
    Sample = 2,
};

enum class KeepWhich : uint8_t {
    First = 0,
    Last = 1,
};

enum class DupOutputMode : uint8_t {
    IsolateOnly = 0,
    FlagAll = 1,
};

enum class SampleMethod : uint8_t {
    Random = 0,
    Systematic = 1,
    Stratified = 2,
};

enum class SampleSizeMode : uint8_t {
    Count = 0,
    Percent = 1,
};

struct DedupeSampleSpec {
    DedupeSampleMode mode = DedupeSampleMode::Deduplicate;
    std::vector<std::string> key_columns;
    KeepWhich keep = KeepWhich::First;
    std::vector<SortSpec> order_by;
    DupOutputMode dup_output_mode = DupOutputMode::IsolateOnly;
    int32_t min_dup_count = 2;
    SampleMethod sample_method = SampleMethod::Random;
    SampleSizeMode sample_size_mode = SampleSizeMode::Count;
    double sample_value = 100.0;
    int64_t seed = 42;
    std::vector<std::string> stratify_columns;
};

// --- (7) SortSlice ---
enum class SliceMode : uint8_t {
    None = 0,
    LimitOffset = 1,
    TopN = 2,
    BottomN = 3,
};

struct SortSliceSpec {
    std::vector<SortSpec> sort_keys;
    SliceMode slice_mode = SliceMode::None;
    int64_t limit = 100;
    int64_t offset = 0;
    std::string rank_column;            // TopN / BottomN 目标列
    std::vector<std::string> partition_by; // 非空时对 TopN / BottomN / LimitOffset 编译为分组内 QUALIFY ROW_NUMBER()
};

// --- (8) RawSql ---
struct RawSqlSpec {
    std::string sql; // 可引用 _prev 或目录中任意表/视图
};

using StepSpecVariant = std::variant<
    ColumnOpsSpec,
    FilterSpec,
    ComputeWindowSpec,
    AggregatePivotSpec,
    JoinSetOpSpec,
    DedupeSampleSpec,
    SortSliceSpec,
    RawSqlSpec>;

struct PipelineStep {
    std::string id;
    StepKind kind = StepKind::Filter;
    std::string label;
    bool enabled = true;
    StepSpecVariant spec;
};

struct PipelineDef {
    int32_t version = 1;
    std::string source_relation;
    std::vector<PipelineStep> steps;
};

struct CompiledPipeline {
    std::string sql;                                     // 完整中文注释 CTE SQL
    std::string final_cte_name;                          // 最终结果 CTE 名
    std::vector<std::pair<int32_t, std::string>> step_ctes; // (步骤下标, CTE 名)
};

// ============================================================================
// 多级交互钻取（Drill-Through & 维度层级 Drill-Down / Roll-Up）
// ============================================================================

enum class HierarchyKind : uint8_t {
    ColumnPath = 0, // 自定义多列层级: L1 -> L2 -> L3
    DatePart = 1,   // 日期自动层级: 年 -> 季度 -> 月 -> 日
};

struct HierarchyLevel {
    std::string label;     // 显示名称（如“大区”或“年”）
    std::string column;    // ColumnPath 模式下的列名
    std::string date_part; // DatePart 模式下: "year" | "quarter" | "month" | "day"
};

struct DimensionHierarchy {
    std::string id;
    std::string name;
    std::string source_relation;
    HierarchyKind kind = HierarchyKind::ColumnPath;
    std::vector<HierarchyLevel> levels;
    std::string date_column; // DatePart 模式下的源日期列
};

struct DrillPathFilter {
    int32_t level_index = 0;
    std::string label;
    std::string value;
    bool is_null = false;
    std::optional<LogicalCategory> column_category = std::nullopt;
};

struct DrillState {
    bool active = false;
    std::string hierarchy_id;
    int32_t current_level = 0;
    std::vector<DrillPathFilter> path_filters;
};

struct DrillThroughRequest {
    int32_t agg_step_index = -1; // AggregatePivot 步骤下标
    std::vector<std::pair<std::string, CellValue>> group_filters;
    std::optional<std::pair<std::string, std::string>> pivot_filter; // (pivot_col, pivot_val)
    std::unordered_map<std::string, LogicalCategory> column_types;   // 可选：列语义类型提示（避免 CAST AS VARCHAR 阻断 zonemap）
    std::optional<DimensionHierarchy> hierarchy;                     // 可选：层级叶节点穿透（支持 DatePart / ColumnPath）
    std::vector<DrillPathFilter> hierarchy_filters;                  // 可选：层级叶节点穿透路径过滤（含叶节点）
};

// ============================================================================
// 通用表对比（Universal Table Diff）
// ============================================================================

struct TableDiffSpec {
    std::string left_relation;
    std::string right_relation;
    std::vector<std::string> key_columns;
    std::vector<std::string> compare_columns; // 为空时需提供 left_schema/right_schema 自动解析共同非键列，或显式启用 allow_key_only_diff
    double numeric_tolerance = 0.0;
    bool ignore_whitespace = false;
    bool ignore_case = false;
    std::string status_filter; // 可选: ""(全部) | "新增" | "删除" | "变更" | "一致"
    std::vector<ColumnSchema> left_schema;  // 可选：左表列类型元数据（用于容差类型感知与空 compare_columns 自动解析）
    std::vector<ColumnSchema> right_schema; // 可选：右表列类型元数据
    bool allow_key_only_diff = false;       // 显式允许仅按主键对比（compare_columns 为空且无共同非键列时）
};

struct TableDiffSummary {
    int64_t total_rows = 0;
    int64_t added_rows = 0;
    int64_t removed_rows = 0;
    int64_t changed_rows = 0;
    int64_t unchanged_rows = 0;
};

// ============================================================================
// 轻量原生探索性图表、SQL 工作台与工作区持久化模型
// ============================================================================

enum class ChartType : uint8_t {
    Bar = 0,
    Line,
    Scatter,
    Boxplot,
};

struct ChartSpec {
    ChartType type = ChartType::Bar;
    std::string x_column;
    std::string y_column;
    std::string group_column;
    std::string title;
};

struct SqlParamDef {
    std::string name;
    std::string value_type = "text"; // "text" | "number" | "date" | "timestamp" | "bool"
    std::string value;
};

struct SqlStatementSpan {
    std::string sql;
    size_t start_offset = 0;
    size_t end_offset = 0;
};

struct SqlTabDef {
    std::string id;
    std::string title;
    std::string sql_text;
    std::vector<SqlParamDef> params;
    int32_t sort_order = 0;
};

struct SourceDef {
    std::string id;
    std::string name;
    std::string mode;          // "managed" | "external_view"
    std::string format;        // "csv"|"xlsx"|"parquet"|"json"|"sqlite"|"duckdb"|"folder"
    std::string original_path;
    std::string options_json;
};

struct SheetViewState {
    int32_t frozen_columns = 0;
    int32_t active_preview_step = -1; // -1 表示预览最后一步；>=0 表示时间旅行到指定步骤
    bool show_chart = false;
    ChartSpec chart;
};

struct SheetDef {
    std::string id;
    std::string name;
    PipelineDef pipeline;
    DrillState drill_state;
    SheetViewState view_state;
    int32_t sort_order = 0;
};

struct BookmarkDef {
    std::string id;
    std::string title;
    std::string target_type; // "sheet" | "sql_tab" | "diff"
    std::string target_id;
    std::string payload_json;
};

struct WorkspaceState {
    std::string workspace_name = "临时工作区";
    std::string theme = "light"; // always "light"
    bool thousand_sep_enabled = true;
    std::string active_sheet_id;
    std::vector<SourceDef> sources;
    std::vector<SheetDef> sheets;
    std::vector<DimensionHierarchy> hierarchies;
    std::vector<SqlTabDef> sql_tabs;
    std::vector<BookmarkDef> bookmarks;
};

} // namespace aurry
