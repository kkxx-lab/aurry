#include "ui/studio/table_diff_view.hpp"

#include "core/sql_utils.hpp"
#include "ui/common/fast_format.hpp"
#include "ui/common/hidpi_paint.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <utility>

namespace aurry::ui {

// ============================================================================
// OptionsTriggerButton — [⚙ 选项] button with subtle Cobalt-Iris active indicator dot
// ============================================================================

class TableDiffView::OptionsTriggerButton final : public QPushButton {
public:
    explicit OptionsTriggerButton(const QString& text, QWidget* parent = nullptr)
        : QPushButton(text, parent) {}

    void setHasActiveOptions(bool active) {
        if (hasActive_ == active) return;
        hasActive_ = active;
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        if (!hasActive_) return;

        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(p.accent);
        const QPointF center(width() - 6.5, 6.5);
        painter.drawEllipse(center, 2.5, 2.5);
    }

private:
    bool hasActive_ = false;
};

// ============================================================================
// LedgerKpiStrip — D3 #12 & D7 48px bg_subtle Metric Filter Tray + Elevated Active Card
// (ZERO 2.5px colored bottom bar! ZERO 4px full-width rainbow bar!)
// ============================================================================

class TableDiffView::LedgerKpiStrip final : public QWidget {
public:
    explicit LedgerKpiStrip(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(48);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setSummaryAndFilter(const TableDiffSummary& summary, const QString& activeFilter) {
        summary_ = summary;
        activeFilter_ = activeFilter;
        update();
    }

    std::function<void(const QString&)> onFilterClicked;

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const int w = width();
        const int h = height();
        if (w <= 0 || h <= 0) return;

        struct SegmentSpec {
            QString label;
            QString statusKey;
            int64_t count;
            QColor dotColor;
            QColor countColor;
        };

        const int64_t total = summary_.total_rows;
        const std::array<SegmentSpec, 5> segs = {{
            {QStringLiteral("总计行"), QString(), total, p.text_primary, p.text_primary},
            {QStringLiteral("新增"), QStringLiteral("新增"), summary_.added_rows,
             p.semantic_added, summary_.added_rows > 0 ? p.semantic_added : p.text_muted},
            {QStringLiteral("删除"), QStringLiteral("删除"), summary_.removed_rows,
             p.semantic_removed, summary_.removed_rows > 0 ? p.semantic_removed : p.text_muted},
            {QStringLiteral("变更"), QStringLiteral("变更"), summary_.changed_rows,
             p.semantic_changed, summary_.changed_rows > 0 ? p.semantic_changed : p.text_muted},
            {QStringLiteral("一致"), QStringLiteral("一致"), summary_.unchanged_rows,
             p.text_faint, p.text_secondary},
        }};

        QPainter painter(this);
        painter.fillRect(rect(), p.bg_subtle);

        const qreal dpr = painterDpr(painter);
        const QFont labelFontRegular = tm.captionFont(11, false);
        const QFont labelFontActive = tm.captionFont(11, true);
        const QFont shareFont = tm.monoFont(11.0, false);
        const QFont countFont = tm.monoFont(17.0, true);

        int activeIdx = -1;
        for (int i = 0; i < 5; ++i) {
            if (activeFilter_ == segs[static_cast<size_t>(i)].statusKey) {
                activeIdx = i;
                break;
            }
        }

        for (int i = 0; i < 5; ++i) {
            const auto& seg = segs[static_cast<size_t>(i)];
            const QRectF cardRect = segmentCardRect(i);
            const bool isActive = (i == activeIdx);
            const bool isHover = (hoveredIndex_ == i && !isActive);

            // 相邻非激活卡片间绘制极轻垂直细分隔线（紧邻抬升激活卡时自动避让，零视觉碰撞）
            if (i > 0 && !isActive && (i - 1) != activeIdx && hoveredIndex_ != i &&
                hoveredIndex_ != (i - 1)) {
                const QRectF prevRect = segmentCardRect(i - 1);
                const qreal divX = (prevRect.right() + cardRect.left()) * 0.5;
                painter.setRenderHint(QPainter::Antialiasing, false);
                drawSnappedVerticalRule(painter, divX, 11.0, h - 12.0, p.border_hairline);
            }

            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);

            if (isActive) {
                // D3 #12 / D7: 抬升 bg_surface 胶囊卡片（1px border_control + 微弱物理落影，ZERO 底部彩条！）
                QColor sh = p.shadow_color;
                sh.setAlpha(12);
                painter.setPen(Qt::NoPen);
                painter.setBrush(sh);
                painter.drawRoundedRect(cardRect.translated(0.0, 1.0), 7.0, 7.0);

                painter.setBrush(p.bg_surface);
                painter.setPen(QPen(p.border_control, 1.0));
                painter.drawRoundedRect(snapStrokeRect(cardRect, dpr, 1.0), 7.0, 7.0);
            } else if (isHover) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(p.bg_hover);
                painter.drawRoundedRect(cardRect, 7.0, 7.0);
            }

            const int padX = 12;
            const int leftX = qRound(cardRect.left()) + padX;
            const int rightX = qRound(cardRect.right()) - padX;
            const int contentW = std::max(0, rightX - leftX);
            const int topY = qRound(cardRect.top());

            // Line 1: 静默 5px 语义圆点 + 11px 标签 + 右对齐百分比
            painter.setPen(Qt::NoPen);
            painter.setBrush(seg.dotColor);
            painter.drawEllipse(QRectF(leftX, topY + 7.5, 5.0, 5.0));

            painter.setFont(isActive ? labelFontActive : labelFontRegular);
            painter.setPen(isActive ? p.text_primary : p.text_secondary);
            painter.drawText(QRect(leftX + 10, topY + 3, std::max(0, contentW - 50), 14),
                             Qt::AlignLeft | Qt::AlignVCenter, seg.label);

            QString shareText;
            if (total > 0) {
                if (i == 0) {
                    shareText = QStringLiteral("100%");
                } else {
                    const double pct =
                        static_cast<double>(seg.count) * 100.0 / static_cast<double>(total);
                    shareText = QStringLiteral("%1%").arg(pct, 0, 'f', 1);
                }
            } else {
                shareText = QStringLiteral("—");
            }
            painter.setFont(shareFont);
            painter.setPen(p.text_muted);
            painter.drawText(QRect(leftX, topY + 3, contentW, 14),
                             Qt::AlignRight | Qt::AlignVCenter, shareText);

            // Line 2: 17px DemiBold 等宽计数
            painter.setFont(countFont);
            painter.setPen(seg.countColor);
            painter.drawText(QRect(leftX, topY + 17, contentW, 19),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             formatIntGroupedQ(seg.count));
        }

        // 底边单像素设备像素对齐细线（直接衔接 34px 紧凑差异网格）
        painter.setRenderHint(QPainter::Antialiasing, false);
        drawSnappedHorizontalRule(painter, 0.0, w, h - 1.0, p.border_hairline);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const int idx = hitSegment(event->position().x());
        if (idx != hoveredIndex_) {
            hoveredIndex_ = idx;
            update();
        }
    }

    void leaveEvent(QEvent* /*event*/) override {
        if (hoveredIndex_ != -1) {
            hoveredIndex_ = -1;
            update();
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) return;
        const int idx = hitSegment(event->position().x());
        if (idx < 0 || idx >= 5) return;
        static const std::array<QString, 5> kFilters = {
            QString(),
            QStringLiteral("新增"),
            QStringLiteral("删除"),
            QStringLiteral("变更"),
            QStringLiteral("一致"),
        };
        if (onFilterClicked) {
            onFilterClicked(kFilters[static_cast<size_t>(idx)]);
        }
    }

