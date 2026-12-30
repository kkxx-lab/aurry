#include "ui/studio/pipeline_panel.hpp"

#include "ui/common/hidpi_paint.hpp"
#include "ui/grid/column_profile_drawer.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEnterEvent>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace aurry::ui {

namespace {

void populateStepKindMenu(QMenu* menu, const std::function<void(StepKind)>& onPick) {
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
        auto* act = menu->addAction(QString::fromUtf8(it.title));
        act->setData(static_cast<int>(it.kind));
        QObject::connect(act, &QAction::triggered, menu, [onPick, k = it.kind]() {
            if (onPick) onPick(k);
        });
    }
}

void refreshStepMenuIcons(QMenu* menu) {
    if (!menu) return;
    const auto& p = ThemeManager::instance().palette();
    for (QAction* act : menu->actions()) {
        auto k = static_cast<StepKind>(act->data().toInt());
        act->setIcon(renderIcon(studio::iconForStepKind(k), p.text_secondary, 14, 1.55));
    }
}

// 从编译后的 WITH CTE SQL 中提取指定 CTE 块（例如 "step_2" 或 "_src"）
QString extractNamedCteBody(const QString& fullSql, const QString& cteName) {
    if (fullSql.trimmed().isEmpty() || cteName.isEmpty()) return {};
    const QString needle = cteName + QStringLiteral(" AS (");
    const qsizetype idx = fullSql.indexOf(needle, 0, Qt::CaseInsensitive);
    if (idx < 0) return {};

    const qsizetype openParen = idx + needle.size() - 1;
    int depth = 0;
    bool inSingle = false;
    bool inDouble = false;
    qsizetype closeParen = -1;
    const qsizetype n = fullSql.size();

    for (qsizetype i = openParen; i < n; ++i) {
        const QChar ch = fullSql[i];
        if (inSingle) {
            if (ch == QLatin1Char('\'')) {
                if (i + 1 < n && fullSql[i + 1] == QLatin1Char('\'')) ++i;
                else inSingle = false;
            }
            continue;
        }
        if (inDouble) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < n && fullSql[i + 1] == QLatin1Char('"')) ++i;
                else inDouble = false;
            }
            continue;
        }
        if (ch == QLatin1Char('\'')) {
            inSingle = true;
            continue;
        }
        if (ch == QLatin1Char('"')) {
            inDouble = true;
            continue;
        }
        if (ch == QLatin1Char('(')) {
            ++depth;
        } else if (ch == QLatin1Char(')')) {
            --depth;
            if (depth == 0) {
                closeParen = i;
                break;
            }
        }
    }

    if (closeParen <= openParen) return {};
    QString raw = fullSql.mid(openParen + 1, closeParen - openParen - 1).trimmed();
    if (raw.isEmpty()) return {};

    // 去除统一公共缩进，使嵌入式预览整齐易读
    const QStringList lines = raw.split(QLatin1Char('\n'));
    int minIndent = 1000;
    for (int i = 1; i < lines.size(); ++i) {
        const QString& ln = lines[i];
        if (ln.trimmed().isEmpty()) continue;
        int sp = 0;
        while (sp < ln.size() && ln[sp] == QLatin1Char(' ')) ++sp;
        minIndent = std::min(minIndent, sp);
    }
    if (minIndent > 0 && minIndent < 1000) {
        QStringList out;
        out.reserve(lines.size());
        out.append(lines.first().trimmed());
        for (int i = 1; i < lines.size(); ++i) {
            const QString& ln = lines[i];
            if (ln.size() >= minIndent) out.append(ln.mid(minIndent));
            else out.append(ln.trimmed());
        }
        return out.join(QLatin1Char('\n'));
    }
    return raw;
}

std::vector<std::pair<QString, QString>> buildStructuredStepParams(const PipelineStep& step) {
    std::vector<std::pair<QString, QString>> rows;
    rows.emplace_back(QStringLiteral("步骤类型"), studio::toQ(step_kind_label_zh(step.kind)));

    switch (step.kind) {
        case StepKind::ColumnOps: {
            const auto& s = std::get<ColumnOpsSpec>(step.spec);
            if (!s.selected_columns.empty()) {
                QStringList cols;
                for (size_t i = 0; i < s.selected_columns.size() && i < 5; ++i) {
                    cols << studio::toQ(s.selected_columns[i]);
                }
                if (s.selected_columns.size() > 5) {
                    cols << QStringLiteral("等 %1 列").arg(s.selected_columns.size());
                }
                rows.emplace_back(QStringLiteral("保留字段"), cols.join(QStringLiteral(" · ")));
            }
            if (!s.hidden_columns.empty()) {
                QStringList cols;
                for (const auto& c : s.hidden_columns) cols << studio::toQ(c);
                rows.emplace_back(QStringLiteral("隐藏字段"), cols.join(QStringLiteral(", ")));
            }
            if (!s.actions.empty()) {
                QStringList acts;
                for (size_t i = 0; i < s.actions.size() && i < 3; ++i) {
                    acts << QStringLiteral("%1 (%2)")
                                .arg(studio::columnActionLabelZh(s.actions[i].op),
                                     studio::toQ(s.actions[i].column));
                }
                if (s.actions.size() > 3) {
                    acts << QStringLiteral("共 %1 项").arg(s.actions.size());
                }
                rows.emplace_back(QStringLiteral("字段清洗"), acts.join(QStringLiteral("；")));
            }
            break;
        }
        case StepKind::Filter: {
            const auto& s = std::get<FilterSpec>(step.spec);
            const QString logicTxt =
                (s.root.logic == LogicOp::And)
                    ? (s.root.negate ? QStringLiteral("取反 (NOT AND)") : QStringLiteral("满足全部 (AND)"))
                    : (s.root.negate ? QStringLiteral("取反 (NOT OR)") : QStringLiteral("满足任一 (OR)"));
            rows.emplace_back(QStringLiteral("组合逻辑"), logicTxt);
            rows.emplace_back(QStringLiteral("筛选条件"), studio::summarizeFilterNode(s.root));
            break;
        }
        case StepKind::ComputeWindow: {
            const auto& s = std::get<ComputeWindowSpec>(step.spec);
            QStringList outCols;
            QStringList details;
            for (const auto& it : s.items) {
                outCols << studio::toQ(it.output_column);
                if (it.mode == ComputeMode::Window) {
                    QString part = it.partition_by.empty()
                                       ? QStringLiteral("全表分区")
                                       : QStringLiteral("按 %1 分区")
                                             .arg(studio::toQ(it.partition_by.front()));
                    details << QStringLiteral("%1：%2 (%3)")
                                   .arg(studio::toQ(it.output_column),
                                        studio::windowFuncLabelZh(it.window_func).section(' ', 0, 0),
                                        part);
                } else if (it.mode == ComputeMode::Expression) {
                    details << QStringLiteral("%1 = %2")
                                   .arg(studio::toQ(it.output_column), studio::toQ(it.expression));
                } else {
                    details << QStringLiteral("%1 (CASE 条件映射)")
                                   .arg(studio::toQ(it.output_column));
                }
            }
            if (!outCols.isEmpty()) {
                rows.emplace_back(QStringLiteral("派生输出"),
                                  QStringLiteral("%1 列 · %2")
                                      .arg(outCols.size())
                                      .arg(outCols.join(QStringLiteral(", "))));
            }
            if (!details.isEmpty()) {
                rows.emplace_back(QStringLiteral("计算规则"), details.join(QStringLiteral("；")));
            }
            break;
        }
        case StepKind::AggregatePivot: {
            const auto& s = std::get<AggregatePivotSpec>(step.spec);
            if (s.mode == AggregateMode::Pivot) {
                rows.emplace_back(QStringLiteral("透视方式"),
                                  QStringLiteral("列透视 [%1]").arg(studio::toQ(s.pivot.pivot_column)));
                if (!s.pivot.aggregations.empty()) {
                    QStringList pMetrics;
                    for (size_t i = 0; i < s.pivot.aggregations.size() && i < 3; ++i) {
                        const auto& a = s.pivot.aggregations[i];
                        pMetrics << (a.alias.empty()
                                         ? studio::aggFuncLabelZh(a.func).section(' ', 0, 0)
                                         : studio::toQ(a.alias));
                    }
                    rows.emplace_back(QStringLiteral("透视指标"),
                                      QStringLiteral("%1 项 · %2")
                                          .arg(s.pivot.aggregations.size())
                                          .arg(pMetrics.join(QStringLiteral(", "))));
                } else {
                    rows.emplace_back(QStringLiteral("统计值列"), studio::toQ(s.pivot.value_column));
                }
            } else if (s.mode == AggregateMode::Unpivot) {
                rows.emplace_back(QStringLiteral("逆透视列"),
                                  QStringLiteral("%1 列 → %2 / %3")
                                      .arg(s.unpivot.unpivot_columns.size())
                                      .arg(studio::toQ(s.unpivot.name_column),
                                           studio::toQ(s.unpivot.value_column)));
            } else {
                QStringList grps;
                for (const auto& g : s.group_by) grps << studio::toQ(g);
                rows.emplace_back(QStringLiteral("分组维度"),
                                  grps.isEmpty() ? QStringLiteral("全表汇总")
                                                 : grps.join(QStringLiteral(" · ")));
                QStringList aggs;
                for (size_t i = 0; i < s.aggregations.size() && i < 3; ++i) {
                    const auto& a = s.aggregations[i];
                    aggs << (a.alias.empty()
                                 ? studio::aggFuncLabelZh(a.func).section(' ', 0, 0)
                                 : studio::toQ(a.alias));
                }
                rows.emplace_back(QStringLiteral("汇总指标"),
                                  QStringLiteral("%1 项%2%3")
                                      .arg(s.aggregations.size())
                                      .arg(aggs.isEmpty() ? QString() : QStringLiteral(" · ") + aggs.join(QStringLiteral(", ")))
                                      .arg(s.rollup ? QStringLiteral(" · 含小计") : QString()));
            }
            break;
        }
        case StepKind::JoinSetOp: {
            const auto& s = std::get<JoinSetOpSpec>(step.spec);
            rows.emplace_back(QStringLiteral("目标数据表"), studio::toQ(s.right_source));
            if (s.mode == JoinSetMode::SetOp) {
                rows.emplace_back(QStringLiteral("集合运算"), studio::setOpLabelZh(s.set_op));
            } else {
                rows.emplace_back(QStringLiteral("连接方式"),
                                  studio::joinTypeLabelZh(s.join_type).section(' ', 0, 0));
                QStringList ks;
                for (const auto& kp : s.keys) {
                    ks << QStringLiteral("%1 = %2").arg(studio::toQ(kp.left_column),
                                                        studio::toQ(kp.right_column));
                }
                if (!ks.isEmpty()) {
                    rows.emplace_back(QStringLiteral("关联主键"), ks.join(QStringLiteral(" · ")));
                }
            }
            break;
        }
        case StepKind::DedupeSample: {
            const auto& s = std::get<DedupeSampleSpec>(step.spec);
            rows.emplace_back(QStringLiteral("执行摘要"), studio::describeStepSummary(step));
            if (!s.key_columns.empty()) {
                QStringList ks;
                for (const auto& k : s.key_columns) ks << studio::toQ(k);
                rows.emplace_back(QStringLiteral("依据字段"), ks.join(QStringLiteral(", ")));
            }
            break;
        }
        case StepKind::SortSlice: {
            const auto& s = std::get<SortSliceSpec>(step.spec);
            QStringList ks;
            for (const auto& k : s.sort_keys) {
                ks << QStringLiteral("%1 %2")
                          .arg(studio::toQ(k.column),
                               k.ascending ? QStringLiteral("升序 ↑") : QStringLiteral("降序 ↓"));
            }
            rows.emplace_back(QStringLiteral("排序规则"),
                              ks.isEmpty() ? QStringLiteral("保持原序") : ks.join(QStringLiteral(" · ")));
            QString sliceTxt = QStringLiteral("保留全部行");
            if (s.slice_mode == SliceMode::LimitOffset) {
                sliceTxt = QStringLiteral("取前 %1 行 (偏移 %2)").arg(s.limit).arg(s.offset);
            } else if (s.slice_mode == SliceMode::TopN) {
                sliceTxt = QStringLiteral("Top %1").arg(s.limit);
            } else if (s.slice_mode == SliceMode::BottomN) {
                sliceTxt = QStringLiteral("Bottom %1").arg(s.limit);
            }
            if (!s.partition_by.empty() && s.slice_mode != SliceMode::None) {
                QStringList parts;
                for (const auto& p : s.partition_by) parts << studio::toQ(p);
                sliceTxt = QStringLiteral("每组 [%1] %2").arg(parts.join(QStringLiteral(", ")), sliceTxt);
            }
            rows.emplace_back(QStringLiteral("结果切片"), sliceTxt);
            break;
        }
        case StepKind::RawSql: {
            rows.emplace_back(QStringLiteral("SQL 摘要"), studio::describeStepSummary(step));
            break;
        }
    }
    return rows;
}

