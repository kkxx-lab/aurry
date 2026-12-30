#include "engine/join_analyzer.hpp"

#include "core/sql_utils.hpp"
#include "engine/query_executor.hpp"
#include "engine/type_formatter.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <sstream>
#include <string>

namespace aurry::engine_internal {

Result<JoinPreflightReport> analyze_join_on_connection(
    duckdb::Connection& conn,
    std::string_view left_sql,
    std::string_view right_relation,
    const std::vector<JoinKeyPair>& keys,
    JoinType join_type,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const std::string clean_left = strip_trailing_semicolons(left_sql);
    if (clean_left.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "关联预检失败：左表查询 SQL 不能为空");
    }
    if (right_relation.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "关联预检失败：右表名称不能为空");
    }
    if (keys.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "关联预检失败：至少需要指定一组关联键");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
    }

    auto is_cancelled = [&cancel_slot]() noexcept {
        return cancel_slot && cancel_slot->is_cancelled();
    };

    bool has_non_equi = false;
    int ordering_ineq_count = 0;
    bool has_neq = false;
    for (const auto& k : keys) {
        if (k.left_column.empty() || k.right_column.empty()) {
            return Error::make(ErrorCode::InvalidArgument, "关联预检失败：关联键列名不能为空");
        }
        if (k.op != JoinOp::Eq) {
            has_non_equi = true;
            if (k.op == JoinOp::Neq) {
                has_neq = true;
            } else {
                ++ordering_ineq_count;
            }
        }
    }

    if (has_non_equi) {
        const bool is_asof_type =
            (join_type == JoinType::AsofLeft || join_type == JoinType::AsofInner);
        const bool is_asof_shape = is_asof_type && !has_neq && ordering_ineq_count == 1;
        JoinPreflightReport report;
        report.has_fanout_warning = false;
        report.fanout_ratio = 1.0;

        try {
            std::ostringstream cnt_sql;
            cnt_sql << "WITH\n"
                    << "_l_raw AS (\n" << clean_left << "\n)\n"
                    << "SELECT\n"
                    << "    (SELECT COUNT(*)::BIGINT FROM _l_raw) AS left_rows,\n"
                    << "    (SELECT COUNT(*)::BIGINT FROM " << quote_ident(right_relation) << ") AS right_rows";
            auto cnt_res = conn.Query(cnt_sql.str());
            if (is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
            }
            if (!cnt_res) {
                return Error::make(ErrorCode::InternalError, "关联预检未返回查询结果");
            }
            if (cnt_res->HasError()) {
                return translate_duckdb_error(cnt_res->GetErrorObject());
            }
            if (auto chunk = cnt_res->Fetch(); chunk && chunk->size() > 0) {
                report.left_rows = chunk->GetValue(0, 0).GetValue<int64_t>();
                report.right_rows = chunk->GetValue(1, 0).GetValue<int64_t>();
            }

            if (is_asof_shape) {
                report.estimated_output_rows = report.left_rows;
                report.warning_text =
                    "含时序/有序不等式键（ASOF 最近邻关联每行最多匹配 1 行，无扇出膨胀风险）";
                return report;
            }

            if (report.left_rows <= 0 || report.right_rows <= 0) {
                report.estimated_output_rows = 0;
                report.left_matched_rows = 0;
                report.right_matched_rows = 0;
                report.left_match_rate = 0.0;
                report.right_match_rate = 0.0;
                report.fanout_ratio = 1.0;
                report.has_fanout_warning = false;
                report.warning_text.clear();
                return report;
            }

            // 非 ASOF 区间/非等值关联：运行有界预检（中小表精确计数，大表按确定性样本估算）
            constexpr int64_t kMaxExactProduct = 2'000'000;
            constexpr int64_t kExactPairCap = 2'000'000;
            constexpr int64_t kSampleLeftLimit = 500;
            constexpr int64_t kSampleRightLimit = 2000;
            constexpr int64_t kSamplePairCap = 1'000'000;

            const bool use_sampling =
                (report.right_rows > 0 && report.left_rows > kMaxExactProduct / report.right_rows);
            const int64_t pair_cap = use_sampling ? kSamplePairCap : kExactPairCap;

            std::ostringstream l_proj;
            std::ostringstream r_proj;
            std::ostringstream range_on;
            for (size_t i = 0; i < keys.size(); ++i) {
                const auto& k = keys[i];
                const std::string l_alias = "__lk" + std::to_string(i);
                const std::string r_alias = "__rk" + std::to_string(i);
                if (i > 0) {
                    l_proj << ", ";
                    r_proj << ", ";
                    range_on << " AND ";
                }
                l_proj << quote_ident(k.left_column) << " AS " << l_alias;
                r_proj << quote_ident(k.right_column) << " AS " << r_alias;
                switch (k.op) {
                    case JoinOp::Eq:
                        if (k.null_safe) {
                            range_on << "l." << l_alias << " IS NOT DISTINCT FROM r." << r_alias;
                        } else {
                            range_on << "l." << l_alias << " = r." << r_alias;
                        }
                        break;
                    case JoinOp::Neq:
                        range_on << "l." << l_alias << " <> r." << r_alias;
                        break;
                    case JoinOp::Gt:
                        range_on << "l." << l_alias << " > r." << r_alias;
                        break;
                    case JoinOp::Gte:
                        range_on << "l." << l_alias << " >= r." << r_alias;
                        break;
                    case JoinOp::Lt:
                        range_on << "l." << l_alias << " < r." << r_alias;
                        break;
                    case JoinOp::Lte:
                        range_on << "l." << l_alias << " <= r." << r_alias;
                        break;
                }
            }

            std::ostringstream range_sql;
            range_sql << "WITH\n"
                      << "_l_raw AS MATERIALIZED (\n" << clean_left << "\n),\n"
                      << "_l_sub AS MATERIALIZED (\n"
                      << "    SELECT ROW_NUMBER() OVER () AS __lid, " << l_proj.str() << "\n"
                      << "    FROM _l_raw\n";
            if (use_sampling) {
                range_sql << "    LIMIT " << kSampleLeftLimit << "\n";
            }
            range_sql << "),\n"
                      << "_r_sub AS MATERIALIZED (\n"
                      << "    SELECT ROW_NUMBER() OVER () AS __rid, " << r_proj.str() << "\n"
                      << "    FROM " << quote_ident(right_relation) << "\n";
            if (use_sampling) {
                range_sql << "    LIMIT " << kSampleRightLimit << "\n";
            }
            range_sql << "),\n"
                      << "_pairs AS (\n"
                      << "    SELECT l.__lid, r.__rid\n"
                      << "    FROM _l_sub l\n"
                      << "    INNER JOIN _r_sub r ON " << range_on.str() << "\n"
                      << "    LIMIT " << (pair_cap + 1) << "\n"
                      << ")\n"
                      << "SELECT\n"
                      << "    (SELECT COUNT(*)::BIGINT FROM _l_sub) AS sample_l,\n"
                      << "    (SELECT COUNT(*)::BIGINT FROM _r_sub) AS sample_r,\n"
                      << "    COUNT(*)::BIGINT AS pair_cnt,\n"
                      << "    COUNT(DISTINCT __lid)::BIGINT AS left_matched,\n"
                      << "    COUNT(DISTINCT __rid)::BIGINT AS right_matched\n"
                      << "FROM _pairs";

            auto range_res = conn.Query(range_sql.str());
            if (is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
            }
            if (!range_res) {
                return Error::make(ErrorCode::InternalError, "关联预检未返回查询结果");
            }
            if (range_res->HasError()) {
                return translate_duckdb_error(range_res->GetErrorObject());
            }
            auto chunk = range_res->Fetch();
            if (!chunk || chunk->size() == 0) {
                return Error::make(ErrorCode::InternalError, "关联预检结果为空");
            }

            const int64_t sample_l = chunk->GetValue(0, 0).GetValue<int64_t>();
            const int64_t sample_r = chunk->GetValue(1, 0).GetValue<int64_t>();
            const int64_t raw_pairs = chunk->GetValue(2, 0).GetValue<int64_t>();
            const int64_t raw_l_matched = chunk->GetValue(3, 0).GetValue<int64_t>();
            const int64_t raw_r_matched = chunk->GetValue(4, 0).GetValue<int64_t>();
            const bool hit_cap = (raw_pairs > pair_cap);
            const int64_t bounded_pairs = std::min(raw_pairs, pair_cap);

            if (use_sampling && sample_l > 0 && sample_r > 0) {
                const double l_scale =
                    static_cast<double>(report.left_rows) / static_cast<double>(sample_l);
                const double r_scale =
                    static_cast<double>(report.right_rows) / static_cast<double>(sample_r);
                const double est_pairs_d =
                    static_cast<double>(bounded_pairs) * l_scale * r_scale;
                const double max_i64_d =
                    static_cast<double>(std::numeric_limits<int64_t>::max() / 2);
                report.estimated_output_rows =
                    (est_pairs_d >= max_i64_d)
                        ? std::numeric_limits<int64_t>::max()
                        : static_cast<int64_t>(std::llround(est_pairs_d));
                report.left_matched_rows = std::clamp<int64_t>(
                    static_cast<int64_t>(std::llround(static_cast<double>(raw_l_matched) * l_scale)),
                    0, report.left_rows);
                report.right_matched_rows = std::clamp<int64_t>(
                    static_cast<int64_t>(std::llround(static_cast<double>(raw_r_matched) * r_scale)),
                    0, report.right_rows);
            } else {
                report.estimated_output_rows = bounded_pairs;
                report.left_matched_rows = raw_l_matched;
                report.right_matched_rows = raw_r_matched;
            }

            report.left_match_rate =
                (report.left_rows > 0)
                    ? static_cast<double>(report.left_matched_rows) /
                          static_cast<double>(report.left_rows)
                    : 0.0;
            report.right_match_rate =
                (report.right_rows > 0)
                    ? static_cast<double>(report.right_matched_rows) /
                          static_cast<double>(report.right_rows)
                    : 0.0;

            if (join_type == JoinType::Semi) {
                report.estimated_output_rows = report.left_matched_rows;
                report.fanout_ratio = 1.0;
                report.has_fanout_warning = false;
                report.warning_text.clear();
                return report;
            }
            if (join_type == JoinType::Anti) {
                report.estimated_output_rows =
                    std::max<int64_t>(0, report.left_rows - report.left_matched_rows);
                report.fanout_ratio = 1.0;
                report.has_fanout_warning = false;
                report.warning_text.clear();
                return report;
            }

            if (report.left_matched_rows > 0) {
                report.fanout_ratio = static_cast<double>(report.estimated_output_rows) /
                                      static_cast<double>(report.left_matched_rows);
            } else {
                report.fanout_ratio = 1.0;
            }

            if (report.fanout_ratio > 1.0001 || hit_cap) {
                report.has_fanout_warning = true;
                if (use_sampling || hit_cap) {
                    report.warning_text = std::format(
                        "检测到非等值/区间关联产生扇出膨胀，关联后匹配行数预计膨胀约 {:.2f} 倍（预计输出至少 {} 行），存在笛卡尔积风险",
                        report.fanout_ratio, report.estimated_output_rows);
                } else {
                    report.warning_text = std::format(
                        "检测到非等值/区间关联产生扇出膨胀，关联后匹配行数预计膨胀 {:.2f} 倍（预计输出 {} 行），存在笛卡尔积风险",
                        report.fanout_ratio, report.estimated_output_rows);
                }
            } else {
                report.has_fanout_warning = false;
                report.warning_text.clear();
            }
            return report;
        } catch (const std::exception& ex) {
            if (is_cancelled()) {
                return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
            }
            return translate_duckdb_error(ex.what());
        }
    }

    std::ostringstream l_select;
    std::ostringstream r_select;
    std::ostringstream l_where;
    std::ostringstream r_where;
    std::ostringstream group_pos;
    std::ostringstream join_on;

    bool has_l_where = false;
    bool has_r_where = false;

    for (size_t i = 0; i < keys.size(); ++i) {
        const auto& k = keys[i];
        const std::string alias = "__k" + std::to_string(i);
        const std::string lq = quote_ident(k.left_column);
        const std::string rq = quote_ident(k.right_column);

        if (i > 0) {
            l_select << ", ";
            r_select << ", ";
            group_pos << ", ";
            join_on << " AND ";
        }
        l_select << lq << " AS " << alias;
        r_select << rq << " AS " << alias;
        group_pos << (i + 1);

        if (k.null_safe) {
            join_on << "l." << alias << " IS NOT DISTINCT FROM r." << alias;
        } else {
            join_on << "l." << alias << " = r." << alias;
            if (has_l_where) l_where << " AND ";
            l_where << lq << " IS NOT NULL";
            has_l_where = true;

            if (has_r_where) r_where << " AND ";
            r_where << rq << " IS NOT NULL";
            has_r_where = true;
        }
    }

    std::ostringstream sql;
    sql << "WITH\n"
        << "_l_raw AS MATERIALIZED (\n" << clean_left << "\n),\n"
        << "_r_raw AS MATERIALIZED (SELECT * FROM " << quote_ident(right_relation) << "),\n"
        << "_l_tot AS (SELECT COUNT(*)::BIGINT AS cnt FROM _l_raw),\n"
        << "_r_tot AS (SELECT COUNT(*)::BIGINT AS cnt FROM _r_raw),\n"
        << "_l_grp AS (\n"
        << "    SELECT " << l_select.str() << ", COUNT(*)::BIGINT AS l_cnt\n"
        << "    FROM _l_raw\n";
    if (has_l_where) {
        sql << "    WHERE " << l_where.str() << "\n";
    }
    sql << "    GROUP BY " << group_pos.str() << "\n),\n"
        << "_r_grp AS (\n"
        << "    SELECT " << r_select.str() << ", COUNT(*)::BIGINT AS r_cnt\n"
        << "    FROM _r_raw\n";
    if (has_r_where) {
        sql << "    WHERE " << r_where.str() << "\n";
    }
    sql << "    GROUP BY " << group_pos.str() << "\n),\n"
        << "_matched AS (\n"
        << "    SELECT\n"
        << "        COALESCE(SUM(l.l_cnt), 0)::BIGINT AS left_matched,\n"
        << "        COALESCE(SUM(r.r_cnt), 0)::BIGINT AS right_matched,\n"
        << "        COALESCE(SUM(CAST(l.l_cnt AS HUGEINT) * CAST(r.r_cnt AS HUGEINT)), 0)::HUGEINT AS est_out,\n"
        << "        COALESCE(MAX(l.l_cnt), 0)::BIGINT AS max_l_cnt,\n"
        << "        COALESCE(MAX(r.r_cnt), 0)::BIGINT AS max_r_cnt\n"
        << "    FROM _l_grp l\n"
        << "    INNER JOIN _r_grp r ON " << join_on.str() << "\n"
        << ")\n"
        << "SELECT\n"
        << "    (SELECT cnt FROM _l_tot) AS left_rows,\n"
        << "    (SELECT cnt FROM _r_tot) AS right_rows,\n"
        << "    m.left_matched,\n"
        << "    m.right_matched,\n"
        << "    CAST(LEAST(m.est_out, 9223372036854775807::HUGEINT) AS BIGINT) AS est_out,\n"
        << "    m.max_l_cnt,\n"
        << "    m.max_r_cnt\n"
        << "FROM _matched m";

    try {
        auto res = conn.Query(sql.str());
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
        }
        if (!res) {
            return Error::make(ErrorCode::InternalError, "关联预检未返回查询结果");
        }
        if (res->HasError()) {
            return translate_duckdb_error(res->GetError());
        }
        auto chunk = res->Fetch();
        if (!chunk || chunk->size() == 0) {
            return Error::make(ErrorCode::InternalError, "关联预检结果为空");
        }

        JoinPreflightReport report;
        report.left_rows = chunk->GetValue(0, 0).GetValue<int64_t>();
        report.right_rows = chunk->GetValue(1, 0).GetValue<int64_t>();
        report.left_matched_rows = chunk->GetValue(2, 0).GetValue<int64_t>();
        report.right_matched_rows = chunk->GetValue(3, 0).GetValue<int64_t>();
        report.estimated_output_rows = chunk->GetValue(4, 0).GetValue<int64_t>();
        const int64_t max_l_cnt = chunk->GetValue(5, 0).GetValue<int64_t>();
        const int64_t max_r_cnt = chunk->GetValue(6, 0).GetValue<int64_t>();

        report.left_match_rate =
            (report.left_rows > 0)
                ? static_cast<double>(report.left_matched_rows) / static_cast<double>(report.left_rows)
                : 0.0;
        report.right_match_rate =
            (report.right_rows > 0)
                ? static_cast<double>(report.right_matched_rows) / static_cast<double>(report.right_rows)
                : 0.0;

        if (report.left_matched_rows > 0) {
            report.fanout_ratio = static_cast<double>(report.estimated_output_rows) /
                                  static_cast<double>(report.left_matched_rows);
        } else {
            report.fanout_ratio = 1.0;
        }

        if (report.fanout_ratio > 1.0001) {
            report.has_fanout_warning = true;
            if (max_l_cnt > 1 && max_r_cnt > 1) {
                report.warning_text = std::format(
                    "检测到左右两表关联键均存在重复（多对多关联），关联后匹配行数预计膨胀 {:.2f} 倍（预计输出 {} 行），存在笛卡尔积风险",
                    report.fanout_ratio, report.estimated_output_rows);
            } else {
                report.warning_text = std::format(
                    "检测到右表关联键存在重复（一对多关联），关联后匹配行数预计膨胀 {:.2f} 倍（预计输出 {} 行）",
                    report.fanout_ratio, report.estimated_output_rows);
            }
        } else {
            report.has_fanout_warning = false;
            report.warning_text.clear();
        }

        return report;
    } catch (const std::exception& ex) {
        if (is_cancelled()) {
            return Error::make(ErrorCode::Cancelled, "关联预检已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

} // namespace aurry::engine_internal
