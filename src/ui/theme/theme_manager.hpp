#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QPointer>
#include <QProxyStyle>
#include <QString>

#include <array>

class QApplication;
class QPainter;
class QStyleOption;
class QWidget;

namespace aurry::ui {

enum class ThemeMode {
    Light = 0, // Museum Rag & Prussian-Sumi 宣纸普鲁士蓝 · 墨韵精工（默认）
    Dark = 1,  // Leica Basalt & Silver Print 徕卡玄岩 · 银盐暗房（一键切换）
};

struct ThemePalette {
    // 22 core fields (preserved 100% for backward compatibility)
    QColor bg_canvas;
    QColor bg_surface;
    QColor bg_subtle;
    QColor bg_hover;
    QColor bg_selection;
    QColor border_hairline;
    QColor border_strong;
    QColor text_primary;
    QColor text_secondary;
    QColor text_muted;
    QColor accent;
    QColor accent_hover;
    QColor accent_subtle;
    QColor semantic_added;
    QColor semantic_added_bg;
    QColor semantic_changed;
    QColor semantic_changed_bg;
    QColor semantic_removed;
    QColor semantic_removed_bg;
    QColor sparkline_bar;
    QColor sparkline_bar_hover;
    QColor null_bar;

    // v3 additive 4-plane elevation & publication chart tokens
    QColor bg_chrome;                   // Level 0 chrome (== bg_canvas)
    QColor bg_recessed;                 // Level -1 recessed track/well
    QColor bg_elevated;                 // Level 2 elevated thumb/card
    QColor bg_popover;                  // Level 2/3 floating sheet/menu/tooltip
    QColor bg_pressed;                  // Pressed interactive stone wash
    QColor border_control;              // 1px input/button rim
    QColor grid_line;                   // Horizontal-only Data Grid hairline
    QColor specular_top;                // Whisper-subtle chamfered light catch
    QColor text_faint;                  // Disabled / micro-glyph ink
    QColor primary_bg;                  // Matte Anodized Prussian primary CTA base
    QColor primary_hover;
    QColor primary_fg;
    std::array<QColor, 6> chart_series; // 6-step colorblind-safe mineral palette

    // v4 additive Kogei & Swiss Folio materiality tokens
    QColor border_accent;               // Quiet Prussian focal hairline
    QColor primary_top;                 // Ultra-subtle 4% overhead physical falloff top stop
    QColor primary_bottom;              // Ultra-subtle 4% overhead physical falloff bottom stop
    QColor primary_border;              // Crisp anodized outer edge
    QColor primary_shadow;              // rgba(0,0,0,0) — ZERO colored CTA drop-shadow glow
    QColor control_top;                 // Subtle matte paper/metal secondary key top
    QColor control_bottom;              // Subtle matte paper/metal secondary key bottom
    QColor ambient_glow;                // rgba(0,0,0,0) — DISABLED, ZERO radial neon aura
    QColor shadow_color;                // True neutral paper/charcoal grounding shadow
    std::array<QColor, 5> chart_ramp;   // Focus + Context print ramp (Economist x FT)
};

// Cross-platform zero-disk-intrusion QProxyStyle over Qt Fusion.
// Paints HiDPI checkboxes, radios, combo/spin/menu controls & checkmarks directly in memory.
class AurryCraftStyle : public QProxyStyle {
    Q_OBJECT

public:
    explicit AurryCraftStyle(QStyle* baseStyle = nullptr);

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option,
                       QPainter* painter, const QWidget* widget = nullptr) const override;
    void drawComplexControl(ComplexControl control, const QStyleOptionComplex* option,
                            QPainter* painter, const QWidget* widget = nullptr) const override;
    int pixelMetric(PixelMetric metric, const QStyleOption* option = nullptr,
                    const QWidget* widget = nullptr) const override;
    QRect subControlRect(ComplexControl cc, const QStyleOptionComplex* opt,
                         SubControl sc, const QWidget* widget = nullptr) const override;
    QSize sizeFromContents(ContentsType type, const QStyleOption* option,
                           const QSize& contentsSize,
                           const QWidget* widget = nullptr) const override;
};

class ThemeManager : public QObject {
    Q_OBJECT

public:
    static ThemeManager& instance();

    [[nodiscard]] ThemeMode mode() const noexcept { return mode_; }
    void setMode(ThemeMode mode);
    void toggle();

    // Ensures embedded fonts/i18n are registered and AurryCraftStyle (Fusion) is installed on app.
    void applyToApplication(QApplication* app = nullptr);
    [[nodiscard]] bool isCraftStyleInstalled() const noexcept { return !craftStyle_.isNull(); }

    [[nodiscard]] const ThemePalette& palette() const noexcept { return palette_; }
    [[nodiscard]] QString buildStylesheet() const;

    [[nodiscard]] QFont uiFont(int pixelSize = 13, bool bold = false) const;
    [[nodiscard]] QFont uiFont(int pixelSize, QFont::Weight weight) const;
    [[nodiscard]] QFont displayFont(int pixelSize = 28) const;
    [[nodiscard]] QFont captionFont(int pixelSize = 12, bool medium = false) const;
    [[nodiscard]] QFont monoFont(double pixelSize = 13.0, bool bold = false) const;
    [[nodiscard]] QFont codeFont(int pixelSize = 13, bool bold = false) const;

signals:
    void themeChanged(aurry::ui::ThemeMode mode);

private:
    explicit ThemeManager(QObject* parent = nullptr);
    void rebuildPalette();
    void ensureCraftStyleInstalled(QApplication* app);

    ThemeMode mode_ = ThemeMode::Light;
    ThemePalette palette_;
    QPointer<AurryCraftStyle> craftStyle_;
    const QApplication* styledApp_ = nullptr;
};

} // namespace aurry::ui
