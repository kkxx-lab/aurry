#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace aurry {

// C++23/26 transparent string hasher using static operator() (zero `this` overhead).
// Enables zero-allocation std::string_view lookups on std::unordered_map<std::string, V>.
struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] static size_t operator()(std::string_view sv) noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    [[nodiscard]] static size_t operator()(const std::string& s) noexcept {
        return std::hash<std::string_view>{}(std::string_view{s});
    }
    [[nodiscard]] static size_t operator()(const char* s) noexcept {
        return std::hash<std::string_view>{}(std::string_view{s});
    }
};

template <typename V>
using StringMap = std::unordered_map<std::string, V, TransparentStringHash, std::equal_to<>>;

using StringSet = std::unordered_set<std::string, TransparentStringHash, std::equal_to<>>;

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

// 零堆分配整数千分位格式化（直接基于 std::to_chars 写入调用方栈缓冲区，返回写入字节数；缓冲区不足返回 0）
[[nodiscard]] size_t format_int_grouped_to(int64_t value, bool enable_grouping, std::span<char> out) noexcept;

// 零堆分配快路径、跨平台 C-Locale 浮点解析（统一替代 8 处 macOS 专属 <xlocale.h> strtod_l）
// 当 strip_commas=true 时自动剥离千分位逗号与首尾空白，仅解析严格有限浮点值
[[nodiscard]] std::optional<double> parse_double_ascii(std::string_view raw,
                                                       bool strip_commas = false) noexcept;

// 零异常、零区域设置的严格整数解析（基于 std::from_chars）
[[nodiscard]] std::optional<int64_t> parse_int64_ascii(std::string_view raw) noexcept;

// 判断值是否为需 VARCHAR 保护的长编码或前导零数字（如 001234、>=15位纯数字编号）
[[nodiscard]] bool is_long_id_candidate(std::string_view s);

// 将文件名或工作表名清洗为安全 DuckDB 表名（保留中文字符，规避 _aurry_ 保留前缀）
[[nodiscard]] std::string sanitize_table_name(std::string_view raw_name);

// 生成线程安全的短唯一 ID（例如 "stp_00001_..."，C++26 std::to_chars 零 ostringstream 路径）
[[nodiscard]] std::string generate_id(std::string_view prefix);

} // namespace aurry
