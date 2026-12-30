#include "ui/grid/profile_header_view.hpp"

#include "core/sql_utils.hpp"
#include "ui/common/fast_format.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <array>
#include <cmath>

namespace aurry::ui {

namespace {

constexpr int kVisualBandTop = 25;
constexpr int kVisualBandBottom = 41;
constexpr int kVisualBandHeight = 16;
constexpr int kCaptionBandTop = 43;
constexpr int kCaptionBandHeight = 18;
constexpr int kMaxHistogramBars = 12;

QString formatCompactCountZh(int64_t n) {
    if (n < 0) return QStringLiteral("-");
    if (n >= 100000000LL) {
        if (n >= 1000000000LL) {
            return QString::number(std::llround(static_cast<double>(n) / 100000000.0)) +
                   QStringLiteral(" 亿");
        }
        QString s = QString::number(static_cast<double>(n) / 100000000.0, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + QStringLiteral(" 亿");
    }
    if (n >= 10000LL) {
        return QString::number(std::llround(static_cast<double>(n) / 10000.0)) +
               QStringLiteral(" 万");
    }
    return formatIntGroupedQ(n, true);
}

QString formatCompactSpanValue(const std::string& raw) {
    auto v = parse_double_ascii(raw, true);
    if (!v.has_value()) {
        // Shorten ISO dates like 2025-01-15 -> 25/01
        if (raw.size() >= 7 && raw[4] == '-' && (raw.size() == 7 || raw[7] == '-')) {
            return QString::fromStdString(raw.substr(2, 2) + "/" + raw.substr(5, 2));
        }
        return utf8ToQString(raw);
    }
    const double val = *v;
    const double av = std::abs(val);
    auto fmtSuf = [](double x, const QString& suf) {
        QString s = QString::number(x, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + suf;
    };
    if (av >= 1e8) return fmtSuf(val / 1e8, QStringLiteral(" 亿"));
    if (av >= 1e4) return fmtSuf(val / 1e4, QStringLiteral(" 万"));
    if (av >= 1e3) return fmtSuf(val / 1e3, QStringLiteral("k"));
    if (std::abs(val - std::round(val)) < 1e-6) return QString::number(std::llround(val));
    QString s = QString::number(val, 'f', 1);
    if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
    return s;
}

// Bare editorial type label (ZERO rainbow type dots, ZERO boxed type pills)
QString typeLabelForSchema(const ColumnSchema& col) {
    if (col.is_code_like) {
        return QStringLiteral("编码");
    }
    return utf8ToQString(category_label_zh(col.category));
}

QColor diffSegmentColor(const std::string& label, const ThemePalette& p) {
    if (label == "新增") return p.semantic_added;
    if (label == "变更") return p.semantic_changed;
    if (label == "删除") return p.semantic_removed;
    return p.sparkline_bar;
}

struct StackedSegment {
    int binIndex = 0;
    double left = 0.0;
    double width = 0.0;
};

std::vector<StackedSegment> computeStackedSegments(const std::vector<HistogramBin>& bins,
                                                   double leftX, double totalW, int maxSegs) {
    std::vector<StackedSegment> segs;
    const int n = static_cast<int>(std::min<size_t>(bins.size(), static_cast<size_t>(maxSegs)));
    if (n <= 0 || totalW <= 2.0) return segs;

    int64_t sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += std::max<int64_t>(0, bins[static_cast<size_t>(i)].count);
    }
    if (sum <= 0) return segs;

    constexpr double kGap = 1.5;
    const double availW = std::max(2.0, totalW - kGap * std::max(0, n - 1));
    double curX = leftX;
    for (int i = 0; i < n; ++i) {
        const double frac =
            static_cast<double>(std::max<int64_t>(0, bins[static_cast<size_t>(i)].count)) /
            static_cast<double>(sum);
        double w = (i == n - 1) ? std::max(2.0, (leftX + totalW) - curX)
                                : std::max(3.0, availW * frac);
        if (curX + w > leftX + totalW) {
            w = std::max(1.0, (leftX + totalW) - curX);
        }
        segs.push_back(StackedSegment{i, curX, w});
        curX += w + kGap;
        if (curX >= leftX + totalW) break;
    }
    return segs;
}

// Re-bin >12 bins cleanly into strictly <=12 crisp vertical bars while preserving exact bin mapping
struct CompactHistBar {
    int64_t count = 0;
    int firstOrigBin = 0;
    int lastOrigBin = 0;
};

std::vector<CompactHistBar> buildCompactHistogramBars(const std::vector<HistogramBin>& bins) {
    std::vector<CompactHistBar> out;
    const int rawN = static_cast<int>(bins.size());
    if (rawN <= 0) return out;

    const int targetN = std::min(rawN, kMaxHistogramBars);
    out.reserve(static_cast<size_t>(targetN));

    if (rawN <= kMaxHistogramBars) {
        for (int i = 0; i < rawN; ++i) {
            out.push_back(CompactHistBar{std::max<int64_t>(0, bins[static_cast<size_t>(i)].count),
                                         i, i});
        }
        return out;
    }

    for (int i = 0; i < targetN; ++i) {
        const int start = (i * rawN) / targetN;
        const int end = std::max(start + 1, ((i + 1) * rawN) / targetN);
        int64_t sum = 0;
        for (int j = start; j < end && j < rawN; ++j) {
            sum += std::max<int64_t>(0, bins[static_cast<size_t>(j)].count);
        }
        out.push_back(CompactHistBar{sum, start, std::min(rawN - 1, end - 1)});
    }
    return out;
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
    profiles_.reserve(profiles.size());
    for (const auto& prof : profiles) {
        profiles_[prof.column_name] = prof;
    }
    viewport()->update();
}

void ProfileHeaderView::mergeColumnProfiles(const std::vector<ColumnBriefProfile>& batch) {
    if (batch.empty()) return;
    bool updatedAny = false;
    for (const auto& prof : batch) {
        profiles_[prof.column_name] = prof;
        updatedAny = true;
    }
    if (!updatedAny) return;

    // Partial repaint only for sections updated by this streaming batch
    if (batch.size() < columns_.size()) {
        for (const auto& prof : batch) {
            for (int i = 0; i < static_cast<int>(columns_.size()); ++i) {
                if (columns_[static_cast<size_t>(i)].name == prof.column_name) {
                    updateSectionViewport(i);
                    break;
                }
            }
        }
    } else {
        viewport()->update();
    }
}

void ProfileHeaderView::setFrozenColumnCount(int count) {
    frozen_count_ = std::max(0, count);
    viewport()->update();
}

void ProfileHeaderView::setSortColumnState(int column, bool ascending) {
    const int prev = sort_column_;
    sort_column_ = column;
    sort_ascending_ = ascending;
    if (prev >= 0 && prev != column) updateSectionViewport(prev);
    if (column >= 0) updateSectionViewport(column);
    else viewport()->update();
}

void ProfileHeaderView::clearSortState() {
    const int prev = sort_column_;
    sort_column_ = -1;
    if (prev >= 0) updateSectionViewport(prev);
}

void ProfileHeaderView::setDiffMode(bool enabled, bool mergedMode) {
    diff_mode_ = enabled;
    diff_merged_mode_ = mergedMode;
    viewport()->update();
}

void ProfileHeaderView::setCompactHeaderMode(bool compact) {
    if (compact_mode_ == compact) return;
    compact_mode_ = compact;
    setFixedHeight(compact_mode_ ? kCompactHeaderHeight : kHeaderHeight);
    updateGeometry();
    viewport()->update();
}

void ProfileHeaderView::setCompactMode(bool compact) {
    setCompactHeaderMode(compact);
}

void ProfileHeaderView::setRightOverflowState(bool hasOverflow, int hiddenRightCols) {
    const int clamped = hasOverflow ? std::max(0, hiddenRightCols) : 0;
    if (right_overflow_ == hasOverflow && right_overflow_cols_ == clamped) return;
    right_overflow_ = hasOverflow;
    right_overflow_cols_ = clamped;
    if (!right_overflow_ || right_overflow_cols_ <= 0) {
        overflow_pill_rect_ = QRectF();
        hovered_overflow_pill_ = false;
        press_on_overflow_pill_ = false;
    }
    viewport()->update();
}

QSize ProfileHeaderView::sizeHint() const {
    QSize s = QHeaderView::sizeHint();
    s.setHeight(compact_mode_ ? kCompactHeaderHeight : kHeaderHeight);
    return s;
}

void ProfileHeaderView::updateSectionViewport(int logicalIndex) {
    if (logicalIndex < 0) return;
    const int x = sectionViewportPosition(logicalIndex);
    const int w = sectionSize(logicalIndex);
    if (w > 0) {
        viewport()->update(QRect(x - 1, 0, w + 2, viewport()->height()));
    }
}

const ColumnBriefProfile* ProfileHeaderView::profileForColumn(int logicalIndex) const {
    if (logicalIndex < 0 || logicalIndex >= static_cast<int>(columns_.size())) return nullptr;
    const auto it = profiles_.find(columns_[static_cast<size_t>(logicalIndex)].name);
    return (it == profiles_.end()) ? nullptr : &it->second;
}

ProfileHeaderView::VisualMode ProfileHeaderView::classifyVisualMode(
    const ColumnSchema& schema, const ColumnBriefProfile* prof) const {
    if (diff_mode_ && schema.name == "_diff_status") {
        return VisualMode::DiffStatusStrip;
    }
    if (schema.is_code_like) {
        return VisualMode::Completeness;
    }
    if (prof) {
        const int64_t nonNull = std::max<int64_t>(0, prof->total_count - prof->null_count);
        // Unique Text/Integer keys use Completeness (airy when 0 nulls); NEVER Decimal/Float!
        if (nonNull >= 10 && prof->distinct_count >= nonNull &&
            (schema.category == LogicalCategory::Text ||
             schema.category == LogicalCategory::Integer)) {
            return VisualMode::Completeness;
        }
        if (!is_numeric_category(schema.category) &&
            schema.category != LogicalCategory::Date &&
            schema.category != LogicalCategory::Timestamp &&
            prof->distinct_count > 0 && prof->distinct_count <= 8 && !prof->bins.empty()) {
            return VisualMode::StackedBar;
        }
    }
    return VisualMode::Histogram;
}

QString ProfileHeaderView::displayTitleForColumn(const ColumnSchema& schema) const {
    if (diff_mode_) {
        if (schema.name == "_diff_status") return QStringLiteral("状态");
        if (schema.name == "_changed_cols") return QStringLiteral("变更字段");
        static constexpr std::string_view kOld = "旧__";
        static constexpr std::string_view kNew = "新__";
        if (schema.name.rfind(kOld, 0) == 0) {
            const QString base = utf8ToQString(std::string_view(schema.name).substr(kOld.size()));
            return diff_merged_mode_ ? base : (base + QStringLiteral(" · 基准"));
        }
        if (schema.name.rfind(kNew, 0) == 0) {
            const QString base = utf8ToQString(std::string_view(schema.name).substr(kNew.size()));
            return base + QStringLiteral(" · 对比");
        }
    }
    return utf8ToQString(schema.name);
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
    if (compact_mode_) return info;

    info.inProfileZone = (pos.y() >= kProfileZoneTop);
    info.inVisualBand = (pos.y() >= kVisualBandTop && pos.y() <= kVisualBandBottom);
    info.inCaptionBand = (pos.y() >= kCaptionBandTop);

    if (!info.inVisualBand) return info;
    if (info.section >= static_cast<int>(columns_.size())) return info;

    const auto& schema = columns_[static_cast<size_t>(info.section)];
    if (diff_mode_ && schema.name == "_changed_cols") return info;

    const ColumnBriefProfile* prof = profileForColumn(info.section);
    if (!prof || prof->bins.empty()) return info;

    const VisualMode mode = classifyVisualMode(schema, prof);
    if (mode == VisualMode::Completeness) return info;

    const int secLeft = sectionViewportPosition(info.section);
    const int secW = sectionSize(info.section);
    const double leftX = static_cast<double>(secLeft + 12);
    const double innerW = std::max(1.0, static_cast<double>(secW - 24));

    if (pos.x() < leftX || pos.x() > leftX + innerW) return info;

    if (mode == VisualMode::StackedBar || mode == VisualMode::DiffStatusStrip) {
        const int maxSegs = (mode == VisualMode::DiffStatusStrip) ? 4 : 5;
        const auto segs = computeStackedSegments(prof->bins, leftX, innerW, maxSegs);
        for (const auto& seg : segs) {
            if (pos.x() >= seg.left - 0.75 && pos.x() <= seg.left + seg.width + 0.75) {
                info.binIndex = seg.binIndex;
                break;
            }
        }
        return info;
    }

    // Pure 12-bar Histogram hit test (maps back cleanly to original bin index)
    const auto bars = buildCompactHistogramBars(prof->bins);
    const int barCount = static_cast<int>(bars.size());
    if (barCount > 0) {
        const double rel = (static_cast<double>(pos.x()) - leftX) / innerW;
        const int barIdx = std::clamp(static_cast<int>(rel * barCount), 0, barCount - 1);
        info.binIndex = bars[static_cast<size_t>(barIdx)].firstOrigBin;
    }
    return info;
}

void ProfileHeaderView::paintEvent(QPaintEvent* event) {
    QHeaderView::paintEvent(event);
    if (!right_overflow_) {
        overflow_pill_rect_ = QRectF();
        return;
    }

    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const int vpW = viewport()->width();
    const int vpH = viewport()->height();
    if (vpW < 48 || vpH < 20) {
        overflow_pill_rect_ = QRectF();
        return;
    }

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    if (right_overflow_cols_ > 0) {
        const QString cue = QStringLiteral("+%1 列 →").arg(right_overflow_cols_);
        const QFont cueFont = tm.captionFont(12, true);
        const QFontMetrics fm(cueFont);
        const double textW = static_cast<double>(fm.horizontalAdvance(cue));
        const double pillH = 20.0;
        const double pillW = textW + 16.0;
        const double pillX = std::max(8.0, static_cast<double>(vpW) - pillW - 8.0);
        const double pillY = compact_mode_ ? ((static_cast<double>(vpH) - pillH) * 0.5) : 4.0;
        const QRectF pillRect(pillX, pillY, pillW, pillH);
        overflow_pill_rect_ = pillRect;

        // 56px horizontal opaque-edge fade mask so underlying clipped column titles NEVER collide
        constexpr double kFadeSpan = 56.0;
        const double solidStart = std::max(0.0, pillRect.left() - 8.0);
        const double fadeLeft = std::max(0.0, solidStart - kFadeSpan);
        const double maskW = static_cast<double>(vpW) - fadeLeft;
        if (maskW > 1.0) {
            QLinearGradient bgGrad(fadeLeft, 0.0, static_cast<double>(vpW), 0.0);
            QColor transparentBg = p.bg_subtle;
            transparentBg.setAlpha(0);
            const qreal solidStop = std::clamp((solidStart - fadeLeft) / maskW, 0.05, 0.92);
            bgGrad.setColorAt(0.0, transparentBg);
            bgGrad.setColorAt(solidStop, p.bg_subtle);
            bgGrad.setColorAt(1.0, p.bg_subtle);
            painter.fillRect(QRectF(fadeLeft, 0.0, maskW, static_cast<double>(vpH) - 1.0), bgGrad);
        }

        // Tactile 20px clickable overflow pill (zero colored accent border!)
        const QRectF snappedPill = snapStrokeRect(pillRect, painterDpr(painter), 1.0);
        const QColor pillBg = press_on_overflow_pill_
                                  ? p.bg_pressed
                                  : (hovered_overflow_pill_ ? p.bg_hover : p.bg_elevated);
        const QColor pillBorder = hovered_overflow_pill_ ? p.border_strong : p.border_control;
        painter.setPen(QPen(pillBorder, 1.0));
        painter.setBrush(pillBg);
        painter.drawRoundedRect(snappedPill, 10.0, 10.0);

        painter.setFont(cueFont);
        painter.setPen(hovered_overflow_pill_ ? p.text_primary : p.text_secondary);
        painter.drawText(pillRect, Qt::AlignCenter, cue);
    } else {
        overflow_pill_rect_ = QRectF();
        // Subtle 20px right-edge fade when scrolled near end
        constexpr int kFadeW = 20;
        QLinearGradient grad(vpW - kFadeW, 0.0, vpW, 0.0);
        QColor sc = p.bg_subtle;
        sc.setAlpha(0);
        grad.setColorAt(0.0, sc);
        sc.setAlpha(210);
        grad.setColorAt(1.0, sc);
        painter.fillRect(QRect(vpW - kFadeW, 0, kFadeW, vpH - 1), grad);
    }
}

void ProfileHeaderView::paintSection(QPainter* painter, const QRect& rect,
                                     int logicalIndex) const {
    if (!rect.isValid()) return;
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setRenderHint(QPainter::TextAntialiasing, true);

    const bool isHovered = (logicalIndex == hovered_section_) && !hovered_overflow_pill_;
    const bool isFrozen = (logicalIndex < frozen_count_);
    const bool isSorted = (logicalIndex == sort_column_);

    // Modern cool-zinc header surface (bg_subtle) + calm tonal tint when sorted (ZERO top blue stripe!)
    painter->fillRect(rect, p.bg_subtle);
    if (isSorted) {
        QColor sortWash = p.accent_subtle;
        sortWash.setAlpha(isDark ? 160 : 140);
        painter->fillRect(rect, sortWash);
    } else if (isHovered && !hovered_profile_zone_) {
        painter->fillRect(rect, p.bg_hover);
    }

    // Soft HiDPI-snapped bottom hairline (1px border_hairline — never heavy border_strong)
    drawSnappedHorizontalRule(*painter, rect.left(), rect.right() + 1, rect.bottom(),
                              p.border_hairline, 1.0);

    // Right divider: 1.5px spine at frozen edge; subtle inset hairline elsewhere
    if (frozen_count_ > 0 && logicalIndex == frozen_count_ - 1) {
        drawSnappedVerticalRule(*painter, rect.right(), rect.top(), rect.bottom() + 1,
                                p.border_strong, 1.5);
    } else {
        drawSnappedVerticalRule(*painter, rect.right(), rect.top() + 9, rect.bottom() - 8,
                                p.border_hairline, 1.0);
    }

    const int padX = 12;
    const int innerW = std::max(0, rect.width() - padX * 2);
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
    const QString colTitle = displayTitleForColumn(schema);
    const bool isSpecialDiffMeta =
        diff_mode_ && (schema.name == "_diff_status" || schema.name == "_changed_cols");

    // === Row 1 (y: 5..23, 18px) — 13px SemiBold title + sort micro-badge + bare 12px type label ===
    const int row1Top = compact_mode_ ? (rect.top() + (rect.height() - 18) / 2) : (rect.top() + 5);
    const int row1H = 18;
    int titleLeft = rect.left() + padX;
    int titleRight = rect.right() - padX;

    // Rightmost: bare 12px text_muted type label (ZERO rainbow dots, ZERO boxed pills)
    if (!isSpecialDiffMeta) {
        const QString typeLabel = typeLabelForSchema(schema);
        const QFont typeFont = tm.captionFont(12, false);
        const QFontMetrics typeFm(typeFont);
        const int labelW = typeFm.horizontalAdvance(typeLabel);
        if (titleRight - titleLeft > labelW + 38) {
            painter->setFont(typeFont);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(titleRight - labelW - 1, row1Top, labelW + 2, row1H),
                              Qt::AlignRight | Qt::AlignVCenter, typeLabel);
            titleRight -= (labelW + 6);
        }
    }

    // Crisp 14x14 rounded accent_subtle sort micro-badge (replaces ugly 2px top blue stripe!)
    if (isSorted && (titleRight - titleLeft) >= 20) {
        const QRectF badgeRect(static_cast<double>(titleRight - 14),
                               static_cast<double>(row1Top + 2), 14.0, 14.0);
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.accent_subtle);
        painter->drawRoundedRect(badgeRect, 3.5, 3.5);
        const QPixmap sortPix = renderIconPixmap(
            sort_ascending_ ? IconId::ArrowUp : IconId::ArrowDown, p.accent, 10, 1.8);
        painter->drawPixmap(static_cast<int>(badgeRect.left()) + 2,
                            static_cast<int>(badgeRect.top()) + 2, sortPix);
        titleRight -= 17;
    }

