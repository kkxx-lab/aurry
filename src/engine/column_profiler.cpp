#include "engine/column_profiler.hpp"

#include "core/sql_utils.hpp"
#include "engine/query_executor.hpp"
#include "engine/type_formatter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <sstream>
#include <string>
#include <unordered_set>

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

bool slot_cancelled(const std::shared_ptr<CancelSlot>& slot) noexcept {
    return slot && slot->is_cancelled();
}

static constexpr int64_t kSketchRowThreshold = 500000;
static constexpr int64_t kHighCardThreshold = 10000;

struct SimpleRelationRef {
    std::string catalog; // 可选，如 "__aurry_memo"
    std::string table;
};

std::string_view ltrim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    return s;
}

bool consume_word_ci(std::string_view& s, std::string_view word) noexcept {
    s = ltrim_sv(s);
    if (s.size() < word.size()) return false;
    for (size_t i = 0; i < word.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(word[i]))) {
            return false;
        }
    }
    if (s.size() > word.size() &&
        (std::isalnum(static_cast<unsigned char>(s[word.size()])) || s[word.size()] == '_')) {
        return false;
    }
    s.remove_prefix(word.size());
    return true;
}

bool parse_sql_ident_token(std::string_view& s, std::string& out) {
    s = ltrim_sv(s);
    if (s.empty()) return false;
    out.clear();
    if (s.front() == '"') {
        s.remove_prefix(1);
        while (!s.empty()) {
            if (s.front() == '"') {
                s.remove_prefix(1);
                if (!s.empty() && s.front() == '"') {
                    out.push_back('"');
                    s.remove_prefix(1);
                    continue;
                }
                return !out.empty();
            }
            out.push_back(s.front());
            s.remove_prefix(1);
        }
        return false;
    }
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isalnum(c) || c == '_' || c >= 0x80) {
            ++i;
        } else {
            break;
        }
    }
    if (i == 0) return false;
    out.assign(s.substr(0, i));
    s.remove_prefix(i);
    return true;
}

// 检测是否为简单单表全选查询（SELECT * FROM tbl 或 SELECT * FROM "__aurry_memo"."m_..."）
std::optional<SimpleRelationRef> detect_simple_table_query(std::string_view clean_sql) {
    std::string_view s = clean_sql;
    if (!consume_word_ci(s, "SELECT")) return std::nullopt;
    s = ltrim_sv(s);
    if (s.empty() || s.front() != '*') return std::nullopt;
    s.remove_prefix(1);
    if (!consume_word_ci(s, "FROM")) return std::nullopt;

    std::string first_ident;
    if (!parse_sql_ident_token(s, first_ident)) return std::nullopt;

    SimpleRelationRef ref;
    s = ltrim_sv(s);
    if (!s.empty() && s.front() == '.') {
        s.remove_prefix(1);
        std::string second_ident;
        if (!parse_sql_ident_token(s, second_ident)) return std::nullopt;
        ref.catalog = std::move(first_ident);
        ref.table = std::move(second_ident);
    } else {
        ref.table = std::move(first_ident);
    }

    s = ltrim_sv(s);
    if (!s.empty()) return std::nullopt; // 含 WHERE/JOIN/LIMIT/ALIAS 等，非纯基表
    return ref;
}

// 若查询为纯基表（或 __aurry_memo 物化表），以 O(1) 元数据级速度获取精确行数并标记 is_base_table
std::optional<int64_t> try_fast_table_row_count(duckdb::Connection& conn,
                                                std::string_view clean_sql,
                                                bool& is_base_table) {
    is_base_table = false;
    auto ref = detect_simple_table_query(clean_sql);
    if (!ref.has_value()) {
        return std::nullopt;
    }
    try {
        std::string check_sql;
        if (ref->catalog.empty()) {
            check_sql =
                "SELECT 1 FROM duckdb_tables() "
                "WHERE database_name = current_database() AND NOT internal AND NOT temporary "
                "AND table_name = " + quote_literal(ref->table) + " LIMIT 1;";
        } else {
            check_sql =
                "SELECT 1 FROM duckdb_tables() "
                "WHERE database_name = " + quote_literal(ref->catalog) +
                " AND table_name = " + quote_literal(ref->table) + " LIMIT 1;";
        }
        auto chk = conn.Query(check_sql);
        if (!chk || chk->HasError()) {
            return std::nullopt;
        }
        auto ch = chk->Fetch();
        if (!ch || ch->size() == 0) {
            return std::nullopt; // 可能是 VIEW 而非基表
        }
        is_base_table = true;

        std::string qref = ref->catalog.empty()
                               ? quote_ident(ref->table)
                               : (quote_ident(ref->catalog) + "." + quote_ident(ref->table));
        auto cnt_res = conn.Query("SELECT COUNT(*)::BIGINT FROM " + qref + ";");
        if (cnt_res && !cnt_res->HasError()) {
            if (auto cch = cnt_res->Fetch(); cch && cch->size() > 0 && !cch->GetValue(0, 0).IsNull()) {
                return cch->GetValue(0, 0).GetValue<int64_t>();
            }
        }
    } catch (...) {
    }
    return std::nullopt;
}

