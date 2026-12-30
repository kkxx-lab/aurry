#include "ui/theme/aurry_controls.hpp"

#include "ui/common/hidpi_paint.hpp"
#include "ui/common/motion.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QChildEvent>
#include <QCursor>
#include <QDialog>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QShowEvent>
#include <QStatusBar>
#include <QStyle>
#include <QTextLayout>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace aurry::ui {

namespace {

QColor blendColor(const QColor& a, const QColor& b, qreal t) {
    t = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(
        a.redF() + (b.redF() - a.redF()) * t,
        a.greenF() + (b.greenF() - a.greenF()) * t,
        a.blueF() + (b.blueF() - a.blueF()) * t,
        a.alphaF() + (b.alphaF() - a.alphaF()) * t);
}

void repolishWidget(QWidget* w) {
    if (!w) return;
    if (auto* s = w->style()) {
        s->unpolish(w);
        s->polish(w);
    }
    w->update();
}

} // namespace

// ============================================================================
// paintFloatingSheet — 12px concentric matte floating sheet + 5-pass soft neutral shadow + chamfer
// ============================================================================

void paintFloatingSheet(QPainter& p, const QRectF& cardRect, qreal radius,
                        bool drawBorder, bool radialTopGlow) {
    (void)radialTopGlow; // Strictly forced OFF per Anti-AI-Slop Veto Law

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    // 5-pass calibrated cool-neutral grounding shadow (outermost to innermost)
    constexpr std::array<qreal, 5> kExpand = {13.0, 9.0, 5.0, 2.0, 1.0};
    constexpr std::array<qreal, 5> kOffsetY = {9.0, 6.0, 3.0, 1.0, 0.0};
    constexpr std::array<int, 5> kLightAlphas = {3, 5, 8, 12, 16};
    constexpr std::array<int, 5> kDarkAlphas = {10, 18, 28, 42, 62};

    p.setPen(Qt::NoPen);
    for (size_t i = 0; i < 5; ++i) {
        QColor sh = pal.shadow_color;
        sh.setAlpha(isDark ? kDarkAlphas[i] : kLightAlphas[i]);
        p.setBrush(sh);
        const qreal ex = kExpand[i];
        const QRectF r = cardRect.adjusted(-ex, -ex + kOffsetY[i], ex, ex + kOffsetY[i]);
        p.drawRoundedRect(r, radius + ex * 0.50, radius + ex * 0.50);
    }

    // Matte heavy-stock popover surface fill
    p.setPen(Qt::NoPen);
    p.setBrush(pal.bg_popover);
    p.drawRoundedRect(cardRect, radius, radius);

    if (drawBorder) {
        // 1px crisp HiDPI-snapped outer contour
        const qreal dpr = painterDpr(p);
        const QRectF snappedRim = snapStrokeRect(cardRect, dpr, 1.0);
        p.setPen(QPen(pal.border_strong, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(snappedRim, radius, radius);

        // Whisper-subtle top chamfer catch (dark mode rgba(255,255,255,0.07))
        if (cardRect.width() > 4.0) {
            const qreal insetX = std::min(radius, cardRect.width() * 0.35);
            const QColor chamfer = isDark ? QColor(255, 255, 255, 18) : pal.specular_top;
            if (chamfer.alpha() > 0) {
                const qreal cy = snapHairlineCoord(cardRect.top() + 1.0, dpr);
                p.setPen(QPen(chamfer, 1.0, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(cardRect.left() + insetX, cy),
                           QPointF(cardRect.right() - insetX, cy));
            }
        }
    }

    p.restore();
}

// ============================================================================
// paintSculptedSurface — Honest 4% matte overhead physical falloff (zero neon/gloss)
// ============================================================================

void paintSculptedSurface(QPainter& p, const QRectF& rect, qreal radius,
                          const QColor& topCol, const QColor& botCol,
                          const QColor& borderCol, const QColor& topSpecular,
                          bool drawShadow, const QColor& shadowCol) {
    if (!rect.isValid() || rect.width() <= 0.0 || rect.height() <= 0.0) {
        return;
    }

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    if (drawShadow && shadowCol.isValid() && shadowCol.alpha() > 0) {
        QColor sh = shadowCol;
        sh.setAlpha(std::min(sh.alpha(), 28));
        p.setPen(Qt::NoPen);
        p.setBrush(sh);
        p.drawRoundedRect(rect.translated(0.0, 1.0), radius, radius);
    }

    QLinearGradient grad(rect.topLeft(), rect.bottomLeft());
    grad.setColorAt(0.0, topCol);
    grad.setColorAt(1.0, botCol);
    p.setPen(Qt::NoPen);
    p.setBrush(grad);
    p.drawRoundedRect(rect, radius, radius);

    if (borderCol.isValid() && borderCol.alpha() > 0) {
        p.setPen(QPen(borderCol, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }

    if (topSpecular.isValid() && topSpecular.alpha() > 0 && rect.width() > 4.0) {
        const qreal insetX = std::min(radius, rect.width() * 0.35);
        p.setPen(QPen(topSpecular, 0.9, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(rect.left() + insetX, rect.top() + 1.15),
                   QPointF(rect.right() - insetX, rect.top() + 1.15));
    }

    p.restore();
}

// ============================================================================
// AurryWorkspaceCard — Calm 10px concentric architectural folio + corner-mask + top-seam shimmer
// ============================================================================

namespace {

class AurryFolioFrameOverlay final : public QWidget {
public:
    AurryFolioFrameOverlay(AurryWorkspaceCard* owner, const qreal* radiusPtr)
        : QWidget(owner), radiusPtr_(radiusPtr) {
        setObjectName(QStringLiteral("aurryFolioFrameOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_StyledBackground, false);
        setFocusPolicy(Qt::NoFocus);

        shimmerAnim_ = new QVariantAnimation(this);
        shimmerAnim_->setStartValue(-0.30);
        shimmerAnim_->setEndValue(1.35);
        shimmerAnim_->setDuration(kMotionShimmerCycleMs);
        shimmerAnim_->setEasingCurve(QEasingCurve::InOutSine);
        shimmerAnim_->setLoopCount(-1);
        connect(shimmerAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            shimmerPhase_ = v.toReal();
            updateTopSeamOnly();
        });

        progressAnim_ = new QVariantAnimation(this);
        progressAnim_->setEasingCurve(QEasingCurve::OutCubic);
        connect(progressAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            displayedProgress_ = std::clamp(v.toReal(), 0.0, 1.0);
            updateTopSeamOnly();
        });
    }

    void setShimmerActive(bool active) {
        if (shimmerActive_ == active) return;
        shimmerActive_ = active;
        if (!shimmerActive_) {
            shimmerAnim_->stop();
            progressAnim_->stop();
            targetProgress_ = -1.0;
            displayedProgress_ = 0.0;
        } else {
            syncAnimationDriver();
        }
        updateTopSeamOnly();
    }

    void setLoadingProgress(qreal progress) {
        if (progress < 0.0) {
            targetProgress_ = -1.0;
            progressAnim_->stop();
            if (shimmerActive_) {
                syncAnimationDriver();
            }
            updateTopSeamOnly();
            return;
        }
        const qreal clamped = std::clamp(progress, 0.0, 1.0);
        targetProgress_ = clamped;
        shimmerActive_ = true;
        shimmerAnim_->stop();

        const int dur = motionDuration(140);
        if (dur > 0 && isVisible()) {
            progressAnim_->stop();
            progressAnim_->setDuration(dur);
            progressAnim_->setStartValue(displayedProgress_);
            progressAnim_->setEndValue(clamped);
            progressAnim_->start();
        } else {
            progressAnim_->stop();
            displayedProgress_ = clamped;
            updateTopSeamOnly();
        }
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        const auto& tm = ThemeManager::instance();
        const auto& pal = tm.palette();
        const bool isDark = (tm.mode() == ThemeMode::Dark);
        const QRectF fullRect(rect());
        if (fullRect.width() <= 2.0 || fullRect.height() <= 2.0) return;

        const qreal dpr = painterDpr(*this);
        const QRectF rimRect = snapStrokeRect(fullRect, dpr, 1.0);
        const qreal r = radiusPtr_
                            ? std::min({*radiusPtr_, rimRect.width() * 0.5, rimRect.height() * 0.5})
                            : 10.0;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        // Fast 4px top-seam-only repaint path during 60-120fps shimmer/progress frames (>95% CPU cut!)
        const bool topStripOnly = event && (event->rect().bottom() <= 4);
        if (topStripOnly) {
            const qreal leftX = rimRect.left() + r;
            const qreal rightX = rimRect.right() - r;
            p.setPen(QPen(pal.border_hairline, 1.0));
            p.drawLine(QPointF(leftX, rimRect.top()), QPointF(rightX, rimRect.top()));
            if (isDark && rimRect.width() > r * 2.0 + 4.0) {
                p.setPen(QPen(QColor(255, 255, 255, 16), 0.9, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(leftX, rimRect.top() + 1.0),
                           QPointF(rightX, rimRect.top() + 1.0));
            }
            paintTopProgressBeam(p, rimRect, r, pal, isDark);
            return;
        }

        // 1. Cleanly mask the 4 outer rounded corners against bg_chrome (cached QPainterPath)
        if (r > 0.01) {
            ensureMaskPathCached(fullRect, rimRect, r);
            p.setPen(Qt::NoPen);
            p.setBrush(pal.bg_chrome);
            p.drawPath(cachedMaskPath_);
        }

        // 2. Single-owner crisp HiDPI-snapped 1px border_hairline rounded rim on top
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(pal.border_hairline, 1.0));
        if (r > 0.01) {
            p.drawRoundedRect(rimRect, r, r);
        } else {
            p.drawRect(rimRect);
        }

        // 3. Dark mode whisper top chamfer bevel
        if (isDark && rimRect.width() > r * 2.0 + 4.0) {
            p.setPen(QPen(QColor(255, 255, 255, 16), 0.9, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(rimRect.left() + r, rimRect.top() + 1.0),
                       QPointF(rimRect.right() - r, rimRect.top() + 1.0));
        }

        // 4. D12: 1.5px low-saturation Cobalt-Iris deterministic progress or indeterminate shimmer
        paintTopProgressBeam(p, rimRect, r, pal, isDark);
    }

private:
    static qreal painterDpr(const QWidget& w) noexcept {
        return widgetDpr(&w);
    }

    void updateTopSeamOnly() {
        if (width() > 0) {
            update(QRect(0, 0, width(), 4));
        }
    }

    void syncAnimationDriver() {
        if (!shimmerActive_) {
            shimmerAnim_->stop();
            return;
        }
        if (targetProgress_ >= 0.0) {
            shimmerAnim_->stop();
            return;
        }
        if (isReducedMotionEnabled()) {
            shimmerAnim_->stop();
            shimmerPhase_ = 0.50; // deterministic centered peak in offscreen/reduced-motion
            return;
        }
        if (shimmerAnim_->state() != QAbstractAnimation::Running) {
            shimmerPhase_ = -0.30;
            shimmerAnim_->start();
        }
    }

    void ensureMaskPathCached(const QRectF& fullRect, const QRectF& rimRect, qreal r) const {
        if (cachedMaskSize_ == size() && std::abs(cachedMaskRadius_ - r) < 1e-4) {
            return;
        }
        QPainterPath path;
        path.setFillRule(Qt::OddEvenFill);
        path.addRect(fullRect);
        path.addRoundedRect(rimRect, r, r);
        cachedMaskPath_ = std::move(path);
        cachedMaskSize_ = size();
        cachedMaskRadius_ = r;
    }

    void paintTopProgressBeam(QPainter& p, const QRectF& rimRect, qreal r,
                              const ThemePalette& pal, bool isDark) const {
        if (!shimmerActive_ || rimRect.width() <= r * 2.0 + 16.0) return;

        const qreal leftX = rimRect.left() + r;
        const qreal rightX = rimRect.right() - r;
        const qreal span = rightX - leftX;
        const qreal seamY = rimRect.top() + 0.35;

        p.save();
        p.setClipRect(QRectF(leftX, 0.0, span, 3.5));

        if (targetProgress_ >= 0.0) {
            // D12 deterministic real progress (0..1): restrained Cobalt-Iris 1.5px beam
            // with 65% transparent feathered leading tip (zero chunky solid blue bar!)
            const qreal frac = std::clamp(displayedProgress_, 0.0, 1.0);
            if (frac > 0.002) {
                const qreal endX = leftX + span * frac;
                const qreal featherW = std::min<qreal>(36.0, std::max<qreal>(10.0, (endX - leftX) * 0.25));
                QLinearGradient beam(leftX, seamY, endX, seamY);
                QColor bodyCol = pal.accent;
                bodyCol.setAlpha(isDark ? 150 : 128);
                QColor headCol = pal.accent;
                headCol.setAlpha(isDark ? 185 : 165); // ~65% transparent feathered tip
                QColor tipFade = pal.accent;
                tipFade.setAlpha(0);

                const qreal bodyStop = std::clamp((endX - leftX - featherW) / std::max<qreal>(1.0, endX - leftX), 0.0, 0.94);
                const qreal peakStop = std::clamp(bodyStop + (1.0 - bodyStop) * 0.55, bodyStop, 0.98);
                beam.setColorAt(0.0, bodyCol);
                beam.setColorAt(bodyStop, bodyCol);
                beam.setColorAt(peakStop, headCol);
                beam.setColorAt(1.0, tipFade);

                p.setPen(QPen(QBrush(beam), 1.5, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(leftX, seamY), QPointF(endX, seamY));
            }
        } else {
            // Indeterminate >120ms whisper shimmer
            const qreal beamW = std::clamp(span * 0.26, 64.0, 220.0);
            const qreal cx = leftX + shimmerPhase_ * span;

            QLinearGradient beam(cx - beamW * 0.5, seamY, cx + beamW * 0.5, seamY);
            QColor transparentAcc = pal.accent;
            transparentAcc.setAlpha(0);
            QColor peakAcc = pal.accent;
            peakAcc.setAlpha(isDark ? 175 : 155);
            beam.setColorAt(0.0, transparentAcc);
            beam.setColorAt(0.5, peakAcc);
            beam.setColorAt(1.0, transparentAcc);

            p.setPen(QPen(QBrush(beam), 1.5, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(leftX, seamY), QPointF(rightX, seamY));
        }

        p.restore();
    }

    const qreal* radiusPtr_ = nullptr;
    QVariantAnimation* shimmerAnim_ = nullptr;
    QVariantAnimation* progressAnim_ = nullptr;
    bool shimmerActive_ = false;
    qreal shimmerPhase_ = -0.30;
    qreal targetProgress_ = -1.0;
    qreal displayedProgress_ = 0.0;

    mutable QPainterPath cachedMaskPath_;
    mutable QSize cachedMaskSize_;
    mutable qreal cachedMaskRadius_ = -1.0;
};

void enforceCompactTrailingFocus(QWidget* widget) {
    if (!widget) return;
    auto configureBtn = [](QPushButton* btn) {
        if (!btn) return;
        btn->setFocusPolicy(Qt::NoFocus);
        if (btn->text().isEmpty()) {
            btn->setFixedSize(28, 28);
        }
    };
    if (auto* direct = qobject_cast<QPushButton*>(widget)) {
        configureBtn(direct);
    }
    for (QPushButton* child : widget->findChildren<QPushButton*>()) {
        configureBtn(child);
    }
}

} // namespace

AurryWorkspaceCard::AurryWorkspaceCard(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_StyledBackground, false);
    setContentsMargins(1, 1, 1, 1);

    frameOverlay_ = new AurryFolioFrameOverlay(this, &radius_);
    frameOverlay_->setGeometry(rect());
    frameOverlay_->show();
    frameOverlay_->raise();

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        update();
        if (frameOverlay_) frameOverlay_->update();
    });
}

void AurryWorkspaceCard::setCornerRadius(qreal radius) {
    const qreal clamped = std::clamp(radius, 0.0, 16.0);
    if (std::abs(radius_ - clamped) < 1e-4) return;
    radius_ = clamped;
    update();
    if (frameOverlay_) frameOverlay_->update();
}

void AurryWorkspaceCard::setAmbientGlowEnabled(bool enabled) {
    // Strictly a visual no-op per Aurry v5 Craft Constitution (zero neon glow).
    (void)enabled;
}

void AurryWorkspaceCard::setLoadingShimmer(bool active) {
    if (shimmerActive_ == active && (active || loadingProgress_ < 0.0)) return;
    shimmerActive_ = active;
    if (!active) {
        loadingProgress_ = -1.0;
    }
    if (auto* ov = dynamic_cast<AurryFolioFrameOverlay*>(frameOverlay_)) {
        ov->setShimmerActive(active);
    }
}

void AurryWorkspaceCard::setLoadingProgress(qreal progress) {
    if (progress < 0.0) {
        loadingProgress_ = -1.0;
        if (auto* ov = dynamic_cast<AurryFolioFrameOverlay*>(frameOverlay_)) {
            ov->setLoadingProgress(-1.0);
        }
        return;
    }
    loadingProgress_ = std::clamp(progress, 0.0, 1.0);
    shimmerActive_ = true;
    if (auto* ov = dynamic_cast<AurryFolioFrameOverlay*>(frameOverlay_)) {
        ov->setLoadingProgress(loadingProgress_);
    }
}

void AurryWorkspaceCard::paintEvent(QPaintEvent*) {
    const auto& pal = ThemeManager::instance().palette();
    const QRectF fullRect(rect());
    if (fullRect.width() <= 2.0 || fullRect.height() <= 2.0) return;

    const QRectF rimRect = fullRect.adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal r = std::min({radius_, rimRect.width() * 0.5, rimRect.height() * 0.5});

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // bg_chrome outer backing + museum folio / darkroom charcoal interior plane
    // (1px border_hairline rounded rim is painted exclusively by AurryFolioFrameOverlay on top)
    p.fillRect(rect(), pal.bg_chrome);
    p.setPen(Qt::NoPen);
    p.setBrush(pal.bg_surface);
    if (r > 0.01) {
        p.drawRoundedRect(rimRect, r, r);
    } else {
        p.drawRect(rimRect);
    }
}

void AurryWorkspaceCard::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    syncFrameOverlay();
}

void AurryWorkspaceCard::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    syncFrameOverlay();
}

void AurryWorkspaceCard::childEvent(QChildEvent* event) {
    QWidget::childEvent(event);
    if (frameOverlay_ && event->child() != frameOverlay_ &&
        (event->added() || event->polished())) {
        syncFrameOverlay();
    }
}

void AurryWorkspaceCard::syncFrameOverlay() {
    if (!frameOverlay_) return;
    if (frameOverlay_->geometry() != rect()) {
        frameOverlay_->setGeometry(rect());
    }
    if (!frameOverlay_->isVisible()) {
        frameOverlay_->show();
    }
    frameOverlay_->raise();
    frameOverlay_->update();
}

// ============================================================================
// AurryHairlineSplitter — 1px Swiss seam (+ ±3px magnetic overlay) / 6px ChromeGutter
// ============================================================================

class AurryHairlineSplitterHandle;

class HairlineGrabOverlay final : public QWidget {
public:
    HairlineGrabOverlay(AurryHairlineSplitterHandle* handle, AurryHairlineSplitter* splitter);

    void syncWithHandle();
    [[nodiscard]] bool isActive() const noexcept { return hovered_ || dragging_; }
    [[nodiscard]] bool isDragging() const noexcept { return dragging_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QPointer<AurryHairlineSplitterHandle> handle_;
    QPointer<AurryHairlineSplitter> splitter_;
    bool hovered_ = false;
    bool dragging_ = false;
    int dragOffset_ = 0;
};

class AurryHairlineSplitterHandle final : public QSplitterHandle {
public:
    AurryHairlineSplitterHandle(Qt::Orientation orientation, AurryHairlineSplitter* parent)
        : QSplitterHandle(orientation, parent), parentSplitter_(parent) {
        setObjectName(QStringLiteral("aurryHairlineSplitterHandle"));
        setAttribute(Qt::WA_StyledBackground, false);
        // Qt 6 expands <5px splitter handles to 5px hit rects overlapping adjacent panes by ±2px;
        // keep handle background transparent so Hairline paints ONLY the exact 1px center seam.
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        setCursor(orientation == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);

        overlay_ = new HairlineGrabOverlay(this, parentSplitter_);
        if (parentSplitter_) {
            parentSplitter_->registerOverlayChild(overlay_);
        }
    }

    ~AurryHairlineSplitterHandle() override {
        if (overlay_) {
            HairlineGrabOverlay* ov = overlay_.data();
            overlay_.clear();
            if (parentSplitter_) {
                parentSplitter_->unregisterOverlayChild(ov);
            }
            delete ov;
        }
    }

    [[nodiscard]] QSize sizeHint() const override {
        const int hw = splitter() ? splitter()->handleWidth() : 1;
        return (orientation() == Qt::Horizontal) ? QSize(hw, 0) : QSize(0, hw);
    }

    void moveToSplitterPos(int pos) {
        moveSplitter(closestLegalPosition(pos));
    }

    void setOverlayState(bool hovered, bool dragging) {
        overlayHovered_ = hovered;
        overlayDragging_ = dragging;
        update();
    }

    [[nodiscard]] bool isHandleActive() const noexcept {
        return handleHovered_ || handleDragging_;
    }

    [[nodiscard]] bool isHandleDragging() const noexcept {
        return handleDragging_;
    }

    void syncOverlay() {
        setCursor(orientation() == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
        if (overlay_) {
            overlay_->syncWithHandle();
        }
    }

    void refreshTheme() {
        update();
        if (overlay_) overlay_->update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& pal = ThemeManager::instance().palette();
        const auto style = parentSplitter_ ? parentSplitter_->seamStyle()
                                           : AurryHairlineSplitter::SeamStyle::Hairline;
        QPainter p(this);
        if (style == AurryHairlineSplitter::SeamStyle::ChromeGutter) {
            p.fillRect(rect(), pal.bg_chrome);
            if (handleHovered_ || handleDragging_) {
                p.setRenderHint(QPainter::Antialiasing, true);
                QColor lineCol = pal.border_strong;
                lineCol.setAlpha(handleDragging_ ? 235 : 195); // Neutral tactile guide (ZERO colored stripe!)
                p.setPen(QPen(lineCol, 1.5, Qt::SolidLine, Qt::FlatCap));
                if (orientation() == Qt::Horizontal) {
                    const qreal cx = static_cast<qreal>(width()) * 0.5;
                    p.drawLine(QPointF(cx, 0.0), QPointF(cx, static_cast<qreal>(height())));
                } else {
                    const qreal cy = static_cast<qreal>(height()) * 0.5;
                    p.drawLine(QPointF(0.0, cy), QPointF(static_cast<qreal>(width()), cy));
                }
            }
            return;
        }

        // Hairline style: honest 1px border_hairline strictly on the center seam pixel
        // (leaving Qt's ±2px inflated handle margin 100% transparent over adjacent panes).
        const QRect seamRect = (orientation() == Qt::Horizontal)
                                   ? QRect(width() / 2, 0, 1, height())
                                   : QRect(0, height() / 2, width(), 1);
        p.fillRect(seamRect, pal.border_hairline);
        if ((handleHovered_ || handleDragging_) && (!overlay_ || !overlay_->isVisible())) {
            p.fillRect(seamRect, pal.border_strong);
        }
    }

    void enterEvent(QEnterEvent* event) override {
        handleHovered_ = true;
        update();
        if (overlay_) overlay_->update();
        QSplitterHandle::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        handleHovered_ = false;
        update();
        if (overlay_) overlay_->update();
        QSplitterHandle::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            handleDragging_ = true;
            update();
            if (overlay_) overlay_->update();
        }
        QSplitterHandle::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            handleDragging_ = false;
            handleHovered_ = rect().contains(event->position().toPoint());
            update();
            if (overlay_) overlay_->update();
        }
        QSplitterHandle::mouseReleaseEvent(event);
    }

    void moveEvent(QMoveEvent* event) override {
        QSplitterHandle::moveEvent(event);
        syncOverlay();
    }

    void resizeEvent(QResizeEvent* event) override {
        QSplitterHandle::resizeEvent(event);
        syncOverlay();
    }

    void showEvent(QShowEvent* event) override {
        QSplitterHandle::showEvent(event);
        syncOverlay();
    }

    void hideEvent(QHideEvent* event) override {
        QSplitterHandle::hideEvent(event);
        handleHovered_ = false;
        handleDragging_ = false;
        syncOverlay();
    }

private:
    QPointer<AurryHairlineSplitter> parentSplitter_;
    QPointer<HairlineGrabOverlay> overlay_;
    bool handleHovered_ = false;
    bool handleDragging_ = false;
    bool overlayHovered_ = false;
    bool overlayDragging_ = false;
};

HairlineGrabOverlay::HairlineGrabOverlay(AurryHairlineSplitterHandle* handle,
                                         AurryHairlineSplitter* splitter)
    : QWidget(nullptr), handle_(handle), splitter_(splitter) {
    setObjectName(QStringLiteral("aurryHairlineGrabOverlay"));
    setAttribute(Qt::WA_StyledBackground, false);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
    hide();
}

void HairlineGrabOverlay::syncWithHandle() {
    if (!handle_ || !splitter_ ||
        splitter_->seamStyle() != AurryHairlineSplitter::SeamStyle::Hairline ||
        !handle_->isVisible() || handle_->width() <= 0 || handle_->height() <= 0) {
        if (dragging_ || hovered_) {
            dragging_ = false;
            hovered_ = false;
            if (handle_) handle_->setOverlayState(false, false);
        }
        if (isVisible()) hide();
        return;
    }

    const QRect hr = handle_->geometry();
    const QRect sr = splitter_->rect();
    const bool horiz = (splitter_->orientation() == Qt::Horizontal);
    setCursor(horiz ? Qt::SplitHCursor : Qt::SplitVCursor);

    // Strictly ±3px (7px total hit zone) centered on the exact 1px layout seam,
    // regardless of Qt 6's internal 5px handle inflation for handleWidth() < 5.
    constexpr int kMagneticHalf = 3;
    QRect grabRect;
    if (horiz) {
        const int seamX = hr.left() + hr.width() / 2;
        const int left = std::max(sr.left(), seamX - kMagneticHalf);
        const int right = std::min(sr.right(), seamX + kMagneticHalf);
        grabRect = QRect(left, hr.top(), std::max(0, right - left + 1), hr.height());
    } else {
        const int seamY = hr.top() + hr.height() / 2;
        const int top = std::max(sr.top(), seamY - kMagneticHalf);
        const int bottom = std::min(sr.bottom(), seamY + kMagneticHalf);
        grabRect = QRect(hr.left(), top, hr.width(), std::max(0, bottom - top + 1));
    }

    if (grabRect.width() <= 0 || grabRect.height() <= 0) {
        if (isVisible()) hide();
        return;
    }

    if (geometry() != grabRect) {
        setGeometry(grabRect);
    }
    if (!isVisible()) {
        show();
    }
    raise();
}

void HairlineGrabOverlay::paintEvent(QPaintEvent*) {
    if (!handle_ || !splitter_) return;
    const bool active = hovered_ || dragging_ || handle_->isHandleActive();
    if (!active) return;

    const auto& pal = ThemeManager::instance().palette();
    const bool isDrag = dragging_ || handle_->isHandleDragging();
    QColor lineCol = pal.border_strong;
    lineCol.setAlpha(isDrag ? 235 : 195); // Crisp neutral seam guide, ZERO colored stripe

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(lineCol, 1.5, Qt::SolidLine, Qt::FlatCap));

    const QRect hr = handle_->geometry();
    if (splitter_->orientation() == Qt::Horizontal) {
        const int seamX = hr.left() + hr.width() / 2;
        const qreal cx = static_cast<qreal>(seamX - x()) + 0.5;
        p.drawLine(QPointF(cx, 0.0), QPointF(cx, static_cast<qreal>(height())));
    } else {
        const int seamY = hr.top() + hr.height() / 2;
        const qreal cy = static_cast<qreal>(seamY - y()) + 0.5;
        p.drawLine(QPointF(0.0, cy), QPointF(static_cast<qreal>(width()), cy));
    }
}

void HairlineGrabOverlay::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    if (handle_) handle_->setOverlayState(true, dragging_);
    update();
    QWidget::enterEvent(event);
}

void HairlineGrabOverlay::leaveEvent(QEvent* event) {
    hovered_ = false;
    if (handle_) handle_->setOverlayState(false, dragging_);
    update();
    QWidget::leaveEvent(event);
}

void HairlineGrabOverlay::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && handle_ && splitter_) {
        dragging_ = true;
        const QPoint localInSplitter = mapTo(splitter_, event->position().toPoint());
        const bool horiz = (splitter_->orientation() == Qt::Horizontal);
        const QRect hr = handle_->geometry();
        const int seamPos = horiz ? (hr.left() + hr.width() / 2) : (hr.top() + hr.height() / 2);
        dragOffset_ = (horiz ? localInSplitter.x() : localInSplitter.y()) - seamPos;
        handle_->setOverlayState(hovered_, true);
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void HairlineGrabOverlay::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && (event->buttons() & Qt::LeftButton) && handle_ && splitter_) {
        const QPoint localInSplitter = mapTo(splitter_, event->position().toPoint());
        const bool horiz = (splitter_->orientation() == Qt::Horizontal);
        const int targetPos = (horiz ? localInSplitter.x() : localInSplitter.y()) - dragOffset_;
        handle_->moveToSplitterPos(targetPos);
        syncWithHandle();
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void HairlineGrabOverlay::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        hovered_ = rect().contains(event->position().toPoint());
        if (handle_) handle_->setOverlayState(hovered_, false);
        syncWithHandle();
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

AurryHairlineSplitter::AurryHairlineSplitter(Qt::Orientation orientation,
                                             SeamStyle style,
                                             QWidget* parent)
    : QSplitter(orientation, parent), seamStyle_(style) {
    setObjectName(QStringLiteral("aurryHairlineSplitter"));
    setHandleWidth(seamStyle_ == SeamStyle::ChromeGutter ? 6 : 1);

    connect(this, &QSplitter::splitterMoved, this, [this](int, int) { syncGrabOverlays(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](ThemeMode) {
        for (int i = 0; i < count(); ++i) {
            if (auto* h = dynamic_cast<AurryHairlineSplitterHandle*>(handle(i))) {
                h->refreshTheme();
            }
        }
        update();
    });
}

AurryHairlineSplitter::~AurryHairlineSplitter() {
    // Detach any remaining overlay widgets while overlayChildren_ still tracks them
    auto copy = overlayChildren_;
    for (QObject* obj : copy) {
        if (auto* w = qobject_cast<QWidget*>(obj)) {
            w->setParent(nullptr);
            delete w;
        }
    }
    overlayChildren_.clear();
}

void AurryHairlineSplitter::setSeamStyle(SeamStyle style) {
    if (seamStyle_ == style) return;
    seamStyle_ = style;
    setHandleWidth(seamStyle_ == SeamStyle::ChromeGutter ? 6 : 1);
    for (int i = 0; i < count(); ++i) {
        if (auto* h = dynamic_cast<AurryHairlineSplitterHandle*>(handle(i))) {
            h->syncOverlay();
            h->update();
        }
    }
    updateGeometry();
    syncGrabOverlays();
}

QSplitterHandle* AurryHairlineSplitter::createHandle() {
    return new AurryHairlineSplitterHandle(orientation(), this);
}

void AurryHairlineSplitter::childEvent(QChildEvent* event) {
    if (isOverlayChild(event->child())) {
        if (event->removed()) {
            std::erase(overlayChildren_, event->child());
        }
        QFrame::childEvent(event);
        return;
    }

    QSplitter::childEvent(event);
    if (event->added() || event->polished() || event->removed()) {
        syncGrabOverlays();
    }
}

void AurryHairlineSplitter::resizeEvent(QResizeEvent* event) {
    QSplitter::resizeEvent(event);
    syncGrabOverlays();
}

void AurryHairlineSplitter::showEvent(QShowEvent* event) {
    QSplitter::showEvent(event);
    syncGrabOverlays();
}

void AurryHairlineSplitter::syncGrabOverlays() {
    if (syncingOverlays_) return;
    syncingOverlays_ = true;
    for (int i = 0; i < count(); ++i) {
        if (auto* h = dynamic_cast<AurryHairlineSplitterHandle*>(handle(i))) {
            h->syncOverlay();
        }
    }
    syncingOverlays_ = false;
}

void AurryHairlineSplitter::registerOverlayChild(QWidget* overlay) {
    if (!overlay) return;
    if (!isOverlayChild(overlay)) {
        overlayChildren_.push_back(overlay);
    }
    overlay->setParent(this);
}

void AurryHairlineSplitter::unregisterOverlayChild(QWidget* overlay) {
    if (!overlay) return;
    if (overlay->parentWidget() == this) {
        overlay->setParent(nullptr);
    }
    std::erase(overlayChildren_, static_cast<QObject*>(overlay));
}

bool AurryHairlineSplitter::isOverlayChild(const QObject* obj) const noexcept {
    if (!obj) return false;
    return std::find(overlayChildren_.begin(), overlayChildren_.end(), obj) !=
           overlayChildren_.end();
}

// ============================================================================
// AurrySheetHeader — 52px modal / 40px compact drawer typography-first header
// ============================================================================

AurrySheetHeader::AurrySheetHeader(IconId icon, const QString& title, const QString& subtitle,
                                   QWidget* parent)
    : QWidget(parent), icon_(icon) {
    setFixedHeight(52);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    layout_ = new QHBoxLayout(this);
    layout_->setContentsMargins(18, 0, 14, 0);
    layout_->setSpacing(10);

    // Bare 16px monochrome glyph — ZERO 34x34 tinted icon-square box
    iconLabel_ = new QLabel(this);
    iconLabel_->setFixedSize(18, 18);
    iconLabel_->setAlignment(Qt::AlignCenter);
    iconLabel_->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    layout_->addWidget(iconLabel_, 0, Qt::AlignVCenter);

    auto* textCol = new QVBoxLayout();
    textCol->setContentsMargins(0, 0, 0, 0);
    textCol->setSpacing(1);

    titleLabel_ = new QLabel(title, this);
    titleLabel_->setStyleSheet(QStringLiteral("background: transparent; border: none;"));

    subtitleLabel_ = new QLabel(subtitle, this);
    subtitleLabel_->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
    subtitleLabel_->setVisible(!subtitle.isEmpty());

    textCol->addStretch(1);
    textCol->addWidget(titleLabel_);
    textCol->addWidget(subtitleLabel_);
    textCol->addStretch(1);
    layout_->addLayout(textCol, 0);

    layout_->addStretch(1);

    closeBtn_ = new QPushButton(this);
    closeBtn_->setObjectName(QStringLiteral("sheetCloseBtn"));
    closeBtn_->setProperty("variant", QStringLiteral("ghost"));
    closeBtn_->setFixedSize(28, 28);
    closeBtn_->setCursor(Qt::PointingHandCursor);
    closeBtn_->setFocusPolicy(Qt::NoFocus);
    closeBtn_->setToolTip(QStringLiteral("关闭 (Esc)"));
    closeBtn_->setIconSize(QSize(14, 14));
    connect(closeBtn_, &QPushButton::clicked, this, &AurrySheetHeader::closeRequested);
    layout_->addWidget(closeBtn_, 0, Qt::AlignVCenter);

    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { applyTheme(); });
}

void AurrySheetHeader::setTitle(const QString& title) {
    titleLabel_->setText(title);
}

void AurrySheetHeader::setSubtitle(const QString& subtitle) {
    subtitleLabel_->setText(subtitle);
    subtitleLabel_->setVisible(!compactDrawerMode_ && !subtitle.isEmpty());
}

void AurrySheetHeader::setIcon(IconId icon, const QColor& accentOverride) {
    icon_ = icon;
    accentOverride_ = accentOverride;
    applyTheme();
}

void AurrySheetHeader::setTrailingWidget(QWidget* widget) {
    if (trailingWidget_ == widget) return;
    if (trailingWidget_) {
        layout_->removeWidget(trailingWidget_);
        trailingWidget_->setParent(nullptr);
    }
    trailingWidget_ = widget;
    if (trailingWidget_) {
        trailingWidget_->setParent(this);
        if (compactDrawerMode_) {
            enforceCompactTrailingFocus(trailingWidget_);
        }
        // Insert immediately before the close button
        const int closeIdx = layout_->indexOf(closeBtn_);
        layout_->insertWidget(closeIdx >= 0 ? closeIdx : layout_->count(), trailingWidget_, 0,
                              Qt::AlignVCenter);
    }
}

void AurrySheetHeader::setCompactDrawerMode(bool compact) {
    if (compactDrawerMode_ == compact) return;
    compactDrawerMode_ = compact;

    setFixedHeight(compactDrawerMode_ ? 40 : 52);
    if (layout_) {
        if (compactDrawerMode_) {
            layout_->setContentsMargins(14, 0, 10, 0);
            layout_->setSpacing(8);
        } else {
            layout_->setContentsMargins(18, 0, 14, 0);
            layout_->setSpacing(10);
        }
    }
    if (iconLabel_) {
        const int boxPx = compactDrawerMode_ ? 16 : 18;
        iconLabel_->setFixedSize(boxPx, boxPx);
    }
    if (subtitleLabel_) {
        subtitleLabel_->setVisible(!compactDrawerMode_ && !subtitleLabel_->text().isEmpty());
    }
    if (closeBtn_) {
        closeBtn_->setFixedSize(28, 28);
        closeBtn_->setFocusPolicy(Qt::NoFocus);
    }
    if (compactDrawerMode_ && trailingWidget_) {
        enforceCompactTrailingFocus(trailingWidget_);
    }

    applyTheme();
    updateGeometry();
}

void AurrySheetHeader::applyTheme() {
    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    const QColor glyphColor = accentOverride_.isValid() ? accentOverride_ : pal.text_secondary;
    iconLabel_->setPixmap(renderIconPixmap(icon_, glyphColor, compactDrawerMode_ ? 15 : 16, 1.55));

    if (compactDrawerMode_) {
        // Compact right-pane drawer header (40px Datum H1 lock): crisp 14px SemiBold title
        titleLabel_->setFont(tm.uiFont(14, QFont::DemiBold));
        titleLabel_->setStyleSheet(
            QStringLiteral("background: transparent; border: none; color: %1; font-size: 14px; "
                           "font-weight: 600;")
                .arg(pal.text_primary.name()));
    } else {
        // Typography-first hierarchy: 16px DemiBold display title + 12px muted CJK subtitle
        titleLabel_->setFont(tm.displayFont(16));
        titleLabel_->setStyleSheet(
            QStringLiteral("background: transparent; border: none; color: %1; font-size: 16px; "
                           "font-weight: 600;")
                .arg(pal.text_primary.name()));
    }

    subtitleLabel_->setFont(tm.captionFont(12));
    subtitleLabel_->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.text_muted.name()));

    closeBtn_->setIcon(renderIcon(IconId::Close, pal.text_muted, 14, 1.6));
    closeBtn_->setStyleSheet(
        QStringLiteral("QPushButton#sheetCloseBtn { background: transparent; border: none; "
                       "border-radius: 6px; padding: 0px; min-width: 28px; max-width: 28px; "
                       "min-height: 28px; max-height: 28px; }"
                       "QPushButton#sheetCloseBtn:hover { background: %1; }"
                       "QPushButton#sheetCloseBtn:pressed { background: %2; }")
            .arg(pal.bg_hover.name(), pal.bg_pressed.name()));
    update();
}

