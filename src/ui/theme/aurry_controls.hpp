#pragma once

#include "ui/theme/aurry_icons.hpp"

#include <QColor>
#include <QDialog>
#include <QIcon>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QRectF>
#include <QSplitter>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

class QChildEvent;
class QHideEvent;
class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QMouseEvent;
class QPainter;
class QPaintEvent;
class QPropertyAnimation;
class QPushButton;
class QResizeEvent;
class QShowEvent;

namespace aurry::ui {

// Heavy-stock floating sheet: calibrated neutral 5-pass shadow + matte bg_popover + 1px border_strong
// + whisper chamfer specular_top (default 12.0px concentric floating radius).
// radialTopGlow is strictly forced OFF (Anti-AI-Slop Veto Law).
void paintFloatingSheet(QPainter& p, const QRectF& cardRect, qreal radius = 12.0,
                        bool drawBorder = true, bool radialTopGlow = false);

// Subtle matte overhead physical surface falloff (2% light falloff, zero candy gloss / neon glow)
void paintSculptedSurface(QPainter& p, const QRectF& rect, qreal radius,
                          const QColor& topCol, const QColor& botCol,
                          const QColor& borderCol, const QColor& topSpecular,
                          bool drawShadow = false, const QColor& shadowCol = QColor());

// Calm 10px concentric architectural folio plane (bg_surface + 1px border_hairline + corner-mask overlay).
// Reserves (1, 1, 1, 1) contentsMargins for its 1px rim so internal children sit edge-to-edge with 0px notch.
// Supports subtle 1.5px top-seam async loading shimmer (>120ms execution only, zero static stripes).
class AurryWorkspaceCard : public QWidget {
    Q_OBJECT

public:
    explicit AurryWorkspaceCard(QWidget* parent = nullptr);

    void setCornerRadius(qreal radius);           // default 10.0px concentric folio
    void setAmbientGlowEnabled(bool enabled);     // API-compatible no-op (zero neon glow)
    void setLoadingShimmer(bool active);          // >120ms subtle 1.5px top-seam indeterminate shimmer
    // D12 deterministic real progress (0.0..1.0); <0.0 reverts to indeterminate shimmer when active
    void setLoadingProgress(qreal progress);
    [[nodiscard]] bool isLoadingShimmerActive() const noexcept { return shimmerActive_; }
    [[nodiscard]] qreal loadingProgress() const noexcept { return loadingProgress_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void childEvent(QChildEvent* event) override;

private:
    void syncFrameOverlay();

    qreal radius_ = 10.0;
    bool shimmerActive_ = false;
    qreal loadingProgress_ = -1.0;
    QWidget* frameOverlay_ = nullptr;
};

// 1px visual Swiss plane seam + 7px (±3px) invisible magnetic grab overlay (Hairline),
// or 6px quiet bg_chrome moat between Catalog & Folio (ChromeGutter).
// Hover/drag reveals ONLY a crisp 1.5px neutral border_strong guide line (zero colored stripe!).
class AurryHairlineSplitter : public QSplitter {
    Q_OBJECT

public:
    enum class SeamStyle : uint8_t {
        Hairline = 0,     // 1px border_hairline at rest, ±3px (7px) centered grab zone
        ChromeGutter = 1  // 6px bg_chrome moat at rest (Catalog <-> Folio)
    };

    explicit AurryHairlineSplitter(Qt::Orientation orientation,
                                   SeamStyle style = SeamStyle::Hairline,
                                   QWidget* parent = nullptr);
    ~AurryHairlineSplitter() override;

    void setSeamStyle(SeamStyle style);
    [[nodiscard]] SeamStyle seamStyle() const noexcept { return seamStyle_; }

protected:
    QSplitterHandle* createHandle() override;
    void childEvent(QChildEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void syncGrabOverlays();
    void registerOverlayChild(QWidget* overlay);
    void unregisterOverlayChild(QWidget* overlay);
    [[nodiscard]] bool isOverlayChild(const QObject* obj) const noexcept;

    friend class AurryHairlineSplitterHandle;
    friend class HairlineGrabOverlay;

    SeamStyle seamStyle_ = SeamStyle::Hairline;
    std::vector<QObject*> overlayChildren_;
    bool syncingOverlays_ = false;
};

// 52px typography-first floating sheet header (or 40px compact right-pane drawer header):
// bare 16px monochrome glyph (ZERO 34x34 tinted icon box!), 16px/14px SemiBold title,
// 12px muted subtitle (hidden in compact drawer mode), optional trailing widget,
// 28x28 Qt::NoFocus borderless close button, 1px bottom hairline rule, drag-to-move frameless QDialog.
class AurrySheetHeader : public QWidget {
    Q_OBJECT

public:
    AurrySheetHeader(IconId icon, const QString& title, const QString& subtitle = {},
                     QWidget* parent = nullptr);

