#include "ui/studio/pipeline_panel.hpp"

#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace aurry::ui {

namespace {

// 带 1.5px 纵向连接时间线与圆形步骤节点的步骤容器（零噪音卡片 + 左侧 3px 靛蓝高亮条）
class TimelineStepRow : public QWidget {
public:
    TimelineStepRow(bool connectAbove,
                    bool connectBelow,
                    bool isActive,
                    bool isDisabled,
                    const QColor& nodeAccent,
                    const QString& nodeText,
                    std::function<void()> onClick,
                    QWidget* parent = nullptr)
        : QWidget(parent),
          connectAbove_(connectAbove),
          connectBelow_(connectBelow),
          isActive_(isActive),
          isDisabled_(isDisabled),
          nodeAccent_(nodeAccent),
          nodeText_(nodeText),
          onClick_(std::move(onClick)) {
        auto* outer = new QHBoxLayout(this);
        outer->setContentsMargins(24, 3, 2, 3);
        outer->setSpacing(0);

        card_ = new QFrame(this);
        card_->setProperty("card", true);
        card_->setProperty("active", isActive_);
        card_->setCursor(Qt::PointingHandCursor);
        studio::polishWidget(card_);
        outer->addWidget(card_, 1);
    }

    QFrame* card() const { return card_; }

protected:
    void paintEvent(QPaintEvent* event) override {
        QWidget::paintEvent(event);
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const int cx = 11;
        const int cy = 22;
        const int radius = 8;

        // 1.5px 纵向连接线
        QPen linePen(p.border_strong, 1.5);
        painter.setPen(linePen);
        if (connectAbove_) {
            painter.drawLine(QPointF(cx, 0), QPointF(cx, cy - radius - 2));
        }
        if (connectBelow_) {
            painter.drawLine(QPointF(cx, cy + radius + 2), QPointF(cx, height()));
        }

        // 时间线节点圆点
        QColor fill = isActive_ ? p.accent : p.bg_surface;
        QColor stroke = isActive_ ? p.accent : (isDisabled_ ? p.border_hairline : nodeAccent_);
        painter.setPen(QPen(stroke, isActive_ ? 1.5 : 1.4));
        painter.setBrush(fill);
        painter.drawEllipse(QPointF(cx, cy), radius, radius);

        if (!nodeText_.isEmpty()) {
            QFont f = ThemeManager::instance().monoFont(10, true);
            painter.setFont(f);
            painter.setPen(isActive_ ? QColor("#FFFFFF")
                                     : (isDisabled_ ? p.text_muted : p.text_secondary));
            painter.drawText(QRectF(cx - radius, cy - radius, radius * 2, radius * 2),
                             Qt::AlignCenter, nodeText_);
        }

        // 当前活跃步骤卡片左侧内嵌 3px 圆角靛蓝竖条（避免 Qt border-left+border-radius 弯角锯齿）
        if (isActive_ && card_) {
            const QRect cr = card_->geometry();
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.accent);
            painter.drawRoundedRect(QRectF(cr.left() + 1.0, cr.top() + 7.0, 3.0, cr.height() - 14.0),
                                    1.5, 1.5);
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onClick_) {
            onClick_();
        }
        QWidget::mousePressEvent(event);
    }

private:
    bool connectAbove_ = false;
    bool connectBelow_ = false;
    bool isActive_ = false;
    bool isDisabled_ = false;
    QColor nodeAccent_;
    QString nodeText_;
    std::function<void()> onClick_;
    QFrame* card_ = nullptr;
};

} // namespace

