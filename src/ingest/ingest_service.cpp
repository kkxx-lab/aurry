#include "ingest/ingest_service.hpp"
#include "ingest/csv_sniffer.hpp"
#include "ingest/encoding_detector.hpp"
#include "ingest/ingest_factory.hpp"
#include "ingest/xlsx_reader.hpp"
#include "ingest/xml_zip_utils.hpp"

#include "core/sql_utils.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace aurry {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
    return out;
}

[[nodiscard]] std::string to_upper_ascii(std::string_view s) {
    std::string out(s.size(), '\0');
    for (size_t i = 0; i < s.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    return out;
}

struct TempFileGuard {
    fs::path path;
    ~TempFileGuard() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove(path, ec);
        }
    }
    TempFileGuard() = default;
    explicit TempFileGuard(fs::path p) : path(std::move(p)) {}
    TempFileGuard(TempFileGuard&& other) noexcept : path(std::move(other.path)) {
        other.path.clear();
    }
    TempFileGuard& operator=(TempFileGuard&& other) noexcept {
        if (this != &other) {
            if (!path.empty()) {
                std::error_code ec;
                fs::remove(path, ec);
            }
            path = std::move(other.path);
            other.path.clear();
        }
        return *this;
    }
    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;
};

struct TempTableGuard {
    IQueryEngine* engine = nullptr;
    std::string table_name;
    ~TempTableGuard() {
        if (engine != nullptr && !table_name.empty()) {
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(table_name));
        }
    }
    TempTableGuard() = default;
    TempTableGuard(IQueryEngine* e, std::string t) : engine(e), table_name(std::move(t)) {}
    TempTableGuard(TempTableGuard&& other) noexcept
        : engine(other.engine), table_name(std::move(other.table_name)) {
        other.engine = nullptr;
        other.table_name.clear();
    }
    TempTableGuard(const TempTableGuard&) = delete;
    TempTableGuard& operator=(const TempTableGuard&) = delete;
};

struct DuckDbDetachGuard {
    IQueryEngine* engine = nullptr;
    std::string alias;
    ~DuckDbDetachGuard() {
        if (engine != nullptr && !alias.empty()) {
            (void)engine->execute_ddl("DETACH " + quote_ident(alias));
        }
    }
};

struct SqliteDbGuard {
    sqlite3* db = nullptr;
    ~SqliteDbGuard() {
        if (db != nullptr) sqlite3_close_v2(db);
    }
};

struct SqliteStmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~SqliteStmtGuard() {
        if (stmt != nullptr) sqlite3_finalize(stmt);
    }
};

[[nodiscard]] fs::path resolve_temp_dir(IQueryEngine* engine) {
    std::error_code ec;
    if (engine != nullptr) {
        std::string t = engine->temp_directory();
        if (!t.empty()) {
            fs::path p(t);
            fs::create_directories(p, ec);
            if (!ec) return p;
        }
    }
    fs::path fallback = fs::temp_directory_path(ec) / "aurry_ingest_tmp";
    fs::create_directories(fallback, ec);
    return fallback;
}

// 大小写不敏感通配符匹配（支持 * 与 ?，以及 ; / , 分隔的多模式如 "*.csv;*.tsv"）
[[nodiscard]] bool match_single_glob(std::string_view pattern, std::string_view text) noexcept {
    size_t pi = 0, ti = 0;
    size_t star_p = std::string_view::npos;
    size_t star_t = 0;
    while (ti < text.size()) {
        if (pi < pattern.size() &&
            (pattern[pi] == '?' ||
             std::tolower(static_cast<unsigned char>(pattern[pi])) ==
                 std::tolower(static_cast<unsigned char>(text[ti])))) {
            ++pi;
            ++ti;
        } else if (pi < pattern.size() && pattern[pi] == '*') {
            star_p = pi++;
            star_t = ti;
        } else if (star_p != std::string_view::npos) {
            pi = star_p + 1;
            ti = ++star_t;
        } else {
            return false;
        }
    }
    while (pi < pattern.size() && pattern[pi] == '*') ++pi;
    return pi == pattern.size();
}