// ============================================================================
// PipelineRibbon 内部现代精工 26px 步骤芯片（ZERO 彩条/粗蓝框；活跃态玄墨/陶瓷反白胶囊）
// ============================================================================

class RibbonStepChip final : public QWidget {
public:
    RibbonStepChip(const QString& text,
                   const QString& tooltip,
                   int stepIndexNumber, // <= 0 表示无序号（例如源表或折叠芯片）
                   std::optional<IconId> leadingIcon,
                   bool isActive,
                   bool isDimmed,
                   bool dashedBorder,
                   std::function<void()> onClick,
                   std::function<void()> onDoubleClick = {},
                   std::function<void(const QPoint&)> onContextMenu = {},
                   QWidget* parent = nullptr,
                   bool isEditing = false,
                   int minReadableFloor = 68)
        : QWidget(parent),
          text_(text),
          stepIndexNumber_(stepIndexNumber),
          leadingIcon_(leadingIcon),
          isActive_(isActive),
          isDimmed_(isDimmed),
          dashedBorder_(dashedBorder),
          isEditing_(isEditing),
          onClick_(std::move(onClick)),
          onDoubleClick_(std::move(onDoubleClick)),
          onContextMenu_(std::move(onContextMenu)) {
        setToolTip(tooltip);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(26);
        setAttribute(Qt::WA_Hover, true);

        QFont f = ThemeManager::instance().uiFont(13, (isActive_ || isEditing_) ? QFont::DemiBold : QFont::Normal);
        QFontMetrics fm(f);
        int prefixW = isEditing_ ? 10 : 0;
        if (leadingIcon_.has_value()) {
            prefixW += text_.isEmpty() ? 13 : 18;
        } else if (stepIndexNumber_ > 0) {
            QFont idxF = ThemeManager::instance().monoFont(11.0, true);
            prefixW += QFontMetrics(idxF).horizontalAdvance(QString::number(stepIndexNumber_)) + 8;
        }
        if (text_.isEmpty() && leadingIcon_.has_value()) {
            naturalW_ = 28;
            minW_ = 28;
        } else {
            naturalW_ = std::clamp(18 + prefixW + fm.horizontalAdvance(text_), 52, 208);
            minW_ = std::min(naturalW_, std::max(52, minReadableFloor));
        }
        setMinimumWidth(minW_);
        setMaximumWidth(naturalW_);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    }

    void setCallbacks(std::function<void()> onClick,
                      std::function<void()> onDoubleClick = {},
                      std::function<void(const QPoint&)> onContextMenu = {}) {
        onClick_ = std::move(onClick);
        onDoubleClick_ = std::move(onDoubleClick);
        onContextMenu_ = std::move(onContextMenu);
    }

    [[nodiscard]] QSize sizeHint() const override { return QSize(naturalW_, 26); }
    [[nodiscard]] QSize minimumSizeHint() const override { return QSize(minW_, 26); }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);

        if (isDimmed_) {
            painter.setOpacity(0.45);
        }

        const qreal dpr = painterDpr(painter);
        const QRectF r = snapStrokeRect(QRectF(rect()), dpr, 1.0);

        // v5 Direction 2A Zero-Stripe Chip Grammar:
        // - Editing in right drawer: soft accent_subtle capsule + 1px border_accent + 5px Cobalt dot
        // - Active preview step: crisp Monochrome Obsidian/Chalk inverted capsule (zero loud blue box!)
        // - Resting step: calm bg_subtle -> bg_hover with whisper hairline border
        const bool invertedActive = isActive_ && !isEditing_;
        const QColor fill = isEditing_
                                ? p.accent_subtle
                                : (invertedActive ? p.primary_bg
                                                  : (hovered_ ? p.bg_hover : p.bg_subtle));
        const QColor border = isEditing_
                                  ? p.border_accent
                                  : (invertedActive
                                         ? p.primary_border
                                         : (dashedBorder_
                                                ? p.border_control
                                                : (hovered_ ? p.border_control : p.border_hairline)));
        QPen pen(border, 1.0);
        if (dashedBorder_ && !isActive_ && !isEditing_) {
            pen.setStyle(Qt::CustomDashLine);
            pen.setDashPattern({3.0, 3.0});
        }
        painter.setPen(pen);
        painter.setBrush(fill);
        painter.drawRoundedRect(r, 6.0, 6.0);

        if (text_.isEmpty() && leadingIcon_.has_value()) {
            const QColor ic = invertedActive ? p.primary_fg
                                             : (hovered_ ? p.text_primary : p.text_secondary);
            const QPixmap pm = renderIconPixmap(*leadingIcon_, ic, 13, 1.65, dpr);
            painter.drawPixmap((width() - 13) / 2, (height() - 13) / 2, pm);
            return;
        }

        int x = 9;
        if (isEditing_) {
            painter.save();
            painter.setPen(Qt::NoPen);
            painter.setBrush(p.accent);
            painter.drawEllipse(QPointF(x + 2.5, height() * 0.5), 2.5, 2.5);
            painter.restore();
            x += 10;
        }
        if (leadingIcon_.has_value()) {
            const QColor ic = invertedActive ? p.primary_fg
                                             : (isEditing_ ? p.accent : p.text_secondary);
            const QPixmap pm = renderIconPixmap(*leadingIcon_, ic, 13, 1.55, dpr);
            painter.drawPixmap(x, (height() - 13) / 2, pm);
            x += 17;
        } else if (stepIndexNumber_ > 0) {
            QFont idxF = ThemeManager::instance().monoFont(11.0, true);
            const QString numStr = QString::number(stepIndexNumber_);
            const int numW = QFontMetrics(idxF).horizontalAdvance(numStr);
            painter.setFont(idxF);
            QColor numCol = p.text_muted;
            if (invertedActive) {
                numCol = p.primary_fg;
                numCol.setAlphaF(0.72);
            } else if (isEditing_) {
                numCol = p.accent;
            }
            painter.setPen(numCol);
            painter.drawText(QRect(x, 0, numW + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, numStr);
            x += numW + 7;
        }

        QFont f = ThemeManager::instance().uiFont(13, (isActive_ || isEditing_) ? QFont::DemiBold : QFont::Normal);
        painter.setFont(f);
        const QColor fg = invertedActive
                              ? p.primary_fg
                              : (isEditing_ ? p.text_primary
                                            : (isDimmed_ ? p.text_muted : p.text_primary));
        painter.setPen(fg);
        const int avail = std::max(14, width() - x - 9);
        const QString elided = QFontMetrics(f).elidedText(text_, Qt::ElideRight, avail);
        painter.drawText(QRect(x, 0, avail, height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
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
    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onDoubleClick_) {
            onDoubleClick_();
            return;
        }
        QWidget::mouseDoubleClickEvent(e);
    }
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (onContextMenu_) {
            onContextMenu_(e->globalPos());
            return;
        }
        QWidget::contextMenuEvent(e);
    }

private:
    QString text_;
    int naturalW_ = 96;
    int minW_ = 68;
    int stepIndexNumber_ = 0;
    std::optional<IconId> leadingIcon_;
    bool isActive_ = false;
    bool isDimmed_ = false;
    bool dashedBorder_ = false;
    bool isEditing_ = false;
    bool hovered_ = false;
    std::function<void()> onClick_;
    std::function<void()> onDoubleClick_;
    std::function<void(const QPoint&)> onContextMenu_;
};

// 下钻按钮（上下文可钻取时高亮，附着维度层级时绘制精致 5px 普鲁士蓝指示点）
class DrillMenuButton final : public QPushButton {
public:
    explicit DrillMenuButton(QWidget* parent = nullptr) : QPushButton(QStringLiteral("下钻"), parent) {
        setProperty("ribbonAction", true);
        setFixedHeight(26);
        setIconSize(QSize(13, 13));
        setCursor(Qt::PointingHandCursor);
    }

    void setHasActiveHierarchy(bool active) {
        if (active_ != active) {
            active_ = active;
            update();
        }
    }

    void setDrillableContext(bool drillable) {
        if (drillable_ != drillable) {
            drillable_ = drillable;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent* e) override {
        QPushButton::paintEvent(e);
        if (!active_ && !drillable_) return;
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(active_ ? p.accent : p.text_muted);
        painter.drawEllipse(QPointF(width() - 6.0, 6.5), active_ ? 2.8 : 2.1, active_ ? 2.8 : 2.1);
    }

private:
    bool active_ = false;
    bool drillable_ = false;
};

// ============================================================================
// 紧凑 54px 时间线步骤卡片（消除双重圆点 ✓• bug；编号圆圈 + 复选框 + 13px标题 + 12px摘要 + 悬停微动作）
// ============================================================================

class CompactTimelineStepRow final : public QWidget {
public:
    CompactTimelineStepRow(bool connectAbove,
                           bool connectBelow,
                           bool isActive,
                           bool isDimmed,
                           int stepNumber,
                           std::function<void()> onClick,
                           std::function<void()> onDoubleClick,
                           QWidget* parent = nullptr)
        : QWidget(parent),
          connectAbove_(connectAbove),
          connectBelow_(connectBelow),
          isActive_(isActive),
          isDimmed_(isDimmed),
          stepNumber_(stepNumber),
          onClick_(std::move(onClick)),
          onDoubleClick_(std::move(onDoubleClick)) {
        setFixedHeight(54);
        setAttribute(Qt::WA_Hover, true);
        setCursor(Qt::PointingHandCursor);

        auto* outer = new QHBoxLayout(this);
        outer->setContentsMargins(26, 3, 2, 3);
        outer->setSpacing(0);

        card_ = new QWidget(this);
        card_->setObjectName(QStringLiteral("compactStepCard"));
        outer->addWidget(card_, 1);
    }

    QWidget* card() const { return card_; }
    void setHoverActionsWidget(QWidget* actions) {
        hoverActions_ = actions;
        if (hoverActions_) hoverActions_->setVisible(false);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const qreal cx = 11.5;
        const qreal cy = height() * 0.5;
        const qreal r = 8.5;

        // 1px 纵向瑞士细线连接轨
        painter.setPen(QPen(p.border_control, 1.1));
        if (connectAbove_) {
            painter.drawLine(QPointF(cx, 0.0), QPointF(cx, cy - r - 2.0));
        }
        if (connectBelow_) {
            painter.drawLine(QPointF(cx, cy + r + 2.0), QPointF(cx, static_cast<qreal>(height())));
        }

        // 单色玄墨/陶瓷编号圆圈（纯数字 11px JetBrains Mono，零粗蓝边框）
        const QColor fill = isActive_ ? p.primary_bg : p.bg_surface;
        const QColor stroke = isActive_ ? p.primary_border : (isDimmed_ ? p.border_hairline : p.border_strong);
        QPen circlePen(stroke, 1.0);
        if (isDimmed_ && !isActive_) {
            circlePen.setStyle(Qt::CustomDashLine);
            circlePen.setDashPattern({2.5, 2.5});
        }
        painter.setPen(circlePen);
        painter.setBrush(fill);
        painter.drawEllipse(QPointF(cx, cy), r, r);

        QFont nf = ThemeManager::instance().monoFont(11.0, true);
        painter.setFont(nf);
        painter.setPen(isActive_ ? p.primary_fg : (isDimmed_ ? p.text_faint : p.text_secondary));
        painter.drawText(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), Qt::AlignCenter,
                         QString::number(stepNumber_));

