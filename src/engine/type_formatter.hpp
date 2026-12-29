#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aurry::engine_internal {

// 将 DuckDB LogicalType 映射为 Aurry 语义分类
[[nodiscard]] LogicalCategory classify_logical_type(const duckdb::LogicalType& type) noexcept;

// 基于列名启发式判断是否为长编码/编号类字段（用于 UI 禁用千分位）
[[nodiscard]] bool is_code_like_column_name(std::string_view name);

// 构造 ColumnSchema（含类型分类与编码列启发式）
[[nodiscard]] ColumnSchema make_column_schema(const std::string& name,
                                              const duckdb::LogicalType& type);

// 从 DuckDB Value 精确转换为 CellValue（绝不经由 double 格式化整数/DECIMAL/日期）
[[nodiscard]] CellValue format_duckdb_value(const duckdb::Value& val);

// 从已拍平的 DataChunk 批量追加行到结果集；超出 max_rows (若 > 0) 时标记 truncated
void append_chunk_rows(const duckdb::DataChunk& chunk,
                       std::vector<ColumnSchema>& columns,
                       std::vector<std::vector<CellValue>>& out_rows,
                       int64_t max_rows,
                       bool& truncated);

// 使用 C locale 解析 double（规避 Apple Clang libc++ 缺少 std::from_chars(double)）
[[nodiscard]] std::optional<double> parse_double_c_locale(std::string_view sv) noexcept;

// 去除 SQL 首尾空白及末尾分号，便于安全包装为子查询
[[nodiscard]] std::string strip_trailing_semicolons(std::string_view sql);

// 将 DuckDB 原始英文报错转换为面向用户的简体中文 Error
[[nodiscard]] Error translate_duckdb_error(std::string_view raw_error);

// 将 LogicalCategory 映射为默认 DuckDB 列类型（用于 IRowAppender 建表兜底）
[[nodiscard]] std::string default_duckdb_type_for_category(LogicalCategory cat);

} // namespace aurry::engine_internal
