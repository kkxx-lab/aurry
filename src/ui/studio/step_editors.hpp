#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"
#include "ui/theme/aurry_controls.hpp"

#include <QString>
#include <QWidget>

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

class QEvent;
class QLineEdit;
class QPaintEvent;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QVBoxLayout;

namespace aurry::ui {

class ColumnOpsStepEditor;
class FilterStepEditor;
class ComputeWindowStepEditor;
class AggregatePivotStepEditor;
class JoinSetOpStepEditor;
class DedupeSampleStepEditor;
class SortSliceStepEditor;
class RawSqlStepEditor;

struct StepEditorContext {
    IQueryEngine* engine = nullptr;
    IPipelineCompiler* compiler = nullptr;
    std::vector<ColumnSchema> inputColumns;
    std::vector<RelationInfo> catalogRelations;
    QString prevStepSql;
};

enum class EditorLayoutMode : uint8_t {
    FloatingSheet = 0, // Wide 760–900px standalone QDialog layout (preserves all existing tests)
    SideDrawer = 1     // Compact 440–520px vertical-flow layout beside live scrollable DataGridView
};

// Base QWidget for all 8 step editor bodies (hosted EITHER in StepEditorDrawerHost OR XxxStepDialog)
class StepEditorWidget : public QWidget {
    Q_OBJECT

public:
    explicit StepEditorWidget(QWidget* parent = nullptr);

    [[nodiscard]] virtual StepKind stepKind() const noexcept = 0;
    [[nodiscard]] virtual PipelineStep buildStep() const = 0;
    [[nodiscard]] virtual QString headerTitle() const = 0;
    [[nodiscard]] virtual QString headerSubtitle() const = 0;
    [[nodiscard]] virtual QString primaryActionLabel() const = 0;
    [[nodiscard]] virtual QString stepLabelText() const = 0;
    virtual void setStepLabelText(const QString& label) = 0;
    [[nodiscard]] virtual bool isDirty() const noexcept { return dirty_; }
    virtual void setLayoutMode(EditorLayoutMode mode) { layoutMode_ = mode; }
    [[nodiscard]] EditorLayoutMode layoutMode() const noexcept { return layoutMode_; }

    [[nodiscard]] virtual QString statusText() const { return {}; }
    [[nodiscard]] virtual int preferredDrawerWidth() const noexcept { return 460; }
    virtual void focusPrimaryField() {}

signals:
    void dirtyChanged(bool dirty);
    void draftChanged();    // emitted on user edits for LivePreviewController debounced live preview
    void statusTextChanged(const QString& status);
    void submitRequested(); // triggered by Ctrl+Enter / Cmd+Return inside editor

protected:
    void setDirty(bool dirty);
    void notifyDraftChanged();
    void installSubmitShortcutOnSubtree(QWidget* root = nullptr);
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

    EditorLayoutMode layoutMode_ = EditorLayoutMode::FloatingSheet;
    bool dirty_ = false;

private:
    bool initialFocusApplied_ = false;
};

// Factory used by MainWindow's Non-Modal StepEditorDrawerHost:
std::unique_ptr<StepEditorWidget> createStepEditorWidget(
    StepKind kind,
    const PipelineStep* existing,
    const StepEditorContext& ctx,
    EditorLayoutMode layoutMode = EditorLayoutMode::SideDrawer,
    QWidget* parent = nullptr);

// 可复用的可视化递归条件树编辑器（2px 垂直逻辑轨 AND/OR/NOT + 响应式条件行 + Col/Aa 芯片 + 锚定批量 IN 浮层）
class FilterTreeWidget : public QWidget {
    Q_OBJECT

public:
    explicit FilterTreeWidget(const std::vector<ColumnSchema>& columns,
                              QWidget* parent = nullptr,
                              EditorLayoutMode layoutMode = EditorLayoutMode::FloatingSheet);

    void setFilterNode(const FilterNode& node);
    [[nodiscard]] FilterNode filterNode() const;
    void addConditionRow(const FilterNode& cond);
    void setLayoutMode(EditorLayoutMode mode);
    [[nodiscard]] EditorLayoutMode layoutMode() const noexcept { return layoutMode_; }
    void focusFirstInput();

signals:
    void filterChanged();

private:
    std::vector<ColumnSchema> columns_;
    EditorLayoutMode layoutMode_ = EditorLayoutMode::FloatingSheet;
    QWidget* rootGroupWidget_ = nullptr;
    QVBoxLayout* outerLayout_ = nullptr;
};

// 自绘多表关联实时预检仪表（双横向匹配率进度条 + 社论级扇出倍数与膨胀警示读数）
class JoinPreflightGauge : public QWidget {
    Q_OBJECT

public:
    explicit JoinPreflightGauge(QWidget* parent = nullptr);

