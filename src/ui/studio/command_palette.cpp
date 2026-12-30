#include "ui/studio/command_palette.hpp"

#include "ui/common/hidpi_paint.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace aurry::ui {

namespace {

constexpr int kRoleFilteredIdx = Qt::UserRole;
constexpr int kRoleTitle = Qt::UserRole + 1;
constexpr int kRoleSubtitle = Qt::UserRole + 2;
constexpr int kRoleShortcut = Qt::UserRole + 3;
constexpr int kRoleIconId = Qt::UserRole + 4;
constexpr int kRoleCategory = Qt::UserRole + 5;
constexpr int kRoleShowCategory = Qt::UserRole + 6;

const std::array<QString, 5>& scopeTabLabels() {
    static const std::array<QString, 5> kLabels = {
        QStringLiteral("全部"),
        QStringLiteral("操作"),
        QStringLiteral("数据表"),
        QStringLiteral("工作表"),
        QStringLiteral("步骤"),
    };
    return kLabels;
}

QString normalizeScopeKey(const QString& scope) {
    const QString trimmed = scope.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral("全部")) {
        return {};
    }
    return trimmed;
}

int scopeIndexForKey(const QString& scopeKey) {
    if (scopeKey.isEmpty()) return 0;
    const auto& labels = scopeTabLabels();
    for (int i = 1; i < static_cast<int>(labels.size()); ++i) {
        if (labels[static_cast<size_t>(i)] == scopeKey) return i;
    }
    return -1;
}

bool isTableCommand(const PaletteCommand& c) {
    return c.category == QStringLiteral("数据表") || c.id.startsWith(QStringLiteral("rel_"));
}

bool isSheetCommand(const PaletteCommand& c) {
    return c.category == QStringLiteral("工作表") || c.id.startsWith(QStringLiteral("sheet_"));
}

bool isStepCommand(const PaletteCommand& c) {
    return c.category == QStringLiteral("步骤") || c.id.startsWith(QStringLiteral("step_"));
}

bool commandMatchesScope(const PaletteCommand& c, const QString& activeScope) {
    if (activeScope.isEmpty()) return true;
    if (activeScope == QStringLiteral("数据表")) return isTableCommand(c);
    if (activeScope == QStringLiteral("工作表")) return isSheetCommand(c);
    if (activeScope == QStringLiteral("步骤")) return isStepCommand(c);
    if (activeScope == QStringLiteral("操作")) {
        return !isTableCommand(c) && !isSheetCommand(c) && !isStepCommand(c);
    }
    return c.category == activeScope;
}

IconId inferCommandIcon(const PaletteCommand& c) {
    if (c.icon.has_value()) return *c.icon;
    const QString id = c.id.toLower();
    if (id.contains(QStringLiteral("import"))) return IconId::LocalImport;
    if (id.contains(QStringLiteral("export"))) return IconId::Export;
    if (id.contains(QStringLiteral("open"))) return IconId::FolderOpen;
    if (id.contains(QStringLiteral("save"))) return IconId::Save;
    if (id.contains(QStringLiteral("sql"))) return IconId::SqlTerminal;
    if (id.contains(QStringLiteral("diff"))) return IconId::TableDiff;
    if (id.contains(QStringLiteral("analysis"))) return IconId::Table;
    if (id.contains(QStringLiteral("hier"))) return IconId::Hierarchy;
    if (id.startsWith(QStringLiteral("rel_"))) return IconId::Table;
    if (id.startsWith(QStringLiteral("sheet_"))) return IconId::Sheet;
    if (id.startsWith(QStringLiteral("step_"))) return IconId::Sliders;
    return IconId::Command;
}