PipelinePanel::PipelinePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pipelinePanel"));
    setMinimumWidth(296);
    setMaximumWidth(400);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(12, 12, 12, 12);
    mainLay->setSpacing(10);

    // 顶部简洁栏：分析流水线 + 轻胶囊计数 + 深墨主按钮
    auto* hdr = new QHBoxLayout();
    hdr->setSpacing(6);
    titleLabel_ = new QLabel(QStringLiteral("分析流水线"), this);
    titleLabel_->setFont(ThemeManager::instance().uiFont(13, true));
    countBadge_ = new QLabel(QStringLiteral("0 步"), this);

    addStepBtn_ = new QPushButton(QStringLiteral("添加步骤"), this);
    addStepBtn_->setObjectName(QStringLiteral("addStepBtn"));
    addStepBtn_->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(addStepBtn_, "primary");

    addStepMenu_ = new QMenu(addStepBtn_);
    struct MenuItem {
        StepKind kind;
        const char* title;
    };
    const MenuItem items[] = {
        {StepKind::ColumnOps, "列管理与清洗（选列 · 重命名 · 转换 · 拆分）"},
        {StepKind::Filter, "条件筛选（嵌套逻辑 · 区间 · 批量 IN）"},
        {StepKind::ComputeWindow, "派生计算与可视化窗口函数"},
        {StepKind::AggregatePivot, "分组汇总与透视 / 逆透视"},
        {StepKind::JoinSetOp, "多表关联与集合运算（实时匹配率预警）"},
        {StepKind::DedupeSample, "去重、查重与可复现抽样"},
        {StepKind::SortSlice, "排序与切片（LIMIT · Top-N · Bottom-N）"},
        {StepKind::RawSql, "内联原生 SQL 节点（引用 _prev）"},
    };
    for (const auto& it : items) {
        auto* act = addStepMenu_->addAction(QString::fromUtf8(it.title));
        act->setData(static_cast<int>(it.kind));
        connect(act, &QAction::triggered, this, [this, k = it.kind]() {
            emit addStepRequested(k);
        });
    }
    addStepBtn_->setMenu(addStepMenu_);

    hdr->addWidget(titleLabel_);
    hdr->addWidget(countBadge_);
    hdr->addStretch(1);
    hdr->addWidget(addStepBtn_);
    mainLay->addLayout(hdr);

    // 纵向连接时间线滚动列表
    scrollArea_ = new QScrollArea(this);
    scrollArea_->setWidgetResizable(true);
    scrollArea_->setFrameShape(QFrame::NoFrame);
    scrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    cardsHost_ = new QWidget(scrollArea_);
    cardsHost_->setStyleSheet(QStringLiteral("background: transparent;"));
    cardsLayout_ = new QVBoxLayout(cardsHost_);
    cardsLayout_->setContentsMargins(0, 2, 2, 4);
    cardsLayout_->setSpacing(0);
    cardsLayout_->addStretch(1);
    scrollArea_->setWidget(cardsHost_);
    mainLay->addWidget(scrollArea_, 1);

    // 底部极简发丝分隔 + 可折叠 CTE SQL 预览代码卡
    auto* sqlDivider = new QFrame(this);
    sqlDivider->setFixedHeight(1);
    sqlDivider->setObjectName(QStringLiteral("pipelineDivider"));
    mainLay->addWidget(sqlDivider);

    auto* sqlHdr = new QHBoxLayout();
    sqlHdr->setSpacing(4);
    sqlToggleBtn_ = new QPushButton(QStringLiteral("SQL 预览"), this);
    sqlToggleBtn_->setCheckable(true);
    sqlToggleBtn_->setChecked(true);
    sqlToggleBtn_->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(sqlToggleBtn_, "ghost");

    copySqlBtn_ = new QPushButton(this);
    copySqlBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    copySqlBtn_->setFixedSize(26, 26);
    copySqlBtn_->setIconSize(QSize(14, 14));
    copySqlBtn_->setToolTip(QStringLiteral("复制完整 CTE SQL"));

    sendSqlBtn_ = new QPushButton(this);
    sendSqlBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    sendSqlBtn_->setFixedSize(26, 26);
    sendSqlBtn_->setIconSize(QSize(14, 14));
    sendSqlBtn_->setToolTip(QStringLiteral("在 SQL 工作台打开"));

    sqlHdr->addWidget(sqlToggleBtn_);
    sqlHdr->addStretch(1);
    sqlHdr->addWidget(copySqlBtn_);
    sqlHdr->addWidget(sendSqlBtn_);
    mainLay->addLayout(sqlHdr);

    sqlPreviewEdit_ = new QPlainTextEdit(this);
    sqlPreviewEdit_->setObjectName(QStringLiteral("sqlPreviewCode"));
    sqlPreviewEdit_->setReadOnly(true);
    sqlPreviewEdit_->setFont(ThemeManager::instance().monoFont(11.5));
    sqlPreviewEdit_->setMinimumHeight(124);
    sqlPreviewEdit_->setMaximumHeight(196);
    sqlPreviewEdit_->setLineWrapMode(QPlainTextEdit::NoWrap);
    sqlHighlighter_ = new DuckDbSqlHighlighter(sqlPreviewEdit_->document());
    mainLay->addWidget(sqlPreviewEdit_);

    connect(sqlToggleBtn_, &QPushButton::toggled, this, [this](bool expanded) {
        const auto& p = ThemeManager::instance().palette();
        sqlToggleBtn_->setIcon(
            renderIcon(expanded ? IconId::ChevronDown : IconId::ChevronRight, p.text_secondary, 13, 1.6));
        sqlPreviewEdit_->setVisible(expanded);
    });
    connect(copySqlBtn_, &QPushButton::clicked, this, [this]() {
        if (auto* cb = QApplication::clipboard()) {
            cb->setText(sqlPreviewEdit_->toPlainText());
        }
    });
    connect(sendSqlBtn_, &QPushButton::clicked, this, [this]() {
        const QString sql = sqlPreviewEdit_->toPlainText().trimmed();
        if (!sql.isEmpty()) {
            emit sendSqlToWorkbenchRequested(sql);
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    applyTheme();
}

void PipelinePanel::setPipeline(const PipelineDef& pipeline, int activePreviewStep,
                                const QString& compiledSql) {
    pipeline_ = pipeline;
    activePreviewStep_ = activePreviewStep;
    displayedSteps_ = static_cast<int>(pipeline_.steps.size());
    countBadge_->setText(QStringLiteral("%1 步").arg(pipeline_.steps.size()));
    sqlPreviewEdit_->setPlainText(compiledSql);
    rebuildCards();
}

void PipelinePanel::clear() {
    pipeline_ = PipelineDef{};
    activePreviewStep_ = kPreviewAllSteps;
    displayedSteps_ = 0;
    countBadge_->setText(QStringLiteral("0 步"));
    sqlPreviewEdit_->clear();
    rebuildCards();
}

QString PipelinePanel::previewSql() const {
    return sqlPreviewEdit_->toPlainText();
}

void PipelinePanel::rebuildCards() {
    while (QLayoutItem* item = cardsLayout_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }

    const auto& p = ThemeManager::instance().palette();
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);
    const int stepCount = static_cast<int>(pipeline_.steps.size());
    const bool isSourcePreview = (activePreviewStep_ == kPreviewSourceOnly) || (stepCount == 0);
    const int effectivePreview =
        isSourcePreview ? -1
                        : ((activePreviewStep_ < 0 || activePreviewStep_ >= stepCount)
                               ? (stepCount - 1)
                               : activePreviewStep_);

    auto makeMiniIconBtn = [&](IconId icon, const QString& tip, QWidget* parent,
                               const QColor& col = QColor()) {
        auto* b = new QPushButton(parent);
        b->setProperty("stepIcon", true);
        b->setFixedSize(22, 22);
        b->setIconSize(QSize(13, 13));
        b->setIcon(renderIcon(icon, col.isValid() ? col : p.text_muted, 13, 1.55));
        b->setToolTip(tip);
        return b;
    };

    // 起点：数据源节点
    if (!pipeline_.source_relation.empty()) {
        auto* srcRow = new TimelineStepRow(
            false, stepCount > 0, isSourcePreview, false, p.text_secondary, QStringLiteral("源"),
            [this]() { emit previewStepSelected(kPreviewSourceOnly); }, cardsHost_);

        auto* lay = new QHBoxLayout(srcRow->card());
        lay->setContentsMargins(10, 8, 10, 8);
        lay->setSpacing(8);

        auto* iconLbl = new QLabel(srcRow->card());
        iconLbl->setFixedSize(16, 16);
        iconLbl->setPixmap(renderIconPixmap(IconId::Database,
                                            isSourcePreview ? p.accent : p.text_secondary, 15, 1.55));

        auto* info = new QVBoxLayout();
        info->setSpacing(1);
        auto* nameLbl = new QLabel(studio::toQ(pipeline_.source_relation), srcRow->card());
        nameLbl->setFont(ThemeManager::instance().uiFont(12, true));
        auto* subLbl = new QLabel(
            isSourcePreview ? QStringLiteral("正在预览原始数据源")
                            : QStringLiteral("原始数据源 · 点击可时间旅行"),
            srcRow->card());
        subLbl->setStyleSheet(
            QStringLiteral("color:%1; font-size:11px; background:transparent;")
                .arg(isSourcePreview ? p.accent.name() : p.text_muted.name()));
        info->addWidget(nameLbl);
        info->addWidget(subLbl);

        lay->addWidget(iconLbl, 0, Qt::AlignVCenter);
        lay->addLayout(info, 1);
        cardsLayout_->addWidget(srcRow);
    }

    // 有序步骤节点（极简无噪卡片 + 右上角纯矢量微图标组）
    for (int i = 0; i < stepCount; ++i) {
        const auto& step = pipeline_.steps[static_cast<size_t>(i)];
        const bool isActivePreview = (effectivePreview == i);
        const bool isAfterPreview = (i > effectivePreview);
        const bool dimmed = (!step.enabled || isAfterPreview);
        const QColor stepColor = studio::accentForStepKind(step.kind, dark);

        auto* row = new TimelineStepRow(
            true, i + 1 < stepCount, isActivePreview, dimmed, stepColor, QString::number(i + 1),
            [this, i]() { emit previewStepSelected(i); }, cardsHost_);

        auto* vLay = new QVBoxLayout(row->card());
        vLay->setContentsMargins(12, 8, 8, 8);
        vLay->setSpacing(4);

        // 顶行：启用复选框 + 矢量步骤图标 + 类型微标签 + 右侧纯图标操作组
        auto* topRow = new QHBoxLayout();
        topRow->setSpacing(4);

        auto* enableBox = new QCheckBox(row->card());
        enableBox->setChecked(step.enabled);
        enableBox->setToolTip(QStringLiteral("启用或暂时禁用此步骤"));
        connect(enableBox, &QCheckBox::toggled, this,
                [this, i](bool on) { emit toggleStepEnabledRequested(i, on); });

        auto* kindIcon = new QLabel(row->card());
        kindIcon->setFixedSize(15, 15);
        kindIcon->setPixmap(renderIconPixmap(studio::iconForStepKind(step.kind),
                                             dimmed ? p.text_muted : stepColor, 14, 1.55));

        auto* kindLbl = new QLabel(studio::toQ(step_kind_label_zh(step.kind)), row->card());
        kindLbl->setStyleSheet(
            QStringLiteral("color:%1; font-size:11px; font-weight:600; background:transparent;")
                .arg(dimmed ? p.text_muted.name() : stepColor.name()));

        topRow->addWidget(enableBox);
        topRow->addWidget(kindIcon);
        topRow->addWidget(kindLbl);
        topRow->addStretch(1);

        // 紧凑矢量操作图标（替代旧版吵闹文字按钮行！）
        auto* upBtn = makeMiniIconBtn(IconId::ArrowUp, QStringLiteral("上移此步骤"), row->card());
        upBtn->setEnabled(i > 0);
        auto* dnBtn = makeMiniIconBtn(IconId::ArrowDown, QStringLiteral("下移此步骤"), row->card());
        dnBtn->setEnabled(i + 1 < stepCount);
        auto* editBtn = makeMiniIconBtn(IconId::Edit, QStringLiteral("编辑步骤配置"), row->card());
        auto* branchBtn =
            makeMiniIconBtn(IconId::Branch, QStringLiteral("从此步分支新建工作表"), row->card());
        auto* delBtn =
            makeMiniIconBtn(IconId::Trash, QStringLiteral("删除此步骤"), row->card());

        connect(upBtn, &QPushButton::clicked, this,
                [this, i]() { emit moveStepRequested(i, i - 1); });
        connect(dnBtn, &QPushButton::clicked, this,
                [this, i]() { emit moveStepRequested(i, i + 1); });
        connect(editBtn, &QPushButton::clicked, this,
                [this, i]() { emit editStepRequested(i); });
        connect(branchBtn, &QPushButton::clicked, this,
                [this, i]() { emit branchSheetRequested(i); });
        connect(delBtn, &QPushButton::clicked, this,
                [this, i]() { emit deleteStepRequested(i); });

        topRow->addWidget(upBtn);
        topRow->addWidget(dnBtn);
        topRow->addWidget(editBtn);
        topRow->addWidget(branchBtn);
        topRow->addWidget(delBtn);
        vLay->addLayout(topRow);

        // 标题行（若处于中间步时间旅行则右侧附微标签）
        auto* titleRow = new QHBoxLayout();
        titleRow->setSpacing(6);
        const QString titleText = step.label.empty()
                                      ? studio::toQ(step_kind_label_zh(step.kind))
                                      : studio::toQ(step.label);
        auto* labelLbl = new QLabel(titleText, row->card());
        labelLbl->setFont(ThemeManager::instance().uiFont(12, true));
        labelLbl->setWordWrap(true);
        if (dimmed) {
            labelLbl->setStyleSheet(
                QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        }
        titleRow->addWidget(labelLbl, 1);

        if (isActivePreview && i < stepCount - 1) {
            auto* ttLbl = new QLabel(QStringLiteral("时间旅行"), row->card());
            ttLbl->setStyleSheet(
                QStringLiteral("background:%1; color:%2; border-radius:4px; padding:1px 5px; "
                               "font-size:10px; font-weight:600;")
                    .arg(p.semantic_changed_bg.name(), p.semantic_changed.name()));
            titleRow->addWidget(ttLbl, 0, Qt::AlignTop);
        }
        vLay->addLayout(titleRow);

        // 精简摘要副标题
        auto* subLbl = new QLabel(studio::describeStepSummary(step), row->card());
        subLbl->setWordWrap(true);
        subLbl->setStyleSheet(
            QStringLiteral("color:%1; font-size:11px; background:transparent;")
                .arg(dimmed ? p.text_muted.name() : p.text_secondary.name()));
        vLay->addWidget(subLbl);

        cardsLayout_->addWidget(row);
    }

    if (stepCount == 0 && !pipeline_.source_relation.empty()) {
        auto* emptyHint = new QLabel(
            QStringLiteral("尚未添加分析步骤。\n点击右上角「添加步骤」或在表格列头右键快速筛选与排序。"),
            cardsHost_);
        emptyHint->setWordWrap(true);
        emptyHint->setAlignment(Qt::AlignCenter);
        emptyHint->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; padding:24px 12px; background:transparent;")
                .arg(p.text_muted.name()));
        cardsLayout_->addWidget(emptyHint);
    }

    cardsLayout_->addStretch(1);
}

void PipelinePanel::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);

    countBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; border-radius:9px; padding:2px 8px; "
                       "font-size:11px; font-weight:600;")
            .arg(p.bg_subtle.name(), p.text_secondary.name()));

    addStepBtn_->setIcon(renderIcon(IconId::Plus, studio::primaryButtonFgColor(), 13, 1.8));
    if (addStepMenu_) {
        for (QAction* act : addStepMenu_->actions()) {
            auto k = static_cast<StepKind>(act->data().toInt());
            act->setIcon(renderIcon(studio::iconForStepKind(k),
                                    studio::accentForStepKind(k, dark), 14, 1.55));
        }
    }

    if (auto* div = findChild<QFrame*>(QStringLiteral("pipelineDivider"))) {
        div->setStyleSheet(QStringLiteral("background:%1;").arg(p.border_hairline.name()));
    }
    sqlToggleBtn_->setIcon(renderIcon(
        sqlToggleBtn_->isChecked() ? IconId::ChevronDown : IconId::ChevronRight,
        p.text_secondary, 13, 1.6));
    copySqlBtn_->setIcon(renderIcon(IconId::Copy, p.text_secondary, 14, 1.55));
    sendSqlBtn_->setIcon(renderIcon(IconId::SqlTerminal, p.text_secondary, 14, 1.55));

    rebuildCards();
}

} // namespace aurry::ui
