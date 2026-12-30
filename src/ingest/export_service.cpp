#include "ingest/export_service.hpp"
#include "ingest/encoding_detector.hpp"
#include "ingest/xlsx_writer.hpp"

#include "core/sql_utils.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace aurry {
namespace {

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
};

[[nodiscard]] std::string strip_trailing_semicolons(std::string_view sql) {
    size_t start = 0;
    size_t end = sql.size();
    while (start < end && std::isspace(static_cast<unsigned char>(sql[start]))) ++start;
    while (end > start &&
           (std::isspace(static_cast<unsigned char>(sql[end - 1])) || sql[end - 1] == ';')) {
        --end;
    }
    return std::string(sql.substr(start, end - start));
}

[[nodiscard]] Result<void> ensure_parent_dir(std::string_view output_path) {
    namespace fs = std::filesystem;
    fs::path p(output_path);
    if (!p.has_parent_path()) return Result<void>::ok();
    std::error_code ec;
    if (!fs::exists(p.parent_path(), ec)) {
        fs::create_directories(p.parent_path(), ec);
        if (ec) {
            return Error::make(ErrorCode::IoError, "无法创建导出文件所在目录", ec.message());
        }
    }
    return Result<void>::ok();
}

[[nodiscard]] std::filesystem::path resolve_temp_dir(IQueryEngine* engine) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (engine != nullptr) {
        std::string t = engine->temp_directory();
        if (!t.empty()) {
            fs::path p(t);
            fs::create_directories(p, ec);
            if (!ec) return p;
        }
    }
    fs::path fallback = fs::temp_directory_path(ec) / "aurry_export_tmp";
    fs::create_directories(fallback, ec);
    return fallback;
}

[[nodiscard]] std::string current_local_timestamp() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
    localtime_r(&tt, &tm_buf);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

[[nodiscard]] Result<int64_t> execute_copy_and_get_count(IQueryEngine* engine,
                                                         std::string_view copy_sql) {
    AURRY_TRY(res, engine->execute_sync(copy_sql, 1));
    if (!res.rows.empty() && !res.rows[0].empty() && !res.rows[0][0].is_null) {
        if (res.rows[0][0].numeric_hint.has_value()) {
            return static_cast<int64_t>(*res.rows[0][0].numeric_hint);
        }
        try {
            return std::stoll(res.rows[0][0].text);
        } catch (...) {
            return int64_t{0};
        }
    }
    return int64_t{0};
}

} // namespace

ExportService::ExportService(IQueryEngine* engine) : engine_(engine) {}

Result<ExportResult> ExportService::export_csv_with_encoding(
    std::string_view sql,
    std::string_view output_path,
    FileEncoding encoding,
    bool include_header,
    ProgressCallback on_progress) {
    if (engine_ == nullptr) {
        return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法导出数据");
    }
    std::string clean_sql = strip_trailing_semicolons(sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "导出查询语句不能为空");
    }
    if (output_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "导出文件路径不能为空");
    }
    AURRY_TRY_VOID(ensure_parent_dir(output_path));

    const auto t0 = std::chrono::steady_clock::now();

    if (on_progress && !on_progress(0.05, "正在执行查询并准备导出 CSV...")) {
        return Error::make(ErrorCode::Cancelled, "用户已取消导出");
    }

    // 零拷贝快速路径：纯 UTF-8（无 BOM）直接通过 DuckDB COPY 落盘到目标路径，免除临时文件与二次读写
    if (encoding == FileEncoding::Utf8) {
        std::string copy_sql = "COPY (" + clean_sql + ") TO " + quote_literal(output_path) +
                               " (FORMAT CSV, HEADER " + (include_header ? "true" : "false") + ")";
        AURRY_TRY(rows_exported, execute_copy_and_get_count(engine_, copy_sql));
        const double elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        if (on_progress) {
            on_progress(1.0, "CSV 导出完成");
        }
        return ExportResult{std::string(output_path), rows_exported, elapsed_ms};
    }

    // 使用 DuckDB COPY 单次高速导出 UTF-8 中间 CSV，再流式添加 BOM 或 iconv 转码为 GB18030/GBK
    const auto tmp_dir = resolve_temp_dir(engine_);
    TempFileGuard tmp_guard{tmp_dir / (generate_id("aurry_exp_csv") + ".csv")};

    std::string copy_sql = "COPY (" + clean_sql + ") TO " +
                           quote_literal(tmp_guard.path.string()) +
                           " (FORMAT CSV, HEADER " + (include_header ? "true" : "false") + ")";
    AURRY_TRY(copied_rows, execute_copy_and_get_count(engine_, copy_sql));

    if (on_progress && !on_progress(0.5, "正在流式写入目标编码 CSV 文件...")) {
        return Error::make(ErrorCode::Cancelled, "用户已取消导出");
    }

    const bool prepend_bom = (encoding == FileEncoding::Utf8Bom);
    ProgressCallback sub_cb;
    if (on_progress) {
        sub_cb = [&](double p, std::string_view msg) -> bool {
            return on_progress(0.5 + 0.5 * std::clamp(p, 0.0, 1.0), msg);
        };
    }

    AURRY_TRY(total_records, EncodingDetector::transcode_utf8_file_to_encoding(
                                 tmp_guard.path.string(), output_path, encoding, prepend_bom,
                                 sub_cb));
    (void)total_records;

    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (on_progress) {
        on_progress(1.0, "CSV 导出完成");
    }
    return ExportResult{std::string(output_path), copied_rows, elapsed_ms};
}