private:
    [[nodiscard]] QRectF segmentCardRect(int index) const {
        constexpr qreal kPadX = 10.0;
        constexpr qreal kPadTop = 5.0;
        constexpr qreal kPadBot = 6.0;
        constexpr qreal kGap = 6.0;
        const qreal availW = std::max<qreal>(50.0, static_cast<qreal>(width()) - kPadX * 2.0 - kGap * 4.0);
        const qreal cardW = availW / 5.0;
        const qreal x = kPadX + index * (cardW + kGap);
        return QRectF(x, kPadTop, cardW, std::max<qreal>(20.0, static_cast<qreal>(height()) - kPadTop - kPadBot));
    }

    [[nodiscard]] int hitSegment(qreal x) const {
        if (width() <= 0 || x < 0.0 || x >= width()) return -1;
        for (int i = 0; i < 5; ++i) {
            const QRectF r = segmentCardRect(i);
            if (x >= r.left() - 3.0 && x <= r.right() + 3.0) {
                return i;
            }
        }
        return std::clamp(static_cast<int>(x * 5.0 / static_cast<qreal>(width())), 0, 4);
    }

    TableDiffSummary summary_;
    QString activeFilter_;
    int hoveredIndex_ = -1;
};

// ============================================================================
// TableDiffView — 40px Command Strip + 48px Elevated KPI Tray + 34px Compact Diff Grid
// ============================================================================

