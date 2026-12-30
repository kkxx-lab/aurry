#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"
#include "ui/common/ui_channel_scope.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QHBoxLayout;
class QLabel;
class QPushButton;
class QResizeEvent;
class QVBoxLayout;

namespace aurry::ui {

class AurryPopover;
class AurrySegmentedControl;
class AurryToggleSwitch;
class DataGridView;

// 通用全宽表对比视图（单层 40px 统一命令条 + [⚙ 选项] 浮层 + 48px 抬升胶囊 KPI 托盘 + 34px 紧凑差异网格，全异步无阻塞）
class TableDiffView : public QWidget {
    Q_OBJECT

public:
    TableDiffView(IQueryEngine* engine,
                  IPipelineCompiler* compiler,
                  IIngestService* ingest,
                  QWidget* parent = nullptr);
    ~TableDiffView() override;

    void refreshRelations();
    void setThousandSeparatorEnabled(bool enabled);
    void setSpec(const TableDiffSpec& spec);
    [[nodiscard]] TableDiffSpec currentSpec() const;
    [[nodiscard]] TableDiffSummary lastSummary() const { return lastSummary_; }

    void runDiff();
    void cancelDiff();
    void setStatusFilter(const QString& status); // "" | "新增" | "删除" | "变更" | "一致"
    void showFindBar();
    void exportDiffResult();

    // 表对比展示模式控制
    void setMergedMode(bool merged);
    [[nodiscard]] bool isMergedMode() const { return mergedMode_; }
    void setOnlyChangedColumns(bool onlyChanged);
    [[nodiscard]] bool isOnlyChangedColumns() const { return onlyChangedCols_; }
    void swapRelations();

protected:
    void resizeEvent(QResizeEvent* event) override;

signals:
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void statusMessageChanged(const QString& text);
    void queryRunningChanged(bool running, const QString& detail);
    void exportRequested(const QString& sql, const QString& defaultName);

private:
    class OptionsTriggerButton;
    class LedgerKpiStrip;

    void applyCatalogSnapshot(CatalogSnapshot&& snap, bool preserveCurrentSpec);
    void reloadCommonColumnsFromCache();
    void reloadCommonColumns();
    void parseSummaryResult(const QueryResultTable& table);
    void emitIdleIfFinished();
    void showColumnPickerPopover(bool isKeyPicker);
    void updatePickerButtonTexts();
    void updateOptionsIndicator();
    void updateKpiCards();
    [[nodiscard]] QString buildStatusSummaryText() const;
    void showInlineBanner(const QString& text, bool isError);
    void updateResponsiveLayout();
    void applyTheme();

    IQueryEngine* engine_ = nullptr;
    IPipelineCompiler* compiler_ = nullptr;
    IIngestService* ingest_ = nullptr;
    UiChannelScope scope_;

    QWidget* commandBar_ = nullptr;
    QHBoxLayout* cmdLay_ = nullptr;
    QComboBox* leftCombo_ = nullptr;
    QPushButton* swapBtn_ = nullptr;
    QComboBox* rightCombo_ = nullptr;
    QPushButton* keyColsBtn_ = nullptr;
    QPushButton* compareColsBtn_ = nullptr;
    OptionsTriggerButton* optionsBtn_ = nullptr;
    AurryPopover* optionsPopover_ = nullptr;
    QWidget* optionsCard_ = nullptr;
    QWidget* optionsDisplaySection_ = nullptr;
    QVBoxLayout* optionsDisplayLay_ = nullptr;
    QLabel* optionsIconLabel_ = nullptr;
    QDoubleSpinBox* toleranceSpin_ = nullptr;
    QCheckBox* ignoreWsCheck_ = nullptr;
    QCheckBox* ignoreCaseCheck_ = nullptr;
    QPushButton* resetOptionsBtn_ = nullptr;
    QPointer<AurryPopover> columnPickerPopover_;
    bool columnPickerIsKey_ = false;

    AurrySegmentedControl* diffModeSeg_ = nullptr;
    AurryToggleSwitch* onlyChangedSwitch_ = nullptr;
    QPushButton* exportBtn_ = nullptr;
    QPushButton* runBtn_ = nullptr;

    LedgerKpiStrip* ledgerStrip_ = nullptr;

    QWidget* infoBanner_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    bool infoIsError_ = false;

    DataGridView* diffGrid_ = nullptr;

    CatalogSnapshot cachedCatalog_;
    bool hasCatalogSnapshot_ = false;
    bool catalogExplicitSpecLocked_ = false;
    bool pendingRunAfterCatalog_ = false;

    std::vector<std::string> commonColumns_;
    std::vector<std::string> selectedKeys_;
    std::vector<std::string> selectedCompareCols_;
    QString activeStatusFilter_;
    QString lastDiffSql_;
    TableDiffSummary lastSummary_;
    bool summaryRunning_ = false;
    bool gridRunning_ = false;
    bool mergedMode_ = true;
    bool onlyChangedCols_ = false;
    bool reloadingCombos_ = false;
    bool compactButtons_ = false;
    bool compactDisplayInOptions_ = false;
};

} // namespace aurry::ui
