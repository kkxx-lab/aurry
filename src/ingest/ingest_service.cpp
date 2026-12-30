#include "ingest/ingest_service.hpp"
#include "ingest/csv_sniffer.hpp"
#include "ingest/encoding_detector.hpp"
#include "ingest/ingest_factory.hpp"
#include "ingest/xlsx_reader.hpp"
#include "ingest/xml_zip_utils.hpp"

#include "core/sql_utils.hpp"

#include <sqlite3.h>

#include <algorithm>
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

// 为同质 UTF-8 CSV 文件列表构造 DuckDB 原生多文件 read_csv([...]) 表达式
// （支持 union_by_name、自定义无冲突 filename 列名及跨文件并集 types={'col':'VARCHAR'} 长编码保护）
[[nodiscard]] std::string build_duckdb_multi_csv_expr(
    const std::vector<std::string>& file_paths,
    const CsvSniffResult& base_sniff,
    const CsvImportOptions& opts,
    const std::vector<std::string>& protected_cols,
    bool union_by_name,
    bool include_filename_col) {
    std::string expr = "read_csv(" + build_duckdb_path_list_literal(file_paths);
    expr += ", delim = " + quote_literal(std::string(1, base_sniff.delimiter));
    if (base_sniff.quote_char != '\0') {
        expr += ", quote = " + quote_literal(std::string(1, base_sniff.quote_char));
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

    std::vector<std::string> varchar_cols;
    std::unordered_set<std::string> seen;
    for (const auto& col : protected_cols) {
        if (!col.empty() && seen.insert(col).second) {
            varchar_cols.push_back(col);
        }
    }
    for (const auto& forced : opts.force_varchar_columns) {
        if (!forced.empty() && seen.insert(forced).second) {
            varchar_cols.push_back(forced);
        }
    }
    if (!varchar_cols.empty()) {
        expr += ", types = {";
        for (size_t i = 0; i < varchar_cols.size(); ++i) {
            if (i > 0) expr += ", ";
            expr += quote_literal(varchar_cols[i]) + ": 'VARCHAR'";
        }
        expr += "}";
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

// 为 DuckDB read_csv(...) 构造精确安全表达式（显式注入 types={'col':'VARCHAR'} 长编码保护）
[[nodiscard]] std::string build_duckdb_read_csv_expr(
    std::string_view file_path,
    const CsvSniffResult& sniff,
    const CsvImportOptions& opts) {
    std::string expr = "read_csv(" + quote_literal(file_path);
    expr += ", delim = " + quote_literal(std::string(1, sniff.delimiter));
    if (sniff.quote_char != '\0') {
        expr += ", quote = " + quote_literal(std::string(1, sniff.quote_char));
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

    // 收集需要强制 VARCHAR 保护的列名（15+位长编码、前导零编码、用户显式指定列）
    std::vector<std::string> varchar_cols;
    std::unordered_set<std::string> seen;
    for (const auto& col : sniff.columns) {
        if (col.is_code_like && seen.insert(col.name).second) {
            varchar_cols.push_back(col.name);
        }
    }
    for (const auto& forced : opts.force_varchar_columns) {
        if (!forced.empty() && seen.insert(forced).second) {
            varchar_cols.push_back(forced);
        }
    }

    if (!varchar_cols.empty()) {
        expr += ", types = {";
        for (size_t i = 0; i < varchar_cols.size(); ++i) {
            if (i > 0) expr += ", ";
            expr += quote_literal(varchar_cols[i]) + ": 'VARCHAR'";
        }
        expr += "}";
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
        } else if (saw_text[uc] || saw_blob[uc]) {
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
            if (decl.find("INT") != std::string::npos) {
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

    AURRY_TRY(appender, engine->create_appender(dest_table, insp.columns, replace_if_exists));

    std::string sel_sql = "SELECT * FROM " + quote_ident(src_table);
    SqliteStmtGuard sg;
    if (sqlite3_prepare_v2(db, sel_sql.c_str(), -1, &sg.stmt, nullptr) != SQLITE_OK) {
        appender.reset();
        (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
        return Error::make(ErrorCode::SqlError, "准备 SQLite 流式读取语句失败",
                           sqlite3_errmsg(db));
    }

    int64_t streamed = 0;
    const int n_cols = static_cast<int>(insp.columns.size());
    while (true) {
        int rc = sqlite3_step(sg.stmt);
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            appender.reset();
            (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
            return Error::make(ErrorCode::SqlError, "流式读取 SQLite 行数据失败",
                               sqlite3_errmsg(db));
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

    auto fin = appender->finish();
    appender.reset();
    if (!fin) {
        (void)engine->execute_ddl("DROP TABLE IF EXISTS " + quote_ident(dest_table));
        return fin.error();
    }

    return SqliteStreamStats{*fin, static_cast<int32_t>(insp.columns.size()),
                             std::move(insp.protected_id_columns)};
}

} // namespace

IngestService::IngestService(IQueryEngine* engine)
    : engine_(engine), export_service_(engine) {}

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
            AURRY_TRY(sniff, CsvSniffer::sniff_file(path, csv_hint, max_sample_rows));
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

    AURRY_TRY(sniff, CsvSniffer::sniff_file(tmp_file.path.string(), effective_hint,
                                            max_sample_rows));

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
    if (dir_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目录路径不能为空");
    }
    std::error_code ec;
    fs::path root(dir_path);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "指定的目录不存在或无法访问", std::string(dir_path));
    }

    FolderPreview out;
    out.directory = std::string(dir_path);

    auto accept_entry = [&](const fs::directory_entry& entry) {
        std::error_code iec;
        if (!entry.is_regular_file(iec) || iec) return;
        std::string fname = entry.path().filename().string();
        if (fname.empty() || fname[0] == '.' || fname.rfind("~$", 0) == 0) {
            return; // 跳过隐藏文件与办公软件临时锁文件
        }
        if (match_glob_list(opts.glob_pattern, fname)) {
            out.matched_files.push_back(entry.path().string());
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

    std::sort(out.matched_files.begin(), out.matched_files.end());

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
            AURRY_TRY(sniff, CsvSniffer::sniff_file(req.path, req.csv, 100));
            const bool is_utf8 = (sniff.detected_encoding == FileEncoding::Utf8 ||
                                  sniff.detected_encoding == FileEncoding::Utf8Bom);

            if (req.mode == ImportMode::ExternalView) {
                if (!is_utf8) {
                    return Error::make(
                        ErrorCode::InvalidArgument,
                        "非 UTF-8 编码文件（GBK/GB18030/UTF-16）需经流式转码，请使用托管入库模式");
                }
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
                              req.path, tmp_utf8.path.string(), sniff.detected_encoding, sub_cb));
                (void)written_bytes;
                actual_csv_path = tmp_utf8.path.string();
            }

            if (on_progress && !on_progress(0.65, "正在将 CSV 流式写入托管数据表...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消导入");
            }

            std::string reader_sql = build_duckdb_read_csv_expr(actual_csv_path, sniff, req.csv);
            std::string ddl = replace_kw + "TABLE " + quote_ident(target_name) +
                              " AS SELECT * FROM " + reader_sql;
            AURRY_TRY_VOID(engine_->execute_ddl(ddl));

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
                                std::vector<std::string>{target_name}};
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
                    AURRY_TRY(appender,
                              engine_->create_appender(tmp_tbl, schema_res.columns, true));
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

                    auto stream_res = reader.stream_sheet_to_appender(sh_opts, schema_res.columns,
                                                                      *appender, sub_cb);
                    appender.reset();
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
                                    std::vector<std::string>{target_name}};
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

                    auto appender_res = engine_->create_appender(dest_name, schema_res->columns,
                                                                 req.replace_if_exists);
                    if (!appender_res) {
                        drop_tables_quietly(engine_, created_relations);
                        return appender_res.error();
                    }
                    auto appender = std::move(*appender_res);

                    ProgressCallback sub_cb;
                    if (on_progress) {
                        sub_cb = [&](double p, std::string_view msg) -> bool {
                            double scaled =
                                (p < 0.0) ? -1.0
                                          : (base_p + (next_p - base_p) * std::clamp(p, 0.0, 1.0));
                            return on_progress(scaled, msg);
                        };
                    }

                    auto stream_res = reader.stream_sheet_to_appender(sh_opts, schema_res->columns,
                                                                      *appender, sub_cb);
                    appender.reset();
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
                                    std::move(created_relations)};
            }

            // Single 模式（默认，完全向后兼容）
            AURRY_TRY(schema_res, reader.infer_sheet_schema(req.xlsx, 2000));
            if (schema_res.columns.empty()) {
                return Error::make(ErrorCode::FormatError, "所选 Excel 工作表不包含任何有效列");
            }

            if (on_progress && !on_progress(0.1, "正在创建目标数据表并流式写入 Excel 数据...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 导入");
            }

            AURRY_TRY(appender, engine_->create_appender(target_name, schema_res.columns,
                                                         req.replace_if_exists));

            ProgressCallback sub_cb;
            if (on_progress) {
                sub_cb = [&](double p, std::string_view msg) -> bool {
                    double scaled = (p < 0.0) ? -1.0 : (0.1 + 0.88 * std::clamp(p, 0.0, 1.0));
                    return on_progress(scaled, msg);
                };
            }

            auto stream_res =
                reader.stream_sheet_to_appender(req.xlsx, schema_res.columns, *appender, sub_cb);
            if (!stream_res) {
                appender.reset();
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
                                std::vector<std::string>{target_name}};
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
                                    std::move(created_relations)};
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
                                std::vector<std::string>{target_name}};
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
            AURRY_TRY(fprev, preview_folder(req.path, req.folder));
            if (fprev.matched_files.empty()) {
                return Error::make(ErrorCode::NotFound, "目录下未匹配到符合条件的数据文件",
                                   req.folder.glob_pattern);
            }

            const bool is_view = (req.mode == ImportMode::ExternalView);
            const size_t total_files = fprev.matched_files.size();

            // 检测是否全部匹配文件属于同一 DuckDB 原生多文件列表格式（Parquet / JSON / UTF-8 CSV）
            const SourceFormat first_fmt = detect_format(fprev.matched_files.front());
            bool all_same_format = true;
            for (size_t i = 1; i < total_files; ++i) {
                if (detect_format(fprev.matched_files[i]) != first_fmt) {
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
                    "read_parquet(" + build_duckdb_path_list_literal(fprev.matched_files);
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
                if (auto meta_cnt = query_parquet_metadata_row_count(engine_, fprev.matched_files)) {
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
                    "read_json_auto(" + build_duckdb_path_list_literal(fprev.matched_files);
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

            // ------------------------------------------------------------------
            // DuckDB 2.0.1 原生多文件并行快速路径 3：同质纯 UTF-8 CSV 文件夹
            // （统一分隔符/引号/表头/跳过行且全员 UTF-8 时，合并全员长编码 VARCHAR 保护并集
            //   直接调用单条 read_csv([...], union_by_name, filename='__aurry_src_filename', types={...})；
            //   一旦检测到 GBK/GB18030/UTF-16 或异构分隔符/skip_rows，自动无缝回退至逐文件转码 UNION ALL 路径！）
            // ------------------------------------------------------------------
            if (all_same_format && first_fmt == SourceFormat::Csv) {
                std::vector<CsvSniffResult> sniffs;
                sniffs.reserve(total_files);
                bool can_use_native_multi_csv = true;
                std::vector<std::string> union_protected_ids;
                std::unordered_set<std::string> seen_union_protected;
                bool any_has_source_file_col = false;

                for (size_t i = 0; i < total_files; ++i) {
                    const std::string& fpath = fprev.matched_files[i];
                    if (on_progress) {
                        double p = 0.05 + 0.35 * (static_cast<double>(i) /
                                                  static_cast<double>(std::max<size_t>(1, total_files)));
                        if (!on_progress(p, "正在探测 CSV 编码与长编码保护列...")) {
                            return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                        }
                    }
                    AURRY_TRY(sniff, CsvSniffer::sniff_file(fpath, req.folder.csv_options, 100));
                    const bool is_utf8 = (sniff.detected_encoding == FileEncoding::Utf8 ||
                                          sniff.detected_encoding == FileEncoding::Utf8Bom);
                    for (const auto& col : sniff.columns) {
                        if (col.is_code_like && seen_union_protected.insert(col.name).second) {
                            union_protected_ids.push_back(col.name);
                        }
                        if (col.name == "_source_file") {
                            any_has_source_file_col = true;
                        }
                    }
                    for (const auto& pid : sniff.protected_id_columns) {
                        if (seen_union_protected.insert(pid).second) {
                            union_protected_ids.push_back(pid);
                        }
                    }
                    if (!is_utf8 || !sniff.has_header) {
                        can_use_native_multi_csv = false;
                    } else if (!sniffs.empty()) {
                        const auto& base = sniffs.front();
                        if (sniff.delimiter != base.delimiter ||
                            sniff.quote_char != base.quote_char ||
                            sniff.skip_rows != base.skip_rows) {
                            can_use_native_multi_csv = false;
                        }
                    }
                    sniffs.push_back(std::move(sniff));
                    if (!can_use_native_multi_csv) {
                        break; // 尽早退出探测并回退至混合编码/异构逐文件安全路径
                    }
                }

                if (can_use_native_multi_csv && !sniffs.empty()) {
                    if (on_progress &&
                        !on_progress(0.55, "正在通过 DuckDB 原生多文件 CSV 读取器并行合并...")) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                    }
                    std::string reader = build_duckdb_multi_csv_expr(
                        fprev.matched_files, sniffs.front(), req.folder.csv_options,
                        union_protected_ids, req.folder.union_by_name,
                        req.folder.add_source_file_column);
                    std::string select_sql = build_native_folder_select_sql(
                        reader, req.folder.add_source_file_column, any_has_source_file_col);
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
                                        std::vector<std::string>{target_name}};
                }
            }

            // ------------------------------------------------------------------
            // 通用安全回退路径：混合编码（含 GBK/GB18030/UTF-16）、混合格式或 XLSX 文件夹
            // ------------------------------------------------------------------
            const std::string union_op =
                req.folder.union_by_name ? "\nUNION ALL BY NAME\n" : "\nUNION ALL\n";

            std::vector<TempFileGuard> temp_files;
            std::vector<TempTableGuard> temp_tables;
            std::vector<std::string> select_parts;
            std::vector<std::string> all_protected_ids;
            std::unordered_set<std::string> seen_protected;

            for (size_t i = 0; i < total_files; ++i) {
                const std::string& fpath = fprev.matched_files[i];
                const std::string fname = fs::path(fpath).filename().string();
                const SourceFormat item_fmt = detect_format(fpath);

                if (on_progress) {
                    double p = 0.05 + 0.70 * (static_cast<double>(i) /
                                              static_cast<double>(std::max<size_t>(1, total_files)));
                    if (!on_progress(p, "正在准备批量合并文件: " + fname)) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消文件夹批量导入");
                    }
                }

                std::string source_expr;
                if (item_fmt == SourceFormat::Csv) {
                    AURRY_TRY(sniff, CsvSniffer::sniff_file(fpath, req.folder.csv_options, 100));
                    for (const auto& pid : sniff.protected_id_columns) {
                        if (seen_protected.insert(pid).second) {
                            all_protected_ids.push_back(pid);
                        }
                    }
                    const bool is_utf8 = (sniff.detected_encoding == FileEncoding::Utf8 ||
                                          sniff.detected_encoding == FileEncoding::Utf8Bom);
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
                                          fpath, tg.path.string(), sniff.detected_encoding));
                        (void)wb;
                        read_path = tg.path.string();
                        temp_files.push_back(std::move(tg));
                    }
                    source_expr = build_duckdb_read_csv_expr(read_path, sniff, req.folder.csv_options);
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
                    AURRY_TRY(appender, engine_->create_appender(tmp_tbl, schema_res.columns, true));
                    temp_tables.emplace_back(engine_, tmp_tbl);
                    AURRY_TRY(wr, reader.stream_sheet_to_appender(req.xlsx, schema_res.columns,
                                                                  *appender));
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
            if (on_progress) on_progress(1.0, "文件夹批量合并完成");
            return ImportResult{target_name,
                                req.mode,
                                row_cnt,
                                static_cast<int32_t>(desc.size()),
                                elapsed_ms,
                                std::move(all_protected_ids),
                                std::vector<std::string>{target_name}};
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
