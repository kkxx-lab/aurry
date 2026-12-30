#pragma once

#include "core/types.hpp"

#include <QHeaderView>
#include <QString>

#include <unordered_map>
#include <vector>

namespace aurry::ui {

// Swiss 62px 自适应列画像表头（零彩虹微点 + 4 种单色石墨微编码 + 12px 中文可读底栏 + 一键分箱筛选）
class ProfileHeaderView : public QHeaderView {
    Q_OBJECT

public:
    static constexpr int kHeaderHeight = 62;
    static constexpr int kProfileZoneTop = 24;

    explicit ProfileHeaderView(QWidget* parent = nullptr);

    void setColumns(const std::vector<ColumnSchema>& columns);
    void setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles);
    void setFrozenColumnCount(int count);
    void setSortColumnState(int column, bool ascending);
    void clearSortState();

    // v3/v4 additive hooks
    void setDiffMode(bool enabled, bool mergedMode = true);
    void setCompactMode(bool compact);
    void setRightOverflowState(bool hasOverflow, int hiddenRightCols);

    [[nodiscard]] QSize sizeHint() const override;

signals:
    void sectionSortClicked(int logicalIndex, bool ascending);
    void sectionProfileClicked(int logicalIndex);
    void sectionBinFilterClicked(int logicalIndex, int binIndex);
    void sectionContextMenuRequested(int logicalIndex, const QPoint& globalPos);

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
        Histogram,      // 16-bin graphite-ink bars + 1.2px smooth cubic density silhouette
        StackedBar,     // 7px 4-step monochrome-graphite tonal strip (categorical <= 8)
        Completeness,   // 3.5px clean completeness bar (unique key / long code)
        DiffStatusStrip // 6px 4-color editorial semantic strip for _diff_status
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

    std::vector<ColumnSchema> columns_;
    std::unordered_map<std::string, ColumnBriefProfile> profiles_;
    int frozen_count_ = 0;

    bool diff_mode_ = false;
    bool diff_merged_mode_ = true;
    bool compact_mode_ = false;
    bool right_overflow_ = false;
    int right_overflow_cols_ = 0;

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