    // Left: frozen pin glyph
    if (isFrozen) {
        const QPixmap pinPix = renderIconPixmap(IconId::Pin, p.accent, 10);
        painter->drawPixmap(titleLeft, row1Top + 4, pinPix);
        titleLeft += 13;
    }

    const QFont titleFont = tm.uiFont(13, QFont::DemiBold);
    painter->setFont(titleFont);
    painter->setPen(isSorted ? p.accent : p.text_primary);
    const QFontMetrics titleFm(titleFont);
    const int availTitleW = std::max(0, titleRight - titleLeft);
    painter->drawText(QRect(titleLeft, row1Top, availTitleW, row1H),
                      Qt::AlignLeft | Qt::AlignVCenter,
                      titleFm.elidedText(colTitle, Qt::ElideRight, availTitleW));

    if (compact_mode_) {
        painter->restore();
        return;
    }

    const ColumnBriefProfile* prof = profileForColumn(logicalIndex);

    // Special diff column _changed_cols: truthful changed-row count
    if (diff_mode_ && schema.name == "_changed_cols") {
        int64_t changedRows = 0;
        if (auto it = profiles_.find("_diff_status"); it != profiles_.end()) {
            for (const auto& b : it->second.bins) {
                if (b.label == "变更") {
                    changedRows += std::max<int64_t>(0, b.count);
                }
            }
        }
        const QString cap = (changedRows > 0)
                                ? QStringLiteral("%1 行含变更").arg(formatCompactCountZh(changedRows))
                                : QStringLiteral("字段级差异明细");
        const QFont capFont = tm.captionFont(12, false);
        const QFontMetrics capFm(capFont);
        painter->setFont(capFont);
        painter->setPen(p.text_secondary);
        painter->drawText(QRect(rect.left() + padX, rect.top() + kCaptionBandTop,
                                innerW, kCaptionBandHeight),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          capFm.elidedText(cap, Qt::ElideRight, innerW));
        painter->restore();
        return;
    }

