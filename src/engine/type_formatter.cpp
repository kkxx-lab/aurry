#include "engine/type_formatter.hpp"

#include "core/sql_utils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#if defined(__APPLE__)
#include <xlocale.h>
#endif

namespace aurry::engine_internal {
namespace {

bool ascii_contains_ci(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            unsigned char a = static_cast<unsigned char>(haystack[i + j]);
            unsigned char b = static_cast<unsigned char>(needle[j]);
            if (std::tolower(a) != std::tolower(b)) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

std::vector<std::string> tokenize_ascii_lower(std::string_view name) {
    std::vector<std::string> tokens;
    std::string cur;
    for (size_t i = 0; i < name.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (c >= 0x80) {
            if (!cur.empty()) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
            continue;
        }
        if (std::isalnum(c)) {
            // 处理 camelCase 边界：小写/数字 后紧跟大写字母
            if (!cur.empty() && std::isupper(c) &&
                std::islower(static_cast<unsigned char>(name[i - 1]))) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else {
            if (!cur.empty()) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
        }
    }
    if (!cur.empty()) {
        tokens.push_back(std::move(cur));
    }
    return tokens;
}

} // namespace

LogicalCategory classify_logical_type(const duckdb::LogicalType& type) noexcept {
    switch (type.id()) {
        case duckdb::LogicalTypeId::VARCHAR:
        case duckdb::LogicalTypeId::CHAR:
        case duckdb::LogicalTypeId::UUID:
        case duckdb::LogicalTypeId::ENUM:
        case duckdb::LogicalTypeId::STRING_LITERAL:
            return LogicalCategory::Text;

        case duckdb::LogicalTypeId::TINYINT:
        case duckdb::LogicalTypeId::SMALLINT:
        case duckdb::LogicalTypeId::INTEGER:
        case duckdb::LogicalTypeId::BIGINT:
        case duckdb::LogicalTypeId::UTINYINT:
        case duckdb::LogicalTypeId::USMALLINT:
        case duckdb::LogicalTypeId::UINTEGER:
        case duckdb::LogicalTypeId::UBIGINT:
        case duckdb::LogicalTypeId::HUGEINT:
        case duckdb::LogicalTypeId::UHUGEINT:
        case duckdb::LogicalTypeId::BIGNUM:
        case duckdb::LogicalTypeId::INTEGER_LITERAL:
            return LogicalCategory::Integer;

        case duckdb::LogicalTypeId::DECIMAL:
            return LogicalCategory::Decimal;

        case duckdb::LogicalTypeId::FLOAT:
        case duckdb::LogicalTypeId::DOUBLE:
            return LogicalCategory::Float;

        case duckdb::LogicalTypeId::BOOLEAN:
            return LogicalCategory::Boolean;

        case duckdb::LogicalTypeId::DATE:
            return LogicalCategory::Date;

        case duckdb::LogicalTypeId::TIMESTAMP:
        case duckdb::LogicalTypeId::TIMESTAMP_SEC:
        case duckdb::LogicalTypeId::TIMESTAMP_MS:
        case duckdb::LogicalTypeId::TIMESTAMP_NS:
        case duckdb::LogicalTypeId::TIMESTAMP_TZ:
        case duckdb::LogicalTypeId::TIMESTAMP_TZ_NS:
        case duckdb::LogicalTypeId::TIME:
        case duckdb::LogicalTypeId::TIME_TZ:
        case duckdb::LogicalTypeId::TIME_NS:
            return LogicalCategory::Timestamp;

        case duckdb::LogicalTypeId::BLOB:
        case duckdb::LogicalTypeId::BIT:
            return LogicalCategory::Blob;

        default:
            return LogicalCategory::Other;
    }
}

bool is_code_like_column_name(std::string_view name) {
    if (name.empty()) {
        return false;
    }

    // 中文常见编码/编号字段关键词
    static constexpr std::array<std::string_view, 16> kZhKeywords = {
        "编号", "编码", "代码", "账号", "卡号", "证号",
        "单号", "流水号", "手机", "电话", "邮编", "标识",
        "工号", "学号", "序号", "识别号",
    };
    for (auto kw : kZhKeywords) {
        if (name.find(kw) != std::string_view::npos) {
            return true;
        }
    }

    // ASCII 词元精确匹配（防止 valid/amount/period 误判）
    static constexpr std::array<std::string_view, 25> kAsciiTokens = {
        "id", "ids", "uid", "uuid", "guid",
        "code", "codes", "no", "num", "sn",
        "acct", "account", "card", "phone", "mobile",
        "tel", "zip", "zipcode", "postal", "sku",
        "isbn", "serial", "barcode", "ref", "key",
    };
    const auto tokens = tokenize_ascii_lower(name);
    for (const auto& tok : tokens) {
        for (auto kw : kAsciiTokens) {
            if (tok == kw) {
                return true;
            }
        }
    }
    return false;
}

ColumnSchema make_column_schema(const std::string& name, const duckdb::LogicalType& type) {
    ColumnSchema schema;
    schema.name = name;
    schema.duckdb_type = type.ToString();
    schema.category = classify_logical_type(type);
    schema.nullable = true;
    schema.is_code_like =
        (schema.category == LogicalCategory::Text || schema.category == LogicalCategory::Integer) &&
        is_code_like_column_name(name);
    return schema;
}

std::optional<double> parse_double_c_locale(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    if (sv.empty()) {
        return std::nullopt;
    }
    if (sv.front() == '+') {
        sv.remove_prefix(1);
        if (sv.empty() || (!std::isdigit(static_cast<unsigned char>(sv.front())) && sv.front() != '.')) {
            return std::nullopt;
        }
    }
    double v = 0.0;
#if defined(_LIBCPP_VERSION) && _LIBCPP_VERSION < 200000
    for (char ch : sv) {
        if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+' ||
              ch == 'e' || ch == 'E')) {
            return std::nullopt;
        }
    }
    std::string tmp(sv);
    errno = 0;
    char* end = nullptr;
#if defined(__APPLE__)
    v = ::strtod_l(tmp.c_str(), &end, nullptr);
#else
    v = std::strtod(tmp.c_str(), &end);
#endif
    if (errno == ERANGE || end != tmp.c_str() + tmp.size() || !std::isfinite(v)) {
        return std::nullopt;
    }
#else
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || !std::isfinite(v)) {
        return std::nullopt;
    }
#endif
    return v;
}