    void setTitle(const QString& title);
    void setSubtitle(const QString& subtitle);
    void setIcon(IconId icon, const QColor& accentOverride = QColor());
    void setTrailingWidget(QWidget* widget);
    void setCompactDrawerMode(bool compact); // true = 40px Datum H1 lock; false = 52px modal default
    [[nodiscard]] bool isCompactDrawerMode() const noexcept { return compactDrawerMode_; }

signals:
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void applyTheme();

    IconId icon_ = IconId::Info;
    QColor accentOverride_;
    QHBoxLayout* layout_ = nullptr;
    QLabel* iconLabel_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* subtitleLabel_ = nullptr;
    QWidget* trailingWidget_ = nullptr;
    QPushButton* closeBtn_ = nullptr;
    bool compactDrawerMode_ = false;
    bool dragging_ = false;
    QPoint dragOffset_;
};

// 50px matte rag footer (bg_subtle + 1px top hairline), left telemetry + right Cancel & Prussian CTA
class AurrySheetFooter : public QWidget {
    Q_OBJECT

public:
    AurrySheetFooter(const QString& primaryLabel, const QString& cancelLabel = QStringLiteral("取消"),
                     QWidget* parent = nullptr);

    void setStatusText(const QString& text);
    void setLeadingWidget(QWidget* widget);
    [[nodiscard]] QPushButton* primaryButton() const noexcept { return primaryBtn_; }
    [[nodiscard]] QPushButton* cancelButton() const noexcept { return cancelBtn_; }
    [[nodiscard]] QLabel* statusLabel() const noexcept { return statusLabel_; }

signals:
    void acceptRequested();
    void cancelRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void applyTheme();

    QHBoxLayout* layout_ = nullptr;
    QWidget* leadingWidget_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QPushButton* primaryBtn_ = nullptr;
};

// Tactile milled-track segmented control (recessed groove + matte lifted thumb + 160ms animation)
class AurrySegmentedControl : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal thumbPos READ thumbPos WRITE setThumbPos)

public:
    struct Segment {
        QString label;
        std::optional<IconId> icon;
        QString tooltip;
    };

    explicit AurrySegmentedControl(QWidget* parent = nullptr);

    void setSegments(const std::vector<Segment>& segments);
    void setCurrentIndex(int index, bool animate = true);
    [[nodiscard]] int currentIndex() const noexcept { return currentIndex_; }
    void setCompact(bool compact); // false = 30px (TopBar), true = 26px (Chart/Diff)

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

signals:
    void currentIndexChanged(int index);
    void segmentClicked(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    [[nodiscard]] qreal thumbPos() const noexcept { return thumbPos_; }
    void setThumbPos(qreal pos);
    [[nodiscard]] int hitSegment(const QPointF& pos) const;
    [[nodiscard]] QRectF segmentRect(int idx) const;

    std::vector<Segment> segments_;
    int currentIndex_ = 0;
    int hoveredIndex_ = -1;
    bool compact_ = false;
    qreal thumbPos_ = 0.0;
    QPropertyAnimation* anim_ = nullptr;
};

// Sleek custom tab bar (Elevated Tonal Pill for Inspector/SQL bottom/Import — enum name `Underline`
// preserved for 100% API compatibility; DocumentChrome for SQL top)
class AurryTabBar : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal indicatorX READ indicatorX WRITE setIndicatorX)
    Q_PROPERTY(qreal indicatorW READ indicatorW WRITE setIndicatorW)

public:
    enum class Variant { Underline, DocumentChrome, Pill = Underline };

    struct TabItem {
        QString label;
        QString badgeText; // optional recessed IBM Plex Mono count pill (e.g. "3")
        bool closable = false;
    };

    explicit AurryTabBar(Variant variant = Variant::Underline, QWidget* parent = nullptr);