void AurrySheetHeader::paintEvent(QPaintEvent*) {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setPen(QPen(pal.border_hairline, 1.0));
    const qreal inset = compactDrawerMode_ ? 0.0 : 1.0;
    p.drawLine(QPointF(inset, height() - 0.5), QPointF(width() - inset, height() - 0.5));
}

void AurrySheetHeader::mousePressEvent(QMouseEvent* event) {
    if (!compactDrawerMode_ && event->button() == Qt::LeftButton) {
        if (QWidget* win = window(); win &&
            ((win->windowFlags() & Qt::FramelessWindowHint) || qobject_cast<QDialog*>(win))) {
            dragging_ = true;
            dragOffset_ = event->globalPosition().toPoint() - win->frameGeometry().topLeft();
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void AurrySheetHeader::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        if (QWidget* win = window()) {
            win->move(event->globalPosition().toPoint() - dragOffset_);
            event->accept();
            return;
        }
    }
    QWidget::mouseMoveEvent(event);
}

void AurrySheetHeader::mouseReleaseEvent(QMouseEvent* event) {
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// ============================================================================
// AurrySheetFooter — 50px matte rag footer (bg_subtle + 1px top hairline)
// ============================================================================

AurrySheetFooter::AurrySheetFooter(const QString& primaryLabel, const QString& cancelLabel,
                                   QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(50);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    layout_ = new QHBoxLayout(this);
    layout_->setContentsMargins(18, 0, 18, 0);
    layout_->setSpacing(8);

    statusLabel_ = new QLabel(this);
    statusLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    layout_->addWidget(statusLabel_, 1, Qt::AlignVCenter);

    cancelBtn_ = new QPushButton(cancelLabel, this);
    cancelBtn_->setProperty("variant", QStringLiteral("outline"));
    cancelBtn_->setCursor(Qt::PointingHandCursor);
    cancelBtn_->setMinimumHeight(30);
    cancelBtn_->setVisible(!cancelLabel.isEmpty());
    connect(cancelBtn_, &QPushButton::clicked, this, &AurrySheetFooter::cancelRequested);
    layout_->addWidget(cancelBtn_, 0, Qt::AlignVCenter);

    primaryBtn_ = new QPushButton(primaryLabel, this);
    primaryBtn_->setProperty("variant", QStringLiteral("primary"));
    primaryBtn_->setCursor(Qt::PointingHandCursor);
    primaryBtn_->setMinimumHeight(30);
    primaryBtn_->setDefault(true);
    connect(primaryBtn_, &QPushButton::clicked, this, &AurrySheetFooter::acceptRequested);
    layout_->addWidget(primaryBtn_, 0, Qt::AlignVCenter);

    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this]() { applyTheme(); });
}

