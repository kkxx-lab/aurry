#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QDialog>
#include <QString>
#include <QWidget>

#include <atomic>
#include <optional>
#include <thread>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;

namespace aurry::ui {

class DuckDbSqlHighlighter;

struct StepEditorContext {
    IQueryEngine* engine = nullptr;
    IPipelineCompiler* compiler = nullptr;
    std::vector<ColumnSchema> inputColumns;
    std::vector<RelationInfo> catalogRelations;
    QString prevStepSql;
};

// 可复用的可视化递归条件树编辑器（AND/OR/NOT 嵌套、全部 20 操作符、按列对比、批量粘贴 IN 列表）
class FilterTreeWidget : public QWidget {
    Q_OBJECT

public:
    explicit FilterTreeWidget(const std::vector<ColumnSchema>& columns, QWidget* parent = nullptr);

    void setFilterNode(const FilterNode& node);
    [[nodiscard]] FilterNode filterNode() const;
    void addConditionRow(const FilterNode& cond);

private:
    std::vector<ColumnSchema> columns_;
    QWidget* rootGroupWidget_ = nullptr;
    QVBoxLayout* outerLayout_ = nullptr;
};

// (1) 列管理与清洗编辑器
class ColumnOpsStepDialog : public QDialog {
    Q_OBJECT

public:
    ColumnOpsStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const ColumnOpsSpec& spec);

private:
    void syncActionEditorFromSelection(int row);
    void saveActionEditorToSelection();
    void updateActionFieldVisibility();

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ColumnAction> actions_;
    int currentActionIdx_ = -1;
    bool loadingAction_ = false;

    QLineEdit* labelEdit_ = nullptr;
    QListWidget* colList_ = nullptr;
    QCheckBox* keepOnlySelectedCheck_ = nullptr;
    QListWidget* actionList_ = nullptr;

    QComboBox* actKindCombo_ = nullptr;
    QComboBox* actColCombo_ = nullptr;
    QWidget* renameBox_ = nullptr;
    QLineEdit* renameEdit_ = nullptr;
    QWidget* castBox_ = nullptr;
    QComboBox* castTypeCombo_ = nullptr;
    QCheckBox* safeTryCastCheck_ = nullptr;
    QWidget* fillBox_ = nullptr;
    QLineEdit* fillValEdit_ = nullptr;
    QComboBox* fillTypeCombo_ = nullptr;
    QWidget* trimBox_ = nullptr;
    QComboBox* trimModeCombo_ = nullptr;
    QWidget* regexBox_ = nullptr;
    QLineEdit* regexPatEdit_ = nullptr;
    QLineEdit* regexRepEdit_ = nullptr;
    QCheckBox* regexGlobalCheck_ = nullptr;
    QWidget* splitBox_ = nullptr;
    QLineEdit* splitDelimEdit_ = nullptr;
    QTableWidget* splitPartsTable_ = nullptr;
};

// (2) 条件筛选编辑器
class FilterStepDialog : public QDialog {
    Q_OBJECT

public:
    FilterStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                     QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const FilterSpec& spec);

private:
    StepEditorContext ctx_;
    std::string stepId_;
    QLineEdit* labelEdit_ = nullptr;
    FilterTreeWidget* treeWidget_ = nullptr;
};

// (3) 派生计算与可视化窗口函数编辑器
class ComputeWindowStepDialog : public QDialog {
    Q_OBJECT

public:
    ComputeWindowStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                            QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const ComputeWindowSpec& spec);

private:
    void reloadItemList();
    void loadItemIntoEditor(int idx);
    void saveEditorToItem();
    void rebuildCaseTable();

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ComputeItem> items_;
    int currentIdx_ = -1;
    bool loading_ = false;

    QLineEdit* labelEdit_ = nullptr;
    QListWidget* itemList_ = nullptr;
    QLineEdit* outColEdit_ = nullptr;
    QCheckBox* overwriteCheck_ = nullptr;
    QTabWidget* modeTabs_ = nullptr;

    // Expression
    QPlainTextEdit* exprEdit_ = nullptr;

    // CASE WHEN
    QTableWidget* caseTable_ = nullptr;
    QLineEdit* elseExprEdit_ = nullptr;

    // Window
    QComboBox* winFuncCombo_ = nullptr;
    QComboBox* winTargetCombo_ = nullptr;
    QListWidget* partitionList_ = nullptr;
    QTableWidget* orderByTable_ = nullptr;
    QSpinBox* ntileSpin_ = nullptr;
    QSpinBox* offsetSpin_ = nullptr;
    QLineEdit* defaultExprEdit_ = nullptr;
    QComboBox* frameCombo_ = nullptr;
};

// (4) 分组汇总与透视/逆透视编辑器
class AggregatePivotStepDialog : public QDialog {
    Q_OBJECT

public:
    AggregatePivotStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                             QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const AggregatePivotSpec& spec);