    // === Row 2 (y: 25..41, 16px) — Pure Minimalist Data-Art Micro-Visuals ===
    const QRectF visualRect(rect.left() + padX, rect.top() + kVisualBandTop,
                            innerW, static_cast<double>(kVisualBandHeight));
    const VisualMode vMode = classifyVisualMode(schema, prof);

    if (prof) {
        if (vMode == VisualMode::DiffStatusStrip && !prof->bins.empty()) {
            const auto segs =
                computeStackedSegments(prof->bins, visualRect.left(), visualRect.width(), 4);
            painter->setPen(Qt::NoPen);
            for (const auto& seg : segs) {
                const bool isSegHover =
                    isHovered && hovered_visual_band_ && (seg.binIndex == hovered_bin_);
                QColor c =
                    diffSegmentColor(prof->bins[static_cast<size_t>(seg.binIndex)].label, p);
                if (isHovered && hovered_visual_band_ && hovered_bin_ >= 0 && !isSegHover) {
                    c.setAlphaF(0.26);
                }
                painter->setBrush(c);
                painter->drawRoundedRect(
                    QRectF(seg.left, visualRect.top() + 5.0, seg.width, 5.5), 2.0, 2.0);
            }
        } else if (vMode == VisualMode::Completeness) {
            // Unique keys / code columns: stay cleanly airy when 0 nulls (KILL heavy full-width gray bar!)
            // Render a sleek 3px completeness micro-bar ONLY when null values exist.
            if (prof->null_count > 0 && prof->total_count > 0) {
                const double barY = visualRect.center().y() - 1.5;
                const QRectF track(visualRect.left(), barY, visualRect.width(), 3.0);
                const double nullRatio = std::clamp(
                    static_cast<double>(prof->null_count) / static_cast<double>(prof->total_count),
                    0.0, 1.0);
                const double gap = (nullRatio < 1.0) ? 1.5 : 0.0;
                const double filledW = std::max(0.0, (track.width() - gap) * (1.0 - nullRatio));

                painter->setPen(Qt::NoPen);
                painter->setBrush(p.bg_recessed);
                painter->drawRoundedRect(track, 1.5, 1.5);

                if (filledW > 0.5) {
                    painter->setBrush((isHovered || isSorted) ? p.accent : p.sparkline_bar);
                    painter->drawRoundedRect(
                        QRectF(track.left(), track.top(), filledW, track.height()), 1.5, 1.5);
                }
                const double nullW = std::max(3.5, track.width() - filledW - gap);
                painter->setBrush(p.null_bar);
                painter->drawRoundedRect(
                    QRectF(track.right() - nullW, track.top(), nullW, track.height()), 1.5, 1.5);
            }
        } else if (vMode == VisualMode::StackedBar && !prof->bins.empty()) {
            // 5.5px sleek strip in 4-step cool-zinc tonal harmony (Direction 2A)
            static const std::array<QColor, 4> kLightSteps = {
                QColor("#4B505A"), QColor("#747A86"), QColor("#A3A9B5"), QColor("#D2D6DF")};
            static const std::array<QColor, 4> kDarkSteps = {
                QColor("#B0B6C2"), QColor("#828894"), QColor("#565C68"), QColor("#353942")};
            const auto& ramp = isDark ? kDarkSteps : kLightSteps;

            const auto segs =
                computeStackedSegments(prof->bins, visualRect.left(), visualRect.width(), 5);
            painter->setPen(Qt::NoPen);
            for (size_t idx = 0; idx < segs.size(); ++idx) {
                const auto& seg = segs[idx];
                const bool isSegHover =
                    isHovered && hovered_visual_band_ && (seg.binIndex == hovered_bin_);
                QColor c = isSegHover ? p.accent : ramp[std::min(idx, ramp.size() - 1)];
                if (isHovered && hovered_visual_band_ && hovered_bin_ >= 0 && !isSegHover) {
                    c.setAlphaF(0.26);
                }
                painter->setBrush(c);
                painter->drawRoundedRect(
                    QRectF(seg.left, visualRect.top() + 5.0, seg.width, 5.5), 2.0, 2.0);
            }
        } else if (!prof->bins.empty()) {
            // Pure 12-bar crisp flat vertical histogram (2px gaps, 1.5px top radius, ZERO spline overlay!)
            drawSnappedHorizontalRule(*painter, visualRect.left(), visualRect.right(),
                                      visualRect.bottom(), p.grid_line, 1.0);

            const auto bars = buildCompactHistogramBars(prof->bins);
            const int n = static_cast<int>(bars.size());
            int64_t maxCount = 1;
            for (const auto& b : bars) maxCount = std::max(maxCount, b.count);

            constexpr double kGap = 2.0;
            const double barW =
                std::max(2.0, (visualRect.width() - kGap * std::max(0, n - 1)) / std::max(1, n));
            const double maxH = visualRect.height() - 2.0;

            const bool useAccent = (isHovered || isSorted);
            const bool scrubbingBin = isHovered && hovered_visual_band_ && (hovered_bin_ >= 0);

            painter->setPen(Qt::NoPen);
            for (int i = 0; i < n; ++i) {
                const auto& bar = bars[static_cast<size_t>(i)];
                const int64_t cnt = bar.count;
                const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCount);
                const double h = (cnt > 0) ? std::max(2.0, ratio * maxH) : 1.0;
                const double x = visualRect.left() + static_cast<double>(i) * (barW + kGap);
                const double y = visualRect.bottom() - 0.5 - h;

                const bool isBarHover = scrubbingBin && (hovered_bin_ >= bar.firstOrigBin &&
                                                         hovered_bin_ <= bar.lastOrigBin);
                QColor barCol;
                if (cnt == 0) {
                    barCol = p.grid_line;
                } else if (scrubbingBin) {
                    barCol = isBarHover ? p.accent : p.sparkline_bar;
                    if (!isBarHover) {
                        barCol.setAlphaF(0.26);
                    }
                } else {
                    barCol = useAccent ? p.accent : p.sparkline_bar;
                }

                // Crisp top-rounded bar with flat baseline contact
                const double rad = std::min(1.5, std::min(barW * 0.45, h * 0.45));
                QPainterPath bp;
                bp.moveTo(x, y + h);
                bp.lineTo(x, y + rad);
                bp.quadTo(x, y, x + rad, y);
                bp.lineTo(x + barW - rad, y);
                bp.quadTo(x + barW, y, x + barW, y + rad);
                bp.lineTo(x + barW, y + h);
                bp.closeSubpath();
                painter->setBrush(barCol);
                painter->drawPath(bp);
            }
        }
    } else {
        // Subtle calm placeholder line before streaming Stage-1 profile arrives
        painter->setPen(Qt::NoPen);
        QColor ph = p.border_hairline;
        ph.setAlpha(isDark ? 140 : 175);
        painter->setBrush(ph);
        painter->drawRoundedRect(
            QRectF(visualRect.left(), visualRect.center().y() - 1.0, visualRect.width() * 0.52,
                   2.0),
            1.0, 1.0);
    }

