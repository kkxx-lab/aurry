#include "ui/studio/main_window.hpp"

#include "core/sql_utils.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/studio/command_palette.hpp"
#include "ui/studio/drill_bar.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/import_wizard.hpp"
#include "ui/studio/pipeline_panel.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/step_editors.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/studio/table_diff_view.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTextEdit>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aurry::ui {

namespace {

enum class CatalogItemKind : int {
    Group = 0,
    Table = 1,
    ExternalView = 2,
    Sheet = 3,
    Hierarchy = 4,
};

constexpr int kRoleKind = Qt::UserRole;
constexpr int kRoleId = Qt::UserRole + 1;
constexpr int kRoleMeta = Qt::UserRole + 2;
constexpr int kRoleActive = Qt::UserRole + 3;
constexpr int kRoleCount = Qt::UserRole + 4;

constexpr int kCatalogDefaultWidth = 232;
constexpr int kInspectorDefaultWidth = 304;
constexpr int kDrawerMinWindowWidth = 960;
constexpr int kDrawerAutoTuckCatalogThreshold = 1280;

// Tier 3 非模态右侧步骤编辑抽屉（位于统一 Folio 内，40px 紧凑顶栏锁死 Datum H1 = 90.5px，零冗余左描边）
class StepEditorDrawerHost final : public QWidget {
public:
    explicit StepEditorDrawerHost(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("stepEditorDrawerHost"));
        setMinimumWidth(400);
        setMaximumWidth(640);

        auto* lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);

        header_ = new AurrySheetHeader(IconId::Sliders, QStringLiteral("步骤编辑"), {}, this);
        header_->setCompactDrawerMode(true); // 40px 锁死 Datum H1 = 90.5px
        auto* headerTrail = new QWidget(header_);
        headerTrail->setObjectName(QStringLiteral("drawerHeaderTrail"));
        headerTrail->setStyleSheet(QStringLiteral("QWidget#drawerHeaderTrail { background:transparent; }"));
        auto* trailLay = new QHBoxLayout(headerTrail);
        trailLay->setContentsMargins(0, 0, 0, 0);
        trailLay->setSpacing(4);

        detachBtn_ = new QPushButton(headerTrail);
        detachBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
        detachBtn_->setFixedSize(28, 28);
        detachBtn_->setIconSize(QSize(13, 13));
        detachBtn_->setFocusPolicy(Qt::NoFocus); // #149：初始焦点永不落在头按钮，稳落主配置控件
        detachBtn_->setCursor(Qt::PointingHandCursor);
        detachBtn_->setToolTip(QStringLiteral("分离为独立浮层窗口"));
        trailLay->addWidget(detachBtn_);
        header_->setTrailingWidget(headerTrail);
        lay->addWidget(header_);

        bodyScroll_ = new QScrollArea(this);
        bodyScroll_->setObjectName(QStringLiteral("drawerBodyScroll"));
        bodyScroll_->setWidgetResizable(true);
        bodyScroll_->setFrameShape(QFrame::NoFrame);
        bodyScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        lay->addWidget(bodyScroll_, 1);

        footer_ = new AurrySheetFooter(QStringLiteral("应用步骤"), QStringLiteral("取消"), this);
        lay->addWidget(footer_);

        connect(header_, &AurrySheetHeader::closeRequested, this, [this]() {
            if (onCancel_) onCancel_();
        });
        connect(detachBtn_, &QPushButton::clicked, this, [this]() {
            if (onDetach_) onDetach_();
        });
        connect(footer_, &AurrySheetFooter::acceptRequested, this, [this]() {
            if (onApply_) onApply_();
        });
        connect(footer_, &AurrySheetFooter::cancelRequested, this, [this]() {
            if (onCancel_) onCancel_();
        });
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
                [this](ThemeMode) { applyTheme(); });

        applyTheme();
    }

    void setCallbacks(std::function<void()> onApply,
                      std::function<void()> onCancel,
                      std::function<void()> onDetach) {
        onApply_ = std::move(onApply);
        onCancel_ = std::move(onCancel);
        onDetach_ = std::move(onDetach);
    }

    void setEditor(std::unique_ptr<StepEditorWidget> editor) {
        clearEditor();
        if (!editor) return;
        StepEditorWidget* raw = editor.release();
        editor_ = raw;

        // 40px 紧凑顶栏隐藏副标题行，将副标题静默置入滚动体顶部（12px text_muted）
        auto* bodyWrap = new QWidget(bodyScroll_);
        bodyWrap->setObjectName(QStringLiteral("drawerBodyWrap"));
        auto* wrapLay = new QVBoxLayout(bodyWrap);
        wrapLay->setContentsMargins(0, 0, 0, 0);
        wrapLay->setSpacing(0);

        const QString sub = raw->headerSubtitle().trimmed();
        if (!sub.isEmpty()) {
            subtitleLabel_ = new QLabel(sub, bodyWrap);
            subtitleLabel_->setObjectName(QStringLiteral("drawerBodySubtitle"));
            subtitleLabel_->setWordWrap(true);
            subtitleLabel_->setFont(ThemeManager::instance().captionFont(12, false));
            subtitleLabel_->setContentsMargins(16, 8, 16, 2);
            wrapLay->addWidget(subtitleLabel_);
        }
        raw->setParent(bodyWrap);
        wrapLay->addWidget(raw, 1);
        bodyScroll_->setWidget(bodyWrap);

        header_->setIcon(studio::iconForStepKind(raw->stepKind()));
        header_->setTitle(raw->headerTitle());
        header_->setSubtitle(QString());
        footer_->primaryButton()->setText(raw->primaryActionLabel());
        fullStatusText_ = raw->statusText();
        updateElidedChrome();

        connect(raw, &StepEditorWidget::statusTextChanged, this, [this](const QString& text) {
            fullStatusText_ = text;
            updateElidedChrome();
        });
        connect(raw, &StepEditorWidget::submitRequested, this, [this]() {
            if (onApply_) onApply_();
        });
        applyTheme();
        raw->focusPrimaryField();
    }

    void clearEditor() {
        if (QWidget* old = bodyScroll_->takeWidget()) {
            old->hide();
            old->setParent(nullptr);
            old->deleteLater();
        }
        editor_ = nullptr;
        subtitleLabel_ = nullptr;
        fullStatusText_.clear();
    }

    [[nodiscard]] StepEditorWidget* editor() const noexcept { return editor_; }
    [[nodiscard]] bool isDirty() const noexcept { return editor_ && editor_->isDirty(); }
    [[nodiscard]] QPushButton* cancelAnchor() const noexcept {
        return footer_ ? footer_->cancelButton() : nullptr;
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        updateElidedChrome();
    }

    void paintEvent(QPaintEvent*) override {
        // B3 单一所有权：左侧 1px 细线由 sheetSplitter 独占绘制，自身仅铺 bg_surface
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_surface);
    }

private:
    void updateElidedChrome() {
        const int w = width() > 0 ? width() : 480;
        if (footer_ && footer_->statusLabel()) {
            const int btnsW = (footer_->cancelButton() ? footer_->cancelButton()->sizeHint().width() : 64) +
                              (footer_->primaryButton() ? footer_->primaryButton()->sizeHint().width() : 88);
            const int statusAvail = std::max(80, w - btnsW - 56);
            const QFontMetrics stFm(footer_->statusLabel()->font());
            const QString elidedSt = stFm.elidedText(fullStatusText_, Qt::ElideRight, statusAvail);
            footer_->setStatusText(elidedSt);
            footer_->statusLabel()->setToolTip(elidedSt != fullStatusText_ ? fullStatusText_ : QString());
        }
    }

    void applyTheme() {
        const auto& p = ThemeManager::instance().palette();
        if (detachBtn_) {
            detachBtn_->setIcon(renderIcon(IconId::Maximize, p.text_secondary, 13, 1.55));
        }
        if (bodyScroll_) {
            bodyScroll_->setStyleSheet(
                QStringLiteral(
                    "QScrollArea#drawerBodyScroll { background:%1; border:none; }"
                    "QWidget#drawerBodyWrap { background:%1; }")
                    .arg(p.bg_surface.name()));
        }
        if (subtitleLabel_) {
            subtitleLabel_->setStyleSheet(
                QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        }
        updateElidedChrome();
        update();
    }

    AurrySheetHeader* header_ = nullptr;
    QPushButton* detachBtn_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QPointer<QLabel> subtitleLabel_;
    AurrySheetFooter* footer_ = nullptr;
    QPointer<StepEditorWidget> editor_;
    QString fullStatusText_;
    std::function<void()> onApply_;
    std::function<void()> onCancel_;
    std::function<void()> onDetach_;
};

// 152px 宣纸拖放对开页（bg_surface + 1px 虚线 border_control；悬停/拖入切换普鲁士蓝实线 + 裸图标）
class PaperDropFolio final : public QWidget {
public:
    explicit PaperDropFolio(std::function<void()> onClick, QWidget* parent = nullptr)
        : QWidget(parent), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setFixedHeight(152);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setDragHover(bool on) {
        if (dragHover_ != on) {
            dragHover_ = on;
            update();
        }
    }

    [[nodiscard]] bool isHighlighted() const noexcept { return hovered_ || dragHover_; }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF r = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
        const bool active = hovered_ || dragHover_;
        painter.setBrush(active ? p.accent_subtle : p.bg_surface);
        QPen borderPen(active ? p.accent : p.border_control, active ? 1.25 : 1.0);
        if (!active) {
            borderPen.setStyle(Qt::CustomDashLine);
            borderPen.setDashPattern({4.0, 4.0});
        }
        painter.setPen(borderPen);
        painter.drawRoundedRect(r, 6.0, 6.0);
    }

    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        update();
        QWidget::leaveEvent(e);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onClick_) {
            onClick_();
            return;
        }
        QWidget::mousePressEvent(event);
    }

private:
    bool hovered_ = false;
    bool dragHover_ = false;
    std::function<void()> onClick_;
};

// 36px 瑞士无边框细线分隔动作行（零卡片堆砌，裸图标 + 13px 正文 + 静默右侧提示/快捷键）
class SwissActionRow final : public QWidget {
public:
    SwissActionRow(IconId icon, const QString& label, const QString& trailingHint,
                   bool trailingIsMono, bool drawBottomRule, std::function<void()> onClick,
                   QWidget* parent = nullptr)
        : QWidget(parent),
          icon_(icon),
          label_(label),
          trailingHint_(trailingHint),
          trailingIsMono_(trailingIsMono),
          drawBottomRule_(drawBottomRule),
          onClick_(std::move(onClick)) {
        setFixedHeight(36);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (hovered_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.bg_hover);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.0, 1.0, 0.0, -2.0), 5.0, 5.0);
        }

        if (drawBottomRule_) {
            painter.setPen(QPen(p.border_hairline, 1.0));
            painter.drawLine(QPointF(0.0, height() - 0.5), QPointF(width(), height() - 0.5));
        }

        const QColor icColor = hovered_ ? p.accent : p.text_secondary;
        const QPixmap pm = renderIconPixmap(icon_, icColor, 15, 1.55);
        painter.drawPixmap(8, (height() - 15) / 2, pm);

        QFont lf = tm.uiFont(13, hovered_ ? QFont::Medium : QFont::Normal);
        painter.setFont(lf);
        painter.setPen(p.text_primary);
        const int rightReserve = trailingHint_.isEmpty() ? 10 : 108;
        painter.drawText(QRect(32, 0, std::max(40, width() - 32 - rightReserve), height()),
                         Qt::AlignVCenter | Qt::AlignLeft, label_);

        if (!trailingHint_.isEmpty()) {
            QFont hf = trailingIsMono_ ? tm.monoFont(11.0, false) : tm.captionFont(12, false);
            painter.setFont(hf);
            painter.setPen(p.text_muted);
            painter.drawText(QRect(width() - rightReserve, 0, rightReserve - 8, height()),
                             Qt::AlignVCenter | Qt::AlignRight, trailingHint_);
        }
    }

    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        update();
        QWidget::leaveEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClick_) {
            onClick_();
            return;
        }
        QWidget::mousePressEvent(e);
    }

private:
    IconId icon_;
    QString label_;
    QString trailingHint_;
    bool trailingIsMono_ = false;
    bool drawBottomRule_ = true;
    bool hovered_ = false;
    std::function<void()> onClick_;
};

// 48px 瑞士编辑部数据表名录行（完整无截断表名 + 12px 等宽行列数 + 静默 分析→ / SQL / 对比）
class WelcomeLedgerRow final : public QWidget {
public:
    WelcomeLedgerRow(const QString& tableName,
                     const QString& metaText,
                     bool isExternalView,
                     bool drawBottomRule,
                     std::function<void()> onAnalyze,
                     std::function<void()> onSql,
                     std::function<void()> onDiff,
                     QWidget* parent = nullptr)
        : QWidget(parent),
          drawBottomRule_(drawBottomRule),
          onAnalyze_(std::move(onAnalyze)) {
        setFixedHeight(48);
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::PointingHandCursor);

        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();

        auto* lay = new QHBoxLayout(this);
        lay->setContentsMargins(6, 4, 4, 5);
        lay->setSpacing(10);

        auto* ic = new QLabel(this);
        ic->setFixedSize(16, 16);
        ic->setAlignment(Qt::AlignCenter);
        ic->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        ic->setPixmap(renderIconPixmap(
            isExternalView ? IconId::ExternalView : IconId::Table,
            p.text_secondary, 15, 1.55));

        auto* textCol = new QVBoxLayout();
        textCol->setContentsMargins(0, 0, 0, 0);
        textCol->setSpacing(1);

        // 完整无截断表名（13px SemiBold）
        auto* nameLbl = new QLabel(tableName, this);
        nameLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nameLbl->setFont(tm.uiFont(13, QFont::DemiBold));
        nameLbl->setToolTip(tableName);
        nameLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_primary.name()));

        auto* metaLbl = new QLabel(metaText, this);
        metaLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        metaLbl->setFont(tm.captionFont(12, false));
        metaLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));

        textCol->addStretch(1);
        textCol->addWidget(nameLbl);
        textCol->addWidget(metaLbl);
        textCol->addStretch(1);

        // 静默 分析 → 按钮（保留 property("welcomeTableChip") = true 契约）
        auto* analyzeBtn = new QPushButton(QStringLiteral("分析 →"), this);
        analyzeBtn->setProperty("welcomeTableChip", true);
        analyzeBtn->setCursor(Qt::PointingHandCursor);
        analyzeBtn->setFixedHeight(26);
        analyzeBtn->setFont(tm.captionFont(12, true));
        analyzeBtn->setStyleSheet(
            QStringLiteral(
                "QPushButton { background:transparent; color:%1; border:1px solid transparent; "
                "border-radius:5px; padding:0px 8px; font-size:12px; font-weight:600; min-height:0px; }"
                "QPushButton:hover { background:%2; border-color:%3; }")
                .arg(p.accent.name(), p.accent_subtle.name(), p.border_accent.name(QColor::HexArgb)));
        connect(analyzeBtn, &QPushButton::clicked, this, [this]() {
            if (onAnalyze_) onAnalyze_();
        });

        // 静默无边框 SQL 图标按钮
        auto* sqlBtn = new QPushButton(this);
        sqlBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
        sqlBtn->setFixedSize(26, 26);
        sqlBtn->setIconSize(QSize(13, 13));
        sqlBtn->setIcon(renderIcon(IconId::SqlTerminal, p.text_muted, 13, 1.55));
        sqlBtn->setCursor(Qt::PointingHandCursor);
        sqlBtn->setToolTip(QStringLiteral("在 SQL 工作台查询 %1").arg(tableName));
        connect(sqlBtn, &QPushButton::clicked, this, [fn = std::move(onSql)]() {
            if (fn) fn();
        });

        // 静默无边框 对比 图标按钮
        auto* diffBtn = new QPushButton(this);
        diffBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
        diffBtn->setFixedSize(26, 26);
        diffBtn->setIconSize(QSize(13, 13));
        diffBtn->setIcon(renderIcon(IconId::TableDiff, p.text_muted, 13, 1.55));
        diffBtn->setCursor(Qt::PointingHandCursor);
        diffBtn->setToolTip(QStringLiteral("将 %1 设为表对比基准表").arg(tableName));
        connect(diffBtn, &QPushButton::clicked, this, [fn = std::move(onDiff)]() {
            if (fn) fn();
        });

        lay->addWidget(ic, 0, Qt::AlignVCenter);
        lay->addLayout(textCol, 1);
        lay->addWidget(analyzeBtn, 0, Qt::AlignVCenter);
        lay->addWidget(sqlBtn, 0, Qt::AlignVCenter);
        lay->addWidget(diffBtn, 0, Qt::AlignVCenter);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (hovered_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.bg_hover);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.0, 2.0, 0.0, -3.0), 5.0, 5.0);
        }
        if (drawBottomRule_) {
            painter.setPen(QPen(p.border_hairline, 1.0));
            painter.drawLine(QPointF(0.0, height() - 0.5), QPointF(width(), height() - 0.5));
        }
    }

    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        update();
        QWidget::leaveEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onAnalyze_) {
            onAnalyze_();
            return;
        }
        QWidget::mousePressEvent(e);
    }

private:
    bool drawBottomRule_ = true;
    bool hovered_ = false;
    std::function<void()> onAnalyze_;
};

// 40px 左侧数据目录标题栏（y=51..91，底细线精确落于 y=90.5，与右侧 Folio Datum H1 严丝合缝）
class CatalogHeaderBar final : public QWidget {
public:
    explicit CatalogHeaderBar(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("catalogHeaderBar"));
        setFixedHeight(40);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_chrome);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.drawLine(QPointF(10.0, static_cast<qreal>(height()) - 0.5),
                         QPointF(static_cast<qreal>(width()) - 6.0, static_cast<qreal>(height()) - 0.5));
    }
};

// 30px 精致侧栏目录委托（12px 分组头、13px 行文、12px 中英空格计数、2px 普鲁士蓝左指示条、悬停 '+'）
class CatalogItemDelegate final : public QStyledItemDelegate {
public:
    explicit CatalogItemDelegate(QTreeWidget* tree) : QStyledItemDelegate(tree), tree_(tree) {}

    void setAnalysisModeActive(bool active) {
        if (analysisModeActive_ != active) {
            analysisModeActive_ = active;
            if (tree_ && tree_->viewport()) {
                tree_->viewport()->update();
            }
        }
    }

    [[nodiscard]] QRect plusButtonRect(const QRect& visualRect) const {
        const int vw = tree_->viewport()->width();
        return QRect(vw - 32, visualRect.top() + (visualRect.height() - 20) / 2, 20, 20);
    }

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        const auto kind = static_cast<CatalogItemKind>(index.data(kRoleKind).toInt());
        if (kind == CatalogItemKind::Group) {
            return QSize(196, 26);
        }
        return QSize(196, 30);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const auto kind = static_cast<CatalogItemKind>(index.data(kRoleKind).toInt());
        const bool isHover = (option.state & QStyle::State_MouseOver) != 0;
        const bool rawSelected =
            (option.state & QStyle::State_Selected) != 0 || index.data(kRoleActive).toBool();
        // D1-a：SQL / 表对比模式下淡化分析工作表激活态，避免视觉误导当前视图仍为分析工作表
        const bool isSheetDimmedActive =
            (kind == CatalogItemKind::Sheet) && rawSelected && !analysisModeActive_;
        const bool isSelected = rawSelected && !isSheetDimmedActive;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const QRect fullRect(4, option.rect.top(), tree_->viewport()->width() - 8,
                             option.rect.height());

        if (kind == CatalogItemKind::Group) {
            const bool expanded = tree_->isExpanded(index);
            const QString title = index.data(Qt::DisplayRole).toString();
            const int cnt = index.data(kRoleCount).toInt();

            const QPixmap chev = renderIconPixmap(
                expanded ? IconId::ChevronDown : IconId::ChevronRight, p.text_muted, 10, 1.6);
            const int chevY = fullRect.top() + (fullRect.height() - 10) / 2 + 1;
            painter->drawPixmap(fullRect.left() + 4, chevY, chev);

            QFont gf = tm.captionFont(12, true);
            painter->setFont(gf);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(fullRect.left() + 18, fullRect.top() + 2,
                                    fullRect.width() - 52, fullRect.height() - 2),
                              Qt::AlignVCenter | Qt::AlignLeft, title);

            QFont cf = tm.monoFont(11.0, false);
            painter->setFont(cf);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(fullRect.right() - 32, fullRect.top() + 2, 26,
                                    fullRect.height() - 2),
                              Qt::AlignVCenter | Qt::AlignRight, QString::number(cnt));
            painter->restore();
            return;
        }

        const QRect pillRect = fullRect.adjusted(2, 1, -2, -1);
        if (isSelected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.accent_subtle);
            painter->drawRoundedRect(pillRect, 6, 6);

            // 2px 普鲁士蓝实心左指示条（零发光晕）
            const QRectF bar(pillRect.left() + 1.0, pillRect.top() + 6.0, 2.2,
                             std::max(10.0, pillRect.height() - 12.0));
            painter->setBrush(p.accent);
            painter->drawRoundedRect(bar, 1.0, 1.0);
        } else if (isSheetDimmedActive) {
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->setBrush(isHover ? p.bg_hover : p.bg_subtle);
            painter->drawRoundedRect(QRectF(pillRect).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        } else if (isHover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_hover);
            painter->drawRoundedRect(pillRect, 6, 6);
        }

        IconId iconId = IconId::Table;
        if (kind == CatalogItemKind::ExternalView) iconId = IconId::ExternalView;
        else if (kind == CatalogItemKind::Sheet) iconId = IconId::Sheet;
        else if (kind == CatalogItemKind::Hierarchy) iconId = IconId::Hierarchy;

        const QColor iconColor = isSelected ? p.accent
                                            : (isSheetDimmedActive ? p.text_muted : p.text_secondary);
        const QPixmap iconPm = renderIconPixmap(iconId, iconColor, 14, 1.55);
        const int iconX = pillRect.left() + 10;
        const int iconY = pillRect.top() + (pillRect.height() - 14) / 2;
        painter->drawPixmap(iconX, iconY, iconPm);

        const bool showQuickPlus =
            isHover && (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView);

        int rightReserve = 8;
        if (showQuickPlus) {
            const QRect pr = plusButtonRect(option.rect);
            painter->setPen(QPen(p.border_control, 1.0));
            painter->setBrush(p.bg_surface);
            painter->drawRoundedRect(pr, 5, 5);
            const QPixmap plusPm = renderIconPixmap(IconId::Plus, p.accent, 11, 1.8);
            painter->drawPixmap(pr.left() + 4, pr.top() + 4, plusPm);
            rightReserve = 30;
        } else {
            const QString meta = index.data(kRoleMeta).toString();
            if (!meta.isEmpty()) {
                QFont mf = tm.captionFont(12, false);
                painter->setFont(mf);
                QFontMetrics fm(mf);
                const int metaW = std::min(76, fm.horizontalAdvance(meta) + 8);
                painter->setPen(isSelected ? p.accent : p.text_muted);
                painter->drawText(QRect(pillRect.right() - metaW - 6, pillRect.top(),
                                        metaW, pillRect.height()),
                                  Qt::AlignVCenter | Qt::AlignRight, meta);
                rightReserve = metaW + 10;
            }
        }

        const QString text = index.data(Qt::DisplayRole).toString();
        QFont tf = tm.uiFont(13, isSelected ? QFont::DemiBold : QFont::Normal);
        painter->setFont(tf);
        painter->setPen(isSelected ? p.accent
                                   : (isSheetDimmedActive ? p.text_secondary : p.text_primary));
        const int textLeft = iconX + 20;
        const int textAvail = std::max(24, pillRect.right() - textLeft - rightReserve);
        const QString elided = QFontMetrics(tf).elidedText(text, Qt::ElideRight, textAvail);
        painter->drawText(QRect(textLeft, pillRect.top(), textAvail, pillRect.height()),
                          Qt::AlignVCenter | Qt::AlignLeft, elided);

        painter->restore();
    }

private:
    QTreeWidget* tree_ = nullptr;
    bool analysisModeActive_ = true;
};

// 点击 Catalog 悬停 '+' 按钮快速新建工作表的事件过滤器
class CatalogQuickAddFilter final : public QObject {
public:
    CatalogQuickAddFilter(QTreeWidget* tree, CatalogItemDelegate* del,
                          std::function<void(const QString&)> onQuickCreate)
        : QObject(tree), tree_(tree), del_(del), onQuickCreate_(std::move(onQuickCreate)) {}

protected:
    bool eventFilter(QObject* obj, QEvent* event) override {
        if (obj == tree_->viewport() && event->type() == QEvent::MouseButtonRelease) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton) {
                QModelIndex idx = tree_->indexAt(me->pos());
                if (idx.isValid()) {
                    const auto kind = static_cast<CatalogItemKind>(idx.data(kRoleKind).toInt());
                    if (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView) {
                        const QRect vr = tree_->visualRect(idx);
                        if (del_->plusButtonRect(vr).contains(me->pos())) {
                            const QString relId = idx.data(kRoleId).toString();
                            if (!relId.isEmpty() && onQuickCreate_) {
                                onQuickCreate_(relId);
                                return true;
                            }
                        }
                    }
                }
            }
        }
        return QObject::eventFilter(obj, event);
    }

private:
    QTreeWidget* tree_ = nullptr;
    CatalogItemDelegate* del_ = nullptr;
    std::function<void(const QString&)> onQuickCreate_;
};

// 响应式 ⌘K 搜索框按钮：由于子布局承载文本，重写 sizeHint(196×28)/minimumSizeHint(144×28) 保证 1440px 全文不截断且 1024px 弹性不溢出
class ResponsiveSearchPill final : public QPushButton {
public:
    explicit ResponsiveSearchPill(QWidget* parent = nullptr) : QPushButton(parent) {
        setFixedHeight(28);
        setMinimumWidth(144);
        setMaximumWidth(196);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    [[nodiscard]] QSize sizeHint() const override { return QSize(196, 28); }
    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(144, 28); }
};