TableDiffView::TableDiffView(IQueryEngine* engine,
                             IPipelineCompiler* compiler,
                             IIngestService* ingest,
                             QWidget* parent)
    : QWidget(parent),
      engine_(engine),
      compiler_(compiler),
      ingest_(ingest),
      scope_(this, engine, "table_diff") {
    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // =========================================================================
    // ONE Unified 40px Command Strip (locks Datum H1 = 91px across all modes)
    // =========================================================================
    commandBar_ = new QWidget(this);
    commandBar_->setObjectName(QStringLiteral("diffCommandBar"));
    commandBar_->setFixedHeight(40);
    cmdLay_ = new QHBoxLayout(commandBar_);
    cmdLay_->setContentsMargins(12, 0, 12, 0);
    cmdLay_->setSpacing(6);

    leftCombo_ = new QComboBox(commandBar_);
    leftCombo_->setMinimumWidth(110);
    leftCombo_->setMaximumWidth(230);
    leftCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    leftCombo_->setMinimumContentsLength(8);
    leftCombo_->setFixedHeight(28);
    leftCombo_->setToolTip(QStringLiteral("基准表（对照基线）"));

    swapBtn_ = new QPushButton(commandBar_);
    swapBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    swapBtn_->setFixedSize(28, 28);
    swapBtn_->setIconSize(QSize(14, 14));
    swapBtn_->setCursor(Qt::PointingHandCursor);
    swapBtn_->setToolTip(QStringLiteral("互换基准表与对比表"));

    rightCombo_ = new QComboBox(commandBar_);
    rightCombo_->setMinimumWidth(110);
    rightCombo_->setMaximumWidth(230);
    rightCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    rightCombo_->setMinimumContentsLength(8);
    rightCombo_->setFixedHeight(28);
    rightCombo_->setToolTip(QStringLiteral("对比表（目标对照快照）"));

    auto* sep1 = new QFrame(commandBar_);
    sep1->setObjectName(QStringLiteral("diffCmdSep"));
    sep1->setFixedSize(1, 16);

    keyColsBtn_ = new QPushButton(QStringLiteral("主键: 未选择"), commandBar_);
    keyColsBtn_->setObjectName(QStringLiteral("diffKeyColsBtn"));
    keyColsBtn_->setFixedHeight(28);
    keyColsBtn_->setIconSize(QSize(13, 13));
    keyColsBtn_->setCursor(Qt::PointingHandCursor);
    studio::applyButtonVariant(keyColsBtn_, "secondary");

    compareColsBtn_ = new QPushButton(QStringLiteral("对比列: 全部"), commandBar_);
    compareColsBtn_->setObjectName(QStringLiteral("diffCompareColsBtn"));
    compareColsBtn_->setFixedHeight(28);
    compareColsBtn_->setIconSize(QSize(13, 13));
    compareColsBtn_->setCursor(Qt::PointingHandCursor);
    studio::applyButtonVariant(compareColsBtn_, "secondary");

    optionsBtn_ = new OptionsTriggerButton(QStringLiteral("选项"), commandBar_);
    optionsBtn_->setObjectName(QStringLiteral("diffOptionsBtn"));
    optionsBtn_->setFixedHeight(28);
    optionsBtn_->setIconSize(QSize(13, 13));
    optionsBtn_->setCursor(Qt::PointingHandCursor);
    optionsBtn_->setToolTip(QStringLiteral("设置数值容差、空白与大小写比对选项"));
    studio::applyButtonVariant(optionsBtn_, "secondary");

    optionsPopover_ = new AurryPopover(this);
    optionsPopover_->setObjectName(QStringLiteral("diffOptionsPopover"));
    optionsPopover_->setPreferredWidth(272);

    optionsCard_ = new QWidget(optionsPopover_);
    optionsCard_->setObjectName(QStringLiteral("diffOptionsCard"));
    auto* optLay = new QVBoxLayout(optionsCard_);
    optLay->setContentsMargins(14, 12, 14, 12);
    optLay->setSpacing(10);

    auto* optHeader = new QHBoxLayout();
    optHeader->setContentsMargins(0, 0, 0, 0);
    optHeader->setSpacing(6);
    optionsIconLabel_ = new QLabel(optionsCard_);
    optionsIconLabel_->setFixedSize(16, 16);
    optionsIconLabel_->setAlignment(Qt::AlignCenter);
    auto* optTitle = new QLabel(QStringLiteral("比对规则与精度"), optionsCard_);
    optTitle->setFont(ThemeManager::instance().uiFont(13, QFont::DemiBold));
    resetOptionsBtn_ = new QPushButton(QStringLiteral("重置默认"), optionsCard_);
    resetOptionsBtn_->setObjectName(QStringLiteral("diffResetOptionsBtn"));
    resetOptionsBtn_->setProperty("diffQuietLink", true);
    resetOptionsBtn_->setFlat(true);
    resetOptionsBtn_->setCursor(Qt::PointingHandCursor);
    resetOptionsBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    optHeader->addWidget(optionsIconLabel_);
    optHeader->addWidget(optTitle);
    optHeader->addStretch(1);
    optHeader->addWidget(resetOptionsBtn_);
    optLay->addLayout(optHeader);

    auto* optRule = new QFrame(optionsCard_);
    optRule->setObjectName(QStringLiteral("diffOptRule"));
    optRule->setFixedHeight(1);
    optLay->addWidget(optRule);

    auto* tolRow = new QHBoxLayout();
    tolRow->setContentsMargins(0, 0, 0, 0);
    tolRow->setSpacing(8);
    auto* tolLbl = new QLabel(QStringLiteral("数值容差"), optionsCard_);
    tolLbl->setProperty("secondary", true);
    tolLbl->setFont(ThemeManager::instance().uiFont(13));
    toleranceSpin_ = new QDoubleSpinBox(optionsCard_);
    toleranceSpin_->setRange(0.0, 1e9);
    toleranceSpin_->setDecimals(4);
    toleranceSpin_->setSingleStep(0.01);
    toleranceSpin_->setValue(0.0);
    toleranceSpin_->setFixedSize(116, 28);
    toleranceSpin_->setFont(ThemeManager::instance().monoFont(13.0, false));
    toleranceSpin_->setToolTip(QStringLiteral("数值差异绝对值不超过此容差时视为一致"));
    tolRow->addWidget(tolLbl);
    tolRow->addStretch(1);
    tolRow->addWidget(toleranceSpin_);
    optLay->addLayout(tolRow);

    ignoreWsCheck_ = new QCheckBox(QStringLiteral("忽略空白"), optionsCard_);
    ignoreWsCheck_->setCursor(Qt::PointingHandCursor);
    ignoreCaseCheck_ = new QCheckBox(QStringLiteral("忽略大小写"), optionsCard_);
    ignoreCaseCheck_->setCursor(Qt::PointingHandCursor);
    optLay->addWidget(ignoreWsCheck_);
    optLay->addWidget(ignoreCaseCheck_);

    optionsDisplaySection_ = new QWidget(optionsCard_);
    optionsDisplaySection_->setObjectName(QStringLiteral("diffOptionsDisplaySection"));
    optionsDisplayLay_ = new QVBoxLayout(optionsDisplaySection_);
    optionsDisplayLay_->setContentsMargins(0, 2, 0, 2);
    optionsDisplayLay_->setSpacing(8);
    auto* dispRule = new QFrame(optionsDisplaySection_);
    dispRule->setObjectName(QStringLiteral("diffOptRule"));
    dispRule->setFixedHeight(1);
    auto* dispLbl = new QLabel(QStringLiteral("展示模式"), optionsDisplaySection_);
    dispLbl->setProperty("secondary", true);
    dispLbl->setFont(ThemeManager::instance().captionFont(12, true));
    optionsDisplayLay_->addWidget(dispRule);
    optionsDisplayLay_->addWidget(dispLbl);
    optionsDisplaySection_->setVisible(false);
    optLay->addWidget(optionsDisplaySection_);

    auto* optHint = new QLabel(QStringLiteral("调整规则后点击「开始对比」重新计算"), optionsCard_);
    optHint->setProperty("muted", true);
    optHint->setFont(ThemeManager::instance().captionFont(12));
    optLay->addWidget(optHint);

    optionsPopover_->setContentWidget(optionsCard_);

    // Right section: [合并对照 | 并排双列] + [仅看差异列] + [导出] + [开始对比 (Obsidian/Ceramic)]
    diffModeSeg_ = new AurrySegmentedControl(commandBar_);
    diffModeSeg_->setCompact(true);
    diffModeSeg_->setSegments({
        {QStringLiteral("合并对照"), std::nullopt, QStringLiteral("单列内联显示 旧值 → 新值 与差额")},
        {QStringLiteral("并排双列"), std::nullopt, QStringLiteral("分别显示 基准 与 对比 两列")},
    });
    diffModeSeg_->setCurrentIndex(0, false);

    onlyChangedSwitch_ = new AurryToggleSwitch(QStringLiteral("仅看差异列"), commandBar_);
    onlyChangedSwitch_->setCompact(true);
    onlyChangedSwitch_->setChecked(false, false);

    exportBtn_ = new QPushButton(QStringLiteral("导出"), commandBar_);
    exportBtn_->setProperty("ribbonAction", true);
    exportBtn_->setFixedHeight(28);
    exportBtn_->setIconSize(QSize(13, 13));
    exportBtn_->setCursor(Qt::PointingHandCursor);
    exportBtn_->setToolTip(QStringLiteral("导出当前差异对照结果"));

    runBtn_ = new QPushButton(QStringLiteral("开始对比"), commandBar_);
    runBtn_->setFixedHeight(28);
    runBtn_->setIconSize(QSize(14, 14));
    runBtn_->setCursor(Qt::PointingHandCursor);
    studio::applyButtonVariant(runBtn_, "primary");

    cmdLay_->addWidget(leftCombo_);
    cmdLay_->addWidget(swapBtn_);
    cmdLay_->addWidget(rightCombo_);
    cmdLay_->addSpacing(2);
    cmdLay_->addWidget(sep1);
    cmdLay_->addSpacing(2);
    cmdLay_->addWidget(keyColsBtn_);
    cmdLay_->addWidget(compareColsBtn_);
    cmdLay_->addWidget(optionsBtn_);
    cmdLay_->addStretch(1);
    cmdLay_->addWidget(diffModeSeg_);
    cmdLay_->addWidget(onlyChangedSwitch_);
    cmdLay_->addWidget(exportBtn_);
    cmdLay_->addWidget(runBtn_);
    mainLay->addWidget(commandBar_);

    // =========================================================================
    // D3 #12 & #13: 48px Elevated Metric Filter Tray (legacy 4px rainbow bar removed)
    // =========================================================================
    ledgerStrip_ = new LedgerKpiStrip(this);
    ledgerStrip_->setObjectName(QStringLiteral("diffLedgerKpiStrip"));
    ledgerStrip_->onFilterClicked = [this](const QString& status) { setStatusFilter(status); };
    mainLay->addWidget(ledgerStrip_);

    // Quiet inline banner — shown ONLY on unrun empty state or error; hidden once diff runs
    infoBanner_ = new QWidget(this);
    infoBanner_->setObjectName(QStringLiteral("diffInfoBanner"));
    auto* ibLay = new QHBoxLayout(infoBanner_);
    ibLay->setContentsMargins(16, 6, 16, 6);
    ibLay->setSpacing(8);
    infoLabel_ = new QLabel(
        QStringLiteral("选择基准表、对比表及主键列，点击「开始对比」查看逐行差异"), infoBanner_);
    infoLabel_->setFont(ThemeManager::instance().captionFont(12));
    ibLay->addWidget(infoLabel_, 1);
    mainLay->addWidget(infoBanner_);

    // =========================================================================
    // D7: Full-Width Zero-Void Diff Grid with 34px Compact Header Mode
    // =========================================================================
    diffGrid_ = new DataGridView(engine_, this);
    diffGrid_->setAutoStretchColumns(true);
    diffGrid_->setInlineDataBarsEnabled(false);
    diffGrid_->setCompactHeaderMode(true);
    diffGrid_->setDiffHighlightMode(true);
    diffGrid_->setDiffMergedMode(true);
    diffGrid_->setDiffOnlyChangedColumns(false);
    mainLay->addWidget(diffGrid_, 1);

    // 信号绑定
    connect(leftCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!reloadingCombos_) reloadCommonColumns();
    });
    connect(rightCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!reloadingCombos_) reloadCommonColumns();
    });
    connect(swapBtn_, &QPushButton::clicked, this, &TableDiffView::swapRelations);
    connect(keyColsBtn_, &QPushButton::clicked, this, [this]() { showColumnPickerPopover(true); });
    connect(compareColsBtn_, &QPushButton::clicked, this,
            [this]() { showColumnPickerPopover(false); });
    connect(optionsBtn_, &QPushButton::clicked, this, [this]() {
        if (!optionsPopover_) return;
        if (optionsPopover_->isVisible()) {
            optionsPopover_->dismiss();
        } else {
            optionsPopover_->showAnchoredTo(optionsBtn_, Qt::BottomEdge, 4);
        }
    });
    connect(toleranceSpin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double) { updateOptionsIndicator(); });
    connect(ignoreWsCheck_, &QCheckBox::toggled, this, [this](bool) { updateOptionsIndicator(); });
    connect(ignoreCaseCheck_, &QCheckBox::toggled, this, [this](bool) { updateOptionsIndicator(); });
    connect(resetOptionsBtn_, &QPushButton::clicked, this, [this]() {
        toleranceSpin_->setValue(0.0);
        ignoreWsCheck_->setChecked(false);
        ignoreCaseCheck_->setChecked(false);
        updateOptionsIndicator();
    });
    connect(runBtn_, &QPushButton::clicked, this, &TableDiffView::runDiff);
    connect(exportBtn_, &QPushButton::clicked, this, &TableDiffView::exportDiffResult);
    connect(diffModeSeg_, &AurrySegmentedControl::currentIndexChanged, this,
            [this](int idx) { setMergedMode(idx == 0); });
    connect(onlyChangedSwitch_, &AurryToggleSwitch::toggled, this,
            &TableDiffView::setOnlyChangedColumns);
    connect(diffGrid_, &DataGridView::selectionStatsChanged, this,
            &TableDiffView::selectionStatsChanged);
    connect(diffGrid_, &DataGridView::queryStarted, this, [this]() {
        gridRunning_ = true;
        emit queryRunningChanged(true, QStringLiteral("表对比查询执行中…"));
    });
    connect(diffGrid_, &DataGridView::queryFinished, this,
            [this](int64_t /*totalRows*/, int /*colCount*/, double /*elapsedMs*/) {
                gridRunning_ = false;
                emitIdleIfFinished();
            });
    connect(diffGrid_, &DataGridView::queryFailed, this, [this](const QString& errMsg) {
        gridRunning_ = false;
        const QString detail = QStringLiteral("表对比查询失败: %1").arg(errMsg);
        showInlineBanner(detail, true);
        emit statusMessageChanged(detail);
        if (!summaryRunning_) {
            emit queryRunningChanged(false, detail);
        }
    });

    updatePickerButtonTexts();
    updateOptionsIndicator();
    updateKpiCards();
    applyTheme();
    updateResponsiveLayout();
}

