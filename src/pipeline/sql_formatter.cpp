#include "pipeline/sql_formatter.hpp"

#include "core/sql_utils.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace aurry {
namespace {

[[nodiscard]] inline bool is_ascii_alpha(unsigned char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[nodiscard]] inline bool is_ascii_digit(unsigned char c) noexcept {
    return c >= '0' && c <= '9';
}

[[nodiscard]] inline bool is_ident_start(unsigned char c) noexcept {
    return is_ascii_alpha(c) || c == '_' || c >= 0x80;
}

[[nodiscard]] inline bool is_ident_continue(unsigned char c) noexcept {
    return is_ascii_alpha(c) || is_ascii_digit(c) || c == '_' || c >= 0x80;
}

[[nodiscard]] inline bool is_ascii_space(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

[[nodiscard]] std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 'a' && c <= 'z') {
            out.push_back(static_cast<char>(c - 'a' + 'A'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

[[nodiscard]] bool equals_icase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

[[nodiscard]] std::string unquote_ident(std::string_view raw) {
    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
        std::string out;
        out.reserve(raw.size() - 2);
        for (size_t i = 1; i + 1 < raw.size(); ++i) {
            if (raw[i] == '"' && i + 2 < raw.size() && raw[i + 1] == '"') {
                out.push_back('"');
                ++i;
            } else {
                out.push_back(raw[i]);
            }
        }
        return out;
    }
    return std::string(raw);
}

[[nodiscard]] std::string_view trim_view(std::string_view s) noexcept {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && is_ascii_space(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && is_ascii_space(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

const std::unordered_set<std::string>& sql_keywords() {
    static const std::unordered_set<std::string> kWords = {
        // 核心子句与查询关键字
        "SELECT", "FROM", "WHERE", "GROUP", "BY", "HAVING", "ORDER", "ASC", "DESC",
        "NULLS", "FIRST", "LAST", "LIMIT", "OFFSET", "FETCH", "NEXT", "ONLY",
        "WITH", "RECURSIVE", "MATERIALIZED", "AS", "DISTINCT", "ALL", "ON", "USING",
        "JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS", "SEMI", "ANTI",
        "NATURAL", "LATERAL", "POSITIONAL", "ASOF",
        "UNION", "INTERSECT", "EXCEPT", "NAME",
        "CASE", "WHEN", "THEN", "ELSE", "END",
        "AND", "OR", "NOT", "IN", "IS", "NULL", "TRUE", "FALSE",
        "BETWEEN", "LIKE", "ILIKE", "SIMILAR", "TO", "ESCAPE", "GLOB",
        "EXISTS", "ANY", "SOME",
        "OVER", "PARTITION", "WINDOW", "QUALIFY",
        "ROWS", "RANGE", "GROUPS", "PRECEDING", "FOLLOWING", "UNBOUNDED", "CURRENT", "ROW",
        "EXCLUDE", "REPLACE", "RENAME", "COLUMNS",
        "PIVOT", "UNPIVOT", "INCLUDE", "FOR", "INTO", "VALUE", "VALUES",
        "ROLLUP", "CUBE", "GROUPING", "SETS", "FILTER", "WITHIN",
        "SAMPLE", "TABLESAMPLE", "REPEATABLE", "RESERVOIR", "BERNOULLI", "SYSTEM", "PERCENT",
        "LAMBDA",
        // DDL / DML / 工具命令
        "CREATE", "TEMP", "TEMPORARY", "TABLE", "VIEW", "MACRO", "SEQUENCE", "INDEX",
        "INSERT", "UPDATE", "SET", "DELETE", "DROP", "ALTER", "ADD", "COLUMN",
        "IF", "PRIMARY", "KEY", "FOREIGN", "REFERENCES", "DEFAULT", "CHECK", "UNIQUE",
        "EXPLAIN", "ANALYZE", "DESCRIBE", "SHOW", "SUMMARIZE", "COPY", "FORMAT",
        "PRAGMA", "ATTACH", "DETACH", "USE", "CHECKPOINT", "VACUUM",
        "BEGIN", "COMMIT", "ROLLBACK", "TRANSACTION", "COLLATE",
        // 常用内置函数与类型转换（含 DuckDB 2.0.1 原生统计草图/分箱/多文件函数）
        "CAST", "TRY_CAST", "COALESCE", "NULLIF", "IFNULL",
        "COUNT", "SUM", "AVG", "MIN", "MAX", "MEDIAN", "STDDEV", "STDDEV_SAMP", "STDDEV_POP",
        "QUANTILE_CONT", "QUANTILE_DISC", "APPROX_COUNT_DISTINCT", "APPROX_QUANTILE",
        "APPROX_TOP_K", "HISTOGRAM", "HISTOGRAM_EXACT", "EQUI_WIDTH_BINS",
        "ARG_MAX", "ARG_MIN", "STRING_AGG", "GROUP_CONCAT", "GROUPING_ID", "LIST_AGG",
        "ROW_NUMBER", "RANK", "DENSE_RANK", "NTILE", "LAG", "LEAD", "FIRST_VALUE", "LAST_VALUE",
        "TRIM", "LTRIM", "RTRIM", "UPPER", "LOWER", "LENGTH", "SUBSTR", "SUBSTRING",
        "CONCAT", "CONCAT_WS", "SPLIT_PART", "REGEXP_MATCHES", "REGEXP_REPLACE", "REGEXP_EXTRACT",
        "STRFTIME", "STRPTIME", "TRY_STRPTIME", "QUARTER", "YEAR", "MONTH", "DAY", "DATE_TRUNC", "DATE_PART",
        "ABS", "CEIL", "FLOOR", "ROUND", "GREATEST", "LEAST", "HASH",
        "LIST_FILTER", "LIST_SLICE", "ARRAY_TO_STRING", "PARSE_FILENAME",
        "READ_CSV", "READ_PARQUET", "READ_JSON", "READ_JSON_AUTO", "SNIFF_CSV",
        "PARQUET_METADATA", "PARQUET_FILE_METADATA",
        // 常用数据类型关键字
        "VARCHAR", "TEXT", "INTEGER", "INT", "BIGINT", "SMALLINT", "TINYINT", "HUGEINT",
        "DOUBLE", "FLOAT", "REAL", "DECIMAL", "NUMERIC", "BOOLEAN", "BOOL",
        "DATE", "TIME", "TIMESTAMP", "TIMESTAMPTZ", "INTERVAL", "BLOB", "JSON", "UUID"
    };
    return kWords;
}

[[nodiscard]] bool is_sql_keyword(std::string_view upper_word) {
    return sql_keywords().contains(std::string(upper_word));
}

[[nodiscard]] bool is_join_modifier(std::string_view w) noexcept {
    return w == "INNER" || w == "LEFT" || w == "RIGHT" || w == "FULL" ||
           w == "CROSS" || w == "SEMI" || w == "ANTI" || w == "NATURAL" ||
           w == "ASOF" || w == "POSITIONAL";
}

[[nodiscard]] bool is_clause_starter(std::string_view w) noexcept {
    return w == "SELECT" || w == "FROM" || w == "WHERE" || w == "HAVING" ||
           w == "QUALIFY" || w == "LIMIT" || w == "OFFSET" || w == "WINDOW" ||
           w == "UNION" || w == "INTERSECT" || w == "EXCEPT" ||
           w == "PIVOT" || w == "UNPIVOT" || w == "VALUES" || w == "SET";
}

[[nodiscard]] bool is_keyword_space_before_lparen(std::string_view upper_word) noexcept {
    return upper_word == "AS" || upper_word == "IN" || upper_word == "OVER" ||
           upper_word == "AND" || upper_word == "OR" || upper_word == "NOT" ||
           upper_word == "WHERE" || upper_word == "HAVING" || upper_word == "ON" ||
           upper_word == "WHEN" || upper_word == "THEN" || upper_word == "ELSE" ||
           upper_word == "FROM" || upper_word == "JOIN" || upper_word == "USING" ||
           upper_word == "EXCLUDE" || upper_word == "REPLACE" || upper_word == "RENAME" ||
           upper_word == "REPEATABLE" || upper_word == "VALUES" || upper_word == "SELECT" ||
           upper_word == "CASE" || upper_word == "EXISTS" || upper_word == "FILTER" ||
           upper_word == "QUALIFY" || upper_word == "BY";
}

[[nodiscard]] bool is_table_introducer(std::string_view upper_word) noexcept {
    return upper_word == "FROM" || upper_word == "JOIN" || upper_word == "INTO" ||
           upper_word == "UPDATE" || upper_word == "TABLE" || upper_word == "DESCRIBE" ||
           upper_word == "SUMMARIZE" || upper_word == "PIVOT" || upper_word == "UNPIVOT";
}

[[nodiscard]] bool is_alias_stopper(std::string_view upper_word) noexcept {
    return upper_word == "ON" || upper_word == "USING" || upper_word == "WHERE" ||
           upper_word == "GROUP" || upper_word == "HAVING" || upper_word == "ORDER" ||
           upper_word == "LIMIT" || upper_word == "OFFSET" || upper_word == "QUALIFY" ||
           upper_word == "WINDOW" || upper_word == "UNION" || upper_word == "INTERSECT" ||
           upper_word == "EXCEPT" || upper_word == "JOIN" || is_join_modifier(upper_word) ||
           upper_word == "SET" || upper_word == "SELECT" || upper_word == "FROM" ||
           upper_word == "PIVOT" || upper_word == "UNPIVOT";
}

void append_indent(std::string& out, int level) {
    if (level > 0) {
        out.append(static_cast<size_t>(level) * 4, ' ');
    }
}

void trim_trailing_spaces(std::string& out) {
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
}

void ensure_newline(std::string& out) {
    trim_trailing_spaces(out);
    if (!out.empty() && out.back() != '\n') {
        out.push_back('\n');
    }
}

struct FormatToken {
    SqlTokenKind kind;
    std::string text;       // 原始或大写化后的文本
    std::string upper;      // 仅对 Identifier 填充大写版本
    bool had_newline_before = false;
};

// 格式化单条语句（不含外部分号）
std::string format_single_statement(const std::vector<SqlToken>& raw_tokens,
                                    size_t begin_idx, size_t end_idx,
                                    std::string_view src) {
    // 1. 过滤空白，同时记录每个有效 token 之前是否存在换行（用于保留注释换行语义）
    std::vector<FormatToken> toks;
    toks.reserve(end_idx - begin_idx);
    bool seen_nl = false;
    for (size_t i = begin_idx; i < end_idx; ++i) {
        const auto& t = raw_tokens[i];
        std::string_view tv = t.text(src);
        if (t.kind == SqlTokenKind::Whitespace) {
            if (tv.find('\n') != std::string_view::npos) {
                seen_nl = true;
            }
            continue;
        }
        FormatToken ft;
        ft.kind = t.kind;
        ft.had_newline_before = seen_nl;
        seen_nl = false;
        if (t.kind == SqlTokenKind::Identifier) {
            ft.upper = to_upper_ascii(tv);
            if (is_sql_keyword(ft.upper)) {
                ft.text = ft.upper;
            } else {
                ft.text = std::string(tv);
            }
        } else {
            ft.text = std::string(tv);
        }
        toks.push_back(std::move(ft));
    }

    if (toks.empty()) {
        return {};
    }

    // 2. 预计算每个 '(' 对应的 ')'，判断括号块是否为子查询/CTE（内部含 SELECT/PIVOT/UNPIVOT/WITH）
    std::vector<int> match_rparen(toks.size(), -1);
    std::vector<bool> lparen_is_block(toks.size(), false);
    std::vector<size_t> lparen_stack;
    for (size_t i = 0; i < toks.size(); ++i) {
        if (toks[i].kind == SqlTokenKind::LParen) {
            lparen_stack.push_back(i);
        } else if (toks[i].kind == SqlTokenKind::RParen) {
            if (!lparen_stack.empty()) {
                size_t open = lparen_stack.back();
                lparen_stack.pop_back();
                match_rparen[open] = static_cast<int>(i);
                // 检查 open+1 处第一个非注释 token 是否是 SELECT/WITH/PIVOT/UNPIVOT
                for (size_t j = open + 1; j < i; ++j) {
                    if (toks[j].kind == SqlTokenKind::LineComment ||
                        toks[j].kind == SqlTokenKind::BlockComment) {
                        continue;
                    }
                    if (toks[j].kind == SqlTokenKind::Identifier &&
                        (toks[j].upper == "SELECT" || toks[j].upper == "WITH" ||
                         toks[j].upper == "PIVOT" || toks[j].upper == "UNPIVOT")) {
                        lparen_is_block[open] = true;
                    }
                    break;
                }
            }
        }
    }

    // 3. 逐 token 格式化输出
    struct ScopeState {
        int base_indent = 0;
        bool is_block_paren = false;
        bool in_select_list = false;
        bool in_where_like = false;
        bool in_with_clause = false;
        int between_pending = 0; // BETWEEN ... AND 不折行
    };

    std::vector<ScopeState> scopes;
    scopes.push_back(ScopeState{0, false, false, false, false, 0});

    std::string out;
    out.reserve(src.size() + 64);

    auto cur_scope = [&]() -> ScopeState& { return scopes.back(); };

    // 前一个非注释 token 信息（用于决定空格）
    bool has_prev_code = false;
    SqlTokenKind prev_kind = SqlTokenKind::Whitespace;
    std::string prev_upper;
    std::string prev_text;
    bool prev_is_unary_sign = false;
    bool at_line_start = true;
    int case_depth = 0;

    auto is_unary_sign_context = [&]() -> bool {
        if (!has_prev_code) return true;
        if (prev_kind == SqlTokenKind::LParen || prev_kind == SqlTokenKind::Comma ||
            prev_kind == SqlTokenKind::Operator) {
            return true;
        }
        if (prev_kind == SqlTokenKind::Identifier) {
            return is_sql_keyword(prev_upper) && prev_upper != "NULL" &&
                   prev_upper != "TRUE" && prev_upper != "FALSE" && prev_upper != "END";
        }
        return false;
    };

    auto emit_newline_and_indent = [&](int indent_level) {
        ensure_newline(out);
        append_indent(out, indent_level);
        at_line_start = true;
    };

    auto needs_space_before = [&](const FormatToken& ft) -> bool {
        if (at_line_start || !has_prev_code) return false;
        if (ft.kind == SqlTokenKind::Comma || ft.kind == SqlTokenKind::RParen ||
            ft.kind == SqlTokenKind::Dot || ft.kind == SqlTokenKind::Semicolon) {
            return false;
        }
        if (prev_kind == SqlTokenKind::LParen || prev_kind == SqlTokenKind::Dot) {
            return false;
        }
        if (prev_kind == SqlTokenKind::Operator && prev_text == "::") {
            return false;
        }
        if (ft.kind == SqlTokenKind::Operator && ft.text == "::") {
            return false;
        }
        if (prev_is_unary_sign &&
            (ft.kind == SqlTokenKind::Number || ft.kind == SqlTokenKind::Identifier ||
             ft.kind == SqlTokenKind::DoubleQuotedIdent || ft.kind == SqlTokenKind::LParen ||
             ft.kind == SqlTokenKind::Parameter)) {
            return false;
        }
        if (ft.kind == SqlTokenKind::LParen) {
            if (prev_kind == SqlTokenKind::Identifier) {
                return is_keyword_space_before_lparen(prev_upper);
            }
            if (prev_kind == SqlTokenKind::Operator || prev_kind == SqlTokenKind::Comma) {
                return true;
            }
            return false;
        }
        return true;
    };

    for (size_t i = 0; i < toks.size(); ++i) {
        const auto& ft = toks[i];

        // 注释原样保留
        if (ft.kind == SqlTokenKind::LineComment) {
            if (!out.empty() && !at_line_start) {
                if (ft.had_newline_before) {
                    emit_newline_and_indent(cur_scope().base_indent);
                } else {
                    out.push_back(' ');
                }
            } else if (out.empty()) {
                append_indent(out, cur_scope().base_indent);
            }
            out += ft.text;
            emit_newline_and_indent(cur_scope().base_indent);
            continue;
        }
        if (ft.kind == SqlTokenKind::BlockComment) {
            if (!at_line_start) {
                if (ft.had_newline_before) {
                    emit_newline_and_indent(cur_scope().base_indent);
                } else {
                    out.push_back(' ');
                }
            }
            out += ft.text;
            at_line_start = false;
            continue;
        }

        // 左括号处理
        if (ft.kind == SqlTokenKind::LParen) {
            if (needs_space_before(ft)) {
                out.push_back(' ');
            }
            out.push_back('(');
            at_line_start = false;
            bool is_blk = lparen_is_block[i];
            ScopeState child;
            child.base_indent = cur_scope().base_indent + (is_blk ? 1 : 0);
            child.is_block_paren = is_blk;
            scopes.push_back(child);
            if (is_blk) {
                emit_newline_and_indent(child.base_indent);
            }
            has_prev_code = true;
            prev_kind = ft.kind;
            prev_upper.clear();
            prev_text = "(";
            prev_is_unary_sign = false;
            continue;
        }

        // 右括号处理
        if (ft.kind == SqlTokenKind::RParen) {
            bool was_blk = scopes.size() > 1 && scopes.back().is_block_paren;
            if (scopes.size() > 1) {
                scopes.pop_back();
            }
            if (was_blk) {
                emit_newline_and_indent(cur_scope().base_indent);
            }
            out.push_back(')');
            at_line_start = false;
            has_prev_code = true;
            prev_kind = ft.kind;
            prev_upper.clear();
            prev_text = ")";
            prev_is_unary_sign = false;
            continue;
        }

        // 逗号处理
        if (ft.kind == SqlTokenKind::Comma) {
            out.push_back(',');
            at_line_start = false;
            if (cur_scope().in_select_list && case_depth == 0) {
                emit_newline_and_indent(cur_scope().base_indent + 1);
            } else if (cur_scope().in_with_clause && prev_kind == SqlTokenKind::RParen) {
                emit_newline_and_indent(cur_scope().base_indent);
            }
            has_prev_code = true;
            prev_kind = ft.kind;
            prev_upper.clear();
            prev_text = ",";
            prev_is_unary_sign = false;
            continue;
        }

        // 关键字子句断行判断（仅在非表达式括号内或子查询顶层）
        bool at_query_level = (scopes.size() == 1 || cur_scope().is_block_paren);
        if (ft.kind == SqlTokenKind::Identifier && at_query_level) {
            const std::string& kw = ft.upper;

            if (kw == "WITH") {
                if (!at_line_start) {
                    emit_newline_and_indent(cur_scope().base_indent);
                }
                cur_scope().in_with_clause = true;
                cur_scope().in_select_list = false;
                cur_scope().in_where_like = false;
                out += ft.text;
                // 若下一个非注释 token 不是 RECURSIVE，直接换行缩进 CTE 列表
                size_t nxt = i + 1;
                while (nxt < toks.size() && (toks[nxt].kind == SqlTokenKind::LineComment ||
                                             toks[nxt].kind == SqlTokenKind::BlockComment)) {
                    ++nxt;
                }
                if (nxt < toks.size() && !(toks[nxt].kind == SqlTokenKind::Identifier &&
                                           toks[nxt].upper == "RECURSIVE")) {
                    emit_newline_and_indent(cur_scope().base_indent);
                } else {
                    at_line_start = false;
                }
                has_prev_code = true;
                prev_kind = ft.kind;
                prev_upper = kw;
                prev_text = ft.text;
                prev_is_unary_sign = false;
                continue;
            }

            if (kw == "CASE") {
                ++case_depth;
            } else if (kw == "END" && case_depth > 0) {
                --case_depth;
            }

            if (kw == "BETWEEN") {
                ++cur_scope().between_pending;
            }

            // GROUP BY / ORDER BY
            bool is_group_or_order = (kw == "GROUP" || kw == "ORDER") &&
                                     (i + 1 < toks.size() && toks[i + 1].kind == SqlTokenKind::Identifier &&
                                      toks[i + 1].upper == "BY");

            // JOIN 及其修饰词（INNER/LEFT/RIGHT/FULL/CROSS/SEMI/ANTI/NATURAL/ASOF/POSITIONAL JOIN）
            bool starts_join = false;
            if (kw == "JOIN") {
                // 如果前一个词不是 JOIN 修饰词或 OUTER，则由 JOIN 自己起新行
                if (!(prev_kind == SqlTokenKind::Identifier &&
                      (is_join_modifier(prev_upper) || prev_upper == "OUTER"))) {
                    starts_join = true;
                }
            } else if (is_join_modifier(kw)) {
                // 若前一个词已是 ASOF（如 ASOF LEFT JOIN / ASOF INNER JOIN），由 ASOF 起新行，LEFT/INNER 不再重复换行
                const bool preceded_by_asof =
                    (prev_kind == SqlTokenKind::Identifier && prev_upper == "ASOF");
                if (!preceded_by_asof) {
                    // 向后看 1~3 个词是否跟 JOIN（如 LEFT JOIN / LEFT OUTER JOIN / ASOF LEFT JOIN / ASOF LEFT OUTER JOIN）
                    if ((i + 1 < toks.size() && toks[i + 1].upper == "JOIN") ||
                        (i + 2 < toks.size() &&
                         (toks[i + 1].upper == "OUTER" ||
                          (kw == "ASOF" && is_join_modifier(toks[i + 1].upper))) &&
                         toks[i + 2].upper == "JOIN") ||
                        (i + 3 < toks.size() && kw == "ASOF" &&
                         is_join_modifier(toks[i + 1].upper) && toks[i + 2].upper == "OUTER" &&
                         toks[i + 3].upper == "JOIN")) {
                        starts_join = true;
                    }
                }
            }

            // 判断是否为独立子句（注意排除 SELECT * EXCLUDE / REPLACE 和 UNION ALL 里的非子句词）
            bool starts_clause = false;
            if (case_depth == 0) {
                if (is_clause_starter(kw) || is_group_or_order || starts_join) {
                    // 特殊排除：UNPIVOT INCLUDE NULLS / PIVOT ... USING ... / ORDER BY 中的 NULLS
                    // 以及 WITH RECURSIVE 后面的 SELECT
                    if (kw == "SET" && prev_upper == "GROUPING") {
                        starts_clause = false;
                    } else if (kw == "VALUES" && prev_upper != "SELECT") {
                        starts_clause = true;
                    } else {
                        starts_clause = true;
                    }
                }
            }

            if (starts_clause) {
                if (!at_line_start) {
                    emit_newline_and_indent(cur_scope().base_indent);
                }
                if (kw == "SELECT") {
                    cur_scope().in_with_clause = false;
                    cur_scope().in_select_list = true;
                    cur_scope().in_where_like = false;
                } else if (kw == "WHERE" || kw == "HAVING" || kw == "QUALIFY") {
                    cur_scope().in_select_list = false;
                    cur_scope().in_where_like = true;
                } else {
                    cur_scope().in_select_list = false;
                    cur_scope().in_where_like = false;
                }
                out += ft.text;
                at_line_start = false;
                has_prev_code = true;
                prev_kind = ft.kind;
                prev_upper = kw;
                prev_text = ft.text;
                prev_is_unary_sign = false;
                continue;
            }

            // WHERE / HAVING / QUALIFY 顶层 AND / OR 折行（排除 BETWEEN ... AND）
            if (case_depth == 0 && cur_scope().in_where_like && (kw == "AND" || kw == "OR")) {
                if (kw == "AND" && cur_scope().between_pending > 0) {
                    --cur_scope().between_pending;
                } else {
                    emit_newline_and_indent(cur_scope().base_indent + 1);
                    out += ft.text;
                    at_line_start = false;
                    has_prev_code = true;
                    prev_kind = ft.kind;
                    prev_upper = kw;
                    prev_text = ft.text;
                    continue;
                }
            }
        } else if (ft.kind == SqlTokenKind::Identifier) {
            // 括号内部也跟踪 BETWEEN ... AND 与 CASE ... END
            if (ft.upper == "CASE") ++case_depth;
            else if (ft.upper == "END" && case_depth > 0) --case_depth;
            else if (ft.upper == "BETWEEN") ++cur_scope().between_pending;
            else if (ft.upper == "AND" && cur_scope().between_pending > 0) {
                --cur_scope().between_pending;
            }
        }

        // 普通 token 输出
        bool this_is_unary =
            (ft.kind == SqlTokenKind::Operator && (ft.text == "-" || ft.text == "+") &&
             is_unary_sign_context());
        if (needs_space_before(ft)) {
            out.push_back(' ');
        }
        out += ft.text;
        at_line_start = false;
        has_prev_code = true;
        prev_kind = ft.kind;
        prev_upper = ft.upper;
        prev_text = ft.text;
        prev_is_unary_sign = this_is_unary;
    }

    trim_trailing_spaces(out);
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return out;
}

} // namespace

std::vector<SqlToken> SqlFormatter::lex(std::string_view sql) {
    std::vector<SqlToken> tokens;
    const size_t n = sql.size();
    size_t i = 0;
    size_t line = 1;
    size_t col = 1;

    auto advance_char = [&]() -> char {
        char c = sql[i++];
        if (c == '\n') {
            ++line;
            col = 1;
        } else {
            ++col;
        }
        return c;
    };

    while (i < n) {
        size_t start = i;
        size_t start_line = line;
        size_t start_col = col;
        unsigned char c = static_cast<unsigned char>(sql[i]);

        // 1. 空白字符
        if (is_ascii_space(c)) {
            while (i < n && is_ascii_space(static_cast<unsigned char>(sql[i]))) {
                advance_char();
            }
            tokens.push_back(SqlToken{SqlTokenKind::Whitespace, start, i - start, start_line, start_col});
            continue;
        }

        // 2. 单行注释 -- ...
        if (c == '-' && i + 1 < n && sql[i + 1] == '-') {
            advance_char();
            advance_char();
            while (i < n && sql[i] != '\n') {
                advance_char();
            }
            tokens.push_back(SqlToken{SqlTokenKind::LineComment, start, i - start, start_line, start_col});
            continue;
        }

        // 3. 块注释 /* ... */（支持 DuckDB/PostgreSQL 嵌套块注释）
        if (c == '/' && i + 1 < n && sql[i + 1] == '*') {
            advance_char();
            advance_char();
            int depth = 1;
            while (i < n && depth > 0) {
                if (sql[i] == '/' && i + 1 < n && sql[i + 1] == '*') {
                    advance_char();
                    advance_char();
                    ++depth;
                } else if (sql[i] == '*' && i + 1 < n && sql[i + 1] == '/') {
                    advance_char();
                    advance_char();
                    --depth;
                } else {
                    advance_char();
                }
            }
            tokens.push_back(SqlToken{SqlTokenKind::BlockComment, start, i - start, start_line, start_col});
            continue;
        }

        // 4. PostgreSQL/DuckDB 转义字符串 E'...' / e'...'
        if ((c == 'E' || c == 'e') && i + 1 < n && sql[i + 1] == '\'') {
            advance_char(); // E
            advance_char(); // '
            while (i < n) {
                char ch = advance_char();
                if (ch == '\\' && i < n) {
                    advance_char();
                } else if (ch == '\'') {
                    if (i < n && sql[i] == '\'') {
                        advance_char();
                    } else {
                        break;
                    }
                }
            }
            tokens.push_back(SqlToken{SqlTokenKind::SingleQuotedString, start, i - start, start_line, start_col});
            continue;
        }

        // 5. 普通单引号字符串 '...'
        if (c == '\'') {
            advance_char();
            while (i < n) {
                char ch = advance_char();
                if (ch == '\'') {
                    if (i < n && sql[i] == '\'') {
                        advance_char();
                    } else {
                        break;
                    }
                }
            }
            tokens.push_back(SqlToken{SqlTokenKind::SingleQuotedString, start, i - start, start_line, start_col});
            continue;
        }

        // 6. 双引号标识符 "..."
        if (c == '"') {
            advance_char();
            while (i < n) {
                char ch = advance_char();
                if (ch == '"') {
                    if (i < n && sql[i] == '"') {
                        advance_char();
                    } else {
                        break;
                    }
                }
            }
            tokens.push_back(SqlToken{SqlTokenKind::DoubleQuotedIdent, start, i - start, start_line, start_col});
            continue;
        }

        // 7. 美元符：$$...$$ / $tag$...$tag$ 或命名参数 $var
        if (c == '$') {
            // 先检查是否匹配 $$ 或 $tag$
            size_t scan = i + 1;
            bool is_dollar_quote = false;
            if (scan < n && sql[scan] == '$') {
                is_dollar_quote = true;
                ++scan;
            } else if (scan < n && is_ident_start(static_cast<unsigned char>(sql[scan]))) {
                while (scan < n && is_ident_continue(static_cast<unsigned char>(sql[scan]))) {
                    ++scan;
                }
                if (scan < n && sql[scan] == '$') {
                    is_dollar_quote = true;
                    ++scan;
                }
            }

            if (is_dollar_quote) {
                std::string_view tag = sql.substr(i, scan - i);
                while (i < scan) advance_char();
                while (i < n) {
                    if (sql[i] == '$' && i + tag.size() <= n && sql.substr(i, tag.size()) == tag) {
                        for (size_t k = 0; k < tag.size(); ++k) advance_char();
                        break;
                    }
                    advance_char();
                }
                tokens.push_back(SqlToken{SqlTokenKind::DollarQuotedString, start, i - start, start_line, start_col});
                continue;
            }

            // 检查是否为命名参数 $var（$ 后跟标识符起始字符）
            if (i + 1 < n && is_ident_start(static_cast<unsigned char>(sql[i + 1]))) {
                advance_char(); // '$'
                while (i < n && is_ident_continue(static_cast<unsigned char>(sql[i]))) {
                    advance_char();
                }
                tokens.push_back(SqlToken{SqlTokenKind::Parameter, start, i - start, start_line, start_col});
                continue;
            }

            // 位置参数如 $1 或孤立 $
            advance_char();
            while (i < n && is_ascii_digit(static_cast<unsigned char>(sql[i]))) {
                advance_char();
            }
            tokens.push_back(SqlToken{SqlTokenKind::Operator, start, i - start, start_line, start_col});
            continue;
        }

        // 8. 数值字面量（含 0x 十六进制、小数、科学计数法、下划线分隔符）
        if (is_ascii_digit(c) ||
            (c == '.' && i + 1 < n && is_ascii_digit(static_cast<unsigned char>(sql[i + 1])))) {
            if (c == '0' && i + 1 < n && (sql[i + 1] == 'x' || sql[i + 1] == 'X')) {
                advance_char();
                advance_char();
                while (i < n && (std::isxdigit(static_cast<unsigned char>(sql[i])) || sql[i] == '_')) {
                    advance_char();
                }
            } else {
                while (i < n && (is_ascii_digit(static_cast<unsigned char>(sql[i])) || sql[i] == '_')) {
                    advance_char();
                }
                if (i < n && sql[i] == '.' && !(i + 1 < n && sql[i + 1] == '.')) {
                    advance_char();
                    while (i < n && (is_ascii_digit(static_cast<unsigned char>(sql[i])) || sql[i] == '_')) {
                        advance_char();
                    }
                }
                if (i < n && (sql[i] == 'e' || sql[i] == 'E')) {
                    size_t save_i = i;
                    size_t save_l = line;
                    size_t save_c = col;
                    advance_char();
                    if (i < n && (sql[i] == '+' || sql[i] == '-')) advance_char();
                    if (i < n && is_ascii_digit(static_cast<unsigned char>(sql[i]))) {
                        while (i < n && (is_ascii_digit(static_cast<unsigned char>(sql[i])) || sql[i] == '_')) {
                            advance_char();
                        }
                    } else {
                        i = save_i;
                        line = save_l;
                        col = save_c;
                    }
                }
            }
            tokens.push_back(SqlToken{SqlTokenKind::Number, start, i - start, start_line, start_col});
            continue;
        }

        // 9. 普通标识符 / SQL 关键字
        if (is_ident_start(c)) {
            advance_char();
            while (i < n && is_ident_continue(static_cast<unsigned char>(sql[i]))) {
                advance_char();
            }
            tokens.push_back(SqlToken{SqlTokenKind::Identifier, start, i - start, start_line, start_col});
            continue;
        }

        // 10. 单字符标点
        if (c == ';') {
            advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::Semicolon, start, 1, start_line, start_col});
            continue;
        }
        if (c == ',') {
            advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::Comma, start, 1, start_line, start_col});
            continue;
        }
        if (c == '(') {
            advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::LParen, start, 1, start_line, start_col});
            continue;
        }
        if (c == ')') {
            advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::RParen, start, 1, start_line, start_col});
            continue;
        }
        if (c == '.') {
            advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::Dot, start, 1, start_line, start_col});
            continue;
        }

        // 11. 多字符操作符
        if (i + 2 < n && sql.substr(i, 3) == "->>") {
            advance_char(); advance_char(); advance_char();
            tokens.push_back(SqlToken{SqlTokenKind::Operator, start, 3, start_line, start_col});
            continue;
        }
        if (i + 1 < n) {
            std::string_view two = sql.substr(i, 2);
            if (two == "<>" || two == "!=" || two == "<=" || two == ">=" ||
                two == "||" || two == "::" || two == "->" || two == "**" ||
                two == "//" || two == "==" || two == ":=" || two == "=>") {
                advance_char(); advance_char();
                tokens.push_back(SqlToken{SqlTokenKind::Operator, start, 2, start_line, start_col});
                continue;
            }
        }

        // 12. 单字符操作符/符号
        advance_char();
        tokens.push_back(SqlToken{SqlTokenKind::Operator, start, 1, start_line, start_col});
    }

    return tokens;
}

