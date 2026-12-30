#include "pipeline/sql_compiler.hpp"

#include "core/sql_utils.hpp"
#include "pipeline/diff_compiler.hpp"
#include "pipeline/drill_compiler.hpp"
#include "pipeline/pipeline_codec.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "pipeline/sql_formatter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace aurry {
namespace pipeline {
namespace {

constexpr int kMaxFilterCompileDepth = 64;

[[nodiscard]] std::string_view trim_sv(std::string_view s) noexcept {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 'a' && c <= 'z') out.push_back(static_cast<char>(c - 'a' + 'A'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

[[nodiscard]] std::string duckdb_base_type_upper(std::string_view dtype) {
    auto t = trim_sv(dtype);
    size_t paren = t.find('(');
    if (paren != std::string_view::npos) {
        t = trim_sv(t.substr(0, paren));
    }
    return to_upper_ascii(t);
}

[[nodiscard]] bool is_numeric_duckdb_type(std::string_view dtype) {
    std::string base = duckdb_base_type_upper(dtype);
    return base == "TINYINT" || base == "SMALLINT" || base == "INTEGER" || base == "INT" ||
           base == "INT1" || base == "INT2" || base == "INT4" || base == "INT8" ||
           base == "BIGINT" || base == "HUGEINT" || base == "UTINYINT" ||
           base == "USMALLINT" || base == "UINTEGER" || base == "UINT" ||
           base == "UBIGINT" || base == "UHUGEINT" || base == "DECIMAL" ||
           base == "NUMERIC" || base == "DEC" || base == "FLOAT" || base == "FLOAT4" ||
           base == "FLOAT8" || base == "REAL" || base == "DOUBLE" ||
           base == "DOUBLE PRECISION" || base == "SIGNED" || base == "SHORT" ||
           base == "LONG";
}

[[nodiscard]] bool is_temporal_duckdb_type(std::string_view dtype) {
    std::string base = duckdb_base_type_upper(dtype);
    return base == "DATE" || base == "DATETIME" || base.starts_with("TIMESTAMP");
}

[[nodiscard]] bool is_file_extension(std::string_view seg) {
    std::string low = to_lower_ascii(seg);
    return low == "csv" || low == "tsv" || low == "txt" || low == "xlsx" ||
           low == "xls" || low == "parquet" || low == "json" || low == "ndjson" ||
           low == "jsonl" || low == "db" || low == "sqlite" || low == "sqlite3" ||
           low == "duckdb" || low == "aurrydb";
}

[[nodiscard]] bool is_simple_relation_segment(std::string_view seg) {
    if (seg.empty()) return false;
    for (unsigned char c : seg) {
        if (c < 0x80 && !(std::isalnum(c) || c == '_')) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string escape_like_pattern(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        if (c == '\\' || c == '%' || c == '_') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    return out;
}

[[nodiscard]] std::string join_quoted_idents(const std::vector<std::string>& cols) {
    std::string out;
    for (size_t i = 0; i < cols.size(); ++i) {
        if (i > 0) out += ", ";
        out += quote_ident(cols[i]);
    }
    return out;
}

[[nodiscard]] Result<void> validate_non_empty_columns(const std::vector<std::string>& cols,
                                                      std::string_view ctx) {
    for (const auto& c : cols) {
        if (c.empty()) {
            return Error::make(ErrorCode::InvalidArgument,
                               std::string(ctx) + "包含空列名");
        }
    }
    return Result<void>::ok();
}

[[nodiscard]] Result<std::string> validate_duckdb_type(std::string_view raw_type) {
    auto t = trim_sv(raw_type);
    if (t.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "类型转换缺少目标数据类型");
    }
    for (unsigned char c : t) {
        bool ok = std::isalnum(c) || c == '_' || c == ' ' ||
                  c == '(' || c == ')' || c == ',' || c == '[' || c == ']';
        if (!ok) {
            return Error::make(ErrorCode::InvalidArgument,
                               "目标数据类型包含非法字符：" + std::string(t));
        }
    }
    return std::string(t);
}

[[nodiscard]] Result<std::string> validate_date_trunc_unit(std::string_view raw_unit) {
    std::string u = to_lower_ascii(trim_sv(raw_unit));
    if (u == "microsecond" || u == "millisecond" || u == "second" || u == "minute" ||
        u == "hour" || u == "day" || u == "week" || u == "month" || u == "quarter" ||
        u == "year") {
        return u;
    }
    return Error::make(ErrorCode::InvalidArgument,
                       "不支持的日期截断单位：" + std::string(raw_unit));
}

[[nodiscard]] Result<std::string> validate_range_interval_unit(std::string_view raw_unit) {
    std::string u = to_upper_ascii(trim_sv(raw_unit));
    if (u == "MICROSECOND" || u == "MILLISECOND" || u == "SECOND" || u == "MINUTE" ||
        u == "HOUR" || u == "DAY" || u == "WEEK" || u == "MONTH" || u == "QUARTER" ||
        u == "YEAR") {
        return u;
    }
    return Error::make(ErrorCode::InvalidArgument,
                       "不支持的时间间隔单位：" + std::string(raw_unit));
}

[[nodiscard]] Result<std::string> compile_json_or_nested_extract(std::string_view cur_expr,
                                                                 std::string_view raw_path,
                                                                 bool as_string) {
    auto path = trim_sv(raw_path);
    if (path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "JSON / 嵌套提取路径不能为空");
    }
    for (unsigned char c : path) {
        if (c < 0x20 || c == 0x7F) {
            return Error::make(ErrorCode::InvalidArgument, "JSON / 嵌套提取路径包含非法控制字符");
        }
    }

    // JSONPath 模式：以 '$' 开头，调用 DuckDB json_extract_string / json_extract
    if (path.front() == '$') {
        if (path.size() > 1 && path[1] != '.' && path[1] != '[') {
            return Error::make(ErrorCode::InvalidArgument,
                               "非法 JSONPath 语法（$ 后须接 . 或 [）：" + std::string(path));
        }
        std::string fn = as_string ? "json_extract_string" : "json_extract";
        return fn + "(" + std::string(cur_expr) + ", " + quote_literal(path) + ")";
    }

    // 嵌套 STRUCT / LIST 路径访问模式：如 user.address.city、items[1].price、[1]
    bool needs_parens = cur_expr.find('(') != std::string_view::npos;
    std::string out = needs_parens ? ("(" + std::string(cur_expr) + ")") : std::string(cur_expr);

    size_t i = 0;
    size_t n = path.size();
    while (i < n) {
        if (path[i] == '.') {
            return Error::make(ErrorCode::InvalidArgument,
                               "嵌套路径存在无效的点号位置：" + std::string(path));
        }
        if (path[i] == '[') {
            size_t close = path.find(']', i + 1);
            if (close == std::string_view::npos) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "嵌套路径缺少闭合方括号 ]：" + std::string(path));
            }
            std::string_view idx_sv = path.substr(i + 1, close - (i + 1));
            if (idx_sv.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "嵌套路径列表下标不能为空：" + std::string(path));
            }
            size_t start_digit = (idx_sv.front() == '-') ? 1 : 0;
            if (start_digit >= idx_sv.size()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "嵌套路径列表下标必须为整数：" + std::string(idx_sv));
            }
            for (size_t k = start_digit; k < idx_sv.size(); ++k) {
                if (!std::isdigit(static_cast<unsigned char>(idx_sv[k]))) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "嵌套路径列表下标必须为整数：" + std::string(idx_sv));
                }
            }
            out += "[" + std::string(idx_sv) + "]";
            i = close + 1;
            if (i < n) {
                if (path[i] == '.') {
                    ++i;
                    if (i >= n) {
                        return Error::make(ErrorCode::InvalidArgument,
                                           "嵌套路径不能以点号结尾：" + std::string(path));
                    }
                } else if (path[i] != '[') {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "嵌套路径方括号后须接 . 或 [：" + std::string(path));
                }
            }
        } else {
            size_t seg_start = i;
            while (i < n && path[i] != '.' && path[i] != '[') {
                unsigned char c = static_cast<unsigned char>(path[i]);
                if (c == ';' || c == '\'' || c == '"' || c == '(' || c == ')' ||
                    c == ']' || std::isspace(c)) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "嵌套路径字段名包含非法字符：" + std::string(path));
                }
                ++i;
            }
            std::string_view field = path.substr(seg_start, i - seg_start);
            if (field.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "嵌套路径字段名不能为空：" + std::string(path));
            }
            out += "." + quote_ident(field);
            if (i < n && path[i] == '.') {
                ++i;
                if (i >= n) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "嵌套路径不能以点号结尾：" + std::string(path));
                }
            }
        }
    }
    return out;
}

