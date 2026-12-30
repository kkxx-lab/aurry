#include "ui/grid/column_profile_drawer.hpp"

#include "core/sql_utils.hpp"
#include "ui/common/fast_format.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QEnterEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <vector>

namespace aurry::ui {

namespace {

constexpr double kDistPadX = 12.0; // Shared X-axis left/right inset for Histogram + Tufte Boxplot

QString fmtStatNum(double v) {
    if (!std::isfinite(v)) return QStringLiteral("-");
    if (std::abs(v) >= 1e12 || (std::abs(v) > 0 && std::abs(v) < 1e-4)) {
        return QString::number(v, 'g', 6);
    }
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) {
        s.chop(3);
    }
    return formatNumericTextGroupedQ(s.toStdString(), true);
}

QString fmtCompactAxisNum(double v) {
    if (!std::isfinite(v)) return QStringLiteral("-");
    const double av = std::abs(v);
    auto fmtSuf = [](double x, const QString& suf) {
        QString s = QString::number(x, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + suf;
    };
    if (av >= 1e8) return fmtSuf(v / 1e8, QStringLiteral(" 亿"));
    if (av >= 1e4) return fmtSuf(v / 1e4, QStringLiteral(" 万"));
    if (av >= 1e3) return fmtSuf(v / 1e3, QStringLiteral("k"));
    return fmtStatNum(v);
}

QString fmtCompactAxisText(const std::string& raw) {
    if (auto v = parse_double_ascii(raw, true)) {
        if (std::abs(*v) >= 10000.0) {
            return fmtCompactAxisNum(*v);
        }
    }
    return utf8ToQString(raw);
}

// Uniform column-level scale formatter so all 9 quantile cells share identical unit/decimals
enum class QuantScale { RawInt, RawFixed2, Wan1, Yi1 };

struct UniformQuantFormatter {
    QuantScale scale = QuantScale::RawFixed2;

    static UniformQuantFormatter fromValues(const std::vector<double>& vals) {
        double maxAbs = 0.0;
        bool allInt = true;
        for (double v : vals) {
            if (!std::isfinite(v)) continue;
            maxAbs = std::max(maxAbs, std::abs(v));
            if (std::abs(v - std::round(v)) > 1e-4) allInt = false;
        }
        UniformQuantFormatter f;
        if (maxAbs >= 1e8) {
            f.scale = QuantScale::Yi1;
        } else if (maxAbs >= 1e5) {
            f.scale = QuantScale::Wan1;
        } else if (allInt && maxAbs >= 1.0) {
            f.scale = QuantScale::RawInt;
        } else {
            f.scale = QuantScale::RawFixed2;
        }
        return f;
    }

    [[nodiscard]] QString format(double v) const {
        if (!std::isfinite(v)) return QStringLiteral("-");
        switch (scale) {
            case QuantScale::Yi1:
                return QString::number(v / 1e8, 'f', 1) + QStringLiteral(" 亿");
            case QuantScale::Wan1:
                return QString::number(v / 1e4, 'f', 1) + QStringLiteral(" 万");
            case QuantScale::RawInt:
                return formatIntGroupedQ(std::llround(v), true);
            case QuantScale::RawFixed2:
                return formatNumericTextGroupedQ(QString::number(v, 'f', 2).toStdString(), true);
        }
        return fmtStatNum(v);
    }
};

QString fmtCompactHeroCount(int64_t n) {
    if (n < 0) return QStringLiteral("-");
    if (n >= 100000000LL) {
        QString s = QString::number(static_cast<double>(n) / 100000000.0, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + QStringLiteral(" 亿");
    }
    if (n >= 100000LL) {
        const double wan = static_cast<double>(n) / 10000.0;
        if (wan >= 100.0) {
            return QString::number(std::llround(wan)) + QStringLiteral(" 万");
        }
        QString s = QString::number(wan, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + QStringLiteral(" 万");
    }
    return formatIntGroupedQ(n, true);
}

double quantileLinear(const std::vector<double>& sorted, double q) {
    if (sorted.empty()) return 0.0;
    const double idx = q * static_cast<double>(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(idx));
    const size_t hi = static_cast<size_t>(std::ceil(idx));
    const double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

bool isBlankText(std::string_view s) {
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') return false;
    }
    return true;
}

// 1. Single 4px Completeness Bar — shown ONLY when null_count > 0!
class CompletenessBarWidget : public QWidget {
public:
    CompletenessBarWidget(int64_t total, int64_t nonNull, int64_t nullCount,
                          QWidget* parent = nullptr)
        : QWidget(parent), total_(total), non_null_(nonNull), null_count_(nullCount) {
        setFixedHeight(24);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const double nonNullRatio =
            total_ > 0 ? std::clamp(static_cast<double>(non_null_) / static_cast<double>(total_),
                                    0.0, 1.0)
                       : 1.0;
        const double nullRatio = 1.0 - nonNullRatio;

        painter.setFont(tm.captionFont(12, false));
        painter.setPen(p.text_secondary);
        painter.drawText(QRectF(0, 0, width() * 0.55, 16), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("非空 %1%")
                             .arg(QString::number(nonNullRatio * 100.0, 'f', 1)));

        painter.setPen(p.null_bar);
        painter.drawText(QRectF(width() * 0.45, 0, width() * 0.55, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QStringLiteral("空值 %1%")
                             .arg(QString::number(nullRatio * 100.0, 'f', 1)));

        const QRectF track(0.0, 19.0, static_cast<double>(width()), 4.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.bg_recessed);
        painter.drawRoundedRect(track, 2.0, 2.0);

        const double gap = (null_count_ > 0 && non_null_ > 0) ? 2.0 : 0.0;
        const double validW = std::max(0.0, (track.width() - gap) * nonNullRatio);
        if (validW > 0.5) {
            painter.setBrush(p.sparkline_bar);
            painter.drawRoundedRect(QRectF(track.left(), track.top(), validW, track.height()),
                                    2.0, 2.0);
        }
        if (null_count_ > 0) {
            const double nullW = std::max(4.0, track.width() - validW - gap);
            painter.setBrush(p.null_bar);
            painter.drawRoundedRect(
                QRectF(track.right() - nullW, track.top(), nullW, track.height()), 2.0, 2.0);
        }
    }

private:
    int64_t total_ = 0;
    int64_t non_null_ = 0;
    int64_t null_count_ = 0;
};

// 2. Hairline-Separated 3-Column Typographic Stat Strip (总计 | 唯一 | 空值) + D14 ≈ Sketch Prefix
class TypographicStatStrip : public QWidget {
public:
    TypographicStatStrip(int64_t total, int64_t distinct, int64_t nullCount, bool isApprox,
                         QWidget* parent = nullptr)
        : QWidget(parent),
          total_(total),
          distinct_(distinct),
          null_count_(nullCount),
          is_approx_(isApprox) {
        setFixedHeight(54);
        const QString ap = isApprox ? QStringLiteral("≈") : QString();
        setToolTip(QStringLiteral("总计 %1 行 · 唯一值 %2%3 · 空值 %4")
                       .arg(formatIntGroupedQ(total), ap, formatIntGroupedQ(distinct),
                            formatIntGroupedQ(nullCount)));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const double w = static_cast<double>(width());
        const double h = static_cast<double>(height());
        const double colW = w / 3.0;

        drawSnappedHorizontalRule(painter, 0.0, w, 0.0, p.border_hairline, 1.0);
        drawSnappedHorizontalRule(painter, 0.0, w, h - 1.0, p.border_hairline, 1.0);
        drawSnappedVerticalRule(painter, colW, 8.0, h - 8.0, p.border_hairline, 1.0);
        drawSnappedVerticalRule(painter, colW * 2.0, 8.0, h - 8.0, p.border_hairline, 1.0);

        struct ColSpec {
            QString value;
            QString caption;
            QColor color;
        };
        const QString distStr =
            (is_approx_ ? QStringLiteral("≈") : QString()) + fmtCompactHeroCount(distinct_);
        const std::array<ColSpec, 3> specs = {{
            {fmtCompactHeroCount(total_), QStringLiteral("总计"), p.text_primary},
            {distStr, QStringLiteral("唯一"), p.text_primary},
            {fmtCompactHeroCount(null_count_), QStringLiteral("空值"),
             null_count_ > 0 ? p.semantic_changed : p.text_primary},
        }};

        const QFont capFont = tm.captionFont(12, false);
        for (int i = 0; i < 3; ++i) {
            const double left = colW * static_cast<double>(i);
            const double maxTextW = std::max(24.0, colW - 8.0);

            double sz = 19.0;
            QFont valFont = tm.monoFont(sz, true);
            while (sz > 13.0 &&
                   QFontMetrics(valFont).horizontalAdvance(specs[static_cast<size_t>(i)].value) >
                       maxTextW) {
                sz -= 1.0;
                valFont = tm.monoFont(sz, true);
            }

            painter.setFont(valFont);
            painter.setPen(specs[static_cast<size_t>(i)].color);
            painter.drawText(QRectF(left + 4.0, 4.0, colW - 8.0, 28.0), Qt::AlignCenter,
                             specs[static_cast<size_t>(i)].value);

            painter.setFont(capFont);
            painter.setPen(p.text_muted);
            painter.drawText(QRectF(left + 4.0, 32.0, colW - 8.0, 18.0), Qt::AlignCenter,
                             specs[static_cast<size_t>(i)].caption);
        }
    }

private:
    int64_t total_ = 0;
    int64_t distinct_ = 0;
    int64_t null_count_ = 0;
    bool is_approx_ = false;
};

// 3. Pure Flat 20-Bar Histogram (NO noisy KDE spaghetti; flush-paired with shared-X Tufte Boxplot!)
class HistogramKdeCanvas : public QWidget {
public:
    HistogramKdeCanvas(std::vector<HistogramBin> bins,
                       std::optional<double> minVal,
                       std::optional<double> maxVal,
                       std::optional<double> median,
                       std::optional<double> mean,
                       bool pairedWithBoxplot,
                       QWidget* parent = nullptr)
        : QWidget(parent),
          bins_(std::move(bins)),
          min_val_(minVal),
          max_val_(maxVal),
          median_(median),
          mean_(mean),
          paired_with_boxplot_(pairedWithBoxplot) {
        setFixedHeight(paired_with_boxplot_ ? 102 : 122);
        setMouseTracking(true);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF bounds(rect());
        if (bins_.empty()) {
            painter.setFont(tm.captionFont(12, false));
            painter.setPen(p.text_muted);
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("暂无分布直方图数据"));
            return;
        }

        const bool hasRange = min_val_.has_value() && max_val_.has_value() && (*max_val_ > *min_val_);
        const bool hasLegend = hasRange && (median_.has_value() || mean_.has_value());

        // Top hairline legend (y: 6..22)
        const QFont legendFont = tm.captionFont(12, false);
        const QFontMetrics legendFm(legendFont);
        painter.setFont(legendFont);
        painter.setPen(p.text_muted);
        painter.drawText(QRectF(kDistPadX, 6.0, 96.0, 17.0), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("值分布"));

        if (hasLegend) {
            double rx = bounds.right() - kDistPadX;
            auto drawKeyItem = [&](const QString& label, const QColor& col) {
                const int lw = legendFm.horizontalAdvance(label);
                painter.setFont(legendFont);
                painter.setPen(p.text_secondary);
                painter.drawText(QRectF(rx - lw - 1.0, 6.0, lw + 2.0, 17.0),
                                 Qt::AlignRight | Qt::AlignVCenter, label);
                rx -= (lw + 4.0);
                painter.setPen(QPen(col, 1.6, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(rx - 8.0, 14.5), QPointF(rx, 14.5));
                rx -= 16.0;
            };
            if (mean_.has_value()) {
                drawKeyItem(QStringLiteral("均值"), p.semantic_removed);
            }
            if (median_.has_value()) {
                drawKeyItem(QStringLiteral("中位"), p.accent);
            }
        }

        const double bottomReserve = paired_with_boxplot_ ? 6.0 : 25.0;
        const QRectF plot(bounds.left() + kDistPadX, bounds.top() + 26.0,
                          std::max(20.0, bounds.width() - kDistPadX * 2.0),
                          std::max(24.0, bounds.height() - 26.0 - bottomReserve));

        int64_t maxCnt = 1;
        for (const auto& b : bins_) maxCnt = std::max(maxCnt, b.count);

        // Whisper horizontal reference hairline + crisp baseline
        painter.setPen(QPen(p.grid_line, 1.0, Qt::DashLine));
        painter.drawLine(QPointF(plot.left(), plot.center().y()),
                         QPointF(plot.right(), plot.center().y()));
        drawSnappedHorizontalRule(painter, plot.left(), plot.right(), plot.bottom(),
                                  p.border_hairline, 1.0);

        const int n = static_cast<int>(bins_.size());
        const double gap = (n > 14) ? 1.5 : 2.0;
        const double barW =
            std::max(2.0, (plot.width() - gap * std::max(0, n - 1)) / std::max(1, n));

        // Pure flat bars (sparkline_bar at rest -> Cobalt-Iris on hover, peers dimmed to 0.26)
        painter.setPen(Qt::NoPen);
        for (int i = 0; i < n; ++i) {
            const int64_t cnt = bins_[static_cast<size_t>(i)].count;
            const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCnt);
            const double h = (cnt > 0) ? std::max(2.5, ratio * (plot.height() - 4.0)) : 1.0;
            const double x = plot.left() + i * (barW + gap);
            const double y = plot.bottom() - h;

            QColor barCol;
            if (cnt == 0) {
                barCol = p.grid_line;
            } else if (hovered_ >= 0) {
                barCol = (i == hovered_) ? p.accent : p.sparkline_bar;
                if (i != hovered_) barCol.setAlphaF(0.26);
            } else {
                barCol = p.sparkline_bar;
                barCol.setAlphaF(isDark ? 0.78 : 0.74);
            }
            const double rad = std::min(1.5, std::min(barW * 0.45, h * 0.45));
            QPainterPath bp;
            bp.moveTo(x, y + h);
            bp.lineTo(x, y + rad);
            bp.quadTo(x, y, x + rad, y);
            bp.lineTo(x + barW - rad, y);
            bp.quadTo(x + barW, y, x + barW, y + rad);
            bp.lineTo(x + barW, y + h);
            bp.closeSubpath();
            painter.setBrush(barCol);
            painter.drawPath(bp);
        }

        // Exact pixel-aligned vertical Median & Mean hairline ticks (aligned to Tufte Boxplot below!)
        if (hasRange) {
            const double span = *max_val_ - *min_val_;
            auto xOf = [&](double v) {
                return plot.left() + std::clamp((v - *min_val_) / span, 0.0, 1.0) * plot.width();
            };
            auto drawRefRule = [&](double v, const QColor& col) {
                const double rx = xOf(v);
                QPen rulePen(col, 1.2, Qt::DashLine, Qt::FlatCap);
                rulePen.setDashPattern({3.0, 2.5});
                painter.setPen(rulePen);
                painter.drawLine(QPointF(rx, plot.top()), QPointF(rx, plot.bottom()));
            };
            if (median_.has_value()) drawRefRule(*median_, p.accent);
            if (mean_.has_value()) drawRefRule(*mean_, p.semantic_removed);
        }

        // Standalone bottom axis endpoints ONLY when no boxplot follows below
        if (!paired_with_boxplot_) {
            const QFont axisFont = tm.monoFont(11.5, false);
            const QFontMetrics axisFm(axisFont);
            painter.setFont(axisFont);
            painter.setPen(p.text_muted);

            const auto& first = bins_.front();
            const auto& last = bins_.back();
            const QString leftLbl =
                fmtCompactAxisText(first.min_val.empty() ? first.label : first.min_val);
            const QString rightLbl =
                fmtCompactAxisText(last.max_val.empty() ? last.label : last.max_val);

            const int availHalf = std::max(24, static_cast<int>((plot.width() - 10.0) * 0.5));
            const QRectF leftRect(plot.left(), plot.bottom() + 3.0, availHalf, 19.0);
            const QRectF rightRect(plot.right() - availHalf, plot.bottom() + 3.0, availHalf, 19.0);
            painter.drawText(leftRect, Qt::AlignLeft | Qt::AlignVCenter,
                             axisFm.elidedText(leftLbl, Qt::ElideRight, availHalf));
            painter.drawText(rightRect, Qt::AlignRight | Qt::AlignVCenter,
                             axisFm.elidedText(rightLbl, Qt::ElideLeft, availHalf));
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (bins_.empty()) return;
        const double bottomReserve = paired_with_boxplot_ ? 6.0 : 25.0;
        const QRectF plot = QRectF(rect()).adjusted(kDistPadX, 26.0, -kDistPadX, -bottomReserve);
        int nextHover = -1;
        if (plot.contains(event->position())) {
            const double rel = (event->position().x() - plot.left()) / std::max(1.0, plot.width());
            nextHover = std::clamp(static_cast<int>(rel * static_cast<double>(bins_.size())),
                                   0, static_cast<int>(bins_.size()) - 1);
        }
        if (nextHover != hovered_) {
            hovered_ = nextHover;
            update();
            if (hovered_ >= 0) {
                const auto& b = bins_[static_cast<size_t>(hovered_)];
                const QString range = b.label.empty()
                                          ? QStringLiteral("%1 ~ %2")
                                                .arg(utf8ToQString(b.min_val),
                                                     utf8ToQString(b.max_val))
                                          : utf8ToQString(b.label);
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QStringLiteral("%1\n数量: %2 行")
                                       .arg(range, formatIntGroupedQ(b.count)),
                                   this);
            } else {
                QToolTip::hideText();
            }
        }
    }

    void leaveEvent(QEvent*) override {
        if (hovered_ != -1) {
            hovered_ = -1;
            update();
        }
        QToolTip::hideText();
    }

private:
    std::vector<HistogramBin> bins_;
    std::optional<double> min_val_;
    std::optional<double> max_val_;
    std::optional<double> median_;
    std::optional<double> mean_;
    bool paired_with_boxplot_ = false;
    int hovered_ = -1;
};

// 4. Integrated 48px Tufte Mini-Boxplot — shares EXACT X-axis scale with Histogram above!
class TufteMiniBoxplotWidget : public QWidget {
public:
    TufteMiniBoxplotWidget(double minV, std::optional<double> p05, double q1, double med,
                           double q3, std::optional<double> p95, double maxV,
                           std::optional<double> mean, bool integratedInCard,
                           QWidget* parent = nullptr)
        : QWidget(parent),
          min_(minV),
          p05_(p05),
          q1_(q1),
          med_(med),
          q3_(q3),
          p95_(p95),
          max_(maxV),
          mean_(mean),
          integrated_(integratedInCard) {
        setFixedHeight(48);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        if (!integrated_) {
            const QRectF bounds = snapStrokeRect(QRectF(rect()), painterDpr(painter), 1.0);
            painter.setPen(QPen(p.border_hairline, 1.0));
            painter.setBrush(p.bg_surface);
            painter.drawRoundedRect(bounds, 8.0, 8.0);
        }

        const double w = std::max(24.0, static_cast<double>(width()) - kDistPadX * 2.0);
        const double span = std::max(1e-12, max_ - min_);
        auto xOf = [&](double v) {
            return kDistPadX + std::clamp((v - min_) / span, 0.0, 1.0) * w;
        };

        const double cy = 14.0;
        const double iqr = std::max(0.0, q3_ - q1_);
        const double loWhisker = (iqr > 1e-12) ? std::max(min_, q1_ - 1.5 * iqr) : min_;
        const double hiWhisker = (iqr > 1e-12) ? std::min(max_, q3_ + 1.5 * iqr) : max_;

        const double xLoW = xOf(loWhisker);
        const double xQ1 = xOf(q1_);
        const double xMed = xOf(med_);
        const double xQ3 = xOf(q3_);
        const double xHiW = xOf(hiWhisker);

        // Whiskers + vertical end caps
        painter.setPen(QPen(p.text_muted, 1.25, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(xLoW, cy), QPointF(xQ1, cy));
        painter.drawLine(QPointF(xQ3, cy), QPointF(xHiW, cy));
        painter.drawLine(QPointF(xLoW, cy - 4.5), QPointF(xLoW, cy + 4.5));
        painter.drawLine(QPointF(xHiW, cy - 4.5), QPointF(xHiW, cy + 4.5));

        // Hollow outlier dots outside Tukey fences
        auto drawOutlier = [&](double v) {
            const double ox = xOf(v);
            painter.setPen(QPen(p.text_secondary, 1.2));
            painter.setBrush(p.bg_surface);
            painter.drawEllipse(QPointF(ox, cy), 2.6, 2.6);
        };
        if (min_ < loWhisker - 1e-9) drawOutlier(min_);
        if (p05_.has_value() && *p05_ < loWhisker - 1e-9 && *p05_ > min_ + 1e-9) drawOutlier(*p05_);
        if (p95_.has_value() && *p95_ > hiWhisker + 1e-9 && *p95_ < max_ - 1e-9) drawOutlier(*p95_);
        if (max_ > hiWhisker + 1e-9) drawOutlier(max_);

        // Cobalt-Iris IQR box (20% tint)
        const double boxW = std::max(4.0, xQ3 - xQ1);
        QColor fill = p.accent;
        fill.setAlpha(isDark ? 64 : 44);
        painter.setPen(QPen(p.accent, 1.3));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(xQ1, cy - 6.5, boxW, 13.0), 2.0, 2.0);

        // 2px crisp Median bar
        painter.setPen(QPen(p.accent, 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(xMed, cy - 6.0), QPointF(xMed, cy + 6.0));

        // 3.8px Coral-Crimson Mean diamond ◆
        if (mean_.has_value()) {
            const double xMean = xOf(*mean_);
            QPainterPath d;
            constexpr double r = 3.8;
            d.moveTo(xMean, cy - r);
            d.lineTo(xMean + r, cy);
            d.lineTo(xMean, cy + r);
            d.lineTo(xMean - r, cy);
            d.closeSubpath();
            painter.setPen(QPen(p.bg_surface, 1.0));
            painter.setBrush(p.semantic_removed);
            painter.drawPath(d);
        }

        // Single shared unclipped bottom mono axis (Min / optional Median / Max)
        const QFont tickFont = tm.monoFont(11.5, false);
        const QFontMetrics fm(tickFont);
        painter.setFont(tickFont);
        painter.setPen(p.text_muted);

        const QString minStr = fmtCompactAxisNum(min_);
        const QString medStr = QStringLiteral("中位 ") + fmtCompactAxisNum(med_);
        const QString maxStr = fmtCompactAxisNum(max_);

        const int minW = fm.horizontalAdvance(minStr);
        const int medW = fm.horizontalAdvance(medStr);
        const int maxW = fm.horizontalAdvance(maxStr);
        const int halfAvail = std::max(24, static_cast<int>((w - 8.0) * 0.5));

        painter.drawText(QRectF(kDistPadX, 26.0, halfAvail, 18.0), Qt::AlignLeft | Qt::AlignVCenter,
                         fm.elidedText(minStr, Qt::ElideRight, halfAvail));
        painter.drawText(QRectF(kDistPadX + w - halfAvail, 26.0, halfAvail, 18.0),
                         Qt::AlignRight | Qt::AlignVCenter,
                         fm.elidedText(maxStr, Qt::ElideLeft, halfAvail));

        const double medLeft = kDistPadX + (w - medW) * 0.5;
        if (minW + 10.0 < medLeft - kDistPadX && (medLeft + medW + 10.0) < (kDistPadX + w - maxW)) {
            painter.setPen(p.text_secondary);
            painter.drawText(QRectF(medLeft - 2.0, 26.0, medW + 4.0, 18.0), Qt::AlignCenter,
                             medStr);
        }
    }

private:
    double min_ = 0.0;
    std::optional<double> p05_;
    double q1_ = 0.0;
    double med_ = 0.0;
    double q3_ = 0.0;
    std::optional<double> p95_;
    double max_ = 0.0;
    std::optional<double> mean_;
    bool integrated_ = true;
};

// 5. Clickable Top-K Horizontal Proportion Bar Row (ZERO hover left colored stripe!)
class TopValueBarRow : public QWidget {
public:
    TopValueBarRow(const TopValueEntry& entry,
                   std::function<void()> onInclude,
                   std::function<void()> onExclude,
                   QWidget* parent = nullptr)
        : QWidget(parent),
          entry_(entry),
          on_include_(std::move(onInclude)),
          on_exclude_(std::move(onExclude)) {
        setFixedHeight(28);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("左键点击: 按此值筛选 (=)\n点击右侧 ≠: 排除此值 (≠)"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF r = snapStrokeRect(QRectF(rect()).adjusted(0.0, 1.0, 0.0, -1.0),
                                        painterDpr(painter), 1.0);
        painter.setPen(hovered_ ? QPen(p.border_control, 1.0) : QPen(p.border_hairline, 1.0));
        painter.setBrush(hovered_ ? p.bg_hover : p.bg_surface);
        painter.drawRoundedRect(r, 6.0, 6.0);

        // Clean proportion bar (neutral at rest -> accent_subtle on hover; ZERO 2px left stripe!)
        const double ratio = std::clamp(entry_.ratio, 0.0, 1.0);
        const double barW = std::max(2.0, (r.width() - 26.0) * ratio);
        QColor fill = hovered_ ? p.accent_subtle : p.data_bar_neutral;
        if (!hovered_) {
            fill.setAlphaF(isDark ? 0.55 : 0.45);
        } else {
            fill.setAlpha(isDark ? 210 : 235);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(r.left() + 1.0, r.top() + 1.0, barW, r.height() - 2.0),
                                5.0, 5.0);

        // Right ≠ exclude target
        exclude_rect_ = QRectF(r.right() - 22.0, r.top() + 3.0, 18.0, r.height() - 6.0);
        if (hover_exclude_) {
            painter.setBrush(p.semantic_removed_bg);
            painter.drawRoundedRect(exclude_rect_, 4.0, 4.0);
        }
        painter.setPen(hover_exclude_ ? p.semantic_removed : p.text_muted);
        painter.setFont(tm.uiFont(12, true));
        painter.drawText(exclude_rect_, Qt::AlignCenter, QStringLiteral("≠"));

        const QString statText =
            QStringLiteral("%1 (%2%)")
                .arg(fmtCompactHeroCount(entry_.count))
                .arg(QString::number(entry_.ratio * 100.0, 'f', 1));
        const QFont monoF = tm.monoFont(12.0, false);
        painter.setFont(monoF);
        const QFontMetrics monoFm(monoF);
        const int statW = monoFm.horizontalAdvance(statText) + 6;
        const QRectF statRect(exclude_rect_.left() - statW - 4.0, r.top(), statW, r.height());
        painter.setPen(hovered_ ? p.text_primary : p.text_secondary);
        painter.drawText(statRect, Qt::AlignRight | Qt::AlignVCenter, statText);

        const QRectF labelRect(r.left() + 9.0, r.top(),
                               std::max(10.0, statRect.left() - r.left() - 13.0), r.height());
        if (entry_.is_null) {
            painter.setFont(tm.monoFont(11.0, false));
            painter.setPen(p.text_muted);
            painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("NULL"));
        } else {
            const QFont uiF = tm.uiFont(12, false);
            painter.setFont(uiF);
            painter.setPen(p.text_primary);
            const QFontMetrics uiFm(uiF);
            const QString raw = utf8ToQString(entry_.value_text);
            painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter,
                             uiFm.elidedText(raw, Qt::ElideRight,
                                             static_cast<int>(labelRect.width())));
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const bool nextEx = exclude_rect_.contains(event->position());
        if (!hovered_ || nextEx != hover_exclude_) {
            hovered_ = true;
            hover_exclude_ = nextEx;
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        hovered_ = false;
        hover_exclude_ = false;
        update();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::RightButton) {
            if (on_exclude_) on_exclude_();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            if (exclude_rect_.contains(event->position())) {
                if (on_exclude_) on_exclude_();
            } else {
                if (on_include_) on_include_();
            }
        }
    }

private:
    TopValueEntry entry_;
    std::function<void()> on_include_;
    std::function<void()> on_exclude_;
    QRectF exclude_rect_;
    bool hovered_ = false;
    bool hover_exclude_ = false;
};

// 6. Clickable Extreme Value Row for 100% Unique Continuous Numeric Columns (Top-3 Highest / Lowest)
class ExtremeValueRow : public QWidget {
public:
    ExtremeValueRow(const QString& badge, const QString& valText, bool isHigh,
                    std::function<void()> onFilter, QWidget* parent = nullptr)
        : QWidget(parent),
          badge_(badge),
          val_text_(valText),
          is_high_(isHigh),
          on_filter_(std::move(onFilter)) {
        setFixedHeight(26);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("点击按此极值筛选"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF r = snapStrokeRect(QRectF(rect()).adjusted(0.0, 1.0, 0.0, -1.0),
                                        painterDpr(painter), 1.0);
        painter.setPen(hovered_ ? QPen(p.border_control, 1.0) : QPen(p.border_hairline, 1.0));
        painter.setBrush(hovered_ ? p.bg_hover : p.bg_surface);
        painter.drawRoundedRect(r, 6.0, 6.0);

        painter.setFont(tm.captionFont(11, true));
        painter.setPen(is_high_ ? p.accent : p.text_muted);
        painter.drawText(QRectF(r.left() + 9.0, r.top(), 68.0, r.height()),
                         Qt::AlignLeft | Qt::AlignVCenter, badge_);

        painter.setFont(tm.monoFont(12.5, hovered_));
        painter.setPen(p.text_primary);
        painter.drawText(QRectF(r.left() + 78.0, r.top(), std::max(20.0, r.width() - 88.0),
                                r.height()),
                         Qt::AlignRight | Qt::AlignVCenter, val_text_);
    }

    void enterEvent(QEnterEvent*) override {
        hovered_ = true;
        update();
    }
    void leaveEvent(QEvent*) override {
        hovered_ = false;
        update();
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && on_filter_) {
            on_filter_();
        }
    }

private:
    QString badge_;
    QString val_text_;
    bool is_high_ = true;
    std::function<void()> on_filter_;
    bool hovered_ = false;
};

ColumnFullProfile computeLocalFullProfileWithBins(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx,
    int topN,
    int histBins) {
    ColumnFullProfile prof;
    prof.column_name = schema.name;
    prof.duckdb_type = schema.duckdb_type;
    prof.category = schema.category;
    prof.total_count = static_cast<int64_t>(rows.size());

    StringMap<int64_t> freq;
    std::vector<double> nums;
    const bool treatNumeric = is_numeric_category(schema.category) && !schema.is_code_like;
    if (treatNumeric) nums.reserve(rows.size());
    bool hasMinMaxStr = false;
    std::string minStr, maxStr;

    for (const auto& row : rows) {
        if (colIdx < 0 || static_cast<size_t>(colIdx) >= row.size()) {
            ++prof.null_count;
            continue;
        }
        const auto& cell = row[static_cast<size_t>(colIdx)];
        if (cell.is_null) {
            ++prof.null_count;
            continue;
        }
        ++prof.non_null_count;
        ++freq[cell.text];

        if (isBlankText(cell.text)) {
            ++prof.blank_count;
        }

        if (treatNumeric) {
            std::optional<double> v = cell.numeric_hint;
            if (!v.has_value()) v = parse_double_ascii(cell.text, true);
            if (v.has_value()) {
                nums.push_back(*v);
                if (*v == 0.0) ++prof.zero_count;
                if (*v < 0.0) ++prof.negative_count;
            }
        } else {
            if (!hasMinMaxStr) {
                minStr = maxStr = cell.text;
                hasMinMaxStr = true;
            } else {
                if (cell.text < minStr) minStr = cell.text;
                if (cell.text > maxStr) maxStr = cell.text;
            }
        }
    }

    prof.distinct_count = static_cast<int64_t>(freq.size());

    if (treatNumeric && !nums.empty()) {
        std::sort(nums.begin(), nums.end());
        double sum = 0.0;
        for (double v : nums) sum += v;
        const double mean = sum / static_cast<double>(nums.size());
        double varSum = 0.0;
        for (double v : nums) {
            const double d = v - mean;
            varSum += d * d;
        }
        const double stddev = std::sqrt(varSum / static_cast<double>(nums.size()));

        prof.min_text = fmtStatNum(nums.front()).toStdString();
        prof.max_text = fmtStatNum(nums.back()).toStdString();
        prof.mean = mean;
        prof.stddev = stddev;
        prof.p05 = quantileLinear(nums, 0.05);
        prof.p25 = quantileLinear(nums, 0.25);
        prof.median = quantileLinear(nums, 0.50);
        prof.p75 = quantileLinear(nums, 0.75);
        prof.p95 = quantileLinear(nums, 0.95);

        const int kBins = std::max(1, histBins);
        const double lo = nums.front();
        const double hi = nums.back();
        if (hi > lo) {
            prof.histogram.resize(static_cast<size_t>(kBins));
            const double step = (hi - lo) / static_cast<double>(kBins);
            for (int i = 0; i < kBins; ++i) {
                const double bMin = lo + i * step;
                const double bMax = (i == kBins - 1) ? hi : (lo + (i + 1) * step);
                prof.histogram[static_cast<size_t>(i)].min_val = fmtStatNum(bMin).toStdString();
                prof.histogram[static_cast<size_t>(i)].max_val = fmtStatNum(bMax).toStdString();
            }
            for (double v : nums) {
                int idx = static_cast<int>((v - lo) / step);
                idx = std::clamp(idx, 0, kBins - 1);
                ++prof.histogram[static_cast<size_t>(idx)].count;
            }
        } else {
            HistogramBin single;
            single.label = prof.min_text;
            single.min_val = prof.min_text;
            single.max_val = prof.max_text;
            single.count = static_cast<int64_t>(nums.size());
            prof.histogram.push_back(std::move(single));
        }
    } else if (hasMinMaxStr) {
        prof.min_text = minStr;
        prof.max_text = maxStr;
    }

    std::vector<std::pair<std::string, int64_t>> sortedFreq(freq.begin(), freq.end());
    std::sort(sortedFreq.begin(), sortedFreq.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });

    const double denom = static_cast<double>(std::max<int64_t>(1, prof.total_count));
    if (treatNumeric && prof.non_null_count > 6 && prof.distinct_count >= prof.non_null_count &&
        nums.size() >= 6) {
        for (int k = 0; k < 3; ++k) {
            TopValueEntry tv;
            tv.value_text = QString::number(nums[nums.size() - 1 - static_cast<size_t>(k)], 'g', 15)
                                .toStdString();
            tv.is_null = false;
            tv.count = 1;
            tv.ratio = 1.0 / denom;
            prof.top_values.push_back(std::move(tv));
        }
        for (int k = 0; k < 3; ++k) {
            TopValueEntry tv;
            tv.value_text = QString::number(nums[static_cast<size_t>(k)], 'g', 15).toStdString();
            tv.is_null = false;
            tv.count = 1;
            tv.ratio = 1.0 / denom;
            prof.top_values.push_back(std::move(tv));
        }
        if (prof.null_count > 0) {
            TopValueEntry nullEntry;
            nullEntry.is_null = true;
            nullEntry.count = prof.null_count;
            nullEntry.ratio = static_cast<double>(prof.null_count) / denom;
            prof.top_values.push_back(std::move(nullEntry));
        }
    } else {
        const int limit = std::min<int>(topN, static_cast<int>(sortedFreq.size()));
        for (int i = 0; i < limit; ++i) {
            TopValueEntry tv;
            tv.value_text = sortedFreq[static_cast<size_t>(i)].first;
            tv.is_null = false;
            tv.count = sortedFreq[static_cast<size_t>(i)].second;
            tv.ratio = static_cast<double>(tv.count) / denom;
            prof.top_values.push_back(std::move(tv));
        }
        if (prof.null_count > 0 && static_cast<int>(prof.top_values.size()) < topN) {
            TopValueEntry nullEntry;
            nullEntry.is_null = true;
            nullEntry.count = prof.null_count;
            nullEntry.ratio = static_cast<double>(prof.null_count) / denom;
            prof.top_values.push_back(std::move(nullEntry));
            std::sort(prof.top_values.begin(), prof.top_values.end(),
                      [](const auto& a, const auto& b) { return a.count > b.count; });
        }
    }

    if (prof.histogram.empty() && !prof.top_values.empty()) {
        for (const auto& tv : prof.top_values) {
            if (tv.is_null) continue;
            HistogramBin b;
            b.label = tv.value_text;
            b.count = tv.count;
            prof.histogram.push_back(std::move(b));
            if (static_cast<int>(prof.histogram.size()) >= histBins) break;
        }
    }

    return prof;
}

} // namespace

// ============================================================================
// ColumnProfileDrawer (Aurry v5 Visual-First Precision Profile Drawer)
// ============================================================================

ColumnProfileDrawer::ColumnProfileDrawer(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(260);
    setMaximumWidth(420);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    header_frame_ = new QFrame(this);
    header_frame_->setObjectName(QStringLiteral("drawerHeader"));
    header_layout_ = new QHBoxLayout(header_frame_);
    header_layout_->setContentsMargins(12, 10, 8, 10);
    header_layout_->setSpacing(8);

    auto* titleCol = new QVBoxLayout();
    titleCol->setContentsMargins(0, 0, 0, 0);
    titleCol->setSpacing(2);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(6);

    title_label_ = new QLabel(QStringLiteral("列详细画像"), header_frame_);
    title_label_->setFont(ThemeManager::instance().uiFont(14, QFont::DemiBold));
    titleRow->addWidget(title_label_);

    type_badge_ = new QLabel(header_frame_);
    type_badge_->setFont(ThemeManager::instance().captionFont(12, false));
    type_badge_->setObjectName(QStringLiteral("drawerTypeBadge"));
    type_badge_->hide();
    titleRow->addWidget(type_badge_);
    titleRow->addStretch(1);

    titleCol->addLayout(titleRow);

    status_label_ = new QLabel(QStringLiteral("点击表头底栏或双击列名查看画像"), header_frame_);
    status_label_->setProperty("muted", true);
    status_label_->setFont(ThemeManager::instance().captionFont(12, false));
    titleCol->addWidget(status_label_);

    header_layout_->addLayout(titleCol, 1);

    auto* closeBtn = new QPushButton(header_frame_);
    closeBtn->setObjectName(QStringLiteral("drawerCloseBtn"));
    closeBtn->setProperty("variant", QStringLiteral("ghost"));
    closeBtn->setIcon(renderIcon(IconId::Close, ThemeManager::instance().palette().text_secondary, 13));
    closeBtn->setIconSize(QSize(13, 13));
    closeBtn->setFixedSize(24, 24);
    closeBtn->setToolTip(QStringLiteral("关闭列画像"));
    connect(closeBtn, &QPushButton::clicked, this, &ColumnProfileDrawer::closeRequested);
    header_layout_->addWidget(closeBtn, 0, Qt::AlignTop);

    rootLayout->addWidget(header_frame_);

    scroll_area_ = new QScrollArea(this);
    scroll_area_->setWidgetResizable(true);
    scroll_area_->setFrameShape(QFrame::NoFrame);
    scroll_area_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    content_widget_ = new QWidget(scroll_area_);
    content_widget_->setObjectName(QStringLiteral("drawerContent"));
    content_layout_ = new QVBoxLayout(content_widget_);
    content_layout_->setContentsMargins(12, 10, 12, 14);
    content_layout_->setSpacing(8);
    content_layout_->addStretch(1);

    scroll_area_->setWidget(content_widget_);
    rootLayout->addWidget(scroll_area_, 1);

    applyThemeStyles();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyThemeStyles();
        if (has_profile_) {
            rebuildUi();
        }
    });
}

void ColumnProfileDrawer::setShowLeftBorder(bool show) {
    if (show_left_border_ == show) return;
    show_left_border_ = show;
    setMaximumWidth(show_left_border_ ? 420 : QWIDGETSIZE_MAX);
    applyThemeStyles();
}

void ColumnProfileDrawer::setHeaderFixedHeight(int heightPx) {
    const int normalized = std::max(0, heightPx);
    if (header_fixed_height_ == normalized) return;
    header_fixed_height_ = normalized;
    if (!header_frame_) return;
    if (header_fixed_height_ > 0) {
        header_frame_->setFixedHeight(header_fixed_height_);
        if (header_layout_) {
            const int vPad = (header_fixed_height_ <= 48) ? 4 : 10;
            header_layout_->setContentsMargins(12, vPad, 8, vPad);
        }
    } else {
        header_frame_->setMinimumHeight(0);
        header_frame_->setMaximumHeight(QWIDGETSIZE_MAX);
        if (header_layout_) {
            header_layout_->setContentsMargins(12, 10, 8, 10);
        }
    }
    header_frame_->updateGeometry();
}

void ColumnProfileDrawer::applyThemeStyles() {
    const auto& p = ThemeManager::instance().palette();
    const QString leftBorderRule =
        show_left_border_
            ? QStringLiteral("border-left: 1px solid %1;").arg(p.border_hairline.name())
            : QStringLiteral("border-left: none;");
    setStyleSheet(QStringLiteral(
                      "ColumnProfileDrawer { background-color: %1; %4 }"
                      "#drawerHeader { background-color: %1; border-bottom: 1px solid %2; }"
                      "QScrollArea, #drawerContent { background-color: %1; }"
                      "#drawerTypeBadge { background: transparent; color: %3; padding: 0px 2px; }")
                      .arg(p.bg_chrome.name(), p.border_hairline.name(), p.text_muted.name(),
                           leftBorderRule));
    if (auto* closeBtn = findChild<QPushButton*>(QStringLiteral("drawerCloseBtn"))) {
        closeBtn->setIcon(renderIcon(IconId::Close, p.text_secondary, 13));
        closeBtn->setVisible(show_left_border_);
    }
}

void ColumnProfileDrawer::clearContentLayout() {
    while (QLayoutItem* item = content_layout_->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        } else if (QLayout* childLay = item->layout()) {
            while (QLayoutItem* ci = childLay->takeAt(0)) {
                if (QWidget* cw = ci->widget()) {
                    cw->hide();
                    cw->setParent(nullptr);
                    cw->deleteLater();
                }
                delete ci;
            }
        }
        delete item;
    }
}

