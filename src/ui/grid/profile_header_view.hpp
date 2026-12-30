#pragma once

#include "core/sql_utils.hpp"
#include "core/types.hpp"

#include <QHeaderView>
#include <QRectF>
#include <QString>

#include <vector>

namespace aurry::ui {

// Aurry v5 64px 极简自适应列画像表头（纯 12 柱平整直方图 · 零彩色顶/底条 · 56px 羽化可点击溢出胶囊 · 34px 紧凑模式）
class ProfileHeaderView : public QHeaderView {
    Q_OBJECT

public:
    static constexpr int kHeaderHeight = 64;
    static constexpr int kCompactHeaderHeight = 34;
    static constexpr int kProfileZoneTop = 25;

    explicit ProfileHeaderView(QWidget* parent = nullptr);

    void setColumns(const std::vector<ColumnSchema>& columns);
    void setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles);
    void mergeColumnProfiles(const std::vector<ColumnBriefProfile>& batch);
    void setFrozenColumnCount(int count);
    void setSortColumnState(int column, bool ascending);
    void clearSortState();

    // v3/v4/v5 additive hooks
    void setDiffMode(bool enabled, bool mergedMode = true);
    void setCompactHeaderMode(bool compact);
    void setCompactMode(bool compact);
    [[nodiscard]] bool isCompactHeaderMode() const noexcept { return compact_mode_; }
    void setRightOverflowState(bool hasOverflow, int hiddenRightCols);

    [[nodiscard]] QSize sizeHint() const override;

signals:
    void sectionSortClicked(int logicalIndex, bool ascending);
    void sectionProfileClicked(int logicalIndex);
    void sectionBinFilterClicked(int logicalIndex, int binIndex);
    void sectionContextMenuRequested(int logicalIndex, const QPoint& globalPos);
    void rightOverflowClicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    enum class VisualMode {
        Histogram,      // Pure 12-bar crisp vertical histogram (zero spline overlay)
        StackedBar,     // 5.5px 4-step cool-zinc tonal strip (categorical <= 8)
        Completeness,   // Airy/clean when 0 nulls; 3px completeness micro-bar only when nulls exist
        DiffStatusStrip // 5.5px semantic status strip for _diff_status
    };

    struct HitInfo {
        int section = -1;
        bool inProfileZone = false;
        bool inVisualBand = false;
        bool inCaptionBand = false;
        int binIndex = -1;
    };

    [[nodiscard]] VisualMode classifyVisualMode(const ColumnSchema& schema,
                                                const ColumnBriefProfile* prof) const;
    [[nodiscard]] QString displayTitleForColumn(const ColumnSchema& schema) const;
    [[nodiscard]] HitInfo hitTest(const QPoint& pos) const;
    [[nodiscard]] bool isNearResizeHandle(const QPoint& pos) const;
    [[nodiscard]] const ColumnBriefProfile* profileForColumn(int logicalIndex) const;
    void updateSectionViewport(int logicalIndex);

    std::vector<ColumnSchema> columns_;
    StringMap<ColumnBriefProfile> profiles_;
    int frozen_count_ = 0;

    bool diff_mode_ = false;
    bool diff_merged_mode_ = true;
    bool compact_mode_ = false;
    bool right_overflow_ = false;
    int right_overflow_cols_ = 0;
    mutable QRectF overflow_pill_rect_;
    bool hovered_overflow_pill_ = false;
    bool press_on_overflow_pill_ = false;

    int sort_column_ = -1;
    bool sort_ascending_ = true;

    int hovered_section_ = -1;
    int hovered_bin_ = -1;
    bool hovered_profile_zone_ = false;
    bool hovered_visual_band_ = false;

    int press_section_ = -1;
    bool press_in_profile_zone_ = false;
    bool press_in_visual_band_ = false;
    int press_bin_ = -1;
    QPoint press_pos_;
    bool press_was_resize_ = false;
};

} // namespace aurry::ui