[[nodiscard]] Result<std::string> compile_filter_node_impl(const FilterNode& node, int depth) {
    if (depth > kMaxFilterCompileDepth) {
        return Error::make(ErrorCode::InvalidArgument, "筛选条件树嵌套层级过深");
    }

    if (node.is_group) {
        std::vector<std::string> parts;
        parts.reserve(node.children.size());
        for (const auto& ch : node.children) {
            AURRY_TRY(sub, compile_filter_node_impl(ch, depth + 1));
            if (!sub.empty()) {
                parts.push_back(std::move(sub));
            }
        }
        if (parts.empty()) {
            return node.negate ? std::string("FALSE") : std::string("TRUE");
        }
        std::string sep = (node.logic == LogicOp::And) ? " AND " : " OR ";
        std::string combined;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) combined += sep;
            combined += parts[i];
        }
        if (node.negate) {
            return "NOT (" + combined + ")";
        }
        if (parts.size() > 1) {
            return "(" + combined + ")";
        }
        return combined;
    }

    if (node.column.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "筛选条件缺少目标列名");
    }

    std::string lhs = quote_ident(node.column);
    auto make_rhs = [&](std::string_view val, std::string_view label) -> Result<std::string> {
        if (node.compare_to_column) {
            if (val.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "列间对比筛选缺少" + std::string(label) + "列名");
            }
            return quote_ident(val);
        }
        return format_sql_literal(val, node.value_type);
    };

    switch (node.op) {
        case FilterOp::Eq: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " = " + rhs + ")";
        }
        case FilterOp::Neq: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " <> " + rhs + ")";
        }
        case FilterOp::Gt: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " > " + rhs + ")";
        }
        case FilterOp::Gte: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " >= " + rhs + ")";
        }
        case FilterOp::Lt: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " < " + rhs + ")";
        }
        case FilterOp::Lte: {
            AURRY_TRY(rhs, make_rhs(node.value, "右值"));
            return "(" + lhs + " <= " + rhs + ")";
        }
        case FilterOp::Between: {
            AURRY_TRY(r1, make_rhs(node.value, "下界"));
            AURRY_TRY(r2, make_rhs(node.value2, "上界"));
            return "(" + lhs + " BETWEEN " + r1 + " AND " + r2 + ")";
        }
        case FilterOp::NotBetween: {
            AURRY_TRY(r1, make_rhs(node.value, "下界"));
            AURRY_TRY(r2, make_rhs(node.value2, "上界"));
            return "(" + lhs + " NOT BETWEEN " + r1 + " AND " + r2 + ")";
        }
        case FilterOp::Contains:
        case FilterOp::NotContains:
        case FilterOp::StartsWith:
        case FilterOp::EndsWith: {
            std::string like_kw = node.case_sensitive ? "LIKE" : "ILIKE";
            if (node.op == FilterOp::NotContains) {
                like_kw = node.case_sensitive ? "NOT LIKE" : "NOT ILIKE";
            }
            std::string pat_expr;
            if (node.compare_to_column) {
                if (node.value.empty()) {
                    return Error::make(ErrorCode::InvalidArgument, "列间模糊匹配缺少目标列名");
                }
                std::string esc_col =
                    "REPLACE(REPLACE(REPLACE(CAST(" + quote_ident(node.value) +
                    " AS VARCHAR), '\\', '\\\\'), '%', '\\%'), '_', '\\_')";
                if (node.op == FilterOp::Contains || node.op == FilterOp::NotContains) {
                    pat_expr = "'%' || " + esc_col + " || '%'";
                } else if (node.op == FilterOp::StartsWith) {
                    pat_expr = esc_col + " || '%'";
                } else {
                    pat_expr = "'%' || " + esc_col;
                }
            } else {
                std::string escaped = escape_like_pattern(node.value);
                if (node.op == FilterOp::Contains || node.op == FilterOp::NotContains) {
                    pat_expr = quote_literal("%" + escaped + "%");
                } else if (node.op == FilterOp::StartsWith) {
                    pat_expr = quote_literal(escaped + "%");
                } else {
                    pat_expr = quote_literal("%" + escaped);
                }
            }
            return "(CAST(" + lhs + " AS VARCHAR) " + like_kw + " " + pat_expr + " ESCAPE '\\')";
        }
        case FilterOp::Regex:
        case FilterOp::NotRegex: {
            std::string pat_expr;
            if (node.compare_to_column) {
                if (node.value.empty()) {
                    return Error::make(ErrorCode::InvalidArgument, "正则列间匹配缺少模式列名");
                }
                pat_expr = "CAST(" + quote_ident(node.value) + " AS VARCHAR)";
            } else {
                pat_expr = quote_literal(node.value);
            }
            std::string call = "REGEXP_MATCHES(CAST(" + lhs + " AS VARCHAR), " + pat_expr +
                               (node.case_sensitive ? ")" : ", 'i')");
            return (node.op == FilterOp::NotRegex) ? ("(NOT " + call + ")") : ("(" + call + ")");
        }
        case FilterOp::IsNull:
            return "(" + lhs + " IS NULL)";
        case FilterOp::IsNotNull:
            return "(" + lhs + " IS NOT NULL)";
        case FilterOp::IsBlank:
            return "(" + lhs + " IS NULL OR TRIM(CAST(" + lhs + " AS VARCHAR)) = '')";
        case FilterOp::IsNotBlank:
            return "(" + lhs + " IS NOT NULL AND TRIM(CAST(" + lhs + " AS VARCHAR)) <> '')";
        case FilterOp::InList:
        case FilterOp::NotInList: {
            if (node.values.empty()) {
                return (node.op == FilterOp::InList) ? std::string("FALSE") : std::string("TRUE");
            }
            std::string op_str = (node.op == FilterOp::InList) ? " IN (" : " NOT IN (";
            std::string out = "(" + lhs + op_str;
            for (size_t i = 0; i < node.values.size(); ++i) {
                if (i > 0) out += ", ";
                out += format_sql_literal(node.values[i], node.value_type);
            }
            out += "))";
            return out;
        }
    }
    return Error::make(ErrorCode::InvalidArgument, "未知的筛选运算符");
}

struct CompiledStepBlocks {
    std::vector<std::string> cte_blocks; // 包含可能的前置子 CTE 与最终 step_N CTE
    std::string final_cte;
};

std::string make_cte_block(std::string_view comment, std::string_view cte_name,
                           std::string_view body_sql) {
    std::string out;
    if (!comment.empty()) {
        out += "-- ";
        out += comment;
        out += "\n";
    }
    out += cte_name;
    out += " AS (\n";
    out += indent_lines(body_sql, 4);
    out += "\n)";
    return out;
}

// ============================================================================
// 步骤 (1): ColumnOps 编译（支持链式子 CTE，彻底避免 DuckDB 重复别名错误）
// ============================================================================

