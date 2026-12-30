#include "ui/theme/theme_manager.hpp"

#include "ui/common/hidpi_paint.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/embedded_resources.hpp"
#include "ui/theme/o3_palette.hpp"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QFrame>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmapCache>
#include <QStringList>
#include <QStyleFactory>
#include <QStyleOption>
#include <QStyleOptionComboBox>
#include <QStyleOptionComplex>
#include <QStyleOptionHeader>
#include <QStyleOptionSpinBox>
#include <QWidget>

#include <algorithm>
#include <cmath>

namespace aurry::ui {

namespace {

void drawChevronPath(QPainter& p, const QRectF& rect, const QColor& color, int direction,
                     qreal penWidth, qreal maxSpan) {
    // direction: 0 = down, 1 = up, 2 = left, 3 = right
    const QPointF c = rect.center();
    const qreal span = std::clamp(std::min(rect.width(), rect.height()) * 0.56, 4.5, maxSpan);
    const qreal halfMajor = span * 0.46;
    const qreal halfMinor = span * 0.27;

    QPainterPath path;
    switch (direction) {
        case 1: // Up
            path.moveTo(c.x() - halfMajor, c.y() + halfMinor);
            path.lineTo(c.x(), c.y() - halfMinor);
            path.lineTo(c.x() + halfMajor, c.y() + halfMinor);
            break;
        case 2: // Left
            path.moveTo(c.x() + halfMinor, c.y() - halfMajor);
            path.lineTo(c.x() - halfMinor, c.y());
            path.lineTo(c.x() + halfMinor, c.y() + halfMajor);
            break;
        case 3: // Right
            path.moveTo(c.x() - halfMinor, c.y() - halfMajor);
            path.lineTo(c.x() + halfMinor, c.y());
            path.lineTo(c.x() - halfMinor, c.y() + halfMajor);
            break;
        default: // Down
            path.moveTo(c.x() - halfMajor, c.y() - halfMinor);
            path.lineTo(c.x(), c.y() + halfMinor);
            path.lineTo(c.x() + halfMajor, c.y() - halfMinor);
            break;
    }

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(color, penWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}

bool widgetHasPrimaryChrome(const QWidget* widget) {
    if (!widget) return false;
    const QString variant = widget->property("variant").toString();
    return variant == QLatin1String("primary") || variant == QLatin1String("accent") ||
           widget->property("accent").toBool();
}

void applyTranslucentPopupWindow(QWidget* widget) {
    if (!widget) return;
    const Qt::WindowFlags currentFlags = widget->windowFlags();
    const Qt::WindowFlags desiredFlags =
        (currentFlags & ~Qt::WindowType_Mask) | Qt::Popup | Qt::FramelessWindowHint |
        Qt::NoDropShadowWindowHint;
    if (!widget->isVisible() && currentFlags != desiredFlags) {
        widget->setWindowFlags(desiredFlags);
    }
    widget->setAttribute(Qt::WA_TranslucentBackground, true);
    widget->setAutoFillBackground(false);
}

void applyOpaquePopoverViewport(QAbstractItemView* view) {
    if (!view) return;
    QWidget* vp = view->viewport();
    if (!vp) return;
    const QColor popoverBg = ThemeManager::instance().palette().bg_popover;
    QPalette pal = vp->palette();
    pal.setColor(QPalette::Base, popoverBg);
    pal.setColor(QPalette::Window, popoverBg);
    vp->setPalette(pal);
    vp->setAutoFillBackground(true);
}

bool isComboPopupView(const QAbstractItemView* view) {
    for (const QWidget* cur = view ? view->parentWidget() : nullptr; cur != nullptr;
         cur = cur->parentWidget()) {
        if (cur->inherits("QComboBoxPrivateContainer") || qobject_cast<const QComboBox*>(cur)) {
            return true;
        }
    }
    return false;
}

} // namespace

// ============================================================================
// AurryCraftStyle — In-memory HiDPI QProxyStyle over Qt Fusion (ZERO disk writes)
// ============================================================================

AurryCraftStyle::AurryCraftStyle(QStyle* baseStyle)
    : QProxyStyle(baseStyle ? baseStyle : QStyleFactory::create(QStringLiteral("Fusion"))) {}

void AurryCraftStyle::polish(QWidget* widget) {
    QProxyStyle::polish(widget);
    if (!widget) return;

    if (qobject_cast<QMenu*>(widget)) {
        applyTranslucentPopupWindow(widget);
        return;
    }

    if (widget->inherits("QComboBoxPrivateContainer")) {
        applyTranslucentPopupWindow(widget);
        if (auto* frame = qobject_cast<QFrame*>(widget)) {
            frame->setFrameShape(QFrame::NoFrame);
        }
        if (auto* view = widget->findChild<QAbstractItemView*>()) {
            applyOpaquePopoverViewport(view);
        }
        return;
    }

    if (auto* itemView = qobject_cast<QAbstractItemView*>(widget)) {
        if (itemView->objectName() == QLatin1String("sqlCompletionPopup")) {
            applyTranslucentPopupWindow(itemView);
            applyOpaquePopoverViewport(itemView);
        } else if (isComboPopupView(itemView)) {
            applyOpaquePopoverViewport(itemView);
        }
    }
}

int AurryCraftStyle::pixelMetric(PixelMetric metric, const QStyleOption* option,
                                 const QWidget* widget) const {
    switch (metric) {
        case PM_IndicatorWidth:
        case PM_IndicatorHeight:
        case PM_ExclusiveIndicatorWidth:
        case PM_ExclusiveIndicatorHeight:
            return 15;
        case PM_CheckBoxLabelSpacing:
        case PM_RadioButtonLabelSpacing:
            return 7;
        case PM_MenuButtonIndicator:
            return 14;
        case PM_FocusFrameHMargin:
        case PM_FocusFrameVMargin:
            return 0;
        default:
            return QProxyStyle::pixelMetric(metric, option, widget);
    }
}

void AurryCraftStyle::drawPrimitive(PrimitiveElement element, const QStyleOption* option,
                                    QPainter* painter, const QWidget* widget) const {
    if (!option || !painter) {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        return;
    }

    // QComboBoxPrivateContainer draws a square Fusion panel/frame behind the rounded
    // QComboBox QListView. Paint a crisp 10px rounded opaque bg_popover fill on
    // PE_PanelMenu (leaving outer corners 100% transparent) and suppress square frames
    // so combo dropdowns never bleed through transparent drawer ancestors.
    if (widget && widget->inherits("QComboBoxPrivateContainer")) {
        if (element == PE_PanelMenu) {
            const auto& pal = ThemeManager::instance().palette();
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(Qt::NoPen);
            painter->setBrush(pal.bg_popover);
            painter->drawRoundedRect(QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5),
                                     10.0, 10.0);
            painter->restore();
            return;
        }
        if (element == PE_FrameMenu || element == PE_Frame) {
            return;
        }
    }

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool enabled = (option->state & QStyle::State_Enabled) != 0;
    const bool hovered = (option->state & QStyle::State_MouseOver) != 0;
    const bool sunken = (option->state & QStyle::State_Sunken) != 0;