[[nodiscard]] bool match_glob_list(std::string_view patterns, std::string_view filename) noexcept {
    if (patterns.empty() || patterns == "*") return true;
    size_t pos = 0;
    while (pos <= patterns.size()) {
        size_t sep = patterns.find_first_of(";,", pos);
        std::string_view pat = (sep == std::string_view::npos)
                                   ? patterns.substr(pos)
                                   : patterns.substr(pos, sep - pos);
        // 去除首尾空白
        while (!pat.empty() && pat.front() == ' ') pat.remove_prefix(1);
        while (!pat.empty() && pat.back() == ' ') pat.remove_suffix(1);
        if (!pat.empty() && match_single_glob(pat, filename)) {
            return true;
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

// 将多文件路径序列化为 DuckDB SQL VARCHAR 数组字面量 ['a', 'b', ...]
[[nodiscard]] std::string build_duckdb_path_list_literal(const std::vector<std::string>& paths) {
    std::string out = "[";
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i > 0) out += ", ";
        out += quote_literal(paths[i]);
    }
    out += "]";
    return out;
}

// O(1) 通过 DuckDB parquet_file_metadata(...) 汇总单个或多个 Parquet 文件精确总行数，免扫列数据
[[nodiscard]] std::optional<int64_t> query_parquet_metadata_row_count(
    IQueryEngine* engine, const std::vector<std::string>& paths) {
    if (engine == nullptr || paths.empty()) return std::nullopt;
    std::string arg = (paths.size() == 1) ? quote_literal(paths.front())
                                          : build_duckdb_path_list_literal(paths);
    std::string sql =
        "SELECT COALESCE(SUM(num_rows), 0)::BIGINT FROM parquet_file_metadata(" + arg + ")";
    auto res = engine->execute_sync(sql, 1);
    if (!res.has_value() || res->rows.empty() || res->rows[0].empty() || res->rows[0][0].is_null) {
        return std::nullopt;
    }
    if (res->rows[0][0].numeric_hint.has_value()) {
        return static_cast<int64_t>(*res->rows[0][0].numeric_hint);
    }
    try {
        return std::stoll(res->rows[0][0].text);
    } catch (...) {
        return std::nullopt;
    }
}

constexpr int64_t kCsvSniffSampleSize = 20480;

[[nodiscard]] LogicalCategory duckdb_type_to_category(std::string_view type_str) {
    const std::string up = to_upper_ascii(type_str);
    if (up.find("DECIMAL") != std::string::npos || up.find("NUMERIC") != std::string::npos) {
        return LogicalCategory::Decimal;
    }
    if (up == "DOUBLE" || up == "FLOAT" || up == "REAL" || up == "FLOAT4" || up == "FLOAT8") {
        return LogicalCategory::Float;
    }
    if (up.find("INT") != std::string::npos || up == "BIGINT" || up == "SMALLINT" ||
        up == "TINYINT" || up == "HUGEINT" || up == "UBIGINT" || up == "UINTEGER" ||
        up == "USMALLINT" || up == "UTINYINT" || up == "UHUGEINT") {
        return LogicalCategory::Integer;
    }
    if (up == "BOOLEAN" || up == "BOOL") {
        return LogicalCategory::Boolean;
    }
    if (up == "DATE") {
        return LogicalCategory::Date;
    }
    if (up.find("TIMESTAMP") != std::string::npos || up.find("TIME") != std::string::npos) {
        return LogicalCategory::Timestamp;
    }
    if (up == "BLOB" || up == "BYTEA") {
        return LogicalCategory::Blob;
    }
    return LogicalCategory::Text;
}

[[nodiscard]] char parse_sniff_char(std::string_view raw) noexcept {
    if (raw.empty() || raw == "(empty)") return '\0';
    return raw.size() == 1 ? raw[0] : '\0';
}

[[nodiscard]] std::string_view trim_ascii_sv(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' ||
                          s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

// 检测纯十进制数字形态（不含科学计数法 e/E，用于将 DuckDB 推断的 DOUBLE 精确保留为 DECIMAL(w,s)）
[[nodiscard]] bool parse_plain_decimal_shape(std::string_view raw,
                                             size_t& int_digits,
                                             size_t& frac_digits,
                                             bool& has_dot) noexcept {
    std::string_view s = trim_ascii_sv(raw);
    if (s.empty()) return false;
    if (s.front() == '+' || s.front() == '-') s.remove_prefix(1);
    if (s.empty()) return false;
    int_digits = 0;
    frac_digits = 0;
    has_dot = false;
    for (char c : s) {
        if (c == '.') {
            if (has_dot) return false;
            has_dot = true;
        } else if (c >= '0' && c <= '9') {
            if (has_dot) {
                ++frac_digits;
            } else {
                ++int_digits;
            }
        } else {
            return false;
        }
    }
    return (int_digits + frac_digits) > 0;
}

[[nodiscard]] bool is_decimal_duckdb_type(std::string_view type_str) {
    const std::string up = to_upper_ascii(type_str);
    return up.rfind("DECIMAL(", 0) == 0;
}

[[nodiscard]] bool parse_decimal_dims(std::string_view type_str,
                                      size_t& out_width,
                                      size_t& out_scale) noexcept {
    if (type_str.size() < 11) return false;
    const size_t lp = type_str.find('(');
    const size_t comma = type_str.find(',', lp == std::string_view::npos ? 0 : lp);
    const size_t rp = type_str.find(')', comma == std::string_view::npos ? 0 : comma);
    if (lp == std::string_view::npos || comma == std::string_view::npos ||
        rp == std::string_view::npos || comma <= lp + 1 || rp <= comma + 1) {
        return false;
    }
    auto w = parse_int64_ascii(trim_ascii_sv(type_str.substr(lp + 1, comma - lp - 1)));
    auto s = parse_int64_ascii(trim_ascii_sv(type_str.substr(comma + 1, rp - comma - 1)));
    if (!w.has_value() || !s.has_value() || *w <= 0 || *s < 0 || *s > *w) {
        return false;
    }
    out_width = static_cast<size_t>(*w);
    out_scale = static_cast<size_t>(*s);
    return true;
}

[[nodiscard]] std::string resolve_rejects_table_name(std::string_view target_name,
                                                     const CsvImportOptions& opts) {
    if (!opts.rejects_table.empty()) {
        return opts.rejects_table;
    }
    return std::string(target_name) + "_rejects";
}

[[nodiscard]] int64_t query_rejects_row_count(IQueryEngine* engine,
                                              std::string_view rejects_table) {
    if (engine == nullptr || rejects_table.empty()) return 0;
    auto cnt = engine->count_rows("SELECT * FROM " + quote_ident(rejects_table));
    return cnt.has_value() ? *cnt : 0;
}

// DuckDB read_csv(..., store_rejects = true) 默认在当前连接的 temp.main 中建拒收表；
// 在同一 execute_ddl 脚本中将其物化为 main 持久表并清理临时表，确保跨泳道/工作台/存盘可查
void append_promote_rejects_ddl(std::string& ddl,
                                std::string_view tmp_rejects_table,
                                std::string_view final_rejects_table,
                                bool replace_if_exists) {
    if (tmp_rejects_table.empty() || final_rejects_table.empty()) return;
    const std::string rep = replace_if_exists ? "CREATE OR REPLACE TABLE " : "CREATE TABLE ";
    ddl += ";\n" + rep + quote_ident(final_rejects_table) +
           " AS SELECT * FROM temp.main." + quote_ident(tmp_rejects_table) +
           ";\nDROP TABLE IF EXISTS temp.main." + quote_ident(tmp_rejects_table);
}

// 构造 sniff_csv(...) 表达式参数串
[[nodiscard]] std::string build_sniff_csv_call(std::string_view utf8_path,
                                               const CsvImportOptions& opts,
                                               char override_delim,
                                               bool force_ignore_errors) {
    std::string call = "sniff_csv(" + quote_literal(utf8_path);
    call += ", sample_size = " + std::to_string(kCsvSniffSampleSize);
    const char effective_delim = (override_delim != '\0') ? override_delim : opts.delimiter;
    if (effective_delim != '\0') {
        call += ", delim = " + quote_literal(std::string(1, effective_delim));
    }
    // 仅当用户显式指定非默认引号字符时覆盖，保留默认 '"' 让 DuckDB 自动识别引号与反斜杠转义
    if (opts.quote_char != '\0' && opts.quote_char != '"') {
        call += ", quote = " + quote_literal(std::string(1, opts.quote_char));
    }
    if (opts.escape_char != '\0') {
        call += ", escape = " + quote_literal(std::string(1, opts.escape_char));
    }
    if (opts.comment_char != '\0') {
        call += ", comment = " + quote_literal(std::string(1, opts.comment_char));
    }
    if (opts.skip_rows >= 0) {
        call += ", skip = " + std::to_string(opts.skip_rows);
    }
    if (!opts.has_header) {
        call += ", header = false";
    }
    if (force_ignore_errors || opts.store_rejects) {
        call += ", ignore_errors = true";
    }
    call += ")";
    return call;
}

std::atomic<int64_t> g_csv_sniff_count{0};

// 通过 DuckDB 2.0.1 sniff_csv 嗅探方言与列模式，并扫描最多 20,480 行样本完成长编码 VARCHAR 保护与 DECIMAL(w,s) 精度保留
[[nodiscard]] Result<CsvSniffResult> sniff_csv_with_duckdb(
    IQueryEngine* engine,
    std::string_view path,
    const CsvImportOptions& opts,
    int32_t max_sample_rows,
    bool already_utf8 = false,
    FileEncoding known_encoding = FileEncoding::Auto) {
    g_csv_sniff_count.fetch_add(1, std::memory_order_relaxed);
    if (engine == nullptr) {
        return CsvSniffer::sniff_file(path, opts, max_sample_rows);
    }

    std::error_code ec;
    fs::path fpath(path);
    if (!fs::exists(fpath, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "CSV 文件不存在", std::string(path));
    }

    // 1. 保持 EncodingDetector 前置：检测编码，非 UTF-8 文件转码为临时 UTF-8 文件再交由 DuckDB 读取
    FileEncoding enc = (known_encoding != FileEncoding::Auto) ? known_encoding : opts.encoding;
    if (enc == FileEncoding::Auto) {
        if (already_utf8) {
            enc = FileEncoding::Utf8;
        } else {
            AURRY_TRY(det, EncodingDetector::detect_from_file(path));
            enc = det.encoding;
        }
    }

    TempFileGuard tmp_utf8;
    std::string utf8_path(path);
    const bool is_utf8 = (enc == FileEncoding::Utf8 || enc == FileEncoding::Utf8Bom);
    if (!already_utf8 && !is_utf8) {
        auto tmp_dir = resolve_temp_dir(engine);
        tmp_utf8 = TempFileGuard(tmp_dir / (generate_id("aurry_sniff_utf8") + ".csv"));
        AURRY_TRY(written_bytes,
                  EncodingDetector::transcode_file_to_utf8(path, tmp_utf8.path.string(), enc));
        (void)written_bytes;
        utf8_path = tmp_utf8.path.string();
    }

    auto run_sniff_query = [&](char override_delim,
                               bool force_ignore_errors) -> Result<QueryResultTable> {
        const std::string call = build_sniff_csv_call(utf8_path, opts, override_delim,
                                                      force_ignore_errors);
        const std::string sql =
            "WITH s AS (SELECT * FROM " + call + ") "
            "SELECT s.Delimiter, s.Quote, s.Escape, s.Comment, s.SkipRows, s.HasHeader, "
            "       s.Columns[i].name AS col_name, s.Columns[i].type AS col_type "
            "FROM s, range(1, len(s.Columns) + 1) AS r(i) "
            "ORDER BY i";
        return engine->execute_sync(sql, 4096);
    };

    auto sniff_tbl = run_sniff_query('\0', opts.store_rejects);
    if (!sniff_tbl.has_value() && !opts.store_rejects) {
        // 含异常行或特殊方言时允许 ignore_errors 重试嗅探
        sniff_tbl = run_sniff_query('\0', true);
    }
    if (!sniff_tbl.has_value()) {
        // 空文件或极端退化情形回退本地只读探测以保留优雅降级
        auto fallback = CsvSniffer::sniff_file(utf8_path, opts, max_sample_rows);
        if (fallback.has_value()) {
            fallback->detected_encoding = enc;
            return fallback;
        }
        return sniff_tbl.error();
    }

    // 若用户未指定分隔符且 DuckDB 仅嗅探出 1 列，探测常见非标准分隔符（^ / ~ / :）
    if (opts.delimiter == '\0' && sniff_tbl->rows.size() == 1 &&
        sniff_tbl->rows[0].size() >= 8 && !sniff_tbl->rows[0][6].is_null) {
        const std::string& single_col_name = sniff_tbl->rows[0][6].text;
        for (char cand : {'^', '~', ':'}) {
            if (single_col_name.find(cand) != std::string::npos) {
                auto retry = run_sniff_query(cand, opts.store_rejects);
                if (retry.has_value() && retry->rows.size() > 1) {
                    sniff_tbl = std::move(retry);
                    break;
                }
            }
        }
    }

    CsvSniffResult res;
    res.detected_encoding = enc;
    if (sniff_tbl->rows.empty() || sniff_tbl->rows[0].size() < 8) {
        res.delimiter = (opts.delimiter != '\0') ? opts.delimiter : ',';
        res.quote_char = opts.quote_char;
        res.escape_char = opts.escape_char;
        res.comment_char = opts.comment_char;
        res.skip_rows = std::max<int32_t>(0, opts.skip_rows);
        res.has_header = opts.has_header;
        return res;
    }

    const auto& meta_row = sniff_tbl->rows[0];
    const char sniffed_delim =
        meta_row[0].is_null ? '\0' : parse_sniff_char(meta_row[0].text);
    res.delimiter = (opts.delimiter != '\0')
                        ? opts.delimiter
                        : (sniffed_delim != '\0' ? sniffed_delim : ',');

    const char sniffed_quote =
        meta_row[1].is_null ? '\0' : parse_sniff_char(meta_row[1].text);
    res.quote_char = (opts.quote_char != '\0' && opts.quote_char != '"')
                         ? opts.quote_char
                         : sniffed_quote;

    const char sniffed_escape =
        meta_row[2].is_null ? '\0' : parse_sniff_char(meta_row[2].text);
    res.escape_char = (opts.escape_char != '\0') ? opts.escape_char : sniffed_escape;

    const char sniffed_comment =
        meta_row[3].is_null ? '\0' : parse_sniff_char(meta_row[3].text);
    res.comment_char = (opts.comment_char != '\0') ? opts.comment_char : sniffed_comment;

    if (opts.skip_rows >= 0) {
        res.skip_rows = opts.skip_rows;
    } else if (!meta_row[4].is_null) {
        if (auto sk = parse_int64_ascii(meta_row[4].text)) {
            res.skip_rows = static_cast<int32_t>(std::max<int64_t>(0, *sk));
        }
    }

    if (!opts.has_header) {
        res.has_header = false;
    } else if (!meta_row[5].is_null) {
        const std::string hh = to_lower_ascii(meta_row[5].text);
        res.has_header = (hh == "true" || hh == "1" || hh == "t");
    }

    res.columns.reserve(sniff_tbl->rows.size());
    for (const auto& r : sniff_tbl->rows) {
        if (r.size() < 8) continue;
        ColumnSchema col;
        col.name = r[6].is_null ? ("column_" + std::to_string(res.columns.size() + 1)) : r[6].text;
        col.duckdb_type = r[7].is_null ? "VARCHAR" : r[7].text;
        col.category = duckdb_type_to_category(col.duckdb_type);
        col.nullable = true;
        col.is_code_like = false;
        res.columns.push_back(std::move(col));
    }

    // 2. 使用 DuckDB 以 all_varchar = true 扫描最多 20,480 行样本：
    //    - 识别 15+ 位长编码与前导零编码（覆盖为 VARCHAR）
    //    - 对 DuckDB 推断为 DOUBLE/FLOAT 的精确小数列保留 DECIMAL(w,s)
    //    - 同时提取前 max_sample_rows 行预览数据
    std::string sample_expr = "read_csv(" + quote_literal(utf8_path);
    sample_expr += ", delim = " + quote_literal(std::string(1, res.delimiter));
    if (res.quote_char != '\0') {
        sample_expr += ", quote = " + quote_literal(std::string(1, res.quote_char));
    } else if (res.escape_char == '\0') {
        sample_expr += ", quote = ''";
    }
    if (res.escape_char != '\0') {
        sample_expr += ", escape = " + quote_literal(std::string(1, res.escape_char));
    }
    if (res.comment_char != '\0') {
        sample_expr += ", comment = " + quote_literal(std::string(1, res.comment_char));
    }
    sample_expr += ", header = ";
    sample_expr += (res.has_header ? "true" : "false");
    if (res.skip_rows > 0) {
        sample_expr += ", skip = " + std::to_string(res.skip_rows);
    }
    sample_expr += ", auto_detect = true, all_varchar = true, ignore_errors = true)";

    const int64_t scan_limit = std::max<int64_t>(
        kCsvSniffSampleSize, static_cast<int64_t>(std::max<int32_t>(0, max_sample_rows)));
    const std::string sample_sql =
        "SELECT * FROM " + sample_expr + " LIMIT " + std::to_string(scan_limit);

    std::unordered_set<std::string> forced_set(opts.force_varchar_columns.begin(),
                                               opts.force_varchar_columns.end());
    auto sample_tbl = engine->execute_sync(sample_sql, scan_limit);

    const size_t n_cols = res.columns.size();
    std::vector<bool> col_code_like(n_cols, false);
    std::vector<bool> col_all_decimal(n_cols, true);
    std::vector<bool> col_has_frac(n_cols, false);
    std::vector<size_t> col_non_empty(n_cols, 0);
    std::vector<size_t> col_max_int(n_cols, 0);
    std::vector<size_t> col_max_frac(n_cols, 0);

    if (sample_tbl.has_value()) {
        for (const auto& row : sample_tbl->rows) {
            const size_t limit_c = std::min(n_cols, row.size());
            for (size_t c = 0; c < limit_c; ++c) {
                if (row[c].is_null) continue;
                const std::string_view tv = trim_ascii_sv(row[c].text);
                if (tv.empty()) continue;
                ++col_non_empty[c];

                if (opts.protect_long_ids && !col_code_like[c] &&
                    CsvSniffer::is_protected_code_value(tv)) {
                    col_code_like[c] = true;
                }

                if (col_all_decimal[c] &&
                    (res.columns[c].category == LogicalCategory::Float ||
                     res.columns[c].category == LogicalCategory::Decimal)) {
                    size_t idig = 0, fdig = 0;
                    bool hdot = false;
                    if (parse_plain_decimal_shape(tv, idig, fdig, hdot)) {
                        col_max_int[c] = std::max(col_max_int[c], idig);
                        col_max_frac[c] = std::max(col_max_frac[c], fdig);
                        if (hdot && fdig > 0) col_has_frac[c] = true;
                    } else {
                        col_all_decimal[c] = false;
                    }
                }
            }
        }
    }

    for (size_t c = 0; c < n_cols; ++c) {
        auto& col = res.columns[c];
        const bool forced = forced_set.contains(col.name);
        if (forced || col_code_like[c]) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
            col.is_code_like = true;
            res.protected_id_columns.push_back(col.name);
        } else if (col.category == LogicalCategory::Float &&
                   col_non_empty[c] > 0 && col_all_decimal[c] &&
                   col_has_frac[c] && col_max_frac[c] <= 10 &&
                   (col_max_int[c] + col_max_frac[c]) <= 36) {
            const size_t scale = col_max_frac[c];
            const size_t width =
                std::min<size_t>(38, std::max<size_t>(18, col_max_int[c] + scale + 2));
            col.duckdb_type = "DECIMAL(" + std::to_string(width) + "," + std::to_string(scale) + ")";
            col.category = LogicalCategory::Decimal;
        }
    }

    if (sample_tbl.has_value() && max_sample_rows > 0) {
        const size_t preview_count = std::min<size_t>(
            sample_tbl->rows.size(), static_cast<size_t>(max_sample_rows));
        res.sample_rows.reserve(preview_count);
        for (size_t r = 0; r < preview_count; ++r) {
            std::vector<CellValue> out_row;
            out_row.reserve(n_cols);
            for (size_t c = 0; c < n_cols; ++c) {
                if (c >= sample_tbl->rows[r].size() || sample_tbl->rows[r][c].is_null) {
                    out_row.push_back(CellValue::null_val());
                } else {
                    const std::string& val = sample_tbl->rows[r][c].text;
                    std::optional<double> hint_num;
                    if (is_numeric_category(res.columns[c].category)) {
                        hint_num = parse_double_ascii(val);
                    }
                    out_row.push_back(CellValue::from_text(val, hint_num));
                }
            }
            res.sample_rows.push_back(std::move(out_row));
        }
    }

    return res;
}

// 为同质 UTF-8 CSV 文件列表构造 DuckDB 原生多文件 read_csv([...]) 表达式
// （支持 union_by_name、自定义无冲突 filename 列名、escape/comment、长编码 VARCHAR / DECIMAL(w,s) 与 store_rejects）
[[nodiscard]] std::string build_duckdb_multi_csv_expr(
    const std::vector<std::string>& file_paths,
    const CsvSniffResult& base_sniff,
    const CsvImportOptions& opts,
    const std::vector<std::string>& protected_cols,
    const std::unordered_map<std::string, std::string>& decimal_types,
    bool union_by_name,
    bool include_filename_col,
    std::string_view rejects_table = {}) {
    std::string expr = "read_csv(" + build_duckdb_path_list_literal(file_paths);
    expr += ", delim = " + quote_literal(std::string(1, base_sniff.delimiter));
    const char effective_escape =
        (opts.escape_char != '\0') ? opts.escape_char : base_sniff.escape_char;
    const char effective_comment =
        (opts.comment_char != '\0') ? opts.comment_char : base_sniff.comment_char;
    if (base_sniff.quote_char != '\0') {
        expr += ", quote = " + quote_literal(std::string(1, base_sniff.quote_char));
    } else if (effective_escape == '\0') {
        expr += ", quote = ''";
    }
    if (effective_escape != '\0') {
        expr += ", escape = " + quote_literal(std::string(1, effective_escape));
    }
    if (effective_comment != '\0') {
        expr += ", comment = " + quote_literal(std::string(1, effective_comment));
    }
    expr += ", header = ";
    expr += (base_sniff.has_header ? "true" : "false");
    if (base_sniff.skip_rows > 0) {
        expr += ", skip = " + std::to_string(base_sniff.skip_rows);
    }
    expr += ", auto_detect = true";
    if (union_by_name) {
        expr += ", union_by_name = true";
    }
    if (include_filename_col) {
        expr += ", filename = '__aurry_src_filename'";
    }

    std::vector<std::pair<std::string, std::string>> type_overrides;
    std::unordered_set<std::string> seen;
    for (const auto& col : protected_cols) {
        if (!col.empty() && seen.insert(col).second) {
            type_overrides.emplace_back(col, "VARCHAR");
        }
    }
    for (const auto& forced : opts.force_varchar_columns) {
        if (!forced.empty() && seen.insert(forced).second) {
            type_overrides.emplace_back(forced, "VARCHAR");
        }
    }
    for (const auto& [col_name, dec_type] : decimal_types) {
        if (!col_name.empty() && is_decimal_duckdb_type(dec_type) && seen.insert(col_name).second) {
            type_overrides.emplace_back(col_name, dec_type);
        }
    }
    if (!type_overrides.empty()) {
        expr += ", types = {";
        for (size_t i = 0; i < type_overrides.size(); ++i) {
            if (i > 0) expr += ", ";
            expr += quote_literal(type_overrides[i].first) + ": " +
                    quote_literal(type_overrides[i].second);
        }
        expr += "}";
    }

    if (!rejects_table.empty()) {
        expr += ", store_rejects = true, rejects_table = " + quote_literal(rejects_table);
        if (opts.rejects_limit > 0) {
            expr += ", rejects_limit = " + std::to_string(opts.rejects_limit);
        }
    }

    expr += ")";
    return expr;
}

// 构造从 DuckDB 原生多文件列表读取器提取 _source_file 的投影 SQL（保留用户原始 filename 列且防 _source_file 冲突）
[[nodiscard]] std::string build_native_folder_select_sql(
    const std::string& reader_expr,
    bool add_source_file_column,
    bool already_has_source_file_col) {
    if (!add_source_file_column) {
        return "SELECT * FROM " + reader_expr;
    }
    std::string exclude_list = "\"__aurry_src_filename\"";
    if (already_has_source_file_col) {
        exclude_list += ", \"_source_file\"";
    }
    return "SELECT * EXCLUDE (" + exclude_list +
           "), parse_filename(\"__aurry_src_filename\") AS \"_source_file\" FROM " + reader_expr;
}

// 为 DuckDB read_csv(...) 构造精确安全表达式（转发 escape/comment、VARCHAR 长编码保护、DECIMAL(w,s) 精度与 store_rejects）
[[nodiscard]] std::string build_duckdb_read_csv_expr(
    std::string_view file_path,
    const CsvSniffResult& sniff,
    const CsvImportOptions& opts,
    std::string_view rejects_table = {}) {
    std::string expr = "read_csv(" + quote_literal(file_path);
    expr += ", delim = " + quote_literal(std::string(1, sniff.delimiter));
    const char effective_escape =
        (opts.escape_char != '\0') ? opts.escape_char : sniff.escape_char;
    const char effective_comment =
        (opts.comment_char != '\0') ? opts.comment_char : sniff.comment_char;
    if (sniff.quote_char != '\0') {
        expr += ", quote = " + quote_literal(std::string(1, sniff.quote_char));
    } else if (effective_escape == '\0') {
        expr += ", quote = ''";
    }
    if (effective_escape != '\0') {
        expr += ", escape = " + quote_literal(std::string(1, effective_escape));
    }
    if (effective_comment != '\0') {
        expr += ", comment = " + quote_literal(std::string(1, effective_comment));
    }
    expr += ", header = ";
    expr += (sniff.has_header ? "true" : "false");
    if (sniff.skip_rows > 0) {
        expr += ", skip = " + std::to_string(sniff.skip_rows);
    }
    expr += ", auto_detect = true";

    if (!sniff.has_header && !sniff.columns.empty()) {
        expr += ", names = [";
        for (size_t i = 0; i < sniff.columns.size(); ++i) {
            if (i > 0) expr += ", ";
            expr += quote_literal(sniff.columns[i].name);
        }
        expr += "]";
    }

    // 收集需要显式指定类型的列：长编码/前导零保护 VARCHAR 以及精确 DECIMAL(w,s)
    std::vector<std::pair<std::string, std::string>> type_overrides;
    std::unordered_set<std::string> seen;
    for (const auto& col : sniff.columns) {
        if (col.is_code_like && seen.insert(col.name).second) {
            type_overrides.emplace_back(col.name, "VARCHAR");
        }
    }
    for (const auto& forced : opts.force_varchar_columns) {
        if (!forced.empty() && seen.insert(forced).second) {
            type_overrides.emplace_back(forced, "VARCHAR");
        }
    }
    for (const auto& col : sniff.columns) {
        if (!col.is_code_like &&
            (col.category == LogicalCategory::Decimal || is_decimal_duckdb_type(col.duckdb_type)) &&
            is_decimal_duckdb_type(col.duckdb_type) && seen.insert(col.name).second) {
            type_overrides.emplace_back(col.name, col.duckdb_type);
        }
    }

    if (!type_overrides.empty()) {
        expr += ", types = {";
        for (size_t i = 0; i < type_overrides.size(); ++i) {
            if (i > 0) expr += ", ";
            expr += quote_literal(type_overrides[i].first) + ": " +
                    quote_literal(type_overrides[i].second);
        }
        expr += "}";
    }

    if (!rejects_table.empty()) {
        expr += ", store_rejects = true, rejects_table = " + quote_literal(rejects_table);
        if (opts.rejects_limit > 0) {
            expr += ", rejects_limit = " + std::to_string(opts.rejects_limit);
        }
    }

    expr += ")";
    return expr;
}

// 从采样行中识别并标记 is_code_like 列（用于 Parquet / JSON 等原生格式预览提示）
void detect_code_like_columns(std::vector<ColumnSchema>& columns,
                              const std::vector<std::vector<CellValue>>& rows,
                              std::vector<std::string>& out_protected) {
    out_protected.clear();
    for (size_t c = 0; c < columns.size(); ++c) {
        bool protected_col = columns[c].is_code_like;
        if (!protected_col) {
            for (const auto& r : rows) {
                if (c < r.size() && !r[c].is_null &&
                    CsvSniffer::is_protected_code_value(r[c].text)) {
                    protected_col = true;
                    break;
                }
            }
        }
        if (protected_col) {
            columns[c].is_code_like = true;
            out_protected.push_back(columns[c].name);
        }
    }
}

// ============================================================================
// SQLite3 只读元信息查询、模式推断与流式入库（100% 离线，无需 sqlite_scanner）
// ============================================================================

Result<std::vector<std::string>> list_sqlite_tables(sqlite3* db) {
    constexpr const char* kSql =
        "SELECT name FROM sqlite_master "
        "WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' "
        "ORDER BY CASE WHEN type = 'table' THEN 0 ELSE 1 END, name";
    SqliteStmtGuard sg;
    if (sqlite3_prepare_v2(db, kSql, -1, &sg.stmt, nullptr) != SQLITE_OK) {
        return Error::make(ErrorCode::SqlError, "查询 SQLite 表目录失败", sqlite3_errmsg(db));
    }
    std::vector<std::string> tables;
    while (true) {
        int rc = sqlite3_step(sg.stmt);
        if (rc == SQLITE_ROW) {
            const unsigned char* txt = sqlite3_column_text(sg.stmt, 0);
            int bytes = sqlite3_column_bytes(sg.stmt, 0);
            if (txt != nullptr && bytes > 0) {
                tables.emplace_back(reinterpret_cast<const char*>(txt), static_cast<size_t>(bytes));
            }
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            return Error::make(ErrorCode::SqlError, "遍历 SQLite 表目录出错", sqlite3_errmsg(db));
        }
    }
    return tables;
}

struct SqliteTableInspection {
    std::vector<ColumnSchema> columns;
    std::vector<std::string> protected_id_columns;
    std::vector<std::vector<CellValue>> sample_rows;
};

Result<SqliteTableInspection> inspect_sqlite_table(sqlite3* db, std::string_view table_name,
                                                   int32_t max_sample_rows,
                                                   bool protect_long_ids = true) {
    // 1. 读取声明类型（PRAGMA table_info）
    std::unordered_map<std::string, std::string> declared_types;
    std::vector<std::string> pragma_names;
    {
        std::string pragma_sql = "PRAGMA table_info(" + quote_ident(table_name) + ")";
        SqliteStmtGuard sg;
        if (sqlite3_prepare_v2(db, pragma_sql.c_str(), -1, &sg.stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
                const unsigned char* cname = sqlite3_column_text(sg.stmt, 1);
                const unsigned char* ctype = sqlite3_column_text(sg.stmt, 2);
                std::string name_s = cname ? reinterpret_cast<const char*>(cname) : "";
                std::string type_s = ctype ? reinterpret_cast<const char*>(ctype) : "";
                if (!name_s.empty()) {
                    pragma_names.push_back(name_s);
                    declared_types[name_s] = to_upper_ascii(type_s);
                }
            }
        }
    }

    // 2. 采样前 N 行数据
    const int32_t sniff_rows = std::max<int32_t>(200, max_sample_rows);
    std::string select_sql =
        "SELECT * FROM " + quote_ident(table_name) + " LIMIT " + std::to_string(sniff_rows);
    SqliteStmtGuard sg;
    if (sqlite3_prepare_v2(db, select_sql.c_str(), -1, &sg.stmt, nullptr) != SQLITE_OK) {
        return Error::make(ErrorCode::SqlError, "无法读取 SQLite 表预览数据", sqlite3_errmsg(db));
    }

    const int col_count = sqlite3_column_count(sg.stmt);
    std::vector<std::string> col_names;
    col_names.reserve(static_cast<size_t>(col_count));
    for (int c = 0; c < col_count; ++c) {
        const char* nm = sqlite3_column_name(sg.stmt, c);
        col_names.emplace_back(nm ? nm : ("column_" + std::to_string(c + 1)));
    }

    std::vector<bool> saw_text(static_cast<size_t>(col_count), false);
    std::vector<bool> saw_int(static_cast<size_t>(col_count), false);
    std::vector<bool> saw_float(static_cast<size_t>(col_count), false);
    std::vector<bool> saw_blob(static_cast<size_t>(col_count), false);
    std::vector<bool> saw_code_like(static_cast<size_t>(col_count), false);

    std::vector<std::vector<CellValue>> all_rows;
    while (true) {
        int rc = sqlite3_step(sg.stmt);
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return Error::make(ErrorCode::SqlError, "读取 SQLite 样本行出错", sqlite3_errmsg(db));
        }
        std::vector<CellValue> row;
        row.reserve(static_cast<size_t>(col_count));
        for (int c = 0; c < col_count; ++c) {
            int stype = sqlite3_column_type(sg.stmt, c);
            if (stype == SQLITE_NULL) {
                row.push_back(CellValue::null_val());
            } else if (stype == SQLITE_INTEGER) {
                int64_t v = sqlite3_column_int64(sg.stmt, c);
                std::string s = std::to_string(v);
                saw_int[static_cast<size_t>(c)] = true;
                if (protect_long_ids && CsvSniffer::is_protected_code_value(s)) {
                    saw_code_like[static_cast<size_t>(c)] = true;
                }
                row.push_back(CellValue::from_text(std::move(s), static_cast<double>(v)));
            } else if (stype == SQLITE_FLOAT) {
                double d = sqlite3_column_double(sg.stmt, c);
                const unsigned char* txt = sqlite3_column_text(sg.stmt, c);
                int bytes = sqlite3_column_bytes(sg.stmt, c);
                std::string s =
                    (txt != nullptr && bytes > 0)
                        ? std::string(reinterpret_cast<const char*>(txt), static_cast<size_t>(bytes))
                        : std::to_string(d);
                saw_float[static_cast<size_t>(c)] = true;
                row.push_back(CellValue::from_text(std::move(s), d));
            } else if (stype == SQLITE_BLOB) {
                int bytes = sqlite3_column_bytes(sg.stmt, c);
                saw_blob[static_cast<size_t>(c)] = true;
                row.push_back(CellValue::from_text("<BLOB " + std::to_string(bytes) + "B>"));
            } else {
                const unsigned char* txt = sqlite3_column_text(sg.stmt, c);
                int bytes = sqlite3_column_bytes(sg.stmt, c);
                std::string s =
                    (txt != nullptr && bytes > 0)
                        ? std::string(reinterpret_cast<const char*>(txt), static_cast<size_t>(bytes))
                        : std::string{};
                saw_text[static_cast<size_t>(c)] = true;
                if (protect_long_ids && CsvSniffer::is_protected_code_value(s)) {
                    saw_code_like[static_cast<size_t>(c)] = true;
                }
                row.push_back(CellValue::from_text(std::move(s)));
            }
        }
        all_rows.push_back(std::move(row));
    }

    // 3. 确定最终 DuckDB 列模式（保护长编码/前导零与动态混合类型）
    SqliteTableInspection res;
    res.columns.reserve(static_cast<size_t>(col_count));
    for (int c = 0; c < col_count; ++c) {
        const size_t uc = static_cast<size_t>(c);
        ColumnSchema col;
        col.name = col_names[uc];
        col.nullable = true;

        std::string decl;
        if (auto it = declared_types.find(col.name); it != declared_types.end()) {
            decl = it->second;
        }

        if (saw_code_like[uc]) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
            col.is_code_like = true;
            res.protected_id_columns.push_back(col.name);
        } else if (saw_text[uc]) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
        } else if (saw_blob[uc] && !saw_int[uc] && !saw_float[uc]) {
            col.duckdb_type = "BLOB";
            col.category = LogicalCategory::Blob;
        } else if (saw_blob[uc]) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
        } else if (saw_float[uc]) {
            col.duckdb_type = "DOUBLE";
            col.category = LogicalCategory::Float;
        } else if (saw_int[uc]) {
            if (decl.find("BOOL") != std::string::npos) {
                col.duckdb_type = "BOOLEAN";
                col.category = LogicalCategory::Boolean;
            } else {
                col.duckdb_type = "BIGINT";
                col.category = LogicalCategory::Integer;
            }
        } else {
            // 空表或全 NULL 列：依据声明类型回退
            if (decl.find("BLOB") != std::string::npos) {
                col.duckdb_type = "BLOB";
                col.category = LogicalCategory::Blob;
            } else if (decl.find("INT") != std::string::npos) {
                col.duckdb_type = "BIGINT";
                col.category = LogicalCategory::Integer;
            } else if (decl.find("REAL") != std::string::npos ||
                       decl.find("FLOA") != std::string::npos ||
                       decl.find("DOUB") != std::string::npos ||
                       decl.find("DEC") != std::string::npos ||
                       decl.find("NUM") != std::string::npos) {
                col.duckdb_type = "DOUBLE";
                col.category = LogicalCategory::Float;
            } else if (decl.find("BOOL") != std::string::npos) {
                col.duckdb_type = "BOOLEAN";
                col.category = LogicalCategory::Boolean;
            } else {
                col.duckdb_type = "VARCHAR";
                col.category = LogicalCategory::Text;
            }
        }
        res.columns.push_back(std::move(col));
    }

    const size_t preview_limit =
        std::min<size_t>(all_rows.size(), static_cast<size_t>(std::max<int32_t>(0, max_sample_rows)));
    res.sample_rows.assign(std::make_move_iterator(all_rows.begin()),
                           std::make_move_iterator(all_rows.begin() + static_cast<std::ptrdiff_t>(preview_limit)));
    return res;
}

