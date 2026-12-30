#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QPointer>
#include <QProxyStyle>
#include <QString>
#include <QStringList>

#include <array>
#include <cstdint>
#include <unordered_map>

class QApplication;
class QPainter;
class QStyleOption;
class QWidget;

namespace aurry::ui {

enum class ThemeMode {
    Light = 0, // Alabaster-Zinc & Obsidian Ink + Cobalt-Iris 极清冷银 · 玄墨精工（默认）
    Dark = 1,  // Obsidian Ink & Ceramic Chalk + Luminous Cobalt 玄岩黑曜 · 瓷白精工（一键切换）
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
    QColor bg_chrome;                   // Level 0 seamless shell (== bg_canvas)
    QColor bg_recessed;                 // Level -1 milled track / formula well / kbd
    QColor bg_elevated;                 // Level 2 elevated thumb / active pill / lifted card
    QColor bg_popover;                  // Level 2/3 floating sheet / menu / tooltip / toast
    QColor bg_pressed;                  // Pressed interactive neutral wash
    QColor border_control;              // 1px input / secondary button contour
    QColor grid_line;                   // Whisper horizontal-only Data Grid hairline
    QColor specular_top;                // Matte machined top chamfer catch
    QColor text_faint;                  // Disabled / row index / micro-glyph ink
    QColor primary_bg;                  // v5 Achromatic Obsidian (Light) / Ceramic Chalk (Dark) CTA
    QColor primary_hover;
    QColor primary_fg;
    std::array<QColor, 6> chart_series; // 6-step colorblind-safe OKLCH data palette

    // v4/v5 materiality & zero-stripe craft tokens
    QColor border_accent;               // Subtle Cobalt-Iris focal rim / optical focus halo
    QColor primary_top;                 // Ultra-subtle 2% overhead physical falloff top stop
    QColor primary_bottom;              // Ultra-subtle 2% overhead physical falloff bottom stop
    QColor primary_border;              // Crisp outer edge for primary CTA
    QColor primary_shadow;              // rgba(0,0,0,0) — ZERO colored CTA drop-shadow glow
    QColor control_top;                 // Subtle 2% matte secondary key top
    QColor control_bottom;              // Subtle 2% matte secondary key bottom
    QColor ambient_glow;                // rgba(0,0,0,0) — DISABLED, ZERO radial neon aura
    QColor shadow_color;                // True cool-neutral grounding shadow
    std::array<QColor, 5> chart_ramp;   // Cobalt-Iris -> Cool-Zinc rank ramp

    // v5 additive OKLCH modern craft tokens
    QColor data_bar_neutral;            // Neutral 2.5px bottom baseline numeric micro-bar (#D5D9E2 / #323742)
    QColor sql_function;                // Crisp Iris-Violet SQL function syntax ink (#6755A5 / #B2A4F1)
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
    void ensureFontFamiliesInitialized() const;

    ThemeMode mode_ = ThemeMode::Light;
    ThemePalette palette_;
    QPointer<AurryCraftStyle> craftStyle_;
    const QApplication* styledApp_ = nullptr;

    // O(1) cached font families & QFont presets (eliminates per-cell QStringList/OpenType rebuild)
    mutable bool fontFamiliesReady_ = false;
    mutable QStringList cachedUiFamilies_;
    mutable QStringList cachedMonoFamilies_;
    mutable std::unordered_map<uint64_t, QFont> fontCache_;
};

} // namespace aurry::ui