void populate_histogram_from_map(const duckdb::Value& map_val, std::vector<HistogramBin>& bins) {
    if (map_val.IsNull() || bins.empty() ||
        map_val.type().id() != duckdb::LogicalTypeId::MAP) {
        return;
    }
    const auto& entries = duckdb::MapValue::GetChildren(map_val);
    for (size_t idx = 0; idx < entries.size(); ++idx) {
        if (entries[idx].IsNull() ||
            entries[idx].type().id() != duckdb::LogicalTypeId::STRUCT) {
            continue;
        }
        const auto& kv = duckdb::StructValue::GetChildren(entries[idx]);
        if (kv.size() < 2 || kv[1].IsNull()) continue;
        const int64_t cnt = static_cast<int64_t>(kv[1].GetValue<uint64_t>());
        const size_t target_bin = std::min(idx, bins.size() - 1);
        bins[target_bin].count += cnt;
    }
}

struct BriefScaleBounds {
    bool has_bounds = false;
    double min_v = 0.0;
    double max_v = 0.0;
    std::string min_text;
    std::string max_text;
};

// 执行单批列的直方图 (单扫原生 HISTOGRAM + equi_width_bins) / 分类 Top-6 (支持高基数 APPROX_TOP_K)
Result<void> fill_brief_bins_batch(
    duckdb::Connection& conn,
    const std::string& clean_sql,
    const std::vector<ColumnSchema>& schemas,
    const std::vector<BriefScaleBounds>& bounds,
    const std::vector<size_t>& col_indices,
    int64_t total_count,
    bool is_base_table,
    std::vector<ColumnBriefProfile>& profiles,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    if (total_count == 0 || col_indices.empty()) {
        return Result<void>::ok();
    }

    static constexpr int32_t kBriefBins = 16;
    static constexpr int32_t kBriefTopK = 6;
    const bool use_sketch = (total_count >= kSketchRowThreshold);

    std::vector<size_t> hist_col_indices;
    std::vector<std::string> cat_branches;
    std::vector<size_t> high_card_cat_indices;

    for (size_t i : col_indices) {
        if (i >= schemas.size()) continue;
        const int64_t non_null = total_count - profiles[i].null_count;
        if (non_null <= 0) {
            continue;
        }

        if (is_histogram_category(schemas[i].category)) {
            if (!bounds[i].has_bounds) {
                continue;
            }
            const double span = bounds[i].max_v - bounds[i].min_v;
            if (!(bounds[i].max_v > bounds[i].min_v) || !std::isfinite(span) ||
                (span / static_cast<double>(kBriefBins)) <= 0.0) {
                HistogramBin bin;
                bin.label = bounds[i].min_text;
                bin.min_val = bounds[i].min_text;
                bin.max_val = bounds[i].max_text;
                bin.count = non_null;
                profiles[i].bins.clear();
                profiles[i].bins.push_back(std::move(bin));
                continue;
            }
            profiles[i].bins =
                init_equiwidth_bins(schemas[i].category, bounds[i].min_v, bounds[i].max_v, kBriefBins);
            hist_col_indices.push_back(i);
        } else if (use_sketch && profiles[i].distinct_count > kHighCardThreshold) {
            high_card_cat_indices.push_back(i);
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

    // 1. 数值/日期/时间戳列：所有列在 ONE SINGLE SCAN 内通过 DuckDB 原生 HISTOGRAM(sc, equi_width_bins(...)) 完成！
    if (!hist_col_indices.empty()) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        std::ostringstream qnum;
        qnum << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT ";
        for (size_t k = 0; k < hist_col_indices.size(); ++k) {
            const size_t ci = hist_col_indices[k];
            if (k > 0) qnum << ",\n  ";
            const std::string sc = build_scale_expr(schemas[ci]);
            const std::string lo_s = format_double_sql_literal(bounds[ci].min_v);
            const std::string hi_s = format_double_sql_literal(bounds[ci].max_v);
            qnum << "HISTOGRAM(" << sc << ", equi_width_bins((" << lo_s << ")::DOUBLE, ("
                 << hi_s << ")::DOUBLE, " << kBriefBins << ", false)) AS _h_" << k;
        }
        qnum << "\nFROM _src";

        try {
            auto r = conn.Query(qnum.str());
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!r) {
                return Error::make(ErrorCode::InternalError, "数值分箱画像未返回结果");
            }
            if (r->HasError()) {
                return translate_duckdb_error(r->GetErrorObject());
            }
            if (auto chunk = r->Fetch(); chunk && chunk->size() > 0) {
                for (size_t k = 0; k < hist_col_indices.size(); ++k) {
                    const size_t ci = hist_col_indices[k];
                    populate_histogram_from_map(
                        chunk->GetValue(static_cast<duckdb::idx_t>(k), 0), profiles[ci].bins);
                }
            }
        } catch (const std::exception& ex) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            return translate_duckdb_error(ex.what());
        }
    }

    // 2. 低基数/中小表分类列：多分支复杂 CTE 自动使用 WITH _src AS MATERIALIZED 仅执行上游一次
    if (!cat_branches.empty()) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        std::ostringstream qcat;
        const bool materialize_cte = (!is_base_table && cat_branches.size() > 1);
        qcat << "WITH _src AS " << (materialize_cte ? "MATERIALIZED " : "")
             << "(\n" << clean_sql << "\n)\n";
        for (size_t k = 0; k < cat_branches.size(); ++k) {
            if (k > 0) qcat << "\nUNION ALL\n";
            qcat << cat_branches[k];
        }
        try {
            auto r = conn.Query(qcat.str());
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!r) {
                return Error::make(ErrorCode::InternalError, "分类分布画像未返回结果");
            }
            if (r->HasError()) {
                return translate_duckdb_error(r->GetErrorObject());
            }
            while (auto chunk = r->Fetch()) {
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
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
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            return translate_duckdb_error(ex.what());
        }
    }

    // 3. >=500K 行且高基数 (>10K) 分类列：单扫 APPROX_TOP_K 重击者 + 一次轻量过滤精确计数（避免巨型字符串哈希表）
    if (!high_card_cat_indices.empty()) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        std::ostringstream qtopk;
        qtopk << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT ";
        for (size_t k = 0; k < high_card_cat_indices.size(); ++k) {
            const size_t ci = high_card_cat_indices[k];
            if (k > 0) qtopk << ", ";
            qtopk << "APPROX_TOP_K(CAST(" << quote_ident(schemas[ci].name) << " AS VARCHAR), "
                  << kBriefTopK << ") AS _tk_" << k;
        }
        qtopk << "\nFROM _src";

        struct CandidateRef {
            size_t col_idx;
            std::string label;
        };
        std::vector<CandidateRef> candidates;
        try {
            auto r = conn.Query(qtopk.str());
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!r) {
                return Error::make(ErrorCode::InternalError, "高基数高频值草图未返回结果");
            }
            if (r->HasError()) {
                return translate_duckdb_error(r->GetErrorObject());
            }
            if (auto chunk = r->Fetch(); chunk && chunk->size() > 0) {
                for (size_t k = 0; k < high_card_cat_indices.size(); ++k) {
                    const size_t ci = high_card_cat_indices[k];
                    profiles[ci].is_approximate = true;
                    auto lv = chunk->GetValue(static_cast<duckdb::idx_t>(k), 0);
                    if (lv.IsNull() || lv.type().id() != duckdb::LogicalTypeId::LIST) continue;
                    std::unordered_set<std::string> seen_lbl;
                    for (const auto& item : duckdb::ListValue::GetChildren(lv)) {
                        if (item.IsNull()) continue;
                        std::string lbl = format_duckdb_value(item).text;
                        if (seen_lbl.insert(lbl).second) {
                            candidates.push_back(CandidateRef{ci, std::move(lbl)});
                        }
                    }
                }
            }
        } catch (const std::exception& ex) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            return translate_duckdb_error(ex.what());
        }

        if (!candidates.empty()) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            std::ostringstream qcnt;
            qcnt << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT ";
            for (size_t j = 0; j < candidates.size(); ++j) {
                if (j > 0) qcnt << ",\n  ";
                const std::string q = quote_ident(schemas[candidates[j].col_idx].name);
                qcnt << "COUNT(*) FILTER (WHERE CAST(" << q << " AS VARCHAR) = "
                     << quote_literal(candidates[j].label) << ")::BIGINT AS _c_" << j;
            }
            qcnt << "\nFROM _src";
            try {
                auto cr = conn.Query(qcnt.str());
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (cr && !cr->HasError()) {
                    if (auto chunk = cr->Fetch(); chunk && chunk->size() > 0) {
                        for (size_t j = 0; j < candidates.size(); ++j) {
                            const int64_t cnt =
                                chunk->GetValue(static_cast<duckdb::idx_t>(j), 0).GetValue<int64_t>();
                            if (cnt <= 0) continue;
                            HistogramBin bin;
                            bin.label = candidates[j].label;
                            bin.min_val = candidates[j].label;
                            bin.max_val = candidates[j].label;
                            bin.count = cnt;
                            profiles[candidates[j].col_idx].bins.push_back(std::move(bin));
                        }
                    }
                }
                for (size_t ci : high_card_cat_indices) {
                    auto& bvec = profiles[ci].bins;
                    std::sort(bvec.begin(), bvec.end(), [](const HistogramBin& a, const HistogramBin& b) {
                        if (a.count != b.count) return a.count > b.count;
                        return a.label < b.label;
                    });
                }
            } catch (const std::exception& ex) {
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                return translate_duckdb_error(ex.what());
            }
        }
    }

    return Result<void>::ok();
}

} // namespace

