#include "engine/column_profiler.hpp"

#include "core/sql_utils.hpp"
#include "engine/type_formatter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <sstream>
#include <string>

namespace aurry::engine_internal {
namespace {

bool equals_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool is_unsigned_duckdb_type(std::string_view type_name) {
    return type_name == "UTINYINT" || type_name == "USMALLINT" || type_name == "UINTEGER" ||
           type_name == "UBIGINT" || type_name == "UHUGEINT";
}

bool is_histogram_category(LogicalCategory cat) noexcept {
    return is_numeric_category(cat) || cat == LogicalCategory::Date ||
           cat == LogicalCategory::Timestamp;
}

std::string format_edge_number(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-12) return "0";
    double rounded = std::round(v);
    if (std::abs(v - rounded) < 1e-9 && std::abs(rounded) < 1e15) {
        return std::format("{}", static_cast<int64_t>(rounded));
    }
    if (std::abs(v) >= 1e6 || (std::abs(v) > 0 && std::abs(v) < 1e-3)) {
        return std::format("{:.4g}", v);
    }
    return std::format("{:.2f}", v);
}

std::string format_bin_edge(LogicalCategory cat, double v) {
    if (cat == LogicalCategory::Date) {
        int32_t days = static_cast<int32_t>(std::llround(v));
        return duckdb::Date::ToString(duckdb::date_t(days));
    }
    if (cat == LogicalCategory::Timestamp) {
        int64_t secs = static_cast<int64_t>(std::llround(v));
        return duckdb::Timestamp::ToString(duckdb::Timestamp::FromEpochSeconds(secs));
    }
    return format_edge_number(v);
}

// 构造用于分箱的数值表达式（将数值/日期/时间戳统一映射为 DOUBLE 标尺）
std::string build_scale_expr(const ColumnSchema& col) {
    const std::string q = quote_ident(col.name);
    if (col.category == LogicalCategory::Date) {
        return "CAST(DATEDIFF('day', DATE '1970-01-01', " + q + ") AS DOUBLE)";
    }
    if (col.category == LogicalCategory::Timestamp) {
        return "CAST(EPOCH(TRY_CAST(" + q + " AS TIMESTAMP)) AS DOUBLE)";
    }
    return "CASE WHEN isfinite(TRY_CAST(" + q + " AS DOUBLE)) THEN TRY_CAST(" + q +
           " AS DOUBLE) ELSE NULL END";
}

// 构建精确分箱范围标签（bins_count 个等宽桶）
std::vector<HistogramBin> init_equiwidth_bins(LogicalCategory cat,
                                              double min_v,
                                              double max_v,
                                              int32_t bins_count) {
    std::vector<HistogramBin> bins(static_cast<size_t>(bins_count));
    const double span = max_v - min_v;
    const double width = span / static_cast<double>(bins_count);
    for (int32_t b = 0; b < bins_count; ++b) {
        const double lo = min_v + width * static_cast<double>(b);
        const double hi = (b + 1 == bins_count) ? max_v : (min_v + width * static_cast<double>(b + 1));
        bins[static_cast<size_t>(b)].min_val = format_bin_edge(cat, lo);
        bins[static_cast<size_t>(b)].max_val = format_bin_edge(cat, hi);
        bins[static_cast<size_t>(b)].label =
            bins[static_cast<size_t>(b)].min_val + " ~ " + bins[static_cast<size_t>(b)].max_val;
        bins[static_cast<size_t>(b)].count = 0;
    }
    return bins;
}

std::string format_double_sql_literal(double v) {
    return std::format("{:.17g}", v);
}

} // namespace

