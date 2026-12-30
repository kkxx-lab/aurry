#pragma once

#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QWidget>

#include <vector>

class QFrame;
class QHBoxLayout;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QSplitter;
class QStackedWidget;
class QVBoxLayout;

namespace aurry::ui {

class AurryHairlineSplitter;
class AurryTabBar;
class ColumnProfileDrawer;
class DuckDbSqlHighlighter;

// 40px 内联流水线与快捷操作丝带（锁死 Datum H1 = 90.5px：编辑部级细线步骤芯片 + 下钻/图表/SQL/导出）
class PipelineRibbon : public QWidget {
    Q_OBJECT

public:
    static constexpr int kPreviewAllSteps = -1;
    static constexpr int kPreviewSourceOnly = -2;

    explicit PipelineRibbon(QWidget* parent = nullptr);

    void setPipeline(const PipelineDef& pipeline, int activePreviewStep);
    void setHierarchies(const std::vector<DimensionHierarchy>& hierarchies,
                        const QString& activeHierarchyId);
    void setChartChecked(bool checked);
    void setInspectorChecked(bool checked);
    void setSqlChecked(bool checked);
    void setHasDrillableContext(bool drillable);
    void setExportEnabled(bool enabled);
    void setEditingStepIndex(int stepIndex); // -1 = none; highlights chip while editing in drawer
    void clear();

    [[nodiscard]] int visibleStepChipCount() const { return visibleStepChips_; }

signals:
    void addStepRequested(aurry::StepKind kind);
    void editStepRequested(int index);
    void deleteStepRequested(int index);
    void toggleStepEnabledRequested(int index, bool enabled);
    void moveStepRequested(int fromIndex, int toIndex);
    void previewStepSelected(int upToStep);
    void branchSheetRequested(int upToStep);

    void hierarchySelected(const QString& hierarchyId);
    void manageHierarchiesRequested();
    void toggleChartRequested(bool visible);
    void exportRequested();

    // v4 additive hooks
    void inspectSqlRequested();
    void inspectStepRequested(int index);
    void toggleInspectorRequested();

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void updateResponsiveLayout();
    void rebuildChips();
    void rebuildDrillMenu();
    void applyTheme();

    PipelineDef pipeline_;
    int activePreviewStep_ = kPreviewAllSteps;
    int editingStepIndex_ = -1;
    int visibleStepChips_ = 0;
    int lastRibbonWidth_ = 0;
    bool hasDrillableContext_ = false;
    bool compactActions_ = false;
    bool rebuildPending_ = false;

    std::vector<DimensionHierarchy> hierarchies_;
    QString activeHierarchyId_;

    QWidget* chipsHost_ = nullptr;
    QHBoxLayout* chipsLayout_ = nullptr;
    QMenu* addStepMenu_ = nullptr;

    QFrame* rightSep_ = nullptr;
    QPushButton* drillMenuBtn_ = nullptr;
    QMenu* drillMenu_ = nullptr;
    QPushButton* chartBtn_ = nullptr;
    QPushButton* sqlBtn_ = nullptr;
    QPushButton* exportBtn_ = nullptr;
    QPushButton* inspectorBtn_ = nullptr;
};

// 统一 304px 三标签右侧检查器（步骤 [N] | SQL | 画像），顶部紧凑时间线 + 底部实时步骤详情与 CTE 预览
class PipelinePanel : public QWidget {
    Q_OBJECT

public:
    static constexpr int kPreviewAllSteps = -1;
    static constexpr int kPreviewSourceOnly = -2;

    explicit PipelinePanel(QWidget* parent = nullptr);

    void setPipeline(const PipelineDef& pipeline, int activePreviewStep,
                     const QString& compiledSql);
    void clear();

    [[nodiscard]] int displayedStepCount() const { return displayedSteps_; }
    [[nodiscard]] QString previewSql() const;

    // v3/v4 三标签检查器控制接口 (0=步骤, 1=SQL, 2=画像)
    void setInspectorTab(int tabIndex);
    [[nodiscard]] int currentInspectorTab() const;
    [[nodiscard]] ColumnProfileDrawer* profileDrawer() const { return profileDrawer_; }
    void selectStepForDetail(int index);

