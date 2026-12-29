#include "ui/studio/command_palette.hpp"

#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace aurry::ui {

namespace {

IconId inferCommandIcon(const PaletteCommand& c) {
    if (c.icon.has_value()) return *c.icon;
    const QString id = c.id.toLower();
    if (id.contains(QStringLiteral("import"))) return IconId::Import;
    if (id.contains(QStringLiteral("export"))) return IconId::Export;
    if (id.contains(QStringLiteral("open"))) return IconId::FolderOpen;
    if (id.contains(QStringLiteral("save"))) return IconId::Save;
    if (id.contains(QStringLiteral("sql"))) return IconId::SqlTerminal;
    if (id.contains(QStringLiteral("diff"))) return IconId::TableDiff;
    if (id.contains(QStringLiteral("analysis"))) return IconId::Table;
    if (id.contains(QStringLiteral("theme"))) {
        return ThemeManager::instance().mode() == ThemeMode::Dark ? IconId::Sun : IconId::Moon;
    }
    if (id.contains(QStringLiteral("hier"))) return IconId::Hierarchy;
    if (id.startsWith(QStringLiteral("rel_"))) return IconId::Table;
    if (id.startsWith(QStringLiteral("sheet_"))) return IconId::Sheet;
    if (id.startsWith(QStringLiteral("step_"))) return IconId::Sliders;
    return IconId::Command;
}

} // namespace

CommandPalette::CommandPalette(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("命令面板"));
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setModal(true);
    setFixedWidth(680);
    setMinimumHeight(440);
    setMaximumHeight(540);

    // 外边距为柔和弥散投影预留渲染空间
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(18, 16, 18, 22);

    auto* frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("paletteFrame"));
    auto* shadow = new QGraphicsDropShadowEffect(frame);
    shadow->setBlurRadius(36);
    shadow->setOffset(0, 12);
    shadow->setColor(QColor(0, 0, 0, 72));
    frame->setGraphicsEffect(shadow);

    auto* lay = new QVBoxLayout(frame);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    // 48px 大搜索栏（左侧矢量放大镜 + 无框大字输入框 + Esc 键帽）
    auto* searchBar = new QWidget(frame);
    searchBar->setObjectName(QStringLiteral("paletteSearchBar"));
    searchBar->setFixedHeight(50);
    auto* topRow = new QHBoxLayout(searchBar);
    topRow->setContentsMargins(16, 0, 14, 0);
    topRow->setSpacing(10);

    searchIcon_ = new QLabel(searchBar);
    searchIcon_->setFixedSize(18, 18);
    searchIcon_->setAlignment(Qt::AlignCenter);

    searchEdit_ = new QLineEdit(searchBar);
    searchEdit_->setObjectName(QStringLiteral("paletteSearch"));
    searchEdit_->setPlaceholderText(
        QStringLiteral("搜索命令、数据表、分析工作表、步骤或视图模式…"));
    searchEdit_->setFrame(false);
    searchEdit_->installEventFilter(this);

    auto* escKbd = new QLabel(QStringLiteral("ESC"), searchBar);
    escKbd->setObjectName(QStringLiteral("paletteKbd"));

    topRow->addWidget(searchIcon_);
    topRow->addWidget(searchEdit_, 1);
    topRow->addWidget(escKbd);
    lay->addWidget(searchBar);

    listWidget_ = new QListWidget(frame);
    listWidget_->setObjectName(QStringLiteral("paletteList"));
    listWidget_->setFrameShape(QFrame::NoFrame);
    listWidget_->setUniformItemSizes(false);
    listWidget_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    listWidget_->installEventFilter(this);
    lay->addWidget(listWidget_, 1);

    auto* footer = new QWidget(frame);
    footer->setObjectName(QStringLiteral("paletteFooter"));
    footer->setFixedHeight(32);
    auto* fLay = new QHBoxLayout(footer);
    fLay->setContentsMargins(16, 0, 16, 0);
    hintLabel_ = new QLabel(QStringLiteral("↑/↓ 选择 · ⏎ 执行 · Esc 关闭"), footer);
    hintLabel_->setObjectName(QStringLiteral("paletteHint"));
    fLay->addWidget(hintLabel_);
    fLay->addStretch(1);
    auto* brandHint = new QLabel(QStringLiteral("Aurry 快速命令"), footer);
    brandHint->setObjectName(QStringLiteral("paletteHint"));
    fLay->addWidget(brandHint);
    lay->addWidget(footer);

    outer->addWidget(frame);

    connect(searchEdit_, &QLineEdit::textChanged, this, &CommandPalette::rebuildList);
    connect(listWidget_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (!item) return;
        triggerIndex(listWidget_->row(item));
    });
    connect(listWidget_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        triggerIndex(listWidget_->row(item));
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    applyTheme();
}