Result<std::vector<ColumnSchema>> describe_sql_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "查询 SQL 不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    // 1. DuckDB 2.0.1 零执行快速路径：ClientContext::BindStatement()（跳过优化器与物理执行计划）
    try {
        auto stmts = conn.ExtractStatements(clean_sql, /*apply_invalidation_policy=*/false);
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (stmts.size() == 1 && stmts[0] &&
            stmts[0]->type == duckdb::StatementType::SELECT_STATEMENT &&
            conn.context) {
            auto sig = conn.context->BindStatement(std::move(stmts[0]));
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!sig.metadata_deferred && !sig.names.empty()) {
                std::vector<ColumnSchema> cols;
                const size_t n = std::min(sig.names.size(), sig.types.size());
                cols.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    cols.push_back(make_column_schema(sig.names[i].GetIdentifierName(), sig.types[i]));
                }
                return cols;
            }
        }
    } catch (...) {
        // 语法/绑定错误或延迟展开语句交由下方标准路径处理，确保完整 ErrorData 与兼容回退
    }

    try {
        std::string wrap = "SELECT * FROM (\n" + clean_sql + "\n) AS _aurry_desc LIMIT 0";
        auto res = conn.Query(wrap);
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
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
            return translate_duckdb_error(res->GetErrorObject());
        }
        if (prep && prep->HasError()) {
            return translate_duckdb_error(prep->GetErrorObject());
        }
        return Error::make(ErrorCode::SqlError, "无法解析 SQL 输出列结构");
    } catch (const std::exception& ex) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }
}

