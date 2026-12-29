#include "ui/grid/profile_header_view.hpp"

#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace aurry::ui {

namespace {

QString formatCompactCountZh(int64_t n) {
    if (n < 0) return QStringLiteral("-");
    if (n >= 100000000LL) {
        if (n >= 1000000000LL) {
            return QString::number(std::llround(static_cast<double>(n) / 100000000.0)) +
                   QStringLiteral("亿");
        }
        QString s = QString::number(static_cast<double>(n) / 100000000.0, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + QStringLiteral("亿");
    }
    if (n >= 10000LL) {
        return QString::number(std::llround(static_cast<double>(n) / 10000.0)) +
               QStringLiteral("万");
    }
    return QString::number(n);
}

struct TypeTagStyle {
    QString label;
    QColor dotColor;
    QColor pillBg;
    QColor textColor;
};

// 低饱和极简类型微标签（去掉刺眼大色块，改用极淡灰底 + 精致小色点）
TypeTagStyle typeTagForSchema(const ColumnSchema& col, const ThemePalette& p, bool isDark) {
    const QColor softBg = isDark ? QColor(255, 255, 255, 13) : QColor(15, 23, 42, 11);
    const QColor fg = p.text_secondary;
    if (col.is_code_like) {
        return {QStringLiteral("编码"),
                isDark ? QColor("#A78BFA") : QColor("#7C3AED"),
                softBg, fg};
    }
    const auto cat = col.category;
    const QString label = QString::fromUtf8(category_label_zh(cat).data(),
                                            static_cast<qsizetype>(category_label_zh(cat).size()));
    switch (cat) {
        case LogicalCategory::Integer:
        case LogicalCategory::Decimal:
        case LogicalCategory::Float:
            return {label, p.accent, softBg, fg};
        case LogicalCategory::Date:
        case LogicalCategory::Timestamp:
            return {label, p.semantic_added, softBg, fg};
        case LogicalCategory::Boolean:
            return {label, p.semantic_changed, softBg, fg};
        case LogicalCategory::Text:
        case LogicalCategory::Blob:
        case LogicalCategory::Other:
        default:
            return {label, p.text_muted, softBg, fg};
    }
}

} // namespace

ProfileHeaderView::ProfileHeaderView(QWidget* parent) : QHeaderView(Qt::Horizontal, parent) {
    setMouseTracking(true);
    setSectionsClickable(true);
    setHighlightSections(false);
    setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    setMinimumSectionSize(84);
    setDefaultSectionSize(156);
    setFixedHeight(kHeaderHeight);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        viewport()->update();
    });
}

void ProfileHeaderView::setColumns(const std::vector<ColumnSchema>& columns) {
    columns_ = columns;
    viewport()->update();
}

void ProfileHeaderView::setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles) {
    profiles_.clear();
    for (const auto& prof : profiles) {
        profiles_[prof.column_name] = prof;
    }
    viewport()->update();
}

void ProfileHeaderView::setFrozenColumnCount(int count) {
    frozen_count_ = std::max(0, count);
    viewport()->update();
}

void ProfileHeaderView::setSortColumnState(int column, bool ascending) {
    sort_column_ = column;
    sort_ascending_ = ascending;
    viewport()->update();
}

void ProfileHeaderView::clearSortState() {
    sort_column_ = -1;
    viewport()->update();
}

QSize ProfileHeaderView::sizeHint() const {
    QSize s = QHeaderView::sizeHint();
    s.setHeight(kHeaderHeight);
    return s;
}

const ColumnBriefProfile* ProfileHeaderView::profileForColumn(int logicalIndex) const {
    if (logicalIndex < 0 || logicalIndex >= static_cast<int>(columns_.size())) return nullptr;
    const auto it = profiles_.find(columns_[static_cast<size_t>(logicalIndex)].name);
    return (it == profiles_.end()) ? nullptr : &it->second;
}

