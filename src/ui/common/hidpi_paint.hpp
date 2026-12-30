#pragma once

#include <QColor>
#include <QGuiApplication>
#include <QPaintDevice>
#include <QPainter>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QWidget>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace aurry::ui {

// ============================================================================
// HiDPI Device-Pixel Snapping & QPixmapCache Key Primitives (Qt 6.8.3 PassThrough)
// ============================================================================

[[nodiscard]] inline qreal painterDpr(const QPainter& p) noexcept {
    if (const QPaintDevice* dev = p.device()) {
        const qreal d = dev->devicePixelRatioF();
        if (d > 0.0 && std::isfinite(d)) return std::max<qreal>(1.0, d);
    }
    return 1.0;
}

[[nodiscard]] inline qreal widgetDpr(const QWidget* w) noexcept {
    if (w) {
        const qreal d = w->devicePixelRatioF();
        if (d > 0.0 && std::isfinite(d)) return std::max<qreal>(1.0, d);
    }
    return 1.0;
}

// Quantize fractional DPR to 0.25 steps (1.0, 1.25, 1.5, 1.75, 2.0, 2.25, 3.0...)
// keeping QPixmapCache cardinality strictly bounded.
[[nodiscard]] inline qreal quantizedIconDpr(qreal rawDpr) noexcept {
    if (!std::isfinite(rawDpr) || rawDpr <= 0.0) return 2.0;
    return std::clamp(std::round(rawDpr * 4.0) * 0.25, 1.0, 4.0);
}

// Default HiDPI floor >= 2.0 so icons remain razor-sharp on Retina, offscreen 2x grabs,
// and 1x downscales while scaling natively up to 3x/4x on ultra-high-DPI monitors.
[[nodiscard]] inline qreal defaultIconRenderDpr(qreal explicitDpr = 0.0) noexcept {
    if (explicitDpr > 0.0 && std::isfinite(explicitDpr)) {
        return quantizedIconDpr(explicitDpr);
    }
    const qreal appDpr = QGuiApplication::instance() ? qApp->devicePixelRatio() : 2.0;
    return std::max<qreal>(2.0, quantizedIconDpr(appDpr));
}

// Snap a fill edge cleanly to an exact physical device pixel boundary
[[nodiscard]] inline qreal snapToDevicePixel(qreal logicalCoord, qreal dpr) noexcept {
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    return std::round(logicalCoord * safeDpr) / safeDpr;
}

// Snap a 1px hairline stroke center so it lands on an exact physical pixel center
// across 1.0x, 1.25x, 1.5x, 1.75x, 2.0x, and 3.0x PassThrough HiDPI scaling.
[[nodiscard]] inline qreal snapHairlineCoord(qreal logicalCoord, qreal dpr) noexcept {
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    return (std::floor(logicalCoord * safeDpr) + 0.5) / safeDpr;
}

// Snap a stroked border rectangle's 4 sides cleanly to device pixels (eliminates blurry 0.5px rims)
[[nodiscard]] inline QRectF snapStrokeRect(const QRectF& rect, qreal dpr,
                                           qreal strokeWidth = 1.0) noexcept {
    const qreal safeDpr = std::max<qreal>(1.0, dpr);
    const qreal half = std::max<qreal>(0.0, strokeWidth) * 0.5;
    const qreal left = snapToDevicePixel(rect.left(), safeDpr) + half;
    const qreal top = snapToDevicePixel(rect.top(), safeDpr) + half;
    const qreal right = snapToDevicePixel(rect.right(), safeDpr) - half;
    const qreal bottom = snapToDevicePixel(rect.bottom(), safeDpr) - half;
    return QRectF(QPointF(left, top), QPointF(std::max(left, right), std::max(top, bottom)));
}

// Draw a razor-sharp horizontal rule aligned to physical device pixels
inline void drawSnappedHorizontalRule(QPainter& p, qreal x1, qreal x2, qreal y,
                                      const QColor& color, qreal width = 1.0) {
    const qreal dpr = painterDpr(p);
    const qreal sy = snapHairlineCoord(y, dpr);
    const qreal sx1 = snapToDevicePixel(x1, dpr);
    const qreal sx2 = snapToDevicePixel(x2, dpr);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::FlatCap));
    p.drawLine(QPointF(sx1, sy), QPointF(sx2, sy));
}

// Draw a razor-sharp vertical rule aligned to physical device pixels
inline void drawSnappedVerticalRule(QPainter& p, qreal x, qreal y1, qreal y2,
                                    const QColor& color, qreal width = 1.0) {
    const qreal dpr = painterDpr(p);
    const qreal sx = snapHairlineCoord(x, dpr);
    const qreal sy1 = snapToDevicePixel(y1, dpr);
    const qreal sy2 = snapToDevicePixel(y2, dpr);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::FlatCap));
    p.drawLine(QPointF(sx, sy1), QPointF(sx, sy2));
}

// Stack-formatted QPixmapCache key for vector icons (zero intermediate std::string!)
[[nodiscard]] inline QString buildIconCacheKey(uint32_t iconIndex, QRgb rgba, int logicalPx,
                                               int strokeX100, int dprX100) {
    char buf[64];
    char* p = buf;
    char* const end = buf + sizeof(buf);
    *p++ = 'a';
    *p++ = 'i';
    auto appendHex = [&](uint32_t v) noexcept {
        *p++ = '_';
        auto [next, ec] = std::to_chars(p, end, v, 16);
        if (ec == std::errc{}) p = next;
    };
    auto appendDec = [&](int v) noexcept {
        *p++ = '_';
        auto [next, ec] = std::to_chars(p, end, v, 10);
        if (ec == std::errc{}) p = next;
    };
    appendDec(static_cast<int>(iconIndex));
    appendHex(static_cast<uint32_t>(rgba));
    appendDec(logicalPx);
    appendDec(strokeX100);
    appendDec(dprX100);
    return QString::fromLatin1(buf, static_cast<qsizetype>(p - buf));
}

// Stack-formatted QPixmapCache key for BrandMark emblem
[[nodiscard]] inline QString buildBrandCacheKey(int logicalPx, bool darkMode, int dprX100) {
    char buf[40];
    char* p = buf;
    char* const end = buf + sizeof(buf);
    *p++ = 'a';
    *p++ = 'b';
    *p++ = '_';
    if (auto [n1, ec1] = std::to_chars(p, end, logicalPx, 10); ec1 == std::errc{}) p = n1;
    *p++ = '_';
    *p++ = darkMode ? '1' : '0';
    *p++ = '_';
    if (auto [n2, ec2] = std::to_chars(p, end, dprX100, 10); ec2 == std::errc{}) p = n2;
    return QString::fromLatin1(buf, static_cast<qsizetype>(p - buf));
}

} // namespace aurry::ui
