#include "ui/studio/main_window.hpp"

#include "core/sql_utils.hpp"
#include "pipeline/sql_compiler.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/common/ui_channel_scope.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/long_text_drawer.hpp"
#include "ui/grid/virtual_table_model.hpp"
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
#include <QElapsedTimer>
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
#include <QLinearGradient>
#include <QMenu>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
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
#include <cmath>
#include <functional>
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
constexpr int kDrawerAutoTuckCatalogThreshold = 1520; // D6: 1440x900 展开抽屉自动收起左目录，归还 +284px 实时预览网格宽

// 工程切换胶囊按钮（D1：未保存状态圆点内嵌于胶囊右侧菜单箭头前，零漂浮外部圆点）
class WorkspacePillButton final : public QPushButton {
public:
    explicit WorkspacePillButton(const QString& text, QWidget* parent = nullptr)
        : QPushButton(text, parent) {
        setObjectName(QStringLiteral("workspacePillBtn"));
    }

    void setDirtyIndicator(bool dirty) {
        if (dirty_ != dirty) {
            dirty_ = dirty;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        if (!dirty_) return;
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.semantic_changed);
        painter.drawEllipse(QPointF(static_cast<qreal>(width()) - 20.0, height() * 0.5), 2.6, 2.6);
    }

private:
    bool dirty_ = false;
};

// 底栏状态点悬停动态刷新 duckdb_memory() 遥测（D12：0 空闲定时器，仅悬停实时采集）
class StatusTelemetryTooltipFilter final : public QObject {
public:
    StatusTelemetryTooltipFilter(IQueryEngine* engine, QObject* parent = nullptr)
        : QObject(parent), engine_(engine) {}

protected:
    bool eventFilter(QObject* obj, QEvent* event) override {
        if (event->type() == QEvent::ToolTip && engine_) {
            if (auto* w = qobject_cast<QWidget*>(obj)) {
                QString tip = QStringLiteral("DuckDB 2.0.1 本地引擎 · 6 持久连接 · 100% 离线");
                if (auto res = engine_->engine_memory_stats(); res.has_value()) {
                    const double memMb = static_cast<double>(res->memory_bytes) / (1024.0 * 1024.0);
                    tip = QStringLiteral("DuckDB 2.0.1 · 内存 %1 MB · 6 持久连接 · 100% 离线")
                              .arg(memMb, 0, 'f', 1);
                    if (res->spill_bytes > 0) {
                        const double spillMb =
                            static_cast<double>(res->spill_bytes) / (1024.0 * 1024.0);
                        tip += QStringLiteral(" · 磁盘溢写 %1 MB").arg(spillMb, 0, 'f', 1);
                    }
                }
                w->setToolTip(tip);
            }
        }
        return QObject::eventFilter(obj, event);
    }

private:
    IQueryEngine* engine_ = nullptr;
};

// 欢迎页数据表名录底部 22px 纸面渐隐遮罩（D4：滚出可视区柔和淡出，彻底杜绝腰斩半截行）
class WelcomeLedgerFadeOverlay final : public QWidget {
public:
    explicit WelcomeLedgerFadeOverlay(QScrollArea* scrollArea)
        : QWidget(scrollArea ? scrollArea->viewport() : nullptr), scrollArea_(scrollArea) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setFocusPolicy(Qt::NoFocus);
        if (scrollArea_ && scrollArea_->viewport()) {
            scrollArea_->viewport()->installEventFilter(this);
        }
        if (scrollArea_ && scrollArea_->verticalScrollBar()) {
            QObject::connect(scrollArea_->verticalScrollBar(), &QScrollBar::valueChanged, this,
                             [this](int) { syncGeometry(); });
            QObject::connect(scrollArea_->verticalScrollBar(), &QScrollBar::rangeChanged, this,
                             [this](int, int) { syncGeometry(); });
        }
        syncGeometry();
    }

    void syncGeometry() {
        if (!scrollArea_ || !scrollArea_->viewport()) return;
        const QRect vr = scrollArea_->viewport()->rect();
        constexpr int kFadeH = 22;
        setGeometry(0, std::max(0, vr.height() - kFadeH), vr.width(), kFadeH);
        const QScrollBar* vb = scrollArea_->verticalScrollBar();
        const bool hasBelow = vb && vb->maximum() > 0 && vb->value() < vb->maximum();
        setVisible(hasBelow);
        if (hasBelow) {
            raise();
            update();
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (scrollArea_ && watched == scrollArea_->viewport() &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
            syncGeometry();
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        QColor topCol = p.bg_surface;
        topCol.setAlpha(0);
        QColor botCol = p.bg_surface;
        botCol.setAlpha(248);
        QLinearGradient grad(0.0, 0.0, 0.0, static_cast<qreal>(height()));
        grad.setColorAt(0.0, topCol);
        grad.setColorAt(1.0, botCol);
        painter.fillRect(rect(), grad);
    }

private:
    QPointer<QScrollArea> scrollArea_;
};

// Tier 3 非模态右侧步骤编辑抽屉（位于统一 Folio 内，40px 紧凑顶栏锁死 Datum H1 = 90.5px，零冗余左描边）
class StepEditorDrawerHost final : public QWidget {
public:
    explicit StepEditorDrawerHost(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("stepEditorDrawerHost"));
        setMinimumWidth(320);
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

        livePreviewTag_ = new QLabel(QStringLiteral("实时预览"), headerTrail);
        livePreviewTag_->setObjectName(QStringLiteral("drawerLivePreviewTag"));
        livePreviewTag_->setFont(ThemeManager::instance().captionFont(11, true));
        livePreviewTag_->setFixedHeight(20);
        livePreviewTag_->setAlignment(Qt::AlignCenter);
        livePreviewTag_->setVisible(false);

        trailLay->addWidget(livePreviewTag_);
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
        connect(footer_, &AurrySheetFooter::acceptRequested, this, [this]() {
            if (onApply_) onApply_();
        });
        connect(footer_, &AurrySheetFooter::cancelRequested, this, [this]() {
            if (onCancel_) onCancel_();
        });

        applyTheme();
    }

    void setCallbacks(std::function<void()> onApply,
                      std::function<void()> onCancel) {
        onApply_ = std::move(onApply);
        onCancel_ = std::move(onCancel);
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

    void setLivePreviewBadgeVisible(bool visible) {
        if (livePreviewTag_) livePreviewTag_->setVisible(visible);
    }

    void setLivePreviewStatusText(const QString& text) {
        if (!text.isEmpty()) {
            fullStatusText_ = text;
        } else if (editor_) {
            fullStatusText_ = editor_->statusText();
        }
        updateElidedChrome();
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
        if (livePreviewTag_) livePreviewTag_->setVisible(false);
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
        if (bodyScroll_) {
            bodyScroll_->setStyleSheet(
                QStringLiteral(
                    "QScrollArea#drawerBodyScroll { background:%1; border:none; }"
                    "QWidget#drawerBodyWrap { background:%1; }")
                    .arg(p.bg_surface.name()));
        }
        if (livePreviewTag_) {
            livePreviewTag_->setStyleSheet(
                QStringLiteral("background:%1; color:%2; border:1px solid %3; "
                               "border-radius:5px; padding:0px 6px;")
                    .arg(p.bg_recessed.name(), p.text_secondary.name(), p.border_hairline.name()));
        }
        if (subtitleLabel_) {
            subtitleLabel_->setStyleSheet(
                QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        }
        updateElidedChrome();
        update();
    }

    AurrySheetHeader* header_ = nullptr;
    QLabel* livePreviewTag_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QPointer<QLabel> subtitleLabel_;
    AurrySheetFooter* footer_ = nullptr;
    QPointer<StepEditorWidget> editor_;
    QString fullStatusText_;
    std::function<void()> onApply_;
    std::function<void()> onCancel_;
};

// 108px 现代精工水平拖放区（D4：静默态 1px 实线柔底，仅悬停/拖拽态显形虚线与柔焦，零笨重虚线框）
class PaperDropFolio final : public QWidget {
public:
    explicit PaperDropFolio(std::function<void()> onClick, QWidget* parent = nullptr)
        : QWidget(parent), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setFixedHeight(108);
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

        const QRectF r = snapStrokeRect(QRectF(rect()), painterDpr(painter), 1.0);
        if (dragHover_) {
            QPen pen(p.accent, 1.25);
            pen.setStyle(Qt::CustomDashLine);
            pen.setDashPattern({4.0, 4.0});
            painter.setPen(pen);
            painter.setBrush(p.accent_subtle);
        } else if (hovered_) {
            painter.setPen(QPen(p.border_control, 1.0));
            painter.setBrush(p.bg_hover);
        } else {
            painter.setPen(QPen(p.border_hairline, 1.0));
            painter.setBrush(p.bg_subtle);
        }
        painter.drawRoundedRect(r, 10.0, 10.0);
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

// 48px 现代精工数据表名录行（D4：消除 7 行吵闹蓝链；静默态克制单色，悬停显形抬升胶囊与 SQL/对比操作）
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
        lay->setContentsMargins(8, 4, 6, 5);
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

        // 克制单色 分析 → 胶囊（保留 property("welcomeTableChip") = true 契约，零刺眼蓝链）
        analyzeBtn_ = new QPushButton(QStringLiteral("分析 →"), this);
        analyzeBtn_->setProperty("welcomeTableChip", true);
        analyzeBtn_->setCursor(Qt::PointingHandCursor);
        analyzeBtn_->setFixedHeight(26);
        analyzeBtn_->setFont(tm.captionFont(12, true));
        connect(analyzeBtn_, &QPushButton::clicked, this, [this]() {
            if (onAnalyze_) onAnalyze_();
        });

        // 悬停显形 SQL / 表对比微图标按钮
        sqlBtn_ = new QPushButton(this);
        sqlBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
        sqlBtn_->setFixedSize(26, 26);
        sqlBtn_->setIconSize(QSize(13, 13));
        sqlBtn_->setCursor(Qt::PointingHandCursor);
        sqlBtn_->setToolTip(QStringLiteral("在 SQL 工作台查询 %1").arg(tableName));
        connect(sqlBtn_, &QPushButton::clicked, this, [fn = std::move(onSql)]() {
            if (fn) fn();
        });

        diffBtn_ = new QPushButton(this);
        diffBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
        diffBtn_->setFixedSize(26, 26);
        diffBtn_->setIconSize(QSize(13, 13));
        diffBtn_->setCursor(Qt::PointingHandCursor);
        diffBtn_->setToolTip(QStringLiteral("将 %1 设为表对比基准表").arg(tableName));
        connect(diffBtn_, &QPushButton::clicked, this, [fn = std::move(onDiff)]() {
            if (fn) fn();
        });

        lay->addWidget(ic, 0, Qt::AlignVCenter);
        lay->addLayout(textCol, 1);
        lay->addWidget(analyzeBtn_, 0, Qt::AlignVCenter);
        lay->addWidget(sqlBtn_, 0, Qt::AlignVCenter);
        lay->addWidget(diffBtn_, 0, Qt::AlignVCenter);

        syncHoverChrome();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        if (hovered_) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.bg_hover);
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.0, 2.0, 0.0, -3.0), 7.0, 7.0);
        }
        if (drawBottomRule_) {
            drawSnappedHorizontalRule(painter, 0.0, static_cast<qreal>(width()),
                                      static_cast<qreal>(height()) - 1.0, p.border_hairline);
        }
    }

    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        syncHoverChrome();
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        syncHoverChrome();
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
    void syncHoverChrome() {
        const auto& p = ThemeManager::instance().palette();
        if (analyzeBtn_) {
            if (hovered_) {
                analyzeBtn_->setStyleSheet(
                    QStringLiteral(
                        "QPushButton { background:%1; color:%2; border:1px solid %3; "
                        "border-radius:6px; padding:0px 9px; font-size:12px; font-weight:600; min-height:0px; }"
                        "QPushButton:hover { background:%4; border-color:%5; }")
                        .arg(p.bg_elevated.name(), p.text_primary.name(), p.border_hairline.name(),
                             p.bg_surface.name(), p.border_control.name()));
            } else {
                analyzeBtn_->setStyleSheet(
                    QStringLiteral(
                        "QPushButton { background:transparent; color:%1; border:1px solid transparent; "
                        "border-radius:6px; padding:0px 9px; font-size:12px; font-weight:500; min-height:0px; }"
                        "QPushButton:hover { background:%2; color:%3; }")
                        .arg(p.text_muted.name(), p.bg_elevated.name(), p.text_primary.name()));
            }
        }
        const QColor iconCol = hovered_ ? p.text_secondary : p.text_faint;
        if (sqlBtn_) {
            sqlBtn_->setIcon(renderIcon(IconId::SqlTerminal, iconCol, 13, 1.55));
        }
        if (diffBtn_) {
            diffBtn_->setIcon(renderIcon(IconId::TableDiff, iconCol, 13, 1.55));
        }
    }

    bool drawBottomRule_ = true;
    bool hovered_ = false;
    QPushButton* analyzeBtn_ = nullptr;
    QPushButton* sqlBtn_ = nullptr;
    QPushButton* diffBtn_ = nullptr;
    std::function<void()> onAnalyze_;
};