void ColumnProfileDrawer::showLoading(const QString& columnName, const QString& typeLabel) {
    current_column_ = columnName;
    current_type_ = typeLabel;
    has_profile_ = false;
    title_label_->setText(columnName);
    type_badge_->setText(typeLabel.isEmpty() ? QString() : (QStringLiteral("· ") + typeLabel));
    type_badge_->setVisible(!typeLabel.isEmpty());
    status_label_->setText(QStringLiteral("正在计算完整列画像…"));

    clearContentLayout();
    auto* msg = new QLabel(QStringLiteral("正在聚合统计完整度、分位数与高频值分布…"), content_widget_);
    msg->setFont(ThemeManager::instance().captionFont(12, false));
    msg->setWordWrap(true);
    msg->setProperty("secondary", true);
    content_layout_->addWidget(msg);
    content_layout_->addStretch(1);
}

void ColumnProfileDrawer::showError(const QString& columnName, const QString& errorMessage) {
    current_column_ = columnName;
    has_profile_ = false;
    title_label_->setText(columnName);
    status_label_->setText(QStringLiteral("画像计算失败"));

    clearContentLayout();
    auto* errLbl = new QLabel(errorMessage, content_widget_);
    errLbl->setFont(ThemeManager::instance().captionFont(12, false));
    errLbl->setWordWrap(true);
    errLbl->setStyleSheet(QStringLiteral("color: %1;")
                              .arg(ThemeManager::instance().palette().semantic_removed.name()));
    content_layout_->addWidget(errLbl);
    content_layout_->addStretch(1);
}

