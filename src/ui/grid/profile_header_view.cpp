#include "ui/grid/profile_header_view.hpp"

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
#include <cstdlib>
#include <xlocale.h>

namespace aurry::ui {

namespace {

constexpr int kCompactHeaderHeight = 32;
constexpr int kVisualBandTop = 24;
constexpr int kVisualBandBottom = 39;
constexpr int kVisualBandHeight = 15;
constexpr int kCaptionBandTop = 41;
constexpr int kCaptionBandHeight = 18;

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
    return QString::number(n);
}

std::optional<double> tryParseDouble(const std::string& raw) {
    if (raw.empty()) return std::nullopt;
    std::string cleaned;
    cleaned.reserve(raw.size());
    for (char c : raw) {
        if (c != ',' && c != ' ') cleaned.push_back(c);
    }
    if (cleaned.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(cleaned.c_str(), &endPtr, cLoc);
    if (endPtr == cleaned.c_str() || *endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString formatCompactSpanValue(const std::string& raw) {
    auto v = tryParseDouble(raw);
    if (!v.has_value()) {
        // Shorten ISO dates like 2025-01-15 -> 25/01
        if (raw.size() >= 7 && raw[4] == '-' && (raw.size() == 7 || raw[7] == '-')) {
            return QString::fromStdString(raw.substr(2, 2) + "/" + raw.substr(5, 2));
        }
        return QString::fromStdString(raw);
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
    const auto zh = category_label_zh(col.category);
    return QString::fromUtf8(zh.data(), static_cast<qsizetype>(zh.size()));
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

void ProfileHeaderView::setDiffMode(bool enabled, bool mergedMode) {
    diff_mode_ = enabled;
    diff_merged_mode_ = mergedMode;
    viewport()->update();
}

void ProfileHeaderView::setCompactMode(bool compact) {
    if (compact_mode_ == compact) return;
    compact_mode_ = compact;
    setFixedHeight(compact_mode_ ? kCompactHeaderHeight : kHeaderHeight);
    updateGeometry();
    viewport()->update();
}

void ProfileHeaderView::setRightOverflowState(bool hasOverflow, int hiddenRightCols) {
    const int clamped = hasOverflow ? std::max(0, hiddenRightCols) : 0;
    if (right_overflow_ == hasOverflow && right_overflow_cols_ == clamped) return;
    right_overflow_ = hasOverflow;
    right_overflow_cols_ = clamped;
    viewport()->update();
}

QSize ProfileHeaderView::sizeHint() const {
    QSize s = QHeaderView::sizeHint();
    s.setHeight(compact_mode_ ? kCompactHeaderHeight : kHeaderHeight);
    return s;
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
        // Strictly restrict Completeness to code-like or unique Text/Integer keys (NEVER Decimal/Float!)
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
            const QString base = QString::fromStdString(schema.name.substr(kOld.size()));
            return diff_merged_mode_ ? base : (base + QStringLiteral(" · 基准"));
        }
        if (schema.name.rfind(kNew, 0) == 0) {
            const QString base = QString::fromStdString(schema.name.substr(kNew.size()));
            return base + QStringLiteral(" · 对比");
        }
    }
    return QString::fromUtf8(schema.name.data(), static_cast<qsizetype>(schema.name.size()));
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

    // Histogram hit test
    const int binCount = static_cast<int>(std::min<size_t>(prof->bins.size(), 16));
    if (binCount > 0) {
        const double rel = (static_cast<double>(pos.x()) - leftX) / innerW;
        info.binIndex = std::clamp(static_cast<int>(rel * binCount), 0, binCount - 1);
    }
    return info;
}

void ProfileHeaderView::paintEvent(QPaintEvent* event) {
    QHeaderView::paintEvent(event);
    if (!right_overflow_) return;

    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);
    const int vpW = viewport()->width();
    const int vpH = viewport()->height();
    if (vpW < 40 || vpH < 20) return;

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // Subtle 16px neutral paper shadow fade along header right edge
    constexpr int kFadeW = 16;
    QLinearGradient shadowGrad(vpW - kFadeW, 0.0, vpW, 0.0);
    QColor sc = p.shadow_color;
    sc.setAlpha(0);
    shadowGrad.setColorAt(0.0, sc);
    sc.setAlpha(isDark ? 64 : 20);
    shadowGrad.setColorAt(1.0, sc);
    painter.fillRect(QRect(vpW - kFadeW, 0, kFadeW, vpH - 1), shadowGrad);

    // Quiet 12px "+N 列 →" text cue at top-right header corner
    if (right_overflow_cols_ > 0) {
        const QString cue = QStringLiteral("+%1 列 →").arg(right_overflow_cols_);
        const QFont cueFont = tm.captionFont(12, true);
        const QFontMetrics fm(cueFont);
        const int textW = fm.horizontalAdvance(cue);
        const int padR = 8;
        const int padL = 6;
        const int fadeLead = 18;
        const int bgLeft = std::max(0, vpW - textW - padR - padL - fadeLead);
        const int bandTop = compact_mode_ ? 1 : 3;
        const int bandH = compact_mode_ ? (vpH - 2) : 20;

        QLinearGradient bgGrad(bgLeft, 0.0, vpW, 0.0);
        QColor bg0 = p.bg_subtle;
        bg0.setAlpha(0);
        QColor bg1 = p.bg_subtle;
        bg1.setAlpha(246);
        const qreal stopMid =
            std::clamp(static_cast<qreal>(fadeLead) / std::max(1, vpW - bgLeft), 0.15, 0.6);
        bgGrad.setColorAt(0.0, bg0);
        bgGrad.setColorAt(stopMid, bg1);
        bgGrad.setColorAt(1.0, p.bg_subtle);
        painter.fillRect(QRect(bgLeft, bandTop, vpW - bgLeft, bandH), bgGrad);

        painter.setFont(cueFont);
        painter.setPen(p.text_secondary);
        painter.drawText(QRect(vpW - textW - padR - 2, bandTop, textW + 2, bandH),
                         Qt::AlignRight | Qt::AlignVCenter, cue);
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

    const bool isHovered = (logicalIndex == hovered_section_);
    const bool isFrozen = (logicalIndex < frozen_count_);
    const bool isSorted = (logicalIndex == sort_column_);

    // Uncoated rag column header paper ground (bg_subtle)
    QColor bg = p.bg_subtle;
    if (isHovered && !hovered_profile_zone_) {
        bg = p.bg_hover;
    }
    painter->fillRect(rect, bg);

    // Crisp 2px Prussian top edge bar when sorted
    if (isSorted) {
        painter->fillRect(QRect(rect.left(), rect.top(), rect.width(), 2), p.accent);
    }

    // Bottom anchor hairline (1px border_strong)
    painter->setPen(QPen(p.border_strong, 1.0));
    painter->drawLine(rect.bottomLeft(), rect.bottomRight());

    // Right divider: 1.5px full-height spine at frozen edge; subtle inset 8px hairline elsewhere
    if (frozen_count_ > 0 && logicalIndex == frozen_count_ - 1) {
        painter->setPen(QPen(p.border_strong, 1.5));
        painter->drawLine(rect.right(), rect.top(), rect.right(), rect.bottom());
    } else {
        painter->setPen(QPen(p.border_hairline, 1.0));
        painter->drawLine(rect.right(), rect.top() + 8, rect.right(), rect.bottom() - 8);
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

    // === Row 1 (y: 4..22, 18px) — 13px SemiBold title + bare 12px text_muted type label ===
    const int row1Top = compact_mode_ ? (rect.top() + (rect.height() - 18) / 2) : (rect.top() + 4);
    const int row1H = 18;
    int titleLeft = rect.left() + padX;
    int titleRight = rect.right() - padX;

    // Rightmost: bare 12px text_muted type label (ZERO rainbow type dots! ZERO boxed pills!)
    if (!isSpecialDiffMeta) {
        const QString typeLabel = typeLabelForSchema(schema);
        const QFont typeFont = tm.captionFont(12, false);
        const QFontMetrics typeFm(typeFont);
        const int labelW = typeFm.horizontalAdvance(typeLabel);
        if (titleRight - titleLeft > labelW + 40) {
            painter->setFont(typeFont);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(titleRight - labelW - 1, row1Top, labelW + 2, row1H),
                              Qt::AlignRight | Qt::AlignVCenter, typeLabel);
            titleRight -= (labelW + 8);
        }
    }

    // Sort chevron (only when sorted)
    if (isSorted) {
        const QPixmap sortPix = renderIconPixmap(
            sort_ascending_ ? IconId::ArrowUp : IconId::ArrowDown, p.accent, 11);
        painter->drawPixmap(titleRight - 11, row1Top + 3, sortPix);
        titleRight -= 14;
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

    // Special diff column _changed_cols: truthful changed-row count (NEVER total row count!)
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

    // === Row 2 (y: 24..39, 15px) — 4 Adaptive Monochrome-Graphite Micro-Visual Encodings ===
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
                if (hovered_section_ == logicalIndex && hovered_visual_band_ && hovered_bin_ >= 0 &&
                    !isSegHover) {
                    c.setAlphaF(0.28);
                }
                painter->setBrush(c);
                painter->drawRoundedRect(
                    QRectF(seg.left, visualRect.top() + 4.5, seg.width, 6.0), 2.0, 2.0);
            }
        } else if (vMode == VisualMode::Completeness) {
            // 3.5px clean completeness bar (sparkline_bar / Prussian on hover + null_bar tail)
            const double barY = visualRect.center().y() - 1.75;
            const QRectF track(visualRect.left(), barY, visualRect.width(), 3.5);
            const double nullRatio =
                (prof->total_count > 0)
                    ? std::clamp(static_cast<double>(prof->null_count) /
                                     static_cast<double>(prof->total_count),
                                 0.0, 1.0)
                    : 0.0;
            const double gap = (prof->null_count > 0 && nullRatio < 1.0) ? 1.5 : 0.0;
            const double filledW = std::max(0.0, (track.width() - gap) * (1.0 - nullRatio));

            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_recessed);
            painter->drawRoundedRect(track, 1.75, 1.75);

            QColor fillCol = (isHovered || isSorted) ? p.accent : p.sparkline_bar;
            painter->setBrush(fillCol);
            if (filledW > 0.5) {
                painter->drawRoundedRect(
                    QRectF(track.left(), track.top(), filledW, track.height()), 1.75, 1.75);
            }
            if (prof->null_count > 0) {
                const double nullW = std::max(3.5, track.width() - filledW - gap);
                painter->setBrush(p.null_bar);
                painter->drawRoundedRect(
                    QRectF(track.right() - nullW, track.top(), nullW, track.height()), 1.75, 1.75);
            }
        } else if (vMode == VisualMode::StackedBar && !prof->bins.empty()) {
            // 7px crisp strip in 4-step monochrome-graphite tonal harmony (ZERO rainbow candy!)
            static const std::array<QColor, 4> kLightSteps = {
                QColor("#4E4B45"), QColor("#75716A"), QColor("#9E9A90"), QColor("#C6C3BB")};
            static const std::array<QColor, 4> kDarkSteps = {
                QColor("#B8B4AC"), QColor("#8F8B83"), QColor("#68655E"), QColor("#45433E")};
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
                    c.setAlphaF(0.28);
                }
                painter->setBrush(c);
                painter->drawRoundedRect(
                    QRectF(seg.left, visualRect.top() + 4.0, seg.width, 7.0), 1.5, 1.5);
            }
        } else if (!prof->bins.empty()) {
            // 16 razor-sharp Graphite-Ink bars crowned by 1.2px smooth cubic density silhouette
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->drawLine(QPointF(visualRect.left(), visualRect.bottom()),
                              QPointF(visualRect.right(), visualRect.bottom()));

            const int n = static_cast<int>(std::min<size_t>(prof->bins.size(), 16));
            int64_t maxCount = 1;
            for (int i = 0; i < n; ++i) {
                maxCount = std::max(maxCount, prof->bins[static_cast<size_t>(i)].count);
            }
            constexpr double kGap = 1.0;
            const double barW =
                std::max(1.5, (visualRect.width() - kGap * std::max(0, n - 1)) / std::max(1, n));
            const double maxH = visualRect.height() - 2.0;

            const bool usePrussian = (isHovered || isSorted);
            const bool scrubbingBin =
                isHovered && hovered_visual_band_ && (hovered_bin_ >= 0);

            std::vector<QPointF> crestPts;
            crestPts.reserve(static_cast<size_t>(n));

            painter->setPen(Qt::NoPen);
            for (int i = 0; i < n; ++i) {
                const int64_t cnt = prof->bins[static_cast<size_t>(i)].count;
                const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCount);
                const double h = (cnt > 0) ? std::max(2.0, ratio * maxH) : 1.0;
                const double x = visualRect.left() + static_cast<double>(i) * (barW + kGap);
                const double y = visualRect.bottom() - 0.5 - h;

                crestPts.emplace_back(
                    x + barW * 0.5,
                    std::clamp(y - 0.5, visualRect.top() + 0.8, visualRect.bottom() - 1.0));

                const bool isBarHover = scrubbingBin && (i == hovered_bin_);
                QColor barCol;
                if (cnt == 0) {
                    barCol = p.border_hairline;
                } else if (scrubbingBin) {
                    barCol = p.accent;
                    if (!isBarHover) {
                        barCol.setAlphaF(0.28);
                    }
                } else {
                    barCol = usePrussian ? p.accent : p.sparkline_bar;
                }
                painter->setBrush(barCol);
                painter->drawRoundedRect(QRectF(x, y, barW, h), 1.0, 1.0);
            }