Result<CompiledStepBlocks> compile_column_ops(const ColumnOpsSpec& spec,
                                              std::string_view prev_cte,
                                              std::string_view step_cte,
                                              std::string_view step_comment) {
    struct Stage {
        // body_fn 接收前驱 CTE 名称，返回完整 SELECT SQL
        std::string sql_template_from_placeholder;
    };

    // 为了避免手工字符串替换，使用带回调的结构体表示每个内部阶段
    std::vector<std::function<std::string(std::string_view)>> stage_builders;

    std::vector<std::pair<std::string, std::string>> pending_renames;
    std::unordered_set<std::string> pending_rename_touched;

    std::vector<std::pair<std::string, std::string>> pending_replaces; // (col, expr)
    std::unordered_map<std::string, size_t> pending_replace_idx;

    auto flush_renames = [&]() {
        if (pending_renames.empty()) return;
        auto renames = std::move(pending_renames);
        pending_renames.clear();
        pending_rename_touched.clear();
        stage_builders.push_back([renames = std::move(renames)](std::string_view in_cte) {
            std::string sql = "SELECT * RENAME (\n";
            for (size_t i = 0; i < renames.size(); ++i) {
                sql += "    " + quote_ident(renames[i].first) + " AS " +
                       quote_ident(renames[i].second);
                if (i + 1 < renames.size()) sql += ",";
                sql += "\n";
            }
            sql += ")\nFROM ";
            sql += in_cte;
            return sql;
        });
    };

    auto flush_replaces = [&]() {
        if (pending_replaces.empty()) return;
        auto replaces = std::move(pending_replaces);
        pending_replaces.clear();
        pending_replace_idx.clear();
        stage_builders.push_back([replaces = std::move(replaces)](std::string_view in_cte) {
            std::string sql = "SELECT * REPLACE (\n";
            for (size_t i = 0; i < replaces.size(); ++i) {
                sql += "    " + replaces[i].second + " AS " + quote_ident(replaces[i].first);
                if (i + 1 < replaces.size()) sql += ",";
                sql += "\n";
            }
            sql += ")\nFROM ";
            sql += in_cte;
            return sql;
        });
    };

    for (const auto& act : spec.actions) {
        if (act.column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "列管理操作缺少目标列名");
        }

        if (act.op == ColumnActionKind::Rename) {
            if (act.new_name.empty()) {
                return Error::make(ErrorCode::InvalidArgument, "列重命名缺少新列名");
            }
            if (act.column == act.new_name) continue;
            flush_replaces();
            if (pending_rename_touched.contains(act.column) ||
                pending_rename_touched.contains(act.new_name)) {
                flush_renames();
            }
            pending_renames.emplace_back(act.column, act.new_name);
            pending_rename_touched.insert(act.column);
            pending_rename_touched.insert(act.new_name);
            continue;
        }

        if (act.op == ColumnActionKind::Split) {
            if (act.parts.empty()) {
                return Error::make(ErrorCode::InvalidArgument, "列拆分操作至少需要一个输出分片");
            }
            std::unordered_set<std::string> out_names;
            for (const auto& pt : act.parts) {
                if (pt.index < 1) {
                    return Error::make(ErrorCode::InvalidArgument, "列拆分下标必须 >= 1");
                }
                if (pt.output_column.empty()) {
                    return Error::make(ErrorCode::InvalidArgument, "列拆分缺少输出列名");
                }
                if (!out_names.insert(pt.output_column).second) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "列拆分存在重复的输出列名：" + pt.output_column);
                }
            }
            flush_renames();
            flush_replaces();

            std::string col = act.column;
            std::string delim = act.delimiter;
            std::vector<SplitPartSpec> parts = act.parts;
            stage_builders.push_back(
                [col = std::move(col), delim = std::move(delim),
                 parts = std::move(parts)](std::string_view in_cte) {
                    std::vector<std::string> replace_items;
                    std::vector<std::string> append_items;
                    for (const auto& pt : parts) {
                        std::string expr = "SPLIT_PART(CAST(" + quote_ident(col) +
                                           " AS VARCHAR), " + quote_literal(delim) + ", " +
                                           std::to_string(pt.index) + ") AS " +
                                           quote_ident(pt.output_column);
                        if (pt.output_column == col) {
                            replace_items.push_back(std::move(expr));
                        } else {
                            append_items.push_back(std::move(expr));
                        }
                    }
                    std::string sql = "SELECT\n";
                    if (!replace_items.empty()) {
                        sql += "    * REPLACE (" + replace_items[0] + ")";
                    } else {
                        sql += "    *";
                    }
                    for (const auto& item : append_items) {
                        sql += ",\n    " + item;
                    }
                    sql += "\nFROM ";
                    sql += in_cte;
                    return sql;
                });
            continue;
        }

        // JsonExtract / DateTrunc / FillFromColumn 若指定了新的 output_column（非空且不等于 column），追加为新列
        if ((act.op == ColumnActionKind::JsonExtract ||
             act.op == ColumnActionKind::DateTrunc ||
             act.op == ColumnActionKind::FillFromColumn) &&
            !act.output_column.empty() && act.output_column != act.column) {
            flush_renames();
            flush_replaces();

            std::string src_expr = quote_ident(act.column);
            std::string derived_expr;
            if (act.op == ColumnActionKind::JsonExtract) {
                AURRY_TRY(jx, compile_json_or_nested_extract(src_expr, act.json_path,
                                                             act.json_extract_as_string));
                derived_expr = std::move(jx);
            } else if (act.op == ColumnActionKind::DateTrunc) {
                AURRY_TRY(unit, validate_date_trunc_unit(act.date_trunc_unit));
                derived_expr = "DATE_TRUNC(" + quote_literal(unit) + ", " + src_expr + ")";
            } else {
                if (act.fallback_column.empty()) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "从其他列补空 (FillFromColumn) 缺少后备列名");
                }
                derived_expr = "COALESCE(" + src_expr + ", " + quote_ident(act.fallback_column) + ")";
            }
            std::string out_col = act.output_column;
            stage_builders.push_back(
                [derived_expr = std::move(derived_expr),
                 out_col = std::move(out_col)](std::string_view in_cte) {
                    return "SELECT\n    *,\n    " + derived_expr + " AS " +
                           quote_ident(out_col) + "\nFROM " + std::string(in_cte);
                });
            continue;
        }

        // 值转换类操作（Cast / FillNull / Trim / RegexReplace / Upper / Lower / JsonExtract / DateTrunc / NullIfBlank / FillFromColumn）：可对同列内联嵌套组合
        flush_renames();
        std::string cur_expr;
        auto it = pending_replace_idx.find(act.column);
        if (it != pending_replace_idx.end()) {
            cur_expr = pending_replaces[it->second].second;
        } else {
            cur_expr = quote_ident(act.column);
        }

        std::string next_expr;
        switch (act.op) {
            case ColumnActionKind::Cast: {
                AURRY_TRY(dtype, validate_duckdb_type(act.target_type));
                if (!act.parse_format.empty() && is_temporal_duckdb_type(dtype)) {
                    std::string parse_fn = act.safe_try_cast ? "TRY_STRPTIME" : "STRPTIME";
                    next_expr = "CAST(" + parse_fn + "(TRIM(CAST(" + cur_expr + " AS VARCHAR)), " +
                                quote_literal(act.parse_format) + ") AS " + dtype + ")";
                } else if (act.clean_numeric && is_numeric_duckdb_type(dtype)) {
                    std::string fn = act.safe_try_cast ? "TRY_CAST" : "CAST";
                    std::string stripped =
                        "REGEXP_REPLACE(TRIM(CAST(" + cur_expr +
                        " AS VARCHAR)), '[€£%¥￥$,，\\s\\x{3000}]', '', 'g')";
                    std::string cleaned =
                        "REGEXP_REPLACE(" + stripped + ", '^\\(([^()]+)\\)$', '-\\1')";
                    next_expr = fn + "(" + cleaned + " AS " + dtype + ")";
                } else {
                    std::string fn = act.safe_try_cast ? "TRY_CAST" : "CAST";
                    next_expr = fn + "(" + cur_expr + " AS " + dtype + ")";
                }
                break;
            }
            case ColumnActionKind::FillNull: {
                std::string lit = format_sql_literal(act.fill_value, act.value_type);
                next_expr = "COALESCE(" + cur_expr + ", " + lit + ")";
                break;
            }
            case ColumnActionKind::Trim: {
                std::string fn = "TRIM";
                if (act.trim_mode == "left") fn = "LTRIM";
                else if (act.trim_mode == "right") fn = "RTRIM";
                else if (act.trim_mode != "both" && !act.trim_mode.empty()) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "不支持的空白裁剪方向：" + act.trim_mode);
                }
                next_expr = fn + "(" + cur_expr + ")";
                break;
            }
            case ColumnActionKind::RegexReplace: {
                next_expr = "REGEXP_REPLACE(CAST(" + cur_expr + " AS VARCHAR), " +
                            quote_literal(act.pattern) + ", " +
                            quote_literal(act.replacement) +
                            (act.regex_global ? ", 'g')" : ")");
                break;
            }
            case ColumnActionKind::Upper:
                next_expr = "UPPER(" + cur_expr + ")";
                break;
            case ColumnActionKind::Lower:
                next_expr = "LOWER(" + cur_expr + ")";
                break;
            case ColumnActionKind::JsonExtract: {
                AURRY_TRY(jx, compile_json_or_nested_extract(cur_expr, act.json_path,
                                                             act.json_extract_as_string));
                next_expr = std::move(jx);
                break;
            }
            case ColumnActionKind::DateTrunc: {
                AURRY_TRY(unit, validate_date_trunc_unit(act.date_trunc_unit));
                next_expr = "DATE_TRUNC(" + quote_literal(unit) + ", " + cur_expr + ")";
                break;
            }
            case ColumnActionKind::NullIfBlank: {
                next_expr = "CASE WHEN TRIM(CAST(" + cur_expr +
                            " AS VARCHAR)) = '' THEN NULL ELSE " + cur_expr + " END";
                break;
            }
            case ColumnActionKind::FillFromColumn: {
                if (act.fallback_column.empty()) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "从其他列补空 (FillFromColumn) 缺少后备列名");
                }
                std::string fb_expr;
                auto fb_it = pending_replace_idx.find(act.fallback_column);
                if (fb_it != pending_replace_idx.end()) {
                    fb_expr = pending_replaces[fb_it->second].second;
                } else {
                    fb_expr = quote_ident(act.fallback_column);
                }
                next_expr = "COALESCE(" + cur_expr + ", " + fb_expr + ")";
                break;
            }
            case ColumnActionKind::Rename:
            case ColumnActionKind::Split:
                break;
        }

        if (it != pending_replace_idx.end()) {
            pending_replaces[it->second].second = std::move(next_expr);
        } else {
            pending_replace_idx[act.column] = pending_replaces.size();
            pending_replaces.emplace_back(act.column, std::move(next_expr));
        }
    }

    flush_renames();
    flush_replaces();

    // 最终列投影：selected_columns（重排与保留）或 hidden_columns（EXCLUDE 隐藏）
    if (!spec.selected_columns.empty()) {
        AURRY_TRY_VOID(validate_non_empty_columns(spec.selected_columns, "保留列列表"));
        auto cols = spec.selected_columns;
        stage_builders.push_back([cols = std::move(cols)](std::string_view in_cte) {
            std::string sql = "SELECT\n";
            for (size_t i = 0; i < cols.size(); ++i) {
                sql += "    " + quote_ident(cols[i]);
                if (i + 1 < cols.size()) sql += ",";
                sql += "\n";
            }
            sql += "FROM ";
            sql += in_cte;
            return sql;
        });
    } else if (!spec.hidden_columns.empty()) {
        AURRY_TRY_VOID(validate_non_empty_columns(spec.hidden_columns, "隐藏列列表"));
        auto cols = spec.hidden_columns;
        stage_builders.push_back([cols = std::move(cols)](std::string_view in_cte) {
            return "SELECT * EXCLUDE (" + join_quoted_idents(cols) + ")\nFROM " +
                   std::string(in_cte);
        });
    }

    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);

    if (stage_builders.empty()) {
        std::string body = "SELECT *\nFROM " + std::string(prev_cte);
        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    std::string cur_in(prev_cte);
    for (size_t i = 0; i < stage_builders.size(); ++i) {
        bool is_last = (i + 1 == stage_builders.size());
        std::string cte_name = is_last
                                   ? std::string(step_cte)
                                   : (std::string(step_cte) + "_" + std::to_string(i + 1));
        std::string comment = (i == 0) ? std::string(step_comment) : std::string{};
        std::string body = stage_builders[i](cur_in);
        res.cte_blocks.push_back(make_cte_block(comment, cte_name, body));
        cur_in = cte_name;
    }
    return res;
}

// ============================================================================
// 步骤 (2): Filter 编译
// ============================================================================

Result<CompiledStepBlocks> compile_filter_step(const FilterSpec& spec,
                                               std::string_view prev_cte,
                                               std::string_view step_cte,
                                               std::string_view step_comment) {
    AURRY_TRY(pred, compile_filter_node(spec.root));
    std::string body = "SELECT *\nFROM " + std::string(prev_cte);
    if (!pred.empty() && pred != "TRUE") {
        body += "\nWHERE " + pred;
    }
    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);
    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
    return res;
}

// ============================================================================
// 步骤 (3): ComputeWindow 编译（支持表达式、CASE WHEN 及全部 15 种窗口函数）
// ============================================================================