Result<std::vector<ColumnBriefProfile>> profile_columns_brief_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int32_t max_columns,
    const std::shared_ptr<CancelSlot>& cancel_slot,
    const std::vector<int32_t>& subset_indices) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：查询 SQL 不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    AURRY_TRY(all_schemas, describe_sql_on_connection(conn, clean_sql, cancel_slot));
    if (all_schemas.empty()) {
        return std::vector<ColumnBriefProfile>{};
    }
    if (max_columns > 0 && static_cast<int32_t>(all_schemas.size()) > max_columns) {
        all_schemas.resize(static_cast<size_t>(max_columns));
    }

    std::vector<ColumnSchema> schemas;
    if (!subset_indices.empty()) {
        std::unordered_set<size_t> seen;
        schemas.reserve(subset_indices.size());
        for (int32_t raw_idx : subset_indices) {
            if (raw_idx < 0 || static_cast<size_t>(raw_idx) >= all_schemas.size()) continue;
            const size_t idx = static_cast<size_t>(raw_idx);
            if (seen.insert(idx).second) {
                schemas.push_back(all_schemas[idx]);
            }
        }
        if (schemas.empty()) {
            return std::vector<ColumnBriefProfile>{};
        }
    } else {
        schemas = std::move(all_schemas);
    }

    const size_t num_cols = schemas.size();
    std::vector<ColumnBriefProfile> profiles(num_cols);
    for (size_t i = 0; i < num_cols; ++i) {
        profiles[i].column_name = schemas[i].name;
        profiles[i].category = schemas[i].category;
    }

    std::vector<BriefScaleBounds> bounds(num_cols);

    bool is_base_table = false;
    const auto fast_rows = try_fast_table_row_count(conn, clean_sql, is_base_table);
    const bool use_sketch_pass1 =
        (fast_rows.has_value() && *fast_rows >= kSketchRowThreshold);

    // Pass 1：单次聚合扫描目标列的总数、空值数、去重数（>=500K 自动切 HLL 草图）及数值/日期范围
    std::ostringstream pass1;
    pass1 << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT COUNT(*)::BIGINT AS _total";
    for (size_t i = 0; i < num_cols; ++i) {
        const std::string q = quote_ident(schemas[i].name);
        pass1 << ",\n  COUNT(*) FILTER (WHERE " << q << " IS NULL)::BIGINT AS _null_" << i;
        if (use_sketch_pass1) {
            pass1 << ",\n  APPROX_COUNT_DISTINCT(" << q << ")::BIGINT AS _dist_" << i;
        } else {
            pass1 << ",\n  COUNT(DISTINCT " << q << ")::BIGINT AS _dist_" << i;
        }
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (!res1) {
            return Error::make(ErrorCode::InternalError, "列画像统计未返回结果");
        }
        if (res1->HasError()) {
            return translate_duckdb_error(res1->GetErrorObject());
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
            profiles[i].is_approximate = use_sketch_pass1;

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
                        profiles[i].min_num = lo;
                        profiles[i].max_num = hi;
                    }
                }
            }
        }
    } catch (const std::exception& ex) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }

    if (total_count == 0) {
        return profiles;
    }

    // Pass 2：按最多 8 列一批执行单扫 HISTOGRAM / 分类 Top-6 查询
    static constexpr size_t kBatchSize = 8;
    for (size_t offset = 0; offset < num_cols; offset += kBatchSize) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        std::vector<size_t> batch;
        batch.reserve(std::min(kBatchSize, num_cols - offset));
        for (size_t j = offset; j < std::min(num_cols, offset + kBatchSize); ++j) {
            batch.push_back(j);
        }
        AURRY_TRY_VOID(fill_brief_bins_batch(
            conn, clean_sql, schemas, bounds, batch, total_count, is_base_table, profiles, cancel_slot));
    }

    return profiles;
}

