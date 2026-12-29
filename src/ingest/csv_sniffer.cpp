#include "ingest/csv_sniffer.hpp"
#include "ingest/encoding_detector.hpp"
#include "ingest/xml_zip_utils.hpp"

#include "core/sql_utils.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>

namespace aurry {
namespace {

[[nodiscard]] std::string_view trim_view(std::string_view s) noexcept {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

[[nodiscard]] bool is_record_empty(const RawCsvRecord& rec) noexcept {
    if (rec.fields.empty()) return true;
    for (const auto& f : rec.fields) {
        if (!trim_view(f).empty()) return false;
    }
    return true;
}

[[nodiscard]] bool is_bool_literal(std::string_view s) noexcept {
    return s == "true" || s == "false" || s == "TRUE" || s == "FALSE" ||
           s == "True" || s == "False";
}

// 检查非科学计数法纯十进制数，返回整数位数与小数位数
[[nodiscard]] bool parse_decimal_shape(std::string_view s, size_t& int_digits,
                                       size_t& frac_digits, bool& has_leading_zero_int) noexcept {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[i] == '+' || s[i] == '-') ++i;
    if (i >= s.size()) return false;

    size_t dot = s.find('.', i);
    std::string_view ip = (dot == std::string_view::npos) ? s.substr(i) : s.substr(i, dot - i);
    std::string_view fp = (dot == std::string_view::npos) ? std::string_view{} : s.substr(dot + 1);

    if (ip.empty() && fp.empty()) return false;
    for (char c : ip) {
        if (c < '0' || c > '9') return false;
    }
    for (char c : fp) {
        if (c < '0' || c > '9') return false;
    }
    if (dot != std::string_view::npos && fp.empty()) return false;

    has_leading_zero_int = (ip.size() >= 2 && ip[0] == '0');
    int_digits = ip.size();
    frac_digits = fp.size();
    return true;
}

[[nodiscard]] char detect_delimiter_impl(std::string_view utf8_text, char quote_char) {
    static constexpr char kCandidates[4] = {',', '\t', ';', '|'};
    char best_delim = ',';
    double best_score = -1.0;

    for (size_t idx = 0; idx < 4; ++idx) {
        const char delim = kCandidates[idx];
        auto records = CsvSniffer::parse_records(utf8_text, delim, quote_char, 64);

        // 统计各非空行的列数分布
        std::unordered_map<size_t, size_t> freq;
        std::vector<size_t> counts;
        counts.reserve(records.size());
        for (const auto& r : records) {
            if (is_record_empty(r)) continue;
            counts.push_back(r.fields.size());
            if (r.fields.size() >= 2) {
                ++freq[r.fields.size()];
            }
        }
        if (freq.empty()) continue;

        // 找出 >=2 列中的众数列数（若出现次数相近，偏向靠后的主体数据行）
        size_t mode_cols = 0;
        size_t mode_freq = 0;
        for (const auto& [cols, f] : freq) {
            if (f > mode_freq || (f == mode_freq && cols > mode_cols)) {
                mode_freq = f;
                mode_cols = cols;
            }
        }
        if (mode_cols < 2) continue;

        // 统计尾部连续匹配 mode_cols 的长度（剔除顶部杂乱说明行）
        size_t tail_consistent = 0;
        for (auto it = counts.rbegin(); it != counts.rend(); ++it) {
            if (*it == mode_cols) {
                ++tail_consistent;
            } else {
                break;
            }
        }

        // 计算一致性得分
        const double consistency = static_cast<double>(mode_freq) /
                                   static_cast<double>(std::max<size_t>(1, counts.size()));
        const double width_bonus = std::min<double>(static_cast<double>(mode_cols), 32.0);
        // 偏好顺位微调：',' > '\t' > ';' > '|'
        const double tie_bias = 0.001 * static_cast<double>(4 - idx);
        const double score = static_cast<double>(tail_consistent) * 4.0 +
                             static_cast<double>(mode_freq) * 2.0 +
                             consistency * 20.0 + width_bonus * 1.5 + tie_bias;

        if (score > best_score) {
            best_score = score;
            best_delim = delim;
        }
    }

    return best_delim;
}

[[nodiscard]] int32_t detect_skip_rows_impl(const std::vector<RawCsvRecord>& records) {
    if (records.empty()) return 0;

    // 计算数据主体（排除前导单列说明行和空行）的众数列数
    std::unordered_map<size_t, size_t> freq;
    for (const auto& r : records) {
        if (is_record_empty(r)) continue;
        if (r.fields.size() >= 2) {
            ++freq[r.fields.size()];
        }
    }
    if (freq.empty()) {
        // 单列 CSV：跳过前导空行即可
        for (const auto& r : records) {
            if (!is_record_empty(r)) return r.start_line;
        }
        return 0;
    }

    size_t target_cols = 0;
    size_t max_freq = 0;
    for (const auto& [cols, f] : freq) {
        if (f > max_freq || (f == max_freq && cols > target_cols)) {
            max_freq = f;
            target_cols = cols;
        }
    }

    // 找到第一条列数等于 target_cols（且尽可能与后续行一致）的记录
    for (size_t i = 0; i < records.size(); ++i) {
        const auto& r = records[i];
        if (is_record_empty(r)) continue;
        if (r.fields.size() == target_cols) {
            // 若下一条非空记录存在且列数一致，或者这是最后一条有效记录，即认定为真实表头起始行
            bool next_matches = true;
            for (size_t j = i + 1; j < records.size(); ++j) {
                if (is_record_empty(records[j])) continue;
                next_matches = (records[j].fields.size() == target_cols);
                break;
            }
            if (next_matches) {
                return r.start_line;
            }
        }
    }

    // 次优回退：第一条列数 >= target_cols 的记录
    for (const auto& r : records) {
        if (!is_record_empty(r) && r.fields.size() >= target_cols) {
            return r.start_line;
        }
    }
    return 0;
}

[[nodiscard]] std::vector<std::string> deduplicate_headers(
    const std::vector<std::string>& raw_headers, size_t col_count) {
    std::vector<std::string> out;
    out.reserve(col_count);
    std::unordered_set<std::string> used;

    for (size_t i = 0; i < col_count; ++i) {
        std::string name;
        if (i < raw_headers.size()) {
            auto tv = trim_view(raw_headers[i]);
            // 剥离可能残留的 UTF-8 BOM
            if (i == 0 && tv.size() >= 3 && static_cast<uint8_t>(tv[0]) == 0xEF &&
                static_cast<uint8_t>(tv[1]) == 0xBB && static_cast<uint8_t>(tv[2]) == 0xBF) {
                tv.remove_prefix(3);
                tv = trim_view(tv);
            }
            name.assign(tv);
        }
        if (name.empty()) {
            name = "column_" + std::to_string(i + 1);
        }
        std::string unique_name = name;
        int suffix = 2;
        while (used.contains(unique_name)) {
            unique_name = name + "_" + std::to_string(suffix++);
        }
        used.insert(unique_name);
        out.push_back(std::move(unique_name));
    }
    return out;
}

} // namespace

bool CsvSniffer::is_protected_code_value(std::string_view s) noexcept {
    auto t = trim_view(s);
    if (t.empty()) return false;
    if (is_long_id_candidate(t)) {
        return true;
    }
    // 18 位含校验位 X/x 的长编码（例如身份证号）
    if (t.size() == 18 && (t.back() == 'X' || t.back() == 'x')) {
        bool digits = true;
        for (size_t i = 0; i < 17; ++i) {
            if (t[i] < '0' || t[i] > '9') {
                digits = false;
                break;
            }
        }
        if (digits) return true;
    }
    return false;
}

std::vector<RawCsvRecord> CsvSniffer::parse_records(
    std::string_view utf8_text, char delimiter, char quote_char, size_t max_records) {
    std::vector<RawCsvRecord> records;
    if (utf8_text.empty() || max_records == 0) {
        return records;
    }

    // 若文本头部包含 UTF-8 BOM，先剥离以免污染第 1 列名
    size_t pos = 0;
    if (utf8_text.size() >= 3 && static_cast<uint8_t>(utf8_text[0]) == 0xEF &&
        static_cast<uint8_t>(utf8_text[1]) == 0xBB &&
        static_cast<uint8_t>(utf8_text[2]) == 0xBF) {
        pos = 3;
    }

    const size_t n = utf8_text.size();
    int32_t current_line = 0;

    while (pos < n && records.size() < max_records) {
        RawCsvRecord rec;
        rec.start_line = current_line;
        int32_t lines_consumed = 0;

        bool record_done = false;
        while (!record_done) {
            std::string field;
            if (pos < n && utf8_text[pos] == quote_char && quote_char != '\0') {
                // 引号包裹字段（RFC 4180）
                ++pos;
                while (pos < n) {
                    char c = utf8_text[pos];
                    if (c == quote_char) {
                        if (pos + 1 < n && utf8_text[pos + 1] == quote_char) {
                            field.push_back(quote_char);
                            pos += 2;
                        } else {
                            ++pos;
                            break;
                        }
                    } else {
                        if (c == '\r') {
                            if (pos + 1 < n && utf8_text[pos + 1] == '\n') {
                                field.push_back('\n');
                                pos += 2;
                            } else {
                                field.push_back('\n');
                                ++pos;
                            }
                            ++lines_consumed;
                        } else if (c == '\n') {
                            field.push_back('\n');
                            ++pos;
                            ++lines_consumed;
                        } else {
                            field.push_back(c);
                            ++pos;
                        }
                    }
                }
                // 容错消费闭引号之后、分隔符/行尾之前的空白
                while (pos < n && utf8_text[pos] != delimiter &&
                       utf8_text[pos] != '\r' && utf8_text[pos] != '\n') {
                    if (utf8_text[pos] != ' ' && utf8_text[pos] != '\t') {
                        field.push_back(utf8_text[pos]);
                    }
                    ++pos;
                }
            } else {
                // 非引号字段
                while (pos < n && utf8_text[pos] != delimiter &&
                       utf8_text[pos] != '\r' && utf8_text[pos] != '\n') {
                    field.push_back(utf8_text[pos]);
                    ++pos;
                }
            }

            rec.fields.push_back(std::move(field));

            if (pos < n && utf8_text[pos] == delimiter) {
                ++pos;
                // 若分隔符后紧跟行尾或 EOF，仍需补一个空字段
                if (pos == n || utf8_text[pos] == '\r' || utf8_text[pos] == '\n') {
                    rec.fields.emplace_back();
                    if (pos < n) {
                        if (utf8_text[pos] == '\r' && pos + 1 < n && utf8_text[pos + 1] == '\n') {
                            pos += 2;
                        } else {
                            ++pos;
                        }
                        ++lines_consumed;
                    }
                    record_done = true;
                }
            } else if (pos < n && (utf8_text[pos] == '\r' || utf8_text[pos] == '\n')) {
                if (utf8_text[pos] == '\r' && pos + 1 < n && utf8_text[pos + 1] == '\n') {
                    pos += 2;
                } else {
                    ++pos;
                }
                ++lines_consumed;
                record_done = true;
            } else {
                // EOF
                record_done = true;
            }
        }

        rec.line_span = std::max<int32_t>(1, lines_consumed);
        current_line += lines_consumed;
        records.push_back(std::move(rec));
    }

    return records;
}

void CsvSniffer::infer_schema_from_rows(
    const std::vector<std::string>& raw_headers,
    const std::vector<std::vector<std::string>>& sample_strings,
    bool protect_long_ids,
    const std::vector<std::string>& force_varchar_columns,
    std::vector<ColumnSchema>& out_columns,
    std::vector<std::string>& out_protected_id_columns) {
    out_columns.clear();
    out_protected_id_columns.clear();

    size_t col_count = raw_headers.size();
    for (const auto& row : sample_strings) {
        col_count = std::max(col_count, row.size());
    }
    if (col_count == 0) return;

    auto headers = deduplicate_headers(raw_headers, col_count);
    std::unordered_set<std::string> forced_set(force_varchar_columns.begin(),
                                               force_varchar_columns.end());

    out_columns.reserve(col_count);

    for (size_t c = 0; c < col_count; ++c) {
        ColumnSchema col;
        col.name = headers[c];
        col.nullable = true;

        bool forced = forced_set.contains(col.name);
        bool code_like = false;
        bool all_bool = true;
        bool all_int = true;
        bool all_decimal = true;
        bool all_double = true;
        bool all_date = true;
        bool all_timestamp = true;

        size_t non_empty_count = 0;
        size_t max_int_digits = 0;
        size_t max_frac_digits = 0;
        bool has_any_frac = false;

        for (const auto& row : sample_strings) {
            if (c >= row.size()) continue;
            auto tv = trim_view(row[c]);
            if (tv.empty()) continue;
            ++non_empty_count;

            if (protect_long_ids && is_protected_code_value(tv)) {
                code_like = true;
            }

            if (all_bool && !is_bool_literal(tv)) {
                all_bool = false;
            }

            if (all_int) {
                int64_t iv = 0;
                // 前导零或 >=15 位数字即便在 int64 范围内也禁止作为整数
                if (!ingest_detail::parse_int64_strict(tv, iv) || is_long_id_candidate(tv)) {
                    all_int = false;
                } else {
                    // 检查 -0123 之类带符号前导零
                    size_t start = (tv[0] == '+' || tv[0] == '-') ? 1 : 0;
                    if (tv.size() - start >= 2 && tv[start] == '0') {
                        all_int = false;
                        if (protect_long_ids) code_like = true;
                    }
                }
            }

            if (all_decimal) {
                size_t idig = 0, fdig = 0;
                bool lead_zero = false;
                if (!parse_decimal_shape(tv, idig, fdig, lead_zero) || lead_zero ||
                    idig + fdig > 38) {
                    all_decimal = false;
                } else {
                    max_int_digits = std::max(max_int_digits, idig);
                    max_frac_digits = std::max(max_frac_digits, fdig);
                    if (fdig > 0) has_any_frac = true;
                }
            }

            if (all_double) {
                double dv = 0.0;
                if (!ingest_detail::parse_double_c(tv, dv)) {
                    all_double = false;
                }
            }

            if (all_date) {
                int32_t d = 0;
                if (!ingest_detail::parse_iso_date(tv, d)) {
                    all_date = false;
                }
            }

            if (all_timestamp) {
                int64_t ts = 0;
                int32_t d = 0;
                if (!ingest_detail::parse_iso_timestamp(tv, ts) &&
                    !ingest_detail::parse_iso_date(tv, d)) {
                    all_timestamp = false;
                }
            }
        }

        if (forced || code_like) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
            col.is_code_like = true;
            out_protected_id_columns.push_back(col.name);
        } else if (non_empty_count == 0) {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
        } else if (all_bool) {
            col.duckdb_type = "BOOLEAN";
            col.category = LogicalCategory::Boolean;
        } else if (all_int) {
            col.duckdb_type = "BIGINT";
            col.category = LogicalCategory::Integer;
        } else if (all_decimal && has_any_frac && max_frac_digits <= 10) {
            const size_t scale = max_frac_digits;
            const size_t width = std::min<size_t>(38, std::max<size_t>(18, max_int_digits + scale + 2));
            col.duckdb_type = "DECIMAL(" + std::to_string(width) + "," + std::to_string(scale) + ")";
            col.category = LogicalCategory::Decimal;
        } else if (all_date) {
            col.duckdb_type = "DATE";
            col.category = LogicalCategory::Date;
        } else if (all_timestamp) {
            col.duckdb_type = "TIMESTAMP";
            col.category = LogicalCategory::Timestamp;
        } else if (all_double) {
            col.duckdb_type = "DOUBLE";
            col.category = LogicalCategory::Float;
        } else {
            col.duckdb_type = "VARCHAR";
            col.category = LogicalCategory::Text;
        }

        out_columns.push_back(std::move(col));
    }
}

