#pragma once

#include "core/interfaces.hpp"
#include "ingest/export_service.hpp"

#include <string_view>

namespace aurry {

class IngestService final : public IIngestService {
public:
    explicit IngestService(IQueryEngine* engine);
    ~IngestService() override = default;

    [[nodiscard]] Result<ImportPreview> preview_file(
        std::string_view path,
        const CsvImportOptions& csv_hint = {},
        const XlsxImportOptions& xlsx_hint = {},
        int32_t max_sample_rows = 100) override;

    [[nodiscard]] Result<ImportPreview> preview_text(
        std::string_view text,
        const CsvImportOptions& hint = {},
        int32_t max_sample_rows = 100) override;

    [[nodiscard]] Result<FolderPreview> preview_folder(
        std::string_view dir_path,
        const FolderImportOptions& opts = {}) override;

    [[nodiscard]] Result<ImportResult> import_data(
        const ImportRequest& req,
        ProgressCallback on_progress = nullptr) override;

    [[nodiscard]] Result<ExportResult> export_data(
        const ExportRequest& req,
        ProgressCallback on_progress = nullptr) override;

    [[nodiscard]] Result<void> export_sql_script(
        std::string_view output_path,
        std::string_view title,
        std::string_view sql) override;

    // 推断文件/目录的数据源格式（扩展名优先 + 魔数回退）
    [[nodiscard]] static SourceFormat detect_format(std::string_view path);

private:
    IQueryEngine* engine_ = nullptr;
    ExportService export_service_;
};

} // namespace aurry
