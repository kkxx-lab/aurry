#include "pipeline/diff_compiler.hpp"

#include "core/sql_utils.hpp"
#include "pipeline/sql_compiler.hpp"

#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {
namespace {

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

struct InternalAliases {
    std::string left_exists;
    std::string right_exists;
    std::string occ;
};

std::string allocate_unique_alias(std::string_view base, StringSet& used_lower) {
    std::string candidate(base);
    std::string lower = to_lower_ascii(candidate);
    if (!used_lower.contains(lower)) {
        used_lower.insert(std::move(lower));
        return candidate;
    }
    for (size_t suffix = 1;; ++suffix) {
        candidate = std::string(base) + "_" + std::to_string(suffix);
        lower = to_lower_ascii(candidate);
        if (!used_lower.contains(lower)) {
            used_lower.insert(std::move(lower));
            return candidate;
        }
    }
}

InternalAliases make_internal_aliases(const TableDiffSpec& spec) {
    StringSet used_lower;
    auto mark = [&](std::string_view name) {
        if (!name.empty()) {
            used_lower.insert(to_lower_ascii(name));
        }
    };

    mark("_diff_status");
    mark("_changed_cols");
    for (const auto& k : spec.key_columns) {
        mark(k);
    }
    for (const auto& c : spec.compare_columns) {
        mark(c);
        mark("旧__" + c);
        mark("新__" + c);
    }
    for (const auto& col : spec.left_schema) {
        mark(col.name);
    }
    for (const auto& col : spec.right_schema) {
        mark(col.name);
    }

    InternalAliases aliases;
    aliases.left_exists = allocate_unique_alias("__aurry_l_exists", used_lower);
    aliases.right_exists = allocate_unique_alias("__aurry_r_exists", used_lower);
    aliases.occ = allocate_unique_alias("__aurry_occ", used_lower);
    return aliases;
}

std::optional<LogicalCategory> find_column_category(const std::vector<ColumnSchema>& schema,
                                                    std::string_view col) {
    for (const auto& s : schema) {
        if (s.name == col) {
            return s.category;
        }
    }
    return std::nullopt;
}

Result<TableDiffSpec> resolve_and_validate_diff_spec(const TableDiffSpec& spec,
                                                     bool check_status_filter) {
    if (spec.left_relation.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "表对比缺少左表（基准表）名称");
    }
    if (spec.right_relation.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "表对比缺少右表（目标表）名称");
    }
    if (spec.key_columns.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "表对比至少需要指定一个主键关联列");
    }
    for (const auto& k : spec.key_columns) {
        if (k.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "表对比主键列表中包含空列名");
        }
    }
    for (const auto& c : spec.compare_columns) {
        if (c.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "表对比比较列列表中包含空列名");
        }
    }
    if (!std::isfinite(spec.numeric_tolerance) || spec.numeric_tolerance < 0.0) {
        return Error::make(ErrorCode::InvalidArgument, "数值容差 numeric_tolerance 必须 >= 0");
    }
    if (check_status_filter && !spec.status_filter.empty() &&
        spec.status_filter != "新增" && spec.status_filter != "删除" &&
        spec.status_filter != "变更" && spec.status_filter != "一致") {
        return Error::make(ErrorCode::InvalidArgument,
                           "不支持的差异状态筛选值：" + spec.status_filter);
    }

    TableDiffSpec resolved = spec;
    if (resolved.compare_columns.empty()) {
        if (!resolved.left_schema.empty() && !resolved.right_schema.empty()) {
            resolved.compare_columns = DiffCompiler::resolve_common_compare_columns(
                resolved.left_schema, resolved.right_schema, resolved.key_columns);
        }
        if (resolved.compare_columns.empty() && !resolved.allow_key_only_diff) {
            return Error::make(
                ErrorCode::InvalidArgument,
                "表对比未指定比较列 compare_columns 且无法从 schema 解析共同非键列（如需仅按主键对比，请显式启用 allow_key_only_diff）");
        }
    }
    return resolved;
}

