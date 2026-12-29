#pragma once

#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"

#include <QDialog>
#include <QString>

#include <atomic>
#include <optional>
#include <thread>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QWidget;

namespace aurry::ui {

// 统一数据与 SQL 导出对话框（支持 CSV UTF-8-BOM/UTF-8/GB18030, XLSX, Parquet, JSON, NDJSON, SQL）
class ExportDialog : public QDialog {
    Q_OBJECT

public:
    enum class FormatChoice : int {
        CsvUtf8Bom = 0,
        CsvUtf8Plain = 1,
        CsvGb18030 = 2,
        Xlsx = 3,
        Parquet = 4,
        Json = 5,
        Ndjson = 6,
        SqlScript = 7,
    };

    ExportDialog(IIngestService* ingest,
                 const QString& sql,
                 const QString& defaultName,
                 QWidget* parent = nullptr);
    ~ExportDialog() override;

    // 便于自动化测试配置与校验
    void setFormatChoice(FormatChoice choice);
    [[nodiscard]] FormatChoice formatChoice() const;
    void setOutputPath(const QString& path);
    [[nodiscard]] QString outputPath() const;
    [[nodiscard]] ExportRequest buildRequest() const;
    [[nodiscard]] std::optional<ExportResult> lastResult() const { return lastResult_; }

    void startExport();

signals:
    void exportCompleted(const aurry::ExportResult& result);

private:
    void updateFormatDependentUi();
    void browseOutputPath();
    void applyTheme();
    void finishWorkerThread();

    IIngestService* ingest_ = nullptr;
    QString sql_;
    QString defaultName_;

    QComboBox* formatCombo_ = nullptr;
    QLineEdit* pathEdit_ = nullptr;
    QPushButton* browseBtn_ = nullptr;
    QCheckBox* includeHeaderCheck_ = nullptr;
    QLineEdit* sheetNameEdit_ = nullptr;
    QLineEdit* sqlTitleEdit_ = nullptr;
    QWidget* xlsxRow_ = nullptr;
    QWidget* csvRow_ = nullptr;
    QWidget* sqlRow_ = nullptr;
    QPlainTextEdit* sqlPreview_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* exportBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;

    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;
    std::optional<ExportResult> lastResult_;
};

} // namespace aurry::ui