CellValue format_duckdb_value(const duckdb::Value& val) {
    if (val.IsNull()) {
        return CellValue::null_val();
    }

    const auto& type = val.type();
    const auto cat = classify_logical_type(type);

    // 关键精确保真铁律：所有整数/HUGEINT/UHUGEINT/DECIMAL/日期时间均直接由 DuckDB Value::ToString()
    // 生成展示真值，严禁经由 double 格式化。
    std::string exact_text = val.ToString();
    std::optional<double> hint;

    switch (cat) {
        case LogicalCategory::Integer: {
            switch (type.id()) {
                case duckdb::LogicalTypeId::TINYINT:
                    hint = static_cast<double>(val.GetValue<int8_t>());
                    break;
                case duckdb::LogicalTypeId::SMALLINT:
                    hint = static_cast<double>(val.GetValue<int16_t>());
                    break;
                case duckdb::LogicalTypeId::INTEGER:
                    hint = static_cast<double>(val.GetValue<int32_t>());
                    break;
                case duckdb::LogicalTypeId::BIGINT:
                    hint = static_cast<double>(val.GetValue<int64_t>());
                    break;
                case duckdb::LogicalTypeId::UTINYINT:
                    hint = static_cast<double>(val.GetValue<uint8_t>());
                    break;
                case duckdb::LogicalTypeId::USMALLINT:
                    hint = static_cast<double>(val.GetValue<uint16_t>());
                    break;
                case duckdb::LogicalTypeId::UINTEGER:
                    hint = static_cast<double>(val.GetValue<uint32_t>());
                    break;
                case duckdb::LogicalTypeId::UBIGINT:
                    hint = static_cast<double>(val.GetValue<uint64_t>());
                    break;
                default:
                    // HUGEINT / UHUGEINT / BIGNUM：仅从精确十进制文本提取绘图提示
                    hint = parse_double_c_locale(exact_text);
                    break;
            }
            break;
        }
        case LogicalCategory::Decimal:
            hint = parse_double_c_locale(exact_text);
            break;

        case LogicalCategory::Float: {
            double d = (type.id() == duckdb::LogicalTypeId::FLOAT)
                           ? static_cast<double>(val.GetValue<float>())
                           : val.GetValue<double>();
            if (std::isfinite(d)) {
                hint = d;
            }
            break;
        }

        default:
            break;
    }

    return CellValue::from_text(std::move(exact_text), hint);
}