void AurrySheetFooter::setStatusText(const QString& text) {
    statusLabel_->setText(text);
}

void AurrySheetFooter::setLeadingWidget(QWidget* widget) {
    if (leadingWidget_ == widget) return;
    if (leadingWidget_) {
        layout_->removeWidget(leadingWidget_);
        leadingWidget_->setParent(nullptr);
    }
    leadingWidget_ = widget;
    if (leadingWidget_) {
        leadingWidget_->setParent(this);
        layout_->insertWidget(0, leadingWidget_, 0, Qt::AlignVCenter);
    }
}

void AurrySheetFooter::applyTheme() {
    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    statusLabel_->setFont(tm.captionFont(12));
    statusLabel_->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.text_muted.name()));

    repolishWidget(cancelBtn_);
    repolishWidget(primaryBtn_);
    update();
}

void AurrySheetFooter::paintEvent(QPaintEvent*) {
    const auto& pal = ThemeManager::instance().palette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Inset 1px from sheet rim and round bottom corners so bg_subtle sits cleanly inside 12px sheet
    const QRectF r(1.0, 0.0, std::max(0.0, width() - 2.0), std::max(0.0, height() - 1.0));
    constexpr qreal kBottomR = 11.0;
    if (r.width() > 2.0 && r.height() > 2.0) {
        const qreal br = std::min({kBottomR, r.width() * 0.5, r.height()});
        QPainterPath fillPath;
        fillPath.moveTo(r.left(), r.top());
        fillPath.lineTo(r.right(), r.top());
        fillPath.lineTo(r.right(), r.bottom() - br);
        fillPath.quadTo(r.bottomRight(), QPointF(r.right() - br, r.bottom()));
        fillPath.lineTo(r.left() + br, r.bottom());
        fillPath.quadTo(r.bottomLeft(), QPointF(r.left(), r.bottom() - br));
        fillPath.closeSubpath();

        p.setPen(Qt::NoPen);
        p.setBrush(pal.bg_subtle);
        p.drawPath(fillPath);
    }

    p.setPen(QPen(pal.border_hairline, 1.0));
    p.drawLine(QPointF(1.0, 0.5), QPointF(width() - 1.0, 0.5));
}

// ============================================================================
// AurrySegmentedControl — Milled recessed track + matte lifted thumb
// ============================================================================

AurrySegmentedControl::AurrySegmentedControl(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    anim_ = new QPropertyAnimation(this, "thumbPos", this);
    anim_->setDuration(160);
    anim_->setEasingCurve(QEasingCurve::OutCubic);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() { update(); });
}

void AurrySegmentedControl::setSegments(const std::vector<Segment>& segments) {
    segments_ = segments;
    if (segments_.empty()) {
        currentIndex_ = 0;
        thumbPos_ = 0.0;
    } else {
        currentIndex_ = std::clamp(currentIndex_, 0, static_cast<int>(segments_.size()) - 1);
        thumbPos_ = static_cast<qreal>(currentIndex_);
    }
    hoveredIndex_ = -1;
    updateGeometry();
    update();
}

void AurrySegmentedControl::setCurrentIndex(int index, bool animate) {
    if (segments_.empty()) return;
    const int clamped = std::clamp(index, 0, static_cast<int>(segments_.size()) - 1);
    const bool changed = (clamped != currentIndex_);
    currentIndex_ = clamped;

    anim_->stop();
    const int dur = motionDuration(kMotionSlideMs);
    if (animate && isVisible() && dur > 0) {
        anim_->setDuration(dur);
        anim_->setStartValue(thumbPos_);
        anim_->setEndValue(static_cast<qreal>(currentIndex_));
        anim_->start();
    } else {
        thumbPos_ = static_cast<qreal>(currentIndex_);
        update();
    }

    if (changed) {
        emit currentIndexChanged(currentIndex_);
    }
}

void AurrySegmentedControl::setCompact(bool compact) {
    if (compact_ == compact) return;
    compact_ = compact;
    updateGeometry();
    update();
}

void AurrySegmentedControl::setThumbPos(qreal pos) {
    thumbPos_ = pos;
    update();
}

QSize AurrySegmentedControl::sizeHint() const {
    const int h = compact_ ? 26 : 30;
    if (segments_.empty()) return QSize(80, h);

    const auto& tm = ThemeManager::instance();
    const QFont f = tm.uiFont(compact_ ? 12 : 13, QFont::DemiBold);
    const QFontMetrics fm(f);
    const int iconPx = compact_ ? 12 : 14;
    const int padX = compact_ ? 10 : 14;

    int maxSegW = compact_ ? 48 : 68;
    for (const auto& seg : segments_) {
        int w = fm.horizontalAdvance(seg.label) + padX * 2;
        if (seg.icon.has_value()) {
            w += iconPx + (seg.label.isEmpty() ? 0 : 5);
        }
        maxSegW = std::max(maxSegW, w);
    }
    return QSize(maxSegW * static_cast<int>(segments_.size()) + 6, h);
}

QSize AurrySegmentedControl::minimumSizeHint() const {
    return sizeHint();
}

QRectF AurrySegmentedControl::segmentRect(int idx) const {
    const int n = static_cast<int>(segments_.size());
    if (n <= 0) return {};
    constexpr qreal kPad = 2.5;
    const qreal innerW = std::max(1.0, static_cast<qreal>(width()) - kPad * 2.0);
    const qreal innerH = std::max(1.0, static_cast<qreal>(height()) - kPad * 2.0);
    const qreal segW = innerW / static_cast<qreal>(n);
    return QRectF(kPad + idx * segW, kPad, segW, innerH);
}

int AurrySegmentedControl::hitSegment(const QPointF& pos) const {
    const int n = static_cast<int>(segments_.size());
    if (n <= 0) return -1;
    const qreal segW = static_cast<qreal>(width()) / static_cast<qreal>(n);
    if (segW <= 0.0) return -1;
    return std::clamp(static_cast<int>(pos.x() / segW), 0, n - 1);
}