    // === Row 3 (y: 43..61, 18px) — Clean 12px Caption + D14 ≈ Sketch Prefix (ZERO bottom orange track!) ===
    const QRect capRect(rect.left() + padX, rect.top() + kCaptionBandTop,
                        innerW, kCaptionBandHeight);
    const QFont capFont = tm.captionFont(12, false);
    const QFontMetrics capFm(capFont);

    if (prof && prof->total_count > 0) {
        const bool isScrubbing = isHovered && hovered_visual_band_ && hovered_bin_ >= 0 &&
                                 hovered_bin_ < static_cast<int>(prof->bins.size()) &&
                                 vMode != VisualMode::Completeness;

        if (isScrubbing) {
            const auto& bin = prof->bins[static_cast<size_t>(hovered_bin_)];
            const double pct = 100.0 * static_cast<double>(bin.count) /
                               static_cast<double>(std::max<int64_t>(1, prof->total_count));
            const QString pctStr =
                (pct > 0.0 && pct < 1.0) ? QStringLiteral("<1")
                                         : QString::number(std::lround(pct));
            QString scrubText;
            if (!bin.label.empty()) {
                scrubText = QStringLiteral("%1 · %2 行 (%3%)")
                                .arg(utf8ToQString(bin.label),
                                     formatCompactCountZh(bin.count), pctStr);
            } else {
                scrubText = QStringLiteral("%1–%2 · %3 行 (%4%)")
                                .arg(formatCompactSpanValue(bin.min_val),
                                     formatCompactSpanValue(bin.max_val),
                                     formatCompactCountZh(bin.count), pctStr);
            }
            const QFont scrubFont = tm.captionFont(12, true);
            painter->setFont(scrubFont);
            painter->setPen(p.accent);
            painter->drawText(capRect, Qt::AlignLeft | Qt::AlignVCenter,
                              QFontMetrics(scrubFont).elidedText(scrubText, Qt::ElideRight, innerW));
        } else {
            const int64_t nonNull = std::max<int64_t>(0, prof->total_count - prof->null_count);
            const bool isUniqueKey =
                schema.is_code_like ||
                ((schema.category == LogicalCategory::Text ||
                  schema.category == LogicalCategory::Integer) &&
                 nonNull >= 10 && prof->distinct_count >= nonNull);
            const QString approxPrefix = prof->is_approximate ? QStringLiteral("≈") : QString();
            QString baseCaption;

            if (isUniqueKey) {
                baseCaption = QStringLiteral("唯一键 · %1%2")
                                  .arg(approxPrefix, formatCompactCountZh(prof->distinct_count));
            } else if (prof->distinct_count == 1) {
                baseCaption = QStringLiteral("单一值");
            } else if (vMode == VisualMode::DiffStatusStrip) {
                baseCaption = QStringLiteral("%1 类状态").arg(prof->distinct_count);
            } else if (is_numeric_category(schema.category)) {
                if (!prof->bins.empty() && !prof->bins.front().min_val.empty() &&
                    !prof->bins.back().max_val.empty()) {
                    baseCaption = QStringLiteral("%1 – %2")
                                      .arg(formatCompactSpanValue(prof->bins.front().min_val),
                                           formatCompactSpanValue(prof->bins.back().max_val));
                } else if (prof->min_num.has_value() && prof->max_num.has_value()) {
                    baseCaption = QStringLiteral("%1 – %2")
                                      .arg(formatCompactSpanValue(std::to_string(*prof->min_num)),
                                           formatCompactSpanValue(std::to_string(*prof->max_num)));
                } else {
                    baseCaption = QStringLiteral("%1%2 值")
                                      .arg(approxPrefix, formatCompactCountZh(prof->distinct_count));
                }
            } else if (schema.category == LogicalCategory::Date ||
                       schema.category == LogicalCategory::Timestamp) {
                if (!prof->bins.empty() && !prof->bins.front().label.empty() &&
                    !prof->bins.back().label.empty()) {
                    baseCaption = QStringLiteral("%1 – %2")
                                      .arg(formatCompactSpanValue(prof->bins.front().label),
                                           formatCompactSpanValue(prof->bins.back().label));
                } else {
                    baseCaption = QStringLiteral("%1%2 天")
                                      .arg(approxPrefix, formatCompactCountZh(prof->distinct_count));
                }
            } else if (prof->distinct_count <= 12) {
                baseCaption = QStringLiteral("%1%2 类").arg(approxPrefix).arg(prof->distinct_count);
                if (innerW >= 108 && !prof->bins.empty() && !prof->bins.front().label.empty()) {
                    const double topPct =
                        100.0 * static_cast<double>(prof->bins.front().count) /
                        static_cast<double>(std::max<int64_t>(1, prof->total_count));
                    baseCaption += QStringLiteral(" · %1 %2%")
                                       .arg(utf8ToQString(prof->bins.front().label))
                                       .arg(std::lround(topPct));
                }
            } else {
                baseCaption = QStringLiteral("%1%2 项")
                                  .arg(approxPrefix, formatCompactCountZh(prof->distinct_count));
            }

            painter->setFont(capFont);
            if (prof->null_count > 0) {
                const double nullPct = 100.0 * static_cast<double>(prof->null_count) /
                                       static_cast<double>(prof->total_count);
                const QString nullPrefix =
                    QStringLiteral("空 %1% · ")
                        .arg(nullPct < 1.0 ? QStringLiteral("<1")
                                           : QString::number(std::lround(nullPct)));
                const int preW = capFm.horizontalAdvance(nullPrefix);
                painter->setPen(p.null_bar);
                painter->drawText(QRect(capRect.left(), capRect.top(), std::min(preW + 2, innerW),
                                        capRect.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, nullPrefix);
                if (preW < innerW - 14) {
                    const int remW = innerW - preW;
                    painter->setPen(p.text_secondary);
                    painter->drawText(
                        QRect(capRect.left() + preW, capRect.top(), remW, capRect.height()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        capFm.elidedText(baseCaption, Qt::ElideRight, remW));
                }
            } else {
                painter->setPen(isHovered && hovered_profile_zone_ ? p.text_primary
                                                                   : p.text_secondary);
                painter->drawText(capRect, Qt::AlignLeft | Qt::AlignVCenter,
                                  capFm.elidedText(baseCaption, Qt::ElideRight, innerW));
            }
        }
    }

    painter->restore();
}

void ProfileHeaderView::contextMenuEvent(QContextMenuEvent* event) {
    if (overflow_pill_rect_.isValid() && overflow_pill_rect_.contains(event->pos())) {
        event->accept();
        return;
    }
    const int sec = logicalIndexAt(event->pos());
    if (sec >= 0) {
        emit sectionContextMenuRequested(sec, event->globalPos());
        event->accept();
        return;
    }
    QHeaderView::contextMenuEvent(event);
}

void ProfileHeaderView::mouseMoveEvent(QMouseEvent* event) {
    const bool onPill = overflow_pill_rect_.isValid() &&
                        overflow_pill_rect_.contains(event->position());
    if (onPill != hovered_overflow_pill_) {
        hovered_overflow_pill_ = onPill;
        if (overflow_pill_rect_.isValid()) {
            viewport()->update(overflow_pill_rect_.adjusted(-4, -4, 4, 4).toAlignedRect());
        }
    }
    if (onPill) {
        const int prevSec = hovered_section_;
        hovered_section_ = -1;
        hovered_bin_ = -1;
        hovered_profile_zone_ = false;
        hovered_visual_band_ = false;
        if (prevSec >= 0) updateSectionViewport(prevSec);
        setCursor(Qt::PointingHandCursor);
        QToolTip::showText(event->globalPosition().toPoint(),
                           QStringLiteral("向右滚动查看更多列（还有 %1 列）").arg(right_overflow_cols_),
                           this);
        event->accept();
        return;
    }

    const int prevSection = hovered_section_;
    const HitInfo hit = hitTest(event->pos());
    const bool changed = (hit.section != hovered_section_) ||
                         (hit.binIndex != hovered_bin_) ||
                         (hit.inProfileZone != hovered_profile_zone_) ||
                         (hit.inVisualBand != hovered_visual_band_);
    hovered_section_ = hit.section;
    hovered_bin_ = hit.binIndex;
    hovered_profile_zone_ = hit.inProfileZone;
    hovered_visual_band_ = hit.inVisualBand;

    if (!isNearResizeHandle(event->pos())) {
        if (hit.section >= 0 && hit.inProfileZone) {
            setCursor(Qt::PointingHandCursor);
        } else {
            unsetCursor();
        }
    }

    if (changed) {
        if (prevSection >= 0 && prevSection != hit.section) {
            updateSectionViewport(prevSection);
        }
        if (hit.section >= 0) {
            updateSectionViewport(hit.section);
        } else if (prevSection < 0) {
            viewport()->update();
        }

        if (hit.section >= 0 && hit.inProfileZone) {
            if (const ColumnBriefProfile* prof = profileForColumn(hit.section)) {
                QString tip;
                const double nullPct =
                    prof->total_count > 0
                        ? (100.0 * static_cast<double>(prof->null_count) /
                           static_cast<double>(prof->total_count))
                        : 0.0;
                const QString dispName =
                    (hit.section < static_cast<int>(columns_.size()))
                        ? displayTitleForColumn(columns_[static_cast<size_t>(hit.section)])
                        : utf8ToQString(prof->column_name);
                const QString approxMark = prof->is_approximate ? QStringLiteral("≈") : QString();
                tip = QStringLiteral("<b>%1</b><br/>总计 %2 · 唯一 %3%4 · 空值 %5 (%6%)")
                          .arg(dispName.toHtmlEscaped(),
                               formatIntGroupedQ(prof->total_count),
                               approxMark,
                               formatIntGroupedQ(prof->distinct_count),
                               formatIntGroupedQ(prof->null_count),
                               QString::number(nullPct, 'f', 1));
                if (prof->is_approximate) {
                    tip += QStringLiteral(" <span style='color:gray;'>（自适应草图估算）</span>");
                }
                if (hit.binIndex >= 0 && hit.binIndex < static_cast<int>(prof->bins.size())) {
                    const auto& bin = prof->bins[static_cast<size_t>(hit.binIndex)];
                    const double binPct =
                        prof->total_count > 0
                            ? (100.0 * static_cast<double>(bin.count) /
                               static_cast<double>(prof->total_count))
                            : 0.0;
                    const QString binLabel =
                        bin.label.empty()
                            ? QStringLiteral("%1 ~ %2")
                                  .arg(utf8ToQString(bin.min_val), utf8ToQString(bin.max_val))
                            : utf8ToQString(bin.label);
                    tip += QStringLiteral("<br/>当前分箱: <b>%1</b> (%2 行, %3%)")
                               .arg(binLabel.toHtmlEscaped(),
                                    formatIntGroupedQ(bin.count),
                                    QString::number(binPct, 'f', 1));
                    tip += QStringLiteral(
                        "<br/><span style='color:gray;'>点击分箱快速筛选 · 点击底栏查看画像</span>");
                } else {
                    tip += QStringLiteral("<br/><span style='color:gray;'>点击查看完整列画像</span>");
                }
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
        if (overflow_pill_rect_.isValid() && overflow_pill_rect_.contains(event->position())) {
            press_on_overflow_pill_ = true;
            press_pos_ = event->pos();
            viewport()->update(overflow_pill_rect_.adjusted(-4, -4, 4, 4).toAlignedRect());
            event->accept();
            return;
        }
        press_on_overflow_pill_ = false;
        press_pos_ = event->pos();
        press_was_resize_ = isNearResizeHandle(event->pos());
        const HitInfo hit = hitTest(event->pos());
        press_section_ = hit.section;
        press_in_profile_zone_ = hit.inProfileZone;
        press_in_visual_band_ = hit.inVisualBand;
        press_bin_ = hit.binIndex;
    }
    QHeaderView::mousePressEvent(event);
}

void ProfileHeaderView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && press_on_overflow_pill_) {
        press_on_overflow_pill_ = false;
        const bool inside =
            overflow_pill_rect_.isValid() && overflow_pill_rect_.contains(event->position());
        if (overflow_pill_rect_.isValid()) {
            viewport()->update(overflow_pill_rect_.adjusted(-4, -4, 4, 4).toAlignedRect());
        }
        if (inside) {
            emit rightOverflowClicked();
        }
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton && !press_was_resize_ && press_section_ >= 0) {
        const int dist = (event->pos() - press_pos_).manhattanLength();
        if (dist <= 6) {
            const HitInfo hit = hitTest(event->pos());
            if (hit.section == press_section_) {
                if (press_in_visual_band_ && press_bin_ >= 0) {
                    emit sectionBinFilterClicked(press_section_, press_bin_);
                } else if (press_in_profile_zone_) {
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
    press_bin_ = -1;
    press_in_visual_band_ = false;
    press_was_resize_ = false;
    QHeaderView::mouseReleaseEvent(event);
}

void ProfileHeaderView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (overflow_pill_rect_.isValid() && overflow_pill_rect_.contains(event->position())) {
        emit rightOverflowClicked();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && !isNearResizeHandle(event->pos())) {
        const int sec = logicalIndexAt(event->pos());
        if (sec >= 0) {
            emit sectionProfileClicked(sec);
            return;
        }
    }
    QHeaderView::mouseDoubleClickEvent(event);
}

void ProfileHeaderView::leaveEvent(QEvent* event) {
    const int prevSec = hovered_section_;
    const bool hadPillHover = hovered_overflow_pill_;
    hovered_section_ = -1;
    hovered_bin_ = -1;
    hovered_profile_zone_ = false;
    hovered_visual_band_ = false;
    hovered_overflow_pill_ = false;
    press_on_overflow_pill_ = false;
    if (prevSec >= 0) updateSectionViewport(prevSec);
    if (hadPillHover && overflow_pill_rect_.isValid()) {
        viewport()->update(overflow_pill_rect_.adjusted(-4, -4, 4, 4).toAlignedRect());
    }
    unsetCursor();
    QToolTip::hideText();
    QHeaderView::leaveEvent(event);
}

} // namespace aurry::ui