struct FolioSlot {
    QWidget* outer = nullptr;
    QVBoxLayout* outerLay = nullptr;
    AurryWorkspaceCard* card = nullptr;
};

// 将活跃工作区包裹在 6px 建筑宣纸平面 AurryWorkspaceCard 内：
// AurryWorkspaceCard 自身已预留 (1,1,1,1) 边线槽 (#161)，故 cardLay 严格设 (0,0,0,0) 以防 2px 缺口并锁死 y_start=51
FolioSlot wrapInArchitecturalFolio(QWidget* child, QWidget* parent) {
    auto* outer = new QWidget(parent);
    outer->setObjectName(QStringLiteral("workspaceFolioOuter"));
    outer->setStyleSheet(QStringLiteral("QWidget#workspaceFolioOuter { background:transparent; }"));
    auto* outerLay = new QVBoxLayout(outer);
    outerLay->setContentsMargins(6, 6, 6, 6);
    outerLay->setSpacing(0);

    auto* card = new AurryWorkspaceCard(outer);
    card->setCornerRadius(6.0);
    auto* cardLay = new QVBoxLayout(card);
    cardLay->setContentsMargins(0, 0, 0, 0);
    cardLay->setSpacing(0);
    child->setParent(card);
    cardLay->addWidget(child, 1);

    outerLay->addWidget(card, 1);
    return FolioSlot{outer, outerLay, card};
}

} // namespace

struct MainWindow::Impl {
    MainWindow* q = nullptr;
    IQueryEngine* engine = nullptr;
    IPipelineCompiler* compiler = nullptr;
    IIngestService* ingest = nullptr;

    WorkspaceState state;
    bool dirty = false;
    std::vector<RelationInfo> relations;
    std::vector<ColumnSchema> activeColumns;
    QString activeCompiledSql;
    QString activeDrillThroughSql;
    bool inDrillThrough = false;
    std::string lastChartFilterStepId;

    // 每工作表 Undo / Redo 历史栈（上限 50 步，仅存 PipelineDef + DrillState + active_preview_step + 操作描述）
    struct SheetSnapshot {
        PipelineDef pipeline;
        DrillState drill_state;
        int32_t active_preview_step = PipelinePanel::kPreviewAllSteps;
        QString action_label;
    };
    struct SheetUndoHistory {
        std::vector<SheetSnapshot> undo_stack;
        std::vector<SheetSnapshot> redo_stack;
    };
    static constexpr size_t kMaxUndoDepth = 50;
    std::unordered_map<std::string, SheetUndoHistory> sheetHistory;
    // 4 色语义状态点与每模式底栏记忆（消除模式切换残留与重复遥测）
    enum class StatusTone : uint8_t { Ready = 0, Running, Warning, Error };
    struct StatusEntry {
        StatusTone tone = StatusTone::Ready;
        QString leftText;
        QString rightContextText;
        bool running = false;
    };
    std::array<StatusEntry, 3> statusPerMode_{};
    QString lastQueryTelemetryText;
    uint64_t transientStatusSeq = 0;

    // 1-slot 维度层级删除撤销缓冲（严格遵守 #132：绝不引入全局撤销管理器或通知历史抽屉）
    std::optional<DimensionHierarchy> deletedHierarchyUndoBuffer;
    uint64_t deletedHierarchyUndoSeq = 0;

    // Tier 1 非阻塞 Toast 宿主
    AurryToastHost* toastHost = nullptr;

    // 统一右侧槽位：[0] PipelinePanel (304px) / [1] StepEditorDrawerHost (480px) / [2] LongTextDrawer (340px)
    QStackedWidget* rightPaneStack = nullptr;
    StepEditorDrawerHost* stepDrawerHost = nullptr;
    LongTextDrawer* longTextDrawer = nullptr;
    bool drawerOpen = false;
    bool longTextOpen = false;
    int drawerEditStepIndex = -1; // -1 = 新增步骤, >=0 = 编辑步骤下标
    StepKind drawerStepKind = StepKind::Filter;
    std::string drawerTargetSheetId;
    bool wasInspectorOpenBeforeDrawer = false;
    bool wasInspectorOpenBeforeLongText = false;
    bool wasCatalogOpenBeforeDrawer = false;
    bool catalogAutoTuckedForDrawer = false;

    // 空间人体工学状态：
    // - 按模式记忆 Catalog 显隐（Analysis=true, SQL=true, TableDiff=false；Welcome 页 0 工作表时自动隐藏且不破坏 Analysis 偏好！）
    // - Focus Mode 默认 inspectorOpen = false，归还 +304px 网格横向阅读空间！
    std::array<bool, 3> catalogPrefPerMode{true, true, false};
    bool welcomeCatalogManualOpen = false;
    bool inspectorOpen = false;

    // 1. 44px 建筑级顶栏（3 列严格对称 0.0px 居中锁）
    QWidget* topBar = nullptr;
    QPushButton* catalogToggleBtn = nullptr;
    QLabel* brandIcon = nullptr;
    QLabel* brandTitle = nullptr;
    QLabel* brandSlash = nullptr;
    QPushButton* workspacePillBtn = nullptr;
    QMenu* workspaceMenu = nullptr;
    QLabel* dirtyDot = nullptr;

    AurrySegmentedControl* viewModeSeg = nullptr;

    QPushButton* cmdPaletteBtn = nullptr;
    QLabel* cmdSearchIcon = nullptr;
    QPushButton* importBtn = nullptr;
    QFrame* topRightSep = nullptr;
    QPushButton* inspectorToggleBtn = nullptr;
    QPushButton* themeToggleBtn = nullptr;

    // 2. 232px 静默极简左目录（隐藏空分组 + >8 项自动显现搜索框，无 border-right）
    AurryHairlineSplitter* bodySplitter = nullptr;
    QWidget* catalogPanel = nullptr;
    QWidget* catalogHeaderBar = nullptr;
    QWidget* catalogFilterWrap = nullptr;
    QLineEdit* catalogFilterEdit = nullptr;
    QTreeWidget* catalogTree = nullptr;
    CatalogItemDelegate* catalogDelegate = nullptr;
    QPushButton* refreshCatBtn = nullptr;

    // 3. 中央主视图栈 (0=数据分析, 1=SQL 工作台, 2=表对比)
    QStackedWidget* mainStack = nullptr;
    FolioSlot analysisFolio;
    FolioSlot sqlFolio;
    FolioSlot diffFolio;

    // 3a. 数据分析内部栈 (0=瑞士专著欢迎页, 1=活跃工作表页)
    QStackedWidget* analysisStack = nullptr;
    QWidget* welcomeCanvas = nullptr;
    QLabel* welcomeBrandMark = nullptr;
    QLabel* welcomeTitleLabel = nullptr;
    QLabel* welcomeSubLabel = nullptr;
    QFrame* welcomeMastheadRule = nullptr;
    QFrame* welcomeCenterRule = nullptr;
    QFrame* welcomeLedgerHeaderRule = nullptr;
    QFrame* welcomeFooterRule = nullptr;

    PaperDropFolio* welcomeDropWell = nullptr;
    QLabel* welcomeDropIcon = nullptr;
    QLabel* welcomeDropHint = nullptr;
    QLabel* welcomeFormatsLabel = nullptr;
    QPushButton* welcomeImportBtn = nullptr;
    QWidget* welcomeActionsHost = nullptr;

    QLabel* welcomeTablesHeader = nullptr;
    QPushButton* welcomeQuickDiffBtn = nullptr;
    QWidget* welcomeLedgerHost = nullptr;
    QVBoxLayout* welcomeLedgerLayout = nullptr;
    QLabel* welcomeFooterLegend = nullptr;

    // 3b. 活跃工作表页（统一 AurryWorkspaceCard 承载 sheetSplitter[centerInner | rightPaneStack]）
    AurryHairlineSplitter* sheetSplitter = nullptr;
    QWidget* centerInner = nullptr;
    AurryHairlineSplitter* gridChartSplitter = nullptr;
    PipelineRibbon* pipelineRibbon = nullptr;
    DrillBar* drillBar = nullptr;
    DataGridView* dataGrid = nullptr;
    ExploratoryChartWidget* chartWidget = nullptr;
    PipelinePanel* pipelinePanel = nullptr;

    // 3c. SQL 工作台 & 表对比
    SqlWorkbench* sqlWorkbench = nullptr;
    TableDiffView* tableDiffView = nullptr;

    // 4. 28px 静默状态栏（6px 4 色语义状态点 + 12px 遥测 + 统一取消按钮 + 右置上下文与千分位开关）
    QWidget* statusBarWidget = nullptr;
    QLabel* statusLiveDot = nullptr;
    QLabel* statusMetricsLabel = nullptr;
    QPushButton* cancelQueryBtn = nullptr;
    QLabel* statusContextLabel = nullptr;
    AurryToggleSwitch* thousandSepSwitch = nullptr;

    std::atomic<uint64_t> profileGen{0};
    std::thread profileWorker;

    ~Impl() {
        profileGen.fetch_add(1);
        if (profileWorker.joinable()) {
            profileWorker.join();
        }
    }

    void joinProfileWorker() {
        if (profileWorker.joinable()) {
            profileWorker.join();
        }
    }

    SheetDef* activeSheet() {
        if (state.active_sheet_id.empty()) return nullptr;
        for (auto& s : state.sheets) {
            if (s.id == state.active_sheet_id) return &s;
        }
        return nullptr;
    }

    const SheetDef* activeSheet() const {
        if (state.active_sheet_id.empty()) return nullptr;
        for (const auto& s : state.sheets) {
            if (s.id == state.active_sheet_id) return &s;
        }
        return nullptr;
    }

    DimensionHierarchy* findHierarchy(const std::string& id) {
        for (auto& h : state.hierarchies) {
            if (h.id == id) return &h;
        }
        return nullptr;
    }

    bool isOnWelcomeView() const {
        return mainStack && mainStack->currentIndex() == 0 &&
               analysisStack && analysisStack->currentIndex() == 0;
    }

    static bool hasTextInputFocus() {
        QWidget* fw = QApplication::focusWidget();
        return fw && (qobject_cast<QLineEdit*>(fw) != nullptr ||
                      qobject_cast<QPlainTextEdit*>(fw) != nullptr ||
                      qobject_cast<QTextEdit*>(fw) != nullptr);
    }

    static bool looksLikeTabularClipboard(const QString& text) {
        const QString trimmed = text.trimmed();
        if (trimmed.isEmpty()) return false;
        return trimmed.contains(QLatin1Char('\n')) || trimmed.contains(QLatin1Char('\r')) ||
               trimmed.contains(QLatin1Char('\t')) || trimmed.contains(QLatin1Char(','));
    }

    void pushUndoSnapshot(const QString& actionLabel) {
        auto* s = activeSheet();
        if (!s) return;
        auto& hist = sheetHistory[s->id];
        hist.undo_stack.push_back(
            SheetSnapshot{s->pipeline, s->drill_state, s->view_state.active_preview_step,
                          actionLabel});
        if (hist.undo_stack.size() > kMaxUndoDepth) {
            hist.undo_stack.erase(hist.undo_stack.begin());
        }
        hist.redo_stack.clear();
    }

    QString currentWorkspaceDisplayName() const {
        QString name = QStringLiteral("临时工作区");
        if (engine) {
            auto info = engine->workspace_info();
            if (!info.is_scratch && !info.file_path.empty()) {
                name = QFileInfo(studio::toQ(info.file_path)).fileName();
            } else if (!info.display_name.empty()) {
                name = studio::toQ(info.display_name);
            }
        }
        return name;
    }

    QColor statusDotColor(StatusTone tone) const {
        const auto& p = ThemeManager::instance().palette();
        switch (tone) {
            case StatusTone::Ready:
                return p.semantic_added;
            case StatusTone::Running:
                return p.accent;
            case StatusTone::Warning:
                return p.semantic_changed;
            case StatusTone::Error:
                return p.semantic_removed;
        }
        return p.semantic_added;
    }

    void applyActiveModeStatus() {
        if (!statusMetricsLabel || !statusLiveDot) return;
        const int mode = mainStack ? std::clamp(mainStack->currentIndex(), 0, 2) : 0;
        const bool onWelcome = isOnWelcomeView();

        StatusTone tone = StatusTone::Ready;
        QString leftText;
        QString rightCtx;
        bool running = false;

        if (onWelcome) {
            tone = StatusTone::Ready;
            leftText = QStringLiteral("DuckDB 2.0 本地引擎 · %1 张数据表 · 100% 离线就绪")
                           .arg(relations.size());
            rightCtx = currentWorkspaceDisplayName();
            running = false;
        } else {
            const auto& entry = statusPerMode_[static_cast<size_t>(mode)];
            tone = entry.tone;
            leftText = entry.leftText;
            rightCtx = entry.rightContextText;
            running = entry.running;
            if (leftText.isEmpty()) {
                if (mode == 1) {
                    leftText = QStringLiteral("SQL 工作台 · 就绪");
                } else if (mode == 2) {
                    leftText = QStringLiteral("表对比 · 请选择基准表与对比表");
                } else {
                    leftText = QStringLiteral("DuckDB 2.0 本地引擎 · 就绪");
                }
            }
        }

        statusLiveDot->setStyleSheet(
            QStringLiteral("background:%1; border-radius:3px;").arg(statusDotColor(tone).name()));
        statusMetricsLabel->setText(leftText);
        if (cancelQueryBtn) {
            cancelQueryBtn->setVisible(running);
        }
        if (statusContextLabel) {
            statusContextLabel->setText(rightCtx);
            statusContextLabel->setVisible(!rightCtx.isEmpty());
        }
    }

    void setModeStatus(int modeIndex, StatusTone tone, const QString& leftText,
                       bool running = false,
                       const std::optional<QString>& rightContext = std::nullopt) {
        const int m = std::clamp(modeIndex, 0, 2);
        auto& entry = statusPerMode_[static_cast<size_t>(m)];
        entry.tone = tone;
        entry.leftText = leftText;
        entry.running = running;
        if (rightContext.has_value()) {
            entry.rightContextText = *rightContext;
        }
        const int curMode = mainStack ? std::clamp(mainStack->currentIndex(), 0, 2) : 0;
        if (m == curMode) {
            applyActiveModeStatus();
        }
    }

    void setModeRightContext(int modeIndex, const QString& rightCtx) {
        const int m = std::clamp(modeIndex, 0, 2);
        statusPerMode_[static_cast<size_t>(m)].rightContextText = rightCtx;
        const int curMode = mainStack ? std::clamp(mainStack->currentIndex(), 0, 2) : 0;
        if (m == curMode && !isOnWelcomeView()) {
            applyActiveModeStatus();
        }
    }

    void showTransientStatus(const QString& msg) {
        if (!statusMetricsLabel) return;
        const uint64_t seq = ++transientStatusSeq;
        statusMetricsLabel->setText(msg);
        QTimer::singleShot(1800, q, [this, seq]() {
            if (transientStatusSeq != seq || !statusMetricsLabel) return;
            applyActiveModeStatus();
        });
    }

    bool performUndoOrRedo(bool isRedo) {
        auto* s = activeSheet();
        if (!s) return false;
        auto it = sheetHistory.find(s->id);
        if (it == sheetHistory.end()) return false;

        auto& srcStack = isRedo ? it->second.redo_stack : it->second.undo_stack;
        auto& dstStack = isRedo ? it->second.undo_stack : it->second.redo_stack;
        if (srcStack.empty()) return false;

        SheetSnapshot target = std::move(srcStack.back());
        srcStack.pop_back();

        dstStack.push_back(SheetSnapshot{s->pipeline, s->drill_state,
                                         s->view_state.active_preview_step, target.action_label});
        if (dstStack.size() > kMaxUndoDepth) {
            dstStack.erase(dstStack.begin());
        }

        s->pipeline = std::move(target.pipeline);
        s->drill_state = std::move(target.drill_state);
        s->view_state.active_preview_step = target.active_preview_step;

        // 安全退出明细穿透（无论是否仍有聚合步骤，均重置明细穿透以防 SQL 悬空）
        if (inDrillThrough) {
            inDrillThrough = false;
            activeDrillThroughSql.clear();
            if (drillBar) drillBar->setDrillThroughBanner(false);
        }

        markDirty();
        rebuildCatalogTree();
        executeActiveSheet();

        const QString prefix = isRedo ? QStringLiteral("已重做") : QStringLiteral("已撤销");
        showTransientStatus(target.action_label.isEmpty()
                                ? prefix
                                : QStringLiteral("%1：%2").arg(prefix, target.action_label));
        return true;
    }

    void markDirty(bool d = true) {
        dirty = d;
        updateWorkspacePill();
    }

    void updateWorkspacePill() {
        const QString name = currentWorkspaceDisplayName();
        if (workspacePillBtn) {
            const QFontMetrics fm(ThemeManager::instance().uiFont(13, QFont::Medium));
            const QString elided = fm.elidedText(name, Qt::ElideMiddle, 142);
            workspacePillBtn->setText(elided);
            workspacePillBtn->setToolTip(
                QStringLiteral("%1 — 工程管理：保存 / 另存为 / 打开 .aurrydb").arg(name));
        }
        if (dirtyDot) {
            // 永久占位 6×6 槽位（clean 时透明），首次编辑零横向抖动
            const auto& p = ThemeManager::instance().palette();
            dirtyDot->setStyleSheet(
                dirty ? QStringLiteral("background:%1; border-radius:3px;").arg(p.semantic_changed.name())
                      : QStringLiteral("background:transparent; border-radius:3px;"));
            dirtyDot->setToolTip(dirty ? QStringLiteral("存在未保存的更改") : QString());
        }
        q->setWindowTitle(
            QStringLiteral("Aurry — %1%2").arg(name, dirty ? QStringLiteral(" •") : QString()));
        if (isOnWelcomeView()) {
            applyActiveModeStatus();
        }
    }

    void syncFolioLeftMargins() {
        const bool catVis = catalogPanel && !catalogPanel->isHidden();
        // 目录展开时左侧由 6px ChromeGutter 提供呼吸通道，故 Folio 左外边距为 0；目录隐藏时为 6px 保持左右完全对称
        const int leftM = catVis ? 0 : 6;
        for (auto* lay : {analysisFolio.outerLay, sqlFolio.outerLay, diffFolio.outerLay}) {
            if (lay) {
                lay->setContentsMargins(leftM, 6, 6, 6);
            }
        }
    }

    void syncInspectorRibbonState() {
        const bool open = inspectorOpen && !drawerOpen && !longTextOpen && rightPaneStack &&
                          !rightPaneStack->isHidden() && rightPaneStack->currentIndex() == 0;
        const auto& p = ThemeManager::instance().palette();
        if (inspectorToggleBtn) {
            inspectorToggleBtn->setChecked(open);
            const bool en = inspectorToggleBtn->isEnabled();
            inspectorToggleBtn->setIcon(
                renderIcon(IconId::SidebarRight, en ? p.text_secondary : p.text_faint, 15, 1.55));
        }
        if (pipelineRibbon) {
            pipelineRibbon->setInspectorChecked(open);
            pipelineRibbon->setSqlChecked(open && pipelinePanel &&
                                          pipelinePanel->currentInspectorTab() == 1);
            pipelineRibbon->setExportEnabled(!activeCompiledSql.trimmed().isEmpty());
        }
    }

    void openLongTextInRightPane(const QString& colName, int64_t rowIndex,
                                 const QString& rawText, bool isNull) {
        auto doOpen = [this, colName, rowIndex, rawText, isNull]() {
            if (!rightPaneStack || !longTextDrawer) return;
            if (!longTextOpen) {
                wasInspectorOpenBeforeLongText = inspectorOpen;
            }
            longTextOpen = true;
            longTextDrawer->setCellContent(colName, rowIndex, rawText, isNull);
            rightPaneStack->setCurrentIndex(2);
            rightPaneStack->setVisible(true);
            if (sheetSplitter) {
                const int totalW = std::max(800, sheetSplitter->width());
                const int paneW = std::min(360, std::max(304, totalW - 440));
                sheetSplitter->setSizes({std::max(440, totalW - paneW), paneW});
            }
            syncInspectorRibbonState();
        };
        if (drawerOpen) {
            guardDrawerTransition(nullptr, std::move(doOpen));
        } else {
            doOpen();
        }
    }

    void closeLongTextImmediate(bool restoreInspector = true) {
        if (!longTextOpen) return;
        longTextOpen = false;
        if (!restoreInspector) return;
        if (wasInspectorOpenBeforeLongText) {
            inspectorOpen = true;
            if (rightPaneStack) {
                rightPaneStack->setCurrentIndex(0);
                rightPaneStack->setVisible(true);
            }
            if (sheetSplitter) {
                const int totalW = std::max(800, sheetSplitter->width());
                sheetSplitter->setSizes(
                    {std::max(480, totalW - kInspectorDefaultWidth), kInspectorDefaultWidth});
            }
        } else {
            inspectorOpen = false;
            if (rightPaneStack) {
                rightPaneStack->setCurrentIndex(0);
                rightPaneStack->setVisible(false);
            }
        }
        syncInspectorRibbonState();
    }

    void syncGridSortIndicator(const SheetDef* sheet, int compileCutoff) {
        if (!dataGrid) return;
        if (!sheet || inDrillThrough) {
            dataGrid->clearSortIndicator();
            return;
        }
        const int limit = std::min(compileCutoff, static_cast<int>(sheet->pipeline.steps.size()) - 1);
        for (int i = limit; i >= 0; --i) {
            const auto& st = sheet->pipeline.steps[static_cast<size_t>(i)];
            if (!st.enabled) continue;
            if (st.kind == StepKind::SortSlice) {
                if (const auto* spec = std::get_if<SortSliceSpec>(&st.spec);
                    spec && !spec->sort_keys.empty()) {
                    const auto& primary = spec->sort_keys.front();
                    dataGrid->setSortIndicator(studio::toQ(primary.column), primary.ascending);
                    return;
                }
            }
            // 若在最近排序之后又做了聚合/原始 SQL 重塑，则排序指示不再适用
            if (st.kind == StepKind::AggregatePivot || st.kind == StepKind::RawSql) {
                break;
            }
        }
        dataGrid->clearSortIndicator();
    }

    void syncChartFilterBadge(const SheetDef* sheet, int compileCutoff) {
        if (!chartWidget) return;
        if (!sheet || lastChartFilterStepId.empty() || inDrillThrough) {
            chartWidget->setActiveFilterBadge({});
            return;
        }
        bool foundInSteps = false;
        const int n = static_cast<int>(sheet->pipeline.steps.size());
        for (int i = 0; i < n; ++i) {
            const auto& st = sheet->pipeline.steps[static_cast<size_t>(i)];
            if (st.id == lastChartFilterStepId) {
                foundInSteps = true;
                if (st.enabled && i <= compileCutoff && st.kind == StepKind::Filter) {
                    if (const auto* fs = std::get_if<FilterSpec>(&st.spec);
                        fs && !fs->root.children.empty()) {
                        const auto& cond = fs->root.children.front();
                        const QString col = studio::toQ(cond.column);
                        QString summary = col;
                        if (cond.op == FilterOp::IsNull) {
                            summary = QStringLiteral("%1：NULL").arg(col);
                        } else if (!cond.value.empty()) {
                            summary = QStringLiteral("%1：%2").arg(col, studio::toQ(cond.value));
                        } else if (!cond.values.empty()) {
                            summary = QStringLiteral("%1：%2").arg(col, studio::toQ(cond.values.front()));
                        }
                        chartWidget->setActiveFilterBadge(summary);
                        return;
                    }
                }
                break;
            }
        }
        if (!foundInSteps) {
            lastChartFilterStepId.clear();
        }
        chartWidget->setActiveFilterBadge({});
    }

    int effectiveCompileCutoff(const SheetDef* sheet) const {
        if (!sheet) return -1;
        const int stepCount = static_cast<int>(sheet->pipeline.steps.size());
        const int rawPreview = sheet->view_state.active_preview_step;
        if (rawPreview == PipelinePanel::kPreviewSourceOnly) return -1;
        if (rawPreview >= 0 && rawPreview < stepCount) return rawPreview;
        return stepCount - 1;
    }

    void restoreChromeAfterDrawerClosed() {
        if (catalogAutoTuckedForDrawer) {
            catalogAutoTuckedForDrawer = false;
            if (wasCatalogOpenBeforeDrawer && catalogPanel) {
                catalogPrefPerMode[0] = true;
                catalogPanel->setVisible(true);
                catalogToggleBtn->setChecked(true);
                syncFolioLeftMargins();
                if (bodySplitter) {
                    const int totalW = std::max(1000, bodySplitter->width());
                    bodySplitter->setSizes(
                        {kCatalogDefaultWidth, std::max(600, totalW - kCatalogDefaultWidth)});
                }
            }
        }
        if (wasInspectorOpenBeforeDrawer) {
            inspectorOpen = true;
            if (rightPaneStack) {
                rightPaneStack->setCurrentIndex(0);
                rightPaneStack->setVisible(true);
            }
            if (sheetSplitter) {
                const int totalW = std::max(800, sheetSplitter->width());
                sheetSplitter->setSizes(
                    {std::max(480, totalW - kInspectorDefaultWidth), kInspectorDefaultWidth});
            }
        } else {
            inspectorOpen = false;
            if (rightPaneStack) {
                rightPaneStack->setCurrentIndex(0);
                rightPaneStack->setVisible(false);
            }
        }
        if (pipelineRibbon) {
            pipelineRibbon->setEditingStepIndex(-1);
        }
        syncInspectorRibbonState();
        if (chartWidget && chartWidget->isVisible()) {
            clampChartHeight();
        }
    }

    void closeDrawerImmediate() {
        if (!drawerOpen) return;
        drawerOpen = false;
        drawerEditStepIndex = -1;
        drawerTargetSheetId.clear();
        if (stepDrawerHost) {
            stepDrawerHost->clearEditor();
        }
        restoreChromeAfterDrawerClosed();
        if (dataGrid) {
            dataGrid->setFocus(Qt::OtherFocusReason);
        }
    }