Result<void> profile_columns_brief_stream_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::vector<int32_t>& priority_columns,
    int32_t max_columns,
    const std::shared_ptr<CancelSlot>& cancel_slot,
    const std::function<void(std::vector<ColumnBriefProfile>, bool is_final)>& on_batch) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：查询 SQL 不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    AURRY_TRY(schemas, describe_sql_on_connection(conn, clean_sql, cancel_slot));
    if (schemas.empty()) {
        if (on_batch) on_batch({}, true);
        return Result<void>::ok();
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

    std::vector<BriefScaleBounds> bounds(num_cols);

    bool is_base_table = false;
    const auto fast_rows = try_fast_table_row_count(conn, clean_sql, is_base_table);
    const bool use_sketch_pass1 =
        (fast_rows.has_value() && *fast_rows >= kSketchRowThreshold);

    // Stage 1：单次聚合扫描全列计数、空值、去重（>=500K 自动切 HLL）与全局 min_num/max_num
    std::ostringstream pass1;
    pass1 << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT COUNT(*)::BIGINT AS _total";
    for (size_t i = 0; i < num_cols; ++i) {
        const std::string q = quote_ident(schemas[i].name);
        pass1 << ",\n  COUNT(*) FILTER (WHERE " << q << " IS NULL)::BIGINT AS _null_" << i;
        if (use_sketch_pass1) {
            pass1 << ",\n  APPROX_COUNT_DISTINCT(" << q << ")::BIGINT AS _dist_" << i;
        } else {
            pass1 << ",\n  COUNT(DISTINCT " << q << ")::BIGINT AS _dist_" << i;
        }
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (!res1) {
            return Error::make(ErrorCode::InternalError, "列画像统计未返回结果");
        }
        if (res1->HasError()) {
            return translate_duckdb_error(res1->GetErrorObject());
        }
        auto chunk = res1->Fetch();
        if (!chunk || chunk->size() == 0) {
            if (on_batch) on_batch(profiles, true);
            return Result<void>::ok();
        }

        total_count = chunk->GetValue(0, 0).GetValue<int64_t>();
        duckdb::idx_t col_cursor = 1;
        for (size_t i = 0; i < num_cols; ++i) {
            profiles[i].total_count = total_count;
            profiles[i].null_count = chunk->GetValue(col_cursor++, 0).GetValue<int64_t>();
            profiles[i].distinct_count = chunk->GetValue(col_cursor++, 0).GetValue<int64_t>();
            profiles[i].is_approximate = use_sketch_pass1;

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
                        profiles[i].min_num = lo;
                        profiles[i].max_num = hi;
                    }
                }
            }
        }
    } catch (const std::exception& ex) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }

    if (total_count == 0) {
        if (on_batch) on_batch(profiles, true);
        return Result<void>::ok();
    }

    // 立即流式回调 Stage 1（空值、去重、全局 min_num/max_num 即刻生效，校准 2.5px 微条）
    if (on_batch) {
        on_batch(profiles, false);
    }

    // 构造视口优先列顺序：priority_columns 优先，其余列依次追加
    std::vector<size_t> ordered;
    ordered.reserve(num_cols);
    std::vector<bool> queued(num_cols, false);
    for (int32_t idx : priority_columns) {
        if (idx >= 0 && static_cast<size_t>(idx) < num_cols && !queued[static_cast<size_t>(idx)]) {
            queued[static_cast<size_t>(idx)] = true;
            ordered.push_back(static_cast<size_t>(idx));
        }
    }
    for (size_t i = 0; i < num_cols; ++i) {
        if (!queued[i]) {
            ordered.push_back(i);
        }
    }

    // Stage 2：每批 <= 8 列计算直方图/Top-6 并逐批回传
    static constexpr size_t kBatchSize = 8;
    for (size_t offset = 0; offset < ordered.size(); offset += kBatchSize) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        const size_t end = std::min(ordered.size(), offset + kBatchSize);
        std::vector<size_t> batch(ordered.begin() + static_cast<ptrdiff_t>(offset),
                                  ordered.begin() + static_cast<ptrdiff_t>(end));
        AURRY_TRY_VOID(fill_brief_bins_batch(
            conn, clean_sql, schemas, bounds, batch, total_count, is_base_table, profiles, cancel_slot));
        if (on_batch) {
            std::vector<ColumnBriefProfile> delta;
            delta.reserve(batch.size());
            for (size_t ci : batch) {
                delta.push_back(profiles[ci]);
            }
            on_batch(std::move(delta), end >= ordered.size());
        }
    }

    return Result<void>::ok();
}