Result<std::vector<ColumnSchema>> describe_sql_on_connection(duckdb::Connection& conn,
                                                             std::string_view sql) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "查询 SQL 不能为空");
    }

    try {
        std::string wrap = "SELECT * FROM (\n" + clean_sql + "\n) AS _aurry_desc LIMIT 0";
        auto res = conn.Query(wrap);
        if (res && !res->HasError()) {
            const auto& names = res->GetNames();
            const auto& types = res->GetTypes();
            std::vector<ColumnSchema> cols;
            const size_t n = std::min(names.size(), types.size());
            cols.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                cols.push_back(make_column_schema(names[i].GetIdentifierName(), types[i]));
            }
            return cols;
        }

        // 回退：某些语句（如 DESCRIBE/SHOW/PRAGMA）无法包在子查询中，使用 Prepare 内省
        auto prep = conn.Prepare(clean_sql);
        if (prep && !prep->HasError() && prep->MetadataAvailable()) {
            const auto& names = prep->GetNames();
            const auto& types = prep->GetTypes();
            std::vector<ColumnSchema> cols;
            const size_t n = std::min(names.size(), types.size());
            cols.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                cols.push_back(make_column_schema(names[i].GetIdentifierName(), types[i]));
            }
            return cols;
        }

        if (res && res->HasError()) {
            return translate_duckdb_error(res->GetError());
        }
        if (prep && prep->HasError()) {
            return translate_duckdb_error(prep->GetError());
        }
        return Error::make(ErrorCode::SqlError, "无法解析 SQL 输出列结构");
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }
}

