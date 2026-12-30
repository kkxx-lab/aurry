#pragma once

#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <vector>

class QFrame;
class QHBoxLayout;
class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace aurry::ui {

class ProfileHistogramWidget;

// 完整列画像侧边抽屉（KPI 指标卡片 + 分位数与统计条 + 20柱直方图 + 可点击 Top-20 高频值筛选）
class ColumnProfileDrawer : public QWidget {
    Q_OBJECT

public:
    explicit ColumnProfileDrawer(QWidget* parent = nullptr);

    void showLoading(const QString& columnName, const QString& typeLabel = {});
    void showError(const QString& columnName, const QString& errorMessage);
    void setProfile(const ColumnFullProfile& profile);

    void setShowLeftBorder(bool show);
    [[nodiscard]] bool showLeftBorder() const noexcept { return show_left_border_; }
    void setHeaderFixedHeight(int heightPx);
    [[nodiscard]] int headerFixedHeight() const noexcept { return header_fixed_height_; }

    [[nodiscard]] const QString& currentColumn() const noexcept { return current_column_; }

    // 供静态预览模式在本地离线计算列画像（无 DuckDB 时同样完整可用）
    [[nodiscard]] static ColumnBriefProfile computeLocalBriefProfile(
        const ColumnSchema& schema,
        const std::vector<std::vector<CellValue>>& rows,
        int colIdx);
    [[nodiscard]] static ColumnFullProfile computeLocalFullProfile(
        const ColumnSchema& schema,
        const std::vector<std::vector<CellValue>>& rows,
        int colIdx,
        int topN = 20);

signals:
    void closeRequested();
    void quickFilterRequested(const QString& column, aurry::FilterOp op, const QStringList& values);

private:
    void rebuildUi();
    void clearContentLayout();
    void applyThemeStyles();

    QString current_column_;
    QString current_type_;
    bool has_profile_ = false;
    bool show_left_border_ = true;
    int header_fixed_height_ = 0;
    ColumnFullProfile profile_;

    QFrame* header_frame_ = nullptr;
    QHBoxLayout* header_layout_ = nullptr;
    QLabel* title_label_ = nullptr;
    QLabel* type_badge_ = nullptr;
    QLabel* status_label_ = nullptr;
    QScrollArea* scroll_area_ = nullptr;
    QWidget* content_widget_ = nullptr;
    QVBoxLayout* content_layout_ = nullptr;
};

} // namespace aurry::ui