        // 步骤卡片：中性抬升面 + 1px 精工细边（彻底告别厚重蓝框）
        if (card_) {
            if (isDimmed_ && !isActive_) {
                painter.setOpacity(0.55);
            }
            const QRectF cr = snapStrokeRect(QRectF(card_->geometry()), painterDpr(painter), 1.0);
            const QColor cardBg = isActive_ ? p.bg_elevated
                                            : (hovered_ ? p.bg_hover : p.bg_surface);
            const QColor cardBorder = isActive_ ? p.border_strong
                                                : (hovered_ ? p.border_control : p.border_hairline);
            QPen cardPen(cardBorder, 1.0);
            if (isDimmed_ && !isActive_) {
                cardPen.setStyle(Qt::CustomDashLine);
                cardPen.setDashPattern({3.0, 3.0});
            }
            painter.setPen(cardPen);
            painter.setBrush(cardBg);
            painter.drawRoundedRect(cr, 7.0, 7.0);
        }
    }

    void enterEvent(QEnterEvent* e) override {
        hovered_ = true;
        if (hoverActions_) hoverActions_->setVisible(true);
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hovered_ = false;
        if (hoverActions_) hoverActions_->setVisible(false);
        update();
        QWidget::leaveEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClick_) {
            onClick_();
        }
        QWidget::mousePressEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onDoubleClick_) {
            onDoubleClick_();
        }
        QWidget::mouseDoubleClickEvent(e);
    }

private:
    bool connectAbove_ = false;
    bool connectBelow_ = false;
    bool isActive_ = false;
    bool isDimmed_ = false;
    bool hovered_ = false;
    int stepNumber_ = 1;
    std::function<void()> onClick_;
    std::function<void()> onDoubleClick_;
    QWidget* card_ = nullptr;
    QWidget* hoverActions_ = nullptr;
};

// 40px 检查器顶栏容器：绘制 bg_chrome 及与 AurryTabBar 严丝合缝重合的单一 1px 底细线（y = height() - 0.5，零双线/零断口）
class InspectorTabHeaderBar final : public QWidget {
public:
    explicit InspectorTabHeaderBar(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("inspectorTabHeader"));
        setFixedHeight(40);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_chrome);
        drawSnappedHorizontalRule(painter, 0.0, static_cast<qreal>(width()),
                                  static_cast<qreal>(height()) - 1.0, p.border_hairline);
    }
};

} // namespace

// ============================================================================
// PipelineRibbon — 40px 零冗余水平流水线与快捷动作丝带（锁死 Datum H1 = 90.5px）
// ============================================================================

PipelineRibbon::PipelineRibbon(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pipelineRibbon"));
    setFixedHeight(40);

    auto* mainLay = new QHBoxLayout(this);
    mainLay->setContentsMargins(12, 0, 10, 0);
    mainLay->setSpacing(6);

    chipsHost_ = new QWidget(this);
    chipsHost_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    chipsHost_->setMinimumWidth(120);
    chipsLayout_ = new QHBoxLayout(chipsHost_);
    chipsLayout_->setContentsMargins(0, 0, 0, 0);
    chipsLayout_->setSpacing(4);
    mainLay->addWidget(chipsHost_, 1);

    addStepMenu_ = new QMenu(this);
    populateStepKindMenu(addStepMenu_, [this](StepKind k) { emit addStepRequested(k); });

    rightSep_ = new QFrame(this);
    rightSep_->setFixedSize(1, 16);
    mainLay->addWidget(rightSep_);

    auto* dBtn = new DrillMenuButton(this);
    drillMenuBtn_ = dBtn;
    drillMenu_ = new QMenu(drillMenuBtn_);
    drillMenuBtn_->setMenu(drillMenu_);
    drillMenuBtn_->setToolTip(QStringLiteral("维度层级下钻与管理"));

    chartBtn_ = new QPushButton(QStringLiteral("图表"), this);
    chartBtn_->setProperty("ribbonAction", true);
    chartBtn_->setCheckable(true);
    chartBtn_->setFixedHeight(26);
    chartBtn_->setIconSize(QSize(13, 13));
    chartBtn_->setCursor(Qt::PointingHandCursor);
    chartBtn_->setToolTip(QStringLiteral("展开或收起探索性图表 (⌘G)"));

    sqlBtn_ = new QPushButton(QStringLiteral("SQL"), this);
    sqlBtn_->setProperty("ribbonAction", true);
    sqlBtn_->setCheckable(true);
    sqlBtn_->setFixedHeight(26);
    sqlBtn_->setIconSize(QSize(13, 13));
    sqlBtn_->setCursor(Qt::PointingHandCursor);
    sqlBtn_->setToolTip(QStringLiteral("在右侧检查器查看实时编译 SQL"));

    exportBtn_ = new QPushButton(QStringLiteral("导出"), this);
    exportBtn_->setProperty("ribbonAction", true);
    exportBtn_->setFixedHeight(26);
    exportBtn_->setIconSize(QSize(13, 13));
    exportBtn_->setCursor(Qt::PointingHandCursor);
    exportBtn_->setToolTip(QStringLiteral("导出结果集或 SQL 脚本 (⌘E)"));

    inspectorBtn_ = new QPushButton(QStringLiteral("检查器"), this);
    inspectorBtn_->setProperty("ribbonAction", true);
    inspectorBtn_->setCheckable(true);
    inspectorBtn_->setFixedHeight(26);
    inspectorBtn_->setIconSize(QSize(13, 13));
    inspectorBtn_->setCursor(Qt::PointingHandCursor);
    inspectorBtn_->setToolTip(QStringLiteral("展开 / 收起右侧检查器 (⌘\\)"));

    mainLay->addWidget(drillMenuBtn_);
    mainLay->addWidget(chartBtn_);
    mainLay->addWidget(sqlBtn_);
    mainLay->addWidget(exportBtn_);
    mainLay->addWidget(inspectorBtn_);

    connect(chartBtn_, &QPushButton::toggled, this, [this](bool on) {
        const auto& p = ThemeManager::instance().palette();
        chartBtn_->setIcon(renderIcon(IconId::PanelBottom, on ? p.accent : p.text_secondary, 13, 1.6));
        emit toggleChartRequested(on);
    });
    connect(sqlBtn_, &QPushButton::clicked, this, &PipelineRibbon::inspectSqlRequested);
    connect(exportBtn_, &QPushButton::clicked, this, &PipelineRibbon::exportRequested);
    connect(inspectorBtn_, &QPushButton::clicked, this, &PipelineRibbon::toggleInspectorRequested);

    applyTheme();
}

void PipelineRibbon::setPipeline(const PipelineDef& pipeline, int activePreviewStep) {
    pipeline_ = pipeline;
    activePreviewStep_ = activePreviewStep;
    rebuildChips();
}

void PipelineRibbon::setHierarchies(const std::vector<DimensionHierarchy>& hierarchies,
                                    const QString& activeHierarchyId) {
    hierarchies_ = hierarchies;
    activeHierarchyId_ = activeHierarchyId;
    rebuildDrillMenu();
}

void PipelineRibbon::setChartChecked(bool checked) {
    QSignalBlocker blk(chartBtn_);
    chartBtn_->setChecked(checked);
    const auto& p = ThemeManager::instance().palette();
    chartBtn_->setIcon(
        renderIcon(IconId::PanelBottom, checked ? p.accent : p.text_secondary, 13, 1.6));
}

void PipelineRibbon::setInspectorChecked(bool checked) {
    if (!inspectorBtn_) return;
    QSignalBlocker blk(inspectorBtn_);
    inspectorBtn_->setChecked(checked);
    const auto& p = ThemeManager::instance().palette();
    inspectorBtn_->setIcon(
        renderIcon(IconId::SidebarRight, checked ? p.accent : p.text_secondary, 13, 1.6));
}

void PipelineRibbon::setSqlChecked(bool checked) {
    if (!sqlBtn_) return;
    QSignalBlocker blk(sqlBtn_);
    sqlBtn_->setChecked(checked);
    const auto& p = ThemeManager::instance().palette();
    sqlBtn_->setIcon(
        renderIcon(IconId::Code, checked ? p.accent : p.text_secondary, 13, 1.6));
}

void PipelineRibbon::setHasDrillableContext(bool drillable) {
    hasDrillableContext_ = drillable;
    if (auto* db = static_cast<DrillMenuButton*>(drillMenuBtn_)) {
        db->setDrillableContext(drillable);
    }
    const auto& p = ThemeManager::instance().palette();
    const bool lit = drillable || !activeHierarchyId_.isEmpty() || !hierarchies_.empty();
    drillMenuBtn_->setIcon(
        renderIcon(IconId::Hierarchy,
                   !activeHierarchyId_.isEmpty() ? p.accent
                                                 : (lit ? p.text_secondary : p.text_muted),
                   13, 1.6));
}

void PipelineRibbon::setExportEnabled(bool enabled) {
    if (exportBtn_) {
        exportBtn_->setEnabled(enabled);
    }
}

void PipelineRibbon::setEditingStepIndex(int stepIndex) {
    if (editingStepIndex_ == stepIndex) return;
    editingStepIndex_ = stepIndex;
    rebuildChips();
}

void PipelineRibbon::clear() {
    pipeline_ = PipelineDef{};
    activePreviewStep_ = kPreviewAllSteps;
    editingStepIndex_ = -1;
    visibleStepChips_ = 0;
    rebuildChips();
}

void PipelineRibbon::rebuildDrillMenu() {
    drillMenu_->clear();
    const auto& p = ThemeManager::instance().palette();
    const bool hasActive = !activeHierarchyId_.isEmpty();

    if (auto* db = static_cast<DrillMenuButton*>(drillMenuBtn_)) {
        db->setHasActiveHierarchy(hasActive);
        db->setDrillableContext(hasDrillableContext_);
    }

    if (hierarchies_.empty()) {
        auto* emptyAct = drillMenu_->addAction(QStringLiteral("暂无匹配的维度层级"));
        emptyAct->setEnabled(false);
    } else {
        for (const auto& h : hierarchies_) {
            const QString hid = studio::toQ(h.id);
            auto* act = drillMenu_->addAction(studio::toQ(h.name));
            act->setCheckable(true);
            act->setChecked(hid == activeHierarchyId_);
            connect(act, &QAction::triggered, this, [this, hid]() {
                emit hierarchySelected(hid == activeHierarchyId_ ? QString() : hid);
            });
        }
        if (hasActive) {
            auto* clearAct = drillMenu_->addAction(QStringLiteral("取消当前维度层级"));
            connect(clearAct, &QAction::triggered, this,
                    [this]() { emit hierarchySelected(QString()); });
        }
    }

    drillMenu_->addSeparator();
    auto* manageAct = drillMenu_->addAction(renderIcon(IconId::Hierarchy, p.text_secondary, 13, 1.6),
                                            QStringLiteral("管理维度层级…"));
    connect(manageAct, &QAction::triggered, this, &PipelineRibbon::manageHierarchiesRequested);

    const bool lit = hasDrillableContext_ || hasActive || !hierarchies_.empty();
    drillMenuBtn_->setIcon(
        renderIcon(IconId::Hierarchy,
                   hasActive ? p.accent : (lit ? p.text_secondary : p.text_muted), 13, 1.6));
}