Result<std::vector<ColumnBriefProfile>> profile_columns_brief_on_connection(
    duckdb::Connection& conn, std::string_view sql, int32_t max_columns) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：查询 SQL 不能为空");
    }

    AURRY_TRY(schemas, describe_sql_on_connection(conn, clean_sql));
    if (schemas.empty()) {
        return std::vector<ColumnBriefProfile>{};
    }
    if (max_columns > 0 && static_cast<int32_t>(schemas.size()) > max_columns) {
        schemas.resize(static_cast<size_t>(max_columns));
    }

    const size_t num_cols = schemas.size();
    std::vector<ColumnBriefProfile> profiles(num_cols);
    for (size_t i = 0; i < num_cols; ++i) {
        profiles[i].column_name = schemas[i].name;
        profiles[i].category = schemas[i].category;
    }

    struct ScaleBounds {
        bool has_bounds = false;
        double min_v = 0.0;
        double max_v = 0.0;
        std::string min_text;
        std::string max_text;
    };
    std::vector<ScaleBounds> bounds(num_cols);

    // Pass 1：单次聚合扫描所有列的总数、空值数、去重数及数值/日期范围
    std::ostringstream pass1;
    pass1 << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT COUNT(*)::BIGINT AS _total";
    for (size_t i = 0; i < num_cols; ++i) {
        const std::string q = quote_ident(schemas[i].name);
        pass1 << ",\n  COUNT(*) FILTER (WHERE " << q << " IS NULL)::BIGINT AS _null_" << i
              << ",\n  COUNT(DISTINCT " << q << ")::BIGINT AS _dist_" << i;
        if (is_histogram_category(schemas[i].category)) {
            const std::string sc = build_scale_expr(schemas[i]);
            pass1 << ",\n  MIN(" << sc << ") AS _min_" << i
                  << ",\n  MAX(" << sc << ") AS _max_" << i
                  << ",\n  MIN(" << q << ") AS _mintxt_" << i
                  << ",\n  MAX(" << q << ") AS _maxtxt_" << i;
        }
    }
    pass1 << "\nFROM _src";

    int64_t total_count = 0;
    try {
        auto res1 = conn.Query(pass1.str());
        if (!res1) {
            return Error::make(ErrorCode::InternalError, "列画像统计未返回结果");
        }
        if (res1->HasError()) {
            return translate_duckdb_error(res1->GetError());
        }
        auto chunk = res1->Fetch();
        if (!chunk || chunk->size() == 0) {
            return profiles;
        }

        total_count = chunk->GetValue(0, 0).GetValue<int64_t>();
        duckdb::idx_t col_cursor = 1;
        for (size_t i = 0; i < num_cols; ++i) {
            profiles[i].total_count = total_count;
            profiles[i].null_count = chunk->GetValue(col_cursor++, 0).GetValue<int64_t>();
            profiles[i].distinct_count = chunk->GetValue(col_cursor++, 0).GetValue<int64_t>();

            if (is_histogram_category(schemas[i].category)) {
                auto vmin = chunk->GetValue(col_cursor++, 0);
                auto vmax = chunk->GetValue(col_cursor++, 0);
                auto vmintxt = chunk->GetValue(col_cursor++, 0);
                auto vmaxtxt = chunk->GetValue(col_cursor++, 0);
                if (!vmin.IsNull() && !vmax.IsNull()) {
                    double lo = vmin.GetValue<double>();
                    double hi = vmax.GetValue<double>();
                    if (std::isfinite(lo) && std::isfinite(hi)) {
                        bounds[i].has_bounds = true;
                        bounds[i].min_v = lo;
                        bounds[i].max_v = hi;
                        bounds[i].min_text = format_duckdb_value(vmintxt).text;
                        bounds[i].max_text = format_duckdb_value(vmaxtxt).text;
                    }
                }
            }
        }
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }

    if (total_count == 0) {
        return profiles;
    }

    // Pass 2：组合所有需要分箱/Top-6 的列，在单次 CTE 查询中批量返回
    static constexpr int32_t kBriefBins = 16;
    static constexpr int32_t kBriefTopK = 6;

    std::vector<std::string> num_branches;
    std::vector<std::string> cat_branches;

    for (size_t i = 0; i < num_cols; ++i) {
        const int64_t non_null = total_count - profiles[i].null_count;
        if (non_null <= 0) {
            continue;
        }

        if (is_histogram_category(schemas[i].category)) {
            if (!bounds[i].has_bounds) {
                continue;
            }
            if (bounds[i].max_v <= bounds[i].min_v) {
                // 单值退化：无需额外扫描，直接生成 1 根柱
                HistogramBin bin;
                bin.label = bounds[i].min_text;
                bin.min_val = bounds[i].min_text;
                bin.max_val = bounds[i].max_text;
                bin.count = non_null;
                profiles[i].bins.push_back(std::move(bin));
                continue;
            }
            profiles[i].bins =
                init_equiwidth_bins(schemas[i].category, bounds[i].min_v, bounds[i].max_v, kBriefBins);
            const std::string sc = build_scale_expr(schemas[i]);
            const std::string lo_s = format_double_sql_literal(bounds[i].min_v);
            const std::string span_s = format_double_sql_literal(bounds[i].max_v - bounds[i].min_v);

            std::ostringstream br;
            br << "SELECT " << i << "::INTEGER AS _ci, "
               << "LEAST(" << (kBriefBins - 1) << ", GREATEST(0, CAST(FLOOR(((" << sc << ") - ("
               << lo_s << ")) * " << kBriefBins << ".0 / (" << span_s << ")) AS INTEGER))) AS _bi, "
               << "COUNT(*)::BIGINT AS _cnt "
               << "FROM _src WHERE (" << sc << ") IS NOT NULL GROUP BY 2";
            num_branches.push_back(br.str());
        } else {
            const std::string q = quote_ident(schemas[i].name);
            std::ostringstream br;
            br << "SELECT * FROM (SELECT " << i << "::INTEGER AS _ci, "
               << "CAST(" << q << " AS VARCHAR) AS _lbl, "
               << "COUNT(*)::BIGINT AS _cnt "
               << "FROM _src WHERE " << q << " IS NOT NULL "
               << "GROUP BY 2 ORDER BY 3 DESC, 2 ASC LIMIT " << kBriefTopK << ")";
            cat_branches.push_back(br.str());
        }
    }

    // 执行数值/日期 16 分箱合并查询
    if (!num_branches.empty()) {
        std::ostringstream qnum;
        qnum << "WITH _src AS (\n" << clean_sql << "\n)\n";
        for (size_t k = 0; k < num_branches.size(); ++k) {
            if (k > 0) qnum << "\nUNION ALL\n";
            qnum << num_branches[k];
        }
        try {
            auto r = conn.Query(qnum.str());
            if (!r) {
                return Error::make(ErrorCode::InternalError, "数值分箱画像未返回结果");
            }
            if (r->HasError()) {
                return translate_duckdb_error(r->GetError());
            }
            while (auto chunk = r->Fetch()) {
                for (duckdb::idx_t row = 0; row < chunk->size(); ++row) {
                    const int32_t ci = chunk->GetValue(0, row).GetValue<int32_t>();
                    const int32_t bi = chunk->GetValue(1, row).GetValue<int32_t>();
                    const int64_t cnt = chunk->GetValue(2, row).GetValue<int64_t>();
                    if (ci >= 0 && static_cast<size_t>(ci) < profiles.size() &&
                        bi >= 0 && static_cast<size_t>(bi) < profiles[static_cast<size_t>(ci)].bins.size()) {
                        profiles[static_cast<size_t>(ci)].bins[static_cast<size_t>(bi)].count = cnt;
                    }
                }
            }
        } catch (const std::exception& ex) {
            return translate_duckdb_error(ex.what());
        }
    }

    // 执行分类 Top-6 合并查询
    if (!cat_branches.empty()) {
        std::ostringstream qcat;
        qcat << "WITH _src AS (\n" << clean_sql << "\n)\n";
        for (size_t k = 0; k < cat_branches.size(); ++k) {
            if (k > 0) qcat << "\nUNION ALL\n";
            qcat << cat_branches[k];
        }
        try {
            auto r = conn.Query(qcat.str());
            if (!r) {
                return Error::make(ErrorCode::InternalError, "分类分布画像未返回结果");
            }
            if (r->HasError()) {
                return translate_duckdb_error(r->GetError());
            }
            while (auto chunk = r->Fetch()) {
                for (duckdb::idx_t row = 0; row < chunk->size(); ++row) {
                    const int32_t ci = chunk->GetValue(0, row).GetValue<int32_t>();
                    const std::string lbl = format_duckdb_value(chunk->GetValue(1, row)).text;
                    const int64_t cnt = chunk->GetValue(2, row).GetValue<int64_t>();
                    if (ci >= 0 && static_cast<size_t>(ci) < profiles.size()) {
                        HistogramBin bin;
                        bin.label = lbl;
                        bin.min_val = lbl;
                        bin.max_val = lbl;
                        bin.count = cnt;
                        profiles[static_cast<size_t>(ci)].bins.push_back(std::move(bin));
                    }
                }
            }
        } catch (const std::exception& ex) {
            return translate_duckdb_error(ex.what());
        }
    }

    return profiles;
}

