#pragma once

#include <string>
#include <string_view>

namespace aurry {

// 安全双引号标识符转义: col"a -> "col""a"
[[nodiscard]] std::string quote_ident(std::string_view name);

// 安全单引号字符串字面量转义: a'b -> 'a''b'
[[nodiscard]] std::string quote_literal(std::string_view text);

// 校验是否为合法 SQL 数值字面量（防止注入）
[[nodiscard]] bool is_valid_number_literal(std::string_view text);

// 根据语义类型生成安全 SQL 字面量: "text" | "number" | "bool" | "date" | "timestamp"
[[nodiscard]] std::string format_sql_literal(std::string_view raw, std::string_view value_type = "text");

// 纯字符串精确千分位格式化（绝不经过 double，完整保留长精度与尾随小数零）
[[nodiscard]] std::string format_number_grouped(std::string_view raw_numeric_text, bool enable_grouping);

// 判断值是否为需 VARCHAR 保护的长编码或前导零数字（如 001234、>=15位纯数字编号）
[[nodiscard]] bool is_long_id_candidate(std::string_view s);

// 将文件名或工作表名清洗为安全 DuckDB 表名（保留中文字符，规避 _aurry_ 保留前缀）
[[nodiscard]] std::string sanitize_table_name(std::string_view raw_name);

// 生成线程安全的短唯一 ID（例如 "stp_00001_..."）
[[nodiscard]] std::string generate_id(std::string_view prefix);

} // namespace aurry