Result<std::string> compile_window_expr(const ComputeItem& item) {
    auto require_target = [&]() -> Result<std::string> {
        if (item.target_column.empty()) {
            return Error::make(ErrorCode::InvalidArgument,
                               "窗口计算项 \"" + item.output_column + "\" 缺少目标列名");
        }
        return quote_ident(item.target_column);
    };

    AURRY_TRY_VOID(validate_non_empty_columns(item.partition_by, "窗口分区列"));

    // pct_of_group 特化：分母仅按 PARTITION BY 求组内总和，不受 ORDER BY 累计影响
    if (item.window_func == WindowFunc::PctOfGroup) {
        AURRY_TRY(col, require_target());
        std::string over;
        if (!item.partition_by.empty()) {
            over = "PARTITION BY " + join_quoted_idents(item.partition_by);
        }
        return "CAST(" + col + " AS DOUBLE) / NULLIF(CAST(SUM(" + col + ") OVER (" + over +
               ") AS DOUBLE), 0)";
    }

    // cumulative_pct 特化：累计求和 / 分区总和（NULLIF 防除零）
    if (item.window_func == WindowFunc::CumulativePct) {
        AURRY_TRY(col, require_target());
        std::string part_only;
        if (!item.partition_by.empty()) {
            part_only = "PARTITION BY " + join_quoted_idents(item.partition_by);
        }
        std::string run_over = part_only;
        if (!item.order_by.empty()) {
            AURRY_TRY(ord, compile_sort_specs(item.order_by, false));
            if (!run_over.empty()) run_over += " ";
            run_over += "ORDER BY " + ord;
        }
        if (!run_over.empty()) run_over += " ";
        run_over += "ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW";
        return "CAST(SUM(" + col + ") OVER (" + run_over +
               ") AS DOUBLE) / NULLIF(CAST(SUM(" + col + ") OVER (" + part_only +
               ") AS DOUBLE), 0)";
    }

    // pct_change 特化：(col - LAG(col, offset)) / NULLIF(LAG(col, offset), 0)
    if (item.window_func == WindowFunc::PctChange) {
        AURRY_TRY(col, require_target());
        if (item.offset < 1) {
            return Error::make(ErrorCode::InvalidArgument, "环比变化率 (PctChange) 偏移量必须 >= 1");
        }
        std::string over_parts;
        if (!item.partition_by.empty()) {
            over_parts += "PARTITION BY " + join_quoted_idents(item.partition_by);
        }
        if (!item.order_by.empty()) {
            AURRY_TRY(ord, compile_sort_specs(item.order_by, false));
            if (!over_parts.empty()) over_parts += " ";
            over_parts += "ORDER BY " + ord;
        }
        std::string lag_expr = "LAG(" + col + ", " + std::to_string(item.offset);
        auto def = trim_sv(item.default_expr);
        if (!def.empty()) {
            lag_expr += ", " + std::string(def);
        }
        lag_expr += ") OVER (" + over_parts + ")";
        return "(CAST(" + col + " AS DOUBLE) - CAST(" + lag_expr +
               " AS DOUBLE)) / NULLIF(CAST(" + lag_expr + " AS DOUBLE), 0)";
    }

    bool supports_frame =
        item.window_func == WindowFunc::Sum ||
        item.window_func == WindowFunc::Avg ||
        item.window_func == WindowFunc::Count ||
        item.window_func == WindowFunc::Min ||
        item.window_func == WindowFunc::Max ||
        item.window_func == WindowFunc::RunningSum ||
        item.window_func == WindowFunc::FirstValue ||
        item.window_func == WindowFunc::LastValue;

    std::string over_parts;
    if (!item.partition_by.empty()) {
        over_parts += "PARTITION BY " + join_quoted_idents(item.partition_by);
    }
    if (!item.order_by.empty()) {
        AURRY_TRY(ord, compile_sort_specs(item.order_by, false));
        if (!over_parts.empty()) over_parts += " ";
        over_parts += "ORDER BY " + ord;
    }

    if (supports_frame) {
        std::string frame_sql;
        if (item.frame == WindowFrameMode::UnboundedPrecedingToCurrent) {
            frame_sql = "ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW";
        } else if (item.frame == WindowFrameMode::UnboundedPrecedingToUnboundedFollowing) {
            frame_sql = "ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING";
        } else if (item.frame == WindowFrameMode::SlidingRows) {
            if (item.frame_preceding < -1 || item.frame_following < -1) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "滚动窗口行数不能小于 -1（-1 表示 UNBOUNDED）");
            }
            std::string start_bound;
            if (item.frame_preceding < 0) {
                start_bound = "UNBOUNDED PRECEDING";
            } else if (item.frame_preceding == 0) {
                start_bound = "CURRENT ROW";
            } else {
                start_bound = std::to_string(item.frame_preceding) + " PRECEDING";
            }

            std::string end_bound;
            if (item.frame_following < 0) {
                end_bound = "UNBOUNDED FOLLOWING";
            } else if (item.frame_following == 0) {
                end_bound = "CURRENT ROW";
            } else {
                end_bound = std::to_string(item.frame_following) + " FOLLOWING";
            }

            frame_sql = "ROWS BETWEEN " + start_bound + " AND " + end_bound;
        } else if (item.frame == WindowFrameMode::RangeInterval) {
            if (item.order_by.size() != 1) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "RANGE INTERVAL 窗口帧必须且仅能指定 1 个排序列 (ORDER BY)");
            }
            if (item.range_preceding_value < -1 || item.range_following_value < -1) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "RANGE INTERVAL 窗口范围值不能小于 -1（-1 表示 UNBOUNDED）");
            }
            AURRY_TRY(unit, validate_range_interval_unit(item.range_unit));

            std::string start_bound;
            if (item.range_preceding_value < 0) {
                start_bound = "UNBOUNDED PRECEDING";
            } else if (item.range_preceding_value == 0) {
                start_bound = "CURRENT ROW";
            } else {
                start_bound = "INTERVAL " + std::to_string(item.range_preceding_value) + " " +
                              unit + " PRECEDING";
            }

            std::string end_bound;
            if (item.range_following_value < 0) {
                end_bound = "UNBOUNDED FOLLOWING";
            } else if (item.range_following_value == 0) {
                end_bound = "CURRENT ROW";
            } else {
                end_bound = "INTERVAL " + std::to_string(item.range_following_value) + " " +
                            unit + " FOLLOWING";
            }

            frame_sql = "RANGE BETWEEN " + start_bound + " AND " + end_bound;
        } else {
            // Auto 策略：RunningSum 默认累计到当前行；LastValue 有序时默认覆盖至分区末尾
            if (item.window_func == WindowFunc::RunningSum) {
                frame_sql = "ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW";
            } else if (item.window_func == WindowFunc::LastValue && !item.order_by.empty()) {
                frame_sql = "ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING";
            }
        }
        if (!frame_sql.empty()) {
            if (!over_parts.empty()) over_parts += " ";
            over_parts += frame_sql;
        }
    }

    std::string fn_call;
    switch (item.window_func) {
        case WindowFunc::RowNumber:
            fn_call = "ROW_NUMBER()";
            break;
        case WindowFunc::Rank:
            fn_call = "RANK()";
            break;
        case WindowFunc::DenseRank:
            fn_call = "DENSE_RANK()";
            break;
        case WindowFunc::Ntile:
            if (item.ntile_n < 1) {
                return Error::make(ErrorCode::InvalidArgument, "NTILE 分桶数必须 >= 1");
            }
            fn_call = "NTILE(" + std::to_string(item.ntile_n) + ")";
            break;
        case WindowFunc::Sum:
        case WindowFunc::RunningSum: {
            AURRY_TRY(col, require_target());
            fn_call = "SUM(" + col + ")";
            break;
        }
        case WindowFunc::Avg: {
            AURRY_TRY(col, require_target());
            fn_call = "AVG(" + col + ")";
            break;
        }
        case WindowFunc::Count: {
            if (item.target_column.empty()) {
                fn_call = "COUNT(*)";
            } else {
                fn_call = "COUNT(" + quote_ident(item.target_column) + ")";
            }
            break;
        }
        case WindowFunc::Min: {
            AURRY_TRY(col, require_target());
            fn_call = "MIN(" + col + ")";
            break;
        }
        case WindowFunc::Max: {
            AURRY_TRY(col, require_target());
            fn_call = "MAX(" + col + ")";
            break;
        }
        case WindowFunc::Lag:
        case WindowFunc::Lead: {
            AURRY_TRY(col, require_target());
            if (item.offset < 0) {
                return Error::make(ErrorCode::InvalidArgument, "LAG/LEAD 偏移量不能为负数");
            }
            std::string fn = (item.window_func == WindowFunc::Lag) ? "LAG" : "LEAD";
            fn_call = fn + "(" + col + ", " + std::to_string(item.offset);
            auto def = trim_sv(item.default_expr);
            if (!def.empty()) {
                fn_call += ", " + std::string(def);
            }
            fn_call += ")";
            break;
        }
        case WindowFunc::FirstValue: {
            AURRY_TRY(col, require_target());
            fn_call = "FIRST_VALUE(" + col + ")";
            break;
        }
        case WindowFunc::LastValue: {
            AURRY_TRY(col, require_target());
            fn_call = "LAST_VALUE(" + col + ")";
            break;
        }
        case WindowFunc::PctOfGroup:
        case WindowFunc::CumulativePct:
        case WindowFunc::PctChange:
            break;
    }

    return fn_call + " OVER (" + over_parts + ")";
}

Result<CompiledStepBlocks> compile_compute_window(const ComputeWindowSpec& spec,
                                                  std::string_view prev_cte,
                                                  std::string_view step_cte,
                                                  std::string_view step_comment) {
    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);

    if (spec.items.empty()) {
        std::string body = "SELECT *\nFROM " + std::string(prev_cte);
        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    struct CompiledItem {
        std::string output_col;
        bool overwrite = false;
        std::string expr;
    };

    // 将计算项分组为无输出列冲突的批次（同名输出列或覆盖已派生列时自动切分子 CTE）
    std::vector<std::vector<CompiledItem>> batches;
    std::unordered_set<std::string> batch_outputs;

    for (const auto& item : spec.items) {
        if (item.output_column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "派生计算项缺少输出列名");
        }

        std::string expr;
        if (item.mode == ComputeMode::Expression) {
            auto e = trim_sv(item.expression);
            if (e.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "表达式计算项 \"" + item.output_column + "\" 不能为空");
            }
            expr = std::string(e);
        } else if (item.mode == ComputeMode::CaseWhen) {
            if (item.case_branches.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "条件分支计算项 \"" + item.output_column + "\" 至少需要一个分支");
            }
            std::string cs = "CASE";
            for (const auto& br : item.case_branches) {
                AURRY_TRY(when_sql, compile_filter_node(br.when));
                auto then_sv = trim_sv(br.then_expr);
                if (then_sv.empty()) {
                    return Error::make(ErrorCode::InvalidArgument,
                                       "条件分支计算项 \"" + item.output_column + "\" 缺少 THEN 表达式");
                }
                cs += " WHEN " + when_sql + " THEN " + std::string(then_sv);
            }
            auto else_sv = trim_sv(item.else_expr);
            cs += " ELSE " + (else_sv.empty() ? std::string("NULL") : std::string(else_sv)) + " END";
            expr = std::move(cs);
        } else {
            AURRY_TRY(win_sql, compile_window_expr(item));
            expr = std::move(win_sql);
        }

        if (batches.empty() || batch_outputs.contains(item.output_column)) {
            batches.emplace_back();
            batch_outputs.clear();
        }
        batch_outputs.insert(item.output_column);
        batches.back().push_back(CompiledItem{item.output_column, item.overwrite, std::move(expr)});
    }

    std::string cur_in(prev_cte);
    for (size_t b = 0; b < batches.size(); ++b) {
        bool is_last = (b + 1 == batches.size());
        std::string cte_name = is_last
                                   ? std::string(step_cte)
                                   : (std::string(step_cte) + "_" + std::to_string(b + 1));
        std::string comment = (b == 0) ? std::string(step_comment) : std::string{};

        std::vector<const CompiledItem*> overwrites;
        std::vector<const CompiledItem*> appends;
        for (const auto& ci : batches[b]) {
            if (ci.overwrite) overwrites.push_back(&ci);
            else appends.push_back(&ci);
        }

        std::string body = "SELECT\n";
        if (!overwrites.empty()) {
            body += "    * REPLACE (\n";
            for (size_t i = 0; i < overwrites.size(); ++i) {
                body += "        " + overwrites[i]->expr + " AS " +
                        quote_ident(overwrites[i]->output_col);
                if (i + 1 < overwrites.size()) body += ",";
                body += "\n";
            }
            body += "    )";
        } else {
            body += "    *";
        }
        for (const auto* ap : appends) {
            body += ",\n    " + ap->expr + " AS " + quote_ident(ap->output_col);
        }
        body += "\nFROM " + cur_in;

        res.cte_blocks.push_back(make_cte_block(comment, cte_name, body));
        cur_in = cte_name;
    }

    return res;
}

// ============================================================================
// 步骤 (4): AggregatePivot 编译（GroupBy + ROLLUP / Pivot / Unpivot）
// ============================================================================