void PipelineRibbon::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int newW = width();
    if (std::abs(newW - lastRibbonWidth_) < 6) return;
    lastRibbonWidth_ = newW;
    updateResponsiveLayout();
    if (!rebuildPending_) {
        rebuildPending_ = true;
        QTimer::singleShot(0, this, [this]() {
            rebuildPending_ = false;
            rebuildChips();
        });
    }
}

void PipelineRibbon::updateResponsiveLayout() {
    const int effectiveW = (width() > 80) ? width() : 1080;
    const bool wantCompact = (effectiveW < 820);
    if (compactActions_ == wantCompact && !drillMenuBtn_->text().isEmpty() == !wantCompact) {
        return;
    }
    compactActions_ = wantCompact;

    auto applyActionBtn = [&](QPushButton* btn, const QString& fullLabel) {
        if (!btn) return;
        if (compactActions_) {
            btn->setText(QString());
            btn->setFixedSize(28, 26);
        } else {
            btn->setMinimumWidth(0);
            btn->setMaximumWidth(QWIDGETSIZE_MAX);
            btn->setFixedHeight(26);
            btn->setText(fullLabel);
        }
    };
    applyActionBtn(drillMenuBtn_, QStringLiteral("下钻"));
    applyActionBtn(chartBtn_, QStringLiteral("图表"));
    applyActionBtn(sqlBtn_, QStringLiteral("SQL"));
    applyActionBtn(exportBtn_, QStringLiteral("导出"));
    applyActionBtn(inspectorBtn_, QStringLiteral("检查器"));
}

void PipelineRibbon::rebuildChips() {
    updateResponsiveLayout();

    while (QLayoutItem* item = chipsLayout_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }
    visibleStepChips_ = 0;

    if (pipeline_.source_relation.empty()) {
        chipsLayout_->addStretch(1);
        return;
    }

    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const int stepCount = static_cast<int>(pipeline_.steps.size());
    const bool isSourcePreview = (activePreviewStep_ == kPreviewSourceOnly) || (stepCount == 0);
    const int effectivePreview =
        isSourcePreview ? -1
                        : ((activePreviewStep_ < 0 || activePreviewStep_ >= stepCount)
                               ? (stepCount - 1)
                               : activePreviewStep_);
    const int focusStepIdx =
        (editingStepIndex_ >= 0 && editingStepIndex_ < stepCount) ? editingStepIndex_ : effectivePreview;

    // 像素预算自适应折叠（彻底根治 06/07 抽屉或检查器打开时芯片压碎成 "• 1 筛…"！）
    const int effectiveRibbonW = (width() > 80) ? width() : 1080;
    const int rightReserveW = compactActions_ ? 182 : 368;
    const int chipsAvailW = std::max(220, effectiveRibbonW - rightReserveW - 24);
    const bool iconOnlyAdd = (effectiveRibbonW < 760);
    const int addChipW = iconOnlyAdd ? 28 : 66;
    constexpr int kChevronSlotW = 18; // 10px glyph + 2*4px layout spacing
    constexpr int kFoldChipEstW = 78;

    auto estimateStepNaturalW = [&](int idx, bool isAct, bool isEdit) -> int {
        const auto& st = pipeline_.steps[static_cast<size_t>(idx)];
        const QFont f = tm.uiFont(13, (isAct || isEdit) ? QFont::DemiBold : QFont::Normal);
        const QFont idxF = tm.monoFont(11.0, true);
        const int prefixW = (isEdit ? 10 : 0) +
                            QFontMetrics(idxF).horizontalAdvance(QString::number(idx + 1)) + 8;
        const int txtW = QFontMetrics(f).horizontalAdvance(studio::describeStepChipShort(st));
        return std::clamp(18 + prefixW + txtW, 64, 208);
    };

    const QString srcName = studio::toQ(pipeline_.source_relation);
    const int srcNaturalW = std::clamp(
        18 + 18 + QFontMetrics(tm.uiFont(13, isSourcePreview ? QFont::DemiBold : QFont::Normal))
                      .horizontalAdvance(srcName),
        68, 168);

    std::vector<int> stepNaturalWidths(static_cast<size_t>(stepCount), 108);
    int allStepsTotalW = srcNaturalW + addChipW + kChevronSlotW;
    for (int i = 0; i < stepCount; ++i) {
        const bool isEd = (editingStepIndex_ == i);
        const bool isAct = isEd || (editingStepIndex_ < 0 && effectivePreview == i);
        stepNaturalWidths[static_cast<size_t>(i)] = estimateStepNaturalW(i, isAct, isEd);
        allStepsTotalW += stepNaturalWidths[static_cast<size_t>(i)] + kChevronSlotW;
    }

    // 计算需要保留显示的步骤下标集合（严格保证活跃/编辑步 >= 108px 完整可读，零 1 字截断！）
    std::vector<int> shownIndices;
    if (stepCount > 0) {
        if (stepCount <= 5 && allStepsTotalW <= chipsAvailW) {
            for (int i = 0; i < stepCount; ++i) shownIndices.push_back(i);
        } else {
            // 像素预算模式下：优先保活跃/编辑步 100% 完整宽，再依次尝试补入邻近/末步/首步
            std::vector<bool> picked(static_cast<size_t>(stepCount), false);
            int usedW = std::min(srcNaturalW, 128) + addChipW + kChevronSlotW;

            auto countFoldChips = [&](const std::vector<bool>& mask) {
                int folds = 0;
                bool inGap = false;
                for (int i = 0; i < stepCount; ++i) {
                    if (!mask[static_cast<size_t>(i)]) {
                        if (!inGap) {
                            ++folds;
                            inGap = true;
                        }
                    } else {
                        inGap = false;
                    }
                }
                return folds;
            };

            auto tryPick = [&](int idx, bool force) {
                if (idx < 0 || idx >= stepCount || picked[static_cast<size_t>(idx)]) return;
                std::vector<bool> trial = picked;
                trial[static_cast<size_t>(idx)] = true;
                const int trialFolds = countFoldChips(trial);
                const int chipW = std::max(std::min(stepNaturalWidths[static_cast<size_t>(idx)], 108),
                                           force ? stepNaturalWidths[static_cast<size_t>(idx)]
                                                 : std::min(stepNaturalWidths[static_cast<size_t>(idx)], 156));
                const int trialTotal = usedW + chipW + kChevronSlotW +
                                       trialFolds * (kFoldChipEstW + kChevronSlotW);
                if (force || trialTotal <= chipsAvailW) {
                    picked[static_cast<size_t>(idx)] = true;
                    usedW += chipW + kChevronSlotW;
                }
            };

            if (focusStepIdx >= 0 && focusStepIdx < stepCount) {
                tryPick(focusStepIdx, true);
            } else {
                tryPick(stepCount - 1, true);
            }

            // 若步数 <= 5，优先保留相邻步与首末步；若 > 5 步，保持首步 + 焦点步 + 末步经典上限 <= 3
            if (stepCount <= 5) {
                tryPick(stepCount - 1, false);
                if (focusStepIdx > 0) tryPick(focusStepIdx - 1, false);
                if (focusStepIdx + 1 < stepCount) tryPick(focusStepIdx + 1, false);
                tryPick(0, false);
            } else {
                tryPick(stepCount - 1, false);
                tryPick(0, false);
            }

            for (int i = 0; i < stepCount; ++i) {
                if (picked[static_cast<size_t>(i)]) shownIndices.push_back(i);
            }
        }
    }

    auto addChevron = [&]() {
        auto* ch = new QLabel(chipsHost_);
        ch->setFixedSize(10, 10);
        ch->setPixmap(renderIconPixmap(IconId::ChevronRight, p.text_faint, 10, 1.6));
        chipsLayout_->addWidget(ch);
    };

    // 1. 源表芯片（留足可读底宽）
    auto* srcChip = new RibbonStepChip(
        srcName,
        QStringLiteral("原始数据源：%1（点击可回溯至源表）").arg(srcName),
        0, IconId::Database, isSourcePreview, false, false,
        [this]() { emit previewStepSelected(kPreviewSourceOnly); }, {}, {}, chipsHost_, false,
        (shownIndices.size() < static_cast<size_t>(stepCount)) ? 88 : 76);
    chipsLayout_->addWidget(srcChip);

    auto showFoldedStepsPopover = [this](int foldStart, int foldEnd, QWidget* anchor) {
        if (!anchor) return;
        auto* pop = new AurryPopover(anchor->window());
        pop->setPreferredWidth(264);
        auto* content = new QWidget(pop);
        auto* lay = new QVBoxLayout(content);
        lay->setContentsMargins(6, 6, 6, 6);
        lay->setSpacing(2);

        const auto& pal = ThemeManager::instance().palette();
        const auto& tmRef = ThemeManager::instance();
        auto* hdr = new QLabel(
            QStringLiteral("已折叠步骤 · 第 %1–%2 步").arg(foldStart + 1).arg(foldEnd + 1), content);
        hdr->setFont(tmRef.captionFont(12, true));
        hdr->setStyleSheet(
            QStringLiteral("color:%1; padding:4px 8px 6px 8px; background:transparent;")
                .arg(pal.text_muted.name()));
        lay->addWidget(hdr);

        for (int k = foldStart; k <= foldEnd && k < static_cast<int>(pipeline_.steps.size()); ++k) {
            const auto& st = pipeline_.steps[static_cast<size_t>(k)];
            auto* rowBtn = new QPushButton(content);
            rowBtn->setCursor(Qt::PointingHandCursor);
            rowBtn->setFixedHeight(32);
            rowBtn->setStyleSheet(
                QStringLiteral(
                    "QPushButton { background:transparent; color:%1; border:none; border-radius:6px; "
                    "padding:0px 8px; text-align:left; font-size:13px; }"
                    "QPushButton:hover { background:%2; }")
                    .arg(st.enabled ? pal.text_primary.name() : pal.text_muted.name(),
                         pal.bg_hover.name()));
            rowBtn->setText(
                QStringLiteral("%1  %2%3")
                    .arg(k + 1)
                    .arg(studio::describeStepChipShort(st))
                    .arg(st.enabled ? QString() : QStringLiteral("（已停用）")));
            rowBtn->setToolTip(QStringLiteral("%1\n点击跳转预览此步").arg(studio::describeStepSummary(st)));
            connect(rowBtn, &QPushButton::clicked, pop, [this, pop, k]() {
                pop->dismiss();
                emit previewStepSelected(k);
            });
            lay->addWidget(rowBtn);
        }

        connect(pop, &AurryPopover::dismissed, pop, &QObject::deleteLater);
        pop->setContentWidget(content);
        pop->showAnchoredTo(anchor, Qt::BottomEdge, 4);
    };

    auto addFoldChip = [&](int foldStart, int foldEnd) {
        const int foldedCount = foldEnd - foldStart + 1;
        addChevron();
        auto* foldChip = new RibbonStepChip(
            QStringLiteral("… %1 步 ▾").arg(foldedCount),
            QStringLiteral("点击展开折叠的 %1 个步骤并跳转或编辑").arg(foldedCount),
            0, std::nullopt, false, false, false, {}, {}, {}, chipsHost_, false, 68);
        QPointer<RibbonStepChip> foldPtr(foldChip);
        foldChip->setCallbacks([showFoldedStepsPopover, foldStart, foldEnd, foldPtr]() {
            if (foldPtr) showFoldedStepsPopover(foldStart, foldEnd, foldPtr);
        });
        chipsLayout_->addWidget(foldChip);
    };

    auto addStepChipForIndex = [&](int idx) {
        const auto& st = pipeline_.steps[static_cast<size_t>(idx)];
        const bool isEditing = (editingStepIndex_ == idx);
        const bool isAct = isEditing || (editingStepIndex_ < 0 && effectivePreview == idx);
        const bool isAfterPreview = (idx > effectivePreview);
        const bool isDim = (!st.enabled || isAfterPreview);
        const bool isDashed = (!st.enabled || isAfterPreview);
        const QString shortTxt = studio::describeStepChipShort(st);
        const QString tip =
            QStringLiteral("%1第 %2 步 · %3\n%4\n单击时间旅行 · 双击编辑 · 右键检视详情")
                .arg(isEditing ? QStringLiteral("[正在右侧抽屉编辑] ") : QString())
                .arg(idx + 1)
                .arg(st.label.empty() ? studio::toQ(step_kind_label_zh(st.kind))
                                      : studio::toQ(st.label),
                     studio::describeStepSummary(st));

        // 活跃/编辑步骤芯片严格锁死可读底宽 >= 108px，彻底杜绝 "• 1 筛…"！
        const int minFloor = (isAct || isEditing) ? 108 : 84;
        auto* chip = new RibbonStepChip(
            shortTxt, tip, idx + 1, std::nullopt, isAct, isDim, isDashed,
            [this, idx]() { emit previewStepSelected(idx); },
            [this, idx]() { emit editStepRequested(idx); },
            {},
            chipsHost_,
            isEditing,
            minFloor);
        QPointer<RibbonStepChip> chipPtr(chip);
        chip->setCallbacks(
            [this, idx]() { emit previewStepSelected(idx); },
            [this, idx]() { emit editStepRequested(idx); },
            [this, idx, stepCount, chipPtr](const QPoint&) {
                QMenu m;
                const auto& curStep = pipeline_.steps[static_cast<size_t>(idx)];
                auto* actInspect = m.addAction(QStringLiteral("检视步骤详情"));
                auto* actEdit = m.addAction(QStringLiteral("编辑此步骤…"));
                auto* actToggle = m.addAction(curStep.enabled ? QStringLiteral("暂时停用此步骤")
                                                              : QStringLiteral("重新启用此步骤"));
                auto* actBranch = m.addAction(QStringLiteral("从此步分支新建工作表"));
                m.addSeparator();
                auto* actUp = m.addAction(QStringLiteral("上移一步"));
                actUp->setEnabled(idx > 0);
                auto* actDn = m.addAction(QStringLiteral("下移一步"));
                actDn->setEnabled(idx + 1 < stepCount);
                m.addSeparator();
                auto* actDel = m.addAction(QStringLiteral("删除此步骤"));
                connect(actInspect, &QAction::triggered, this,
                        [this, idx]() { emit inspectStepRequested(idx); });
                connect(actEdit, &QAction::triggered, this,
                        [this, idx]() { emit editStepRequested(idx); });
                connect(actToggle, &QAction::triggered, this,
                        [this, idx, nextEn = !curStep.enabled]() {
                            emit toggleStepEnabledRequested(idx, nextEn);
                        });
                connect(actBranch, &QAction::triggered, this,
                        [this, idx]() { emit branchSheetRequested(idx); });
                connect(actUp, &QAction::triggered, this,
                        [this, idx]() { emit moveStepRequested(idx, idx - 1); });
                connect(actDn, &QAction::triggered, this,
                        [this, idx]() { emit moveStepRequested(idx, idx + 1); });
                connect(actDel, &QAction::triggered, this,
                        [this, idx]() { emit deleteStepRequested(idx); });
                const QPoint anchorPos =
                    chipPtr ? chipPtr->mapToGlobal(QPoint(0, chipPtr->height() + 4))
                            : QCursor::pos();
                m.exec(anchorPos);
            });
        addChevron();
        chipsLayout_->addWidget(chip);
        ++visibleStepChips_;
    };

    // 2. 按像素预算渲染选定步骤与折叠胶囊
    int cursor = 0;
    for (int target : shownIndices) {
        if (target > cursor) {
            addFoldChip(cursor, target - 1);
        }
        addStepChipForIndex(target);
        cursor = target + 1;
    }
    if (cursor < stepCount) {
        addFoldChip(cursor, stepCount - 1);
    }

    // 3. 尾随 [+ 步骤]（窄态收缩为纯净 [+] 图标按钮）
    addChevron();
    auto* addChip = new RibbonStepChip(
        iconOnlyAdd ? QString() : QStringLiteral("步骤"),
        QStringLiteral("添加新的可视化分析步骤"),
        0, IconId::Plus, false, false, false, {}, {}, {}, chipsHost_);
    QPointer<RibbonStepChip> addPtr(addChip);
    addChip->setCallbacks([this, addPtr]() {
        refreshStepMenuIcons(addStepMenu_);
        const QPoint pos =
            addPtr ? addPtr->mapToGlobal(QPoint(0, addPtr->height() + 4)) : QCursor::pos();
        addStepMenu_->exec(pos);
    });
    addChip->setFixedWidth(addChip->sizeHint().width());
    chipsLayout_->addWidget(addChip);
    chipsLayout_->addStretch(1);
}