    void setIdleMessage(const QString& message);
    void setLoading(const QString& message);
    void setReport(const JoinPreflightReport& report);
    void setError(const QString& error);

    [[nodiscard]] bool hasReport() const noexcept { return state_ == State::Ready; }
    [[nodiscard]] const JoinPreflightReport& report() const noexcept { return report_; }
    [[nodiscard]] QString summaryText() const;

signals:
    void refreshRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    enum class State { Idle, Loading, Ready, Error };

    State state_ = State::Idle;
    QString statusMessage_;
    JoinPreflightReport report_;
    QPushButton* refreshBtn_ = nullptr;
};

// (1) 列管理与清洗编辑器（Tier 5 独立浮层薄封装，复用 ColumnOpsStepEditor）
class ColumnOpsStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    ColumnOpsStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const ColumnOpsSpec& spec);
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    ColumnOpsStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
    QLineEdit* headerLabelEdit_ = nullptr;
};

// (2) 条件筛选编辑器（Tier 5 独立浮层薄封装，复用 FilterStepEditor）
class FilterStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    FilterStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                     QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const FilterSpec& spec);
    [[nodiscard]] QString liveSummaryText() const;
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    FilterStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
    QLineEdit* headerLabelEdit_ = nullptr;
};

// (3) 派生计算与可视化窗口函数编辑器（Tier 5 独立浮层薄封装，复用 ComputeWindowStepEditor）
class ComputeWindowStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    ComputeWindowStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                            QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const ComputeWindowSpec& spec);
    [[nodiscard]] QString windowPreviewSql() const;
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    ComputeWindowStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
};

// (4) 分组汇总与透视/逆透视编辑器（Tier 5 独立浮层薄封装，复用 AggregatePivotStepEditor）
class AggregatePivotStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    AggregatePivotStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                             QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const AggregatePivotSpec& spec);
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    AggregatePivotStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
};

// (5) 多表关联与集合运算编辑器（Tier 5 独立浮层薄封装，复用 JoinSetOpStepEditor）
class JoinSetOpStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    JoinSetOpStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);
    ~JoinSetOpStepDialog() override;

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const JoinSetOpSpec& spec);
    void triggerPreflightNow();
    [[nodiscard]] QString preflightSummaryText() const;
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    JoinSetOpStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
};

// (6) 去重、查重与可复现抽样编辑器（Tier 5 独立浮层薄封装，复用 DedupeSampleStepEditor）
class DedupeSampleStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    DedupeSampleStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                           QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const DedupeSampleSpec& spec);
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    DedupeSampleStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
};

// (7) 排序与切片编辑器（Tier 5 独立浮层薄封装，复用 SortSliceStepEditor）
class SortSliceStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    SortSliceStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                        QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const SortSliceSpec& spec);
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    SortSliceStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
    QLineEdit* headerLabelEdit_ = nullptr;
};

// (8) 内联原生 SQL 节点编辑器（Tier 5 独立浮层薄封装，复用 RawSqlStepEditor）
class RawSqlStepDialog : public AurryDialogSheet {
    Q_OBJECT

public:
    RawSqlStepDialog(const StepEditorContext& ctx, const PipelineStep* existing = nullptr,
                     QWidget* parent = nullptr);

    [[nodiscard]] PipelineStep buildStep() const;
    [[nodiscard]] PipelineStep resultStep() const { return buildStep(); }
    void setSpec(const RawSqlSpec& spec);
    [[nodiscard]] StepEditorWidget* editorWidget() const noexcept;

private:
    RawSqlStepEditor* editor_ = nullptr;
    AurrySheetHeader* sheetHeader_ = nullptr;
    AurrySheetFooter* sheetFooter_ = nullptr;
    QLineEdit* headerLabelEdit_ = nullptr;
};

// 统一入口：根据步骤类型弹出专属编辑器，用户点击确认返回完整 PipelineStep
std::optional<PipelineStep> editStepDialog(StepKind kind,
                                           const PipelineStep* existing,
                                           const StepEditorContext& ctx,
                                           QWidget* parent = nullptr);

} // namespace aurry::ui
