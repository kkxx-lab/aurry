#include "pipeline/diff_compiler.hpp"

#include "core/sql_utils.hpp"
#include "pipeline/sql_compiler.hpp"

#include <cmath>
#include <string>
#include <vector>

namespace aurry {
namespace {

Result<void> validate_diff_spec(const TableDiffSpec& spec, bool check_status_filter) {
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
    return Result<void>::ok();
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

std::string build_col_equal_expr(const std::string& col, const TableDiffSpec& spec) {
    std::string lcol = "_l." + quote_ident(col);
    std::string rcol = "_r." + quote_ident(col);

    std::string base_eq = "(" + build_normalized_col_expr(lcol, spec) +
                          " IS NOT DISTINCT FROM " +
                          build_normalized_col_expr(rcol, spec) + ")";

    if (spec.numeric_tolerance > 0.0) {
        // 使用 TRY_CAST 安全适配混合数值列与文本列，避免对非数值列强制 CAST 报错
        std::string tol = pipeline::format_double_clean(spec.numeric_tolerance);
        return "((" + lcol + " IS NULL AND " + rcol + " IS NULL) OR (" +
               "TRY_CAST(" + lcol + " AS DOUBLE) IS NOT NULL AND " +
               "TRY_CAST(" + rcol + " AS DOUBLE) IS NOT NULL AND " +
               "ABS(TRY_CAST(" + lcol + " AS DOUBLE) - TRY_CAST(" + rcol + " AS DOUBLE)) <= " +
               tol + ") OR " + base_eq + ")";
    }

    return base_eq;
}

// 当无数值容差且比较列 >= 4 列时，启用 DuckDB 原生 64-bit HASH(...) 行指纹短路
// （哈希不等直接判定变更；哈希相等仍执行严格 IS NOT DISTINCT FROM 复核，保证数学零碰撞误判）
bool use_row_hash_fastpath(const TableDiffSpec& spec) noexcept {
    return spec.numeric_tolerance == 0.0 && spec.compare_columns.size() >= 4;
}

std::string build_row_hash_expr(const TableDiffSpec& spec) {
    std::string out = "HASH(";
    for (size_t i = 0; i < spec.compare_columns.size(); ++i) {
        if (i > 0) out += ", ";
        out += build_normalized_col_expr(quote_ident(spec.compare_columns[i]), spec);
    }
    out += ")";
    return out;
}

std::string build_join_on_clause(const TableDiffSpec& spec) {
    std::string on_clause;
    for (size_t i = 0; i < spec.key_columns.size(); ++i) {
        if (i > 0) on_clause += "\n        AND ";
        std::string qk = quote_ident(spec.key_columns[i]);
        on_clause += "_l." + qk + " IS NOT DISTINCT FROM _r." + qk;
    }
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
    std::string left_rel = pipeline::quote_relation(spec.left_relation);
    std::string right_rel = pipeline::quote_relation(spec.right_relation);
    const bool use_hash = use_row_hash_fastpath(spec);
    const std::string hash_expr = use_hash ? build_row_hash_expr(spec) : std::string{};

    std::vector<std::string> eq_exprs;
    eq_exprs.reserve(spec.compare_columns.size());
    for (const auto& c : spec.compare_columns) {
        eq_exprs.push_back(build_col_equal_expr(c, spec));
    }

    // 变更列清单表达式（采用 DuckDB 2.0 原生 CONCAT_WS 自动跳过 NULL；
    // 宽表启用 HASH 短路后对一致行跳过 CONCAT_WS，并在外层直接基于 _changed_cols 推导状态，
    // 确保每列比较表达式至多求值一次，避免重复计算）
    std::string changed_cols_expr;
    if (spec.compare_columns.empty()) {
        changed_cols_expr = "''";
    } else {
        std::string concat_args;
        for (size_t i = 0; i < spec.compare_columns.size(); ++i) {
            if (i > 0) concat_args += ", ";
            concat_args += "CASE WHEN NOT " + eq_exprs[i] + " THEN " +
                           quote_literal(spec.compare_columns[i]) + " END";
        }
        changed_cols_expr =
            "CASE\n"
            "            WHEN _l.\"__aurry_l_exists\" IS NULL OR _r.\"__aurry_r_exists\" IS NULL THEN ''\n";
        if (use_hash) {
            changed_cols_expr +=
                "            WHEN _l.\"__aurry_l_hash\" = _r.\"__aurry_r_hash\"\n"
                "                AND NOT (\n                " +
                build_any_diff_expr(eq_exprs) + "\n            ) THEN ''\n";
        }
        changed_cols_expr +=
            "            ELSE COALESCE(CONCAT_WS(',', " + concat_args + "), '')\n"
            "        END";
    }

    const std::string on_clause = build_join_on_clause(spec);

    std::string sql =
        "WITH\n"
        "-- 基准表（左表）\n"
        "_left AS (\n"
        "    SELECT\n"
        "        1 AS \"__aurry_l_exists\",\n";
    if (use_hash) {
        sql += "        " + hash_expr + " AS \"__aurry_l_hash\",\n";
    }
    sql += "        *\n"
           "    FROM " + left_rel + "\n"
           "),\n"
           "-- 对比表（右表）\n"
           "_right AS (\n"
           "    SELECT\n"
           "        1 AS \"__aurry_r_exists\",\n";
    if (use_hash) {
        sql += "        " + hash_expr + " AS \"__aurry_r_hash\",\n";
    }
    sql += "        *\n"
           "    FROM " + right_rel + "\n"
           "),\n";

    if (spec.compare_columns.empty()) {
        sql +=
            "-- 逐行差异明细\n"
            "_diff AS (\n"
            "    SELECT\n"
            "        CASE\n"
            "            WHEN _l.\"__aurry_l_exists\" IS NULL THEN '新增'\n"
            "            WHEN _r.\"__aurry_r_exists\" IS NULL THEN '删除'\n"
            "            ELSE '一致'\n"
            "        END AS \"_diff_status\",\n"
            "        '' AS \"_changed_cols\"";
        for (const auto& k : spec.key_columns) {
            std::string qk = quote_ident(k);
            sql += ",\n        COALESCE(_l." + qk + ", _r." + qk + ") AS " + qk;
        }
        sql += "\n    FROM _left AS _l\n"
               "    FULL OUTER JOIN _right AS _r\n"
               "        ON " + on_clause + "\n"
               ")";
        return sql;
    }

    // 单次求值流水线：_diff_raw 仅求值一次 _changed_cols，_diff 直接零开销推导 _diff_status
    sql +=
        "-- 逐行差异计算（单次列比对求值）\n"
        "_diff_raw AS (\n"
        "    SELECT\n"
        "        _l.\"__aurry_l_exists\",\n"
        "        _r.\"__aurry_r_exists\",\n"
        "        " + changed_cols_expr + " AS \"_changed_cols\"";

    for (const auto& k : spec.key_columns) {
        std::string qk = quote_ident(k);
        sql += ",\n        COALESCE(_l." + qk + ", _r." + qk + ") AS " + qk;
    }
    for (const auto& c : spec.compare_columns) {
        std::string qc = quote_ident(c);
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
           "            WHEN \"__aurry_l_exists\" IS NULL THEN '新增'\n"
           "            WHEN \"__aurry_r_exists\" IS NULL THEN '删除'\n"
           "            WHEN \"_changed_cols\" <> '' THEN '变更'\n"
           "            ELSE '一致'\n"
           "        END AS \"_diff_status\",\n"
           "        * EXCLUDE (\"__aurry_l_exists\", \"__aurry_r_exists\")\n"
           "    FROM _diff_raw\n"
           ")";
    return sql;
}

// 汇总专用快速路径：彻底省去 CONCAT_WS(_changed_cols) 与全部 旧__/新__ 投影，
// 宽表利用 64-bit HASH 行指纹 O(1) 短路变更行并做零碰撞精确复核
std::string build_diff_summary_cte_sql(const TableDiffSpec& spec) {
    std::string left_rel = pipeline::quote_relation(spec.left_relation);
    std::string right_rel = pipeline::quote_relation(spec.right_relation);
    const bool use_hash = use_row_hash_fastpath(spec);
    const std::string hash_expr = use_hash ? build_row_hash_expr(spec) : std::string{};

    std::vector<std::string> eq_exprs;
    eq_exprs.reserve(spec.compare_columns.size());
    for (const auto& c : spec.compare_columns) {
        eq_exprs.push_back(build_col_equal_expr(c, spec));
    }

    std::string status_expr =
        "CASE\n"
        "            WHEN _l.\"__aurry_l_exists\" IS NULL THEN '新增'\n"
        "            WHEN _r.\"__aurry_r_exists\" IS NULL THEN '删除'\n";
    if (!eq_exprs.empty()) {
        if (use_hash) {
            status_expr +=
                "            WHEN _l.\"__aurry_l_hash\" <> _r.\"__aurry_r_hash\" THEN '变更'\n";
        }
        status_expr += "            WHEN " + build_any_diff_expr(eq_exprs) + " THEN '变更'\n";
    }
    status_expr += "            ELSE '一致'\n        END";

    const std::string on_clause = build_join_on_clause(spec);

    std::string sql =
        "WITH\n"
        "-- 基准表（左表）\n"
        "_left AS (\n"
        "    SELECT\n"
        "        1 AS \"__aurry_l_exists\",\n";
    if (use_hash) {
        sql += "        " + hash_expr + " AS \"__aurry_l_hash\",\n";
    }
    sql += "        *\n"
           "    FROM " + left_rel + "\n"
           "),\n"
           "-- 对比表（右表）\n"
           "_right AS (\n"
           "    SELECT\n"
           "        1 AS \"__aurry_r_exists\",\n";
    if (use_hash) {
        sql += "        " + hash_expr + " AS \"__aurry_r_hash\",\n";
    }
    sql += "        *\n"
           "    FROM " + right_rel + "\n"
           "),\n"
           "-- 差异状态轻量汇总（跳过列清单拼接）\n"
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

Result<std::string> DiffCompiler::compile_table_diff(const TableDiffSpec& spec) {
    AURRY_TRY_VOID(validate_diff_spec(spec, true));
    std::string sql = build_diff_cte_sql(spec);
    sql += "\nSELECT *\nFROM _diff";
    if (!spec.status_filter.empty()) {
        sql += "\nWHERE \"_diff_status\" = " + quote_literal(spec.status_filter);
    }
    return sql;
}

Result<std::string> DiffCompiler::compile_table_diff_summary(const TableDiffSpec& spec) {
    AURRY_TRY_VOID(validate_diff_spec(spec, false));
    std::string sql = build_diff_summary_cte_sql(spec);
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