void AurrySegmentedControl::paintEvent(QPaintEvent*) {
    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF trackRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const qreal trackRadius = compact_ ? 6.5 : 7.5;

    // 1. Milled recessed track + subtle upper inner recessed edge
    p.setPen(QPen(pal.border_hairline, 1.0));
    p.setBrush(pal.bg_recessed);
    p.drawRoundedRect(trackRect, trackRadius, trackRadius);

    QColor innerRecess = pal.shadow_color;
    innerRecess.setAlpha(isDark ? 48 : 13);
    p.setPen(QPen(innerRecess, 1.0, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(trackRect.left() + trackRadius, trackRect.top() + 1.0),
               QPointF(trackRect.right() - trackRadius, trackRect.top() + 1.0));

    const int n = static_cast<int>(segments_.size());
    if (n <= 0) return;

    constexpr qreal kPad = 2.5;
    const qreal innerW = std::max(1.0, static_cast<qreal>(width()) - kPad * 2.0);
    const qreal innerH = std::max(1.0, static_cast<qreal>(height()) - kPad * 2.0);
    const qreal segW = innerW / static_cast<qreal>(n);

    // 2. Quiet hairline dividers between adjacent inactive segments
    for (int i = 0; i < n - 1; ++i) {
        const qreal distA = std::abs(thumbPos_ - static_cast<qreal>(i));
        const qreal distB = std::abs(thumbPos_ - static_cast<qreal>(i + 1));
        const qreal minDist = std::min(distA, distB);
        if (minDist < 0.72) continue;
        const qreal alphaFactor = std::clamp((minDist - 0.72) / 0.28, 0.0, 1.0);
        QColor divCol = pal.border_control;
        divCol.setAlpha(static_cast<int>((isDark ? 125 : 150) * alphaFactor));
        const qreal dx = kPad + (i + 1) * segW;
        const qreal dh = innerH * 0.44;
        p.setPen(QPen(divCol, 1.0));
        p.drawLine(QPointF(dx, (height() - dh) * 0.5), QPointF(dx, (height() + dh) * 0.5));
    }

    // 3. Honest tonal hover wash on inactive segment
    if (hoveredIndex_ >= 0 && hoveredIndex_ < n && hoveredIndex_ != currentIndex_) {
        const QRectF hr = segmentRect(hoveredIndex_).adjusted(1.0, 1.0, -1.0, -1.0);
        QColor hCol = isDark ? QColor(255, 255, 255, 9) : QColor(24, 23, 21, 9);
        p.setPen(Qt::NoPen);
        p.setBrush(hCol);
        p.drawRoundedRect(hr, compact_ ? 5.0 : 6.0, compact_ ? 5.0 : 6.0);
    }

    // 4. Matte lifted thumb (neutral grounding pass + bg_elevated + crisp rim, concentric radius)
    const QRectF thumbRect(kPad + thumbPos_ * segW, kPad, segW, innerH);
    const qreal thumbRadius = compact_ ? 4.5 : 5.5;

    p.setPen(Qt::NoPen);
    QColor sh = pal.shadow_color;
    sh.setAlpha(isDark ? 44 : 15);
    p.setBrush(sh);
    p.drawRoundedRect(thumbRect.translated(0.0, 1.0), thumbRadius, thumbRadius);

    p.setBrush(pal.bg_elevated);
    p.setPen(QPen(isDark ? pal.border_control : pal.border_hairline, 0.85));
    p.drawRoundedRect(thumbRect, thumbRadius, thumbRadius);

    if (pal.specular_top.alpha() > 0) {
        p.setPen(QPen(pal.specular_top, 0.85, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(thumbRect.left() + thumbRadius, thumbRect.top() + 0.85),
                   QPointF(thumbRect.right() - thumbRadius, thumbRect.top() + 0.85));
    }

    // 5. Icons + crisp typography (Prussian active icon + 600 active / 500 inactive)
    const int iconPx = compact_ ? 12 : 14;
    const int fontSize = compact_ ? 12 : 13;
    for (int i = 0; i < n; ++i) {
        const auto& seg = segments_[static_cast<size_t>(i)];
        const QRectF r = segmentRect(i);
        const bool isActive = (i == currentIndex_);
        const bool isHover = (i == hoveredIndex_);

        const QFont f = tm.uiFont(fontSize, isActive ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        const QFontMetrics fm(f);
        const int textW = fm.horizontalAdvance(seg.label);
        const bool hasIcon = seg.icon.has_value();
        const int gap = (hasIcon && !seg.label.isEmpty()) ? 5 : 0;
        const int contentW = (hasIcon ? iconPx : 0) + gap + textW;
        qreal curX = r.center().x() - contentW * 0.5;

        const QColor fg = isActive ? pal.text_primary
                                   : (isHover ? pal.text_primary : pal.text_secondary);
        if (hasIcon) {
            const QColor iconColor = isActive ? pal.accent : fg;
            const QPixmap pm = renderIconPixmap(*seg.icon, iconColor, iconPx);
            p.drawPixmap(QPointF(curX, r.center().y() - iconPx * 0.5), pm);
            curX += iconPx + gap;
        }
        if (!seg.label.isEmpty()) {
            p.setPen(fg);
            p.drawText(QRectF(curX, r.top(), textW + 2.0, r.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, seg.label);
        }
    }
}

void AurrySegmentedControl::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        const int hit = hitSegment(event->position());
        if (hit >= 0) {
            emit segmentClicked(hit);
            setCurrentIndex(hit, true);
        }
    }
    QWidget::mousePressEvent(event);
}

void AurrySegmentedControl::mouseMoveEvent(QMouseEvent* event) {
    const int hit = hitSegment(event->position());
    if (hit != hoveredIndex_) {
        hoveredIndex_ = hit;
        if (hit >= 0 && hit < static_cast<int>(segments_.size())) {
            setToolTip(segments_[static_cast<size_t>(hit)].tooltip);
        } else {
            setToolTip({});
        }
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void AurrySegmentedControl::leaveEvent(QEvent* event) {
    if (hoveredIndex_ != -1) {
        hoveredIndex_ = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

void AurrySegmentedControl::keyPressEvent(QKeyEvent* event) {
    if (segments_.empty()) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Left) {
        setCurrentIndex((currentIndex_ - 1 + static_cast<int>(segments_.size())) %
                        static_cast<int>(segments_.size()));
        return;
    }
    if (event->key() == Qt::Key_Right) {
        setCurrentIndex((currentIndex_ + 1) % static_cast<int>(segments_.size()));
        return;
    }
    QWidget::keyPressEvent(event);
}

// ============================================================================
// AurryTabBar — Swiss hairline Underline & DocumentChrome tab bar
// ============================================================================

AurryTabBar::AurryTabBar(Variant variant, QWidget* parent)
    : QWidget(parent), variant_(variant) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(34);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    xAnim_ = new QPropertyAnimation(this, "indicatorX", this);
    xAnim_->setDuration(160);
    xAnim_->setEasingCurve(QEasingCurve::OutCubic);

    wAnim_ = new QPropertyAnimation(this, "indicatorW", this);
    wAnim_->setDuration(160);
    wAnim_->setEasingCurve(QEasingCurve::OutCubic);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() { update(); });
}

void AurryTabBar::setTabs(const std::vector<TabItem>& tabs) {
    tabs_ = tabs;
    if (tabs_.empty()) {
        currentIndex_ = -1;
    } else {
        currentIndex_ = std::clamp(currentIndex_, 0, static_cast<int>(tabs_.size()) - 1);
    }
    hoveredIndex_ = -1;
    hoveredCloseIndex_ = -1;
    recomputeLayout();
    syncIndicator(false);
    updateGeometry();
    update();
}

int AurryTabBar::addTab(const QString& label, const QString& badge, bool closable) {
    tabs_.push_back(TabItem{label, badge, closable});
    const int idx = static_cast<int>(tabs_.size()) - 1;
    if (currentIndex_ < 0) {
        currentIndex_ = 0;
    }
    recomputeLayout();
    syncIndicator(false);
    updateGeometry();
    update();
    return idx;
}

void AurryTabBar::removeTab(int index) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    tabs_.erase(tabs_.begin() + index);
    if (tabs_.empty()) {
        currentIndex_ = -1;
    } else if (currentIndex_ >= static_cast<int>(tabs_.size())) {
        currentIndex_ = static_cast<int>(tabs_.size()) - 1;
    } else if (currentIndex_ > index) {
        --currentIndex_;
    }
    hoveredIndex_ = -1;
    hoveredCloseIndex_ = -1;
    recomputeLayout();
    syncIndicator(false);
    updateGeometry();
    update();
}

void AurryTabBar::setTabLabel(int index, const QString& label) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    tabs_[static_cast<size_t>(index)].label = label;
    recomputeLayout();
    syncIndicator(false);
    updateGeometry();
    update();
}

void AurryTabBar::setTabBadge(int index, const QString& badge) {
    if (index < 0 || index >= static_cast<int>(tabs_.size())) return;
    tabs_[static_cast<size_t>(index)].badgeText = badge;
    recomputeLayout();
    syncIndicator(false);
    updateGeometry();
    update();
}

void AurryTabBar::setCurrentIndex(int index, bool animate) {
    if (tabs_.empty()) return;
    const int clamped = std::clamp(index, 0, static_cast<int>(tabs_.size()) - 1);
    const bool changed = (clamped != currentIndex_);
    currentIndex_ = clamped;
    recomputeLayout();
    syncIndicator(animate && isVisible());
    update();
    if (changed) {
        emit currentChanged(currentIndex_);
    }
}

QRectF AurryTabBar::tabRect(int index) const {
    recomputeLayout();
    if (index < 0 || index >= static_cast<int>(layouts_.size())) {
        return {};
    }
    return layouts_[static_cast<size_t>(index)].rect;
}

void AurryTabBar::setShowAddButton(bool show) {
    if (showAddButton_ == show) return;
    showAddButton_ = show;
    recomputeLayout();
    updateGeometry();
    update();
}

void AurryTabBar::setIndicatorX(qreal x) {
    indicatorX_ = x;
    update();
}

void AurryTabBar::setIndicatorW(qreal w) {
    indicatorW_ = w;
    update();
}

void AurryTabBar::recomputeLayout() const {
    layouts_.clear();
    layouts_.reserve(tabs_.size());

    const auto& tm = ThemeManager::instance();
    const QFont labelFont = tm.uiFont(13, QFont::DemiBold);
    const QFontMetrics labelFm(labelFont);
    const QFont badgeFont = tm.monoFont(11.0, false);
    const QFontMetrics badgeFm(badgeFont);

    qreal curX = 8.0;
    const qreal h = static_cast<qreal>(height());

    for (size_t i = 0; i < tabs_.size(); ++i) {
        const auto& tab = tabs_[i];
        int w = labelFm.horizontalAdvance(tab.label);
        if (!tab.badgeText.isEmpty()) {
            w += 6 + std::max(18, badgeFm.horizontalAdvance(tab.badgeText) + 10);
        }
        if (tab.closable) {
            w += 18;
        }
        const qreal padX = (variant_ == Variant::DocumentChrome) ? 12.0 : 10.0;
        qreal tabW = static_cast<qreal>(w) + padX * 2.0;
        tabW = std::clamp(tabW, (variant_ == Variant::DocumentChrome) ? 74.0 : 48.0, 210.0);

        TabLayout tl;
        if (variant_ == Variant::DocumentChrome) {
            tl.rect = QRectF(curX, 4.0, tabW, h - 4.0);
        } else {
            tl.rect = QRectF(curX, 0.0, tabW, h);
        }

        if (tab.closable) {
            tl.closeRect = QRectF(tl.rect.right() - 22.0, tl.rect.center().y() - 8.0, 16.0, 16.0);
        }
        layouts_.push_back(tl);
        curX += tabW + ((variant_ == Variant::DocumentChrome) ? 2.0 : 4.0);
    }

    if (showAddButton_) {
        addBtnRect_ = QRectF(curX + 4.0, (h - 24.0) * 0.5, 24.0, 24.0);
    } else {
        addBtnRect_ = QRectF();
    }
}

void AurryTabBar::syncIndicator(bool animate) {
    if (variant_ != Variant::Underline || currentIndex_ < 0 ||
        currentIndex_ >= static_cast<int>(layouts_.size())) {
        indicatorW_ = 0.0;
        return;
    }
    const QRectF target = layouts_[static_cast<size_t>(currentIndex_)].rect.adjusted(1.0, 0.0, -1.0, 0.0);
    xAnim_->stop();
    wAnim_->stop();
    const int dur = motionDuration(kMotionSlideMs);
    if (animate && indicatorW_ > 0.0 && dur > 0) {
        xAnim_->setDuration(dur);
        wAnim_->setDuration(dur);
        xAnim_->setStartValue(indicatorX_);
        xAnim_->setEndValue(target.left());
        wAnim_->setStartValue(indicatorW_);
        wAnim_->setEndValue(target.width());
        xAnim_->start();
        wAnim_->start();
    } else {
        indicatorX_ = target.left();
        indicatorW_ = target.width();
    }
}

QSize AurryTabBar::sizeHint() const {
    recomputeLayout();
    qreal rightEdge = 16.0;
    if (!layouts_.empty()) {
        rightEdge = layouts_.back().rect.right() + 8.0;
    }
    if (showAddButton_ && addBtnRect_.isValid()) {
        rightEdge = addBtnRect_.right() + 8.0;
    }
    return QSize(static_cast<int>(std::ceil(rightEdge)), 34);
}

QSize AurryTabBar::minimumSizeHint() const {
    return QSize(120, 34);
}

void AurryTabBar::paintEvent(QPaintEvent*) {
    recomputeLayout();

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF bounds(rect());
    if (variant_ == Variant::DocumentChrome) {
        p.fillRect(bounds, pal.bg_chrome);
    }

    // Bottom plane seam hairline
    p.setPen(QPen(pal.border_hairline, 1.0));
    p.drawLine(QPointF(0.0, bounds.bottom() - 0.5), QPointF(bounds.right(), bounds.bottom() - 0.5));

    // v5 Zero-Colored-Stripe Craft Law: sliding Elevated Tonal Pill (24px, R=6px) — ZERO colored underline!
    if (variant_ == Variant::Underline && indicatorW_ > 0.5) {
        const qreal pillH = std::min(24.0, std::max(18.0, bounds.height() - 10.0));
        const qreal pillY = (bounds.height() - 1.0 - pillH) * 0.5;
        const QRectF pillRect(indicatorX_, pillY, indicatorW_, pillH);

        p.setPen(Qt::NoPen);
        QColor sh = pal.shadow_color;
        sh.setAlpha(isDark ? 36 : 11);
        p.setBrush(sh);
        p.drawRoundedRect(pillRect.translated(0.0, 1.0), 6.0, 6.0);

        p.setBrush(pal.bg_elevated);
        p.setPen(QPen(isDark ? pal.border_control : pal.border_hairline, 1.0));
        p.drawRoundedRect(pillRect.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
    }

    const QFont badgeFont = tm.monoFont(11.0, false);
    const QFontMetrics badgeFm(badgeFont);

    for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
        const auto& tab = tabs_[static_cast<size_t>(i)];
        const auto& tl = layouts_[static_cast<size_t>(i)];
        const bool isActive = (i == currentIndex_);
        const bool isHover = (i == hoveredIndex_);

        if (variant_ == Variant::DocumentChrome) {
            if (isActive) {
                // Lifted folio tab merging seamlessly into bg_surface editor below
                constexpr qreal r = 6.0;
                const QRectF tr = tl.rect;
                QPainterPath tabPath;
                tabPath.moveTo(tr.left(), tr.bottom() + 1.0);
                tabPath.lineTo(tr.left(), tr.top() + r);
                tabPath.quadTo(tr.topLeft(), QPointF(tr.left() + r, tr.top()));
                tabPath.lineTo(tr.right() - r, tr.top());
                tabPath.quadTo(tr.topRight(), QPointF(tr.right(), tr.top() + r));
                tabPath.lineTo(tr.right(), tr.bottom() + 1.0);
                tabPath.closeSubpath();

                p.setPen(Qt::NoPen);
                p.setBrush(pal.bg_surface);
                p.drawPath(tabPath);

                // Left, top, right hairline seam (ZERO bottom seam)
                QPainterPath borderPath;
                borderPath.moveTo(tr.left() + 0.5, tr.bottom());
                borderPath.lineTo(tr.left() + 0.5, tr.top() + r);
                borderPath.quadTo(QPointF(tr.left() + 0.5, tr.top() + 0.5),
                                  QPointF(tr.left() + r, tr.top() + 0.5));
                borderPath.lineTo(tr.right() - r, tr.top() + 0.5);
                borderPath.quadTo(QPointF(tr.right() - 0.5, tr.top() + 0.5),
                                  QPointF(tr.right() - 0.5, tr.top() + r));
                borderPath.lineTo(tr.right() - 0.5, tr.bottom());
                p.setPen(QPen(pal.border_hairline, 1.0));
                p.setBrush(Qt::NoBrush);
                p.drawPath(borderPath);

                if (isDark && pal.specular_top.alpha() > 0) {
                    p.setPen(QPen(pal.specular_top, 1.0));
                    p.drawLine(QPointF(tr.left() + r, tr.top() + 1.5),
                               QPointF(tr.right() - r, tr.top() + 1.5));
                }
            } else if (isHover) {
                QRectF hr = tl.rect.adjusted(2.0, 2.0, -2.0, -3.0);
                p.setPen(Qt::NoPen);
                p.setBrush(pal.bg_hover);
                p.drawRoundedRect(hr, 6.0, 6.0);
            }
        } else {
            // Pill tab quiet hover wash for inactive tabs
            if (isHover && !isActive) {
                const qreal pillH = std::min(24.0, std::max(18.0, bounds.height() - 10.0));
                const qreal pillY = (bounds.height() - 1.0 - pillH) * 0.5;
                const QRectF hr(tl.rect.left() + 1.0, pillY, std::max(4.0, tl.rect.width() - 2.0), pillH);
                p.setPen(Qt::NoPen);
                p.setBrush(pal.bg_hover);
                p.drawRoundedRect(hr, 6.0, 6.0);
            }
        }

        // Text + optional badge + optional close button
        const QFont labelFont = tm.uiFont(13, isActive ? QFont::DemiBold : QFont::Medium);
        const QFontMetrics labelFm(labelFont);
        qreal leftX = tl.rect.left() + (variant_ == Variant::DocumentChrome ? 12.0 : 10.0);
        qreal rightLimit = tl.rect.right() - (variant_ == Variant::DocumentChrome ? 10.0 : 8.0);
        if (tab.closable) {
            rightLimit = tl.closeRect.left() - 4.0;
        }

        qreal badgeW = 0.0;
        if (!tab.badgeText.isEmpty()) {
            badgeW = std::max(18.0, static_cast<qreal>(badgeFm.horizontalAdvance(tab.badgeText)) + 10.0);
            rightLimit -= (badgeW + 5.0);
        }

        const qreal availLabelW = std::max(10.0, rightLimit - leftX);
        const QString elided =
            labelFm.elidedText(tab.label, Qt::ElideRight, static_cast<int>(availLabelW));
        p.setFont(labelFont);
        p.setPen(isActive ? pal.text_primary : (isHover ? pal.text_primary : pal.text_muted));
        p.drawText(QRectF(leftX, tl.rect.top(), availLabelW, tl.rect.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, elided);

        if (!tab.badgeText.isEmpty()) {
            const int drawnW = std::min(static_cast<int>(availLabelW), labelFm.horizontalAdvance(elided));
            const QRectF bRect(leftX + drawnW + 5.0, tl.rect.center().y() - 8.5, badgeW, 17.0);
            p.setPen(Qt::NoPen);
            p.setBrush(isActive ? pal.bg_recessed : pal.bg_hover);
            p.drawRoundedRect(bRect, 8.5, 8.5);

            p.setFont(badgeFont);
            p.setPen(isActive ? pal.text_primary : pal.text_muted);
            p.drawText(bRect, Qt::AlignCenter, tab.badgeText);
        }

        if (tab.closable && (isHover || isActive)) {
            if (hoveredCloseIndex_ == i) {
                p.setPen(Qt::NoPen);
                p.setBrush(pal.bg_hover);
                p.drawRoundedRect(tl.closeRect, 4.0, 4.0);
            }
            const QColor xCol = (hoveredCloseIndex_ == i) ? pal.text_primary : pal.text_muted;
            const QPixmap xPm = renderIconPixmap(IconId::Close, xCol, 11);
            p.drawPixmap(QPointF(tl.closeRect.center().x() - 5.5, tl.closeRect.center().y() - 5.5),
                         xPm);
        }
    }

    // Inline '+' button immediately right of last tab
    if (showAddButton_ && addBtnRect_.isValid()) {
        if (hoveredAdd_) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.bg_hover);
            p.drawRoundedRect(addBtnRect_, 6.0, 6.0);
        }
        const QColor plusCol = hoveredAdd_ ? pal.text_primary : pal.text_secondary;
        const QPixmap plusPm = renderIconPixmap(IconId::Plus, plusCol, 13);
        p.drawPixmap(QPointF(addBtnRect_.center().x() - 6.5, addBtnRect_.center().y() - 6.5),
                     plusPm);
    }
}

void AurryTabBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        recomputeLayout();
        const QPointF pos = event->position();
        if (showAddButton_ && addBtnRect_.contains(pos)) {
            emit addTabRequested();
            return;
        }
        for (int i = 0; i < static_cast<int>(layouts_.size()); ++i) {
            if (tabs_[static_cast<size_t>(i)].closable && layouts_[static_cast<size_t>(i)].closeRect.contains(pos)) {
                emit tabCloseRequested(i);
                return;
            }
            if (layouts_[static_cast<size_t>(i)].rect.contains(pos)) {
                setCurrentIndex(i, true);
                return;
            }
        }
    }
    QWidget::mousePressEvent(event);
}

void AurryTabBar::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        recomputeLayout();
        const QPointF pos = event->position();
        for (int i = 0; i < static_cast<int>(layouts_.size()); ++i) {
            if (layouts_[static_cast<size_t>(i)].rect.contains(pos)) {
                emit tabDoubleClicked(i);
                return;
            }
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void AurryTabBar::mouseMoveEvent(QMouseEvent* event) {
    recomputeLayout();
    const QPointF pos = event->position();
    int nextTab = -1;
    int nextClose = -1;
    bool nextAdd = showAddButton_ && addBtnRect_.contains(pos);

    if (!nextAdd) {
        for (int i = 0; i < static_cast<int>(layouts_.size()); ++i) {
            if (layouts_[static_cast<size_t>(i)].rect.contains(pos)) {
                nextTab = i;
                if (tabs_[static_cast<size_t>(i)].closable &&
                    layouts_[static_cast<size_t>(i)].closeRect.contains(pos)) {
                    nextClose = i;
                }
                break;
            }
        }
    }

    if (nextTab != hoveredIndex_ || nextClose != hoveredCloseIndex_ || nextAdd != hoveredAdd_) {
        hoveredIndex_ = nextTab;
        hoveredCloseIndex_ = nextClose;
        hoveredAdd_ = nextAdd;
        setCursor((nextTab >= 0 || nextAdd) ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void AurryTabBar::leaveEvent(QEvent* event) {
    if (hoveredIndex_ != -1 || hoveredCloseIndex_ != -1 || hoveredAdd_) {
        hoveredIndex_ = -1;
        hoveredCloseIndex_ = -1;
        hoveredAdd_ = false;
        update();
    }
    QWidget::leaveEvent(event);
}

void AurryTabBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    recomputeLayout();
    syncIndicator(false);
}

// ============================================================================
// AurryToggleSwitch — Milled capsule track + matte Prussian active state
// ============================================================================

AurryToggleSwitch::AurryToggleSwitch(const QString& label, QWidget* parent)
    : QWidget(parent), label_(label) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    anim_ = new QPropertyAnimation(this, "thumbProgress", this);
    anim_->setDuration(150);
    anim_->setEasingCurve(QEasingCurve::OutCubic);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() { update(); });
}

void AurryToggleSwitch::setText(const QString& label) {
    if (label_ == label) return;
    label_ = label;
    updateGeometry();
    update();
}

void AurryToggleSwitch::setChecked(bool checked, bool animate) {
    const bool changed = (checked_ != checked);
    checked_ = checked;

    anim_->stop();
    const qreal target = checked_ ? 1.0 : 0.0;
    const int dur = motionDuration(kMotionMicroMs);
    if (animate && isVisible() && dur > 0) {
        anim_->setDuration(dur);
        anim_->setStartValue(thumbProgress_);
        anim_->setEndValue(target);
        anim_->start();
    } else {
        thumbProgress_ = target;
        update();
    }

    if (changed) {
        emit toggled(checked_);
    }
}

void AurryToggleSwitch::setCompact(bool compact) {
    if (compact_ == compact) return;
    compact_ = compact;
    updateGeometry();
    update();
}

void AurryToggleSwitch::setThumbProgress(qreal p) {
    thumbProgress_ = std::clamp(p, 0.0, 1.0);
    update();
}

QSize AurryToggleSwitch::sizeHint() const {
    const int swW = compact_ ? 28 : 32;
    const int swH = compact_ ? 16 : 18;
    const int h = std::max(swH + 4, 22);
    if (label_.isEmpty()) return QSize(swW + 2, h);

    const QFont f = ThemeManager::instance().uiFont(compact_ ? 12 : 13, QFont::Normal);
    const QFontMetrics fm(f);
    return QSize(fm.horizontalAdvance(label_) + 7 + swW + 2, h);
}

QSize AurryToggleSwitch::minimumSizeHint() const {
    return sizeHint();
}

void AurryToggleSwitch::paintEvent(QPaintEvent*) {
    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const qreal swW = compact_ ? 28.0 : 32.0;
    const qreal swH = compact_ ? 16.0 : 18.0;
    const qreal swX = static_cast<qreal>(width()) - swW - 1.0;
    const qreal swY = (static_cast<qreal>(height()) - swH) * 0.5;
    const QRectF trackRect(swX, swY, swW, swH);

    // Optional integrated label on the left
    if (!label_.isEmpty()) {
        p.setFont(tm.uiFont(compact_ ? 12 : 13, QFont::Normal));
        p.setPen(hovered_ ? pal.text_primary : pal.text_secondary);
        p.drawText(QRectF(0.0, 0.0, std::max(0.0, swX - 7.0), static_cast<qreal>(height())),
                   Qt::AlignLeft | Qt::AlignVCenter, label_);
    }

    // Milled neutral recessed track -> Crisp Cobalt-Iris active state
    const QColor trackCol = blendColor(pal.bg_recessed, pal.accent, thumbProgress_);
    const QColor rimCol = blendColor(pal.border_control, pal.accent, thumbProgress_);
    p.setPen(QPen(rimCol, 0.9));
    p.setBrush(trackCol);
    p.drawRoundedRect(trackRect, swH * 0.5, swH * 0.5);

    // Crisp matte ceramic circular thumb with whisper neutral contact shadow
    const qreal pad = 2.0;
    const qreal d = swH - pad * 2.0;
    const qreal travel = swW - d - pad * 2.0;
    const qreal cx = trackRect.left() + pad + d * 0.5 + travel * thumbProgress_;
    const qreal cy = trackRect.center().y();

    p.setPen(Qt::NoPen);
    QColor sh = pal.shadow_color;
    sh.setAlpha(isDark ? 64 : 28);
    p.setBrush(sh);
    p.drawEllipse(QPointF(cx, cy + 0.75), d * 0.5, d * 0.5);

    p.setBrush(QColor("#FFFFFF"));
    p.drawEllipse(QPointF(cx, cy), d * 0.5, d * 0.5);
}

void AurryToggleSwitch::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        setChecked(!checked_, true);
    }
    QWidget::mousePressEvent(event);
}

void AurryToggleSwitch::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
}

void AurryToggleSwitch::leaveEvent(QEvent* event) {
    hovered_ = false;
    update();
    QWidget::leaveEvent(event);
}

void AurryToggleSwitch::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter) {
        setChecked(!checked_, true);
        return;
    }
    QWidget::keyPressEvent(event);
}

// ============================================================================
// AurryRadioCard — Quiet matte Swiss selectable option plane
// ============================================================================

AurryRadioCard::AurryRadioCard(const QString& title, const QString& subtitle,
                               std::optional<IconId> icon, QWidget* parent)
    : QWidget(parent), title_(title), subtitle_(subtitle), icon_(icon) {
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(70);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() { update(); });
}

void AurryRadioCard::setChecked(bool checked) {
    if (checked_ == checked) return;
    checked_ = checked;
    update();
    emit toggled(checked_);
}

void AurryRadioCard::setSubtitle(const QString& subtitle) {
    if (subtitle_ == subtitle) return;
    subtitle_ = subtitle;
    updateGeometry();
    update();
}

QSize AurryRadioCard::sizeHint() const {
    return QSize(260, 74);
}

QSize AurryRadioCard::minimumSizeHint() const {
    return QSize(180, 70);
}

void AurryRadioCard::paintEvent(QPaintEvent*) {
    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);

    QColor bg = pal.bg_surface;
    QColor border = pal.border_control;
    qreal borderW = 1.0;

    if (checked_) {
        // v5 Zero-Colored-Stripe Law: Monochrome sharp text_primary rim + subtle tonal lift (ZERO loud blue box!)
        bg = pal.bg_subtle;
        border = pal.text_primary;
        borderW = 1.5;
    } else if (hovered_) {
        bg = pal.bg_subtle;
        border = pal.border_strong;
    }

    p.setPen(QPen(border, borderW));
    p.setBrush(bg);
    p.drawRoundedRect(r, 8.0, 8.0);

    // Crisp HiDPI radio circle matching AurryCraftStyle (Cobalt-Iris fill + crisp center dot)
    const QPointF radioCenter(r.left() + 20.0, r.top() + 21.0);
    if (checked_) {
        p.setPen(Qt::NoPen);
        p.setBrush(pal.accent);
        p.drawEllipse(radioCenter, 7.2, 7.2);
        p.setBrush(isDark ? QColor("#0E1014") : QColor("#FFFFFF"));
        p.drawEllipse(radioCenter, 2.75, 2.75);
    } else {
        p.setPen(QPen(hovered_ ? pal.border_strong : pal.border_control, 1.25));
        p.setBrush(pal.bg_surface);
        p.drawEllipse(radioCenter, 7.0, 7.0);
    }

    // Bare monochrome icon + DemiBold title
    qreal textLeft = r.left() + 36.0;
    const qreal rightEdge = r.right() - 12.0;
    if (icon_.has_value()) {
        const QPixmap pm = renderIconPixmap(*icon_, checked_ ? pal.text_primary : pal.text_secondary, 15);
        p.drawPixmap(QPointF(textLeft, r.top() + 13.5), pm);
        textLeft += 21.0;
    }

    const QFont titleFont = tm.uiFont(14, QFont::DemiBold);
    p.setFont(titleFont);
    p.setPen(pal.text_primary);
    p.drawText(QRectF(textLeft, r.top() + 10.0, std::max(10.0, rightEdge - textLeft), 21.0),
               Qt::AlignLeft | Qt::AlignVCenter, title_);

    // Subtitle (>= 12px CJK floor, generous 2-line wrap clearance)
    const QFont subFont = tm.captionFont(12);
    p.setFont(subFont);
    p.setPen(pal.text_secondary);
    p.drawText(QRectF(r.left() + 36.0, r.top() + 33.0, std::max(10.0, rightEdge - (r.left() + 36.0)),
                      r.height() - 37.0),
               Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, subtitle_);
}

void AurryRadioCard::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit clicked();
        if (!checked_) {
            setChecked(true);
        }
    }
    QWidget::mousePressEvent(event);
}

void AurryRadioCard::enterEvent(QEnterEvent* event) {
    hovered_ = true;
    update();
    QWidget::enterEvent(event);
}

void AurryRadioCard::leaveEvent(QEvent* event) {
    hovered_ = false;
    update();
    QWidget::leaveEvent(event);
}

void AurryRadioCard::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return ||
        event->key() == Qt::Key_Enter) {
        emit clicked();
        if (!checked_) {
            setChecked(true);
        }
        return;
    }
    QWidget::keyPressEvent(event);
}

// ============================================================================
// Internal Helpers for Tier 0 / Tier 1 / Tier 2 / Tier 4-5 Modality Controls
// ============================================================================

namespace {

constexpr int kToastShadowGutter = 16;
constexpr int kToastMaxVisible = 3;
constexpr int kToastCardGap = 8;
constexpr int kPopoverShadowGutter = 16;
constexpr int kSheetShadowGutter = 14;

QRect resolveScreenAvailableRect(const QPoint& globalRef, QWidget* contextWidget) {
    QScreen* screen = QGuiApplication::screenAt(globalRef);
    if (!screen && contextWidget) {
        if (QWidget* win = contextWidget->window(); win && win->windowHandle()) {
            screen = win->windowHandle()->screen();
        }
    }
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (avail.width() > 32 && avail.height() > 32) {
            return avail.adjusted(8, 8, -8, -8);
        }
        return avail;
    }
    return QRect(8, 8, 1264, 784);
}

QString clampTextToMaxTwoLines(const QString& text, const QFont& font, int maxWidthPx) {
    if (text.isEmpty() || maxWidthPx <= 20) return text;
    QString normalized = text;
    normalized.replace(QLatin1Char('\r'), QLatin1Char(' '));
    normalized.replace(QLatin1Char('\n'), QLatin1Char(' '));

    QTextLayout layout(normalized, font);
    layout.beginLayout();
    QTextLine line1 = layout.createLine();
    if (!line1.isValid()) {
        layout.endLayout();
        return normalized;
    }
    line1.setLineWidth(static_cast<qreal>(maxWidthPx));
    const int afterLine1 = line1.textStart() + line1.textLength();
    if (afterLine1 >= normalized.size()) {
        layout.endLayout();
        return normalized;
    }

    QTextLine line2 = layout.createLine();
    if (!line2.isValid()) {
        layout.endLayout();
        return normalized;
    }
    line2.setLineWidth(static_cast<qreal>(maxWidthPx));
    const int afterLine2 = line2.textStart() + line2.textLength();
    layout.endLayout();

    if (afterLine2 >= normalized.size()) {
        return normalized;
    }

    const QFontMetrics fm(font);
    const QString firstPart = normalized.left(afterLine1).trimmed();
    const QString remainder = normalized.mid(afterLine1).trimmed();
    const QString secondElided = fm.elidedText(remainder, Qt::ElideRight, maxWidthPx);
    return firstPart + QLatin1Char('\n') + secondElided;
}

// ----------------------------------------------------------------------------
// Tier 0 Controller: Inline Edit Lifecycle + Drift Guard (#131)
// ----------------------------------------------------------------------------
class InlineEditController final : public QObject {
public:
    InlineEditController(QLineEdit* edit,
                         QWidget* host,
                         QWidget* previousFocus,
                         QString initialText,
                         std::function<void(const QString&)> onCommit,
                         std::function<void()> onCancel)
        : QObject(edit),
          edit_(edit),
          host_(host),
          previousFocus_(previousFocus),
          initialText_(std::move(initialText)),
          onCommit_(std::move(onCommit)),
          onCancel_(std::move(onCancel)) {
        setObjectName(QStringLiteral("aurryInlineEditController"));
        if (edit_) {
            edit_->installEventFilter(this);
        }
        if (host_) {
            host_->installEventFilter(this);
            // Locate enclosing QAbstractScrollArea (e.g. host is QTreeWidget::viewport())
            QWidget* cursor = host_;
            while (cursor) {
                if (auto* sa = qobject_cast<QAbstractScrollArea*>(cursor)) {
                    scrollArea_ = sa;
                    if (sa != host_) {
                        sa->installEventFilter(this);
                    }
                    if (auto* vbar = sa->verticalScrollBar()) {
                        connect(vbar, &QScrollBar::valueChanged, this,
                                [this](int) { handleDriftDismiss(); });
                    }
                    if (auto* hbar = sa->horizontalScrollBar()) {
                        connect(hbar, &QScrollBar::valueChanged, this,
                                [this](int) { handleDriftDismiss(); });
                    }
                    break;
                }
                cursor = cursor->parentWidget();
            }
        }
    }

    ~InlineEditController() override { detachFilters(); }