TableDiffView::~TableDiffView() {
    cancelDiff();
}

void TableDiffView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void TableDiffView::updateResponsiveLayout() {
    const int effectiveW = (width() > 80) ? width() : 1280;
    const bool wantCompactButtons = (effectiveW < 1160);
    const bool wantCompactDisplay = (effectiveW < 860);

    if (leftCombo_ && rightCombo_) {
        const int minComboW = wantCompactButtons ? 110 : 180;
        if (leftCombo_->minimumWidth() != minComboW) {
            leftCombo_->setMinimumWidth(minComboW);
            rightCombo_->setMinimumWidth(minComboW);
        }
    }

    if (compactButtons_ != wantCompactButtons ||
        (optionsBtn_ && optionsBtn_->text().isEmpty() != wantCompactButtons)) {
        compactButtons_ = wantCompactButtons;

        auto applyCompactBtn = [&](QPushButton* btn, const QString& fullLabel) {
            if (!btn) return;
            btn->setProperty("compactIcon", compactButtons_);
            if (btn->style()) {
                btn->style()->unpolish(btn);
                btn->style()->polish(btn);
            }
            if (compactButtons_) {
                btn->setText(QString());
                btn->setFixedSize(28, 28);
            } else {
                btn->setMinimumWidth(0);
                btn->setMaximumWidth(QWIDGETSIZE_MAX);
                btn->setFixedHeight(28);
                if (!fullLabel.isEmpty()) {
                    btn->setText(fullLabel);
                }
            }
        };

        applyCompactBtn(keyColsBtn_, QString());
        applyCompactBtn(compareColsBtn_, QString());
        applyCompactBtn(optionsBtn_, QStringLiteral("选项"));
        applyCompactBtn(exportBtn_, QStringLiteral("导出"));
        updatePickerButtonTexts();
    }

    if (compactDisplayInOptions_ != wantCompactDisplay && cmdLay_ && optionsDisplayLay_ &&
        optionsDisplaySection_ && diffModeSeg_ && onlyChangedSwitch_) {
        compactDisplayInOptions_ = wantCompactDisplay;
        if (compactDisplayInOptions_) {
            cmdLay_->removeWidget(diffModeSeg_);
            cmdLay_->removeWidget(onlyChangedSwitch_);
            diffModeSeg_->setParent(optionsDisplaySection_);
            onlyChangedSwitch_->setParent(optionsDisplaySection_);
            optionsDisplayLay_->addWidget(diffModeSeg_);
            optionsDisplayLay_->addWidget(onlyChangedSwitch_);
            diffModeSeg_->show();
            onlyChangedSwitch_->show();
            optionsDisplaySection_->setVisible(true);
        } else {
            optionsDisplayLay_->removeWidget(diffModeSeg_);
            optionsDisplayLay_->removeWidget(onlyChangedSwitch_);
            diffModeSeg_->setParent(commandBar_);
            onlyChangedSwitch_->setParent(commandBar_);
            const int exportIdx = cmdLay_->indexOf(exportBtn_);
            if (exportIdx >= 0) {
                cmdLay_->insertWidget(exportIdx, diffModeSeg_);
                cmdLay_->insertWidget(exportIdx + 1, onlyChangedSwitch_);
            } else {
                cmdLay_->addWidget(diffModeSeg_);
                cmdLay_->addWidget(onlyChangedSwitch_);
            }
            diffModeSeg_->show();
            onlyChangedSwitch_->show();
            optionsDisplaySection_->setVisible(false);
        }
        if (optionsCard_) {
            optionsCard_->adjustSize();
        }
        if (optionsPopover_ && optionsPopover_->isVisible()) {
            optionsPopover_->adjustSize();
        }
    }
}

void TableDiffView::cancelDiff() {
    pendingRunAfterCatalog_ = false;
    summaryRunning_ = false;
    gridRunning_ = false;
    scope_.cancelAll();
}

void TableDiffView::setMergedMode(bool merged) {
    mergedMode_ = merged;
    if (diffModeSeg_) {
        QSignalBlocker blk(diffModeSeg_);
        diffModeSeg_->setCurrentIndex(merged ? 0 : 1, true);
    }
    if (diffGrid_) {
        diffGrid_->setDiffMergedMode(merged);
    }
}

void TableDiffView::setOnlyChangedColumns(bool onlyChanged) {
    onlyChangedCols_ = onlyChanged;
    if (onlyChangedSwitch_) {
        QSignalBlocker blk(onlyChangedSwitch_);
        onlyChangedSwitch_->setChecked(onlyChanged, true);
    }
    if (diffGrid_) {
        diffGrid_->setDiffOnlyChangedColumns(onlyChanged);
    }
}

void TableDiffView::swapRelations() {
    const QString l = leftCombo_->currentText();
    const QString r = rightCombo_->currentText();
    if (l == r) return;
    reloadingCombos_ = true;
    const int idxL = leftCombo_->findText(r);
    const int idxR = rightCombo_->findText(l);
    if (idxL >= 0) leftCombo_->setCurrentIndex(idxL);
    if (idxR >= 0) rightCombo_->setCurrentIndex(idxR);
    reloadingCombos_ = false;
    reloadCommonColumns();
}

void TableDiffView::refreshRelations() {
    if (!engine_) return;
    const uint64_t gen = scope_.nextGen("catalog");
    engine_->submit_catalog_snapshot(
        scope_.channel("catalog"),
        scope_.bind<Result<CatalogSnapshot>>("catalog", gen, [this](Result<CatalogSnapshot> res) {
            if (!res.has_value()) return;
            applyCatalogSnapshot(std::move(res.value()), catalogExplicitSpecLocked_);
        }));
}

void TableDiffView::applyCatalogSnapshot(CatalogSnapshot&& snap, bool preserveCurrentSpec) {
    cachedCatalog_ = std::move(snap);
    hasCatalogSnapshot_ = true;

    const QString prevL = leftCombo_->currentText();
    const QString prevR = rightCombo_->currentText();

    reloadingCombos_ = true;
    leftCombo_->clear();
    rightCombo_->clear();
    for (const auto& rel : cachedCatalog_.relations) {
        const QString name = studio::toQ(rel.name);
        leftCombo_->addItem(name);
        rightCombo_->addItem(name);
    }

    auto restoreOrAdd = [](QComboBox* combo, const QString& desired) {
        if (desired.isEmpty()) return -1;
        int idx = combo->findText(desired);
        if (idx < 0) {
            combo->addItem(desired);
            idx = combo->count() - 1;
        }
        combo->setCurrentIndex(idx);
        return idx;
    };

    if (!prevL.isEmpty()) {
        restoreOrAdd(leftCombo_, prevL);
    }
    if (!prevR.isEmpty()) {
        restoreOrAdd(rightCombo_, prevR);
    } else if (rightCombo_->count() > 1) {
        rightCombo_->setCurrentIndex(1);
    }
    reloadingCombos_ = false;

    const auto savedKeys = selectedKeys_;
    const auto savedCompare = selectedCompareCols_;
    reloadCommonColumnsFromCache();

    if (preserveCurrentSpec) {
        if (!savedKeys.empty()) {
            selectedKeys_ = savedKeys;
        }
        if (!savedCompare.empty()) {
            selectedCompareCols_ = savedCompare;
        }
        updatePickerButtonTexts();
    }
    catalogExplicitSpecLocked_ = false;

    if (pendingRunAfterCatalog_) {
        pendingRunAfterCatalog_ = false;
        runDiff();
    }
}

void TableDiffView::setThousandSeparatorEnabled(bool enabled) {
    if (diffGrid_) diffGrid_->setThousandSeparatorEnabled(enabled);
}

