#pragma once

#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "ui/theme/aurry_controls.hpp"

#include <QPointer>
#include <QString>
#include <QStringList>

#include <atomic>
#include <optional>

class QThread;

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QMenu;
class QPaintEvent;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QWidget;

namespace aurry::ui {

class AurryRadioCard;
class AurrySegmentedControl;
class AurrySheetFooter;
class AurrySheetHeader;

// 多格式离线导入工作区页（全画布嵌入式 QWidget · 单文件 / 文件夹 / 剪贴板粘贴）
class ImportWizard : public QWidget {
    Q_OBJECT

public:
    ImportWizard(IIngestService* ingest, IQueryEngine* engine, QWidget* parent = nullptr);
    ~ImportWizard() override;

    void openSingleFileMode(const QString& initialPath = {});
    void setInitialPath(const QString& path);
    void setTargetName(const QString& name);
    void setImportMode(ImportMode mode);
    void triggerPreview();
    void startImport();
    void cancelAndWait();
    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }

    // Lane F 新增：直达第 3 页「剪贴板粘贴建表」（供欢迎页 ⌘V、⌘K 命令面板及测试调用）
    void openClipboardMode(const QString& initialText = {});
    void setClipboardText(const QString& text);
    void setMultiSheetMode(MultiSheetMode mode);
    void setSelectedSubObjects(const QStringList& names);

    [[nodiscard]] ImportRequest buildRequest() const;
    [[nodiscard]] std::optional<ImportResult> lastResult() const { return lastResult_; }
    [[nodiscard]] int previewRowCount() const;
    [[nodiscard]] int schemaRowCount() const;
    [[nodiscard]] int clipboardPreviewRowCount() const;

    // v4 便于单元测试验证路径净化与自适应预览高度
    [[nodiscard]] QString displayedIdentityMetadata() const;
    [[nodiscard]] int previewTableHeight() const;
    [[nodiscard]] bool isFormatStripVisible() const;
    [[nodiscard]] bool isEncodingControlVisible() const;

signals:
    void importSucceeded(const aurry::ImportResult& result);
    void closeRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void browseSingleFile();
    void browseFolder();
    void runSingleFilePreview();
    void runFolderPreview();
    void runClipboardPreview();
    void populateSinglePreview(const ImportPreview& preview);
    void populateFolderPreview(const FolderPreview& preview);
    void populateClipboardPreview(const ImportPreview& preview);
    void fitPreviewColumns(QTableWidget* table);
    void updateAdaptivePreviewHeight();
    void updateSubObjectControls();
    void rebuildSubObjectSelectionMenu(const QStringList& items);
    void updateSubObjectSelectBtnLabel();
    [[nodiscard]] QStringList checkedSubObjects() const;
    void updateFileIdentityDisplay();
    void updateFolderIdentityDisplay();
    void updateStorageModeAvailability(bool supportsExternal);
    void setSchemaAccordionExpanded(bool expanded);
    void applyTheme();
    void finishWorker();

    IIngestService* ingest_ = nullptr;
    IQueryEngine* engine_ = nullptr;

    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySegmentedControl* modeSeg_ = nullptr;
    QStackedWidget* modeStack_ = nullptr;

    // Tab 0: 单文件导入
    QString currentFilePath_;
    QFrame* fileIdentityBar_ = nullptr;
    QLabel* fileIdIcon_ = nullptr;
    QLabel* fileNameLabel_ = nullptr;
    QLabel* fileMetaLabel_ = nullptr;
    QPushButton* browseFileBtn_ = nullptr;
    QPushButton* refreshPreviewBtn_ = nullptr;

    QWidget* formatStrip_ = nullptr;
    QLabel* encodingLabel_ = nullptr;
    QComboBox* encodingCombo_ = nullptr;
    QLabel* delimiterLabel_ = nullptr;
    QComboBox* delimiterCombo_ = nullptr;
    QLabel* skipRowsLabel_ = nullptr;
    QSpinBox* skipRowsSpin_ = nullptr;
    QCheckBox* hasHeaderCheck_ = nullptr;
    QCheckBox* protectLongIdCheck_ = nullptr;

    // 工作表 / 子表控制行（单表 | 合并全部 | 分别导入 + 仅选部分…）
    QWidget* subObjectRow_ = nullptr;
    QLabel* subObjectLabel_ = nullptr;
    QComboBox* subObjectCombo_ = nullptr;
    AurrySegmentedControl* multiSheetSeg_ = nullptr;
    QPushButton* subObjectSelectBtn_ = nullptr;
    QMenu* subObjectSelectMenu_ = nullptr;
    QCheckBox* addSourceSheetCheck_ = nullptr;
    bool subObjectsAreXlsx_ = false;
    QStringList availableSubObjects_;

    QTableWidget* previewTable_ = nullptr;

    // 合并入顶栏的软胶囊长编码保护切换按钮（默认折叠 schemaTable_，彻底消除绿色左彩条与多余手风琴行）
    QPushButton* schemaPillBtn_ = nullptr;
    QTableWidget* schemaTable_ = nullptr;
    bool schemaExpanded_ = false;
    bool hasProtectedCols_ = false;
    int protectedColCount_ = 0;

    // Tab 1: 文件夹批量合并
    QString currentFolderPath_;
    QFrame* folderIdentityBar_ = nullptr;
    QLabel* folderIdIcon_ = nullptr;
    QLabel* folderNameLabel_ = nullptr;
    QLabel* folderParentLabel_ = nullptr;
    QPushButton* browseFolderBtn_ = nullptr;
    QPushButton* scanFolderBtn_ = nullptr;
    QComboBox* globCombo_ = nullptr;
    QCheckBox* recursiveCheck_ = nullptr;
    QCheckBox* addSourceColCheck_ = nullptr;
    QCheckBox* unionByNameCheck_ = nullptr;
    QLabel* folderSummaryLabel_ = nullptr;
    QListWidget* matchedFilesList_ = nullptr;
    QTableWidget* folderSchemaTable_ = nullptr;

    // Tab 2: 剪贴板粘贴建表
    QPushButton* pasteClipboardBtn_ = nullptr;
    QCheckBox* clipHeaderCheck_ = nullptr;
    QCheckBox* clipProtectLongIdCheck_ = nullptr;
    QLabel* clipShieldIcon_ = nullptr;
    QLabel* clipStatusLabel_ = nullptr;
    QPlainTextEdit* clipTextEdit_ = nullptr;
    QTableWidget* clipPreviewTable_ = nullptr;
    QTimer* clipPreviewTimer_ = nullptr;
    ImportPreview lastClipPreview_;
    bool clipHasProtectedCols_ = false;

    // 底部目标入库配置（两张并排 74px AurryRadioCard，零 QGroupBox！）
    AurryRadioCard* managedCard_ = nullptr;
    AurryRadioCard* externalCard_ = nullptr;
    QLineEdit* targetNameEdit_ = nullptr;
    QCheckBox* replaceExistingCheck_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;

    ImportPreview lastPreview_;
    std::optional<ImportResult> lastResult_;
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> running_{false};
    QPointer<QThread> worker_;
    bool updatingUi_ = false;
};

} // namespace aurry::ui
