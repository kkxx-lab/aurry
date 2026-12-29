#pragma once

#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QDialog>
#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QRadioButton;
class QTableWidget;

namespace aurry::ui {

// 维度层级管理与编辑弹窗（支持自定义多列层级 ColumnPath 与日期自动层级 DatePart）
class HierarchyEditorDialog : public QDialog {
    Q_OBJECT

public:
    HierarchyEditorDialog(const QString& sourceRelation,
                          const std::vector<ColumnSchema>& columns,
                          const std::vector<DimensionHierarchy>& existing,
                          QWidget* parent = nullptr);

    [[nodiscard]] std::vector<DimensionHierarchy> hierarchies() const;

    // 便于自动化测试调用
    void addColumnPathHierarchy(const QString& name,
                                const std::vector<std::pair<QString, QString>>& levels);
    void addDatePartHierarchy(const QString& name, const QString& dateColumn);

private:
    void reloadList();
    void loadSelectedIntoEditor(int row);
    void saveCurrentEditorToItem();
    void updateKindVisibility();

    QString sourceRelation_;
    std::vector<ColumnSchema> columns_;
    std::vector<DimensionHierarchy> items_;
    int currentIdx_ = -1;
    bool loading_ = false;

    QListWidget* listWidget_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    QRadioButton* colPathRadio_ = nullptr;
    QRadioButton* datePartRadio_ = nullptr;
    QWidget* colPathBox_ = nullptr;
    QWidget* datePartBox_ = nullptr;
    QTableWidget* levelsTable_ = nullptr;
    QComboBox* dateColCombo_ = nullptr;
    QPushButton* addHierBtn_ = nullptr;
    QPushButton* delHierBtn_ = nullptr;
};

// 维度层级面包屑下钻/上卷条 + 明细穿透横幅 + 图表/导出快捷按钮
class DrillBar : public QWidget {
    Q_OBJECT

public:
    explicit DrillBar(QWidget* parent = nullptr);

    void setHierarchies(const std::vector<DimensionHierarchy>& hierarchies,
                        const QString& activeHierarchyId);
    void setDrillState(const std::optional<DimensionHierarchy>& activeHierarchy,
                       const DrillState& state);
    void setDrillThroughBanner(bool active, const QString& summaryText = {});
    void setChartChecked(bool checked);
    void setTimeTravelBanner(bool active, const QString& stepLabel = {});

    [[nodiscard]] int breadcrumbChipCount() const;
    [[nodiscard]] bool isDrillThroughActive() const { return drillThroughActive_; }

signals:
    void hierarchySelected(const QString& hierarchyId);
    void manageHierarchiesRequested();
    void rollUpRequested(int targetLevel);
    void exitDrillThroughRequested();
    void saveDrillThroughAsSheetRequested();
    void exitTimeTravelRequested();
    void toggleChartRequested(bool visible);
    void exportRequested();

private:
    void rebuildBreadcrumbs();
    void applyTheme();

    QComboBox* hierarchyCombo_ = nullptr;
    QPushButton* manageHierBtn_ = nullptr;
    QWidget* crumbHost_ = nullptr;
    QHBoxLayout* crumbLayout_ = nullptr;

    QWidget* drillThroughBanner_ = nullptr;
    QLabel* drillThroughLabel_ = nullptr;
    QPushButton* backToAggBtn_ = nullptr;
    QPushButton* saveDetailSheetBtn_ = nullptr;

    QWidget* timeTravelBanner_ = nullptr;
    QLabel* timeTravelLabel_ = nullptr;
    QPushButton* exitTimeTravelBtn_ = nullptr;

    QPushButton* chartBtn_ = nullptr;
    QPushButton* exportBtn_ = nullptr;

    std::optional<DimensionHierarchy> activeHierarchy_;
    DrillState drillState_;
    bool drillThroughActive_ = false;
    bool updatingCombo_ = false;
    int chipCount_ = 0;
};

} // namespace aurry::ui