void CommandPalette::setCommands(std::vector<PaletteCommand> commands) {
    commands_ = std::move(commands);
    rebuildList(searchEdit_->text());
}

void CommandPalette::positionOverParent() {
    if (parentWidget()) {
        const QPoint topLeft = parentWidget()->mapToGlobal(QPoint(0, 0));
        const int x = topLeft.x() + (parentWidget()->width() - width()) / 2;
        const int y = topLeft.y() + std::max(58, parentWidget()->height() / 7);
        move(x, y);
    }
}

void CommandPalette::openPalette() {
    searchEdit_->clear();
    rebuildList({});
    positionOverParent();
    searchEdit_->setFocus();
    exec();
}

void CommandPalette::setFilterText(const QString& text) {
    searchEdit_->setText(text);
}

int CommandPalette::filteredCount() const {
    return static_cast<int>(filteredIndices_.size());
}

QStringList CommandPalette::filteredCommandIds() const {
    QStringList ids;
    ids.reserve(static_cast<qsizetype>(filteredIndices_.size()));
    for (size_t idx : filteredIndices_) {
        ids.append(commands_[idx].id);
    }
    return ids;
}

bool CommandPalette::triggerIndex(int row) {
    if (row < 0 || static_cast<size_t>(row) >= filteredIndices_.size()) {
        return false;
    }
    const auto action = commands_[filteredIndices_[static_cast<size_t>(row)]].action;
    accept();
    if (action) {
        action();
    }
    return true;
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            reject();
            return true;
        }
        if (watched == searchEdit_) {
            if (ke->key() == Qt::Key_Down) {
                int next = std::min(listWidget_->count() - 1, listWidget_->currentRow() + 1);
                if (next >= 0) listWidget_->setCurrentRow(next);
                return true;
            }
            if (ke->key() == Qt::Key_Up) {
                int prev = std::max(0, listWidget_->currentRow() - 1);
                if (listWidget_->count() > 0) listWidget_->setCurrentRow(prev);
                return true;
            }
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                int cur = listWidget_->currentRow();
                if (cur < 0 && listWidget_->count() > 0) cur = 0;
                return triggerIndex(cur);
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPalette::rebuildList(const QString& query) {
    struct Scored {
        size_t idx;
        int score;
    };
    std::vector<Scored> scored;
    scored.reserve(commands_.size());

    for (size_t i = 0; i < commands_.size(); ++i) {
        const auto& c = commands_[i];
        const QString hay =
            c.title + QLatin1Char(' ') + c.category + QLatin1Char(' ') + c.subtitle +
            QLatin1Char(' ') + c.keywords;
        int s = studio::fuzzyScore(query, hay);
        if (s >= 0) {
            int ts = studio::fuzzyScore(query, c.title);
            if (ts >= 0) s += ts;
            scored.push_back({i, s});
        }
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const Scored& a, const Scored& b) { return a.score > b.score; });

    listWidget_->clear();
    filteredIndices_.clear();
    const auto& p = ThemeManager::instance().palette();
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);
    const QString kbdBg = dark ? QStringLiteral("#222836") : QStringLiteral("#F3F4F7");
    const QString kbdBorder = dark ? QStringLiteral("#323A4D") : QStringLiteral("#DDE0E8");

    for (const auto& sc : scored) {
        filteredIndices_.push_back(sc.idx);
        const auto& c = commands_[sc.idx];

        auto* item = new QListWidgetItem(listWidget_);
        item->setSizeHint(QSize(0, c.subtitle.isEmpty() ? 40 : 48));

        auto* rowWidget = new QWidget(listWidget_);
        rowWidget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto* rowLay = new QHBoxLayout(rowWidget);
        rowLay->setContentsMargins(12, 4, 12, 4);
        rowLay->setSpacing(10);

        auto* iconLbl = new QLabel(rowWidget);
        iconLbl->setFixedSize(26, 26);
        iconLbl->setAlignment(Qt::AlignCenter);
        iconLbl->setPixmap(renderIconPixmap(inferCommandIcon(c), p.text_secondary, 15, 1.55));
        iconLbl->setStyleSheet(
            QStringLiteral("background:%1; border-radius:6px;").arg(p.bg_subtle.name()));

        auto* textCol = new QVBoxLayout();
        textCol->setContentsMargins(0, 0, 0, 0);
        textCol->setSpacing(1);
        auto* titleLbl = new QLabel(c.title, rowWidget);
        titleLbl->setStyleSheet(
            QStringLiteral("color:%1; font-size:13px; font-weight:500; background:transparent;")
                .arg(p.text_primary.name()));
        textCol->addWidget(titleLbl);
        if (!c.subtitle.isEmpty()) {
            auto* subLbl = new QLabel(c.subtitle, rowWidget);
            subLbl->setStyleSheet(
                QStringLiteral("color:%1; font-size:11px; background:transparent;")
                    .arg(p.text_muted.name()));
            textCol->addWidget(subLbl);
        }

        auto* catLbl = new QLabel(c.category, rowWidget);
        catLbl->setStyleSheet(
            QStringLiteral("color:%1; font-size:11px; font-weight:500; background:transparent;")
                .arg(p.text_muted.name()));

        rowLay->addWidget(iconLbl);
        rowLay->addLayout(textCol, 1);
        rowLay->addWidget(catLbl);

        if (!c.shortcutHint.isEmpty()) {
            auto* kbd = new QLabel(c.shortcutHint, rowWidget);
            kbd->setStyleSheet(
                QStringLiteral("background:%1; color:%2; border:1px solid %3; border-radius:5px; "
                               "padding:2px 7px; font-size:11px; font-weight:600;")
                    .arg(kbdBg, p.text_secondary.name(), kbdBorder));
            rowLay->addWidget(kbd);
        }

        listWidget_->addItem(item);
        listWidget_->setItemWidget(item, rowWidget);
    }

    if (listWidget_->count() > 0) {
        listWidget_->setCurrentRow(0);
    }
    hintLabel_->setText(
        QStringLiteral("共 %1 项匹配 · ↑/↓ 选择 · ⏎ 执行 · Esc 关闭")
            .arg(filteredIndices_.size()));
}