std::string build_normalized_col_expr(const std::string& expr, const TableDiffSpec& spec) {
    if (!spec.ignore_whitespace && !spec.ignore_case) {
        return expr;
    }
    std::string cur = "CAST(" + expr + " AS VARCHAR)";
    if (spec.ignore_whitespace) {
        cur = "TRIM(" + cur + ")";
    }
    if (spec.ignore_case) {
        cur = "LOWER(" + cur + ")";
    }
    return cur;
}

std::string build_double_tol_expr(const std::string& lcol,
                                  const std::string& rcol,
                                  const std::string& tol) {
    return "(TRY_CAST(" + lcol + " AS DOUBLE) IS NOT NULL AND "
           "TRY_CAST(" + rcol + " AS DOUBLE) IS NOT NULL AND "
           "ABS(TRY_CAST(" + lcol + " AS DOUBLE) - TRY_CAST(" + rcol + " AS DOUBLE)) <= " +
           tol + ")";
}

std::string build_exact_decimal_tol_expr(const std::string& lcol,
                                         const std::string& rcol,
                                         const std::string& tol) {
    return "(CASE "
           "WHEN " + lcol + " IS NULL OR " + rcol + " IS NULL THEN (" +
           lcol + " IS NULL AND " + rcol + " IS NULL) "
           "WHEN TRY_CAST(" + lcol + " AS DECIMAL(38, 10)) IS NOT NULL "
           "AND TRY_CAST(" + rcol + " AS DECIMAL(38, 10)) IS NOT NULL "
           "AND TRY_CAST(" + tol + " AS DECIMAL(38, 10)) IS NOT NULL "
           "AND TRY_CAST(" + tol + " AS DECIMAL(38, 10)) > 0 "
           "THEN ABS(TRY_CAST(" + lcol + " AS DECIMAL(38, 10)) - "
           "TRY_CAST(" + rcol + " AS DECIMAL(38, 10))) <= TRY_CAST(" + tol + " AS DECIMAL(38, 10)) "
           "ELSE " + build_double_tol_expr(lcol, rcol, tol) + " "
           "END)";
}

std::string build_typeof_exact_numeric_expr(const std::string& col_expr) {
    return "(typeof(" + col_expr + ") IN ("
           "'TINYINT', 'SMALLINT', 'INTEGER', 'BIGINT', 'HUGEINT', "
           "'UTINYINT', 'USMALLINT', 'UINTEGER', 'UBIGINT', 'UHUGEINT'"
           ") OR typeof(" + col_expr + ") LIKE 'DECIMAL%')";
}

std::string build_typeof_any_numeric_expr(const std::string& col_expr) {
    return "(" + build_typeof_exact_numeric_expr(col_expr) +
           " OR typeof(" + col_expr + ") IN ('FLOAT', 'DOUBLE'))";
}

std::string build_col_equal_expr(const std::string& col, const TableDiffSpec& spec) {
    const std::string lcol = "_l." + quote_ident(col);
    const std::string rcol = "_r." + quote_ident(col);

    const std::string base_eq = "(" + build_normalized_col_expr(lcol, spec) +
                                " IS NOT DISTINCT FROM " +
                                build_normalized_col_expr(rcol, spec) + ")";

    if (spec.numeric_tolerance <= 0.0) {
        return base_eq;
    }

    const std::string tol = pipeline::format_double_clean(spec.numeric_tolerance);
    const auto left_cat = find_column_category(spec.left_schema, col);
    const auto right_cat = find_column_category(spec.right_schema, col);

    // 若已知任一侧为非数值类型（如 VARCHAR/DATE/BOOLEAN），严格禁用数值容差
    if ((left_cat.has_value() && !is_numeric_category(*left_cat)) ||
        (right_cat.has_value() && !is_numeric_category(*right_cat))) {
        return base_eq;
    }

    // 两侧 schema 均已知且均为数值类型
    if (left_cat.has_value() && right_cat.has_value()) {
        if (*left_cat == LogicalCategory::Float || *right_cat == LogicalCategory::Float) {
            return "((" + lcol + " IS NULL AND " + rcol + " IS NULL) OR " +
                   build_double_tol_expr(lcol, rcol, tol) + " OR " + base_eq + ")";
        }
        return "(" + build_exact_decimal_tol_expr(lcol, rcol, tol) + " OR " + base_eq + ")";
    }

    // 缺少 schema 元数据时，使用 DuckDB typeof() 在运行时保护文本/日期等非数值列，
    // 并对整数/定点数优先执行 DECIMAL(38, 10) 精确容差比对
    return "(CASE "
           "WHEN " + build_typeof_exact_numeric_expr(lcol) + " AND " +
           build_typeof_exact_numeric_expr(rcol) +
           " THEN (" + build_exact_decimal_tol_expr(lcol, rcol, tol) + " OR " + base_eq + ") "
           "WHEN " + build_typeof_any_numeric_expr(lcol) + " AND " +
           build_typeof_any_numeric_expr(rcol) +
           " THEN ((" + lcol + " IS NULL AND " + rcol + " IS NULL) OR " +
           build_double_tol_expr(lcol, rcol, tol) + " OR " + base_eq + ") "
           "ELSE " + base_eq + " "
           "END)";
}

