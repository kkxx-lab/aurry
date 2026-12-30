#pragma once

#include "core/ingest_types.hpp"
#include "core/result.hpp"
#include "core/types.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

struct CsvSniffResult {
    FileEncoding detected_encoding = FileEncoding::Utf8;
    char delimiter = ',';
    char quote_char = '"';
    char escape_char = '\0';
    char comment_char = '\0';
    int32_t skip_rows = 0;
    bool has_header = true;
    std::vector<ColumnSchema> columns;
    std::vector<std::string> protected_id_columns;
    std::vector<std::vector<CellValue>> sample_rows;
};

struct RawCsvRecord {
    std::vector<std::string> fields;
    int32_t start_line = 0; // 0-based 物理起始行号（与 DuckDB read_csv skip=N 严格一致）
    int32_t line_span = 1;  // 该记录跨越的物理行数（含引号内换行）
};

class CsvSniffer {
public:
    // RFC 4180 CSV 解析器（完整处理引号包裹分隔符、双引号转义 ""、引号内多行字段及 CRLF/LF/CR）
    [[nodiscard]] static std::vector<RawCsvRecord> parse_records(
        std::string_view utf8_text, char delimiter, char quote_char = '"',
        size_t max_records = 2000);

    // 对 UTF-8 文本头部进行分隔符、跳过行、表头、列类型及长编码/前导零保护嗅探
    [[nodiscard]] static CsvSniffResult sniff_utf8(
        std::string_view utf8_text, const CsvImportOptions& hint = {},
        int32_t max_sample_rows = 100);

    // 直接只读嗅探磁盘文件（自动调用 EncodingDetector 检测与头部转码）
    [[nodiscard]] static Result<CsvSniffResult> sniff_file(
        std::string_view path, const CsvImportOptions& hint = {},
        int32_t max_sample_rows = 100, size_t max_probe_bytes = 512 * 1024);

    // 通用列类型推断与长编码/前导零自动 VARCHAR 保护（供 CSV 与 XLSX 共享）
    static void infer_schema_from_rows(
        const std::vector<std::string>& raw_headers,
        const std::vector<std::vector<std::string>>& sample_strings,
        bool protect_long_ids,
        const std::vector<std::string>& force_varchar_columns,
        std::vector<ColumnSchema>& out_columns,
        std::vector<std::string>& out_protected_id_columns);

    // 检测字符串是否为需 VARCHAR 保护的长编码（15+位数字、前导零纯数字、或 18 位含末位 X 证件号格式）
    [[nodiscard]] static bool is_protected_code_value(std::string_view s) noexcept;
};

} // namespace aurry
