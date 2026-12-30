#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QPointer>
#include <QString>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace aurry::ui {

class AurryPopover;
class AurrySegmentedControl;
class AurryToggleSwitch;
class DataGridView;

// 通用全宽表对比视图（单层 40px 统一命令条 + [⚙ 选项] 浮层 + 50px 瑞士金融账簿连续 KPI 条 + 4px 构成条 + 100% 铺满差异网格）
class TableDiffView : public QWidget {
    Q_OBJECT

public:
    TableDiffView(IQueryEngine* engine,
                  IPipelineCompiler* compiler,
                  IIngestService* ingest,
                  QWidget* parent = nullptr);

    void refreshRelations();
    void setThousandSeparatorEnabled(bool enabled);
    void setSpec(const TableDiffSpec& spec);
    [[nodiscard]] TableDiffSpec currentSpec() const;
    [[nodiscard]] TableDiffSummary lastSummary() const { return lastSummary_; }

    void runDiff();
    void setStatusFilter(const QString& status); // "" | "新增" | "删除" | "变更" | "一致"
    void showFindBar();
    void exportDiffResult();

    // 表对比展示模式控制
    void setMergedMode(bool merged);
    [[nodiscard]] bool isMergedMode() const { return mergedMode_; }
    void setOnlyChangedColumns(bool onlyChanged);
    [[nodiscard]] bool isOnlyChangedColumns() const { return onlyChangedCols_; }
    void swapRelations();

signals:
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void statusMessageChanged(const QString& text);
    void queryRunningChanged(bool running, const QString& detail);

private:
    class OptionsTriggerButton;
    class LedgerKpiStrip;
    class CompositionBar;

    void reloadCommonColumns();
    void showColumnPickerPopover(bool isKeyPicker);
    void updatePickerButtonTexts();
    void updateOptionsIndicator();
    void updateKpiCards();
    [[nodiscard]] QString buildStatusSummaryText() const;
    void showInlineBanner(const QString& text, bool isError);
    void applyTheme();

    IQueryEngine* engine_ = nullptr;
    IPipelineCompiler* compiler_ = nullptr;
    IIngestService* ingest_ = nullptr;

    QWidget* commandBar_ = nullptr;
    QComboBox* leftCombo_ = nullptr;
    QPushButton* swapBtn_ = nullptr;
    QComboBox* rightCombo_ = nullptr;
    QPushButton* keyColsBtn_ = nullptr;
    QPushButton* compareColsBtn_ = nullptr;
    OptionsTriggerButton* optionsBtn_ = nullptr;
    AurryPopover* optionsPopover_ = nullptr;
    QWidget* optionsCard_ = nullptr;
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
    CompositionBar* compositionBar_ = nullptr;

    QWidget* infoBanner_ = nullptr;
    QLabel* infoLabel_ = nullptr;
    bool infoIsError_ = false;

    DataGridView* diffGrid_ = nullptr;

    std::vector<std::string> commonColumns_;
    std::vector<std::string> selectedKeys_;
    std::vector<std::string> selectedCompareCols_;
    QString activeStatusFilter_;
    QString lastDiffSql_;
    TableDiffSummary lastSummary_;
    bool mergedMode_ = true;
    bool onlyChangedCols_ = false;
    bool reloadingCombos_ = false;
};

} // namespace aurry::ui
