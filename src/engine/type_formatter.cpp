#include "engine/type_formatter.hpp"

#include "core/sql_utils.hpp"

#include <algorithm>
#include <array>
#include <cctype>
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
    if (sv.empty()) {
        return std::nullopt;
    }
    // 拷贝到以 NUL 结尾的栈/堆缓冲
    std::string buf(sv);
    char* end = nullptr;
#if defined(__APPLE__)
    static locale_t c_loc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    double v = strtod_l(buf.c_str(), &end, c_loc);
#else
    double v = std::strtod(buf.c_str(), &end);
#endif
    if (end == buf.c_str() || !std::isfinite(v)) {
        return std::nullopt;
    }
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

void append_chunk_rows(const duckdb::DataChunk& chunk,
                       std::vector<ColumnSchema>& columns,
                       std::vector<std::vector<CellValue>>& out_rows,
                       int64_t max_rows,
                       bool& truncated) {
    const duckdb::idx_t row_count = chunk.size();
    const duckdb::idx_t col_count = chunk.ColumnCount();
    if (row_count == 0) {
        return;
    }

    for (duckdb::idx_t r = 0; r < row_count; ++r) {
        if (max_rows > 0 && static_cast<int64_t>(out_rows.size()) >= max_rows) {
            truncated = true;
            return;
        }
        std::vector<CellValue> row;
        row.reserve(static_cast<size_t>(col_count));
        for (duckdb::idx_t c = 0; c < col_count; ++c) {
            CellValue cell = format_duckdb_value(chunk.GetValue(c, r));
            if (c < columns.size() && !columns[c].is_code_like &&
                columns[c].category == LogicalCategory::Text && !cell.is_null &&
                is_long_id_candidate(cell.text)) {
                columns[c].is_code_like = true;
            }
            row.push_back(std::move(cell));
        }
        out_rows.push_back(std::move(row));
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

Error translate_duckdb_error(std::string_view raw_error) {
    std::string detail(raw_error);
    if (ascii_contains_ci(raw_error, "interrupt")) {
        return Error::make(ErrorCode::Cancelled, "查询已被取消", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "parser error")) {
        return Error::make(ErrorCode::SqlError, "SQL 语法错误", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "already exists")) {
        return Error::make(ErrorCode::AlreadyExists, "目标表或对象已存在", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "catalog error") ||
        ascii_contains_ci(raw_error, "does not exist")) {
        return Error::make(ErrorCode::NotFound, "未找到指定的数据表、视图或对象", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "binder error")) {
        return Error::make(ErrorCode::SqlError, "SQL 字段或表达式绑定失败", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "conversion error") ||
        ascii_contains_ci(raw_error, "could not convert")) {
        return Error::make(ErrorCode::SqlError, "数据类型转换失败", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "out of memory")) {
        return Error::make(ErrorCode::InternalError, "查询内存超出限制，请缩小范围或调整内存上限",
                           std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "io error") ||
        ascii_contains_ci(raw_error, "cannot open file")) {
        return Error::make(ErrorCode::IoError, "文件读取或写入失败", std::move(detail));
    }
    if (ascii_contains_ci(raw_error, "constraint error")) {
        return Error::make(ErrorCode::InvalidArgument, "违反数据约束条件", std::move(detail));
    }
    return Error::make(ErrorCode::SqlError, "SQL 执行失败", std::move(detail));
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