    void setTabs(const std::vector<TabItem>& tabs);
    int addTab(const QString& label, const QString& badge = {}, bool closable = false);
    void removeTab(int index);
    void setTabLabel(int index, const QString& label);
    void setTabBadge(int index, const QString& badge);
    void setCurrentIndex(int index, bool animate = true);
    [[nodiscard]] int currentIndex() const noexcept { return currentIndex_; }
    [[nodiscard]] int count() const noexcept { return static_cast<int>(tabs_.size()); }
    [[nodiscard]] QRectF tabRect(int index) const;
    void setShowAddButton(bool show); // DocumentChrome inline '+' immediately after last tab

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

signals:
    void currentChanged(int index);
    void tabCloseRequested(int index);
    void tabDoubleClicked(int index);
    void addTabRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct TabLayout {
        QRectF rect;
        QRectF closeRect;
    };

    [[nodiscard]] qreal indicatorX() const noexcept { return indicatorX_; }
    void setIndicatorX(qreal x);
    [[nodiscard]] qreal indicatorW() const noexcept { return indicatorW_; }
    void setIndicatorW(qreal w);

    void recomputeLayout() const;
    void syncIndicator(bool animate);

    Variant variant_ = Variant::Underline;
    std::vector<TabItem> tabs_;
    int currentIndex_ = 0;
    int hoveredIndex_ = -1;
    int hoveredCloseIndex_ = -1;
    bool showAddButton_ = false;
    bool hoveredAdd_ = false;

    mutable std::vector<TabLayout> layouts_;
    mutable QRectF addBtnRect_;

    qreal indicatorX_ = 0.0;
    qreal indicatorW_ = 0.0;
    QPropertyAnimation* xAnim_ = nullptr;
    QPropertyAnimation* wAnim_ = nullptr;
};

// Tactile 28x16px (or 32x18px) capsule toggle switch with integrated label
class AurryToggleSwitch : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal thumbProgress READ thumbProgress WRITE setThumbProgress)

public:
    explicit AurryToggleSwitch(const QString& label = {}, QWidget* parent = nullptr);

    void setText(const QString& label);
    void setChecked(bool checked, bool animate = true);
    [[nodiscard]] bool isChecked() const noexcept { return checked_; }
    void setCompact(bool compact); // true = 28x16px (StatusBar), false = 32x18px

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

signals:
    void toggled(bool checked);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    [[nodiscard]] qreal thumbProgress() const noexcept { return thumbProgress_; }
    void setThumbProgress(qreal p);

    QString label_;
    bool checked_ = false;
    bool compact_ = true;
    bool hovered_ = false;
    qreal thumbProgress_ = 0.0;
    QPropertyAnimation* anim_ = nullptr;
};

// Selectable bordered matte option card
class AurryRadioCard : public QWidget {
    Q_OBJECT

public:
    AurryRadioCard(const QString& title, const QString& subtitle,
                   std::optional<IconId> icon = std::nullopt, QWidget* parent = nullptr);

    void setChecked(bool checked);
    [[nodiscard]] bool isChecked() const noexcept { return checked_; }
    void setSubtitle(const QString& subtitle);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

signals:
    void clicked();
    void toggled(bool checked);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QString title_;
    QString subtitle_;
    std::optional<IconId> icon_;
    bool checked_ = false;
    bool hovered_ = false;
};

// ============================================================================
// TIER 0 — AurryInlineEdit (In-Place Rename Overlay for Tree Items & Tabs)
// ============================================================================
// Spawns a transient 1px-Prussian-bordered QLineEdit directly over `targetRect`
// inside `host` (e.g. catalogTree->viewport() or AurryTabBar).
// Enter commits; Esc cancels; focusOut commits if non-empty & changed;
// parent resize / wheel / enclosing scrollbar change commits or dismisses immediately.
void beginInlineEdit(QWidget* host,
                     const QRect& targetRect,
                     const QString& initialText,
                     std::function<void(const QString& newText)> onCommit,
                     std::function<void()> onCancel = {});

// ============================================================================
// TIER 1 — AurryToastHost (Non-Blocking Bottom-Center Kogei Toast Stack)
// ============================================================================
enum class ToastTone : uint8_t { Info = 0, Success, Warning, Error };

struct ToastSpec {
    ToastTone tone = ToastTone::Info;
    QString message;                   // 12px Stack C font, max 2 lines
    QString actionLabel;               // optional plain underlined Prussian link ("撤销" / "打开目录")
    std::function<void()> onAction;    // invoked & dismisses toast when action clicked
    int durationMs = 3500;             // 0 = sticky; Info/Success=3500, Undo=4500, Error=6000
};

class AurryToastHost : public QObject {
    Q_OBJECT

public:
    explicit AurryToastHost(QWidget* hostWindow);
    // Convenience singleton-per-window resolver (walks window() & parent windows for installed host)
    static AurryToastHost* forWidget(QWidget* anyChildWidget);

