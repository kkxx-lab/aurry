#include "ui/charts/exploratory_chart_widget.hpp"

#include "core/sql_utils.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QFileDialog>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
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
    if (av >= 1e8) {
        return fmtUnit(v / 1e8, QStringLiteral("亿"));
    }
    if (av >= 1e4) {
        return fmtUnit(v / 1e4, QStringLiteral("万"));
    }
    if (av >= 100.0) {
        return QString::number(v, 'f', 0);
    }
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
    if (!std::isfinite(v)) return QStringLiteral("-");
    if (std::abs(v) >= 1e12) return QString::number(v, 'g', 6);
    QString s = QString::number(v, 'f', 2);
    if (s.endsWith(QStringLiteral(".00"))) s.chop(3);
    return QString::fromStdString(format_number_grouped(s.toStdString(), true));
}

struct NiceScale {
    double minVal = 0.0;
    double maxVal = 1.0;
    double step = 0.2;
    std::vector<double> ticks;
};

NiceScale computeNiceScale(double dataMin, double dataMax, int targetTicks = 5,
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
    double mean = 0.0;
    int64_t count = 0;
    QRectF hitRect;
    QPointF anchor;
};

// 期刊级原生 QPainter HiDPI 探索性图表画布（Observable × Linear 美学）
class ChartCanvas : public QWidget {
public:
    explicit ChartCanvas(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(200);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    std::function<void(const QString& rawVal, bool isNull)> onElementClicked;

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
        update();
    }

    void setEmpty(const QString& msg) {
        loading_ = false;
        error_msg_.clear();
        empty_msg_ = msg;
        bars_.clear();
        scatters_.clear();
        boxes_.clear();
        update();
    }

    void setBarOrLineData(ChartType type, const QString& title, const QString& xLabel,
                          const QString& yLabel, std::vector<BarPoint> pts) {
        type_ = type;
        title_ = title;
        x_label_ = xLabel;
        y_label_ = yLabel;
        bars_ = std::move(pts);
        scatters_.clear();
        boxes_.clear();
        loading_ = false;
        error_msg_.clear();
        hovered_idx_ = -1;
        update();
    }

    void setScatterData(const QString& title, const QString& xLabel, const QString& yLabel,
                        std::vector<ScatterPoint> pts) {
        type_ = ChartType::Scatter;
        title_ = title;
        x_label_ = xLabel;
        y_label_ = yLabel;
        scatters_ = std::move(pts);
        bars_.clear();
        boxes_.clear();
        loading_ = false;
        error_msg_.clear();
        hovered_idx_ = -1;
        update();
    }

    void setBoxplotData(const QString& title, const QString& xLabel, const QString& yLabel,
                        std::vector<BoxplotItem> items) {
        type_ = ChartType::Boxplot;
        title_ = title;
        x_label_ = xLabel;
        y_label_ = yLabel;
        boxes_ = std::move(items);
        bars_.clear();
        scatters_.clear();
        loading_ = false;
        error_msg_.clear();
        hovered_idx_ = -1;
        update();
    }

