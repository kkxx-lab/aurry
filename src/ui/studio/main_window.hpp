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
    void openExportDialog();
    void openCommandPalette();
    void toggleTheme();
    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const;
    [[nodiscard]] QString activeSheetSql() const;
    [[nodiscard]] int sheetCount() const;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
