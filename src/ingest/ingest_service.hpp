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

    // 单元测试诊断：重置与读取 CSV 嗅探调用次数（用于验证 FolderBatch 单次嗅探缓存）
    static void reset_csv_sniff_count_for_test() noexcept;
    [[nodiscard]] static int64_t csv_sniff_count_for_test() noexcept;

private:
    IQueryEngine* engine_ = nullptr;
    ExportService export_service_;
};

} // namespace aurry