private:
    void addAggRow(const AggSpec& a);
    void updateHavingButton();

    StepEditorContext ctx_;
    std::string stepId_;
    std::optional<FilterNode> havingFilter_;

    QLineEdit* labelEdit_ = nullptr;
    QTabWidget* modeTabs_ = nullptr;

    // GroupBy
    QListWidget* groupByList_ = nullptr;
    QCheckBox* rollupCheck_ = nullptr;
    QTableWidget* aggTable_ = nullptr;
    QPushButton* havingBtn_ = nullptr;
    QPushButton* clearHavingBtn_ = nullptr;

    // Pivot
    QListWidget* pivotRowKeysList_ = nullptr;
    QComboBox* pivotColCombo_ = nullptr;
    QComboBox* pivotValCombo_ = nullptr;
    QComboBox* pivotAggCombo_ = nullptr;
    QLineEdit* pivotInValuesEdit_ = nullptr;

    // Unpivot
    QListWidget* unpivotColsList_ = nullptr;
    QLineEdit* unpivotNameEdit_ = nullptr;
    QLineEdit* unpivotValEdit_ = nullptr;
    QCheckBox* unpivotNullsCheck_ = nullptr;
};

// (5) 多表关联与集合运算编辑器（含实时异步 IQueryEngine::analyze_join 匹配率与扇出膨胀预检卡片）
class JoinSetOpStepDialog : public QDialog {
    Q_OBJECT

public:
    JoinSetOpStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);
    ~JoinSetOpStepDialog() override;

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const JoinSetOpSpec& spec);
    void triggerPreflightNow();
    [[nodiscard]] QString preflightSummaryText() const;

private:
    void reloadRightSchema();
    void addKeyRow(const JoinKeyPair& kp);
    void schedulePreflight();
    void runPreflightAsync();
    void displayPreflightReport(const JoinPreflightReport& rep);
    void joinPreflightThread();

    StepEditorContext ctx_;
    std::string stepId_;
    std::vector<ColumnSchema> rightCols_;

    QLineEdit* labelEdit_ = nullptr;
    QTabWidget* modeTabs_ = nullptr;

    // Join
    QComboBox* joinRightCombo_ = nullptr;
    QComboBox* joinTypeCombo_ = nullptr;
    QLineEdit* rightPrefixEdit_ = nullptr;
    QTableWidget* keysTable_ = nullptr;
    QListWidget* rightColsList_ = nullptr;
    QFrame* preflightCard_ = nullptr;
    QLabel* preflightTitle_ = nullptr;
    QLabel* preflightStats_ = nullptr;
    QLabel* preflightWarning_ = nullptr;
    QPushButton* preflightRefreshBtn_ = nullptr;
    QTimer* preflightTimer_ = nullptr;

    // SetOp
    QComboBox* setRightCombo_ = nullptr;
    QComboBox* setOpCombo_ = nullptr;
    QCheckBox* byNameCheck_ = nullptr;

    std::atomic<uint64_t> preflightGen_{0};
    std::thread preflightWorker_;
};

// (6) 去重、查重与可复现抽样编辑器
class DedupeSampleStepDialog : public QDialog {
    Q_OBJECT

public:
    DedupeSampleStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                           QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const DedupeSampleSpec& spec);

private:
    void addDedupeOrderRow(const SortSpec& s);

    StepEditorContext ctx_;
    std::string stepId_;

    QLineEdit* labelEdit_ = nullptr;
    QTabWidget* modeTabs_ = nullptr;

    // Dedupe
    QListWidget* dedupeKeysList_ = nullptr;
    QRadioButton* keepFirstRadio_ = nullptr;
    QRadioButton* keepLastRadio_ = nullptr;
    QTableWidget* dedupeOrderTable_ = nullptr;

    // Find Duplicates
    QListWidget* dupKeysList_ = nullptr;
    QRadioButton* dupIsolateRadio_ = nullptr;
    QRadioButton* dupFlagRadio_ = nullptr;
    QSpinBox* minDupSpin_ = nullptr;

    // Sample
    QComboBox* sampleMethodCombo_ = nullptr;
    QComboBox* sampleSizeModeCombo_ = nullptr;
    QDoubleSpinBox* sampleValueSpin_ = nullptr;
    QSpinBox* seedSpin_ = nullptr;
    QListWidget* stratifyColsList_ = nullptr;
};

// (7) 排序与切片编辑器
class SortSliceStepDialog : public QDialog {
    Q_OBJECT

public:
    SortSliceStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const SortSliceSpec& spec);

private:
    void addSortKeyRow(const SortSpec& s);
    void updateSliceControls();

    StepEditorContext ctx_;
    std::string stepId_;

    QLineEdit* labelEdit_ = nullptr;
    QTableWidget* sortTable_ = nullptr;
    QRadioButton* sliceNoneRadio_ = nullptr;
    QRadioButton* sliceLimitRadio_ = nullptr;
    QRadioButton* sliceTopNRadio_ = nullptr;
    QRadioButton* sliceBottomNRadio_ = nullptr;
    QSpinBox* limitSpin_ = nullptr;
    QSpinBox* offsetSpin_ = nullptr;
    QComboBox* rankColCombo_ = nullptr;
};

// (8) 内联原生 SQL 节点编辑器
class RawSqlStepDialog : public QDialog {
    Q_OBJECT

public:
    RawSqlStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                     QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    void setSpec(const RawSqlSpec& spec);

private:
    StepEditorContext ctx_;
    std::string stepId_;
    QLineEdit* labelEdit_ = nullptr;
    QPlainTextEdit* sqlEdit_ = nullptr;
    DuckDbSqlHighlighter* highlighter_ = nullptr;
};

// 统一入口：根据步骤类型弹出专属编辑器，用户点击确认返回完整 PipelineStep
std::optional<PipelineStep> editStepDialog(StepKind kind,
                                           const PipelineStep* existing,
                                           const StepEditorContext& ctx,
                                           QWidget* parent = nullptr);

} // namespace aurry::ui