namespace {

template <typename IntT>
inline std::string int_to_string_fast(IntT val) {
    char buf[32];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), val);
    if (ec == std::errc()) {
        return std::string(buf, static_cast<size_t>(ptr - buf));
    }
    return std::to_string(val);
}

inline std::optional<double> finite_double(double v) noexcept {
    return std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

template <typename FloatT>
inline std::string float_to_string_fast(FloatT val) {
    if (std::isnan(val)) {
        return std::string("nan");
    }
    if (std::isinf(val)) {
        return std::signbit(val) ? std::string("-inf") : std::string("inf");
    }
    char buf[64];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), val);
    if (ec == std::errc{}) {
        return std::string(buf, static_cast<size_t>(ptr - buf));
    }
    return std::to_string(val);
}

} // namespace

void append_chunk_rows(const duckdb::DataChunk& chunk,
                       std::vector<ColumnSchema>& columns,
                       std::vector<std::vector<CellValue>>& out_rows,
                       int64_t max_rows,
                       bool& truncated) {
    const duckdb::idx_t chunk_rows = chunk.size();
    const duckdb::idx_t col_count = chunk.ColumnCount();
    if (chunk_rows == 0) {
        return;
    }

    duckdb::idx_t rows_to_take = chunk_rows;
    if (max_rows > 0) {
        const int64_t cur = static_cast<int64_t>(out_rows.size());
        if (cur >= max_rows) {
            truncated = true;
            return;
        }
        const duckdb::idx_t avail = static_cast<duckdb::idx_t>(max_rows - cur);
        if (chunk_rows > avail) {
            rows_to_take = avail;
            truncated = true;
        }
    }

    const size_t base_row = out_rows.size();
    out_rows.resize(base_row + static_cast<size_t>(rows_to_take));
    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
        out_rows[base_row + static_cast<size_t>(r)].resize(static_cast<size_t>(col_count));
    }

    // 列主序 UnifiedVectorFormat 零冗余向量化提取：消除热路径 per-cell duckdb::Value 堆构造
    for (duckdb::idx_t c = 0; c < col_count; ++c) {
        const duckdb::Vector& vec = chunk.data[c];
        const auto& ltype = vec.GetType();
        const auto type_id = ltype.id();

        duckdb::UnifiedVectorFormat vdata;
        vec.ToUnifiedFormat(vdata);
        const auto& validity = vdata.validity;
        const auto* sel = vdata.sel;
        const bool all_valid = validity.CannotHaveNull();

        auto write_null = [&](duckdb::idx_t r) {
            out_rows[base_row + static_cast<size_t>(r)][static_cast<size_t>(c)] =
                CellValue::null_val();
        };

        auto set_cell = [&](duckdb::idx_t r, std::string text, std::optional<double> hint) {
            out_rows[base_row + static_cast<size_t>(r)][static_cast<size_t>(c)] =
                CellValue::from_text(std::move(text), hint);
        };

        switch (type_id) {
            case duckdb::LogicalTypeId::VARCHAR: {
                const auto* data = vdata.GetData<duckdb::string_t>();
                bool check_code_like =
                    (c < columns.size() && !columns[c].is_code_like &&
                     columns[c].category == LogicalCategory::Text);
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const auto& st = data[idx];
                    std::string text(st.GetData(), st.GetSize());
                    if (check_code_like && is_long_id_candidate(text)) {
                        columns[c].is_code_like = true;
                        check_code_like = false;
                    }
                    set_cell(r, std::move(text), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::BOOLEAN: {
                const auto* data = vdata.GetData<bool>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, data[idx] ? std::string("true") : std::string("false"),
                             std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TINYINT: {
                const auto* data = vdata.GetData<int8_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const int8_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::SMALLINT: {
                const auto* data = vdata.GetData<int16_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const int16_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::INTEGER: {
                const auto* data = vdata.GetData<int32_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const int32_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::BIGINT: {
                const auto* data = vdata.GetData<int64_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const int64_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::UTINYINT: {
                const auto* data = vdata.GetData<uint8_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const uint8_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::USMALLINT: {
                const auto* data = vdata.GetData<uint16_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const uint16_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::UINTEGER: {
                const auto* data = vdata.GetData<uint32_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const uint32_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::UBIGINT: {
                const auto* data = vdata.GetData<uint64_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const uint64_t v = data[idx];
                    set_cell(r, int_to_string_fast(v), static_cast<double>(v));
                }
                break;
            }
            case duckdb::LogicalTypeId::HUGEINT: {
                const auto* data = vdata.GetData<duckdb::hugeint_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    std::string s = duckdb::Hugeint::ToString(data[idx]);
                    auto hint = parse_double_c_locale(s);
                    set_cell(r, std::move(s), hint);
                }
                break;
            }
            case duckdb::LogicalTypeId::UHUGEINT: {
                const auto* data = vdata.GetData<duckdb::uhugeint_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    std::string s = duckdb::Uhugeint::ToString(data[idx]);
                    auto hint = parse_double_c_locale(s);
                    set_cell(r, std::move(s), hint);
                }
                break;
            }
            case duckdb::LogicalTypeId::DECIMAL: {
                const uint8_t width = duckdb::DecimalType::GetWidth(ltype);
                const uint8_t scale = duckdb::DecimalType::GetScale(ltype);
                const auto phys = ltype.InternalType();
                if (phys == duckdb::PhysicalType::INT16) {
                    const auto* data = vdata.GetData<int16_t>();
                    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                        const auto idx = sel->get_index(r);
                        if (!all_valid && !validity.RowIsValid(idx)) {
                            write_null(r);
                            continue;
                        }
                        std::string s = duckdb::Decimal::ToString(data[idx], width, scale);
                        auto hint = parse_double_c_locale(s);
                        set_cell(r, std::move(s), hint);
                    }
                } else if (phys == duckdb::PhysicalType::INT32) {
                    const auto* data = vdata.GetData<int32_t>();
                    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                        const auto idx = sel->get_index(r);
                        if (!all_valid && !validity.RowIsValid(idx)) {
                            write_null(r);
                            continue;
                        }
                        std::string s = duckdb::Decimal::ToString(data[idx], width, scale);
                        auto hint = parse_double_c_locale(s);
                        set_cell(r, std::move(s), hint);
                    }
                } else if (phys == duckdb::PhysicalType::INT64) {
                    const auto* data = vdata.GetData<int64_t>();
                    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                        const auto idx = sel->get_index(r);
                        if (!all_valid && !validity.RowIsValid(idx)) {
                            write_null(r);
                            continue;
                        }
                        std::string s = duckdb::Decimal::ToString(data[idx], width, scale);
                        auto hint = parse_double_c_locale(s);
                        set_cell(r, std::move(s), hint);
                    }
                } else if (phys == duckdb::PhysicalType::INT128) {
                    const auto* data = vdata.GetData<duckdb::hugeint_t>();
                    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                        const auto idx = sel->get_index(r);
                        if (!all_valid && !validity.RowIsValid(idx)) {
                            write_null(r);
                            continue;
                        }
                        std::string s = duckdb::Decimal::ToString(data[idx], width, scale);
                        auto hint = parse_double_c_locale(s);
                        set_cell(r, std::move(s), hint);
                    }
                } else {
                    for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                        out_rows[base_row + static_cast<size_t>(r)][static_cast<size_t>(c)] =
                            format_duckdb_value(chunk.GetValue(c, r));
                    }
                }
                break;
            }
            case duckdb::LogicalTypeId::FLOAT: {
                const auto* data = vdata.GetData<float>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const float fv = data[idx];
                    set_cell(r, float_to_string_fast(fv), finite_double(static_cast<double>(fv)));
                }
                break;
            }
            case duckdb::LogicalTypeId::DOUBLE: {
                const auto* data = vdata.GetData<double>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const double dv = data[idx];
                    set_cell(r, float_to_string_fast(dv), finite_double(dv));
                }
                break;
            }
            case duckdb::LogicalTypeId::DATE: {
                const auto* data = vdata.GetData<duckdb::date_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, duckdb::Date::ToString(data[idx]), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP: {
                const auto* data = vdata.GetData<duckdb::timestamp_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, duckdb::Timestamp::ToString(data[idx]), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP_SEC: {
                const auto* data = vdata.GetData<duckdb::timestamp_sec_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const auto ts =
                        duckdb::Timestamp::FromEpochSecondsPossiblyInfinite(data[idx].value);
                    set_cell(r, duckdb::Timestamp::ToString(ts), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP_MS: {
                const auto* data = vdata.GetData<duckdb::timestamp_ms_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    const auto ts =
                        duckdb::Timestamp::FromEpochMsPossiblyInfinite(data[idx].value);
                    set_cell(r, duckdb::Timestamp::ToString(ts), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP_NS: {
                const auto* data = vdata.GetData<duckdb::timestamp_ns_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, duckdb::ConvertToString::Operation(data[idx]), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP_TZ: {
                const auto* data = vdata.GetData<duckdb::timestamp_tz_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, duckdb::ConvertToString::Operation(data[idx]), std::nullopt);
                }
                break;
            }
            case duckdb::LogicalTypeId::TIMESTAMP_TZ_NS: {
                const auto* data = vdata.GetData<duckdb::timestamp_tz_ns_t>();
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    const auto idx = sel->get_index(r);
                    if (!all_valid && !validity.RowIsValid(idx)) {
                        write_null(r);
                        continue;
                    }
                    set_cell(r, duckdb::ConvertToString::Operation(data[idx]), std::nullopt);
                }
                break;
            }
            default: {
                for (duckdb::idx_t r = 0; r < rows_to_take; ++r) {
                    CellValue cell = format_duckdb_value(chunk.GetValue(c, r));
                    if (c < columns.size() && !columns[c].is_code_like &&
                        columns[c].category == LogicalCategory::Text && !cell.is_null &&
                        is_long_id_candidate(cell.text)) {
                        columns[c].is_code_like = true;
                    }
                    out_rows[base_row + static_cast<size_t>(r)][static_cast<size_t>(c)] =
                        std::move(cell);
                }
                break;
            }
        }
    }
}

std::string strip_trailing_semicolons(std::string_view sql) {
    size_t start = 0;
    size_t end = sql.size();
    while (start < end && std::isspace(static_cast<unsigned char>(sql[start]))) {
        ++start;
    }
    while (end > start) {
        unsigned char ch = static_cast<unsigned char>(sql[end - 1]);
        if (std::isspace(ch) || ch == ';') {
            --end;
        } else {
            break;
        }
    }
    return std::string(sql.substr(start, end - start));
}

namespace {

uint32_t decode_utf8_cp(std::string_view s, size_t& pos) noexcept {
    if (pos >= s.size()) return 0;
    const unsigned char c0 = static_cast<unsigned char>(s[pos]);
    if (c0 < 0x80) {
        ++pos;
        return c0;
    }
    if ((c0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
        const uint32_t cp = ((c0 & 0x1Fu) << 6) |
                            (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
        pos += 2;
        return cp;
    }
    if ((c0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
        const uint32_t cp = ((c0 & 0x0Fu) << 12) |
                            ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
                            (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
        pos += 3;
        return cp;
    }
    if ((c0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
        const uint32_t cp = ((c0 & 0x07u) << 18) |
                            ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
                            ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) |
                            (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
        pos += 4;
        return cp;
    }
    ++pos;
    return c0;
}

int utf8_display_width(uint32_t cp) noexcept {
    if (cp == 0) return 0;
    if ((cp >= 0x1100 && cp <= 0x115F) ||
        (cp >= 0x2E80 && cp <= 0x303E) ||
        (cp >= 0x3041 && cp <= 0x33FF) ||
        (cp >= 0x3400 && cp <= 0x4DBF) ||
        (cp >= 0x4E00 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE10 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x20000 && cp <= 0x3FFFD)) {
        return 2;
    }
    return 1;
}

std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

} // namespace

std::optional<SqlErrorLocation> parse_sql_error_location(std::string_view raw_error) {
    if (raw_error.empty()) {
        return std::nullopt;
    }

    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos <= raw_error.size()) {
        const size_t nl = raw_error.find('\n', pos);
        std::string_view ln = (nl == std::string_view::npos)
                                  ? raw_error.substr(pos)
                                  : raw_error.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == '\r') {
            ln.remove_suffix(1);
        }
        lines.push_back(ln);
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }

    SqlErrorLocation loc;
    bool found = false;

    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string_view ln = lines[i];

        // 提取 "Candidate bindings: ..." 作为纯文本路径兜底
        constexpr std::string_view kCandPrefix = "Candidate bindings:";
        if (loc.candidates.empty() && ln.starts_with(kCandPrefix)) {
            std::string_view rest = trim_sv(ln.substr(kCandPrefix.size()));
            if (!rest.empty()) {
                // 去除首尾双引号以保持与 ExtraInfo()["candidates"] 风格一致
                if (rest.size() >= 2 && rest.front() == '"' && rest.back() == '"' &&
                    rest.find(',') == std::string_view::npos) {
                    rest = rest.substr(1, rest.size() - 2);
                }
                loc.candidates = std::string(rest);
            }
        }

        // 匹配 "LINE <N>: <code>" + 下一行 "       ^^^^^"
        constexpr std::string_view kLinePrefix = "LINE ";
        if (!found && ln.starts_with(kLinePrefix)) {
            size_t p = kLinePrefix.size();
            int32_t line_no = 0;
            size_t digits = 0;
            while (p < ln.size() && std::isdigit(static_cast<unsigned char>(ln[p]))) {
                line_no = line_no * 10 + (ln[p] - '0');
                ++p;
                ++digits;
            }
            if (digits == 0 || line_no <= 0 || p >= ln.size() || ln[p] != ':') {
                continue;
            }
            ++p; // 跳过 ':'
            if (p < ln.size() && ln[p] == ' ') {
                ++p; // 跳过单个冒号后空格
            }
            const size_t code_start_col = p;
            const std::string_view code_snippet = ln.substr(code_start_col);

            loc.line = line_no;
            loc.column = 1;
            loc.length = 1;
            found = true;

            if (i + 1 < lines.size()) {
                const std::string_view caret_ln = lines[i + 1];
                const size_t first_caret = caret_ln.find('^');
                if (first_caret != std::string_view::npos) {
                    size_t caret_end = first_caret;
                    while (caret_end < caret_ln.size() && caret_ln[caret_end] == '^') {
                        ++caret_end;
                    }
                    const int caret_display_width = static_cast<int>(caret_end - first_caret);
                    const int target_display_col =
                        (first_caret >= code_start_col)
                            ? static_cast<int>(first_caret - code_start_col)
                            : 0;

                    // 将 DuckDB 终端显示宽度精确映射为 Unicode 码点列号与长度（兼容中文列名）
                    size_t cp_pos = 0;
                    int cur_disp = 0;
                    int char_idx = 0;
                    while (cp_pos < code_snippet.size() && cur_disp < target_display_col) {
                        const uint32_t cp = decode_utf8_cp(code_snippet, cp_pos);
                        cur_disp += utf8_display_width(cp);
                        ++char_idx;
                    }
                    loc.column = char_idx + 1;

                    int span_disp = 0;
                    int span_chars = 0;
                    while (cp_pos < code_snippet.size() && span_disp < caret_display_width) {
                        const uint32_t cp = decode_utf8_cp(code_snippet, cp_pos);
                        span_disp += utf8_display_width(cp);
                        ++span_chars;
                    }
                    loc.length = std::max(1, span_chars > 0 ? span_chars : caret_display_width);
                }
            }
        }
    }

    if (!found && loc.candidates.empty()) {
        return std::nullopt;
    }
    return loc;
}

Error translate_duckdb_error(std::string_view raw_error) {
    auto loc = parse_sql_error_location(raw_error);
    std::string detail(raw_error);
    if (ascii_contains_ci(raw_error, "interrupt")) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消", std::move(detail), std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "parser error")) {
        return Error::make(ErrorCode::SqlError, "SQL 语法错误", std::move(detail), std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "already exists")) {
        return Error::make(ErrorCode::AlreadyExists, "目标表或对象已存在", std::move(detail),
                           std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "catalog error") ||
        ascii_contains_ci(raw_error, "does not exist")) {
        return Error::make(ErrorCode::NotFound, "未找到指定的数据表、视图或对象", std::move(detail),
                           std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "binder error")) {
        return Error::make(ErrorCode::SqlError, "SQL 字段或表达式绑定失败", std::move(detail),
                           std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "conversion error") ||
        ascii_contains_ci(raw_error, "could not convert")) {
        return Error::make(ErrorCode::SqlError, "数据类型转换失败", std::move(detail),
                           std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "out of memory")) {
        return Error::make(ErrorCode::InternalError, "查询内存超出限制，请缩小范围或调整内存上限",
                           std::move(detail), std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "io error") ||
        ascii_contains_ci(raw_error, "cannot open file")) {
        return Error::make(ErrorCode::IoError, "文件读取或写入失败", std::move(detail),
                           std::move(loc));
    }
    if (ascii_contains_ci(raw_error, "constraint error")) {
        return Error::make(ErrorCode::InvalidArgument, "违反数据约束条件", std::move(detail),
                           std::move(loc));
    }
    return Error::make(ErrorCode::SqlError, "SQL 执行失败", std::move(detail), std::move(loc));
}

Error translate_duckdb_error(const duckdb::ErrorData& err) {
    Error out = translate_duckdb_error(std::string_view(err.Message()));
    if (err.Type() == duckdb::ExceptionType::INTERRUPT) {
        out.code = ErrorCode::Cancelled;
        out.message = "查询已被取消";
    }
    const auto& extra = err.ExtraInfo();
    auto it_sub = extra.find("error_subtype");
    auto it_name = extra.find("name");
    auto it_cand = extra.find("candidates");
    if (it_sub != extra.end() || it_name != extra.end() || it_cand != extra.end()) {
        if (!out.sql_location.has_value()) {
            out.sql_location = SqlErrorLocation{};
        }
        if (it_sub != extra.end() && !it_sub->second.empty()) {
            out.sql_location->subtype = it_sub->second;
        }
        if (it_name != extra.end() && !it_name->second.empty()) {
            out.sql_location->offending = it_name->second;
        }
        if (it_cand != extra.end() && !it_cand->second.empty()) {
            out.sql_location->candidates = it_cand->second;
        }
    }
    return out;
}

std::string default_duckdb_type_for_category(LogicalCategory cat) {
    switch (cat) {
        case LogicalCategory::Text: return "VARCHAR";
        case LogicalCategory::Integer: return "BIGINT";
        case LogicalCategory::Decimal: return "DECIMAL(18,4)";
        case LogicalCategory::Float: return "DOUBLE";
        case LogicalCategory::Boolean: return "BOOLEAN";
        case LogicalCategory::Date: return "DATE";
        case LogicalCategory::Timestamp: return "TIMESTAMP";
        case LogicalCategory::Blob: return "BLOB";
        case LogicalCategory::Other: return "VARCHAR";
    }
    return "VARCHAR";
}

} // namespace aurry::engine_internal