bool ProfileHeaderView::isNearResizeHandle(const QPoint& pos) const {
    const int idx = logicalIndexAt(pos);
    if (idx < 0) return false;
    const int secLeft = sectionViewportPosition(idx);
    const int secRight = secLeft + sectionSize(idx);
    constexpr int kResizeMargin = 5;
    return (std::abs(pos.x() - secRight) <= kResizeMargin) ||
           (idx > 0 && std::abs(pos.x() - secLeft) <= kResizeMargin);
}

ProfileHeaderView::HitInfo ProfileHeaderView::hitTest(const QPoint& pos) const {
    HitInfo info;
    info.section = logicalIndexAt(pos);
    if (info.section < 0) return info;
    info.inProfileZone = (pos.y() >= kProfileZoneTop);

    const ColumnBriefProfile* prof = profileForColumn(info.section);
    if (info.inProfileZone && prof && !prof->bins.empty()) {
        const int secLeft = sectionViewportPosition(info.section);
        const int secW = sectionSize(info.section);
        const int sparkLeft = secLeft + 10;
        const int sparkW = std::max(1, secW - 20);
        const int binCount = static_cast<int>(std::min<size_t>(prof->bins.size(), 16));
        if (pos.x() >= sparkLeft && pos.x() <= sparkLeft + sparkW && binCount > 0) {
            const double rel =
                static_cast<double>(pos.x() - sparkLeft) / static_cast<double>(sparkW);
            info.binIndex = std::clamp(static_cast<int>(rel * binCount), 0, binCount - 1);
        }
    }
    return info;
}