void CommandPalette::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);
    const QString kbdBg = dark ? QStringLiteral("#222836") : QStringLiteral("#F3F4F7");
    const QString kbdBorder = dark ? QStringLiteral("#323A4D") : QStringLiteral("#DDE0E8");

    if (searchIcon_) {
        searchIcon_->setPixmap(renderIconPixmap(IconId::Search, p.text_muted, 17, 1.65));
    }

    QString qss = QStringLiteral(R"(
QFrame#paletteFrame { background:%BG_SURFACE%; border:1px solid %BORDER_STRONG%; border-radius:12px; }
QWidget#paletteSearchBar { background:transparent; border-bottom:1px solid %BORDER_HAIRLINE%; }
QLineEdit#paletteSearch { background:transparent; color:%TEXT_PRIMARY%; border:none; padding:4px 2px; font-size:15px; font-weight:400; }
QLabel#paletteKbd { background:%KBD_BG%; color:%TEXT_SECONDARY%; border:1px solid %KBD_BORDER%; border-radius:5px; padding:2px 6px; font-size:10px; font-weight:600; }
QListWidget#paletteList { background:transparent; border:none; outline:none; padding:6px 8px; }
QListWidget#paletteList::item { border-radius:7px; margin:1px 0px; }
QListWidget#paletteList::item:selected { background:%ACCENT_SUBTLE%; }
QListWidget#paletteList::item:hover { background:%BG_HOVER%; }
QWidget#paletteFooter { background:%BG_CANVAS%; border-top:1px solid %BORDER_HAIRLINE%; border-bottom-left-radius:12px; border-bottom-right-radius:12px; }
QLabel#paletteHint { color:%TEXT_MUTED%; font-size:11px; background:transparent; }
)");
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BORDER_STRONG%"), p.border_strong.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%KBD_BG%"), kbdBg);
    qss.replace(QStringLiteral("%TEXT_SECONDARY%"), p.text_secondary.name());
    qss.replace(QStringLiteral("%KBD_BORDER%"), kbdBorder);
    qss.replace(QStringLiteral("%ACCENT_SUBTLE%"), p.accent_subtle.name());
    qss.replace(QStringLiteral("%BG_HOVER%"), p.bg_hover.name());
    qss.replace(QStringLiteral("%BG_CANVAS%"), p.bg_canvas.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    setStyleSheet(qss);
    rebuildList(searchEdit_->text());
}

} // namespace aurry::ui