std::vector<DetailedStatementSpan> SqlFormatter::split_statements_detailed(std::string_view sql) {
    std::vector<DetailedStatementSpan> result;
    auto tokens = lex(sql);

    auto flush_range = [&](size_t first_idx, size_t last_idx) {
        if (first_idx >= last_idx) return;
        // 找到首尾非空白 token，并确认区间内至少含有一个非注释的实质 SQL token
        size_t first_non_ws = last_idx;
        size_t last_non_ws = last_idx;
        bool has_code = false;
        for (size_t i = first_idx; i < last_idx; ++i) {
            auto k = tokens[i].kind;
            if (k == SqlTokenKind::Whitespace) continue;
            if (first_non_ws == last_idx) first_non_ws = i;
            last_non_ws = i;
            if (k != SqlTokenKind::LineComment && k != SqlTokenKind::BlockComment) {
                has_code = true;
            }
        }
        if (!has_code || first_non_ws == last_idx) return;

        size_t start_off = tokens[first_non_ws].start;
        size_t end_off = tokens[last_non_ws].start + tokens[last_non_ws].length;
        size_t start_line = tokens[first_non_ws].line;
        // 计算 end_line：统计最后一个 token 内部的换行数
        size_t end_line = tokens[last_non_ws].line;
        std::string_view last_tv = tokens[last_non_ws].text(sql);
        for (char ch : last_tv) {
            if (ch == '\n') ++end_line;
        }

        DetailedStatementSpan span;
        span.sql = std::string(sql.substr(start_off, end_off - start_off));
        span.start_offset = start_off;
        span.end_offset = end_off;
        span.start_line = start_line;
        span.end_line = end_line;
        result.push_back(std::move(span));
    };

    size_t seg_start = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].kind == SqlTokenKind::Semicolon) {
            flush_range(seg_start, i);
            seg_start = i + 1;
        }
    }
    flush_range(seg_start, tokens.size());
    return result;
}

