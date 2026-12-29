#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

enum class SqlTokenKind : uint8_t {
    Whitespace = 0,
    LineComment,
    BlockComment,
    SingleQuotedString,
    DoubleQuotedIdent,
    DollarQuotedString,
    Parameter,          // $var_name
    Number,
    Identifier,         // 未引号包裹的词（关键字/函数名/普通标识符）
    Semicolon,
    Comma,
    LParen,
    RParen,
    Dot,
    Operator,
};

struct SqlToken {
    SqlTokenKind kind = SqlTokenKind::Whitespace;
    size_t start = 0;
    size_t length = 0;
    size_t line = 1;   // 1-based 行号
    size_t column = 1; // 1-based 列偏移（字节）

    [[nodiscard]] std::string_view text(std::string_view src) const noexcept {
        return src.substr(start, length);
    }
};

struct DetailedStatementSpan {
    std::string sql;
    size_t start_offset = 0;
    size_t end_offset = 0;
    size_t start_line = 1;
    size_t end_line = 1;
};

enum class CompletionKind : uint8_t {
    KeywordOrFunctionOrColumn = 0,
    TableOrView = 1,
    ColumnOfTable = 2,
};

struct CompletionContext {
    CompletionKind kind = CompletionKind::KeywordOrFunctionOrColumn;
    std::string prefix;          // 光标处正在输入的前缀
    std::string qualifier_table; // ColumnOfTable 时点号前的真实表名（若已通过别名解析）
    std::string qualifier_alias; // 点号前的原始表名或别名
    size_t replace_start = 0;    // 自动补全替换起始字节偏移
    size_t replace_end = 0;      // 自动补全替换结束字节偏移
    bool inside_string_or_comment = false;
};

class SqlFormatter {
public:
    // 纯 C++26 词法扫描（准确识别 '...'、E'...'、"..."、--、嵌套 /* */、$$...$$/$tag$...$tag$、$param）
    [[nodiscard]] static std::vector<SqlToken> lex(std::string_view sql);

    // 格式化 SQL：关键字大写 + 可读缩进，绝不改动字符串字面量、双引号标识符与中文注释
    [[nodiscard]] static std::string format_sql(std::string_view sql);

    // 按顶层分号切分多语句（返回字节偏移，跳过空语句与纯注释语句，忽略引号/注释内分号）
    [[nodiscard]] static std::vector<SqlStatementSpan> split_statements(std::string_view sql);

    // 带起止行号的详细多语句切分
    [[nodiscard]] static std::vector<DetailedStatementSpan> split_statements_detailed(
        std::string_view sql);

    // 安全 $var 参数替换（按 text/number/bool/date/timestamp/raw/ident 转义，忽略引号与注释内 $var）
    [[nodiscard]] static Result<std::string> substitute_params(
        std::string_view sql, const std::vector<SqlParamDef>& params);

    // 按出现顺序提取 SQL 中所有非引号/非注释的唯一参数名（不含前导 $）
    [[nodiscard]] static std::vector<std::string> extract_param_names(std::string_view sql);

    // 词法级智能补全上下文分析（支持 FROM/JOIN 后表名、alias. 后列名、别名反查表名）
    [[nodiscard]] static CompletionContext analyze_completion_context(
        std::string_view sql, size_t cursor_offset);

    // 词法级安全替换独立标识符 _prev（大小写不敏感，不改动引号/注释内及成员属性 ._prev）
    [[nodiscard]] static std::string rewrite_prev_identifier(
        std::string_view sql, std::string_view target_cte);
};

} // namespace aurry
