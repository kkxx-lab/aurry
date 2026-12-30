#include "ui/grid/column_profile_drawer.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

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
#include <cmath>
#include <cstdlib>
#include <functional>
#include <unordered_map>
#include <xlocale.h>

namespace aurry::ui {

namespace {

std::optional<double> parseDoubleC(std::string_view s) {
    if (s.empty()) return std::nullopt;
    std::string cleaned;
    cleaned.reserve(s.size());
    for (char c : s) {
        if (c != ',' && c != ' ') cleaned.push_back(c);
    }
    if (cleaned.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    double v = strtod_l(cleaned.c_str(), &endPtr, cLoc);
    if (endPtr == cleaned.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString fmtStatNum(double v) {
    if (!std::isfinite(v)) return QStringLiteral("-");
    if (std::abs(v) >= 1e12 || (std::abs(v) > 0 && std::abs(v) < 1e-4)) {
        return QString::number(v, 'g', 6);
    }
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) {
        s.chop(3);
    }
    return QString::fromStdString(format_number_grouped(s.toStdString(), true));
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
    if (auto v = parseDoubleC(raw)) {
        if (std::abs(*v) >= 10000.0) {
            return fmtCompactAxisNum(*v);
        }
    }
    return QString::fromStdString(raw);
}

QString fmtIntGrouped(int64_t n) {
    return QString::fromStdString(format_number_grouped(std::to_string(n), true));
}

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
    return fmtIntGrouped(n);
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

// 1. Single 5px Completeness Bar (12px CJK labels + 5px graphite/ochre bar)
class CompletenessBarWidget : public QWidget {
public:
    CompletenessBarWidget(int64_t total, int64_t nonNull, int64_t nullCount,
                          QWidget* parent = nullptr)
        : QWidget(parent), total_(total), non_null_(nonNull), null_count_(nullCount) {
        setFixedHeight(25);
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

        if (null_count_ > 0) {
            painter.setPen(p.null_bar);
            painter.drawText(QRectF(width() * 0.45, 0, width() * 0.55, 16),
                             Qt::AlignRight | Qt::AlignVCenter,
                             QStringLiteral("空值 %1%")
                                 .arg(QString::number(nullRatio * 100.0, 'f', 1)));
        } else {
            painter.setPen(p.semantic_added);
            painter.drawText(QRectF(width() * 0.45, 0, width() * 0.55, 16),
                             Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("完整度 100%"));
        }

        const QRectF track(0.0, 19.0, static_cast<double>(width()), 5.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.bg_recessed);
        painter.drawRoundedRect(track, 2.5, 2.5);

        const double gap = (null_count_ > 0 && non_null_ > 0) ? 2.0 : 0.0;
        const double validW = std::max(0.0, (track.width() - gap) * nonNullRatio);
        if (validW > 0.5) {
            painter.setBrush(null_count_ == 0 ? p.semantic_added : p.sparkline_bar);
            painter.drawRoundedRect(QRectF(track.left(), track.top(), validW, track.height()),
                                    2.5, 2.5);
        }
        if (null_count_ > 0) {
            const double nullW = std::max(4.0, track.width() - validW - gap);
            painter.setBrush(p.null_bar);
            painter.drawRoundedRect(
                QRectF(track.right() - nullW, track.top(), nullW, track.height()), 2.5, 2.5);
        }
    }

private:
    int64_t total_ = 0;
    int64_t non_null_ = 0;
    int64_t null_count_ = 0;
};

// 2. Hairline-Separated 3-Column Typographic Stat Strip (总计 | 唯一 | 空值)
//    Replaces 4 bulky KPI cards (~145px -> 54px, reclaiming ~90px above the fold!)
class TypographicStatStrip : public QWidget {
public:
    TypographicStatStrip(int64_t total, int64_t distinct, int64_t nullCount,
                         QWidget* parent = nullptr)
        : QWidget(parent), total_(total), distinct_(distinct), null_count_(nullCount) {
        setFixedHeight(54);
        setToolTip(QStringLiteral("总计 %1 行 · 唯一值 %2 · 空值 %3")
                       .arg(fmtIntGrouped(total), fmtIntGrouped(distinct), fmtIntGrouped(nullCount)));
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

        // Crisp 1px top & bottom Swiss hairlines
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.drawLine(QPointF(0.0, 0.5), QPointF(w, 0.5));
        painter.drawLine(QPointF(0.0, h - 0.5), QPointF(w, h - 0.5));

        // Two vertical hairline dividers
        painter.drawLine(QPointF(colW, 8.0), QPointF(colW, h - 8.0));
        painter.drawLine(QPointF(colW * 2.0, 8.0), QPointF(colW * 2.0, h - 8.0));

        struct ColSpec {
            QString value;
            QString caption;
            QColor color;
        };
        const std::array<ColSpec, 3> specs = {{
            {fmtCompactHeroCount(total_), QStringLiteral("总计"), p.text_primary},
            {fmtCompactHeroCount(distinct_), QStringLiteral("唯一"), p.text_primary},
            {fmtCompactHeroCount(null_count_), QStringLiteral("空值"),
             null_count_ > 0 ? p.semantic_changed : p.text_primary},
        }};

        const QFont capFont = tm.captionFont(12, false);
        for (int i = 0; i < 3; ++i) {
            const double left = colW * static_cast<double>(i);
            const double maxTextW = std::max(24.0, colW - 8.0);

            // 20px monoFont hero numeral; gracefully steps down ONLY if an ultra-wide string would clip
            double sz = 20.0;
            QFont valFont = tm.monoFont(sz, true);
            while (sz > 14.0 && QFontMetrics(valFont).horizontalAdvance(specs[static_cast<size_t>(i)].value) > maxTextW) {
                sz -= 1.0;
                valFont = tm.monoFont(sz, true);
            }

            painter.setFont(valFont);
            painter.setPen(specs[static_cast<size_t>(i)].color);
            painter.drawText(QRectF(left + 4.0, 4.0, colW - 8.0, 28.0),
                             Qt::AlignCenter, specs[static_cast<size_t>(i)].value);

            painter.setFont(capFont);
            painter.setPen(p.text_muted);
            painter.drawText(QRectF(left + 4.0, 32.0, colW - 8.0, 18.0),
                             Qt::AlignCenter, specs[static_cast<size_t>(i)].caption);
        }
    }

private:
    int64_t total_ = 0;
    int64_t distinct_ = 0;
    int64_t null_count_ = 0;
};

// 3. 124px Graphite Histogram + 1.5px Smooth Prussian KDE Curve + Median/Mean Hairline Ticks
class HistogramKdeCanvas : public QWidget {
public:
    HistogramKdeCanvas(std::vector<HistogramBin> bins,
                       std::optional<double> minVal,
                       std::optional<double> maxVal,
                       std::optional<double> median,
                       std::optional<double> mean,
                       QWidget* parent = nullptr)
        : QWidget(parent),
          bins_(std::move(bins)),
          min_val_(minVal),
          max_val_(maxVal),
          median_(median),
          mean_(mean) {
        setFixedHeight(124);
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

        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.setBrush(p.bg_surface);
        painter.drawRoundedRect(bounds, 6.0, 6.0);

        if (bins_.empty()) {
            painter.setFont(tm.captionFont(12, false));
            painter.setPen(p.text_muted);
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("暂无分布直方图数据"));
            return;
        }

        const bool hasRange = min_val_.has_value() && max_val_.has_value() && (*max_val_ > *min_val_);
        const bool hasLegend = hasRange && (median_.has_value() || mean_.has_value());

        // Top hairline legend (y: 4..20)
        const QFont legendFont = tm.captionFont(12, false);
        const QFontMetrics legendFm(legendFont);
        painter.setFont(legendFont);
        painter.setPen(p.text_muted);
        painter.drawText(QRectF(10.0, 4.0, 96.0, 17.0), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("值分布"));

        if (hasLegend) {
            double rx = bounds.right() - 10.0;
            auto drawKeyItem = [&](const QString& label, const QColor& col) {
                const int lw = legendFm.horizontalAdvance(label);
                painter.setFont(legendFont);
                painter.setPen(p.text_secondary);
                painter.drawText(QRectF(rx - lw - 1.0, 4.0, lw + 2.0, 17.0),
                                 Qt::AlignRight | Qt::AlignVCenter, label);
                rx -= (lw + 4.0);
                painter.setPen(QPen(col, 1.6, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(rx - 8.0, 12.5), QPointF(rx, 12.5));
                rx -= 16.0;
            };
            if (mean_.has_value()) {
                drawKeyItem(QStringLiteral("均值"), p.semantic_removed);
            }
            if (median_.has_value()) {
                drawKeyItem(QStringLiteral("中位"), p.accent);
            }
        }

        // Plot rect (y: 23..97) leaving 24px bottom band for 100% unclipped 12px labels
        const QRectF plot(bounds.left() + 10.0, bounds.top() + 23.0,
                          std::max(20.0, bounds.width() - 20.0),
                          std::max(24.0, bounds.height() - 48.0));

        int64_t maxCnt = 1;
        for (const auto& b : bins_) maxCnt = std::max(maxCnt, b.count);

        // Whisper horizontal reference hairlines
        painter.setPen(QPen(p.grid_line, 1.0, Qt::DashLine));
        painter.drawLine(QPointF(plot.left(), plot.top()), QPointF(plot.right(), plot.top()));
        painter.drawLine(QPointF(plot.left(), plot.center().y()),
                         QPointF(plot.right(), plot.center().y()));
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.drawLine(QPointF(plot.left(), plot.bottom()), QPointF(plot.right(), plot.bottom()));

        const int n = static_cast<int>(bins_.size());
        const double gap = (n > 14) ? 1.5 : 2.0;
        const double barW = std::max(2.0, (plot.width() - gap * std::max(0, n - 1)) / std::max(1, n));

        // 20 crisp Graphite-Ink bars (Prussian on hover, peers dimmed to 28%)
        painter.setPen(Qt::NoPen);
        std::vector<double> normH(static_cast<size_t>(n), 0.0);
        for (int i = 0; i < n; ++i) {
            const int64_t cnt = bins_[static_cast<size_t>(i)].count;
            const double ratio = static_cast<double>(cnt) / static_cast<double>(maxCnt);
            normH[static_cast<size_t>(i)] = ratio;
            const double h = (cnt > 0) ? std::max(2.5, ratio * (plot.height() - 8.0)) : 1.0;
            const double x = plot.left() + i * (barW + gap);
            const double y = plot.bottom() - h;

            QColor barCol;
            if (cnt == 0) {
                barCol = p.border_hairline;
            } else if (hovered_ >= 0) {
                barCol = (i == hovered_) ? p.accent : p.sparkline_bar;
                if (i != hovered_) barCol.setAlphaF(0.28);
            } else {
                barCol = p.sparkline_bar;
                barCol.setAlphaF(isDark ? 0.72 : 0.68);
            }
            painter.setBrush(barCol);
            painter.drawRoundedRect(QRectF(x, y, barW, h), 1.5, 1.5);
        }

        // 1.5px Smooth Prussian Cubic-Spline KDE Density Curve
        if (n >= 3) {
            std::vector<double> smooth(static_cast<size_t>(n), 0.0);
            for (int i = 0; i < n; ++i) {
                const double prev = normH[static_cast<size_t>(std::max(0, i - 1))];
                const double cur = normH[static_cast<size_t>(i)];
                const double next = normH[static_cast<size_t>(std::min(n - 1, i + 1))];
                smooth[static_cast<size_t>(i)] = 0.22 * prev + 0.56 * cur + 0.22 * next;
            }

            std::vector<QPointF> pts;
            pts.reserve(static_cast<size_t>(n));
            const double yMin = plot.top() + 5.0;
            const double yMax = plot.bottom() - 1.5;
            for (int i = 0; i < n; ++i) {
                const double cx = plot.left() + static_cast<double>(i) * (barW + gap) + barW * 0.5;
                const double cy = std::clamp(plot.bottom() - smooth[static_cast<size_t>(i)] * (plot.height() - 9.0),
                                             yMin, yMax);
                pts.emplace_back(cx, cy);
            }

            QPainterPath kdePath;
            kdePath.moveTo(pts.front());
            for (int i = 0; i + 1 < n; ++i) {
                const QPointF& p0 = pts[static_cast<size_t>(std::max(0, i - 1))];
                const QPointF& p1 = pts[static_cast<size_t>(i)];
                const QPointF& p2 = pts[static_cast<size_t>(i + 1)];
                const QPointF& p3 = pts[static_cast<size_t>(std::min(n - 1, i + 2))];
                const double c1x = p1.x() + (p2.x() - p0.x()) / 6.0;
                const double c1y = std::clamp(p1.y() + (p2.y() - p0.y()) / 6.0, yMin, yMax);
                const double c2x = p2.x() - (p3.x() - p1.x()) / 6.0;
                const double c2y = std::clamp(p2.y() - (p3.y() - p1.y()) / 6.0, yMin, yMax);
                kdePath.cubicTo(QPointF(c1x, c1y), QPointF(c2x, c2y), p2);
            }

            // Whisper area tint under KDE
            QPainterPath areaPath = kdePath;
            areaPath.lineTo(pts.back().x(), plot.bottom());
            areaPath.lineTo(pts.front().x(), plot.bottom());
            areaPath.closeSubpath();
            QColor wash = p.accent;
            wash.setAlphaF(isDark ? 0.11 : 0.07);
            painter.setPen(Qt::NoPen);
            painter.setBrush(wash);
            painter.drawPath(areaPath);

            // Crisp 1.5px Prussian KDE stroke
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(p.accent, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(kdePath);
        }

        // Vertical Prussian Median & Editorial Vermilion Mean hairline ticks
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
                painter.setPen(Qt::NoPen);
                painter.setBrush(col);
                painter.drawEllipse(QPointF(rx, plot.top() + 1.5), 2.0, 2.0);
            };
            if (median_.has_value()) drawRefRule(*median_, p.accent);
            if (mean_.has_value()) drawRefRule(*mean_, p.semantic_removed);
        }

        // 100% Unclipped 12px axis endpoints (min / max)
        const QFont axisFont = tm.monoFont(12.0, false);
        const QFontMetrics axisFm(axisFont);
        painter.setFont(axisFont);
        painter.setPen(p.text_secondary);

        const auto& first = bins_.front();
        const auto& last = bins_.back();
        const QString leftLbl = fmtCompactAxisText(first.min_val.empty() ? first.label : first.min_val);
        const QString rightLbl = fmtCompactAxisText(last.max_val.empty() ? last.label : last.max_val);

        const int availHalf = std::max(24, static_cast<int>((plot.width() - 10.0) * 0.5));
        const QRectF leftRect(plot.left(), plot.bottom() + 3.0, availHalf, 19.0);
        const QRectF rightRect(plot.right() - availHalf, plot.bottom() + 3.0, availHalf, 19.0);
        painter.drawText(leftRect, Qt::AlignLeft | Qt::AlignVCenter,
                         axisFm.elidedText(leftLbl, Qt::ElideRight, availHalf));
        painter.drawText(rightRect, Qt::AlignRight | Qt::AlignVCenter,
                         axisFm.elidedText(rightLbl, Qt::ElideLeft, availHalf));
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (bins_.empty()) return;
        const QRectF plot = QRectF(rect()).adjusted(10.0, 23.0, -10.0, -24.0);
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
                                                .arg(QString::fromStdString(b.min_val),
                                                     QString::fromStdString(b.max_val))
                                          : QString::fromStdString(b.label);
                QToolTip::showText(event->globalPosition().toPoint(),
                                   QStringLiteral("%1\n数量: %2 行")
                                       .arg(range, fmtIntGrouped(b.count)),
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
    int hovered_ = -1;
};

// 4. 52px Tufte Mini-Boxplot (Matte Prussian IQR box, 2px Median, 4px Vermilion Mean ◆, whisker caps, hollow outlier dots)
class TufteMiniBoxplotWidget : public QWidget {
public:
    TufteMiniBoxplotWidget(double minV, std::optional<double> p05, double q1, double med,
                           double q3, std::optional<double> p95, double maxV,
                           std::optional<double> mean, QWidget* parent = nullptr)
        : QWidget(parent),
          min_(minV),
          p05_(p05),
          q1_(q1),
          med_(med),
          q3_(q3),
          p95_(p95),
          max_(maxV),
          mean_(mean) {
        setFixedHeight(52);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.setBrush(p.bg_surface);
        painter.drawRoundedRect(bounds, 6.0, 6.0);

        const double padX = 12.0;
        const double w = std::max(24.0, static_cast<double>(width()) - padX * 2.0);
        const double span = std::max(1e-12, max_ - min_);
        auto xOf = [&](double v) {
            return padX + std::clamp((v - min_) / span, 0.0, 1.0) * w;
        };

        const double cy = 18.0;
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
        painter.drawLine(QPointF(xLoW, cy - 5.0), QPointF(xLoW, cy + 5.0));
        painter.drawLine(QPointF(xHiW, cy - 5.0), QPointF(xHiW, cy + 5.0));

        // Hollow outlier dots outside Tukey fences
        auto drawOutlier = [&](double v) {
            const double ox = xOf(v);
            painter.setPen(QPen(p.text_secondary, 1.2));
            painter.setBrush(p.bg_surface);
            painter.drawEllipse(QPointF(ox, cy), 2.8, 2.8);
        };
        if (min_ < loWhisker - 1e-9) drawOutlier(min_);
        if (p05_.has_value() && *p05_ < loWhisker - 1e-9 && *p05_ > min_ + 1e-9) drawOutlier(*p05_);
        if (p95_.has_value() && *p95_ > hiWhisker + 1e-9 && *p95_ < max_ - 1e-9) drawOutlier(*p95_);
        if (max_ > hiWhisker + 1e-9) drawOutlier(max_);

        // Matte Prussian IQR box
        const double boxW = std::max(4.0, xQ3 - xQ1);
        QColor fill = p.accent;
        fill.setAlpha(isDark ? 66 : 44);
        painter.setPen(QPen(p.accent, 1.35));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(xQ1, cy - 7.5, boxW, 15.0), 2.0, 2.0);

        // 2px crisp Median bar
        painter.setPen(QPen(p.accent, 2.2, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(xMed, cy - 7.0), QPointF(xMed, cy + 7.0));

        // 4px Editorial Vermilion Mean diamond ◆
        if (mean_.has_value()) {
            const double xMean = xOf(*mean_);
            QPainterPath d;
            constexpr double r = 4.0;
            d.moveTo(xMean, cy - r);
            d.lineTo(xMean + r, cy);
            d.lineTo(xMean, cy + r);
            d.lineTo(xMean - r, cy);
            d.closeSubpath();
            painter.setPen(QPen(p.bg_surface, 1.0));
            painter.setBrush(p.semantic_removed);
            painter.drawPath(d);
        }

        // Unclipped 12px bottom ticks (Min / optional non-overlapping Median / Max)
        const QFont tickFont = tm.monoFont(12.0, false);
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

        painter.drawText(QRectF(padX, 31.0, halfAvail, 18.0), Qt::AlignLeft | Qt::AlignVCenter,
                         fm.elidedText(minStr, Qt::ElideRight, halfAvail));
        painter.drawText(QRectF(padX + w - halfAvail, 31.0, halfAvail, 18.0),
                         Qt::AlignRight | Qt::AlignVCenter,
                         fm.elidedText(maxStr, Qt::ElideLeft, halfAvail));

        const double medLeft = padX + (w - medW) * 0.5;
        if (minW + 10.0 < medLeft - padX && (medLeft + medW + 10.0) < (padX + w - maxW)) {
            painter.setPen(p.text_secondary);
            painter.drawText(QRectF(medLeft - 2.0, 31.0, medW + 4.0, 18.0),
                             Qt::AlignCenter, medStr);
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
};

// 5. Clickable Top-K Horizontal Graphite Proportion Bar Row (Prussian on hover, = / ≠ filter)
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

        const QRectF r = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
        painter.setPen(hovered_ ? QPen(p.accent, 1.0) : QPen(p.border_hairline, 0.8));
        painter.setBrush(hovered_ ? p.bg_hover : p.bg_surface);
        painter.drawRoundedRect(r, 4.0, 4.0);

        // Graphite proportion bar (turns Prussian on hover)
        const double ratio = std::clamp(entry_.ratio, 0.0, 1.0);
        const double barW = std::max(2.0, (r.width() - 26.0) * ratio);
        QColor fill = hovered_ ? p.accent_subtle : p.sparkline_bar;
        if (!hovered_) {
            fill.setAlphaF(isDark ? 0.24 : 0.14);
        } else {
            fill.setAlpha(isDark ? 210 : 235);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(r.left() + 1.0, r.top() + 1.0, barW, r.height() - 2.0),
                                3.0, 3.0);

        if (hovered_) {
            painter.setBrush(p.accent);
            painter.drawRoundedRect(QRectF(r.left() + 1.0, r.top() + 2.0, 2.0, r.height() - 4.0),
                                    1.0, 1.0);
        }

        // Right ≠ exclude target
        exclude_rect_ = QRectF(r.right() - 22.0, r.top() + 3.0, 18.0, r.height() - 6.0);
        if (hover_exclude_) {
            painter.setBrush(p.semantic_removed_bg);
            painter.drawRoundedRect(exclude_rect_, 3.0, 3.0);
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

        const QRectF labelRect(r.left() + 8.0, r.top(),
                               std::max(10.0, statRect.left() - r.left() - 12.0), r.height());
        if (entry_.is_null) {
            painter.setFont(tm.monoFont(11.0, false));
            painter.setPen(p.text_muted);
            painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("NULL"));
        } else {
            const QFont uiF = tm.uiFont(12, false);
            painter.setFont(uiF);
            painter.setPen(p.text_primary);
            const QFontMetrics uiFm(uiF);
            const QString raw = QString::fromStdString(entry_.value_text);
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

    std::unordered_map<std::string, int64_t> freq;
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
            if (!v.has_value()) v = parseDoubleC(cell.text);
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
// ColumnProfileDrawer (Visual-First 304px Tufte Profile Drawer — ZERO Clipping!)
// ============================================================================

ColumnProfileDrawer::ColumnProfileDrawer(QWidget* parent) : QWidget(parent) {
    setMinimumWidth(260);
    setMaximumWidth(420);

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // Compact editorial header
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
    current_column_ = QString::fromStdString(profile.column_name);
    const auto catSv = category_label_zh(profile.category);
    current_type_ = profile.duckdb_type.empty()
                        ? QString::fromUtf8(catSv.data(), static_cast<qsizetype>(catSv.size()))
                        : QString::fromStdString(profile.duckdb_type);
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
    status_label_->setText(QStringLiteral("共 %1 行 · 唯一度 %2%")
                               .arg(fmtIntGrouped(profile_.total_count),
                                    QString::number(distinctPct, 'f', 1)));

    clearContentLayout();

    auto makeSectionTitle = [&](const QString& text) {
        auto* lbl = new QLabel(text, content_widget_);
        lbl->setFont(tm.captionFont(12, true));
        lbl->setStyleSheet(QStringLiteral("color: %1;").arg(p.text_muted.name()));
        return lbl;
    };

    // 1. Single 5px Completeness Bar
    content_layout_->addWidget(new CompletenessBarWidget(
        profile_.total_count, profile_.non_null_count, profile_.null_count, content_widget_));

    // 2. Hairline-Separated 3-Column Typographic Stat Strip (总计 | 唯一 | 空值) — ZERO bulky KPI cards!
    auto* statStrip = new TypographicStatStrip(
        profile_.total_count, profile_.distinct_count, profile_.null_count, content_widget_);
    statStrip->setObjectName(QStringLiteral("profileStatStrip"));
    content_layout_->addWidget(statStrip);

    // 3. Crisp 1-Line Quality Status
    const bool allClean =
        (profile_.blank_count == 0 && profile_.zero_count == 0 && profile_.negative_count == 0);
    if (allClean) {
        auto* cleanRow = new QWidget(content_widget_);
        auto* cLay = new QHBoxLayout(cleanRow);
        cLay->setContentsMargins(0, 0, 0, 0);
        cLay->setSpacing(5);
        auto* iconLbl = new QLabel(cleanRow);
        iconLbl->setPixmap(renderIconPixmap(IconId::Check, p.semantic_added, 12));
        auto* txtLbl = new QLabel(QStringLiteral("无空白、零值或负值"), cleanRow);
        txtLbl->setFont(tm.captionFont(12, false));
        txtLbl->setStyleSheet(QStringLiteral("color: %1;").arg(p.semantic_added.name()));
        cLay->addWidget(iconLbl);
        cLay->addWidget(txtLbl, 1);
        content_layout_->addWidget(cleanRow);
    } else {
        auto* anomalyRow = new QWidget(content_widget_);
        auto* aLay = new QHBoxLayout(anomalyRow);
        aLay->setContentsMargins(0, 0, 0, 0);
        aLay->setSpacing(8);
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

    const auto minNum = parseDoubleC(profile_.min_text);
    const auto maxNum = parseDoubleC(profile_.max_text);

    // 4. Visual-First 124px Graphite Histogram + 1.5px Prussian KDE Curve (ABOVE THE FOLD!)
    if (!profile_.histogram.empty()) {
        auto* hist = new HistogramKdeCanvas(
            profile_.histogram, minNum, maxNum, profile_.median, profile_.mean, content_widget_);
        hist->setObjectName(QStringLiteral("profileHistogramKde"));
        content_layout_->addWidget(hist);
    }

    // 5. 52px Tufte Mini-Boxplot (when numeric quantiles exist)
    if (minNum.has_value() && maxNum.has_value() && profile_.p25.has_value() &&
        profile_.median.has_value() && profile_.p75.has_value() && *maxNum > *minNum) {
        auto* box = new TufteMiniBoxplotWidget(
            *minNum, profile_.p05, *profile_.p25, *profile_.median, *profile_.p75,
            profile_.p95, *maxNum, profile_.mean, content_widget_);
        box->setObjectName(QStringLiteral("profileMiniBoxplot"));
        content_layout_->addWidget(box);
    }

    // 6. Compact 2-Column Quantile Grid (12px labels, 13px mono values)
    std::vector<std::pair<QString, QString>> quantItems;
    if (!profile_.min_text.empty()) {
        quantItems.emplace_back(QStringLiteral("最小"), fmtCompactAxisText(profile_.min_text));
    }
    if (!profile_.max_text.empty()) {
        quantItems.emplace_back(QStringLiteral("最大"), fmtCompactAxisText(profile_.max_text));
    }
    if (profile_.p25.has_value()) {
        quantItems.emplace_back(QStringLiteral("P25"), fmtCompactAxisNum(*profile_.p25));
    }
    if (profile_.p75.has_value()) {
        quantItems.emplace_back(QStringLiteral("P75"), fmtCompactAxisNum(*profile_.p75));
    }
    if (profile_.median.has_value()) {
        quantItems.emplace_back(QStringLiteral("中位数"), fmtCompactAxisNum(*profile_.median));
    }
    if (profile_.mean.has_value()) {
        quantItems.emplace_back(QStringLiteral("均值"), fmtCompactAxisNum(*profile_.mean));
    }
    if (profile_.p05.has_value()) {
        quantItems.emplace_back(QStringLiteral("P05"), fmtCompactAxisNum(*profile_.p05));
    }
    if (profile_.p95.has_value()) {
        quantItems.emplace_back(QStringLiteral("P95"), fmtCompactAxisNum(*profile_.p95));
    }
    if (profile_.stddev.has_value()) {
        quantItems.emplace_back(QStringLiteral("标准差"), fmtCompactAxisNum(*profile_.stddev));
    }

    if (!quantItems.empty()) {
        content_layout_->addWidget(makeSectionTitle(QStringLiteral("分位数与极值")));
        auto* quantFrame = new QFrame(content_widget_);
        quantFrame->setObjectName(QStringLiteral("profileQuantileGrid"));
        quantFrame->setStyleSheet(
            QStringLiteral("QFrame#profileQuantileGrid { background-color: %1; "
                           "border: 1px solid %2; border-radius: 6px; }")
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

            // Crisp editorial quant-cell typography (compact padding so 2-col table never clips)
            auto* cLay = new QHBoxLayout(cell);
            cLay->setContentsMargins(7, 4, 7, 4);
            cLay->setSpacing(4);

            auto* kl = new QLabel(quantItems[idx].first, cell);
            kl->setFont(tm.captionFont(12, false));
            kl->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_muted.name()));

            auto* vl = new QLabel(quantItems[idx].second, cell);
            vl->setFont(tm.monoFont(13.0, false));
            vl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            vl->setStyleSheet(QStringLiteral("color: %1; border: none;").arg(p.text_primary.name()));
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

    // 7. Clickable Top-K Horizontal Graphite Proportion Bars
    if (!profile_.top_values.empty()) {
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
                                                  {QString::fromStdString(entry.value_text)});
                    }
                },
                [this, colName, entry]() {
                    if (entry.is_null) {
                        emit quickFilterRequested(colName, FilterOp::IsNotNull, {});
                    } else {
                        emit quickFilterRequested(colName, FilterOp::Neq,
                                                  {QString::fromStdString(entry.value_text)});
                    }
                },
                content_widget_);
            content_layout_->addWidget(rowWidget);
        }
    }

    content_layout_->addStretch(1);
}

// ============================================================================
// 本地轻量列画像计算（供静态结果集离线预览）
// ============================================================================

ColumnBriefProfile ColumnProfileDrawer::computeLocalBriefProfile(
    const ColumnSchema& schema,
    const std::vector<std::vector<CellValue>>& rows,
    int colIdx) {
    ColumnFullProfile full = computeLocalFullProfileWithBins(schema, rows, colIdx, 8, 16);
    ColumnBriefProfile brief;
    brief.column_name = full.column_name;
    brief.category = full.category;
    brief.total_count = full.total_count;
    brief.null_count = full.null_count;
    brief.distinct_count = full.distinct_count;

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
