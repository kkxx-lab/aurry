#pragma once

#include <QColor>
#include <QFont>
#include <QObject>
#include <QString>

namespace aurry::ui {

enum class ThemeMode {
    Light = 0, // Porcelain 浅色（默认）
    Dark = 1,  // Slate 深色（一键切换）
};

struct ThemePalette {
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
};

class ThemeManager : public QObject {
    Q_OBJECT

public:
    static ThemeManager& instance();

    [[nodiscard]] ThemeMode mode() const noexcept { return mode_; }
    void setMode(ThemeMode mode);
    void toggle();

    [[nodiscard]] const ThemePalette& palette() const noexcept { return palette_; }
    [[nodiscard]] QString buildStylesheet() const;

    [[nodiscard]] QFont uiFont(int pixelSize = 13, bool bold = false) const;
    [[nodiscard]] QFont monoFont(double pixelSize = 12.5, bool bold = false) const;

signals:
    void themeChanged(aurry::ui::ThemeMode mode);

private:
    explicit ThemeManager(QObject* parent = nullptr);
    void rebuildPalette();

    ThemeMode mode_ = ThemeMode::Light;
    ThemePalette palette_;
};

} // namespace aurry::ui