Result<ExportResult> ExportService::export_data(const ExportRequest& req,
                                                ProgressCallback on_progress) {
    if (req.output_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "导出文件路径不能为空");
    }

    const auto t0 = std::chrono::steady_clock::now();

    if (req.format == ExportFormat::SqlScript) {
        AURRY_TRY_VOID(export_sql_script(req.output_path, req.title, req.sql));
        const double elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        return ExportResult{req.output_path, 0, elapsed_ms};
    }

    if (engine_ == nullptr) {
        return Error::make(ErrorCode::InternalError, "查询引擎未初始化，无法导出数据");
    }

    std::string clean_sql = strip_trailing_semicolons(req.sql);
    if (clean_sql.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "导出查询语句不能为空");
    }
    AURRY_TRY_VOID(ensure_parent_dir(req.output_path));

    switch (req.format) {
        case ExportFormat::CsvUtf8Bom:
            return export_csv_with_encoding(clean_sql, req.output_path, FileEncoding::Utf8Bom,
                                            req.include_header, on_progress);

        case ExportFormat::CsvGbk:
            return export_csv_with_encoding(clean_sql, req.output_path, FileEncoding::Gb18030,
                                            req.include_header, on_progress);

        case ExportFormat::Xlsx: {
            constexpr int64_t kExcelMaxDataRowsPerSheet = 1048575; // 1,048,576 - 1 表头行

            if (on_progress && !on_progress(0.02, "正在启动单遍流式导出 Excel 工作表...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 导出");
            }

            // 通过 IQueryEngine::stream_query 单遍 O(N) 游标消费 DuckDB DataChunk，
            // 彻底根治旧版 OFFSET 分页循环反复重扫上游流水线的 O(N^2) 退化！
            XlsxWriter writer(req.output_path);
            int64_t rows_in_cur_sheet = 0;
            int64_t total_streamed = 0;
            int32_t sheet_part = 1;
            std::vector<ColumnSchema> schema;
            const std::string base_sheet =
                req.sheet_name.empty() ? std::string("数据结果") : req.sheet_name;

            auto stream_res = engine_->stream_query(
                clean_sql,
                [&](const std::vector<ColumnSchema>& cols) -> Result<void> {
                    schema = cols;
                    return writer.begin_sheet(base_sheet, schema, req.include_header);
                },
                [&](const std::vector<std::vector<CellValue>>& rows) -> Result<void> {
                    for (const auto& row : rows) {
                        if (rows_in_cur_sheet >= kExcelMaxDataRowsPerSheet) {
                            AURRY_TRY_VOID(writer.end_sheet());
                            ++sheet_part;
                            rows_in_cur_sheet = 0;
                            AURRY_TRY_VOID(writer.begin_sheet(
                                base_sheet + "_" + std::to_string(sheet_part), schema,
                                req.include_header));
                        }
                        AURRY_TRY_VOID(writer.write_row(row));
                        ++rows_in_cur_sheet;
                        ++total_streamed;
                    }
                    if (on_progress && !on_progress(-1.0, "正在单遍流式写入 Excel 工作表...")) {
                        return Error::make(ErrorCode::Cancelled, "用户已取消 Excel 导出");
                    }
                    return Result<void>::ok();
                });

            if (!stream_res.has_value()) {
                writer.abort();
                return stream_res.error();
            }

            AURRY_TRY(rows_written, writer.finish());
            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) {
                on_progress(1.0, "Excel (.xlsx) 导出完成");
            }
            return ExportResult{req.output_path, rows_written, elapsed_ms};
        }

        case ExportFormat::Parquet: {
            if (on_progress && !on_progress(0.1, "正在以 ZSTD 压缩导出 Parquet 文件...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 Parquet 导出");
            }
            // DuckDB 2.0 COPY 直接返回精确导出行数 [Count]，免除额外 read_parquet 扫描
            std::string copy_sql = "COPY (" + clean_sql + ") TO " +
                                   quote_literal(req.output_path) +
                                   " (FORMAT PARQUET, COMPRESSION ZSTD)";
            AURRY_TRY(rows, execute_copy_and_get_count(engine_, copy_sql));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) {
                on_progress(1.0, "Parquet 导出完成");
            }
            return ExportResult{req.output_path, rows, elapsed_ms};
        }

        case ExportFormat::Json: {
            if (on_progress && !on_progress(0.1, "正在导出 JSON 文件...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 JSON 导出");
            }
            // DuckDB 2.0 COPY 直接返回精确行数 [Count]，彻底免除导出后二次全表 count_rows 扫描
            std::string copy_sql = "COPY (" + clean_sql + ") TO " +
                                   quote_literal(req.output_path) + " (FORMAT JSON, ARRAY true)";
            AURRY_TRY(rows, execute_copy_and_get_count(engine_, copy_sql));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) {
                on_progress(1.0, "JSON 导出完成");
            }
            return ExportResult{req.output_path, rows, elapsed_ms};
        }

        case ExportFormat::Ndjson: {
            if (on_progress && !on_progress(0.1, "正在导出 NDJSON 文件...")) {
                return Error::make(ErrorCode::Cancelled, "用户已取消 NDJSON 导出");
            }
            // DuckDB 2.0 COPY 直接返回精确行数 [Count]，免除导出后重读磁盘逐行计数
            std::string copy_sql = "COPY (" + clean_sql + ") TO " +
                                   quote_literal(req.output_path) + " (FORMAT JSON)";
            AURRY_TRY(rows, execute_copy_and_get_count(engine_, copy_sql));

            const double elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            if (on_progress) {
                on_progress(1.0, "NDJSON 导出完成");
            }
            return ExportResult{req.output_path, rows, elapsed_ms};
        }

        case ExportFormat::SqlScript:
            break;
    }

    return Error::make(ErrorCode::InvalidArgument, "不支持的导出格式");
}

Result<void> ExportService::export_sql_script(std::string_view output_path,
                                              std::string_view title,
                                              std::string_view sql) {
    if (output_path.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "SQL 脚本输出路径不能为空");
    }
    AURRY_TRY_VOID(ensure_parent_dir(output_path));

    std::ofstream out(std::filesystem::path(output_path), std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error::make(ErrorCode::IoError, "无法创建 SQL 脚本文件", std::string(output_path));
    }

    std::string clean_sql = strip_trailing_semicolons(sql);
    std::string_view display_title = title.empty() ? std::string_view("未命名查询脚本") : title;

    out << "-- ============================================================================\n";
    out << "-- Aurry 可复现数据分析 SQL 脚本\n";
    out << "-- 脚本标题: " << display_title << "\n";
    out << "-- 导出时间: " << current_local_timestamp() << "\n";
    out << "-- 兼容引擎: DuckDB 2.0+\n";
    out << "-- ============================================================================\n\n";
    if (!clean_sql.empty()) {
        out << clean_sql << ";\n";
    }
    out.flush();
    if (!out) {
        return Error::make(ErrorCode::IoError, "写入 SQL 脚本文件失败", std::string(output_path));
    }
    return Result<void>::ok();
}

} // namespace aurry
