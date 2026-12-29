#include "ui/theme/theme_manager.hpp"

#include "ui/theme/aurry_icons.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <functional>

namespace aurry::ui {

namespace {

// 生成 2x HiDPI 抗锯齿矢量控件图标（下拉箭头 / 数值微调箭头 / 复选框勾选）供 Qt QSS 无损加载
QString ensureIconPng(const QString& name, const QSize& logicalSize,
                      const std::function<void(QPainter&, const QRectF&)>& drawFn) {
    const QString dirPath = QDir::tempPath() + QStringLiteral("/aurry_theme_icons_v2");
    QDir().mkpath(dirPath);
    const QString filePath = dirPath + QLatin1Char('/') + name + QStringLiteral(".png");
    if (QFile::exists(filePath)) {
        return filePath;
    }

    constexpr int kScale = 2;
    QImage img(logicalSize * kScale, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(kScale);
    img.fill(Qt::transparent);

    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    drawFn(painter, QRectF(QPointF(0.0, 0.0), QSizeF(logicalSize)));
    painter.end();

    img.save(filePath, "PNG");
    return filePath;
}

QString chevronIconPath(const QString& tag, const QColor& color, bool up,
                        const QSize& size = QSize(12, 12)) {
    const QString key = QStringLiteral("%1_%2_%3x%4")
                            .arg(tag, color.name().mid(1))
                            .arg(size.width())
                            .arg(size.height());
    return ensureIconPng(key, size, [color, up](QPainter& p, const QRectF& r) {
        const QPointF c = r.center();
        const double hw = r.width() * 0.27;
        const double hh = r.height() * 0.16;
        QPainterPath path;
        if (up) {
            path.moveTo(c.x() - hw, c.y() + hh);
            path.lineTo(c.x(), c.y() - hh);
            path.lineTo(c.x() + hw, c.y() + hh);
        } else {
            path.moveTo(c.x() - hw, c.y() - hh);
            path.lineTo(c.x(), c.y() + hh);
            path.lineTo(c.x() + hw, c.y() - hh);
        }
        p.setPen(QPen(color, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    });
}

QString checkmarkIconPath(const QColor& bgColor, const QColor& fgColor) {
    const QString key =
        QStringLiteral("check_%1_%2").arg(bgColor.name().mid(1), fgColor.name().mid(1));
    return ensureIconPng(key, QSize(15, 15), [bgColor, fgColor](QPainter& p, const QRectF& r) {
        p.setPen(Qt::NoPen);
        p.setBrush(bgColor);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 4.0, 4.0);
        QPainterPath check;
        check.moveTo(r.left() + r.width() * 0.24, r.top() + r.height() * 0.52);
        check.lineTo(r.left() + r.width() * 0.43, r.top() + r.height() * 0.72);
        check.lineTo(r.left() + r.width() * 0.78, r.top() + r.height() * 0.30);
        p.setPen(QPen(fgColor, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(check);
    });
}

} // namespace

ThemeManager& ThemeManager::instance() {
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent) {
    rebuildPalette();
}

void ThemeManager::setMode(ThemeMode mode) {
    const bool changed = (mode_ != mode);
    mode_ = mode;
    rebuildPalette();
    if (qApp) {
        QPalette appPal;
        appPal.setColor(QPalette::Window, palette_.bg_canvas);
        appPal.setColor(QPalette::WindowText, palette_.text_primary);
        appPal.setColor(QPalette::Base, palette_.bg_surface);
        appPal.setColor(QPalette::AlternateBase, palette_.bg_subtle);
        appPal.setColor(QPalette::ToolTipBase, palette_.bg_surface);
        appPal.setColor(QPalette::ToolTipText, palette_.text_primary);
        appPal.setColor(QPalette::Text, palette_.text_primary);
        appPal.setColor(QPalette::Button, palette_.bg_surface);
        appPal.setColor(QPalette::ButtonText, palette_.text_primary);
        appPal.setColor(QPalette::Highlight, palette_.bg_selection);
        appPal.setColor(QPalette::HighlightedText, palette_.text_primary);
        appPal.setColor(QPalette::PlaceholderText, palette_.text_muted);
        appPal.setColor(QPalette::Disabled, QPalette::Text, palette_.text_muted);
        appPal.setColor(QPalette::Disabled, QPalette::ButtonText, palette_.text_muted);
        qApp->setPalette(appPal);
        qApp->setStyleSheet(buildStylesheet());
    }
    if (changed) {
        emit themeChanged(mode_);
    }
}

void ThemeManager::toggle() {
    setMode(mode_ == ThemeMode::Light ? ThemeMode::Dark : ThemeMode::Light);
}

void ThemeManager::rebuildPalette() {
    if (mode_ == ThemeMode::Light) {
        // Aurry v2 Porcelain Light: 宣纸瓷白 × 徽墨深青（克制奢华，全局强调色 < 5%）
        palette_ = ThemePalette{
            .bg_canvas = QColor("#F5F6F8"),
            .bg_surface = QColor("#FFFFFF"),
            .bg_subtle = QColor("#F1F2F6"),
            .bg_hover = QColor("#EAECEF"),
            .bg_selection = QColor("#E8EEFD"),
            .border_hairline = QColor("#E5E7EB"),
            .border_strong = QColor("#D1D5DB"),
            .text_primary = QColor("#111827"),
            .text_secondary = QColor("#4B5563"),
            .text_muted = QColor("#8C95A6"),
            .accent = QColor("#3B5BDB"),
            .accent_hover = QColor("#2F4FDE"),
            .accent_subtle = QColor("#EEF2FF"),
            .semantic_added = QColor("#0F766E"),
            .semantic_added_bg = QColor("#ECFDF5"),
            .semantic_changed = QColor("#B45309"),
            .semantic_changed_bg = QColor("#FFFBEB"),
            .semantic_removed = QColor("#B91C1C"),
            .semantic_removed_bg = QColor("#FEF2F2"),
            .sparkline_bar = QColor("#C5CEDB"),
            .sparkline_bar_hover = QColor("#3B5BDB"),
            .null_bar = QColor("#F59E0B"),
        };
    } else {
        // Aurry v2 Obsidian Carbon: 玄墨深空（高对比温润炭黑 + 柔和靛蓝微光）
        palette_ = ThemePalette{
            .bg_canvas = QColor("#0D0F13"),
            .bg_surface = QColor("#13161C"),
            .bg_subtle = QColor("#191D26"),
            .bg_hover = QColor("#222734"),
            .bg_selection = QColor("#1E2942"),
            .border_hairline = QColor("#232834"),
            .border_strong = QColor("#323949"),
            .text_primary = QColor("#F1F5F9"),
            .text_secondary = QColor("#94A0B4"),
            .text_muted = QColor("#647084"),
            .accent = QColor("#5C7CFA"),
            .accent_hover = QColor("#748FFC"),
            .accent_subtle = QColor("#1B2440"),
            .semantic_added = QColor("#34D399"),
            .semantic_added_bg = QColor("#0A2E26"),
            .semantic_changed = QColor("#FBBF24"),
            .semantic_changed_bg = QColor("#2E2209"),
            .semantic_removed = QColor("#F87171"),
            .semantic_removed_bg = QColor("#331215"),
            .sparkline_bar = QColor("#3A4356"),
            .sparkline_bar_hover = QColor("#6382FF"),
            .null_bar = QColor("#F59E0B"),
        };
    }
}

QString ThemeManager::buildStylesheet() const {
    const auto& p = palette_;
    const bool isDark = (mode_ == ThemeMode::Dark);

    // Linear / Raycast / Vercel 级克制主操作按钮：深炭墨（浅色）/ 纯净银白（深色）
    const QString primaryBg = isDark ? QStringLiteral("#F3F4F6") : QStringLiteral("#18181B");
    const QString primaryHover = isDark ? QStringLiteral("#FFFFFF") : QStringLiteral("#27272A");
    const QString primaryPressed = isDark ? QStringLiteral("#E5E7EB") : QStringLiteral("#09090B");
    const QString primaryFg = isDark ? QStringLiteral("#0F1115") : QStringLiteral("#FFFFFF");

    const QString inputBorder = isDark ? QStringLiteral("#2A303C") : QStringLiteral("#DFE2E8");
    const QString inputHoverBorder = isDark ? QStringLiteral("#3B4457") : QStringLiteral("#C5CBD5");
    const QString subtleHover = isDark ? QStringLiteral("#242A38") : QStringLiteral("#ECEEF2");
    const QString pressedBg = isDark ? QStringLiteral("#2A3242") : QStringLiteral("#E2E6EC");
    const QString dangerHover = isDark ? QStringLiteral("#4C1D24") : QStringLiteral("#FEE2E2");
    const QString zebraRow = isDark ? QStringLiteral("#151921") : QStringLiteral("#FAFBFD");
    const QString scrollHandle = isDark ? QStringLiteral("rgba(148, 160, 180, 0.24)")
                                        : QStringLiteral("rgba(15, 23, 42, 0.16)");
    const QString scrollHandleHover = isDark ? QStringLiteral("rgba(148, 160, 180, 0.42)")
                                             : QStringLiteral("rgba(15, 23, 42, 0.30)");

    QString qss;
    qss.reserve(10240);

    qss += QStringLiteral(R"(
/* ==================== Aurry Studio v2 Design System ==================== */
QMainWindow, QDialog {
    background-color: %BG_CANVAS%;
    color: %TEXT_PRIMARY%;
}
QWidget {
    color: %TEXT_PRIMARY%;
    font-family: "PingFang SC", "Hiragino Sans GB", "SF Pro Text", "Helvetica Neue", sans-serif;
    font-size: 13px;
    selection-background-color: %BG_SELECTION%;
    selection-color: %TEXT_PRIMARY%;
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

/* ==================== ToolBar & MenuBar ==================== */
QToolBar {
    background-color: %BG_SURFACE%;
    border: none;
    border-bottom: 1px solid %BORDER_HAIRLINE%;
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
    border-radius: 6px;
    padding: 4px 8px;
}
QToolButton:hover {
    background-color: %SUBTLE_HOVER%;
    color: %TEXT_PRIMARY%;
}
QToolButton:pressed {
    background-color: %PRESSED_BG%;
}
QToolButton:checked {
    background-color: %ACCENT_SUBTLE%;
    color: %ACCENT%;
}
QMenuBar {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border-bottom: 1px solid %BORDER_HAIRLINE%;
}
QMenuBar::item {
    padding: 5px 10px;
    background: transparent;
}
QMenuBar::item:selected {
    background-color: %SUBTLE_HOVER%;
    border-radius: 5px;
}

/* ==================== Context & Dropdown Menus ==================== */
QMenu {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 8px;
    padding: 4px;
}
QMenu::item {
    padding: 6px 24px 6px 12px;
    border-radius: 5px;
    margin: 1px 0px;
}
QMenu::item:selected {
    background-color: %BG_HOVER%;
    color: %TEXT_PRIMARY%;
}
QMenu::item:disabled {
    color: %TEXT_MUTED%;
}
QMenu::separator {
    height: 1px;
    background-color: %BORDER_HAIRLINE%;
    margin: 4px 8px;
}

/* ==================== Tabs ==================== */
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
    border: none;
    border-bottom: 2px solid transparent;
    padding: 7px 14px;
    margin-right: 2px;
    font-weight: 500;
}
QTabBar::tab:hover {
    color: %TEXT_PRIMARY%;
    background-color: %SUBTLE_HOVER%;
    border-top-left-radius: 6px;
    border-top-right-radius: 6px;
}
QTabBar::tab:selected {
    color: %TEXT_PRIMARY%;
    border-bottom: 2px solid %ACCENT%;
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
    background-color: %SUBTLE_HOVER%;
}
QTreeView::item:selected, QListView::item:selected {
    background-color: %ACCENT_SUBTLE%;
    color: %ACCENT%;
}
QTreeView::branch {
    background: transparent;
}

/* ==================== TableView & HeaderView ==================== */
QTableView {
    background-color: %BG_SURFACE%;
    alternate-background-color: %ZEBRA_ROW%;
    color: %TEXT_PRIMARY%;
    gridline-color: %BORDER_HAIRLINE%;
    border: none;
    selection-background-color: %BG_SELECTION%;
    selection-color: %TEXT_PRIMARY%;
    outline: none;
}
QTableView::item {
    padding: 0px 8px;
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
    padding: 4px 8px;
    font-size: 12px;
    font-weight: 500;
}
QHeaderView::section:hover {
    background-color: %SUBTLE_HOVER%;
    color: %TEXT_PRIMARY%;
}
QHeaderView::section:vertical {
    background-color: %BG_SURFACE%;
    padding: 0px 8px 0px 4px;
    font-family: "SF Mono", "Menlo", "Monaco", monospace;
    font-size: 11px;
    color: %TEXT_MUTED%;
    border: none;
    border-right: 1px solid %BORDER_HAIRLINE%;
    border-bottom: 1px solid %BORDER_HAIRLINE%;
}

/* ==================== Splitters (1px Hairline) ==================== */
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
    background-color: %ACCENT%;
}

/* ==================== Buttons (default ghost-refined / primary charcoal / accent / outline / danger) ==================== */
QPushButton {
    background-color: transparent;
    color: %TEXT_PRIMARY%;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 5px 11px;
    font-weight: 500;
    min-height: 18px;
}
QPushButton:hover {
    background-color: %SUBTLE_HOVER%;
}
QPushButton:pressed {
    background-color: %PRESSED_BG%;
}
QPushButton:disabled {
    color: %TEXT_MUTED%;
    background-color: transparent;
}
QPushButton:checked {
    background-color: %ACCENT_SUBTLE%;
    color: %ACCENT%;
}
QPushButton[variant="outline"], QPushButton[variant="secondary"] {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %INPUT_BORDER%;
}
QPushButton[variant="outline"]:hover, QPushButton[variant="secondary"]:hover {
    background-color: %SUBTLE_HOVER%;
    border-color: %INPUT_HOVER_BORDER%;
}
QPushButton[variant="primary"] {
    background-color: %PRIMARY_BG%;
    color: %PRIMARY_FG%;
    border: 1px solid %PRIMARY_BG%;
    font-weight: 600;
    padding: 5px 13px;
}
QPushButton[variant="primary"]:hover {
    background-color: %PRIMARY_HOVER%;
    border-color: %PRIMARY_HOVER%;
}
QPushButton[variant="primary"]:pressed {
    background-color: %PRIMARY_PRESSED%;
}
QPushButton[variant="primary"]:disabled {
    background-color: %BORDER_STRONG%;
    border-color: %BORDER_STRONG%;
    color: %TEXT_MUTED%;
}
QPushButton[variant="accent"], QPushButton[accent="true"] {
    background-color: %ACCENT%;
    color: #FFFFFF;
    border: 1px solid %ACCENT%;
    font-weight: 600;
    padding: 5px 13px;
}
QPushButton[variant="accent"]:hover, QPushButton[accent="true"]:hover {
    background-color: %ACCENT_HOVER%;
    border-color: %ACCENT_HOVER%;
}
QPushButton[variant="accent"]:pressed, QPushButton[accent="true"]:pressed {
    background-color: %ACCENT%;
}
QPushButton[variant="accent"]:disabled, QPushButton[accent="true"]:disabled {
    background-color: %BORDER_STRONG%;
    border-color: %BORDER_STRONG%;
    color: %TEXT_MUTED%;
}
QPushButton[variant="ghost"] {
    background-color: transparent;
    color: %TEXT_SECONDARY%;
    border: 1px solid transparent;
    padding: 4px 8px;
}
QPushButton[variant="ghost"]:hover {
    background-color: %SUBTLE_HOVER%;
    color: %TEXT_PRIMARY%;
}
QPushButton[variant="ghost"]:pressed {
    background-color: %PRESSED_BG%;
}
QPushButton[variant="ghost"]:checked {
    background-color: %ACCENT_SUBTLE%;
    color: %ACCENT%;
}
QPushButton[variant="danger"] {
    background-color: %SEMANTIC_REMOVED_BG%;
    color: %SEMANTIC_REMOVED%;
    border: 1px solid %SEMANTIC_REMOVED%;
}
QPushButton[variant="danger"]:hover {
    background-color: %DANGER_HOVER%;
}

/* ==================== Inputs & Editors (Soft Hairline + 1.5px Indigo Focus) ==================== */
QLineEdit, QPlainTextEdit, QTextEdit, QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %INPUT_BORDER%;
    border-radius: 6px;
    padding: 4px 8px;
    min-height: 18px;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover {
    border-color: %INPUT_HOVER_BORDER%;
}
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus,
QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus {
    border: 1.5px solid %ACCENT%;
}
QLineEdit:disabled, QPlainTextEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
    background-color: %BG_SUBTLE%;
    color: %TEXT_MUTED%;
    border-color: %BORDER_HAIRLINE%;
}
QComboBox {
    padding-right: 24px;
}
QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: top right;
    width: 22px;
    border: none;
    border-top-right-radius: 6px;
    border-bottom-right-radius: 6px;
}
QComboBox::down-arrow {
    image: url(%ICON_COMBO_DOWN%);
    width: 12px;
    height: 12px;
}
QComboBox::down-arrow:disabled {
    image: url(%ICON_COMBO_DOWN_DIS%);
}
QComboBox QAbstractItemView {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 8px;
    selection-background-color: %ACCENT_SUBTLE%;
    selection-color: %ACCENT%;
    outline: none;
    padding: 3px;
}
QSpinBox::up-button, QSpinBox::down-button,
QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {
    width: 18px;
    border: none;
    background: transparent;
}
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow {
    image: url(%ICON_SPIN_UP%);
    width: 10px;
    height: 8px;
}
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow {
    image: url(%ICON_SPIN_DOWN%);
    width: 10px;
    height: 8px;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover,
QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover {
    background-color: %SUBTLE_HOVER%;
    border-radius: 3px;
}

/* ==================== CheckBox & RadioButton ==================== */
QCheckBox, QRadioButton {
    spacing: 6px;
    background: transparent;
    color: %TEXT_PRIMARY%;
}
QCheckBox::indicator {
    width: 15px;
    height: 15px;
    border-radius: 4px;
    border: 1px solid %INPUT_HOVER_BORDER%;
    background-color: %BG_SURFACE%;
}
QCheckBox::indicator:hover {
    border-color: %ACCENT%;
}
QCheckBox::indicator:checked {
    border: none;
    image: url(%ICON_CHECK%);
}
QRadioButton::indicator {
    width: 15px;
    height: 15px;
    border-radius: 8px;
    border: 1px solid %INPUT_HOVER_BORDER%;
    background-color: %BG_SURFACE%;
}
QRadioButton::indicator:checked {
    background-color: %ACCENT%;
    border: 3px solid %BG_SURFACE%;
}

/* ==================== macOS Overlay-Style Sleek ScrollBars ==================== */
QScrollBar:vertical {
    background: transparent;
    width: 8px;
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
    height: 8px;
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

/* ==================== StatusBar, ProgressBar, ToolTip, GroupBox ==================== */
QStatusBar {
    background-color: %BG_CANVAS%;
    color: %TEXT_SECONDARY%;
    border-top: 1px solid %BORDER_HAIRLINE%;
    min-height: 26px;
    font-size: 12px;
}
QStatusBar::item {
    border: none;
}
QProgressBar {
    background-color: %BG_SUBTLE%;
    border: none;
    border-radius: 4px;
    text-align: center;
    color: %TEXT_SECONDARY%;
    font-size: 11px;
    min-height: 6px;
    max-height: 14px;
}
QProgressBar::chunk {
    background-color: %ACCENT%;
    border-radius: 4px;
}
QToolTip {
    background-color: %BG_SURFACE%;
    color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_STRONG%;
    border-radius: 7px;
    padding: 6px 10px;
    font-size: 12px;
}
QGroupBox {
    background-color: %BG_SUBTLE%;
    border: 1px solid %BORDER_HAIRLINE%;
    border-radius: 8px;
    margin-top: 12px;
    padding: 12px 10px 10px 10px;
    font-weight: 600;
}
QGroupBox::title {
    subcontrol-origin: margin;
    subcontrol-position: top left;
    left: 10px;
    padding: 0 5px;
    color: %TEXT_SECONDARY%;
}
QScrollArea {
    background: transparent;
    border: none;
}
)");

    const QString comboDownIcon =
        chevronIconPath(QStringLiteral("combo_down"), p.text_secondary, false, QSize(12, 12));
    const QString comboDownDisIcon =
        chevronIconPath(QStringLiteral("combo_down_dis"), p.text_muted, false, QSize(12, 12));
    const QString spinUpIcon =
        chevronIconPath(QStringLiteral("spin_up"), p.text_secondary, true, QSize(10, 8));
    const QString spinDownIcon =
        chevronIconPath(QStringLiteral("spin_down"), p.text_secondary, false, QSize(10, 8));
    const QString checkIcon = checkmarkIconPath(p.accent, QColor("#FFFFFF"));

    qss.replace(QStringLiteral("%ICON_COMBO_DOWN%"), comboDownIcon);
    qss.replace(QStringLiteral("%ICON_COMBO_DOWN_DIS%"), comboDownDisIcon);
    qss.replace(QStringLiteral("%ICON_SPIN_UP%"), spinUpIcon);
    qss.replace(QStringLiteral("%ICON_SPIN_DOWN%"), spinDownIcon);
    qss.replace(QStringLiteral("%ICON_CHECK%"), checkIcon);
    qss.replace(QStringLiteral("%BG_CANVAS%"), p.bg_canvas.name());
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BG_SUBTLE%"), p.bg_subtle.name());
    qss.replace(QStringLiteral("%BG_HOVER%"), p.bg_hover.name());
    qss.replace(QStringLiteral("%BG_SELECTION%"), p.bg_selection.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%BORDER_STRONG%"), p.border_strong.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_SECONDARY%"), p.text_secondary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%ACCENT%"), p.accent.name());
    qss.replace(QStringLiteral("%ACCENT_HOVER%"), p.accent_hover.name());
    qss.replace(QStringLiteral("%ACCENT_SUBTLE%"), p.accent_subtle.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED%"), p.semantic_removed.name());
    qss.replace(QStringLiteral("%SEMANTIC_REMOVED_BG%"), p.semantic_removed_bg.name());
    qss.replace(QStringLiteral("%PRIMARY_BG%"), primaryBg);
    qss.replace(QStringLiteral("%PRIMARY_HOVER%"), primaryHover);
    qss.replace(QStringLiteral("%PRIMARY_PRESSED%"), primaryPressed);
    qss.replace(QStringLiteral("%PRIMARY_FG%"), primaryFg);
    qss.replace(QStringLiteral("%INPUT_BORDER%"), inputBorder);
    qss.replace(QStringLiteral("%INPUT_HOVER_BORDER%"), inputHoverBorder);
    qss.replace(QStringLiteral("%SUBTLE_HOVER%"), subtleHover);
    qss.replace(QStringLiteral("%PRESSED_BG%"), pressedBg);
    qss.replace(QStringLiteral("%DANGER_HOVER%"), dangerHover);
    qss.replace(QStringLiteral("%ZEBRA_ROW%"), zebraRow);
    qss.replace(QStringLiteral("%SCROLL_HANDLE%"), scrollHandle);
    qss.replace(QStringLiteral("%SCROLL_HANDLE_HOVER%"), scrollHandleHover);

    return qss;
}

QFont ThemeManager::uiFont(int pixelSize, bool bold) const {
    QFont f;
    f.setFamilies({
        QStringLiteral("PingFang SC"),
        QStringLiteral("Hiragino Sans GB"),
        QStringLiteral("SF Pro Text"),
        QStringLiteral("Helvetica Neue"),
        QStringLiteral("Arial"),
    });
    f.setStyleHint(QFont::SansSerif);
    f.setPixelSize(std::max(9, pixelSize));
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return f;
}

QFont ThemeManager::monoFont(double pixelSize, bool bold) const {
    QFont f;
    f.setFamilies({
        QStringLiteral("SF Mono"),
        QStringLiteral("Menlo"),
        QStringLiteral("JetBrains Mono"),
        QStringLiteral("Monaco"),
        QStringLiteral("Courier New"),
    });
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    f.setPixelSize(std::max(9, static_cast<int>(std::lround(pixelSize))));
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return f;
}

} // namespace aurry::ui