void ProfileHeaderView::paintSection(QPainter* painter, const QRect& rect,
                                     int logicalIndex) const {
    if (!rect.isValid()) return;
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool isHovered = (logicalIndex == hovered_section_);
    const bool isFrozen = (logicalIndex < frozen_count_);
    const bool isSorted = (logicalIndex == sort_column_);

    // 柔和轻盈表头底色（无沉重灰块感）
    QColor bg = isDark ? QColor("#151922") : QColor("#FAFBFD");
    if (isHovered && !hovered_profile_zone_) {
        bg = p.bg_hover;
    } else if (isFrozen) {
        bg = isDark ? QColor("#181D28") : QColor("#F4F6FA");
    }
    painter->fillRect(rect, bg);

    // 极细发丝分割线（冻结边界 1.5px 锚定线）
    painter->setPen(QPen(p.border_hairline, 1.0));
    painter->drawLine(rect.bottomLeft(), rect.bottomRight());
    if (frozen_count_ > 0 && logicalIndex == frozen_count_ - 1) {
        painter->setPen(QPen(p.border_strong, 1.5));
        painter->drawLine(rect.right(), rect.top(), rect.right(), rect.bottom());
    } else {
        QColor vLine = p.border_hairline;
        vLine.setAlpha(isDark ? 165 : 190);
        painter->setPen(QPen(vLine, 1.0));
        painter->drawLine(rect.topRight(), rect.bottomRight());
    }

    const int leftPad = 10;
    const int rightPad = 10;
    const int innerW = std::max(0, rect.width() - leftPad - rightPad);
    if (innerW < 14) {
        painter->restore();
        return;
    }

    ColumnSchema schema;
    if (logicalIndex >= 0 && logicalIndex < static_cast<int>(columns_.size())) {
        schema = columns_[static_cast<size_t>(logicalIndex)];
    } else if (model()) {
        schema.name = model()->headerData(logicalIndex, Qt::Horizontal).toString().toStdString();
    }
    const QString colTitle = QString::fromUtf8(schema.name.data(),
                                               static_cast<qsizetype>(schema.name.size()));

    // === 顶行 (y: 5..24): 精炼列名 + 极简柔和类型微标签 + 矢量冻结/排序图标 ===
    int titleLeft = rect.left() + leftPad;
    int titleRight = rect.right() - rightPad;

    // 右侧：矢量排序箭头（激活时）
    if (isSorted) {
        const QPixmap sortPix = renderIconPixmap(
            sort_ascending_ ? IconId::ArrowUp : IconId::ArrowDown, p.accent, 11, 1.7);
        painter->drawPixmap(titleRight - 11, rect.top() + 9, sortPix);
        titleRight -= 15;
    }

    // 右侧：极简柔和类型微标签（淡灰底 + 3px 柔色点 + 低饱和细字）
    const auto tag = typeTagForSchema(schema, p, isDark);
    const QFont tagFont = tm.uiFont(10, false);
    const QFontMetrics tagFm(tagFont);
    const int tagW = tagFm.horizontalAdvance(tag.label) + 16;
    if (titleRight - titleLeft > tagW + 38) {
        const QRectF tagRect(titleRight - tagW, rect.top() + 7.5, tagW, 15.0);
        painter->setPen(Qt::NoPen);
        painter->setBrush(tag.pillBg);
        painter->drawRoundedRect(tagRect, 4.0, 4.0);

        painter->setBrush(tag.dotColor);
        painter->drawEllipse(QPointF(tagRect.left() + 6.0, tagRect.center().y()), 2.2, 2.2);

        painter->setFont(tagFont);
        painter->setPen(tag.textColor);
        painter->drawText(tagRect.adjusted(10.0, 0.0, -3.0, 0.0),
                          Qt::AlignCenter, tag.label);
        titleRight -= (tagW + 6);
    }

    // 左侧：冻结列纤细矢量图钉图标
    if (isFrozen) {
        const QPixmap pinPix = renderIconPixmap(IconId::Pin, p.accent, 11, 1.55);
        painter->drawPixmap(titleLeft, rect.top() + 9, pinPix);
        titleLeft += 14;
    }

    const QFont titleFont = tm.uiFont(12, true);
    painter->setFont(titleFont);
    painter->setPen(isSorted ? p.accent : p.text_primary);
    const QFontMetrics titleFm(titleFont);
    const int availTitleW = std::max(0, titleRight - titleLeft);
    const QString elidedTitle = titleFm.elidedText(colTitle, Qt::ElideRight, availTitleW);
    painter->drawText(QRect(titleLeft, rect.top() + 5, availTitleW, 20),
                      Qt::AlignLeft | Qt::AlignVCenter, elidedTitle);

    // === 中行 (y: 28..46): 轻盈纤细圆角竖柱迷你分布图 + 1px 细腻基线 ===
    const QRectF sparkRect(rect.left() + leftPad, rect.top() + 28, innerW, 17);
    if (isHovered && hovered_profile_zone_) {
        QColor hoverGlow = p.accent_subtle;
        hoverGlow.setAlpha(isDark ? 150 : 180);
        painter->setPen(Qt::NoPen);
        painter->setBrush(hoverGlow);
        painter->drawRoundedRect(sparkRect.adjusted(-4, -2, 4, 2), 5.0, 5.0);
    }

    // 1px 细腻基线
    QColor baseLineColor = p.border_hairline;
    baseLineColor.setAlpha(isDark ? 190 : 210);
    painter->setPen(QPen(baseLineColor, 1.0));
    painter->drawLine(QPointF(sparkRect.left(), sparkRect.bottom()),
                      QPointF(sparkRect.right(), sparkRect.bottom()));

    const ColumnBriefProfile* prof = profileForColumn(logicalIndex);
    if (prof && !prof->bins.empty()) {
        const int n = static_cast<int>(std::min<size_t>(prof->bins.size(), 16));
        int64_t maxCount = 1;
        for (int i = 0; i < n; ++i) {
            maxCount = std::max(maxCount, prof->bins[static_cast<size_t>(i)].count);
        }

        // 彻底杜绝大灰砖：限制单柱最大宽度为 7px，少分类时保持优雅纤细柱体与舒适宽间距
        const double maxBarW = (n <= 6) ? 6.5 : 5.5;
        const double minGap = (n <= 6) ? 5.0 : 2.5;
        double barW = (sparkRect.width() - minGap * std::max(0, n - 1)) / std::max(1, n);
        barW = std::clamp(barW, 2.2, maxBarW);
        double gap = (n > 1)
                         ? std::min(10.0, (sparkRect.width() - barW * n) / static_cast<double>(n - 1))
                         : 0.0;
        const double totalUsedW = barW * n + gap * std::max(0, n - 1);
        const double startX = (n <= 8) ? (sparkRect.left() + (sparkRect.width() - totalUsedW) * 0.5)
                                       : sparkRect.left();

        painter->setPen(Qt::NoPen);
        for (int i = 0; i < n; ++i) {
            const int64_t cnt = prof->bins[static_cast<size_t>(i)].count;
            const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCount);
            const double maxH = sparkRect.height() - 1.5;
            const double h = (cnt > 0) ? std::max(2.5, ratio * maxH) : 1.0;
            const double x = startX + static_cast<double>(i) * (barW + gap);
            const double y = sparkRect.bottom() - 0.5 - h;

            const bool isBarHover = isHovered && hovered_profile_zone_ && (i == hovered_bin_);
            QColor barColor = isBarHover ? p.sparkline_bar_hover : p.sparkline_bar;
            if (cnt == 0) {
                barColor = p.border_hairline;
            }
            painter->setBrush(barColor);
            const double r = std::min(1.8, barW * 0.45);
            painter->drawRoundedRect(QRectF(x, y, barW, h), r, r);
        }
    } else {
        // 加载前绘制轻盈纤细占位短柱
        painter->setPen(Qt::NoPen);
        QColor ph = p.border_hairline;
        ph.setAlpha(isDark ? 160 : 185);
        painter->setBrush(ph);
        constexpr int kSlots = 8;
        const double barW = 4.0;
        const double gap = 5.0;
        const double used = barW * kSlots + gap * (kSlots - 1);
        const double startX = sparkRect.left() + std::max(0.0, (sparkRect.width() - used) * 0.5);
        for (int i = 0; i < kSlots; ++i) {
            const double x = startX + i * (barW + gap);
            painter->drawRoundedRect(QRectF(x, sparkRect.bottom() - 3.5, barW, 3.0), 1.2, 1.2);
        }
    }

    // === 底边 (y: 48..62): 轻量 10px 统计文字 + 极细 2px 完整度指示线 ===
    if (prof && prof->total_count > 0) {
        const double nullRatio = std::clamp(
            static_cast<double>(prof->null_count) / static_cast<double>(prof->total_count),
            0.0, 1.0);
        const double nullPct = nullRatio * 100.0;

        QString caption;
        if (prof->null_count > 0) {
            caption = QStringLiteral("空 %1% · %2 唯一")
                          .arg(nullPct < 1.0 ? QStringLiteral("<1")
                                             : QString::number(std::lround(nullPct)))
                          .arg(formatCompactCountZh(prof->distinct_count));
        } else {
            caption = QStringLiteral("%1 唯一").arg(formatCompactCountZh(prof->distinct_count));
        }

        const QFont capFont = tm.uiFont(10, false);
        painter->setFont(capFont);
        painter->setPen(p.text_muted);
        const QFontMetrics capFm(capFont);
        painter->drawText(QRect(rect.left() + leftPad, rect.top() + 47, innerW, 13),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          capFm.elidedText(caption, Qt::ElideRight, innerW));

        // 仅当存在空值时在底部绘制极细 2px 完整度缺口线（无空值保持洁净无噪音）
        if (prof->null_count > 0) {
            const QRectF track(rect.left() + leftPad, rect.bottom() - 2.5, innerW, 2.0);
            painter->setPen(Qt::NoPen);
            QColor trackBg = p.border_hairline;
            trackBg.setAlpha(120);
            painter->setBrush(trackBg);
            painter->drawRoundedRect(track, 1.0, 1.0);

            const double fillW = std::max(4.0, track.width() * nullRatio);
            painter->setBrush(p.null_bar);
            painter->drawRoundedRect(QRectF(track.left(), track.top(), fillW, track.height()),
                                     1.0, 1.0);
        }
    }

    painter->restore();
}