Result<CompiledStepBlocks> compile_aggregate_pivot(const AggregatePivotSpec& spec,
                                                   std::string_view prev_cte,
                                                   std::string_view step_cte,
                                                   std::string_view step_comment) {
    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);

    if (spec.mode == AggregateMode::GroupBy) {
        AURRY_TRY_VOID(validate_non_empty_columns(spec.group_by, "分组列"));

        // 解析有效分组模式（向后兼容：grouping_mode == Standard 且 rollup == true 时等价于 Rollup）
        GroupingMode eff_mode = spec.grouping_mode;
        if (eff_mode == GroupingMode::Standard && spec.rollup) {
            eff_mode = GroupingMode::Rollup;
        }

        // GROUPING SETS 模式校验非空分组集合与列名合法性
        if (eff_mode == GroupingMode::GroupingSets) {
            if (spec.grouping_sets.empty()) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "GROUPING SETS 模式至少需要定义一个分组集合");
            }
            for (const auto& gs : spec.grouping_sets) {
                AURRY_TRY_VOID(validate_non_empty_columns(gs, "分组集合列"));
            }
        }

        std::vector<std::string> effective_group_cols = pipeline::effective_grouping_columns(spec);

        if (effective_group_cols.empty() && spec.aggregations.empty()) {
            return Error::make(ErrorCode::InvalidArgument,
                               "分组汇总步骤至少需要一个分组列或聚合指标");
        }

        const bool has_multi_level_grouping =
            !effective_group_cols.empty() && (eff_mode != GroupingMode::Standard);

        std::vector<std::string> select_items;
        for (const auto& g : effective_group_cols) {
            select_items.push_back(quote_ident(g));
        }
        if (has_multi_level_grouping) {
            select_items.push_back("GROUPING_ID(" + join_quoted_idents(effective_group_cols) +
                                   ") AS \"_rollup_level\"");
        }
        for (const auto& agg : spec.aggregations) {
            AURRY_TRY(expr, compile_agg_expr(agg));
            std::string alias = agg.alias.empty() ? default_agg_alias(agg) : agg.alias;
            select_items.push_back(expr + " AS " + quote_ident(alias));
        }

        std::string body = "SELECT\n";
        for (size_t i = 0; i < select_items.size(); ++i) {
            body += "    " + select_items[i];
            if (i + 1 < select_items.size()) body += ",";
            body += "\n";
        }
        body += "FROM " + std::string(prev_cte);

        if (eff_mode == GroupingMode::GroupingSets) {
            body += "\nGROUP BY GROUPING SETS (";
            for (size_t i = 0; i < spec.grouping_sets.size(); ++i) {
                if (i > 0) body += ", ";
                body += "(" + join_quoted_idents(spec.grouping_sets[i]) + ")";
            }
            body += ")";
        } else if (!effective_group_cols.empty()) {
            if (eff_mode == GroupingMode::Rollup) {
                body += "\nGROUP BY ROLLUP(" + join_quoted_idents(effective_group_cols) + ")";
            } else if (eff_mode == GroupingMode::Cube) {
                body += "\nGROUP BY CUBE(" + join_quoted_idents(effective_group_cols) + ")";
            } else {
                body += "\nGROUP BY " + join_quoted_idents(effective_group_cols);
            }
        }
        if (spec.having.has_value()) {
            AURRY_TRY(hav_sql, compile_filter_node(*spec.having));
            if (!hav_sql.empty() && hav_sql != "TRUE") {
                body += "\nHAVING " + hav_sql;
            }
        }

        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    if (spec.mode == AggregateMode::Pivot) {
        const auto& pv = spec.pivot;
        if (pv.pivot_column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "透视操作缺少列维度字段（pivot_column）");
        }
        AURRY_TRY_VOID(validate_non_empty_columns(pv.row_keys, "透视行维度列"));

        std::string using_clause;
        if (!pv.aggregations.empty()) {
            for (size_t i = 0; i < pv.aggregations.size(); ++i) {
                if (i > 0) using_clause += ", ";
                const auto& a = pv.aggregations[i];
                AURRY_TRY(expr, compile_agg_expr(a));
                using_clause += expr;
                if (!a.alias.empty()) {
                    using_clause += " AS " + quote_ident(a.alias);
                }
            }
        } else {
            AggSpec agg;
            agg.func = pv.agg_func;
            agg.column = pv.value_column;
            AURRY_TRY(agg_expr, compile_agg_expr(agg));
            using_clause = std::move(agg_expr);
        }

        std::string body = "PIVOT " + std::string(prev_cte) + "\nON " + quote_ident(pv.pivot_column);
        if (!pv.in_values.empty()) {
            body += " IN (";
            for (size_t i = 0; i < pv.in_values.size(); ++i) {
                if (i > 0) body += ", ";
                body += quote_literal(pv.in_values[i]);
            }
            body += ")";
        }
        body += "\nUSING " + using_clause;
        if (!pv.row_keys.empty()) {
            body += "\nGROUP BY " + join_quoted_idents(pv.row_keys);
        }

        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    // AggregateMode::Unpivot
    const auto& upv = spec.unpivot;
    if (upv.unpivot_columns.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "逆透视操作至少需要指定一个待展开列");
    }
    AURRY_TRY_VOID(validate_non_empty_columns(upv.unpivot_columns, "逆透视列"));
    if (upv.name_column.empty() || upv.value_column.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "逆透视操作缺少名称列或数值列别名");
    }

    std::string body;
    if (upv.include_nulls) {
        // DuckDB 2.0 实测验证语法：SELECT * FROM rel UNPIVOT INCLUDE NULLS (val FOR name IN (...))
        body = "SELECT *\nFROM " + std::string(prev_cte) +
               "\nUNPIVOT INCLUDE NULLS (\n    " + quote_ident(upv.value_column) +
               " FOR " + quote_ident(upv.name_column) + " IN (" +
               join_quoted_idents(upv.unpivot_columns) + ")\n)";
    } else {
        body = "UNPIVOT " + std::string(prev_cte) + "\nON " +
               join_quoted_idents(upv.unpivot_columns) + "\nINTO\n    NAME " +
               quote_ident(upv.name_column) + "\n    VALUE " + quote_ident(upv.value_column);
    }

    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
    return res;
}

// ============================================================================
// 步骤 (5): JoinSetOp 编译（6 种关联 + 4 种集合运算）
// ============================================================================

std::string escape_re2_replacement(std::string_view prefix) {
    std::string out;
    out.reserve(prefix.size() + 4);
    for (char c : prefix) {
        if (c == '\\') out += "\\\\";
        else out.push_back(c);
    }
    return out;
}

Result<CompiledStepBlocks> compile_join_set_op(const JoinSetOpSpec& spec,
                                               std::string_view prev_cte,
                                               std::string_view step_cte,
                                               std::string_view step_comment) {
    if (spec.right_source.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "多表关联/集合运算缺少右表名称");
    }
    std::string right_rel = quote_relation(spec.right_source);

    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);

    if (spec.mode == JoinSetMode::Join) {
        if (spec.keys.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "多表关联至少需要一组关联键");
        }
        for (const auto& k : spec.keys) {
            if (k.left_column.empty() || k.right_column.empty()) {
                return Error::make(ErrorCode::InvalidArgument, "关联键的左表列名与右表列名均不能为空");
            }
        }

        std::string join_kw;
        switch (spec.join_type) {
            case JoinType::Inner: join_kw = "INNER JOIN"; break;
            case JoinType::Left: join_kw = "LEFT JOIN"; break;
            case JoinType::Right: join_kw = "RIGHT JOIN"; break;
            case JoinType::Full: join_kw = "FULL OUTER JOIN"; break;
            case JoinType::Semi: join_kw = "SEMI JOIN"; break;
            case JoinType::Anti: join_kw = "ANTI JOIN"; break;
            case JoinType::AsofLeft: join_kw = "ASOF LEFT JOIN"; break;
            case JoinType::AsofInner: join_kw = "ASOF INNER JOIN"; break;
        }

        // DuckDB 原生 ASOF JOIN 严格校验：必须且仅能包含 1 个排序不等式键（>, >=, <, <=），其余为等值键（=）
        const bool is_asof =
            (spec.join_type == JoinType::AsofLeft || spec.join_type == JoinType::AsofInner);
        if (is_asof) {
            int ineq_count = 0;
            for (const auto& k : spec.keys) {
                if (k.op == JoinOp::Neq) {
                    return Error::make(
                        ErrorCode::InvalidArgument,
                        "时序最近关联 (ASOF JOIN) 不支持不等于 (<>) 运算符，请使用排序不等式键（>=、<=、> 或 <）与等值键 (=)");
                }
                if (k.op == JoinOp::Gt || k.op == JoinOp::Gte ||
                    k.op == JoinOp::Lt || k.op == JoinOp::Lte) {
                    ++ineq_count;
                }
            }
            if (ineq_count != 1) {
                return Error::make(
                    ErrorCode::InvalidArgument,
                    "时序最近关联 (ASOF JOIN) 必须且仅能包含 1 个排序不等式键（>=、<=、> 或 <），其余键需为等值键 (=)");
            }
        }

        bool left_only = (spec.join_type == JoinType::Semi || spec.join_type == JoinType::Anti);
        bool use_prefixed_subquery =
            !left_only && spec.select_right_columns.empty() && !spec.right_prefix.empty();

        std::string select_clause;
        if (left_only) {
            select_clause = "SELECT\n    _l.*";
        } else if (!spec.select_right_columns.empty()) {
            AURRY_TRY_VOID(validate_non_empty_columns(spec.select_right_columns, "右表选取列"));
            select_clause = "SELECT\n    _l.*";
            for (const auto& rc : spec.select_right_columns) {
                std::string alias = spec.right_prefix + rc;
                select_clause += ",\n    _r." + quote_ident(rc) + " AS " + quote_ident(alias);
            }
        } else {
            select_clause = "SELECT\n    _l.*,\n    _r.*";
        }

        std::string right_from;
        if (use_prefixed_subquery) {
            std::string alias_pattern = escape_re2_replacement(spec.right_prefix) + "\\1";
            right_from = "(\n    SELECT COLUMNS('(.*)') AS " + quote_ident(alias_pattern) +
                         "\n    FROM " + right_rel + "\n) AS _r";
        } else {
            right_from = right_rel + " AS _r";
        }

        std::string on_clause;
        for (size_t i = 0; i < spec.keys.size(); ++i) {
            if (i > 0) on_clause += "\n    AND ";
            const auto& k = spec.keys[i];
            std::string r_key_name = use_prefixed_subquery
                                         ? (spec.right_prefix + k.right_column)
                                         : k.right_column;
            std::string_view op_sql = " = ";
            switch (k.op) {
                case JoinOp::Eq:
                    op_sql = k.null_safe ? " IS NOT DISTINCT FROM " : " = ";
                    break;
                case JoinOp::Neq:
                    op_sql = " <> ";
                    break;
                case JoinOp::Gt:
                    op_sql = " > ";
                    break;
                case JoinOp::Gte:
                    op_sql = " >= ";
                    break;
                case JoinOp::Lt:
                    op_sql = " < ";
                    break;
                case JoinOp::Lte:
                    op_sql = " <= ";
                    break;
            }
            on_clause += "_l." + quote_ident(k.left_column);
            on_clause += op_sql;
            on_clause += "_r." + quote_ident(r_key_name);
        }

        std::string body = select_clause + "\nFROM " + std::string(prev_cte) + " AS _l\n" +
                           join_kw + " " + right_from + "\n    ON " + on_clause;

        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    // JoinSetMode::SetOp
    std::string op_sql;
    switch (spec.set_op) {
        case SetOpType::UnionAll:
            op_sql = spec.by_name ? "UNION ALL BY NAME" : "UNION ALL";
            break;
        case SetOpType::UnionDistinct:
            op_sql = spec.by_name ? "UNION BY NAME" : "UNION";
            break;
        case SetOpType::Intersect:
            // DuckDB 2.0 仅 UNION 支持 BY NAME，INTERSECT / EXCEPT 不支持 BY NAME
            op_sql = "INTERSECT";
            break;
        case SetOpType::Except:
            op_sql = "EXCEPT";
            break;
    }

    std::string body = "SELECT *\nFROM " + std::string(prev_cte) + "\n" + op_sql +
                       "\nSELECT *\nFROM " + right_rel;
    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
    return res;
}