    void cancelNow() { finish(false, false, false); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (finished_) return false;

        if (watched == edit_) {
            switch (event->type()) {
                case QEvent::KeyPress: {
                    const auto* ke = static_cast<QKeyEvent*>(event);
                    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                        const QString trimmed = edit_->text().trimmed();
                        finish(!trimmed.isEmpty(), false, true);
                        return true;
                    }
                    if (ke->key() == Qt::Key_Escape) {
                        finish(false, false, true);
                        return true;
                    }
                    break;
                }
                case QEvent::FocusOut: {
                    const auto* fe = static_cast<QFocusEvent*>(event);
                    if (fe->reason() == Qt::PopupFocusReason) {
                        return false; // Allow context menu on the QLineEdit itself
                    }
                    finish(true, true, false);
                    return false;
                }
                case QEvent::Wheel: {
                    handleDriftDismiss();
                    return false;
                }
                default:
                    break;
            }
            return false;
        }

        if (watched == host_ || watched == scrollArea_) {
            switch (event->type()) {
                case QEvent::Resize:
                case QEvent::Wheel:
                case QEvent::Hide:
                    handleDriftDismiss();
                    break;
                default:
                    break;
            }
        }
        return false;
    }

private:
    void detachFilters() {
        if (edit_) edit_->removeEventFilter(this);
        if (host_) host_->removeEventFilter(this);
        if (scrollArea_ && scrollArea_ != host_) scrollArea_->removeEventFilter(this);
    }

    void handleDriftDismiss() {
        if (finished_) return;
        finish(true, true, true);
    }

    void finish(bool tryCommit, bool requireChanged, bool restoreFocus) {
        if (finished_) return;
        finished_ = true;

        detachFilters();

        const QString trimmed = edit_ ? edit_->text().trimmed() : QString();
        const bool hadFocus = edit_ && edit_->hasFocus();
        auto commitCb = std::move(onCommit_);
        auto cancelCb = std::move(onCancel_);
        QPointer<QWidget> restoreTarget = previousFocus_ ? previousFocus_ : host_;

        if (edit_) {
            edit_->hide();
            edit_->setParent(nullptr);
            edit_->deleteLater();
        }

        if (restoreFocus && hadFocus && restoreTarget && restoreTarget->isVisible() &&
            restoreTarget->isEnabled()) {
            restoreTarget->setFocus(Qt::OtherFocusReason);
        }

        const bool shouldCommit =
            tryCommit && !trimmed.isEmpty() && (!requireChanged || trimmed != initialText_.trimmed());
        if (shouldCommit) {
            if (commitCb) commitCb(trimmed);
        } else {
            if (cancelCb) cancelCb();
        }
    }

    QPointer<QLineEdit> edit_;
    QPointer<QWidget> host_;
    QPointer<QAbstractScrollArea> scrollArea_;
    QPointer<QWidget> previousFocus_;
    QString initialText_;
    std::function<void(const QString&)> onCommit_;
    std::function<void()> onCancel_;
    bool finished_ = false;
};

// ----------------------------------------------------------------------------
// Tier 1 Banner Widget: Sonner-style 10px floating capsule + soft semantic icon badge (ZERO 3px rail!)
// ----------------------------------------------------------------------------
class ToastBannerWidget final : public QWidget {
public:
    ToastBannerWidget(ToastSpec spec,
                      std::function<void(QWidget*)> onDismiss,
                      QWidget* parent)
        : QWidget(parent),
          spec_(std::move(spec)),
          onDismiss_(std::move(onDismiss)),
          remainingMs_(spec_.durationMs) {
        setObjectName(QStringLiteral("aurryToastBanner"));
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setFocusPolicy(Qt::NoFocus);

        auto* lay = new QHBoxLayout(this);
        // 16px shadow gutter + clean 12px left/10px right capsule padding
        lay->setContentsMargins(kToastShadowGutter + 12, kToastShadowGutter + 8,
                                kToastShadowGutter + 10, kToastShadowGutter + 8);
        lay->setSpacing(9);

        iconLabel_ = new QLabel(this);
        iconLabel_->setObjectName(QStringLiteral("aurryToastIcon"));
        iconLabel_->setFixedSize(22, 22);
        iconLabel_->setAlignment(Qt::AlignCenter);
        lay->addWidget(iconLabel_, 0, Qt::AlignVCenter);

        msgLabel_ = new QLabel(spec_.message, this);
        msgLabel_->setObjectName(QStringLiteral("aurryToastMessage"));
        msgLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        msgLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        lay->addWidget(msgLabel_, 1, Qt::AlignVCenter);

        if (!spec_.actionLabel.isEmpty()) {
            actionBtn_ = new QPushButton(spec_.actionLabel, this);
            actionBtn_->setObjectName(QStringLiteral("aurryToastActionBtn"));
            actionBtn_->setCursor(Qt::PointingHandCursor);
            actionBtn_->setFocusPolicy(Qt::NoFocus);
            actionBtn_->setFlat(true);
            connect(actionBtn_, &QPushButton::clicked, this, [this]() {
                if (dismissed_) return;
                auto cb = std::move(spec_.onAction);
                triggerDismiss();
                if (cb) cb();
            });
            lay->addWidget(actionBtn_, 0, Qt::AlignVCenter);
        }

        closeBtn_ = new QPushButton(this);
        closeBtn_->setObjectName(QStringLiteral("aurryToastCloseBtn"));
        closeBtn_->setFixedSize(20, 20);
        closeBtn_->setCursor(Qt::PointingHandCursor);
        closeBtn_->setFocusPolicy(Qt::NoFocus);
        closeBtn_->setToolTip(QStringLiteral("关闭"));
        closeBtn_->setIconSize(QSize(11, 11));
        connect(closeBtn_, &QPushButton::clicked, this, [this]() { triggerDismiss(); });
        lay->addWidget(closeBtn_, 0, Qt::AlignVCenter);

        timer_ = new QTimer(this);
        timer_->setSingleShot(true);
        connect(timer_, &QTimer::timeout, this, [this]() { triggerDismiss(); });
        if (spec_.durationMs > 0) {
            timer_->start(spec_.durationMs);
        }

        const int enterDur = motionDuration(kMotionToastMs);
        if (enterDur > 0) {
            entryProgress_ = 0.0;
            entryAnim_ = new QVariantAnimation(this);
            entryAnim_->setStartValue(0.0);
            entryAnim_->setEndValue(1.0);
            entryAnim_->setDuration(enterDur);
            entryAnim_->setEasingCurve(QEasingCurve::OutCubic);
            connect(entryAnim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
                entryProgress_ = std::clamp(v.toReal(), 0.0, 1.0);
                update();
            });
            entryAnim_->start();
        } else {
            entryProgress_ = 1.0;
        }

        applyTheme();
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
                [this](ThemeMode) { applyTheme(); });
    }

    void fitToMaxCardWidth(int maxCardW) {
        const auto& tm = ThemeManager::instance();
        const QFont msgFont = tm.captionFont(12, false);
        const QFontMetrics fm(msgFont);

        int chromeW = 12 + 22 + 9 + 10 + 20 + 9; // left + icon + gap + right + close + gap
        if (actionBtn_) {
            actionBtn_->adjustSize();
            chromeW += actionBtn_->sizeHint().width() + 9;
        }

        const int clampedMaxCardW = std::max(200, maxCardW);
        const int availTextW = std::max(96, clampedMaxCardW - chromeW);
        const int singleLineW = fm.horizontalAdvance(spec_.message);

        int cardW = 0;
        int cardH = 0;
        if (singleLineW <= availTextW && !spec_.message.contains(QLatin1Char('\n'))) {
            msgLabel_->setWordWrap(false);
            msgLabel_->setText(spec_.message);
            msgLabel_->setFixedWidth(singleLineW + 4);
            cardW = std::clamp(chromeW + singleLineW + 4, 170, clampedMaxCardW);
            cardH = std::max(38, fm.height() + 20);
        } else {
            const QString clamped = clampTextToMaxTwoLines(spec_.message, msgFont, availTextW);
            msgLabel_->setWordWrap(true);
            msgLabel_->setText(clamped);
            msgLabel_->setFixedWidth(availTextW);
            const QRect br = fm.boundingRect(0, 0, availTextW, fm.lineSpacing() * 2 + 6,
                                             Qt::TextWordWrap, clamped);
            cardW = clampedMaxCardW;
            cardH = std::max(40, std::min(br.height(), fm.lineSpacing() * 2 + 4) + 20);
        }

        setFixedSize(cardW + 2 * kToastShadowGutter, cardH + 2 * kToastShadowGutter);
    }

    void stopTimer() {
        if (timer_) timer_->stop();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (entryProgress_ < 0.999) {
            p.setOpacity(entryProgress_);
            p.translate(0.0, (1.0 - entryProgress_) * 6.0);
        }

        // v5 Zero-Colored-Stripe Craft Law: pure 10px floating Sonner capsule (ZERO 3px left rail!)
        const QRectF cardRect = QRectF(rect()).adjusted(
            kToastShadowGutter, kToastShadowGutter, -kToastShadowGutter, -kToastShadowGutter);
        paintFloatingSheet(p, cardRect, 10.0, true, false);
    }

    void enterEvent(QEnterEvent* event) override {
        if (timer_ && timer_->isActive()) {
            remainingMs_ = std::max(400, timer_->remainingTime());
            timer_->stop();
        }
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        if (!dismissed_ && spec_.durationMs > 0 && remainingMs_ > 0 && timer_ &&
            !timer_->isActive()) {
            timer_->start(remainingMs_);
        }
        QWidget::leaveEvent(event);
    }

private:
    void applyTheme() {
        const auto& tm = ThemeManager::instance();
        const auto& pal = tm.palette();

        IconId glyph = IconId::Info;
        QColor fgCol = pal.accent;
        QColor bgCol = pal.accent_subtle;
        switch (spec_.tone) {
            case ToastTone::Info:
                glyph = IconId::Info;
                fgCol = pal.accent;
                bgCol = pal.accent_subtle;
                break;
            case ToastTone::Success:
                glyph = IconId::Check;
                fgCol = pal.semantic_added;
                bgCol = pal.semantic_added_bg;
                break;
            case ToastTone::Warning:
                glyph = IconId::AlertTriangle;
                fgCol = pal.semantic_changed;
                bgCol = pal.semantic_changed_bg;
                break;
            case ToastTone::Error:
                glyph = IconId::AlertTriangle;
                fgCol = pal.semantic_removed;
                bgCol = pal.semantic_removed_bg;
                break;
        }
        if (iconLabel_) {
            iconLabel_->setPixmap(renderIconPixmap(glyph, fgCol, 13, 1.75));
            iconLabel_->setStyleSheet(
                QStringLiteral("background: %1; border: none; border-radius: 11px;")
                    .arg(bgCol.name()));
        }

        msgLabel_->setFont(tm.captionFont(12, false));
        msgLabel_->setStyleSheet(
            QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
                .arg(pal.text_primary.name()));

        if (actionBtn_) {
            actionBtn_->setFont(tm.captionFont(12, true));
            actionBtn_->setStyleSheet(
                QStringLiteral(
                    "QPushButton#aurryToastActionBtn { background: transparent; border: none; "
                    "color: %1; font-size: 12px; font-weight: 600; "
                    "padding: 2px 6px; border-radius: 5px; min-height: 0px; }"
                    "QPushButton#aurryToastActionBtn:hover { background: %2; color: %3; }")
                    .arg(pal.accent.name(), pal.bg_hover.name(), pal.accent_hover.name()));
        }

        closeBtn_->setIcon(renderIcon(IconId::Close, pal.text_muted, 11, 1.55));
        closeBtn_->setStyleSheet(
            QStringLiteral(
                "QPushButton#aurryToastCloseBtn { background: transparent; border: none; "
                "border-radius: 5px; padding: 0px; min-height: 0px; }"
                "QPushButton#aurryToastCloseBtn:hover { background: %1; }"
                "QPushButton#aurryToastCloseBtn:pressed { background: %2; }")
                .arg(pal.bg_hover.name(), pal.bg_pressed.name()));
        update();
    }

    void triggerDismiss() {
        if (dismissed_) return;
        dismissed_ = true;
        if (timer_) timer_->stop();
        if (onDismiss_) {
            auto cb = std::move(onDismiss_);
            cb(this);
        }
    }

    ToastSpec spec_;
    std::function<void(QWidget*)> onDismiss_;
    QLabel* iconLabel_ = nullptr;
    QLabel* msgLabel_ = nullptr;
    QPushButton* actionBtn_ = nullptr;
    QPushButton* closeBtn_ = nullptr;
    QTimer* timer_ = nullptr;
    QVariantAnimation* entryAnim_ = nullptr;
    qreal entryProgress_ = 1.0;
    int remainingMs_ = 0;
    bool dismissed_ = false;
};

int detectStatusBarHeight(QWidget* hostWindow) {
    if (!hostWindow) return 0;
    if (auto* customSb = hostWindow->findChild<QWidget*>(QStringLiteral("studioStatusBar"))) {
        if (customSb->isVisibleTo(hostWindow)) {
            return customSb->height();
        }
    }
    if (auto* stdSb = hostWindow->findChild<QStatusBar*>()) {
        if (stdSb->isVisibleTo(hostWindow)) {
            return stdSb->height();
        }
    }
    return 0;
}

} // namespace

// ============================================================================
// TIER 0 — beginInlineEdit (In-Place Rename Overlay + Drift Guard)
// ============================================================================

void beginInlineEdit(QWidget* host,
                     const QRect& targetRect,
                     const QString& initialText,
                     std::function<void(const QString& newText)> onCommit,
                     std::function<void()> onCancel) {
    if (!host) {
        if (onCancel) onCancel();
        return;
    }

    // Cancel any existing inline editor on the same host before spawning a new one
    for (QLineEdit* existing : host->findChildren<QLineEdit*>(QStringLiteral("aurryInlineEdit"),
                                                              Qt::FindDirectChildrenOnly)) {
        bool cancelledViaCtrl = false;
        for (QObject* child : existing->children()) {
            if (auto* ctrl = dynamic_cast<InlineEditController*>(child)) {
                ctrl->cancelNow();
                cancelledViaCtrl = true;
                break;
            }
        }
        if (!cancelledViaCtrl) {
            existing->hide();
            existing->setParent(nullptr);
            existing->deleteLater();
        }
    }

    QPointer<QWidget> previousFocus = QApplication::focusWidget();

    auto* edit = new QLineEdit(initialText, host);
    edit->setObjectName(QStringLiteral("aurryInlineEdit"));

    const auto applyEditStyle = [edit]() {
        const auto& tm = ThemeManager::instance();
        const auto& pal = tm.palette();
        edit->setFont(tm.uiFont(13, QFont::Medium));
        edit->setStyleSheet(
            QStringLiteral(
                "QLineEdit#aurryInlineEdit { background-color: %1; color: %2; "
                "border: 1px solid %3; border-radius: 4px; padding: 0px 6px; "
                "min-height: 0px; font-size: 13px; selection-background-color: %4; "
                "selection-color: %2; }")
                .arg(pal.bg_surface.name(), pal.text_primary.name(),
                     pal.accent.name(), pal.bg_selection.name()));
    };
    applyEditStyle();
    QObject::connect(&ThemeManager::instance(), &ThemeManager::themeChanged, edit,
                     [applyEditStyle](ThemeMode) { applyEditStyle(); });

    QRect geom = targetRect;
    const QRect hostBounds = host->rect();
    if (!geom.isValid() || geom.width() <= 0 || geom.height() <= 0) {
        geom = QRect(4, 4, std::max(80, hostBounds.width() - 8),
                     std::min(28, std::max(22, hostBounds.height() - 4)));
    }
    if (hostBounds.isValid() && hostBounds.width() > 4 && hostBounds.height() > 4) {
        const int maxW = std::max(1, hostBounds.width() - 2);
        const int maxH = std::max(1, hostBounds.height() - 2);
        const int w = std::clamp(geom.width(), std::min(48, maxW), maxW);
        const int h = std::clamp(geom.height(), std::min(22, maxH), maxH);
        const int x = std::clamp(geom.x(), 1, std::max(1, hostBounds.width() - w - 1));
        const int y = std::clamp(geom.y(), 1, std::max(1, hostBounds.height() - h - 1));
        geom = QRect(x, y, w, h);
    }

    edit->setGeometry(geom);
    edit->show();
    edit->raise();
    edit->setFocus(Qt::OtherFocusReason);
    edit->selectAll();

    // Install controller after geometry + show so initial show never triggers a spurious drift event
    (void)new InlineEditController(edit, host, previousFocus, initialText, std::move(onCommit),
                                   std::move(onCancel));
}

// ============================================================================
// TIER 1 — AurryToastHost (Non-Blocking Bottom-Center Kogei Toast Stack)
// ============================================================================

AurryToastHost::AurryToastHost(QWidget* hostWindow)
    : QObject(hostWindow), hostWindow_(hostWindow) {
    if (hostWindow_) {
        hostWindow_->installEventFilter(this);
    }
}

