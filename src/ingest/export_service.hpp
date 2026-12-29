#pragma once

#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "core/result.hpp"

#include <string_view>

namespace aurry {

class ExportService {
public:
    explicit ExportService(IQueryEngine* engine);

    // 统一数据导出入口（支持 CSV UTF-8-BOM / CSV GB18030·GBK / XLSX / Parquet ZSTD / JSON / NDJSON / SQL 脚本）
    [[nodiscard]] Result<ExportResult> export_data(const ExportRequest& req,
                                                   ProgressCallback on_progress = nullptr);

    // 可选显式编码 CSV 导出（支持 UTF-8 无 BOM / UTF-8-BOM / GB18030 / GBK）
    [[nodiscard]] Result<ExportResult> export_csv_with_encoding(
        std::string_view sql,
        std::string_view output_path,
        FileEncoding encoding,
        bool include_header = true,
        ProgressCallback on_progress = nullptr);

    // 导出含 Aurry 元数据头注释的可复现 UTF-8 .sql 脚本
    [[nodiscard]] Result<void> export_sql_script(std::string_view output_path,
                                                 std::string_view title,
                                                 std::string_view sql);

private:
    IQueryEngine* engine_ = nullptr;
};

} // namespace aurry