CsvSniffResult CsvSniffer::sniff_utf8(
    std::string_view utf8_text, const CsvImportOptions& hint, int32_t max_sample_rows) {
    CsvSniffResult res;
    res.quote_char = hint.quote_char;
    res.has_header = hint.has_header;

    if (utf8_text.empty()) {
        res.delimiter = (hint.delimiter != '\0') ? hint.delimiter : ',';
        res.skip_rows = std::max<int32_t>(0, hint.skip_rows);
        return res;
    }

    // 若用户显式指定 skip_rows > 0，先按物理换行跳过前导行（防止前导说明行含未闭合引号干扰解析）
    std::string_view effective_text = utf8_text;
    int32_t pre_skipped = 0;
    if (hint.skip_rows > 0) {
        size_t pos = 0;
        if (effective_text.size() >= 3 &&
            static_cast<uint8_t>(effective_text[0]) == 0xEF &&
            static_cast<uint8_t>(effective_text[1]) == 0xBB &&
            static_cast<uint8_t>(effective_text[2]) == 0xBF) {
            pos = 3;
        }
        while (pos < effective_text.size() && pre_skipped < hint.skip_rows) {
            if (effective_text[pos] == '\r') {
                if (pos + 1 < effective_text.size() && effective_text[pos + 1] == '\n') {
                    pos += 2;
                } else {
                    ++pos;
                }
                ++pre_skipped;
            } else if (effective_text[pos] == '\n') {
                ++pos;
                ++pre_skipped;
            } else {
                ++pos;
            }
        }
        effective_text = effective_text.substr(pos);
    }

    // 1. 嗅探分隔符
    res.delimiter = (hint.delimiter != '\0')
                        ? hint.delimiter
                        : detect_delimiter_impl(effective_text, res.quote_char);

    // 2. 解析足够多的样本记录用于跳过行检测与深层长编码保护嗅探
    const size_t sniff_limit = std::max<size_t>(2000, static_cast<size_t>(max_sample_rows) + 64);
    auto records = parse_records(effective_text, res.delimiter, res.quote_char, sniff_limit);
    if (records.empty()) {
        res.skip_rows = std::max<int32_t>(0, hint.skip_rows);
        return res;
    }

    // 3. 嗅探前导杂乱说明行
    int32_t relative_skip = 0;
    if (hint.skip_rows >= 0) {
        res.skip_rows = hint.skip_rows;
        relative_skip = 0;
    } else {
        relative_skip = detect_skip_rows_impl(records);
        res.skip_rows = relative_skip;
    }

    // 定位跳过 relative_skip 物理行之后的首条记录
    size_t start_idx = 0;
    while (start_idx < records.size() && records[start_idx].start_line < relative_skip) {
        ++start_idx;
    }
    if (start_idx >= records.size()) {
        return res;
    }

    // 4. 提取表头与数据样本
    std::vector<std::string> raw_headers;
    size_t data_start_idx = start_idx;
    if (res.has_header) {
        raw_headers = records[start_idx].fields;
        data_start_idx = start_idx + 1;
    } else {
        size_t cols = records[start_idx].fields.size();
        raw_headers.reserve(cols);
        for (size_t i = 0; i < cols; ++i) {
            raw_headers.push_back("column_" + std::to_string(i + 1));
        }
    }

    std::vector<std::vector<std::string>> all_sample_strings;
    for (size_t i = data_start_idx; i < records.size(); ++i) {
        if (is_record_empty(records[i])) continue;
        all_sample_strings.push_back(records[i].fields);
    }

    // 5. 类型推断与长编码/前导零保护
    infer_schema_from_rows(raw_headers, all_sample_strings, hint.protect_long_ids,
                           hint.force_varchar_columns, res.columns, res.protected_id_columns);

    // 6. 构建前 max_sample_rows 行预览 CellValue
    const size_t preview_count = std::min<size_t>(
        all_sample_strings.size(), static_cast<size_t>(std::max<int32_t>(0, max_sample_rows)));
    res.sample_rows.reserve(preview_count);
    for (size_t r = 0; r < preview_count; ++r) {
        std::vector<CellValue> row;
        row.reserve(res.columns.size());
        for (size_t c = 0; c < res.columns.size(); ++c) {
            if (c >= all_sample_strings[r].size() || all_sample_strings[r][c].empty()) {
                row.push_back(CellValue::null_val());
            } else {
                const std::string& val = all_sample_strings[r][c];
                std::optional<double> hint_num;
                if (is_numeric_category(res.columns[c].category)) {
                    double dv = 0.0;
                    if (ingest_detail::parse_double_c(val, dv)) {
                        hint_num = dv;
                    }
                }
                row.push_back(CellValue::from_text(val, hint_num));
            }
        }
        res.sample_rows.push_back(std::move(row));
    }

    return res;
}

