#pragma once

#include "core/types.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

enum class FileEncoding : uint8_t {
    Auto = 0,
    Utf8,
    Utf8Bom,
    Gbk,
    Gb18030,
    Utf16Le,
    Utf16Be,
};

[[nodiscard]] inline std::string_view encoding_label_zh(FileEncoding enc) noexcept {
    switch (enc) {
        case FileEncoding::Auto: return "自动检测";
        case FileEncoding::Utf8: return "UTF-8";
        case FileEncoding::Utf8Bom: return "UTF-8 (BOM)";
        case FileEncoding::Gbk: return "GBK";
        case FileEncoding::Gb18030: return "GB18030";
        case FileEncoding::Utf16Le: return "UTF-16 LE";
        case FileEncoding::Utf16Be: return "UTF-16 BE";
    }
    return "UTF-8";
}

enum class ImportMode : uint8_t {
    ExternalView = 0, // 外部零拷贝链接视图（毫秒级打开 Parquet/CSV/DuckDB/SQLite）
    ManagedTable = 1, // 托管流式入库（物化进入 .aurrydb 单文件，原文件绝不修改）
};

enum class SourceFormat : uint8_t {
    Auto = 0,
    Csv,
    Xlsx,
    Parquet,
    Json,
    Sqlite,
    DuckDb,
    FolderBatch,
    ClipboardText,
};

struct CsvImportOptions {
    FileEncoding encoding = FileEncoding::Auto;
    char delimiter = '\0';         // '\0' 表示自动嗅探
    char quote_char = '"';
    bool has_header = true;
    int32_t skip_rows = -1;        // -1 表示自动嗅探前导说明行
    bool protect_long_ids = true;  // 自动保护长编码/前导零为 VARCHAR
    std::vector<std::string> force_varchar_columns;
    bool store_rejects = false;    // 仅 ManagedTable 生效：将异常行写入 DuckDB 拒收表而非中断导入
    std::string rejects_table = {}; // 空表示默认使用 <target_name>_rejects
    int64_t rejects_limit = 0;     // <= 0 表示不限制拒收表记录数
    char escape_char = '\0';       // '\0' 表示自动嗅探转义符
    char comment_char = '\0';      // '\0' 表示自动嗅探注释行前缀
};

struct XlsxSheetInfo {
    std::string name;
    int32_t index = 0; // 0-based
    int64_t estimated_rows = -1;
};

enum class MultiSheetMode : uint8_t {
    Single = 0,
    UnionAll = 1,
    SeparateTables = 2,
};

struct XlsxImportOptions {
    std::string sheet_name;        // 空表示首个工作表
    bool has_header = true;
    int32_t skip_rows = 0;
    bool protect_long_ids = true;
    std::vector<std::string> force_varchar_columns;
    MultiSheetMode multi_sheet_mode = MultiSheetMode::Single;
    std::vector<std::string> selected_sheets = {}; // 空表示全部工作表
    bool add_source_sheet_column = true;           // UnionAll 时注入 _source_sheet 列
};

struct FolderImportOptions {
    std::string glob_pattern = "*.csv"; // 如 "*.csv", "*.parquet", "*.xlsx", "*.json"
    bool recursive = false;
    bool add_source_file_column = true; // 注入 _source_file 列
    bool union_by_name = true;
    CsvImportOptions csv_options;
};

struct ImportRequest {
    std::string path;                   // 文件路径或目录路径
    std::string target_name;            // 目标 DuckDB 表名或视图名
    SourceFormat format = SourceFormat::Auto;
    ImportMode mode = ImportMode::ManagedTable;
    bool replace_if_exists = true;
    CsvImportOptions csv;
    XlsxImportOptions xlsx;
    FolderImportOptions folder;
    std::string sub_table_name;         // SQLite / DuckDB 源文件中的指定表名
    std::vector<std::string> batch_sub_tables = {}; // SQLite / DuckDB 批量导入子表列表
    std::string inline_text = {};       // SourceFormat::ClipboardText 内联 UTF-8 文本
};

struct ImportPreview {
    SourceFormat detected_format = SourceFormat::Csv;
    FileEncoding detected_encoding = FileEncoding::Utf8;
    char detected_delimiter = ',';
    int32_t suggested_skip_rows = 0;
    std::vector<XlsxSheetInfo> xlsx_sheets;
    std::vector<std::string> sub_tables;          // SQLite/DuckDB 内部表列表
    std::vector<std::string> protected_id_columns; // 触发长编码/前导零保护的列名
    std::vector<ColumnSchema> columns;
    std::vector<std::vector<CellValue>> sample_rows;
    bool supports_external_view = true;
};

struct FolderPreview {
    std::string directory;
    std::vector<std::string> matched_files;
    SourceFormat detected_format = SourceFormat::Csv;
    std::vector<ColumnSchema> unified_columns;
};

struct ImportWarning {
    std::string code;        // e.g. "COLUMN_WIDENED", "DECIMAL_WIDENED"
    std::string column_name; // affected column name
    std::string message;     // human-readable description
    int64_t row_number = -1; // 1-based row number where first detected (if known)
};

struct ImportResult {
    std::string relation_name;
    ImportMode mode = ImportMode::ManagedTable;
    int64_t row_count = -1;
    int32_t column_count = 0;
    double elapsed_ms = 0.0;
    std::vector<std::string> protected_id_columns;
    std::vector<std::string> created_relations = {};
    int64_t rejected_row_count = 0;
    std::string rejects_table_name = {};
    std::vector<ImportWarning> warnings = {};
};

enum class ExportFormat : uint8_t {
    CsvUtf8Bom = 0,
    CsvGbk,
    Xlsx,
    Parquet,
    Json,
    Ndjson,
    SqlScript,
};

struct ExportRequest {
    std::string sql;          // 要导出的数据查询 SQL
    std::string output_path;  // 目标文件路径
    ExportFormat format = ExportFormat::CsvUtf8Bom;
    std::string sheet_name = "数据结果"; // XLSX 工作表名
    std::string title;                   // SQL 脚本头注释标题
    bool include_header = true;
};

struct ExportResult {
    std::string output_path;
    int64_t rows_exported = 0;
    double elapsed_ms = 0.0;
};

// 进度回调: (已完成比例 0.0~1.0 或 -1 表示未知, 中文状态描述) -> 返回 false 请求取消
using ProgressCallback = std::function<bool(double progress, std::string_view status_zh)>;

} // namespace aurry