    // Supplies active workspace folio rect in hostWindow coordinates for optical X-centering
    void setAnchorBoundsProvider(std::function<QRect()> provider);

    void showToast(const ToastSpec& spec);
    void info(const QString& msg, int durationMs = 3500);
    void success(const QString& msg, const QString& actionLabel = {},
                 std::function<void()> onAction = {}, int durationMs = 3800);
    void warning(const QString& msg, int durationMs = 5000);
    void error(const QString& msg, int durationMs = 6000);
    void dismissAll();
    [[nodiscard]] int activeToastCount() const noexcept;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void relayoutToasts();
    void dismissToast(QWidget* toast);

    QPointer<QWidget> hostWindow_;
    std::vector<QPointer<QWidget>> toasts_;
    std::function<QRect()> anchorBoundsProvider_;
    std::vector<QPointer<QWidget>> watchedHudPills_;
    bool relayoutInProgress_ = false;
};

// ============================================================================
// TIER 2 — AurryPopover (Anchored Light-Dismiss Heavy-Stock Popover)
// ============================================================================
class AurryPopover : public QWidget {
    Q_OBJECT

public:
    explicit AurryPopover(QWidget* parent = nullptr);

    void setContentWidget(QWidget* content);
    void setPreferredWidth(int widthPx);
    void showAnchoredTo(QWidget* anchor, Qt::Edge preferredEdge = Qt::BottomEdge, int gapPx = 4);
    void showAtGlobalPos(const QPoint& globalPos, QWidget* screenContext = nullptr);
    void dismiss();

signals:
    void aboutToShow();
    void dismissed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    QSize computeTargetSize(const QRect& availRect) const;

    QPointer<QWidget> previousFocus_;
    QWidget* content_ = nullptr;
    int preferredWidth_ = 300;
    bool open_ = false;
};

// Reusable Tier 2 Anchored Popover Builders:
void showAnchoredPromptPopover(QWidget* anchor,
                               const QString& title,
                               const QString& placeholder,
                               const QString& initialValue,
                               const QString& primaryLabel,
                               std::function<QString(const QString& raw)> previewFormatter,
                               std::function<QString(const QString& value)> onSubmitReturningError);

void showAnchoredConfirmPopover(QWidget* anchor,
                                const QString& title,
                                const QString& detail,
                                const QString& confirmLabel,
                                bool destructive,
                                std::function<void()> onConfirm);

// ============================================================================
// TIER 4 & 5 — AurryDimScrim, AurryDialogSheet & AurryConfirmSheet
// ============================================================================
class AurryDimScrim : public QWidget {
    Q_OBJECT

public:
    explicit AurryDimScrim(QWidget* parent = nullptr);
    [[nodiscard]] QColor scrimColor() const;

protected:
    void paintEvent(QPaintEvent* event) override;
};

class AurryDialogSheet : public QDialog {
    Q_OBJECT

public:
    explicit AurryDialogSheet(QWidget* parent = nullptr, bool dismissOnOutsideClick = false);
    ~AurryDialogSheet() override;

    void setDismissOnOutsideClick(bool enabled);
    void setTopOffsetRatio(qreal ratio); // -1.0 = vertical center (Tier 5); 0.14 = Spotlight (Tier 4)
    void positionOverParent();           // centers + clamps to QScreen::availableGeometry()
    void done(int r) override;

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void ensureScrim(bool visible);

    QPointer<QWidget> scrim_;
    QPointer<QWidget> scrimHost_;
    QPointer<QWidget> previousFocus_;
    bool dismissOnOutsideClick_ = false;
    qreal topOffsetRatio_ = -1.0;
};

// Bespoke Kogei replacement for ANY remaining unanchored QMessageBox::question / critical
class AurryConfirmSheet final : public AurryDialogSheet {
    Q_OBJECT

public:
    enum class Tone : uint8_t { Info = 0, Warning, Destructive };

    AurryConfirmSheet(Tone tone,
                      const QString& title,
                      const QString& message,
                      const QString& confirmLabel,
                      const QString& cancelLabel = QStringLiteral("取消"),
                      QWidget* parent = nullptr);

    static bool confirm(QWidget* parent, Tone tone, const QString& title,
                        const QString& message, const QString& confirmLabel,
                        const QString& cancelLabel = QStringLiteral("取消"));

protected:
    void showEvent(QShowEvent* event) override;

private:
    QPushButton* cancelBtn_ = nullptr;
    QPushButton* primaryBtn_ = nullptr;
};

} // namespace aurry::ui