    void guardDrawerTransition(QWidget* anchor, std::function<void()> proceed) {
        if (!drawerOpen) {
            if (proceed) proceed();
            return;
        }
        if (!stepDrawerHost || !stepDrawerHost->isDirty()) {
            closeDrawerImmediate();
            if (proceed) proceed();
            return;
        }
        QWidget* effectiveAnchor =
            anchor ? anchor : static_cast<QWidget*>(stepDrawerHost->cancelAnchor());
        if (!effectiveAnchor) effectiveAnchor = stepDrawerHost;
        showAnchoredConfirmPopover(
            effectiveAnchor,
            QStringLiteral("放弃未应用的步骤修改？"),
            QStringLiteral("右侧步骤编辑抽屉中还有未应用的草稿更改。"),
            QStringLiteral("放弃修改"),
            true,
            [this, fn = std::move(proceed)]() {
                closeDrawerImmediate();
                if (fn) fn();
            });
    }

    void applyActiveDrawerStep() {
        if (!drawerOpen || !stepDrawerHost || !stepDrawerHost->editor()) return;
        auto* s = activeSheet();
        if (!s || s->id != drawerTargetSheetId) {
            closeDrawerImmediate();
            return;
        }

        PipelineStep built = stepDrawerHost->editor()->buildStep();
        const int editIdx = drawerEditStepIndex;
        closeDrawerImmediate();

        if (editIdx >= 0 && static_cast<size_t>(editIdx) < s->pipeline.steps.size()) {
            auto& existing = s->pipeline.steps[static_cast<size_t>(editIdx)];
            const QString lbl = existing.label.empty()
                                    ? studio::toQ(step_kind_label_zh(existing.kind))
                                    : studio::toQ(existing.label);
            pushUndoSnapshot(QStringLiteral("编辑步骤「%1」").arg(lbl));
            built.enabled = existing.enabled;
            existing = std::move(built);
            inDrillThrough = false;
            activeDrillThroughSql.clear();
            drillBar->setDrillThroughBanner(false);
            markDirty();
            rebuildCatalogTree();
            executeActiveSheet();
        } else {
            q->appendStepToActiveSheet(built);
        }
    }

    void detachActiveDrawerToModal() {
        if (!drawerOpen || !stepDrawerHost || !stepDrawerHost->editor()) return;
        auto* s = activeSheet();
        if (!s || s->id != drawerTargetSheetId) {
            closeDrawerImmediate();
            return;
        }
        const StepKind kind = drawerStepKind;
        const int editIdx = drawerEditStepIndex;
        PipelineStep draft = stepDrawerHost->editor()->buildStep();
        closeDrawerImmediate();

        const int prevIdx =
            (editIdx >= 0) ? (editIdx - 1) : (static_cast<int>(s->pipeline.steps.size()) - 1);
        auto ctx = makeStepEditorContext(prevIdx);
        if (auto updated = editStepDialog(kind, &draft, ctx, q)) {
            if (editIdx >= 0 && static_cast<size_t>(editIdx) < s->pipeline.steps.size()) {
                auto& existing = s->pipeline.steps[static_cast<size_t>(editIdx)];
                const QString lbl = existing.label.empty()
                                        ? studio::toQ(step_kind_label_zh(existing.kind))
                                        : studio::toQ(existing.label);
                pushUndoSnapshot(QStringLiteral("编辑步骤「%1」").arg(lbl));
                updated->enabled = existing.enabled;
                existing = std::move(*updated);
                inDrillThrough = false;
                activeDrillThroughSql.clear();
                drillBar->setDrillThroughBanner(false);
                markDirty();
                rebuildCatalogTree();
                executeActiveSheet();
            } else {
                q->appendStepToActiveSheet(*updated);
            }
        }
    }

    void openStepEditor(StepKind kind, int editIdx, const PipelineStep* prefill = nullptr) {
        auto* s = activeSheet();
        if (!s) return;

        auto openImpl = [this, kind, editIdx,
                         prefillCopy = prefill ? std::optional<PipelineStep>(*prefill)
                                               : std::nullopt]() {
            auto* curSheet = activeSheet();
            if (!curSheet) return;
            const int prevIdx =
                (editIdx >= 0) ? (editIdx - 1)
                               : (static_cast<int>(curSheet->pipeline.steps.size()) - 1);
            auto ctx = makeStepEditorContext(prevIdx);
            const PipelineStep* existingPtr = nullptr;
            if (editIdx >= 0 && static_cast<size_t>(editIdx) < curSheet->pipeline.steps.size()) {
                existingPtr = &curSheet->pipeline.steps[static_cast<size_t>(editIdx)];
            } else if (prefillCopy.has_value()) {
                existingPtr = &(*prefillCopy);
            }

            // 窄视口 (<960px) 自动降级为 Tier 5 独立浮层 AurryDialogSheet
            if (q->width() < kDrawerMinWindowWidth) {
                if (auto res = editStepDialog(kind, existingPtr, ctx, q)) {
                    if (editIdx >= 0 &&
                        static_cast<size_t>(editIdx) < curSheet->pipeline.steps.size()) {
                        auto& ex = curSheet->pipeline.steps[static_cast<size_t>(editIdx)];
                        const QString lbl = ex.label.empty()
                                                ? studio::toQ(step_kind_label_zh(ex.kind))
                                                : studio::toQ(ex.label);
                        pushUndoSnapshot(QStringLiteral("编辑步骤「%1」").arg(lbl));
                        res->enabled = ex.enabled;
                        ex = std::move(*res);
                        inDrillThrough = false;
                        activeDrillThroughSql.clear();
                        drillBar->setDrillThroughBanner(false);
                        markDirty();
                        rebuildCatalogTree();
                        executeActiveSheet();
                    } else {
                        q->appendStepToActiveSheet(*res);
                    }
                }
                return;
            }

            auto editor = createStepEditorWidget(kind, existingPtr, ctx,
                                                 EditorLayoutMode::SideDrawer, stepDrawerHost);
            if (!editor) return;

            const int preferredW = std::clamp(editor->preferredDrawerWidth(), 480, 520);
            if (!drawerOpen) {
                if (longTextOpen) {
                    wasInspectorOpenBeforeDrawer = wasInspectorOpenBeforeLongText;
                    longTextOpen = false;
                } else {
                    wasInspectorOpenBeforeDrawer = inspectorOpen;
                }
                wasCatalogOpenBeforeDrawer = q->isCatalogVisible();
                catalogAutoTuckedForDrawer = false;
                if (q->width() < kDrawerAutoTuckCatalogThreshold && wasCatalogOpenBeforeDrawer) {
                    catalogAutoTuckedForDrawer = true;
                    catalogPanel->setVisible(false);
                    catalogToggleBtn->setChecked(false);
                    syncFolioLeftMargins();
                }
            }

            drawerOpen = true;
            drawerEditStepIndex = editIdx;
            drawerStepKind = kind;
            drawerTargetSheetId = curSheet->id;

            stepDrawerHost->setEditor(std::move(editor));
            rightPaneStack->setCurrentIndex(1);
            rightPaneStack->setVisible(true);
            if (sheetSplitter) {
                const int totalW = std::max(860, sheetSplitter->width());
                const int drawerW = std::min(preferredW, std::max(400, totalW - 420));
                sheetSplitter->setSizes({std::max(420, totalW - drawerW), drawerW});
            }
            if (pipelineRibbon) {
                pipelineRibbon->setEditingStepIndex(editIdx);
            }
            syncInspectorRibbonState();
            if (chartWidget && chartWidget->isVisible()) {
                clampChartHeight();
            }
        };

        if (drawerOpen) {
            guardDrawerTransition(nullptr, std::move(openImpl));
        } else {
            openImpl();
        }
    }

    void syncChromeForContext() {
        const int mode = mainStack ? mainStack->currentIndex() : 0;
        const bool onWelcome = isOnWelcomeView();

        // A.2 零跳动顶栏：inspectorToggleBtn 常驻右侧最边缘占位，仅在活跃分析工作表态可点
        if (inspectorToggleBtn) {
            const bool canInspect = (mode == 0 && !onWelcome);
            inspectorToggleBtn->setEnabled(canInspect);
            inspectorToggleBtn->setToolTip(
                canInspect ? QStringLiteral("展开 / 收起右侧检查器 (⌘\\)")
                           : QStringLiteral("右侧检查器（打开分析工作表后可用）"));
        }
        if (catalogDelegate) {
            catalogDelegate->setAnalysisModeActive(mode == 0);
        }
        syncInspectorRibbonState();

        // 状态栏千分位开关在 Welcome 专著页隐藏
        if (thousandSepSwitch) {
            thousandSepSwitch->setVisible(!onWelcome);
        }

        applyActiveModeStatus();
    }

    void applyCatalogVisibilityForMode(int mode) {
        const int m = std::clamp(mode, 0, 2);
        bool wantVisible = catalogPrefPerMode[static_cast<size_t>(m)];
        if (m == 0 && isOnWelcomeView()) {
            // Welcome (0 工作表) 自动隐藏左侧目录以展现 860px 瑞士专著，保留 catalogPrefPerMode[0] = true
            wantVisible = welcomeCatalogManualOpen;
        }
        catalogPanel->setVisible(wantVisible);
        catalogToggleBtn->setChecked(wantVisible);
        syncFolioLeftMargins();
        if (wantVisible && bodySplitter) {
            const int totalW = std::max(1000, bodySplitter->width());
            bodySplitter->setSizes({kCatalogDefaultWidth, std::max(600, totalW - kCatalogDefaultWidth)});
        }
    }

    void clampChartHeight() {
        if (!gridChartSplitter || !chartWidget || !chartWidget->isVisible()) return;
        const int totalH = std::max(560, gridChartSplitter->height());
        // 与非模态右侧抽屉共存时保留 DataGrid >= 42% 高度 (#131)；常规下图表 40%（1440×900 下 min 310px）
        const int minGridH = drawerOpen ? std::max(260, static_cast<int>(std::round(totalH * 0.44)))
                                        : 250;
        const int targetChartH = std::max(
            totalH >= 640 ? 310 : static_cast<int>(std::round(totalH * 0.40)),
            static_cast<int>(std::round(totalH * 0.40)));
        const int clampedChartH = std::min(targetChartH, std::max(220, totalH - minGridH));
        const int gridH = std::max(minGridH, totalH - clampedChartH);
        gridChartSplitter->setSizes({gridH, clampedChartH});
    }

    void openDiffWithBaseline(const QString& leftRel, const QString& rightRel = {}) {
        TableDiffSpec sp = tableDiffView->currentSpec();
        sp.left_relation = studio::toStd(leftRel);
        if (!rightRel.isEmpty()) {
            sp.right_relation = studio::toStd(rightRel);
        }
        tableDiffView->setSpec(sp);
        q->switchViewMode(2);
        if (!rightRel.isEmpty()) {
            tableDiffView->runDiff();
        }
    }

    void rebuildWelcomeLedger() {
        if (!welcomeLedgerLayout || !welcomeLedgerHost) return;
        while (QLayoutItem* item = welcomeLedgerLayout->takeAt(0)) {
            if (auto* w = item->widget()) {
                w->hide();
                w->setParent(nullptr);
                w->deleteLater();
            }
            delete item;
        }

        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();

        if (welcomeQuickDiffBtn) {
            welcomeQuickDiffBtn->setVisible(relations.size() >= 2);
        }

        if (relations.empty()) {
            if (welcomeTablesHeader) {
                welcomeTablesHeader->setText(QStringLiteral("工作流概览"));
            }
            struct GuideStep {
                const char* num;
                const char* text;
            };
            const GuideStep steps[] = {
                {"01", "拖放或导入本地 CSV、Excel、Parquet、JSON、SQLite 或 DuckDB 数据集"},
                {"02", "通过可视化非破坏步骤流水线筛选、派生计算、汇总透视与维度下钻"},
                {"03", "一键切换多标签 SQL 工作台或主键表对比，全程 100% 本地离线执行"},
            };
            for (int i = 0; i < 3; ++i) {
                auto* lineW = new QWidget(welcomeLedgerHost);
                lineW->setObjectName(QStringLiteral("welcomeGuideRow"));
                lineW->setStyleSheet(
                    i < 2 ? QStringLiteral("QWidget#welcomeGuideRow { background:transparent; border-bottom:1px solid %1; }")
                                .arg(p.border_hairline.name())
                          : QStringLiteral("QWidget#welcomeGuideRow { background:transparent; }"));
                auto* rl = new QHBoxLayout(lineW);
                rl->setContentsMargins(2, 14, 2, 14);
                rl->setSpacing(12);

                auto* numL = new QLabel(QString::fromLatin1(steps[i].num), lineW);
                numL->setFont(tm.monoFont(11.0, true));
                numL->setFixedWidth(22);
                numL->setAlignment(Qt::AlignLeft | Qt::AlignTop);
                numL->setStyleSheet(
                    QStringLiteral("color:%1; background:transparent; border:none; padding-top:2px;")
                        .arg(p.accent.name()));

                auto* descL = new QLabel(QString::fromUtf8(steps[i].text), lineW);
                descL->setWordWrap(true);
                descL->setFont(tm.uiFont(13, QFont::Normal));
                descL->setStyleSheet(
                    QStringLiteral("color:%1; background:transparent; border:none;")
                        .arg(p.text_secondary.name()));

                rl->addWidget(numL, 0);
                rl->addWidget(descL, 1);
                welcomeLedgerLayout->addWidget(lineW);
            }
            welcomeLedgerLayout->addStretch(1);
            return;
        }

        if (welcomeTablesHeader) {
            welcomeTablesHeader->setText(
                QStringLiteral("工作区数据表 · %1").arg(relations.size()));
        }

        const int showCount = static_cast<int>(relations.size());
        for (int i = 0; i < showCount; ++i) {
            const auto& rel = relations[static_cast<size_t>(i)];
            const QString rName = studio::toQ(rel.name);
            QString meta;
            if (rel.estimated_rows >= 0 && rel.column_count > 0) {
                meta = QStringLiteral("%1 行 · %2 列")
                           .arg(studio::formatGroupedInt(rel.estimated_rows))
                           .arg(rel.column_count);
            } else if (rel.estimated_rows >= 0) {
                meta = QStringLiteral("%1 行").arg(studio::formatGroupedInt(rel.estimated_rows));
            } else {
                meta = QStringLiteral("%1 列").arg(rel.column_count);
            }

            // 查找默认表对比对端表（优先选择另一张不同名的数据表）
            QString peerName;
            for (const auto& other : relations) {
                if (other.name != rel.name) {
                    peerName = studio::toQ(other.name);
                    break;
                }
            }

            auto* row = new WelcomeLedgerRow(
                rName, meta, rel.kind == RelationKind::ExternalView, i + 1 < showCount,
                [this, rName]() { q->createSheetFromRelation(rName); },
                [this, rName]() {
                    sqlWorkbench->openSqlInNewTab(
                        rName, QStringLiteral("SELECT *\nFROM %1\nLIMIT 200;")
                                   .arg(studio::toQ(quote_ident(studio::toStd(rName)))));
                    q->switchViewMode(1);
                },
                [this, rName, peerName]() { openDiffWithBaseline(rName, peerName); },
                welcomeLedgerHost);
            welcomeLedgerLayout->addWidget(row);
        }
        welcomeLedgerLayout->addStretch(1);
    }

    void refreshThemeStyles() {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const bool dark = (tm.mode() == ThemeMode::Dark);

        QString qss = tm.buildStylesheet() + QLatin1Char('\n') + studio::buildStudioChromeQss();
        if (qApp) {
            qApp->setStyleSheet(qss);
        }
        q->setStyleSheet(studio::buildStudioChromeQss());

        // 44px 顶栏图标与单色哑光品牌徽标
        catalogToggleBtn->setIcon(renderIcon(IconId::SidebarLeft, p.text_secondary, 15, 1.55));
        brandIcon->setPixmap(renderBrandMark(22, dark));
        brandTitle->setFont(tm.uiFont(14, QFont::DemiBold));
        brandTitle->setStyleSheet(
            QStringLiteral("color:%1; font-weight:600; font-size:14px; background:transparent;")
                .arg(p.text_primary.name()));
        brandSlash->setStyleSheet(
            QStringLiteral("color:%1; font-size:13px; background:transparent;")
                .arg(p.border_strong.name()));
        if (dirtyDot) {
            dirtyDot->setStyleSheet(
                dirty ? QStringLiteral("background:%1; border-radius:3px;").arg(p.semantic_changed.name())
                      : QStringLiteral("background:transparent; border-radius:3px;"));
        }
        if (topRightSep) {
            topRightSep->setStyleSheet(QStringLiteral("background:%1;").arg(p.border_hairline.name()));
        }

        if (cmdSearchIcon) {
            cmdSearchIcon->setPixmap(renderIconPixmap(IconId::Search, p.text_muted, 13, 1.6));
        }
        importBtn->setIcon(renderIcon(IconId::Plus, p.primary_fg, 12, 1.85));
        themeToggleBtn->setIcon(
            renderIcon(dark ? IconId::Sun : IconId::Moon, p.text_secondary, 15, 1.6));

        // 左侧目录刷新图标与标题栏重绘
        refreshCatBtn->setIcon(renderIcon(IconId::Refresh, p.text_secondary, 14, 1.55));
        if (catalogHeaderBar) catalogHeaderBar->update();

        // Welcome 瑞士专著页（零辉光、零营销标语、零图标方块）
        if (welcomeBrandMark) {
            welcomeBrandMark->setPixmap(renderBrandMark(34, dark));
        }
        if (welcomeTitleLabel) {
            welcomeTitleLabel->setFont(tm.displayFont(28));
            welcomeTitleLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:28px; font-weight:600; background:transparent;")
                    .arg(p.text_primary.name()));
        }
        if (welcomeSubLabel) {
            welcomeSubLabel->setFont(tm.uiFont(14, QFont::Normal));
            welcomeSubLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:14px; font-weight:400; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        for (QFrame* rule :
             {welcomeMastheadRule, welcomeCenterRule, welcomeLedgerHeaderRule, welcomeFooterRule}) {
            if (rule) {
                rule->setStyleSheet(QStringLiteral("background:%1;").arg(p.border_hairline.name()));
            }
        }
        if (welcomeDropIcon) {
            welcomeDropIcon->setPixmap(renderIconPixmap(IconId::LocalImport, p.text_secondary, 22, 1.45));
        }
        if (welcomeDropHint) {
            welcomeDropHint->setFont(tm.uiFont(14, QFont::Medium));
            welcomeDropHint->setStyleSheet(
                QStringLiteral("color:%1; font-size:14px; font-weight:500; background:transparent;")
                    .arg(p.text_primary.name()));
        }
        if (welcomeFormatsLabel) {
            welcomeFormatsLabel->setFont(tm.captionFont(12, false));
            welcomeFormatsLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:12px; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeImportBtn) {
            welcomeImportBtn->setIcon(renderIcon(IconId::LocalImport, p.primary_fg, 14, 1.65));
            studio::polishWidget(welcomeImportBtn);
        }
        if (welcomeTablesHeader) {
            welcomeTablesHeader->setFont(tm.captionFont(12, true));
            welcomeTablesHeader->setStyleSheet(
                QStringLiteral("color:%1; font-size:12px; font-weight:500; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeQuickDiffBtn) {
            welcomeQuickDiffBtn->setStyleSheet(
                QStringLiteral(
                    "QPushButton { background:transparent; color:%1; border:none; padding:0px 4px; "
                    "font-size:12px; font-weight:500; min-height:0px; }"
                    "QPushButton:hover { color:%2; }")
                    .arg(p.text_muted.name(), p.accent.name()));
        }
        if (welcomeFooterLegend) {
            welcomeFooterLegend->setFont(tm.captionFont(12, false));
            welcomeFooterLegend->setStyleSheet(
                QStringLiteral("color:%1; font-size:12px; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeActionsHost) welcomeActionsHost->update();
        if (welcomeDropWell) welcomeDropWell->update();
        rebuildWelcomeLedger();

        // 28px 静默状态栏（12px CJK/等宽遥测 + 4 色语义状态点）
        statusMetricsLabel->setFont(tm.captionFont(12, false));
        statusMetricsLabel->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; background:transparent;")
                .arg(p.text_secondary.name()));
        if (statusContextLabel) {
            statusContextLabel->setFont(tm.monoFont(11.0, false));
            statusContextLabel->setStyleSheet(
                QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        }
        cancelQueryBtn->setIcon(renderIcon(IconId::Stop, p.semantic_removed, 10, 1.7));

        applyActiveModeStatus();
        syncInspectorRibbonState();
        catalogTree->viewport()->update();
    }

    int findLastEnabledAggregateStep(const PipelineDef& pipe, int upTo) const {
        int limit = std::min(upTo, static_cast<int>(pipe.steps.size()) - 1);
        for (int i = limit; i >= 0; --i) {
            const auto& st = pipe.steps[static_cast<size_t>(i)];
            if (st.enabled && st.kind == StepKind::AggregatePivot) {
                return i;
            }
        }
        return -1;
    }

    StepEditorContext makeStepEditorContext(int upToStepBeforeEdit) {
        StepEditorContext ctx;
        ctx.engine = engine;
        ctx.compiler = compiler;
        ctx.catalogRelations = relations;

        auto* sheet = activeSheet();
        if (!sheet || !compiler || !engine) return ctx;

        auto comp = compiler->compile(sheet->pipeline, upToStepBeforeEdit);
        if (comp.has_value()) {
            ctx.prevStepSql = studio::toQ(comp->sql);
            auto desc = engine->describe_sql(comp->sql);
            if (desc.has_value()) {
                ctx.inputColumns = std::move(desc.value());
            }
        }
        if (ctx.inputColumns.empty()) {
            ctx.inputColumns = activeColumns;
        }
        return ctx;
    }

    void triggerBriefProfileAsync(const QString& sql) {
        if (!engine || sql.trimmed().isEmpty()) return;
        const uint64_t gen = profileGen.fetch_add(1) + 1;
        joinProfileWorker();

        const std::string stdSql = studio::toStd(sql);
        profileWorker = std::thread([this, gen, stdSql]() {
            auto res = engine->profile_columns_brief(stdSql, 48);
            QMetaObject::invokeMethod(
                q,
                [this, gen, res = std::move(res)]() mutable {
                    if (profileGen.load() != gen) return;
                    if (res.has_value() && dataGrid) {
                        dataGrid->setColumnProfiles(res.value());
                    }
                },
                Qt::QueuedConnection);
        });
    }

    void rebuildCatalogTree() {
        catalogTree->clear();

        const int totalItems = static_cast<int>(relations.size() + state.sheets.size() +
                                                state.hierarchies.size());
        const QString query = catalogFilterEdit ? catalogFilterEdit->text().trimmed().toLower() : QString();
        const bool showFilter = (totalItems > 8 || !query.isEmpty());
        if (catalogFilterEdit) {
            catalogFilterEdit->setVisible(showFilter);
        }
        if (catalogFilterWrap) {
            catalogFilterWrap->setVisible(showFilter);
        }
        auto matchesQuery = [&](const QString& name) {
            return query.isEmpty() || name.toLower().contains(query);
        };

        auto makeGroup = [&](const QString& title, int count) {
            auto* g = new QTreeWidgetItem(catalogTree);
            g->setText(0, title);
            g->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Group));
            g->setData(0, kRoleCount, count);
            g->setFlags(g->flags() & ~Qt::ItemIsSelectable);
            g->setExpanded(true);
            return g;
        };

        std::vector<RelationInfo> managed;
        std::vector<RelationInfo> external;
        for (const auto& r : relations) {
            if (!matchesQuery(studio::toQ(r.name))) continue;
            if (r.kind == RelationKind::ExternalView) external.push_back(r);
            else managed.push_back(r);
        }

        std::vector<const SheetDef*> filteredSheets;
        for (const auto& s : state.sheets) {
            if (matchesQuery(studio::toQ(s.name))) filteredSheets.push_back(&s);
        }

        std::vector<const DimensionHierarchy*> filteredHiers;
        for (const auto& h : state.hierarchies) {
            if (matchesQuery(studio::toQ(h.name))) filteredHiers.push_back(&h);
        }

        // 托管数据表（空时不显示除非全部为空且未过滤）
        if (!managed.empty() || (external.empty() && filteredSheets.empty() && filteredHiers.empty())) {
            auto* gManaged = makeGroup(QStringLiteral("托管数据表"), static_cast<int>(managed.size()));
            for (const auto& r : managed) {
                auto* it = new QTreeWidgetItem(gManaged);
                it->setText(0, studio::toQ(r.name));
                QString meta;
                if (r.estimated_rows >= 0) {
                    meta = QStringLiteral("%1 行").arg(studio::formatGroupedInt(r.estimated_rows));
                } else if (r.column_count > 0) {
                    meta = QStringLiteral("%1 列").arg(r.column_count);
                }
                it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Table));
                it->setData(0, kRoleId, studio::toQ(r.name));
                it->setData(0, kRoleMeta, meta);
                it->setToolTip(
                    0, QStringLiteral("%1（%2 行 · %3 列）\n点击右侧「+」或双击创建分析工作表")
                           .arg(studio::toQ(r.name))
                           .arg(r.estimated_rows >= 0 ? studio::formatGroupedInt(r.estimated_rows)
                                                      : QStringLiteral("?"))
                           .arg(r.column_count));
            }
        }

        // 分析工作表（有内容时显示）
        if (!filteredSheets.empty()) {
            auto* gSheets = makeGroup(QStringLiteral("分析工作表"),
                                      static_cast<int>(filteredSheets.size()));
            for (const auto* s : filteredSheets) {
                auto* it = new QTreeWidgetItem(gSheets);
                const bool isCur = (s->id == state.active_sheet_id);
                it->setText(0, studio::toQ(s->name));
                it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Sheet));
                it->setData(0, kRoleId, studio::toQ(s->id));
                it->setData(0, kRoleMeta, QStringLiteral("%1 步").arg(s->pipeline.steps.size()));
                it->setData(0, kRoleActive, isCur);
                if (isCur) {
                    catalogTree->setCurrentItem(it);
                }
            }
        }