Result<CsvSniffResult> CsvSniffer::sniff_file(
    std::string_view path, const CsvImportOptions& hint,
    int32_t max_sample_rows, size_t max_probe_bytes) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path fpath(path);
    if (!fs::exists(fpath, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "CSV 文件不存在", std::string(path));
    }
    const uint64_t file_size = fs::file_size(fpath, ec);
    if (ec) {
        return Error::make(ErrorCode::IoError, "无法读取 CSV 文件大小", ec.message());
    }

    std::ifstream in(fpath, std::ios::binary);
    if (!in) {
        return Error::make(ErrorCode::IoError, "无法以只读方式打开 CSV 文件", std::string(path));
    }

    const size_t to_read = static_cast<size_t>(std::min<uintmax_t>(file_size, max_probe_bytes));
    std::vector<uint8_t> raw(to_read);
    if (to_read > 0) {
        in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(to_read));
        raw.resize(static_cast<size_t>(in.gcount()));
    }
    const bool truncated = file_size > raw.size();

    FileEncoding enc = hint.encoding;
    if (enc == FileEncoding::Auto) {
        enc = EncodingDetector::detect_from_bytes(raw, truncated).encoding;
    }

    AURRY_TRY(utf8_head, EncodingDetector::transcode_to_utf8_string(raw, enc, true, truncated));

    // 若头部被截断，舍弃末尾可能不完整的最后一行（防止误将半行计入类型推断）
    if (truncated) {
        size_t last_nl = utf8_head.find_last_of("\r\n");
        if (last_nl != std::string::npos) {
            utf8_head.resize(last_nl);
        }
    }

    // 针对 .tsv / .tab 扩展名，若未指定分隔符但文本中不含逗号且含制表符，detect_delimiter_impl 已可准确识别
    CsvSniffResult result = sniff_utf8(utf8_head, hint, max_sample_rows);
    result.detected_encoding = enc;
    return result;
}

} // namespace aurry