std::vector<std::string> build_col_equal_exprs(const TableDiffSpec& spec) {
    std::vector<std::string> eq_exprs;
    eq_exprs.reserve(spec.compare_columns.size());
    for (const auto& c : spec.compare_columns) {
        eq_exprs.push_back(build_col_equal_expr(c, spec));
    }
    return eq_exprs;
}

std::vector<std::string> build_projected_columns(const TableDiffSpec& spec) {
    std::vector<std::string> cols;
    StringSet seen;
    cols.reserve(spec.key_columns.size() + spec.compare_columns.size());
    for (const auto& k : spec.key_columns) {
        if (seen.insert(k).second) {
            cols.push_back(k);
        }
    }
    for (const auto& c : spec.compare_columns) {
        if (seen.insert(c).second) {
            cols.push_back(c);
        }
    }
    return cols;
}

std::string build_input_ctes_sql(const TableDiffSpec& spec, const InternalAliases& aliases) {
    const std::string left_rel = pipeline::quote_relation(spec.left_relation);
    const std::string right_rel = pipeline::quote_relation(spec.right_relation);
    const std::string ql_exists = quote_ident(aliases.left_exists);
    const std::string qr_exists = quote_ident(aliases.right_exists);
    const std::string q_occ = quote_ident(aliases.occ);

    std::string partition_by;
    StringSet seen_keys;
    for (const auto& k : spec.key_columns) {
        if (!seen_keys.insert(k).second) continue;
        if (!partition_by.empty()) partition_by += ", ";
        partition_by += quote_ident(k);
    }

    std::string order_by;
    if (spec.compare_columns.empty()) {
        order_by = "1";
    } else {
        for (size_t i = 0; i < spec.compare_columns.size(); ++i) {
            if (i > 0) order_by += ", ";
            order_by += quote_ident(spec.compare_columns[i]);
        }
    }

    const std::string occ_expr =
        "ROW_NUMBER() OVER (PARTITION BY " + partition_by + " ORDER BY " + order_by + ")";

    const auto projected = build_projected_columns(spec);
    std::string proj_sql;
    for (const auto& col : projected) {
        proj_sql += ",\n        " + quote_ident(col);
    }

    return "WITH\n"
           "-- 基准表（左表）\n"
           "_left AS (\n"
           "    SELECT\n"
           "        1 AS " + ql_exists + ",\n"
           "        " + occ_expr + " AS " + q_occ +
           proj_sql + "\n"
           "    FROM " + left_rel + "\n"
           "),\n"
           "-- 对比表（右表）\n"
           "_right AS (\n"
           "    SELECT\n"
           "        1 AS " + qr_exists + ",\n"
           "        " + occ_expr + " AS " + q_occ +
           proj_sql + "\n"
           "    FROM " + right_rel + "\n"
           "),\n";
}