void ColumnProfileDrawer::setProfile(const ColumnFullProfile& profile) {
    profile_ = profile;
    has_profile_ = true;
    current_column_ = utf8ToQString(profile.column_name);
    current_type_ = profile.duckdb_type.empty()
                        ? utf8ToQString(category_label_zh(profile.category))
                        : utf8ToQString(profile.duckdb_type);
    rebuildUi();
}

void ColumnProfileDrawer::rebuildUi() {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();

    title_label_->setText(current_column_);
    type_badge_->setText(current_type_.isEmpty() ? QString() : (QStringLiteral("· ") + current_type_));
    type_badge_->setVisible(!current_type_.isEmpty());

    const double distinctPct =
        profile_.non_null_count > 0
            ? (100.0 * static_cast<double>(profile_.distinct_count) /
               static_cast<double>(profile_.non_null_count))
            : 0.0;
    QString statusStr = QStringLiteral("共 %1 行 · 唯一度 %2%")
                            .arg(formatIntGroupedQ(profile_.total_count),
                                 QString::number(distinctPct, 'f', 1));
    if (profile_.null_count == 0 && profile_.total_count > 0) {
        statusStr += QStringLiteral(" · 100% 完整");
    }
    if (profile_.is_approximate) {
        statusStr += QStringLiteral(" · 草图估算");
    }
    status_label_->setText(statusStr);

    clearContentLayout();

    auto makeSectionTitle = [&](const QString& text) {
        auto* lbl = new QLabel(text, content_widget_);
        lbl->setFont(tm.captionFont(12, true));
        lbl->setStyleSheet(QStringLiteral("color: %1;").arg(p.text_muted.name()));
        return lbl;
    };

    // 1. Suppress redundant 100% green completeness bar: show ONLY when nulls exist!
    if (profile_.null_count > 0) {
        content_layout_->addWidget(new CompletenessBarWidget(
            profile_.total_count, profile_.non_null_count, profile_.null_count, content_widget_));
    }

    // 2. Hairline-Separated 3-Column Typographic Stat Strip (总计 | 唯一 | 空值)
    auto* statStrip = new TypographicStatStrip(
        profile_.total_count, profile_.distinct_count, profile_.null_count,
        profile_.is_approximate, content_widget_);
    statStrip->setObjectName(QStringLiteral("profileStatStrip"));
    content_layout_->addWidget(statStrip);

    // 3. Concise Anomaly Row ONLY when blank/zero/negative anomalies actually exist
    if (profile_.blank_count > 0 || profile_.zero_count > 0 || profile_.negative_count > 0) {
        auto* anomalyRow = new QWidget(content_widget_);
        auto* aLay = new QHBoxLayout(anomalyRow);
        aLay->setContentsMargins(0, 0, 0, 0);
        aLay->setSpacing(10);
        auto addTag = [&](const QString& txt, const QColor& fg) {
            auto* lbl = new QLabel(txt, anomalyRow);
            lbl->setFont(tm.captionFont(12, true));
            lbl->setStyleSheet(QStringLiteral("color: %1;").arg(fg.name()));
            aLay->addWidget(lbl);
        };
        if (profile_.blank_count > 0) {
            addTag(QStringLiteral("空白 %1").arg(fmtCompactHeroCount(profile_.blank_count)),
                   p.semantic_changed);
        }
        if (profile_.zero_count > 0) {
            addTag(QStringLiteral("零值 %1").arg(fmtCompactHeroCount(profile_.zero_count)),
                   p.text_secondary);
        }
        if (profile_.negative_count > 0) {
            addTag(QStringLiteral("负值 %1").arg(fmtCompactHeroCount(profile_.negative_count)),
                   p.semantic_removed);
        }
        aLay->addStretch(1);
        content_layout_->addWidget(anomalyRow);
    }

    const auto minNum = parse_double_ascii(profile_.min_text, true);
    const auto maxNum = parse_double_ascii(profile_.max_text, true);
    const bool hasBoxplot = minNum.has_value() && maxNum.has_value() && profile_.p25.has_value() &&
                            profile_.median.has_value() && profile_.p75.has_value() &&
                            (*maxNum > *minNum);

    // 4. Unified Single-X-Axis Distribution Card (Pure 20-bar Histogram + Integrated Tufte Boxplot)
    if (!profile_.histogram.empty() || hasBoxplot) {
        auto* distCard = new QFrame(content_widget_);
        distCard->setObjectName(QStringLiteral("profileDistributionCard"));
        distCard->setStyleSheet(
            QStringLiteral("QFrame#profileDistributionCard { background-color: %1; "
                           "border: 1px solid %2; border-radius: 8px; }")
                .arg(p.bg_surface.name(), p.border_hairline.name()));
        auto* distLay = new QVBoxLayout(distCard);
        distLay->setContentsMargins(0, 0, 0, 0);
        distLay->setSpacing(0);

        if (!profile_.histogram.empty()) {
            auto* hist = new HistogramKdeCanvas(profile_.histogram, minNum, maxNum, profile_.median,
                                                profile_.mean, hasBoxplot, distCard);
            hist->setObjectName(QStringLiteral("profileHistogramKde"));
            distLay->addWidget(hist);
        }
        if (hasBoxplot) {
            auto* box = new TufteMiniBoxplotWidget(
                *minNum, profile_.p05, *profile_.p25, *profile_.median, *profile_.p75,
                profile_.p95, *maxNum, profile_.mean, true, distCard);
            box->setObjectName(QStringLiteral("profileMiniBoxplot"));
            distLay->addWidget(box);
        }
        content_layout_->addWidget(distCard);
    }

    // 5. Compact 2-Column Quantile Grid with Uniform Column-Level Decimal Precision + D14 ≈
    std::vector<double> numericQuants;
    if (minNum) numericQuants.push_back(*minNum);
    if (maxNum) numericQuants.push_back(*maxNum);
    if (profile_.p05) numericQuants.push_back(*profile_.p05);
    if (profile_.p25) numericQuants.push_back(*profile_.p25);
    if (profile_.median) numericQuants.push_back(*profile_.median);
    if (profile_.mean) numericQuants.push_back(*profile_.mean);
    if (profile_.p75) numericQuants.push_back(*profile_.p75);
    if (profile_.p95) numericQuants.push_back(*profile_.p95);
    if (profile_.stddev) numericQuants.push_back(*profile_.stddev);
    const UniformQuantFormatter qFmt = UniformQuantFormatter::fromValues(numericQuants);
    const QString ap = profile_.is_approximate ? QStringLiteral("≈") : QString();

    std::vector<std::pair<QString, QString>> quantItems;
    if (!profile_.min_text.empty()) {
        quantItems.emplace_back(QStringLiteral("最小"),
                                minNum ? qFmt.format(*minNum)
                                       : fmtCompactAxisText(profile_.min_text));
    }
    if (!profile_.max_text.empty()) {
        quantItems.emplace_back(QStringLiteral("最大"),
                                maxNum ? qFmt.format(*maxNum)
                                       : fmtCompactAxisText(profile_.max_text));
    }
    if (profile_.p25.has_value()) {
        quantItems.emplace_back(QStringLiteral("P25"), ap + qFmt.format(*profile_.p25));
    }
    if (profile_.p75.has_value()) {
        quantItems.emplace_back(QStringLiteral("P75"), ap + qFmt.format(*profile_.p75));
    }
    if (profile_.median.has_value()) {
        quantItems.emplace_back(QStringLiteral("中位数"), ap + qFmt.format(*profile_.median));
    }
    if (profile_.mean.has_value()) {
        quantItems.emplace_back(QStringLiteral("均值"), qFmt.format(*profile_.mean));
    }
    if (profile_.p05.has_value()) {
        quantItems.emplace_back(QStringLiteral("P05"), ap + qFmt.format(*profile_.p05));
    }
    if (profile_.p95.has_value()) {
        quantItems.emplace_back(QStringLiteral("P95"), ap + qFmt.format(*profile_.p95));
    }
    if (profile_.stddev.has_value()) {
        quantItems.emplace_back(QStringLiteral("标准差"), qFmt.format(*profile_.stddev));
    }

    if (!quantItems.empty()) {
        content_layout_->addWidget(makeSectionTitle(QStringLiteral("分位数与极值")));
        auto* quantFrame = new QFrame(content_widget_);
        quantFrame->setObjectName(QStringLiteral("profileQuantileGrid"));
        quantFrame->setStyleSheet(
            QStringLiteral("QFrame#profileQuantileGrid { background-color: %1; "
                           "border: 1px solid %2; border-radius: 8px; }")
                .arg(p.bg_surface.name(), p.border_hairline.name()));
        auto* qGrid = new QGridLayout(quantFrame);
        qGrid->setContentsMargins(0, 0, 0, 0);
        qGrid->setSpacing(0);

        const int totalRows = static_cast<int>((quantItems.size() + 1) / 2);
        for (size_t idx = 0; idx < quantItems.size(); ++idx) {
            const int r = static_cast<int>(idx / 2);
            const int c = static_cast<int>(idx % 2);
            auto* cell = new QFrame(quantFrame);
            QString cellCss = QStringLiteral("QFrame { border: none;");
            if (r + 1 < totalRows) {
                cellCss += QStringLiteral(" border-bottom: 1px solid %1;").arg(p.grid_line.name());
            }
            if (c == 0) {
                cellCss += QStringLiteral(" border-right: 1px solid %1;").arg(p.grid_line.name());
            }
            cellCss += QStringLiteral(" }");
            cell->setStyleSheet(cellCss);

            auto* cLay = new QHBoxLayout(cell);
            cLay->setContentsMargins(8, 5, 8, 5);
            cLay->setSpacing(4);

            auto* kl = new QLabel(quantItems[idx].first, cell);
            kl->setFont(tm.captionFont(12, false));
            kl->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_muted.name()));

            auto* vl = new QLabel(quantItems[idx].second, cell);
            vl->setFont(tm.monoFont(12.5, false));
            vl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            vl->setStyleSheet(
                QStringLiteral("color: %1; border: none;").arg(p.text_primary.name()));
            vl->setTextInteractionFlags(Qt::TextSelectableByMouse);

            cLay->addWidget(kl);
            cLay->addStretch(1);
            cLay->addWidget(vl);
            qGrid->addWidget(cell, r, c);
        }
        qGrid->setColumnStretch(0, 1);
        qGrid->setColumnStretch(1, 1);
        content_layout_->addWidget(quantFrame);
    }

    // 6. Smart Top-K Section: 100% Unique Continuous Numeric -> Top-3 Extremes; otherwise Top-K Bars
    const bool isUniqueContinuousNumeric =
        is_numeric_category(profile_.category) && profile_.non_null_count >= 10 &&
        profile_.distinct_count >= profile_.non_null_count;

    if (isUniqueContinuousNumeric) {
        auto* extHeader = new QHBoxLayout();
        extHeader->setContentsMargins(0, 2, 0, 0);
        extHeader->addWidget(makeSectionTitle(QStringLiteral("唯一连续列 · 极值速览")));
        extHeader->addStretch(1);
        content_layout_->addLayout(extHeader);

        // Extract Top-3 Highest & Top-3 Lowest from numeric top_values when available, else quantile anchors
        std::vector<std::pair<double, std::string>> numericSamples;
        for (const auto& tv : profile_.top_values) {
            if (tv.is_null) continue;
            if (auto v = parse_double_ascii(tv.value_text, true)) {
                numericSamples.emplace_back(*v, tv.value_text);
            }
        }
        std::sort(numericSamples.begin(), numericSamples.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        const QString colName = current_column_;
        if (numericSamples.size() >= 6) {
            auto fmtExtreme = [&](double v) {
                return (qFmt.scale == QuantScale::RawFixed2) ? qFmt.format(v) : fmtStatNum(v);
            };
            // Top-3 Highest
            for (int k = 0; k < 3; ++k) {
                const auto& item = numericSamples[numericSamples.size() - 1 - static_cast<size_t>(k)];
                const QString rawVal = utf8ToQString(item.second);
                auto* row = new ExtremeValueRow(
                    QStringLiteral("最高 #%1").arg(k + 1), fmtExtreme(item.first), true,
                    [this, colName, rawVal]() {
                        emit quickFilterRequested(colName, FilterOp::Eq, {rawVal});
                    },
                    content_widget_);
                content_layout_->addWidget(row);
            }
            // Top-3 Lowest
            for (int k = 0; k < 3; ++k) {
                const auto& item = numericSamples[static_cast<size_t>(k)];
                const QString rawVal = utf8ToQString(item.second);
                auto* row = new ExtremeValueRow(
                    QStringLiteral("最低 #%1").arg(k + 1), fmtExtreme(item.first), false,
                    [this, colName, rawVal]() {
                        emit quickFilterRequested(colName, FilterOp::Eq, {rawVal});
                    },
                    content_widget_);
                content_layout_->addWidget(row);
            }
        } else {
            auto addRangeRow = [&](const QString& badge, std::optional<double> v, FilterOp op,
                                   bool isHigh) {
                if (!v.has_value()) return;
                const QString numArg = QString::number(*v, 'g', 12);
                auto* row = new ExtremeValueRow(
                    badge, fmtStatNum(*v), isHigh,
                    [this, colName, op, numArg]() {
                        emit quickFilterRequested(colName, op, {numArg});
                    },
                    content_widget_);
                content_layout_->addWidget(row);
            };
            addRangeRow(QStringLiteral("最大值"), maxNum, FilterOp::Eq, true);
            addRangeRow(QStringLiteral("高尾 ≥P95"), profile_.p95, FilterOp::Gte, true);
            addRangeRow(QStringLiteral("低尾 ≤P05"), profile_.p05, FilterOp::Lte, false);
            addRangeRow(QStringLiteral("最小值"), minNum, FilterOp::Eq, false);
        }
    } else if (!profile_.top_values.empty()) {
        auto* topHeader = new QHBoxLayout();
        topHeader->setContentsMargins(0, 2, 0, 0);
        topHeader->addWidget(
            makeSectionTitle(QStringLiteral("高频值 · Top %1").arg(profile_.top_values.size())));
        auto* hint = new QLabel(QStringLiteral("点击筛选 · ≠ 排除"), content_widget_);
        hint->setProperty("muted", true);
        hint->setFont(tm.captionFont(12, false));
        topHeader->addStretch(1);
        topHeader->addWidget(hint);
        content_layout_->addLayout(topHeader);

        const QString colName = current_column_;
        for (const auto& entry : profile_.top_values) {
            auto* rowWidget = new TopValueBarRow(
                entry,
                [this, colName, entry]() {
                    if (entry.is_null) {
                        emit quickFilterRequested(colName, FilterOp::IsNull, {});
                    } else {
                        emit quickFilterRequested(colName, FilterOp::Eq,
                                                  {utf8ToQString(entry.value_text)});
                    }
                },
                [this, colName, entry]() {
                    if (entry.is_null) {
                        emit quickFilterRequested(colName, FilterOp::IsNotNull, {});
                    } else {
                        emit quickFilterRequested(colName, FilterOp::Neq,
                                                  {utf8ToQString(entry.value_text)});
                    }
                },
                content_widget_);
            content_layout_->addWidget(rowWidget);
        }
    }

    content_layout_->addStretch(1);
}