    void renderToPainter(QPainter* painter, const QRectF& targetRect) const {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        painter->fillRect(targetRect, p.bg_surface);

        // 顶部精炼标题与克制元信息
        const QFont titleFont = tm.uiFont(13, true);
        painter->setFont(titleFont);
        painter->setPen(p.text_primary);
        const QString headerTitle = title_.isEmpty() ? QStringLiteral("探索性图表") : title_;
        painter->drawText(QRectF(targetRect.left() + 18, targetRect.top() + 10,
                                 targetRect.width() * 0.65, 20),
                          Qt::AlignLeft | Qt::AlignVCenter, headerTitle);

        if (loading_) {
            painter->setFont(tm.uiFont(12));
            painter->setPen(p.text_muted);
            painter->drawText(targetRect, Qt::AlignCenter, QStringLiteral("正在异步聚合图表数据…"));
            painter->restore();
            return;
        }

        if (!error_msg_.isEmpty()) {
            painter->setFont(tm.uiFont(12));
            painter->setPen(p.semantic_removed);
            painter->drawText(targetRect.adjusted(24, 36, -24, -16),
                              Qt::AlignCenter | Qt::TextWordWrap, error_msg_);
            painter->restore();
            return;
        }

        const bool noData = (type_ == ChartType::Scatter)
                                ? scatters_.empty()
                                : (type_ == ChartType::Boxplot ? boxes_.empty() : bars_.empty());
        if (noData) {
            painter->setFont(tm.uiFont(12));
            painter->setPen(p.text_muted);
            const QString msg = empty_msg_.isEmpty()
                                    ? QStringLiteral("请选择 X 轴与 Y 轴字段以绘制图表")
                                    : empty_msg_;
            painter->drawText(targetRect, Qt::AlignCenter, msg);
            painter->restore();
            return;
        }

        const size_t itemCount = (type_ == ChartType::Scatter)
                                     ? scatters_.size()
                                     : (type_ == ChartType::Boxplot ? boxes_.size() : bars_.size());
        painter->setFont(tm.uiFont(11));
        painter->setPen(p.text_muted);
        const QString hint =
            QStringLiteral("共 %1 项 · 点击图形可下钻筛选").arg(itemCount);
        painter->drawText(QRectF(targetRect.left() + targetRect.width() * 0.45,
                                 targetRect.top() + 10,
                                 targetRect.width() * 0.55 - 18, 20),
                          Qt::AlignRight | Qt::AlignVCenter, hint);

        // 舒展无外框开放式绘图区
        const QRectF plot = targetRect.adjusted(84, 52, -24, -46);
        if (plot.width() < 40 || plot.height() < 40) {
            painter->restore();
            return;
        }

        if (type_ == ChartType::Bar) {
            paintBarChart(painter, plot, p, tm, isDark);
        } else if (type_ == ChartType::Line) {
            paintLineChart(painter, plot, p, tm, isDark);
        } else if (type_ == ChartType::Scatter) {
            paintScatterChart(painter, plot, p, tm, isDark);
        } else if (type_ == ChartType::Boxplot) {
            paintBoxplotChart(painter, plot, p, tm, isDark);
        }

        // X/Y 轴说明标签
        painter->setFont(tm.uiFont(11));
        painter->setPen(p.text_muted);
        if (!x_label_.isEmpty()) {
            painter->drawText(QRectF(plot.left(), targetRect.bottom() - 20, plot.width(), 16),
                              Qt::AlignCenter, x_label_);
        }
        if (!y_label_.isEmpty()) {
            painter->save();
            painter->translate(targetRect.left() + 16, plot.center().y());
            painter->rotate(-90.0);
            painter->drawText(QRectF(-plot.height() / 2.0, -8, plot.height(), 16),
                              Qt::AlignCenter, y_label_);
            painter->restore();
        }

        // 悬停时在画布内渲染深色圆角悬浮阴影 Tooltip 卡片
        if (hovered_idx_ >= 0) {
            paintFloatingTooltip(painter, plot, tm);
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
            double bestDist2 = 169.0; // 13px 命中半径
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
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        if (hovered_idx_ != -1) {
            hovered_idx_ = -1;
            update();
        }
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
    // 无封闭轴盒：极淡水平虚线辅助线 + 干净底基线（期刊 Observable 风格）
    void drawOpenGridAndYAxis(QPainter* painter, const QRectF& plot, const NiceScale& yScale,
                              const ThemePalette& p, const ThemeManager& tm, bool isDark) const {
        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        painter->setFont(tm.monoFont(10.5));
        for (double t : yScale.ticks) {
            const double ratio = (t - yScale.minVal) / span;
            const double y = plot.bottom() - ratio * plot.height();
            if (y < plot.top() - 1.0 || y > plot.bottom() + 1.0) continue;

            const bool isZero = (std::abs(t) < yScale.step * 1e-6);
            QColor gridColor = isZero ? p.border_strong : p.border_hairline;
            if (!isZero) gridColor.setAlpha(isDark ? 120 : 165);
            painter->setPen(QPen(gridColor, 1.0, isZero ? Qt::SolidLine : Qt::DashLine));
            painter->drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

            painter->setPen(p.text_muted);
            painter->drawText(QRectF(plot.left() - 60, y - 9, 52, 18),
                              Qt::AlignRight | Qt::AlignVCenter, formatAxisNumber(t));
        }

        // 仅绘制极简底基线（无封闭左侧坚硬竖框）
        painter->setPen(QPen(p.border_strong, 1.0));
        painter->drawLine(plot.bottomLeft(), plot.bottomRight());
    }

    void drawCategoryXLabels(QPainter* painter, const QRectF& plot,
                             const std::vector<QString>& labels,
                             const ThemePalette& p, const ThemeManager& tm) const {
        const int n = static_cast<int>(labels.size());
        if (n == 0) return;
        const double slotW = plot.width() / static_cast<double>(n);
        const int step = std::max(1, static_cast<int>(std::ceil(58.0 / std::max(1.0, slotW))));

        const QFont f = tm.uiFont(11);
        painter->setFont(f);
        painter->setPen(p.text_secondary);
        const QFontMetrics fm(f);
        const int maxLabelW = std::max(30, static_cast<int>(slotW * step) - 8);

        for (int i = 0; i < n; i += step) {
            const double cx = plot.left() + (i + 0.5) * slotW;
            const QString txt =
                fm.elidedText(labels[static_cast<size_t>(i)], Qt::ElideRight, maxLabelW);
            painter->drawText(QRectF(cx - maxLabelW / 2.0, plot.bottom() + 6, maxLabelW, 18),
                              Qt::AlignHCenter | Qt::AlignTop, txt);
        }
    }

    void paintBarChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                       const ThemeManager& tm, bool isDark) const {
        double minV = 0.0;
        double maxV = 0.0;
        for (const auto& pt : bars_) {
            minV = std::min(minV, pt.value);
            maxV = std::max(maxV, pt.value);
        }
        const NiceScale yScale = computeNiceScale(minV, maxV, 5, /*includeZero=*/true);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        const double zeroY = plot.bottom() - ((0.0 - yScale.minVal) / span) * plot.height();
        const int n = static_cast<int>(bars_.size());
        const double slotW = plot.width() / static_cast<double>(n);
        // 修长建筑感柱体（最大柱宽 38px，优雅呼吸间距）
        const double barW = std::clamp(slotW * 0.44, 6.0, 38.0);

        std::vector<QString> labels;
        labels.reserve(bars_.size());

        for (int i = 0; i < n; ++i) {
            auto& pt = bars_[static_cast<size_t>(i)];
            labels.push_back(pt.isNull ? QStringLiteral("NULL") : pt.label);

            const double cx = plot.left() + (i + 0.5) * slotW;
            const double valY = plot.bottom() - ((pt.value - yScale.minVal) / span) * plot.height();
            const double topY = std::min(zeroY, valY);
            const double h = std::max(2.0, std::abs(zeroY - valY));

            pt.hitRect = QRectF(plot.left() + i * slotW, plot.top(), slotW, plot.height());
            pt.anchor = QPointF(cx, topY);

            const bool isHover = (i == hovered_idx_);
            if (isHover) {
                // 极淡列光带 + 避让柱顶数值标注的垂直微光准星（绝不穿过柱顶文字）
                QColor glow = p.accent_subtle;
                glow.setAlpha(isDark ? 95 : 135);
                painter->fillRect(pt.hitRect, glow);

                QColor crossCol = p.accent;
                crossCol.setAlpha(isDark ? 155 : 130);
                painter->setPen(QPen(crossCol, 1.0, Qt::DashLine));
                const double labelTop = topY - 20.0;
                const double labelBottom = topY - 2.0;
                if (pt.value >= 0.0) {
                    if (labelTop > plot.top() + 3.0) {
                        painter->drawLine(QPointF(cx, plot.top()), QPointF(cx, labelTop));
                    }
                    if (topY > labelBottom) {
                        painter->drawLine(QPointF(cx, labelBottom), QPointF(cx, topY));
                    }
                } else {
                    painter->drawLine(QPointF(cx, plot.top()), QPointF(cx, zeroY));
                    const double negLabelBot = topY + h + 20.0;
                    if (negLabelBot < plot.bottom() - 3.0) {
                        painter->drawLine(QPointF(cx, negLabelBot), QPointF(cx, plot.bottom()));
                    }
                }
            }

            const QRectF barRect(cx - barW / 2.0, topY, barW, h);
            QLinearGradient grad(barRect.topLeft(), barRect.bottomLeft());
            if (pt.value < 0.0) {
                grad.setColorAt(0.0, isHover ? p.semantic_removed.lighter(115) : p.semantic_removed);
                grad.setColorAt(1.0, p.semantic_removed.darker(110));
            } else if (isDark) {
                grad.setColorAt(0.0, isHover ? QColor("#748FFC") : QColor("#5C7CFA"));
                grad.setColorAt(1.0, isHover ? QColor("#4C6EF5") : QColor("#3B5BDB"));
            } else {
                grad.setColorAt(0.0, isHover ? QColor("#2F4FDE") : QColor("#3B5BDB"));
                grad.setColorAt(1.0, isHover ? QColor("#5C7CFA") : QColor("#6382FF"));
            }

            painter->setPen(Qt::NoPen);
            painter->setBrush(grad);

            // 顶部 5px 精致圆角，贴合零轴端平直利落
            QPainterPath barPath;
            const double rad = std::min(5.0, std::min(barRect.width() / 2.0, barRect.height() / 2.0));
            if (pt.value >= 0.0) {
                barPath.moveTo(barRect.bottomLeft());
                barPath.lineTo(barRect.left(), barRect.top() + rad);
                barPath.quadTo(barRect.topLeft(), QPointF(barRect.left() + rad, barRect.top()));
                barPath.lineTo(barRect.right() - rad, barRect.top());
                barPath.quadTo(barRect.topRight(), QPointF(barRect.right(), barRect.top() + rad));
                barPath.lineTo(barRect.bottomRight());
                barPath.closeSubpath();
            } else {
                barPath.moveTo(barRect.topLeft());
                barPath.lineTo(barRect.topRight());
                barPath.lineTo(barRect.right(), barRect.bottom() - rad);
                barPath.quadTo(barRect.bottomRight(), QPointF(barRect.right() - rad, barRect.bottom()));
                barPath.lineTo(barRect.left() + rad, barRect.bottom());
                barPath.quadTo(barRect.bottomLeft(), QPointF(barRect.left(), barRect.bottom() - rad));
                barPath.closeSubpath();
            }
            painter->drawPath(barPath);

            // 顶部精致等宽数值标注
            if (isHover || n <= 10) {
                painter->setFont(tm.monoFont(10.5, isHover));
                painter->setPen(isHover ? p.text_primary : p.text_secondary);
                const QString valStr = formatAxisNumber(pt.value);
                const double labelY = (pt.value >= 0.0) ? (topY - 18.0) : (topY + h + 3.0);
                painter->drawText(QRectF(cx - 42.0, labelY, 84.0, 15.0), Qt::AlignCenter, valStr);
            }
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    void paintLineChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                        const ThemeManager& tm, bool isDark) const {
        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();
        for (const auto& pt : bars_) {
            minV = std::min(minV, pt.value);
            maxV = std::max(maxV, pt.value);
        }
        const NiceScale yScale = computeNiceScale(minV, maxV, 5, /*includeZero=*/false);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        const int n = static_cast<int>(bars_.size());
        const double slotW = plot.width() / static_cast<double>(std::max(1, n));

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

        if (screenPts.size() >= 2) {
            // 纵向渐变柔和面积底纹
            QPainterPath area;
            area.moveTo(screenPts.front().x(), plot.bottom());
            for (const auto& sp : screenPts) area.lineTo(sp);
            area.lineTo(screenPts.back().x(), plot.bottom());
            area.closeSubpath();

            QLinearGradient areaGrad(plot.topLeft(), plot.bottomLeft());
            QColor topC = p.accent;
            topC.setAlpha(isDark ? 68 : 48);
            QColor botC = p.accent;
            botC.setAlpha(0);
            areaGrad.setColorAt(0.0, topC);
            areaGrad.setColorAt(1.0, botC);

            painter->setPen(Qt::NoPen);
            painter->setBrush(areaGrad);
            painter->drawPath(area);

            // 平滑抗锯齿 2.2px 主折线
            QPainterPath linePath;
            linePath.moveTo(screenPts.front());
            for (size_t i = 1; i < screenPts.size(); ++i) linePath.lineTo(screenPts[i]);
            painter->setPen(QPen(p.accent, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(linePath);
        }

        // 悬停垂直微光准星
        if (hovered_idx_ >= 0 && hovered_idx_ < n) {
            const double hx = screenPts[static_cast<size_t>(hovered_idx_)].x();
            painter->setPen(QPen(p.accent, 1.0, Qt::DashLine));
            painter->drawLine(QPointF(hx, plot.top()), QPointF(hx, plot.bottom()));
        }

        // 白色/表面色描边数据圆点
        for (int i = 0; i < n; ++i) {
            const bool isHover = (i == hovered_idx_);
            const double r = isHover ? 5.5 : (n <= 32 ? 3.5 : 2.2);
            painter->setPen(QPen(p.bg_surface, isHover ? 2.2 : 1.6));
            painter->setBrush(isHover ? p.accent_hover : p.accent);
            painter->drawEllipse(screenPts[static_cast<size_t>(i)], r, r);
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    void paintScatterChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                           const ThemeManager& tm, bool isDark) const {
        double minX = std::numeric_limits<double>::infinity();
        double maxX = -std::numeric_limits<double>::infinity();
        double minY = std::numeric_limits<double>::infinity();
        double maxY = -std::numeric_limits<double>::infinity();
        for (const auto& pt : scatters_) {
            minX = std::min(minX, pt.x);
            maxX = std::max(maxX, pt.x);
            minY = std::min(minY, pt.y);
            maxY = std::max(maxY, pt.y);
        }
        const NiceScale xScale = computeNiceScale(minX, maxX, 5, false);
        const NiceScale yScale = computeNiceScale(minY, maxY, 5, false);

        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double xSpan = std::max(1e-12, xScale.maxVal - xScale.minVal);
        const double ySpan = std::max(1e-12, yScale.maxVal - yScale.minVal);
        painter->setFont(tm.monoFont(10.5));
        for (double tx : xScale.ticks) {
            const double x = plot.left() + ((tx - xScale.minVal) / xSpan) * plot.width();
            if (x < plot.left() - 1.0 || x > plot.right() + 1.0) continue;
            QColor gx = p.border_hairline;
            gx.setAlpha(isDark ? 95 : 135);
            painter->setPen(QPen(gx, 1.0, Qt::DashLine));
            painter->drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
            painter->setPen(p.text_muted);
            painter->drawText(QRectF(x - 32, plot.bottom() + 6, 64, 18),
                              Qt::AlignHCenter | Qt::AlignTop, formatAxisNumber(tx));
        }

        static const QColor kLightSeries[6] = {
            QColor("#3B5BDB"), QColor("#0F766E"), QColor("#D97706"),
            QColor("#7C3AED"), QColor("#E11D48"), QColor("#0284C7"),
        };
        static const QColor kDarkSeries[6] = {
            QColor("#5C7CFA"), QColor("#34D399"), QColor("#FBBF24"),
            QColor("#A78BFA"), QColor("#FB7185"), QColor("#38BDF8"),
        };
        const QColor* paletteArr = isDark ? kDarkSeries : kLightSeries;
        std::unordered_map<std::string, int> groupColorIdx;

        for (int i = 0; i < static_cast<int>(scatters_.size()); ++i) {
            auto& pt = scatters_[static_cast<size_t>(i)];
            const double sx = plot.left() + ((pt.x - xScale.minVal) / xSpan) * plot.width();
            const double sy = plot.bottom() - ((pt.y - yScale.minVal) / ySpan) * plot.height();
            pt.screenPos = QPointF(sx, sy);

            int colorIdx = 0;
            if (!pt.group.isEmpty()) {
                const std::string gKey = pt.group.toStdString();
                auto it = groupColorIdx.find(gKey);
                if (it == groupColorIdx.end()) {
                    colorIdx = static_cast<int>(groupColorIdx.size()) % 6;
                    groupColorIdx.emplace(gKey, colorIdx);
                } else {
                    colorIdx = it->second;
                }
            }

            const bool isHover = (i == hovered_idx_);
            const QColor base = paletteArr[colorIdx];
            QColor fill = base;
            fill.setAlpha(isHover ? 235 : 135);
            painter->setPen(QPen(isHover ? p.text_primary : base, isHover ? 1.8 : 1.1));
            painter->setBrush(fill);
            painter->drawEllipse(pt.screenPos, isHover ? 6.2 : 4.2, isHover ? 6.2 : 4.2);
        }

        // 悬停十字微光准星
        if (hovered_idx_ >= 0 && hovered_idx_ < static_cast<int>(scatters_.size())) {
            const QPointF sp = scatters_[static_cast<size_t>(hovered_idx_)].screenPos;
            QColor cross = p.accent;
            cross.setAlpha(150);
            painter->setPen(QPen(cross, 1.0, Qt::DashLine));
            painter->drawLine(QPointF(sp.x(), plot.top()), QPointF(sp.x(), plot.bottom()));
            painter->drawLine(QPointF(plot.left(), sp.y()), QPointF(plot.right(), sp.y()));
        }

        if (!groupColorIdx.empty()) {
            const QFont legFont = tm.uiFont(10);
            painter->setFont(legFont);
            const QFontMetrics fm(legFont);
            double curX = plot.right() - 4.0;
            const double legY = plot.top() - 18.0;
            for (const auto& [gName, cIdx] : groupColorIdx) {
                const QString lbl = QString::fromStdString(gName);
                const double w = fm.horizontalAdvance(lbl) + 18.0;
                if (curX - w < plot.left()) break;
                curX -= w;
                painter->setPen(Qt::NoPen);
                painter->setBrush(paletteArr[cIdx]);
                painter->drawEllipse(QPointF(curX + 4.0, legY + 6.0), 3.5, 3.5);
                painter->setPen(p.text_secondary);
                painter->drawText(QRectF(curX + 11.0, legY, w - 12.0, 13.0),
                                  Qt::AlignLeft | Qt::AlignVCenter, lbl);
                curX -= 6.0;
            }
        }
    }

    void paintBoxplotChart(QPainter* painter, const QRectF& plot, const ThemePalette& p,
                           const ThemeManager& tm, bool isDark) const {
        double minV = std::numeric_limits<double>::infinity();
        double maxV = -std::numeric_limits<double>::infinity();
        for (const auto& b : boxes_) {
            minV = std::min(minV, b.minV);
            maxV = std::max(maxV, b.maxV);
        }
        const NiceScale yScale = computeNiceScale(minV, maxV, 5, false);
        drawOpenGridAndYAxis(painter, plot, yScale, p, tm, isDark);

        const double span = std::max(1e-12, yScale.maxVal - yScale.minVal);
        auto yOf = [&](double v) {
            return plot.bottom() - ((v - yScale.minVal) / span) * plot.height();
        };

        const int n = static_cast<int>(boxes_.size());
        const double slotW = plot.width() / static_cast<double>(n);
        const double boxW = std::clamp(slotW * 0.36, 12.0, 38.0);
        const double capW = boxW * 0.46;

        std::vector<QString> labels;
        labels.reserve(boxes_.size());

        for (int i = 0; i < n; ++i) {
            auto& b = boxes_[static_cast<size_t>(i)];
            labels.push_back(b.isNull ? QStringLiteral("NULL") : b.label);

            const double cx = plot.left() + (i + 0.5) * slotW;
            const double yMin = yOf(b.minV);
            const double yQ1 = yOf(b.q1);
            const double yMed = yOf(b.median);
            const double yQ3 = yOf(b.q3);
            const double yMax = yOf(b.maxV);
            const double yMean = yOf(b.mean);

            b.hitRect = QRectF(plot.left() + i * slotW, plot.top(), slotW, plot.height());
            b.anchor = QPointF(cx, yMax);

            const bool isHover = (i == hovered_idx_);
            if (isHover) {
                QColor band = p.accent_subtle;
                band.setAlpha(isDark ? 95 : 135);
                painter->fillRect(b.hitRect, band);
            }

            // 出版级纤细胡须线
            QColor whiskerCol = isHover ? p.accent_hover : p.text_muted;
            painter->setPen(QPen(whiskerCol, 1.35, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(QPointF(cx, yMax), QPointF(cx, yQ3));
            painter->drawLine(QPointF(cx, yQ1), QPointF(cx, yMin));
            painter->drawLine(QPointF(cx - capW / 2.0, yMax), QPointF(cx + capW / 2.0, yMax));
            painter->drawLine(QPointF(cx - capW / 2.0, yMin), QPointF(cx + capW / 2.0, yMin));

            // 半透明柔和靛蓝四分位箱体
            const double boxTop = std::min(yQ3, yQ1);
            const double boxH = std::max(3.0, std::abs(yQ1 - yQ3));
            QColor boxFill = p.accent;
            boxFill.setAlpha(isDark ? (isHover ? 82 : 56) : (isHover ? 58 : 36));
            const QColor boxStroke = isHover ? p.accent_hover : p.accent;
            painter->setPen(QPen(boxStroke, 1.4));
            painter->setBrush(boxFill);
            painter->drawRoundedRect(QRectF(cx - boxW / 2.0, boxTop, boxW, boxH), 4.0, 4.0);

            // 清晰中位数加粗横线
            painter->setPen(QPen(isHover ? p.accent_hover : p.accent, 2.3, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(QPointF(cx - boxW / 2.0 + 1.5, yMed),
                              QPointF(cx + boxW / 2.0 - 1.5, yMed));

            // 暖琥珀菱形均值点
            QPainterPath diamond;
            const double dr = isHover ? 4.4 : 3.6;
            diamond.moveTo(cx, yMean - dr);
            diamond.lineTo(cx + dr, yMean);
            diamond.lineTo(cx, yMean + dr);
            diamond.lineTo(cx - dr, yMean);
            diamond.closeSubpath();
            painter->setPen(QPen(p.bg_surface, 1.1));
            painter->setBrush(QColor("#F59E0B"));
            painter->drawPath(diamond);
        }

        drawCategoryXLabels(painter, plot, labels, p, tm);
    }

    // 悬停深色圆角悬浮阴影 Tooltip 卡片
    void paintFloatingTooltip(QPainter* painter, const QRectF& plot,
                              const ThemeManager& tm) const {
        QString header;
        QStringList lines;
        QPointF anchor;

        if ((type_ == ChartType::Bar || type_ == ChartType::Line) &&
            hovered_idx_ < static_cast<int>(bars_.size())) {
            const auto& pt = bars_[static_cast<size_t>(hovered_idx_)];
            header = pt.isNull ? QStringLiteral("NULL") : pt.label;
            lines << QStringLiteral("%1: %2").arg(y_label_, formatTooltipNumber(pt.value));
            lines << QStringLiteral("点击筛选此分类");
            anchor = pt.anchor;
        } else if (type_ == ChartType::Scatter &&
                   hovered_idx_ < static_cast<int>(scatters_.size())) {
            const auto& pt = scatters_[static_cast<size_t>(hovered_idx_)];
            header = pt.group.isEmpty() ? QStringLiteral("数据点") : pt.group;
            lines << QStringLiteral("%1: %2").arg(x_label_, formatTooltipNumber(pt.x));
            lines << QStringLiteral("%1: %2").arg(y_label_, formatTooltipNumber(pt.y));
            anchor = pt.screenPos;
        } else if (type_ == ChartType::Boxplot &&
                   hovered_idx_ < static_cast<int>(boxes_.size())) {
            const auto& b = boxes_[static_cast<size_t>(hovered_idx_)];
            header = QStringLiteral("%1 (样本 %2)")
                         .arg(b.isNull ? QStringLiteral("NULL") : b.label)
                         .arg(b.count);
            lines << QStringLiteral("中位数 %1 · 均值 %2")
                         .arg(formatAxisNumber(b.median), formatAxisNumber(b.mean));
            lines << QStringLiteral("Q1 %1 ~ Q3 %2")
                         .arg(formatAxisNumber(b.q1), formatAxisNumber(b.q3));
            anchor = b.anchor;
        } else {
            return;
        }

        const QFont headF = tm.uiFont(11, true);
        const QFont bodyF = tm.monoFont(10.5);
        const QFontMetrics headFm(headF);
        const QFontMetrics bodyFm(bodyF);

        int maxW = headFm.horizontalAdvance(header);
        for (const QString& l : lines) {
            maxW = std::max(maxW, bodyFm.horizontalAdvance(l));
        }

        const double cardW = static_cast<double>(maxW) + 24.0;
        const double lineH = 16.0;
        const double cardH = 18.0 + 18.0 + static_cast<double>(lines.size()) * lineH;

        const double horizGap = (type_ == ChartType::Bar) ? 28.0 : 16.0;
        double x = anchor.x() + horizGap;
        if (x + cardW > plot.right()) {
            x = anchor.x() - cardW - horizGap;
        }
        x = std::clamp(x, plot.left() + 4.0,
                       std::max(plot.left() + 4.0, plot.right() - cardW - 4.0));
        double y = std::clamp(anchor.y() + 6.0, plot.top() + 4.0,
                              std::max(plot.top() + 4.0, plot.bottom() - cardH - 4.0));

        const QRectF cardRect(x, y, cardW, cardH);

        // 柔和多层弥散阴影
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0, 0, 0, 28));
        painter->drawRoundedRect(cardRect.translated(0, 4).adjusted(-1, -1, 1, 1), 9.0, 9.0);
        painter->setBrush(QColor(0, 0, 0, 44));
        painter->drawRoundedRect(cardRect.translated(0, 2), 8.0, 8.0);

        // 深色精致玻璃态底卡（浅色/深色模式下均保持高对比悬浮感）
        painter->setPen(QPen(QColor(255, 255, 255, 30), 1.0));
        painter->setBrush(QColor(17, 20, 27, 242));
        painter->drawRoundedRect(cardRect, 8.0, 8.0);

        painter->setFont(headF);
        painter->setPen(QColor("#F8FAFC"));
        painter->drawText(QRectF(cardRect.left() + 11, cardRect.top() + 8, cardW - 22, 16),
                          Qt::AlignLeft | Qt::AlignVCenter, header);

        painter->setFont(bodyF);
        for (int i = 0; i < lines.size(); ++i) {
            const bool isHint = (i == lines.size() - 1 && lines[i].contains(QStringLiteral("点击")));
            painter->setPen(isHint ? QColor("#94A3B8") : QColor("#CBD5E1"));
            painter->drawText(
                QRectF(cardRect.left() + 11, cardRect.top() + 26 + i * lineH, cardW - 22, lineH),
                Qt::AlignLeft | Qt::AlignVCenter, lines[i]);
        }
    }

    ChartType type_ = ChartType::Bar;
    QString title_;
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
    int topN = 20;

    uint64_t generation = 0;
    QueryHandle activeHandle;
    bool syncingUi = false;

    QFrame* controlBar = nullptr;
    QFrame* segWrap = nullptr;
    QButtonGroup* typeGroup = nullptr;
    std::array<QPushButton*, 4> typeButtons{nullptr, nullptr, nullptr, nullptr};
    QComboBox* xCombo = nullptr;
    QComboBox* yCombo = nullptr;
    QComboBox* aggCombo = nullptr;
    QSpinBox* topNSpin = nullptr;
    QPushButton* exportBtn = nullptr;
    ChartCanvas* canvas = nullptr;

    ~Impl() { activeHandle.cancel(); }

    void refreshIcons() {
        const auto& p = ThemeManager::instance().palette();
        static constexpr std::array<IconId, 4> kTypeIcons = {
            IconId::ChartBar, IconId::ChartLine, IconId::ChartScatter, IconId::ChartBox};
        for (size_t i = 0; i < 4; ++i) {
            if (!typeButtons[i]) continue;
            const bool active = typeButtons[i]->isChecked();
            typeButtons[i]->setIcon(
                renderIcon(kTypeIcons[i], active ? p.text_primary : p.text_secondary, 13, 1.55));
        }
        if (exportBtn) {
            exportBtn->setIcon(renderIcon(IconId::Export, p.text_secondary, 14, 1.55));
        }
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        const bool isDark = (ThemeManager::instance().mode() == ThemeMode::Dark);
        const QString pillBg = isDark ? QStringLiteral("#1C212C") : QStringLiteral("#F1F2F6");
        const QString pillHover = isDark ? QStringLiteral("#252C3A") : QStringLiteral("#E7EAF0");
        const QString segActiveBg = isDark ? QStringLiteral("#272E3D") : QStringLiteral("#FFFFFF");

        if (controlBar) {
            controlBar->setStyleSheet(
                QStringLiteral(
                    "QFrame#chartControlBar { background-color: %1; border-bottom: 1px solid %2; }"
                    "QFrame#chartSegWrap { background-color: %3; border-radius: 7px; border: none; }"
                    "QPushButton[chartSeg=\"true\"] { background: transparent; color: %4; border: none; "
                    "  border-radius: 5px; padding: 3px 9px; font-size: 12px; font-weight: 500; min-height: 20px; }"
                    "QPushButton[chartSeg=\"true\"]:hover { color: %5; }"
                    "QPushButton[chartSeg=\"true\"]:checked { background-color: %6; color: %5; font-weight: 600; }"
                    "QComboBox[chartPill=\"true\"] {"
                    "  background-color: %3; color: %5; border: 1px solid transparent;"
                    "  border-radius: 6px; padding: 2px 22px 2px 8px; min-height: 20px; font-size: 12px; }"
                    "QSpinBox[chartPill=\"true\"] {"
                    "  background-color: %3; color: %5; border: 1px solid transparent;"
                    "  border-radius: 6px; padding: 2px 2px 2px 8px; min-height: 20px; font-size: 12px; }"
                    "QComboBox[chartPill=\"true\"]:hover, QSpinBox[chartPill=\"true\"]:hover {"
                    "  background-color: %7; }"
                    "QComboBox[chartPill=\"true\"]:disabled, QSpinBox[chartPill=\"true\"]:disabled {"
                    "  color: %8; background-color: %3; }")
                    .arg(p.bg_surface.name(), p.border_hairline.name(), pillBg,
                         p.text_secondary.name(), p.text_primary.name(), segActiveBg, pillHover,
                         p.text_muted.name()));
        }
        refreshIcons();
        if (canvas) canvas->update();
    }

    void populateCombos() {
        syncingUi = true;
        xCombo->clear();
        yCombo->clear();

        yCombo->addItem(QStringLiteral("记录数"), QString::fromLatin1(kCountRowsSentinel));

        for (const auto& col : columns) {
            const QString name = QString::fromStdString(col.name);
            xCombo->addItem(name, name);
            if (is_numeric_category(col.category) && !col.is_code_like) {
                yCombo->addItem(name, name);
            }
        }
        if (yCombo->count() == 1) {
            for (const auto& col : columns) {
                const QString name = QString::fromStdString(col.name);
                yCombo->addItem(name, name);
            }
        }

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

        syncControlsFromSpec();
        syncingUi = false;
    }

    void syncControlsFromSpec() {
        syncingUi = true;
        const int typeIdx = std::clamp(static_cast<int>(spec.type), 0, 3);
        if (typeButtons[static_cast<size_t>(typeIdx)]) {
            typeButtons[static_cast<size_t>(typeIdx)]->setChecked(true);
        }

        const int xIdx = xCombo->findData(QString::fromStdString(spec.x_column));
        if (xIdx >= 0) xCombo->setCurrentIndex(xIdx);

        const int yIdx = yCombo->findData(QString::fromStdString(spec.y_column));
        if (yIdx >= 0) yCombo->setCurrentIndex(yIdx);

        const bool supportsAgg = (spec.type == ChartType::Bar || spec.type == ChartType::Line) &&
                                 (spec.y_column != kCountRowsSentinel);
        aggCombo->setEnabled(supportsAgg);
        refreshIcons();
        syncingUi = false;
    }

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
            case ChartAgg::Max: return QStringLiteral("最大值");
            case ChartAgg::Min: return QStringLiteral("最小值");
        }
        return QStringLiteral("求和");
    }

    void fetchChartData() {
        activeHandle.cancel();
        ++generation;

        const QString cleanSrc = stripTrailingSemicolons(sourceSql);
        if (!engine || cleanSrc.isEmpty() || spec.x_column.empty()) {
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
                canvas->setEmpty(QStringLiteral("箱线图需要选择数值类型的 Y 轴列"));
                return;
            }
            yTitle = QString::fromStdString(spec.y_column);
            chartSql = QStringLiteral(
                           "WITH _chart_src AS (%1) "
                           "SELECT CAST(%2 AS VARCHAR) AS _x, "
                           "MIN(CAST(%3 AS DOUBLE)) AS _min, "
                           "QUANTILE_CONT(CAST(%3 AS DOUBLE), 0.25) AS _q1, "
                           "MEDIAN(CAST(%3 AS DOUBLE)) AS _med, "
                           "QUANTILE_CONT(CAST(%3 AS DOUBLE), 0.75) AS _q3, "
                           "MAX(CAST(%3 AS DOUBLE)) AS _max, "
                           "AVG(CAST(%3 AS DOUBLE)) AS _mean, "
                           "COUNT(%3) AS _cnt, "
                           "(%2 IS NULL) AS _is_null "
                           "FROM _chart_src WHERE %3 IS NOT NULL "
                           "GROUP BY 1, 9 ORDER BY _cnt DESC LIMIT %4")
                           .arg(cleanSrc, QString::fromStdString(qx), QString::fromStdString(qy))
                           .arg(topN);
        }

        const QString title = spec.title.empty()
                                  ? QStringLiteral("%1 · %2").arg(xTitle, yTitle)
                                  : QString::fromStdString(spec.title);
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
            [self, gen, chartType, title, xTitle, yTitle](Result<QueryResultTable> res) {
                if (!self) return;
                auto sharedRes = std::make_shared<Result<QueryResultTable>>(std::move(res));
                QMetaObject::invokeMethod(
                    self,
                    [self, gen, chartType, title, xTitle, yTitle, sharedRes]() {
                        if (!self || self->d_->generation != gen) return;
                        if (!sharedRes->has_value()) {
                            const auto& err = sharedRes->error();
                            if (err.code == ErrorCode::Cancelled) return;
                            self->d_->canvas->setError(
                                QString::fromStdString(err.full_message()));
                            return;
                        }
                        self->d_->applyQueryResult(chartType, title, xTitle, yTitle,
                                                   sharedRes->value());
                    },
                    Qt::QueuedConnection);
            });
    }

    void applyQueryResult(ChartType chartType, const QString& title, const QString& xTitle,
                          const QString& yTitle, const QueryResultTable& table) {
        if (table.rows.empty()) {
            canvas->setEmpty(QStringLiteral("当前条件下无可视化数据"));
            return;
        }

        if (chartType == ChartType::Bar || chartType == ChartType::Line) {
            std::vector<BarPoint> pts;
            pts.reserve(table.rows.size());
            for (const auto& row : table.rows) {
                if (row.size() < 2) continue;
                BarPoint pt;
                pt.isNull = row[0].is_null ||
                            (row.size() >= 3 && (row[2].text == "true" || row[2].text == "1"));
                pt.label = pt.isNull ? QString() : QString::fromStdString(row[0].text);
                auto val = parseDoubleC(row[1]);
                if (!val.has_value()) continue;
                pt.value = *val;
                pts.push_back(std::move(pt));
            }
            canvas->setBarOrLineData(chartType, title, xTitle, yTitle, std::move(pts));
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
            canvas->setScatterData(title, xTitle, yTitle, std::move(pts));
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
                items.push_back(std::move(b));
            }
            canvas->setBoxplotData(title, xTitle, yTitle, std::move(items));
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

    // 36px 无框极简内联头部（左侧矢量分段胶囊 + 中间柔和胶囊选择器 + 右侧无框图标按钮）
    d_->controlBar = new QFrame(this);
    d_->controlBar->setObjectName(QStringLiteral("chartControlBar"));
    d_->controlBar->setFixedHeight(38);
    auto* barLayout = new QHBoxLayout(d_->controlBar);
    barLayout->setContentsMargins(14, 4, 10, 4);
    barLayout->setSpacing(10);

    // 左侧：4 段式胶囊图表类型切换器（带矢量小图标）
    d_->segWrap = new QFrame(d_->controlBar);
    d_->segWrap->setObjectName(QStringLiteral("chartSegWrap"));
    auto* segLay = new QHBoxLayout(d_->segWrap);
    segLay->setContentsMargins(3, 2, 3, 2);
    segLay->setSpacing(2);

    d_->typeGroup = new QButtonGroup(this);
    d_->typeGroup->setExclusive(true);

    const std::array<QString, 4> typeLabels = {
        QStringLiteral("柱状"), QStringLiteral("折线"),
        QStringLiteral("散点"), QStringLiteral("箱线")};
    for (int i = 0; i < 4; ++i) {
        auto* btn = new QPushButton(typeLabels[static_cast<size_t>(i)], d_->segWrap);
        btn->setCheckable(true);
        btn->setProperty("chartSeg", true);
        btn->setIconSize(QSize(13, 13));
        btn->setCursor(Qt::PointingHandCursor);
        if (i == 0) btn->setChecked(true);
        d_->typeGroup->addButton(btn, i);
        d_->typeButtons[static_cast<size_t>(i)] = btn;
        segLay->addWidget(btn);
    }
    barLayout->addWidget(d_->segWrap);

    auto makeMutedLabel = [&](const QString& text) {
        auto* l = new QLabel(text, d_->controlBar);
        l->setProperty("muted", true);
        l->setFont(ThemeManager::instance().uiFont(11));
        return l;
    };

    barLayout->addWidget(makeMutedLabel(QStringLiteral("X")));
    d_->xCombo = new QComboBox(d_->controlBar);
    d_->xCombo->setProperty("chartPill", true);
    d_->xCombo->setMinimumWidth(92);
    barLayout->addWidget(d_->xCombo);

    barLayout->addWidget(makeMutedLabel(QStringLiteral("Y")));
    d_->yCombo = new QComboBox(d_->controlBar);
    d_->yCombo->setProperty("chartPill", true);
    d_->yCombo->setMinimumWidth(96);
    barLayout->addWidget(d_->yCombo);

    barLayout->addWidget(makeMutedLabel(QStringLiteral("聚合")));
    d_->aggCombo = new QComboBox(d_->controlBar);
    d_->aggCombo->setProperty("chartPill", true);
    d_->aggCombo->addItem(QStringLiteral("求和"), static_cast<int>(ChartAgg::Sum));
    d_->aggCombo->addItem(QStringLiteral("均值"), static_cast<int>(ChartAgg::Avg));
    d_->aggCombo->addItem(QStringLiteral("计数"), static_cast<int>(ChartAgg::Count));
    d_->aggCombo->addItem(QStringLiteral("最大"), static_cast<int>(ChartAgg::Max));
    d_->aggCombo->addItem(QStringLiteral("最小"), static_cast<int>(ChartAgg::Min));
    d_->aggCombo->setMinimumWidth(68);
    barLayout->addWidget(d_->aggCombo);

    barLayout->addWidget(makeMutedLabel(QStringLiteral("上限")));
    d_->topNSpin = new QSpinBox(d_->controlBar);
    d_->topNSpin->setProperty("chartPill", true);
    d_->topNSpin->setRange(5, 500);
    d_->topNSpin->setValue(20);
    d_->topNSpin->setFixedWidth(70);
    barLayout->addWidget(d_->topNSpin);

    barLayout->addStretch(1);

    // 右侧：无框极简图标按钮（导出 PNG）
    d_->exportBtn = new QPushButton(d_->controlBar);
    d_->exportBtn->setProperty("variant", QStringLiteral("ghost"));
    d_->exportBtn->setIconSize(QSize(14, 14));
    d_->exportBtn->setFixedSize(28, 28);
    d_->exportBtn->setCursor(Qt::PointingHandCursor);
    d_->exportBtn->setToolTip(QStringLiteral("导出图表为高清 PNG"));
    barLayout->addWidget(d_->exportBtn);

    rootLayout->addWidget(d_->controlBar);

    // 期刊级原生 QPainter 画布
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
    rootLayout->addWidget(d_->canvas, 1);

    auto onControlChanged = [this]() {
        if (d_->syncingUi) return;
        const int checkedId = d_->typeGroup->checkedId();
        if (checkedId >= 0 && checkedId <= 3) {
            d_->spec.type = static_cast<ChartType>(checkedId);
        }
        d_->spec.x_column = d_->xCombo->currentData().toString().toStdString();
        d_->spec.y_column = d_->yCombo->currentData().toString().toStdString();
        d_->agg = static_cast<ChartAgg>(d_->aggCombo->currentData().toInt());
        d_->topN = d_->topNSpin->value();
        d_->syncControlsFromSpec();
        emit chartSpecChanged(d_->spec);
        refresh();
    };

    connect(d_->typeGroup, &QButtonGroup::idClicked, this,
            [onControlChanged](int) { onControlChanged(); });
    connect(d_->xCombo, &QComboBox::currentIndexChanged, this, onControlChanged);
    connect(d_->yCombo, &QComboBox::currentIndexChanged, this, onControlChanged);
    connect(d_->aggCombo, &QComboBox::currentIndexChanged, this, onControlChanged);
    connect(d_->topNSpin, &QSpinBox::valueChanged, this, onControlChanged);

    connect(d_->exportBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("导出图表为 PNG 图片"), QStringLiteral("chart.png"),
            QStringLiteral("PNG 图片 (*.png)"));
        if (!path.isEmpty()) {
            exportPng(path);
        }
    });

    d_->applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { d_->applyTheme(); });
}

ExploratoryChartWidget::~ExploratoryChartWidget() = default;

void ExploratoryChartWidget::setSourceQuery(const QString& sql,
                                            const std::vector<ColumnSchema>& columns) {
    d_->sourceSql = sql;
    d_->columns = columns;
    d_->populateCombos();
    refresh();
}

void ExploratoryChartWidget::setChartSpec(const ChartSpec& spec) {
    d_->spec = spec;
    d_->syncControlsFromSpec();
    refresh();
}

ChartSpec ExploratoryChartWidget::chartSpec() const {
    return d_->spec;
}

void ExploratoryChartWidget::refresh() {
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
    d_->canvas->renderToPainter(&painter, QRectF(QPointF(0, 0), QSizeF(logicalSize)));
    painter.end();

    return pixmap.save(filePath, "PNG");
}

} // namespace aurry::ui