            // 1.2px smooth cubic density silhouette crowning the histogram
            if (n >= 3) {
                QPainterPath curve;
                curve.moveTo(crestPts.front());
                const double yMin = visualRect.top() + 0.8;
                const double yMax = visualRect.bottom() - 0.8;
                for (int i = 0; i + 1 < n; ++i) {
                    const QPointF& p0 = crestPts[static_cast<size_t>(std::max(0, i - 1))];
                    const QPointF& p1 = crestPts[static_cast<size_t>(i)];
                    const QPointF& p2 = crestPts[static_cast<size_t>(i + 1)];
                    const QPointF& p3 = crestPts[static_cast<size_t>(std::min(n - 1, i + 2))];
                    const double c1x = p1.x() + (p2.x() - p0.x()) / 6.0;
                    const double c1y = std::clamp(p1.y() + (p2.y() - p0.y()) / 6.0, yMin, yMax);
                    const double c2x = p2.x() - (p3.x() - p1.x()) / 6.0;
                    const double c2y = std::clamp(p2.y() - (p3.y() - p1.y()) / 6.0, yMin, yMax);
                    curve.cubicTo(QPointF(c1x, c1y), QPointF(c2x, c2y), p2);
                }
                QColor lineCol = usePrussian ? p.accent : p.text_secondary;
                lineCol.setAlphaF(scrubbingBin ? 0.36 : (usePrussian ? 0.92 : 0.72));
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(lineCol, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->drawPath(curve);
            }
        }
    } else {
        // Subtle loading hairline before async profile arrives
        painter->setPen(Qt::NoPen);
        QColor ph = p.border_hairline;
        ph.setAlpha(isDark ? 150 : 185);
        painter->setBrush(ph);
        painter->drawRoundedRect(
            QRectF(visualRect.left(), visualRect.center().y() - 1.25, visualRect.width() * 0.65,
                   2.5),
            1.25, 1.25);
    }

    // === Row 3 (y: 41..59, 18px) — Strictly 12px text_secondary CJK-spaced Caption / Live Scrub ===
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
                                .arg(QString::fromStdString(bin.label),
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
            QString baseCaption;

            if (isUniqueKey) {
                baseCaption =
                    QStringLiteral("唯一键 · %1").arg(formatCompactCountZh(prof->distinct_count));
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
                } else {
                    baseCaption =
                        QStringLiteral("%1 值").arg(formatCompactCountZh(prof->distinct_count));
                }
            } else if (schema.category == LogicalCategory::Date ||
                       schema.category == LogicalCategory::Timestamp) {
                if (!prof->bins.empty() && !prof->bins.front().label.empty() &&
                    !prof->bins.back().label.empty()) {
                    baseCaption = QStringLiteral("%1 – %2")
                                      .arg(formatCompactSpanValue(prof->bins.front().label),
                                           formatCompactSpanValue(prof->bins.back().label));
                } else {
                    baseCaption =
                        QStringLiteral("%1 天").arg(formatCompactCountZh(prof->distinct_count));
                }
            } else if (prof->distinct_count <= 12) {
                baseCaption = QStringLiteral("%1 类").arg(prof->distinct_count);
                if (innerW >= 108 && !prof->bins.empty() && !prof->bins.front().label.empty()) {
                    const double topPct =
                        100.0 * static_cast<double>(prof->bins.front().count) /
                        static_cast<double>(std::max<int64_t>(1, prof->total_count));
                    baseCaption += QStringLiteral(" · %1 %2%")
                                       .arg(QString::fromStdString(prof->bins.front().label))
                                       .arg(std::lround(topPct));
                }
            } else {
                baseCaption =
                    QStringLiteral("%1 项").arg(formatCompactCountZh(prof->distinct_count));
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

        // Bottom 2px null track (ONLY when null_count > 0)
        if (prof->null_count > 0) {
            const double nullRatio = std::clamp(
                static_cast<double>(prof->null_count) / static_cast<double>(prof->total_count),
                0.0, 1.0);
            const double fillW = std::max(4.0, static_cast<double>(rect.width()) * nullRatio);
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.null_bar);
            painter->drawRect(QRectF(rect.left(), rect.bottom() - 2.0, fillW, 2.0));
        }
    }

    painter->restore();
}