// 保证每条命令均具备克制、统一节奏的第二行副标题（绝不出现空行与单行碰撞）
QString inferCommandSubtitle(const PaletteCommand& c) {
    if (!c.subtitle.trimmed().isEmpty()) {
        // 统一修正可能遗漏的 CJK + 数字半角空格（例如 "2步" -> "2 步"）
        QString s = c.subtitle.trimmed();
        if (s.endsWith(QStringLiteral("步")) && s.size() >= 2 && s[s.size() - 2].isDigit()) {
            s.insert(s.size() - 1, QLatin1Char(' '));
        }
        return s;
    }

    const QString id = c.id.toLower();
    if (id == QStringLiteral("view_analysis")) {
        return QStringLiteral("返回非破坏性流水线网格与探索性图表画布");
    }
    if (id == QStringLiteral("view_sql") || id == QStringLiteral("sql")) {
        return QStringLiteral("打开多标签 DuckDB SQL 编辑器与执行计划剖析");
    }
    if (id == QStringLiteral("view_diff")) {
        return QStringLiteral("按主键逐行比对两张数据表的增删改差异");
    }
    if (id == QStringLiteral("toggle_catalog")) {
        return QStringLiteral("显示或隐藏左侧数据表、外部视图与工作表目录");
    }
    if (id == QStringLiteral("toggle_inspector")) {
        return QStringLiteral("显示或隐藏右侧步骤详情、编译 SQL 与列画像面板");
    }
    if (id == QStringLiteral("toggle_chart")) {
        return QStringLiteral("在当前分析工作表下方展开或收起探索性图表");
    }
    if (id == QStringLiteral("open_ws")) {
        return QStringLiteral("从本地磁盘加载已保存的单文件分析工程");
    }
    if (id == QStringLiteral("save_ws")) {
        return QStringLiteral("将全部工作表、流水线与视图状态写入单文件工程");
    }
    if (id == QStringLiteral("toggle_sep")) {
        return QStringLiteral("开启或关闭表格数值与统计读数的千分位分隔符");
    }
    if (id == QStringLiteral("manage_hier")) {
        return QStringLiteral("配置多列路径或日期年季月日下钻维度层级");
    }
    if (id == QStringLiteral("step_0")) {
        return QStringLiteral("筛选显示列、调整列序或执行类型转换与文本清洗");
    }
    if (id == QStringLiteral("step_1")) {
        return QStringLiteral("构建 AND / OR / NOT 条件树或粘贴批量 IN 列表");
    }
    if (id == QStringLiteral("step_2")) {
        return QStringLiteral("编写派生公式、CASE WHEN 分支或可视化窗口函数");
    }
    if (id == QStringLiteral("step_3")) {
        return QStringLiteral("配置 GROUP BY 分组汇总、ROLLUP 小计或透视表");
    }
    if (id == QStringLiteral("step_4")) {
        return QStringLiteral("多表关联实时扇出预检或 UNION / INTERSECT 集合运算");
    }
    if (id == QStringLiteral("step_5")) {
        return QStringLiteral("按键列去重、筛查重复记录或执行固定种子抽样");
    }
    if (id == QStringLiteral("step_6")) {
        return QStringLiteral("配置多键排序规则以及 LIMIT / Top-N / Bottom-N 切片");
    }
    if (id == QStringLiteral("step_7")) {
        return QStringLiteral("基于 _prev 编写自定义 DuckDB SQL 流水线节点");
    }
    if (isTableCommand(c)) {
        return QStringLiteral("基于此数据表新建分析工作表");
    }
    if (isSheetCommand(c)) {
        return QStringLiteral("切换至该分析工作表并定位当前流水线");
    }
    if (isStepCommand(c)) {
        return QStringLiteral("向当前工作表追加非破坏性流水线转换步骤");
    }
    const QString cat = c.category.trimmed().isEmpty() ? QStringLiteral("操作") : c.category.trimmed();
    return QStringLiteral("%1 · 按回车立即执行").arg(cat);
}

class PaletteItemDelegate final : public QStyledItemDelegate {
public:
    explicit PaletteItemDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return QSize(0, 46);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const qreal dpr = painterDpr(*painter);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        const bool selected = (option.state & QStyle::State_Selected) != 0;
        const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
        const QRectF rowRect = QRectF(option.rect).adjusted(8.0, 1.0, -8.0, -1.0);

        // v5 Zero-Colored-Stripe Craft Law: Raycast/Linear neutral elevated capsule (ZERO 2px blue left rail!)
        if (selected) {
            const QRectF snapped = snapStrokeRect(rowRect, dpr, 1.0);
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->setBrush(p.bg_hover);
            painter->drawRoundedRect(snapped, 7.0, 7.0);
        } else if (hovered) {
            QColor wash = p.bg_hover;
            wash.setAlpha(120);
            painter->setPen(Qt::NoPen);
            painter->setBrush(wash);
            painter->drawRoundedRect(rowRect, 7.0, 7.0);
        }

