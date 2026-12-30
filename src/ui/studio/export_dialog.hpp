#pragma once

#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "ui/theme/aurry_controls.hpp"

#include <QPointer>
#include <QString>

#include <atomic>
#include <optional>

class QThread;

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPaintEvent;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QWidget;

namespace aurry::ui {

class AurrySheetFooter;
class AurrySheetHeader;
class DuckDbSqlHighlighter;

// 统一数据与 SQL 导出工作区页（全画布嵌入式 QWidget · 7 种纯流式离线导出格式）
class ExportDialog : public QWidget {
    Q_OBJECT

public:
    enum class FormatChoice : int {
        CsvUtf8Bom = 0,
        CsvGb18030 = 1,
        Xlsx = 2,
        Parquet = 3,
        Json = 4,
        Ndjson = 5,
        SqlScript = 6,
    };

    ExportDialog(IIngestService* ingest,
                 const QString& sql = {},
                 const QString& defaultName = {},
                 QWidget* parent = nullptr);
    ~ExportDialog() override;

    void configureExport(const QString& sql, const QString& defaultName);
    void cancelAndWait();
    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }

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
    void closeRequested();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateFormatDependentUi();
    void browseOutputPath();
    void applyTheme();
    void finishWorkerThread();

    IIngestService* ingest_ = nullptr;
    QString sql_;
    QString defaultName_;

    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;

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
    DuckDbSqlHighlighter* sqlHighlighter_ = nullptr;
    QProgressBar* progressBar_ = nullptr;

    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> running_{false};
    QPointer<QThread> worker_;
    std::optional<ExportResult> lastResult_;
};

} // namespace aurry::ui
