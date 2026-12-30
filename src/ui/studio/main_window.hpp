#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"

#include <QMainWindow>
#include <QString>

#include <memory>

class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;

namespace aurry::ui {

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(IQueryEngine* engine,
               IPipelineCompiler* compiler,
               IIngestService* ingest,
               QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openWorkspaceFile(const QString& path);
    bool saveWorkspace();
    bool saveWorkspaceAs(const QString& path = {});

    // 供程序入口、命令面板及自动化测试调用的公开控制接口
    void refreshCatalog();
    void switchViewMode(int modeIndex); // 0=数据分析, 1=SQL 工作台, 2=表对比
    [[nodiscard]] int currentViewMode() const;
    QString createSheetFromRelation(const QString& relationName, const QString& sheetName = {});
    void activateSheet(const QString& sheetId);
    void appendStepToActiveSheet(const PipelineStep& step);
    void setActiveSheetPreviewStep(int upToStep);
    void setActiveSheetChartVisible(bool visible);
    void setActiveSheetChartSpec(const ChartSpec& spec);
    void openImportWizard(const QString& initialPath = {});
    void openClipboardImportWizard(const QString& initialText = {});
    void openExportDialog();
    void openCommandPalette();
    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const;
    [[nodiscard]] QString activeSheetSql() const;
    [[nodiscard]] int sheetCount() const;

    // v3/v4 空间人体工学、三标签检查器、非模态步骤编辑抽屉与每工作表 Undo/Redo 控制接口
    void setCatalogVisible(bool visible);
    [[nodiscard]] bool isCatalogVisible() const;
    void setInspectorVisible(bool visible);
    [[nodiscard]] bool isInspectorVisible() const;
    void setInspectorTab(int tabIndex); // 0=步骤, 1=SQL, 2=画像
    [[nodiscard]] int currentInspectorTab() const;

    // Tier 3 非模态右侧步骤编辑抽屉（与实时可滚动 DataGrid 并排工作）
    void openStepEditorDrawer(aurry::StepKind kind, int editStepIndex = -1);
    void applyStepEditorDrawer();
    void closeStepEditorDrawer(bool forceDiscard = false);
    [[nodiscard]] bool isStepEditorDrawerOpen() const;

    // 非模态维度层级停靠面板 & 内联/全画布工作流状态查询接口
    void openHierarchyEditor();
    void closeHierarchyEditor();
    [[nodiscard]] bool isHierarchyEditorOpen() const;
    [[nodiscard]] bool isCommandPaletteOpen() const;
    [[nodiscard]] bool isImportPageOpen() const;
    [[nodiscard]] bool isExportPageOpen() const;

    bool undoActiveSheet();
    bool redoActiveSheet();
    [[nodiscard]] bool canUndoActiveSheet() const;
    [[nodiscard]] bool canRedoActiveSheet() const;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