void TableDiffView::setSpec(const TableDiffSpec& spec) {
    catalogExplicitSpecLocked_ = true;
    reloadingCombos_ = true;
    if (!spec.left_relation.empty()) {
        int i = leftCombo_->findText(studio::toQ(spec.left_relation));
        if (i < 0) {
            leftCombo_->addItem(studio::toQ(spec.left_relation));
            i = leftCombo_->count() - 1;
        }
        leftCombo_->setCurrentIndex(i);
    }
    if (!spec.right_relation.empty()) {
        int i = rightCombo_->findText(studio::toQ(spec.right_relation));
        if (i < 0) {
            rightCombo_->addItem(studio::toQ(spec.right_relation));
            i = rightCombo_->count() - 1;
        }
        rightCombo_->setCurrentIndex(i);
    }
    reloadingCombos_ = false;

    selectedKeys_ = spec.key_columns;
    selectedCompareCols_ = spec.compare_columns;
    toleranceSpin_->setValue(spec.numeric_tolerance);
    ignoreWsCheck_->setChecked(spec.ignore_whitespace);
    ignoreCaseCheck_->setChecked(spec.ignore_case);
    activeStatusFilter_ = studio::toQ(spec.status_filter);

    reloadCommonColumnsFromCache();
    // 保留显式传入的 spec 选择（即使缓存快照尚未到达）
    selectedKeys_ = spec.key_columns;
    selectedCompareCols_ = spec.compare_columns;

    const std::string lStd = studio::toStd(leftCombo_->currentText().trimmed());
    const std::string rStd = studio::toStd(rightCombo_->currentText().trimmed());
    const bool cacheMiss =
        !hasCatalogSnapshot_ ||
        !cachedCatalog_.schemas_by_relation.contains(lStd) ||
        !cachedCatalog_.schemas_by_relation.contains(rStd) ||
        (engine_ && cachedCatalog_.mutation_epoch != engine_->mutation_epoch());
    if (cacheMiss && engine_) {
        refreshRelations();
    }

    updatePickerButtonTexts();
    updateOptionsIndicator();
    updateKpiCards();
}

TableDiffSpec TableDiffView::currentSpec() const {
    TableDiffSpec spec;
    spec.left_relation = studio::toStd(leftCombo_->currentText());
    spec.right_relation = studio::toStd(rightCombo_->currentText());
    spec.key_columns = selectedKeys_;
    if (selectedCompareCols_.empty()) {
        std::set<std::string> keySet(selectedKeys_.begin(), selectedKeys_.end());
        for (const auto& c : commonColumns_) {
            if (!keySet.contains(c)) spec.compare_columns.push_back(c);
        }
        if (spec.compare_columns.empty() && !commonColumns_.empty()) {
            spec.allow_key_only_diff = true;
        }
    } else {
        spec.compare_columns = selectedCompareCols_;
    }
    spec.numeric_tolerance = toleranceSpin_->value();
    spec.ignore_whitespace = ignoreWsCheck_->isChecked();
    spec.ignore_case = ignoreCaseCheck_->isChecked();
    spec.status_filter = studio::toStd(activeStatusFilter_);
    if (auto itL = cachedCatalog_.schemas_by_relation.find(spec.left_relation);
        itL != cachedCatalog_.schemas_by_relation.end()) {
        spec.left_schema = itL->second;
    }
    if (auto itR = cachedCatalog_.schemas_by_relation.find(spec.right_relation);
        itR != cachedCatalog_.schemas_by_relation.end()) {
        spec.right_schema = itR->second;
    }
    return spec;
}

void TableDiffView::reloadCommonColumnsFromCache() {
    commonColumns_.clear();
    const std::string l = studio::toStd(leftCombo_->currentText().trimmed());
    const std::string r = studio::toStd(rightCombo_->currentText().trimmed());
    if (l.empty() || r.empty()) {
        updatePickerButtonTexts();
        return;
    }

    auto itL = cachedCatalog_.schemas_by_relation.find(l);
    auto itR = cachedCatalog_.schemas_by_relation.find(r);
    if (itL == cachedCatalog_.schemas_by_relation.end() ||
        itR == cachedCatalog_.schemas_by_relation.end()) {
        updatePickerButtonTexts();
        return;
    }

    std::set<std::string> rSet;
    for (const auto& c : itR->second) rSet.insert(c.name);
    for (const auto& c : itL->second) {
        if (rSet.contains(c.name)) {
            commonColumns_.push_back(c.name);
        }
    }

    std::set<std::string> commonSet(commonColumns_.begin(), commonColumns_.end());
    std::erase_if(selectedKeys_, [&](const std::string& k) { return !commonSet.contains(k); });
    std::erase_if(selectedCompareCols_,
                  [&](const std::string& c) { return !commonSet.contains(c); });
    if (selectedKeys_.empty() && !commonColumns_.empty()) {
        selectedKeys_.push_back(commonColumns_.front());
    }
    updatePickerButtonTexts();
}

void TableDiffView::reloadCommonColumns() {
    if (columnPickerPopover_ && columnPickerPopover_->isVisible()) {
        columnPickerPopover_->dismiss();
    }
    const std::string l = studio::toStd(leftCombo_->currentText().trimmed());
    const std::string r = studio::toStd(rightCombo_->currentText().trimmed());
    if (l.empty() || r.empty()) {
        commonColumns_.clear();
        updatePickerButtonTexts();
        return;
    }

    const bool cacheFresh = hasCatalogSnapshot_ &&
                            (!engine_ || cachedCatalog_.mutation_epoch == engine_->mutation_epoch()) &&
                            cachedCatalog_.schemas_by_relation.contains(l) &&
                            cachedCatalog_.schemas_by_relation.contains(r);
    if (cacheFresh) {
        reloadCommonColumnsFromCache();
        return;
    }

    if (engine_) {
        refreshRelations();
    }
}

