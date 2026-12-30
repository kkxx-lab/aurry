#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aurry {

enum class LogicalCategory : uint8_t {
    Text = 0,
    Integer,
    Decimal,
    Float,
    Boolean,
    Date,
    Timestamp,
    Blob,
    Other,
};

[[nodiscard]] inline std::string_view category_label_zh(LogicalCategory cat) noexcept {
    switch (cat) {
        case LogicalCategory::Text: return "文本";
        case LogicalCategory::Integer: return "整数";
        case LogicalCategory::Decimal: return "小数";
        case LogicalCategory::Float: return "浮点";
        case LogicalCategory::Boolean: return "布尔";
        case LogicalCategory::Date: return "日期";
        case LogicalCategory::Timestamp: return "时间";
        case LogicalCategory::Blob: return "二进制";
        case LogicalCategory::Other: return "其他";
    }
    return "其他";
}

[[nodiscard]] inline bool is_numeric_category(LogicalCategory cat) noexcept {
    return cat == LogicalCategory::Integer ||
           cat == LogicalCategory::Decimal ||
           cat == LogicalCategory::Float;
}

struct ColumnSchema {
    std::string name;
    std::string duckdb_type; // 例如 VARCHAR, BIGINT, DECIMAL(18,2), DATE
    LogicalCategory category = LogicalCategory::Text;
    bool nullable = true;
    bool is_code_like = false; // 长编码/前导零保护标记（禁止千分位格式化）
};

struct CellValue {
    bool is_null = true;
    std::string text;                   // 唯一精确显示值（无科学计数法失真）
    std::optional<double> numeric_hint; // 仅用于绘图与排序辅助，禁止用于展示

    static CellValue null_val() { return CellValue{true, {}, std::nullopt}; }
    static CellValue from_text(std::string s, std::optional<double> num = std::nullopt) {
        return CellValue{false, std::move(s), num};
    }
};

struct QueryPage {
    std::vector<ColumnSchema> columns;
    std::vector<std::vector<CellValue>> rows;
    int64_t offset = 0;
    int64_t total_rows = -1; // -1 表示未计算总数
    double elapsed_ms = 0.0;
};

struct QueryResultTable {
    std::vector<ColumnSchema> columns;
    std::vector<std::vector<CellValue>> rows;
    int64_t affected_rows = 0;
    double elapsed_ms = 0.0;
    bool truncated = false;
};

enum class RelationKind : uint8_t {
    Table = 0,
    View,
    ExternalView,
};

struct RelationInfo {
    std::string name;
    RelationKind kind = RelationKind::Table;
    int64_t estimated_rows = -1;
    int32_t column_count = 0;
    std::string source_path; // 外部链接视图的原始文件路径（如有）
};

struct SelectionStats {
    int64_t cell_count = 0;
    int64_t non_null_count = 0;
    int64_t distinct_count = 0;
    int64_t numeric_count = 0;
    std::optional<double> sum;
    std::optional<double> avg;
    std::optional<double> min_val;
    std::optional<double> max_val;
};

struct HistogramBin {
    std::string label;
    int64_t count = 0;
    std::string min_val;
    std::string max_val;
};

struct TopValueEntry {
    std::string value_text;
    bool is_null = false;
    int64_t count = 0;
    double ratio = 0.0;
};

struct ColumnBriefProfile {
    std::string column_name;
    LogicalCategory category = LogicalCategory::Text;
    int64_t total_count = 0;
    int64_t null_count = 0;
    int64_t distinct_count = 0;
    std::optional<double> min_num; // 全局数值/标尺极小值（供行内数据微条全局 max_abs 校准）
    std::optional<double> max_num; // 全局数值/标尺极大值（供行内数据微条全局 max_abs 校准）
    std::vector<HistogramBin> bins; // 最多 16 柱（数值分箱或分类 Top-6）
    bool is_approximate = false;    // >=500K 行自适应草图模式标记（HLL/T-Digest/APPROX_TOP_K）
};

struct ColumnFullProfile {
    std::string column_name;
    std::string duckdb_type;
    LogicalCategory category = LogicalCategory::Text;
    int64_t total_count = 0;
    int64_t non_null_count = 0;
    int64_t null_count = 0;
    int64_t blank_count = 0;
    int64_t zero_count = 0;
    int64_t negative_count = 0;
    int64_t distinct_count = 0;
    std::string min_text;
    std::string max_text;
    std::optional<double> mean;
    std::optional<double> stddev;
    std::optional<double> p05;
    std::optional<double> p25;
    std::optional<double> median;
    std::optional<double> p75;
    std::optional<double> p95;
    std::vector<HistogramBin> histogram;
    std::vector<TopValueEntry> top_values;
    bool is_approximate = false; // >=500K 行自适应草图模式标记
};

enum class JoinOp : uint8_t {
    Eq = 0,
    Neq,
    Gt,
    Gte,
    Lt,
    Lte,
};