Result<ColumnFullProfile> profile_column_full_on_connection(
    duckdb::Connection& conn, std::string_view sql, std::string_view column_name, int32_t top_n) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：查询 SQL 不能为空");
    }
    if (column_name.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：列名不能为空");
    }

    AURRY_TRY(schemas, describe_sql_on_connection(conn, clean_sql));
    const ColumnSchema* target = nullptr;
    for (const auto& s : schemas) {
        if (s.name == column_name) {
            target = &s;
            break;
        }
    }
    if (!target) {
        for (const auto& s : schemas) {
            if (equals_ci(s.name, column_name)) {
                target = &s;
                break;
            }
        }
    }
    if (!target) {
        return Error::make(ErrorCode::NotFound, "未找到指定列：" + std::string(column_name));
    }

    ColumnFullProfile profile;
    profile.column_name = target->name;
    profile.duckdb_type = target->duckdb_type;
    profile.category = target->category;

    const std::string q = quote_ident(target->name);
    const bool is_num = is_numeric_category(target->category);
    const bool is_text = (target->category == LogicalCategory::Text);
    const bool is_hist = is_histogram_category(target->category);
    const bool is_unsigned = is_unsigned_duckdb_type(target->duckdb_type);
    const std::string sc = is_hist ? build_scale_expr(*target) : std::string{};

    // 1. 完整统计指标查询（单次全量扫描）
    std::ostringstream stats_sql;
    stats_sql << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT\n"
              << "  COUNT(*)::BIGINT AS total_cnt,\n"
              << "  COUNT(" << q << ")::BIGINT AS non_null_cnt,\n"
              << "  COUNT(*) FILTER (WHERE " << q << " IS NULL)::BIGINT AS null_cnt,\n";

    if (is_text) {
        stats_sql << "  COUNT(*) FILTER (WHERE " << q << " IS NOT NULL AND TRIM(CAST(" << q
                  << " AS VARCHAR)) = '')::BIGINT AS blank_cnt,\n";
    } else {
        stats_sql << "  0::BIGINT AS blank_cnt,\n";
    }

    if (is_num) {
        stats_sql << "  COUNT(*) FILTER (WHERE " << q << " = 0)::BIGINT AS zero_cnt,\n";
        if (is_unsigned) {
            stats_sql << "  0::BIGINT AS neg_cnt,\n";
        } else {
            stats_sql << "  COUNT(*) FILTER (WHERE " << q << " < 0)::BIGINT AS neg_cnt,\n";
        }
    } else {
        stats_sql << "  0::BIGINT AS zero_cnt,\n"
                  << "  0::BIGINT AS neg_cnt,\n";
    }

    stats_sql << "  COUNT(DISTINCT " << q << ")::BIGINT AS distinct_cnt,\n"
              << "  MIN(" << q << ") AS min_v,\n"
              << "  MAX(" << q << ") AS max_v";

    if (is_num) {
        stats_sql << ",\n"
                  << "  AVG(" << sc << ") AS mean_v,\n"
                  << "  STDDEV_SAMP(" << sc << ") AS std_v,\n"
                  << "  QUANTILE_CONT(" << sc << ", 0.05) AS p05_v,\n"
                  << "  QUANTILE_CONT(" << sc << ", 0.25) AS p25_v,\n"
                  << "  QUANTILE_CONT(" << sc << ", 0.50) AS p50_v,\n"
                  << "  QUANTILE_CONT(" << sc << ", 0.75) AS p75_v,\n"
                  << "  QUANTILE_CONT(" << sc << ", 0.95) AS p95_v,\n"
                  << "  MIN(" << sc << ") AS sc_min,\n"
                  << "  MAX(" << sc << ") AS sc_max,\n"
                  << "  COUNT(" << sc << ")::BIGINT AS finite_cnt";
    } else if (is_hist) {
        stats_sql << ",\n"
                  << "  MIN(" << sc << ") AS sc_min,\n"
                  << "  MAX(" << sc << ") AS sc_max";
    }
    stats_sql << "\nFROM _src";

    bool has_scale_bounds = false;
    double scale_min = 0.0;
    double scale_max = 0.0;

    try {
        auto r = conn.Query(stats_sql.str());
        if (!r) {
            return Error::make(ErrorCode::InternalError, "列画像统计未返回结果");
        }
        if (r->HasError()) {
            return translate_duckdb_error(r->GetError());
        }
        auto chunk = r->Fetch();
        if (!chunk || chunk->size() == 0) {
            return profile;
        }

        profile.total_count = chunk->GetValue(0, 0).GetValue<int64_t>();
        profile.non_null_count = chunk->GetValue(1, 0).GetValue<int64_t>();
        profile.null_count = chunk->GetValue(2, 0).GetValue<int64_t>();
        profile.blank_count = chunk->GetValue(3, 0).GetValue<int64_t>();
        profile.zero_count = chunk->GetValue(4, 0).GetValue<int64_t>();
        profile.negative_count = chunk->GetValue(5, 0).GetValue<int64_t>();
        profile.distinct_count = chunk->GetValue(6, 0).GetValue<int64_t>();

        auto vmin = chunk->GetValue(7, 0);
        auto vmax = chunk->GetValue(8, 0);
        if (!vmin.IsNull()) profile.min_text = format_duckdb_value(vmin).text;
        if (!vmax.IsNull()) profile.max_text = format_duckdb_value(vmax).text;

        auto read_opt_double = [&chunk](duckdb::idx_t c) -> std::optional<double> {
            auto v = chunk->GetValue(c, 0);
            if (v.IsNull()) return std::nullopt;
            double d = v.GetValue<double>();
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        };

        if (is_num) {
            profile.mean = read_opt_double(9);
            profile.stddev = read_opt_double(10);
            profile.p05 = read_opt_double(11);
            profile.p25 = read_opt_double(12);
            profile.median = read_opt_double(13);
            profile.p75 = read_opt_double(14);
            profile.p95 = read_opt_double(15);
            auto sc_lo = read_opt_double(16);
            auto sc_hi = read_opt_double(17);
            const int64_t finite_cnt = chunk->GetValue(18, 0).GetValue<int64_t>();
            if (finite_cnt == 1 && !profile.stddev.has_value()) {
                profile.stddev = 0.0;
            }
            if (sc_lo.has_value() && sc_hi.has_value()) {
                has_scale_bounds = true;
                scale_min = *sc_lo;
                scale_max = *sc_hi;
            }
        } else if (is_hist) {
            auto sc_lo = read_opt_double(9);
            auto sc_hi = read_opt_double(10);
            if (sc_lo.has_value() && sc_hi.has_value()) {
                has_scale_bounds = true;
                scale_min = *sc_lo;
                scale_max = *sc_hi;
            }
        }
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }

    if (profile.total_count == 0) {
        return profile;
    }

    // 2. 20 分箱直方图（适用于数值/日期/时间戳列）
    static constexpr int32_t kFullBins = 20;
    if (is_hist && has_scale_bounds && profile.non_null_count > 0) {
        if (scale_max <= scale_min) {
            HistogramBin single;
            single.label = profile.min_text;
            single.min_val = profile.min_text;
            single.max_val = profile.max_text;
            single.count = profile.non_null_count;
            profile.histogram.push_back(std::move(single));
        } else {
            profile.histogram =
                init_equiwidth_bins(target->category, scale_min, scale_max, kFullBins);
            const std::string lo_s = format_double_sql_literal(scale_min);
            const std::string span_s = format_double_sql_literal(scale_max - scale_min);
            std::ostringstream hsql;
            hsql << "WITH _src AS (\n" << clean_sql << "\n)\n"
                 << "SELECT LEAST(" << (kFullBins - 1) << ", GREATEST(0, CAST(FLOOR(((" << sc
                 << ") - (" << lo_s << ")) * " << kFullBins << ".0 / (" << span_s
                 << ")) AS INTEGER))) AS _bi, COUNT(*)::BIGINT AS _cnt\n"
                 << "FROM _src WHERE (" << sc << ") IS NOT NULL GROUP BY 1 ORDER BY 1";
            try {
                auto hr = conn.Query(hsql.str());
                if (!hr) {
                    return Error::make(ErrorCode::InternalError, "直方图分箱未返回结果");
                }
                if (hr->HasError()) {
                    return translate_duckdb_error(hr->GetError());
                }
                while (auto chunk = hr->Fetch()) {
                    for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                        const int32_t bi = chunk->GetValue(0, r).GetValue<int32_t>();
                        const int64_t cnt = chunk->GetValue(1, r).GetValue<int64_t>();
                        if (bi >= 0 && static_cast<size_t>(bi) < profile.histogram.size()) {
                            profile.histogram[static_cast<size_t>(bi)].count = cnt;
                        }
                    }
                }
            } catch (const std::exception& ex) {
                return translate_duckdb_error(ex.what());
            }
        }
    }

    // 3. Top-N 高频值（含 NULL，带精确占比）
    const int32_t effective_top_n = std::max(1, top_n);
    std::ostringstream top_sql;
    top_sql << "WITH _src AS (\n" << clean_sql << "\n)\n"
            << "SELECT " << q << " AS _val, COUNT(*)::BIGINT AS _cnt\n"
            << "FROM _src GROUP BY 1 ORDER BY 2 DESC, 1 ASC NULLS LAST LIMIT "
            << effective_top_n;

    try {
        auto tr = conn.Query(top_sql.str());
        if (!tr) {
            return Error::make(ErrorCode::InternalError, "高频值统计未返回结果");
        }
        if (tr->HasError()) {
            return translate_duckdb_error(tr->GetError());
        }
        while (auto chunk = tr->Fetch()) {
            for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                auto val = chunk->GetValue(0, r);
                const int64_t cnt = chunk->GetValue(1, r).GetValue<int64_t>();
                TopValueEntry entry;
                if (val.IsNull()) {
                    entry.is_null = true;
                    entry.value_text.clear();
                } else {
                    entry.is_null = false;
                    entry.value_text = format_duckdb_value(val).text;
                }
                entry.count = cnt;
                entry.ratio = static_cast<double>(cnt) / static_cast<double>(profile.total_count);
                profile.top_values.push_back(std::move(entry));
            }
        }
    } catch (const std::exception& ex) {
        return translate_duckdb_error(ex.what());
    }

    return profile;
}

} // namespace aurry::engine_internal