std::vector<SqlStatementSpan> SqlFormatter::split_statements(std::string_view sql) {
    auto detailed = split_statements_detailed(sql);
    std::vector<SqlStatementSpan> out;
    out.reserve(detailed.size());
    for (auto& d : detailed) {
        out.push_back(SqlStatementSpan{std::move(d.sql), d.start_offset, d.end_offset});
    }
    return out;
}

std::string SqlFormatter::format_sql(std::string_view sql) {
    auto tokens = lex(sql);
    if (tokens.empty()) return {};

    // 检测是否包含分号，若为多语句则在语句间添加 ";\n\n"
    std::vector<std::pair<size_t, size_t>> ranges;
    bool had_trailing_semicolon = false;
    size_t seg_start = 0;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].kind == SqlTokenKind::Semicolon) {
            ranges.emplace_back(seg_start, i);
            seg_start = i + 1;
            had_trailing_semicolon = true;
        } else if (tokens[i].kind != SqlTokenKind::Whitespace) {
            had_trailing_semicolon = false;
        }
    }
    if (seg_start < tokens.size()) {
        ranges.emplace_back(seg_start, tokens.size());
    }

    std::vector<std::string> formatted_stmts;
    for (auto [b, e] : ranges) {
        std::string stmt = format_single_statement(tokens, b, e, sql);
        if (!stmt.empty()) {
            formatted_stmts.push_back(std::move(stmt));
        }
    }

    if (formatted_stmts.empty()) return {};

    std::string out;
    for (size_t i = 0; i < formatted_stmts.size(); ++i) {
        if (i > 0) {
            out += ";\n\n";
        }
        out += formatted_stmts[i];
    }
    if (had_trailing_semicolon) {
        out.push_back(';');
    }
    return out;
}

