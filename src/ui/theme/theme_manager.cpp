#include "ui/theme/theme_manager.hpp"

#include <QApplication>

namespace aurry::ui {

ThemeManager& ThemeManager::instance() {
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent) {
    rebuildPalette();
}

void ThemeManager::setMode(ThemeMode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    rebuildPalette();
    if (qApp) {
        qApp->setStyleSheet(buildStylesheet());
    }
    emit themeChanged(mode_);
}

void ThemeManager::toggle() {
    setMode(mode_ == ThemeMode::Light ? ThemeMode::Dark : ThemeMode::Light);
}

void ThemeManager::rebuildPalette() {
    if (mode_ == ThemeMode::Light) {
        palette_ = ThemePalette{
            .bg_canvas = QColor("#F6F7F9"),
            .bg_surface = QColor("#FFFFFF"),
            .bg_subtle = QColor("#F1F3F6"),
            .bg_hover = QColor("#E9EEF5"),
            .bg_selection = QColor("#DCEAFE"),
            .border_hairline = QColor("#E2E6ED"),
            .border_strong = QColor("#CBD2DC"),
            .text_primary = QColor("#0F172A"),
            .text_secondary = QColor("#475569"),
            .text_muted = QColor("#8592A6"),
            .accent = QColor("#1D4ED8"),
            .accent_hover = QColor("#1E40AF"),
            .accent_subtle = QColor("#EFF6FF"),
            .semantic_added = QColor("#0F766E"),
            .semantic_added_bg = QColor("#ECFDF5"),
            .semantic_changed = QColor("#B45309"),
            .semantic_changed_bg = QColor("#FFFBEB"),
            .semantic_removed = QColor("#B91C1C"),
            .semantic_removed_bg = QColor("#FEF2F2"),
            .sparkline_bar = QColor("#94A3B8"),
            .sparkline_bar_hover = QColor("#1D4ED8"),
            .null_bar = QColor("#F59E0B"),
        };
    } else {
        palette_ = ThemePalette{
            .bg_canvas = QColor("#0E1117"),
            .bg_surface = QColor("#141923"),
            .bg_subtle = QColor("#1B2230"),
            .bg_hover = QColor("#242E40"),
            .bg_selection = QColor("#1E3A5F"),
            .border_hairline = QColor("#263042"),
            .border_strong = QColor("#364359"),
            .text_primary = QColor("#EDF2F7"),
            .text_secondary = QColor("#94A3B8"),
            .text_muted = QColor("#64748B"),
            .accent = QColor("#3B82F6"),
            .accent_hover = QColor("#60A5FA"),
            .accent_subtle = QColor("#172554"),
            .semantic_added = QColor("#34D399"),
            .semantic_added_bg = QColor("#0A2E26"),
            .semantic_changed = QColor("#FBBF24"),
            .semantic_changed_bg = QColor("#2E2209"),
            .semantic_removed = QColor("#F87171"),
            .semantic_removed_bg = QColor("#331215"),
            .sparkline_bar = QColor("#64748B"),
            .sparkline_bar_hover = QColor("#60A5FA"),
            .null_bar = QColor("#F59E0B"),
        };
    }
}

QString ThemeManager::buildStylesheet() const {
    const auto& p = palette_;
    return QString(
               "QMainWindow, QDialog { background: %1; color: %2; }\n"
               "QWidget { color: %2; }\n"
               "QLineEdit, QPlainTextEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox {\n"
               "  background: %3; color: %2; border: 1px solid %4; border-radius: 4px; padding: 4px 6px;\n"
               "}\n"
               "QPushButton {\n"
               "  background: %3; color: %2; border: 1px solid %4; border-radius: 5px; padding: 5px 10px;\n"
               "}\n"
               "QPushButton:hover { background: %5; }\n"
               "QPushButton[accent=\"true\"] { background: %6; color: #FFFFFF; border-color: %6; }\n"
               "QPushButton[accent=\"true\"]:hover { background: %7; }\n")
        .arg(p.bg_canvas.name(), p.text_primary.name(), p.bg_surface.name(),
             p.border_strong.name(), p.bg_hover.name(), p.accent.name(), p.accent_hover.name());
}

QFont ThemeManager::uiFont(int pixelSize, bool bold) const {
    QFont f(QStringLiteral("PingFang SC"));
    f.setStyleHint(QFont::SansSerif);
    f.setPixelSize(pixelSize);
    f.setBold(bold);
    return f;
}

QFont ThemeManager::monoFont(double pixelSize, bool bold) const {
    QFont f(QStringLiteral("SF Mono"));
    f.setStyleHint(QFont::Monospace);
    f.setPixelSize(static_cast<int>(pixelSize));
    f.setBold(bold);
    return f;
}

} // namespace aurry::ui