void ProfileHeaderView::mouseMoveEvent(QMouseEvent* event) {
    const HitInfo hit = hitTest(event->pos());
    const bool changed = (hit.section != hovered_section_) ||
                         (hit.binIndex != hovered_bin_) ||
                         (hit.inProfileZone != hovered_profile_zone_);
    hovered_section_ = hit.section;
    hovered_bin_ = hit.binIndex;
    hovered_profile_zone_ = hit.inProfileZone;

    if (!isNearResizeHandle(event->pos())) {
        if (hit.section >= 0 && hit.inProfileZone) {
            setCursor(Qt::PointingHandCursor);
        } else {
            unsetCursor();
        }
    }

    if (changed) {
        viewport()->update();
        if (hit.section >= 0 && hit.inProfileZone) {
            if (const ColumnBriefProfile* prof = profileForColumn(hit.section)) {
                QString tip;
                const double nullPct =
                    prof->total_count > 0
                        ? (100.0 * static_cast<double>(prof->null_count) /
                           static_cast<double>(prof->total_count))
                        : 0.0;
                tip = QStringLiteral("<b>%1</b><br/>总计 %2 · 唯一 %3 · 空值 %4 (%5%)")
                          .arg(QString::fromStdString(prof->column_name).toHtmlEscaped())
                          .arg(prof->total_count)
                          .arg(prof->distinct_count)
                          .arg(prof->null_count)
                          .arg(QString::number(nullPct, 'f', 1));
                if (hit.binIndex >= 0 &&
                    hit.binIndex < static_cast<int>(prof->bins.size())) {
                    const auto& bin = prof->bins[static_cast<size_t>(hit.binIndex)];
                    const double binPct =
                        prof->total_count > 0
                            ? (100.0 * static_cast<double>(bin.count) /
                               static_cast<double>(prof->total_count))
                            : 0.0;
                    const QString binLabel =
                        bin.label.empty()
                            ? QStringLiteral("%1 ~ %2")
                                  .arg(QString::fromStdString(bin.min_val),
                                       QString::fromStdString(bin.max_val))
                            : QString::fromStdString(bin.label);
                    tip += QStringLiteral("<br/>当前分箱: <b>%1</b> (%2 行, %3%)")
                               .arg(binLabel.toHtmlEscaped())
                               .arg(bin.count)
                               .arg(QString::number(binPct, 'f', 1));
                }
                tip += QStringLiteral("<br/><span style='color:gray;'>点击打开完整列画像抽屉</span>");
                QToolTip::showText(event->globalPosition().toPoint(), tip, this);
            }
        } else {
            QToolTip::hideText();
        }
    }

    QHeaderView::mouseMoveEvent(event);
}