// ============================================================================
// 步骤 (6): DedupeSample 编译（去重 / 查重 / 随机·系统·分层可复现抽样）
// ============================================================================

Result<CompiledStepBlocks> compile_dedupe_sample(const DedupeSampleSpec& spec,
                                                 std::string_view prev_cte,
                                                 std::string_view step_cte,
                                                 std::string_view step_comment) {
    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);

    if (spec.mode == DedupeSampleMode::Deduplicate) {
        if (spec.key_columns.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "去重操作至少需要指定一个去重键列");
        }
        AURRY_TRY_VOID(validate_non_empty_columns(spec.key_columns, "去重键列"));
        std::string part_by = join_quoted_idents(spec.key_columns);

        std::string body;
        if (!spec.order_by.empty()) {
            bool rev = (spec.keep == KeepWhich::Last);
            AURRY_TRY(ord, compile_sort_specs(spec.order_by, rev));
            body = "SELECT *\nFROM " + std::string(prev_cte) +
                   "\nQUALIFY ROW_NUMBER() OVER (\n    PARTITION BY " + part_by +
                   "\n    ORDER BY " + ord + "\n) = 1";
        } else if (spec.keep == KeepWhich::First) {
            body = "SELECT *\nFROM " + std::string(prev_cte) +
                   "\nQUALIFY ROW_NUMBER() OVER (PARTITION BY " + part_by + ") = 1";
        } else {
            body = "SELECT * EXCLUDE (\"__aurry_rn\")\nFROM (\n"
                   "    SELECT\n"
                   "        *,\n"
                   "        ROW_NUMBER() OVER () AS \"__aurry_rn\"\n"
                   "    FROM " + std::string(prev_cte) + "\n"
                   ")\n"
                   "QUALIFY ROW_NUMBER() OVER (\n    PARTITION BY " + part_by +
                   "\n    ORDER BY \"__aurry_rn\" DESC\n) = 1";
        }

        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    if (spec.mode == DedupeSampleMode::FindDuplicates) {
        if (spec.key_columns.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "查重操作至少需要指定一个查重键列");
        }
        AURRY_TRY_VOID(validate_non_empty_columns(spec.key_columns, "查重键列"));
        if (spec.min_dup_count < 1) {
            return Error::make(ErrorCode::InvalidArgument, "最小重复次数必须 >= 1");
        }
        std::string keys = join_quoted_idents(spec.key_columns);
        std::string min_cnt = std::to_string(spec.min_dup_count);

        std::string body =
            "SELECT\n"
            "    *,\n"
            "    COUNT(*) OVER (PARTITION BY " + keys + ") AS \"_dup_count\",\n"
            "    DENSE_RANK() OVER (ORDER BY " + keys + ") AS \"_dup_group_id\"";
        if (spec.dup_output_mode == DupOutputMode::FlagAll) {
            body += ",\n    (COUNT(*) OVER (PARTITION BY " + keys + ") >= " + min_cnt +
                    ") AS \"_is_duplicate\"\nFROM " + std::string(prev_cte);
        } else {
            body += "\nFROM " + std::string(prev_cte) +
                    "\nQUALIFY COUNT(*) OVER (PARTITION BY " + keys + ") >= " + min_cnt;
        }

        res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
        return res;
    }

    // DedupeSampleMode::Sample
    if (!std::isfinite(spec.sample_value) || spec.sample_value <= 0.0) {
        return Error::make(ErrorCode::InvalidArgument, "抽样规模必须大于 0");
    }
    if (spec.sample_size_mode == SampleSizeMode::Percent && spec.sample_value > 100.0) {
        return Error::make(ErrorCode::InvalidArgument, "抽样百分比必须在 (0, 100] 之间");
    }

    std::string body;
    if (spec.sample_method == SampleMethod::Random) {
        if (spec.sample_size_mode == SampleSizeMode::Count) {
            int64_t n = std::max<int64_t>(1, static_cast<int64_t>(std::llround(spec.sample_value)));
            body = "SELECT *\nFROM " + std::string(prev_cte) +
                   "\nUSING SAMPLE reservoir(" + std::to_string(n) +
                   " ROWS) REPEATABLE (" + std::to_string(spec.seed) + ")";
        } else {
            body = "SELECT *\nFROM " + std::string(prev_cte) +
                   "\nUSING SAMPLE bernoulli(" + format_double_clean(spec.sample_value) +
                   " PERCENT) REPEATABLE (" + std::to_string(spec.seed) + ")";
        }
    } else if (spec.sample_method == SampleMethod::Systematic) {
        int64_t step_k = 1;
        if (spec.sample_size_mode == SampleSizeMode::Count) {
            step_k = std::max<int64_t>(1, static_cast<int64_t>(std::llround(spec.sample_value)));
        } else {
            step_k = std::max<int64_t>(1, static_cast<int64_t>(std::llround(100.0 / spec.sample_value)));
        }
        body = "SELECT * EXCLUDE (\"__aurry_rn\")\nFROM (\n"
               "    SELECT\n"
               "        *,\n"
               "        ROW_NUMBER() OVER () AS \"__aurry_rn\"\n"
               "    FROM " + std::string(prev_cte) + "\n"
               ")\n"
               "WHERE ((\"__aurry_rn\" - 1) % " + std::to_string(step_k) + ") = 0";
    } else {
        // SampleMethod::Stratified — 100% 确定性可复现分层抽样（DuckDB 2.0 整行 HASH）
        if (spec.stratify_columns.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "分层抽样至少需要指定一个分层维度列");
        }
        AURRY_TRY_VOID(validate_non_empty_columns(spec.stratify_columns, "分层列"));
        std::string strat = join_quoted_idents(spec.stratify_columns);

        std::string limit_expr;
        if (spec.sample_size_mode == SampleSizeMode::Count) {
            int64_t n = std::max<int64_t>(1, static_cast<int64_t>(std::llround(spec.sample_value)));
            limit_expr = std::to_string(n);
        } else {
            limit_expr = "GREATEST(1, CAST(CEIL(COUNT(*) OVER (PARTITION BY " + strat +
                         ") * (" + format_double_clean(spec.sample_value) + " / 100.0)) AS BIGINT))";
        }

        body = "SELECT *\nFROM " + std::string(prev_cte) + " AS __aurry_row\n"
               "QUALIFY ROW_NUMBER() OVER (\n"
               "    PARTITION BY " + strat + "\n"
               "    ORDER BY HASH(__aurry_row, " + std::to_string(spec.seed) + ")\n"
               ") <= " + limit_expr;
    }

    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
    return res;
}

// ============================================================================
// 步骤 (7): SortSlice 编译（多列排序 + LIMIT/OFFSET / Top-N / Bottom-N）
// ============================================================================

Result<CompiledStepBlocks> compile_sort_slice(const SortSliceSpec& spec,
                                              std::string_view prev_cte,
                                              std::string_view step_cte,
                                              std::string_view step_comment) {
    if (spec.limit < 0 || spec.offset < 0) {
        return Error::make(ErrorCode::InvalidArgument, "切片数量 limit 与偏移量 offset 不能为负数");
    }
    AURRY_TRY_VOID(validate_non_empty_columns(spec.partition_by, "排序分组列"));

    std::vector<SortSpec> effective_sort;
    if (spec.slice_mode == SliceMode::TopN || spec.slice_mode == SliceMode::BottomN) {
        bool asc = (spec.slice_mode == SliceMode::BottomN);
        if (!spec.rank_column.empty()) {
            effective_sort.push_back(SortSpec{spec.rank_column, asc, false});
            for (const auto& k : spec.sort_keys) {
                if (k.column != spec.rank_column) {
                    effective_sort.push_back(k);
                }
            }
        } else if (!spec.sort_keys.empty()) {
            effective_sort = spec.sort_keys;
        } else {
            return Error::make(ErrorCode::InvalidArgument,
                               "Top-N / Bottom-N 切片需要指定排名列或排序列");
        }
    } else {
        effective_sort = spec.sort_keys;
    }

    std::string body = "SELECT *\nFROM " + std::string(prev_cte);
    if (!spec.partition_by.empty() && spec.slice_mode != SliceMode::None) {
        std::string part_sql = join_quoted_idents(spec.partition_by);
        std::string over_sql = "PARTITION BY " + part_sql;
        std::string ord_sql;
        if (!effective_sort.empty()) {
            AURRY_TRY(ord, compile_sort_specs(effective_sort, false));
            ord_sql = std::move(ord);
            over_sql += " ORDER BY " + ord_sql;
        }
        std::string rn_expr = "ROW_NUMBER() OVER (" + over_sql + ")";
        if (spec.offset > 0) {
            body += "\nQUALIFY " + rn_expr + " > " + std::to_string(spec.offset) + " AND " +
                    rn_expr + " <= " + std::to_string(spec.offset + spec.limit);
        } else {
            body += "\nQUALIFY " + rn_expr + " <= " + std::to_string(spec.limit);
        }
        if (!ord_sql.empty()) {
            body += "\nORDER BY " + part_sql + ", " + ord_sql;
        }
    } else {
        if (!effective_sort.empty()) {
            AURRY_TRY(ord, compile_sort_specs(effective_sort, false));
            body += "\nORDER BY " + ord;
        }
        if (spec.slice_mode != SliceMode::None) {
            body += "\nLIMIT " + std::to_string(spec.limit);
            if (spec.offset > 0) {
                body += " OFFSET " + std::to_string(spec.offset);
            }
        }
    }

    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);
    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, body));
    return res;
}

// ============================================================================
// 步骤 (8): RawSql 编译（词法级 _prev 安全替换为前驱 CTE 名）
// ============================================================================