// ============================================================================
// 本地轻量列画像计算（供静态结果集离线预览 — 12 柱平整分布 + 全局 min_num/max_num）
// ============================================================================

ColumnBriefProfile ColumnProfileDrawer::computeLocalBriefProfile(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx) {
    ColumnFullProfile full = computeLocalFullProfileWithBins(schema, rows, colIdx, 8, 12);
    ColumnBriefProfile brief;
    brief.column_name = full.column_name;
    brief.category = full.category;
    brief.total_count = full.total_count;
    brief.null_count = full.null_count;
    brief.distinct_count = full.distinct_count;

    if (is_numeric_category(schema.category) && !schema.is_code_like) {
        brief.min_num = parse_double_ascii(full.min_text, true);
        brief.max_num = parse_double_ascii(full.max_text, true);
    }

    if (!full.histogram.empty()) {
        brief.bins = std::move(full.histogram);
    } else {
        for (const auto& tv : full.top_values) {
            if (tv.is_null) continue;
            HistogramBin b;
            b.label = tv.value_text;
            b.count = tv.count;
            brief.bins.push_back(std::move(b));
            if (brief.bins.size() >= 8) break;
        }
    }
    return brief;
}

ColumnFullProfile ColumnProfileDrawer::computeLocalFullProfile(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx,
    int topN) {
    return computeLocalFullProfileWithBins(schema, rows, colIdx, topN, 20);
}

} // namespace aurry::ui