struct JoinKeyPair {
    std::string left_column;
    std::string right_column;
    bool null_safe = false; // true -> IS NOT DISTINCT FROM（当 op == JoinOp::Eq）
    JoinOp op = JoinOp::Eq;
};

struct JoinPreflightReport {
    int64_t left_rows = 0;
    int64_t right_rows = 0;
    int64_t left_matched_rows = 0;
    int64_t right_matched_rows = 0;
    double left_match_rate = 0.0;
    double right_match_rate = 0.0;
    int64_t estimated_output_rows = 0;
    double fanout_ratio = 1.0;
    bool has_fanout_warning = false;
    std::string warning_text;
};

struct ExplainNode {
    std::string op_name;
    std::string extra_info;
    double timing_ms = 0.0;
    int64_t cardinality = 0;
    std::vector<ExplainNode> children;
};

struct WorkspaceInfo {
    bool is_scratch = true;
    std::string file_path; // 临时工作区为空；保存后为 .aurrydb 绝对路径
    std::string display_name = "临时工作区";
    bool dirty = false;
};

enum class QueryLane : uint8_t {
    Grid = 0,        // 交互分页与筛选（向后兼容别名，等同 Interactive）
    Interactive = 0, // 2 持久连接：交互分页、COUNT(*)、实时预览、表对比汇总、HUD 全列聚合、目录快照
    Profile = 1,     // 2 持久连接：列画像（2 阶段渐进流）、关联预检、探索图表、全表查找计数
    Sql = 2,         // 1 持久连接：SQL 工作台执行与可中断 EXPLAIN ANALYZE
    CatalogIo = 3,   // 1 持久连接：DDL/物化/工作区 I/O/导入预览等重操作
};

// 全库目录元数据单查询快照（由 duckdb_columns() 一次性拉取，取代 N+1 describe_sql）
struct CatalogSnapshot {
    std::vector<RelationInfo> relations;
    std::unordered_map<std::string, std::vector<ColumnSchema>> schemas_by_relation;
    uint64_t mutation_epoch = 0;
};

// DuckDB 实时原子查询进度快照（由 ClientContext::GetQueryProgress() 无锁采集）
struct QueryProgressSnapshot {
    double percentage = -1.0; // [0.0, 100.0]；< 0 表示不可用或尚未启动
    uint64_t rows_processed = 0;
    uint64_t total_rows = 0;
};
using QueryProgressInfo = QueryProgressSnapshot;

// DuckDB 实时内存与磁盘溢写遥测（由 duckdb_memory() 采集）
struct EngineMemoryStats {
    int64_t memory_bytes = 0;
    int64_t spill_bytes = 0;
};
using EngineMemoryInfo = EngineMemoryStats;

// DuckDB 原生 sql_auto_complete 补全候选条目
struct SqlCompletionItem {
    std::string suggestion;
    int32_t suggestion_start = 0; // UTF-8 字节起始偏移
    std::string suggestion_type;  // table|column|scalar_function|table_function|keyword|type|schema|database|setting
    uint64_t suggestion_score = 0;
    std::string extra_char;
};
using SqlAutoCompleteItem = SqlCompletionItem;

// DuckDB 完整词法表（duckdb_keywords() + duckdb_functions()）
struct SqlVocabulary {
    std::vector<std::string> keywords;
    std::vector<std::string> functions;
};

// 线程安全取消槽：engine 内部注册 interrupt_fn 与 progress_fn
struct CancelSlot {
    std::atomic<bool> cancelled{false};
    mutable std::mutex mu;
    std::function<void()> interrupt_fn;
    std::function<QueryProgressSnapshot()> progress_fn;

    void cancel() {
        cancelled.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(mu);
        if (interrupt_fn) {
            interrupt_fn();
        }
    }

    [[nodiscard]] bool is_cancelled() const noexcept {
        return cancelled.load(std::memory_order_acquire);
    }

    [[nodiscard]] QueryProgressSnapshot progress() const {
        std::lock_guard<std::mutex> lock(mu);
        if (progress_fn) {
            return progress_fn();
        }
        return QueryProgressSnapshot{};
    }
};

class QueryHandle {
public:
    QueryHandle() = default;
    explicit QueryHandle(std::shared_ptr<CancelSlot> slot) : slot_(std::move(slot)) {}

    void cancel() const {
        if (slot_) slot_->cancel();
    }
    [[nodiscard]] bool is_cancelled() const noexcept {
        return slot_ && slot_->is_cancelled();
    }
    [[nodiscard]] QueryProgressSnapshot progress() const {
        return slot_ ? slot_->progress() : QueryProgressSnapshot{};
    }
    [[nodiscard]] bool valid() const noexcept { return slot_ != nullptr; }

private:
    std::shared_ptr<CancelSlot> slot_;
};

} // namespace aurry
