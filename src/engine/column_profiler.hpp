#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace aurry::engine_internal {

// 快速内省 SQL 输出列模式（不扫描数据行）
[[nodiscard]] Result<std::vector<ColumnSchema>> describe_sql_on_connection(
    duckdb::Connection& conn, std::string_view sql);

// 表头内联迷你画像（单次统计扫描 + 16 分箱数值/日期直方图或分类 Top-6）
[[nodiscard]] Result<std::vector<ColumnBriefProfile>> profile_columns_brief_on_connection(
    duckdb::Connection& conn, std::string_view sql, int32_t max_columns);

// 单列完整画像（空值/空白/零/负/去重、极值、均值/标准差、分位数、20 分箱直方图、Top-N）
[[nodiscard]] Result<ColumnFullProfile> profile_column_full_on_connection(
    duckdb::Connection& conn, std::string_view sql, std::string_view column_name, int32_t top_n);

} // namespace aurry::engine_internal