        // Left: bare 15px monochrome outline glyph (ZERO tinted icon square, ZERO loud blue icon)
        const auto iconId = static_cast<IconId>(index.data(kRoleIconId).toInt());
        const QPixmap pm =
            renderIconPixmap(iconId, selected ? p.text_primary : p.text_secondary, 15, 1.55);
        painter->drawPixmap(QPointF(rowRect.left() + 12.0, rowRect.center().y() - 7.5), pm);

        // Right-to-left: crisp 11px mono shortcut (or subtle ⏎ cap on selected row) + quiet 12px category label
        int rightEdge = static_cast<int>(rowRect.right()) - 12;
        const QString shortcut = index.data(kRoleShortcut).toString();
        const QString capText = !shortcut.isEmpty()
                                    ? shortcut
                                    : (selected ? QStringLiteral("⏎") : QString());
        if (!capText.isEmpty()) {
            QFont kf = tm.monoFont(11.0, false);
            kf.setWeight(QFont::Medium);
            const QFontMetrics kfm(kf);
            const int kw = shortcut.isEmpty()
                               ? 22
                               : std::max(26, kfm.horizontalAdvance(capText) + 12);
            const QRectF kRect(rightEdge - kw, rowRect.center().y() - 10.0, kw, 20.0);
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->setBrush(p.bg_surface);
            painter->drawRoundedRect(snapStrokeRect(kRect, dpr, 1.0), 4.0, 4.0);
            painter->setFont(kf);
            painter->setPen(selected ? p.text_secondary : p.text_muted);
            painter->drawText(kRect, Qt::AlignCenter, capText);
            rightEdge = static_cast<int>(kRect.left()) - 10;
        }

        const bool showCat = index.data(kRoleShowCategory).toBool();
        const QString category = index.data(kRoleCategory).toString();
        if (showCat && !category.isEmpty()) {
            const QFont cf = tm.captionFont(12);
            const QFontMetrics cfm(cf);
            const int cw = cfm.horizontalAdvance(category);
            if (rightEdge - cw > static_cast<int>(rowRect.left()) + 220) {
                painter->setFont(cf);
                painter->setPen(p.text_muted);
                painter->drawText(
                    QRect(rightEdge - cw, static_cast<int>(rowRect.top()), cw + 2,
                          static_cast<int>(rowRect.height())),
                    Qt::AlignRight | Qt::AlignVCenter, category);
                rightEdge -= (cw + 12);
            }
        }

        // Center 2-Line Structured Typography: Line 1 13px Medium/DemiBold + Line 2 12px muted
        const int textLeft = static_cast<int>(rowRect.left()) + 38;
        const int availW = std::max(60, rightEdge - textLeft);

        const QString title = index.data(kRoleTitle).toString();
        const QString subtitle = index.data(kRoleSubtitle).toString();

        const QFont tf = tm.uiFont(13, selected ? QFont::DemiBold : QFont::Medium);
        const QFontMetrics tfm(tf);
        painter->setFont(tf);
        painter->setPen(p.text_primary);
        painter->drawText(
            QRect(textLeft, static_cast<int>(rowRect.top()) + 5, availW, 18),
            Qt::AlignLeft | Qt::AlignVCenter,
            tfm.elidedText(title, Qt::ElideRight, availW));

        const QFont sf = tm.captionFont(12);
        const QFontMetrics sfm(sf);
        painter->setFont(sf);
        painter->setPen(p.text_muted);
        painter->drawText(
            QRect(textLeft, static_cast<int>(rowRect.top()) + 23, availW, 16),
            Qt::AlignLeft | Qt::AlignVCenter,
            sfm.elidedText(subtitle, Qt::ElideRight, availW));

        painter->restore();
    }
};

} // namespace