void PipelineRibbon::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    rightSep_->setStyleSheet(QStringLiteral("background:%1;").arg(p.border_hairline.name()));
    chartBtn_->setIcon(renderIcon(IconId::PanelBottom,
                                  chartBtn_->isChecked() ? p.accent : p.text_secondary, 13, 1.6));
    if (sqlBtn_) {
        sqlBtn_->setIcon(renderIcon(IconId::Code,
                                    sqlBtn_->isChecked() ? p.accent : p.text_secondary, 13, 1.6));
    }
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 13, 1.6));
    if (inspectorBtn_) {
        inspectorBtn_->setIcon(
            renderIcon(IconId::SidebarRight,
                       inspectorBtn_->isChecked() ? p.accent : p.text_secondary, 13, 1.6));
    }
    refreshStepMenuIcons(addStepMenu_);
    rebuildDrillMenu();
    rebuildChips();
}

// ============================================================================
// PipelinePanel — 统一 304px 3-Tab 右侧检查器（步骤零空白分栏 | SQL | 画像）
// ============================================================================

PipelinePanel::PipelinePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pipelinePanel"));
    setMinimumWidth(284);
    setMaximumWidth(392);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // 顶部 40px 3-Tab Underline 标签栏 + 关闭按钮（锁死 Datum H1 = 90.5px，零双底线）
    tabHeader_ = new InspectorTabHeaderBar(this);
    auto* thLay = new QHBoxLayout(tabHeader_);
    thLay->setContentsMargins(8, 0, 6, 0);
    thLay->setSpacing(4);

    tabBar_ = new AurryTabBar(AurryTabBar::Variant::Underline, tabHeader_);
    tabBar_->setFixedHeight(40);
    tabBar_->setTabs({
        {QStringLiteral("步骤"), QStringLiteral("0"), false},
        {QStringLiteral("SQL"), QString(), false},
        {QStringLiteral("画像"), QString(), false},
    });

    collapseBtn_ = new QPushButton(tabHeader_);
    collapseBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    collapseBtn_->setFixedSize(28, 28);
    collapseBtn_->setIconSize(QSize(12, 12));
    collapseBtn_->setFocusPolicy(Qt::NoFocus);
    collapseBtn_->setToolTip(QStringLiteral("收起右侧检查器 (⌘\\)"));

    thLay->addWidget(tabBar_, 1);
    thLay->addWidget(collapseBtn_, 0, Qt::AlignVCenter);
    mainLay->addWidget(tabHeader_);

    tabStack_ = new QStackedWidget(this);

    // -------------------------------------------------------------------------
    // Tab 0: 步骤流水线（零空白垂直分栏：上 max 52% 时间线 + 下 min 44% 实时详情与 CTE 预览）
    // -------------------------------------------------------------------------
    auto* stepsPage = new QWidget(tabStack_);
    auto* stLay = new QVBoxLayout(stepsPage);
    stLay->setContentsMargins(0, 0, 0, 0);
    stLay->setSpacing(0);

    sourceSubBar_ = new QWidget(stepsPage);
    sourceSubBar_->setFixedHeight(34);
    auto* sbLay = new QHBoxLayout(sourceSubBar_);
    sbLay->setContentsMargins(10, 0, 10, 0);
    sbLay->setSpacing(6);

    sourceChipBtn_ = new QPushButton(QStringLiteral("未选择源表"), sourceSubBar_);
    sourceChipBtn_->setProperty("ribbonAction", true);
    sourceChipBtn_->setIconSize(QSize(13, 13));
    sourceChipBtn_->setCursor(Qt::PointingHandCursor);
    sourceChipBtn_->setToolTip(QStringLiteral("点击预览原始数据源（时间旅行起点）"));

    addStepBtn_ = new QPushButton(QStringLiteral("添加步骤"), sourceSubBar_);
    addStepBtn_->setObjectName(QStringLiteral("addStepBtn"));
    addStepBtn_->setIconSize(QSize(12, 12));
    addStepMenu_ = new QMenu(addStepBtn_);
    populateStepKindMenu(addStepMenu_, [this](StepKind k) { emit addStepRequested(k); });
    addStepBtn_->setMenu(addStepMenu_);

    sbLay->addWidget(sourceChipBtn_, 1);
    sbLay->addWidget(addStepBtn_, 0);
    stLay->addWidget(sourceSubBar_);

    stepsSplitter_ = new AurryHairlineSplitter(
        Qt::Vertical, AurryHairlineSplitter::SeamStyle::Hairline, stepsPage);
    stepsSplitter_->setChildrenCollapsible(false);

    scrollArea_ = new QScrollArea(stepsSplitter_);
    scrollArea_->setWidgetResizable(true);
    scrollArea_->setFrameShape(QFrame::NoFrame);
    scrollArea_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    cardsHost_ = new QWidget(scrollArea_);
    cardsHost_->setObjectName(QStringLiteral("pipelineCardsHost"));
    cardsHost_->setStyleSheet(QStringLiteral("QWidget#pipelineCardsHost { background:transparent; }"));
    cardsLayout_ = new QVBoxLayout(cardsHost_);
    cardsLayout_->setContentsMargins(8, 6, 8, 6);
    cardsLayout_->setSpacing(2);
    cardsLayout_->addStretch(1);
    scrollArea_->setWidget(cardsHost_);

    // 下半区：实时步骤详情与 CTE 预览卡
    stepDetailPane_ = new QWidget(stepsSplitter_);
    stepDetailPane_->setObjectName(QStringLiteral("stepDetailPane"));
    auto* detLay = new QVBoxLayout(stepDetailPane_);
    detLay->setContentsMargins(0, 0, 0, 0);
    detLay->setSpacing(0);

    auto* detHeader = new QWidget(stepDetailPane_);
    detHeader->setObjectName(QStringLiteral("stepDetailHeader"));
    detHeader->setFixedHeight(34);
    auto* dhLay = new QHBoxLayout(detHeader);
    dhLay->setContentsMargins(10, 0, 10, 0);
    dhLay->setSpacing(6);

    detailStepBadge_ = new QLabel(QStringLiteral("STEP"), detHeader);
    detailStepBadge_->setFont(ThemeManager::instance().monoFont(11.0, true));

    detailStepTitle_ = new QLabel(QStringLiteral("步骤详情"), detHeader);
    detailStepTitle_->setFont(ThemeManager::instance().uiFont(13, QFont::DemiBold));

    detailStepState_ = new QLabel(detHeader);
    detailStepState_->setFont(ThemeManager::instance().captionFont(12, true));

    dhLay->addWidget(detailStepBadge_, 0, Qt::AlignVCenter);
    dhLay->addWidget(detailStepTitle_, 1, Qt::AlignVCenter);
    dhLay->addWidget(detailStepState_, 0, Qt::AlignVCenter);
    detLay->addWidget(detHeader);

    auto* detBody = new QWidget(stepDetailPane_);
    detBody->setObjectName(QStringLiteral("stepDetailBody"));
    auto* dbLay = new QVBoxLayout(detBody);
    dbLay->setContentsMargins(10, 8, 10, 8);
    dbLay->setSpacing(8);

    detailParamsHost_ = new QWidget(detBody);
    detailParamsHost_->setObjectName(QStringLiteral("detailParamsHost"));
    detailParamsHost_->setStyleSheet(QStringLiteral("QWidget#detailParamsHost { background:transparent; }"));
    detailParamsLayout_ = new QVBoxLayout(detailParamsHost_);
    detailParamsLayout_->setContentsMargins(0, 0, 0, 0);
    detailParamsLayout_->setSpacing(4);
    dbLay->addWidget(detailParamsHost_);

    detailSqlCaption_ = new QLabel(QStringLiteral("步骤 CTE SQL 预览"), detBody);
    detailSqlCaption_->setFont(ThemeManager::instance().captionFont(12, true));
    dbLay->addWidget(detailSqlCaption_);

    detailCteEdit_ = new QPlainTextEdit(detBody);
    detailCteEdit_->setObjectName(QStringLiteral("stepDetailCteCode"));
    detailCteEdit_->setReadOnly(true);
    detailCteEdit_->setFont(ThemeManager::instance().codeFont(13));
    detailCteEdit_->setLineWrapMode(QPlainTextEdit::NoWrap);
    detailCteEdit_->setMinimumHeight(88);
    detailCteHighlighter_ = new DuckDbSqlHighlighter(detailCteEdit_->document());
    dbLay->addWidget(detailCteEdit_, 1);
    detLay->addWidget(detBody, 1);

    detailActionBar_ = new QWidget(stepDetailPane_);
    detailActionBar_->setObjectName(QStringLiteral("stepDetailActions"));
    detailActionBar_->setFixedHeight(38);
    auto* daLay = new QHBoxLayout(detailActionBar_);
    daLay->setContentsMargins(8, 0, 8, 0);
    daLay->setSpacing(4);

    detailEditBtn_ = new QPushButton(QStringLiteral("编辑参数"), detailActionBar_);
    detailEditBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    detailEditBtn_->setFixedHeight(26);
    studio::applyButtonVariant(detailEditBtn_, "outline");

    detailToggleBtn_ = new QPushButton(QStringLiteral("停用"), detailActionBar_);
    detailToggleBtn_->setFont(ThemeManager::instance().captionFont(12, false));
    detailToggleBtn_->setFixedHeight(26);
    studio::applyButtonVariant(detailToggleBtn_, "ghost");

    detailBranchBtn_ = new QPushButton(QStringLiteral("分支新表"), detailActionBar_);
    detailBranchBtn_->setFont(ThemeManager::instance().captionFont(12, false));
    detailBranchBtn_->setFixedHeight(26);
    detailBranchBtn_->setToolTip(QStringLiteral("从此步分支为新分析工作表"));
    studio::applyButtonVariant(detailBranchBtn_, "ghost");

    detailDeleteBtn_ = new QPushButton(QStringLiteral("删除"), detailActionBar_);
    detailDeleteBtn_->setFont(ThemeManager::instance().captionFont(12, false));
    detailDeleteBtn_->setFixedHeight(26);
    studio::applyButtonVariant(detailDeleteBtn_, "ghost");

    daLay->addWidget(detailEditBtn_);
    daLay->addWidget(detailToggleBtn_);
    daLay->addWidget(detailBranchBtn_);
    daLay->addStretch(1);
    daLay->addWidget(detailDeleteBtn_);
    detLay->addWidget(detailActionBar_);

    stepsSplitter_->addWidget(scrollArea_);
    stepsSplitter_->addWidget(stepDetailPane_);
    stepsSplitter_->setStretchFactor(0, 48);
    stepsSplitter_->setStretchFactor(1, 52);
    stLay->addWidget(stepsSplitter_, 1);
    tabStack_->addWidget(stepsPage);

    // -------------------------------------------------------------------------
    // Tab 1: 全高 CTE SQL 视图（13px JetBrains Mono + 复制提示）
    // -------------------------------------------------------------------------
    auto* sqlPage = new QWidget(tabStack_);
    auto* sqlLay = new QVBoxLayout(sqlPage);
    sqlLay->setContentsMargins(0, 0, 0, 0);
    sqlLay->setSpacing(0);

    sqlSubBar_ = new QWidget(sqlPage);
    sqlSubBar_->setFixedHeight(34);
    auto* shLay = new QHBoxLayout(sqlSubBar_);
    shLay->setContentsMargins(10, 0, 10, 0);
    shLay->setSpacing(6);

    sqlScopeLabel_ = new QLabel(QStringLiteral("全部 0 步"), sqlSubBar_);
    sqlScopeLabel_->setFont(ThemeManager::instance().captionFont(12, true));

    copySqlBtn_ = new QPushButton(QStringLiteral("复制"), sqlSubBar_);
    copySqlBtn_->setProperty("ribbonAction", true);
    copySqlBtn_->setFixedHeight(24);
    copySqlBtn_->setIconSize(QSize(13, 13));
    copySqlBtn_->setToolTip(QStringLiteral("复制完整 CTE SQL"));

    sendSqlBtn_ = new QPushButton(QStringLiteral("工作台打开"), sqlSubBar_);
    sendSqlBtn_->setProperty("ribbonAction", true);
    sendSqlBtn_->setFixedHeight(24);
    sendSqlBtn_->setIconSize(QSize(13, 13));
    sendSqlBtn_->setToolTip(QStringLiteral("在 SQL 工作台新标签页打开并编辑"));

    shLay->addWidget(sqlScopeLabel_);
    shLay->addStretch(1);
    shLay->addWidget(copySqlBtn_);
    shLay->addWidget(sendSqlBtn_);
    sqlLay->addWidget(sqlSubBar_);

    sqlPreviewEdit_ = new QPlainTextEdit(sqlPage);
    sqlPreviewEdit_->setObjectName(QStringLiteral("sqlPreviewCode"));
    sqlPreviewEdit_->setReadOnly(true);
    sqlPreviewEdit_->setFont(ThemeManager::instance().codeFont(13));
    sqlPreviewEdit_->setLineWrapMode(QPlainTextEdit::NoWrap);
    sqlHighlighter_ = new DuckDbSqlHighlighter(sqlPreviewEdit_->document());
    sqlLay->addWidget(sqlPreviewEdit_, 1);
    tabStack_->addWidget(sqlPage);

    // -------------------------------------------------------------------------
    // Tab 2: 统一列画像托管区（零第 5 面板碰撞！）
    // -------------------------------------------------------------------------
    profileStack_ = new QStackedWidget(tabStack_);
    profileStack_->setObjectName(QStringLiteral("inspectorProfileStack"));

    profileEmptyPage_ = new QWidget(profileStack_);
    auto* peLay = new QVBoxLayout(profileEmptyPage_);
    peLay->setContentsMargins(14, 24, 14, 14);
    peLay->setSpacing(10);

    profileEmptyIcon_ = new QLabel(profileEmptyPage_);
    profileEmptyIcon_->setFixedSize(28, 28);
    profileEmptyIcon_->setAlignment(Qt::AlignCenter);

    profileEmptyHint_ = new QLabel(
        QStringLiteral("点击表格列头分布区域，或选择下方字段查看完整统计与质量画像"),
        profileEmptyPage_);
    profileEmptyHint_->setWordWrap(true);
    profileEmptyHint_->setAlignment(Qt::AlignCenter);
    profileEmptyHint_->setFont(ThemeManager::instance().captionFont(12));

    auto* pillScroll = new QScrollArea(profileEmptyPage_);
    pillScroll->setWidgetResizable(true);
    pillScroll->setFrameShape(QFrame::NoFrame);
    pillScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    profilePillsHost_ = new QWidget(pillScroll);
    profilePillsHost_->setObjectName(QStringLiteral("profilePillsHost"));
    profilePillsHost_->setStyleSheet(QStringLiteral("QWidget#profilePillsHost { background:transparent; }"));
    profilePillsLayout_ = new QVBoxLayout(profilePillsHost_);
    profilePillsLayout_->setContentsMargins(0, 4, 0, 4);
    profilePillsLayout_->setSpacing(4);
    profilePillsLayout_->addStretch(1);
    pillScroll->setWidget(profilePillsHost_);

    peLay->addWidget(profileEmptyIcon_, 0, Qt::AlignHCenter);
    peLay->addWidget(profileEmptyHint_);
    peLay->addWidget(pillScroll, 1);
    profileStack_->addWidget(profileEmptyPage_);

    profileDrawer_ = new ColumnProfileDrawer(profileStack_);
    profileDrawer_->setShowLeftBorder(false);
    profileDrawer_->setHeaderFixedHeight(62);
    profileDrawer_->setMinimumWidth(0);
    profileDrawer_->setMaximumWidth(QWIDGETSIZE_MAX);
    profileStack_->addWidget(profileDrawer_);
    profileStack_->setCurrentIndex(0);

    tabStack_->addWidget(profileStack_);
    mainLay->addWidget(tabStack_, 1);

    // 信号连接
    connect(tabBar_, &AurryTabBar::currentChanged, this, [this](int idx) {
        if (idx >= 0 && idx < tabStack_->count()) {
            tabStack_->setCurrentIndex(idx);
        }
    });
    connect(collapseBtn_, &QPushButton::clicked, this, &PipelinePanel::collapseRequested);
    connect(sourceChipBtn_, &QPushButton::clicked, this, [this]() {
        selectedStepIndex_ = -1;
        rebuildStepDetailPane();
        emit previewStepSelected(kPreviewSourceOnly);
    });
    connect(detailEditBtn_, &QPushButton::clicked, this, [this]() {
        if (selectedStepIndex_ >= 0 &&
            static_cast<size_t>(selectedStepIndex_) < pipeline_.steps.size()) {
            emit editStepRequested(selectedStepIndex_);
        }
    });
    connect(detailToggleBtn_, &QPushButton::clicked, this, [this]() {
        if (selectedStepIndex_ >= 0 &&
            static_cast<size_t>(selectedStepIndex_) < pipeline_.steps.size()) {
            const bool curEn = pipeline_.steps[static_cast<size_t>(selectedStepIndex_)].enabled;
            emit toggleStepEnabledRequested(selectedStepIndex_, !curEn);
        }
    });
    connect(detailBranchBtn_, &QPushButton::clicked, this, [this]() {
        if (selectedStepIndex_ >= 0 &&
            static_cast<size_t>(selectedStepIndex_) < pipeline_.steps.size()) {
            emit branchSheetRequested(selectedStepIndex_);
        }
    });
    connect(detailDeleteBtn_, &QPushButton::clicked, this, [this]() {
        if (selectedStepIndex_ >= 0 &&
            static_cast<size_t>(selectedStepIndex_) < pipeline_.steps.size()) {
            emit deleteStepRequested(selectedStepIndex_);
        }
    });
    connect(copySqlBtn_, &QPushButton::clicked, this, [this]() {
        if (auto* cb = QApplication::clipboard()) {
            cb->setText(sqlPreviewEdit_->toPlainText());
        }
        const auto& p = ThemeManager::instance().palette();
        copySqlBtn_->setText(QStringLiteral("已复制"));
        copySqlBtn_->setIcon(renderIcon(IconId::Check, p.semantic_added, 13, 1.8));
        copySqlBtn_->setStyleSheet(
            QStringLiteral("color:%1; font-weight:600;").arg(p.semantic_added.name()));
        QTimer::singleShot(1200, this, [this]() {
            const auto& pal = ThemeManager::instance().palette();
            copySqlBtn_->setText(QStringLiteral("复制"));
            copySqlBtn_->setIcon(renderIcon(IconId::Copy, pal.text_secondary, 13, 1.55));
            copySqlBtn_->setStyleSheet(QString());
        });
    });
    connect(sendSqlBtn_, &QPushButton::clicked, this, [this]() {
        const QString sql = sqlPreviewEdit_->toPlainText().trimmed();
        if (!sql.isEmpty()) {
            emit sendSqlToWorkbenchRequested(sql);
        }
    });
    connect(profileDrawer_, &ColumnProfileDrawer::closeRequested, this, [this]() {
        clearProfile();
        setInspectorTab(0);
    });

    applyTheme();
}

