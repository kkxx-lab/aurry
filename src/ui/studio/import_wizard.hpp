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
class QListWidget;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTabWidget;
class QTableWidget;
class QWidget;

namespace aurry::ui {

// 多格式离线导入向导（单文件 CSV/TSV/TXT/XLSX/Parquet/JSON/SQLite/DuckDB + 文件夹批量合并 + 实时预览 + 长编码保护）
class ImportWizard : public QDialog {
    Q_OBJECT

public:
    ImportWizard(IIngestService* ingest, IQueryEngine* engine, QWidget* parent = nullptr);
    ~ImportWizard() override;

    void setInitialPath(const QString& path);
    void setTargetName(const QString& name);
    void setImportMode(ImportMode mode);
    void triggerPreview();
    void startImport();

    [[nodiscard]] ImportRequest buildRequest() const;
    [[nodiscard]] std::optional<ImportResult> lastResult() const { return lastResult_; }
    [[nodiscard]] int previewRowCount() const;
    [[nodiscard]] int schemaRowCount() const;

signals:
    void importSucceeded(const aurry::ImportResult& result);

private:
    void browseSingleFile();
    void browseFolder();
    void runSingleFilePreview();
    void runFolderPreview();
    void populateSinglePreview(const ImportPreview& preview);
    void populateFolderPreview(const FolderPreview& preview);
    void updateStorageModeAvailability(bool supportsExternal);
    void applyTheme();
    void finishWorker();

    IIngestService* ingest_ = nullptr;
    IQueryEngine* engine_ = nullptr;

    QTabWidget* modeTabs_ = nullptr;

    // Tab 0: 单文件导入
    QLineEdit* filePathEdit_ = nullptr;
    QPushButton* browseFileBtn_ = nullptr;
    QLabel* detectedBadge_ = nullptr;
    QComboBox* encodingCombo_ = nullptr;
    QComboBox* delimiterCombo_ = nullptr;
    QSpinBox* skipRowsSpin_ = nullptr;
    QCheckBox* hasHeaderCheck_ = nullptr;
    QCheckBox* protectLongIdCheck_ = nullptr;
    QLabel* subObjectLabel_ = nullptr;
    QComboBox* subObjectCombo_ = nullptr;
    QPushButton* refreshPreviewBtn_ = nullptr;
    QTableWidget* previewTable_ = nullptr;
    QTableWidget* schemaTable_ = nullptr;

    // Tab 1: 文件夹批量合并
    QLineEdit* folderPathEdit_ = nullptr;
    QPushButton* browseFolderBtn_ = nullptr;
    QComboBox* globCombo_ = nullptr;
    QCheckBox* recursiveCheck_ = nullptr;
    QCheckBox* addSourceColCheck_ = nullptr;
    QCheckBox* unionByNameCheck_ = nullptr;
    QPushButton* scanFolderBtn_ = nullptr;
    QLabel* folderSummaryLabel_ = nullptr;
    QListWidget* matchedFilesList_ = nullptr;
    QTableWidget* folderSchemaTable_ = nullptr;

    // 底部目标入库配置
    QRadioButton* managedRadio_ = nullptr;
    QRadioButton* externalRadio_ = nullptr;
    QLineEdit* targetNameEdit_ = nullptr;
    QCheckBox* replaceExistingCheck_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* importBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;

    ImportPreview lastPreview_;
    std::optional<ImportResult> lastResult_;
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> running_{false};
    std::thread worker_;
    bool updatingUi_ = false;
};

} // namespace aurry::ui