void TableDiffView::showColumnPickerPopover(bool isKeyPicker) {
    if (columnPickerPopover_) {
        const bool sameKind = (columnPickerIsKey_ == isKeyPicker);
        const bool wasVisible = columnPickerPopover_->isVisible();
        columnPickerPopover_->dismiss();
        if (sameKind && wasVisible) {
            return;
        }
    }

    QPushButton* anchor = isKeyPicker ? keyColsBtn_ : compareColsBtn_;
    auto* pop = new AurryPopover(this);
    pop->setObjectName(isKeyPicker ? QStringLiteral("diffKeyColumnsPopover")
                                   : QStringLiteral("diffCompareColumnsPopover"));
    pop->setProperty("diffColumnPicker", true);
    pop->setPreferredWidth(300);

    columnPickerPopover_ = pop;
    columnPickerIsKey_ = isKeyPicker;

    const auto& tm = ThemeManager::instance();
    auto* content = new QWidget(pop);
    content->setObjectName(QStringLiteral("diffColPickerContent"));
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(14, 12, 14, 12);
    lay->setSpacing(6);

    auto* hdrRow = new QHBoxLayout();
    hdrRow->setContentsMargins(0, 0, 0, 0);
    hdrRow->setSpacing(6);

    auto* iconLbl = new QLabel(content);
    iconLbl->setFixedSize(16, 16);
    iconLbl->setAlignment(Qt::AlignCenter);

    auto* titleLbl = new QLabel(
        isKeyPicker ? QStringLiteral("选择主键列") : QStringLiteral("选择对比值列"), content);
    titleLbl->setFont(tm.uiFont(13, QFont::DemiBold));

    auto* selectAllBtn = new QPushButton(QStringLiteral("全选"), content);
    selectAllBtn->setObjectName(QStringLiteral("diffPickerSelectAllBtn"));
    selectAllBtn->setProperty("diffQuietLink", true);
    selectAllBtn->setFlat(true);
    selectAllBtn->setCursor(Qt::PointingHandCursor);
    selectAllBtn->setFont(tm.captionFont(12, true));

    auto* clearAllBtn = new QPushButton(QStringLiteral("清空"), content);
    clearAllBtn->setObjectName(QStringLiteral("diffPickerClearAllBtn"));
    clearAllBtn->setProperty("diffQuietLink", true);
    clearAllBtn->setFlat(true);
    clearAllBtn->setCursor(Qt::PointingHandCursor);
    clearAllBtn->setFont(tm.captionFont(12, true));

    hdrRow->addWidget(iconLbl);
    hdrRow->addWidget(titleLbl);
    hdrRow->addStretch(1);
    hdrRow->addWidget(selectAllBtn);
    hdrRow->addWidget(clearAllBtn);
    lay->addLayout(hdrRow);

    auto* subLbl = new QLabel(
        isKeyPicker ? QStringLiteral("多列联合主键，用于对齐基准表与对比表")
                    : QStringLiteral("留空表示对比全部共同非主键列"),
        content);
    subLbl->setProperty("muted", true);
    subLbl->setFont(tm.captionFont(12));
    lay->addWidget(subLbl);

    auto* searchEdit = new QLineEdit(content);
    searchEdit->setObjectName(QStringLiteral("diffColumnSearchEdit"));
    searchEdit->setPlaceholderText(QStringLiteral("筛选列名…"));
    searchEdit->setClearButtonEnabled(true);
    searchEdit->setFixedHeight(28);
    searchEdit->setFont(tm.uiFont(13));
    lay->addWidget(searchEdit);

    auto* topRule = new QFrame(content);
    topRule->setObjectName(QStringLiteral("diffColPickerRule"));
    topRule->setFixedHeight(1);
    lay->addWidget(topRule);

    auto* scrollArea = new QScrollArea(content);
    scrollArea->setObjectName(QStringLiteral("diffColPickerScroll"));
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->viewport()->setAutoFillBackground(false);
    const int idealListH =
        std::clamp(static_cast<int>(commonColumns_.size()) * 28 + 8, 72, 192);
    scrollArea->setFixedHeight(idealListH);

    auto* listContainer = new QWidget(scrollArea);
    listContainer->setObjectName(QStringLiteral("diffColPickerList"));
    listContainer->setAutoFillBackground(false);
    auto* listLay = new QVBoxLayout(listContainer);
    listLay->setContentsMargins(0, 2, 0, 2);
    listLay->setSpacing(2);

    const auto& currentSelection = isKeyPicker ? selectedKeys_ : selectedCompareCols_;
    std::set<std::string> selectedSet(currentSelection.begin(), currentSelection.end());
    auto rows = std::make_shared<std::vector<std::pair<std::string, QCheckBox*>>>();
    rows->reserve(commonColumns_.size());

    for (const auto& col : commonColumns_) {
        auto* cb = new QCheckBox(studio::toQ(col), listContainer);
        cb->setProperty("diffColPickerCheck", true);
        cb->setFont(tm.uiFont(13));
        cb->setCursor(Qt::PointingHandCursor);
        cb->setMinimumHeight(26);
        cb->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        cb->setChecked(selectedSet.contains(col));
        listLay->addWidget(cb);
        rows->emplace_back(col, cb);
    }

    auto* emptyLbl = new QLabel(QStringLiteral("暂无可选共同列"), listContainer);
    emptyLbl->setProperty("muted", true);
    emptyLbl->setFont(tm.captionFont(12));
    emptyLbl->setAlignment(Qt::AlignCenter);
    emptyLbl->setVisible(commonColumns_.empty());
    listLay->addWidget(emptyLbl);
    listLay->addStretch(1);

    scrollArea->setWidget(listContainer);
    lay->addWidget(scrollArea);

    auto* botRule = new QFrame(content);
    botRule->setObjectName(QStringLiteral("diffColPickerRule"));
    botRule->setFixedHeight(1);
    lay->addWidget(botRule);

    auto* footerLbl = new QLabel(content);
    footerLbl->setProperty("muted", true);
    footerLbl->setFont(tm.captionFont(12));
    lay->addWidget(footerLbl);

    auto applyPickerTheme = [content, iconLbl, isKeyPicker]() {
        const auto& p = ThemeManager::instance().palette();
        iconLbl->setPixmap(renderIconPixmap(
            isKeyPicker ? IconId::Key : IconId::Columns, p.text_secondary, 14, 1.55));
        content->setStyleSheet(
            QStringLiteral(
                "QWidget#diffColPickerContent { background: transparent; }"
                "QScrollArea#diffColPickerScroll { background: transparent; border: none; }"
                "QWidget#diffColPickerList { background: transparent; }"
                "QFrame#diffColPickerRule { background: %1; border: none; }"
                "QCheckBox[diffColPickerCheck=\"true\"] { background: transparent; color: %2; "
                "border-radius: 5px; padding: 3px 6px; spacing: 8px; font-size: 13px; }"
                "QCheckBox[diffColPickerCheck=\"true\"]:hover { background: %3; }"
                "QPushButton[diffQuietLink=\"true\"] { background: transparent; color: %4; "
                "border: none; padding: 0px 4px; min-height: 0px; font-size: 12px; font-weight: 500; }"
                "QPushButton[diffQuietLink=\"true\"]:hover { color: %5; text-decoration: underline; }"
                "QPushButton[diffQuietLink=\"true\"]:disabled { color: %6; text-decoration: none; }")
                .arg(p.border_hairline.name(), p.text_primary.name(), p.bg_hover.name(),
                     p.text_secondary.name(), p.accent.name(), p.text_faint.name()));
    };
    applyPickerTheme();

    QPointer<TableDiffView> self(this);
    auto batchUpdating = std::make_shared<bool>(false);

    auto refreshFooterAndLinks = [self, isKeyPicker, rows, footerLbl, selectAllBtn, clearAllBtn]() {
        if (!self) return;
        int checkedTotal = 0;
        int visibleChecked = 0;
        int visibleUnchecked = 0;
        for (const auto& [colName, cb] : *rows) {
            (void)colName;
            if (!cb) continue;
            const bool ck = cb->isChecked();
            if (ck) ++checkedTotal;
            if (!cb->isHidden()) {
                if (ck) ++visibleChecked;
                else ++visibleUnchecked;
            }
        }
        selectAllBtn->setEnabled(visibleUnchecked > 0);
        clearAllBtn->setEnabled(visibleChecked > 0);

        const int totalCols = static_cast<int>(self->commonColumns_.size());
        if (isKeyPicker) {
            footerLbl->setText(QStringLiteral("已选 %1 / %2 列 · 勾选实时生效")
                                   .arg(checkedTotal)
                                   .arg(totalCols));
        } else if (checkedTotal == 0) {
            const int nonKeyCount =
                std::max(0, totalCols - static_cast<int>(self->selectedKeys_.size()));
            footerLbl->setText(QStringLiteral("默认对比全部 %1 个非主键列 · 勾选实时生效")
                                   .arg(nonKeyCount));
        } else {
            footerLbl->setText(QStringLiteral("已选 %1 / %2 列 · 勾选实时生效")
                                   .arg(checkedTotal)
                                   .arg(totalCols));
        }
    };

    auto syncLiveSelection = [self, isKeyPicker, rows, refreshFooterAndLinks]() {
        if (!self) return;
        std::vector<std::string> chosen;
        chosen.reserve(rows->size());
        for (const auto& [colName, cb] : *rows) {
            if (cb && cb->isChecked()) {
                chosen.push_back(colName);
            }
        }
        if (isKeyPicker) {
            self->selectedKeys_ = std::move(chosen);
        } else {
            self->selectedCompareCols_ = std::move(chosen);
        }
        self->updatePickerButtonTexts();
        refreshFooterAndLinks();
    };

    for (const auto& [colName, cb] : *rows) {
        (void)colName;
        connect(cb, &QCheckBox::toggled, pop, [batchUpdating, syncLiveSelection](bool) {
            if (!*batchUpdating) {
                syncLiveSelection();
            }
        });
    }

    connect(selectAllBtn, &QPushButton::clicked, pop, [batchUpdating, rows, syncLiveSelection]() {
        *batchUpdating = true;
        for (const auto& [colName, cb] : *rows) {
            (void)colName;
            if (cb && !cb->isHidden()) cb->setChecked(true);
        }
        *batchUpdating = false;
        syncLiveSelection();
    });
    connect(clearAllBtn, &QPushButton::clicked, pop, [batchUpdating, rows, syncLiveSelection]() {
        *batchUpdating = true;
        for (const auto& [colName, cb] : *rows) {
            (void)colName;
            if (cb && !cb->isHidden()) cb->setChecked(false);
        }
        *batchUpdating = false;
        syncLiveSelection();
    });
    connect(searchEdit, &QLineEdit::textChanged, pop,
            [rows, emptyLbl, totalCols = commonColumns_.size(),
             refreshFooterAndLinks](const QString& q) {
                const QString needle = q.trimmed();
                int visibleCount = 0;
                for (const auto& [colName, cb] : *rows) {
                    (void)colName;
                    if (!cb) continue;
                    const bool match =
                        needle.isEmpty() || cb->text().contains(needle, Qt::CaseInsensitive);
                    cb->setVisible(match);
                    if (match) ++visibleCount;
                }
                if (totalCols == 0) {
                    emptyLbl->setText(QStringLiteral("暂无可选共同列"));
                    emptyLbl->setVisible(true);
                } else if (visibleCount == 0) {
                    emptyLbl->setText(QStringLiteral("无匹配列名"));
                    emptyLbl->setVisible(true);
                } else {
                    emptyLbl->setVisible(false);
                }
                refreshFooterAndLinks();
            });
    connect(pop, &AurryPopover::dismissed, pop, [self, pop]() {
        if (self && self->columnPickerPopover_ == pop) {
            self->columnPickerPopover_.clear();
        }
        pop->deleteLater();
    });

    refreshFooterAndLinks();
    pop->setContentWidget(content);
    pop->showAnchoredTo(anchor, Qt::BottomEdge, 4);
    searchEdit->setFocus(Qt::PopupFocusReason);
}