CommandPalette::CommandPalette(QWidget* parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("aurryCommandPalette"));
    setAttribute(Qt::WA_StyledBackground, false);
    setAttribute(Qt::WA_TranslucentBackground, true);

    // 560px Concentric 12px Inline Anchored Dropdown + 12px soft shadow gutter = 584px
    resize(584, 464);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(12, 12, 12, 12);
    outer->setSpacing(0);

    // 50px Search Bar (16px monochrome Search + 15px crisp borderless input + 11px mono ESC)
    searchBar_ = new QWidget(this);
    searchBar_->setObjectName(QStringLiteral("paletteSearchBar"));
    searchBar_->setFixedHeight(50);
    auto* topRow = new QHBoxLayout(searchBar_);
    topRow->setContentsMargins(18, 0, 14, 0);
    topRow->setSpacing(10);

    searchIcon_ = new QLabel(searchBar_);
    searchIcon_->setFixedSize(16, 16);
    searchIcon_->setAlignment(Qt::AlignCenter);

    searchEdit_ = new QLineEdit(searchBar_);
    searchEdit_->setObjectName(QStringLiteral("paletteSearch"));
    searchEdit_->setFont(ThemeManager::instance().uiFont(15));
    searchEdit_->setPlaceholderText(QStringLiteral("搜索命令、数据表、分析工作表或步骤…"));
    searchEdit_->setFrame(false);
    searchEdit_->installEventFilter(this);

    escKbd_ = new QLabel(QStringLiteral("ESC"), searchBar_);
    escKbd_->setObjectName(QStringLiteral("paletteKbd"));
    escKbd_->setFixedHeight(20);
    escKbd_->setAlignment(Qt::AlignCenter);
    escKbd_->setFont(ThemeManager::instance().monoFont(11.0, false));

    topRow->addWidget(searchIcon_);
    topRow->addWidget(searchEdit_, 1);
    topRow->addWidget(escKbd_, 0, Qt::AlignVCenter);
    outer->addWidget(searchBar_);

    // 34px Elevated Tonal Pill Scope Tabs (全部 | 操作 | 数据表 | 工作表 | 步骤 — ZERO underline!)
    scopeWrap_ = new QWidget(this);
    scopeWrap_->setObjectName(QStringLiteral("paletteScopeWrap"));
    scopeWrap_->setFixedHeight(34);
    auto* scopeLay = new QHBoxLayout(scopeWrap_);
    scopeLay->setContentsMargins(6, 0, 6, 0);
    scopeLay->setSpacing(0);

    scopeBar_ = new AurryTabBar(AurryTabBar::Variant::Pill, scopeWrap_);
    scopeBar_->setFixedHeight(34);
    {
        std::vector<AurryTabBar::TabItem> tabs;
        tabs.reserve(scopeTabLabels().size());
        for (const QString& lbl : scopeTabLabels()) {
            tabs.push_back({lbl, QString(), false});
        }
        scopeBar_->setTabs(tabs);
    }
    scopeLay->addWidget(scopeBar_, 1);
    outer->addWidget(scopeWrap_);

    listWidget_ = new QListWidget(this);
    listWidget_->setObjectName(QStringLiteral("paletteList"));
    listWidget_->setFrameShape(QFrame::NoFrame);
    listWidget_->setUniformItemSizes(true);
    listWidget_->setMouseTracking(true);
    listWidget_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    listWidget_->setItemDelegate(new PaletteItemDelegate(listWidget_));
    listWidget_->installEventFilter(this);
    outer->addWidget(listWidget_, 1);

    // 30px Quiet Footer (12px text_muted: count left + plain typographic hints right)
    footer_ = new QWidget(this);
    footer_->setObjectName(QStringLiteral("paletteFooter"));
    footer_->setFixedHeight(30);
    auto* fLay = new QHBoxLayout(footer_);
    fLay->setContentsMargins(18, 0, 18, 0);
    fLay->setSpacing(12);

    countLabel_ = new QLabel(QStringLiteral("共 0 项"), footer_);
    countLabel_->setObjectName(QStringLiteral("paletteCount"));
    countLabel_->setFont(ThemeManager::instance().captionFont(12));

    hintLabel_ = new QLabel(
        QStringLiteral("↑↓ 选择  ·  Tab 分类  ·  ⏎ 执行  ·  ESC 关闭"), footer_);
    hintLabel_->setObjectName(QStringLiteral("paletteHint"));
    hintLabel_->setFont(ThemeManager::instance().captionFont(12));

    fLay->addWidget(countLabel_);
    fLay->addStretch(1);
    fLay->addWidget(hintLabel_);
    outer->addWidget(footer_);

    connect(scopeBar_, &AurryTabBar::currentChanged, this, [this](int idx) {
        const auto& labels = scopeTabLabels();
        if (idx >= 0 && idx < static_cast<int>(labels.size())) {
            activeScope_ = (idx == 0) ? QString() : labels[static_cast<size_t>(idx)];
            rebuildList(searchEdit_->text());
        }
    });
    connect(searchEdit_, &QLineEdit::textChanged, this, &CommandPalette::rebuildList);
    connect(listWidget_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (!item) return;
        triggerIndex(item->data(kRoleFilteredIdx).toInt());
    });
    connect(listWidget_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        triggerIndex(item->data(kRoleFilteredIdx).toInt());
    });

    applyTheme();
    hide();
}