void PipelinePanel::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    adjustTimelineSplit();
}

void PipelinePanel::setPipeline(const PipelineDef& pipeline, int activePreviewStep,
                                const QString& compiledSql) {
    const int prevStepCount = displayedSteps_;
    pipeline_ = pipeline;
    activePreviewStep_ = activePreviewStep;
    compiledSql_ = compiledSql;
    displayedSteps_ = static_cast<int>(pipeline_.steps.size());
    tabBar_->setTabBadge(0, QString::number(pipeline_.steps.size()));

    const int n = displayedSteps_;
    if (n == 0 || activePreviewStep_ == kPreviewSourceOnly) {
        selectedStepIndex_ = -1;
    } else if (activePreviewStep_ >= 0 && activePreviewStep_ < n) {
        selectedStepIndex_ = activePreviewStep_;
    } else if (n > prevStepCount || selectedStepIndex_ < 0 || selectedStepIndex_ >= n) {
        // D2-e：新增步骤自动跟选末步，避免滞留在旧步骤的详情 CTE
        selectedStepIndex_ = n - 1;
    }

    const QString srcText = pipeline_.source_relation.empty()
                                ? QStringLiteral("未选择源表")
                                : studio::toQ(pipeline_.source_relation);
    QFontMetrics fm(ThemeManager::instance().uiFont(13, QFont::Medium));
    sourceChipBtn_->setText(fm.elidedText(srcText, Qt::ElideRight, 148));
    sourceChipBtn_->setToolTip(QStringLiteral("数据源：%1（点击可回溯至原始源表）").arg(srcText));

    sqlPreviewEdit_->setPlainText(compiledSql);
    updateSqlScopeBadge();
    rebuildCards();
    rebuildStepDetailPane();
    adjustTimelineSplit();
}

