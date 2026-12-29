#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;

namespace aurry::ui {

class DataGridView;

// 通用表对比视图（简洁单行配置 + 大字号等宽指标卡片筛选 + 差异高亮网格 + 导出）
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

signals:
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void statusMessageChanged(const QString& text);

private:
    struct KpiCardWidgets {
        QPushButton* button = nullptr;
        QLabel* dot = nullptr;
        QLabel* title = nullptr;
        QLabel* count = nullptr;
    };

    void reloadCommonColumns();
    void pickColumnsDialog(bool isKeyPicker);
    void updatePickerButtonTexts();
    void updateKpiCards();
    void applyTheme();

    IQueryEngine* engine_ = nullptr;
    IPipelineCompiler* compiler_ = nullptr;
    IIngestService* ingest_ = nullptr;

    QComboBox* leftCombo_ = nullptr;
    QComboBox* rightCombo_ = nullptr;
    QPushButton* keyColsBtn_ = nullptr;
    QPushButton* compareColsBtn_ = nullptr;
    QDoubleSpinBox* toleranceSpin_ = nullptr;
    QCheckBox* ignoreWsCheck_ = nullptr;
    QCheckBox* ignoreCaseCheck_ = nullptr;
    QPushButton* runBtn_ = nullptr;
    QPushButton* exportBtn_ = nullptr;

    KpiCardWidgets cardAll_;
    KpiCardWidgets cardAdded_;
    KpiCardWidgets cardRemoved_;
    KpiCardWidgets cardChanged_;
    KpiCardWidgets cardUnchanged_;
    QLabel* infoLabel_ = nullptr;

    DataGridView* diffGrid_ = nullptr;

    std::vector<std::string> commonColumns_;
    std::vector<std::string> selectedKeys_;
    std::vector<std::string> selectedCompareCols_;
    QString activeStatusFilter_;
    QString lastDiffSql_;
    TableDiffSummary lastSummary_;
    bool reloadingCombos_ = false;
};

} // namespace aurry::ui