CommandPalette::~CommandPalette() {
    removeDismissFilters();
}

void CommandPalette::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF cardRect = QRectF(rect()).adjusted(12.0, 12.0, -12.0, -12.0);
    paintFloatingSheet(p, cardRect, 12.0, true, false);

    // Subtle bg_subtle rounded bottom strip for the 30px quiet footer inside 12px cardRect
    const auto& pal = ThemeManager::instance().palette();
    const QRectF footRect(cardRect.left() + 1.0, cardRect.bottom() - 30.0,
                          std::max(0.0, cardRect.width() - 2.0), 29.0);
    if (footRect.width() > 4.0 && footRect.height() > 4.0) {
        constexpr qreal kBr = 11.0;
        QPainterPath fp;
        fp.moveTo(footRect.left(), footRect.top());
        fp.lineTo(footRect.right(), footRect.top());
        fp.lineTo(footRect.right(), footRect.bottom() - kBr);
        fp.quadTo(footRect.bottomRight(), QPointF(footRect.right() - kBr, footRect.bottom()));
        fp.lineTo(footRect.left() + kBr, footRect.bottom());
        fp.quadTo(footRect.bottomLeft(), QPointF(footRect.left(), footRect.bottom() - kBr));
        fp.closeSubpath();

        p.setPen(Qt::NoPen);
        p.setBrush(pal.bg_subtle);
        p.drawPath(fp);

        drawSnappedHorizontalRule(p, footRect.left(), footRect.right(), footRect.top(),
                                  pal.border_hairline, 1.0);
    }
}

void CommandPalette::hideEvent(QHideEvent* event) {
    removeDismissFilters();
    QWidget::hideEvent(event);
}

void CommandPalette::setCommands(std::vector<PaletteCommand> commands) {
    commands_ = std::move(commands);
    rebuildList(searchEdit_->text());
}

void CommandPalette::setScopeFilter(const QString& scope) {
    const QString norm = normalizeScopeKey(scope);
    activeScope_ = norm;
    const int idx = scopeIndexForKey(norm);
    if (scopeBar_ && idx >= 0) {
        QSignalBlocker block(scopeBar_);
        scopeBar_->setCurrentIndex(idx, false);
    }
    rebuildList(searchEdit_->text());
}

QString CommandPalette::activeScopeFilter() const {
    return activeScope_;
}

void CommandPalette::openPalette() {
    openAnchoredTo(anchor_, hostWindow_ ? hostWindow_.data() : parentWidget());
}

void CommandPalette::openAnchoredTo(QWidget* anchor, QWidget* hostWindow) {
    if (anchor) anchor_ = anchor;
    if (hostWindow) {
        hostWindow_ = hostWindow;
    } else if (parentWidget()) {
        hostWindow_ = parentWidget();
    }
    if (hostWindow_ && parentWidget() != hostWindow_) {
        setParent(hostWindow_);
    }

    if (QWidget* fw = QApplication::focusWidget();
        fw && fw != this && !isAncestorOf(fw)) {
        previousFocus_ = fw;
    }

    setScopeFilter({});
    searchEdit_->clear();
    rebuildList({});
    repositionToAnchor();
    installDismissFilters();
    show();
    raise();
    searchEdit_->setFocus(Qt::ShortcutFocusReason);
}