void ProfileHeaderView::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        press_pos_ = event->pos();
        press_was_resize_ = isNearResizeHandle(event->pos());
        const HitInfo hit = hitTest(event->pos());
        press_section_ = hit.section;
        press_in_profile_zone_ = hit.inProfileZone;
    }
    QHeaderView::mousePressEvent(event);
}

void ProfileHeaderView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !press_was_resize_ && press_section_ >= 0) {
        const int dist = (event->pos() - press_pos_).manhattanLength();
        if (dist <= 6) {
            const HitInfo hit = hitTest(event->pos());
            if (hit.section == press_section_) {
                if (press_in_profile_zone_) {
                    emit sectionProfileClicked(press_section_);
                } else {
                    const bool nextAsc =
                        (sort_column_ == press_section_) ? !sort_ascending_ : true;
                    setSortColumnState(press_section_, nextAsc);
                    emit sectionSortClicked(press_section_, nextAsc);
                }
            }
        }
    }
    press_section_ = -1;
    press_was_resize_ = false;
    QHeaderView::mouseReleaseEvent(event);
}

void ProfileHeaderView::leaveEvent(QEvent* event) {
    if (hovered_section_ != -1) {
        hovered_section_ = -1;
        hovered_bin_ = -1;
        hovered_profile_zone_ = false;
        viewport()->update();
    }
    unsetCursor();
    QToolTip::hideText();
    QHeaderView::leaveEvent(event);
}

} // namespace aurry::ui
