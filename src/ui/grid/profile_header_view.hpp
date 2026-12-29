#pragma once

#include "core/types.hpp"

#include <QHeaderView>
#include <QString>

#include <unordered_map>
#include <vector>

namespace aurry::ui {

// 自定义 QPainter 内联列画像表头（列名 + 排序箭头 + 冻结标记 + 类型徽章 + 16柱迷你分布 + 空值率细条）
class ProfileHeaderView : public QHeaderView {
    Q_OBJECT

public:
    static constexpr int kHeaderHeight = 64;
    static constexpr int kProfileZoneTop = 28;

    explicit ProfileHeaderView(QWidget* parent = nullptr);

    void setColumns(const std::vector<ColumnSchema>& columns);
    void setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles);
    void setFrozenColumnCount(int count);
    void setSortColumnState(int column, bool ascending);
    void clearSortState();

    [[nodiscard]] QSize sizeHint() const override;

signals:
    void sectionSortClicked(int logicalIndex, bool ascending);
    void sectionProfileClicked(int logicalIndex);

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct HitInfo {
        int section = -1;
        bool inProfileZone = false;
        int binIndex = -1;
    };

    [[nodiscard]] HitInfo hitTest(const QPoint& pos) const;
    [[nodiscard]] bool isNearResizeHandle(const QPoint& pos) const;
    [[nodiscard]] const ColumnBriefProfile* profileForColumn(int logicalIndex) const;

    std::vector<ColumnSchema> columns_;
    std::unordered_map<std::string, ColumnBriefProfile> profiles_;
    int frozen_count_ = 0;

    int sort_column_ = -1;
    bool sort_ascending_ = true;

    int hovered_section_ = -1;
    int hovered_bin_ = -1;
    bool hovered_profile_zone_ = false;

    int press_section_ = -1;
    bool press_in_profile_zone_ = false;
    QPoint press_pos_;
    bool press_was_resize_ = false;
};

} // namespace aurry::ui