void CommandPalette::closePalette() {
    removeDismissFilters();
    const bool wasVisible = isVisible();
    hide();
    QPointer<QWidget> prev = previousFocus_;
    previousFocus_.clear();
    if (prev && prev->isVisible() && prev->isEnabled()) {
        prev->setFocus(Qt::OtherFocusReason);
    }
    if (wasVisible) {
        emit dismissed();
    }
}

void CommandPalette::repositionToAnchor() {
    QWidget* host = hostWindow_ ? hostWindow_.data() : parentWidget();
    if (!host) {
        resize(584, 464);
        return;
    }
    const QRect hostRect = host->rect();
    const int panelW = std::clamp(hostRect.width() - 24, 340, 584);
    int topY = 48;
    int leftX = hostRect.right() - panelW - 2;

    if (anchor_ && anchor_->isVisible()) {
        const QPoint anchorBL = anchor_->mapTo(host, QPoint(0, anchor_->height()));
        const QPoint anchorBR = anchor_->mapTo(host, QPoint(anchor_->width(), anchor_->height()));
        // Align card right edge (panel right - 12px shadow gutter) to anchor right edge
        leftX = anchorBR.x() - (panelW - 12);
        topY = anchorBL.y() - 6; // 6px visual gap between pill bottom and card top (12px gutter - 6px)
    }

    const int maxAvailH = std::max(280, hostRect.height() - topY - 12);
    const int panelH = std::min(464, maxAvailH);
    leftX = std::clamp(leftX, 4, std::max(4, hostRect.width() - panelW - 4));
    topY = std::clamp(topY, 4, std::max(4, hostRect.height() - panelH - 4));
    setGeometry(leftX, topY, panelW, panelH);
}

void CommandPalette::installDismissFilters() {
    if (filtersInstalled_) return;
    if (qApp) {
        qApp->installEventFilter(this);
    }
    if (hostWindow_) {
        hostWindow_->installEventFilter(this);
    }
    filtersInstalled_ = true;
}

void CommandPalette::removeDismissFilters() {
    if (!filtersInstalled_) return;
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (hostWindow_) {
        hostWindow_->removeEventFilter(this);
    }
    filtersInstalled_ = false;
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
    const auto& cmd = commands_[filteredIndices_[static_cast<size_t>(row)]];
    const QString cmdId = cmd.id;
    const auto action = cmd.action;
    closePalette();
    emit commandTriggered(cmdId);
    if (action) {
        action();
    }
    return true;
}

void CommandPalette::moveSelection(int delta) {
    const int n = listWidget_->count();
    if (n == 0) return;
    int cur = listWidget_->currentRow();
    if (cur < 0) {
        listWidget_->setCurrentRow(delta > 0 ? 0 : n - 1);
        return;
    }
    cur = std::clamp(cur + delta, 0, n - 1);
    listWidget_->setCurrentRow(cur);
}