// 合并多文件预览的列定义（冲突类型自动拓宽，保护标记取并集）
void merge_column_schemas(std::vector<ColumnSchema>& unified,
                          const std::vector<ColumnSchema>& next_cols) {
    for (const auto& col : next_cols) {
        auto it = std::find_if(unified.begin(), unified.end(),
                               [&](const ColumnSchema& u) { return u.name == col.name; });
        if (it == unified.end()) {
            unified.push_back(col);
            continue;
        }
        if (col.is_code_like) {
            it->is_code_like = true;
            it->duckdb_type = "VARCHAR";
            it->category = LogicalCategory::Text;
            continue;
        }
        if (it->is_code_like || it->category == LogicalCategory::Text) {
            continue;
        }
        if (it->category == col.category) {
            continue;
        }
        // 数值拓宽规则
        if (is_numeric_category(it->category) && is_numeric_category(col.category)) {
            it->category = LogicalCategory::Float;
            it->duckdb_type = "DOUBLE";
        } else if ((it->category == LogicalCategory::Date &&
                    col.category == LogicalCategory::Timestamp) ||
                   (it->category == LogicalCategory::Timestamp &&
                    col.category == LogicalCategory::Date)) {
            it->category = LogicalCategory::Timestamp;
            it->duckdb_type = "TIMESTAMP";
        } else {
            it->category = LogicalCategory::Text;
            it->duckdb_type = "VARCHAR";
        }
    }
}

Result<void> check_target_conflict(IQueryEngine* engine, std::string_view target_name,
                                   bool replace_if_exists) {
    if (target_name.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标表或视图名称不能为空");
    }
    if (target_name.rfind("_aurry_", 0) == 0) {
        return Error::make(ErrorCode::InvalidArgument, "目标名称不能使用内部保留前缀 _aurry_");
    }
    if (replace_if_exists) return Result<void>::ok();

    AURRY_TRY(rels, engine->list_relations());
    std::string target_lower = to_lower_ascii(target_name);
    for (const auto& r : rels) {
        if (to_lower_ascii(r.name) == target_lower) {
            return Error::make(ErrorCode::AlreadyExists,
                               "目标数据表或视图已存在，请更换名称或允许覆盖",
                               std::string(target_name));
        }
    }
    return Result<void>::ok();
}

[[nodiscard]] bool has_utf8_bom_prefix(std::string_view text) noexcept {
    return text.size() >= 3 &&
           static_cast<uint8_t>(text[0]) == 0xEF &&
           static_cast<uint8_t>(text[1]) == 0xBB &&
           static_cast<uint8_t>(text[2]) == 0xBF;
}

