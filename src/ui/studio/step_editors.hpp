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
    FloatingSheet = 0, // Wide 760–900px layout mode
    SideDrawer = 1     // Compact 440–520px vertical-flow layout beside live scrollable DataGridView
};

// Base QWidget for all 8 step editor bodies (hosted in MainWindow's non-modal StepEditorDrawerHost)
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

    // Concrete editor inspection / round-trip hooks
    virtual void setStep(const PipelineStep& step) { (void)step; }
    [[nodiscard]] virtual QString liveSummaryText() const { return {}; }
    [[nodiscard]] virtual QString windowPreviewSql() const { return {}; }
    virtual void triggerPreflightNow() {}
    [[nodiscard]] virtual QString preflightSummaryText() const { return {}; }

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

} // namespace aurry::ui