void PipelinePanel::selectStepForDetail(int index) {
    const int n = static_cast<int>(pipeline_.steps.size());
    if (index >= 0 && index < n) {
        selectedStepIndex_ = index;
    } else {
        selectedStepIndex_ = -1;
    }
    rebuildCards();
    rebuildStepDetailPane();
}

void PipelinePanel::clear() {
    pipeline_ = PipelineDef{};
    compiledSql_.clear();
    activePreviewStep_ = kPreviewAllSteps;
    selectedStepIndex_ = -1;
    displayedSteps_ = 0;
    tabBar_->setTabBadge(0, QStringLiteral("0"));
    sourceChipBtn_->setText(QStringLiteral("未选择源表"));
    sqlPreviewEdit_->clear();
    updateSqlScopeBadge();
    rebuildCards();
    rebuildStepDetailPane();
    clearProfile();
}

QString PipelinePanel::previewSql() const {
    return sqlPreviewEdit_->toPlainText();
}

void PipelinePanel::setInspectorTab(int tabIndex) {
    const int clamped = std::clamp(tabIndex, 0, 2);
    tabBar_->setCurrentIndex(clamped, true);
    tabStack_->setCurrentIndex(clamped);
    if (clamped == 0) {
        adjustTimelineSplit();
    }
}

int PipelinePanel::currentInspectorTab() const {
    return tabStack_->currentIndex();
}

void PipelinePanel::setAvailableColumns(const std::vector<ColumnSchema>& columns) {
    availableColumns_ = columns;
    rebuildProfileEmptyPills();
    if (pipeline_.steps.empty()) {
        rebuildStepDetailPane();
    }
}

void PipelinePanel::showProfileLoading(const QString& columnName, const QString& typeLabel) {
    profileDrawer_->showLoading(columnName, typeLabel);
    profileStack_->setCurrentIndex(1);
}

void PipelinePanel::showProfile(const ColumnFullProfile& profile) {
    profileDrawer_->setProfile(profile);
    profileStack_->setCurrentIndex(1);
}

void PipelinePanel::showProfileError(const QString& columnName, const QString& errorMessage) {
    profileDrawer_->showError(columnName, errorMessage);
    profileStack_->setCurrentIndex(1);
}

void PipelinePanel::clearProfile() {
    profileStack_->setCurrentIndex(0);
}

void PipelinePanel::updateSqlScopeBadge() {
    const int n = static_cast<int>(pipeline_.steps.size());
    if (n == 0 || activePreviewStep_ == kPreviewSourceOnly) {
        sqlScopeLabel_->setText(QStringLiteral("原始数据源"));
    } else if (activePreviewStep_ >= 0 && activePreviewStep_ < n - 1) {
        sqlScopeLabel_->setText(QStringLiteral("截至第 %1 步").arg(activePreviewStep_ + 1));
    } else {
        sqlScopeLabel_->setText(QStringLiteral("全部 %1 步").arg(n));
    }
}

void PipelinePanel::adjustTimelineSplit() {
    if (!stepsSplitter_) return;
    const int availH = std::max(360, stepsSplitter_->height() > 0 ? stepsSplitter_->height() : 720);
    const int stepCount = static_cast<int>(pipeline_.steps.size());
    const int maxTopH = static_cast<int>(availH * 0.52);
    const int minBottomH = static_cast<int>(availH * 0.44);
    const int contentTopH = (stepCount == 0) ? 104 : (stepCount * 56 + 18);
    const int desiredTopH = std::clamp(contentTopH, 100, std::min(maxTopH, availH - minBottomH));
    const int bottomH = std::max(minBottomH, availH - desiredTopH);
    stepsSplitter_->setSizes({desiredTopH, bottomH});
}

QString PipelinePanel::extractStepCteSql(int stepIndex) const {
    if (stepIndex < 0 || static_cast<size_t>(stepIndex) >= pipeline_.steps.size()) {
        QString srcBody = extractNamedCteBody(compiledSql_, QStringLiteral("_src"));
        if (!srcBody.isEmpty()) return srcBody;
        if (!compiledSql_.trimmed().isEmpty()) return compiledSql_.trimmed();
        if (!pipeline_.source_relation.empty()) {
            return QStringLiteral("SELECT *\nFROM \"%1\"")
                .arg(studio::toQ(pipeline_.source_relation));
        }
        return QStringLiteral("-- 请先选择一个数据表或分析工作表");
    }

    // 匹配该步骤对应的 step_<k> CTE（注意跳过禁用步骤计数）
    int enabledOrdinal = 0;
    const auto& target = pipeline_.steps[static_cast<size_t>(stepIndex)];
    if (!target.enabled) {
        return QStringLiteral("-- 此步骤已停用（未编入当前执行计划）\n-- %1")
            .arg(studio::describeStepSummary(target));
    }
    for (int i = 0; i <= stepIndex; ++i) {
        if (pipeline_.steps[static_cast<size_t>(i)].enabled) {
            ++enabledOrdinal;
        }
    }

    QString body = extractNamedCteBody(compiledSql_, QStringLiteral("step_%1").arg(stepIndex + 1));
    if (body.isEmpty() && enabledOrdinal != stepIndex + 1) {
        body = extractNamedCteBody(compiledSql_, QStringLiteral("step_%1").arg(enabledOrdinal));
    }
    if (!body.isEmpty()) return body;

    return QStringLiteral("-- 时间旅行边界之外，切换至末步可查看编译结果\n-- %1")
        .arg(studio::describeStepSummary(target));
}

void PipelinePanel::rebuildStepDetailPane() {
    while (QLayoutItem* item = detailParamsLayout_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }

    const auto& p = ThemeManager::instance().palette();
    const int n = static_cast<int>(pipeline_.steps.size());
    const bool hasStep = (selectedStepIndex_ >= 0 && selectedStepIndex_ < n);

    auto addParamRow = [&](const QString& key, const QString& val, bool isLast) {
        auto* rowW = new QWidget(detailParamsHost_);
        rowW->setObjectName(QStringLiteral("stepParamRow"));
        rowW->setStyleSheet(
            isLast ? QStringLiteral("QWidget#stepParamRow { background:transparent; }")
                   : QStringLiteral("QWidget#stepParamRow { background:transparent; border-bottom:1px solid %1; }")
                         .arg(p.border_hairline.name()));
        auto* rl = new QHBoxLayout(rowW);
        rl->setContentsMargins(0, 3, 0, 5);
        rl->setSpacing(8);

        auto* kLbl = new QLabel(key, rowW);
        kLbl->setFixedWidth(58);
        kLbl->setFont(ThemeManager::instance().captionFont(12, false));
        kLbl->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        kLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent; border:none;").arg(p.text_muted.name()));

        auto* vLbl = new QLabel(val, rowW);
        vLbl->setWordWrap(true);
        vLbl->setFont(ThemeManager::instance().captionFont(12, true));
        vLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent; border:none;").arg(p.text_primary.name()));

        rl->addWidget(kLbl, 0);
        rl->addWidget(vLbl, 1);
        detailParamsLayout_->addWidget(rowW);
    };

    if (!hasStep) {
        detailStepBadge_->setText(QStringLiteral("SRC"));
        const QString srcName = pipeline_.source_relation.empty()
                                    ? QStringLiteral("未选择数据源")
                                    : studio::toQ(pipeline_.source_relation);
        detailStepTitle_->setText(srcName);
        detailStepState_->setText(QStringLiteral("源表"));
        detailStepState_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.accent.name()));

        addParamRow(QStringLiteral("数据源"), srcName, false);
        addParamRow(QStringLiteral("字段规模"),
                    QStringLiteral("%1 列").arg(availableColumns_.size()), false);
        addParamRow(QStringLiteral("步骤数量"),
                    QStringLiteral("%1 步").arg(n), true);

        detailSqlCaption_->setText(QStringLiteral("源表查询 SQL 预览"));
        detailCteEdit_->setPlainText(extractStepCteSql(-1));
        detailActionBar_->setVisible(false);
        return;
    }

    const auto& st = pipeline_.steps[static_cast<size_t>(selectedStepIndex_)];
    detailStepBadge_->setText(QStringLiteral("S%1").arg(selectedStepIndex_ + 1));

    const QString titleText =
        st.label.empty() ? studio::toQ(step_kind_label_zh(st.kind)) : studio::toQ(st.label);
    QFontMetrics tfm(ThemeManager::instance().uiFont(13, QFont::DemiBold));
    detailStepTitle_->setText(tfm.elidedText(titleText, Qt::ElideRight, 170));
    detailStepTitle_->setToolTip(titleText);

    if (!st.enabled) {
        detailStepState_->setText(QStringLiteral("已停用"));
        detailStepState_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
    } else if (activePreviewStep_ == selectedStepIndex_ && selectedStepIndex_ < n - 1) {
        detailStepState_->setText(QStringLiteral("时间旅行"));
        detailStepState_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.semantic_changed.name()));
    } else {
        detailStepState_->setText(QStringLiteral("生效中"));
        detailStepState_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.semantic_added.name()));
    }

    const auto rows = buildStructuredStepParams(st);
    for (size_t i = 0; i < rows.size(); ++i) {
        addParamRow(rows[i].first, rows[i].second, i + 1 == rows.size());
    }

    detailSqlCaption_->setText(
        QStringLiteral("步骤 %1 CTE 预览 (step_%1)").arg(selectedStepIndex_ + 1));
    detailCteEdit_->setPlainText(extractStepCteSql(selectedStepIndex_));

    detailToggleBtn_->setText(st.enabled ? QStringLiteral("停用") : QStringLiteral("启用"));
    detailActionBar_->setVisible(true);
}