Result<std::string> SqlFormatter::substitute_params(std::string_view sql,
                                                    const std::vector<SqlParamDef>& params) {
    std::unordered_map<std::string, const SqlParamDef*> param_map;
    param_map.reserve(params.size());
    for (const auto& p : params) {
        std::string key = p.name;
        if (!key.empty() && key.front() == '$') {
            key.erase(key.begin());
        }
        if (!key.empty()) {
            param_map[key] = &p;
        }
    }

    auto tokens = lex(sql);
    std::string out;
    out.reserve(sql.size() + 32);

    for (const auto& tok : tokens) {
        std::string_view tv = tok.text(sql);
        if (tok.kind != SqlTokenKind::Parameter) {
            out.append(tv);
            continue;
        }

        std::string param_name(tv.substr(1)); // 去掉前导 '$'
        auto it = param_map.find(param_name);
        if (it == param_map.end()) {
            return Error::make(ErrorCode::InvalidArgument,
                               "缺少 SQL 参数定义：$" + param_name,
                               "第 " + std::to_string(tok.line) + " 行第 " +
                                   std::to_string(tok.column) + " 列");
        }

        const SqlParamDef& def = *it->second;
        std::string vtype = def.value_type.empty() ? "text" : def.value_type;
        if (vtype == "text") {
            out += quote_literal(def.value);
        } else if (vtype == "number") {
            auto trimmed = trim_view(def.value);
            if (!is_valid_number_literal(trimmed)) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "数值参数 $" + param_name + " 格式无效：" + def.value);
            }
            out.append(trimmed);
        } else if (vtype == "bool") {
            auto trimmed = trim_view(def.value);
            if (trimmed == "true" || trimmed == "TRUE" || trimmed == "1" || trimmed == "是") {
                out += "TRUE";
            } else if (trimmed == "false" || trimmed == "FALSE" || trimmed == "0" || trimmed == "否") {
                out += "FALSE";
            } else {
                return Error::make(ErrorCode::InvalidArgument,
                                   "布尔参数 $" + param_name + " 取值无效：" + def.value);
            }
        } else if (vtype == "date") {
            if (trim_view(def.value).empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "日期参数 $" + param_name + " 不能为空");
            }
            out += "DATE " + quote_literal(def.value);
        } else if (vtype == "timestamp") {
            if (trim_view(def.value).empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "时间戳参数 $" + param_name + " 不能为空");
            }
            out += "TIMESTAMP " + quote_literal(def.value);
        } else if (vtype == "raw") {
            out += def.value;
        } else if (vtype == "ident") {
            if (def.value.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "标识符参数 $" + param_name + " 不能为空");
            }
            out += quote_ident(def.value);
        } else {
            return Error::make(ErrorCode::InvalidArgument,
                               "不支持的参数类型：" + vtype + "（参数 $" + param_name + "）");
        }
    }

    return out;
}