AurryToastHost* AurryToastHost::forWidget(QWidget* anyChildWidget) {
    QWidget* cur = anyChildWidget;
    while (cur) {
        QWidget* win = cur->window();
        if (win) {
            if (auto* host = win->findChild<AurryToastHost*>(QString(),
                                                             Qt::FindDirectChildrenOnly)) {
                return host;
            }
            cur = win->parentWidget();
        } else {
            break;
        }
    }
    return nullptr;
}

void AurryToastHost::setAnchorBoundsProvider(std::function<QRect()> provider) {
    anchorBoundsProvider_ = std::move(provider);
    relayoutToasts();
}

void AurryToastHost::showToast(const ToastSpec& spec) {
    if (!hostWindow_ || spec.message.trimmed().isEmpty()) return;

    std::erase_if(toasts_, [](const QPointer<QWidget>& p) { return p.isNull(); });
    while (static_cast<int>(toasts_.size()) >= kToastMaxVisible) {
        dismissToast(toasts_.front());
    }

    auto* banner = new ToastBannerWidget(
        spec, [this](QWidget* w) { dismissToast(w); }, hostWindow_);
    toasts_.emplace_back(banner);
    relayoutToasts();
    banner->show();
    banner->raise();
}

void AurryToastHost::info(const QString& msg, int durationMs) {
    showToast(ToastSpec{ToastTone::Info, msg, {}, {}, durationMs});
}

void AurryToastHost::success(const QString& msg, const QString& actionLabel,
                             std::function<void()> onAction, int durationMs) {
    showToast(ToastSpec{ToastTone::Success, msg, actionLabel, std::move(onAction), durationMs});
}

void AurryToastHost::warning(const QString& msg, int durationMs) {
    showToast(ToastSpec{ToastTone::Warning, msg, {}, {}, durationMs});
}

void AurryToastHost::error(const QString& msg, int durationMs) {
    showToast(ToastSpec{ToastTone::Error, msg, {}, {}, durationMs});
}

void AurryToastHost::dismissAll() {
    auto copy = std::move(toasts_);
    toasts_.clear();
    for (const auto& p : copy) {
        if (auto* banner = static_cast<ToastBannerWidget*>(p.data())) {
            banner->stopTimer();
            banner->hide();
            banner->setParent(nullptr);
            banner->deleteLater();
        }
    }
}

int AurryToastHost::activeToastCount() const noexcept {
    int count = 0;
    for (const auto& p : toasts_) {
        if (!p.isNull()) ++count;
    }
    return count;
}

bool AurryToastHost::eventFilter(QObject* watched, QEvent* event) {
    if (watched == hostWindow_) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
            event->type() == QEvent::LayoutRequest) {
            relayoutToasts();
        }
    } else if (!toasts_.empty()) {
        const auto t = event->type();
        if (t == QEvent::Show || t == QEvent::Hide || t == QEvent::Move || t == QEvent::Resize) {
            for (const auto& p : watchedHudPills_) {
                if (p.data() == watched) {
                    relayoutToasts();
                    break;
                }
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void AurryToastHost::relayoutToasts() {
    if (!hostWindow_ || relayoutInProgress_) return;
    std::erase_if(toasts_, [](const QPointer<QWidget>& p) { return p.isNull(); });
    if (toasts_.empty()) return;

    relayoutInProgress_ = true;

    // Discover visible SelectionHudPill overlays inside hostWindow_ & watch geometry changes
    std::erase_if(watchedHudPills_, [](const QPointer<QWidget>& p) { return p.isNull(); });
    std::vector<QRect> visibleHudCardRects;
    for (QWidget* w : hostWindow_->findChildren<QWidget*>(QStringLiteral("selectionHudPill"))) {
        if (!w) continue;
        const bool alreadyWatched = std::any_of(
            watchedHudPills_.begin(), watchedHudPills_.end(),
            [w](const QPointer<QWidget>& p) { return p.data() == w; });
        if (!alreadyWatched) {
            w->installEventFilter(this);
            watchedHudPills_.emplace_back(w);
        }
        if (!w->isVisibleTo(hostWindow_) || w->width() <= 0 || w->height() <= 0) {
            continue;
        }
        const QVariant marginProp = w->property("hudShadowMargin");
        const int hudMargin = marginProp.isValid() ? std::max(0, marginProp.toInt()) : 16;
        const QPoint topLeftInHost = w->mapTo(hostWindow_, QPoint(0, 0));
        const QRect pillCard(topLeftInHost.x() + hudMargin,
                             topLeftInHost.y() + hudMargin,
                             std::max(0, w->width() - 2 * hudMargin),
                             std::max(0, w->height() - 2 * hudMargin));
        if (pillCard.width() > 0 && pillCard.height() > 0) {
            visibleHudCardRects.push_back(pillCard);
        }
    }

    QRect anchorRect = hostWindow_->rect();
    bool hasCustomAnchor = false;
    if (anchorBoundsProvider_) {
        const QRect provided = anchorBoundsProvider_();
        if (provided.isValid() && provided.width() > 0 && provided.height() > 0) {
            const QRect clipped = provided.intersected(hostWindow_->rect());
            if (clipped.isValid() && clipped.width() > 0) {
                anchorRect = clipped;
                hasCustomAnchor = true;
            }
        }
    }

    const int statusBarH = detectStatusBarHeight(hostWindow_);
    const int maxCardW = hasCustomAnchor
                             ? std::clamp(std::min(anchorRect.width() - 24,
                                                   hostWindow_->width() - 24),
                                          180, 520)
                             : std::clamp(hostWindow_->width() - 48, 200, 520);
    // Keep full 16px bottom drop shadow cleanly above statusBar top rule (zero clip or bleed)
    int curCardBottom = hostWindow_->height() - statusBarH - kToastShadowGutter;

    for (auto it = toasts_.rbegin(); it != toasts_.rend(); ++it) {
        auto* banner = static_cast<ToastBannerWidget*>(it->data());
        if (!banner) continue;
        banner->fitToMaxCardWidth(maxCardW);

        const int w = banner->width();
        const int h = banner->height();
        const int cardW = std::max(0, w - 2 * kToastShadowGutter);
        const int cardH = std::max(0, h - 2 * kToastShadowGutter);

        const int desiredCardLeft = anchorRect.left() + (anchorRect.width() - cardW) / 2;
        const int minCardLeft = std::min(12, std::max(0, (hostWindow_->width() - cardW) / 2));
        const int maxCardLeft = std::max(minCardLeft, hostWindow_->width() - 12 - cardW);
        const int cardLeft = std::clamp(desiredCardLeft, minCardLeft, maxCardLeft);
        const int cardRight = cardLeft + cardW - 1;

        for (const QRect& pillCard : visibleHudCardRects) {
            if (cardLeft <= pillCard.right() + 8 && cardRight >= pillCard.left() - 8) {
                curCardBottom = std::min(curCardBottom, pillCard.top() - 8);
            }
        }

        const int x = cardLeft - kToastShadowGutter;
        const int y = std::max(0, curCardBottom - cardH - kToastShadowGutter);
        banner->move(x, y);
        banner->raise();
        curCardBottom -= (cardH + kToastCardGap);
    }

    relayoutInProgress_ = false;
}

void AurryToastHost::dismissToast(QWidget* toast) {
    if (!toast) return;
    std::erase_if(toasts_, [toast](const QPointer<QWidget>& p) {
        return p.isNull() || p.data() == toast;
    });
    if (auto* banner = static_cast<ToastBannerWidget*>(toast)) {
        banner->stopTimer();
    }
    toast->hide();
    toast->setParent(nullptr);
    toast->deleteLater();
    relayoutToasts();
}

// ============================================================================
// TIER 2 — AurryPopover + Anchored Prompt & Confirm Builders
// ============================================================================

AurryPopover::AurryPopover(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aurryPopover"));
    setWindowFlags(Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(kPopoverShadowGutter, kPopoverShadowGutter,
                            kPopoverShadowGutter, kPopoverShadowGutter);
    lay->setSpacing(0);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { update(); });
}

void AurryPopover::setContentWidget(QWidget* content) {
    if (content_ == content) return;
    if (content_) {
        if (layout()) layout()->removeWidget(content_);
        content_->setParent(nullptr);
        content_->deleteLater();
    }
    content_ = content;
    if (content_) {
        content_->setParent(this);
        if (layout()) layout()->addWidget(content_);
    }
}

void AurryPopover::setPreferredWidth(int widthPx) {
    preferredWidth_ = std::max(160, widthPx);
}

QSize AurryPopover::computeTargetSize(const QRect& availRect) const {
    const int minContentW = content_ ? content_->minimumSizeHint().width() : 0;
    int cardW = std::max(preferredWidth_, minContentW);
    int totalW = cardW + 2 * kPopoverShadowGutter;
    if (availRect.isValid() && availRect.width() > 64) {
        totalW = std::min(totalW, availRect.width());
    }
    cardW = std::max(120, totalW - 2 * kPopoverShadowGutter);

    int totalH = 64;
    if (layout()) {
        layout()->activate();
        if (layout()->hasHeightForWidth()) {
            totalH = layout()->totalHeightForWidth(totalW);
        } else if (content_ && content_->hasHeightForWidth()) {
            totalH = content_->heightForWidth(cardW) + 2 * kPopoverShadowGutter;
        } else {
            totalH = layout()->sizeHint().height();
        }
    }
    totalH = std::max(48, totalH);
    if (availRect.isValid() && availRect.height() > 64) {
        totalH = std::min(totalH, availRect.height());
    }
    return QSize(totalW, totalH);
}

void AurryPopover::showAnchoredTo(QWidget* anchor, Qt::Edge preferredEdge, int gapPx) {
    if (!anchor) {
        showAtGlobalPos(QCursor::pos(), parentWidget());
        return;
    }

    previousFocus_ = QApplication::focusWidget();
    emit aboutToShow();

    const QRect anchorGlobal(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    const QRect avail = resolveScreenAvailableRect(anchorGlobal.center(), anchor);
    const QSize sz = computeTargetSize(avail);
    resize(sz);

    const int cardW = sz.width() - 2 * kPopoverShadowGutter;
    const int cardH = sz.height() - 2 * kPopoverShadowGutter;
    int cardLeft = anchorGlobal.left();
    int cardTop = anchorGlobal.bottom() + 1 + gapPx;

    switch (preferredEdge) {
        case Qt::BottomEdge: {
            cardLeft = anchorGlobal.left();
            cardTop = anchorGlobal.bottom() + 1 + gapPx;
            if (cardTop + cardH + kPopoverShadowGutter > avail.bottom() + 1 &&
                anchorGlobal.top() - gapPx - cardH - kPopoverShadowGutter >= avail.top()) {
                cardTop = anchorGlobal.top() - gapPx - cardH;
            }
            break;
        }
        case Qt::TopEdge: {
            cardLeft = anchorGlobal.left();
            cardTop = anchorGlobal.top() - gapPx - cardH;
            if (cardTop - kPopoverShadowGutter < avail.top() &&
                anchorGlobal.bottom() + 1 + gapPx + cardH + kPopoverShadowGutter <= avail.bottom() + 1) {
                cardTop = anchorGlobal.bottom() + 1 + gapPx;
            }
            break;
        }
        case Qt::RightEdge: {
            cardLeft = anchorGlobal.right() + 1 + gapPx;
            cardTop = anchorGlobal.top();
            if (cardLeft + cardW + kPopoverShadowGutter > avail.right() + 1 &&
                anchorGlobal.left() - gapPx - cardW - kPopoverShadowGutter >= avail.left()) {
                cardLeft = anchorGlobal.left() - gapPx - cardW;
            }
            break;
        }
        case Qt::LeftEdge: {
            cardLeft = anchorGlobal.left() - gapPx - cardW;
            cardTop = anchorGlobal.top();
            if (cardLeft - kPopoverShadowGutter < avail.left() &&
                anchorGlobal.right() + 1 + gapPx + cardW + kPopoverShadowGutter <= avail.right() + 1) {
                cardLeft = anchorGlobal.right() + 1 + gapPx;
            }
            break;
        }
    }

    int x = cardLeft - kPopoverShadowGutter;
    int y = cardTop - kPopoverShadowGutter;
    x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - sz.width() + 1));
    y = std::clamp(y, avail.top(), std::max(avail.top(), avail.bottom() - sz.height() + 1));

    move(x, y);
    open_ = true;
    show();
    raise();
}

void AurryPopover::showAtGlobalPos(const QPoint& globalPos, QWidget* screenContext) {
    previousFocus_ = QApplication::focusWidget();
    emit aboutToShow();

    const QRect avail = resolveScreenAvailableRect(globalPos, screenContext ? screenContext : parentWidget());
    const QSize sz = computeTargetSize(avail);
    resize(sz);

    const int cardH = sz.height() - 2 * kPopoverShadowGutter;
    int x = globalPos.x() - kPopoverShadowGutter;
    int y = globalPos.y() - kPopoverShadowGutter;
    if (globalPos.y() + cardH > avail.bottom() + 1 && globalPos.y() - cardH >= avail.top()) {
        y = globalPos.y() - cardH - kPopoverShadowGutter;
    }

    x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - sz.width() + 1));
    y = std::clamp(y, avail.top(), std::max(avail.top(), avail.bottom() - sz.height() + 1));

    move(x, y);
    open_ = true;
    show();
    raise();
}

void AurryPopover::dismiss() {
    if (isVisible()) {
        hide();
    } else if (open_) {
        open_ = false;
        emit dismissed();
    }
}

void AurryPopover::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF cardRect = QRectF(rect()).adjusted(
        kPopoverShadowGutter, kPopoverShadowGutter, -kPopoverShadowGutter, -kPopoverShadowGutter);
    paintFloatingSheet(p, cardRect, 12.0, true, false);
}

void AurryPopover::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        dismiss();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void AurryPopover::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    if (!open_) return;
    open_ = false;

    QPointer<QWidget> prev = previousFocus_;
    previousFocus_.clear();
    QWidget* curFocus = QApplication::focusWidget();
    if (prev && prev->isVisible() && prev->isEnabled() &&
        (!curFocus || curFocus == this || isAncestorOf(curFocus))) {
        if (QWidget* win = prev->window()) {
            win->activateWindow();
        }
        prev->setFocus(Qt::PopupFocusReason);
    }

    emit dismissed();
}

void showAnchoredPromptPopover(QWidget* anchor,
                               const QString& title,
                               const QString& placeholder,
                               const QString& initialValue,
                               const QString& primaryLabel,
                               std::function<QString(const QString& raw)> previewFormatter,
                               std::function<QString(const QString& value)> onSubmitReturningError) {
    auto* pop = new AurryPopover(anchor ? anchor->window() : nullptr);
    pop->setObjectName(QStringLiteral("aurryPromptPopover"));
    pop->setPreferredWidth(320);

    auto* content = new QWidget(pop);
    content->setObjectName(QStringLiteral("aurryPromptPopoverContent"));
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(8);

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    auto* titleLbl = new QLabel(title, content);
    titleLbl->setObjectName(QStringLiteral("popoverTitle"));
    titleLbl->setFont(tm.uiFont(14, QFont::DemiBold));
    titleLbl->setWordWrap(true);
    titleLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 14px; "
                       "font-weight: 600;")
            .arg(pal.text_primary.name()));
    lay->addWidget(titleLbl);

    auto* input = new QLineEdit(initialValue, content);
    input->setObjectName(QStringLiteral("popoverPromptInput"));
    input->setFont(tm.uiFont(13, QFont::Normal));
    input->setPlaceholderText(placeholder);
    lay->addWidget(input);

    auto* previewLbl = new QLabel(content);
    previewLbl->setObjectName(QStringLiteral("popoverPreviewLabel"));
    previewLbl->setFont(tm.captionFont(12, false));
    previewLbl->setWordWrap(true);
    previewLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.text_muted.name()));
    lay->addWidget(previewLbl);

    auto* errorLbl = new QLabel(content);
    errorLbl->setObjectName(QStringLiteral("popoverErrorLabel"));
    errorLbl->setFont(tm.captionFont(12, false));
    errorLbl->setWordWrap(true);
    errorLbl->setVisible(false);
    errorLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
            .arg(pal.semantic_removed.name()));
    lay->addWidget(errorLbl);

    auto* sep = new QFrame(content);
    sep->setFixedHeight(1);
    sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.border_hairline.name()));
    lay->addWidget(sep);

    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 2, 0, 0);
    btnRow->setSpacing(8);
    btnRow->addStretch(1);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), content);
    cancelBtn->setObjectName(QStringLiteral("popoverCancelBtn"));
    cancelBtn->setProperty("variant", QStringLiteral("outline"));
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setMinimumHeight(28);
    cancelBtn->setAutoDefault(false);
    cancelBtn->setDefault(false);
    repolishWidget(cancelBtn);

    auto* primaryBtn = new QPushButton(primaryLabel, content);
    primaryBtn->setObjectName(QStringLiteral("popoverPrimaryBtn"));
    primaryBtn->setProperty("variant", QStringLiteral("primary"));
    primaryBtn->setCursor(Qt::PointingHandCursor);
    primaryBtn->setMinimumHeight(28);
    primaryBtn->setAutoDefault(false);
    primaryBtn->setDefault(true);
    repolishWidget(primaryBtn);

    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(primaryBtn);
    lay->addLayout(btnRow);

    auto syncPreview = [previewLbl, previewFormatter](const QString& raw) {
        if (!previewFormatter) {
            previewLbl->setVisible(false);
            return;
        }
        const QString formatted = previewFormatter(raw);
        previewLbl->setText(formatted);
        previewLbl->setVisible(!formatted.isEmpty());
    };
    syncPreview(initialValue);

    auto refitPopover = [pop]() {
        if (!pop || !pop->isVisible()) return;
        const QRect avail = resolveScreenAvailableRect(pop->geometry().center(), pop);
        const int targetW = pop->width();
        pop->layout()->activate();
        const int targetH = std::clamp(
            pop->layout()->hasHeightForWidth() ? pop->layout()->totalHeightForWidth(targetW)
                                               : pop->layout()->sizeHint().height(),
            48, std::max(48, avail.height()));
        const int clampedY = std::clamp(pop->y(), avail.top(),
                                        std::max(avail.top(), avail.bottom() - targetH + 1));
        pop->setGeometry(pop->x(), clampedY, targetW, targetH);
    };

    QObject::connect(input, &QLineEdit::textChanged, pop,
                     [syncPreview, errorLbl, refitPopover](const QString& txt) {
                         syncPreview(txt);
                         if (errorLbl->isVisible()) {
                             errorLbl->clear();
                             errorLbl->setVisible(false);
                             refitPopover();
                         }
                     });

    auto submit = [pop, input, errorLbl, refitPopover,
                   submitCb = std::move(onSubmitReturningError)]() {
        const QString err = submitCb ? submitCb(input->text()) : QString();
        if (!err.isEmpty()) {
            errorLbl->setText(err);
            errorLbl->setVisible(true);
            refitPopover();
            input->setFocus(Qt::OtherFocusReason);
            return;
        }
        pop->dismiss();
    };

    QObject::connect(cancelBtn, &QPushButton::clicked, pop, &AurryPopover::dismiss);
    QObject::connect(primaryBtn, &QPushButton::clicked, pop, submit);
    QObject::connect(input, &QLineEdit::returnPressed, pop, submit);
    QObject::connect(pop, &AurryPopover::dismissed, pop, &QObject::deleteLater);

    pop->setContentWidget(content);
    pop->showAnchoredTo(anchor, Qt::BottomEdge, 4);
    input->setFocus(Qt::PopupFocusReason);
    input->selectAll();
}