void PipelinePanel::rebuildProfileEmptyPills() {
    while (QLayoutItem* item = profilePillsLayout_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }

    const auto& p = ThemeManager::instance().palette();
    for (const auto& col : availableColumns_) {
        const QString colName = studio::toQ(col.name);
        auto* btn = new QPushButton(profilePillsHost_);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFixedHeight(32);
        btn->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3; "
                           "border-radius:6px; padding:0px 10px; text-align:left; font-size:13px; }"
                           "QPushButton:hover { background:%4; border-color:%5; }")
                .arg(p.bg_surface.name(), p.text_primary.name(), p.border_hairline.name(),
                     p.bg_hover.name(), p.border_strong.name()));

        auto* rLay = new QHBoxLayout(btn);
        rLay->setContentsMargins(10, 0, 10, 0);
        rLay->setSpacing(6);
        auto* nLbl = new QLabel(colName, btn);
        nLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nLbl->setFont(ThemeManager::instance().uiFont(13, QFont::Medium));
        nLbl->setStyleSheet(QStringLiteral("color:%1; background:transparent;")
                                .arg(p.text_primary.name()));
        auto* tLbl = new QLabel(studio::toQ(col.duckdb_type), btn);
        tLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        tLbl->setFont(ThemeManager::instance().monoFont(11.0));
        tLbl->setStyleSheet(QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
        rLay->addWidget(nLbl, 1);
        rLay->addWidget(tLbl, 0);

        connect(btn, &QPushButton::clicked, this, [this, colName]() {
            emit inspectColumnRequested(colName);
        });
        profilePillsLayout_->addWidget(btn);
    }
    profilePillsLayout_->addStretch(1);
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
    const int stepCount = static_cast<int>(pipeline_.steps.size());
    const bool isSourcePreview = (activePreviewStep_ == kPreviewSourceOnly) || (stepCount == 0);
    const int effectivePreview =
        isSourcePreview ? -1
                        : ((activePreviewStep_ < 0 || activePreviewStep_ >= stepCount)
                               ? (stepCount - 1)
                               : activePreviewStep_);

    sourceChipBtn_->setChecked(isSourcePreview);
    sourceChipBtn_->setIcon(
        renderIcon(IconId::Database, isSourcePreview ? p.accent : p.text_secondary, 13, 1.6));

    auto makeMiniIconBtn = [&](IconId icon, const QString& tip, QWidget* parent) {
        auto* b = new QPushButton(parent);
        b->setProperty("stepIcon", true);
        b->setFixedSize(20, 20);
        b->setIconSize(QSize(12, 12));
        b->setIcon(renderIcon(icon, p.text_muted, 12, 1.6));
        b->setToolTip(tip);
        return b;
    };

    for (int i = 0; i < stepCount; ++i) {
        const auto& step = pipeline_.steps[static_cast<size_t>(i)];
        const bool isActivePreview = (effectivePreview == i);
        const bool isInspected = (selectedStepIndex_ == i);
        const bool isAfterPreview = (i > effectivePreview);
        const bool dimmed = (!step.enabled || isAfterPreview);

        // D2-e：仅当前查看步骤高亮普鲁士蓝；时间旅行预览点（或与查看步不同步时）以独立「预览点」徽章区分
        auto* row = new CompactTimelineStepRow(
            i > 0, i + 1 < stepCount, isInspected, dimmed, i + 1,
            [this, i]() {
                selectedStepIndex_ = i;
                rebuildStepDetailPane();
                emit previewStepSelected(i);
            },
            [this, i]() { emit editStepRequested(i); }, cardsHost_);

        auto* vLay = new QVBoxLayout(row->card());
        vLay->setContentsMargins(9, 5, 7, 5);
        vLay->setSpacing(2);

        // Line 1: 复选框 + 13px SemiBold 标题 + 严格悬停微动作（零多余圆点！）
        auto* line1 = new QHBoxLayout();
        line1->setContentsMargins(0, 0, 0, 0);
        line1->setSpacing(6);

        auto* enableBox = new QCheckBox(row->card());
        enableBox->setChecked(step.enabled);
        enableBox->setFixedSize(16, 16);
        enableBox->setToolTip(QStringLiteral("启用或暂时禁用此步骤"));
        connect(enableBox, &QCheckBox::toggled, this,
                [this, i](bool on) { emit toggleStepEnabledRequested(i, on); });

        const QString titleText = step.label.empty()
                                      ? studio::toQ(step_kind_label_zh(step.kind))
                                      : studio::toQ(step.label);
        auto* labelLbl = new QLabel(row->card());
        QFont tf = ThemeManager::instance().uiFont(13, QFont::DemiBold);
        labelLbl->setFont(tf);
        labelLbl->setText(QFontMetrics(tf).elidedText(titleText, Qt::ElideRight, 196));
        labelLbl->setToolTip(titleText);
        labelLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;")
                .arg(dimmed ? p.text_muted.name() : p.text_primary.name()));

        auto* actionsWrap = new QWidget(row->card());
        actionsWrap->setObjectName(QStringLiteral("stepHoverActions"));
        actionsWrap->setStyleSheet(QStringLiteral("QWidget#stepHoverActions { background:transparent; }"));
        auto* actLay = new QHBoxLayout(actionsWrap);
        actLay->setContentsMargins(0, 0, 0, 0);
        actLay->setSpacing(1);

        auto* upBtn = makeMiniIconBtn(IconId::ArrowUp, QStringLiteral("上移此步骤"), actionsWrap);
        upBtn->setEnabled(i > 0);
        auto* dnBtn = makeMiniIconBtn(IconId::ArrowDown, QStringLiteral("下移此步骤"), actionsWrap);
        dnBtn->setEnabled(i + 1 < stepCount);
        auto* editBtn = makeMiniIconBtn(IconId::Edit, QStringLiteral("编辑步骤配置"), actionsWrap);
        auto* delBtn = makeMiniIconBtn(IconId::Trash, QStringLiteral("删除此步骤"), actionsWrap);

        connect(upBtn, &QPushButton::clicked, this,
                [this, i]() { emit moveStepRequested(i, i - 1); });
        connect(dnBtn, &QPushButton::clicked, this,
                [this, i]() { emit moveStepRequested(i, i + 1); });
        connect(editBtn, &QPushButton::clicked, this,
                [this, i]() { emit editStepRequested(i); });
        connect(delBtn, &QPushButton::clicked, this,
                [this, i]() { emit deleteStepRequested(i); });

        actLay->addWidget(upBtn);
        actLay->addWidget(dnBtn);
        actLay->addWidget(editBtn);
        actLay->addWidget(delBtn);
        row->setHoverActionsWidget(actionsWrap);

        line1->addWidget(enableBox, 0, Qt::AlignVCenter);
        line1->addWidget(labelLbl, 1, Qt::AlignVCenter);
        line1->addWidget(actionsWrap, 0, Qt::AlignVCenter);
        vLay->addLayout(line1);

        // Line 2: 12px 简洁摘要 + 可选时间旅行标注
        auto* line2 = new QHBoxLayout();
        line2->setContentsMargins(22, 0, 0, 0);
        line2->setSpacing(6);

        const QString sumFull = studio::describeStepSummary(step);
        auto* subLbl = new QLabel(row->card());
        QFont sf = ThemeManager::instance().captionFont(12);
        subLbl->setFont(sf);
        subLbl->setText(QFontMetrics(sf).elidedText(sumFull, Qt::ElideRight, 198));
        subLbl->setToolTip(sumFull);
        subLbl->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;")
                .arg(dimmed ? p.text_faint.name() : p.text_secondary.name()));
        line2->addWidget(subLbl, 1);

        if (isActivePreview && (i < stepCount - 1 || !isInspected)) {
            auto* ttLbl = new QLabel(QStringLiteral("预览点"), row->card());
            ttLbl->setFont(ThemeManager::instance().captionFont(12, true));
            ttLbl->setStyleSheet(
                QStringLiteral("background:%1; color:%2; border-radius:4px; padding:0px 5px;")
                    .arg(p.semantic_changed_bg.name(), p.semantic_changed.name()));
            line2->addWidget(ttLbl, 0);
        }
        vLay->addLayout(line2);

        cardsLayout_->addWidget(row);
    }

    if (stepCount == 0 && !pipeline_.source_relation.empty()) {
        auto* emptyHint = new QLabel(
            QStringLiteral("尚未添加变换步骤。\n点击「添加步骤」或在列头右键快速筛选与排序。"),
            cardsHost_);
        emptyHint->setWordWrap(true);
        emptyHint->setAlignment(Qt::AlignCenter);
        emptyHint->setFont(ThemeManager::instance().captionFont(12));
        emptyHint->setStyleSheet(
            QStringLiteral("color:%1; padding:18px 10px; background:transparent;")
                .arg(p.text_muted.name()));
        cardsLayout_->addWidget(emptyHint);
    }

    cardsLayout_->addStretch(1);
}

void PipelinePanel::applyTheme() {
    const auto& p = ThemeManager::instance().palette();

    if (tabHeader_) {
        tabHeader_->update();
    }
    if (profileStack_) {
        profileStack_->setStyleSheet(
            QStringLiteral("QStackedWidget#inspectorProfileStack { background:%1; }")
                .arg(p.bg_chrome.name()));
    }
    sourceSubBar_->setObjectName(QStringLiteral("sourceSubBar"));
    sourceSubBar_->setStyleSheet(
        QStringLiteral("QWidget#sourceSubBar { background:%1; border-bottom:1px solid %2; }")
            .arg(p.bg_chrome.name(), p.border_hairline.name()));
    sqlSubBar_->setObjectName(QStringLiteral("sqlSubBar"));
    sqlSubBar_->setStyleSheet(
        QStringLiteral("QWidget#sqlSubBar { background:%1; border-bottom:1px solid %2; }")
            .arg(p.bg_chrome.name(), p.border_hairline.name()));

    sqlScopeLabel_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; border-radius:4px; padding:2px 7px; "
                       "font-size:12px; font-weight:500;")
            .arg(p.bg_recessed.name(), p.text_secondary.name()));

    if (stepDetailPane_) {
        // B5 单一所有权：移除 border-top，由上方 AurryHairlineSplitter 独占 1px 细线
        stepDetailPane_->setStyleSheet(
            QStringLiteral(
                "QWidget#stepDetailPane { background:%1; border:none; }"
                "QWidget#stepDetailHeader { background:%3; border-bottom:1px solid %2; }"
                "QWidget#stepDetailBody { background:%1; }"
                "QWidget#stepDetailActions { background:%4; border-top:1px solid %2; }")
                .arg(p.bg_surface.name(), p.border_hairline.name(), p.bg_subtle.name(),
                     p.bg_chrome.name()));
    }
    if (detailStepBadge_) {
        detailStepBadge_->setStyleSheet(
            QStringLiteral("background:%1; color:%2; border-radius:4px; padding:1px 5px;")
                .arg(p.bg_recessed.name(), p.accent.name()));
    }
    if (detailStepTitle_) {
        detailStepTitle_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_primary.name()));
    }
    if (detailSqlCaption_) {
        detailSqlCaption_->setStyleSheet(
            QStringLiteral("color:%1; background:transparent;").arg(p.text_muted.name()));
    }
    if (detailCteEdit_) {
        detailCteEdit_->setStyleSheet(
            QStringLiteral("QPlainTextEdit#stepDetailCteCode { background:%1; color:%2; "
                           "border:1px solid %3; border-radius:6px; padding:6px 8px; }")
                .arg(p.bg_subtle.name(), p.text_primary.name(), p.border_hairline.name()));
    }
    if (detailCteHighlighter_) {
        detailCteHighlighter_->refreshColors();
    }
    if (sqlHighlighter_) {
        sqlHighlighter_->refreshColors();
    }

    collapseBtn_->setIcon(renderIcon(IconId::Close, p.text_secondary, 12, 1.7));
    addStepBtn_->setIcon(renderIcon(IconId::Plus, p.text_primary, 12, 1.75));
    refreshStepMenuIcons(addStepMenu_);

    copySqlBtn_->setIcon(renderIcon(IconId::Copy, p.text_secondary, 13, 1.55));
    sendSqlBtn_->setIcon(renderIcon(IconId::SqlTerminal, p.text_secondary, 13, 1.55));

    profileEmptyIcon_->setPixmap(renderIconPixmap(IconId::Columns, p.text_muted, 24, 1.5));
    profileEmptyHint_->setStyleSheet(
        QStringLiteral("color:%1; font-size:12px; background:transparent;")
            .arg(p.text_muted.name()));

    rebuildCards();
    rebuildStepDetailPane();
    rebuildProfileEmptyPills();
}

} // namespace aurry::ui