std::string build_join_on_clause(const TableDiffSpec& spec, const InternalAliases& aliases) {
    std::string on_clause;
    for (size_t i = 0; i < spec.key_columns.size(); ++i) {
        if (i > 0) on_clause += "\n        AND ";
        const std::string qk = quote_ident(spec.key_columns[i]);
        on_clause += "_l." + qk + " IS NOT DISTINCT FROM _r." + qk;
    }
    const std::string q_occ = quote_ident(aliases.occ);
    on_clause += "\n        AND _l." + q_occ + " = _r." + q_occ;
    return on_clause;
}

std::string build_any_diff_expr(const std::vector<std::string>& eq_exprs) {
    std::string out;
    for (size_t i = 0; i < eq_exprs.size(); ++i) {
        if (i > 0) out += "\n                OR ";
        out += "NOT " + eq_exprs[i];
    }
    return out;
}

std::string build_diff_cte_sql(const TableDiffSpec& spec) {
    const InternalAliases aliases = make_internal_aliases(spec);
    const std::string ql_exists = quote_ident(aliases.left_exists);
    const std::string qr_exists = quote_ident(aliases.right_exists);
    const auto eq_exprs = build_col_equal_exprs(spec);
    const std::string on_clause = build_join_on_clause(spec, aliases);

    std::string sql = build_input_ctes_sql(spec, aliases);

    if (spec.compare_columns.empty()) {
        sql +=
            "-- 逐行差异明细\n"
            "_diff AS (\n"
            "    SELECT\n"
            "        CASE\n"
            "            WHEN _l." + ql_exists + " IS NULL THEN '新增'\n"
            "            WHEN _r." + qr_exists + " IS NULL THEN '删除'\n"
            "            ELSE '一致'\n"
            "        END AS \"_diff_status\",\n"
            "        '' AS \"_changed_cols\"";
        for (const auto& k : spec.key_columns) {
            const std::string qk = quote_ident(k);
            sql += ",\n        COALESCE(_l." + qk + ", _r." + qk + ") AS " + qk;
        }
        sql += "\n    FROM _left AS _l\n"
               "    FULL OUTER JOIN _right AS _r\n"
               "        ON " + on_clause + "\n"
               ")";
        return sql;
    }

    // 变更列清单表达式（单次列比对求值，与汇总路径共享完全一致的列相等谓词）
    std::string concat_args;
    for (size_t i = 0; i < spec.compare_columns.size(); ++i) {
        if (i > 0) concat_args += ", ";
        concat_args += "CASE WHEN NOT " + eq_exprs[i] + " THEN " +
                       quote_literal(spec.compare_columns[i]) + " END";
    }
    const std::string changed_cols_expr =
        "CASE\n"
        "            WHEN _l." + ql_exists + " IS NULL OR _r." + qr_exists + " IS NULL THEN ''\n"
        "            ELSE COALESCE(CONCAT_WS(',', " + concat_args + "), '')\n"
        "        END";

    // 单次求值流水线：_diff_raw 仅求值一次 _changed_cols，_diff 直接零开销推导 _diff_status
    sql +=
        "-- 逐行差异计算（单次列比对求值）\n"
        "_diff_raw AS (\n"
        "    SELECT\n"
        "        _l." + ql_exists + ",\n"
        "        _r." + qr_exists + ",\n"
        "        " + changed_cols_expr + " AS \"_changed_cols\"";

    for (const auto& k : spec.key_columns) {
        const std::string qk = quote_ident(k);
        sql += ",\n        COALESCE(_l." + qk + ", _r." + qk + ") AS " + qk;
    }
    for (const auto& c : spec.compare_columns) {
        const std::string qc = quote_ident(c);
        sql += ",\n        _l." + qc + " AS " + quote_ident("旧__" + c);
        sql += ",\n        _r." + qc + " AS " + quote_ident("新__" + c);
    }

    sql += "\n    FROM _left AS _l\n"
           "    FULL OUTER JOIN _right AS _r\n"
           "        ON " + on_clause + "\n"
           "),\n"
           "-- 逐行差异明细\n"
           "_diff AS (\n"
           "    SELECT\n"
           "        CASE\n"
           "            WHEN " + ql_exists + " IS NULL THEN '新增'\n"
           "            WHEN " + qr_exists + " IS NULL THEN '删除'\n"
           "            WHEN \"_changed_cols\" <> '' THEN '变更'\n"
           "            ELSE '一致'\n"
           "        END AS \"_diff_status\",\n"
           "        * EXCLUDE (" + ql_exists + ", " + qr_exists + ")\n"
           "    FROM _diff_raw\n"
           ")";
    return sql;
}