    void setAvailableColumns(const std::vector<ColumnSchema>& columns);
    void showProfileLoading(const QString& columnName, const QString& typeLabel = {});
    void showProfile(const ColumnFullProfile& profile);
    void showProfileError(const QString& columnName, const QString& errorMessage);
    void clearProfile();

signals:
    void addStepRequested(aurry::StepKind kind);
    void editStepRequested(int index);
    void deleteStepRequested(int index);
    void toggleStepEnabledRequested(int index, bool enabled);
    void moveStepRequested(int fromIndex, int toIndex);
    void previewStepSelected(int upToStep);
    void branchSheetRequested(int upToStep);
    void sendSqlToWorkbenchRequested(const QString& sql);
    void collapseRequested();
    void inspectColumnRequested(const QString& columnName);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuildCards();
    void rebuildStepDetailPane();
    void adjustTimelineSplit();
    [[nodiscard]] QString extractStepCteSql(int stepIndex) const;
    void rebuildProfileEmptyPills();
    void updateSqlScopeBadge();
    void applyTheme();

    PipelineDef pipeline_;
    QString compiledSql_;
    int activePreviewStep_ = kPreviewAllSteps;
    int selectedStepIndex_ = -1;
    int displayedSteps_ = 0;
    std::vector<ColumnSchema> availableColumns_;

    // 顶部 40px 标签条（锁死 Datum H1 = 90.5px）
    QWidget* tabHeader_ = nullptr;
    AurryTabBar* tabBar_ = nullptr;
    QPushButton* collapseBtn_ = nullptr;
    QStackedWidget* tabStack_ = nullptr;

    // Tab 0: 步骤流水线（零空白垂直分栏：上 52% 时间线 + 下 44%+ 步骤详情与 CTE 预览）
    QWidget* sourceSubBar_ = nullptr;
    QPushButton* sourceChipBtn_ = nullptr;
    QPushButton* addStepBtn_ = nullptr;
    QMenu* addStepMenu_ = nullptr;
    AurryHairlineSplitter* stepsSplitter_ = nullptr;
    QScrollArea* scrollArea_ = nullptr;
    QWidget* cardsHost_ = nullptr;
    QVBoxLayout* cardsLayout_ = nullptr;

    // Tab 0 下半区：实时步骤详情与 CTE 预览卡
    QWidget* stepDetailPane_ = nullptr;
    QLabel* detailStepBadge_ = nullptr;
    QLabel* detailStepTitle_ = nullptr;
    QLabel* detailStepState_ = nullptr;
    QWidget* detailParamsHost_ = nullptr;
    QVBoxLayout* detailParamsLayout_ = nullptr;
    QLabel* detailSqlCaption_ = nullptr;
    QPlainTextEdit* detailCteEdit_ = nullptr;
    DuckDbSqlHighlighter* detailCteHighlighter_ = nullptr;
    QWidget* detailActionBar_ = nullptr;
    QPushButton* detailEditBtn_ = nullptr;
    QPushButton* detailToggleBtn_ = nullptr;
    QPushButton* detailBranchBtn_ = nullptr;
    QPushButton* detailDeleteBtn_ = nullptr;

    // Tab 1: 全高 SQL 视图
    QWidget* sqlSubBar_ = nullptr;
    QLabel* sqlScopeLabel_ = nullptr;
    QPushButton* copySqlBtn_ = nullptr;
    QPushButton* sendSqlBtn_ = nullptr;
    QPlainTextEdit* sqlPreviewEdit_ = nullptr;
    DuckDbSqlHighlighter* sqlHighlighter_ = nullptr;

    // Tab 2: 列画像托管
    QStackedWidget* profileStack_ = nullptr;
    QWidget* profileEmptyPage_ = nullptr;
    QLabel* profileEmptyIcon_ = nullptr;
    QLabel* profileEmptyHint_ = nullptr;
    QWidget* profilePillsHost_ = nullptr;
    QVBoxLayout* profilePillsLayout_ = nullptr;
    ColumnProfileDrawer* profileDrawer_ = nullptr;
};

} // namespace aurry::ui