        // 严格隐藏 0 项空分组（外部链接视图、维度层级），直到 count > 0！
        if (!external.empty()) {
            auto* gExt = makeGroup(QStringLiteral("外部链接视图"), static_cast<int>(external.size()));
            for (const auto& r : external) {
                auto* it = new QTreeWidgetItem(gExt);
                it->setText(0, studio::toQ(r.name));
                it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::ExternalView));
                it->setData(0, kRoleId, studio::toQ(r.name));
                it->setData(0, kRoleMeta, QStringLiteral("%1 列").arg(r.column_count));
                it->setToolTip(0, studio::toQ(r.source_path));
            }
        }

        if (!filteredHiers.empty()) {
            auto* gHier = makeGroup(QStringLiteral("维度层级"), static_cast<int>(filteredHiers.size()));
            for (const auto* h : filteredHiers) {
                auto* it = new QTreeWidgetItem(gHier);
                it->setText(0, studio::toQ(h->name));
                it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Hierarchy));
                it->setData(0, kRoleId, studio::toQ(h->id));
                it->setData(0, kRoleMeta, QStringLiteral("%1 级").arg(h->levels.size()));
            }
        }

        rebuildWelcomeLedger();
        if (isOnWelcomeView()) {
            applyActiveModeStatus();
        }
    }

    void executeActiveSheet() {
        auto* sheet = activeSheet();
        if (!sheet || !compiler || !engine) {
            analysisStack->setCurrentIndex(0);
            pipelineRibbon->clear();
            pipelinePanel->clear();
            drillBar->setDrillThroughBanner(false);
            drillBar->setTimeTravelBanner(false);
            drillBar->setDrillState(std::nullopt, DrillState{});
            activeCompiledSql.clear();
            applyCatalogVisibilityForMode(mainStack->currentIndex());
            syncChromeForContext();
            return;
        }

        const bool wasOnWelcome = (analysisStack->currentIndex() == 0);
        const bool wasDrillBarVis = drillBar && !drillBar->isHidden();
        analysisStack->setCurrentIndex(1);
        if (wasOnWelcome) {
            welcomeCatalogManualOpen = false;
            applyCatalogVisibilityForMode(mainStack->currentIndex());
        }
        syncChromeForContext();

        const int stepCount = static_cast<int>(sheet->pipeline.steps.size());
        const int rawPreview = sheet->view_state.active_preview_step;
        int compileCutoff = stepCount - 1;
        int panelPreviewState = PipelinePanel::kPreviewAllSteps;
        bool isTimeTravel = false;

        if (rawPreview == PipelinePanel::kPreviewSourceOnly) {
            compileCutoff = -1;
            panelPreviewState = PipelinePanel::kPreviewSourceOnly;
            isTimeTravel = (stepCount > 0);
        } else if (rawPreview >= 0 && rawPreview < stepCount) {
            compileCutoff = rawPreview;
            panelPreviewState = rawPreview;
            isTimeTravel = (rawPreview < stepCount - 1);
        } else {
            compileCutoff = stepCount - 1;
            panelPreviewState = (stepCount > 0) ? (stepCount - 1) : PipelinePanel::kPreviewSourceOnly;
            isTimeTravel = false;
        }

        auto compRes = compiler->compile(sheet->pipeline, compileCutoff);
        if (!compRes.has_value()) {
            setModeStatus(0, StatusTone::Error,
                          QStringLiteral("步骤编译失败：%1")
                              .arg(studio::toQ(compRes.error().full_message())),
                          false);
            return;
        }
        QString compiledSql = studio::toQ(compRes->sql);

        if (isTimeTravel) {
            QString lbl = (compileCutoff < 0)
                              ? QStringLiteral("原始表 %1").arg(studio::toQ(sheet->pipeline.source_relation))
                              : QStringLiteral("第 %1 步 · %2")
                                    .arg(compileCutoff + 1)
                                    .arg(studio::toQ(sheet->pipeline.steps[static_cast<size_t>(compileCutoff)].label));
            drillBar->setTimeTravelBanner(true, lbl);
        } else {
            drillBar->setTimeTravelBanner(false);
        }

        std::vector<DimensionHierarchy> matchingHiers;
        for (const auto& h : state.hierarchies) {
            if (h.source_relation.empty() || h.source_relation == sheet->pipeline.source_relation) {
                matchingHiers.push_back(h);
            }
        }
        const QString activeHierId = studio::toQ(sheet->drill_state.hierarchy_id);
        drillBar->setHierarchies(matchingHiers, activeHierId);
        pipelineRibbon->setHierarchies(matchingHiers, activeHierId);

        std::optional<DimensionHierarchy> activeHier;
        if (sheet->drill_state.active && !sheet->drill_state.hierarchy_id.empty()) {
            if (auto* h = findHierarchy(sheet->drill_state.hierarchy_id)) {
                activeHier = *h;
            }
        }
        drillBar->setDrillState(activeHier, sheet->drill_state);

        QString sqlToRun = compiledSql;
        const int aggIdx = findLastEnabledAggregateStep(sheet->pipeline, compileCutoff);
        bool hierarchyMode = false;

        if (inDrillThrough && !activeDrillThroughSql.isEmpty()) {
            sqlToRun = activeDrillThroughSql;
        } else if (activeHier.has_value()) {
            auto hSql = compiler->compile_hierarchy_drill(sheet->pipeline, aggIdx, *activeHier,
                                                          sheet->drill_state);
            if (hSql.has_value()) {
                sqlToRun = studio::toQ(hSql.value());
                hierarchyMode = true;
            }
        }

        activeCompiledSql = sqlToRun;
        pipelineRibbon->setPipeline(sheet->pipeline, panelPreviewState);
        pipelineRibbon->setHasDrillableContext(!inDrillThrough &&
                                               (aggIdx >= 0 || hierarchyMode || !matchingHiers.empty()));
        pipelinePanel->setPipeline(sheet->pipeline, panelPreviewState, sqlToRun);
        syncInspectorRibbonState();

        // D2-c：撤销、停用或时间旅行时同步校准/清理图表筛选徽章
        syncChartFilterBadge(sheet, compileCutoff);

        QString rightCtx;
        if (inDrillThrough) {
            rightCtx = QStringLiteral("明细穿透");
        } else if (isTimeTravel) {
            rightCtx = QStringLiteral("时间旅行");
        } else if (stepCount > 0) {
            rightCtx = QStringLiteral("%1 步").arg(stepCount);
        }
        setModeRightContext(0, rightCtx);

        dataGrid->clearHoverHighlight();
        dataGrid->setFrozenColumnCount(sheet->view_state.frozen_columns);
        dataGrid->setDrillEnabled(!inDrillThrough && (aggIdx >= 0 || hierarchyMode), hierarchyMode);
        dataGrid->setQuery(sqlToRun, QStringLiteral("sheet_%1").arg(studio::toQ(sheet->id)));
        // D2-a：恢复流水线中最近生效 SortSlice 步骤的列头排序指示
        syncGridSortIndicator(sheet, compileCutoff);

        pipelineRibbon->setChartChecked(sheet->view_state.show_chart);
        chartWidget->setVisible(sheet->view_state.show_chart);
        const bool isDrillBarVis = drillBar && !drillBar->isHidden();
        if (sheet->view_state.show_chart && (wasDrillBarVis != isDrillBarVis || wasOnWelcome)) {
            clampChartHeight();
            QTimer::singleShot(0, q, [this]() { clampChartHeight(); });
        } else if (sheet->view_state.show_chart) {
            clampChartHeight();
            QTimer::singleShot(0, q, [this]() { clampChartHeight(); });
        }

        // D2-b：仅更新字段列表，不在 executeActiveSheet() 重复触发图表查询；统一由 dataGrid::queryFinished 单次原子刷新！
        if (auto desc = engine->describe_sql(studio::toStd(sqlToRun)); desc.has_value()) {
            activeColumns = std::move(desc.value());
            pipelinePanel->setAvailableColumns(activeColumns);
        }
    }

    PipelineStep buildQuickFilterStep(const QString& column, FilterOp op,
                                      const QStringList& values) const {
        FilterNode cond;
        cond.is_group = false;
        cond.column = studio::toStd(column);
        cond.op = op;
        cond.value_type = "text";
        for (const auto& c : activeColumns) {
            if (studio::toQ(c.name) == column) {
                cond.value_type = studio::toStd(studio::valueTypeFromCategory(c.category));
                break;
            }
        }
        if (studio::filterOpIsList(op)) {
            for (const QString& v : values) cond.values.push_back(studio::toStd(v));
        } else if (studio::filterOpNeedsTwoValues(op) && values.size() >= 2) {
            cond.value = studio::toStd(values[0]);
            cond.value2 = studio::toStd(values[1]);
        } else if (!values.isEmpty()) {
            cond.value = studio::toStd(values[0]);
        }
        FilterSpec spec;
        spec.root = FilterNode::make_group(LogicOp::And, false);
        spec.root.children.push_back(std::move(cond));

        PipelineStep step;
        step.id = generate_id("stp");
        step.kind = StepKind::Filter;
        step.label = studio::toStd(QStringLiteral("筛选 %1").arg(column));
        step.enabled = true;
        step.spec = std::move(spec);
        return step;
    }

    std::string applyQuickFilter(const QString& column, FilterOp op, const QStringList& values) {
        auto* s = activeSheet();
        if (!s) return {};
        PipelineStep step = buildQuickFilterStep(column, op, values);
        const std::string newId = step.id;
        q->appendStepToActiveSheet(step);
        return newId;
    }

    // D2-c：二次点击图表柱子时，若末步已是图表筛选步则原位替换，避免堆积孤立筛选步
    std::string applyOrReplaceChartFilter(const QString& column, FilterOp op,
                                          const QStringList& values) {
        auto* s = activeSheet();
        if (!s) return {};
        if (!lastChartFilterStepId.empty() && !s->pipeline.steps.empty() &&
            s->pipeline.steps.back().id == lastChartFilterStepId &&
            (s->view_state.active_preview_step == PipelinePanel::kPreviewAllSteps ||
             s->view_state.active_preview_step == static_cast<int>(s->pipeline.steps.size()) - 1)) {
            PipelineStep replacement = buildQuickFilterStep(column, op, values);
            replacement.id = lastChartFilterStepId;
            pushUndoSnapshot(QStringLiteral("更新图表筛选「%1」").arg(column));
            s->pipeline.steps.back() = std::move(replacement);
            inDrillThrough = false;
            activeDrillThroughSql.clear();
            drillBar->setDrillThroughBanner(false);
            markDirty();
            rebuildCatalogTree();
            executeActiveSheet();
            return lastChartFilterStepId;
        }
        return applyQuickFilter(column, op, values);
    }

    void openHierarchyManager() {
        auto* sheet = activeSheet();
        QString srcRel = sheet ? studio::toQ(sheet->pipeline.source_relation) : QString();
        std::vector<ColumnSchema> cols = activeColumns;
        if (engine && !srcRel.isEmpty()) {
            if (auto d = engine->describe_sql("SELECT * FROM " + quote_ident(studio::toStd(srcRel)) +
                                              " LIMIT 0");
                d.has_value()) {
                cols = std::move(d.value());
            }
        }
        HierarchyEditorDialog dlg(srcRel, cols, state.hierarchies, q);
        if (dlg.exec() == QDialog::Accepted) {
            state.hierarchies = dlg.hierarchies();
            markDirty();
            rebuildCatalogTree();
            if (sheet) executeActiveSheet();
        }
    }

    void materializeActiveSheet(bool asView, QWidget* anchorWidget = nullptr) {
        auto* sheet = activeSheet();
        if (!sheet || !engine || activeCompiledSql.isEmpty()) return;
        const QString defaultName =
            studio::toQ(sanitize_table_name(sheet->name + (asView ? "_view" : "_table")));
        const QString kindZh = asView ? QStringLiteral("视图") : QStringLiteral("托管表");
        const QString title =
            asView ? QStringLiteral("保存为 DuckDB 视图") : QStringLiteral("物化为 DuckDB 托管表");
        const QString sqlSnapshot = activeCompiledSql;

        QWidget* anchor = anchorWidget;
        if (!anchor) {
            anchor = (catalogPanel && !catalogPanel->isHidden())
                         ? static_cast<QWidget*>(catalogTree)
                         : static_cast<QWidget*>(workspacePillBtn);
        }

        showAnchoredPromptPopover(
            anchor, title,
            QStringLiteral("输入目标%1名称…").arg(kindZh),
            defaultName,
            asView ? QStringLiteral("保存视图") : QStringLiteral("物化建表"),
            [kindZh](const QString& raw) -> QString {
                const QString trimmed = raw.trimmed();
                if (trimmed.isEmpty()) return QStringLiteral("请输入%1名称").arg(kindZh);
                const QString safe = studio::toQ(sanitize_table_name(studio::toStd(trimmed)));
                return QStringLiteral("实际%1名：%2").arg(kindZh, safe);
            },
            [this, asView, kindZh, sqlSnapshot](const QString& raw) -> QString {
                const QString trimmed = raw.trimmed();
                if (trimmed.isEmpty()) {
                    return QStringLiteral("名称不能为空");
                }
                const std::string safeName = sanitize_table_name(studio::toStd(trimmed));
                const std::string ddl =
                    (asView ? "CREATE OR REPLACE VIEW " : "CREATE OR REPLACE TABLE ") +
                    quote_ident(safeName) + " AS " + studio::toStd(sqlSnapshot);
                auto res = engine->execute_ddl(ddl);
                if (!res.has_value()) {
                    return studio::toQ(res.error().full_message());
                }
                markDirty();
                q->refreshCatalog();
                const QString msg = QStringLiteral("已生成%1 \"%2\"")
                                        .arg(kindZh, studio::toQ(safeName));
                showTransientStatus(msg);
                if (toastHost) {
                    toastHost->success(msg);
                }
                return QString();
            });
    }

    void branchActiveSheet(int upToStep) {
        auto* cur = activeSheet();
        if (!cur) return;
        SheetDef copy;
        copy.id = generate_id("sheet");
        copy.name = cur->name + " (分支)";
        copy.pipeline.version = cur->pipeline.version;
        copy.pipeline.source_relation = cur->pipeline.source_relation;
        int limit = std::min(upToStep, static_cast<int>(cur->pipeline.steps.size()) - 1);
        for (int i = 0; i <= limit; ++i) {
            PipelineStep st = cur->pipeline.steps[static_cast<size_t>(i)];
            st.id = generate_id("stp");
            copy.pipeline.steps.push_back(std::move(st));
        }
        copy.sort_order = static_cast<int32_t>(state.sheets.size());
        const std::string newId = copy.id;
        state.sheets.push_back(std::move(copy));
        inDrillThrough = false;
        activeDrillThroughSql.clear();
        drillBar->setDrillThroughBanner(false);
        markDirty();
        q->activateSheet(studio::toQ(newId));
    }

    void handleAddStep(StepKind kind) {
        openStepEditor(kind, -1, nullptr);
    }

    void handleEditStep(int index) {
        auto* s = activeSheet();
        if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) return;
        openStepEditor(s->pipeline.steps[static_cast<size_t>(index)].kind, index, nullptr);
    }

    void handleDeleteStep(int index) {
        auto* s = activeSheet();
        if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) return;
        if (drawerOpen && drawerEditStepIndex == index) {
            closeDrawerImmediate();
        }
        const auto& delSt = s->pipeline.steps[static_cast<size_t>(index)];
        const QString lbl = delSt.label.empty() ? studio::toQ(step_kind_label_zh(delSt.kind))
                                                : studio::toQ(delSt.label);
        pushUndoSnapshot(QStringLiteral("删除步骤「%1」").arg(lbl));
        const std::string targetSheetId = s->id;
        const size_t expectedUndoDepth = sheetHistory[targetSheetId].undo_stack.size();

        if (delSt.id == lastChartFilterStepId) {
            lastChartFilterStepId.clear();
            chartWidget->setActiveFilterBadge({});
        }
        s->pipeline.steps.erase(s->pipeline.steps.begin() + index);
        s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
        inDrillThrough = false;
        drillBar->setDrillThroughBanner(false);
        markDirty();
        rebuildCatalogTree();
        executeActiveSheet();

        // Tier 1 非阻塞撤销 Toast（严格校验 targetSheetId + expectedUndoDepth 防过期误撤，#131/#132）
        if (toastHost) {
            toastHost->showToast(ToastSpec{
                ToastTone::Info,
                QStringLiteral("已删除步骤「%1」").arg(lbl),
                QStringLiteral("撤销"),
                [this, targetSheetId, expectedUndoDepth]() {
                    auto* cur = activeSheet();
                    if (!cur || cur->id != targetSheetId) return;
                    auto it = sheetHistory.find(targetSheetId);
                    if (it == sheetHistory.end() ||
                        it->second.undo_stack.size() != expectedUndoDepth) {
                        return;
                    }
                    q->undoActiveSheet();
                },
                4500});
        }
    }

    void handleToggleStepEnabled(int index, bool enabled) {
        auto* s = activeSheet();
        if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) return;
        const auto& st = s->pipeline.steps[static_cast<size_t>(index)];
        const QString lbl = st.label.empty() ? studio::toQ(step_kind_label_zh(st.kind))
                                             : studio::toQ(st.label);
        pushUndoSnapshot(
            QStringLiteral("%1步骤「%2」")
                .arg(enabled ? QStringLiteral("启用") : QStringLiteral("停用"), lbl));
        s->pipeline.steps[static_cast<size_t>(index)].enabled = enabled;
        inDrillThrough = false;
        drillBar->setDrillThroughBanner(false);
        markDirty();
        executeActiveSheet();
    }

    void handleMoveStep(int fromIndex, int toIndex) {
        auto* s = activeSheet();
        if (!s) return;
        const int n = static_cast<int>(s->pipeline.steps.size());
        if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n) return;
        pushUndoSnapshot(QStringLiteral("调整步骤顺序"));
        std::swap(s->pipeline.steps[static_cast<size_t>(fromIndex)],
                  s->pipeline.steps[static_cast<size_t>(toIndex)]);
        s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
        markDirty();
        executeActiveSheet();
    }

    void handleHierarchySelected(const QString& hierId) {
        auto* s = activeSheet();
        if (!s) return;
        pushUndoSnapshot(hierId.isEmpty() ? QStringLiteral("退出维度层级")
                                          : QStringLiteral("切换维度层级"));
        inDrillThrough = false;
        activeDrillThroughSql.clear();
        drillBar->setDrillThroughBanner(false);
        if (hierId.isEmpty()) {
            s->drill_state = DrillState{};
        } else {
            s->drill_state = DrillState{true, studio::toStd(hierId), 0, {}};
        }
        markDirty();
        executeActiveSheet();
    }

    void applyGlobalQuickFilter(const QString& keyword, bool caseSensitive) {
        const QString kw = keyword.trimmed();
        if (kw.isEmpty()) return;
        auto* s = activeSheet();
        if (!s || activeColumns.empty()) return;

        FilterNode root = FilterNode::make_group(LogicOp::Or, false);
        for (const auto& col : activeColumns) {
            FilterNode cond;
            cond.is_group = false;
            cond.column = col.name;
            cond.op = FilterOp::Contains;
            cond.value = studio::toStd(kw);
            cond.value_type = "text";
            cond.case_sensitive = caseSensitive;
            root.children.push_back(std::move(cond));
        }
        if (root.children.empty()) return;

        FilterSpec spec;
        spec.root = std::move(root);

        PipelineStep step;
        step.id = generate_id("stp");
        step.kind = StepKind::Filter;
        step.label = studio::toStd(QStringLiteral("全列包含「%1」").arg(kw));
        step.enabled = true;
        step.spec = std::move(spec);
        q->appendStepToActiveSheet(step);
    }

    void showOpenWorkspaceFileDialog() {
        QString path = QFileDialog::getOpenFileName(
            q, QStringLiteral("打开 Aurry 工程文件"), QDir::homePath(),
            QStringLiteral("Aurry 工程 (*.aurrydb);;所有文件 (*)"));
        if (!path.isEmpty()) q->openWorkspaceFile(path);
    }

    QTreeWidgetItem* findCatalogItem(CatalogItemKind targetKind, const QString& targetId) const {
        if (!catalogTree) return nullptr;
        for (int g = 0; g < catalogTree->topLevelItemCount(); ++g) {
            auto* grp = catalogTree->topLevelItem(g);
            if (!grp) continue;
            for (int c = 0; c < grp->childCount(); ++c) {
                auto* ch = grp->child(c);
                if (!ch) continue;
                if (static_cast<CatalogItemKind>(ch->data(0, kRoleKind).toInt()) == targetKind &&
                    ch->data(0, kRoleId).toString() == targetId) {
                    return ch;
                }
            }
        }
        return nullptr;
    }

    void beginCatalogSheetInlineRename(const QString& sheetId) {
        SheetDef* targetSheet = nullptr;
        for (auto& s : state.sheets) {
            if (studio::toQ(s.id) == sheetId) {
                targetSheet = &s;
                break;
            }
        }
        if (!targetSheet || !catalogTree) return;
        QTreeWidgetItem* item = findCatalogItem(CatalogItemKind::Sheet, sheetId);
        if (!item) return;

        catalogTree->scrollToItem(item);
        QRect r = catalogTree->visualItemRect(item);
        if (!r.isValid() || r.width() < 40) return;
        // 对齐文字起始位置（图标右侧 32px，右侧留 8px）
        const QRect editRect(r.left() + 30, r.top() + 2,
                             std::max(80, catalogTree->viewport()->width() - 38),
                             std::max(24, r.height() - 4));
        const QString oldName = studio::toQ(targetSheet->name);
        const std::string sid = targetSheet->id;

        beginInlineEdit(
            catalogTree->viewport(), editRect, oldName,
            [this, sid](const QString& newName) {
                const QString trimmed = newName.trimmed();
                if (trimmed.isEmpty()) return;
                for (auto& s : state.sheets) {
                    if (s.id == sid) {
                        if (studio::toQ(s.name) != trimmed) {
                            s.name = studio::toStd(trimmed);
                            markDirty();
                            rebuildCatalogTree();
                        }
                        break;
                    }
                }
            });
    }

    void showCatalogContextMenu(const QPoint& pos) {
        auto* item = catalogTree->itemAt(pos);
        QMenu menu(q);
        if (!item) {
            auto* actImport = menu.addAction(QStringLiteral("导入数据…"));
            auto* actHier = menu.addAction(QStringLiteral("管理维度层级…"));
            connect(actImport, &QAction::triggered, q, [this]() { q->openImportWizard(); });
            connect(actHier, &QAction::triggered, q, [this]() { openHierarchyManager(); });
            menu.exec(catalogTree->viewport()->mapToGlobal(pos));
            return;
        }

        const auto kind = static_cast<CatalogItemKind>(item->data(0, kRoleKind).toInt());
        const QString id = item->data(0, kRoleId).toString();

        if (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView) {
            auto* actNewSheet = menu.addAction(QStringLiteral("新建分析工作表"));
            auto* actSql = menu.addAction(QStringLiteral("在 SQL 工作台查询"));

            // 右键直接移交至表对比："与另一张表对比…"
            std::vector<QString> peers;
            for (const auto& r : relations) {
                const QString rn = studio::toQ(r.name);
                if (rn != id) peers.push_back(rn);
            }
            if (peers.empty()) {
                auto* actDiff = menu.addAction(QStringLiteral("与另一张表对比…"));
                connect(actDiff, &QAction::triggered, q,
                        [this, id]() { openDiffWithBaseline(id); });
            } else {
                auto* diffSubMenu = menu.addMenu(QStringLiteral("与另一张表对比…"));
                for (const QString& peer : peers) {
                    auto* actPeer = diffSubMenu->addAction(
                        QStringLiteral("对比 %1").arg(peer));
                    connect(actPeer, &QAction::triggered, q,
                            [this, id, peer]() { openDiffWithBaseline(id, peer); });
                }
                diffSubMenu->addSeparator();
                auto* actBaseline = diffSubMenu->addAction(QStringLiteral("仅设为基准表并打开表对比"));
                connect(actBaseline, &QAction::triggered, q,
                        [this, id]() { openDiffWithBaseline(id); });
            }

            auto* actExport = menu.addAction(QStringLiteral("导出此表数据…"));
            menu.addSeparator();
            auto* actDrop = menu.addAction(QStringLiteral("删除此表 / 视图"));

            connect(actNewSheet, &QAction::triggered, q,
                    [this, id]() { q->createSheetFromRelation(id); });
            connect(actSql, &QAction::triggered, q, [this, id]() {
                sqlWorkbench->openSqlInNewTab(
                    id, QStringLiteral("SELECT *\nFROM %1\nLIMIT 200;")
                            .arg(studio::toQ(quote_ident(studio::toStd(id)))));
                q->switchViewMode(1);
            });
            connect(actExport, &QAction::triggered, q, [this, id]() {
                ExportDialog dlg(ingest,
                                 QStringLiteral("SELECT * FROM %1")
                                     .arg(studio::toQ(quote_ident(studio::toStd(id)))),
                                 id, q);
                dlg.exec();
            });
            connect(actDrop, &QAction::triggered, q, [this, id, kind]() {
                if (!engine) return;
                const bool isView = (kind == CatalogItemKind::ExternalView);
                QString detail =
                    isView
                        ? QStringLiteral("将移除工作区中的外部链接视图「%1」，不会修改原始磁盘文件。").arg(id)
                        : QStringLiteral("将永久移除工作区中的托管表「%1」，原始磁盘文件不受影响。").arg(id);
                for (const auto& r : relations) {
                    if (studio::toQ(r.name) == id && r.estimated_rows >= 0) {
                        detail = QStringLiteral("表「%1」共 %2 行 · %3 列，删除后不可恢复；原始磁盘文件不受影响。")
                                     .arg(id, studio::formatGroupedInt(r.estimated_rows))
                                     .arg(r.column_count);
                        break;
                    }
                }
                showAnchoredConfirmPopover(
                    catalogTree,
                    isView ? QStringLiteral("删除外部链接视图？") : QStringLiteral("删除托管数据表？"),
                    detail,
                    QStringLiteral("确认删除"),
                    true,
                    [this, id, isView]() {
                        if (!engine) return;
                        std::string ddl = (isView ? "DROP VIEW IF EXISTS " : "DROP TABLE IF EXISTS ") +
                                          quote_ident(studio::toStd(id));
                        auto res = engine->execute_ddl(ddl);
                        if (!res.has_value()) {
                            res = engine->execute_ddl("DROP VIEW IF EXISTS " +
                                                      quote_ident(studio::toStd(id)));
                        }
                        if (res.has_value()) {
                            markDirty();
                            q->refreshCatalog();
                            if (toastHost) {
                                toastHost->info(QStringLiteral("已删除「%1」").arg(id));
                            }
                        } else if (toastHost) {
                            toastHost->error(
                                QStringLiteral("删除失败：%1")
                                    .arg(studio::toQ(res.error().full_message())));
                        }
                    });
            });
        } else if (kind == CatalogItemKind::Sheet) {
            auto* actOpen = menu.addAction(QStringLiteral("打开工作表"));
            auto* actBranch = menu.addAction(QStringLiteral("复制分支工作表"));
            auto* actRename = menu.addAction(QStringLiteral("重命名…"));
            menu.addSeparator();
            auto* actMatTable = menu.addAction(QStringLiteral("物化为 DuckDB 托管表…"));
            auto* actMatView = menu.addAction(QStringLiteral("保存为 DuckDB 视图…"));
            auto* actExport = menu.addAction(QStringLiteral("导出当前结果…"));
            menu.addSeparator();
            auto* actDel = menu.addAction(QStringLiteral("删除工作表"));

            connect(actOpen, &QAction::triggered, q, [this, id]() { q->activateSheet(id); });
            connect(actBranch, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                if (auto* s = activeSheet()) {
                    branchActiveSheet(static_cast<int>(s->pipeline.steps.size()) - 1);
                }
            });
            connect(actRename, &QAction::triggered, q, [this, id]() {
                beginCatalogSheetInlineRename(id);
            });
            connect(actMatTable, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                materializeActiveSheet(false, catalogTree);
            });
            connect(actMatView, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                materializeActiveSheet(true, catalogTree);
            });
            connect(actExport, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                q->openExportDialog();
            });
            connect(actDel, &QAction::triggered, q, [this, id]() {
                const std::string sid = studio::toStd(id);
                QString sheetName;
                size_t stepCnt = 0;
                for (const auto& s : state.sheets) {
                    if (s.id == sid) {
                        sheetName = studio::toQ(s.name);
                        stepCnt = s.pipeline.steps.size();
                        break;
                    }
                }
                auto performDelete = [this, sid, sheetName]() {
                    if (drawerOpen && drawerTargetSheetId == sid) {
                        closeDrawerImmediate();
                    }
                    sheetHistory.erase(sid);
                    std::erase_if(state.sheets, [&](const SheetDef& s) { return s.id == sid; });
                    if (state.active_sheet_id == sid) {
                        state.active_sheet_id = state.sheets.empty() ? "" : state.sheets.front().id;
                    }
                    markDirty();
                    rebuildCatalogTree();
                    executeActiveSheet();
                    if (toastHost && !sheetName.isEmpty()) {
                        toastHost->info(QStringLiteral("已删除工作表「%1」").arg(sheetName));
                    }
                };
                if (stepCnt >= 1) {
                    showAnchoredConfirmPopover(
                        catalogTree,
                        QStringLiteral("删除工作表「%1」？").arg(sheetName),
                        QStringLiteral("该工作表包含 %1 个分析步骤，删除后不可恢复。").arg(stepCnt),
                        QStringLiteral("确认删除"),
                        true,
                        std::move(performDelete));
                } else {
                    performDelete();
                }
            });
        } else if (kind == CatalogItemKind::Hierarchy) {
            auto* actEdit = menu.addAction(QStringLiteral("编辑维度层级…"));
            auto* actApply = menu.addAction(QStringLiteral("应用到当前工作表"));
            auto* actDel = menu.addAction(QStringLiteral("删除此层级"));
            connect(actEdit, &QAction::triggered, q, [this]() { openHierarchyManager(); });
            connect(actApply, &QAction::triggered, q, [this, id]() { handleHierarchySelected(id); });
            connect(actDel, &QAction::triggered, q, [this, id]() {
                const std::string hid = studio::toStd(id);
                std::optional<DimensionHierarchy> removed;
                for (const auto& h : state.hierarchies) {
                    if (h.id == hid) {
                        removed = h;
                        break;
                    }
                }
                if (!removed.has_value()) return;
                std::erase_if(state.hierarchies,
                              [&](const DimensionHierarchy& h) { return h.id == hid; });
                markDirty();
                rebuildCatalogTree();
                if (activeSheet()) executeActiveSheet();

                deletedHierarchyUndoBuffer = *removed;
                const uint64_t seq = ++deletedHierarchyUndoSeq;
                if (toastHost) {
                    toastHost->showToast(ToastSpec{
                        ToastTone::Info,
                        QStringLiteral("已删除维度层级「%1」").arg(studio::toQ(removed->name)),
                        QStringLiteral("撤销"),
                        [this, seq]() {
                            if (deletedHierarchyUndoSeq != seq ||
                                !deletedHierarchyUndoBuffer.has_value()) {
                                return;
                            }
                            state.hierarchies.push_back(*deletedHierarchyUndoBuffer);
                            deletedHierarchyUndoBuffer.reset();
                            markDirty();
                            rebuildCatalogTree();
                            if (activeSheet()) executeActiveSheet();
                        },
                        4500});
                }
            });
        } else {
            auto* actHier = menu.addAction(QStringLiteral("管理维度层级…"));
            connect(actHier, &QAction::triggered, q, [this]() { openHierarchyManager(); });
        }

        if (!menu.isEmpty()) {
            menu.exec(catalogTree->viewport()->mapToGlobal(pos));
        }
    }

    std::vector<PaletteCommand> buildPaletteCommands() {
        std::vector<PaletteCommand> cmds;
        cmds.push_back({QStringLiteral("import_data"), QStringLiteral("操作"),
                        QStringLiteral("导入本地数据（单文件或文件夹）"),
                        QStringLiteral("支持 CSV · Excel · Parquet · JSON · SQLite · DuckDB"),
                        QStringLiteral("⌘I"), QStringLiteral("import csv xlsx parquet"),
                        [this]() { q->openImportWizard(); }, IconId::LocalImport});
        cmds.push_back({QStringLiteral("paste_clipboard_table"), QStringLiteral("操作"),
                        QStringLiteral("从剪贴板粘贴建表"),
                        QStringLiteral("将剪贴板表格文本自动嗅探分隔符并生成本地数据表"),
                        QString(), QStringLiteral("clipboard paste table csv tsv"),
                        [this]() { q->openClipboardImportWizard(); }, IconId::Copy});
        cmds.push_back({QStringLiteral("export_cur"), QStringLiteral("操作"),
                        QStringLiteral("导出当前结果集或 SQL 脚本"),
                        QStringLiteral("支持 CSV · Excel (.xlsx) · Parquet · JSON · SQL"),
                        QStringLiteral("⌘E"), QStringLiteral("export csv xlsx"),
                        [this]() { q->openExportDialog(); }, IconId::Export});
        cmds.push_back({QStringLiteral("view_analysis"), QStringLiteral("操作"),
                        QStringLiteral("切换到：数据分析"),
                        QStringLiteral("非破坏性可视化步骤流水线与探索性图表"),
                        QStringLiteral("⌘1"), QStringLiteral("analysis grid pipeline"),
                        [this]() { q->switchViewMode(0); }, IconId::Table});
        cmds.push_back({QStringLiteral("view_sql"), QStringLiteral("操作"),
                        QStringLiteral("切换到：SQL 工作台"),
                        QStringLiteral("多标签 DuckDB SQL 编辑器与执行计划剖析"),
                        QStringLiteral("⌘2"), QStringLiteral("sql ide workbench"),
                        [this]() { q->switchViewMode(1); }, IconId::SqlTerminal});
        cmds.push_back({QStringLiteral("view_diff"), QStringLiteral("操作"),
                        QStringLiteral("切换到：表对比"),
                        QStringLiteral("全宽主键行级差异对比与财务级变更统计"),
                        QStringLiteral("⌘3"), QStringLiteral("table diff compare"),
                        [this]() { q->switchViewMode(2); }, IconId::TableDiff});
        cmds.push_back({QStringLiteral("toggle_catalog"), QStringLiteral("操作"),
                        QStringLiteral("展开 / 收起左侧数据目录"),
                        QStringLiteral("控制数据表、工作表与维度层级侧栏显隐"),
                        QStringLiteral("⌘B"), QStringLiteral("catalog sidebar left toggle"),
                        [this]() { q->setCatalogVisible(!q->isCatalogVisible()); },
                        IconId::SidebarLeft});
        cmds.push_back({QStringLiteral("toggle_inspector"), QStringLiteral("操作"),
                        QStringLiteral("展开 / 收起右侧检查器"),
                        QStringLiteral("查看步骤详情与 CTE SQL、完整脚本与列质量画像"),
                        QStringLiteral("⌘\\"), QStringLiteral("inspector sidebar right toggle"),
                        [this]() { q->setInspectorVisible(!q->isInspectorVisible()); },
                        IconId::SidebarRight});
        cmds.push_back({QStringLiteral("toggle_chart"), QStringLiteral("操作"),
                        QStringLiteral("展开 / 收起探索性图表"),
                        QStringLiteral("在分析网格下方切换 40% 高度联动图表"),
                        QStringLiteral("⌘G"), QStringLiteral("chart graph toggle"),
                        [this]() {
                            if (auto* s = activeSheet()) {
                                q->setActiveSheetChartVisible(!s->view_state.show_chart);
                            }
                        },
                        IconId::PanelBottom});
        cmds.push_back({QStringLiteral("open_ws"), QStringLiteral("操作"),
                        QStringLiteral("打开 .aurrydb 分析工程"),
                        QStringLiteral("加载本地单文件 DuckDB 工程与全部工作表状态"),
                        QStringLiteral("⌘O"), QStringLiteral("open project workspace"),
                        [this]() { showOpenWorkspaceFileDialog(); }, IconId::FolderOpen});
        cmds.push_back({QStringLiteral("save_ws"), QStringLiteral("操作"),
                        QStringLiteral("保存当前工作区 (.aurrydb)"),
                        QStringLiteral("持久化数据表、步骤流水线与 SQL 标签页"),
                        QStringLiteral("⌘S"), QStringLiteral("save workspace"),
                        [this]() { q->saveWorkspace(); }, IconId::Save});
        cmds.push_back({QStringLiteral("toggle_theme"), QStringLiteral("操作"),
                        QStringLiteral("切换浅色 (宣纸) / 深色 (玄岩) 外观"),
                        QStringLiteral("在宣纸普鲁士蓝与徕卡玄岩暗房之间即时切换"),
                        QStringLiteral("⌘⇧D"), QStringLiteral("theme dark light"),
                        [this]() { q->toggleTheme(); },
                        ThemeManager::instance().mode() == ThemeMode::Dark ? IconId::Sun
                                                                           : IconId::Moon});
        cmds.push_back({QStringLiteral("toggle_sep"), QStringLiteral("操作"),
                        QStringLiteral("切换数值千分位分隔符"),
                        QStringLiteral("控制网格中金额与数量列的千分位格式展示"),
                        QString(), QStringLiteral("thousand separator number format"),
                        [this]() { q->setThousandSeparatorEnabled(!state.thousand_sep_enabled); },
                        IconId::Sliders});
        cmds.push_back({QStringLiteral("manage_hier"), QStringLiteral("操作"),
                        QStringLiteral("管理维度层级"),
                        QStringLiteral("配置自定义多列路径或日期年季月日自动下钻层级"),
                        QString(), QStringLiteral("hierarchy drill down roll up"),
                        [this]() { openHierarchyManager(); }, IconId::Hierarchy});

        if (activeSheet()) {
            cmds.push_back({QStringLiteral("undo_step"), QStringLiteral("操作"),
                            QStringLiteral("撤销上一步操作"),
                            QStringLiteral("回退当前分析工作表的最近一次步骤或层级变更"),
                            QStringLiteral("⌘Z"), QStringLiteral("undo revert step"),
                            [this]() { q->undoActiveSheet(); }, IconId::History});
            cmds.push_back({QStringLiteral("redo_step"), QStringLiteral("操作"),
                            QStringLiteral("重做步骤操作"),
                            QStringLiteral("恢复刚刚撤销的分析步骤或层级状态"),
                            QStringLiteral("⌘⇧Z"), QStringLiteral("redo step"),
                            [this]() { q->redoActiveSheet(); }, IconId::Refresh});
            cmds.push_back({QStringLiteral("materialize_view"), QStringLiteral("操作"),
                            QStringLiteral("将当前工作表保存为视图…"),
                            QStringLiteral("创建 DuckDB 逻辑视图供 SQL 工作台、关联与表对比复用"),
                            QString(), QStringLiteral("materialize save view duckdb"),
                            [this]() { materializeActiveSheet(true); }, IconId::ExternalView});
            cmds.push_back({QStringLiteral("materialize_table"), QStringLiteral("操作"),
                            QStringLiteral("将当前工作表物化为托管表…"),
                            QStringLiteral("将当前步骤结果固化为本地 DuckDB 实体表"),
                            QString(), QStringLiteral("materialize save table duckdb"),
                            [this]() { materializeActiveSheet(false); }, IconId::Table});

            const StepKind allKinds[] = {
                StepKind::ColumnOps,      StepKind::Filter,       StepKind::ComputeWindow,
                StepKind::AggregatePivot, StepKind::JoinSetOp,    StepKind::DedupeSample,
                StepKind::SortSlice,      StepKind::RawSql,
            };
            for (StepKind k : allKinds) {
                const QString lbl = studio::toQ(step_kind_label_zh(k));
                cmds.push_back({QStringLiteral("step_%1").arg(static_cast<int>(k)),
                                QStringLiteral("步骤"),
                                QStringLiteral("添加步骤：%1").arg(lbl),
                                QStringLiteral("向当前活跃工作表追加非破坏性转换节点"),
                                QString(), QStringLiteral("step add ") + lbl,
                                [this, k]() {
                                    q->switchViewMode(0);
                                    handleAddStep(k);
                                },
                                studio::iconForStepKind(k)});
            }
        }

        for (const auto& r : relations) {
            const QString rName = studio::toQ(r.name);
            const QString meta = (r.estimated_rows >= 0)
                                     ? QStringLiteral("新建工作表 · %1 行 · %2 列")
                                           .arg(studio::formatGroupedInt(r.estimated_rows))
                                           .arg(r.column_count)
                                     : QStringLiteral("新建工作表 · %1 列").arg(r.column_count);
            cmds.push_back({QStringLiteral("rel_%1").arg(rName), QStringLiteral("数据表"),
                            QStringLiteral("分析数据表：%1").arg(rName), meta, QString(),
                            QStringLiteral("table relation ") + rName,
                            [this, rName]() {
                                q->switchViewMode(0);
                                q->createSheetFromRelation(rName);
                            },
                            r.kind == RelationKind::ExternalView ? IconId::ExternalView
                                                                 : IconId::Table});
        }

        for (const auto& s : state.sheets) {
            const QString sid = studio::toQ(s.id);
            const QString sname = studio::toQ(s.name);
            cmds.push_back({QStringLiteral("sheet_%1").arg(sid), QStringLiteral("工作表"),
                            QStringLiteral("切换工作表：%1").arg(sname),
                            QStringLiteral("源表 %1 · %2 步")
                                .arg(studio::toQ(s.pipeline.source_relation))
                                .arg(s.pipeline.steps.size()),
                            QString(), QStringLiteral("sheet ") + sname,
                            [this, sid]() {
                                q->switchViewMode(0);
                                q->activateSheet(sid);
                            },
                            IconId::Sheet});
        }
        return cmds;
    }
};

