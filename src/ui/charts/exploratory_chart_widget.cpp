#include "ui/charts/exploratory_chart_widget.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCursor>
#include <QDesktopServices>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <xlocale.h>

namespace aurry::ui {

namespace {

constexpr const char* kCountRowsSentinel = "__aurry_count_rows__";

enum class ChartAgg : int {
    Sum = 0,
    Avg = 1,
    Count = 2,
    Max = 3,
    Min = 4,
};

std::optional<double> parseDoubleC(const CellValue& cell) {
    if (cell.is_null) return std::nullopt;
    if (cell.numeric_hint.has_value()) {
        return std::isfinite(*cell.numeric_hint) ? cell.numeric_hint : std::nullopt;
    }
    if (cell.text.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(cell.text.c_str(), &endPtr, cLoc);
    if (endPtr == cell.text.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<double> parseDoubleStrC(const std::string& raw) {
    if (raw.empty()) return std::nullopt;
    static locale_t cLoc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    char* endPtr = nullptr;
    const double v = strtod_l(raw.c_str(), &endPtr, cLoc);
    if (endPtr == raw.c_str()) return std::nullopt;
    while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
    if (*endPtr != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

QString stripTrailingSemicolons(QString sql) {
    sql = sql.trimmed();
    while (sql.endsWith(QLatin1Char(';'))) {
        sql.chop(1);
        sql = sql.trimmed();
    }
    return sql;
}

QString formatAxisNumber(double v) {
    if (!std::isfinite(v)) return QStringLiteral("0");
    const double av = std::abs(v);
    if (av == 0.0) return QStringLiteral("0");
    auto fmtUnit = [](double val, const QString& suffix) {
        QString s = QString::number(val, 'f', 1);
        if (s.endsWith(QStringLiteral(".0"))) s.chop(2);
        return s + suffix;
    };
    if (av >= 1e8) return fmtUnit(v / 1e8, QStringLiteral("亿"));
    if (av >= 1e4) return fmtUnit(v / 1e4, QStringLiteral("万"));
    if (av >= 100.0) return QString::number(v, 'f', 0);
    if (av >= 1.0) {
        QString s = QString::number(v, 'f', 2);
        while (s.contains(QLatin1Char('.')) &&
               (s.endsWith(QLatin1Char('0')) || s.endsWith(QLatin1Char('.')))) {
            s.chop(1);
        }
        return s;
    }
    return QString::number(v, 'g', 3);
}

QString formatTooltipNumber(double v) {
    if (!std::isfinite(v)) return QStringLiteral("—");
    if (std::abs(v) >= 1e12) return QString::number(v, 'g', 6);
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) s.chop(3);
    return QString::fromStdString(format_number_grouped(s.toStdString(), true));
}

QPen makeDashedPen(const QColor& color, qreal width, const QList<qreal>& pattern) {
    QPen pen(color, width, Qt::CustomDashLine, Qt::FlatCap, Qt::MiterJoin);
    pen.setDashPattern(pattern);
    return pen;
}

struct NiceScale {
    double minVal = 0.0;
    double maxVal = 1.0;
    double step = 0.2;
    std::vector<double> ticks;
};

NiceScale computeNiceScale(double dataMin, double dataMax, int targetTicks = 4,
                           bool includeZero = false) {
    NiceScale out;
    if (!std::isfinite(dataMin) || !std::isfinite(dataMax)) {
        dataMin = 0.0;
        dataMax = 1.0;
    }
    if (includeZero) {
        dataMin = std::min(0.0, dataMin);
        dataMax = std::max(0.0, dataMax);
    }
    if (dataMax <= dataMin) {
        if (dataMin == 0.0) {
            dataMax = 1.0;
        } else {
            const double pad = std::abs(dataMin) * 0.2;
            dataMin -= pad;
            dataMax += pad;
        }
    }
    const double range = dataMax - dataMin;
    const double roughStep = range / std::max(2, targetTicks);
    const double mag = std::pow(10.0, std::floor(std::log10(roughStep)));
    const double norm = roughStep / mag;
    double niceNorm = 1.0;
    if (norm <= 1.5) niceNorm = 1.0;
    else if (norm <= 3.0) niceNorm = 2.0;
    else if (norm <= 7.0) niceNorm = 5.0;
    else niceNorm = 10.0;

    out.step = niceNorm * mag;
    out.minVal = std::floor(dataMin / out.step) * out.step;
    out.maxVal = std::ceil(dataMax / out.step) * out.step;

    for (int i = 0; i <= 16; ++i) {
        const double t = out.minVal + i * out.step;
        if (t > out.maxVal + out.step * 0.01) break;
        out.ticks.push_back(std::abs(t) < out.step * 1e-9 ? 0.0 : t);
    }
    return out;
}

// Economist Focus + Context ramp: Rank #1 Prussian Focus -> Above-Mean Slate -> Below-Mean Stone
QColor computeEconomistBarColor(int idx, int rank1Idx, int n, double val, double meanVal,
                                double maxPositive, bool isHover, bool anyHovered,
                                const ThemePalette& p) {
    QColor col;
    if (val < 0.0) {
        col = p.semantic_removed;
    } else if (isHover) {
        col = p.accent;
    } else if (idx == rank1Idx || n <= 1) {
        col = p.chart_ramp[0];
    } else if (val >= meanVal) {
        const double aboveSpan = maxPositive - meanVal;
        const double t = (aboveSpan > 1e-12) ? ((val - meanVal) / aboveSpan) : 0.5;
        col = (t >= 0.45) ? p.chart_ramp[1] : p.chart_ramp[2];
    } else {
        col = (meanVal > 1e-12 && val < meanVal * 0.55) ? p.chart_ramp[4] : p.chart_ramp[3];
    }
    if (anyHovered && !isHover) {
        col.setAlphaF(0.24);
    }
    return col;
}

// Fritsch-Carlson (1980) monotone cubic Hermite spline (zero artificial extrema overshoot)
QPainterPath buildMonotoneCubicSpline(const std::vector<QPointF>& pts) {
    QPainterPath path;
    const size_t n = pts.size();
    if (n == 0) return path;
    path.moveTo(pts[0]);
    if (n == 1) return path;
    if (n == 2) {
        path.lineTo(pts[1]);
        return path;
    }

    std::vector<double> dx(n - 1, 1.0);
    std::vector<double> delta(n - 1, 0.0);
    for (size_t i = 0; i + 1 < n; ++i) {
        dx[i] = std::max(1e-6, pts[i + 1].x() - pts[i].x());
        delta[i] = (pts[i + 1].y() - pts[i].y()) / dx[i];
    }

    std::vector<double> m(n, 0.0);
    m[0] = delta[0];
    m[n - 1] = delta[n - 2];
    for (size_t i = 1; i + 1 < n; ++i) {
        if (delta[i - 1] * delta[i] <= 0.0) {
            m[i] = 0.0;
        } else {
            const double w1 = 2.0 * dx[i] + dx[i - 1];
            const double w2 = dx[i] + 2.0 * dx[i - 1];
            m[i] = (w1 + w2) / (w1 / delta[i - 1] + w2 / delta[i]);
        }
    }

    for (size_t i = 0; i + 1 < n; ++i) {
        if (std::abs(delta[i]) < 1e-12) {
            m[i] = 0.0;
            m[i + 1] = 0.0;
            continue;
        }
        const double a = m[i] / delta[i];
        const double b = m[i + 1] / delta[i];
        const double h2 = a * a + b * b;
        if (h2 > 9.0) {
            const double tau = 3.0 / std::sqrt(h2);
            m[i] = tau * a * delta[i];
            m[i + 1] = tau * b * delta[i];
        }
    }

    for (size_t i = 0; i + 1 < n; ++i) {
        const double h = dx[i];
        const QPointF c1(pts[i].x() + h / 3.0, pts[i].y() + m[i] * h / 3.0);
        const QPointF c2(pts[i + 1].x() - h / 3.0, pts[i + 1].y() - m[i + 1] * h / 3.0);
        path.cubicTo(c1, c2, pts[i + 1]);
    }
    return path;
}

// Liang-Barsky segment clip against a rectangle so OLS trendlines never poke outside plot bounds
std::optional<std::pair<QPointF, QPointF>> clipSegmentToRect(const QPointF& p0, const QPointF& p1,
                                                             const QRectF& r) {
    double t0 = 0.0;
    double t1 = 1.0;
    const double dx = p1.x() - p0.x();
    const double dy = p1.y() - p0.y();

    auto clipEdge = [&](double p, double q) -> bool {
        if (std::abs(p) < 1e-12) {
            return q >= 0.0;
        }
        const double t = q / p;
        if (p < 0.0) {
            if (t > t1) return false;
            if (t > t0) t0 = t;
        } else {
            if (t < t0) return false;
            if (t < t1) t1 = t;
        }
        return true;
    };

    if (!clipEdge(-dx, p0.x() - r.left())) return std::nullopt;
    if (!clipEdge(dx, r.right() - p0.x())) return std::nullopt;
    if (!clipEdge(-dy, p0.y() - r.top())) return std::nullopt;
    if (!clipEdge(dy, r.bottom() - p0.y())) return std::nullopt;

    return std::make_pair(QPointF(p0.x() + t0 * dx, p0.y() + t0 * dy),
                          QPointF(p0.x() + t1 * dx, p0.y() + t1 * dy));
}

// ============================================================================
// EditorialLinkToken — Inline clickable underlined Prussian prose token
// (14px SemiBold Prussian + 1px bottom rule + micro-chevron, hover accent_subtle wash)
// ============================================================================

class EditorialLinkToken final : public QWidget {
public:
    explicit EditorialLinkToken(int maxTextWidth = 220, QWidget* parent = nullptr)
        : QWidget(parent), maxTextWidth_(maxTextWidth) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setFixedHeight(26);
        setAttribute(Qt::WA_Hover, true);
    }

    std::function<void()> onClicked;

    void setTokenText(const QString& text) {
        if (text_ == text) return;
        text_ = text;
        hovered_ = false;
        pressed_ = false;
        setToolTip(text_);
        updateGeometry();
        if (auto* p = parentWidget(); p && p->layout()) {
            p->layout()->activate();
        }
        update();
    }

    void clearHoverState() {
        if (hovered_ || pressed_) {
            hovered_ = false;
            pressed_ = false;
            update();
        }
    }

    [[nodiscard]] QSize sizeHint() const override {
        const QFont f = ThemeManager::instance().uiFont(14, QFont::DemiBold);
        const QFontMetrics fm(f);
        // 加 4px 余量吸收字形抗锯齿/Hinting 差异，避免短英文或中英混排误触发省略号
        const int textW = std::min(maxTextWidth_, fm.horizontalAdvance(text_) + 4);
        // left pad 5 + text + gap 4 + chevron 7 + right pad 6
        return QSize(textW + 22, 26);
    }

    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void enterEvent(QEnterEvent* event) override {
        hovered_ = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        hovered_ = false;
        pressed_ = false;
        update();
        QWidget::leaveEvent(event);
    }

    void hideEvent(QHideEvent* event) override {
        hovered_ = false;
        pressed_ = false;
        QWidget::hideEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && pressed_) {
            const bool inside = rect().contains(event->position().toPoint());
            pressed_ = false;
            hovered_ = inside;
            update();
            if (inside && onClicked) {
                onClicked();
            }
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        // Quiet hairline wash ONLY when hovered/pressed; NEVER auto-highlight without real cursor!
        const bool active = pressed_ || (hovered_ && rect().contains(mapFromGlobal(QCursor::pos())));

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        const QRectF r = QRectF(rect()).adjusted(0.0, 1.0, 0.0, -1.0);
        if (active) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(pressed_ ? p.bg_selection : p.accent_subtle);
            painter.drawRoundedRect(r, 4.0, 4.0);
        }

        const QFont f = tm.uiFont(14, QFont::DemiBold);
        painter.setFont(f);
        const QFontMetrics fm(f);

        const QColor ink = active ? p.accent_hover : p.accent;
        const int availTextW = std::max(16, width() - 21);
        const QString disp = (fm.horizontalAdvance(text_) <= availTextW)
                                 ? text_
                                 : fm.elidedText(text_, Qt::ElideRight, availTextW);
        const int drawnW = fm.horizontalAdvance(disp);

        const qreal textX = 5.0;
        const qreal baselineY = (height() + fm.ascent() - fm.descent()) * 0.5;
        painter.setPen(ink);
        painter.drawText(QPointF(textX, baselineY), disp);

        // Crisp 1px editorial bottom rule beneath token + chevron
        QColor ruleCol = ink;
        ruleCol.setAlpha(active ? 225 : (isDark ? 128 : 102));
        const qreal ruleY = std::min(static_cast<qreal>(height()) - 2.5, baselineY + 3.0);
        painter.setPen(QPen(ruleCol, 1.0));
        painter.drawLine(QPointF(textX, ruleY), QPointF(textX + drawnW + 11.0, ruleY));

        // Tiny optical chevron immediately right of label
        const qreal cx = textX + drawnW + 7.5;
        const qreal cy = height() * 0.5 + 0.5;
        QColor chevCol = ink;
        chevCol.setAlpha(active ? 245 : 195);
        QPainterPath chev;
        chev.moveTo(cx - 3.0, cy - 1.4);
        chev.lineTo(cx, cy + 1.8);
        chev.lineTo(cx + 3.0, cy - 1.4);
        painter.setPen(QPen(chevCol, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(chev);
    }

private:
    QString text_;
    int maxTextWidth_ = 220;
    bool hovered_ = false;
    bool pressed_ = false;
};

// ============================================================================
// ElidingCaptionLabel — Quiet 12px muted inline summary that elides gracefully
// ============================================================================

class ElidingCaptionLabel final : public QWidget {
public:
    explicit ElidingCaptionLabel(QWidget* parent = nullptr) : QWidget(parent) {
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setFixedHeight(26);
        setMinimumWidth(0);
    }

    void setSummaryText(const QString& text) {
        if (text_ == text) return;
        text_ = text;
        setToolTip(text_);
        setVisible(!text_.isEmpty());
        updateGeometry();
        update();
    }

    [[nodiscard]] QString summaryText() const { return text_; }

    [[nodiscard]] QSize sizeHint() const override {
        if (text_.isEmpty()) return QSize(0, 26);
        const QFontMetrics fm(ThemeManager::instance().captionFont(12, false));
        return QSize(fm.horizontalAdvance(text_) + 8, 26);
    }

    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(0, 26); }

protected:
    void paintEvent(QPaintEvent*) override {
        if (text_.isEmpty() || width() < 8) return;
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();

        QPainter painter(this);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        const QFont f = tm.captionFont(12, false);
        painter.setFont(f);
        painter.setPen(p.text_muted);

        const QFontMetrics fm(f);
        const QString elided = fm.elidedText(text_, Qt::ElideRight, std::max(0, width() - 4));
        const qreal baselineY = (height() + fm.ascent() - fm.descent()) * 0.5 + 0.5;
        painter.drawText(QPointF(2.0, baselineY), elided);
    }

private:
    QString text_;
};

// ============================================================================
// Chart Data Structures
// ============================================================================

struct BarPoint {
    QString label;
    bool isNull = false;
    double value = 0.0;
    QRectF hitRect;
    QPointF anchor;
};

struct ScatterPoint {
    double x = 0.0;
    double y = 0.0;
    QString xRaw;
    QString group;
    QPointF screenPos;
};

struct BoxplotItem {
    QString label;
    bool isNull = false;
    double minV = 0.0;
    double q1 = 0.0;
    double median = 0.0;
    double q3 = 0.0;
    double maxV = 0.0;
    double whiskerLo = 0.0;
    double whiskerHi = 0.0;
    double mean = 0.0;
    int64_t count = 0;
    std::vector<double> outliers;
    QRectF hitRect;
    QPointF anchor;
};

// ============================================================================
// ChartCanvas — Economist × FT × NYT Graphics × Tufte Native QPainter Canvas
// ============================================================================

class ChartCanvas final : public QWidget {
public:
    explicit ChartCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(180);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    std::function<void(const QString& rawVal, bool isNull)> onElementClicked;
    std::function<void(const QString& rawVal, bool isNull, bool active)> onElementHovered;

    void setHorizontalBars(bool horizontal) {
        if (horizontal_bars_ == horizontal) return;
        horizontal_bars_ = horizontal;
        update();
    }

    [[nodiscard]] bool horizontalBars() const { return horizontal_bars_; }

    void setShowMeanLine(bool show) {
        show_mean_line_ = show;
        update();
    }

    void setShowTrendLine(bool show) {
        show_trend_line_ = show;
        update();
    }

    void setLoading(bool loading) {
        loading_ = loading;
        error_msg_.clear();
        update();
    }

    void setError(const QString& msg) {
        loading_ = false;
        error_msg_ = msg;
        bars_.clear();
        scatters_.clear();
        boxes_.clear();
        clearHover();
        update();
    }

    void setEmpty(const QString& msg) {
        loading_ = false;
        error_msg_.clear();
        empty_msg_ = msg;
        bars_.clear();
        scatters_.clear();
        boxes_.clear();
        clearHover();
        update();
    }

    void setBarOrLineData(ChartType type, const QString& xLabel, const QString& yLabel,
                          std::vector<BarPoint> pts) {
        type_ = type;
        x_label_ = xLabel;
        y_label_ = yLabel;
        bars_ = std::move(pts);
        scatters_.clear();
        boxes_.clear();
        loading_ = false;
        error_msg_.clear();
        clearHover();
        update();
    }

    void setScatterData(const QString& xLabel, const QString& yLabel,
                        std::vector<ScatterPoint> pts) {
        type_ = ChartType::Scatter;
        x_label_ = xLabel;
        y_label_ = yLabel;
        scatters_ = std::move(pts);
        bars_.clear();
        boxes_.clear();
        loading_ = false;
        error_msg_.clear();
        clearHover();
        update();
    }

    void setBoxplotData(const QString& xLabel, const QString& yLabel,
                        std::vector<BoxplotItem> items) {
        type_ = ChartType::Boxplot;
        x_label_ = xLabel;
        y_label_ = yLabel;
        boxes_ = std::move(items);
        bars_.clear();
        scatters_.clear();
        loading_ = false;
        error_msg_.clear();
        clearHover();
        update();
    }

    [[nodiscard]] bool computeAutoHorizontalBars(const QRectF& targetRect) const {
        if (bars_.size() >= 6 || targetRect.height() < 300.0) return true;
        const QFontMetrics fm(ThemeManager::instance().captionFont(12, false));
        for (const auto& pt : bars_) {
            const QString lbl = pt.isNull ? QStringLiteral("NULL") : pt.label;
            if (fm.horizontalAdvance(lbl) > 54) return true;
        }
        return false;
    }

    [[nodiscard]] bool isHorizontalBarsActive() const {
        return (type_ == ChartType::Bar) && horizontal_bars_;
    }

    void renderToPainter(QPainter* painter, const QRectF& targetRect,
                         const QString& exportTitle = {},
                         const QString& exportSummary = {}) const {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        painter->fillRect(targetRect, p.bg_surface);

        double topOffset = 0.0;
        if (!exportTitle.isEmpty()) {
            const QFont tf = tm.uiFont(15, QFont::DemiBold);
            painter->setFont(tf);
            painter->setPen(p.text_primary);
            const QFontMetrics tfm(tf);
            const double titleW = std::min(targetRect.width() - 32.0,
                                           static_cast<double>(tfm.horizontalAdvance(exportTitle)) + 8.0);
            painter->drawText(QRectF(targetRect.left() + 16.0, targetRect.top() + 10.0,
                                     titleW, 22.0),
                              Qt::AlignLeft | Qt::AlignVCenter, exportTitle);
            if (!exportSummary.isEmpty() && targetRect.left() + 16.0 + titleW + 8.0 < targetRect.right() - 16.0) {
                painter->setFont(tm.captionFont(12, false));
                painter->setPen(p.text_muted);
                painter->drawText(QRectF(targetRect.left() + 16.0 + titleW + 4.0,
                                         targetRect.top() + 11.0,
                                         targetRect.right() - 16.0 - (targetRect.left() + 16.0 + titleW + 4.0),
                                         20.0),
                                  Qt::AlignLeft | Qt::AlignVCenter, exportSummary);
            }
            topOffset = 34.0;
        }

        if (loading_) {
            painter->setFont(tm.captionFont(12, false));
            painter->setPen(p.text_muted);
            painter->drawText(targetRect, Qt::AlignCenter, QStringLiteral("正在异步聚合图表数据…"));
            painter->restore();
            return;
        }

        if (!error_msg_.isEmpty()) {
            painter->setFont(tm.captionFont(12, false));
            painter->setPen(p.semantic_removed);
            painter->drawText(targetRect.adjusted(24, 24, -24, -16),
                              Qt::AlignCenter | Qt::TextWordWrap, error_msg_);
            painter->restore();
            return;
        }

        const bool noData = (type_ == ChartType::Scatter)
                                ? scatters_.empty()
                                : (type_ == ChartType::Boxplot ? boxes_.empty() : bars_.empty());
        if (noData) {
            painter->setFont(tm.captionFont(12, false));
            painter->setPen(p.text_muted);
            const QString msg = empty_msg_.isEmpty()
                                    ? QStringLiteral("请选择 X 轴与 Y 轴字段以绘制图表")
                                    : empty_msg_;
            painter->drawText(targetRect, Qt::AlignCenter, msg);
            painter->restore();
            return;
        }

        const double contentTop = targetRect.top() + topOffset;

        if (type_ == ChartType::Bar && isHorizontalBarsActive()) {
            paintHorizontalBarChart(painter, targetRect, contentTop, p, tm, isDark);
        } else {
            double topMargin = 22.0;
            if (type_ == ChartType::Boxplot) {
                paintBoxplotLegend(painter,
                                   QRectF(targetRect.left() + 16.0, contentTop + 2.0,
                                          targetRect.width() - 32.0, 20.0),
                                   p, tm);
                topMargin = 28.0;
            } else if (type_ == ChartType::Scatter) {
                bool hasGroups = false;
                for (const auto& sp : scatters_) {
                    if (!sp.group.isEmpty()) {
                        hasGroups = true;
                        break;
                    }
                }
                topMargin = hasGroups ? 28.0 : 14.0;
            } else if (type_ == ChartType::Line) {
                topMargin = 24.0;
            }

            const QRectF plot(targetRect.left() + 68.0, contentTop + topMargin,
                              targetRect.width() - 88.0,
                              targetRect.bottom() - (contentTop + topMargin) - 34.0);
            if (plot.width() < 40.0 || plot.height() < 40.0) {
                painter->restore();
                return;
            }
            if (type_ == ChartType::Bar) {
                paintVerticalBarChart(painter, plot, p, tm, isDark);
            } else if (type_ == ChartType::Line) {
                paintLineChart(painter, plot, p, tm, isDark);
            } else if (type_ == ChartType::Scatter) {
                paintScatterChart(painter, plot, contentTop, p, tm, isDark);
            } else if (type_ == ChartType::Boxplot) {
                paintBoxplotChart(painter, plot, p, tm, isDark);
            }
        }

        if (hovered_idx_ >= 0) {
            paintFloatingTooltip(painter, targetRect.adjusted(12.0, contentTop + 6.0, -12.0, -12.0),
                                 tm);
        }

        painter->restore();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        renderToPainter(&painter, QRectF(rect()));
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const QPointF pos = event->position();
        int nextHover = -1;

        if (type_ == ChartType::Bar || type_ == ChartType::Line) {
            for (int i = 0; i < static_cast<int>(bars_.size()); ++i) {
                if (bars_[static_cast<size_t>(i)].hitRect.contains(pos)) {
                    nextHover = i;
                    break;
                }
            }
        } else if (type_ == ChartType::Scatter) {
            double bestDist2 = 196.0;
            for (int i = 0; i < static_cast<int>(scatters_.size()); ++i) {
                const QPointF d = scatters_[static_cast<size_t>(i)].screenPos - pos;
                const double dist2 = d.x() * d.x() + d.y() * d.y();
                if (dist2 < bestDist2) {
                    bestDist2 = dist2;
                    nextHover = i;
                }
            }
        } else if (type_ == ChartType::Boxplot) {
            for (int i = 0; i < static_cast<int>(boxes_.size()); ++i) {
                if (boxes_[static_cast<size_t>(i)].hitRect.contains(pos)) {
                    nextHover = i;
                    break;
                }
            }
        }

        setCursor(nextHover >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (nextHover != hovered_idx_) {
            hovered_idx_ = nextHover;
            notifyHoverChanged();
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        clearHover();
        unsetCursor();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton || hovered_idx_ < 0 || !onElementClicked) {
            return;
        }
        if ((type_ == ChartType::Bar || type_ == ChartType::Line) &&
            hovered_idx_ < static_cast<int>(bars_.size())) {
            const auto& pt = bars_[static_cast<size_t>(hovered_idx_)];
            onElementClicked(pt.label, pt.isNull);
        } else if (type_ == ChartType::Scatter &&
                   hovered_idx_ < static_cast<int>(scatters_.size())) {
            const auto& pt = scatters_[static_cast<size_t>(hovered_idx_)];
            onElementClicked(pt.xRaw, false);
        } else if (type_ == ChartType::Boxplot &&
                   hovered_idx_ < static_cast<int>(boxes_.size())) {
            const auto& b = boxes_[static_cast<size_t>(hovered_idx_)];
            onElementClicked(b.label, b.isNull);
        }
    }

private:
    void clearHover() {
        if (hovered_idx_ != -1) {
            hovered_idx_ = -1;
            if (onElementHovered) onElementHovered({}, false, false);
            update();
        }
    }

    void notifyHoverChanged() {
        if (!onElementHovered) return;
        if (hovered_idx_ < 0) {
            onElementHovered({}, false, false);
            return;
        }
        if ((type_ == ChartType::Bar || type_ == ChartType::Line) &&
            hovered_idx_ < static_cast<int>(bars_.size())) {
            const auto& pt = bars_[static_cast<size_t>(hovered_idx_)];
            onElementHovered(pt.label, pt.isNull, true);
        } else if (type_ == ChartType::Scatter &&
                   hovered_idx_ < static_cast<int>(scatters_.size())) {
            const auto& pt = scatters_[static_cast<size_t>(hovered_idx_)];
            onElementHovered(pt.xRaw, false, true);
        } else if (type_ == ChartType::Boxplot &&
                   hovered_idx_ < static_cast<int>(boxes_.size())) {
            const auto& b = boxes_[static_cast<size_t>(hovered_idx_)];
            onElementHovered(b.label, b.isNull, true);
        }
    }

    void drawTextWithHalo(QPainter* painter, const QRectF& rect, Qt::Alignment align,
                          const QString& text, const QFont& font, const QColor& textCol,
                          const QColor& haloCol) const {
        painter->setPen(Qt::NoPen);
        painter->setBrush(haloCol);
        painter->drawRoundedRect(rect.adjusted(-2.0, -1.0, 2.0, 1.0), 2.5, 2.5);
        painter->setFont(font);
        painter->setPen(textCol);
        painter->drawText(rect, align, text);
    }

    // Quiet top-right vector inline legend (◆ 均值   ━ 中位数   ▭ Q1–Q3, 12px — zero Unicode box glyphs)
    void paintBoxplotLegend(QPainter* painter, const QRectF& area, const ThemePalette& p,
                            const ThemeManager& tm) const {
        const QFont f = tm.captionFont(12, false);
        const QFontMetrics fm(f);
        painter->setFont(f);

        const QString lblBox = QStringLiteral("Q1–Q3");
        const QString lblMed = QStringLiteral("中位数");
        const QString lblMean = QStringLiteral("均值");

        double curX = area.right();
        const double cy = area.center().y();

        // Vector-painted matte Prussian IQR rectangle
        const int wBox = fm.horizontalAdvance(lblBox);
        curX -= wBox;
        painter->setPen(p.text_secondary);
        painter->drawText(QRectF(curX, area.top(), wBox + 2, area.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, lblBox);
        curX -= 16.0;
        QColor bFill = p.accent;
        bFill.setAlpha(51); // 20% matte Prussian fill
        painter->setPen(QPen(p.accent, 1.25));
        painter->setBrush(bFill);
        painter->drawRoundedRect(QRectF(curX, cy - 4.5, 11.0, 9.0), 1.5, 1.5);

        // Vector-painted 2.2px Prussian median bar
        curX -= 18.0;
        const int wMed = fm.horizontalAdvance(lblMed);
        curX -= wMed;
        painter->setPen(p.text_secondary);
        painter->drawText(QRectF(curX, area.top(), wMed + 2, area.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, lblMed);
        curX -= 16.0;
        painter->setPen(QPen(p.accent, 2.2, Qt::SolidLine, Qt::RoundCap));
        painter->drawLine(QPointF(curX, cy), QPointF(curX + 11.0, cy));

        // Vector-painted 4.5px Editorial Vermilion mean diamond
        curX -= 18.0;
        const int wMean = fm.horizontalAdvance(lblMean);
        curX -= wMean;
        painter->setPen(p.text_secondary);
        painter->drawText(QRectF(curX, area.top(), wMean + 2, area.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, lblMean);
        curX -= 14.0;
        QPainterPath d;
        constexpr double dr = 4.2;
        const double dcx = curX + dr;
        d.moveTo(dcx, cy - dr);
        d.lineTo(dcx + dr, cy);
        d.lineTo(dcx, cy + dr);
        d.lineTo(dcx - dr, cy);
        d.closeSubpath();
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.semantic_removed);
        painter->drawPath(d);
    }

    void drawOpenGridAndYAxis(QPainter* painter, const QRectF& plot, const NiceScale& yScale,
                              const ThemePalette& p, const ThemeManager& tm, bool isDark) const {
        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        painter->setFont(tm.monoFont(12.0));
        double lastLabelY = std::numeric_limits<double>::infinity();
        for (double t : yScale.ticks) {
            const double ratio = (t - yScale.minVal) / span;
            const double y = plot.bottom() - ratio * plot.height();
            if (y < plot.top() - 1.0 || y > plot.bottom() + 1.0) continue;

            const bool isZero = (std::abs(t) < yScale.step * 1e-6);
            if (isZero) {
                painter->setPen(QPen(p.border_strong, 1.0));
            } else {
                QColor gridColor = p.border_hairline;
                gridColor.setAlpha(isDark ? 105 : 145);
                painter->setPen(makeDashedPen(gridColor, 1.0, {2.0, 3.0}));
            }
            painter->drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

            if (std::abs(lastLabelY - y) >= 20.0) {
                painter->setPen(p.text_muted);
                painter->drawText(QRectF(plot.left() - 62.0, y - 10.0, 54.0, 20.0),
                                  Qt::AlignRight | Qt::AlignVCenter, formatAxisNumber(t));
                lastLabelY = y;
            }
        }
        painter->setPen(QPen(p.border_strong, 1.0));
        painter->drawLine(plot.bottomLeft(), plot.bottomRight());
    }

    void drawCategoryXLabels(QPainter* painter, const QRectF& plot,
                             const std::vector<QString>& labels,
                             const ThemePalette& p, const ThemeManager& tm) const {
        const int n = static_cast<int>(labels.size());
        if (n == 0) return;
        const double slotW = plot.width() / static_cast<double>(n);
        const int step = std::max(1, static_cast<int>(std::ceil(68.0 / std::max(1.0, slotW))));

        const QFont f = tm.captionFont(12, false);
        const QFont fHover = tm.captionFont(12, true);
        const QFontMetrics fm(f);
        const int maxLabelW = std::max(36, static_cast<int>(slotW * step) - 8);

        for (int i = 0; i < n; i += step) {
            const bool isHover = (i == hovered_idx_);
            const double cx = plot.left() + (i + 0.5) * slotW;
            const QString txt =
                fm.elidedText(labels[static_cast<size_t>(i)], Qt::ElideRight, maxLabelW);
            painter->setFont(isHover ? fHover : f);
            painter->setPen(isHover ? p.text_primary : p.text_secondary);
            painter->drawText(QRectF(cx - maxLabelW * 0.5, plot.bottom() + 7.0, maxLabelW, 20.0),
                              Qt::AlignHCenter | Qt::AlignTop, txt);
        }
    }

    // 1. Economist Horizontal Ranked Bar Chart
    void paintHorizontalBarChart(QPainter* painter, const QRectF& targetRect, double contentTop,
                                 const ThemePalette& p, const ThemeManager& tm, bool isDark) const {
        const int n = static_cast<int>(bars_.size());
        if (n == 0) return;

        const QFont lblFont = tm.captionFont(12, true);
        const QFontMetrics lblFm(lblFont);
        int maxLblW = 58;
        double minV = 0.0;
        double maxV = 0.0;
        double maxPositive = 0.0;
        double sumAll = 0.0;
        double sumPositive = 0.0;
        int rank1Idx = 0;
        double bestVal = -std::numeric_limits<double>::infinity();

        for (int i = 0; i < n; ++i) {
            const auto& pt = bars_[static_cast<size_t>(i)];
            const QString lbl = pt.isNull ? QStringLiteral("NULL") : pt.label;
            maxLblW = std::max(maxLblW, lblFm.horizontalAdvance(lbl));
            minV = std::min(minV, pt.value);
            maxV = std::max(maxV, pt.value);
            if (pt.value > 0.0) {
                maxPositive = std::max(maxPositive, pt.value);
                sumPositive += pt.value;
            }
            if (pt.value > bestVal) {
                bestVal = pt.value;
                rank1Idx = i;
            }
            sumAll += pt.value;
        }
        const double meanVal = sumAll / static_cast<double>(n);
        const double labelGutter = std::clamp(static_cast<double>(maxLblW) + 26.0, 82.0, 148.0);
        const double rightAnnotMargin = 138.0;

        // Clean 24px headroom above bars for Editorial Vermilion mean label
        const double topPad = (show_mean_line_ && n >= 2) ? 24.0 : 10.0;
        const QRectF plot(targetRect.left() + labelGutter, contentTop + topPad,
                          std::max(80.0, targetRect.width() - labelGutter - rightAnnotMargin),
                          std::max(50.0, targetRect.bottom() - (contentTop + topPad) - 30.0));

        const NiceScale xScale = computeNiceScale(minV, maxV, 4, /*includeZero=*/true);
        const double span = std::max(1e-12, xScale.maxVal - xScale.minVal);
        auto xOf = [&](double v) {
            return plot.left() + ((v - xScale.minVal) / span) * plot.width();
        };
        const double zeroX = xOf(0.0);

        // Whisper vertical gridlines + 12px mono bottom ticks (collision-guarded)
        painter->setFont(tm.monoFont(12.0));
        double lastTickX = -1e9;
        for (double t : xScale.ticks) {
            const double gx = xOf(t);
            if (gx < plot.left() - 1.0 || gx > plot.right() + 1.0) continue;
            const bool isZero = (std::abs(t) < xScale.step * 1e-6);
            if (isZero) {
                painter->setPen(QPen(p.border_strong, 1.0));
            } else {
                QColor gCol = p.border_hairline;
                gCol.setAlpha(isDark ? 85 : 120);
                painter->setPen(makeDashedPen(gCol, 1.0, {2.0, 3.0}));
            }
            painter->drawLine(QPointF(gx, plot.top()), QPointF(gx, plot.bottom()));

            if (gx - lastTickX >= 58.0) {
                painter->setPen(p.text_muted);
                painter->drawText(QRectF(gx - 34.0, plot.bottom() + 6.0, 68.0, 18.0),
                                  Qt::AlignHCenter | Qt::AlignTop, formatAxisNumber(t));
                lastTickX = gx;
            }
        }

        const double slotH = plot.height() / static_cast<double>(n);
        const double barH = std::clamp(slotH * 0.56, 8.0, 22.0);
        const bool anyHovered = (hovered_idx_ >= 0);
        const QColor railCol = isDark ? QColor(255, 255, 255, 10) : QColor(24, 23, 21, 8);

        struct TipLabelJob {
            QString text;
            QRectF rect;
            QFont font;
            QColor color;
            Qt::Alignment align;
            bool isHover = false;
        };
        std::vector<TipLabelJob> tipLabels;
        tipLabels.reserve(static_cast<size_t>(n));

        for (int i = 0; i < n; ++i) {
            auto& pt = bars_[static_cast<size_t>(i)];
            const double rowTop = plot.top() + i * slotH;
            const double cy = rowTop + slotH * 0.5;
            const double valX = xOf(pt.value);
            const double leftX = std::min(zeroX, valX);
            const double barW = std::max(2.0, std::abs(valX - zeroX));

            // Full-row Fitts's Law hit target
            pt.hitRect = QRectF(targetRect.left() + 12.0, rowTop,
                                targetRect.width() - 24.0, slotH);
            pt.anchor = QPointF(valX, cy);

            const bool isHover = (i == hovered_idx_);
            const bool isRank1 = (i == rank1Idx);
            if (isHover) {
                QColor rowWash = p.bg_hover;
                rowWash.setAlphaF(isDark ? 0.40 : 0.58);
                painter->setPen(Qt::NoPen);
                painter->setBrush(rowWash);
                painter->drawRoundedRect(pt.hitRect.adjusted(0.0, 1.0, 0.0, -1.0), 4.0, 4.0);
            }

            // Right-aligned >= 12px category label on left
            const QString lbl = pt.isNull ? QStringLiteral("NULL") : pt.label;
            const QFont lf = tm.captionFont(12, isHover || (isRank1 && !anyHovered));
            painter->setFont(lf);
            QColor lblCol = (isHover || (isRank1 && !anyHovered)) ? p.text_primary : p.text_secondary;
            if (anyHovered && !isHover) lblCol.setAlphaF(0.42);
            painter->setPen(lblCol);
            painter->drawText(QRectF(targetRect.left() + 14.0, rowTop,
                                     labelGutter - 26.0, slotH),
                              Qt::AlignRight | Qt::AlignVCenter,
                              QFontMetrics(lf).elidedText(lbl, Qt::ElideRight,
                                                          static_cast<int>(labelGutter - 26.0)));

            // Whisper 3% neutral track rail (alpha 8 Light / alpha 10 Dark)
            painter->setPen(Qt::NoPen);
            painter->setBrush(railCol);
            painter->drawRoundedRect(QRectF(plot.left(), cy - barH * 0.5, plot.width(), barH),
                                     2.0, 2.0);

            // Economist Focus + Context matte pigment
            const QColor barCol = computeEconomistBarColor(i, rank1Idx, n, pt.value, meanVal,
                                                           maxPositive, isHover, anyHovered, p);

            const QRectF barRect(leftX, cy - barH * 0.5, barW, barH);
            const double rad =
                std::min(2.0, std::min(barRect.width() * 0.4, barRect.height() * 0.4));
            QPainterPath path;
            if (pt.value >= 0.0) {
                path.moveTo(barRect.topLeft());
                path.lineTo(barRect.right() - rad, barRect.top());
                path.quadTo(barRect.topRight(), QPointF(barRect.right(), barRect.top() + rad));
                path.lineTo(barRect.right(), barRect.bottom() - rad);
                path.quadTo(barRect.bottomRight(),
                            QPointF(barRect.right() - rad, barRect.bottom()));
                path.lineTo(barRect.bottomLeft());
                path.closeSubpath();
            } else {
                path.moveTo(barRect.topRight());
                path.lineTo(barRect.left() + rad, barRect.top());
                path.quadTo(barRect.topLeft(), QPointF(barRect.left(), barRect.top() + rad));
                path.lineTo(barRect.left(), barRect.bottom() - rad);
                path.quadTo(barRect.bottomLeft(),
                            QPointF(barRect.left() + rad, barRect.bottom()));
                path.lineTo(barRect.bottomRight());
                path.closeSubpath();
            }
            painter->setPen(Qt::NoPen);
            painter->setBrush(barCol);
            painter->drawPath(path);

            // Queue inline value (+ share on hover) to paint cleanly ABOVE Vermilion mean rule
            QString valStr = formatAxisNumber(pt.value);
            if (isHover && pt.value >= 0.0 && sumPositive > 1e-9) {
                const double pct = 100.0 * pt.value / sumPositive;
                valStr += QStringLiteral("  %1%").arg(QString::number(pct, 'f', 1));
            }
            const QFont vf = tm.monoFont(12.0, isHover || (isRank1 && !anyHovered));
            QColor valCol = (isHover || (isRank1 && !anyHovered)) ? p.text_primary : p.text_secondary;
            if (anyHovered && !isHover) valCol.setAlphaF(0.38);
            const QFontMetrics vfm(vf);
            const double textW = std::min(rightAnnotMargin - 10.0,
                                          static_cast<double>(vfm.horizontalAdvance(valStr)) + 4.0);
            const double textH = 18.0;
            const double annotX = (pt.value >= 0.0)
                                      ? (barRect.right() + 8.0)
                                      : std::max(plot.left() + 4.0, barRect.left() - 8.0 - textW);
            tipLabels.push_back(TipLabelJob{
                valStr,
                QRectF(annotX, cy - textH * 0.5, textW, textH),
                vf,
                valCol,
                (pt.value >= 0.0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter,
                isHover,
            });
        }

        // Crisp 1px vertical zero-spine
        painter->setPen(QPen(p.border_strong, 1.0));
        painter->drawLine(QPointF(zeroX, plot.top()), QPointF(zeroX, plot.bottom()));

        // Razor-thin dashed Editorial Vermilion Mean Rule (plain Vermilion captionFont(12, true), NO pill)
        if (show_mean_line_ && n >= 2 && std::isfinite(meanVal)) {
            const double mx = xOf(meanVal);
            if (mx >= plot.left() && mx <= plot.right()) {
                QColor meanLine = p.semantic_removed;
                meanLine.setAlpha(215);
                painter->setPen(makeDashedPen(meanLine, 1.0, {4.0, 3.0}));
                painter->drawLine(QPointF(mx, plot.top() - 2.0), QPointF(mx, plot.bottom()));

                const QString mLbl = QStringLiteral("均值 %1").arg(formatAxisNumber(meanVal));
                const QFont mf = tm.captionFont(12, true);
                const QFontMetrics mfm(mf);
                const double mw = static_cast<double>(mfm.horizontalAdvance(mLbl)) + 6.0;
                const double lx = std::clamp(mx - mw * 0.5, plot.left(),
                                             std::max(plot.left(), targetRect.right() - mw - 12.0));
                painter->setFont(mf);
                painter->setPen(p.semantic_removed);
                painter->drawText(QRectF(lx, plot.top() - 21.0, mw, 18.0), Qt::AlignCenter, mLbl);
            }
        }

        // Paint bar tip values with tight 2px halo so mean hairline never slices digits
        const QColor hoverHalo = isDark ? QColor("#242421") : QColor("#F3F2EE");
        for (const auto& job : tipLabels) {
            drawTextWithHalo(painter, job.rect, job.align, job.text, job.font, job.color,
                             job.isHover ? hoverHalo : p.bg_surface);
        }
    }

    // 2. Vertical Ranked Bar Chart
    void paintVerticalBarChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                               const ThemeManager& tm, bool isDark) const {
        const int n = static_cast<int>(bars_.size());
        if (n == 0) return;

        double minV = 0.0;
        double maxV = 0.0;
        double maxPositive = 0.0;
        double sumAll = 0.0;
        double sumPositive = 0.0;
        int rank1Idx = 0;
        double bestVal = -std::numeric_limits<double>::infinity();

        for (int i = 0; i < n; ++i) {
            const auto& pt = bars_[static_cast<size_t>(i)];
            minV = std::min(minV, pt.value);
            maxV = std::max(maxV, pt.value);
            if (pt.value > 0.0) {
                maxPositive = std::max(maxPositive, pt.value);
                sumPositive += pt.value;
            }
            if (pt.value > bestVal) {
                bestVal = pt.value;
                rank1Idx = i;
            }
            sumAll += pt.value;
        }
        const double meanVal = sumAll / static_cast<double>(n);

        const NiceScale yScale = computeNiceScale(minV, maxV, 4, /*includeZero=*/true);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        const double zeroY = plot.bottom() - ((0.0 - yScale.minVal) / span) * plot.height();
        const double slotW = plot.width() / static_cast<double>(n);
        const double barW = std::clamp(slotW * 0.44, 10.0, 38.0);
        const bool anyHovered = (hovered_idx_ >= 0);
        const QColor railCol = isDark ? QColor(255, 255, 255, 10) : QColor(24, 23, 21, 8);

        std::vector<QString> labels;
        labels.reserve(bars_.size());

        struct TopLabelJob {
            QString text;
            QRectF rect;
            QFont font;
            QColor color;
        };
        std::vector<TopLabelJob> topLabels;

        for (int i = 0; i < n; ++i) {
            auto& pt = bars_[static_cast<size_t>(i)];
            labels.push_back(pt.isNull ? QStringLiteral("NULL") : pt.label);

            const double cx = plot.left() + (i + 0.5) * slotW;
            const double valY = plot.bottom() - ((pt.value - yScale.minVal) / span) * plot.height();
            const double topY = std::min(zeroY, valY);
            const double h = std::max(2.0, std::abs(zeroY - valY));

            pt.hitRect = QRectF(plot.left() + i * slotW, plot.top(), slotW, plot.height());
            pt.anchor = QPointF(cx, valY);

            const bool isHover = (i == hovered_idx_);
            const bool isRank1 = (i == rank1Idx);

            // Whisper 3% neutral track rail
            painter->setPen(Qt::NoPen);
            painter->setBrush(railCol);
            painter->drawRoundedRect(QRectF(cx - barW * 0.5, plot.top(), barW, plot.height()),
                                     2.0, 2.0);

            const QColor barCol = computeEconomistBarColor(i, rank1Idx, n, pt.value, meanVal,
                                                           maxPositive, isHover, anyHovered, p);

            const QRectF barRect(cx - barW * 0.5, topY, barW, h);
            const double rad =
                std::min(2.0, std::min(barRect.width() * 0.4, barRect.height() * 0.4));
            QPainterPath barPath;
            if (pt.value >= 0.0) {
                barPath.moveTo(barRect.bottomLeft());
                barPath.lineTo(barRect.left(), barRect.top() + rad);
                barPath.quadTo(barRect.topLeft(), QPointF(barRect.left() + rad, barRect.top()));
                barPath.lineTo(barRect.right() - rad, barRect.top());
                barPath.quadTo(barRect.topRight(),
                               QPointF(barRect.right(), barRect.top() + rad));
                barPath.lineTo(barRect.bottomRight());
                barPath.closeSubpath();
            } else {
                barPath.moveTo(barRect.topLeft());
                barPath.lineTo(barRect.topRight());
                barPath.lineTo(barRect.right(), barRect.bottom() - rad);
                barPath.quadTo(barRect.bottomRight(),
                               QPointF(barRect.right() - rad, barRect.bottom()));
                barPath.lineTo(barRect.left() + rad, barRect.bottom());
                barPath.quadTo(barRect.bottomLeft(),
                               QPointF(barRect.left(), barRect.bottom() - rad));
                barPath.closeSubpath();
            }
            painter->setPen(Qt::NoPen);
            painter->setBrush(barCol);
            painter->drawPath(barPath);

            if (isHover || n <= 10) {
                QString valStr = formatAxisNumber(pt.value);
                if (isHover && pt.value >= 0.0 && sumPositive > 1e-9) {
                    valStr += QStringLiteral("  %1%")
                                  .arg(QString::number(100.0 * pt.value / sumPositive, 'f', 1));
                }
                const QFont vf = tm.monoFont(12.0, isHover || (isRank1 && !anyHovered));
                const QFontMetrics vfm(vf);
                const double w = static_cast<double>(vfm.horizontalAdvance(valStr)) + 4.0;
                QColor vc = (isHover || (isRank1 && !anyHovered)) ? p.text_primary : p.text_secondary;
                if (anyHovered && !isHover) vc.setAlphaF(0.38);
                const double labelY = (pt.value >= 0.0) ? (topY - 20.0) : (topY + h + 4.0);
                topLabels.push_back(TopLabelJob{
                    valStr,
                    QRectF(cx - w * 0.5, labelY, w, 18.0),
                    vf,
                    vc,
                });
            }
        }

        // Razor-thin dashed Editorial Vermilion Mean Rule
        if (show_mean_line_ && n >= 2 && std::isfinite(meanVal)) {
            const double my = plot.bottom() - ((meanVal - yScale.minVal) / span) * plot.height();
            if (my >= plot.top() && my <= plot.bottom()) {
                QColor meanLine = p.semantic_removed;
                meanLine.setAlpha(215);
                painter->setPen(makeDashedPen(meanLine, 1.0, {4.0, 3.0}));
                painter->drawLine(QPointF(plot.left(), my), QPointF(plot.right(), my));

                const QString mLbl = QStringLiteral("均值 %1").arg(formatAxisNumber(meanVal));
                const QFont mf = tm.captionFont(12, true);
                const QFontMetrics mfm(mf);
                const double mw = static_cast<double>(mfm.horizontalAdvance(mLbl)) + 4.0;
                drawTextWithHalo(painter, QRectF(plot.right() - mw, my - 20.0, mw, 18.0),
                                 Qt::AlignRight | Qt::AlignVCenter, mLbl, mf, p.semantic_removed,
                                 p.bg_surface);
            }
        }

        for (const auto& job : topLabels) {
            drawTextWithHalo(painter, job.rect, Qt::AlignCenter, job.text, job.font, job.color,
                             p.bg_surface);
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    // 3. Editorial Area-Line (Fritsch-Carlson Monotone Cubic Spline + 10%->0% Fade + Min/Max)
    void paintLineChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                        const ThemeManager& tm, bool isDark) const {
        const int n = static_cast<int>(bars_.size());
        if (n == 0) return;

        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();
        int minIdx = 0;
        int maxIdx = 0;
        double sumAll = 0.0;
        for (int i = 0; i < n; ++i) {
            const double v = bars_[static_cast<size_t>(i)].value;
            if (v < minV) {
                minV = v;
                minIdx = i;
            }
            if (v > maxV) {
                maxV = v;
                maxIdx = i;
            }
            sumAll += v;
        }
        const double meanVal = sumAll / static_cast<double>(n);

        const NiceScale yScale = computeNiceScale(minV, maxV, 4, false);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        const double slotW = plot.width() / static_cast<double>(n);

        std::vector<QPointF> screenPts;
        std::vector<QString> labels;
        screenPts.reserve(bars_.size());
        labels.reserve(bars_.size());

        for (int i = 0; i < n; ++i) {
            auto& pt = bars_[static_cast<size_t>(i)];
            labels.push_back(pt.isNull ? QStringLiteral("NULL") : pt.label);
            const double cx = plot.left() + (i + 0.5) * slotW;
            const double cy = plot.bottom() - ((pt.value - yScale.minVal) / span) * plot.height();
            screenPts.emplace_back(cx, cy);
            pt.hitRect = QRectF(plot.left() + i * slotW, plot.top(), slotW, plot.height());
            pt.anchor = QPointF(cx, cy);
        }

        // Optional Editorial Vermilion Mean Rule behind spline
        double meanLabelY = -1.0;
        QRectF meanLabelRect;
        if (show_mean_line_ && n >= 2 && std::isfinite(meanVal)) {
            const double my = plot.bottom() - ((meanVal - yScale.minVal) / span) * plot.height();
            if (my >= plot.top() && my <= plot.bottom()) {
                QColor meanLine = p.semantic_removed;
                meanLine.setAlpha(205);
                painter->setPen(makeDashedPen(meanLine, 1.0, {4.0, 3.0}));
                painter->drawLine(QPointF(plot.left(), my), QPointF(plot.right(), my));

                const QString mLbl = QStringLiteral("均值 %1").arg(formatAxisNumber(meanVal));
                const QFont mf = tm.captionFont(12, true);
                const QFontMetrics mfm(mf);
                const double mw = static_cast<double>(mfm.horizontalAdvance(mLbl)) + 4.0;
                meanLabelY = my - 20.0;
                meanLabelRect = QRectF(plot.right() - mw, meanLabelY, mw, 18.0);
                drawTextWithHalo(painter, meanLabelRect, Qt::AlignRight | Qt::AlignVCenter, mLbl,
                                 mf, p.semantic_removed, p.bg_surface);
            }
        }

        if (screenPts.size() >= 2) {
            const QPainterPath splinePath = buildMonotoneCubicSpline(screenPts);

            // Subtle 10% -> 0% vertical flat-fade wash in Prussian Ink
            QPainterPath areaPath = splinePath;
            areaPath.lineTo(screenPts.back().x(), plot.bottom());
            areaPath.lineTo(screenPts.front().x(), plot.bottom());
            areaPath.closeSubpath();

            QLinearGradient washGrad(plot.left(), plot.top(), plot.left(), plot.bottom());
            QColor topCol = p.accent;
            topCol.setAlphaF(0.10);
            QColor botCol = p.accent;
            botCol.setAlphaF(0.0);
            washGrad.setColorAt(0.0, topCol);
            washGrad.setColorAt(1.0, botCol);
            painter->setPen(Qt::NoPen);
            painter->setBrush(washGrad);
            painter->drawPath(areaPath);

            // Crisp 2px Prussian Ink monotone cubic spline
            painter->setPen(QPen(p.accent, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(splinePath);
        } else {
            painter->setPen(QPen(p.bg_surface, 1.5));
            painter->setBrush(p.accent);
            painter->drawEllipse(screenPts[0], 4.0, 4.0);
        }

        // Crisp Min / Max direct annotations (12px mono, cleanly offset from spline & baseline)
        if (n >= 2 && maxV > minV) {
            const QFont extFont = tm.monoFont(12.0, true);
            const QFontMetrics extFm(extFont);
            auto drawExtremum = [&](int idx, bool isMax) {
                if (idx == hovered_idx_) return;
                const QPointF pt = screenPts[static_cast<size_t>(idx)];
                painter->setPen(QPen(p.bg_surface, 1.5));
                painter->setBrush(p.accent);
                painter->drawEllipse(pt, 3.5, 3.5);

                const QString lbl = formatAxisNumber(bars_[static_cast<size_t>(idx)].value);
                const double w = static_cast<double>(extFm.horizontalAdvance(lbl)) + 6.0;
                double lx = std::clamp(pt.x() - w * 0.5, plot.left() + 2.0,
                                       std::max(plot.left() + 2.0, plot.right() - w - 2.0));
                double ly = 0.0;
                if (isMax) {
                    ly = std::max(plot.top() - 21.0, pt.y() - 24.0);
                } else if (pt.y() + 24.0 <= plot.bottom() - 2.0) {
                    ly = pt.y() + 6.0;
                } else {
                    // Near bottom baseline: place cleanly to left of the point if on right half
                    ly = std::max(plot.top() + 2.0, pt.y() - 20.0);
                    if (idx == n - 1 && pt.x() - w - 10.0 >= plot.left() + 2.0) {
                        lx = pt.x() - w - 10.0;
                    }
                }
                const QRectF candRect(lx, ly, w, 18.0);
                if (meanLabelY >= 0.0 && candRect.intersects(meanLabelRect)) {
                    ly = std::max(plot.top() - 21.0, meanLabelRect.top() - 20.0);
                }
                drawTextWithHalo(painter, QRectF(lx, ly, w, 18.0), Qt::AlignCenter, lbl, extFont,
                                 p.text_primary, p.bg_surface);
            };
            drawExtremum(maxIdx, true);
            if (minIdx != maxIdx) {
                drawExtremum(minIdx, false);
            }
        }

        // Single-ring focus dot & vertical hairline on hover
        if (hovered_idx_ >= 0 && hovered_idx_ < n) {
            const QPointF hp = screenPts[static_cast<size_t>(hovered_idx_)];
            QColor guide = p.accent;
            guide.setAlpha(155);
            painter->setPen(makeDashedPen(guide, 1.0, {3.0, 3.0}));
            painter->drawLine(QPointF(hp.x(), plot.top()), QPointF(hp.x(), plot.bottom()));

            // Outer paper collar + crisp single Prussian ring
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_surface);
            painter->drawEllipse(hp, 6.8, 6.8);
            painter->setPen(QPen(p.accent, 2.0));
            painter->setBrush(p.bg_surface);
            painter->drawEllipse(hp, 4.8, 4.8);
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    // 4. Ringed Scatter + Optional Thin Dashed Graphite OLS Trendline + R^2
    void paintScatterChart(QPainter* painter, const QRectF& plot, double contentTop,
                           const ThemePalette& p, const ThemeManager& tm, bool isDark) const {
        double minX = std::numeric_limits<double>::infinity();
        double maxX = -std::numeric_limits<double>::infinity();
        double minY = std::numeric_limits<double>::infinity();
        double maxY = -std::numeric_limits<double>::infinity();
        double sumX = 0.0;
        double sumY = 0.0;

        for (const auto& pt : scatters_) {
            minX = std::min(minX, pt.x);
            maxX = std::max(maxX, pt.x);
            minY = std::min(minY, pt.y);
            maxY = std::max(maxY, pt.y);
            sumX += pt.x;
            sumY += pt.y;
        }
        const NiceScale xScale = computeNiceScale(minX, maxX, 5, false);
        const NiceScale yScale = computeNiceScale(minY, maxY, 4, false);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double xSpan = std::max(1e-12, xScale.maxVal - xScale.minVal);
        const double ySpan = std::max(1e-12, yScale.maxVal - yScale.minVal);
        auto xOf = [&](double v) {
            return plot.left() + ((v - xScale.minVal) / xSpan) * plot.width();
        };
        auto yOf = [&](double v) {
            return plot.bottom() - ((v - yScale.minVal) / ySpan) * plot.height();
        };

        painter->setFont(tm.monoFont(12.0));
        double lastTickX = -1e9;
        for (double tx : xScale.ticks) {
            const double x = xOf(tx);
            if (x < plot.left() - 1.0 || x > plot.right() + 1.0) continue;
            QColor gx = p.border_hairline;
            gx.setAlpha(isDark ? 90 : 130);
            painter->setPen(makeDashedPen(gx, 1.0, {2.0, 3.0}));
            painter->drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));

            if (x - lastTickX >= 60.0) {
                painter->setPen(p.text_muted);
                painter->drawText(QRectF(x - 34.0, plot.bottom() + 6.0, 68.0, 18.0),
                                  Qt::AlignHCenter | Qt::AlignTop, formatAxisNumber(tx));
                lastTickX = x;
            }
        }

        // Translucent ringed mineral dots (32% fill + 1.4px crisp stroke)
        std::unordered_map<std::string, int> groupColorIdx;
        std::vector<std::pair<QString, int>> groupLegendOrder;
        const bool anyHovered = (hovered_idx_ >= 0);

        for (int i = 0; i < static_cast<int>(scatters_.size()); ++i) {
            auto& pt = scatters_[static_cast<size_t>(i)];
            pt.screenPos = QPointF(xOf(pt.x), yOf(pt.y));

            int colorIdx = 0;
            if (!pt.group.isEmpty()) {
                const std::string gKey = pt.group.toStdString();
                auto it = groupColorIdx.find(gKey);
                if (it == groupColorIdx.end()) {
                    colorIdx = static_cast<int>(groupColorIdx.size()) % 6;
                    groupColorIdx.emplace(gKey, colorIdx);
                    groupLegendOrder.emplace_back(pt.group, colorIdx);
                } else {
                    colorIdx = it->second;
                }
            }

            const bool isHover = (i == hovered_idx_);
            const QColor base = p.chart_series[static_cast<size_t>(colorIdx)];
            QColor fill = base;
            fill.setAlphaF(isHover ? 0.85 : (anyHovered ? 0.12 : 0.32));
            QColor stroke = isHover ? p.text_primary : base;
            stroke.setAlphaF(isHover ? 1.0 : (anyHovered ? 0.26 : 0.92));

            painter->setPen(QPen(stroke, isHover ? 2.0 : 1.4));
            painter->setBrush(fill);
            const double rad = isHover ? 6.0 : 4.2;
            painter->drawEllipse(pt.screenPos, rad, rad);
        }

        // Optional thin dashed graphite OLS linear trendline + quiet R² = 0.xx annotation
        if (show_trend_line_ && scatters_.size() >= 3) {
            const double nD = static_cast<double>(scatters_.size());
            const double meanX = sumX / nD;
            const double meanY = sumY / nD;
            double sxx = 0.0;
            double syy = 0.0;
            double sxy = 0.0;
            for (const auto& pt : scatters_) {
                const double dx = pt.x - meanX;
                const double dy = pt.y - meanY;
                sxx += dx * dx;
                syy += dy * dy;
                sxy += dx * dy;
            }
            if (sxx > 1e-12) {
                const double slope = sxy / sxx;
                const double intercept = meanY - slope * meanX;
                const double r2 =
                    (syy > 1e-12) ? std::clamp((sxy * sxy) / (sxx * syy), 0.0, 1.0) : 0.0;

                const QPointF pStart(xOf(minX), yOf(slope * minX + intercept));
                const QPointF pEnd(xOf(maxX), yOf(slope * maxX + intercept));
                if (const auto clipped = clipSegmentToRect(pStart, pEnd, plot)) {
                    QColor trendCol = p.text_secondary;
                    trendCol.setAlpha(isDark ? 195 : 175);
                    painter->setPen(makeDashedPen(trendCol, 1.25, {5.0, 4.0}));
                    painter->drawLine(clipped->first, clipped->second);

                    const QString r2Text =
                        QStringLiteral("R² = %1").arg(QString::number(r2, 'f', 2));
                    const QFont rf = tm.monoFont(12.0, false);
                    const QFontMetrics rfm(rf);
                    const double rw = static_cast<double>(rfm.horizontalAdvance(r2Text)) + 6.0;
                    const QPointF anchor =
                        (clipped->second.x() >= clipped->first.x()) ? clipped->second : clipped->first;
                    const double rx = std::clamp(anchor.x() - rw - 10.0, plot.left() + 6.0,
                                                 std::max(plot.left() + 6.0, plot.right() - rw - 6.0));
                    const double ry = std::clamp(anchor.y() - 26.0, plot.top() + 2.0,
                                                 std::max(plot.top() + 2.0, plot.bottom() - 22.0));
                    drawTextWithHalo(painter, QRectF(rx, ry, rw, 18.0),
                                     Qt::AlignRight | Qt::AlignVCenter, r2Text, rf,
                                     p.text_secondary, p.bg_surface);
                }
            }
        }

        // Hover crosshair hairlines
        if (hovered_idx_ >= 0 && hovered_idx_ < static_cast<int>(scatters_.size())) {
            const QPointF sp = scatters_[static_cast<size_t>(hovered_idx_)].screenPos;
            QColor cross = p.accent;
            cross.setAlpha(145);
            painter->setPen(makeDashedPen(cross, 1.0, {3.0, 3.0}));
            painter->drawLine(QPointF(sp.x(), plot.top()), QPointF(sp.x(), plot.bottom()));
            painter->drawLine(QPointF(plot.left(), sp.y()), QPointF(plot.right(), sp.y()));
        }

        // Top-right ringed mineral group legend (12px)
        if (!groupLegendOrder.empty()) {
            const QFont legFont = tm.captionFont(12, false);
            painter->setFont(legFont);
            const QFontMetrics fm(legFont);
            double curX = plot.right();
            const double legY = contentTop + 3.0;
            for (auto it = groupLegendOrder.rbegin(); it != groupLegendOrder.rend(); ++it) {
                const QString& lbl = it->first;
                const int cIdx = it->second;
                const double w = static_cast<double>(fm.horizontalAdvance(lbl)) + 20.0;
                if (curX - w < plot.left()) break;
                curX -= w;

                const QColor base = p.chart_series[static_cast<size_t>(cIdx)];
                QColor fill = base;
                fill.setAlphaF(0.32);
                painter->setPen(QPen(base, 1.3));
                painter->setBrush(fill);
                painter->drawEllipse(QPointF(curX + 5.0, legY + 9.0), 3.6, 3.6);

                painter->setPen(p.text_secondary);
                painter->drawText(QRectF(curX + 13.0, legY, w - 13.0, 18.0),
                                  Qt::AlignLeft | Qt::AlignVCenter, lbl);
                curX -= 10.0;
            }
        }
    }

    // 5. Tufte Boxplot (20% Prussian IQR + 2.2px Median + 4.5px Vermilion Diamond + Hollow Outliers)
    void paintBoxplotChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                           const ThemeManager& tm, bool isDark) const {
        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();
        for (const auto& b : boxes_) {
            minV = std::min({minV, b.minV, b.whiskerLo});
            maxV = std::max({maxV, b.maxV, b.whiskerHi});
            for (double ov : b.outliers) {
                minV = std::min(minV, ov);
                maxV = std::max(maxV, ov);
            }
        }
        const NiceScale yScale = computeNiceScale(minV, maxV, 4, false);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        auto yOf = [&](double v) {
            return plot.bottom() - ((v - yScale.minVal) / span) * plot.height();
        };

        const int n = static_cast<int>(boxes_.size());
        const double slotW = plot.width() / static_cast<double>(std::max(1, n));
        const double boxW = std::clamp(slotW * 0.34, 16.0, 40.0);
        const double capW = boxW * 0.44;
        const bool anyHovered = (hovered_idx_ >= 0);

        std::vector<QString> labels;
        labels.reserve(boxes_.size());

        for (int i = 0; i < n; ++i) {
            auto& b = boxes_[static_cast<size_t>(i)];
            labels.push_back(b.isNull ? QStringLiteral("NULL") : b.label);

            const double cx = plot.left() + (i + 0.5) * slotW;
            const double yWLo = yOf(b.whiskerLo);
            const double yQ1 = yOf(b.q1);
            const double yMed = yOf(b.median);
            const double yQ3 = yOf(b.q3);
            const double yWHi = yOf(b.whiskerHi);
            const double yMean = yOf(b.mean);

            b.hitRect = QRectF(plot.left() + i * slotW, plot.top(), slotW, plot.height());
            b.anchor = QPointF(cx, std::min(yWHi, yOf(b.maxV)));

            const bool isHover = (i == hovered_idx_);
            const qreal dim = (anyHovered && !isHover) ? 0.24 : 1.0;

            // Fine whiskers + horizontal caps
            QColor whiskerCol = isHover ? p.accent : p.text_secondary;
            whiskerCol.setAlphaF(whiskerCol.alphaF() * dim);
            painter->setPen(QPen(whiskerCol, 1.25, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(QPointF(cx, yWHi), QPointF(cx, yQ3));
            painter->drawLine(QPointF(cx, yQ1), QPointF(cx, yWLo));
            painter->drawLine(QPointF(cx - capW * 0.5, yWHi), QPointF(cx + capW * 0.5, yWHi));
            painter->drawLine(QPointF(cx - capW * 0.5, yWLo), QPointF(cx + capW * 0.5, yWLo));

            // Hollow outlier circles outside Tukey fences
            if (!b.outliers.empty()) {
                QColor outStroke = isHover ? p.accent : p.text_secondary;
                outStroke.setAlphaF(0.85 * dim);
                painter->setPen(QPen(outStroke, 1.25));
                painter->setBrush(p.bg_surface);
                for (double ov : b.outliers) {
                    const double oy = yOf(ov);
                    painter->drawEllipse(QPointF(cx, oy), 3.1, 3.1);
                }
            }

            // Matte Prussian IQR box (20% fill + 1.25px stroke, 2px architectural corners)
            const double boxTop = std::min(yQ3, yQ1);
            const double boxH = std::max(3.0, std::abs(yQ1 - yQ3));
            QColor boxFill = p.accent;
            boxFill.setAlphaF(0.20 * dim);
            QColor boxStroke = p.accent;
            boxStroke.setAlphaF(dim);
            painter->setPen(QPen(boxStroke, 1.25));
            painter->setBrush(boxFill);
            painter->drawRoundedRect(QRectF(cx - boxW * 0.5, boxTop, boxW, boxH), 2.0, 2.0);

            // Crisp 2.2px Median bar
            painter->setPen(QPen(boxStroke, 2.2, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(QPointF(cx - boxW * 0.5 + 1.5, yMed),
                              QPointF(cx + boxW * 0.5 - 1.5, yMed));

            // 4.5px Editorial Vermilion Mean diamond (◆)
            QPainterPath diamond;
            const double dr = isHover ? 5.2 : 4.5;
            diamond.moveTo(cx, yMean - dr);
            diamond.lineTo(cx + dr, yMean);
            diamond.lineTo(cx, yMean + dr);
            diamond.lineTo(cx - dr, yMean);
            diamond.closeSubpath();
            QColor meanCol = p.semantic_removed;
            meanCol.setAlphaF(dim);
            painter->setPen(QPen(p.bg_surface, 1.1));
            painter->setBrush(meanCol);
            painter->drawPath(diamond);
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    // Matte Heavy-Stock Floating Tooltip Card (paintFloatingSheet, exact value + share + % vs 均值)
    void paintFloatingTooltip(QPainter* painter, const QRectF& bounds,
                              const ThemeManager& tm) const {
        const auto& pal = tm.palette();
        QString header;
        QStringList lines;
        QPointF anchor;

        if ((type_ == ChartType::Bar || type_ == ChartType::Line) &&
            hovered_idx_ < static_cast<int>(bars_.size())) {
            const auto& pt = bars_[static_cast<size_t>(hovered_idx_)];
            double sumAll = 0.0;
            double sumPositive = 0.0;
            for (const auto& item : bars_) {
                sumAll += item.value;
                if (item.value > 0.0) sumPositive += item.value;
            }
            const double meanVal =
                bars_.empty() ? 0.0 : (sumAll / static_cast<double>(bars_.size()));

            header = pt.isNull ? QStringLiteral("NULL") : pt.label;
            lines << QStringLiteral("%1: %2").arg(y_label_, formatTooltipNumber(pt.value));

            QStringList metrics;
            if (type_ == ChartType::Bar && pt.value >= 0.0 && sumPositive > 1e-9) {
                const double sharePct = 100.0 * pt.value / sumPositive;
                metrics << QStringLiteral("占比 %1%").arg(QString::number(sharePct, 'f', 1));
            }
            if (bars_.size() >= 2 && std::abs(meanVal) > 1e-9) {
                const double diffPct = 100.0 * (pt.value - meanVal) / std::abs(meanVal);
                const QString sign = (diffPct >= 0.0) ? QStringLiteral("+") : QString();
                metrics << QStringLiteral("较均值 %1%2%")
                               .arg(sign, QString::number(diffPct, 'f', 1));
            }
            if (!metrics.isEmpty()) {
                lines << metrics.join(QStringLiteral(" · "));
            }
            lines << QStringLiteral("点击筛选此项");
            anchor = pt.anchor;
        } else if (type_ == ChartType::Scatter &&
                   hovered_idx_ < static_cast<int>(scatters_.size())) {
            const auto& pt = scatters_[static_cast<size_t>(hovered_idx_)];
            header = pt.group.isEmpty() ? QStringLiteral("数据点") : pt.group;
            lines << QStringLiteral("%1: %2").arg(x_label_, formatTooltipNumber(pt.x));
            lines << QStringLiteral("%1: %2").arg(y_label_, formatTooltipNumber(pt.y));
            lines << QStringLiteral("点击筛选此点");
            anchor = pt.screenPos;
        } else if (type_ == ChartType::Boxplot &&
                   hovered_idx_ < static_cast<int>(boxes_.size())) {
            const auto& b = boxes_[static_cast<size_t>(hovered_idx_)];
            header = QStringLiteral("%1 · 共 %2 条")
                         .arg(b.isNull ? QStringLiteral("NULL") : b.label)
                         .arg(b.count);
            lines << QStringLiteral("中位数 %1 · 均值 %2")
                         .arg(formatAxisNumber(b.median), formatAxisNumber(b.mean));
            lines << QStringLiteral("Q1 %1 – Q3 %2")
                         .arg(formatAxisNumber(b.q1), formatAxisNumber(b.q3));
            lines << QStringLiteral("范围 %1 – %2")
                         .arg(formatAxisNumber(b.minV), formatAxisNumber(b.maxV));
            anchor = b.anchor;
        } else {
            return;
        }

        const QFont headF = tm.uiFont(13, QFont::DemiBold);
        const QFont bodyF = tm.monoFont(12.0);
        const QFont hintF = tm.captionFont(12, false);
        const QFontMetrics headFm(headF);
        const QFontMetrics bodyFm(bodyF);

        int maxW = headFm.horizontalAdvance(header);
        for (const QString& l : lines) {
            maxW = std::max(maxW, bodyFm.horizontalAdvance(l));
        }

        const double cardW = static_cast<double>(maxW) + 28.0;
        const double lineH = 19.0;
        const double cardH = 18.0 + 22.0 + static_cast<double>(lines.size()) * lineH;

        const bool isHorizBar = (type_ == ChartType::Bar) && isHorizontalBarsActive();
        double x = anchor.x() + (isHorizBar ? 132.0 : 18.0);
        if (x + cardW > bounds.right() - 10.0) {
            x = anchor.x() - cardW - 18.0;
        }
        x = std::clamp(x, bounds.left() + 10.0,
                       std::max(bounds.left() + 10.0, bounds.right() - cardW - 10.0));
        double y = isHorizBar
                       ? std::clamp(anchor.y() + 14.0, bounds.top() + 10.0,
                                    std::max(bounds.top() + 10.0, bounds.bottom() - cardH - 10.0))
                       : std::clamp(anchor.y() - cardH * 0.5, bounds.top() + 10.0,
                                    std::max(bounds.top() + 10.0, bounds.bottom() - cardH - 10.0));

        const QRectF cardRect(x, y, cardW, cardH);
        paintFloatingSheet(*painter, cardRect, 8.0, true, false);

        painter->setFont(headF);
        painter->setPen(pal.text_primary);
        painter->drawText(QRectF(cardRect.left() + 14.0, cardRect.top() + 9.0, cardW - 28.0, 20.0),
                          Qt::AlignLeft | Qt::AlignVCenter, header);

        for (int i = 0; i < lines.size(); ++i) {
            const bool isHint = (i == lines.size() - 1 && lines[i].startsWith(QStringLiteral("点击")));
            painter->setFont(isHint ? hintF : bodyF);
            painter->setPen(isHint ? pal.text_muted
                                   : (i == 0 ? pal.text_primary : pal.text_secondary));
            painter->drawText(
                QRectF(cardRect.left() + 14.0, cardRect.top() + 31.0 + i * lineH, cardW - 28.0,
                       lineH),
                Qt::AlignLeft | Qt::AlignVCenter, lines[i]);
        }
    }

    ChartType type_ = ChartType::Bar;
    bool horizontal_bars_ = true;
    bool show_mean_line_ = true;
    bool show_trend_line_ = true;
    QString x_label_;
    QString y_label_;
    QString empty_msg_;
    QString error_msg_;
    bool loading_ = false;

    mutable std::vector<BarPoint> bars_;
    mutable std::vector<ScatterPoint> scatters_;
    mutable std::vector<BoxplotItem> boxes_;
    int hovered_idx_ = -1;
};

} // namespace

// ============================================================================
// ExploratoryChartWidget::Impl
// ============================================================================

struct ExploratoryChartWidget::Impl {
    ExploratoryChartWidget* q = nullptr;
    IQueryEngine* engine = nullptr;

    QString sourceSql;
    std::vector<ColumnSchema> columns;
    ChartSpec spec;
    ChartAgg agg = ChartAgg::Sum;
    std::optional<bool> horizontalBarsOverride;
    bool showMeanLine = true;
    bool showTrendLine = true;
    int topN = 20;

    uint64_t generation = 0;
    QueryHandle activeHandle;
    bool syncingUi = false;
    bool pendingRefresh = false;

    // 42px Natural-Language Editorial Header (ZERO X:/Y: grey buttons & ZERO second subtitle row!)
    QFrame* headerBar = nullptr;
    QLabel* prefixLbl = nullptr;
    EditorialLinkToken* xToken = nullptr;
    QLabel* midLbl = nullptr;
    EditorialLinkToken* yToken = nullptr;
    QLabel* suffixLbl = nullptr;
    ElidingCaptionLabel* summaryLbl = nullptr;
    QPushButton* filterBadgeBtn = nullptr;
    AurrySegmentedControl* typeSegment = nullptr;
    QPushButton* moreBtn = nullptr;
    QPushButton* closeBtn = nullptr;
    ChartCanvas* canvas = nullptr;

    ~Impl() { activeHandle.cancel(); }

    QString aggFuncSql() const {
        switch (agg) {
            case ChartAgg::Sum: return QStringLiteral("SUM");
            case ChartAgg::Avg: return QStringLiteral("AVG");
            case ChartAgg::Count: return QStringLiteral("COUNT");
            case ChartAgg::Max: return QStringLiteral("MAX");
            case ChartAgg::Min: return QStringLiteral("MIN");
        }
        return QStringLiteral("SUM");
    }

    QString aggLabelZh() const {
        switch (agg) {
            case ChartAgg::Sum: return QStringLiteral("求和");
            case ChartAgg::Avg: return QStringLiteral("均值");
            case ChartAgg::Count: return QStringLiteral("计数");
            case ChartAgg::Max: return QStringLiteral("最大");
            case ChartAgg::Min: return QStringLiteral("最小");
        }
        return QStringLiteral("求和");
    }

    QString exportHeadlineText() const {
        if (!spec.title.empty()) {
            return QString::fromStdString(spec.title);
        }
        const QString xDisp = spec.x_column.empty()
                                  ? QStringLiteral("选择维度")
                                  : QString::fromStdString(spec.x_column);
        const bool isCount = spec.y_column.empty() || spec.y_column == kCountRowsSentinel;
        const QString yDisp = isCount ? QStringLiteral("记录数")
                                      : QString::fromStdString(spec.y_column);
        if (spec.type == ChartType::Scatter) {
            return QStringLiteral("探索 %1 与 %2 相关性").arg(xDisp, yDisp);
        }
        if (spec.type == ChartType::Boxplot) {
            return QStringLiteral("按 %1 分布 %2").arg(xDisp, yDisp);
        }
        const QString yFull =
            isCount ? yDisp : QStringLiteral("%1 · %2").arg(yDisp, aggLabelZh());
        return QStringLiteral("按 %1 统计 %2").arg(xDisp, yFull);
    }

    void updateEditorialHeadline() {
        const QString xDisp = spec.x_column.empty()
                                  ? QStringLiteral("选择维度")
                                  : QString::fromStdString(spec.x_column);
        const bool isCount = spec.y_column.empty() || spec.y_column == kCountRowsSentinel;
        const QString yDisp = isCount ? QStringLiteral("记录数")
                                      : QString::fromStdString(spec.y_column);

        if (spec.type == ChartType::Scatter) {
            prefixLbl->setText(QStringLiteral("探索"));
            midLbl->setText(QStringLiteral("与"));
            suffixLbl->setText(QStringLiteral("相关性"));
            suffixLbl->show();
            xToken->setTokenText(xDisp);
            yToken->setTokenText(yDisp);
            xToken->clearHoverState();
            yToken->clearHoverState();
        } else if (spec.type == ChartType::Boxplot) {
            prefixLbl->setText(QStringLiteral("按"));
            midLbl->setText(QStringLiteral("分布"));
            suffixLbl->hide();
            xToken->setTokenText(xDisp);
            yToken->setTokenText(yDisp);
            xToken->clearHoverState();
            yToken->clearHoverState();
        } else {
            prefixLbl->setText(QStringLiteral("按"));
            midLbl->setText(QStringLiteral("统计"));
            suffixLbl->hide();
            xToken->setTokenText(xDisp);
            yToken->setTokenText(
                isCount ? yDisp : QStringLiteral("%1 · %2").arg(yDisp, aggLabelZh()));
            xToken->clearHoverState();
            yToken->clearHoverState();
        }

        syncingUi = true;
        typeSegment->setCurrentIndex(std::clamp(static_cast<int>(spec.type), 0, 3), false);
        syncingUi = false;
    }

    void applyTheme() {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const QFont proseFont = tm.uiFont(15, QFont::DemiBold);

        if (headerBar) {
            const QString borderAcc =
                QStringLiteral("rgba(%1, %2, %3, %4)")
                    .arg(p.border_accent.red())
                    .arg(p.border_accent.green())
                    .arg(p.border_accent.blue())
                    .arg(QString::number(p.border_accent.alphaF(), 'f', 2));
            headerBar->setStyleSheet(
                QStringLiteral(
                    "QFrame#chartEditorialHeader { background-color: %1; border: none; }"
                    "QPushButton[filterTag=\"true\"] {"
                    "  background-color: %2; color: %3; border: 1px solid %4;"
                    "  border-radius: 4px; padding: 2px 8px; font-size: 12px; font-weight: 500;"
                    "  min-height: 20px; max-height: 24px; }"
                    "QPushButton[filterTag=\"true\"]:hover {"
                    "  background-color: %5; color: %6; border-color: %3; }")
                    .arg(p.bg_surface.name(), p.accent_subtle.name(), p.accent.name(), borderAcc,
                         p.bg_selection.name(), p.accent_hover.name()));
        }
        const QString proseCss =
            QStringLiteral("color: %1; background: transparent;").arg(p.text_primary.name());
        for (QLabel* lbl : {prefixLbl, midLbl, suffixLbl}) {
            if (!lbl) continue;
            lbl->setFont(proseFont);
            lbl->setStyleSheet(proseCss);
        }
        if (xToken) xToken->update();
        if (yToken) yToken->update();
        if (summaryLbl) summaryLbl->update();
        if (moreBtn) {
            moreBtn->setIcon(renderIcon(IconId::MoreHorizontal, p.text_secondary, 14));
        }
        if (closeBtn) {
            closeBtn->setIcon(renderIcon(IconId::Close, p.text_secondary, 13));
        }
        if (canvas) canvas->update();
    }

    void resolveDefaultAxes() {
        auto hasCol = [&](const std::string& name) {
            for (const auto& c : columns) {
                if (c.name == name) return true;
            }
            return false;
        };

        if (spec.x_column.empty() || !hasCol(spec.x_column)) {
            spec.x_column.clear();
            for (const auto& c : columns) {
                if (!is_numeric_category(c.category) || c.is_code_like) {
                    spec.x_column = c.name;
                    break;
                }
            }
            if (spec.x_column.empty() && !columns.empty()) {
                spec.x_column = columns.front().name;
            }
        }

        if (spec.y_column.empty() ||
            (spec.y_column != kCountRowsSentinel && !hasCol(spec.y_column))) {
            spec.y_column.clear();
            for (const auto& c : columns) {
                if (is_numeric_category(c.category) && !c.is_code_like &&
                    c.name != spec.x_column) {
                    spec.y_column = c.name;
                    break;
                }
            }
            if (spec.y_column.empty()) {
                for (const auto& c : columns) {
                    if (is_numeric_category(c.category) && !c.is_code_like) {
                        spec.y_column = c.name;
                        break;
                    }
                }
            }
            if (spec.y_column.empty()) {
                spec.y_column = kCountRowsSentinel;
            }
        }
        updateEditorialHeadline();
    }

    void showXColumnMenu() {
        QMenu menu(q);
        for (const auto& col : columns) {
            const QString name = QString::fromStdString(col.name);
            auto* act = menu.addAction(name);
            act->setCheckable(true);
            act->setChecked(col.name == spec.x_column);
            QObject::connect(act, &QAction::triggered, q, [this, colName = col.name]() {
                spec.x_column = colName;
                updateEditorialHeadline();
                emit q->chartSpecChanged(spec);
                q->refresh();
            });
        }
        if (!menu.isEmpty()) {
            menu.exec(xToken->mapToGlobal(QPoint(0, xToken->height() + 4)));
        }
    }

    void showYColumnMenu() {
        QMenu menu(q);
        const bool supportsAgg = (spec.type == ChartType::Bar || spec.type == ChartType::Line);

        if (supportsAgg) {
            auto* countAct = menu.addAction(QStringLiteral("记录数 (COUNT *)"));
            countAct->setCheckable(true);
            countAct->setChecked(spec.y_column == kCountRowsSentinel || spec.y_column.empty());
            QObject::connect(countAct, &QAction::triggered, q, [this]() {
                spec.y_column = kCountRowsSentinel;
                updateEditorialHeadline();
                emit q->chartSpecChanged(spec);
                q->refresh();
            });
            menu.addSeparator();
        }

        bool addedNumeric = false;
        for (const auto& col : columns) {
            if (!is_numeric_category(col.category) || col.is_code_like) continue;
            addedNumeric = true;
            const QString name = QString::fromStdString(col.name);
            auto* act = menu.addAction(name);
            act->setCheckable(true);
            act->setChecked(col.name == spec.y_column);
            QObject::connect(act, &QAction::triggered, q, [this, colName = col.name]() {
                spec.y_column = colName;
                updateEditorialHeadline();
                emit q->chartSpecChanged(spec);
                q->refresh();
            });
        }
        if (!addedNumeric) {
            for (const auto& col : columns) {
                const QString name = QString::fromStdString(col.name);
                auto* act = menu.addAction(name);
                act->setCheckable(true);
                act->setChecked(col.name == spec.y_column);
                QObject::connect(act, &QAction::triggered, q, [this, colName = col.name]() {
                    spec.y_column = colName;
                    updateEditorialHeadline();
                    emit q->chartSpecChanged(spec);
                    q->refresh();
                });
            }
        }

        // Hide aggregation menu completely on Scatter & Boxplot
        if (supportsAgg && spec.y_column != kCountRowsSentinel && !spec.y_column.empty()) {
            menu.addSeparator();
            auto* aggMenu = menu.addMenu(QStringLiteral("聚合方式 (%1)").arg(aggLabelZh()));
            const std::array<std::pair<ChartAgg, QString>, 5> kAggs = {{
                {ChartAgg::Sum, QStringLiteral("求和 (SUM)")},
                {ChartAgg::Avg, QStringLiteral("均值 (AVG)")},
                {ChartAgg::Count, QStringLiteral("计数 (COUNT)")},
                {ChartAgg::Max, QStringLiteral("最大值 (MAX)")},
                {ChartAgg::Min, QStringLiteral("最小值 (MIN)")},
            }};
            for (const auto& [a, lbl] : kAggs) {
                auto* act = aggMenu->addAction(lbl);
                act->setCheckable(true);
                act->setChecked(agg == a);
                QObject::connect(act, &QAction::triggered, q, [this, a]() {
                    agg = a;
                    updateEditorialHeadline();
                    q->refresh();
                });
            }
        }

        if (!menu.isEmpty()) {
            menu.exec(yToken->mapToGlobal(QPoint(0, yToken->height() + 4)));
        }
    }

    void showMorePopoverMenu() {
        QMenu menu(q);

        auto* topMenu = menu.addMenu(QStringLiteral("上限 Top-N (前 %1 项)").arg(topN));
        for (int n : {10, 20, 50, 100, 200}) {
            auto* act = topMenu->addAction(QStringLiteral("前 %1 项").arg(n));
            act->setCheckable(true);
            act->setChecked(topN == n);
            QObject::connect(act, &QAction::triggered, q, [this, n]() {
                topN = n;
                q->refresh();
            });
        }

        if (spec.type == ChartType::Bar) {
            auto* horizAct = menu.addAction(QStringLiteral("横向条形"));
            horizAct->setCheckable(true);
            horizAct->setChecked(canvas->horizontalBars());
            QObject::connect(horizAct, &QAction::toggled, q, [this](bool checked) {
                horizontalBarsOverride = checked;
                canvas->setHorizontalBars(checked);
            });
        }

        if (spec.type == ChartType::Bar || spec.type == ChartType::Line) {
            auto* meanAct = menu.addAction(QStringLiteral("均值参考线"));
            meanAct->setCheckable(true);
            meanAct->setChecked(showMeanLine);
            QObject::connect(meanAct, &QAction::toggled, q, [this](bool checked) {
                showMeanLine = checked;
                canvas->setShowMeanLine(checked);
            });
        }

        if (spec.type == ChartType::Scatter) {
            auto* trendAct = menu.addAction(QStringLiteral("散点趋势线"));
            trendAct->setCheckable(true);
            trendAct->setChecked(showTrendLine);
            QObject::connect(trendAct, &QAction::toggled, q, [this](bool checked) {
                showTrendLine = checked;
                canvas->setShowTrendLine(checked);
            });
        }

        menu.addSeparator();
        menu.addAction(QStringLiteral("导出 2× PNG…"), q, [this]() {
            const QString path = QFileDialog::getSaveFileName(
                q, QStringLiteral("导出图表为高清 PNG"), QStringLiteral("chart.png"),
                QStringLiteral("PNG 图片 (*.png)"));
            if (!path.isEmpty()) {
                if (q->exportPng(path)) {
                    if (auto* toast = AurryToastHost::forWidget(q)) {
                        const QString dirPath = QFileInfo(path).absolutePath();
                        toast->success(
                            QStringLiteral("图表已导出为 2× PNG"),
                            QStringLiteral("打开目录"),
                            [dirPath]() {
                                QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
                            });
                    }
                } else if (auto* toast = AurryToastHost::forWidget(q)) {
                    toast->error(QStringLiteral("图表 PNG 导出失败，请检查目标路径权限"));
                }
            }
        });

        menu.exec(moreBtn->mapToGlobal(QPoint(moreBtn->width() - menu.sizeHint().width(),
                                              moreBtn->height() + 4)));
    }

    void fetchChartData() {
        activeHandle.cancel();
        ++generation;

        const QString cleanSrc = stripTrailingSemicolons(sourceSql);
        if (!engine || cleanSrc.isEmpty() || spec.x_column.empty()) {
            summaryLbl->setSummaryText({});
            canvas->setEmpty(QStringLiteral("请选择数据源与坐标轴列以生成图表"));
            return;
        }

        const std::string qx = quote_ident(spec.x_column);
        const bool isCountRows = spec.y_column.empty() || spec.y_column == kCountRowsSentinel;
        const std::string qy = isCountRows ? std::string() : quote_ident(spec.y_column);

        QString chartSql;
        int64_t maxRows = topN;
        QString yTitle;
        const QString xTitle = QString::fromStdString(spec.x_column);

        if (spec.type == ChartType::Bar || spec.type == ChartType::Line) {
            std::string aggExpr;
            if (isCountRows) {
                aggExpr = "COUNT(*)";
                yTitle = QStringLiteral("记录数");
            } else {
                aggExpr = aggFuncSql().toStdString() + "(CAST(" + qy + " AS DOUBLE))";
                yTitle = QStringLiteral("%1 (%2)").arg(QString::fromStdString(spec.y_column),
                                                       aggLabelZh());
            }

            if (spec.type == ChartType::Bar) {
                chartSql = QStringLiteral(
                               "WITH _chart_src AS (%1) "
                               "SELECT CAST(%2 AS VARCHAR) AS _x, %3 AS _y, (%2 IS NULL) AS _is_null "
                               "FROM _chart_src GROUP BY 1, 3 ORDER BY _y DESC NULLS LAST LIMIT %4")
                               .arg(cleanSrc, QString::fromStdString(qx),
                                    QString::fromStdString(aggExpr))
                               .arg(topN);
            } else {
                chartSql = QStringLiteral(
                               "WITH _chart_src AS (%1) "
                               "SELECT CAST(%2 AS VARCHAR) AS _x, %3 AS _y, (%2 IS NULL) AS _is_null "
                               "FROM _chart_src WHERE %2 IS NOT NULL "
                               "GROUP BY 1, 3 ORDER BY 1 ASC LIMIT %4")
                               .arg(cleanSrc, QString::fromStdString(qx),
                                    QString::fromStdString(aggExpr))
                               .arg(topN);
            }
        } else if (spec.type == ChartType::Scatter) {
            if (isCountRows) {
                summaryLbl->setSummaryText({});
                canvas->setEmpty(QStringLiteral("散点图需要选择数值类型的 Y 轴列"));
                return;
            }
            yTitle = QString::fromStdString(spec.y_column);
            maxRows = std::clamp(topN * 40, 200, 2000);
            const QString grpExpr =
                spec.group_column.empty()
                    ? QStringLiteral("'' AS _grp")
                    : QStringLiteral("CAST(%1 AS VARCHAR) AS _grp")
                          .arg(QString::fromStdString(quote_ident(spec.group_column)));
            chartSql = QStringLiteral(
                           "WITH _chart_src AS (%1) "
                           "SELECT CAST(%2 AS DOUBLE) AS _x, CAST(%3 AS DOUBLE) AS _y, "
                           "CAST(%2 AS VARCHAR) AS _x_raw, %4 "
                           "FROM _chart_src WHERE %2 IS NOT NULL AND %3 IS NOT NULL LIMIT %5")
                           .arg(cleanSrc, QString::fromStdString(qx), QString::fromStdString(qy),
                                grpExpr)
                           .arg(maxRows);
        } else if (spec.type == ChartType::Boxplot) {
            if (isCountRows) {
                summaryLbl->setSummaryText({});
                canvas->setEmpty(QStringLiteral("箱线图需要选择数值类型的 Y 轴列"));
                return;
            }
            yTitle = QString::fromStdString(spec.y_column);
            chartSql = QStringLiteral(
                           "WITH _chart_src AS (%1), "
                           "_box_raw AS ("
                           "  SELECT CAST(%2 AS VARCHAR) AS _x, CAST(%3 AS DOUBLE) AS _v, "
                           "         (%2 IS NULL) AS _is_null "
                           "  FROM _chart_src WHERE %3 IS NOT NULL"
                           "), "
                           "_box_stats AS ("
                           "  SELECT _x, _is_null, "
                           "         MIN(_v) AS _min, "
                           "         QUANTILE_CONT(_v, 0.25) AS _q1, "
                           "         MEDIAN(_v) AS _med, "
                           "         QUANTILE_CONT(_v, 0.75) AS _q3, "
                           "         MAX(_v) AS _max, "
                           "         AVG(_v) AS _mean, "
                           "         COUNT(_v) AS _cnt "
                           "  FROM _box_raw GROUP BY 1, 2 ORDER BY _cnt DESC LIMIT %4"
                           ") "
                           "SELECT s._x, s._min, s._q1, s._med, s._q3, s._max, s._mean, s._cnt, "
                           "       s._is_null, "
                           "       COALESCE(MIN(CASE WHEN r._v >= s._q1 - 1.5 * (s._q3 - s._q1) "
                           "                         THEN r._v END), s._min) AS _w_lo, "
                           "       COALESCE(MAX(CASE WHEN r._v <= s._q3 + 1.5 * (s._q3 - s._q1) "
                           "                         THEN r._v END), s._max) AS _w_hi, "
                           "       COALESCE(ARRAY_TO_STRING(LIST_SLICE("
                           "         LIST(CAST(r._v AS VARCHAR)) FILTER ("
                           "           WHERE r._v < s._q1 - 1.5 * (s._q3 - s._q1) "
                           "              OR r._v > s._q3 + 1.5 * (s._q3 - s._q1)"
                           "         ), 1, 24), ','), '') AS _outliers "
                           "FROM _box_stats s "
                           "LEFT JOIN _box_raw r "
                           "  ON (s._is_null AND r._is_null) "
                           "  OR (NOT s._is_null AND NOT r._is_null AND s._x = r._x) "
                           "GROUP BY s._x, s._min, s._q1, s._med, s._q3, s._max, s._mean, s._cnt, "
                           "         s._is_null "
                           "ORDER BY s._cnt DESC")
                           .arg(cleanSrc, QString::fromStdString(qx), QString::fromStdString(qy))
                           .arg(topN);
        }

        const ChartType chartType = spec.type;
        const uint64_t gen = generation;
        const std::string grpKey =
            "chart_" + std::to_string(reinterpret_cast<uintptr_t>(this));

        canvas->setLoading(true);
        QPointer<ExploratoryChartWidget> self(q);

        activeHandle = engine->submit_query(
            QueryLane::Profile,
            grpKey,
            chartSql.toStdString(),
            maxRows,
            [self, gen, chartType, xTitle, yTitle](Result<QueryResultTable> res) {
                if (!self) return;
                auto sharedRes = std::make_shared<Result<QueryResultTable>>(std::move(res));
                QMetaObject::invokeMethod(
                    self,
                    [self, gen, chartType, xTitle, yTitle, sharedRes]() {
                        if (!self || self->d_->generation != gen) return;
                        if (!sharedRes->has_value()) {
                            const auto& err = sharedRes->error();
                            if (err.code == ErrorCode::Cancelled) return;
                            self->d_->summaryLbl->setSummaryText({});
                            self->d_->canvas->setError(
                                QString::fromStdString(err.full_message()));
                            return;
                        }
                        self->d_->applyQueryResult(chartType, xTitle, yTitle, sharedRes->value());
                    },
                    Qt::QueuedConnection);
            });
    }

    void applyQueryResult(ChartType chartType, const QString& xTitle, const QString& yTitle,
                          const QueryResultTable& table) {
        if (table.rows.empty()) {
            summaryLbl->setSummaryText({});
            canvas->setEmpty(QStringLiteral("当前条件下无可视化数据"));
            return;
        }

        if (chartType == ChartType::Bar || chartType == ChartType::Line) {
            std::vector<BarPoint> pts;
            pts.reserve(table.rows.size());
            double sum = 0.0;
            for (const auto& row : table.rows) {
                if (row.size() < 2) continue;
                BarPoint pt;
                pt.isNull = row[0].is_null ||
                            (row.size() >= 3 && (row[2].text == "true" || row[2].text == "1"));
                pt.label = pt.isNull ? QString() : QString::fromStdString(row[0].text);
                auto val = parseDoubleC(row[1]);
                if (!val.has_value()) continue;
                pt.value = *val;
                sum += pt.value;
                pts.push_back(std::move(pt));
            }
            if (pts.empty()) {
                summaryLbl->setSummaryText({});
                canvas->setEmpty(QStringLiteral("当前条件下无有效数值数据"));
                return;
            }
            const double mean = sum / static_cast<double>(pts.size());
            summaryLbl->setSummaryText(QStringLiteral("· 共 %1 项 · 均值 %2")
                                           .arg(pts.size())
                                           .arg(formatAxisNumber(mean)));
            canvas->setBarOrLineData(chartType, xTitle, yTitle, std::move(pts));
            if (chartType == ChartType::Bar) {
                const bool useHoriz = horizontalBarsOverride.value_or(
                    canvas->computeAutoHorizontalBars(QRectF(canvas->rect())));
                canvas->setHorizontalBars(useHoriz);
            }
        } else if (chartType == ChartType::Scatter) {
            std::vector<ScatterPoint> pts;
            pts.reserve(table.rows.size());
            for (const auto& row : table.rows) {
                if (row.size() < 2) continue;
                auto xv = parseDoubleC(row[0]);
                auto yv = parseDoubleC(row[1]);
                if (!xv.has_value() || !yv.has_value()) continue;
                ScatterPoint pt;
                pt.x = *xv;
                pt.y = *yv;
                pt.xRaw = (row.size() >= 3 && !row[2].is_null)
                              ? QString::fromStdString(row[2].text)
                              : QString::fromStdString(row[0].text);
                if (row.size() >= 4 && !row[3].is_null) {
                    pt.group = QString::fromStdString(row[3].text);
                }
                pts.push_back(std::move(pt));
            }
            if (pts.empty()) {
                summaryLbl->setSummaryText({});
                canvas->setEmpty(QStringLiteral("当前条件下无有效散点数据"));
                return;
            }
            summaryLbl->setSummaryText(QStringLiteral("· 共 %1 点").arg(pts.size()));
            canvas->setScatterData(xTitle, yTitle, std::move(pts));
        } else if (chartType == ChartType::Boxplot) {
            std::vector<BoxplotItem> items;
            items.reserve(table.rows.size());
            for (const auto& row : table.rows) {
                if (row.size() < 8) continue;
                auto mn = parseDoubleC(row[1]);
                auto q1 = parseDoubleC(row[2]);
                auto md = parseDoubleC(row[3]);
                auto q3 = parseDoubleC(row[4]);
                auto mx = parseDoubleC(row[5]);
                auto av = parseDoubleC(row[6]);
                auto ct = parseDoubleC(row[7]);
                if (!mn || !q1 || !md || !q3 || !mx) continue;
                BoxplotItem b;
                b.isNull = row[0].is_null ||
                           (row.size() >= 9 && (row[8].text == "true" || row[8].text == "1"));
                b.label = b.isNull ? QString() : QString::fromStdString(row[0].text);
                b.minV = *mn;
                b.q1 = *q1;
                b.median = *md;
                b.q3 = *q3;
                b.maxV = *mx;
                b.mean = av.value_or(*md);
                b.count = static_cast<int64_t>(ct.value_or(0.0));

                const double iqr = std::max(0.0, b.q3 - b.q1);
                const double loFence = b.q1 - 1.5 * iqr;
                const double hiFence = b.q3 + 1.5 * iqr;

                if (row.size() >= 11) {
                    b.whiskerLo = parseDoubleC(row[9]).value_or(b.minV);
                    b.whiskerHi = parseDoubleC(row[10]).value_or(b.maxV);
                } else {
                    b.whiskerLo = std::max(b.minV, loFence);
                    b.whiskerHi = std::min(b.maxV, hiFence);
                }

                if (row.size() >= 12 && !row[11].is_null && !row[11].text.empty()) {
                    const std::string& csv = row[11].text;
                    size_t start = 0;
                    while (start < csv.size() && b.outliers.size() < 24) {
                        const size_t comma = csv.find(',', start);
                        const size_t end = (comma == std::string::npos) ? csv.size() : comma;
                        if (end > start) {
                            if (auto ov = parseDoubleStrC(csv.substr(start, end - start))) {
                                b.outliers.push_back(*ov);
                            }
                        }
                        if (comma == std::string::npos) break;
                        start = comma + 1;
                    }
                } else {
                    if (b.minV < b.whiskerLo) b.outliers.push_back(b.minV);
                    if (b.maxV > b.whiskerHi) b.outliers.push_back(b.maxV);
                }

                items.push_back(std::move(b));
            }
            if (items.empty()) {
                summaryLbl->setSummaryText({});
                canvas->setEmpty(QStringLiteral("当前条件下无有效分组数据"));
                return;
            }
            summaryLbl->setSummaryText(QStringLiteral("· 共 %1 组").arg(items.size()));
            canvas->setBoxplotData(xTitle, yTitle, std::move(items));
        }
    }
};

// ============================================================================
// ExploratoryChartWidget
// ============================================================================

ExploratoryChartWidget::ExploratoryChartWidget(IQueryEngine* engine, QWidget* parent)
    : QWidget(parent), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->engine = engine;

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // 42px Natural-Language Editorial Headline (ZERO X:/Y: grey buttons & ZERO redundant subtitle row)
    d_->headerBar = new QFrame(this);
    d_->headerBar->setObjectName(QStringLiteral("chartEditorialHeader"));
    d_->headerBar->setFixedHeight(42);
    auto* hdrLay = new QHBoxLayout(d_->headerBar);
    hdrLay->setContentsMargins(16, 8, 12, 6);
    hdrLay->setSpacing(5);

    d_->prefixLbl = new QLabel(QStringLiteral("按"), d_->headerBar);
    hdrLay->addWidget(d_->prefixLbl, 0, Qt::AlignVCenter);

    d_->xToken = new EditorialLinkToken(220, d_->headerBar);
    d_->xToken->setTokenText(QStringLiteral("选择维度"));
    d_->xToken->setToolTip(QStringLiteral("点击切换 X 轴维度列"));
    d_->xToken->onClicked = [this]() { d_->showXColumnMenu(); };
    hdrLay->addWidget(d_->xToken, 0, Qt::AlignVCenter);

    d_->midLbl = new QLabel(QStringLiteral("统计"), d_->headerBar);
    hdrLay->addWidget(d_->midLbl, 0, Qt::AlignVCenter);

    d_->yToken = new EditorialLinkToken(260, d_->headerBar);
    d_->yToken->setTokenText(QStringLiteral("记录数"));
    d_->yToken->setToolTip(QStringLiteral("点击切换 Y 轴度量列与聚合方式"));
    d_->yToken->onClicked = [this]() { d_->showYColumnMenu(); };
    hdrLay->addWidget(d_->yToken, 0, Qt::AlignVCenter);

    d_->suffixLbl = new QLabel(QStringLiteral("相关性"), d_->headerBar);
    d_->suffixLbl->hide();
    hdrLay->addWidget(d_->suffixLbl, 0, Qt::AlignVCenter);

    d_->summaryLbl = new ElidingCaptionLabel(d_->headerBar);
    d_->summaryLbl->hide();
    hdrLay->addWidget(d_->summaryLbl, 0, Qt::AlignVCenter);

    d_->filterBadgeBtn = new QPushButton(d_->headerBar);
    d_->filterBadgeBtn->setProperty("filterTag", true);
    d_->filterBadgeBtn->setCursor(Qt::PointingHandCursor);
    d_->filterBadgeBtn->setToolTip(QStringLiteral("点击清除图表联动筛选"));
    d_->filterBadgeBtn->hide();
    connect(d_->filterBadgeBtn, &QPushButton::clicked, this,
            &ExploratoryChartWidget::clearChartFilterRequested);
    hdrLay->addSpacing(4);
    hdrLay->addWidget(d_->filterBadgeBtn, 0, Qt::AlignVCenter);

    hdrLay->addStretch(1);

    // Compact AurrySegmentedControl (26px: 柱状 | 折线 | 散点 | 箱线)
    d_->typeSegment = new AurrySegmentedControl(d_->headerBar);
    d_->typeSegment->setCompact(true);
    d_->typeSegment->setSegments({
        {QStringLiteral("柱状"), IconId::ChartBar, QStringLiteral("排序条形图")},
        {QStringLiteral("折线"), IconId::ChartLine, QStringLiteral("单调平滑面积折线图")},
        {QStringLiteral("散点"), IconId::ChartScatter, QStringLiteral("二维散点与 OLS 趋势线")},
        {QStringLiteral("箱线"), IconId::ChartBox, QStringLiteral("分组箱线与异常值分布图")},
    });
    connect(d_->typeSegment, &AurrySegmentedControl::currentIndexChanged, this, [this](int idx) {
        if (d_->syncingUi) return;
        d_->spec.type = static_cast<ChartType>(std::clamp(idx, 0, 3));
        d_->updateEditorialHeadline();
        emit chartSpecChanged(d_->spec);
        refresh();
    });
    hdrLay->addWidget(d_->typeSegment, 0, Qt::AlignVCenter);

    // 26x26 ⋯ overflow popover menu
    d_->moreBtn = new QPushButton(d_->headerBar);
    d_->moreBtn->setProperty("variant", QStringLiteral("ghost"));
    d_->moreBtn->setIconSize(QSize(14, 14));
    d_->moreBtn->setFixedSize(26, 26);
    d_->moreBtn->setCursor(Qt::PointingHandCursor);
    d_->moreBtn->setToolTip(
        QStringLiteral("图表选项 (上限 Top-N / 横向条形 / 参考线 / 导出 2× PNG)"));
    connect(d_->moreBtn, &QPushButton::clicked, this, [this]() { d_->showMorePopoverMenu(); });
    hdrLay->addWidget(d_->moreBtn, 0, Qt::AlignVCenter);

    // Optional × close button (shown when docked inside Analysis sheet)
    d_->closeBtn = new QPushButton(d_->headerBar);
    d_->closeBtn->setProperty("variant", QStringLiteral("ghost"));
    d_->closeBtn->setIconSize(QSize(13, 13));
    d_->closeBtn->setFixedSize(26, 26);
    d_->closeBtn->setCursor(Qt::PointingHandCursor);
    d_->closeBtn->setToolTip(QStringLiteral("隐藏图表 (⌘G)"));
    d_->closeBtn->hide();
    connect(d_->closeBtn, &QPushButton::clicked, this, &ExploratoryChartWidget::closeChartRequested);
    hdrLay->addWidget(d_->closeBtn, 0, Qt::AlignVCenter);

    rootLayout->addWidget(d_->headerBar);

    // Native QPainter Publication Canvas (direct child with empty objectName for test compatibility)
    d_->canvas = new ChartCanvas(this);
    d_->canvas->onElementClicked = [this](const QString& rawVal, bool isNull) {
        if (d_->spec.x_column.empty()) return;
        const QString col = QString::fromStdString(d_->spec.x_column);
        if (isNull) {
            emit drillFilterRequested(col, FilterOp::IsNull, {});
        } else {
            emit drillFilterRequested(col, FilterOp::Eq, {rawVal});
        }
    };
    d_->canvas->onElementHovered = [this](const QString& rawVal, bool isNull, bool active) {
        if (!active || d_->spec.x_column.empty()) {
            emit hoverElementChanged(QString(), QString(), false);
        } else {
            emit hoverElementChanged(QString::fromStdString(d_->spec.x_column), rawVal, isNull);
        }
    };
    rootLayout->addWidget(d_->canvas, 1);

    d_->applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { d_->applyTheme(); });
}

ExploratoryChartWidget::~ExploratoryChartWidget() = default;

void ExploratoryChartWidget::setSourceQuery(const QString& sql,
                                            const std::vector<ColumnSchema>& columns) {
    d_->sourceSql = sql;
    d_->columns = columns;
    d_->horizontalBarsOverride.reset();
    d_->resolveDefaultAxes();
    refresh();
}

void ExploratoryChartWidget::setChartSpec(const ChartSpec& spec) {
    d_->spec = spec;
    d_->updateEditorialHeadline();
    refresh();
}

void ExploratoryChartWidget::setSourceAndSpec(const QString& sql,
                                              const std::vector<ColumnSchema>& cols,
                                              const ChartSpec& spec) {
    d_->sourceSql = sql;
    d_->columns = cols;
    d_->spec = spec;
    d_->horizontalBarsOverride.reset();
    d_->resolveDefaultAxes();
    if (isVisible()) {
        d_->pendingRefresh = false;
        refresh();
    } else {
        d_->activeHandle.cancel();
        ++d_->generation;
        d_->pendingRefresh = true;
    }
}

void ExploratoryChartWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (d_->pendingRefresh) {
        d_->pendingRefresh = false;
        refresh();
    }
}

ChartSpec ExploratoryChartWidget::chartSpec() const {
    return d_->spec;
}

void ExploratoryChartWidget::setActiveFilterBadge(const QString& summary) {
    if (summary.trimmed().isEmpty()) {
        d_->filterBadgeBtn->hide();
    } else {
        d_->filterBadgeBtn->setText(QStringLiteral("已筛选: %1 ✕").arg(summary.trimmed()));
        d_->filterBadgeBtn->show();
    }
}

void ExploratoryChartWidget::setCloseButtonVisible(bool visible) {
    d_->closeBtn->setVisible(visible);
}

void ExploratoryChartWidget::refresh() {
    d_->pendingRefresh = false;
    d_->fetchChartData();
}

bool ExploratoryChartWidget::exportPng(const QString& filePath) {
    if (filePath.isEmpty()) return false;
    const QSize logicalSize = (d_->canvas->width() >= 200 && d_->canvas->height() >= 140)
                                  ? d_->canvas->size()
                                  : QSize(960, 480);
    constexpr qreal kScale = 2.0;
    QPixmap pixmap(logicalSize * static_cast<int>(kScale));
    pixmap.setDevicePixelRatio(kScale);
    pixmap.fill(ThemeManager::instance().palette().bg_surface);

    QPainter painter(&pixmap);
    d_->canvas->renderToPainter(&painter, QRectF(QPointF(0, 0), QSizeF(logicalSize)),
                                d_->exportHeadlineText(), d_->summaryLbl->summaryText());
    painter.end();

    return pixmap.save(filePath, "PNG");
}

} // namespace aurry::ui