[[nodiscard]] bool is_blank_utf8_text(std::string_view text) noexcept {
    if (has_utf8_bom_prefix(text)) {
        text.remove_prefix(3);
    }
    for (unsigned char c : text) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<TempFileGuard> write_inline_text_to_temp_file(IQueryEngine* engine,
                                                                   std::string_view text) {
    auto tmp_dir = resolve_temp_dir(engine);
    TempFileGuard guard(tmp_dir / (generate_id("aurry_clip") + ".csv"));
    std::ofstream out(guard.path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error::make(ErrorCode::IoError, "无法创建剪贴板临时文件", guard.path.string());
    }
    if (!text.empty()) {
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
    out.flush();
    if (!out) {
        return Error::make(ErrorCode::IoError, "写入剪贴板临时文件失败", guard.path.string());
    }
    return guard;
}

[[nodiscard]] Result<std::vector<std::string>> resolve_selected_names(
    const std::vector<std::string>& available,
    const std::vector<std::string>& requested,
    std::string_view not_found_msg) {
    if (requested.empty()) {
        return available;
    }
    std::unordered_set<std::string> avail_set(available.begin(), available.end());
    std::unordered_set<std::string> seen;
    std::vector<std::string> selected;
    selected.reserve(requested.size());
    for (const auto& name : requested) {
        if (!avail_set.contains(name)) {
            return Error::make(ErrorCode::NotFound, std::string(not_found_msg), name);
        }
        if (seen.insert(name).second) {
            selected.push_back(name);
        }
    }
    return selected;
}

[[nodiscard]] Result<std::vector<std::string>> resolve_batch_target_names(
    std::string_view prefix, const std::vector<std::string>& sub_names) {
    if (!prefix.empty() && prefix.rfind("_aurry_", 0) == 0) {
        return Error::make(ErrorCode::InvalidArgument, "目标名称不能使用内部保留前缀 _aurry_");
    }
    std::string clean_prefix(prefix);
    while (clean_prefix.size() > 1 && clean_prefix.back() == '_') {
        clean_prefix.pop_back();
    }

    std::vector<std::string> resolved;
    resolved.reserve(sub_names.size());
    std::unordered_set<std::string> used_lower;

    for (const auto& sub : sub_names) {
        std::string raw = clean_prefix.empty() ? sub : (clean_prefix + "_" + sub);
        std::string base = sanitize_table_name(raw);
        std::string candidate = base;
        int suffix = 2;
        while (!used_lower.insert(to_lower_ascii(candidate)).second) {
            candidate = base + "_" + std::to_string(suffix++);
        }
        resolved.push_back(std::move(candidate));
    }
    return resolved;
}

void drop_tables_quietly(IQueryEngine* engine, const std::vector<std::string>& tables) {
    if (engine == nullptr) return;
    for (const auto& t : tables) {
        (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(t));
    }
}

struct SqliteStreamStats {
    int64_t row_count = 0;
    int32_t column_count = 0;
    std::vector<std::string> protected_id_columns;
    std::vector<ImportWarning> warnings;
};

Result<SqliteStreamStats> stream_sqlite_table_to_duckdb(
    IQueryEngine* engine,
    sqlite3* db,
    std::string_view src_table,
    std::string_view dest_table,
    bool replace_if_exists,
    bool protect_long_ids,
    ProgressCallback on_progress) {
    AURRY_TRY(insp, inspect_sqlite_table(db, src_table, 200, protect_long_ids));
    if (insp.columns.empty()) {
        return Error::make(ErrorCode::FormatError, "SQLite 源表不包含任何列", std::string(src_table));
    }

    int64_t total_rows = -1;
    {
        std::string cnt_sql = "SELECT COUNT(*) FROM " + quote_ident(src_table);
        SqliteStmtGuard csg;
        if (sqlite3_prepare_v2(db, cnt_sql.c_str(), -1, &csg.stmt, nullptr) == SQLITE_OK &&
            sqlite3_step(csg.stmt) == SQLITE_ROW) {
            total_rows = sqlite3_column_int64(csg.stmt, 0);
        }
    }

    std::vector<ImportWarning> warnings;
    const int n_cols = static_cast<int>(insp.columns.size());
    const std::string sel_sql = "SELECT * FROM " + quote_ident(src_table);

    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool check_drift = (attempt == 0);
        AURRY_TRY(appender, engine->create_appender(dest_table, insp.columns,
                                                    replace_if_exists || attempt > 0));

        SqliteStmtGuard sg;
        if (sqlite3_prepare_v2(db, sel_sql.c_str(), -1, &sg.stmt, nullptr) != SQLITE_OK) {
            appender.reset();
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
            return Error::make(ErrorCode::SqlError, "准备 SQLite 流式读取语句失败",
                               sqlite3_errmsg(db));
        }

        int64_t streamed = 0;
        int64_t row_idx = 0;
        bool drift_detected = false;
        std::vector<std::string> widened_types(static_cast<size_t>(n_cols));
        std::vector<int64_t> drift_rows(static_cast<size_t>(n_cols), -1);

        auto record_sqlite_drift = [&](int c, const char* target_type, int64_t rnum) {
            const size_t uc = static_cast<size_t>(c);
            if (widened_types[uc] == "VARCHAR") return;
            widened_types[uc] = target_type;
            if (drift_rows[uc] < 0) drift_rows[uc] = rnum;
            drift_detected = true;
        };

        auto check_cell_compat = [&](int c, int stype, int64_t rnum) -> bool {
            if (stype == SQLITE_NULL) return true;
            const auto cat = insp.columns[static_cast<size_t>(c)].category;
            switch (cat) {
                case LogicalCategory::Integer:
                    if (stype == SQLITE_INTEGER) return true;
                    if (stype == SQLITE_FLOAT) {
                        record_sqlite_drift(c, "DOUBLE", rnum);
                        return false;
                    }
                    record_sqlite_drift(c, "VARCHAR", rnum);
                    return false;
                case LogicalCategory::Float:
                    if (stype == SQLITE_INTEGER || stype == SQLITE_FLOAT) return true;
                    record_sqlite_drift(c, "VARCHAR", rnum);
                    return false;
                case LogicalCategory::Boolean:
                    if (stype == SQLITE_INTEGER) return true;
                    record_sqlite_drift(c, "VARCHAR", rnum);
                    return false;
                default:
                    return true;
            }
        };

        while (true) {
            int rc = sqlite3_step(sg.stmt);
            if (rc == SQLITE_DONE) break;
            if (rc != SQLITE_ROW) {
                appender.reset();
                (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
                return Error::make(ErrorCode::SqlError, "流式读取 SQLite 行数据失败",
                                   sqlite3_errmsg(db));
            }
            ++row_idx;

            if (drift_detected) {
                for (int c = 0; c < n_cols; ++c) {
                    (void)check_cell_compat(c, sqlite3_column_type(sg.stmt, c), row_idx);
                }
                continue;
            }

            if (check_drift) {
                bool row_drifted = false;
                for (int c = 0; c < n_cols; ++c) {
                    if (!check_cell_compat(c, sqlite3_column_type(sg.stmt, c), row_idx)) {
                        row_drifted = true;
                    }
                }
                if (row_drifted) {
                    continue;
                }
            }

            auto br = appender->begin_row();
            if (!br) {
                appender.reset();
                (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
                return br.error();
            }

            for (int c = 0; c < n_cols; ++c) {
                const int stype = sqlite3_column_type(sg.stmt, c);
                Result<void> ar = Result<void>::ok();
                if (stype == SQLITE_NULL) {
                    ar = appender->append_null();
                } else {
                    const auto cat = insp.columns[static_cast<size_t>(c)].category;
                    switch (cat) {
                        case LogicalCategory::Integer:
                            ar = appender->append_int64(sqlite3_column_int64(sg.stmt, c));
                            break;
                        case LogicalCategory::Float:
                            ar = appender->append_double(sqlite3_column_double(sg.stmt, c));
                            break;
                        case LogicalCategory::Boolean:
                            ar = appender->append_bool(sqlite3_column_int64(sg.stmt, c) != 0);
                            break;
                        case LogicalCategory::Blob: {
                            const void* blob = sqlite3_column_blob(sg.stmt, c);
                            int bytes = sqlite3_column_bytes(sg.stmt, c);
                            std::string_view bv(
                                blob ? reinterpret_cast<const char*>(blob) : "",
                                bytes > 0 ? static_cast<size_t>(bytes) : 0);
                            ar = appender->append_blob(bv);
                            break;
                        }
                        default: {
                            if (stype == SQLITE_BLOB) {
                                int bytes = sqlite3_column_bytes(sg.stmt, c);
                                ar = appender->append_varchar("<BLOB " + std::to_string(bytes) + "B>");
                            } else {
                                const unsigned char* txt = sqlite3_column_text(sg.stmt, c);
                                int bytes = sqlite3_column_bytes(sg.stmt, c);
                                std::string_view sv(
                                    txt ? reinterpret_cast<const char*>(txt) : "",
                                    bytes > 0 ? static_cast<size_t>(bytes) : 0);
                                ar = appender->append_varchar(sv);
                            }
                            break;
                        }
                    }
                }
                if (!ar) {
                    appender.reset();
                    (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
                    return ar.error();
                }
            }

            auto er = appender->end_row();
            if (!er) {
                appender.reset();
                (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
                return er.error();
            }

            ++streamed;
            if (on_progress && (streamed % 2048 == 0)) {
                double p = (total_rows > 0)
                               ? std::min(0.99, static_cast<double>(streamed) /
                                                    static_cast<double>(total_rows))
                               : -1.0;
                if (!on_progress(p, "正在流式导入 SQLite 数据表...")) {
                    appender.reset();
                    (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
                    return Error::make(ErrorCode::Cancelled, "用户已取消 SQLite 导入");
                }
            }
        }

        if (drift_detected) {
            appender.reset();
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
            for (int c = 0; c < n_cols; ++c) {
                const size_t uc = static_cast<size_t>(c);
                if (widened_types[uc].empty()) continue;
                const std::string old_type = insp.columns[uc].duckdb_type;
                insp.columns[uc].duckdb_type = widened_types[uc];
                insp.columns[uc].category = duckdb_type_to_category(widened_types[uc]);
                warnings.push_back(ImportWarning{
                    "COLUMN_WIDENED",
                    insp.columns[uc].name,
                    "SQLite 列 \"" + insp.columns[uc].name + "\" 在第 " +
                        std::to_string(drift_rows[uc]) + " 行检测到样本外类型漂移，已从 " +
                        old_type + " 拓宽为 " + widened_types[uc],
                    drift_rows[uc]});
            }
            continue;
        }

        auto fin = appender->finish();
        appender.reset();
        if (!fin) {
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
            return fin.error();
        }

        return SqliteStreamStats{*fin, static_cast<int32_t>(insp.columns.size()),
                                 std::move(insp.protected_id_columns), std::move(warnings)};
    }

    return Error::make(ErrorCode::InternalError, "SQLite 流式导入重试超出上限",
                       std::string(src_table));
}

Result<int64_t> stream_xlsx_sheet_with_widening(IQueryEngine* engine,
                                                const XlsxReader& reader,
                                                const XlsxImportOptions& opts,
                                                std::vector<ColumnSchema>& columns,
                                                std::string_view dest_table,
                                                bool replace_if_exists,
                                                ProgressCallback on_progress,
                                                std::vector<ImportWarning>& out_warnings) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        AURRY_TRY(appender, engine->create_appender(dest_table, columns,
                                                    replace_if_exists || attempt > 0));
        std::vector<XlsxTypeDrift> drifts;
        auto stream_res = reader.stream_sheet_to_appender(opts, columns, *appender, on_progress,
                                                          &drifts);
        appender.reset();
        if (!stream_res) {
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
            return stream_res.error();
        }
        if (drifts.empty()) {
            return *stream_res;
        }

        (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
        for (const auto& d : drifts) {
            if (d.column_index >= columns.size()) continue;
            std::string target_type = (attempt >= 1) ? std::string("VARCHAR") : d.widened_type;
            const std::string old_type = columns[d.column_index].duckdb_type;
            columns[d.column_index].duckdb_type = target_type;
            columns[d.column_index].category = duckdb_type_to_category(target_type);

            const bool is_dec_widen = (target_type.rfind("DECIMAL(", 0) == 0);
            out_warnings.push_back(ImportWarning{
                is_dec_widen ? "DECIMAL_WIDENED" : "COLUMN_WIDENED",
                d.column_name,
                "Excel 列 \"" + d.column_name + "\" 在第 " +
                    std::to_string(d.first_row_number) + " 行检测到样本外类型/精度漂移，已从 " +
                    old_type + " 拓宽为 " + target_type,
                d.first_row_number});
        }
    }
    return Error::make(ErrorCode::InternalError, "Excel 流式导入列拓宽重试超出上限");
}

Result<std::vector<std::string>> scan_folder_matched_files(std::string_view dir_path,
                                                           const FolderImportOptions& opts) {
    if (dir_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目录路径不能为空");
    }
    std::error_code ec;
    fs::path root(dir_path);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "指定的目录不存在或无法访问", std::string(dir_path));
    }

    std::vector<std::string> matched_files;
    auto accept_entry = [&](const fs::directory_entry& entry) {
        std::error_code iec;
        if (!entry.is_regular_file(iec) || iec) return;
        std::string fname = entry.path().filename().string();
        if (fname.empty() || fname[0] == '.' || fname.rfind("~$", 0) == 0) {
            return; // 跳过隐藏文件与办公软件临时锁文件
        }
        if (match_glob_list(opts.glob_pattern, fname)) {
            matched_files.push_back(entry.path().string());
        }
    };

    if (opts.recursive) {
        for (const auto& entry :
             fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
            accept_entry(entry);
        }
    } else {
        for (const auto& entry :
             fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
            accept_entry(entry);
        }
    }

    std::sort(matched_files.begin(), matched_files.end());
    return matched_files;
}

} // namespace

IngestService::IngestService(IQueryEngine* engine)
    : engine_(engine), export_service_(engine) {}

void IngestService::reset_csv_sniff_count_for_test() noexcept {
    g_csv_sniff_count.store(0, std::memory_order_relaxed);
}

int64_t IngestService::csv_sniff_count_for_test() noexcept {
    return g_csv_sniff_count.load(std::memory_order_relaxed);
}

SourceFormat IngestService::detect_format(std::string_view path) {
    std::error_code ec;
    fs::path p(path);
    if (fs::is_directory(p, ec) && !ec) {
        return SourceFormat::FolderBatch;
    }

    std::string ext = to_lower_ascii(p.extension().string());
    if (ext == ".csv" || ext == ".tsv" || ext == ".txt" || ext == ".dat" || ext == ".tab") {
        return SourceFormat::Csv;
    }
    if (ext == ".xlsx" || ext == ".xlsm") {
        return SourceFormat::Xlsx;
    }
    if (ext == ".parquet" || ext == ".pq") {
        return SourceFormat::Parquet;
    }
    if (ext == ".json" || ext == ".jsonl" || ext == ".ndjson") {
        return SourceFormat::Json;
    }
    if (ext == ".sqlite" || ext == ".sqlite3" || ext == ".db" || ext == ".s3db") {
        return SourceFormat::Sqlite;
    }
    if (ext == ".duckdb" || ext == ".ddb" || ext == ".aurrydb") {
        return SourceFormat::DuckDb;
    }

    // 魔数回退识别
    std::ifstream in(p, std::ios::binary);
    if (in) {
        char magic[16]{};
        in.read(magic, sizeof(magic));
        const auto got = in.gcount();
        if (got >= 4 && std::memcmp(magic, "PAR1", 4) == 0) {
            return SourceFormat::Parquet;
        }
        if (got >= 16 && std::memcmp(magic, "SQLite format 3\0", 16) == 0) {
            return SourceFormat::Sqlite;
        }
        if (got >= 12 && std::memcmp(magic + 8, "DUCK", 4) == 0) {
            return SourceFormat::DuckDb;
        }
        if (got >= 4 && magic[0] == 'P' && magic[1] == 'K' && magic[2] == 3 && magic[3] == 4) {
            return SourceFormat::Xlsx;
        }
    }

    return SourceFormat::Csv;
}

Result<ImportPreview> IngestService::preview_file(
    std::string_view path,
    const CsvImportOptions& csv_hint,
    const XlsxImportOptions& xlsx_hint,
    int32_t max_sample_rows) {
    if (path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "文件路径不能为空");
    }
    std::error_code ec;
    if (!fs::exists(fs::path(path), ec) || ec) {
        return Error::make(ErrorCode::NotFound, "指定的源数据文件不存在", std::string(path));
    }

    const SourceFormat fmt = detect_format(path);
    ImportPreview preview;
    preview.detected_format = fmt;

    switch (fmt) {
        case SourceFormat::Csv: {
            AURRY_TRY(sniff, sniff_csv_with_duckdb(engine_, path, csv_hint, max_sample_rows));
            preview.detected_encoding = sniff.detected_encoding;
            preview.detected_delimiter = sniff.delimiter;
            preview.suggested_skip_rows = sniff.skip_rows;
            preview.protected_id_columns = std::move(sniff.protected_id_columns);
            preview.columns = std::move(sniff.columns);
            preview.sample_rows = std::move(sniff.sample_rows);
            preview.supports_external_view =
                (preview.detected_encoding == FileEncoding::Utf8 ||
                 preview.detected_encoding == FileEncoding::Utf8Bom);
            return preview;
        }

        case SourceFormat::Xlsx: {
            AURRY_TRY(reader, XlsxReader::open(path));
            AURRY_TRY(xprev, reader.preview_sheet(xlsx_hint, max_sample_rows));
            preview.detected_encoding = FileEncoding::Utf8;
            preview.xlsx_sheets = std::move(xprev.sheets);
            preview.protected_id_columns = std::move(xprev.protected_id_columns);
            preview.columns = std::move(xprev.columns);
            preview.sample_rows = std::move(xprev.sample_rows);
            preview.supports_external_view = false;
            return preview;
        }

        case SourceFormat::Parquet: {
            if (engine_ == nullptr) {
                return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法预览 Parquet");
            }
            std::string sql = "SELECT * FROM read_parquet(" + quote_literal(path) + ") LIMIT " +
                              std::to_string(std::max<int32_t>(1, max_sample_rows));
            AURRY_TRY(tbl, engine_->execute_sync(sql, max_sample_rows));
            preview.columns = std::move(tbl.columns);
            preview.sample_rows = std::move(tbl.rows);
            detect_code_like_columns(preview.columns, preview.sample_rows,
                                     preview.protected_id_columns);
            preview.supports_external_view = true;
            return preview;
        }

        case SourceFormat::Json: {
            if (engine_ == nullptr) {
                return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法预览 JSON");
            }
            std::string sql = "SELECT * FROM read_json_auto(" + quote_literal(path) + ") LIMIT " +
                              std::to_string(std::max<int32_t>(1, max_sample_rows));
            AURRY_TRY(tbl, engine_->execute_sync(sql, max_sample_rows));
            preview.columns = std::move(tbl.columns);
            preview.sample_rows = std::move(tbl.rows);
            detect_code_like_columns(preview.columns, preview.sample_rows,
                                     preview.protected_id_columns);
            preview.supports_external_view = true;
            return preview;
        }

        case SourceFormat::Sqlite: {
            SqliteDbGuard db_guard;
            std::string path_str(path);
            if (sqlite3_open_v2(path_str.c_str(), &db_guard.db, SQLITE_OPEN_READONLY, nullptr) !=
                SQLITE_OK) {
                std::string detail = db_guard.db ? sqlite3_errmsg(db_guard.db) : "无法打开文件";
                return Error::make(ErrorCode::IoError, "无法以只读方式打开 SQLite 数据库", detail);
            }
            AURRY_TRY(tables, list_sqlite_tables(db_guard.db));
            preview.sub_tables = tables;
            preview.supports_external_view = false;

            if (!tables.empty()) {
                std::string selected = tables.front();
                if (!xlsx_hint.sheet_name.empty() &&
                    std::find(tables.begin(), tables.end(), xlsx_hint.sheet_name) != tables.end()) {
                    selected = xlsx_hint.sheet_name;
                }
                AURRY_TRY(insp, inspect_sqlite_table(db_guard.db, selected, max_sample_rows,
                                                     csv_hint.protect_long_ids));
                preview.columns = std::move(insp.columns);
                preview.protected_id_columns = std::move(insp.protected_id_columns);
                preview.sample_rows = std::move(insp.sample_rows);
            }
            return preview;
        }

        case SourceFormat::DuckDb: {
            if (engine_ == nullptr) {
                return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法预览 DuckDB 文件");
            }
            std::string alias = generate_id("_ext_ddb");
            AURRY_TRY_VOID(engine_->execute_ddl("ATTACH " + quote_literal(path) + " AS " +
                                                quote_ident(alias) + " (READ_ONLY)"));
            DuckDbDetachGuard detach_guard{engine_, alias};

            std::string cat_sql =
                "SELECT table_name FROM information_schema.tables "
                "WHERE table_catalog = " +
                quote_literal(alias) +
                " AND table_schema = 'main' AND table_name NOT LIKE '_aurry_%' "
                "ORDER BY table_name";
            AURRY_TRY(cat_res, engine_->execute_sync(cat_sql, 10000));

            for (const auto& r : cat_res.rows) {
                if (!r.empty() && !r[0].is_null && !r[0].text.empty()) {
                    preview.sub_tables.push_back(r[0].text);
                }
            }
            preview.supports_external_view = false;

            if (!preview.sub_tables.empty()) {
                std::string selected = preview.sub_tables.front();
                if (!xlsx_hint.sheet_name.empty() &&
                    std::find(preview.sub_tables.begin(), preview.sub_tables.end(),
                              xlsx_hint.sheet_name) != preview.sub_tables.end()) {
                    selected = xlsx_hint.sheet_name;
                }
                std::string data_sql = "SELECT * FROM " + quote_ident(alias) + ".\"main\"." +
                                       quote_ident(selected) + " LIMIT " +
                                       std::to_string(std::max<int32_t>(1, max_sample_rows));
                AURRY_TRY(tbl, engine_->execute_sync(data_sql, max_sample_rows));
                preview.columns = std::move(tbl.columns);
                preview.sample_rows = std::move(tbl.rows);
                detect_code_like_columns(preview.columns, preview.sample_rows,
                                         preview.protected_id_columns);
            }
            return preview;
        }

        case SourceFormat::FolderBatch:
            return Error::make(ErrorCode::InvalidArgument, "该路径为目录，请调用文件夹批量预览接口");

        case SourceFormat::ClipboardText:
            return Error::make(ErrorCode::InvalidArgument, "剪贴板文本请调用文本预览接口");

        case SourceFormat::Auto:
            break;
    }

    return Error::make(ErrorCode::FormatError, "无法识别该源数据文件格式", std::string(path));
}

Result<ImportPreview> IngestService::preview_text(
    std::string_view text,
    const CsvImportOptions& hint,
    int32_t max_sample_rows) {
    if (is_blank_utf8_text(text)) {
        return Error::make(ErrorCode::InvalidArgument, "剪贴板文本为空，请先粘贴表格数据");
    }

    AURRY_TRY(tmp_file, write_inline_text_to_temp_file(engine_, text));

    CsvImportOptions effective_hint = hint;
    effective_hint.encoding =
        has_utf8_bom_prefix(text) ? FileEncoding::Utf8Bom : FileEncoding::Utf8;

    AURRY_TRY(sniff, sniff_csv_with_duckdb(engine_, tmp_file.path.string(), effective_hint,
                                           max_sample_rows, true, effective_hint.encoding));

    ImportPreview preview;
    preview.detected_format = SourceFormat::ClipboardText;
    preview.detected_encoding = sniff.detected_encoding;
    preview.detected_delimiter = sniff.delimiter;
    preview.suggested_skip_rows = sniff.skip_rows;
    preview.protected_id_columns = std::move(sniff.protected_id_columns);
    preview.columns = std::move(sniff.columns);
    preview.sample_rows = std::move(sniff.sample_rows);
    preview.supports_external_view = false;
    return preview;
}

Result<FolderPreview> IngestService::preview_folder(std::string_view dir_path,
                                                    const FolderImportOptions& opts) {
    AURRY_TRY(matched_files, scan_folder_matched_files(dir_path, opts));

    FolderPreview out;
    out.directory = std::string(dir_path);
    out.matched_files = std::move(matched_files);

    if (!out.matched_files.empty()) {
        out.detected_format = detect_format(out.matched_files.front());
        const size_t probe_files = std::min<size_t>(out.matched_files.size(), 10);
        for (size_t i = 0; i < probe_files; ++i) {
            auto prev = preview_file(out.matched_files[i], opts.csv_options, {}, 50);
            if (prev) {
                merge_column_schemas(out.unified_columns, prev->columns);
            }
        }
        if (opts.add_source_file_column) {
            bool has_src = std::any_of(out.unified_columns.begin(), out.unified_columns.end(),
                                       [](const ColumnSchema& c) { return c.name == "_source_file"; });
            if (!has_src) {
                out.unified_columns.push_back(
                    ColumnSchema{"_source_file", "VARCHAR", LogicalCategory::Text, false, false});
            }
        }
    }

    return out;
}

Result<ImportResult> IngestService::import_data(const ImportRequest& req,
                                                ProgressCallback on_progress) {
    if (engine_ == nullptr) {
        return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法导入数据");
    }

    const auto t0 = std::chrono::steady_clock::now();

    // 剪贴板内联文本模式：无需磁盘源路径，通过 RAII 临时文件直接复用 CSV 托管入库链路
    const bool is_clipboard =
        (req.format == SourceFormat::ClipboardText) ||
        (req.format == SourceFormat::Auto && req.path.empty() && !req.inline_text.empty());
    if (is_clipboard) {
        if (req.mode == ImportMode::ExternalView) {
            return Error::make(ErrorCode::InvalidArgument,
                               "剪贴板粘贴数据不支持外部零拷贝视图，请使用托管入库模式");
        }
        if (is_blank_utf8_text(req.inline_text)) {
            return Error::make(ErrorCode::InvalidArgument, "剪贴板文本为空，请先粘贴表格数据");
        }
        std::string target_name =
            req.target_name.empty() ? std::string("clipboard_table") : req.target_name;
        AURRY_TRY_VOID(check_target_conflict(engine_, target_name, req.replace_if_exists));

        AURRY_TRY(tmp_clip, write_inline_text_to_temp_file(engine_, req.inline_text));

        ImportRequest csv_req = req;
        csv_req.path = tmp_clip.path.string();
        csv_req.target_name = std::move(target_name);
        csv_req.format = SourceFormat::Csv;
        csv_req.mode = ImportMode::ManagedTable;
        csv_req.csv.encoding =
            has_utf8_bom_prefix(req.inline_text) ? FileEncoding::Utf8Bom : FileEncoding::Utf8;
        return import_data(csv_req, std::move(on_progress));
    }

    if (req.path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "导入源路径不能为空");
    }

    std::error_code ec;
    fs::path src_path(req.path);
    if (!fs::exists(src_path, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "导入源文件或目录不存在", req.path);
    }

    const SourceFormat fmt =
        (req.format == SourceFormat::Auto) ? detect_format(req.path) : req.format;
    const std::string replace_kw = req.replace_if_exists ? "CREATE OR REPLACE " : "CREATE ";

    const bool is_multi_table_batch =
        (fmt == SourceFormat::Xlsx &&
         req.xlsx.multi_sheet_mode == MultiSheetMode::SeparateTables) ||
        ((fmt == SourceFormat::Sqlite || fmt == SourceFormat::DuckDb) &&
         !req.batch_sub_tables.empty());

    std::string target_name = req.target_name;
    if (!is_multi_table_batch) {
        if (target_name.empty()) {
            target_name = sanitize_table_name(src_path.stem().string());
        }
        AURRY_TRY_VOID(check_target_conflict(engine_, target_name, req.replace_if_exists));
    }

    if (on_progress && !on_progress(0.02, "正在校验数据源与模式...")) {
        return Error::make(ErrorCode::Cancelled, "用户已取消导入");
    }

    switch (fmt) {
        case SourceFormat::Csv: {
            if (req.mode == ImportMode::ExternalView && req.csv.store_rejects) {
                return Error::make(
                    ErrorCode::InvalidArgument,
                    "外部零拷贝视图不支持异常行拒收表（store_rejects），请使用托管入库模式");
            }

            FileEncoding enc = req.csv.encoding;
            if (enc == FileEncoding::Auto) {
                AURRY_TRY(det, EncodingDetector::detect_from_file(req.path));
                enc = det.encoding;
            }
            const bool is_utf8 = (enc == FileEncoding::Utf8 || enc == FileEncoding::Utf8Bom);

            if (req.mode == ImportMode::ExternalView) {
                if (!is_utf8) {
                    return Error::make(
                        ErrorCode::InvalidArgument,
                        "非 UTF-8 编码文件（GBK/GB18030/UTF-16）需经流式转码，请使用托管入库模式");
                }
                AURRY_TRY(sniff, sniff_csv_with_duckdb(engine_, req.path, req.csv, 0, true, enc));
                std::string reader_sql = build_duckdb_read_csv_expr(req.path, sniff, req.csv);
                std::string ddl = replace_kw + "VIEW " + quote_ident(target_name) +
                                  " AS SELECT * FROM " + reader_sql;
                AURRY_TRY_VOID(engine_->execute_ddl(ddl));

                AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "外部 CSV 链接视图创建完成");
                return ImportResult{target_name,
                                    ImportMode::ExternalView,
                                    -1,
                                    static_cast<int32_t>(desc.size()),
                                    elapsed_ms,
                                    std::move(sniff.protected_id_columns),
                                    std::vector<std::string>{target_name}};
            }

            // ManagedTable 模式
            TempFileGuard tmp_utf8;
            std::string actual_csv_path = req.path;

            if (!is_utf8) {
                // 流式 256KB 分块转码 GBK/GB18030/UTF-16 -> 会话临时 UTF-8 文件（O(1) 内存）
                auto tmp_dir = resolve_temp_dir(engine_);
                tmp_utf8 = TempFileGuard(tmp_dir / (generate_id("aurry_utf8") + ".csv"));
                ProgressCallback sub_cb;
                if (on_progress) {
                    sub_cb = [&](double p, std::string_view msg) -> bool {
                        return on_progress(0.05 + 0.55 * std::clamp(p, 0.0, 1.0), msg);
                    };
                }
                AURRY_TRY(written_bytes,
                          EncodingDetector::transcode_file_to_utf8(
                              req.path, tmp_utf8.path.string(), enc, sub_cb));
                (void)written_bytes;
                actual_csv_path = tmp_utf8.path.string();
            }

            AURRY_TRY(sniff,
                      sniff_csv_with_duckdb(engine_, actual_csv_path, req.csv, 0, true, enc));

            if (on_progress && !on_progress(0.65, "正在将 CSV 流式写入托管数据表...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消导入");
            }

            std::string rejects_table;
            std::string tmp_rejects_table;
            if (req.csv.store_rejects) {
                rejects_table = resolve_rejects_table_name(target_name, req.csv);
                tmp_rejects_table = generate_id("_aurry_tmp_rej");
            }

            std::string reader_sql =
                build_duckdb_read_csv_expr(actual_csv_path, sniff, req.csv, tmp_rejects_table);
            std::string ddl = replace_kw + "TABLE " + quote_ident(target_name) +
                              " AS SELECT * FROM " + reader_sql;
            append_promote_rejects_ddl(ddl, tmp_rejects_table, rejects_table,
                                       req.replace_if_exists);
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

            int64_t rejected_cnt = 0;
            if (!rejects_table.empty()) {
                rejected_cnt = query_rejects_row_count(engine_, rejects_table);
            }

            AURRY_TRY(row_cnt, engine_->count_rows("SELECT * FROM " + quote_ident(target_name)));
            AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "CSV 托管导入完成");
            return ImportResult{target_name,
                                ImportMode::ManagedTable,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                std::move(sniff.protected_id_columns),
                                std::vector<std::string>{target_name},
                                rejected_cnt,
                                std::move(rejects_table)};
        }

        case SourceFormat::Xlsx: {
            if (req.mode == ImportMode::ExternalView) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "Excel (.xlsx) 文件暂不支持外部零拷贝视图，请使用托管入库模式");
            }
            AURRY_TRY(reader, XlsxReader::open(req.path));

            std::vector<std::string> all_sheets;
            all_sheets.reserve(reader.sheets().size());
            for (const auto& s : reader.sheets()) {
                all_sheets.push_back(s.name);
            }

            if (req.xlsx.multi_sheet_mode == MultiSheetMode::UnionAll) {
                AURRY_TRY(target_sheets,
                          resolve_selected_names(all_sheets, req.xlsx.selected_sheets,
                                                 "Excel 工作簿中不存在指定工作表"));
                if (target_sheets.empty()) {
                    return Error::make(ErrorCode::NotFound, "Excel 工作簿中未找到任何可导入的工作表");
                }

                std::vector<TempTableGuard> temp_tables;
                std::vector<std::string> select_parts;
                std::vector<std::string> all_protected_ids;
                std::unordered_set<std::string> seen_protected;
                std::vector<ImportWarning> all_warnings;

                const size_t total_sheets = target_sheets.size();
                for (size_t i = 0; i < total_sheets; ++i) {
                    const std::string& sheet_name = target_sheets[i];
                    const double base_p =
                        0.05 + 0.75 * (static_cast<double>(i) /
                                       static_cast<double>(std::max<size_t>(1, total_sheets)));
                    const double next_p =
                        0.05 + 0.75 * (static_cast<double>(i + 1) /
                                       static_cast<double>(std::max<size_t>(1, total_sheets)));
                    if (on_progress &&
                        !on_progress(base_p, "正在流式读取 Excel 工作表: " + sheet_name)) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 多表合并导入");
                    }

                    XlsxImportOptions sh_opts = req.xlsx;
                    sh_opts.sheet_name = sheet_name;
                    AURRY_TRY(schema_res, reader.infer_sheet_schema(sh_opts, 2000));
                    if (schema_res.columns.empty()) {
                        if (!req.xlsx.selected_sheets.empty()) {
                            return Error::make(ErrorCode::FormatError,
                                               "所选 Excel 工作表不包含任何有效列", sheet_name);
                        }
                        continue;
                    }

                    for (const auto& pid : schema_res.protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }

                    std::string tmp_tbl = generate_id("_aurry_tmp_sh_" + std::to_string(i));
                    temp_tables.emplace_back(engine_, tmp_tbl);

                    ProgressCallback sub_cb;
                    if (on_progress) {
                        sub_cb = [&](double p, std::string_view msg) -> bool {
                            double scaled =
                                (p < 0.0) ? -1.0
                                          : (base_p + (next_p - base_p) * std::clamp(p, 0.0, 1.0));
                            return on_progress(scaled, msg);
                        };
                    }

                    auto stream_res = stream_xlsx_sheet_with_widening(
                        engine_, reader, sh_opts, schema_res.columns, tmp_tbl, true, sub_cb,
                        all_warnings);
                    if (!stream_res) {
                        return stream_res.error();
                    }

                    std::string sel = "SELECT *";
                    if (req.xlsx.add_source_sheet_column) {
                        bool has_src_col = std::any_of(
                            schema_res.columns.begin(), schema_res.columns.end(),
                            [](const ColumnSchema& c) { return c.name == "_source_sheet"; });
                        if (has_src_col) {
                            sel = "SELECT * EXCLUDE (\"_source_sheet\")";
                        }
                        sel += ", " + quote_literal(sheet_name) + " AS \"_source_sheet\"";
                    }
                    sel += " FROM " + quote_ident(tmp_tbl);
                    select_parts.push_back(std::move(sel));
                }

                if (select_parts.empty()) {
                    return Error::make(ErrorCode::FormatError, "所选 Excel 工作表不包含任何有效列");
                }

                if (on_progress &&
                    !on_progress(0.85, "正在执行 UNION ALL BY NAME 合并多工作表...")) {
                    return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 多表合并导入");
                }

                std::string combined_sql;
                for (size_t i = 0; i < select_parts.size(); ++i) {
                    if (i > 0) combined_sql += "\nUNION ALL BY NAME\n";
                    combined_sql += "(" + select_parts[i] + ")";
                }

                std::string ddl = replace_kw + "TABLE " + quote_ident(target_name) + " AS\n" +
                                  combined_sql;
                AURRY_TRY_VOID(engine_->execute_ddl(ddl));

                AURRY_TRY(row_cnt, engine_->count_rows("SELECT * FROM " + quote_ident(target_name)));
                AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));

                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "Excel 多工作表合并完成");
                return ImportResult{target_name,
                                    ImportMode::ManagedTable,
                                    row_cnt,
                                    static_cast<int32_t>(desc.size()),
                                    elapsed_ms,
                                    std::move(all_protected_ids),
                                    std::vector<std::string>{target_name},
                                    0,
                                    {},
                                    std::move(all_warnings)};
            }

            if (req.xlsx.multi_sheet_mode == MultiSheetMode::SeparateTables) {
                AURRY_TRY(target_sheets,
                          resolve_selected_names(all_sheets, req.xlsx.selected_sheets,
                                                 "Excel 工作簿中不存在指定工作表"));
                if (target_sheets.empty()) {
                    return Error::make(ErrorCode::NotFound, "Excel 工作簿中未找到任何可导入的工作表");
                }

                AURRY_TRY(dest_names, resolve_batch_target_names(req.target_name, target_sheets));
                for (const auto& dest : dest_names) {
                    AURRY_TRY_VOID(check_target_conflict(engine_, dest, req.replace_if_exists));
                }

                std::vector<std::string> created_relations;
                std::vector<std::string> all_protected_ids;
                std::unordered_set<std::string> seen_protected;
                std::vector<ImportWarning> all_warnings;
                int64_t total_rows = 0;
                int32_t first_col_count = 0;

                const size_t total_sheets = target_sheets.size();
                for (size_t i = 0; i < total_sheets; ++i) {
                    const std::string& sheet_name = target_sheets[i];
                    const std::string& dest_name = dest_names[i];
                    const double base_p =
                        0.05 + 0.90 * (static_cast<double>(i) /
                                       static_cast<double>(std::max<size_t>(1, total_sheets)));
                    const double next_p =
                        0.05 + 0.90 * (static_cast<double>(i + 1) /
                                       static_cast<double>(std::max<size_t>(1, total_sheets)));
                    if (on_progress &&
                        !on_progress(base_p, "正在导入工作表: " + sheet_name)) {
                        drop_tables_quietly(engine_, created_relations);
                        return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 多表批量导入");
                    }

                    XlsxImportOptions sh_opts = req.xlsx;
                    sh_opts.sheet_name = sheet_name;
                    auto schema_res = reader.infer_sheet_schema(sh_opts, 2000);
                    if (!schema_res) {
                        drop_tables_quietly(engine_, created_relations);
                        return schema_res.error();
                    }
                    if (schema_res->columns.empty()) {
                        if (!req.xlsx.selected_sheets.empty()) {
                            drop_tables_quietly(engine_, created_relations);
                            return Error::make(ErrorCode::FormatError,
                                               "所选 Excel 工作表不包含任何有效列", sheet_name);
                        }
                        continue;
                    }

                    ProgressCallback sub_cb;
                    if (on_progress) {
                        sub_cb = [&](double p, std::string_view msg) -> bool {
                            double scaled =
                                (p < 0.0) ? -1.0
                                          : (base_p + (next_p - base_p) * std::clamp(p, 0.0, 1.0));
                            return on_progress(scaled, msg);
                        };
                    }

                    auto stream_res = stream_xlsx_sheet_with_widening(
                        engine_, reader, sh_opts, schema_res->columns, dest_name,
                        req.replace_if_exists, sub_cb, all_warnings);
                    if (!stream_res) {
                        (void)engine_->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_name));
                        drop_tables_quietly(engine_, created_relations);
                        return stream_res.error();
                    }

                    if (created_relations.empty()) {
                        first_col_count = static_cast<int32_t>(schema_res->columns.size());
                    }
                    total_rows += *stream_res;
                    created_relations.push_back(dest_name);
                    for (const auto& pid : schema_res->protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }
                }

                if (created_relations.empty()) {
                    return Error::make(ErrorCode::FormatError, "所选 Excel 工作表不包含任何有效列");
                }

                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "Excel 多工作表批量导入完成");
                std::string primary_rel = created_relations.front();
                return ImportResult{std::move(primary_rel),
                                    ImportMode::ManagedTable,
                                    total_rows,
                                    first_col_count,
                                    elapsed_ms,
                                    std::move(all_protected_ids),
                                    std::move(created_relations),
                                    0,
                                    {},
                                    std::move(all_warnings)};
            }

            // Single 模式（默认，完全向后兼容）
            AURRY_TRY(schema_res, reader.infer_sheet_schema(req.xlsx, 2000));
            if (schema_res.columns.empty()) {
                return Error::make(ErrorCode::FormatError, "所选 Excel 工作表不包含任何有效列");
            }

            if (on_progress && !on_progress(0.1, "正在创建目标数据表并流式写入 Excel 数据...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 导入");
            }

            ProgressCallback sub_cb;
            if (on_progress) {
                sub_cb = [&](double p, std::string_view msg) -> bool {
                    double scaled = (p < 0.0) ? -1.0 : (0.1 + 0.88 * std::clamp(p, 0.0, 1.0));
                    return on_progress(scaled, msg);
                };
            }

            std::vector<ImportWarning> xlsx_warnings;
            auto stream_res = stream_xlsx_sheet_with_widening(
                engine_, reader, req.xlsx, schema_res.columns, target_name, req.replace_if_exists,
                sub_cb, xlsx_warnings);
            if (!stream_res) {
                (void)engine_->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(target_name));
                return stream_res.error();
            }

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "Excel 导入完成");
            return ImportResult{target_name,
                                ImportMode::ManagedTable,
                                *stream_res,
                                static_cast<int32_t>(schema_res.columns.size()),
                                elapsed_ms,
                                std::move(schema_res.protected_id_columns),
                                std::vector<std::string>{target_name},
                                0,
                                {},
                                std::move(xlsx_warnings)};
        }

        case SourceFormat::Parquet: {
            std::string reader_sql =
                "read_parquet(" + quote_literal(req.path) + ", hive_partitioning = true)";
            const bool is_view = (req.mode == ImportMode::ExternalView);
            std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                              quote_ident(target_name) + " AS SELECT * FROM " + reader_sql;
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

            AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
            // O(1) 通过 parquet_file_metadata 页脚元数据获取精确行数（无需扫描列数据）
            int64_t row_cnt = -1;
            if (auto meta_cnt = query_parquet_metadata_row_count(engine_, {req.path})) {
                row_cnt = *meta_cnt;
            } else if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                row_cnt = *r;
            }
            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "Parquet 导入完成");
            return ImportResult{target_name,
                                req.mode,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                {},
                                std::vector<std::string>{target_name}};
        }

        case SourceFormat::Json: {
            std::string reader_sql = "read_json_auto(" + quote_literal(req.path) + ")";
            const bool is_view = (req.mode == ImportMode::ExternalView);
            std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                              quote_ident(target_name) + " AS SELECT * FROM " + reader_sql;
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

            AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
            int64_t row_cnt = -1;
            if (!is_view) {
                if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                    row_cnt = *r;
                }
            }
            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "JSON 导入完成");
            return ImportResult{target_name,
                                req.mode,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                {},
                                std::vector<std::string>{target_name}};
        }

        case SourceFormat::Sqlite: {
            if (req.mode == ImportMode::ExternalView) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "离线环境下 SQLite 文件需通过流式读取导入，请使用托管入库模式");
            }
            SqliteDbGuard db_guard;
            if (sqlite3_open_v2(req.path.c_str(), &db_guard.db, SQLITE_OPEN_READONLY, nullptr) !=
                SQLITE_OK) {
                std::string detail = db_guard.db ? sqlite3_errmsg(db_guard.db) : "无法打开文件";
                return Error::make(ErrorCode::IoError, "无法以只读方式打开 SQLite 数据库", detail);
            }

            AURRY_TRY(tables, list_sqlite_tables(db_guard.db));
            if (tables.empty()) {
                return Error::make(ErrorCode::NotFound, "SQLite 数据库中未找到任何可导入的数据表");
            }

            if (!req.batch_sub_tables.empty()) {
                AURRY_TRY(selected_tables,
                          resolve_selected_names(tables, req.batch_sub_tables,
                                                 "SQLite 数据库中不存在指定的数据表"));
                AURRY_TRY(dest_names,
                          resolve_batch_target_names(req.target_name, selected_tables));
                for (const auto& dest : dest_names) {
                    AURRY_TRY_VOID(check_target_conflict(engine_, dest, req.replace_if_exists));
                }

                std::vector<std::string> created_relations;
                std::vector<std::string> all_protected_ids;
                std::unordered_set<std::string> seen_protected;
                std::vector<ImportWarning> all_warnings;
                int64_t total_rows = 0;
                int32_t first_col_count = 0;

                const size_t total_tables = selected_tables.size();
                for (size_t i = 0; i < total_tables; ++i) {
                    const std::string& src_tbl = selected_tables[i];
                    const std::string& dest_tbl = dest_names[i];
                    const double base_p =
                        0.05 + 0.90 * (static_cast<double>(i) /
                                       static_cast<double>(std::max<size_t>(1, total_tables)));
                    const double next_p =
                        0.05 + 0.90 * (static_cast<double>(i + 1) /
                                       static_cast<double>(std::max<size_t>(1, total_tables)));
                    if (on_progress &&
                        !on_progress(base_p, "正在导入 SQLite 数据表: " + src_tbl)) {
                        drop_tables_quietly(engine_, created_relations);
                        return Error::make(ErrorCode::Cancelled, "用户已取消 SQLite 批量导入");
                    }

                    ProgressCallback sub_cb;
                    if (on_progress) {
                        sub_cb = [&](double p, std::string_view msg) -> bool {
                            double scaled =
                                (p < 0.0) ? -1.0
                                          : (base_p + (next_p - base_p) * std::clamp(p, 0.0, 1.0));
                            return on_progress(scaled, msg);
                        };
                    }

                    auto st = stream_sqlite_table_to_duckdb(engine_, db_guard.db, src_tbl,
                                                            dest_tbl, req.replace_if_exists,
                                                            req.csv.protect_long_ids, sub_cb);
                    if (!st) {
                        drop_tables_quietly(engine_, created_relations);
                        return st.error();
                    }

                    if (created_relations.empty()) {
                        first_col_count = st->column_count;
                    }
                    total_rows += st->row_count;
                    created_relations.push_back(dest_tbl);
                    for (const auto& pid : st->protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }
                    for (auto& w : st->warnings) {
                        all_warnings.push_back(std::move(w));
                    }
                }

                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "SQLite 多表批量导入完成");
                std::string primary_rel = created_relations.front();
                return ImportResult{std::move(primary_rel),
                                    ImportMode::ManagedTable,
                                    total_rows,
                                    first_col_count,
                                    elapsed_ms,
                                    std::move(all_protected_ids),
                                    std::move(created_relations),
                                    0,
                                    {},
                                    std::move(all_warnings)};
            }

            std::string src_table = req.sub_table_name.empty() ? tables.front() : req.sub_table_name;
            if (std::find(tables.begin(), tables.end(), src_table) == tables.end()) {
                return Error::make(ErrorCode::NotFound, "SQLite 数据库中不存在指定的数据表",
                                   src_table);
            }

            AURRY_TRY(st, stream_sqlite_table_to_duckdb(engine_, db_guard.db, src_table,
                                                        target_name, req.replace_if_exists,
                                                        req.csv.protect_long_ids, on_progress));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "SQLite 数据表导入完成");
            return ImportResult{target_name,
                                ImportMode::ManagedTable,
                                st.row_count,
                                st.column_count,
                                elapsed_ms,
                                std::move(st.protected_id_columns),
                                std::vector<std::string>{target_name},
                                0,
                                {},
                                std::move(st.warnings)};
        }

        case SourceFormat::DuckDb: {
            if (req.mode == ImportMode::ExternalView) {
                return Error::make(ErrorCode::InvalidArgument,
                                   "外部 DuckDB 文件暂不支持零拷贝视图，请使用托管入库模式");
            }
            std::string alias = generate_id("_ext_ddb");
            AURRY_TRY_VOID(engine_->execute_ddl("ATTACH " + quote_literal(req.path) + " AS " +
                                                quote_ident(alias) + " (READ_ONLY)"));
            DuckDbDetachGuard detach_guard{engine_, alias};

            if (!req.batch_sub_tables.empty()) {
                std::string cat_sql =
                    "SELECT table_name FROM information_schema.tables "
                    "WHERE table_catalog = " +
                    quote_literal(alias) +
                    " AND table_schema = 'main' AND table_name NOT LIKE '_aurry_%' "
                    "ORDER BY table_name";
                AURRY_TRY(cat_res, engine_->execute_sync(cat_sql, 10000));

                std::vector<std::string> avail_tables;
                avail_tables.reserve(cat_res.rows.size());
                for (const auto& r : cat_res.rows) {
                    if (!r.empty() && !r[0].is_null && !r[0].text.empty()) {
                        avail_tables.push_back(r[0].text);
                    }
                }
                if (avail_tables.empty()) {
                    return Error::make(ErrorCode::NotFound,
                                       "外部 DuckDB 文件中未找到任何可导入的用户表");
                }

                AURRY_TRY(selected_tables,
                          resolve_selected_names(avail_tables, req.batch_sub_tables,
                                                 "外部 DuckDB 文件中不存在指定的数据表"));
                AURRY_TRY(dest_names,
                          resolve_batch_target_names(req.target_name, selected_tables));
                for (const auto& dest : dest_names) {
                    AURRY_TRY_VOID(check_target_conflict(engine_, dest, req.replace_if_exists));
                }

                std::vector<std::string> created_relations;
                int64_t total_rows = 0;
                int32_t first_col_count = 0;

                const size_t total_tables = selected_tables.size();
                for (size_t i = 0; i < total_tables; ++i) {
                    const std::string& src_tbl = selected_tables[i];
                    const std::string& dest_tbl = dest_names[i];
                    const double base_p =
                        0.05 + 0.90 * (static_cast<double>(i) /
                                       static_cast<double>(std::max<size_t>(1, total_tables)));
                    if (on_progress &&
                        !on_progress(base_p, "正在导入外部 DuckDB 表: " + src_tbl)) {
                        drop_tables_quietly(engine_, created_relations);
                        return Error::make(ErrorCode::Cancelled, "用户已取消 DuckDB 批量导入");
                    }

                    std::string ddl = replace_kw + "TABLE " + quote_ident(dest_tbl) +
                                      " AS SELECT * FROM " + quote_ident(alias) + ".\"main\"." +
                                      quote_ident(src_tbl);
                    auto ddl_res = engine_->execute_ddl(ddl);
                    if (!ddl_res) {
                        drop_tables_quietly(engine_, created_relations);
                        return ddl_res.error();
                    }

                    auto rc = engine_->count_rows("SELECT * FROM " + quote_ident(dest_tbl));
                    if (!rc) {
                        (void)engine_->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_tbl));
                        drop_tables_quietly(engine_, created_relations);
                        return rc.error();
                    }
                    auto desc = engine_->describe_sql("SELECT * FROM " + quote_ident(dest_tbl));
                    if (!desc) {
                        (void)engine_->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_tbl));
                        drop_tables_quietly(engine_, created_relations);
                        return desc.error();
                    }

                    if (created_relations.empty()) {
                        first_col_count = static_cast<int32_t>(desc->size());
                    }
                    total_rows += *rc;
                    created_relations.push_back(dest_tbl);
                }

                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "外部 DuckDB 多表批量导入完成");
                std::string primary_rel = created_relations.front();
                return ImportResult{std::move(primary_rel),
                                    ImportMode::ManagedTable,
                                    total_rows,
                                    first_col_count,
                                    elapsed_ms,
                                    {},
                                    std::move(created_relations)};
            }

            std::string src_table = req.sub_table_name;
            if (src_table.empty()) {
                std::string cat_sql =
                    "SELECT table_name FROM information_schema.tables "
                    "WHERE table_catalog = " +
                    quote_literal(alias) +
                    " AND table_schema = 'main' AND table_name NOT LIKE '_aurry_%' "
                    "ORDER BY table_name LIMIT 1";
                AURRY_TRY(cat_res, engine_->execute_sync(cat_sql, 1));
                if (cat_res.rows.empty() || cat_res.rows[0].empty() || cat_res.rows[0][0].is_null) {
                    return Error::make(ErrorCode::NotFound,
                                       "外部 DuckDB 文件中未找到任何可导入的用户表");
                }
                src_table = cat_res.rows[0][0].text;
            }

            std::string ddl = replace_kw + "TABLE " + quote_ident(target_name) +
                              " AS SELECT * FROM " + quote_ident(alias) + ".\"main\"." +
                              quote_ident(src_table);
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

            AURRY_TRY(row_cnt, engine_->count_rows("SELECT * FROM " + quote_ident(target_name)));
            AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "外部 DuckDB 表导入完成");
            return ImportResult{target_name,
                                ImportMode::ManagedTable,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                {},
                                std::vector<std::string>{target_name}};
        }

        case SourceFormat::FolderBatch: {
            AURRY_TRY(matched_files, scan_folder_matched_files(req.path, req.folder));
            if (matched_files.empty()) {
                return Error::make(ErrorCode::NotFound, "目录下未匹配到符合条件的数据文件",
                                   req.folder.glob_pattern);
            }

            const bool is_view = (req.mode == ImportMode::ExternalView);
            const size_t total_files = matched_files.size();

            // 检测是否全部匹配文件属于同一 DuckDB 原生多文件列表格式（Parquet / JSON / UTF-8 CSV）
            const SourceFormat first_fmt = detect_format(matched_files.front());
            bool all_same_format = true;
            for (size_t i = 1; i < total_files; ++i) {
                if (detect_format(matched_files[i]) != first_fmt) {
                    all_same_format = false;
                    break;
                }
            }

            // ------------------------------------------------------------------
            // DuckDB 2.0.1 原生多文件并行快速路径 1：同质 Parquet 文件夹
            // （read_parquet([...], union_by_name, hive_partitioning=true, filename='__aurry_src_filename')
            //   + O(1) parquet_file_metadata 精确总行数，彻底消除 N 路 UNION ALL 计划膨胀）
            // ------------------------------------------------------------------
            if (all_same_format && first_fmt == SourceFormat::Parquet) {
                if (on_progress &&
                    !on_progress(0.25, "正在通过 DuckDB 原生并行读取器合并 Parquet 文件夹...")) {
                    return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                }
                std::string reader =
                    "read_parquet(" + build_duckdb_path_list_literal(matched_files);
                if (req.folder.union_by_name) {
                    reader += ", union_by_name = true";
                }
                reader += ", hive_partitioning = true";
                if (req.folder.add_source_file_column) {
                    reader += ", filename = '__aurry_src_filename'";
                }
                reader += ")";

                bool has_src_col = false;
                if (req.folder.add_source_file_column) {
                    if (auto probe = engine_->describe_sql("SELECT * FROM " + reader); probe.has_value()) {
                        has_src_col = std::any_of(
                            probe->begin(), probe->end(),
                            [](const ColumnSchema& c) { return c.name == "_source_file"; });
                    }
                }
                std::string select_sql = build_native_folder_select_sql(
                    reader, req.folder.add_source_file_column, has_src_col);
                std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                                  quote_ident(target_name) + " AS\n" + select_sql;
                AURRY_TRY_VOID(engine_->execute_ddl(ddl));

                AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
                int64_t row_cnt = -1;
                if (auto meta_cnt = query_parquet_metadata_row_count(engine_, matched_files)) {
                    row_cnt = *meta_cnt;
                } else if (!is_view) {
                    if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                        row_cnt = *r;
                    }
                }
                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "Parquet 文件夹原生并行合并完成");
                return ImportResult{target_name,
                                    req.mode,
                                    row_cnt,
                                    static_cast<int32_t>(desc.size()),
                                    elapsed_ms,
                                    {},
                                    std::vector<std::string>{target_name}};
            }

            // ------------------------------------------------------------------
            // DuckDB 2.0.1 原生多文件并行快速路径 2：同质 JSON / NDJSON 文件夹
            // （read_json_auto([...], union_by_name, filename='__aurry_src_filename')）
            // ------------------------------------------------------------------
            if (all_same_format && first_fmt == SourceFormat::Json) {
                if (on_progress &&
                    !on_progress(0.25, "正在通过 DuckDB 原生并行读取器合并 JSON 文件夹...")) {
                    return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                }
                std::string reader =
                    "read_json_auto(" + build_duckdb_path_list_literal(matched_files);
                if (req.folder.union_by_name) {
                    reader += ", union_by_name = true";
                }
                if (req.folder.add_source_file_column) {
                    reader += ", filename = '__aurry_src_filename'";
                }
                reader += ")";

                bool has_src_col = false;
                if (req.folder.add_source_file_column) {
                    if (auto probe = engine_->describe_sql("SELECT * FROM " + reader); probe.has_value()) {
                        has_src_col = std::any_of(
                            probe->begin(), probe->end(),
                            [](const ColumnSchema& c) { return c.name == "_source_file"; });
                    }
                }
                std::string select_sql = build_native_folder_select_sql(
                    reader, req.folder.add_source_file_column, has_src_col);
                std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                                  quote_ident(target_name) + " AS\n" + select_sql;
                AURRY_TRY_VOID(engine_->execute_ddl(ddl));

                AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
                int64_t row_cnt = -1;
                if (!is_view) {
                    if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                        row_cnt = *r;
                    }
                }
                const double elapsed_ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                        .count();
                if (on_progress) on_progress(1.0, "JSON 文件夹原生并行合并完成");
                return ImportResult{target_name,
                                    req.mode,
                                    row_cnt,
                                    static_cast<int32_t>(desc.size()),
                                    elapsed_ms,
                                    {},
                                    std::vector<std::string>{target_name}};
            }

            if (is_view && req.folder.csv_options.store_rejects) {
                return Error::make(
                    ErrorCode::InvalidArgument,
                    "外部零拷贝视图不支持异常行拒收表（store_rejects），请使用托管入库模式");
            }

            // 跨原生多文件探测与通用回退路径共享 CSV 嗅探与转码结果，保证每个 CSV 文件最多嗅探与转码一次
            struct CachedCsvEntry {
                CsvSniffResult sniff;
                std::string read_path;
            };
            std::vector<TempFileGuard> temp_files;
            std::unordered_map<std::string, CachedCsvEntry> csv_cache;

            auto get_or_prepare_csv = [&](const std::string& fpath) -> Result<const CachedCsvEntry*> {
                if (auto it = csv_cache.find(fpath); it != csv_cache.end()) {
                    return &it->second;
                }
                const std::string fname = fs::path(fpath).filename().string();
                FileEncoding enc = req.folder.csv_options.encoding;
                if (enc == FileEncoding::Auto) {
                    AURRY_TRY(det, EncodingDetector::detect_from_file(fpath));
                    enc = det.encoding;
                }
                const bool is_utf8 = (enc == FileEncoding::Utf8 || enc == FileEncoding::Utf8Bom);
                std::string read_path = fpath;
                if (!is_utf8) {
                    if (is_view) {
                        return Error::make(
                            ErrorCode::InvalidArgument,
                            "目录中包含非 UTF-8 编码文件（GBK/GB18030/UTF-16），批量视图不支持转码，请使用托管入库模式",
                            fname);
                    }
                    auto tmp_dir = resolve_temp_dir(engine_);
                    TempFileGuard tg(tmp_dir / (generate_id("aurry_batch_utf8") + ".csv"));
                    AURRY_TRY(wb, EncodingDetector::transcode_file_to_utf8(
                                      fpath, tg.path.string(), enc));
                    (void)wb;
                    read_path = tg.path.string();
                    temp_files.push_back(std::move(tg));
                }
                AURRY_TRY(sniff, sniff_csv_with_duckdb(engine_, read_path, req.folder.csv_options,
                                                       0, /*already_utf8=*/true, enc));
                auto [it, _] = csv_cache.emplace(
                    fpath, CachedCsvEntry{std::move(sniff), std::move(read_path)});
                return &it->second;
            };

            // ------------------------------------------------------------------
            // DuckDB 2.0.1 原生多文件并行快速路径 3：同质纯 UTF-8 CSV 文件夹
            // （统一分隔符/引号/转义/注释/表头/跳过行且全员 UTF-8 时，合并全员长编码 VARCHAR 与 DECIMAL(w,s)
            //   直接调用单条 read_csv([...], union_by_name, filename='__aurry_src_filename', types={...})；
            //   注意 DuckDB 2.0.1 不允许同时开启 union_by_name 与 rejects_table，此时自动回退至逐文件 UNION ALL BY NAME 路径）
            // ------------------------------------------------------------------
            const bool allow_native_multi_csv_rejects =
                !(req.folder.csv_options.store_rejects && req.folder.union_by_name);
            if (all_same_format && first_fmt == SourceFormat::Csv && allow_native_multi_csv_rejects) {
                const CsvSniffResult* base_sniff = nullptr;
                bool can_use_native_multi_csv = true;
                std::vector<std::string> union_protected_ids;
                std::unordered_set<std::string> seen_union_protected;
                std::unordered_map<std::string, std::string> merged_decimal_types;
                std::unordered_set<std::string> non_decimal_cols;
                bool any_has_source_file_col = false;

                for (size_t i = 0; i < total_files; ++i) {
                    const std::string& fpath = matched_files[i];
                    if (on_progress) {
                        double p = 0.05 + 0.35 * (static_cast<double>(i) /
                                                  static_cast<double>(std::max<size_t>(1, total_files)));
                        if (!on_progress(p, "正在探测 CSV 编码与长编码保护列...")) {
                            return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                        }
                    }
                    AURRY_TRY(entry, get_or_prepare_csv(fpath));
                    const CsvSniffResult& sniff = entry->sniff;
                    const bool is_utf8 = (sniff.detected_encoding == FileEncoding::Utf8 ||
                                          sniff.detected_encoding == FileEncoding::Utf8Bom);
                    for (const auto& col : sniff.columns) {
                        if (col.is_code_like && seen_union_protected.insert(col.name).second) {
                            union_protected_ids.push_back(col.name);
                        }
                        if (col.name == "_source_file") {
                            any_has_source_file_col = true;
                        }
                        if (!col.is_code_like && is_decimal_duckdb_type(col.duckdb_type)) {
                            if (!non_decimal_cols.contains(col.name)) {
                                auto it = merged_decimal_types.find(col.name);
                                if (it == merged_decimal_types.end()) {
                                    merged_decimal_types.emplace(col.name, col.duckdb_type);
                                } else {
                                    size_t w1 = 18, s1 = 2, w2 = 18, s2 = 2;
                                    if (parse_decimal_dims(it->second, w1, s1) &&
                                        parse_decimal_dims(col.duckdb_type, w2, s2)) {
                                        const size_t ms = std::max(s1, s2);
                                        const size_t mi = std::max(w1 - s1, w2 - s2);
                                        const size_t mw = std::min<size_t>(38, std::max<size_t>(18, mi + ms));
                                        it->second = "DECIMAL(" + std::to_string(mw) + "," +
                                                     std::to_string(ms) + ")";
                                    }
                                }
                            }
                        } else if (col.category != LogicalCategory::Integer) {
                            non_decimal_cols.insert(col.name);
                            merged_decimal_types.erase(col.name);
                        }
                    }
                    for (const auto& pid : sniff.protected_id_columns) {
                        if (seen_union_protected.insert(pid).second) {
                            union_protected_ids.push_back(pid);
                        }
                    }
                    if (!is_utf8 || !sniff.has_header) {
                        can_use_native_multi_csv = false;
                    } else if (base_sniff != nullptr) {
                        if (sniff.delimiter != base_sniff->delimiter ||
                            sniff.quote_char != base_sniff->quote_char ||
                            sniff.escape_char != base_sniff->escape_char ||
                            sniff.comment_char != base_sniff->comment_char ||
                            sniff.skip_rows != base_sniff->skip_rows) {
                            can_use_native_multi_csv = false;
                        }
                    } else {
                        base_sniff = &sniff;
                    }
                    if (!can_use_native_multi_csv) {
                        break; // 尽早退出并复用已缓存的嗅探/转码结果进入回退路径
                    }
                }

                if (can_use_native_multi_csv && base_sniff != nullptr) {
                    if (on_progress &&
                        !on_progress(0.55, "正在通过 DuckDB 原生多文件 CSV 读取器并行合并...")) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                    }
                    std::string rejects_table;
                    std::string tmp_rejects_table;
                    if (!is_view && req.folder.csv_options.store_rejects) {
                        rejects_table =
                            resolve_rejects_table_name(target_name, req.folder.csv_options);
                        tmp_rejects_table = generate_id("_aurry_tmp_rej");
                    }
                    std::string reader = build_duckdb_multi_csv_expr(
                        matched_files, *base_sniff, req.folder.csv_options,
                        union_protected_ids, merged_decimal_types, req.folder.union_by_name,
                        req.folder.add_source_file_column, tmp_rejects_table);
                    std::string select_sql = build_native_folder_select_sql(
                        reader, req.folder.add_source_file_column, any_has_source_file_col);
                    std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                                      quote_ident(target_name) + " AS\n" + select_sql;
                    append_promote_rejects_ddl(ddl, tmp_rejects_table, rejects_table,
                                               req.replace_if_exists);
                    AURRY_TRY_VOID(engine_->execute_ddl(ddl));

                    int64_t rejected_cnt = 0;
                    if (!rejects_table.empty()) {
                        rejected_cnt = query_rejects_row_count(engine_, rejects_table);
                    }

                    AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
                    int64_t row_cnt = -1;
                    if (!is_view) {
                        if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                            row_cnt = *r;
                        }
                    }
                    const double elapsed_ms =
                        std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
                    if (on_progress) on_progress(1.0, "CSV 文件夹原生并行合并完成");
                    return ImportResult{target_name,
                                        req.mode,
                                        row_cnt,
                                        static_cast<int32_t>(desc.size()),
                                        elapsed_ms,
                                        std::move(union_protected_ids),
                                        std::vector<std::string>{target_name},
                                        rejected_cnt,
                                        std::move(rejects_table)};
                }
            }

            // ------------------------------------------------------------------
            // 通用安全回退路径：混合编码（含 GBK/GB18030/UTF-16）、混合格式或 XLSX 文件夹
            // 阶段 1：复用缓存嗅探全部 CSV 并计算跨文件 protect_long_ids 并集
            // 阶段 2：按统一的长编码 VARCHAR 保护集合构造逐文件读取表达式并合并入库
            // ------------------------------------------------------------------
            const std::string union_op =
                req.folder.union_by_name ? "\nUNION ALL BY NAME\n" : "\nUNION ALL\n";

            std::vector<TempTableGuard> temp_tables;
            std::vector<std::string> select_parts;
            std::vector<std::string> all_protected_ids;
            std::unordered_set<std::string> seen_protected;
            std::vector<ImportWarning> folder_warnings;

            std::string fallback_rejects_table;
            std::string fallback_tmp_rejects_table;
            if (!is_view && req.folder.csv_options.store_rejects) {
                fallback_rejects_table =
                    resolve_rejects_table_name(target_name, req.folder.csv_options);
                fallback_tmp_rejects_table = generate_id("_aurry_tmp_rej");
            }

            // 阶段 1：确保所有 CSV 文件均已嗅探（命中缓存则零重复 I/O）并汇总跨文件长编码保护列
            std::vector<SourceFormat> item_formats(total_files);
            for (size_t i = 0; i < total_files; ++i) {
                const std::string& fpath = matched_files[i];
                const std::string fname = fs::path(fpath).filename().string();
                item_formats[i] = detect_format(fpath);
                if (item_formats[i] == SourceFormat::Csv) {
                    if (on_progress) {
                        double p = 0.05 + 0.35 * (static_cast<double>(i) /
                                                  static_cast<double>(std::max<size_t>(1, total_files)));
                        if (!on_progress(p, "正在准备批量合并 CSV 文件: " + fname)) {
                            return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                        }
                    }
                    AURRY_TRY(entry, get_or_prepare_csv(fpath));
                    for (const auto& col : entry->sniff.columns) {
                        if (col.is_code_like && seen_protected.insert(col.name).second) {
                            all_protected_ids.push_back(col.name);
                        }
                    }
                    for (const auto& pid : entry->sniff.protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }
                }
            }

            // 将跨文件长编码/前导零保护列并集注入统一 CSV 选项，确保回退路径下全部文件保持一致 VARCHAR 保护
            CsvImportOptions unified_csv_opts = req.folder.csv_options;
            if (unified_csv_opts.protect_long_ids) {
                std::unordered_set<std::string> forced_set(
                    unified_csv_opts.force_varchar_columns.begin(),
                    unified_csv_opts.force_varchar_columns.end());
                for (const auto& pid : all_protected_ids) {
                    if (forced_set.insert(pid).second) {
                        unified_csv_opts.force_varchar_columns.push_back(pid);
                    }
                }
            }

            // 阶段 2：按统一配置构造每个文件的 SELECT 子句
            for (size_t i = 0; i < total_files; ++i) {
                const std::string& fpath = matched_files[i];
                const std::string fname = fs::path(fpath).filename().string();
                const SourceFormat item_fmt = item_formats[i];

                if (on_progress) {
                    double p = 0.40 + 0.35 * (static_cast<double>(i) /
                                              static_cast<double>(std::max<size_t>(1, total_files)));
                    if (!on_progress(p, "正在准备批量合并文件: " + fname)) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                    }
                }

                std::string source_expr;
                if (item_fmt == SourceFormat::Csv) {
                    const auto& cached = csv_cache.at(fpath);
                    source_expr = build_duckdb_read_csv_expr(cached.read_path, cached.sniff,
                                                             unified_csv_opts,
                                                             fallback_tmp_rejects_table);
                } else if (item_fmt == SourceFormat::Parquet) {
                    source_expr = "read_parquet(" + quote_literal(fpath) + ")";
                } else if (item_fmt == SourceFormat::Json) {
                    source_expr = "read_json_auto(" + quote_literal(fpath) + ")";
                } else if (item_fmt == SourceFormat::Xlsx) {
                    if (is_view) {
                        return Error::make(
                            ErrorCode::InvalidArgument,
                            "Excel (.xlsx) 文件夹批量合并仅支持托管入库模式");
                    }
                    AURRY_TRY(reader, XlsxReader::open(fpath));
                    AURRY_TRY(schema_res, reader.infer_sheet_schema(req.xlsx, 2000));
                    for (const auto& pid : schema_res.protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }
                    std::string tmp_tbl = generate_id("_aurry_tmp_batch");
                    temp_tables.emplace_back(engine_, tmp_tbl);
                    AURRY_TRY(wr, stream_xlsx_sheet_with_widening(
                                      engine_, reader, req.xlsx, schema_res.columns, tmp_tbl, true,
                                      nullptr, folder_warnings));
                    (void)wr;
                    source_expr = quote_ident(tmp_tbl);
                } else {
                    return Error::make(ErrorCode::FormatError,
                                       "文件夹批量合并不支持该文件类型", fname);
                }

                std::string sel = "SELECT *";
                if (req.folder.add_source_file_column) {
                    sel += ", " + quote_literal(fname) + " AS \"_source_file\"";
                }
                sel += " FROM " + source_expr;
                select_parts.push_back(std::move(sel));
            }

            if (on_progress && !on_progress(0.80, "正在执行 UNION ALL BY NAME 合并入库...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
            }

            std::string combined_sql;
            for (size_t i = 0; i < select_parts.size(); ++i) {
                if (i > 0) combined_sql += union_op;
                combined_sql += "(" + select_parts[i] + ")";
            }

            std::string ddl = replace_kw + (is_view ? "VIEW " : "TABLE ") +
                              quote_ident(target_name) + " AS\n" + combined_sql;
            append_promote_rejects_ddl(ddl, fallback_tmp_rejects_table, fallback_rejects_table,
                                       req.replace_if_exists);
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

            int64_t fallback_rejected_cnt = 0;
            if (!fallback_rejects_table.empty()) {
                fallback_rejected_cnt = query_rejects_row_count(engine_, fallback_rejects_table);
            }

            AURRY_TRY(desc, engine_->describe_sql("SELECT * FROM " + quote_ident(target_name)));
            int64_t row_cnt = -1;
            if (!is_view) {
                if (auto r = engine_->count_rows("SELECT * FROM " + quote_ident(target_name))) {
                    row_cnt = *r;
                }
            }

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) on_progress(1.0, "文件夹批量合并完成");
            return ImportResult{target_name,
                                req.mode,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                std::move(all_protected_ids),
                                std::vector<std::string>{target_name},
                                fallback_rejected_cnt,
                                std::move(fallback_rejects_table),
                                std::move(folder_warnings)};
        }

        case SourceFormat::ClipboardText:
        case SourceFormat::Auto:
            break;
    }

    return Error::make(ErrorCode::FormatError, "不支持的导入数据源格式");
}

Result<ExportResult> IngestService::export_data(const ExportRequest& req,
                                                ProgressCallback on_progress) {
    return export_service_.export_data(req, std::move(on_progress));
}

Result<void> IngestService::export_sql_script(std::string_view output_path,
                                              std::string_view title,
                                              std::string_view sql) {
    return export_service_.export_sql_script(output_path, title, sql);
}

std::unique_ptr<IIngestService> create_ingest_service(IQueryEngine* engine) {
    return std::make_unique<IngestService>(engine);
}

} // namespace aurry