void ProfileHeaderView::contextMenuEvent(QContextMenuEvent* event) {
    const int sec = logicalIndexAt(event->pos());
    if (sec >= 0) {
        emit sectionContextMenuRequested(sec, event->globalPos());
        event->accept();
        return;
    }
    QHeaderView::contextMenuEvent(event);
}

void ProfileHeaderView::mouseMoveEvent(QMouseEvent* event) {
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
        viewport()->update();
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
                        : QString::fromStdString(prof->column_name);
                tip = QStringLiteral("<b>%1</b><br/>总计 %2 · 唯一 %3 · 空值 %4 (%5%)")
                          .arg(dispName.toHtmlEscaped())
                          .arg(prof->total_count)
                          .arg(prof->distinct_count)
                          .arg(prof->null_count)
                          .arg(QString::number(nullPct, 'f', 1));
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
                                  .arg(QString::fromStdString(bin.min_val),
                                       QString::fromStdString(bin.max_val))
                            : QString::fromStdString(bin.label);
                    tip += QStringLiteral("<br/>当前分箱: <b>%1</b> (%2 行, %3%)")
                               .arg(binLabel.toHtmlEscaped())
                               .arg(bin.count)
                               .arg(QString::number(binPct, 'f', 1));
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
    if (hovered_section_ != -1) {
        hovered_section_ = -1;
        hovered_bin_ = -1;
        hovered_profile_zone_ = false;
        hovered_visual_band_ = false;
        viewport()->update();
    }
    unsetCursor();
    QToolTip::hideText();
    QHeaderView::leaveEvent(event);
}

} // namespace aurry::ui