Result<CompiledStepBlocks> compile_raw_sql(const RawSqlSpec& spec,
                                           std::string_view prev_cte,
                                           std::string_view step_cte,
                                           std::string_view step_comment) {
    auto trimmed = trim_sv(spec.sql);
    if (trimmed.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "原生 SQL 节点内容不能为空");
    }

    // 使用词法扫描安全剥离末尾分号（避免 CTE 括号内出现非法分号）
    auto tokens = SqlFormatter::lex(trimmed);
    size_t cut_end = trimmed.size();
    for (size_t i = tokens.size(); i-- > 0;) {
        auto k = tokens[i].kind;
        if (k == SqlTokenKind::Whitespace) continue;
        if (k == SqlTokenKind::Semicolon) {
            cut_end = tokens[i].start;
            continue;
        }
        break;
    }
    std::string_view clean_sql = trim_sv(trimmed.substr(0, cut_end));
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "原生 SQL 节点仅包含空白或分号");
    }

    std::string rewritten = SqlFormatter::rewrite_prev_identifier(clean_sql, prev_cte);
    CompiledStepBlocks res;
    res.final_cte = std::string(step_cte);
    res.cte_blocks.push_back(make_cte_block(step_comment, step_cte, rewritten));
    return res;
}

} // namespace

// ============================================================================
// 共享编译辅助函数（namespace aurry::pipeline）
// ============================================================================

std::string quote_relation(std::string_view rel) {
    auto trimmed = trim_sv(rel);

    // 兼容已双引号转义的限定关系名（例如引擎 ensure_prefix_memo_sync 返回的 `"__aurry_memo"."m_xxx"`）：
    // 若各点分段均已是合法双引号标识符（如 `"a"."b"` 或 `"a"."b"."c"`），直接原样返回，避免二次加引号！
    auto is_valid_quoted_segment = [](std::string_view seg) -> bool {
        if (seg.size() < 2 || seg.front() != '"' || seg.back() != '"') return false;
        for (size_t i = 1; i + 1 < seg.size(); ++i) {
            if (seg[i] == '"') {
                if (i + 2 < seg.size() && seg[i + 1] == '"') {
                    ++i; // 允许转义双引号 ""
                } else {
                    return false;
                }
            }
        }
        return true;
    };

    if (!trimmed.empty() && trimmed.front() == '"' && trimmed.back() == '"') {
        std::vector<std::string_view> qsegs;
        size_t pos = 0;
        bool in_quote = false;
        for (size_t i = 0; i < trimmed.size(); ++i) {
            if (trimmed[i] == '"') {
                if (in_quote && i + 1 < trimmed.size() && trimmed[i + 1] == '"') {
                    ++i;
                } else {
                    in_quote = !in_quote;
                }
            } else if (trimmed[i] == '.' && !in_quote) {
                qsegs.push_back(trimmed.substr(pos, i - pos));
                pos = i + 1;
            }
        }
        qsegs.push_back(trimmed.substr(pos));
        if ((qsegs.size() == 2 || qsegs.size() == 3) &&
            std::all_of(qsegs.begin(), qsegs.end(), is_valid_quoted_segment)) {
            return std::string(trimmed);
        }
    }

    if (trimmed.find('.') == std::string_view::npos) {
        return quote_ident(trimmed);
    }

    // 拆分为点分隔段，仅当形如 schema.table 或 catalog.schema.table（2~3 段纯标识符且非文件扩展名）时按段引用
    std::vector<std::string_view> segs;
    size_t pos = 0;
    while (pos <= trimmed.size()) {
        size_t dot = trimmed.find('.', pos);
        if (dot == std::string_view::npos) {
            segs.push_back(trimmed.substr(pos));
            break;
        }
        segs.push_back(trimmed.substr(pos, dot - pos));
        pos = dot + 1;
    }

    if ((segs.size() == 2 || segs.size() == 3) && !is_file_extension(segs.back())) {
        bool all_simple = true;
        for (auto s : segs) {
            if (!is_simple_relation_segment(s)) {
                all_simple = false;
                break;
            }
        }
        if (all_simple) {
            std::string out;
            for (size_t i = 0; i < segs.size(); ++i) {
                if (i > 0) out.push_back('.');
                out += quote_ident(segs[i]);
            }
            return out;
        }
    }

    return quote_ident(trimmed);
}

std::string sanitize_sql_comment(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

Result<std::string> compile_filter_node(const FilterNode& node) {
    return compile_filter_node_impl(node, 0);
}

Result<std::string> compile_sort_specs(const std::vector<SortSpec>& specs, bool reverse) {
    if (specs.empty()) return std::string{};
    std::string out;
    for (size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "排序项缺少列名");
        }
        if (i > 0) out += ", ";
        bool asc = reverse ? !specs[i].ascending : specs[i].ascending;
        bool nf = reverse ? !specs[i].nulls_first : specs[i].nulls_first;
        out += quote_ident(specs[i].column) + (asc ? " ASC" : " DESC") +
               (nf ? " NULLS FIRST" : " NULLS LAST");
    }
    return out;
}

Result<std::string> compile_agg_expr(const AggSpec& agg) {
    auto require_col = [&](std::string_view fn_name) -> Result<std::string> {
        if (agg.column.empty()) {
            return Error::make(ErrorCode::InvalidArgument,
                               "聚合函数 " + std::string(fn_name) + " 缺少目标列名");
        }
        return quote_ident(agg.column);
    };
    auto require_order_col = [&](std::string_view fn_name) -> Result<std::string> {
        if (agg.order_column.empty()) {
            return Error::make(ErrorCode::InvalidArgument,
                               "聚合函数 " + std::string(fn_name) + " 缺少排序依据列 (order_column)");
        }
        return quote_ident(agg.order_column);
    };

    std::string expr;
    switch (agg.func) {
        case AggFunc::CountAll:
            expr = "COUNT(*)";
            break;
        case AggFunc::Count:
            if (agg.column.empty()) expr = "COUNT(*)";
            else expr = "COUNT(" + quote_ident(agg.column) + ")";
            break;
        case AggFunc::CountDistinct: {
            AURRY_TRY(c, require_col("COUNT(DISTINCT)"));
            expr = "COUNT(DISTINCT " + c + ")";
            break;
        }
        case AggFunc::Sum: {
            AURRY_TRY(c, require_col("SUM"));
            expr = "SUM(" + c + ")";
            break;
        }
        case AggFunc::Avg: {
            AURRY_TRY(c, require_col("AVG"));
            expr = "AVG(" + c + ")";
            break;
        }
        case AggFunc::Median: {
            AURRY_TRY(c, require_col("MEDIAN"));
            expr = "MEDIAN(" + c + ")";
            break;
        }
        case AggFunc::Min: {
            AURRY_TRY(c, require_col("MIN"));
            expr = "MIN(" + c + ")";
            break;
        }
        case AggFunc::Max: {
            AURRY_TRY(c, require_col("MAX"));
            expr = "MAX(" + c + ")";
            break;
        }
        case AggFunc::Stddev: {
            AURRY_TRY(c, require_col("STDDEV"));
            expr = "STDDEV_SAMP(" + c + ")";
            break;
        }
        case AggFunc::Quantile: {
            AURRY_TRY(c, require_col("QUANTILE"));
            if (!std::isfinite(agg.quantile) || agg.quantile < 0.0 || agg.quantile > 1.0) {
                return Error::make(ErrorCode::InvalidArgument, "分位数必须在 [0, 1] 之间");
            }
            expr = "QUANTILE_CONT(" + c + ", " + format_double_clean(agg.quantile) + ")";
            break;
        }
        case AggFunc::StringAgg: {
            AURRY_TRY(c, require_col("STRING_AGG"));
            std::string arg = "CAST(" + c + " AS VARCHAR)";
            if (agg.distinct) {
                expr = "STRING_AGG(DISTINCT " + arg + ", " + quote_literal(agg.separator) + ")";
            } else {
                expr = "STRING_AGG(" + arg + ", " + quote_literal(agg.separator) + ")";
            }
            break;
        }
        case AggFunc::ArgMax: {
            AURRY_TRY(c, require_col("ARG_MAX"));
            AURRY_TRY(oc, require_order_col("ARG_MAX"));
            expr = "ARG_MAX(" + c + ", " + oc + ")";
            break;
        }
        case AggFunc::ArgMin: {
            AURRY_TRY(c, require_col("ARG_MIN"));
            AURRY_TRY(oc, require_order_col("ARG_MIN"));
            expr = "ARG_MIN(" + c + ", " + oc + ")";
            break;
        }
    }
    if (expr.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "不支持的聚合函数");
    }

    if (agg.filter.has_value()) {
        AURRY_TRY(filter_sql, compile_filter_node(*agg.filter));
        if (!filter_sql.empty() && filter_sql != "TRUE") {
            expr += " FILTER (WHERE " + filter_sql + ")";
        }
    }
    return expr;
}

std::string default_agg_alias(const AggSpec& agg) {
    switch (agg.func) {
        case AggFunc::CountAll: return "记录数";
        case AggFunc::Count: return agg.column.empty() ? "计数" : (agg.column + "_计数");
        case AggFunc::CountDistinct: return agg.column + "_去重数";
        case AggFunc::Sum: return agg.column + "_合计";
        case AggFunc::Avg: return agg.column + "_均值";
        case AggFunc::Median: return agg.column + "_中位数";
        case AggFunc::Min: return agg.column + "_最小";
        case AggFunc::Max: return agg.column + "_最大";
        case AggFunc::Stddev: return agg.column + "_标准差";
        case AggFunc::Quantile:
            return agg.column + "_P" + std::to_string(static_cast<int>(std::llround(agg.quantile * 100.0)));
        case AggFunc::StringAgg: return agg.column + "_拼接";
        case AggFunc::ArgMax: return agg.column + "_最大对应";
        case AggFunc::ArgMin: return agg.column + "_最小对应";
    }
    return "聚合值";
}

std::vector<std::string> effective_grouping_columns(const AggregatePivotSpec& spec) {
    std::vector<std::string> effective_group_cols = spec.group_by;
    GroupingMode eff_mode = spec.grouping_mode;
    if (eff_mode == GroupingMode::Standard && spec.rollup) {
        eff_mode = GroupingMode::Rollup;
    }
    if (eff_mode == GroupingMode::GroupingSets) {
        std::unordered_set<std::string> seen_cols(effective_group_cols.begin(),
                                                  effective_group_cols.end());
        for (const auto& gs : spec.grouping_sets) {
            for (const auto& c : gs) {
                if (!c.empty() && seen_cols.insert(c).second) {
                    effective_group_cols.push_back(c);
                }
            }
        }
    }
    return effective_group_cols;
}

std::string format_double_clean(double v) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::setprecision(12) << v;
    return oss.str();
}

std::string indent_lines(std::string_view text, int spaces) {
    std::string pad(static_cast<size_t>(std::max(0, spaces)), ' ');
    std::string out;
    out.reserve(text.size() + 32);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? text.substr(pos)
                                    : text.substr(pos, nl - pos);
        if (!line.empty()) {
            out += pad;
            out.append(line);
        }
        if (nl == std::string_view::npos) break;
        out.push_back('\n');
        pos = nl + 1;
    }
    return out;
}