std::vector<std::string> SqlFormatter::extract_param_names(std::string_view sql) {
    auto tokens = lex(sql);
    std::vector<std::string> names;
    std::unordered_set<std::string> seen;
    for (const auto& tok : tokens) {
        if (tok.kind == SqlTokenKind::Parameter && tok.length > 1) {
            std::string name(tok.text(sql).substr(1));
            if (seen.insert(name).second) {
                names.push_back(std::move(name));
            }
        }
    }
    return names;
}

CompletionContext SqlFormatter::analyze_completion_context(std::string_view sql,
                                                           size_t cursor_offset) {
    CompletionContext ctx;
    cursor_offset = std::min(cursor_offset, sql.size());
    ctx.replace_start = cursor_offset;
    ctx.replace_end = cursor_offset;

    auto all_tokens = lex(sql);

    // 1. 收集所有表别名映射（FROM tbl [AS] alias / JOIN tbl [AS] alias）
    std::unordered_map<std::string, std::string> alias_to_table;
    std::vector<SqlToken> sig_all;
    sig_all.reserve(all_tokens.size());
    for (const auto& t : all_tokens) {
        if (t.kind != SqlTokenKind::Whitespace &&
            t.kind != SqlTokenKind::LineComment &&
            t.kind != SqlTokenKind::BlockComment) {
            sig_all.push_back(t);
        }
    }
    for (size_t i = 0; i + 1 < sig_all.size(); ++i) {
        if (sig_all[i].kind != SqlTokenKind::Identifier) continue;
        std::string kw = to_upper_ascii(sig_all[i].text(sql));
        if (kw != "FROM" && kw != "JOIN") continue;

        size_t tbl_idx = i + 1;
        if (tbl_idx >= sig_all.size()) break;
        if (sig_all[tbl_idx].kind != SqlTokenKind::Identifier &&
            sig_all[tbl_idx].kind != SqlTokenKind::DoubleQuotedIdent) {
            continue;
        }
        std::string table_name = unquote_ident(sig_all[tbl_idx].text(sql));
        // 处理 schema.table
        if (tbl_idx + 2 < sig_all.size() && sig_all[tbl_idx + 1].kind == SqlTokenKind::Dot &&
            (sig_all[tbl_idx + 2].kind == SqlTokenKind::Identifier ||
             sig_all[tbl_idx + 2].kind == SqlTokenKind::DoubleQuotedIdent)) {
            table_name = unquote_ident(sig_all[tbl_idx + 2].text(sql));
            tbl_idx += 2;
        }

        size_t next_idx = tbl_idx + 1;
        if (next_idx < sig_all.size() && sig_all[next_idx].kind == SqlTokenKind::Identifier &&
            to_upper_ascii(sig_all[next_idx].text(sql)) == "AS") {
            ++next_idx;
        }
        if (next_idx < sig_all.size() &&
            (sig_all[next_idx].kind == SqlTokenKind::Identifier ||
             sig_all[next_idx].kind == SqlTokenKind::DoubleQuotedIdent)) {
            std::string cand = unquote_ident(sig_all[next_idx].text(sql));
            if (sig_all[next_idx].kind == SqlTokenKind::DoubleQuotedIdent ||
                !is_alias_stopper(to_upper_ascii(cand))) {
                alias_to_table[to_upper_ascii(cand)] = table_name;
            }
        }
    }

    // 2. 判断光标是否落在字符串或注释内部
    for (const auto& t : all_tokens) {
        size_t end = t.start + t.length;
        if (cursor_offset > t.start && cursor_offset < end) {
            if (t.kind == SqlTokenKind::SingleQuotedString ||
                t.kind == SqlTokenKind::DollarQuotedString ||
                t.kind == SqlTokenKind::LineComment ||
                t.kind == SqlTokenKind::BlockComment) {
                ctx.inside_string_or_comment = true;
                return ctx;
            }
        }
        if (cursor_offset == end && t.kind == SqlTokenKind::LineComment) {
            ctx.inside_string_or_comment = true;
            return ctx;
        }
    }

    // 3. 对光标之前切片重新词法化，定位当前前缀与前序上下文
    std::string_view before = sql.substr(0, cursor_offset);
    auto prefix_tokens = lex(before);

    // 过滤非注释非空白 token，并检查最后一个 token 是否紧贴光标
    bool has_prefix_ident = false;
    if (!prefix_tokens.empty()) {
        const auto& last = prefix_tokens.back();
        if (last.start + last.length == cursor_offset &&
            last.kind == SqlTokenKind::Identifier) {
            has_prefix_ident = true;
            ctx.prefix = std::string(last.text(before));
            ctx.replace_start = last.start;
            ctx.replace_end = cursor_offset;
        }
    }

    std::vector<SqlToken> sig_before;
    for (size_t i = 0; i < prefix_tokens.size(); ++i) {
        if (has_prefix_ident && i + 1 == prefix_tokens.size()) break;
        auto k = prefix_tokens[i].kind;
        if (k != SqlTokenKind::Whitespace && k != SqlTokenKind::LineComment &&
            k != SqlTokenKind::BlockComment) {
            sig_before.push_back(prefix_tokens[i]);
        }
    }

    if (sig_before.empty()) {
        ctx.kind = CompletionKind::KeywordOrFunctionOrColumn;
        return ctx;
    }

    // 情况 A: 紧接在 `qualifier.` 之后 -> ColumnOfTable
    if (sig_before.back().kind == SqlTokenKind::Dot && sig_before.size() >= 2) {
        const auto& qual = sig_before[sig_before.size() - 2];
        if (qual.kind == SqlTokenKind::Identifier ||
            qual.kind == SqlTokenKind::DoubleQuotedIdent) {
            ctx.kind = CompletionKind::ColumnOfTable;
            ctx.qualifier_alias = unquote_ident(qual.text(before));
            auto it = alias_to_table.find(to_upper_ascii(ctx.qualifier_alias));
            ctx.qualifier_table = (it != alias_to_table.end()) ? it->second : ctx.qualifier_alias;
            return ctx;
        }
    }

    // 情况 B: 紧接在 FROM / JOIN / INTO / UPDATE / TABLE / DESCRIBE / SUMMARIZE / PIVOT / UNPIVOT 后
    if (sig_before.back().kind == SqlTokenKind::Identifier) {
        std::string prev_kw = to_upper_ascii(sig_before.back().text(before));
        if (is_table_introducer(prev_kw)) {
            ctx.kind = CompletionKind::TableOrView;
            return ctx;
        }
    }

    // 情况 C: FROM 表列表中的逗号后（如 `FROM t1, `）
    if (sig_before.back().kind == SqlTokenKind::Comma) {
        int paren = 0;
        for (size_t i = sig_before.size(); i-- > 0;) {
            if (sig_before[i].kind == SqlTokenKind::RParen) {
                ++paren;
            } else if (sig_before[i].kind == SqlTokenKind::LParen) {
                if (paren == 0) break;
                --paren;
            } else if (paren == 0 && sig_before[i].kind == SqlTokenKind::Identifier) {
                std::string kw = to_upper_ascii(sig_before[i].text(before));
                if (kw == "FROM") {
                    ctx.kind = CompletionKind::TableOrView;
                    return ctx;
                }
                if (is_clause_starter(kw) || kw == "GROUP" || kw == "ORDER") {
                    break;
                }
            }
        }
    }

    ctx.kind = CompletionKind::KeywordOrFunctionOrColumn;
    return ctx;
}

std::string SqlFormatter::rewrite_prev_identifier(std::string_view sql,
                                                  std::string_view target_cte) {
    auto tokens = lex(sql);
    std::string out;
    out.reserve(sql.size() + 32);

    SqlTokenKind prev_sig_kind = SqlTokenKind::Whitespace;
    for (const auto& tok : tokens) {
        std::string_view tv = tok.text(sql);
        if (tok.kind == SqlTokenKind::Identifier &&
            prev_sig_kind != SqlTokenKind::Dot &&
            equals_icase(tv, "_prev")) {
            out.append(target_cte);
        } else {
            out.append(tv);
        }
        if (tok.kind != SqlTokenKind::Whitespace &&
            tok.kind != SqlTokenKind::LineComment &&
            tok.kind != SqlTokenKind::BlockComment) {
            prev_sig_kind = tok.kind;
        }
    }
    return out;
}

} // namespace aurry