// ============================================================================
// MainWindow — Aurry v4 "Kogei & Swiss Folio" 建筑级桌面壳体
// ============================================================================

MainWindow::MainWindow(IQueryEngine* engine,
                       IPipelineCompiler* compiler,
                       IIngestService* ingest,
                       QWidget* parent)
    : QMainWindow(parent), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->engine = engine;
    d_->compiler = compiler;
    d_->ingest = ingest;

    setAcceptDrops(true);
    resize(1440, 900);
    setMinimumSize(1024, 660);

    const auto& tm = ThemeManager::instance();

    auto* root = new QWidget(this);
    auto* rootLay = new QVBoxLayout(root);
    rootLay->setContentsMargins(0, 0, 0, 0);
    rootLay->setSpacing(0);

    // =========================================================================
    // 1. 44px 建筑级顶栏（bg_chrome + 1px 底细线，3 列严格对称 0.0px 居中锁）
    // =========================================================================
    d_->topBar = new QWidget(root);
    d_->topBar->setObjectName(QStringLiteral("studioTopBar"));
    d_->topBar->setFixedHeight(44);
    auto* topLay = new QHBoxLayout(d_->topBar);
    topLay->setContentsMargins(12, 0, 12, 0);
    topLay->setSpacing(8);

    // 左区 (Ignored, stretch=1)：[SidebarLeft ⌘B] [8] [BrandMark 22] [6] Aurry [6] / [4] [workspacePill maxW=184] [4] [dirtyDot 6×6]
    auto* topLeftZone = new QWidget(d_->topBar);
    topLeftZone->setObjectName(QStringLiteral("topBarLeftZone"));
    topLeftZone->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    topLeftZone->setFixedHeight(44);
    topLeftZone->setStyleSheet(QStringLiteral("QWidget#topBarLeftZone { background:transparent; }"));
    auto* leftLay = new QHBoxLayout(topLeftZone);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(0);

    d_->catalogToggleBtn = new QPushButton(topLeftZone);
    d_->catalogToggleBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->catalogToggleBtn->setCheckable(true);
    d_->catalogToggleBtn->setChecked(false); // Welcome 自动隐藏目录
    d_->catalogToggleBtn->setFixedSize(28, 28);
    d_->catalogToggleBtn->setIconSize(QSize(15, 15));
    d_->catalogToggleBtn->setToolTip(QStringLiteral("展开 / 收起数据目录 (⌘B)"));

    d_->brandIcon = new QLabel(topLeftZone);
    d_->brandIcon->setFixedSize(22, 22);
    d_->brandIcon->setAlignment(Qt::AlignCenter);

    d_->brandTitle = new QLabel(QStringLiteral("Aurry"), topLeftZone);
    d_->brandSlash = new QLabel(QStringLiteral("/"), topLeftZone);

    d_->workspacePillBtn = new QPushButton(QStringLiteral("临时工作区"), topLeftZone);
    d_->workspacePillBtn->setObjectName(QStringLiteral("workspacePillBtn"));
    d_->workspacePillBtn->setMaximumWidth(184);
    d_->workspacePillBtn->setToolTip(QStringLiteral("工程管理：保存 / 另存为 / 打开 .aurrydb"));

    d_->workspaceMenu = new QMenu(d_->workspacePillBtn);
    auto* actSave = d_->workspaceMenu->addAction(QStringLiteral("保存工程\t⌘S"));
    auto* actSaveAs = d_->workspaceMenu->addAction(QStringLiteral("另存为…\t⌘⇧S"));
    d_->workspaceMenu->addSeparator();
    auto* actOpen = d_->workspaceMenu->addAction(QStringLiteral("打开工程…\t⌘O"));
    connect(actSave, &QAction::triggered, this, [this]() { saveWorkspace(); });
    connect(actSaveAs, &QAction::triggered, this, [this]() { saveWorkspaceAs(); });
    connect(actOpen, &QAction::triggered, this, [this]() { d_->showOpenWorkspaceFileDialog(); });
    d_->workspacePillBtn->setMenu(d_->workspaceMenu);

    d_->dirtyDot = new QLabel(topLeftZone);
    d_->dirtyDot->setFixedSize(6, 6);
    d_->dirtyDot->setStyleSheet(QStringLiteral("background:transparent; border-radius:3px;"));

    leftLay->addWidget(d_->catalogToggleBtn, 0, Qt::AlignVCenter);
    leftLay->addSpacing(8);
    leftLay->addWidget(d_->brandIcon, 0, Qt::AlignVCenter);
    leftLay->addSpacing(6);
    leftLay->addWidget(d_->brandTitle, 0, Qt::AlignVCenter);
    leftLay->addSpacing(6);
    leftLay->addWidget(d_->brandSlash, 0, Qt::AlignVCenter);
    leftLay->addSpacing(4);
    leftLay->addWidget(d_->workspacePillBtn, 0, Qt::AlignVCenter);
    leftLay->addSpacing(4);
    leftLay->addWidget(d_->dirtyDot, 0, Qt::AlignVCenter);
    leftLay->addStretch(1);

    // 中区 (Fixed, stretch=0)：AurrySegmentedControl (30px: 数据分析 | SQL 工作台 | 表对比)，数学锁死 W/2 ± 0.5px
    d_->viewModeSeg = new AurrySegmentedControl(d_->topBar);
    d_->viewModeSeg->setCompact(false);
    d_->viewModeSeg->setSegments({
        {QStringLiteral("数据分析"), IconId::Table, QStringLiteral("零代码流水线与探索性分析 (⌘1)")},
        {QStringLiteral("SQL 工作台"), IconId::SqlTerminal, QStringLiteral("多标签 DuckDB SQL IDE (⌘2)")},
        {QStringLiteral("表对比"), IconId::TableDiff, QStringLiteral("全宽主键行级差异对比 (⌘3)")},
    });
    d_->viewModeSeg->setCurrentIndex(0, false);

    // 右区 (Ignored, stretch=1)：[stretch] [⌘K min144..max196] [8] [+ 导入] [6] [1×16] [6] [☾] [4] [SidebarRight 常驻镜像]
    auto* topRightZone = new QWidget(d_->topBar);
    topRightZone->setObjectName(QStringLiteral("topBarRightZone"));
    topRightZone->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    topRightZone->setFixedHeight(44);
    topRightZone->setStyleSheet(QStringLiteral("QWidget#topBarRightZone { background:transparent; }"));
    auto* rightLay = new QHBoxLayout(topRightZone);
    rightLay->setContentsMargins(0, 0, 0, 0);
    rightLay->setSpacing(0);

    d_->cmdPaletteBtn = new ResponsiveSearchPill(topRightZone);
    d_->cmdPaletteBtn->setObjectName(QStringLiteral("cmdPalettePill"));
    d_->cmdPaletteBtn->setCursor(Qt::PointingHandCursor);
    d_->cmdPaletteBtn->setToolTip(QStringLiteral("打开全局命令面板 (⌘K)"));
    auto* cmdLay = new QHBoxLayout(d_->cmdPaletteBtn);
    cmdLay->setContentsMargins(9, 0, 6, 0);
    cmdLay->setSpacing(6);
    d_->cmdSearchIcon = new QLabel(d_->cmdPaletteBtn);
    d_->cmdSearchIcon->setFixedSize(13, 13);
    d_->cmdSearchIcon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* cmdText = new QLabel(QStringLiteral("搜索命令或表…"), d_->cmdPaletteBtn);
    cmdText->setFont(tm.uiFont(13, QFont::Normal));
    cmdText->setProperty("muted", true);
    cmdText->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* cmdKbd = new QLabel(QStringLiteral("⌘K"), d_->cmdPaletteBtn);
    cmdKbd->setProperty("kbd", true);
    cmdKbd->setFixedHeight(20);
    cmdKbd->setAlignment(Qt::AlignCenter);
    cmdKbd->setFont(tm.monoFont(11.0, false));
    cmdKbd->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    cmdLay->addWidget(d_->cmdSearchIcon);
    cmdLay->addWidget(cmdText, 1);
    cmdLay->addWidget(cmdKbd, 0, Qt::AlignVCenter);

    d_->importBtn = new QPushButton(QStringLiteral("导入"), topRightZone);
    d_->importBtn->setFixedHeight(28);
    d_->importBtn->setFont(tm.uiFont(13, QFont::DemiBold));
    d_->importBtn->setIconSize(QSize(12, 12));
    studio::applyButtonVariant(d_->importBtn, "primary");
    d_->importBtn->setToolTip(QStringLiteral("导入本地数据文件或文件夹 (⌘I)"));

    d_->topRightSep = new QFrame(topRightZone);
    d_->topRightSep->setFixedSize(1, 16);

    d_->themeToggleBtn = new QPushButton(topRightZone);
    d_->themeToggleBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->themeToggleBtn->setFixedSize(28, 28);
    d_->themeToggleBtn->setIconSize(QSize(15, 15));
    d_->themeToggleBtn->setToolTip(QStringLiteral("切换宣纸浅色 / 玄岩深色外观 (⌘⇧D)"));

    d_->inspectorToggleBtn = new QPushButton(topRightZone);
    d_->inspectorToggleBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->inspectorToggleBtn->setCheckable(true);
    d_->inspectorToggleBtn->setChecked(false); // Focus Mode 默认折叠右侧检查器
    d_->inspectorToggleBtn->setFixedSize(28, 28);
    d_->inspectorToggleBtn->setIconSize(QSize(15, 15));
    d_->inspectorToggleBtn->setToolTip(QStringLiteral("右侧检查器（打开分析工作表后可用）"));

    rightLay->addStretch(1);
    rightLay->addWidget(d_->cmdPaletteBtn, 0, Qt::AlignVCenter);
    rightLay->addSpacing(8);
    rightLay->addWidget(d_->importBtn, 0, Qt::AlignVCenter);
    rightLay->addSpacing(6);
    rightLay->addWidget(d_->topRightSep, 0, Qt::AlignVCenter);
    rightLay->addSpacing(6);
    rightLay->addWidget(d_->themeToggleBtn, 0, Qt::AlignVCenter);
    rightLay->addSpacing(4);
    rightLay->addWidget(d_->inspectorToggleBtn, 0, Qt::AlignVCenter);

    topLay->addWidget(topLeftZone, 1);
    topLay->addWidget(d_->viewModeSeg, 0, Qt::AlignVCenter);
    topLay->addWidget(topRightZone, 1);
    rootLay->addWidget(d_->topBar);

    // =========================================================================
    // 2. 主内容区（232px 零噪音左目录 + 6px ChromeGutter 磁性通道 + 中央主视图栈）
    // =========================================================================
    d_->bodySplitter = new AurryHairlineSplitter(
        Qt::Horizontal, AurryHairlineSplitter::SeamStyle::ChromeGutter, root);

    d_->catalogPanel = new QWidget(d_->bodySplitter);
    d_->catalogPanel->setObjectName(QStringLiteral("catalogPanel"));
    d_->catalogPanel->setMinimumWidth(204);
    d_->catalogPanel->setMaximumWidth(310);
    auto* catLay = new QVBoxLayout(d_->catalogPanel);
    // 7px 顶内边距对齐 Folio 内缘 y=51，40px 目录头底细线精确落于 y=90.5（Datum H1！）
    catLay->setContentsMargins(0, 7, 0, 6);
    catLay->setSpacing(0);

    // 目录标题头 (40px，底细线严格锁死 Datum H1 = 90.5px)
    d_->catalogHeaderBar = new CatalogHeaderBar(d_->catalogPanel);
    auto* catHdr = new QHBoxLayout(d_->catalogHeaderBar);
    catHdr->setContentsMargins(14, 0, 8, 0);
    catHdr->setSpacing(4);
    auto* catTitle = new QLabel(QStringLiteral("数据目录"), d_->catalogHeaderBar);
    catTitle->setFont(tm.captionFont(12, true));
    catTitle->setProperty("secondary", true);

    d_->refreshCatBtn = new QPushButton(d_->catalogHeaderBar);
    d_->refreshCatBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->refreshCatBtn->setFixedSize(24, 24);
    d_->refreshCatBtn->setIconSize(QSize(13, 13));
    d_->refreshCatBtn->setToolTip(QStringLiteral("刷新数据目录"));

    catHdr->addWidget(catTitle);
    catHdr->addStretch(1);
    catHdr->addWidget(d_->refreshCatBtn);
    catLay->addWidget(d_->catalogHeaderBar);

    // 自动显现内联搜索框（34px 锁死 Datum H2 = 125px，仅在目录总项数 > 8 时显示）
    d_->catalogFilterWrap = new QWidget(d_->catalogPanel);
    d_->catalogFilterWrap->setObjectName(QStringLiteral("catalogFilterWrap"));
    d_->catalogFilterWrap->setFixedHeight(34);
    d_->catalogFilterWrap->setStyleSheet(QStringLiteral("QWidget#catalogFilterWrap { background:transparent; }"));
    auto* fwLay = new QHBoxLayout(d_->catalogFilterWrap);
    fwLay->setContentsMargins(10, 3, 10, 3);
    fwLay->setSpacing(0);
    d_->catalogFilterEdit = new QLineEdit(d_->catalogFilterWrap);
    d_->catalogFilterEdit->setFixedHeight(28);
    d_->catalogFilterEdit->setFont(tm.captionFont(12, false));
    d_->catalogFilterEdit->setPlaceholderText(QStringLiteral("筛选表或工作表…"));
    d_->catalogFilterEdit->setClearButtonEnabled(true);
    d_->catalogFilterEdit->setVisible(false);
    d_->catalogFilterWrap->setVisible(false);
    fwLay->addWidget(d_->catalogFilterEdit);
    catLay->addWidget(d_->catalogFilterWrap);

    d_->catalogTree = new QTreeWidget(d_->catalogPanel);
    d_->catalogTree->setObjectName(QStringLiteral("catalogTree"));
    d_->catalogTree->setColumnCount(1);
    d_->catalogTree->setHeaderHidden(true);
    d_->catalogTree->setIndentation(0);
    d_->catalogTree->setRootIsDecorated(false);
    d_->catalogTree->setMouseTracking(true);
    d_->catalogDelegate = new CatalogItemDelegate(d_->catalogTree);
    d_->catalogTree->setItemDelegate(d_->catalogDelegate);
    d_->catalogTree->setContextMenuPolicy(Qt::CustomContextMenu);
    d_->catalogTree->viewport()->installEventFilter(new CatalogQuickAddFilter(
        d_->catalogTree, d_->catalogDelegate, [this](const QString& relName) {
            switchViewMode(0);
            createSheetFromRelation(relName);
        }));
    catLay->addWidget(d_->catalogTree, 1);

    d_->mainStack = new QStackedWidget(d_->bodySplitter);

    // --- 视图 0: 数据分析工作区 ---
    d_->analysisStack = new QStackedWidget(d_->mainStack);

    // =========================================================================
    // 0.0 瑞士专著欢迎页（860px 非对称双栏 · iA Writer × Things 3 × 瑞士书籍封面）
    //     ZERO 径向辉光 · ZERO 营销标语 · ZERO 3能力胶囊 · ZERO 2×2 Bento 卡片！
    // =========================================================================
    d_->welcomeCanvas = new QWidget(d_->analysisStack);
    d_->welcomeCanvas->setObjectName(QStringLiteral("welcomeCanvas"));
    auto* wLay = new QVBoxLayout(d_->welcomeCanvas);
    wLay->setContentsMargins(48, 32, 48, 28);
    wLay->addStretch(3);

    auto* monograph = new QWidget(d_->welcomeCanvas);
    monograph->setObjectName(QStringLiteral("welcomeMonograph"));
    monograph->setFixedWidth(860);
    monograph->setStyleSheet(QStringLiteral("QWidget#welcomeMonograph { background:transparent; }"));
    auto* monoCol = new QVBoxLayout(monograph);
    monoCol->setContentsMargins(0, 0, 0, 0);
    monoCol->setSpacing(0);

    // 1) 左对齐专著页眉：34px 单色品牌徽标 + Aurry (28px SemiBold) + 本地关系数据工作室 (14px muted)
    auto* mastheadRow = new QHBoxLayout();
    mastheadRow->setContentsMargins(0, 0, 0, 0);
    mastheadRow->setSpacing(14);

    d_->welcomeBrandMark = new QLabel(monograph);
    d_->welcomeBrandMark->setFixedSize(36, 36);
    d_->welcomeBrandMark->setAlignment(Qt::AlignCenter);

    auto* mastheadText = new QVBoxLayout();
    mastheadText->setContentsMargins(0, 0, 0, 0);
    mastheadText->setSpacing(4);

    d_->welcomeTitleLabel = new QLabel(QStringLiteral("Aurry"), monograph);
    d_->welcomeTitleLabel->setFont(tm.displayFont(28));
    d_->welcomeTitleLabel->setMinimumHeight(34);

    d_->welcomeSubLabel = new QLabel(QStringLiteral("本地关系数据工作室"), monograph);
    d_->welcomeSubLabel->setFont(tm.uiFont(14, QFont::Normal));

    mastheadText->addWidget(d_->welcomeTitleLabel);
    mastheadText->addWidget(d_->welcomeSubLabel);

    mastheadRow->addWidget(d_->welcomeBrandMark, 0, Qt::AlignVCenter);
    mastheadRow->addLayout(mastheadText, 1);
    monoCol->addLayout(mastheadRow);
    monoCol->addSpacing(22);

    d_->welcomeMastheadRule = new QFrame(monograph);
    d_->welcomeMastheadRule->setFixedHeight(1);
    monoCol->addWidget(d_->welcomeMastheadRule);
    monoCol->addSpacing(26);

    // 2) 2-Column 瑞士非对称双栏（左 46% / 1px 垂直细线 / 右 54%）
    auto* splitRow = new QHBoxLayout();
    splitRow->setContentsMargins(0, 0, 0, 0);
    splitRow->setSpacing(0);

    // 左栏 (46% ≈ 396px，右侧留 28px 呼吸边距；作用域严格限定为 QWidget#welcomeLeftCol，绝不级联覆盖子按钮！)
    auto* leftColW = new QWidget(monograph);
    leftColW->setObjectName(QStringLiteral("welcomeLeftCol"));
    leftColW->setFixedWidth(396);
    leftColW->setStyleSheet(QStringLiteral("QWidget#welcomeLeftCol { background:transparent; }"));
    auto* leftCol = new QVBoxLayout(leftColW);
    leftCol->setContentsMargins(0, 0, 28, 0);
    leftCol->setSpacing(0);

    d_->welcomeDropWell = new PaperDropFolio([this]() { openImportWizard(); }, leftColW);
    auto* dzLay = new QVBoxLayout(d_->welcomeDropWell);
    dzLay->setContentsMargins(20, 22, 20, 22);
    dzLay->setSpacing(8);
    dzLay->setAlignment(Qt::AlignCenter);

    // 裸 LocalImport 矢量图标（零圆形/方形着色底框！）
    d_->welcomeDropIcon = new QLabel(d_->welcomeDropWell);
    d_->welcomeDropIcon->setFixedSize(24, 24);
    d_->welcomeDropIcon->setAlignment(Qt::AlignCenter);
    d_->welcomeDropIcon->setStyleSheet(QStringLiteral("background:transparent;"));

    d_->welcomeDropHint = new QLabel(QStringLiteral("拖放数据文件或文件夹至此"), d_->welcomeDropWell);
    d_->welcomeDropHint->setAlignment(Qt::AlignCenter);

    d_->welcomeFormatsLabel = new QLabel(
        QStringLiteral("CSV · Excel · Parquet · JSON · SQLite · DuckDB"), d_->welcomeDropWell);
    d_->welcomeFormatsLabel->setAlignment(Qt::AlignCenter);

    dzLay->addWidget(d_->welcomeDropIcon, 0, Qt::AlignHCenter);
    dzLay->addWidget(d_->welcomeDropHint);
    dzLay->addWidget(d_->welcomeFormatsLabel);

    d_->welcomeImportBtn = new QPushButton(QStringLiteral("导入本地数据  ⌘I"), leftColW);
    d_->welcomeImportBtn->setFixedHeight(36);
    d_->welcomeImportBtn->setFont(tm.uiFont(13, QFont::DemiBold));
    d_->welcomeImportBtn->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(d_->welcomeImportBtn, "primary");

    // 3 行静默无边框细线分隔动作行
    d_->welcomeActionsHost = new QWidget(leftColW);
    d_->welcomeActionsHost->setObjectName(QStringLiteral("welcomeActionsHost"));
    d_->welcomeActionsHost->setStyleSheet(QStringLiteral("QWidget#welcomeActionsHost { background:transparent; }"));
    auto* actRowsLay = new QVBoxLayout(d_->welcomeActionsHost);
    actRowsLay->setContentsMargins(0, 0, 0, 0);
    actRowsLay->setSpacing(0);

    auto* rowFolder = new SwissActionRow(
        IconId::FolderOpen, QStringLiteral("批量合并文件夹"), QStringLiteral("多文件纵向合并"),
        false, true,
        [this]() {
            QString dir = QFileDialog::getExistingDirectory(
                this, QStringLiteral("选择要批量合并的文件夹"), QDir::homePath());
            if (!dir.isEmpty()) openImportWizard(dir);
        },
        d_->welcomeActionsHost);
    auto* rowOpen = new SwissActionRow(
        IconId::Database, QStringLiteral("打开工程 (.aurrydb)"), QStringLiteral("⌘O"),
        true, true, [this]() { d_->showOpenWorkspaceFileDialog(); }, d_->welcomeActionsHost);
    auto* rowSql = new SwissActionRow(
        IconId::SqlTerminal, QStringLiteral("SQL 工作台"), QStringLiteral("⌘2"),
        true, false, [this]() { switchViewMode(1); }, d_->welcomeActionsHost);

    actRowsLay->addWidget(rowFolder);
    actRowsLay->addWidget(rowOpen);
    actRowsLay->addWidget(rowSql);

    leftCol->addWidget(d_->welcomeDropWell);
    leftCol->addSpacing(12);
    leftCol->addWidget(d_->welcomeImportBtn);
    leftCol->addSpacing(14);
    leftCol->addWidget(d_->welcomeActionsHost);
    leftCol->addStretch(1);

    // 居中单根 1px 瑞士垂直细线
    d_->welcomeCenterRule = new QFrame(monograph);
    d_->welcomeCenterRule->setFixedWidth(1);

    // 右栏 (54% ≈ 463px，左侧留 28px 呼吸边距)：编辑部数据表名录
    auto* rightColW = new QWidget(monograph);
    rightColW->setObjectName(QStringLiteral("welcomeRightCol"));
    rightColW->setStyleSheet(QStringLiteral("QWidget#welcomeRightCol { background:transparent; }"));
    auto* rightCol = new QVBoxLayout(rightColW);
    rightCol->setContentsMargins(28, 0, 0, 0);
    rightCol->setSpacing(0);

    auto* ledgerHdrRow = new QHBoxLayout();
    ledgerHdrRow->setContentsMargins(2, 0, 2, 8);
    ledgerHdrRow->setSpacing(8);

    d_->welcomeTablesHeader = new QLabel(QStringLiteral("工作区数据表 · 0"), rightColW);
    d_->welcomeQuickDiffBtn = new QPushButton(QStringLiteral("表对比 →"), rightColW);
    d_->welcomeQuickDiffBtn->setCursor(Qt::PointingHandCursor);
    d_->welcomeQuickDiffBtn->setVisible(false);
    connect(d_->welcomeQuickDiffBtn, &QPushButton::clicked, this, [this]() { switchViewMode(2); });

    ledgerHdrRow->addWidget(d_->welcomeTablesHeader);
    ledgerHdrRow->addStretch(1);
    ledgerHdrRow->addWidget(d_->welcomeQuickDiffBtn);
    rightCol->addLayout(ledgerHdrRow);

    d_->welcomeLedgerHeaderRule = new QFrame(rightColW);
    d_->welcomeLedgerHeaderRule->setFixedHeight(1);
    rightCol->addWidget(d_->welcomeLedgerHeaderRule);

    auto* ledgerScroll = new QScrollArea(rightColW);
    ledgerScroll->setWidgetResizable(true);
    ledgerScroll->setFrameShape(QFrame::NoFrame);
    ledgerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ledgerScroll->setMinimumHeight(310);
    ledgerScroll->setMaximumHeight(350);
    ledgerScroll->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; border:none; }"));

    d_->welcomeLedgerHost = new QWidget(ledgerScroll);
    d_->welcomeLedgerHost->setObjectName(QStringLiteral("welcomeLedgerHost"));
    d_->welcomeLedgerHost->setStyleSheet(
        QStringLiteral("QWidget#welcomeLedgerHost { background:transparent; }"));
    d_->welcomeLedgerLayout = new QVBoxLayout(d_->welcomeLedgerHost);
    d_->welcomeLedgerLayout->setContentsMargins(0, 2, 0, 2);
    d_->welcomeLedgerLayout->setSpacing(0);
    d_->welcomeLedgerLayout->addStretch(1);
    ledgerScroll->setWidget(d_->welcomeLedgerHost);
    rightCol->addWidget(ledgerScroll, 1);

    splitRow->addWidget(leftColW, 0);
    splitRow->addWidget(d_->welcomeCenterRule, 0);
    splitRow->addWidget(rightColW, 1);
    monoCol->addLayout(splitRow);
    monoCol->addSpacing(26);

    // 3) 静默纯排版页脚（仅快捷键图例；零厚重键帽方块，引擎状态归属全局底栏绝不重复）
    d_->welcomeFooterRule = new QFrame(monograph);
    d_->welcomeFooterRule->setFixedHeight(1);
    monoCol->addWidget(d_->welcomeFooterRule);
    monoCol->addSpacing(12);

    auto* footerRow = new QHBoxLayout();
    footerRow->setContentsMargins(2, 0, 2, 0);
    footerRow->setSpacing(12);

    d_->welcomeFooterLegend = new QLabel(
        QStringLiteral("⌘K 命令  ·  ⌘I 导入  ·  ⌘E 导出  ·  ⌘⇧D 外观"), monograph);

    footerRow->addWidget(d_->welcomeFooterLegend);
    footerRow->addStretch(1);
    monoCol->addLayout(footerRow);

    wLay->addWidget(monograph, 0, Qt::AlignHCenter);
    wLay->addStretch(4);

    d_->analysisStack->addWidget(d_->welcomeCanvas);

    // =========================================================================
    // 0.1 活跃工作表页：统一 6px AurryWorkspaceCard 整体承载 sheetSplitter[centerInner | rightPaneStack]
    //     四角对称圆角 + 单一所有权 1px/7px 磁性细线 + 严格锁死 Datum H1=91 / H2=125 / H3=153
    // =========================================================================
    d_->sheetSplitter = new AurryHairlineSplitter(
        Qt::Horizontal, AurryHairlineSplitter::SeamStyle::Hairline);

    d_->centerInner = new QWidget(d_->sheetSplitter);
    auto* cLay = new QVBoxLayout(d_->centerInner);
    cLay->setContentsMargins(0, 0, 0, 0);
    cLay->setSpacing(0);

    d_->pipelineRibbon = new PipelineRibbon(d_->centerInner);
    cLay->addWidget(d_->pipelineRibbon);

    d_->drillBar = new DrillBar(d_->centerInner);
    cLay->addWidget(d_->drillBar);

    d_->gridChartSplitter = new AurryHairlineSplitter(
        Qt::Vertical, AurryHairlineSplitter::SeamStyle::Hairline, d_->centerInner);
    d_->dataGrid = new DataGridView(engine, d_->gridChartSplitter);
    d_->dataGrid->setExternalProfileHost(true);   // 列画像路由至右侧检查器 Tab 2
    d_->dataGrid->setExternalLongTextHost(true);  // D3-a：长文本/JSON 路由至 rightPaneStack[2]，彻底消灭 4 栏拥挤

    d_->chartWidget = new ExploratoryChartWidget(engine, d_->gridChartSplitter);
    d_->chartWidget->setCloseButtonVisible(true);
    d_->chartWidget->setMinimumHeight(240);
    d_->chartWidget->setMaximumHeight(QWIDGETSIZE_MAX);
    d_->chartWidget->setVisible(false); // 默认关闭图表，按需展开 40%（min 310px）

    d_->gridChartSplitter->addWidget(d_->dataGrid);
    d_->gridChartSplitter->addWidget(d_->chartWidget);
    d_->gridChartSplitter->setStretchFactor(0, 60);
    d_->gridChartSplitter->setStretchFactor(1, 40);
    cLay->addWidget(d_->gridChartSplitter, 1);

    // 右侧统一槽位：[0] 304px 三标签检查器，[1] 480px 非模态步骤编辑抽屉，[2] 340px 长文本/JSON 查看器
    d_->rightPaneStack = new QStackedWidget(d_->sheetSplitter);
    d_->rightPaneStack->setObjectName(QStringLiteral("rightPaneStack"));

    d_->pipelinePanel = new PipelinePanel(d_->rightPaneStack);
    d_->stepDrawerHost = new StepEditorDrawerHost(d_->rightPaneStack);
    d_->stepDrawerHost->setCallbacks(
        [this]() { d_->applyActiveDrawerStep(); },
        [this]() { closeStepEditorDrawer(false); },
        [this]() { d_->detachActiveDrawerToModal(); });

    d_->longTextDrawer = new LongTextDrawer(d_->rightPaneStack);
    d_->longTextDrawer->setShowLeftBorder(false);
    d_->longTextDrawer->setCompactHeaderHeight(40); // 锁死 Datum H1 = 90.5px

    d_->rightPaneStack->addWidget(d_->pipelinePanel);
    d_->rightPaneStack->addWidget(d_->stepDrawerHost);
    d_->rightPaneStack->addWidget(d_->longTextDrawer);
    d_->rightPaneStack->setCurrentIndex(0);
    d_->rightPaneStack->setVisible(false); // Analysis Focus Mode 默认折叠，归还 +304px 网格宽度！

    d_->sheetSplitter->addWidget(d_->centerInner);
    d_->sheetSplitter->addWidget(d_->rightPaneStack);
    d_->sheetSplitter->setStretchFactor(0, 1);
    d_->sheetSplitter->setStretchFactor(1, 0);
    d_->sheetSplitter->setSizes({1208, kInspectorDefaultWidth});

    d_->analysisFolio = wrapInArchitecturalFolio(d_->sheetSplitter, d_->analysisStack);
    d_->analysisStack->addWidget(d_->analysisFolio.outer);
    d_->mainStack->addWidget(d_->analysisStack);

    // --- 视图 1: 多标签 SQL 工作台（包裹于统一 6px AurryWorkspaceCard，外部状态栏统一托管停止按钮） ---
    d_->sqlWorkbench = new SqlWorkbench(engine, compiler, ingest);
    d_->sqlWorkbench->setExternalCancelHost(true);
    d_->sqlFolio = wrapInArchitecturalFolio(d_->sqlWorkbench, d_->mainStack);
    d_->mainStack->addWidget(d_->sqlFolio.outer);

    // --- 视图 2: 全宽通用表对比（包裹于统一 6px AurryWorkspaceCard） ---
    d_->tableDiffView = new TableDiffView(engine, compiler, ingest);
    d_->diffFolio = wrapInArchitecturalFolio(d_->tableDiffView, d_->mainStack);
    d_->mainStack->addWidget(d_->diffFolio.outer);

    d_->bodySplitter->addWidget(d_->catalogPanel);
    d_->bodySplitter->addWidget(d_->mainStack);
    d_->bodySplitter->setStretchFactor(0, 0);
    d_->bodySplitter->setStretchFactor(1, 1);
    d_->bodySplitter->setSizes({kCatalogDefaultWidth, 1440 - kCatalogDefaultWidth});
    rootLay->addWidget(d_->bodySplitter, 1);

    // =========================================================================
    // 3. 28px 静默状态栏（6px 4 色语义圆点 + 12px 遥测 + 统一取消 + 右置上下文与千分位开关）
    // =========================================================================
    d_->statusBarWidget = new QWidget(root);
    d_->statusBarWidget->setObjectName(QStringLiteral("studioStatusBar"));
    d_->statusBarWidget->setFixedHeight(28);
    auto* stLay = new QHBoxLayout(d_->statusBarWidget);
    stLay->setContentsMargins(12, 0, 12, 0);
    stLay->setSpacing(8);

    d_->statusLiveDot = new QLabel(d_->statusBarWidget);
    d_->statusLiveDot->setObjectName(QStringLiteral("statusLiveDot"));
    d_->statusLiveDot->setFixedSize(6, 6);

    d_->statusMetricsLabel = new QLabel(QStringLiteral("DuckDB 2.0 本地引擎 · 就绪"),
                                        d_->statusBarWidget);
    d_->statusMetricsLabel->setObjectName(QStringLiteral("statusMetricsLabel"));
    d_->statusMetricsLabel->setFont(tm.captionFont(12, false));

    d_->cancelQueryBtn = new QPushButton(QStringLiteral("停止 (Esc)"), d_->statusBarWidget);
    d_->cancelQueryBtn->setIconSize(QSize(10, 10));
    studio::applyButtonVariant(d_->cancelQueryBtn, "danger");
    d_->cancelQueryBtn->setFixedHeight(20);
    d_->cancelQueryBtn->setVisible(false);

    d_->statusContextLabel = new QLabel(d_->statusBarWidget);
    d_->statusContextLabel->setObjectName(QStringLiteral("statusContextLabel"));
    d_->statusContextLabel->setFont(tm.monoFont(11.0, false));
    d_->statusContextLabel->setVisible(false);

    d_->thousandSepSwitch = new AurryToggleSwitch(QStringLiteral("千分位"), d_->statusBarWidget);
    d_->thousandSepSwitch->setCompact(true);
    d_->thousandSepSwitch->setChecked(true, false);
    d_->thousandSepSwitch->setVisible(false); // 欢迎专著页隐藏

    stLay->addWidget(d_->statusLiveDot, 0, Qt::AlignVCenter);
    stLay->addWidget(d_->statusMetricsLabel, 0, Qt::AlignVCenter);
    stLay->addWidget(d_->cancelQueryBtn, 0, Qt::AlignVCenter);
    stLay->addStretch(1);
    stLay->addWidget(d_->statusContextLabel, 0, Qt::AlignVCenter);
    stLay->addWidget(d_->thousandSepSwitch, 0, Qt::AlignVCenter);
    rootLay->addWidget(d_->statusBarWidget);

    setCentralWidget(root);

    // 安装窗口级 Tier 1 非阻塞 Toast 宿主：按当前活跃工作区 Folio 居中，并自动避让右下角 SelectionHudPill
    d_->toastHost = new AurryToastHost(this);
    d_->toastHost->setAnchorBoundsProvider([this]() -> QRect {
        QWidget* target = nullptr;
        const int mode = d_->mainStack ? d_->mainStack->currentIndex() : 0;
        if (mode == 0) {
            if (d_->isOnWelcomeView()) {
                target = d_->welcomeCanvas;
            } else if (d_->centerInner && d_->centerInner->isVisible() &&
                       d_->centerInner->width() >= 300) {
                target = d_->centerInner;
            } else {
                target = d_->analysisFolio.card;
            }
        } else if (mode == 1) {
            target = d_->sqlFolio.card;
        } else if (mode == 2) {
            target = d_->diffFolio.card;
        }
        if (!target || !target->isVisible() || target->width() <= 0) {
            return rect();
        }
        return QRect(target->mapTo(this, QPoint(0, 0)), target->size());
    });

    // =========================================================================
    // 4. 全部信号与零延迟联动连接
    // =========================================================================
    connect(d_->catalogToggleBtn, &QPushButton::clicked, this, [this](bool on) {
        setCatalogVisible(on);
    });
    connect(d_->inspectorToggleBtn, &QPushButton::clicked, this, [this](bool on) {
        setInspectorVisible(on);
    });
    connect(d_->viewModeSeg, &AurrySegmentedControl::currentIndexChanged, this,
            &MainWindow::switchViewMode);
    connect(d_->cmdPaletteBtn, &QPushButton::clicked, this, &MainWindow::openCommandPalette);
    connect(d_->importBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->themeToggleBtn, &QPushButton::clicked, this, &MainWindow::toggleTheme);
    connect(d_->thousandSepSwitch, &AurryToggleSwitch::toggled, this,
            &MainWindow::setThousandSeparatorEnabled);

    connect(d_->welcomeImportBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });

    connect(d_->refreshCatBtn, &QPushButton::clicked, this, &MainWindow::refreshCatalog);
    connect(d_->catalogFilterEdit, &QLineEdit::textChanged, this,
            [this](const QString&) { d_->rebuildCatalogTree(); });
    connect(d_->catalogTree, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showCatalogContextMenu(pos); });
    connect(d_->catalogTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it, int) {
        if (!it) return;
        const auto kind = static_cast<CatalogItemKind>(it->data(0, kRoleKind).toInt());
        if (kind == CatalogItemKind::Group) {
            it->setExpanded(!it->isExpanded());
            d_->catalogTree->viewport()->update();
            return;
        }
        if (kind == CatalogItemKind::Sheet) {
            const QString sid = it->data(0, kRoleId).toString();
            d_->guardDrawerTransition(d_->catalogTree, [this, sid]() {
                switchViewMode(0);
                activateSheet(sid);
            });
        }
    });
    connect(d_->catalogTree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* it, int) {
                if (!it) return;
                const auto kind = static_cast<CatalogItemKind>(it->data(0, kRoleKind).toInt());
                const QString id = it->data(0, kRoleId).toString();
                if (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView) {
                    // D1-b (#152)：SQL 模式下双击表/视图在编辑器光标处直接插入转义表名，绝不强行切离 SQL 模式！
                    if (currentViewMode() == 1 && d_->sqlWorkbench) {
                        const QString qid = studio::toQ(quote_ident(studio::toStd(id)));
                        d_->sqlWorkbench->insertIdentifierAtCursor(qid);
                        d_->showTransientStatus(QStringLiteral("已插入表名 %1").arg(qid));
                        return;
                    }
                    d_->guardDrawerTransition(d_->catalogTree, [this, id]() {
                        switchViewMode(0);
                        createSheetFromRelation(id);
                    });
                } else if (kind == CatalogItemKind::Sheet) {
                    d_->guardDrawerTransition(d_->catalogTree, [this, id]() {
                        switchViewMode(0);
                        activateSheet(id);
                    });
                } else if (kind == CatalogItemKind::Hierarchy) {
                    d_->openHierarchyManager();
                }
            });
    auto* catRenameSc = new QShortcut(QKeySequence(Qt::Key_F2), d_->catalogTree);
    catRenameSc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(catRenameSc, &QShortcut::activated, this, [this]() {
        if (auto* cur = d_->catalogTree->currentItem()) {
            if (static_cast<CatalogItemKind>(cur->data(0, kRoleKind).toInt()) ==
                CatalogItemKind::Sheet) {
                d_->beginCatalogSheetInlineRename(cur->data(0, kRoleId).toString());
            }
        }
    });

    // PipelineRibbon 全部信号（含 v4 SQL / 步详情 / 检查器联动）
    connect(d_->pipelineRibbon, &PipelineRibbon::addStepRequested, this,
            [this](StepKind k) { d_->handleAddStep(k); });
    connect(d_->pipelineRibbon, &PipelineRibbon::editStepRequested, this,
            [this](int i) { d_->handleEditStep(i); });
    connect(d_->pipelineRibbon, &PipelineRibbon::deleteStepRequested, this,
            [this](int i) { d_->handleDeleteStep(i); });
    connect(d_->pipelineRibbon, &PipelineRibbon::toggleStepEnabledRequested, this,
            [this](int i, bool on) { d_->handleToggleStepEnabled(i, on); });
    connect(d_->pipelineRibbon, &PipelineRibbon::moveStepRequested, this,
            [this](int f, int t) { d_->handleMoveStep(f, t); });
    connect(d_->pipelineRibbon, &PipelineRibbon::previewStepSelected, this,
            &MainWindow::setActiveSheetPreviewStep);
    connect(d_->pipelineRibbon, &PipelineRibbon::branchSheetRequested, this,
            [this](int upTo) { d_->branchActiveSheet(upTo); });
    connect(d_->pipelineRibbon, &PipelineRibbon::hierarchySelected, this,
            [this](const QString& hid) { d_->handleHierarchySelected(hid); });
    connect(d_->pipelineRibbon, &PipelineRibbon::manageHierarchiesRequested, this,
            [this]() { d_->openHierarchyManager(); });
    connect(d_->pipelineRibbon, &PipelineRibbon::toggleChartRequested, this,
            &MainWindow::setActiveSheetChartVisible);
    connect(d_->pipelineRibbon, &PipelineRibbon::exportRequested, this,
            &MainWindow::openExportDialog);
    connect(d_->pipelineRibbon, &PipelineRibbon::inspectSqlRequested, this, [this]() {
        if (isInspectorVisible() && currentInspectorTab() == 1) {
            setInspectorVisible(false);
        } else {
            setInspectorVisible(true);
            setInspectorTab(1);
        }
    });
    connect(d_->pipelineRibbon, &PipelineRibbon::inspectStepRequested, this, [this](int idx) {
        setInspectorVisible(true);
        setInspectorTab(0);
        d_->pipelinePanel->selectStepForDetail(idx);
    });
    connect(d_->pipelineRibbon, &PipelineRibbon::toggleInspectorRequested, this, [this]() {
        setInspectorVisible(!isInspectorVisible());
    });

    // DrillBar 全部信号
    connect(d_->drillBar, &DrillBar::hierarchySelected, this,
            [this](const QString& hid) { d_->handleHierarchySelected(hid); });
    connect(d_->drillBar, &DrillBar::manageHierarchiesRequested, this,
            [this]() { d_->openHierarchyManager(); });
    connect(d_->drillBar, &DrillBar::rollUpRequested, this, [this](int targetLevel) {
        auto* s = d_->activeSheet();
        if (!s || !s->drill_state.active) return;
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        s->drill_state.current_level = std::max(0, targetLevel);
        if (static_cast<size_t>(s->drill_state.current_level) <
            s->drill_state.path_filters.size()) {
            s->drill_state.path_filters.resize(static_cast<size_t>(s->drill_state.current_level));
        }
        d_->markDirty();
        d_->executeActiveSheet();
    });
    connect(d_->drillBar, &DrillBar::exitDrillThroughRequested, this, [this]() {
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        d_->executeActiveSheet();
    });
    connect(d_->drillBar, &DrillBar::saveDrillThroughAsSheetRequested, this, [this]() {
        if (!d_->inDrillThrough || d_->activeDrillThroughSql.isEmpty()) return;
        auto* cur = d_->activeSheet();
        SheetDef detail;
        detail.id = generate_id("sheet");
        detail.name = (cur ? cur->name : std::string("穿透")) + " - 穿透明细";
        detail.pipeline.source_relation = cur ? cur->pipeline.source_relation : "";
        PipelineStep rawStep;
        rawStep.id = generate_id("stp");
        rawStep.kind = StepKind::RawSql;
        rawStep.label = "穿透明细快照";
        rawStep.enabled = true;
        rawStep.spec = RawSqlSpec{studio::toStd(d_->activeDrillThroughSql)};
        detail.pipeline.steps.push_back(std::move(rawStep));
        detail.sort_order = static_cast<int32_t>(d_->state.sheets.size());
        const QString newId = studio::toQ(detail.id);
        d_->state.sheets.push_back(std::move(detail));
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        d_->markDirty();
        activateSheet(newId);
    });
    connect(d_->drillBar, &DrillBar::exitTimeTravelRequested, this, [this]() {
        setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    });
    connect(d_->drillBar, &DrillBar::branchCurrentPreviewRequested, this, [this]() {
        auto* s = d_->activeSheet();
        if (!s) return;
        int cutoff = s->view_state.active_preview_step;
        if (cutoff == PipelinePanel::kPreviewSourceOnly) cutoff = -1;
        else if (cutoff < 0 || cutoff >= static_cast<int>(s->pipeline.steps.size())) {
            cutoff = static_cast<int>(s->pipeline.steps.size()) - 1;
        }
        d_->branchActiveSheet(cutoff);
    });

    // DataGridView 全部信号（列画像自动展开右侧检查器 Tab 2，长文本/JSON 路由至 rightPaneStack[2]！）
    connect(d_->dataGrid, &DataGridView::queryStarted, this, [this]() {
        d_->setModeStatus(0, Impl::StatusTone::Running, QStringLiteral("查询执行中…"), true);
    });
    connect(d_->dataGrid, &DataGridView::queryFinished, this,
            [this](int64_t totalRows, int colCount, double elapsedMs) {
                QString rowTxt = (totalRows >= 0)
                                     ? QStringLiteral("%1 行").arg(studio::formatGroupedInt(
                                           totalRows, d_->state.thousand_sep_enabled))
                                     : QStringLiteral("已加载");
                auto* s = d_->activeSheet();
                const int stepCount = s ? static_cast<int>(s->pipeline.steps.size()) : 0;
                const int cutoff = d_->effectiveCompileCutoff(s);
                const bool isTimeTravel = s && stepCount > 0 && cutoff < stepCount - 1;
                const Impl::StatusTone tone =
                    (d_->inDrillThrough || isTimeTravel) ? Impl::StatusTone::Warning
                                                         : Impl::StatusTone::Ready;

                if (isTimeTravel) {
                    const QString stepDesc =
                        (cutoff < 0) ? QStringLiteral("原始表")
                                     : QStringLiteral("第 %1 步").arg(cutoff + 1);
                    d_->lastQueryTelemetryText =
                        QStringLiteral("时间旅行预览 · %1 · %2 · %3 列 · %4 ms")
                            .arg(stepDesc, rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1);
                } else if (d_->inDrillThrough) {
                    d_->lastQueryTelemetryText =
                        QStringLiteral("明细穿透 · %1 · %2 列 · %3 ms")
                            .arg(rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1);
                } else {
                    d_->lastQueryTelemetryText =
                        QStringLiteral("%1 · %2 列 · %3 ms")
                            .arg(rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1);
                }
                d_->setModeStatus(0, tone, d_->lastQueryTelemetryText, false);

                d_->activeColumns = d_->dataGrid->columns();
                d_->pipelinePanel->setAvailableColumns(d_->activeColumns);
                // D2-a (P0)：在 queryFinished 同步列头排序指示，保证二次点击列头稳定翻转 ASC → DESC
                d_->syncGridSortIndicator(s, cutoff);
                d_->triggerBriefProfileAsync(d_->activeCompiledSql);
                // D2-b (P0)：唯一单次原子图表刷新（彻底消除 5× 冗余查询闪烁）
                if (s && s->view_state.show_chart) {
                    d_->chartWidget->setSourceAndSpec(
                        d_->activeCompiledSql, d_->activeColumns, s->view_state.chart);
                }
            });
    connect(d_->dataGrid, &DataGridView::queryFailed, this, [this](const QString& err) {
        d_->setModeStatus(0, Impl::StatusTone::Error,
                          QStringLiteral("查询失败：%1").arg(err), false);
    });
    connect(d_->dataGrid, &DataGridView::longTextInspectRequested, this,
            [this](const QString& colName, int64_t rowIndex, const QString& rawText, bool isNull) {
                d_->openLongTextInRightPane(colName, rowIndex, rawText, isNull);
            });
    connect(d_->longTextDrawer, &LongTextDrawer::closeRequested, this,
            [this]() { d_->closeLongTextImmediate(true); });
    connect(d_->dataGrid, &DataGridView::quickFilterRequested, this,
            [this](const QString& column, FilterOp op, const QStringList& values) {
                d_->applyQuickFilter(column, op, values);
            });
    connect(d_->dataGrid, &DataGridView::globalQuickFilterRequested, this,
            [this](const QString& keyword, bool caseSensitive) {
                d_->applyGlobalQuickFilter(keyword, caseSensitive);
            });
    connect(d_->dataGrid, &DataGridView::quickSortRequested, this,
            [this](const QString& column, bool ascending) {
                auto* s = d_->activeSheet();
                if (!s) return;
                SortSliceSpec spec;
                spec.sort_keys.push_back(SortSpec{studio::toStd(column), ascending, false});
                PipelineStep step;
                step.id = generate_id("stp");
                step.kind = StepKind::SortSlice;
                step.label = studio::toStd(
                    QStringLiteral("按 %1 %2")
                        .arg(column, ascending ? QStringLiteral("升序") : QStringLiteral("降序")));
                step.enabled = true;
                step.spec = std::move(spec);
                appendStepToActiveSheet(step);
            });
    connect(d_->dataGrid, &DataGridView::columnActionRequested, this,
            [this](const QString& column, const QString& actionName) {
                auto* s = d_->activeSheet();
                if (!s) return;
                const std::string colStd = studio::toStd(column);
                if (actionName == QLatin1String("copy_name")) {
                    if (auto* cb = QApplication::clipboard()) cb->setText(column);
                    return;
                }
                if (actionName == QLatin1String("hide")) {
                    ColumnOpsSpec spec;
                    spec.hidden_columns.push_back(colStd);
                    PipelineStep st{generate_id("stp"), StepKind::ColumnOps,
                                    studio::toStd(QStringLiteral("隐藏列 %1").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("trim") || actionName == QLatin1String("upper") ||
                    actionName == QLatin1String("lower")) {
                    ColumnOpsSpec spec;
                    ColumnAction act;
                    act.column = colStd;
                    if (actionName == QLatin1String("trim")) act.op = ColumnActionKind::Trim;
                    else if (actionName == QLatin1String("upper")) act.op = ColumnActionKind::Upper;
                    else act.op = ColumnActionKind::Lower;
                    spec.actions.push_back(std::move(act));
                    PipelineStep st{generate_id("stp"), StepKind::ColumnOps,
                                    studio::toStd(QStringLiteral("清洗列 %1").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("dedupe")) {
                    DedupeSampleSpec spec;
                    spec.mode = DedupeSampleMode::Deduplicate;
                    spec.key_columns.push_back(colStd);
                    PipelineStep st{generate_id("stp"), StepKind::DedupeSample,
                                    studio::toStd(QStringLiteral("按 %1 去重").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("find_dups")) {
                    DedupeSampleSpec spec;
                    spec.mode = DedupeSampleMode::FindDuplicates;
                    spec.key_columns.push_back(colStd);
                    spec.min_dup_count = 2;
                    PipelineStep st{generate_id("stp"), StepKind::DedupeSample,
                                    studio::toStd(QStringLiteral("按 %1 查重").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("group_by")) {
                    AggregatePivotSpec spec;
                    spec.mode = AggregateMode::GroupBy;
                    spec.group_by.push_back(colStd);
                    spec.aggregations.push_back(AggSpec{AggFunc::CountAll, "", "记录数", 0.95, ",", false});
                    PipelineStep st{generate_id("stp"), StepKind::AggregatePivot,
                                    studio::toStd(QStringLiteral("按 %1 分组计数").arg(column)),
                                    true, spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                PipelineStep prefill;
                prefill.id = generate_id("stp");
                prefill.kind = StepKind::ColumnOps;
                prefill.label = studio::toStd(QStringLiteral("列变换 %1").arg(column));
                ColumnOpsSpec cspec;
                ColumnAction act;
                act.column = colStd;
                if (actionName == QLatin1String("rename")) act.op = ColumnActionKind::Rename;
                else if (actionName == QLatin1String("cast")) {
                    act.op = ColumnActionKind::Cast;
                    act.target_type = "VARCHAR";
                } else if (actionName == QLatin1String("fill_null")) {
                    act.op = ColumnActionKind::FillNull;
                } else if (actionName == QLatin1String("split")) {
                    act.op = ColumnActionKind::Split;
                    act.delimiter = "-";
                    act.parts = {
                        SplitPartSpec{1, colStd + "_1"},
                        SplitPartSpec{2, colStd + "_2"},
                    };
                    prefill.label = studio::toStd(QStringLiteral("拆分列 %1").arg(column));
                }
                cspec.actions.push_back(std::move(act));
                prefill.spec = std::move(cspec);
                d_->openStepEditor(StepKind::ColumnOps, -1, &prefill);
            });
    connect(d_->dataGrid, &DataGridView::drillThroughRequested, this,
            [this](int /*rowIndex*/, int /*colIndex*/,
                   const std::vector<std::pair<std::string, CellValue>>& rowValues) {
                auto* s = d_->activeSheet();
                if (!s || !d_->compiler) return;
                const int previewIdx =
                    (s->view_state.active_preview_step < 0 ||
                     s->view_state.active_preview_step >=
                         static_cast<int>(s->pipeline.steps.size()))
                        ? static_cast<int>(s->pipeline.steps.size()) - 1
                        : s->view_state.active_preview_step;
                const int aggIdx = d_->findLastEnabledAggregateStep(s->pipeline, previewIdx);
                if (aggIdx < 0) return;

                const auto& aggSpec =
                    std::get<AggregatePivotSpec>(s->pipeline.steps[static_cast<size_t>(aggIdx)].spec);
                DrillThroughRequest req;
                req.agg_step_index = aggIdx;

                QStringList summaryParts;
                for (const auto& [col, val] : rowValues) {
                    if (col == "_rollup_level") {
                        req.group_filters.emplace_back(col, val);
                    }
                }
                for (const auto& grpCol : aggSpec.group_by) {
                    for (const auto& [col, val] : rowValues) {
                        if (col == grpCol) {
                            req.group_filters.emplace_back(col, val);
                            summaryParts << QStringLiteral("%1 = %2")
                                                .arg(studio::toQ(col),
                                                     val.is_null ? QStringLiteral("NULL")
                                                                 : studio::toQ(val.text));
                            break;
                        }
                    }
                }
                auto dtRes = d_->compiler->compile_drill_through(s->pipeline, req);
                if (!dtRes.has_value()) {
                    d_->setModeStatus(0, Impl::StatusTone::Error,
                                      QStringLiteral("穿透编译失败：%1")
                                          .arg(studio::toQ(dtRes.error().full_message())),
                                      false);
                    return;
                }
                d_->inDrillThrough = true;
                d_->activeDrillThroughSql = studio::toQ(dtRes.value());
                d_->drillBar->setDrillThroughBanner(true, summaryParts.join(QStringLiteral(" · ")));
                d_->executeActiveSheet();
            });
    connect(d_->dataGrid, &DataGridView::hierarchyDrillDownRequested, this,
            [this](const QString& value, bool isNull) {
                auto* s = d_->activeSheet();
                if (!s || !s->drill_state.active) return;
                auto* h = d_->findHierarchy(s->drill_state.hierarchy_id);
                if (!h || h->levels.empty()) return;

                const int curLvl = s->drill_state.current_level;
                if (curLvl < 0 || static_cast<size_t>(curLvl) >= h->levels.size()) return;

                DrillPathFilter pf;
                pf.level_index = curLvl;
                pf.label = h->levels[static_cast<size_t>(curLvl)].label;
                pf.value = studio::toStd(value);
                pf.is_null = isNull;

                if (static_cast<size_t>(curLvl + 1) < h->levels.size()) {
                    s->drill_state.path_filters.push_back(std::move(pf));
                    s->drill_state.current_level = curLvl + 1;
                    d_->markDirty();
                    d_->executeActiveSheet();
                } else {
                    if (!d_->compiler) return;
                    const int aggIdx = d_->findLastEnabledAggregateStep(
                        s->pipeline, static_cast<int>(s->pipeline.steps.size()) - 1);
                    if (aggIdx < 0) return;
                    DrillThroughRequest req;
                    req.agg_step_index = aggIdx;
                    if (h->kind == HierarchyKind::ColumnPath) {
                        for (const auto& f : s->drill_state.path_filters) {
                            if (f.level_index >= 0 &&
                                static_cast<size_t>(f.level_index) < h->levels.size()) {
                                const auto& col =
                                    h->levels[static_cast<size_t>(f.level_index)].column;
                                CellValue cv = f.is_null ? CellValue::null_val()
                                                         : CellValue::from_text(f.value);
                                req.group_filters.emplace_back(col, std::move(cv));
                            }
                        }
                        const auto& leafCol = h->levels[static_cast<size_t>(curLvl)].column;
                        req.group_filters.emplace_back(
                            leafCol, isNull ? CellValue::null_val()
                                            : CellValue::from_text(studio::toStd(value)));
                    }
                    if (auto dtSql = d_->compiler->compile_drill_through(s->pipeline, req);
                        dtSql.has_value()) {
                        d_->inDrillThrough = true;
                        d_->activeDrillThroughSql = studio::toQ(dtSql.value());
                        d_->drillBar->setDrillThroughBanner(
                            true, QStringLiteral("%1 = %2").arg(studio::toQ(pf.label), value));
                        d_->executeActiveSheet();
                    }
                }
            });
    connect(d_->dataGrid, &DataGridView::columnProfileInspectRequested, this,
            [this](const QString&) {
                if (d_->drawerOpen) {
                    // #131 护栏：右侧抽屉存在未保存草稿时绝不静默切换冲掉草稿
                    d_->guardDrawerTransition(nullptr, [this]() {
                        setInspectorVisible(true);
                        setInspectorTab(2);
                    });
                    return;
                }
                setInspectorVisible(true);
                setInspectorTab(2);
            });
    connect(d_->dataGrid, &DataGridView::columnProfileLoading, this,
            [this](const QString& colName, const QString& typeLabel) {
                d_->pipelinePanel->showProfileLoading(colName, typeLabel);
                if (!d_->drawerOpen) {
                    setInspectorVisible(true);
                    setInspectorTab(2);
                }
            });
    connect(d_->dataGrid, &DataGridView::columnProfileLoaded, this,
            [this](const ColumnFullProfile& prof) {
                d_->pipelinePanel->showProfile(prof);
                if (!d_->drawerOpen) {
                    setInspectorVisible(true);
                    setInspectorTab(2);
                }
            });
    connect(d_->dataGrid, &DataGridView::columnProfileFailed, this,
            [this](const QString& colName, const QString& err) {
                d_->pipelinePanel->showProfileError(colName, err);
                if (!d_->drawerOpen) {
                    setInspectorVisible(true);
                    setInspectorTab(2);
                }
            });
    connect(d_->dataGrid, &DataGridView::frozenColumnCountChanged, this, [this](int count) {
        if (auto* s = d_->activeSheet()) {
            s->view_state.frozen_columns = count;
            d_->markDirty();
        }
    });

    // ExploratoryChartWidget 全部信号
    connect(d_->chartWidget, &ExploratoryChartWidget::chartSpecChanged, this,
            [this](const ChartSpec& spec) {
                if (auto* s = d_->activeSheet()) {
                    s->view_state.chart = spec;
                    d_->markDirty();
                }
            });
    connect(d_->chartWidget, &ExploratoryChartWidget::hoverElementChanged, this,
            [this](const QString& col, const QString& val, bool isNull) {
                if (col.isEmpty()) {
                    d_->dataGrid->clearHoverHighlight();
                } else {
                    d_->dataGrid->setHoverHighlight(col, val, isNull);
                }
            });
    connect(d_->chartWidget, &ExploratoryChartWidget::drillFilterRequested, this,
            [this](const QString& column, FilterOp op, const QStringList& values) {
                d_->lastChartFilterStepId = d_->applyOrReplaceChartFilter(column, op, values);
                const QString summary =
                    values.isEmpty() ? column : QStringLiteral("%1：%2").arg(column, values.first());
                d_->chartWidget->setActiveFilterBadge(summary);
            });
    connect(d_->chartWidget, &ExploratoryChartWidget::clearChartFilterRequested, this, [this]() {
        d_->chartWidget->setActiveFilterBadge({});
        if (d_->lastChartFilterStepId.empty()) return;
        auto* s = d_->activeSheet();
        if (!s) return;
        for (size_t i = 0; i < s->pipeline.steps.size(); ++i) {
            if (s->pipeline.steps[i].id == d_->lastChartFilterStepId) {
                d_->lastChartFilterStepId.clear();
                d_->handleDeleteStep(static_cast<int>(i));
                return;
            }
        }
        d_->lastChartFilterStepId.clear();
    });
    connect(d_->chartWidget, &ExploratoryChartWidget::closeChartRequested, this, [this]() {
        setActiveSheetChartVisible(false);
    });

    // PipelinePanel (3-Tab 右侧检查器) 全部信号
    connect(d_->pipelinePanel, &PipelinePanel::addStepRequested, this,
            [this](StepKind k) { d_->handleAddStep(k); });
    connect(d_->pipelinePanel, &PipelinePanel::editStepRequested, this,
            [this](int i) { d_->handleEditStep(i); });
    connect(d_->pipelinePanel, &PipelinePanel::deleteStepRequested, this,
            [this](int i) { d_->handleDeleteStep(i); });
    connect(d_->pipelinePanel, &PipelinePanel::toggleStepEnabledRequested, this,
            [this](int i, bool on) { d_->handleToggleStepEnabled(i, on); });
    connect(d_->pipelinePanel, &PipelinePanel::moveStepRequested, this,
            [this](int f, int t) { d_->handleMoveStep(f, t); });
    connect(d_->pipelinePanel, &PipelinePanel::previewStepSelected, this,
            &MainWindow::setActiveSheetPreviewStep);
    connect(d_->pipelinePanel, &PipelinePanel::branchSheetRequested, this,
            [this](int upTo) { d_->branchActiveSheet(upTo); });
    connect(d_->pipelinePanel, &PipelinePanel::sendSqlToWorkbenchRequested, this,
            [this](const QString& sql) {
                auto* s = d_->activeSheet();
                QString title = s ? studio::toQ(s->name) + QStringLiteral(" SQL")
                                  : QStringLiteral("流水线 SQL");
                d_->sqlWorkbench->openSqlInNewTab(title, sql);
                switchViewMode(1);
            });
    connect(d_->pipelinePanel, &PipelinePanel::collapseRequested, this,
            [this]() { setInspectorVisible(false); });
    connect(d_->pipelinePanel, &PipelinePanel::inspectColumnRequested, this,
            [this](const QString& col) { d_->dataGrid->inspectColumnProfile(col); });
    if (auto* drawer = d_->pipelinePanel->profileDrawer()) {
        connect(drawer, &ColumnProfileDrawer::quickFilterRequested, this,
                [this](const QString& col, FilterOp op, const QStringList& values) {
                    d_->applyQuickFilter(col, op, values);
                });
    }

    // SQL 工作台信号
    connect(d_->sqlWorkbench, &SqlWorkbench::catalogChanged, this, &MainWindow::refreshCatalog);
    connect(d_->sqlWorkbench, &SqlWorkbench::openInAnalysisRequested, this,
            [this](const QString& title, const QString& sql) {
                if (!d_->engine) return;
                const std::string viewName =
                    sanitize_table_name(studio::toStd(title) + "_" + generate_id("v").substr(0, 6));
                auto ddlRes = d_->engine->execute_ddl("CREATE OR REPLACE VIEW " +
                                                      quote_ident(viewName) + " AS " +
                                                      studio::toStd(sql));
                if (!ddlRes.has_value()) {
                    if (d_->toastHost) {
                        d_->toastHost->error(
                            QStringLiteral("转入零代码分析失败：%1")
                                .arg(studio::toQ(ddlRes.error().full_message())));
                    }
                    return;
                }
                refreshCatalog();
                switchViewMode(0);
                createSheetFromRelation(studio::toQ(viewName), title);
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::queryStatusChanged, this,
            [this](const QString& txt, bool running) {
                const bool isErr = !running && (txt.contains(QStringLiteral("失败")) ||
                                                txt.contains(QStringLiteral("错误")));
                const Impl::StatusTone tone =
                    running ? Impl::StatusTone::Running
                            : (isErr ? Impl::StatusTone::Error : Impl::StatusTone::Ready);
                const QString effective =
                    txt.isEmpty() ? d_->statusPerMode_[1].leftText : txt;
                d_->setModeStatus(1, tone, effective, running);
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::queryRunningChanged, this, [this](bool running) {
        auto& entry = d_->statusPerMode_[1];
        entry.running = running;
        if (running) {
            entry.tone = Impl::StatusTone::Running;
            if (entry.leftText.isEmpty()) entry.leftText = QStringLiteral("SQL 查询执行中…");
        } else if (entry.tone == Impl::StatusTone::Running) {
            entry.tone = Impl::StatusTone::Ready;
        }
        if (currentViewMode() == 1) {
            d_->applyActiveModeStatus();
        }
    });
    connect(d_->sqlWorkbench, &SqlWorkbench::cursorPositionChanged, this,
            [this](int line, int column) {
                d_->setModeRightContext(1, QStringLiteral("行 %1, 列 %2").arg(line).arg(column));
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::workspaceDirty, this, [this]() { d_->markDirty(); });

    // 表对比视图信号（独立模式记忆 + 运行态实时同步到全局底栏与 Esc 取消）
    connect(d_->tableDiffView, &TableDiffView::statusMessageChanged, this,
            [this](const QString& txt) {
                const bool isErr = txt.contains(QStringLiteral("失败")) ||
                                   txt.contains(QStringLiteral("错误"));
                d_->setModeStatus(2, isErr ? Impl::StatusTone::Error : Impl::StatusTone::Ready,
                                  txt, false);
            });
    connect(d_->tableDiffView, &TableDiffView::queryRunningChanged, this,
            [this](bool running, const QString& detail) {
                const bool isErr = !running && (detail.contains(QStringLiteral("失败")) ||
                                                detail.contains(QStringLiteral("错误")));
                const Impl::StatusTone tone =
                    running ? Impl::StatusTone::Running
                            : (isErr ? Impl::StatusTone::Error : Impl::StatusTone::Ready);
                const QString effective =
                    detail.isEmpty() ? d_->statusPerMode_[2].leftText : detail;
                d_->setModeStatus(2, tone, effective, running);
            });

    // 统一取消查询按钮（全 3 模式：分析 / SQL 工作台 / 表对比）
    connect(d_->cancelQueryBtn, &QPushButton::clicked, this, [this]() {
        const int mode = d_->mainStack->currentIndex();
        if (mode == 1) {
            d_->sqlWorkbench->cancelActiveQuery();
        } else if (mode == 2 && d_->engine) {
            d_->engine->cancel_group("table_diff_grid");
        } else if (d_->engine) {
            if (auto* s = d_->activeSheet()) {
                d_->engine->cancel_group("sheet_" + s->id);
            }
        }
        d_->setModeStatus(mode, Impl::StatusTone::Warning,
                          QStringLiteral("已请求取消当前查询"), false);
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { d_->refreshThemeStyles(); });

    // =========================================================================
    // 5. 全局快捷键注册（⌘B / ⌘\ / ⌘G / ⌘K / ⌘1-3 / ⌘⇧D）
    // =========================================================================
    auto bindKey = [this](const QKeySequence& seq, auto fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(Qt::WindowShortcut);
        connect(sc, &QShortcut::activated, this, std::move(fn));
    };
    bindKey(QKeySequence(QStringLiteral("Ctrl+K")), [this]() { openCommandPalette(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+B")),
            [this]() { setCatalogVisible(!isCatalogVisible()); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+\\")),
            [this]() { setInspectorVisible(!isInspectorVisible()); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+G")), [this]() {
        if (auto* s = d_->activeSheet()) {
            setActiveSheetChartVisible(!s->view_state.show_chart);
        }
    });
    bindKey(QKeySequence::Open, [this]() { d_->showOpenWorkspaceFileDialog(); });
    bindKey(QKeySequence::Save, [this]() { saveWorkspace(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this]() { saveWorkspaceAs(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+I")), [this]() { openImportWizard(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+E")), [this]() { openExportDialog(); });
    bindKey(QKeySequence::Find, [this]() {
        if (d_->mainStack->currentIndex() == 0) d_->dataGrid->showFindBar();
        else if (d_->mainStack->currentIndex() == 1) d_->sqlWorkbench->showResultFindBar();
        else d_->tableDiffView->showFindBar();
    });
    bindKey(QKeySequence(QStringLiteral("Ctrl+1")), [this]() { switchViewMode(0); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+2")), [this]() { switchViewMode(1); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+3")), [this]() { switchViewMode(2); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+Shift+D")), [this]() { toggleTheme(); });
    bindKey(QKeySequence::Undo, [this]() {
        if (currentViewMode() != 0 || d_->isOnWelcomeView() || Impl::hasTextInputFocus()) return;
        undoActiveSheet();
    });
    bindKey(QKeySequence::Redo, [this]() {
        if (currentViewMode() != 0 || d_->isOnWelcomeView() || Impl::hasTextInputFocus()) return;
        redoActiveSheet();
    });
    bindKey(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), [this]() {
        if (currentViewMode() != 0 || d_->isOnWelcomeView() || Impl::hasTextInputFocus()) return;
        redoActiveSheet();
    });
    bindKey(QKeySequence::Paste, [this]() {
        if (!d_->isOnWelcomeView() || Impl::hasTextInputFocus()) return;
        if (const auto* cb = QApplication::clipboard()) {
            const QString txt = cb->text();
            if (Impl::looksLikeTabularClipboard(txt)) {
                openClipboardImportWizard(txt);
            }
        }
    });
    bindKey(QKeySequence(Qt::Key_Escape), [this]() {
        if (d_->drawerOpen && d_->stepDrawerHost) {
            QWidget* fw = QApplication::focusWidget();
            if (fw && (fw == d_->stepDrawerHost || d_->stepDrawerHost->isAncestorOf(fw))) {
                closeStepEditorDrawer(false);
                return;
            }
        }
        if (d_->longTextOpen && d_->longTextDrawer) {
            QWidget* fw = QApplication::focusWidget();
            if (fw && (fw == d_->longTextDrawer || d_->longTextDrawer->isAncestorOf(fw))) {
                d_->closeLongTextImmediate(true);
                return;
            }
        }
        if (d_->cancelQueryBtn->isVisible()) {
            d_->cancelQueryBtn->click();
        }
    });

    d_->refreshThemeStyles();
    d_->updateWorkspacePill();
    d_->applyCatalogVisibilityForMode(0); // 启动在 Welcome 页 (0 工作表)，自动隐藏左侧目录
    d_->syncChromeForContext();
    refreshCatalog();
}

MainWindow::~MainWindow() = default;

bool MainWindow::openWorkspaceFile(const QString& path) {
    if (!d_->engine || path.trimmed().isEmpty()) return false;
    auto res = d_->engine->open_file(studio::toStd(path));
    if (!res.has_value()) {
        d_->setModeStatus(currentViewMode(), Impl::StatusTone::Error,
                          QStringLiteral("打开工程失败：%1")
                              .arg(studio::toQ(res.error().full_message())),
                          false);
        return false;
    }

    if (auto stRes = d_->engine->load_workspace_state(); stRes.has_value()) {
        d_->state = std::move(stRes.value());
    } else {
        d_->state = WorkspaceState{};
    }

    ThemeManager::instance().setMode(d_->state.theme == "dark" ? ThemeMode::Dark : ThemeMode::Light);
    setThousandSeparatorEnabled(d_->state.thousand_sep_enabled);
    d_->sqlWorkbench->restoreTabs(d_->state.sql_tabs);

    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->sheetHistory.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->markDirty(false);
    refreshCatalog();

    if (!d_->state.active_sheet_id.empty()) {
        activateSheet(studio::toQ(d_->state.active_sheet_id));
    } else if (!d_->state.sheets.empty()) {
        activateSheet(studio::toQ(d_->state.sheets.front().id));
    } else {
        d_->executeActiveSheet();
    }
    return true;
}

bool MainWindow::saveWorkspace() {
    if (!d_->engine) return false;
    auto info = d_->engine->workspace_info();
    if (info.is_scratch || info.file_path.empty()) {
        return saveWorkspaceAs();
    }
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->state.sql_tabs = d_->sqlWorkbench->exportTabs();
    auto sv = d_->engine->save_workspace_state(d_->state);
    if (!sv.has_value()) {
        d_->setModeStatus(currentViewMode(), Impl::StatusTone::Error,
                          QStringLiteral("保存状态失败：%1")
                              .arg(studio::toQ(sv.error().full_message())),
                          false);
        return false;
    }
    (void)d_->engine->checkpoint();
    d_->markDirty(false);
    d_->showTransientStatus(QStringLiteral("工程已保存"));
    if (d_->toastHost) {
        d_->toastHost->success(QStringLiteral("工程已保存"), {}, {}, 2500);
    }
    return true;
}

bool MainWindow::saveWorkspaceAs(const QString& path) {
    if (!d_->engine) return false;
    QString targetPath = path;
    if (targetPath.isEmpty()) {
        targetPath = QFileDialog::getSaveFileName(
            this, QStringLiteral("另存为 Aurry 单文件工程 (.aurrydb)"),
            QDir::homePath() + QStringLiteral("/workspace.aurrydb"),
            QStringLiteral("Aurry 工程 (*.aurrydb);;所有文件 (*)"));
        if (targetPath.isEmpty()) return false;
        if (!targetPath.endsWith(QStringLiteral(".aurrydb"), Qt::CaseInsensitive)) {
            targetPath += QStringLiteral(".aurrydb");
        }
    }

    d_->state.workspace_name = studio::toStd(QFileInfo(targetPath).completeBaseName());
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->state.sql_tabs = d_->sqlWorkbench->exportTabs();
    (void)d_->engine->save_workspace_state(d_->state);

    auto res = d_->engine->save_as(studio::toStd(targetPath));
    if (!res.has_value()) {
        d_->setModeStatus(currentViewMode(), Impl::StatusTone::Error,
                          QStringLiteral("另存失败：%1")
                              .arg(studio::toQ(res.error().full_message())),
                          false);
        if (d_->toastHost) {
            d_->toastHost->error(
                QStringLiteral("另存失败：%1").arg(studio::toQ(res.error().full_message())));
        }
        return false;
    }
    (void)d_->engine->save_workspace_state(d_->state);
    (void)d_->engine->checkpoint();
    d_->markDirty(false);
    d_->showTransientStatus(QStringLiteral("工程已保存至 %1").arg(targetPath));
    if (d_->toastHost) {
        d_->toastHost->success(QStringLiteral("工程已保存"), {}, {}, 2500);
    }
    return true;
}

void MainWindow::refreshCatalog() {
    if (!d_->engine) return;
    if (auto res = d_->engine->list_relations(); res.has_value()) {
        d_->relations = std::move(res.value());
    }
    d_->rebuildCatalogTree();
    d_->sqlWorkbench->refreshCatalogSchema();
    d_->tableDiffView->refreshRelations();
}

void MainWindow::switchViewMode(int modeIndex) {
    const int clamped = std::clamp(modeIndex, 0, 2);
    if (clamped != 0 && d_->drawerOpen) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            {
                QSignalBlocker blk(d_->viewModeSeg);
                d_->viewModeSeg->setCurrentIndex(d_->mainStack->currentIndex(), false);
            }
            d_->guardDrawerTransition(d_->viewModeSeg, [this, clamped]() {
                switchViewMode(clamped);
            });
            return;
        }
    }
    d_->mainStack->setCurrentIndex(clamped);
    {
        QSignalBlocker blk(d_->viewModeSeg);
        d_->viewModeSeg->setCurrentIndex(clamped, true);
    }
    d_->applyCatalogVisibilityForMode(clamped);
    d_->syncChromeForContext();
    if (clamped == 1) {
        d_->sqlWorkbench->refreshCatalogSchema();
    } else if (clamped == 2) {
        d_->tableDiffView->refreshRelations();
    }
}

int MainWindow::currentViewMode() const {
    return d_->mainStack->currentIndex();
}

void MainWindow::setCatalogVisible(bool visible) {
    const int mode = std::clamp(currentViewMode(), 0, 2);
    if (mode == 0 && d_->isOnWelcomeView()) {
        d_->welcomeCatalogManualOpen = visible;
    } else {
        d_->catalogPrefPerMode[static_cast<size_t>(mode)] = visible;
    }
    if (visible && d_->catalogAutoTuckedForDrawer) {
        d_->catalogAutoTuckedForDrawer = false;
    }
    d_->catalogPanel->setVisible(visible);
    d_->catalogToggleBtn->setChecked(visible);
    d_->syncFolioLeftMargins();
    if (visible && d_->bodySplitter) {
        const int totalW = std::max(1000, d_->bodySplitter->width());
        d_->bodySplitter->setSizes(
            {kCatalogDefaultWidth, std::max(600, totalW - kCatalogDefaultWidth)});
    }
}

bool MainWindow::isCatalogVisible() const {
    return d_->catalogPanel && !d_->catalogPanel->isHidden();
}

void MainWindow::setInspectorVisible(bool visible) {
    if (visible && d_->drawerOpen) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            d_->guardDrawerTransition(d_->inspectorToggleBtn, [this]() {
                setInspectorVisible(true);
            });
            return;
        }
    }
    if (d_->longTextOpen) {
        d_->closeLongTextImmediate(false);
    }
    const bool wasHidden = !d_->rightPaneStack || d_->rightPaneStack->isHidden() ||
                           d_->rightPaneStack->currentIndex() != 0;
    d_->inspectorOpen = visible;
    if (!d_->drawerOpen && d_->rightPaneStack) {
        d_->rightPaneStack->setCurrentIndex(0);
        d_->rightPaneStack->setVisible(visible);
        if (visible && d_->sheetSplitter && (wasHidden || d_->rightPaneStack->width() < 240)) {
            const int totalW = std::max(800, d_->sheetSplitter->width());
            d_->sheetSplitter->setSizes(
                {std::max(480, totalW - kInspectorDefaultWidth), kInspectorDefaultWidth});
        }
    }
    d_->syncInspectorRibbonState();
}

bool MainWindow::isInspectorVisible() const {
    return d_->inspectorOpen && !d_->drawerOpen && !d_->longTextOpen && d_->rightPaneStack &&
           !d_->rightPaneStack->isHidden() && d_->rightPaneStack->currentIndex() == 0;
}

void MainWindow::setInspectorTab(int tabIndex) {
    if (d_->drawerOpen) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            d_->guardDrawerTransition(nullptr, [this, tabIndex]() {
                setInspectorVisible(true);
                setInspectorTab(tabIndex);
            });
            return;
        }
    }
    if (d_->longTextOpen) {
        d_->closeLongTextImmediate(false);
        if (d_->rightPaneStack) {
            d_->rightPaneStack->setCurrentIndex(0);
            d_->rightPaneStack->setVisible(d_->inspectorOpen);
        }
    }
    d_->pipelinePanel->setInspectorTab(tabIndex);
    d_->syncInspectorRibbonState();
}

int MainWindow::currentInspectorTab() const {
    return d_->pipelinePanel->currentInspectorTab();
}

void MainWindow::openStepEditorDrawer(StepKind kind, int editStepIndex) {
    d_->openStepEditor(kind, editStepIndex, nullptr);
}

void MainWindow::applyStepEditorDrawer() {
    d_->applyActiveDrawerStep();
}

void MainWindow::closeStepEditorDrawer(bool forceDiscard) {
    if (!d_->drawerOpen) return;
    if (forceDiscard) {
        d_->closeDrawerImmediate();
    } else {
        d_->guardDrawerTransition(nullptr, {});
    }
}

bool MainWindow::isStepEditorDrawerOpen() const {
    return d_->drawerOpen && d_->rightPaneStack && !d_->rightPaneStack->isHidden() &&
           d_->rightPaneStack->currentIndex() == 1;
}

bool MainWindow::undoActiveSheet() {
    return d_->performUndoOrRedo(false);
}

bool MainWindow::redoActiveSheet() {
    return d_->performUndoOrRedo(true);
}

bool MainWindow::canUndoActiveSheet() const {
    const auto* s = d_->activeSheet();
    if (!s) return false;
    auto it = d_->sheetHistory.find(s->id);
    return it != d_->sheetHistory.end() && !it->second.undo_stack.empty();
}

bool MainWindow::canRedoActiveSheet() const {
    const auto* s = d_->activeSheet();
    if (!s) return false;
    auto it = d_->sheetHistory.find(s->id);
    return it != d_->sheetHistory.end() && !it->second.redo_stack.empty();
}

QString MainWindow::createSheetFromRelation(const QString& relationName, const QString& sheetName) {
    if (d_->drawerOpen) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            d_->guardDrawerTransition(nullptr, [this, relationName, sheetName]() {
                createSheetFromRelation(relationName, sheetName);
            });
            return QString();
        }
    }
    SheetDef s;
    s.id = generate_id("sheet");
    s.name = sheetName.trimmed().isEmpty()
                 ? studio::toStd(relationName)
                 : studio::toStd(sheetName.trimmed());
    s.pipeline.version = 1;
    s.pipeline.source_relation = studio::toStd(relationName);
    s.view_state.show_chart = false; // 默认关闭图表，最大化聚焦网格阅读空间
    s.sort_order = static_cast<int32_t>(d_->state.sheets.size());
    const QString sid = studio::toQ(s.id);
    d_->state.sheets.push_back(std::move(s));
    d_->markDirty();
    activateSheet(sid);
    return sid;
}

void MainWindow::activateSheet(const QString& sheetId) {
    if (d_->drawerOpen && d_->drawerTargetSheetId != studio::toStd(sheetId)) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            d_->guardDrawerTransition(nullptr, [this, sheetId]() { activateSheet(sheetId); });
            return;
        }
    }
    if (d_->longTextOpen) {
        d_->closeLongTextImmediate(true);
    }
    d_->state.active_sheet_id = studio::toStd(sheetId);
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->lastChartFilterStepId.clear();
    d_->chartWidget->setActiveFilterBadge({});
    d_->drillBar->setDrillThroughBanner(false);
    d_->pipelinePanel->clearProfile();
    d_->rebuildCatalogTree();
    d_->executeActiveSheet();
}

void MainWindow::appendStepToActiveSheet(const PipelineStep& step) {
    auto* s = d_->activeSheet();
    if (!s) return;
    const QString lbl = step.label.empty() ? studio::toQ(step_kind_label_zh(step.kind))
                                           : studio::toQ(step.label);
    d_->pushUndoSnapshot(QStringLiteral("添加步骤「%1」").arg(lbl));
    s->pipeline.steps.push_back(step);
    s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->markDirty();
    d_->rebuildCatalogTree();
    d_->executeActiveSheet();
}

void MainWindow::setActiveSheetPreviewStep(int upToStep) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.active_preview_step = upToStep;
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->executeActiveSheet();
}

void MainWindow::setActiveSheetChartVisible(bool visible) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.show_chart = visible;
    d_->chartWidget->setVisible(visible);
    d_->pipelineRibbon->setChartChecked(visible);
    if (visible) {
        d_->clampChartHeight();
        QTimer::singleShot(0, this, [this]() { d_->clampChartHeight(); });
        if (!d_->activeCompiledSql.isEmpty()) {
            d_->chartWidget->setSourceAndSpec(
                d_->activeCompiledSql, d_->activeColumns, s->view_state.chart);
        }
    } else {
        d_->dataGrid->clearHoverHighlight();
    }
    d_->markDirty();
}

void MainWindow::setActiveSheetChartSpec(const ChartSpec& spec) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.chart = spec;
    if (s->view_state.show_chart && !d_->activeCompiledSql.isEmpty()) {
        d_->chartWidget->setSourceAndSpec(d_->activeCompiledSql, d_->activeColumns, spec);
    }
    d_->markDirty();
}

void MainWindow::openImportWizard(const QString& initialPath) {
    ImportWizard dlg(d_->ingest, d_->engine, this);
    if (!initialPath.isEmpty()) {
        dlg.setInitialPath(initialPath);
    }
    connect(&dlg, &ImportWizard::importSucceeded, this, [this](const ImportResult& res) {
        d_->markDirty();
        refreshCatalog();
        switchViewMode(0);
        const QString primaryRel =
            !res.relation_name.empty()
                ? studio::toQ(res.relation_name)
                : (!res.created_relations.empty() ? studio::toQ(res.created_relations.front())
                                                  : QString());
        if (!primaryRel.isEmpty()) {
            createSheetFromRelation(primaryRel);
        }
        if (res.created_relations.size() > 1) {
            d_->showTransientStatus(
                QStringLiteral("已批量导入 %1 张数据表").arg(res.created_relations.size()));
        }
    });
    dlg.exec();
}

void MainWindow::openClipboardImportWizard(const QString& initialText) {
    ImportWizard dlg(d_->ingest, d_->engine, this);
    dlg.openClipboardMode(initialText);
    connect(&dlg, &ImportWizard::importSucceeded, this, [this](const ImportResult& res) {
        d_->markDirty();
        refreshCatalog();
        switchViewMode(0);
        const QString primaryRel =
            !res.relation_name.empty()
                ? studio::toQ(res.relation_name)
                : (!res.created_relations.empty() ? studio::toQ(res.created_relations.front())
                                                  : QString());
        if (!primaryRel.isEmpty()) {
            createSheetFromRelation(primaryRel);
        }
    });
    dlg.exec();
}

void MainWindow::openExportDialog() {
    if (d_->mainStack->currentIndex() == 1) {
        d_->sqlWorkbench->exportLastResult();
        return;
    }
    if (d_->mainStack->currentIndex() == 2) {
        d_->tableDiffView->exportDiffResult();
        return;
    }
    if (d_->activeCompiledSql.trimmed().isEmpty()) {
        if (d_->toastHost) {
            d_->toastHost->info(QStringLiteral("当前没有可导出的活跃分析结果。"));
        }
        return;
    }
    auto* s = d_->activeSheet();
    QString defName = s ? studio::toQ(s->name) : QStringLiteral("analysis_result");
    ExportDialog dlg(d_->ingest, d_->activeCompiledSql, defName, this);
    dlg.exec();
}

void MainWindow::openCommandPalette() {
    CommandPalette palette(this);
    palette.setCommands(d_->buildPaletteCommands());
    palette.openPalette();
}

void MainWindow::toggleTheme() {
    ThemeManager::instance().toggle();
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->markDirty();
}

void MainWindow::setThousandSeparatorEnabled(bool enabled) {
    d_->state.thousand_sep_enabled = enabled;
    {
        QSignalBlocker blk(d_->thousandSepSwitch);
        d_->thousandSepSwitch->setChecked(enabled, true);
    }
    d_->dataGrid->setThousandSeparatorEnabled(enabled);
    d_->sqlWorkbench->setThousandSeparatorEnabled(enabled);
    d_->tableDiffView->setThousandSeparatorEnabled(enabled);
}

bool MainWindow::thousandSeparatorEnabled() const {
    return d_->state.thousand_sep_enabled;
}

QString MainWindow::activeSheetSql() const {
    return d_->activeCompiledSql;
}

int MainWindow::sheetCount() const {
    return static_cast<int>(d_->state.sheets.size());
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl& u : event->mimeData()->urls()) {
            if (u.isLocalFile()) {
                if (d_->welcomeDropWell) d_->welcomeDropWell->setDragHover(true);
                event->acceptProposedAction();
                return;
            }
        }
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (d_->welcomeDropWell) d_->welcomeDropWell->setDragHover(false);
    if (!event->mimeData() || !event->mimeData()->hasUrls()) {
        QMainWindow::dropEvent(event);
        return;
    }
    for (const QUrl& u : event->mimeData()->urls()) {
        if (!u.isLocalFile()) continue;
        const QString local = u.toLocalFile();
        event->acceptProposedAction();
        if (local.endsWith(QStringLiteral(".aurrydb"), Qt::CaseInsensitive)) {
            openWorkspaceFile(local);
        } else {
            openImportWizard(local);
        }
        return;
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    d_->profileGen.fetch_add(1);
    d_->joinProfileWorker();
    QMainWindow::closeEvent(event);
}

} // namespace aurry::ui