// 汇总专用轻量路径：跳过 CONCAT_WS(_changed_cols) 与全部 旧__/新__ 投影，
// 但与明细路径共享完全一致的输入 CTE、出现序号键与列相等谓词，确保汇总与明细计数数学严格一致
std::string build_diff_summary_cte_sql(const TableDiffSpec& spec) {
    const InternalAliases aliases = make_internal_aliases(spec);
    const std::string ql_exists = quote_ident(aliases.left_exists);
    const std::string qr_exists = quote_ident(aliases.right_exists);
    const auto eq_exprs = build_col_equal_exprs(spec);
    const std::string on_clause = build_join_on_clause(spec, aliases);

    std::string status_expr =
        "CASE\n"
        "            WHEN _l." + ql_exists + " IS NULL THEN '新增'\n"
        "            WHEN _r." + qr_exists + " IS NULL THEN '删除'\n";
    if (!eq_exprs.empty()) {
        status_expr += "            WHEN " + build_any_diff_expr(eq_exprs) + " THEN '变更'\n";
    }
    status_expr += "            ELSE '一致'\n        END";

    std::string sql = build_input_ctes_sql(spec, aliases);
    sql += "-- 差异状态轻量汇总（跳过列清单拼接）\n"
           "_diff AS (\n"
           "    SELECT\n"
           "        " + status_expr + " AS \"_diff_status\"\n"
           "    FROM _left AS _l\n"
           "    FULL OUTER JOIN _right AS _r\n"
           "        ON " + on_clause + "\n"
           ")";
    return sql;
}

} // namespace

std::vector<std::string> DiffCompiler::resolve_common_compare_columns(
    const std::vector<ColumnSchema>& left_schema,
    const std::vector<ColumnSchema>& right_schema,
    const std::vector<std::string>& key_columns) {
    StringSet key_set;
    key_set.reserve(key_columns.size());
    for (const auto& k : key_columns) {
        key_set.insert(k);
    }

    StringSet right_set;
    right_set.reserve(right_schema.size());
    for (const auto& col : right_schema) {
        right_set.insert(col.name);
    }

    std::vector<std::string> common;
    StringSet seen;
    for (const auto& col : left_schema) {
        if (col.name.empty()) continue;
        if (key_set.contains(col.name)) continue;
        if (!right_set.contains(col.name)) continue;
        if (seen.insert(col.name).second) {
            common.push_back(col.name);
        }
    }
    return common;
}

Result<std::string> DiffCompiler::compile_table_diff(const TableDiffSpec& spec) {
    AURRY_TRY(resolved, resolve_and_validate_diff_spec(spec, true));
    std::string sql = build_diff_cte_sql(resolved);
    sql += "\nSELECT *\nFROM _diff";
    if (!resolved.status_filter.empty()) {
        sql += "\nWHERE \"_diff_status\" = " + quote_literal(resolved.status_filter);
    }
    return sql;
}

Result<std::string> DiffCompiler::compile_table_diff_summary(const TableDiffSpec& spec) {
    AURRY_TRY(resolved, resolve_and_validate_diff_spec(spec, false));
    std::string sql = build_diff_summary_cte_sql(resolved);
    sql += "\nSELECT\n"
           "    \"_diff_status\",\n"
           "    COUNT(*) AS \"行数\"\n"
           "FROM _diff\n"
           "GROUP BY \"_diff_status\"\n"
           "ORDER BY CASE \"_diff_status\"\n"
           "    WHEN '新增' THEN 1\n"
           "    WHEN '删除' THEN 2\n"
           "    WHEN '变更' THEN 3\n"
           "    WHEN '一致' THEN 4\n"
           "    ELSE 5\n"
           "END";
    return sql;
}

} // namespace aurry
