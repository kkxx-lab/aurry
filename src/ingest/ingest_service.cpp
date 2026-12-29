#include "ingest/ingest_factory.hpp"

namespace aurry {
namespace {

class StubIngestService final : public IIngestService {
public:
    explicit StubIngestService(IQueryEngine* engine) : engine_(engine) {}

    Result<ImportPreview> preview_file(std::string_view, const CsvImportOptions&,
                                       const XlsxImportOptions&, int32_t) override {
        return Error::make(ErrorCode::InternalError, "数据接入模块尚未实现（Phase 1 桩）");
    }
    Result<FolderPreview> preview_folder(std::string_view, const FolderImportOptions&) override {
        return Error::make(ErrorCode::InternalError, "数据接入模块尚未实现（Phase 1 桩）");
    }
    Result<ImportResult> import_data(const ImportRequest&, ProgressCallback) override {
        return Error::make(ErrorCode::InternalError, "数据接入模块尚未实现（Phase 1 桩）");
    }
    Result<ExportResult> export_data(const ExportRequest&, ProgressCallback) override {
        return Error::make(ErrorCode::InternalError, "数据导出模块尚未实现（Phase 1 桩）");
    }
    Result<void> export_sql_script(std::string_view, std::string_view, std::string_view) override {
        return Error::make(ErrorCode::InternalError, "SQL 脚本导出尚未实现（Phase 1 桩）");
    }

private:
    [[maybe_unused]] IQueryEngine* engine_ = nullptr;
};

} // namespace

std::unique_ptr<IIngestService> create_ingest_service(IQueryEngine* engine) {
    return std::make_unique<StubIngestService>(engine);
}

} // namespace aurry