uint64_t compute_prefix_hash(std::string_view sql) noexcept {
    // 64-bit FNV-1a 确定性哈希（零平台依赖，用于 __aurry_memo 缓存键）
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : sql) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

namespace {

Result<void> append_compiled_steps(const PipelineDef& pipeline,
                                   int32_t start_idx,
                                   int32_t max_idx,
                                   PrefixCteResult& res) {
    for (int32_t i = start_idx; i <= max_idx; ++i) {
        const auto& step = pipeline.steps[static_cast<size_t>(i)];
        if (!step.enabled) continue;

        std::string step_cte = "step_" + std::to_string(i + 1);
        std::string comment = "步骤 " + std::to_string(i + 1) + " [" +
                              std::string(step_kind_label_zh(step.kind)) + "]";
        if (!step.label.empty()) {
            comment += ": " + sanitize_sql_comment(step.label);
        }

        CompiledStepBlocks compiled;
        switch (step.kind) {
            case StepKind::ColumnOps: {
                const auto* sp = std::get_if<ColumnOpsSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 ColumnOpsSpec 不匹配");
                AURRY_TRY(blk, compile_column_ops(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::Filter: {
                const auto* sp = std::get_if<FilterSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 FilterSpec 不匹配");
                AURRY_TRY(blk, compile_filter_step(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::ComputeWindow: {
                const auto* sp = std::get_if<ComputeWindowSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 ComputeWindowSpec 不匹配");
                AURRY_TRY(blk, compile_compute_window(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::AggregatePivot: {
                const auto* sp = std::get_if<AggregatePivotSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 AggregatePivotSpec 不匹配");
                AURRY_TRY(blk, compile_aggregate_pivot(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::JoinSetOp: {
                const auto* sp = std::get_if<JoinSetOpSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 JoinSetOpSpec 不匹配");
                AURRY_TRY(blk, compile_join_set_op(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::DedupeSample: {
                const auto* sp = std::get_if<DedupeSampleSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 DedupeSampleSpec 不匹配");
                AURRY_TRY(blk, compile_dedupe_sample(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::SortSlice: {
                const auto* sp = std::get_if<SortSliceSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 SortSliceSpec 不匹配");
                AURRY_TRY(blk, compile_sort_slice(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
            case StepKind::RawSql: {
                const auto* sp = std::get_if<RawSqlSpec>(&step.spec);
                if (!sp) return Error::make(ErrorCode::InvalidArgument, "步骤类型与 RawSqlSpec 不匹配");
                AURRY_TRY(blk, compile_raw_sql(*sp, res.last_cte, step_cte, comment));
                compiled = std::move(blk);
                break;
            }
        }

        for (auto& b : compiled.cte_blocks) {
            res.cte_blocks.push_back(std::move(b));
        }
        res.last_cte = compiled.final_cte;
        res.step_ctes.emplace_back(i, compiled.final_cte);
    }
    return Result<void>::ok();
}

} // namespace

Result<PrefixCteResult> compile_prefix_ctes(const PipelineDef& pipeline, int32_t up_to_step) {
    if (trim_sv(pipeline.source_relation).empty()) {
        return Error::make(ErrorCode::InvalidArgument, "流水线缺少数据源表名");
    }

    PrefixCteResult res;
    std::string src_body = "SELECT *\nFROM " + quote_relation(pipeline.source_relation);
    res.cte_blocks.push_back(make_cte_block("数据源", "_src", src_body));
    res.last_cte = "_src";

    if (up_to_step < 0 || pipeline.steps.empty()) {
        return res;
    }

    const int32_t max_idx = std::min<int32_t>(
        up_to_step, static_cast<int32_t>(pipeline.steps.size()) - 1);
    AURRY_TRY_VOID(append_compiled_steps(pipeline, 0, max_idx, res));
    return res;
}

Result<PrefixCteResult> compile_suffix_ctes_from_memo(
    const PipelineDef& pipeline,
    int32_t memo_step_index,
    std::string_view memo_relation,
    int32_t up_to_step) {
    auto trimmed_memo = trim_sv(memo_relation);
    if (trimmed_memo.empty()) {
        return compile_prefix_ctes(pipeline, up_to_step);
    }
    if (memo_step_index > up_to_step) {
        return compile_prefix_ctes(pipeline, up_to_step);
    }

    PrefixCteResult res;
    std::string memo_cte = (memo_step_index >= 0)
                               ? ("step_" + std::to_string(memo_step_index + 1))
                               : std::string("_src");
    std::string memo_comment = (memo_step_index >= 0)
                                   ? ("记忆化前缀缓存（截止步骤 " + std::to_string(memo_step_index + 1) + "）")
                                   : std::string("记忆化源表缓存");
    std::string memo_body = "SELECT *\nFROM " + quote_relation(trimmed_memo);
    res.cte_blocks.push_back(make_cte_block(memo_comment, memo_cte, memo_body));
    res.last_cte = memo_cte;
    if (memo_step_index >= 0) {
        res.step_ctes.emplace_back(memo_step_index, memo_cte);
    }

    if (pipeline.steps.empty()) {
        return res;
    }
    const int32_t start_idx = std::max<int32_t>(0, memo_step_index + 1);
    const int32_t max_idx = std::min<int32_t>(
        up_to_step, static_cast<int32_t>(pipeline.steps.size()) - 1);
    if (start_idx <= max_idx) {
        AURRY_TRY_VOID(append_compiled_steps(pipeline, start_idx, max_idx, res));
    }
    return res;
}

} // namespace pipeline

// ============================================================================
// SqlCompiler 入口
// ============================================================================

Result<CompiledPipeline> SqlCompiler::compile(const PipelineDef& pipeline, int32_t up_to_step) {
    AURRY_TRY(prefix, pipeline::compile_prefix_ctes(pipeline, up_to_step));

    std::string sql = "WITH\n";
    for (size_t i = 0; i < prefix.cte_blocks.size(); ++i) {
        if (i > 0) sql += ",\n";
        sql += prefix.cte_blocks[i];
    }
    sql += "\nSELECT * FROM " + prefix.last_cte;

    CompiledPipeline out;
    out.sql = std::move(sql);
    out.final_cte_name = std::move(prefix.last_cte);
    out.step_ctes = std::move(prefix.step_ctes);
    return out;
}

Result<CompiledPipeline> SqlCompiler::compile_from_memo(
    const PipelineDef& pipeline,
    int32_t memo_step_index,
    std::string_view memo_relation,
    int32_t up_to_step) {
    if (memo_relation.empty() || memo_step_index > up_to_step) {
        return compile(pipeline, up_to_step);
    }
    AURRY_TRY(suffix, pipeline::compile_suffix_ctes_from_memo(
                          pipeline, memo_step_index, memo_relation, up_to_step));

    std::string sql = "WITH\n";
    for (size_t i = 0; i < suffix.cte_blocks.size(); ++i) {
        if (i > 0) sql += ",\n";
        sql += suffix.cte_blocks[i];
    }
    sql += "\nSELECT * FROM " + suffix.last_cte;

    CompiledPipeline out;
    out.sql = std::move(sql);
    out.final_cte_name = std::move(suffix.last_cte);
    out.step_ctes = std::move(suffix.step_ctes);
    return out;
}

// ============================================================================
// IPipelineCompiler 完整实现与工厂函数
// ============================================================================

namespace {

class AurryPipelineCompiler final : public IPipelineCompiler {
public:
    Result<CompiledPipeline> compile(const PipelineDef& pipeline,
                                     int32_t up_to_step) const override {
        return SqlCompiler::compile(pipeline, up_to_step);
    }

    Result<CompiledPipeline> compile_from_memo(
        const PipelineDef& pipeline,
        int32_t memo_step_index,
        std::string_view memo_relation,
        int32_t up_to_step) const override {
        return SqlCompiler::compile_from_memo(pipeline, memo_step_index, memo_relation, up_to_step);
    }

    Result<std::string> compile_drill_through(const PipelineDef& pipeline,
                                              const DrillThroughRequest& req) const override {
        return DrillCompiler::compile_drill_through(pipeline, req);
    }

    Result<std::string> compile_drill_through_from_memo(
        const PipelineDef& pipeline,
        const DrillThroughRequest& req,
        std::string_view pre_agg_memo_relation) const override {
        return DrillCompiler::compile_drill_through_from_memo(pipeline, req, pre_agg_memo_relation);
    }

    Result<std::string> compile_hierarchy_drill(const PipelineDef& pipeline,
                                                int32_t agg_step_index,
                                                const DimensionHierarchy& hierarchy,
                                                const DrillState& state) const override {
        return DrillCompiler::compile_hierarchy_drill(pipeline, agg_step_index, hierarchy, state);
    }

    Result<std::string> compile_table_diff(const TableDiffSpec& spec) const override {
        return DiffCompiler::compile_table_diff(spec);
    }

    Result<std::string> compile_table_diff_summary(const TableDiffSpec& spec) const override {
        return DiffCompiler::compile_table_diff_summary(spec);
    }

    std::string format_sql(std::string_view sql) const override {
        return SqlFormatter::format_sql(sql);
    }

    std::vector<SqlStatementSpan> split_statements(std::string_view sql) const override {
        return SqlFormatter::split_statements(sql);
    }

    Result<std::string> substitute_params(std::string_view sql,
                                          const std::vector<SqlParamDef>& params) const override {
        return SqlFormatter::substitute_params(sql, params);
    }

    Json pipeline_to_json(const PipelineDef& pipeline) const override {
        return PipelineCodec::pipeline_to_json(pipeline);
    }

    Result<PipelineDef> pipeline_from_json(const Json& json) const override {
        return PipelineCodec::pipeline_from_json(json);
    }

    Json hierarchy_to_json(const DimensionHierarchy& h) const override {
        return PipelineCodec::hierarchy_to_json(h);
    }

    Result<DimensionHierarchy> hierarchy_from_json(const Json& json) const override {
        return PipelineCodec::hierarchy_from_json(json);
    }

    Json drill_state_to_json(const DrillState& s) const override {
        return PipelineCodec::drill_state_to_json(s);
    }

    Result<DrillState> drill_state_from_json(const Json& json) const override {
        return PipelineCodec::drill_state_from_json(json);
    }

    Json diff_spec_to_json(const TableDiffSpec& spec) const override {
        return PipelineCodec::diff_spec_to_json(spec);
    }

    Result<TableDiffSpec> diff_spec_from_json(const Json& json) const override {
        return PipelineCodec::diff_spec_from_json(json);
    }
};

} // namespace

std::unique_ptr<IPipelineCompiler> create_pipeline_compiler() {
    return std::make_unique<AurryPipelineCompiler>();
}

} // namespace aurry