void TableDiffView::updatePickerButtonTexts() {
    QString keyLabel;
    if (selectedKeys_.empty()) {
        keyLabel = QStringLiteral("主键: 未选择");
    } else {
        QStringList ks;
        for (size_t i = 0; i < selectedKeys_.size() && i < 2; ++i) {
            ks << studio::toQ(selectedKeys_[i]);
        }
        QString s = ks.join(QStringLiteral(", "));
        if (selectedKeys_.size() > 2) s += QStringLiteral(" 等 %1 列").arg(selectedKeys_.size());
        keyLabel = QStringLiteral("主键: %1").arg(s);
    }

    QString compareLabel;
    if (selectedCompareCols_.empty()) {
        const int nonKeyCount = std::max(
            0, static_cast<int>(commonColumns_.size()) - static_cast<int>(selectedKeys_.size()));
        compareLabel = nonKeyCount > 0 ? QStringLiteral("对比列: %1 列").arg(nonKeyCount)
                                       : QStringLiteral("对比列: 全部");
    } else {
        compareLabel = QStringLiteral("对比列: %1 列").arg(selectedCompareCols_.size());
    }

    if (keyColsBtn_) {
        keyColsBtn_->setToolTip(keyLabel);
        if (compactButtons_) {
            keyColsBtn_->setText(QString());
        } else {
            keyColsBtn_->setText(keyLabel);
        }
    }
    if (compareColsBtn_) {
        compareColsBtn_->setToolTip(compareLabel);
        if (compactButtons_) {
            compareColsBtn_->setText(QString());
        } else {
            compareColsBtn_->setText(compareLabel);
        }
    }
}

void TableDiffView::updateOptionsIndicator() {
    const double tol = toleranceSpin_ ? toleranceSpin_->value() : 0.0;
    const bool ignWs = ignoreWsCheck_ && ignoreWsCheck_->isChecked();
    const bool ignCase = ignoreCaseCheck_ && ignoreCaseCheck_->isChecked();
    const bool hasCustom = (tol > 0.0) || ignWs || ignCase;

    if (optionsBtn_) {
        optionsBtn_->setHasActiveOptions(hasCustom);
        if (hasCustom) {
            QStringList activeBits;
            if (tol > 0.0) activeBits << QStringLiteral("容差 %1").arg(tol, 0, 'f', 4);
            if (ignWs) activeBits << QStringLiteral("忽略空白");
            if (ignCase) activeBits << QStringLiteral("忽略大小写");
            optionsBtn_->setToolTip(
                QStringLiteral("已启用比对选项: %1").arg(activeBits.join(QStringLiteral(" · "))));
        } else {
            optionsBtn_->setToolTip(QStringLiteral("设置数值容差、空白与大小写比对选项"));
        }
    }
    if (resetOptionsBtn_) {
        resetOptionsBtn_->setEnabled(hasCustom);
    }
}

void TableDiffView::showInlineBanner(const QString& text, bool isError) {
    infoIsError_ = isError;
    infoLabel_->setText(text);
    infoBanner_->setVisible(!text.isEmpty());
    applyTheme();
}

void TableDiffView::parseSummaryResult(const QueryResultTable& table) {
    lastSummary_ = TableDiffSummary{};
    if (table.rows.empty()) return;

    auto parseI64 = [](std::string_view s) -> int64_t {
        return parse_int64_ascii(s).value_or(0);
    };

    if (table.columns.size() >= 4 && table.rows.size() == 1) {
        for (size_t c = 0; c < table.columns.size() && c < table.rows[0].size(); ++c) {
            const std::string& cn = table.columns[c].name;
            const int64_t val = parseI64(table.rows[0][c].text);
            if (cn.find("total") != std::string::npos || cn.find("总") != std::string::npos) {
                lastSummary_.total_rows = val;
            } else if (cn.find("add") != std::string::npos || cn.find("新增") != std::string::npos) {
                lastSummary_.added_rows = val;
            } else if (cn.find("remov") != std::string::npos || cn.find("del") != std::string::npos ||
                       cn.find("删除") != std::string::npos) {
                lastSummary_.removed_rows = val;
            } else if (cn.find("unchang") != std::string::npos ||
                       cn.find("一致") != std::string::npos) {
                lastSummary_.unchanged_rows = val;
            } else if (cn.find("chang") != std::string::npos || cn.find("变更") != std::string::npos) {
                lastSummary_.changed_rows = val;
            }
        }
        if (lastSummary_.total_rows == 0) {
            lastSummary_.total_rows = lastSummary_.added_rows + lastSummary_.removed_rows +
                                      lastSummary_.changed_rows + lastSummary_.unchanged_rows;
        }
    } else {
        for (const auto& row : table.rows) {
            if (row.size() < 2) continue;
            const std::string& st = row[0].text;
            const int64_t cnt = parseI64(row[1].text);
            if (st == "新增") lastSummary_.added_rows = cnt;
            else if (st == "删除") lastSummary_.removed_rows = cnt;
            else if (st == "变更") lastSummary_.changed_rows = cnt;
            else if (st == "一致") lastSummary_.unchanged_rows = cnt;
        }
        lastSummary_.total_rows = lastSummary_.added_rows + lastSummary_.removed_rows +
                                  lastSummary_.changed_rows + lastSummary_.unchanged_rows;
    }
}

void TableDiffView::emitIdleIfFinished() {
    if (summaryRunning_ || gridRunning_) return;
    const QString summary = buildStatusSummaryText();
    emit statusMessageChanged(summary);
    emit queryRunningChanged(false, summary);
}