    switch (element) {
        case PE_FrameFocusRect:
            // Suppress native Fusion dotted focus rectangle; focus uses crisp Cobalt-Iris optical halo.
            return;

        case PE_FrameLineEdit: {
            const bool focused = (option->state & QStyle::State_HasFocus) != 0;
            const QRectF frameRect = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
            const QColor bg = enabled ? pal.bg_surface : pal.bg_subtle;
            const QColor rim = !enabled ? pal.border_hairline
                                        : (focused ? pal.accent
                                                   : (hovered ? pal.border_strong
                                                              : pal.border_control));
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            if (enabled && focused) {
                QColor halo = pal.accent;
                halo.setAlpha(41); // ~16% optical focus halo (Apple/Linear precision)
                painter->setPen(QPen(halo, 3.0));
                painter->setBrush(Qt::NoBrush);
                painter->drawRoundedRect(frameRect.adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);
            }
            painter->setPen(QPen(rim, 1.0));
            painter->setBrush(bg);
            painter->drawRoundedRect(frameRect, 7.0, 7.0);
            painter->restore();
            return;
        }

        case PE_PanelButtonBevel:
        case PE_PanelButtonCommand: {
            if (qobject_cast<const QComboBox*>(widget) ||
                qobject_cast<const QAbstractSpinBox*>(widget)) {
                // Eliminate QStyleSheetStyle's default 3D bevel behind combo/spin arrows;
                // paint only an honest matte hover/pressed wash inside the sub-button rect.
                if (enabled && (hovered || sunken)) {
                    const QRectF r = QRectF(option->rect).adjusted(1.5, 1.5, -1.5, -1.5);
                    if (r.width() > 2.0 && r.height() > 2.0) {
                        painter->save();
                        painter->setRenderHint(QPainter::Antialiasing, true);
                        painter->setPen(Qt::NoPen);
                        painter->setBrush(sunken ? pal.bg_pressed : pal.bg_hover);
                        painter->drawRoundedRect(r, 3.5, 3.5);
                        painter->restore();
                    }
                }
                return;
            }
            break;
        }

        case PE_IndicatorCheckBox: {
            const bool checked = (option->state & QStyle::State_On) != 0;
            const bool partial = (option->state & QStyle::State_NoChange) != 0;
            const QRectF raw(option->rect);
            const qreal side = std::min({15.0, raw.width(), raw.height()});
            const QRectF r(raw.center().x() - side * 0.5, raw.center().y() - side * 0.5, side, side);

            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);

            if (checked || partial) {
                const QColor fillCol =
                    !enabled ? pal.border_strong
                             : (sunken ? pal.accent_hover
                                       : (hovered ? pal.accent_hover : pal.accent));
                painter->setBrush(fillCol);
                painter->setPen(Qt::NoPen);
                painter->drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);

                const QColor markCol = enabled ? pal.indicator_mark : pal.bg_surface;
                painter->setPen(QPen(markCol, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->setBrush(Qt::NoBrush);
                if (partial) {
                    painter->drawLine(QPointF(r.left() + r.width() * 0.27, r.center().y()),
                                      QPointF(r.right() - r.width() * 0.27, r.center().y()));
                } else {
                    QPainterPath check;
                    check.moveTo(r.left() + r.width() * 0.25, r.top() + r.height() * 0.52);
                    check.lineTo(r.left() + r.width() * 0.44, r.top() + r.height() * 0.71);
                    check.lineTo(r.left() + r.width() * 0.76, r.top() + r.height() * 0.30);
                    painter->drawPath(check);
                }
            } else {
                const QColor bgCol =
                    !enabled ? pal.bg_subtle : (sunken ? pal.bg_pressed : pal.bg_surface);
                const QColor rimCol =
                    !enabled ? pal.border_hairline : (hovered ? pal.accent : pal.border_strong);
                painter->setPen(QPen(rimCol, 1.15));
                painter->setBrush(bgCol);
                painter->drawRoundedRect(r.adjusted(0.85, 0.85, -0.85, -0.85), 4.0, 4.0);
            }

            painter->restore();
            return;
        }

        case PE_IndicatorRadioButton: {
            const bool checked = (option->state & QStyle::State_On) != 0;
            const QRectF raw(option->rect);
            const qreal side = std::min({15.0, raw.width(), raw.height()});
            const QRectF r(raw.center().x() - side * 0.5, raw.center().y() - side * 0.5, side, side);

            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);

            if (checked) {
                const QColor fillCol =
                    !enabled ? pal.border_strong
                             : (sunken ? pal.accent_hover
                                       : (hovered ? pal.accent_hover : pal.accent));
                painter->setBrush(fillCol);
                painter->setPen(Qt::NoPen);
                painter->drawEllipse(r.adjusted(0.55, 0.55, -0.55, -0.55));

                // Crisp centered HiDPI inner dot (eliminates blurry QSS border-blob artifacts)
                painter->setPen(Qt::NoPen);
                painter->setBrush(enabled ? pal.indicator_mark : pal.bg_surface);
                const qreal dotR = std::max(2.2, side * 0.19);
                painter->drawEllipse(r.center(), dotR, dotR);
            } else {
                const QColor bgCol =
                    !enabled ? pal.bg_subtle : (sunken ? pal.bg_pressed : pal.bg_surface);
                const QColor rimCol =
                    !enabled ? pal.border_hairline : (hovered ? pal.accent : pal.border_strong);
                painter->setPen(QPen(rimCol, 1.2));
                painter->setBrush(bgCol);
                painter->drawEllipse(r.adjusted(0.95, 0.95, -0.95, -0.95));
            }

            painter->restore();
            return;
        }

        case PE_IndicatorArrowDown:
        case PE_IndicatorArrowUp:
        case PE_IndicatorArrowLeft:
        case PE_IndicatorArrowRight: {
            QColor fg = !enabled ? pal.text_disabled
                                 : (widgetHasPrimaryChrome(widget)
                                        ? pal.primary_fg
                                        : ((hovered || sunken) ? pal.text_primary
                                                               : pal.text_secondary));
            int dir = 0;
            if (element == PE_IndicatorArrowUp) dir = 1;
            else if (element == PE_IndicatorArrowLeft) dir = 2;
            else if (element == PE_IndicatorArrowRight) dir = 3;
            drawChevronPath(*painter, QRectF(option->rect), fg, dir, 1.5, 9.0);
            return;
        }