// 40px 无缝左侧数据目录标题栏（D4：删除硬底横线，无缝融合进 bg_chrome 壳层，底缘仍严格锁死 y=91px）
class CatalogHeaderBar final : public QWidget {
public:
    explicit CatalogHeaderBar(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("catalogHeaderBar"));
        setFixedHeight(40);
        setAttribute(Qt::WA_Hover, true);
    }

    void setHoverCollapseButton(QPushButton* btn) {
        collapseBtn_ = btn;
        if (collapseBtn_) collapseBtn_->setVisible(false);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_chrome);
    }

    void enterEvent(QEnterEvent* e) override {
        if (collapseBtn_) collapseBtn_->setVisible(true);
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        if (collapseBtn_) collapseBtn_->setVisible(false);
        QWidget::leaveEvent(e);
    }

private:
    QPointer<QPushButton> collapseBtn_;
};

// 30px 精致侧栏目录委托（D3 #5：彻底清零 2.2px 左蓝条！改用中性抬升胶囊 + 钴蓝图标）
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
        painter->setRenderHint(QPainter::TextAntialiasing, true);
        const qreal dpr = painterDpr(*painter);

        const QRect fullRect(6, option.rect.top(), tree_->viewport()->width() - 12,
                             option.rect.height());

        if (kind == CatalogItemKind::Group) {
            const bool expanded = tree_->isExpanded(index);
            const QString title = index.data(Qt::DisplayRole).toString();
            const int cnt = index.data(kRoleCount).toInt();

            const QPixmap chev = renderIconPixmap(
                expanded ? IconId::ChevronDown : IconId::ChevronRight, p.text_muted, 10, 1.6, dpr);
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
            // Linear / Apple 抬升中性胶囊（ZERO 左侧 2.2px 蓝条！）
            const QRectF pr = snapStrokeRect(QRectF(pillRect), dpr, 1.0);
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->setBrush(p.bg_elevated);
            painter->drawRoundedRect(pr, 7.0, 7.0);
        } else if (isSheetDimmedActive) {
            const QRectF pr = snapStrokeRect(QRectF(pillRect), dpr, 1.0);
            painter->setPen(QPen(p.border_hairline, 1.0));
            painter->setBrush(isHover ? p.bg_hover : p.bg_subtle);
            painter->drawRoundedRect(pr, 7.0, 7.0);
        } else if (isHover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_hover);
            painter->drawRoundedRect(pillRect, 7, 7);
        }

        IconId iconId = IconId::Table;
        if (kind == CatalogItemKind::ExternalView) iconId = IconId::ExternalView;
        else if (kind == CatalogItemKind::Sheet) iconId = IconId::Sheet;
        else if (kind == CatalogItemKind::Hierarchy) iconId = IconId::Hierarchy;

        const QColor iconColor = isSelected ? p.accent
                                            : (isSheetDimmedActive ? p.text_muted : p.text_secondary);
        const QPixmap iconPm = renderIconPixmap(iconId, iconColor, 14, 1.55, dpr);
        const int iconX = pillRect.left() + 9;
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
            const QPixmap plusPm = renderIconPixmap(IconId::Plus, p.text_primary, 11, 1.8, dpr);
            painter->drawPixmap(pr.left() + 4, pr.top() + 4, plusPm);
            rightReserve = 30;
        } else {
            const QString meta = index.data(kRoleMeta).toString();
            if (!meta.isEmpty()) {
                QFont mf = tm.captionFont(12, false);
                painter->setFont(mf);
                QFontMetrics fm(mf);
                const int metaW = std::min(76, fm.horizontalAdvance(meta) + 8);
                painter->setPen(isSelected ? p.text_secondary : p.text_muted);
                painter->drawText(QRect(pillRect.right() - metaW - 6, pillRect.top(),
                                        metaW, pillRect.height()),
                                  Qt::AlignVCenter | Qt::AlignRight, meta);
                rightReserve = metaW + 10;
            }
        }

        const QString text = index.data(Qt::DisplayRole).toString();
        QFont tf = tm.uiFont(13, isSelected ? QFont::DemiBold : QFont::Normal);
        painter->setFont(tf);
        painter->setPen(isSelected ? p.text_primary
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

// 将活跃工作区包裹在 10px 同心圆角现代浮动 Folio 平面 AurryWorkspaceCard 内（D4：覆盖全 4 模式含欢迎页）：
// 46px 无缝顶栏 + 4px 顶边距 + 1px Rim = 51px，内含 40px 顶栏精准锁死 Datum H1 = 91px！
FolioSlot wrapInArchitecturalFolio(QWidget* child, QWidget* parent) {
    auto* outer = new QWidget(parent);
    outer->setObjectName(QStringLiteral("workspaceFolioOuter"));
    outer->setStyleSheet(QStringLiteral("QWidget#workspaceFolioOuter { background:transparent; }"));
    auto* outerLay = new QVBoxLayout(outer);
    outerLay->setContentsMargins(8, 4, 8, 4);
    outerLay->setSpacing(0);

    auto* card = new AurryWorkspaceCard(outer);
    card->setCornerRadius(10.0);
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

    // 统一右侧槽位：[0] PipelinePanel (304px) / [1] StepEditorDrawerHost / [2] LongTextDrawer / [3] HierarchyEditorPanel
    QStackedWidget* rightPaneStack = nullptr;
    StepEditorDrawerHost* stepDrawerHost = nullptr;
    LongTextDrawer* longTextDrawer = nullptr;
    HierarchyEditorPanel* hierarchyEditorPanel = nullptr;
    bool drawerOpen = false;
    bool longTextOpen = false;
    bool hierarchyEditorOpen = false;
    int drawerEditStepIndex = -1; // -1 = 新增步骤, >=0 = 编辑步骤下标
    StepKind drawerStepKind = StepKind::Filter;
    std::string drawerTargetSheetId;
    bool wasInspectorOpenBeforeDrawer = false;
    bool wasInspectorOpenBeforeLongText = false;
    bool wasInspectorOpenBeforeHierarchy = false;
    bool wasCatalogOpenBeforeDrawer = false;
    bool catalogAutoTuckedForDrawer = false;

    // 窗口内锚定非模态命令面板
    CommandPalette* commandPalette = nullptr;

    // 空间人体工学状态：
    // - 按模式记忆 Catalog 显隐（Analysis=true, SQL=true, TableDiff=false；Welcome 页 0 工作表时自动隐藏且不破坏 Analysis 偏好！）
    // - Focus Mode 默认 inspectorOpen = false，归还 +304px 网格横向阅读空间！
    std::array<bool, 3> catalogPrefPerMode{true, true, false};
    bool welcomeCatalogManualOpen = false;
    bool inspectorOpen = false;

    // 1. 46px 无缝顶栏（最左上角 Logo 绝对主权 + 中置 W/2 锁 + 右区极致纯净 ⌘K 搜索胶囊）
    QWidget* topBar = nullptr;
    QLabel* brandIcon = nullptr;
    QLabel* brandTitle = nullptr;
    QLabel* brandSlash = nullptr;
    WorkspacePillButton* workspacePillBtn = nullptr;
    QMenu* workspaceMenu = nullptr;

    AurrySegmentedControl* viewModeSeg = nullptr;

    QPushButton* cmdPaletteBtn = nullptr;
    QLabel* cmdSearchIcon = nullptr;

    // 2. 232px 无缝左目录（无硬底横线 + 导入/刷新/悬停微收起键 + 中性抬升胶囊）
    AurryHairlineSplitter* bodySplitter = nullptr;
    QWidget* catalogPanel = nullptr;
    CatalogHeaderBar* catalogHeaderBar = nullptr;
    QWidget* catalogFilterWrap = nullptr;
    QLineEdit* catalogFilterEdit = nullptr;
    QTreeWidget* catalogTree = nullptr;
    CatalogItemDelegate* catalogDelegate = nullptr;
    QPushButton* importCatBtn = nullptr;
    QPushButton* refreshCatBtn = nullptr;
    QPushButton* collapseCatBtn = nullptr;
    QPushButton* statusCatalogToggleBtn = nullptr;

    // 3. 中央主视图栈 (0=数据分析, 1=SQL 工作台, 2=表对比, 3=导入向导, 4=导出向导)
    QStackedWidget* mainStack = nullptr;
    FolioSlot welcomeFolio;
    FolioSlot analysisFolio;
    FolioSlot sqlFolio;
    FolioSlot diffFolio;
    FolioSlot importFolio;
    FolioSlot exportFolio;
    ImportWizard* importPage = nullptr;
    ExportDialog* exportPage = nullptr;
    int returnViewModeBeforeUtility = 0;

    // 3a. 数据分析内部栈 (0=10px 浮动欢迎画布, 1=活跃工作表页)
    QStackedWidget* analysisStack = nullptr;
    QWidget* welcomeCanvas = nullptr;
    QVBoxLayout* welcomeLayout = nullptr;
    QLabel* welcomeBrandMark = nullptr;
    QLabel* welcomeTitleLabel = nullptr;
    QLabel* welcomeSubLabel = nullptr;
    QFrame* welcomeLedgerHeaderRule = nullptr;
    QFrame* welcomeFooterRule = nullptr;

    PaperDropFolio* welcomeDropWell = nullptr;
    QLabel* welcomeDropIcon = nullptr;
    QLabel* welcomeDropHint = nullptr;
    QLabel* welcomeFormatsLabel = nullptr;
    QPushButton* welcomeImportBtn = nullptr;
    QPushButton* welcomeOpenWsBtn = nullptr;
    QPushButton* welcomeFolderBtn = nullptr;
    QPushButton* welcomeSqlBtn = nullptr;

    QLabel* welcomeTablesHeader = nullptr;
    QPushButton* welcomeQuickDiffBtn = nullptr;
    QScrollArea* welcomeLedgerScroll = nullptr;
    WelcomeLedgerFadeOverlay* welcomeLedgerFade = nullptr;
    QWidget* welcomeLedgerHost = nullptr;
    QVBoxLayout* welcomeLedgerLayout = nullptr;
    QLabel* welcomeFooterLegend = nullptr;

    // 3b. 活跃工作表页（统一 10px AurryWorkspaceCard 承载 sheetSplitter[centerInner | rightPaneStack]）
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

    // 4. 28px 无缝静默底栏（状态点悬停展示 duckdb_memory() Tooltip；零裸线程）
    QWidget* statusBarWidget = nullptr;
    QLabel* statusLiveDot = nullptr;
    QLabel* statusMetricsLabel = nullptr;
    QPushButton* cancelQueryBtn = nullptr;
    QLabel* statusContextLabel = nullptr;
    AurryToggleSwitch* thousandSepSwitch = nullptr;

    // 5. D6/D11 非模态步骤抽屉 LivePreviewController（UiChannelScope + __aurry_memo，0 裸线程）
    std::unique_ptr<UiChannelScope> livePreviewScope;
    QTimer* livePreviewTimer = nullptr;
    bool drawerPreviewSessionActive = false;
    bool drawerPreviewMatchesDraft = false;
    int64_t drawerBaseRows = -1;
    int drawerBaseCols = 0;
    QString drawerPreviewSql;
    std::optional<PrefixMemoPin> drawerMemoPin;
    std::string drawerMemoRelation;
    int drawerMemoStepIndex = -1;
    QString drawerMemoPrefixSql;

    // 6. D12 确定性 1.5px 顶缝真实进度轮询（仅查询活跃期运行，空闲 0 定时器唤醒）
    QTimer* progressPollTimer = nullptr;
    QElapsedTimer queryClock;
    int activeProgressMode = -1;

    ~Impl() {
        if (livePreviewTimer) livePreviewTimer->stop();
        if (progressPollTimer) progressPollTimer->stop();
        if (livePreviewScope) livePreviewScope->cancelAll();
        drawerMemoPin.reset();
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
        const int rawMode = mainStack ? mainStack->currentIndex() : 0;
        const int mode = std::clamp(rawMode, 0, 2);
        const bool onWelcome = (rawMode == 0) && isOnWelcomeView();

        StatusTone tone = StatusTone::Ready;
        QString leftText;
        QString rightCtx;
        bool running = false;

        if (rawMode == 3) {
            tone = StatusTone::Ready;
            leftText = QStringLiteral("导入数据向导 · 100% 本地离线引擎");
            rightCtx = currentWorkspaceDisplayName();
            running = false;
        } else if (rawMode == 4) {
            tone = StatusTone::Ready;
            leftText = QStringLiteral("导出结果向导 · 本地流式写出");
            rightCtx = currentWorkspaceDisplayName();
            running = false;
        } else if (onWelcome) {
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

    AurryWorkspaceCard* folioCardForMode(int mode) const {
        if (mode == 0) return isOnWelcomeView() ? welcomeFolio.card : analysisFolio.card;
        if (mode == 1) return sqlFolio.card;
        if (mode == 2) return diffFolio.card;
        return nullptr;
    }

    void startProgressTracking(int mode) {
        activeProgressMode = std::clamp(mode, 0, 2);
        queryClock.restart();
        if (progressPollTimer && !progressPollTimer->isActive()) {
            progressPollTimer->start(60);
        }
    }

    void stopProgressTracking(int mode) {
        if (AurryWorkspaceCard* card = folioCardForMode(mode)) {
            card->setLoadingProgress(-1.0);
            card->setLoadingShimmer(false);
        }
        if (activeProgressMode == mode || mode < 0) {
            activeProgressMode = -1;
            if (progressPollTimer) progressPollTimer->stop();
            for (AurryWorkspaceCard* c :
                 {welcomeFolio.card, analysisFolio.card, sqlFolio.card, diffFolio.card}) {
                if (c) {
                    c->setLoadingProgress(-1.0);
                    c->setLoadingShimmer(false);
                }
            }
        }
    }

    void pollActiveQueryProgress() {
        if (activeProgressMode < 0 || !progressPollTimer) return;
        const int curMode = mainStack ? std::clamp(mainStack->currentIndex(), 0, 2) : 0;
        if (!statusPerMode_[static_cast<size_t>(activeProgressMode)].running) {
            stopProgressTracking(activeProgressMode);
            return;
        }
        // D12: <120ms 绝对静默（0ms-feel）；>=120ms 才驱动顶缝 1.5px 确定性进展束
        if (queryClock.elapsed() < 120) return;

        AurryWorkspaceCard* card = folioCardForMode(activeProgressMode);
        double pct = -1.0;
        if (activeProgressMode == 0 && dataGrid) {
            if (auto* m = dataGrid->tableModel()) {
                const QueryProgressSnapshot snap = m->activeInitialHandle().progress();
                if (snap.percentage >= 0.0) {
                    pct = std::clamp(snap.percentage, 0.0, 100.0);
                }
            }
        }
        if (card) {
            if (pct >= 0.0) {
                card->setLoadingProgress(pct / 100.0);
            } else {
                card->setLoadingProgress(-1.0);
                card->setLoadingShimmer(true);
            }
        }
        if (activeProgressMode == curMode && statusMetricsLabel && pct >= 0.0) {
            statusMetricsLabel->setText(
                QStringLiteral("查询执行中 · %1%").arg(static_cast<int>(std::lround(pct))));
        }
    }

    QString formatSpillSuffixIfAny() const {
        if (!engine) return {};
        if (auto res = engine->engine_memory_stats(); res.has_value() && res->spill_bytes > 0) {
            const double spillMb = static_cast<double>(res->spill_bytes) / (1024.0 * 1024.0);
            return QStringLiteral(" · 溢写 %1 MB").arg(spillMb, 0, 'f', 1);
        }
        return {};
    }

    void updateWorkspacePill() {
        const QString name = currentWorkspaceDisplayName();
        if (workspacePillBtn) {
            const QFontMetrics fm(ThemeManager::instance().uiFont(13, QFont::Medium));
            const QString elided = fm.elidedText(name, Qt::ElideMiddle, 152);
            workspacePillBtn->setText(elided);
            workspacePillBtn->setDirtyIndicator(dirty);
            workspacePillBtn->setToolTip(
                QStringLiteral("%1%2 — 工程管理：保存 / 另存为 / 打开 .aurrydb")
                    .arg(name, dirty ? QStringLiteral("（未保存）") : QString()));
        }
        q->setWindowTitle(
            QStringLiteral("Aurry — %1%2").arg(name, dirty ? QStringLiteral(" •") : QString()));
        if (isOnWelcomeView()) {
            applyActiveModeStatus();
        }
    }

    void syncFolioLeftMargins() {
        const bool catVis = catalogPanel && !catalogPanel->isHidden();
        // D4 无缝壳层：目录展开时左侧贴 6px ChromeGutter 边距 0；目录隐藏时左右对称 8px；顶/底 4px 锁死 Datum H1=91px
        const int leftM = catVis ? 0 : 8;
        for (auto* lay : {welcomeFolio.outerLay, analysisFolio.outerLay, sqlFolio.outerLay,
                          diffFolio.outerLay, importFolio.outerLay, exportFolio.outerLay}) {
            if (lay) {
                lay->setContentsMargins(leftM, 4, 8, 4);
            }
        }
    }

    void syncInspectorRibbonState() {
        const bool open = inspectorOpen && !drawerOpen && !longTextOpen && !hierarchyEditorOpen &&
                          rightPaneStack && !rightPaneStack->isHidden() &&
                          rightPaneStack->currentIndex() == 0;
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
                if (hierarchyEditorOpen) {
                    wasInspectorOpenBeforeLongText = wasInspectorOpenBeforeHierarchy;
                    hierarchyEditorOpen = false;
                } else {
                    wasInspectorOpenBeforeLongText = inspectorOpen;
                }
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

    void closeHierarchyEditorImmediate(bool restoreInspector = true) {
        if (!hierarchyEditorOpen) return;
        hierarchyEditorOpen = false;
        if (!restoreInspector) return;
        if (wasInspectorOpenBeforeHierarchy) {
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

    void cancelUtilityWorkers() {
        if (importPage && importPage->isRunning()) {
            importPage->cancelAndWait();
        }
        if (exportPage && exportPage->isRunning()) {
            exportPage->cancelAndWait();
        }
    }

    void closeUtilityPageAndRestore() {
        cancelUtilityWorkers();
        if (!mainStack || mainStack->currentIndex() < 3) return;
        const int target = std::clamp(returnViewModeBeforeUtility, 0, 2);
        q->switchViewMode(target);
    }

    void openExportPage(const QString& sql, const QString& defaultName) {
        if (sql.trimmed().isEmpty()) {
            if (toastHost) {
                toastHost->info(QStringLiteral("当前没有可导出的数据结果。"));
            }
            return;
        }
        if (!exportPage || !mainStack) return;
        if (commandPalette && commandPalette->isOpen()) {
            commandPalette->closePalette();
        }
        if (mainStack->currentIndex() < 3) {
            returnViewModeBeforeUtility = mainStack->currentIndex();
        }
        cancelUtilityWorkers();
        exportPage->configureExport(sql, defaultName);
        mainStack->setCurrentIndex(4);
        applyCatalogVisibilityForMode(4);
        syncChromeForContext();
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
                if (statusCatalogToggleBtn) statusCatalogToggleBtn->setChecked(true);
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

    void resetLivePreviewSession(bool revertModel) {
        if (livePreviewTimer) livePreviewTimer->stop();
        if (livePreviewScope) livePreviewScope->cancelAll();
        drawerPreviewMatchesDraft = false;
        drawerPreviewSql.clear();
        drawerMemoRelation.clear();
        drawerMemoStepIndex = -1;
        drawerMemoPrefixSql.clear();
        if (drawerPreviewSessionActive) {
            drawerPreviewSessionActive = false;
            if (dataGrid) {
                dataGrid->setLivePreviewMode(false);
                if (revertModel) {
                    if (auto* m = dataGrid->tableModel(); m && m->isPreviewSessionActive()) {
                        m->revertPreview();
                    }
                    if (!lastQueryTelemetryText.isEmpty()) {
                        setModeStatus(0, StatusTone::Ready, lastQueryTelemetryText, false);
                    }
                }
            }
        }
        drawerMemoPin.reset();
        if (stepDrawerHost) {
            stepDrawerHost->setLivePreviewBadgeVisible(false);
        }
    }

    void beginLivePreviewForDrawer(const SheetDef* sheet, int editIdx) {
        resetLivePreviewSession(false);
        if (!sheet || !dataGrid || !engine || !compiler) return;

        drawerBaseRows = dataGrid->totalRowCount();
        drawerBaseCols = static_cast<int>(activeColumns.size());
        drawerPreviewSessionActive = true;
        drawerPreviewMatchesDraft = false;
        drawerPreviewSql.clear();

        if (auto* m = dataGrid->tableModel()) {
            m->beginPreviewSession();
        }
        dataGrid->setLivePreviewMode(true);
        if (stepDrawerHost) {
            stepDrawerHost->setLivePreviewBadgeVisible(true);
        }

        // D11：异步准备上游前缀 __aurry_memo（步骤 0..prevIdx），使后续调参实时预览直降 <3ms！
        const int prevIdx =
            (editIdx >= 0) ? (editIdx - 1) : (static_cast<int>(sheet->pipeline.steps.size()) - 1);
        if (prevIdx >= 0) {
            if (auto prefixComp = compiler->compile(sheet->pipeline, prevIdx);
                prefixComp.has_value() && !prefixComp->sql.empty()) {
                drawerMemoStepIndex = prevIdx;
                drawerMemoPrefixSql = studio::toQ(prefixComp->sql);
                if (auto cachedPin = engine->pin_prefix_memo(prefixComp->sql);
                    cachedPin.has_value()) {
                    drawerMemoRelation = cachedPin->relation();
                    drawerMemoPin = std::move(*cachedPin);
                } else if (livePreviewScope) {
                    const uint64_t gen = livePreviewScope->nextGen("memo");
                    const std::string expectedSheetId = sheet->id;
                    const int expectedMemoIdx = prevIdx;
                    (void)engine->submit_ensure_prefix_memo_pinned(
                        livePreviewScope->channel("memo"),
                        prefixComp->sql,
                        livePreviewScope->bind<Result<PrefixMemoPin>>(
                            "memo", gen,
                            [this, expectedSheetId, expectedMemoIdx](Result<PrefixMemoPin> res) {
                                if (!drawerOpen || drawerTargetSheetId != expectedSheetId ||
                                    drawerMemoStepIndex != expectedMemoIdx) {
                                    return;
                                }
                                if (res.has_value()) {
                                    drawerMemoRelation = res.value().relation();
                                    drawerMemoPin = std::move(res.value());
                                }
                            }));
                }
            }
        }
    }

    void triggerDebouncedLivePreview() {
        if (!drawerOpen || !drawerPreviewSessionActive || !stepDrawerHost || !stepDrawerHost->editor() ||
            !compiler || !dataGrid) {
            return;
        }
        auto* s = activeSheet();
        if (!s || s->id != drawerTargetSheetId) return;

        PipelineStep draftStep = stepDrawerHost->editor()->buildStep();
        // Join 未选右表或自定义 SQL 为空时跳过预览，防止无意义报错闪烁
        if (draftStep.kind == StepKind::JoinSetOp) {
            const auto& js = std::get<JoinSetOpSpec>(draftStep.spec);
            if (js.right_source.empty()) return;
            if (js.mode == JoinSetMode::Join && js.keys.empty()) return;
        } else if (draftStep.kind == StepKind::RawSql) {
            const auto& rs = std::get<RawSqlSpec>(draftStep.spec);
            if (studio::toQ(rs.sql).trimmed().isEmpty()) return;
        }

        PipelineDef draftPipe = s->pipeline;
        int targetIdx = drawerEditStepIndex;
        if (targetIdx >= 0 && static_cast<size_t>(targetIdx) < draftPipe.steps.size()) {
            draftStep.enabled = true;
            draftPipe.steps[static_cast<size_t>(targetIdx)] = std::move(draftStep);
        } else {
            draftStep.enabled = true;
            draftPipe.steps.push_back(std::move(draftStep));
            targetIdx = static_cast<int>(draftPipe.steps.size()) - 1;
        }

        Result<CompiledPipeline> compRes =
            (!drawerMemoRelation.empty() && drawerMemoStepIndex >= 0 &&
             drawerMemoStepIndex < targetIdx)
                ? compiler->compile_from_memo(draftPipe, drawerMemoStepIndex, drawerMemoRelation,
                                              targetIdx)
                : compiler->compile(draftPipe, targetIdx);

        if (!compRes.has_value()) {
            drawerPreviewMatchesDraft = false;
            if (stepDrawerHost) {
                stepDrawerHost->setLivePreviewStatusText(QStringLiteral("草稿语法待完善，应用前可继续编辑"));
            }
            return;
        }

        const QString previewSql = studio::toQ(compRes->sql);
        if (previewSql == drawerPreviewSql && drawerPreviewMatchesDraft) {
            return;
        }
        drawerPreviewSql = previewSql;
        drawerPreviewMatchesDraft = false;
        if (auto* m = dataGrid->tableModel()) {
            m->setPreviewQuery(previewSql, QStringLiteral("sheet_%1:preview").arg(studio::toQ(s->id)));
        }
    }

    void closeDrawerImmediate(bool revertPreview = true) {
        if (!drawerOpen) return;
        resetLivePreviewSession(revertPreview);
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
            closeDrawerImmediate(true);
            return;
        }

        PipelineStep built = stepDrawerHost->editor()->buildStep();
        const int editIdx = drawerEditStepIndex;
        const bool canCommitPreview = drawerPreviewSessionActive && drawerPreviewMatchesDraft &&
                                      dataGrid && dataGrid->tableModel() &&
                                      dataGrid->tableModel()->isPreviewSessionActive();
        if (canCommitPreview) {
            dataGrid->tableModel()->commitPreview();
        }
        closeDrawerImmediate(/*revertPreview=*/!canCommitPreview);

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

            auto editor = createStepEditorWidget(kind, existingPtr, ctx,
                                                 EditorLayoutMode::SideDrawer, stepDrawerHost);
            if (!editor) return;

            const int preferredW = std::clamp(editor->preferredDrawerWidth(), 432, 480);
            if (!drawerOpen) {
                if (longTextOpen) {
                    wasInspectorOpenBeforeDrawer = wasInspectorOpenBeforeLongText;
                    longTextOpen = false;
                } else if (hierarchyEditorOpen) {
                    wasInspectorOpenBeforeDrawer = wasInspectorOpenBeforeHierarchy;
                    hierarchyEditorOpen = false;
                } else {
                    wasInspectorOpenBeforeDrawer = inspectorOpen;
                }
                wasCatalogOpenBeforeDrawer = q->isCatalogVisible();
                catalogAutoTuckedForDrawer = false;
                if (q->width() <= kDrawerAutoTuckCatalogThreshold && wasCatalogOpenBeforeDrawer) {
                    catalogAutoTuckedForDrawer = true;
                    catalogPanel->setVisible(false);
                    if (statusCatalogToggleBtn) statusCatalogToggleBtn->setChecked(false);
                    syncFolioLeftMargins();
                }
            }

            drawerOpen = true;
            drawerEditStepIndex = editIdx;
            drawerStepKind = kind;
            drawerTargetSheetId = curSheet->id;

            StepEditorWidget* rawEditor = editor.get();
            stepDrawerHost->setEditor(std::move(editor));
            rightPaneStack->setCurrentIndex(1);
            rightPaneStack->setVisible(true);
            if (sheetSplitter) {
                const int totalW = std::max(640, sheetSplitter->width());
                const int minGridW = std::min(360, totalW / 2);
                const int maxDrawerW = std::max(320, totalW - minGridW);
                const int drawerW = std::clamp(preferredW, 320, maxDrawerW);
                sheetSplitter->setSizes({std::max(minGridW, totalW - drawerW), drawerW});
            }
            if (pipelineRibbon) {
                pipelineRibbon->setEditingStepIndex(editIdx);
            }
            syncInspectorRibbonState();
            if (chartWidget && chartWidget->isVisible()) {
                clampChartHeight();
            }

            // 接入 LivePreviewController：监听草稿变化 110ms 防抖实时预览，Esc 零查询瞬间回滚
            beginLivePreviewForDrawer(curSheet, editIdx);
            if (rawEditor && livePreviewTimer) {
                QObject::connect(rawEditor, &StepEditorWidget::draftChanged, q, [this]() {
                    if (drawerOpen && drawerPreviewSessionActive && livePreviewTimer) {
                        livePreviewTimer->start(110);
                    }
                });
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

        if (catalogDelegate) {
            catalogDelegate->setAnalysisModeActive(mode == 0);
        }
        syncInspectorRibbonState();

        // 状态栏千分位开关在 Welcome 页隐藏
        if (thousandSepSwitch) {
            thousandSepSwitch->setVisible(!onWelcome);
        }

        applyActiveModeStatus();
    }

    void applyCatalogVisibilityForMode(int mode) {
        bool wantVisible = false;
        if (mode == 3 || mode == 4) {
            // 全画布导入/导出向导隐藏左侧目录，释放全部水平编辑空间（不覆盖 catalogPrefPerMode）
            wantVisible = false;
        } else {
            const int m = std::clamp(mode, 0, 2);
            wantVisible = catalogPrefPerMode[static_cast<size_t>(m)];
            if (m == 0 && isOnWelcomeView()) {
                // Welcome (0 工作表) 自动隐藏左侧目录以展现 860px 瑞士专著，保留 catalogPrefPerMode[0] = true
                wantVisible = welcomeCatalogManualOpen;
            }
        }
        catalogPanel->setVisible(wantVisible);
        if (statusCatalogToggleBtn) statusCatalogToggleBtn->setChecked(wantVisible);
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
        if (welcomeLedgerFade) {
            QTimer::singleShot(0, welcomeLedgerFade, [fade = welcomeLedgerFade]() {
                if (fade) fade->syncGeometry();
            });
        }
    }

    void refreshThemeStyles() {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();

        QString qss = tm.buildStylesheet() + QLatin1Char('\n') + studio::buildStudioChromeQss();
        if (qApp) {
            qApp->setStyleSheet(qss);
        }
        q->setStyleSheet(studio::buildStudioChromeQss());

        // 46px 无缝顶栏图标与升级版单色几何 BrandMark
        brandIcon->setPixmap(renderBrandMark(24));
        brandTitle->setFont(tm.uiFont(14, QFont::DemiBold));
        brandTitle->setStyleSheet(
            QStringLiteral("color:%1; font-weight:600; font-size:14px; background:transparent;")
                .arg(p.text_primary.name()));
        brandSlash->setStyleSheet(
            QStringLiteral("color:%1; font-size:13px; background:transparent;")
                .arg(p.text_faint.name()));
        if (workspacePillBtn) workspacePillBtn->update();

        if (cmdSearchIcon) {
            cmdSearchIcon->setPixmap(renderIconPixmap(IconId::Search, p.text_muted, 13, 1.6));
        }

        // 左侧目录导入、刷新与悬停收起图标，以及底栏目录切换图标
        if (importCatBtn) {
            importCatBtn->setIcon(renderIcon(IconId::Plus, p.text_secondary, 13, 1.65));
        }
        refreshCatBtn->setIcon(renderIcon(IconId::Refresh, p.text_secondary, 13, 1.55));
        if (collapseCatBtn) {
            collapseCatBtn->setIcon(renderIcon(IconId::SidebarLeft, p.text_muted, 13, 1.55));
        }
        if (statusCatalogToggleBtn) {
            statusCatalogToggleBtn->setIcon(
                renderIcon(IconId::SidebarLeft, p.text_secondary, 13, 1.55));
        }
        if (catalogHeaderBar) catalogHeaderBar->update();

        // Welcome 10px 浮动工作室画布（Direction 2A 极净白瓷 + 单色玄墨小 CTA）
        if (welcomeBrandMark) {
            welcomeBrandMark->setPixmap(renderBrandMark(38));
        }
        if (welcomeTitleLabel) {
            welcomeTitleLabel->setFont(tm.displayFont(26));
            welcomeTitleLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:26px; font-weight:600; background:transparent;")
                    .arg(p.text_primary.name()));
        }
        if (welcomeSubLabel) {
            welcomeSubLabel->setFont(tm.uiFont(13, QFont::Normal));
            welcomeSubLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:13px; font-weight:400; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        for (QFrame* rule : {welcomeLedgerHeaderRule, welcomeFooterRule}) {
            if (rule) {
                rule->setStyleSheet(QStringLiteral("background:%1;").arg(p.border_hairline.name()));
            }
        }
        if (welcomeDropIcon) {
            welcomeDropIcon->setPixmap(renderIconPixmap(IconId::LocalImport, p.text_secondary, 18, 1.55));
            welcomeDropIcon->setStyleSheet(
                QStringLiteral("background:%1; border:1px solid %2; border-radius:19px;")
                    .arg(p.bg_elevated.name(), p.border_hairline.name()));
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
            welcomeImportBtn->setIcon(renderIcon(IconId::Plus, p.primary_fg, 13, 1.8));
            studio::polishWidget(welcomeImportBtn);
        }
        if (welcomeOpenWsBtn) {
            welcomeOpenWsBtn->setIcon(renderIcon(IconId::FolderOpen, p.text_secondary, 13, 1.55));
            studio::polishWidget(welcomeOpenWsBtn);
        }
        if (welcomeFolderBtn) {
            welcomeFolderBtn->setIcon(renderIcon(IconId::FolderOpen, p.text_secondary, 13, 1.55));
            studio::polishWidget(welcomeFolderBtn);
        }
        if (welcomeSqlBtn) {
            welcomeSqlBtn->setIcon(renderIcon(IconId::SqlTerminal, p.text_secondary, 13, 1.55));
            studio::polishWidget(welcomeSqlBtn);
        }
        if (welcomeTablesHeader) {
            welcomeTablesHeader->setFont(tm.captionFont(12, true));
            welcomeTablesHeader->setStyleSheet(
                QStringLiteral("color:%1; font-size:12px; font-weight:600; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeQuickDiffBtn) {
            welcomeQuickDiffBtn->setStyleSheet(
                QStringLiteral(
                    "QPushButton { background:transparent; color:%1; border:none; border-radius:6px; "
                    "padding:2px 8px; font-size:12px; font-weight:500; min-height:0px; }"
                    "QPushButton:hover { background:%2; color:%3; }")
                    .arg(p.text_secondary.name(), p.bg_hover.name(), p.text_primary.name()));
        }
        if (welcomeFooterLegend) {
            welcomeFooterLegend->setFont(tm.captionFont(12, false));
            welcomeFooterLegend->setStyleSheet(
                QStringLiteral("color:%1; font-size:12px; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeDropWell) welcomeDropWell->update();
        if (welcomeLedgerFade) welcomeLedgerFade->update();
        rebuildWelcomeLedger();

        // 28px 无缝静默底栏（12px CJK/等宽遥测 + 4 色语义状态点）
        statusMetricsLabel->setFont(tm.captionFont(12, false));
        statusMetricsLabel->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; background:transparent;")
                .arg(p.text_secondary.name()));
        if (statusContextLabel) {
            statusContextLabel->setFont(tm.monoFont(12.0, false));
            statusContextLabel->setStyleSheet(
                QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        }
        cancelQueryBtn->setIcon(renderIcon(IconId::Stop, p.semantic_removed, 10, 1.7));

        applyActiveModeStatus();
        syncInspectorRibbonState();
        catalogTree->viewport()->update();
    }

    void updateWelcomeResponsiveMargins() {
        if (!welcomeCanvas || !welcomeLayout) return;
        const int w = welcomeCanvas->width();
        const int h = welcomeCanvas->height();
        const int hMargin = (w > 0 && w < 976) ? 24 : 48;
        const int vTop = (h > 0 && h < 600) ? 18 : 28;
        const int vBottom = (h > 0 && h < 600) ? 16 : 24;
        const QMargins cur = welcomeLayout->contentsMargins();
        if (cur.left() != hMargin || cur.right() != hMargin || cur.top() != vTop ||
            cur.bottom() != vBottom) {
            welcomeLayout->setContentsMargins(hMargin, vTop, hMargin, vBottom);
        }
        if (welcomeLedgerScroll) {
            const int targetLedgerH =
                (h > 0 && h < 600) ? std::clamp(((h - 310) / 48) * 48 + 2, 146, 290) : 290;
            if (welcomeLedgerScroll->height() != targetLedgerH ||
                welcomeLedgerScroll->minimumHeight() != targetLedgerH) {
                welcomeLedgerScroll->setFixedHeight(targetLedgerH);
            }
        }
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
        if (!rightPaneStack || !hierarchyEditorPanel) return;
        if (mainStack && mainStack->currentIndex() != 0) {
            q->switchViewMode(0);
        }
        auto* sheet = activeSheet();
        if (!sheet) {
            if (!state.sheets.empty()) {
                q->activateSheet(studio::toQ(state.sheets.front().id));
                sheet = activeSheet();
            } else if (!relations.empty()) {
                q->createSheetFromRelation(studio::toQ(relations.front().name));
                sheet = activeSheet();
            }
        }
        if (!sheet) {
            if (toastHost) {
                toastHost->info(QStringLiteral("请先导入数据表并打开分析工作表后再配置维度层级。"));
            }
            return;
        }

        auto doOpen = [this]() {
            auto* curSheet = activeSheet();
            if (!curSheet || !rightPaneStack || !hierarchyEditorPanel) return;
            QString srcRel = studio::toQ(curSheet->pipeline.source_relation);
            std::vector<ColumnSchema> cols = activeColumns;
            if (engine && !srcRel.isEmpty()) {
                if (auto d = engine->describe_sql(
                        "SELECT * FROM " + quote_ident(studio::toStd(srcRel)) + " LIMIT 0");
                    d.has_value()) {
                    cols = std::move(d.value());
                }
            }
            if (!hierarchyEditorOpen) {
                if (longTextOpen) {
                    wasInspectorOpenBeforeHierarchy = wasInspectorOpenBeforeLongText;
                    longTextOpen = false;
                } else {
                    wasInspectorOpenBeforeHierarchy = inspectorOpen;
                }
            }
            hierarchyEditorOpen = true;
            hierarchyEditorPanel->configure(srcRel, cols, state.hierarchies);
            rightPaneStack->setCurrentIndex(3);
            rightPaneStack->setVisible(true);
            if (sheetSplitter) {
                const int totalW = std::max(640, sheetSplitter->width());
                const int minGridW = std::min(380, totalW / 2);
                const int paneW = std::clamp(420, 340, std::max(340, totalW - minGridW));
                sheetSplitter->setSizes({std::max(minGridW, totalW - paneW), paneW});
            }
            syncInspectorRibbonState();
        };

        if (drawerOpen) {
            guardDrawerTransition(nullptr, std::move(doOpen));
        } else {
            doOpen();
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
                openExportPage(QStringLiteral("SELECT * FROM %1")
                                   .arg(studio::toQ(quote_ident(studio::toStd(id)))),
                               id);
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
    // 1. 46px 无缝顶栏（D1 1C：最左上角 BrandMark 24 绝对主权 + 中置 W/2 锁 + 右区布局控件组）
    // =========================================================================
    d_->topBar = new QWidget(root);
    d_->topBar->setObjectName(QStringLiteral("studioTopBar"));
    d_->topBar->setFixedHeight(46);
    auto* topLay = new QHBoxLayout(d_->topBar);
    topLay->setContentsMargins(14, 0, 14, 0);
    topLay->setSpacing(8);

    // 左区 (Ignored, stretch=1)：100% 纯净最左上角品牌 + 文档面包屑（零侧栏图标抢位！）
    auto* topLeftZone = new QWidget(d_->topBar);
    topLeftZone->setObjectName(QStringLiteral("topBarLeftZone"));
    topLeftZone->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    topLeftZone->setFixedHeight(46);
    topLeftZone->setStyleSheet(QStringLiteral("QWidget#topBarLeftZone { background:transparent; }"));
    auto* leftLay = new QHBoxLayout(topLeftZone);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(0);

    d_->brandIcon = new QLabel(topLeftZone);
    d_->brandIcon->setFixedSize(24, 24);
    d_->brandIcon->setAlignment(Qt::AlignCenter);

    d_->brandTitle = new QLabel(QStringLiteral("Aurry"), topLeftZone);
    d_->brandSlash = new QLabel(QStringLiteral("/"), topLeftZone);

    d_->workspacePillBtn = new WorkspacePillButton(QStringLiteral("临时工作区"), topLeftZone);
    d_->workspacePillBtn->setMaximumWidth(196);
    d_->workspacePillBtn->setToolTip(QStringLiteral("工程管理：保存 / 另存为 / 打开 .aurrydb"));

    d_->workspaceMenu = new QMenu(d_->workspacePillBtn);
    auto* actSave = d_->workspaceMenu->addAction(QStringLiteral("保存工程\t⌘S"));
    auto* actSaveAs = d_->workspaceMenu->addAction(QStringLiteral("另存为…\t⌘⇧S"));
    d_->workspaceMenu->addSeparator();
    auto* actOpen = d_->workspaceMenu->addAction(QStringLiteral("打开工程…\t⌘O"));
    auto* actImport = d_->workspaceMenu->addAction(QStringLiteral("导入数据…\t⌘I"));
    connect(actSave, &QAction::triggered, this, [this]() { saveWorkspace(); });
    connect(actSaveAs, &QAction::triggered, this, [this]() { saveWorkspaceAs(); });
    connect(actOpen, &QAction::triggered, this, [this]() { d_->showOpenWorkspaceFileDialog(); });
    connect(actImport, &QAction::triggered, this, [this]() { openImportWizard(); });
    d_->workspacePillBtn->setMenu(d_->workspaceMenu);

    leftLay->addWidget(d_->brandIcon, 0, Qt::AlignVCenter);
    leftLay->addSpacing(8);
    leftLay->addWidget(d_->brandTitle, 0, Qt::AlignVCenter);
    leftLay->addSpacing(7);
    leftLay->addWidget(d_->brandSlash, 0, Qt::AlignVCenter);
    leftLay->addSpacing(4);
    leftLay->addWidget(d_->workspacePillBtn, 0, Qt::AlignVCenter);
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

    // 右区 (Ignored, stretch=1)：极致纯净，最右上角仅保留 [⌘K] 搜索胶囊，0px 零跳动
    auto* topRightZone = new QWidget(d_->topBar);
    topRightZone->setObjectName(QStringLiteral("topBarRightZone"));
    topRightZone->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    topRightZone->setFixedHeight(46);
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

    rightLay->addStretch(1);
    rightLay->addWidget(d_->cmdPaletteBtn, 0, Qt::AlignVCenter);

    topLay->addWidget(topLeftZone, 1);
    topLay->addWidget(d_->viewModeSeg, 0, Qt::AlignVCenter);
    topLay->addWidget(topRightZone, 1);
    rootLay->addWidget(d_->topBar);

    // =========================================================================
    // 2. 主内容区（232px 无缝极简左目录 + 6px ChromeGutter 磁性通道 + 中央 10px 浮动 Folio 视图栈）
    // =========================================================================
    d_->bodySplitter = new AurryHairlineSplitter(
        Qt::Horizontal, AurryHairlineSplitter::SeamStyle::ChromeGutter, root);

    d_->catalogPanel = new QWidget(d_->bodySplitter);
    d_->catalogPanel->setObjectName(QStringLiteral("catalogPanel"));
    d_->catalogPanel->setMinimumWidth(204);
    d_->catalogPanel->setMaximumWidth(310);
    auto* catLay = new QVBoxLayout(d_->catalogPanel);
    // 5px 顶内边距对齐 46+4+1=51px Folio 内缘，40px 目录头底缘锁死 y=91px（Datum H1！）
    catLay->setContentsMargins(0, 5, 0, 4);
    catLay->setSpacing(0);

    // 目录标题头 (40px 无硬底线，右上角悬停显现轻量收起键)
    d_->catalogHeaderBar = new CatalogHeaderBar(d_->catalogPanel);
    auto* catHdr = new QHBoxLayout(d_->catalogHeaderBar);
    catHdr->setContentsMargins(14, 0, 6, 0);
    catHdr->setSpacing(2);
    auto* catTitle = new QLabel(QStringLiteral("数据目录"), d_->catalogHeaderBar);
    catTitle->setFont(tm.captionFont(12, true));
    catTitle->setProperty("secondary", true);

    d_->importCatBtn = new QPushButton(d_->catalogHeaderBar);
    d_->importCatBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->importCatBtn->setFixedSize(24, 24);
    d_->importCatBtn->setIconSize(QSize(13, 13));
    d_->importCatBtn->setCursor(Qt::PointingHandCursor);
    d_->importCatBtn->setToolTip(QStringLiteral("导入本地数据文件或文件夹 (⌘I)"));

    d_->refreshCatBtn = new QPushButton(d_->catalogHeaderBar);
    d_->refreshCatBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->refreshCatBtn->setFixedSize(24, 24);
    d_->refreshCatBtn->setIconSize(QSize(13, 13));
    d_->refreshCatBtn->setToolTip(QStringLiteral("刷新数据目录"));

    d_->collapseCatBtn = new QPushButton(d_->catalogHeaderBar);
    d_->collapseCatBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->collapseCatBtn->setFixedSize(24, 24);
    d_->collapseCatBtn->setIconSize(QSize(13, 13));
    d_->collapseCatBtn->setToolTip(QStringLiteral("收起数据目录 (⌘B)"));
    d_->catalogHeaderBar->setHoverCollapseButton(d_->collapseCatBtn);

    catHdr->addWidget(catTitle);
    catHdr->addStretch(1);
    catHdr->addWidget(d_->importCatBtn);
    catHdr->addWidget(d_->refreshCatBtn);
    catHdr->addWidget(d_->collapseCatBtn);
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
    // 0.0 现代浮动工作室欢迎页（D4：包裹于 10px 同心浮动 Folio，零巨型蓝砖、零重复蓝链、整数 6 行+底部淡出零腰斩）
    // =========================================================================
    d_->welcomeCanvas = new QWidget();
    d_->welcomeCanvas->setObjectName(QStringLiteral("welcomeCanvas"));
    auto* wLay = new QVBoxLayout(d_->welcomeCanvas);
    d_->welcomeLayout = wLay;
    wLay->setContentsMargins(48, 28, 48, 24);
    wLay->addStretch(2);

    class WelcomeResizeFilter final : public QObject {
    public:
        explicit WelcomeResizeFilter(std::function<void()> onResize, QObject* parent = nullptr)
            : QObject(parent), onResize_(std::move(onResize)) {}

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override {
            if (event && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
                if (onResize_) onResize_();
            }
            return QObject::eventFilter(watched, event);
        }

    private:
        std::function<void()> onResize_;
    };
    d_->welcomeCanvas->installEventFilter(new WelcomeResizeFilter(
        [this]() { d_->updateWelcomeResponsiveMargins(); }, d_->welcomeCanvas));

    auto* monograph = new QWidget(d_->welcomeCanvas);
    monograph->setObjectName(QStringLiteral("welcomeMonograph"));
    monograph->setMaximumWidth(880);
    monograph->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    monograph->setStyleSheet(QStringLiteral("QWidget#welcomeMonograph { background:transparent; }"));
    auto* monoCol = new QVBoxLayout(monograph);
    monoCol->setContentsMargins(0, 0, 0, 0);
    monoCol->setSpacing(0);

    // 1) 现代精工页眉：38px BrandMark + Aurry + 副标题 | 右侧紧凑玄墨主 CTA + 打开工程
    auto* mastheadRow = new QHBoxLayout();
    mastheadRow->setContentsMargins(0, 0, 0, 0);
    mastheadRow->setSpacing(14);

    d_->welcomeBrandMark = new QLabel(monograph);
    d_->welcomeBrandMark->setFixedSize(38, 38);
    d_->welcomeBrandMark->setAlignment(Qt::AlignCenter);

    auto* mastheadText = new QVBoxLayout();
    mastheadText->setContentsMargins(0, 0, 0, 0);
    mastheadText->setSpacing(3);

    d_->welcomeTitleLabel = new QLabel(QStringLiteral("Aurry"), monograph);
    d_->welcomeTitleLabel->setFont(tm.displayFont(26));
    d_->welcomeTitleLabel->setMinimumHeight(32);

    d_->welcomeSubLabel = new QLabel(QStringLiteral("本地离线关系数据工作室 · DuckDB 2.0"), monograph);
    d_->welcomeSubLabel->setFont(tm.uiFont(13, QFont::Normal));

    mastheadText->addWidget(d_->welcomeTitleLabel);
    mastheadText->addWidget(d_->welcomeSubLabel);

    d_->welcomeOpenWsBtn = new QPushButton(QStringLiteral("打开工程  ⌘O"), monograph);
    d_->welcomeOpenWsBtn->setFixedHeight(32);
    d_->welcomeOpenWsBtn->setFont(tm.uiFont(13, QFont::Medium));
    d_->welcomeOpenWsBtn->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(d_->welcomeOpenWsBtn, "outline");
    d_->welcomeOpenWsBtn->setCursor(Qt::PointingHandCursor);

    d_->welcomeImportBtn = new QPushButton(QStringLiteral("导入本地数据  ⌘I"), monograph);
    d_->welcomeImportBtn->setFixedHeight(32);
    d_->welcomeImportBtn->setFont(tm.uiFont(13, QFont::DemiBold));
    d_->welcomeImportBtn->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(d_->welcomeImportBtn, "primary");
    d_->welcomeImportBtn->setCursor(Qt::PointingHandCursor);

    mastheadRow->addWidget(d_->welcomeBrandMark, 0, Qt::AlignVCenter);
    mastheadRow->addLayout(mastheadText, 1);
    mastheadRow->addWidget(d_->welcomeOpenWsBtn, 0, Qt::AlignVCenter);
    mastheadRow->addSpacing(4);
    mastheadRow->addWidget(d_->welcomeImportBtn, 0, Qt::AlignVCenter);
    monoCol->addLayout(mastheadRow);
    monoCol->addSpacing(20);

    // 2) 全宽 108px 静默现代水平拖放区（仅拖拽悬停显虚线，右侧内置轻量快捷入口）
    d_->welcomeDropWell = new PaperDropFolio([this]() { openImportWizard(); }, monograph);
    auto* dzLay = new QHBoxLayout(d_->welcomeDropWell);
    dzLay->setContentsMargins(22, 18, 20, 18);
    dzLay->setSpacing(16);

    d_->welcomeDropIcon = new QLabel(d_->welcomeDropWell);
    d_->welcomeDropIcon->setFixedSize(38, 38);
    d_->welcomeDropIcon->setAlignment(Qt::AlignCenter);

    auto* dzTextCol = new QVBoxLayout();
    dzTextCol->setContentsMargins(0, 0, 0, 0);
    dzTextCol->setSpacing(4);

    d_->welcomeDropHint = new QLabel(QStringLiteral("拖放数据文件或文件夹至此，立即离线探索"), d_->welcomeDropWell);
    d_->welcomeFormatsLabel = new QLabel(
        QStringLiteral("支持 CSV · Excel · Parquet · JSON · SQLite · DuckDB  ·  或按 ⌘V 粘贴剪贴板表格"),
        d_->welcomeDropWell);
    d_->welcomeFormatsLabel->setWordWrap(true);
    dzTextCol->addStretch(1);
    dzTextCol->addWidget(d_->welcomeDropHint);
    dzTextCol->addWidget(d_->welcomeFormatsLabel);
    dzTextCol->addStretch(1);

    d_->welcomeFolderBtn = new QPushButton(QStringLiteral("合并文件夹"), d_->welcomeDropWell);
    d_->welcomeFolderBtn->setFixedHeight(28);
    d_->welcomeFolderBtn->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(d_->welcomeFolderBtn, "outline");
    d_->welcomeFolderBtn->setCursor(Qt::PointingHandCursor);

    d_->welcomeSqlBtn = new QPushButton(QStringLiteral("SQL 工作台"), d_->welcomeDropWell);
    d_->welcomeSqlBtn->setFixedHeight(28);
    d_->welcomeSqlBtn->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(d_->welcomeSqlBtn, "ghost");
    d_->welcomeSqlBtn->setCursor(Qt::PointingHandCursor);

    dzLay->addWidget(d_->welcomeDropIcon, 0, Qt::AlignVCenter);
    dzLay->addLayout(dzTextCol, 1);
    dzLay->addWidget(d_->welcomeFolderBtn, 0, Qt::AlignVCenter);
    dzLay->addWidget(d_->welcomeSqlBtn, 0, Qt::AlignVCenter);

    monoCol->addWidget(d_->welcomeDropWell);
    monoCol->addSpacing(24);

    // 3) 整行无腰斩工作区数据表名录（6 × 48px = 288px 整数视口 + 底部 22px 纸面淡出遮罩）
    auto* ledgerHdrRow = new QHBoxLayout();
    ledgerHdrRow->setContentsMargins(2, 0, 2, 8);
    ledgerHdrRow->setSpacing(8);

    d_->welcomeTablesHeader = new QLabel(QStringLiteral("工作区数据表 · 0"), monograph);
    d_->welcomeQuickDiffBtn = new QPushButton(QStringLiteral("表对比 →"), monograph);
    d_->welcomeQuickDiffBtn->setCursor(Qt::PointingHandCursor);
    d_->welcomeQuickDiffBtn->setVisible(false);
    connect(d_->welcomeQuickDiffBtn, &QPushButton::clicked, this, [this]() { switchViewMode(2); });

    ledgerHdrRow->addWidget(d_->welcomeTablesHeader);
    ledgerHdrRow->addStretch(1);
    ledgerHdrRow->addWidget(d_->welcomeQuickDiffBtn);
    monoCol->addLayout(ledgerHdrRow);

    d_->welcomeLedgerHeaderRule = new QFrame(monograph);
    d_->welcomeLedgerHeaderRule->setFixedHeight(1);
    monoCol->addWidget(d_->welcomeLedgerHeaderRule);

    d_->welcomeLedgerScroll = new QScrollArea(monograph);
    d_->welcomeLedgerScroll->setWidgetResizable(true);
    d_->welcomeLedgerScroll->setFrameShape(QFrame::NoFrame);
    d_->welcomeLedgerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 严格 6 行整数高度 (6 * 48 = 288px) + 顶部 2px 余量，配合底部 22px 渐隐遮罩杜绝腰斩！
    d_->welcomeLedgerScroll->setFixedHeight(290);
    d_->welcomeLedgerScroll->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; border:none; }"));

    d_->welcomeLedgerHost = new QWidget(d_->welcomeLedgerScroll);
    d_->welcomeLedgerHost->setObjectName(QStringLiteral("welcomeLedgerHost"));
    d_->welcomeLedgerHost->setStyleSheet(
        QStringLiteral("QWidget#welcomeLedgerHost { background:transparent; }"));
    d_->welcomeLedgerLayout = new QVBoxLayout(d_->welcomeLedgerHost);
    d_->welcomeLedgerLayout->setContentsMargins(0, 2, 0, 8);
    d_->welcomeLedgerLayout->setSpacing(0);
    d_->welcomeLedgerLayout->addStretch(1);
    d_->welcomeLedgerScroll->setWidget(d_->welcomeLedgerHost);
    d_->welcomeLedgerFade = new WelcomeLedgerFadeOverlay(d_->welcomeLedgerScroll);
    monoCol->addWidget(d_->welcomeLedgerScroll);
    monoCol->addSpacing(20);

    // 4) 静默纯排版页脚（零重复引擎状态）
    d_->welcomeFooterRule = new QFrame(monograph);
    d_->welcomeFooterRule->setFixedHeight(1);
    monoCol->addWidget(d_->welcomeFooterRule);
    monoCol->addSpacing(12);

    auto* footerRow = new QHBoxLayout();
    footerRow->setContentsMargins(2, 0, 2, 0);
    footerRow->setSpacing(12);

    d_->welcomeFooterLegend = new QLabel(
        QStringLiteral("⌘K 命令面板  ·  ⌘I 导入数据  ·  ⌘V 粘贴建表  ·  ⌘E 导出"), monograph);

    footerRow->addWidget(d_->welcomeFooterLegend);
    footerRow->addStretch(1);
    monoCol->addLayout(footerRow);

    auto* monoRow = new QHBoxLayout();
    monoRow->setContentsMargins(0, 0, 0, 0);
    monoRow->setSpacing(0);
    monoRow->addStretch(0);
    monoRow->addWidget(monograph, 1);
    monoRow->addStretch(0);
    wLay->addLayout(monoRow);
    wLay->addStretch(3);

    d_->welcomeFolio = wrapInArchitecturalFolio(d_->welcomeCanvas, d_->analysisStack);
    d_->analysisStack->addWidget(d_->welcomeFolio.outer);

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

    // 右侧统一槽位：[0] 304px 三标签检查器，[1] 响应式非模态步骤编辑抽屉，[2] 340px 长文本/JSON 查看器，[3] 维度层级编辑器
    d_->rightPaneStack = new QStackedWidget(d_->sheetSplitter);
    d_->rightPaneStack->setObjectName(QStringLiteral("rightPaneStack"));

    d_->pipelinePanel = new PipelinePanel(d_->rightPaneStack);
    d_->stepDrawerHost = new StepEditorDrawerHost(d_->rightPaneStack);
    d_->stepDrawerHost->setCallbacks(
        [this]() { d_->applyActiveDrawerStep(); },
        [this]() { closeStepEditorDrawer(false); });

    d_->longTextDrawer = new LongTextDrawer(d_->rightPaneStack);
    d_->longTextDrawer->setShowLeftBorder(false);
    d_->longTextDrawer->setCompactHeaderHeight(40); // 锁死 Datum H1 = 90.5px

    d_->hierarchyEditorPanel = new HierarchyEditorPanel(d_->rightPaneStack);

    d_->rightPaneStack->addWidget(d_->pipelinePanel);
    d_->rightPaneStack->addWidget(d_->stepDrawerHost);
    d_->rightPaneStack->addWidget(d_->longTextDrawer);
    d_->rightPaneStack->addWidget(d_->hierarchyEditorPanel);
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

    // --- 视图 3: 全画布数据导入向导（统一 6px AurryWorkspaceCard，零模态阻塞） ---
    d_->importPage = new ImportWizard(ingest, engine);
    d_->importFolio = wrapInArchitecturalFolio(d_->importPage, d_->mainStack);
    d_->mainStack->addWidget(d_->importFolio.outer);

    // --- 视图 4: 全画布数据导出向导（统一 6px AurryWorkspaceCard，统一承接全应用 4 个导出入口） ---
    d_->exportPage = new ExportDialog(ingest);
    d_->exportFolio = wrapInArchitecturalFolio(d_->exportPage, d_->mainStack);
    d_->mainStack->addWidget(d_->exportFolio.outer);

    // 窗口内锚定非模态命令面板（锚定右上角 ⌘K 胶囊下方）
    d_->commandPalette = new CommandPalette(this);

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

    d_->statusCatalogToggleBtn = new QPushButton(d_->statusBarWidget);
    d_->statusCatalogToggleBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->statusCatalogToggleBtn->setCheckable(true);
    d_->statusCatalogToggleBtn->setChecked(false); // Welcome 自动隐藏目录
    d_->statusCatalogToggleBtn->setFixedSize(20, 20);
    d_->statusCatalogToggleBtn->setIconSize(QSize(13, 13));
    d_->statusCatalogToggleBtn->setCursor(Qt::PointingHandCursor);
    d_->statusCatalogToggleBtn->setToolTip(QStringLiteral("展开 / 收起左侧数据目录 (⌘B)"));

    d_->statusLiveDot = new QLabel(d_->statusBarWidget);
    d_->statusLiveDot->setObjectName(QStringLiteral("statusLiveDot"));
    d_->statusLiveDot->setFixedSize(6, 6);

    d_->statusMetricsLabel = new QLabel(QStringLiteral("DuckDB 2.0 本地引擎 · 就绪"),
                                        d_->statusBarWidget);
    d_->statusMetricsLabel->setObjectName(QStringLiteral("statusMetricsLabel"));
    d_->statusMetricsLabel->setFont(tm.captionFont(12, false));

    // D12: 仅悬停状态圆点/遥测文字时实时展示 duckdb_memory() 内存占用，常态底栏保持绝对清净
    auto* memTooltipFilter = new StatusTelemetryTooltipFilter(engine, d_->statusBarWidget);
    d_->statusLiveDot->installEventFilter(memTooltipFilter);
    d_->statusMetricsLabel->installEventFilter(memTooltipFilter);

    // 初始化 LivePreviewController 作用域与防抖定时器 + D12 进度轮询定时器（空闲 0 唤醒）
    d_->livePreviewScope = std::make_unique<UiChannelScope>(this, engine, "main_live_preview");
    d_->livePreviewTimer = new QTimer(this);
    d_->livePreviewTimer->setSingleShot(true);
    connect(d_->livePreviewTimer, &QTimer::timeout, this,
            [this]() { d_->triggerDebouncedLivePreview(); });

    d_->progressPollTimer = new QTimer(this);
    d_->progressPollTimer->setSingleShot(false);
    connect(d_->progressPollTimer, &QTimer::timeout, this,
            [this]() { d_->pollActiveQueryProgress(); });

    d_->cancelQueryBtn = new QPushButton(QStringLiteral("停止 (Esc)"), d_->statusBarWidget);
    d_->cancelQueryBtn->setIconSize(QSize(10, 10));
    studio::applyButtonVariant(d_->cancelQueryBtn, "danger");
    d_->cancelQueryBtn->setFixedHeight(20);
    d_->cancelQueryBtn->setVisible(false);

    d_->statusContextLabel = new QLabel(d_->statusBarWidget);
    d_->statusContextLabel->setObjectName(QStringLiteral("statusContextLabel"));
    d_->statusContextLabel->setFont(tm.monoFont(12.0, false));
    d_->statusContextLabel->setVisible(false);

    d_->thousandSepSwitch = new AurryToggleSwitch(QStringLiteral("千分位"), d_->statusBarWidget);
    d_->thousandSepSwitch->setCompact(true);
    d_->thousandSepSwitch->setChecked(true, false);
    d_->thousandSepSwitch->setVisible(false); // 欢迎专著页隐藏

    stLay->addWidget(d_->statusCatalogToggleBtn);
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
        } else if (mode == 3) {
            target = d_->importFolio.card;
        } else if (mode == 4) {
            target = d_->exportFolio.card;
        }
        if (!target || !target->isVisible() || target->width() <= 0) {
            return rect();
        }
        return QRect(target->mapTo(this, QPoint(0, 0)), target->size());
    });

    // =========================================================================
    // 4. 全部信号与零延迟联动连接
    // =========================================================================
    connect(d_->statusCatalogToggleBtn, &QPushButton::clicked, this, [this](bool on) {
        setCatalogVisible(on);
    });
    connect(d_->viewModeSeg, &AurrySegmentedControl::currentIndexChanged, this,
            &MainWindow::switchViewMode);
    connect(d_->viewModeSeg, &AurrySegmentedControl::segmentClicked, this, [this](int idx) {
        if (d_->mainStack && d_->mainStack->currentIndex() >= 3) {
            switchViewMode(idx);
        }
    });
    connect(d_->cmdPaletteBtn, &QPushButton::clicked, this, &MainWindow::openCommandPalette);

    // 非模态全画布导入/导出页与右侧维度层级面板信号连接
    connect(d_->importPage, &ImportWizard::importSucceeded, this, [this](const ImportResult& res) {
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
        if (res.created_relations.size() > 1 && res.rejected_row_count > 0) {
            d_->showTransientStatus(
                QStringLiteral("已批量导入 %1 张数据表，%2 行异常数据已写入拒收表 %3")
                    .arg(res.created_relations.size())
                    .arg(res.rejected_row_count)
                    .arg(studio::toQ(res.rejects_table_name)));
        } else if (res.created_relations.size() > 1) {
            d_->showTransientStatus(
                QStringLiteral("已批量导入 %1 张数据表").arg(res.created_relations.size()));
        } else if (res.rejected_row_count > 0) {
            d_->showTransientStatus(
                QStringLiteral("导入完成，已将 %1 行异常数据写入拒收表 %2")
                    .arg(res.rejected_row_count)
                    .arg(studio::toQ(res.rejects_table_name)));
        }
    });
    connect(d_->importPage, &ImportWizard::closeRequested, this,
            [this]() { d_->closeUtilityPageAndRestore(); });
    connect(d_->exportPage, &ExportDialog::closeRequested, this,
            [this]() { d_->closeUtilityPageAndRestore(); });
    connect(d_->sqlWorkbench, &SqlWorkbench::exportRequested, this,
            [this](const QString& sql, const QString& defaultName) {
                d_->openExportPage(sql, defaultName);
            });
    connect(d_->tableDiffView, &TableDiffView::exportRequested, this,
            [this](const QString& sql, const QString& defaultName) {
                d_->openExportPage(sql, defaultName);
            });
    connect(d_->hierarchyEditorPanel, &HierarchyEditorPanel::hierarchiesApplied, this,
            [this](const std::vector<DimensionHierarchy>& hierarchies) {
                d_->state.hierarchies = hierarchies;
                d_->markDirty();
                d_->rebuildCatalogTree();
                if (d_->activeSheet()) d_->executeActiveSheet();
                d_->closeHierarchyEditorImmediate(true);
            });
    connect(d_->hierarchyEditorPanel, &HierarchyEditorPanel::cancelled, this,
            [this]() { d_->closeHierarchyEditorImmediate(true); });
    connect(d_->thousandSepSwitch, &AurryToggleSwitch::toggled, this,
            &MainWindow::setThousandSeparatorEnabled);

    connect(d_->welcomeImportBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->welcomeOpenWsBtn, &QPushButton::clicked, this,
            [this]() { d_->showOpenWorkspaceFileDialog(); });
    connect(d_->welcomeFolderBtn, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择要批量合并的文件夹"), QDir::homePath());
        if (!dir.isEmpty()) openImportWizard(dir);
    });
    connect(d_->welcomeSqlBtn, &QPushButton::clicked, this, [this]() { switchViewMode(1); });

    connect(d_->importCatBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->refreshCatBtn, &QPushButton::clicked, this, &MainWindow::refreshCatalog);
    connect(d_->collapseCatBtn, &QPushButton::clicked, this,
            [this]() { setCatalogVisible(false); });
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

    // DataGridView 全部信号（单一归属 2 阶段流式画像 + D12 确定性进度 + LivePreview 实时增减读数）
    connect(d_->dataGrid, &DataGridView::queryStarted, this, [this]() {
        d_->setModeStatus(0, Impl::StatusTone::Running, QStringLiteral("查询执行中…"), true);
        d_->startProgressTracking(0);
    });
    connect(d_->dataGrid, &DataGridView::queryFinished, this,
            [this](int64_t totalRows, int colCount, double elapsedMs) {
                d_->stopProgressTracking(0);
                // 若正在非模态抽屉实时预览，仅更新抽屉精确行/列增减读数（240 → 184 行），不污染已提交列清单与底栏态
                if (d_->drawerOpen && d_->drawerPreviewSessionActive && d_->stepDrawerHost) {
                    d_->drawerPreviewMatchesDraft = !d_->drawerPreviewSql.isEmpty();
                    QString deltaText;
                    if (d_->drawerBaseRows >= 0 && totalRows >= 0 &&
                        d_->drawerBaseRows != totalRows) {
                        const double pct =
                            d_->drawerBaseRows > 0
                                ? (static_cast<double>(totalRows - d_->drawerBaseRows) * 100.0 /
                                   static_cast<double>(d_->drawerBaseRows))
                                : 0.0;
                        deltaText =
                            QStringLiteral("实时预览 · %1 → %2 行 (%3%4%) · %5 ms")
                                .arg(studio::formatGroupedInt(d_->drawerBaseRows,
                                                              d_->state.thousand_sep_enabled),
                                     studio::formatGroupedInt(totalRows,
                                                              d_->state.thousand_sep_enabled),
                                     pct >= 0.0 ? QStringLiteral("+") : QString(),
                                     QString::number(pct, 'f', 1),
                                     QString::number(elapsedMs, 'f', 1));
                    } else if (d_->drawerBaseCols > 0 && colCount > 0 &&
                               d_->drawerBaseCols != colCount) {
                        deltaText = QStringLiteral("实时预览 · %1 → %2 列 · %3 ms")
                                        .arg(d_->drawerBaseCols)
                                        .arg(colCount)
                                        .arg(elapsedMs, 0, 'f', 1);
                    } else if (totalRows >= 0) {
                        deltaText =
                            QStringLiteral("实时预览 · %1 行 · %2 列 · %3 ms")
                                .arg(studio::formatGroupedInt(totalRows,
                                                              d_->state.thousand_sep_enabled))
                                .arg(colCount)
                                .arg(elapsedMs, 0, 'f', 1);
                    }
                    if (!deltaText.isEmpty()) {
                        d_->stepDrawerHost->setLivePreviewStatusText(deltaText);
                        d_->setModeStatus(0, Impl::StatusTone::Ready, deltaText, false);
                    }
                    return;
                }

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
                const QString spillSuffix = d_->formatSpillSuffixIfAny();

                if (isTimeTravel) {
                    const QString stepDesc =
                        (cutoff < 0) ? QStringLiteral("原始表")
                                     : QStringLiteral("第 %1 步").arg(cutoff + 1);
                    d_->lastQueryTelemetryText =
                        QStringLiteral("时间旅行预览 · %1 · %2 · %3 列 · %4 ms%5")
                            .arg(stepDesc, rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1)
                            .arg(spillSuffix);
                } else if (d_->inDrillThrough) {
                    d_->lastQueryTelemetryText =
                        QStringLiteral("明细穿透 · %1 · %2 列 · %3 ms%4")
                            .arg(rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1)
                            .arg(spillSuffix);
                } else {
                    d_->lastQueryTelemetryText =
                        QStringLiteral("%1 · %2 列 · %3 ms%4")
                            .arg(rowTxt)
                            .arg(colCount)
                            .arg(elapsedMs, 0, 'f', 1)
                            .arg(spillSuffix);
                }
                d_->setModeStatus(0, tone, d_->lastQueryTelemetryText, false);

                d_->activeColumns = d_->dataGrid->columns();
                d_->pipelinePanel->setAvailableColumns(d_->activeColumns);
                // D2-a (P0)：在 queryFinished 同步列头排序指示，保证二次点击列头稳定翻转 ASC → DESC
                d_->syncGridSortIndicator(s, cutoff);
                // D9：彻底删除 MainWindow::profileWorker，由 DataGridView 独占 2 阶段流式画像，零重复风暴！
                // D2-b (P0)：唯一单次原子图表刷新（抽屉草稿预览期间跳过重复图表刷新）
                if (s && s->view_state.show_chart && !d_->drawerPreviewSessionActive) {
                    d_->chartWidget->setSourceAndSpec(
                        d_->activeCompiledSql, d_->activeColumns, s->view_state.chart);
                }
            });
    connect(d_->dataGrid, &DataGridView::queryFailed, this, [this](const QString& err) {
        d_->stopProgressTracking(0);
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
                    AggSpec cnt;
                    cnt.func = AggFunc::CountAll;
                    cnt.alias = "记录数";
                    spec.aggregations.push_back(std::move(cnt));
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
            [this](int /*rowIndex*/, int colIndex,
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

                const std::vector<ColumnSchema> emptyCols;
                const auto& gridCols =
                    (d_->dataGrid && d_->dataGrid->tableModel())
                        ? d_->dataGrid->tableModel()->columns()
                        : emptyCols;
                for (const auto& cs : gridCols) {
                    if (!cs.name.empty()) {
                        req.column_types[cs.name] = cs.category;
                    }
                }

                QStringList summaryParts;
                if (aggSpec.mode == AggregateMode::GroupBy) {
                    for (const auto& [col, val] : rowValues) {
                        if (col == "_rollup_level") {
                            req.group_filters.emplace_back(col, val);
                        }
                    }
                    const auto groupCols = pipeline::effective_grouping_columns(aggSpec);
                    for (const auto& grpCol : groupCols) {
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
                } else if (aggSpec.mode == AggregateMode::Pivot) {
                    for (const auto& rk : aggSpec.pivot.row_keys) {
                        for (const auto& [col, val] : rowValues) {
                            if (col == rk) {
                                req.group_filters.emplace_back(col, val);
                                summaryParts << QStringLiteral("%1 = %2")
                                                    .arg(studio::toQ(col),
                                                         val.is_null ? QStringLiteral("NULL")
                                                                     : studio::toQ(val.text));
                                break;
                            }
                        }
                    }
                    if (colIndex >= 0 && !aggSpec.pivot.pivot_column.empty()) {
                        std::string clickedCol;
                        if (static_cast<size_t>(colIndex) < gridCols.size()) {
                            clickedCol = gridCols[static_cast<size_t>(colIndex)].name;
                        } else if (static_cast<size_t>(colIndex) < rowValues.size()) {
                            clickedCol = rowValues[static_cast<size_t>(colIndex)].first;
                        }
                        const bool isRowKey =
                            std::find(aggSpec.pivot.row_keys.begin(),
                                      aggSpec.pivot.row_keys.end(),
                                      clickedCol) != aggSpec.pivot.row_keys.end();
                        if (!clickedCol.empty() && clickedCol != "_rollup_level" && !isRowKey) {
                            req.pivot_filter =
                                std::make_pair(aggSpec.pivot.pivot_column, clickedCol);
                            summaryParts << QStringLiteral("%1 = %2")
                                                .arg(studio::toQ(aggSpec.pivot.pivot_column),
                                                     studio::toQ(clickedCol));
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

                const auto& curLevelSpec = h->levels[static_cast<size_t>(curLvl)];
                DrillPathFilter pf;
                pf.level_index = curLvl;
                pf.label = curLevelSpec.label;
                pf.value = studio::toStd(value);
                pf.is_null = isNull;

                if (h->kind == HierarchyKind::ColumnPath &&
                    d_->dataGrid && d_->dataGrid->tableModel()) {
                    const std::string dimAlias =
                        !curLevelSpec.label.empty() ? curLevelSpec.label : curLevelSpec.column;
                    for (const auto& cs : d_->dataGrid->tableModel()->columns()) {
                        if (cs.name == dimAlias || cs.name == curLevelSpec.column) {
                            pf.column_category = cs.category;
                            break;
                        }
                    }
                }

                if (static_cast<size_t>(curLvl + 1) < h->levels.size()) {
                    s->drill_state.path_filters.push_back(std::move(pf));
                    s->drill_state.current_level = curLvl + 1;
                    d_->markDirty();
                    d_->executeActiveSheet();
                } else {
                    if (!d_->compiler) return;
                    const int previewIdx =
                        (s->view_state.active_preview_step < 0 ||
                         s->view_state.active_preview_step >=
                             static_cast<int>(s->pipeline.steps.size()))
                            ? static_cast<int>(s->pipeline.steps.size()) - 1
                            : s->view_state.active_preview_step;
                    const int aggIdx = d_->findLastEnabledAggregateStep(s->pipeline, previewIdx);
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
                                if (f.column_category.has_value()) {
                                    req.column_types[col] = *f.column_category;
                                }
                            }
                        }
                        const auto& leafCol = curLevelSpec.column;
                        req.group_filters.emplace_back(
                            leafCol, isNull ? CellValue::null_val()
                                            : CellValue::from_text(studio::toStd(value)));
                        if (pf.column_category.has_value()) {
                            req.column_types[leafCol] = *pf.column_category;
                        }
                    } else {
                        // HierarchyKind::DatePart: 透传全部祖先路径与当前叶节点给 DrillCompiler::hierarchy_level_expr
                        req.hierarchy = *h;
                        req.hierarchy_filters = s->drill_state.path_filters;
                        req.hierarchy_filters.push_back(pf);
                    }
                    if (auto dtSql = d_->compiler->compile_drill_through(s->pipeline, req);
                        dtSql.has_value()) {
                        d_->inDrillThrough = true;
                        d_->activeDrillThroughSql = studio::toQ(dtSql.value());
                        d_->drillBar->setDrillThroughBanner(
                            true, QStringLiteral("%1 = %2")
                                      .arg(studio::toQ(pf.label),
                                           isNull ? QStringLiteral("NULL") : value));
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
            d_->startProgressTracking(1);
        } else {
            d_->stopProgressTracking(1);
            if (entry.tone == Impl::StatusTone::Running) {
                entry.tone = Impl::StatusTone::Ready;
            }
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
                if (running) d_->startProgressTracking(2);
                else d_->stopProgressTracking(2);
            });

    // 统一取消查询按钮（全 3 模式：cancel_prefix 彻底修复旧后缀取消失效 P0 Bug！）
    connect(d_->cancelQueryBtn, &QPushButton::clicked, this, [this]() {
        const int mode = d_->mainStack->currentIndex();
        d_->stopProgressTracking(mode);
        if (mode == 1) {
            d_->sqlWorkbench->cancelActiveQuery();
            if (d_->engine) d_->engine->cancel_prefix("sql");
        } else if (mode == 2 && d_->engine) {
            d_->engine->cancel_prefix("table_diff");
            d_->engine->cancel_prefix("diff:");
        } else {
            if (d_->dataGrid) d_->dataGrid->cancelPendingQueries();
            if (d_->chartWidget) d_->chartWidget->cancelPendingQueries();
            if (d_->livePreviewScope) d_->livePreviewScope->cancelAll();
            if (d_->engine) {
                if (auto* s = d_->activeSheet()) {
                    d_->engine->cancel_prefix("sheet_" + s->id);
                    d_->engine->cancel_prefix("sheet:" + s->id);
                }
                d_->engine->cancel_prefix("join_preflight:");
            }
        }
        d_->setModeStatus(mode, Impl::StatusTone::Warning,
                          QStringLiteral("已请求取消当前查询"), false);
    });

    // =========================================================================
    // 5. 全局快捷键注册（⌘B / ⌘\ / ⌘G / ⌘K / ⌘1-3）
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
        if (d_->commandPalette && d_->commandPalette->isOpen()) {
            d_->commandPalette->closePalette();
            return;
        }
        if (d_->drawerOpen && d_->stepDrawerHost) {
            QWidget* fw = QApplication::focusWidget();
            if (fw && (fw == d_->stepDrawerHost || d_->stepDrawerHost->isAncestorOf(fw))) {
                closeStepEditorDrawer(false);
                return;
            }
        }
        if (d_->hierarchyEditorOpen && d_->hierarchyEditorPanel) {
            d_->closeHierarchyEditorImmediate(true);
            return;
        }
        if (d_->longTextOpen && d_->longTextDrawer) {
            QWidget* fw = QApplication::focusWidget();
            if (fw && (fw == d_->longTextDrawer || d_->longTextDrawer->isAncestorOf(fw))) {
                d_->closeLongTextImmediate(true);
                return;
            }
        }
        if (d_->mainStack && d_->mainStack->currentIndex() >= 3) {
            d_->closeUtilityPageAndRestore();
            return;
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

    d_->state.theme = "light";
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
    d_->state.theme = "light";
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
    d_->state.theme = "light";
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
    if (d_->commandPalette && d_->commandPalette->isOpen()) {
        d_->commandPalette->closePalette();
    }
    if (d_->mainStack && d_->mainStack->currentIndex() >= 3) {
        d_->cancelUtilityWorkers();
    }
    if (clamped != 0 && d_->drawerOpen) {
        if (!d_->stepDrawerHost || !d_->stepDrawerHost->isDirty()) {
            d_->closeDrawerImmediate();
        } else {
            {
                QSignalBlocker blk(d_->viewModeSeg);
                d_->viewModeSeg->setCurrentIndex(std::clamp(d_->mainStack->currentIndex(), 0, 2),
                                                 false);
            }
            d_->guardDrawerTransition(d_->viewModeSeg, [this, clamped]() {
                switchViewMode(clamped);
            });
            return;
        }
    }
    if (clamped != 0 && d_->hierarchyEditorOpen) {
        d_->closeHierarchyEditorImmediate(false);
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
    if (d_->statusCatalogToggleBtn) d_->statusCatalogToggleBtn->setChecked(visible);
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
            d_->syncInspectorRibbonState();
            d_->guardDrawerTransition(nullptr, [this]() {
                setInspectorVisible(true);
            });
            return;
        }
    }
    if (d_->longTextOpen) {
        d_->closeLongTextImmediate(false);
    }
    if (d_->hierarchyEditorOpen) {
        d_->closeHierarchyEditorImmediate(false);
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
    return d_->inspectorOpen && !d_->drawerOpen && !d_->longTextOpen && !d_->hierarchyEditorOpen &&
           d_->rightPaneStack && !d_->rightPaneStack->isHidden() &&
           d_->rightPaneStack->currentIndex() == 0;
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
    if (d_->hierarchyEditorOpen) {
        d_->closeHierarchyEditorImmediate(false);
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

void MainWindow::openHierarchyEditor() {
    d_->openHierarchyManager();
}

void MainWindow::closeHierarchyEditor() {
    d_->closeHierarchyEditorImmediate(true);
}

bool MainWindow::isHierarchyEditorOpen() const {
    return d_->hierarchyEditorOpen && d_->rightPaneStack && !d_->rightPaneStack->isHidden() &&
           d_->rightPaneStack->currentIndex() == 3;
}

bool MainWindow::isCommandPaletteOpen() const {
    return d_->commandPalette && d_->commandPalette->isOpen();
}

bool MainWindow::isImportPageOpen() const {
    return d_->mainStack && d_->mainStack->currentIndex() == 3;
}

bool MainWindow::isExportPageOpen() const {
    return d_->mainStack && d_->mainStack->currentIndex() == 4;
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
    if (!d_->importPage || !d_->mainStack) return;
    if (d_->commandPalette && d_->commandPalette->isOpen()) {
        d_->commandPalette->closePalette();
    }
    if (d_->mainStack->currentIndex() < 3) {
        d_->returnViewModeBeforeUtility = d_->mainStack->currentIndex();
    }
    d_->cancelUtilityWorkers();
    if (!initialPath.isEmpty()) {
        d_->importPage->setInitialPath(initialPath);
    } else {
        d_->importPage->openSingleFileMode();
    }
    d_->mainStack->setCurrentIndex(3);
    d_->applyCatalogVisibilityForMode(3);
    d_->syncChromeForContext();
}

void MainWindow::openClipboardImportWizard(const QString& initialText) {
    if (!d_->importPage || !d_->mainStack) return;
    if (d_->commandPalette && d_->commandPalette->isOpen()) {
        d_->commandPalette->closePalette();
    }
    if (d_->mainStack->currentIndex() < 3) {
        d_->returnViewModeBeforeUtility = d_->mainStack->currentIndex();
    }
    d_->cancelUtilityWorkers();
    d_->importPage->openClipboardMode(initialText);
    d_->mainStack->setCurrentIndex(3);
    d_->applyCatalogVisibilityForMode(3);
    d_->syncChromeForContext();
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
    auto* s = d_->activeSheet();
    QString defName = s ? studio::toQ(s->name) : QStringLiteral("analysis_result");
    d_->openExportPage(d_->activeCompiledSql, defName);
}

void MainWindow::openCommandPalette() {
    if (!d_->commandPalette) return;
    if (d_->commandPalette->isOpen()) {
        d_->commandPalette->closePalette();
        return;
    }
    d_->commandPalette->setCommands(d_->buildPaletteCommands());
    d_->commandPalette->openAnchoredTo(d_->cmdPaletteBtn, this);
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

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    d_->updateWelcomeResponsiveMargins();
    if (d_->commandPalette && d_->commandPalette->isOpen()) {
        d_->commandPalette->repositionToAnchor();
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (d_->commandPalette && d_->commandPalette->isOpen()) {
        d_->commandPalette->closePalette();
    }
    d_->cancelUtilityWorkers();
    d_->stopProgressTracking(-1);
    d_->resetLivePreviewSession(false);
    QMainWindow::closeEvent(event);
}

} // namespace aurry::ui
