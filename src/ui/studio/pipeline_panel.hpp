#pragma once

#include "core/pipeline_types.hpp"

#include <QString>
#include <QWidget>

class QLabel;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace aurry::ui {

class DuckDbSqlHighlighter;

// 右侧非破坏性步骤流水线面板（启用开关、排序、编辑、删除、时间旅行预览、分支新建工作表、实时 CTE SQL 预览）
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

signals:
    void addStepRequested(aurry::StepKind kind);
    void editStepRequested(int index);
    void deleteStepRequested(int index);
    void toggleStepEnabledRequested(int index, bool enabled);
    void moveStepRequested(int fromIndex, int toIndex);
    void previewStepSelected(int upToStep);
    void branchSheetRequested(int upToStep);
    void sendSqlToWorkbenchRequested(const QString& sql);

private:
    void rebuildCards();
    void applyTheme();

    PipelineDef pipeline_;
    int activePreviewStep_ = -1;
    int displayedSteps_ = 0;

    QLabel* titleLabel_ = nullptr;
    QLabel* countBadge_ = nullptr;
    QPushButton* addStepBtn_ = nullptr;
    QMenu* addStepMenu_ = nullptr;

    QScrollArea* scrollArea_ = nullptr;
    QWidget* cardsHost_ = nullptr;
    QVBoxLayout* cardsLayout_ = nullptr;

    QPushButton* sqlToggleBtn_ = nullptr;
    QPushButton* copySqlBtn_ = nullptr;
    QPushButton* sendSqlBtn_ = nullptr;
    QPlainTextEdit* sqlPreviewEdit_ = nullptr;
    DuckDbSqlHighlighter* sqlHighlighter_ = nullptr;
};

} // namespace aurry::ui