void showAnchoredConfirmPopover(QWidget* anchor,
                                const QString& title,
                                const QString& detail,
                                const QString& confirmLabel,
                                bool destructive,
                                std::function<void()> onConfirm) {
    auto* pop = new AurryPopover(anchor ? anchor->window() : nullptr);
    pop->setObjectName(QStringLiteral("aurryConfirmPopover"));
    pop->setPreferredWidth(300);

    auto* content = new QWidget(pop);
    content->setObjectName(QStringLiteral("aurryConfirmPopoverContent"));
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(8);

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(8);

    auto* iconLbl = new QLabel(content);
    iconLbl->setFixedSize(16, 16);
    iconLbl->setAlignment(Qt::AlignCenter);
    iconLbl->setPixmap(renderIconPixmap(
        destructive ? IconId::AlertTriangle : IconId::Info,
        destructive ? pal.semantic_removed : pal.text_secondary, 15, 1.6));
    iconLbl->setStyleSheet(QStringLiteral("background: transparent; border: none;"));

    auto* titleLbl = new QLabel(title, content);
    titleLbl->setObjectName(QStringLiteral("popoverTitle"));
    titleLbl->setFont(tm.uiFont(14, QFont::DemiBold));
    titleLbl->setWordWrap(true);
    titleLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 14px; "
                       "font-weight: 600;")
            .arg(pal.text_primary.name()));

    titleRow->addWidget(iconLbl, 0, Qt::AlignTop);
    titleRow->addWidget(titleLbl, 1);
    lay->addLayout(titleRow);

    if (!detail.isEmpty()) {
        auto* detailLbl = new QLabel(detail, content);
        detailLbl->setObjectName(QStringLiteral("popoverDetail"));
        detailLbl->setFont(tm.captionFont(12, false));
        detailLbl->setWordWrap(true);
        detailLbl->setStyleSheet(
            QStringLiteral("background: transparent; border: none; color: %1; font-size: 12px;")
                .arg(pal.text_secondary.name()));
        lay->addWidget(detailLbl);
    }

    auto* sep = new QFrame(content);
    sep->setFixedHeight(1);
    sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(pal.border_hairline.name()));
    lay->addWidget(sep);

    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 2, 0, 0);
    btnRow->setSpacing(8);
    btnRow->addStretch(1);

    auto* cancelBtn = new QPushButton(QStringLiteral("取消"), content);
    cancelBtn->setObjectName(QStringLiteral("popoverCancelBtn"));
    cancelBtn->setProperty("variant", QStringLiteral("outline"));
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setMinimumHeight(28);
    cancelBtn->setAutoDefault(true);
    cancelBtn->setDefault(true);
    repolishWidget(cancelBtn);

    auto* confirmBtn = new QPushButton(confirmLabel, content);
    confirmBtn->setObjectName(QStringLiteral("popoverConfirmBtn"));
    confirmBtn->setProperty("variant",
                            destructive ? QStringLiteral("danger-primary")
                                        : QStringLiteral("primary"));
    confirmBtn->setCursor(Qt::PointingHandCursor);
    confirmBtn->setMinimumHeight(28);
    confirmBtn->setAutoDefault(false);
    confirmBtn->setDefault(false);
    repolishWidget(confirmBtn);

    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(confirmBtn);
    lay->addLayout(btnRow);

    QObject::connect(cancelBtn, &QPushButton::clicked, pop, &AurryPopover::dismiss);
    QObject::connect(confirmBtn, &QPushButton::clicked, pop,
                     [pop, cb = std::move(onConfirm)]() {
                         pop->dismiss();
                         if (cb) cb();
                     });
    QObject::connect(pop, &AurryPopover::dismissed, pop, &QObject::deleteLater);

    pop->setContentWidget(content);
    pop->showAnchoredTo(anchor, Qt::BottomEdge, 4);
    // Safe initial keyboard focus ALWAYS on 取消 (Cooper's Safe Default Focus Law)
    cancelBtn->setFocus(Qt::PopupFocusReason);
}

// ============================================================================
// TIER 4 & 5 — AurryDimScrim, AurryDialogSheet & AurryConfirmSheet
// ============================================================================

AurryDimScrim::AurryDimScrim(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aurryDimScrim"));
    setAttribute(Qt::WA_StyledBackground, false);
    setAttribute(Qt::WA_NoSystemBackground, true);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { update(); });
}

QColor AurryDimScrim::scrimColor() const {
    // Strictly cool-neutral ink veil: Light rgba(15,18,22,0.22) / Dark rgba(0,0,0,0.50)
    return (ThemeManager::instance().mode() == ThemeMode::Dark)
               ? QColor(0, 0, 0, 128)
               : QColor(15, 18, 22, 56);
}

void AurryDimScrim::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), scrimColor());
}

AurryDialogSheet::AurryDialogSheet(QWidget* parent, bool dismissOnOutsideClick)
    : QDialog(parent), dismissOnOutsideClick_(dismissOnOutsideClick) {
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](ThemeMode) {
        update();
        if (scrim_) scrim_->update();
    });
}

AurryDialogSheet::~AurryDialogSheet() {
    ensureScrim(false);
}

void AurryDialogSheet::setDismissOnOutsideClick(bool enabled) {
    dismissOnOutsideClick_ = enabled;
}

void AurryDialogSheet::setTopOffsetRatio(qreal ratio) {
    topOffsetRatio_ = ratio;
}

void AurryDialogSheet::positionOverParent() {
    QWidget* hostWin = parentWidget() ? parentWidget()->window() : nullptr;

    QPoint refPt;
    int x = 0;
    int y = 0;

    if (hostWin) {
        const QPoint hostTopLeft = hostWin->mapToGlobal(QPoint(0, 0));
        const QSize hostSz = hostWin->size();
        refPt = QPoint(hostTopLeft.x() + hostSz.width() / 2,
                       hostTopLeft.y() + hostSz.height() / 2);
        x = hostTopLeft.x() + (hostSz.width() - width()) / 2;
        if (topOffsetRatio_ >= 0.0) {
            y = hostTopLeft.y() +
                std::max(56, static_cast<int>(std::lround(hostSz.height() * topOffsetRatio_)));
        } else {
            y = hostTopLeft.y() + (hostSz.height() - height()) / 2;
        }
    } else {
        const QRect fallbackAvail = resolveScreenAvailableRect(QCursor::pos(), nullptr);
        refPt = fallbackAvail.center();
        x = fallbackAvail.left() + (fallbackAvail.width() - width()) / 2;
        if (topOffsetRatio_ >= 0.0) {
            y = fallbackAvail.top() +
                std::max(56, static_cast<int>(std::lround(fallbackAvail.height() * topOffsetRatio_)));
        } else {
            y = fallbackAvail.top() + (fallbackAvail.height() - height()) / 2;
        }
    }

    const QRect avail = resolveScreenAvailableRect(refPt, hostWin);
    x = std::clamp(x, avail.left(), std::max(avail.left(), avail.right() - width() + 1));
    y = std::clamp(y, avail.top(), std::max(avail.top(), avail.bottom() - height() + 1));
    move(x, y);
}

void AurryDialogSheet::done(int r) {
    ensureScrim(false);
    QPointer<QWidget> prev = previousFocus_;
    previousFocus_.clear();
    QDialog::done(r);
    if (prev && prev->isVisible() && prev->isEnabled()) {
        if (QWidget* win = prev->window()) {
            win->activateWindow();
        }
        prev->setFocus(Qt::OtherFocusReason);
    }
}

void AurryDialogSheet::showEvent(QShowEvent* event) {
    if (!previousFocus_) {
        if (QWidget* fw = QApplication::focusWidget();
            fw && fw != this && !isAncestorOf(fw)) {
            previousFocus_ = fw;
        }
    }
    ensureScrim(true);
    positionOverParent();
    QDialog::showEvent(event);
}

void AurryDialogSheet::hideEvent(QHideEvent* event) {
    if (!event->spontaneous()) {
        ensureScrim(false);
    }
    QDialog::hideEvent(event);
}

void AurryDialogSheet::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF cardRect = QRectF(rect()).adjusted(
        kSheetShadowGutter, kSheetShadowGutter, -kSheetShadowGutter, -kSheetShadowGutter);
    paintFloatingSheet(p, cardRect, 12.0, true, false);
}

void AurryDialogSheet::mousePressEvent(QMouseEvent* event) {
    if (dismissOnOutsideClick_ && event->button() == Qt::LeftButton) {
        const QRectF cardRect = QRectF(rect()).adjusted(
            kSheetShadowGutter, kSheetShadowGutter, -kSheetShadowGutter, -kSheetShadowGutter);
        if (!cardRect.contains(event->position())) {
            reject();
            event->accept();
            return;
        }
    }
    QDialog::mousePressEvent(event);
}

bool AurryDialogSheet::eventFilter(QObject* watched, QEvent* event) {
    if (scrim_ && watched == scrim_) {
        if (event->type() == QEvent::MouseButtonPress) {
            if (dismissOnOutsideClick_) {
                reject();
            }
            return true;
        }
    } else if (scrimHost_ && watched == scrimHost_) {
        if (event->type() == QEvent::Resize) {
            if (scrim_) {
                scrim_->setGeometry(scrimHost_->rect());
                scrim_->raise();
            }
            if (isVisible()) {
                positionOverParent();
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void AurryDialogSheet::ensureScrim(bool visible) {
    if (!visible) {
        if (scrimHost_) {
            scrimHost_->removeEventFilter(this);
            scrimHost_.clear();
        }
        if (scrim_) {
            scrim_->removeEventFilter(this);
            scrim_->hide();
            scrim_->setParent(nullptr);
            scrim_->deleteLater();
            scrim_.clear();
        }
        return;
    }

    QWidget* hostWin = parentWidget() ? parentWidget()->window() : nullptr;
    if (!hostWin) return;

    if (!scrim_) {
        scrim_ = new AurryDimScrim(hostWin);
        scrim_->installEventFilter(this);
    }
    if (scrimHost_ != hostWin) {
        if (scrimHost_) scrimHost_->removeEventFilter(this);
        scrimHost_ = hostWin;
        scrimHost_->installEventFilter(this);
    }

    scrim_->setGeometry(hostWin->rect());
    scrim_->raise();
    scrim_->show();
}

AurryConfirmSheet::AurryConfirmSheet(Tone tone,
                                     const QString& title,
                                     const QString& message,
                                     const QString& confirmLabel,
                                     const QString& cancelLabel,
                                     QWidget* parent)
    : AurryDialogSheet(parent, /*dismissOnOutsideClick=*/false) {
    setObjectName(QStringLiteral("aurryConfirmSheet"));
    setWindowTitle(title);
    setModal(true);
    setFixedWidth(400 + 2 * kSheetShadowGutter);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(kSheetShadowGutter, kSheetShadowGutter,
                              kSheetShadowGutter, kSheetShadowGutter);
    outer->setSpacing(0);

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();

    IconId hdrIcon = IconId::Info;
    QColor iconColor;
    if (tone == Tone::Warning) {
        hdrIcon = IconId::AlertTriangle;
        iconColor = pal.semantic_changed;
    } else if (tone == Tone::Destructive) {
        hdrIcon = IconId::AlertTriangle;
        iconColor = pal.semantic_removed;
    }

    auto* header = new AurrySheetHeader(hdrIcon, title, QString(), this);
    if (iconColor.isValid()) {
        header->setIcon(hdrIcon, iconColor);
    }
    connect(header, &AurrySheetHeader::closeRequested, this, &QDialog::reject);
    outer->addWidget(header);

    auto* body = new QWidget(this);
    auto* bodyLay = new QVBoxLayout(body);
    bodyLay->setContentsMargins(18, 14, 18, 16);
    bodyLay->setSpacing(0);

    auto* msgLbl = new QLabel(message, body);
    msgLbl->setObjectName(QStringLiteral("confirmSheetMessage"));
    msgLbl->setFont(tm.uiFont(13, QFont::Normal));
    msgLbl->setWordWrap(true);
    msgLbl->setStyleSheet(
        QStringLiteral("background: transparent; border: none; color: %1; font-size: 13px;")
            .arg(pal.text_secondary.name()));
    bodyLay->addWidget(msgLbl);
    outer->addWidget(body, 1);

    auto* footer = new AurrySheetFooter(confirmLabel, cancelLabel, this);
    cancelBtn_ = footer->cancelButton();
    primaryBtn_ = footer->primaryButton();
    if (tone == Tone::Destructive && primaryBtn_) {
        primaryBtn_->setProperty("variant", QStringLiteral("danger-primary"));
        repolishWidget(primaryBtn_);
    }

    // Cooper's Safe Default Focus Law: default & initial focus on 取消 (never destructive CTA!)
    if (primaryBtn_) {
        primaryBtn_->setDefault(false);
        primaryBtn_->setAutoDefault(false);
    }
    if (cancelBtn_ && !cancelLabel.isEmpty()) {
        cancelBtn_->setDefault(true);
        cancelBtn_->setAutoDefault(true);
    }

    connect(footer, &AurrySheetFooter::acceptRequested, this, &QDialog::accept);
    connect(footer, &AurrySheetFooter::cancelRequested, this, &QDialog::reject);
    outer->addWidget(footer);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this, header, msgLbl, tone](ThemeMode) {
                const auto& p = ThemeManager::instance().palette();
                if (tone == Tone::Warning) {
                    header->setIcon(IconId::AlertTriangle, p.semantic_changed);
                } else if (tone == Tone::Destructive) {
                    header->setIcon(IconId::AlertTriangle, p.semantic_removed);
                }
                msgLbl->setStyleSheet(
                    QStringLiteral("background: transparent; border: none; color: %1; font-size: 13px;")
                        .arg(p.text_secondary.name()));
                repolishWidget(primaryBtn_);
                repolishWidget(cancelBtn_);
            });

    adjustSize();
}

void AurryConfirmSheet::showEvent(QShowEvent* event) {
    AurryDialogSheet::showEvent(event);
    if (cancelBtn_ && cancelBtn_->isVisible()) {
        cancelBtn_->setFocus(Qt::OtherFocusReason);
    } else if (primaryBtn_) {
        primaryBtn_->setFocus(Qt::OtherFocusReason);
    }
}

bool AurryConfirmSheet::confirm(QWidget* parent, Tone tone, const QString& title,
                                const QString& message, const QString& confirmLabel,
                                const QString& cancelLabel) {
    AurryConfirmSheet sheet(tone, title, message, confirmLabel, cancelLabel, parent);
    return sheet.exec() == QDialog::Accepted;
}

} // namespace aurry::ui