void TableDiffView::runDiff() {
    if (!engine_ || !compiler_) return;
    TableDiffSpec spec = currentSpec();
    if (spec.left_relation.empty() || spec.right_relation.empty()) {
        showInlineBanner(QStringLiteral("请先选择基准表和对比表。"), true);
        return;
    }
    if (spec.key_columns.empty()) {
        if (!hasCatalogSnapshot_) {
            pendingRunAfterCatalog_ = true;
            refreshRelations();
            return;
        }
        showInlineBanner(QStringLiteral("请至少选择一个共同列作为主键列。"), true);
        return;
    }
    if (spec.compare_columns.empty() && commonColumns_.empty() && !hasCatalogSnapshot_) {
        pendingRunAfterCatalog_ = true;
        refreshRelations();
        return;
    }

    TableDiffSpec summarySpec = spec;
    summarySpec.status_filter.clear();
    auto sumSqlRes = compiler_->compile_table_diff_summary(summarySpec);
    if (!sumSqlRes.has_value()) {
        const QString err = QStringLiteral("表对比编译失败: %1")
                                .arg(studio::toQ(sumSqlRes.error().full_message()));
        showInlineBanner(err, true);
        emit statusMessageChanged(err);
        emit queryRunningChanged(false, err);
        return;
    }

    auto diffSqlRes = compiler_->compile_table_diff(spec);
    if (!diffSqlRes.has_value()) {
        const QString err = QStringLiteral("表对比 SQL 生成失败: %1")
                                .arg(studio::toQ(diffSqlRes.error().full_message()));
        showInlineBanner(err, true);
        emit statusMessageChanged(err);
        emit queryRunningChanged(false, err);
        return;
    }

    // D9: 100% 全异步并行执行表对比汇总 + 明细网格（取消旧汇总，共享 "table_diff:" 通道前缀）
    scope_.cancelSub("summary");
    const uint64_t sumGen = scope_.nextGen("summary");
    summaryRunning_ = true;
    emit queryRunningChanged(true, QStringLiteral("表对比计算中…"));

    engine_->submit_query(
        QueryLane::Interactive, scope_.channel("summary"), sumSqlRes.value(), 100,
        scope_.bind<Result<QueryResultTable>>(
            "summary", sumGen, [this](Result<QueryResultTable> res) {
                summaryRunning_ = false;
                if (res.has_value()) {
                    parseSummaryResult(res.value());
                    updateKpiCards();
                } else if (res.error().code != ErrorCode::Cancelled) {
                    const QString detail = QStringLiteral("表对比汇总失败: %1")
                                               .arg(studio::toQ(res.error().full_message()));
                    showInlineBanner(detail, true);
                }
                emitIdleIfFinished();
            }));

    lastDiffSql_ = studio::toQ(diffSqlRes.value());
    diffGrid_->setAutoStretchColumns(true);
    diffGrid_->setInlineDataBarsEnabled(false);
    diffGrid_->setCompactHeaderMode(true);
    diffGrid_->setDiffHighlightMode(true);
    diffGrid_->setDiffMergedMode(mergedMode_);
    diffGrid_->setDiffOnlyChangedColumns(onlyChangedCols_);
    diffGrid_->setFrozenColumnCount(2 + static_cast<int>(spec.key_columns.size()));
    diffGrid_->setQuery(lastDiffSql_, QStringLiteral("table_diff:grid"));

    infoBanner_->setVisible(false);
    emit statusMessageChanged(buildStatusSummaryText());
}

void TableDiffView::setStatusFilter(const QString& status) {
    activeStatusFilter_ = status;
    updateKpiCards();
    if (!lastDiffSql_.isEmpty() && compiler_) {
        const auto spec = currentSpec();
        auto sqlRes = compiler_->compile_table_diff(spec);
        if (sqlRes.has_value()) {
            lastDiffSql_ = studio::toQ(sqlRes.value());
            diffGrid_->setQuery(lastDiffSql_, QStringLiteral("table_diff:grid"));
        }
        emit statusMessageChanged(buildStatusSummaryText());
    }
}

void TableDiffView::showFindBar() {
    if (diffGrid_) diffGrid_->showFindBar();
}

void TableDiffView::updateKpiCards() {
    if (ledgerStrip_) {
        ledgerStrip_->setSummaryAndFilter(lastSummary_, activeStatusFilter_);
    }
}

QString TableDiffView::buildStatusSummaryText() const {
    const QString leftName = leftCombo_ ? leftCombo_->currentText().trimmed() : QString();
    const QString rightName = rightCombo_ ? rightCombo_->currentText().trimmed() : QString();
    if (leftName.isEmpty() || rightName.isEmpty()) {
        return QStringLiteral("表对比 · 请选择基准表与对比表");
    }

    QStringList parts;
    parts << QStringLiteral("基准 %1 ⇄ 对比 %2").arg(leftName, rightName);

    if (!selectedKeys_.empty()) {
        QStringList ks;
        for (size_t i = 0; i < selectedKeys_.size() && i < 2; ++i) {
            ks << studio::toQ(selectedKeys_[i]);
        }
        QString keyStr = ks.join(QStringLiteral(", "));
        if (selectedKeys_.size() > 2) {
            keyStr += QStringLiteral(" 等 %1 列").arg(selectedKeys_.size());
        }
        parts << QStringLiteral("主键 %1").arg(keyStr);
    }

    if (!activeStatusFilter_.isEmpty()) {
        parts << QStringLiteral("筛选：仅%1").arg(activeStatusFilter_);
    }
    const double tol = toleranceSpin_ ? toleranceSpin_->value() : 0.0;
    if (tol > 0.0) {
        parts << QStringLiteral("容差 %1").arg(QString::number(tol, 'g', 6));
    }
    if (ignoreWsCheck_ && ignoreWsCheck_->isChecked()) {
        parts << QStringLiteral("忽略空白");
    }
    if (ignoreCaseCheck_ && ignoreCaseCheck_->isChecked()) {
        parts << QStringLiteral("忽略大小写");
    }
    return parts.join(QStringLiteral(" · "));
}

void TableDiffView::exportDiffResult() {
    if (lastDiffSql_.isEmpty()) {
        if (auto* toast = AurryToastHost::forWidget(this)) {
            toast->info(QStringLiteral("请先执行表对比，再导出对比结果。"));
        } else {
            showInlineBanner(QStringLiteral("请先执行表对比，再导出对比结果。"), false);
        }
        return;
    }
    emit exportRequested(lastDiffSql_, QStringLiteral("table_diff_result"));
}

void TableDiffView::applyTheme() {
    const auto& p = ThemeManager::instance().palette();

    commandBar_->setStyleSheet(
        QStringLiteral("QWidget#diffCommandBar { background:%1; border-bottom:1px solid %2; }"
                       "QFrame#diffCmdSep { background:%2; }"
                       "QPushButton[compactIcon=\"true\"] { padding:0px; }")
            .arg(p.bg_surface.name(), p.border_hairline.name()));

    if (optionsCard_) {
        optionsCard_->setStyleSheet(
            QStringLiteral(
                "QWidget#diffOptionsCard { background: transparent; }"
                "QFrame#diffOptRule { background: %1; border: none; }"
                "QPushButton[diffQuietLink=\"true\"] { background: transparent; color: %2; "
                "border: none; padding: 0px 4px; min-height: 0px; font-size: 12px; font-weight: 500; }"
                "QPushButton[diffQuietLink=\"true\"]:hover { color: %3; text-decoration: underline; }"
                "QPushButton[diffQuietLink=\"true\"]:disabled { color: %4; text-decoration: none; }")
                .arg(p.border_hairline.name(), p.text_secondary.name(),
                     p.accent.name(), p.text_faint.name()));
    }
    if (optionsIconLabel_) {
        optionsIconLabel_->setPixmap(
            renderIconPixmap(IconId::SlidersTune, p.text_secondary, 14, 1.55));
    }

    if (infoIsError_) {
        infoBanner_->setStyleSheet(
            QStringLiteral("QWidget#diffInfoBanner { background:%1; border-bottom:1px solid %2; }")
                .arg(p.semantic_removed_bg.name(), p.border_hairline.name()));
        infoLabel_->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; font-weight:500; background:transparent;")
                .arg(p.semantic_removed.name()));
    } else {
        infoBanner_->setStyleSheet(
            QStringLiteral("QWidget#diffInfoBanner { background:%1; border-bottom:1px solid %2; }")
                .arg(p.bg_subtle.name(), p.border_hairline.name()));
        infoLabel_->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; background:transparent;")
                .arg(p.text_muted.name()));
    }

    swapBtn_->setIcon(renderIcon(IconId::ArrowLeftRight, p.text_secondary, 14, 1.6));
    keyColsBtn_->setIcon(renderIcon(IconId::Key, p.text_secondary, 13, 1.55));
    compareColsBtn_->setIcon(renderIcon(IconId::Columns, p.text_secondary, 13, 1.55));
    optionsBtn_->setIcon(renderIcon(IconId::SlidersTune, p.text_secondary, 13, 1.55));
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 13, 1.55));
    runBtn_->setIcon(renderIcon(IconId::TableDiff, studio::primaryButtonFgColor(), 14, 1.65));

    if (ledgerStrip_) ledgerStrip_->update();
    if (optionsBtn_) optionsBtn_->update();
}

} // namespace aurry::ui
