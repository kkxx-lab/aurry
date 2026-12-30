#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace aurry::engine_internal {

// 快速内省 SQL 输出列模式（不扫描数据行，支持 CancelSlot 中断）
[[nodiscard]] Result<std::vector<ColumnSchema>> describe_sql_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

// 将 DuckDB HISTOGRAM 返回的 MAP(DOUBLE, UBIGINT) 按数值键映射到等宽分箱索引
void populate_histogram_from_map(
    const duckdb::Value& map_val,
    std::vector<HistogramBin>& bins,
    double min_v,
    double max_v);

// 供单元测试直接验证稀疏 HISTOGRAM MAP 键映射（无需暴露 DuckDB 头文件至测试编译单元）
[[nodiscard]] std::vector<HistogramBin> populate_sparse_histogram_map_for_test(
    const std::vector<std::pair<double, uint64_t>>& map_entries,
    double min_v,
    double max_v,
    int32_t bins_count);

// 表头内联迷你画像（单次统计扫描 + 全局 min_num/max_num + 16 分箱数值/日期直方图或分类 Top-6）
// 支持 CancelSlot 真实中断、可选子集列筛选（subset_indices 为空时分析全部列）与已知行数提示
[[nodiscard]] Result<std::vector<ColumnBriefProfile>> profile_columns_brief_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int32_t max_columns,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr,
    const std::vector<int32_t>& subset_indices = {},
    std::optional<int64_t> known_total_rows = std::nullopt);

// 2 阶段视口优先渐进式迷你列画像流：
//   Stage 1: 单次全列统计扫描（含 min_num / max_num 全局极值）立即触发 on_batch(..., false)
//   Stage 2: 按 priority_columns 视口优先次序分批（每批 <= 8 列）计算直方图/Top-6 并逐批触发 on_batch
[[nodiscard]] Result<void> profile_columns_brief_stream_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::vector<int32_t>& priority_columns,
    int32_t max_columns,
    const std::shared_ptr<CancelSlot>& cancel_slot,
    const std::function<void(std::vector<ColumnBriefProfile>, bool is_final)>& on_batch,
    std::optional<int64_t> known_total_rows = std::nullopt);

// 单列完整画像（空值/空白/零/负/去重、极值、均值/标准差、分位数、20 分箱直方图、Top-N，支持 CancelSlot 中断）
[[nodiscard]] Result<ColumnFullProfile> profile_column_full_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    std::string_view column_name,
    int32_t top_n,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr,
    std::optional<int64_t> known_total_rows = std::nullopt);

} // namespace aurry::engine_internal