void CommandPalette::cycleScope(int delta) {
    if (!scopeBar_ || scopeBar_->count() <= 0) return;
    const int n = scopeBar_->count();
    const int next = (scopeBar_->currentIndex() + delta + n) % n;
    scopeBar_->setCurrentIndex(next, true);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (hostWindow_ && watched == hostWindow_ && event->type() == QEvent::Resize) {
        if (isVisible()) {
            repositionToAnchor();
        }
        return false;
    }

    if (isVisible() && event->type() == QEvent::MouseButtonPress) {
        if (auto* w = qobject_cast<QWidget*>(watched)) {
            const bool insideSelf = (w == this || isAncestorOf(w));
            const bool insideAnchor = (anchor_ && (w == anchor_ || anchor_->isAncestorOf(w)));
            if (!insideSelf && !insideAnchor) {
                // Non-blocking collapse: let the click pass through so the grid remains interactive!
                closePalette();
            }
        }
        return false;
    }

    if (event->type() == QEvent::KeyPress &&
        (watched == searchEdit_ || watched == listWidget_ || watched == this)) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            closePalette();
            return true;
        }
        if (ke->key() == Qt::Key_Tab) {
            cycleScope((ke->modifiers() & Qt::ShiftModifier) ? -1 : +1);
            return true;
        }
        if (ke->key() == Qt::Key_Backtab) {
            cycleScope(-1);
            return true;
        }
        if (watched == searchEdit_) {
            if (ke->key() == Qt::Key_Down) {
                moveSelection(+1);
                return true;
            }
            if (ke->key() == Qt::Key_Up) {
                moveSelection(-1);
                return true;
            }
            if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
                if (auto* it = listWidget_->currentItem()) {
                    return triggerIndex(it->data(kRoleFilteredIdx).toInt());
                }
                if (!filteredIndices_.empty()) {
                    return triggerIndex(0);
                }
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void CommandPalette::rebuildList(const QString& query) {
    struct Scored {
        size_t idx;
        int score;
    };
    std::vector<Scored> scored;
    scored.reserve(commands_.size());

    const bool hasQuery = !query.trimmed().isEmpty();
    for (size_t i = 0; i < commands_.size(); ++i) {
        const auto& c = commands_[i];
        if (!commandMatchesScope(c, activeScope_)) continue;
        const QString sub = inferCommandSubtitle(c);
        const QString hay =
            c.title + QLatin1Char(' ') + c.category + QLatin1Char(' ') + sub +
            QLatin1Char(' ') + c.keywords;
        int s = studio::fuzzyScore(query, hay);
        if (s >= 0) {
            int ts = studio::fuzzyScore(query, c.title);
            if (ts >= 0) s += ts;
            scored.push_back({i, s});
        }
    }
    if (hasQuery) {
        std::stable_sort(scored.begin(), scored.end(),
                         [](const Scored& a, const Scored& b) { return a.score > b.score; });
    }

    listWidget_->clear();
    filteredIndices_.clear();

    const bool showCategory = activeScope_.isEmpty();
    for (const auto& sc : scored) {
        const int fIdx = static_cast<int>(filteredIndices_.size());
        filteredIndices_.push_back(sc.idx);
        const auto& c = commands_[sc.idx];

        auto* item = new QListWidgetItem(listWidget_);
        item->setData(kRoleFilteredIdx, fIdx);
        item->setData(kRoleTitle, c.title);
        item->setData(kRoleSubtitle, inferCommandSubtitle(c));
        item->setData(kRoleShortcut, c.shortcutHint);
        item->setData(kRoleCategory, c.category);
        item->setData(kRoleShowCategory, showCategory);
        item->setData(kRoleIconId, static_cast<int>(inferCommandIcon(c)));
        listWidget_->addItem(item);
    }

    if (listWidget_->count() > 0) {
        listWidget_->setCurrentRow(0);
    }

    if (activeScope_.isEmpty()) {
        countLabel_->setText(QStringLiteral("共 %1 项").arg(filteredIndices_.size()));
    } else {
        countLabel_->setText(
            QStringLiteral("%1 · 共 %2 项").arg(activeScope_).arg(filteredIndices_.size()));
    }
}

void CommandPalette::applyTheme() {
    const auto& p = ThemeManager::instance().palette();

    if (searchIcon_) {
        searchIcon_->setPixmap(renderIconPixmap(IconId::Search, p.text_muted, 16, 1.55));
    }

    QString qss = QStringLiteral(R"(
QWidget#aurryCommandPalette { background: transparent; border: none; }
QWidget#paletteSearchBar { background: transparent; border-bottom: 1px solid %BORDER_HAIRLINE%; }
QWidget#paletteScopeWrap { background: transparent; }
QLineEdit#paletteSearch { background: transparent; color: %TEXT_PRIMARY%; border: none; padding: 2px 0px; font-size: 15px; font-weight: 400; }
QLabel#paletteKbd { background: %BG_RECESSED%; color: %TEXT_MUTED%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 4px; padding: 0px 6px; font-size: 11px; font-weight: 500; }
QListWidget#paletteList { background: transparent; border: none; outline: none; padding: 4px 0px; }
QWidget#paletteFooter { background: transparent; }
QLabel#paletteCount, QLabel#paletteHint { color: %TEXT_MUTED%; font-size: 12px; background: transparent; }
)");
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%BG_RECESSED%"), p.bg_recessed.name());
    setStyleSheet(qss);
    update();
    if (listWidget_) listWidget_->viewport()->update();
}

} // namespace aurry::ui
