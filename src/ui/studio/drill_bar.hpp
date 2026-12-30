#pragma once

#include "core/pipeline_types.hpp"
#include "core/types.hpp"
#include "ui/theme/aurry_controls.hpp"

#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QPaintEvent;
class QPushButton;
class QScrollArea;
class QTableWidget;

namespace aurry::ui {

class AurryRadioCard;
class AurrySheetFooter;
class AurrySheetHeader;

// 非模态维度层级停靠编辑面板（托管于 MainWindow rightPaneStack，与实时数据网格并排工作）
class HierarchyEditorPanel : public QWidget {
    Q_OBJECT

public:
    explicit HierarchyEditorPanel(QWidget* parent = nullptr);
    HierarchyEditorPanel(const QString& sourceRelation,
                         const std::vector<ColumnSchema>& columns,
                         const std::vector<DimensionHierarchy>& existing,
                         QWidget* parent = nullptr);

    void configure(const QString& sourceRelation,
                   const std::vector<ColumnSchema>& columns,
                   const std::vector<DimensionHierarchy>& existing);

    [[nodiscard]] std::vector<DimensionHierarchy> hierarchies() const;

    // 便于自动化测试调用
    void addColumnPathHierarchy(const QString& name,
                                const std::vector<std::pair<QString, QString>>& levels);
    void addDatePartHierarchy(const QString& name, const QString& dateColumn);
    void applyChanges();
    void cancelChanges();

signals:
    void hierarchiesApplied(const std::vector<aurry::DimensionHierarchy>& hierarchies);
    void cancelled();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void buildUi();
    void reloadList();
    void loadSelectedIntoEditor(int row);
    void saveCurrentEditorToItem();
    void updateKindVisibility();
    void applyTheme();

    QString sourceRelation_;
    std::vector<ColumnSchema> columns_;
    std::vector<DimensionHierarchy> items_;
    int currentIdx_ = -1;
    bool loading_ = false;

    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QLabel* subtitleLabel_ = nullptr;
    QLabel* leftTitle_ = nullptr;
    QLabel* dpNote_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    QLineEdit* nameEdit_ = nullptr;
    AurryRadioCard* colPathCard_ = nullptr;
    AurryRadioCard* datePartCard_ = nullptr;
    QWidget* colPathBox_ = nullptr;
    QWidget* datePartBox_ = nullptr;
    QTableWidget* levelsTable_ = nullptr;
    QComboBox* dateColCombo_ = nullptr;
    QPushButton* addHierBtn_ = nullptr;
    QPushButton* delHierBtn_ = nullptr;
};

// 上下文感知钻取与时间旅行横幅（静默时 0px 完全隐藏；仅在层级激活、明细穿透或时间旅行时展开 34px）
class DrillBar : public QWidget {
    Q_OBJECT

public:
    explicit DrillBar(QWidget* parent = nullptr);

    void setHierarchies(const std::vector<DimensionHierarchy>& hierarchies,
                        const QString& activeHierarchyId);
    void setDrillState(const std::optional<DimensionHierarchy>& activeHierarchy,
                       const DrillState& state);
    void setDrillThroughBanner(bool active, const QString& summaryText = {});
    void setTimeTravelBanner(bool active, const QString& stepLabel = {});

    [[nodiscard]] int breadcrumbChipCount() const;
    [[nodiscard]] bool isDrillThroughActive() const { return drillThroughActive_; }
    [[nodiscard]] bool isContextActive() const;

signals:
    void hierarchySelected(const QString& hierarchyId);
    void manageHierarchiesRequested();
    void rollUpRequested(int targetLevel);
    void exitDrillThroughRequested();
    void saveDrillThroughAsSheetRequested();
    void exitTimeTravelRequested();
    void branchCurrentPreviewRequested();

private:
    void rebuildBreadcrumbs();
    void updateVisibility();
    void applyTheme();

    // 维度层级上下文区
    QWidget* hierarchySection_ = nullptr;
    QComboBox* hierarchyCombo_ = nullptr;
    QWidget* crumbHost_ = nullptr;
    QHBoxLayout* crumbLayout_ = nullptr;
    QPushButton* exitHierBtn_ = nullptr;

    // 明细穿透上下文区
    QWidget* drillThroughBanner_ = nullptr;
    QLabel* drillThroughIcon_ = nullptr;
    QLabel* drillThroughLabel_ = nullptr;
    QPushButton* backToAggBtn_ = nullptr;
    QPushButton* saveDetailSheetBtn_ = nullptr;

    // 时间旅行上下文区
    QWidget* timeTravelBanner_ = nullptr;
    QLabel* timeTravelIcon_ = nullptr;
    QLabel* timeTravelLabel_ = nullptr;
    QPushButton* branchTimeTravelBtn_ = nullptr;
    QPushButton* exitTimeTravelBtn_ = nullptr;

    std::optional<DimensionHierarchy> activeHierarchy_;
    DrillState drillState_;
    bool drillThroughActive_ = false;
    bool timeTravelActive_ = false;
    bool updatingCombo_ = false;
    int chipCount_ = 0;
};

} // namespace aurry::ui