        case PE_IndicatorSpinUp:
        case PE_IndicatorSpinDown: {
            const QColor fg = !enabled ? pal.text_disabled
                                       : ((hovered || sunken) ? pal.text_primary
                                                              : pal.text_secondary);
            drawChevronPath(*painter, QRectF(option->rect), fg,
                            element == PE_IndicatorSpinUp ? 1 : 0, 1.4, 7.2);
            return;
        }

        case PE_IndicatorHeaderArrow: {
            const auto* hdrOpt = qstyleoption_cast<const QStyleOptionHeader*>(option);
            const bool isUp = hdrOpt && (hdrOpt->sortIndicator == QStyleOptionHeader::SortUp);
            drawChevronPath(*painter, QRectF(option->rect),
                            enabled ? pal.accent : pal.text_disabled, isUp ? 1 : 0, 1.5, 8.0);
            return;
        }

        case PE_IndicatorMenuCheckMark: {
            const QRectF raw(option->rect);
            const qreal side = std::min({14.0, raw.width(), raw.height()});
            const QRectF r(raw.center().x() - side * 0.5, raw.center().y() - side * 0.5, side, side);
            QPainterPath check;
            check.moveTo(r.left() + r.width() * 0.18, r.top() + r.height() * 0.52);
            check.lineTo(r.left() + r.width() * 0.42, r.top() + r.height() * 0.76);
            check.lineTo(r.left() + r.width() * 0.84, r.top() + r.height() * 0.24);
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(QPen(enabled ? pal.accent : pal.text_disabled, 1.75, Qt::SolidLine,
                                 Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(check);
            painter->restore();
            return;
        }

        default:
            break;
    }

    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

QRect AurryCraftStyle::subControlRect(ComplexControl cc, const QStyleOptionComplex* opt,
                                      SubControl sc, const QWidget* widget) const {
    if (cc == CC_ComboBox) {
        const QRect r = opt->rect;
        constexpr int kArrowW = 24;
        switch (sc) {
            case SC_ComboBoxFrame:
                return r;
            case SC_ComboBoxArrow:
                return QRect(r.right() - kArrowW + 1, r.top() + 1, kArrowW - 2,
                             std::max(1, r.height() - 2));
            case SC_ComboBoxEditField:
                return QRect(r.left() + 8, r.top() + 2,
                             std::max(1, r.width() - kArrowW - 8),
                             std::max(1, r.height() - 4));
            default:
                break;
        }
    } else if (cc == CC_SpinBox) {
        const QRect r = opt->rect;
        constexpr int kBtnW = 20;
        const int halfH = std::max(1, (r.height() - 2) / 2);
        const int btnX = r.right() - kBtnW;
        switch (sc) {
            case SC_SpinBoxFrame:
                return r;
            case SC_SpinBoxUp:
                return QRect(btnX, r.top() + 1, kBtnW - 1, halfH);
            case SC_SpinBoxDown:
                return QRect(btnX, r.top() + 1 + halfH, kBtnW - 1,
                             std::max(1, r.height() - 2 - halfH));
            case SC_SpinBoxEditField:
                return QRect(r.left() + 8, r.top() + 2,
                             std::max(1, r.width() - kBtnW - 10),
                             std::max(1, r.height() - 4));
            default:
                break;
        }
    }
    return QProxyStyle::subControlRect(cc, opt, sc, widget);
}

QSize AurryCraftStyle::sizeFromContents(ContentsType type, const QStyleOption* option,
                                        const QSize& contentsSize,
                                        const QWidget* widget) const {
    QSize sz = QProxyStyle::sizeFromContents(type, option, contentsSize, widget);
    if (type == CT_ComboBox) {
        sz.setHeight(std::max(28, sz.height()));
        sz.setWidth(std::max(sz.width(), contentsSize.width() + 34));
    } else if (type == CT_SpinBox) {
        sz.setHeight(std::max(28, sz.height()));
        sz.setWidth(std::max(sz.width(), contentsSize.width() + 32));
    }
    return sz;
}

void AurryCraftStyle::drawComplexControl(ComplexControl control,
                                         const QStyleOptionComplex* option,
                                         QPainter* painter, const QWidget* widget) const {
    if (!option || !painter) {
        QProxyStyle::drawComplexControl(control, option, painter, widget);
        return;
    }

    const auto& tm = ThemeManager::instance();
    const auto& pal = tm.palette();
    const bool enabled = (option->state & QStyle::State_Enabled) != 0;
    const bool hovered = (option->state & QStyle::State_MouseOver) != 0;
    const bool focused = (option->state & QStyle::State_HasFocus) != 0;

    if (control == CC_ComboBox) {
        const auto* cbOpt = qstyleoption_cast<const QStyleOptionComboBox*>(option);
        const bool popupOpen = (option->state & QStyle::State_On) != 0 ||
                               (option->state & QStyle::State_Sunken) != 0;
        const QRectF frameRect = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const QColor bg = enabled ? pal.bg_surface : pal.bg_subtle;
        const QColor rim = !enabled ? pal.border_hairline
                                    : ((focused || popupOpen) ? pal.accent
                                                              : (hovered ? pal.border_strong
                                                                         : pal.border_control));

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (enabled && (focused || popupOpen)) {
            QColor halo = pal.accent;
            halo.setAlpha(41); // 16% optical focus ring
            painter->setPen(QPen(halo, 3.0));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(frameRect.adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);
        }
        painter->setPen(QPen(rim, 1.0));
        painter->setBrush(bg);
        painter->drawRoundedRect(frameRect, 7.0, 7.0);

        const QRect arrowRect = subControlRect(CC_ComboBox, option, SC_ComboBoxArrow, widget);
        if (enabled && ((option->activeSubControls & SC_ComboBoxArrow) || popupOpen) && hovered) {
            const QRectF hr = QRectF(arrowRect).adjusted(2.0, 2.0, -2.0, -2.0);
            painter->setPen(Qt::NoPen);
            painter->setBrush(popupOpen ? pal.bg_pressed : pal.bg_hover);
            painter->drawRoundedRect(hr, 4.0, 4.0);
        }

        const QColor arrowCol =
            !enabled ? pal.text_disabled
                     : ((hovered || popupOpen) ? pal.text_primary : pal.text_secondary);
        drawChevronPath(*painter, QRectF(arrowRect), arrowCol, 0, 1.5, 8.6);
        painter->restore();

        (void)cbOpt;
        return;
    }

    if (control == CC_SpinBox) {
        const auto* sbOpt = qstyleoption_cast<const QStyleOptionSpinBox*>(option);
        const QRectF frameRect = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const QColor bg = enabled ? pal.bg_surface : pal.bg_subtle;
        const QColor rim = !enabled ? pal.border_hairline
                                    : (focused ? pal.accent
                                               : (hovered ? pal.border_strong
                                                          : pal.border_control));

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        if (enabled && focused) {
            QColor halo = pal.accent;
            halo.setAlpha(41); // 16% optical focus ring
            painter->setPen(QPen(halo, 3.0));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(frameRect.adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);
        }
        painter->setPen(QPen(rim, 1.0));
        painter->setBrush(bg);
        painter->drawRoundedRect(frameRect, 7.0, 7.0);

        const QRect upRect = subControlRect(CC_SpinBox, option, SC_SpinBoxUp, widget);
        const QRect dnRect = subControlRect(CC_SpinBox, option, SC_SpinBoxDown, widget);

        // Quiet 1px vertical hairline separating edit field from stepper column
        painter->setPen(QPen(pal.border_hairline, 1.0));
        painter->drawLine(QPointF(upRect.left() - 0.5, frameRect.top() + 3.0),
                          QPointF(upRect.left() - 0.5, frameRect.bottom() - 3.0));

        const bool upEnabled =
            enabled && (!sbOpt || (sbOpt->stepEnabled & QAbstractSpinBox::StepUpEnabled));
        const bool dnEnabled =
            enabled && (!sbOpt || (sbOpt->stepEnabled & QAbstractSpinBox::StepDownEnabled));
        const bool upHover = hovered && (option->activeSubControls & SC_SpinBoxUp);
        const bool dnHover = hovered && (option->activeSubControls & SC_SpinBoxDown);
        const bool sunken = (option->state & QStyle::State_Sunken) != 0;

        if (upEnabled && upHover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(sunken ? pal.bg_pressed : pal.bg_hover);
            painter->drawRoundedRect(QRectF(upRect).adjusted(1.5, 1.0, -1.5, -0.5), 3.0, 3.0);
        }
        if (dnEnabled && dnHover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(sunken ? pal.bg_pressed : pal.bg_hover);
            painter->drawRoundedRect(QRectF(dnRect).adjusted(1.5, 0.5, -1.5, -1.0), 3.0, 3.0);
        }

        drawChevronPath(*painter, QRectF(upRect).translated(0.0, 0.5),
                        !upEnabled ? pal.text_disabled
                                   : (upHover ? pal.text_primary : pal.text_secondary),
                        1, 1.35, 6.8);
        drawChevronPath(*painter, QRectF(dnRect).translated(0.0, -0.5),
                        !dnEnabled ? pal.text_disabled
                                   : (dnHover ? pal.text_primary : pal.text_secondary),
                        0, 1.35, 6.8);

        painter->restore();
        return;
    }

    QProxyStyle::drawComplexControl(control, option, painter, widget);
}

// ============================================================================
// ThemeManager — Kogei & Swiss Folio (纸墨工造 · 瑞士精工)
// ============================================================================

ThemeManager& ThemeManager::instance() {
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent) {
    (void)initializeEmbeddedResources();
    QPixmapCache::setCacheLimit(16384); // 16 MB HiDPI vector icon & brand-mark cache budget
    ensureCraftStyleInstalled(qApp);
}

void ThemeManager::ensureCraftStyleInstalled(QApplication* app) {
    (void)initializeEmbeddedResources();
    if (!app) return;
    if (styledApp_ == app && !craftStyle_.isNull()) {
        return;
    }
    auto* craft = new AurryCraftStyle();
    app->setStyle(craft);
    craftStyle_ = craft;
    styledApp_ = app;
    app->setFont(uiFont(13));
}

void ThemeManager::applyToApplication(QApplication* app) {
    if (!app) {
        app = qobject_cast<QApplication*>(QCoreApplication::instance());
    }
    ensureCraftStyleInstalled(app);
    if (!app) return;

    const auto& p = palette();
    QPalette appPal;
    appPal.setColor(QPalette::Window, p.bg_canvas);
    appPal.setColor(QPalette::WindowText, p.text_primary);
    appPal.setColor(QPalette::Base, p.bg_surface);
    appPal.setColor(QPalette::AlternateBase, p.bg_surface);
    appPal.setColor(QPalette::ToolTipBase, p.bg_popover);
    appPal.setColor(QPalette::ToolTipText, p.text_primary);
    appPal.setColor(QPalette::Text, p.text_primary);
    appPal.setColor(QPalette::Button, p.bg_surface);
    appPal.setColor(QPalette::ButtonText, p.text_primary);
    appPal.setColor(QPalette::Highlight, p.bg_selection);
    appPal.setColor(QPalette::HighlightedText, p.text_primary);
    appPal.setColor(QPalette::PlaceholderText, p.text_muted);
    appPal.setColor(QPalette::Disabled, QPalette::Text, p.text_disabled);
    appPal.setColor(QPalette::Disabled, QPalette::ButtonText, p.text_disabled);
    app->setPalette(appPal);
    app->setFont(uiFont(13));
    app->setStyleSheet(buildStylesheet());
}

const ThemePalette& ThemeManager::palette() const noexcept {
    // Immutable Financial Times Origami O3 Core Light palette
    // Verified WCAG 2.1 AA >= 4.78:1 minimum active text contrast floor (o3-black-60 on o3-wheat)
    static const ThemePalette kO3Palette{
        .bg_canvas = o3::toColor(o3::kPaper),
        .bg_surface = o3::toColor(o3::kWhite),
        .bg_subtle = o3::toColor(o3::kPaper),
        .bg_hover = o3::toColor(o3::kBlack5),
        .bg_selection = o3::toColor(o3::kSky),
        .border_hairline = o3::toColor(o3::kBlack20),
        .border_strong = o3::toColor(o3::kBlack30),
        .text_primary = o3::toColor(o3::kBlack80),
        .text_secondary = o3::toColor(o3::kBlack70),
        .text_muted = o3::toColor(o3::kBlack60),
        .accent = o3::toColor(o3::kTeal),
        .accent_hover = o3::toColor(o3::kTeal40),
        .accent_subtle = o3::toColor(o3::kTeal100),
        .semantic_added = o3::toColor(o3::kJade40),
        .semantic_added_bg = o3::toColor(o3::kJade100),
        .semantic_changed = o3::toColor(o3::kMandarin40),
        .semantic_changed_bg = o3::toColor(o3::kMandarin100),
        .semantic_removed = o3::toColor(o3::kClaret),
        .semantic_removed_bg = o3::toColor(o3::kClaret100),
        .sparkline_bar = o3::toColor(o3::kBlack60),
        .sparkline_bar_hover = o3::toColor(o3::kTeal),
        .null_bar = o3::toColor(o3::kMandarin),
        .bg_chrome = o3::toColor(o3::kPaper),
        .bg_recessed = o3::toColor(o3::kWheat),
        .bg_elevated = o3::toColor(o3::kWhite),
        .bg_popover = o3::toColor(o3::kWhite),
        .bg_pressed = o3::toColor(o3::kBlack10),
        .border_control = o3::toColor(o3::kBlack20),
        .grid_line = o3::toColor(o3::kBlack10),
        .specular_top = o3::toColor(o3::kSpecularTop),
        .text_faint = o3::toColor(o3::kBlack60),
        .text_disabled = o3::toColor(o3::kBlack60),
        .primary_bg = o3::toColor(o3::kSlate),
        .primary_hover = o3::toColor(o3::kBlack90),
        .primary_fg = o3::toColor(o3::kWhite),
        .chart_series = {
            o3::toColor(o3::kTeal),     // 0: Origami Teal
            o3::toColor(o3::kOxford),   // 1: Origami Oxford
            o3::toColor(o3::kMandarin), // 2: Origami Mandarin (non-text chart fill/bar)
            o3::toColor(o3::kClaret),   // 3: Origami Claret
            o3::toColor(o3::kVelvet),   // 4: Origami Velvet
            o3::toColor(o3::kJade),     // 5: Origami Jade (non-text chart fill/bar)
        },
        .border_accent = o3::toColor(o3::kTealFocusRing),
        .primary_top = o3::toColor(o3::kSlate),
        .primary_bottom = o3::toColor(o3::kBlack90),
        .primary_border = o3::toColor(o3::kBlack90),
        .primary_shadow = o3::toColor(o3::kTransparent),
        .control_top = o3::toColor(o3::kWhite),
        .control_bottom = o3::toColor(o3::kPaper),
        .ambient_glow = o3::toColor(o3::kTransparent),
        .shadow_color = o3::toColor(o3::kBlack90),
        .chart_ramp = {
            o3::toColor(o3::kTeal),     // Rank #1 Origami Teal Focus
            o3::toColor(o3::kOxford),
            o3::toColor(o3::kOxford50),
            o3::toColor(o3::kBlack30),
            o3::toColor(o3::kBlack20),
        },
        .data_bar_neutral = o3::toColor(o3::kBlack20),
        .sql_function = o3::toColor(o3::kVelvet),
        .danger_hover = o3::toColor(o3::kClaret100),
        .danger_primary_bg = o3::toColor(o3::kClaret),
        .danger_primary_hover = o3::toColor(o3::kClaret40),
        .danger_primary_border = o3::toColor(o3::kClaret40),
        .danger_primary_fg = o3::toColor(o3::kWhite),
        .scrollbar_thumb = o3::toColor(o3::kScrollHandle),
        .scrollbar_thumb_hover = o3::toColor(o3::kScrollHandleHover),
        .indicator_mark = o3::toColor(o3::kWhite),
        .toggle_thumb = o3::toColor(o3::kWhite),
        .brand_bg_top = o3::toColor(o3::kSlate),
        .brand_bg_bottom = o3::toColor(o3::kBlack90),
        .brand_border = o3::toColor(o3::kBlack90),
        .brand_chamfer = o3::toColor(o3::kBrandChamfer),
        .brand_glyph = o3::toColor(o3::kWhite),
        .brand_accent = o3::toColor(o3::kTeal),
        .profile_bar_steps = {
            o3::toColor(o3::kBlack70),
            o3::toColor(o3::kBlack60),
            o3::toColor(o3::kBlack30),
            o3::toColor(o3::kBlack20),
        },
        .search_match_active = o3::toColor(o3::kSearchMatchActive),
        .search_match_inactive = o3::toColor(o3::kSearchMatchInactive),
        .frozen_shadow_start = o3::toColor(o3::kFrozenShadowStart),
        .frozen_shadow_end = o3::toColor(o3::kTransparent),
        .scrim_overlay = o3::toColor(o3::kScrimOverlay),
        .chamfer_highlight = o3::toColor(o3::kSpecularTop),
        .segment_hover_wash = o3::toColor(o3::kSegmentHoverWash),
        .split_button_divider = o3::toColor(o3::kSplitButtonDivider),
    };
    return kO3Palette;
}

QString ThemeManager::formatQssColor(const QColor& color) {
    if (color.alpha() >= 255) {
        return color.name(QColor::HexRgb);
    }
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red())
        .arg(color.green())
        .arg(color.blue())
        .arg(QString::number(color.alphaF(), 'f', 2));
}

QString ThemeManager::buildStylesheet() const {
    const auto& p = palette();

    const QString dangerHover = p.danger_hover.name();
    const QString dangerPrimaryBg = p.danger_primary_bg.name();
    const QString dangerPrimaryHover = p.danger_primary_hover.name();
    const QString dangerPrimaryBorder = p.danger_primary_border.name();
    const QString dangerPrimaryFg = p.danger_primary_fg.name();
    const QString scrollHandle = formatQssColor(p.scrollbar_thumb);
    const QString scrollHandleHover = formatQssColor(p.scrollbar_thumb_hover);

    QString qss;
    qss.reserve(12288);

    qss += QStringLiteral(R"(
/* ==================== Aurry v5 Design System (Alabaster-Zinc & Obsidian Ink + Cobalt-Iris) ==================== */
QMainWindow, QDialog {
    background-color: %BG_CANVAS%;
    color: %TEXT_PRIMARY%;
}
QLabel {
    background: transparent;
    color: %TEXT_PRIMARY%;
}
QLabel[secondary="true"] {
    color: %TEXT_SECONDARY%;
    font-size: 12px;
}
QLabel[muted="true"] {
    color: %TEXT_MUTED%;
    font-size: 12px;
}
QLabel[kbd="true"] {
    background-color: %BG_RECESSED%;
    color: %TEXT_MUTED%;
    border: 1px solid %BORDER_HAIRLINE%;
    border-radius: 4px;
    padding: 1px 5px;
    font-family: "JetBrains Mono", "IBM Plex Sans SC", "Inter";
    font-size: 11px;
    font-weight: 500;
}

/* ==================== ToolBar & MenuBar ==================== */
QToolBar {
    background-color: %BG_CHROME%;
    border: none;
    spacing: 4px;
    padding: 4px 10px;
}
QToolBar::separator {
    background-color: %BORDER_HAIRLINE%;
    width: 1px;
    margin: 5px 6px;
}
QToolButton {
    background-color: transparent;
    color: %TEXT_SECONDARY%;
    border: 1px solid transparent;
    border-radius: 7px;
    padding: 4px 8px;
}
QToolButton:hover {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QToolButton:pressed {
    background-color: %BG_PRESSED%;
}
QToolButton:checked {
    background-color: %BG_ELEVATED%;
    color: %TEXT_PRIMARY%;
    border-color: %BORDER_HAIRLINE%;
}
QMenuBar {
    background-color: %BG_CHROME%;
    color: %TEXT_PRIMARY%;
    border: none;
}
QMenuBar::item {
    padding: 5px 10px;
    background: transparent;
}
QMenuBar::item:selected {
    background-color: %BG_HOVER%;
    border-radius: 6px;
}

/* ==================== Context & Dropdown Menus (10px Concentric Floating Surface) ==================== */
QMenu {
    background-color: %BG_POPOVER%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 10px;
    padding: 4px;
}
QMenu::item {
    padding: 6px 24px 6px 12px;
    border-radius: 6px;
    margin: 1px 0px;
    font-size: 13px;
}
QMenu::item:selected {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QMenu::item:disabled {
    color: %TEXT_DISABLED%;
}
QMenu::separator {
    height: 1px;
    background-color: %BORDER_HAIRLINE%;
    margin: 4px 8px;
}

/* ==================== Fallback QTabWidget (Zero-Colored-Stripe Elevated Tonal Pill) ==================== */
QTabWidget::pane {
    border: none;
    border-top: 1px solid %BORDER_HAIRLINE%;
    background-color: %BG_SURFACE%;
    top: -1px;
}
QTabBar {
    background: transparent;
}
QTabBar::tab {
    background-color: transparent;
    color: %TEXT_SECONDARY%;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 4px 10px;
    margin: 4px 2px;
    font-size: 13px;
    font-weight: 500;
}
QTabBar::tab:hover {
    color: %TEXT_PRIMARY%;
    background-color: %BG_HOVER%;
}
QTabBar::tab:selected {
    color: %TEXT_PRIMARY%;
    background-color: %BG_ELEVATED%;
    border: 1px solid %BORDER_HAIRLINE%;
    font-weight: 600;
}

/* ==================== TreeView & ListView (Zero-Box Flat Surface) ==================== */
QTreeView, QListView {
    background-color: transparent;
    color: %TEXT_PRIMARY%;
    border: none;
    outline: none;
    padding: 2px;
}
QTreeView::item, QListView::item {
    padding: 4px 8px;
    border-radius: 6px;
    min-height: 24px;
}
QTreeView::item:hover, QListView::item:hover {
    background-color: %BG_HOVER%;
}
QTreeView::item:selected, QListView::item:selected {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QTreeView::branch {
    background: transparent;
}

/* ==================== TableView & HeaderView (Crisp Porcelain / Obsidian Data Canvas) ==================== */
QTableView {
    background-color: %BG_SURFACE%;
    alternate-background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    gridline-color: %GRID_LINE%;
    border: none;
    selection-background-color: %BG_SELECTION%;
    selection-color: %TEXT_PRIMARY%;
    outline: none;
}
QTableView::item {
    padding: 0px 10px;
}
QTableView QTableCornerButton::section {
    background-color: %BG_SUBTLE%;
    border: none;
    border-right: 1px solid %BORDER_HAIRLINE%;
    border-bottom: 1px solid %BORDER_HAIRLINE%;
}
QHeaderView {
    background-color: %BG_SUBTLE%;
    border: none;
}
QHeaderView::section {
    background-color: %BG_SUBTLE%;
    color: %TEXT_SECONDARY%;
    border: none;
    border-right: 1px solid %BORDER_HAIRLINE%;
    border-bottom: 1px solid %BORDER_HAIRLINE%;
    padding: 4px 10px;
    font-size: 13px;
    font-weight: 600;
}
QHeaderView::section:hover {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QHeaderView::section:vertical {
    background-color: %BG_SURFACE%;
    padding: 0px 8px 0px 4px;
    font-family: "JetBrains Mono", "IBM Plex Sans SC", "Inter";
    font-size: 11px;
    color: %TEXT_MUTED%;
    border: none;
    border-right: 1px solid %BORDER_HAIRLINE%;
    border-bottom: 1px solid %GRID_LINE%;
}
QAbstractScrollArea::corner {
    background: transparent;
    border: none;
}

/* ==================== Splitters (1px Neutral Plane Seam — Zero Colored Hover Stripe) ==================== */
QSplitter::handle {
    background-color: %BORDER_HAIRLINE%;
}
QSplitter::handle:horizontal {
    width: 1px;
}
QSplitter::handle:vertical {
    height: 1px;
}
QSplitter::handle:hover {
    background-color: %BORDER_STRONG%;
}

/* ==================== Buttons (Achromatic Obsidian / Ceramic Primary · Matte Hardware Secondary) ==================== */
QPushButton {
    background-color: transparent;
    color: %TEXT_PRIMARY%;
    border: 1px solid transparent;
    border-radius: 7px;
    padding: 4px 10px;
    font-size: 13px;
    font-weight: 500;
    min-height: 18px;
}
QPushButton:hover {
    background-color: %BG_HOVER%;
}
QPushButton:pressed {
    background-color: %BG_PRESSED%;
}
QPushButton:disabled {
    color: %TEXT_DISABLED%;
    background-color: transparent;
}
QPushButton:checked {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QPushButton[variant="outline"], QPushButton[variant="secondary"] {
    background-color: qlineargradient(x1:0, y1:0, x2:0, y2:1,
        stop:0 %CONTROL_TOP%, stop:1 %CONTROL_BOTTOM%);
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_CONTROL%;
}
QPushButton[variant="outline"]:hover, QPushButton[variant="secondary"]:hover {
    background-color: %BG_HOVER%;
    border-color: %BORDER_STRONG%;
}
QPushButton[variant="outline"]:pressed, QPushButton[variant="secondary"]:pressed {
    background-color: %BG_PRESSED%;
    border-color: %BORDER_STRONG%;
}
QPushButton[variant="outline"]:disabled, QPushButton[variant="secondary"]:disabled {
    background-color: %BG_SUBTLE%;
    border-color: %BORDER_HAIRLINE%;
    color: %TEXT_DISABLED%;
}
QPushButton[variant="primary"], QPushButton[variant="accent"], QPushButton[accent="true"] {
    background-color: qlineargradient(x1:0, y1:0, x2:0, y2:1,
        stop:0 %PRIMARY_TOP%, stop:1 %PRIMARY_BOTTOM%);
    color: %PRIMARY_FG%;
    border: 1px solid %PRIMARY_BORDER%;
    font-weight: 600;
    padding: 4px 13px;
}
QPushButton[variant="primary"]:hover, QPushButton[variant="accent"]:hover, QPushButton[accent="true"]:hover {
    background-color: %PRIMARY_HOVER%;
    border-color: %PRIMARY_BORDER%;
}
QPushButton[variant="primary"]:pressed, QPushButton[variant="accent"]:pressed, QPushButton[accent="true"]:pressed {
    background-color: %PRIMARY_BOTTOM%;
    border-color: %PRIMARY_BORDER%;
}
QPushButton[variant="primary"]:disabled, QPushButton[variant="accent"]:disabled, QPushButton[accent="true"]:disabled {
    background-color: %BG_RECESSED%;
    border-color: %BORDER_HAIRLINE%;
    color: %TEXT_DISABLED%;
}
QPushButton[variant="ghost"] {
    background-color: transparent;
    color: %TEXT_SECONDARY%;
    border: 1px solid transparent;
    padding: 4px 8px;
}
QPushButton[variant="ghost"]:hover {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QPushButton[variant="ghost"]:pressed {
    background-color: %BG_PRESSED%;
}
QPushButton[variant="ghost"]:checked {
    background-color: %BG_ELEVATED%;
    color: %TEXT_PRIMARY%;
    border-color: %BORDER_HAIRLINE%;
}
QPushButton[variant="danger"] {
    background-color: %SEMANTIC_REMOVED_BG%;
    color: %SEMANTIC_REMOVED%;
    border: 1px solid %SEMANTIC_REMOVED%;
}
QPushButton[variant="danger"]:hover {
    background-color: %DANGER_HOVER%;
}
QPushButton[variant="danger-primary"] {
    background-color: %DANGER_PRIMARY_BG%;
    color: %DANGER_PRIMARY_FG%;
    border: 1px solid %DANGER_PRIMARY_BORDER%;
    font-weight: 600;
    padding: 4px 13px;
}
QPushButton[variant="danger-primary"]:hover {
    background-color: %DANGER_PRIMARY_HOVER%;
    border-color: %DANGER_PRIMARY_BORDER%;
}
QPushButton[variant="danger-primary"]:pressed {
    background-color: %DANGER_PRIMARY_BORDER%;
    border-color: %DANGER_PRIMARY_BORDER%;
}
QPushButton[variant="danger-primary"]:disabled {
    background-color: %BG_RECESSED%;
    border-color: %BORDER_HAIRLINE%;
    color: %TEXT_DISABLED%;
}

/* ==================== Unified 28px Inputs & Editors (7px Concentric · AurryCraftStyle Optical Focus) ==================== */
QLineEdit {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_CONTROL%;
    border-radius: 7px;
    padding: 3px 8px;
    min-height: 20px;
    font-size: 13px;
}
QSpinBox, QDoubleSpinBox, QComboBox {
    color: %TEXT_PRIMARY%;
    font-size: 13px;
}
QSpinBox QLineEdit, QDoubleSpinBox QLineEdit, QComboBox QLineEdit {
    background: transparent;
    border: none;
    border-radius: 0px;
    padding: 0px;
    min-height: 0px;
}
QPlainTextEdit, QTextEdit {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_CONTROL%;
    border-radius: 7px;
    padding: 4px 8px;
}
QLineEdit:hover {
    border-color: %BORDER_STRONG%;
}
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus {
    border: 1px solid %ACCENT%;
}
QLineEdit:disabled, QPlainTextEdit:disabled, QTextEdit:disabled {
    background-color: %BG_SUBTLE%;
    color: %TEXT_DISABLED%;
    border-color: %BORDER_HAIRLINE%;
}
QComboBoxPrivateContainer {
    background: transparent;
    border: none;
}
QComboBox QAbstractItemView, QComboBox QListView {
    background-color: %BG_POPOVER%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 10px;
    selection-background-color: %BG_HOVER%;
    selection-color: %TEXT_PRIMARY%;
    outline: none;
    padding: 4px;
}

/* ==================== CheckBox & RadioButton (Indicators painted in-memory by AurryCraftStyle) ==================== */
QCheckBox, QRadioButton {
    spacing: 7px;
    background: transparent;
    color: %TEXT_PRIMARY%;
    font-size: 13px;
}
QCheckBox:disabled, QRadioButton:disabled {
    color: %TEXT_DISABLED%;
}

/* ==================== 6px Floating Overlay ScrollBars ==================== */
QScrollBar:vertical {
    background: transparent;
    width: 6px;
    margin: 3px 1px 3px 1px;
}
QScrollBar::handle:vertical {
    background-color: %SCROLL_HANDLE%;
    border-radius: 3px;
    min-height: 28px;
}
QScrollBar::handle:vertical:hover {
    background-color: %SCROLL_HANDLE_HOVER%;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: transparent;
    height: 0px;
}
QScrollBar:horizontal {
    background: transparent;
    height: 6px;
    margin: 1px 3px 1px 3px;
}
QScrollBar::handle:horizontal {
    background-color: %SCROLL_HANDLE%;
    border-radius: 3px;
    min-width: 28px;
}
QScrollBar::handle:horizontal:hover {
    background-color: %SCROLL_HANDLE_HOVER%;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal,
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background: transparent;
    width: 0px;
}

/* ==================== StatusBar (Seamless), ProgressBar, ToolTip, Borderless Section GroupBox ==================== */
QStatusBar {
    background-color: %BG_CHROME%;
    color: %TEXT_SECONDARY%;
    border: none;
    min-height: 26px;
    font-size: 12px;
}
QStatusBar::item {
    border: none;
}
QProgressBar {
    background-color: %BG_RECESSED%;
    border: none;
    border-radius: 3px;
    text-align: center;
    color: %TEXT_SECONDARY%;
    font-size: 12px;
    min-height: 5px;
    max-height: 12px;
}
QProgressBar::chunk {
    background-color: %ACCENT%;
    border-radius: 3px;
}
QToolTip {
    background-color: %BG_POPOVER%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 8px;
    padding: 6px 10px;
    font-size: 12px;
}
QGroupBox {
    background: transparent;
    border: none;
    margin-top: 16px;
    padding: 6px 0px 0px 0px;
    font-size: 13px;
    font-weight: 600;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 0px;
    padding: 0px 2px;
    color: %TEXT_SECONDARY%;
}
QScrollArea {
    background: transparent;
    border: none;
}
)");

    qss.replace(QStringLiteral("%BG_CANVAS%"), p.bg_canvas.name());
    qss.replace(QStringLiteral("%BG_CHROME%"), p.bg_chrome.name());
    qss.replace(QStringLiteral("%BG_RECESSED%"), p.bg_recessed.name());
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BG_SUBTLE%"), p.bg_subtle.name());
    qss.replace(QStringLiteral("%BG_ELEVATED%"), p.bg_elevated.name());
    qss.replace(QStringLiteral("%BG_POPOVER%"), p.bg_popover.name());
    qss.replace(QStringLiteral("%BG_HOVER%"), p.bg_hover.name());
    qss.replace(QStringLiteral("%BG_PRESSED%"), p.bg_pressed.name());
    qss.replace(QStringLiteral("%BG_SELECTION%"), p.bg_selection.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%BORDER_CONTROL%"), p.border_control.name());
    qss.replace(QStringLiteral("%BORDER_STRONG%"), p.border_strong.name());
    qss.replace(QStringLiteral("%GRID_LINE%"), p.grid_line.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_SECONDARY%"), p.text_secondary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%TEXT_FAINT%"), p.text_faint.name());
    qss.replace(QStringLiteral("%TEXT_DISABLED%"), p.text_disabled.name());
    qss.replace(QStringLiteral("%ACCENT%"), p.accent.name());
    qss.replace(QStringLiteral("%ACCENT_HOVER%"), p.accent_hover.name());
    qss.replace(QStringLiteral("%ACCENT_SUBTLE%"), p.accent_subtle.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED%"), p.semantic_removed.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED_BG%"), p.semantic_removed_bg.name());
    qss.replace(QStringLiteral("%PRIMARY_TOP%"), p.primary_top.name());
    qss.replace(QStringLiteral("%PRIMARY_BOTTOM%"), p.primary_bottom.name());
    qss.replace(QStringLiteral("%PRIMARY_BORDER%"), p.primary_border.name());
    qss.replace(QStringLiteral("%PRIMARY_HOVER%"), p.primary_hover.name());
    qss.replace(QStringLiteral("%PRIMARY_FG%"), p.primary_fg.name());
    qss.replace(QStringLiteral("%CONTROL_TOP%"), p.control_top.name());
    qss.replace(QStringLiteral("%CONTROL_BOTTOM%"), p.control_bottom.name());
    qss.replace(QStringLiteral("%DANGER_HOVER%"), dangerHover);
    qss.replace(QStringLiteral("%DANGER_PRIMARY_BG%"), dangerPrimaryBg);
    qss.replace(QStringLiteral("%DANGER_PRIMARY_HOVER%"), dangerPrimaryHover);
    qss.replace(QStringLiteral("%DANGER_PRIMARY_BORDER%"), dangerPrimaryBorder);
    qss.replace(QStringLiteral("%DANGER_PRIMARY_FG%"), dangerPrimaryFg);
    qss.replace(QStringLiteral("%SCROLL_HANDLE%"), scrollHandle);
    qss.replace(QStringLiteral("%SCROLL_HANDLE_HOVER%"), scrollHandleHover);

    return qss;
}

void ThemeManager::ensureFontFamiliesInitialized() const {
    if (fontFamiliesReady_) return;
    const auto& emb = initializeEmbeddedResources();

    QStringList uiFams;
    if (!emb.ui_latin.isEmpty()) uiFams.append(emb.ui_latin);
    if (!emb.ui_cjk.isEmpty()) uiFams.append(emb.ui_cjk);
    if (!emb.mono.isEmpty()) uiFams.append(emb.mono);
    if (uiFams.isEmpty()) {
        uiFams << QStringLiteral("Inter") << QStringLiteral("IBM Plex Sans SC")
               << QStringLiteral("JetBrains Mono");
    }
    uiFams.removeDuplicates();
    cachedUiFamilies_ = std::move(uiFams);

    QStringList monoFams;
    if (!emb.mono.isEmpty()) monoFams.append(emb.mono);
    if (!emb.ui_cjk.isEmpty()) monoFams.append(emb.ui_cjk);
    if (!emb.ui_latin.isEmpty()) monoFams.append(emb.ui_latin);
    if (monoFams.isEmpty()) {
        monoFams << QStringLiteral("JetBrains Mono") << QStringLiteral("IBM Plex Sans SC")
                 << QStringLiteral("Inter");
    }
    monoFams.removeDuplicates();
    cachedMonoFamilies_ = std::move(monoFams);
    fontFamiliesReady_ = true;
}

QFont ThemeManager::uiFont(int pixelSize, bool bold) const {
    return uiFont(pixelSize, bold ? QFont::DemiBold : QFont::Normal);
}

QFont ThemeManager::uiFont(int pixelSize, QFont::Weight weight) const {
    ensureFontFamiliesInitialized();
    const int clampedPx = std::max(12, pixelSize);
    const uint64_t key =
        (uint64_t{0} << 48) | (static_cast<uint64_t>(clampedPx) << 16) | static_cast<uint64_t>(weight);
    if (auto it = fontCache_.find(key); it != fontCache_.end()) {
        return it->second;
    }

    QFont f;
    f.setFamilies(cachedUiFamilies_);
    f.setStyleHint(QFont::SansSerif);
    f.setStyleStrategy(QFont::PreferAntialias);
    f.setHintingPreference(QFont::PreferVerticalHinting);
    // Strict >= 12px floor for Chinese UI legibility (pure-Latin micro-tags use monoFont(11)).
    f.setPixelSize(clampedPx);
    f.setWeight(weight);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    // Inter OpenType features: zero-jitter tabular digits (tnum) + distinct hooked lowercase l (cv05).
    f.setFeature(QFont::Tag("tnum"), 1);
    f.setFeature(QFont::Tag("cv05"), 1);
#endif
    fontCache_.emplace(key, f);
    return f;
}

QFont ThemeManager::displayFont(int pixelSize) const {
    ensureFontFamiliesInitialized();
    const int clampedPx = std::max(15, pixelSize);
    const uint64_t key = (uint64_t{1} << 48) | (static_cast<uint64_t>(clampedPx) << 16);
    if (auto it = fontCache_.find(key); it != fontCache_.end()) {
        return it->second;
    }
    QFont f = uiFont(clampedPx, QFont::DemiBold);
    const qreal tracking = (clampedPx >= 24) ? -0.5 : ((clampedPx >= 18) ? -0.3 : -0.2);
    f.setLetterSpacing(QFont::AbsoluteSpacing, tracking);
    fontCache_.emplace(key, f);
    return f;
}

QFont ThemeManager::captionFont(int pixelSize, bool medium) const {
    return uiFont(std::max(12, pixelSize), medium ? QFont::Medium : QFont::Normal);
}

QFont ThemeManager::monoFont(double pixelSize, bool bold) const {
    ensureFontFamiliesInitialized();
    const int clampedPx = std::max(11, static_cast<int>(std::lround(pixelSize)));
    const uint64_t key =
        (uint64_t{2} << 48) | (static_cast<uint64_t>(clampedPx) << 16) | (bold ? 1ULL : 0ULL);
    if (auto it = fontCache_.find(key); it != fontCache_.end()) {
        return it->second;
    }

    QFont f;
    f.setFamilies(cachedMonoFamilies_);
    f.setStyleHint(QFont::Monospace);
    f.setStyleStrategy(QFont::PreferAntialias);
    f.setHintingPreference(QFont::PreferVerticalHinting);
    f.setFixedPitch(true);
    // >= 11px floor (11px reserved for pure-Latin/digit badges such as ⌘K, ESC, row indices).
    f.setPixelSize(clampedPx);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    // Keep SQL & tabular operators (>=, <=, !=, <>, --) 100% literal ASCII (disable coding ligatures).
    f.setFeature(QFont::Tag("calt"), 0);
#endif
    fontCache_.emplace(key, f);
    return f;
}

QFont ThemeManager::codeFont(int pixelSize, bool bold) const {
    return monoFont(static_cast<double>(std::max(12, pixelSize)), bold);
}

} // namespace aurry::ui