Result<ColumnFullProfile> profile_column_full_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    std::string_view column_name,
    int32_t top_n,
    const std::shared_ptr<CancelSlot>& cancel_slot) {
    const std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：查询 SQL 不能为空");
    }
    if (column_name.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "列画像分析失败：列名不能为空");
    }

    ConnectionCancelGuard guard(cancel_slot, &conn);
    if (!guard.armed()) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }

    AURRY_TRY(schemas, describe_sql_on_connection(conn, clean_sql, cancel_slot));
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

    bool is_base_table = false;
    const auto fast_rows = try_fast_table_row_count(conn, clean_sql, is_base_table);
    const bool use_sketch = (fast_rows.has_value() && *fast_rows >= kSketchRowThreshold);
    profile.is_approximate = use_sketch;

    // 1. 完整统计指标查询（单次全量扫描：始终使用单遍数组分位数，>=500K 自动切 HLL + T-Digest）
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

    if (use_sketch) {
        stats_sql << "  APPROX_COUNT_DISTINCT(" << q << ")::BIGINT AS distinct_cnt,\n";
    } else {
        stats_sql << "  COUNT(DISTINCT " << q << ")::BIGINT AS distinct_cnt,\n";
    }
    stats_sql << "  MIN(" << q << ") AS min_v,\n"
              << "  MAX(" << q << ") AS max_v";

    if (is_num) {
        const char* quant_fn = use_sketch ? "APPROX_QUANTILE" : "QUANTILE_CONT";
        stats_sql << ",\n"
                  << "  AVG(" << sc << ") AS mean_v,\n"
                  << "  STDDEV_SAMP(" << sc << ") AS std_v,\n"
                  << "  " << quant_fn << "(" << sc << ", [0.05, 0.25, 0.50, 0.75, 0.95]) AS _qs,\n"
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (!r) {
            return Error::make(ErrorCode::InternalError, "列画像统计未返回结果");
        }
        if (r->HasError()) {
            return translate_duckdb_error(r->GetErrorObject());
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

            auto qs_val = chunk->GetValue(11, 0);
            if (!qs_val.IsNull() && qs_val.type().id() == duckdb::LogicalTypeId::LIST) {
                const auto& elems = duckdb::ListValue::GetChildren(qs_val);
                auto read_elem = [&elems](size_t idx) -> std::optional<double> {
                    if (idx >= elems.size() || elems[idx].IsNull()) return std::nullopt;
                    double d = elems[idx].GetValue<double>();
                    return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
                };
                profile.p05 = read_elem(0);
                profile.p25 = read_elem(1);
                profile.median = read_elem(2);
                profile.p75 = read_elem(3);
                profile.p95 = read_elem(4);
            }

            auto sc_lo = read_opt_double(12);
            auto sc_hi = read_opt_double(13);
            const int64_t finite_cnt = chunk->GetValue(14, 0).GetValue<int64_t>();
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }

    if (profile.total_count == 0) {
        return profile;
    }

    // 2. 20 分箱直方图（DuckDB 原生单扫 HISTOGRAM + equi_width_bins）
    static constexpr int32_t kFullBins = 20;
    if (is_hist && has_scale_bounds && profile.non_null_count > 0) {
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        const double span = scale_max - scale_min;
        if (!(scale_max > scale_min) || !std::isfinite(span) ||
            (span / static_cast<double>(kFullBins)) <= 0.0) {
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
            const std::string hi_s = format_double_sql_literal(scale_max);
            std::ostringstream hsql;
            hsql << "WITH _src AS (\n" << clean_sql << "\n)\n"
                 << "SELECT HISTOGRAM(" << sc << ", equi_width_bins((" << lo_s << ")::DOUBLE, ("
                 << hi_s << ")::DOUBLE, " << kFullBins << ", false)) AS _h\n"
                 << "FROM _src";
            try {
                auto hr = conn.Query(hsql.str());
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (!hr) {
                    return Error::make(ErrorCode::InternalError, "直方图分箱未返回结果");
                }
                if (hr->HasError()) {
                    return translate_duckdb_error(hr->GetErrorObject());
                }
                if (auto chunk = hr->Fetch(); chunk && chunk->size() > 0) {
                    populate_histogram_from_map(chunk->GetValue(0, 0), profile.histogram);
                }
            } catch (const std::exception& ex) {
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                return translate_duckdb_error(ex.what());
            }
        }
    }

    // 3. 唯一连续数值/日期列极值速览（真实 Top-3 最高 + Top-3 最低，避免 ORDER BY 1 ASC 只取最小值）
    if (slot_cancelled(cancel_slot)) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消");
    }
    if (is_hist && profile.non_null_count > 6 &&
        profile.distinct_count >= profile.non_null_count) {
        std::ostringstream ext_sql;
        ext_sql << "WITH _src AS (\n" << clean_sql << "\n)\n"
                << "SELECT _val FROM (\n"
                << "  SELECT " << q << " AS _val FROM _src WHERE " << q << " IS NOT NULL\n"
                << "  ORDER BY " << q << " DESC LIMIT 3\n"
                << ")\nUNION ALL\n"
                << "SELECT _val FROM (\n"
                << "  SELECT " << q << " AS _val FROM _src WHERE " << q << " IS NOT NULL\n"
                << "  ORDER BY " << q << " ASC LIMIT 3\n"
                << ")";
        try {
            auto er = conn.Query(ext_sql.str());
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!er) {
                return Error::make(ErrorCode::InternalError, "唯一列极值查询未返回结果");
            }
            if (er->HasError()) {
                return translate_duckdb_error(er->GetErrorObject());
            }
            const double denom = static_cast<double>(profile.total_count);
            while (auto chunk = er->Fetch()) {
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                for (duckdb::idx_t r = 0; r < chunk->size(); ++r) {
                    auto val = chunk->GetValue(0, r);
                    if (val.IsNull()) continue;
                    TopValueEntry entry;
                    entry.is_null = false;
                    entry.value_text = format_duckdb_value(val).text;
                    entry.count = 1;
                    entry.ratio = 1.0 / denom;
                    profile.top_values.push_back(std::move(entry));
                }
            }
            if (profile.null_count > 0) {
                TopValueEntry ne;
                ne.is_null = true;
                ne.count = profile.null_count;
                ne.ratio = static_cast<double>(profile.null_count) / denom;
                profile.top_values.push_back(std::move(ne));
            }
            return profile;
        } catch (const std::exception& ex) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            return translate_duckdb_error(ex.what());
        }
    }

    // 4. Top-N 高频值（含 NULL，带精确占比；>=500K 且高基数走 APPROX_TOP_K 重击者 + 精准过滤计数）
    const int32_t effective_top_n = std::max(1, top_n);
    const bool use_approx_top_k =
        (profile.total_count >= kSketchRowThreshold && profile.distinct_count > kHighCardThreshold);

    if (use_approx_top_k) {
        profile.is_approximate = true;
        std::vector<std::string> candidates;
        try {
            std::ostringstream tk_sql;
            tk_sql << "WITH _src AS (\n" << clean_sql << "\n)\n"
                   << "SELECT APPROX_TOP_K(CAST(" << q << " AS VARCHAR), " << effective_top_n
                   << ") AS _tk FROM _src";
            auto tr = conn.Query(tk_sql.str());
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            if (!tr) {
                return Error::make(ErrorCode::InternalError, "高频值草图未返回结果");
            }
            if (tr->HasError()) {
                return translate_duckdb_error(tr->GetErrorObject());
            }
            if (auto chunk = tr->Fetch(); chunk && chunk->size() > 0) {
                auto lv = chunk->GetValue(0, 0);
                if (!lv.IsNull() && lv.type().id() == duckdb::LogicalTypeId::LIST) {
                    std::unordered_set<std::string> seen;
                    for (const auto& item : duckdb::ListValue::GetChildren(lv)) {
                        if (item.IsNull()) continue;
                        std::string s = format_duckdb_value(item).text;
                        if (seen.insert(s).second) {
                            candidates.push_back(std::move(s));
                        }
                    }
                }
            }
        } catch (const std::exception& ex) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
            return translate_duckdb_error(ex.what());
        }

        if (profile.null_count > 0) {
            TopValueEntry ne;
            ne.is_null = true;
            ne.count = profile.null_count;
            ne.ratio = static_cast<double>(profile.null_count) /
                       static_cast<double>(profile.total_count);
            profile.top_values.push_back(std::move(ne));
        }

        if (!candidates.empty()) {
            std::ostringstream cnt_sql;
            cnt_sql << "WITH _src AS (\n" << clean_sql << "\n)\nSELECT ";
            for (size_t j = 0; j < candidates.size(); ++j) {
                if (j > 0) cnt_sql << ",\n  ";
                cnt_sql << "COUNT(*) FILTER (WHERE CAST(" << q << " AS VARCHAR) = "
                        << quote_literal(candidates[j]) << ")::BIGINT AS _c_" << j;
            }
            cnt_sql << "\nFROM _src";
            try {
                auto cr = conn.Query(cnt_sql.str());
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                if (cr && !cr->HasError()) {
                    if (auto chunk = cr->Fetch(); chunk && chunk->size() > 0) {
                        for (size_t j = 0; j < candidates.size(); ++j) {
                            const int64_t cnt =
                                chunk->GetValue(static_cast<duckdb::idx_t>(j), 0).GetValue<int64_t>();
                            if (cnt <= 0) continue;
                            TopValueEntry entry;
                            entry.is_null = false;
                            entry.value_text = candidates[j];
                            entry.count = cnt;
                            entry.ratio = static_cast<double>(cnt) /
                                          static_cast<double>(profile.total_count);
                            profile.top_values.push_back(std::move(entry));
                        }
                    }
                }
            } catch (const std::exception& ex) {
                if (slot_cancelled(cancel_slot)) {
                    return Error::make(ErrorCode::Cancelled, "查询已被取消");
                }
                return translate_duckdb_error(ex.what());
            }
        }

        std::sort(profile.top_values.begin(), profile.top_values.end(),
                  [](const TopValueEntry& a, const TopValueEntry& b) {
                      if (a.count != b.count) return a.count > b.count;
                      if (a.is_null != b.is_null) return !a.is_null;
                      return a.value_text < b.value_text;
                  });
        if (static_cast<int32_t>(profile.top_values.size()) > effective_top_n) {
            profile.top_values.resize(static_cast<size_t>(effective_top_n));
        }
        return profile;
    }

    std::ostringstream top_sql;
    top_sql << "WITH _src AS (\n" << clean_sql << "\n)\n"
            << "SELECT " << q << " AS _val, COUNT(*)::BIGINT AS _cnt\n"
            << "FROM _src GROUP BY 1 ORDER BY 2 DESC, 1 ASC NULLS LAST LIMIT "
            << effective_top_n;

    try {
        auto tr = conn.Query(top_sql.str());
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        if (!tr) {
            return Error::make(ErrorCode::InternalError, "高频值统计未返回结果");
        }
        if (tr->HasError()) {
            return translate_duckdb_error(tr->GetErrorObject());
        }
        while (auto chunk = tr->Fetch()) {
            if (slot_cancelled(cancel_slot)) {
                return Error::make(ErrorCode::Cancelled, "查询已被取消");
            }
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
        if (slot_cancelled(cancel_slot)) {
            return Error::make(ErrorCode::Cancelled, "查询已被取消");
        }
        return translate_duckdb_error(ex.what());
    }

    return profile;
}

} // namespace aurry::engine_internal
