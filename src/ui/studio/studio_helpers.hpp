#pragma once

#include "core/ingest_types.hpp"
#include "core/pipeline_types.hpp"
#include "core/sql_utils.hpp"
#include "core/types.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QStyle>
#include <QWidget>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aurry::ui::studio {

[[nodiscard]] inline QString toQ(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

[[nodiscard]] inline std::string toStd(const QString& s) {
    return s.toUtf8().toStdString();
}

inline void polishWidget(QWidget* w) {
    if (!w) return;
    if (auto* s = w->style()) {
        s->unpolish(w);
        s->polish(w);
    }
    w->update();
}

inline void applyButtonVariant(QAbstractButton* btn, const char* variant) {
    if (!btn) return;
    btn->setProperty("variant", QString::fromLatin1(variant));
    btn->setProperty("accent", std::string_view(variant) == "accent");
    polishWidget(btn);
}

[[nodiscard]] inline QColor primaryButtonFgColor() {
    return ThemeManager::instance().palette().primary_fg;
}

[[nodiscard]] inline IconId iconForStepKind(StepKind kind) noexcept {
    switch (kind) {
        case StepKind::ColumnOps: return IconId::Columns;
        case StepKind::Filter: return IconId::Filter;
        case StepKind::ComputeWindow: return IconId::Sigma;
        case StepKind::AggregatePivot: return IconId::GroupPivot;
        case StepKind::JoinSetOp: return IconId::LinkJoin;
        case StepKind::DedupeSample: return IconId::Sparkles;
        case StepKind::SortSlice: return IconId::Sort;
        case StepKind::RawSql: return IconId::Code;
    }
    return IconId::Sliders;
}

// v5 Alabaster-Zinc & Obsidian Ink restrained graphite / Cobalt-Iris ink (ZERO rainbow soup)
[[nodiscard]] inline QColor accentForStepKind(StepKind kind, bool /*dark*/) {
    const auto& p = ThemeManager::instance().palette();
    switch (kind) {
        case StepKind::Filter:
        case StepKind::AggregatePivot:
        case StepKind::SortSlice:
            return p.accent;          // Cobalt-Iris Focus
        case StepKind::JoinSetOp:
        case StepKind::ComputeWindow:
            return p.chart_ramp[1];   // Calm Slate-Cobalt
        case StepKind::ColumnOps:
        case StepKind::DedupeSample:
        case StepKind::RawSql:
            return p.text_secondary;  // Architectural Graphite / Cool-Zinc
    }
    return p.text_secondary;
}

// Aurry v5 Seamless Chrome QSS (Zero hard TopBar/StatusBar rules, zero colored stripes, zero disk PNGs)
[[nodiscard]] inline QString buildStudioChromeQss() {
    const auto& p = ThemeManager::instance().palette();

    QString qss = QStringLiteral(R"(
QWidget#studioTopBar {
  background: %BG_CHROME%; border: none;
}
QWidget#studioStatusBar {
  background: %BG_CHROME%; border: none;
}
QWidget#catalogPanel {
  background: %BG_CHROME%; border: none;
}
QWidget#pipelinePanel {
  background: %BG_CHROME%; border: none;
}
QWidget#pipelineRibbon {
  background: %BG_SURFACE%; border-bottom: 1px solid %BORDER_HAIRLINE%;
}
QWidget#drillBar {
  background: %BG_SUBTLE%; border-bottom: 1px solid %BORDER_HAIRLINE%;
}
QWidget#welcomeCanvas {
  background: %BG_SURFACE%;
}
QPushButton#workspacePillBtn {
  background: transparent; color: %TEXT_PRIMARY%; border: 1px solid transparent;
  border-radius: 7px; padding: 2px 18px 2px 7px; font-size: 13px; font-weight: 500; min-height: 22px;
}
QPushButton#workspacePillBtn:hover {
  background: %BG_HOVER%;
}
QPushButton#workspacePillBtn::menu-indicator {
  subcontrol-origin: padding;
  subcontrol-position: right center;
  right: 4px;
  width: 11px;
  height: 11px;
}
QPushButton#cmdPalettePill {
  background: %BG_SURFACE%; color: %TEXT_MUTED%; border: 1px solid %BORDER_HAIRLINE%;
  border-radius: 7px; padding: 0px 8px; font-size: 13px; font-weight: 400; text-align: left; min-height: 26px;
}
QPushButton#cmdPalettePill:hover {
  background: %BG_ELEVATED%; color: %TEXT_PRIMARY%; border-color: %BORDER_CONTROL%;
}
QPushButton#iconOnlyBtn {
  background: transparent; border: 1px solid transparent; border-radius: 7px;
  padding: 0px; min-height: 0px;
}
QPushButton#iconOnlyBtn:hover {
  background: %BG_HOVER%;
}
QPushButton#iconOnlyBtn:checked {
  background: %BG_ELEVATED%; border-color: %BORDER_HAIRLINE%;
}
QPushButton#addStepBtn {
  background-color: qlineargradient(x1:0, y1:0, x2:0, y2:1,
      stop:0 %CONTROL_TOP%, stop:1 %CONTROL_BOTTOM%);
  color: %TEXT_PRIMARY%; border: 1px solid %BORDER_CONTROL%;
  padding: 3px 22px 3px 9px; border-radius: 7px; font-size: 13px; font-weight: 500; min-height: 24px;
}
QPushButton#addStepBtn:hover {
  background: %BG_HOVER%; border-color: %BORDER_STRONG%;
}
QPushButton#addStepBtn::menu-indicator {
  subcontrol-origin: padding;
  subcontrol-position: right center;
  right: 6px;
  width: 11px;
  height: 11px;
}
QPushButton[ribbonAction="true"] {
  background: transparent; color: %TEXT_SECONDARY%; border: 1px solid transparent;
  border-radius: 6px; padding: 2px 8px; font-size: 13px; font-weight: 500; min-height: 22px;
}
QPushButton[ribbonAction="true"]:hover {
  background: %BG_HOVER%; color: %TEXT_PRIMARY%;
}
QPushButton[ribbonAction="true"]:checked {
  background: %BG_ELEVATED%; color: %TEXT_PRIMARY%; border-color: %BORDER_HAIRLINE%; font-weight: 600;
}
QPushButton[ribbonAction="true"]::menu-indicator {
  image: none; width: 0px;
}
QPushButton[chip="true"] {
  background: %BG_SUBTLE%; color: %TEXT_SECONDARY%; border: 1px solid %BORDER_HAIRLINE%;
  border-radius: 6px; min-height: 0px; padding: 2px 9px; font-size: 12px; font-weight: 500;
}
QPushButton[chip="true"]:hover {
  background: %BG_HOVER%; color: %TEXT_PRIMARY%; border-color: %BORDER_CONTROL%;
}
QPushButton[chip="true"]:checked {
  background: %BG_ELEVATED%; color: %TEXT_PRIMARY%; border-color: %BORDER_STRONG%; font-weight: 600;
}
QPushButton[stepIcon="true"] {
  background: transparent; border: none; border-radius: 5px;
  padding: 0px; min-height: 0px;
}
QPushButton[stepIcon="true"]:hover {
  background: %BG_HOVER%;
}
QFrame[sectionCard="true"] {
  background: %BG_SUBTLE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QPlainTextEdit#sqlPreviewCode {
  background: %BG_SURFACE%; color: %TEXT_PRIMARY%; border: none; padding: 10px 12px;
}
QTreeWidget#catalogTree {
  background: transparent; border: none; outline: none; padding: 2px 0px;
}
QTreeWidget#catalogTree::branch {
  background: transparent; image: none; border: none;
}
QTreeWidget#catalogTree::item {
  border: none; padding: 0px;
}
QLabel[kbd="true"] {
  background: %BG_RECESSED%; color: %TEXT_MUTED%; border: 1px solid %BORDER_HAIRLINE%;
  border-radius: 4px; padding: 1px 5px; font-family: "JetBrains Mono", "IBM Plex Sans SC", "Inter";
  font-size: 11px; font-weight: 500;
}
QAbstractScrollArea::corner {
  background: transparent;
}
)");

    qss.replace(QStringLiteral("%BG_CHROME%"), p.bg_chrome.name());
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BG_SUBTLE%"), p.bg_subtle.name());
    qss.replace(QStringLiteral("%BG_ELEVATED%"), p.bg_elevated.name());
    qss.replace(QStringLiteral("%BG_RECESSED%"), p.bg_recessed.name());
    qss.replace(QStringLiteral("%BG_HOVER%"), p.bg_hover.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%BORDER_CONTROL%"), p.border_control.name());
    qss.replace(QStringLiteral("%BORDER_STRONG%"), p.border_strong.name());
    qss.replace(QStringLiteral("%CONTROL_TOP%"), p.control_top.name());
    qss.replace(QStringLiteral("%CONTROL_BOTTOM%"), p.control_bottom.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_SECONDARY%"), p.text_secondary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%ACCENT%"), p.accent.name());
    qss.replace(QStringLiteral("%ACCENT_SUBTLE%"), p.accent_subtle.name());
    return qss;
}

[[nodiscard]] inline QString filterOpLabelZh(FilterOp op) {
    switch (op) {
        case FilterOp::Eq: return QStringLiteral("等于 (=)");
        case FilterOp::Neq: return QStringLiteral("不等于 (!=)");
        case FilterOp::Gt: return QStringLiteral("大于 (>)");
        case FilterOp::Gte: return QStringLiteral("大于等于 (>=)");
        case FilterOp::Lt: return QStringLiteral("小于 (<)");
        case FilterOp::Lte: return QStringLiteral("小于等于 (<=)");
        case FilterOp::Between: return QStringLiteral("介于区间");
        case FilterOp::NotBetween: return QStringLiteral("不在区间");
        case FilterOp::Contains: return QStringLiteral("包含文本");
        case FilterOp::NotContains: return QStringLiteral("不包含文本");
        case FilterOp::StartsWith: return QStringLiteral("开头为");
        case FilterOp::EndsWith: return QStringLiteral("结尾为");
        case FilterOp::Regex: return QStringLiteral("正则匹配");
        case FilterOp::NotRegex: return QStringLiteral("正则不匹配");
        case FilterOp::IsNull: return QStringLiteral("为空 (NULL)");
        case FilterOp::IsNotNull: return QStringLiteral("非空 (NOT NULL)");
        case FilterOp::IsBlank: return QStringLiteral("为空白字符");
        case FilterOp::IsNotBlank: return QStringLiteral("非空白字符");
        case FilterOp::InList: return QStringLiteral("在列表中 (IN)");
        case FilterOp::NotInList: return QStringLiteral("不在列表中 (NOT IN)");
    }
    return QStringLiteral("等于 (=)");
}

[[nodiscard]] inline QString filterOpCompactSymbol(FilterOp op) {
    switch (op) {
        case FilterOp::Eq: return QStringLiteral("=");
        case FilterOp::Neq: return QStringLiteral("≠");
        case FilterOp::Gt: return QStringLiteral(">");
        case FilterOp::Gte: return QStringLiteral("≥");
        case FilterOp::Lt: return QStringLiteral("<");
        case FilterOp::Lte: return QStringLiteral("≤");
        case FilterOp::Between: return QStringLiteral("介于");
        case FilterOp::NotBetween: return QStringLiteral("外于");
        case FilterOp::Contains: return QStringLiteral("含");
        case FilterOp::NotContains: return QStringLiteral("不含");
        case FilterOp::StartsWith: return QStringLiteral("前缀");
        case FilterOp::EndsWith: return QStringLiteral("后缀");
        case FilterOp::Regex: return QStringLiteral("~");
        case FilterOp::NotRegex: return QStringLiteral("!~");
        case FilterOp::IsNull: return QStringLiteral("为空");
        case FilterOp::IsNotNull: return QStringLiteral("非空");
        case FilterOp::IsBlank: return QStringLiteral("空白");
        case FilterOp::IsNotBlank: return QStringLiteral("非空白");
        case FilterOp::InList: return QStringLiteral("∈");
        case FilterOp::NotInList: return QStringLiteral("∉");
    }
    return QStringLiteral("=");
}

[[nodiscard]] inline bool filterOpNeedsNoValue(FilterOp op) noexcept {
    return op == FilterOp::IsNull || op == FilterOp::IsNotNull ||
           op == FilterOp::IsBlank || op == FilterOp::IsNotBlank;
}

[[nodiscard]] inline bool filterOpNeedsTwoValues(FilterOp op) noexcept {
    return op == FilterOp::Between || op == FilterOp::NotBetween;
}

[[nodiscard]] inline bool filterOpIsList(FilterOp op) noexcept {
    return op == FilterOp::InList || op == FilterOp::NotInList;
}

[[nodiscard]] inline QString aggFuncLabelZh(AggFunc f) {
    switch (f) {
        case AggFunc::CountAll: return QStringLiteral("总行数 COUNT(*)");
        case AggFunc::Count: return QStringLiteral("非空计数 COUNT");
        case AggFunc::CountDistinct: return QStringLiteral("去重计数 COUNT DISTINCT");
        case AggFunc::Sum: return QStringLiteral("求和 SUM");
        case AggFunc::Avg: return QStringLiteral("均值 AVG");
        case AggFunc::Median: return QStringLiteral("中位数 MEDIAN");
        case AggFunc::Min: return QStringLiteral("最小值 MIN");
        case AggFunc::Max: return QStringLiteral("最大值 MAX");
        case AggFunc::Stddev: return QStringLiteral("标准差 STDDEV");
        case AggFunc::Quantile: return QStringLiteral("分位数 QUANTILE");
        case AggFunc::StringAgg: return QStringLiteral("文本拼接 STRING_AGG");
        case AggFunc::ArgMax: return QStringLiteral("最大对应 ARG_MAX");
        case AggFunc::ArgMin: return QStringLiteral("最小对应 ARG_MIN");
    }
    return QStringLiteral("总行数 COUNT(*)");
}

[[nodiscard]] inline QString windowFuncLabelZh(WindowFunc f) {
    switch (f) {
        case WindowFunc::RowNumber: return QStringLiteral("行号 ROW_NUMBER");
        case WindowFunc::Rank: return QStringLiteral("跳跃排名 RANK");
        case WindowFunc::DenseRank: return QStringLiteral("致密排名 DENSE_RANK");
        case WindowFunc::Ntile: return QStringLiteral("等频分桶 NTILE");
        case WindowFunc::Sum: return QStringLiteral("窗口求和 SUM");
        case WindowFunc::Avg: return QStringLiteral("窗口均值 AVG");
        case WindowFunc::Count: return QStringLiteral("窗口计数 COUNT");
        case WindowFunc::Min: return QStringLiteral("窗口最小 MIN");
        case WindowFunc::Max: return QStringLiteral("窗口最大 MAX");
        case WindowFunc::PctOfGroup: return QStringLiteral("组内占比 (%)");
        case WindowFunc::RunningSum: return QStringLiteral("累计求和 Running Sum");
        case WindowFunc::Lag: return QStringLiteral("前移取行 LAG");
        case WindowFunc::Lead: return QStringLiteral("后移取行 LEAD");
        case WindowFunc::FirstValue: return QStringLiteral("分区首值 FIRST_VALUE");
        case WindowFunc::LastValue: return QStringLiteral("分区末值 LAST_VALUE");
        case WindowFunc::CumulativePct: return QStringLiteral("累计占比 Cumulative %");
        case WindowFunc::PctChange: return QStringLiteral("环比变化率 Pct Change");
    }
    return QStringLiteral("行号 ROW_NUMBER");
}

[[nodiscard]] inline QString joinTypeLabelZh(JoinType t) {
    switch (t) {
        case JoinType::Inner: return QStringLiteral("内连接 INNER JOIN");
        case JoinType::Left: return QStringLiteral("左连接 LEFT JOIN");
        case JoinType::Right: return QStringLiteral("右连接 RIGHT JOIN");
        case JoinType::Full: return QStringLiteral("全外连接 FULL OUTER JOIN");
        case JoinType::Semi: return QStringLiteral("半连接 SEMI JOIN（仅保留匹配）");
        case JoinType::Anti: return QStringLiteral("反连接 ANTI JOIN（仅保留未匹配）");
        case JoinType::AsofLeft: return QStringLiteral("时序左连接 ASOF LEFT JOIN（最近邻匹配）");
        case JoinType::AsofInner: return QStringLiteral("时序内连接 ASOF INNER JOIN（最近邻匹配）");
    }
    return QStringLiteral("左连接 LEFT JOIN");
}

[[nodiscard]] inline QString setOpLabelZh(SetOpType t) {
    switch (t) {
        case SetOpType::UnionAll: return QStringLiteral("纵向合并 UNION ALL（保留重复）");
        case SetOpType::UnionDistinct: return QStringLiteral("纵向去重合并 UNION");
        case SetOpType::Intersect: return QStringLiteral("交集 INTERSECT");
        case SetOpType::Except: return QStringLiteral("差集 EXCEPT");
    }
    return QStringLiteral("纵向合并 UNION ALL（保留重复）");
}

[[nodiscard]] inline QString columnActionLabelZh(ColumnActionKind k) {
    switch (k) {
        case ColumnActionKind::Rename: return QStringLiteral("重命名列");
        case ColumnActionKind::Cast: return QStringLiteral("类型转换");
        case ColumnActionKind::FillNull: return QStringLiteral("填充空值 (NULL)");
        case ColumnActionKind::Trim: return QStringLiteral("去除空白");
        case ColumnActionKind::RegexReplace: return QStringLiteral("正则替换");
        case ColumnActionKind::Split: return QStringLiteral("拆分列");
        case ColumnActionKind::Upper: return QStringLiteral("转大写");
        case ColumnActionKind::Lower: return QStringLiteral("转小写");
        case ColumnActionKind::JsonExtract: return QStringLiteral("JSON / 嵌套提取");
        case ColumnActionKind::DateTrunc: return QStringLiteral("日期截断");
        case ColumnActionKind::NullIfBlank: return QStringLiteral("空白转 NULL");
        case ColumnActionKind::FillFromColumn: return QStringLiteral("从其他列补空");
    }
    return QStringLiteral("列变换");
}

[[nodiscard]] inline QString sourceFormatLabelZh(SourceFormat f) {
    switch (f) {
        case SourceFormat::Auto: return QStringLiteral("自动识别");
        case SourceFormat::Csv: return QStringLiteral("CSV");
        case SourceFormat::Xlsx: return QStringLiteral("Excel (.xlsx)");
        case SourceFormat::Parquet: return QStringLiteral("Parquet");
        case SourceFormat::Json: return QStringLiteral("JSON");
        case SourceFormat::Sqlite: return QStringLiteral("SQLite");
        case SourceFormat::DuckDb: return QStringLiteral("DuckDB");
        case SourceFormat::FolderBatch: return QStringLiteral("文件夹批量合并");
        case SourceFormat::ClipboardText: return QStringLiteral("剪贴板文本");
    }
    return QStringLiteral("未知格式");
}

[[nodiscard]] inline QString valueTypeFromCategory(LogicalCategory cat) {
    switch (cat) {
        case LogicalCategory::Integer:
        case LogicalCategory::Decimal:
        case LogicalCategory::Float:
            return QStringLiteral("number");
        case LogicalCategory::Boolean:
            return QStringLiteral("bool");
        case LogicalCategory::Date:
            return QStringLiteral("date");
        case LogicalCategory::Timestamp:
            return QStringLiteral("timestamp");
        default:
            return QStringLiteral("text");
    }
}

[[nodiscard]] inline QString summarizeFilterNode(const FilterNode& node) {
    if (!node.is_group) {
        if (node.column.empty()) return QStringLiteral("未配置条件");
        QString col = toQ(node.column);
        if (filterOpNeedsNoValue(node.op)) {
            return QStringLiteral("%1 %2").arg(col, filterOpCompactSymbol(node.op));
        }
        if (filterOpIsList(node.op)) {
            return QStringLiteral("%1 %2 (%3 项)")
                .arg(col, filterOpCompactSymbol(node.op))
                .arg(node.values.size());
        }
        if (filterOpNeedsTwoValues(node.op)) {
            return QStringLiteral("%1 %2 [%3, %4]")
                .arg(col, filterOpCompactSymbol(node.op), toQ(node.value), toQ(node.value2));
        }
        QString rhs = node.compare_to_column ? QStringLiteral("列[%1]").arg(toQ(node.value))
                                             : toQ(node.value);
        if (!node.compare_to_column && node.value_type == "number") {
            rhs = toQ(format_number_grouped(node.value, true));
        }
        return QStringLiteral("%1 %2 %3").arg(col, filterOpCompactSymbol(node.op), rhs);
    }
    if (node.children.empty()) return QStringLiteral("空条件组");
    QStringList parts;
    for (size_t i = 0; i < node.children.size() && i < 3; ++i) {
        parts.append(summarizeFilterNode(node.children[i]));
    }
    if (node.children.size() > 3) {
        parts.append(QStringLiteral("等 %1 项").arg(node.children.size()));
    }
    QString sep = (node.logic == LogicOp::And) ? QStringLiteral(" 且 ") : QStringLiteral(" 或 ");
    QString joined = parts.join(sep);
    return node.negate ? QStringLiteral("非(%1)").arg(joined) : joined;
}

[[nodiscard]] inline QString describeStepSummary(const PipelineStep& step) {
    switch (step.kind) {
        case StepKind::ColumnOps: {
            const auto& s = std::get<ColumnOpsSpec>(step.spec);
            QStringList bits;
            if (!s.selected_columns.empty()) {
                bits << QStringLiteral("保留 %1 列").arg(s.selected_columns.size());
            } else if (!s.hidden_columns.empty()) {
                bits << QStringLiteral("隐藏 %1 列").arg(s.hidden_columns.size());
            }
            if (!s.actions.empty()) {
                bits << QStringLiteral("%1 项清洗").arg(s.actions.size());
            }
            return bits.isEmpty() ? QStringLiteral("保持全部列") : bits.join(QStringLiteral(" · "));
        }
        case StepKind::Filter: {
            const auto& s = std::get<FilterSpec>(step.spec);
            return summarizeFilterNode(s.root);
        }
        case StepKind::ComputeWindow: {
            const auto& s = std::get<ComputeWindowSpec>(step.spec);
            if (s.items.empty()) return QStringLiteral("未定义派生列");
            QStringList names;
            for (size_t i = 0; i < s.items.size() && i < 3; ++i) {
                names << toQ(s.items[i].output_column);
            }
            return QStringLiteral("新增 %1 列: %2")
                .arg(s.items.size())
                .arg(names.join(QStringLiteral(", ")));
        }
        case StepKind::AggregatePivot: {
            const auto& s = std::get<AggregatePivotSpec>(step.spec);
            if (s.mode == AggregateMode::Pivot) {
                return QStringLiteral("透视 [%1] 统计 [%2]")
                    .arg(toQ(s.pivot.pivot_column), toQ(s.pivot.value_column));
            }
            if (s.mode == AggregateMode::Unpivot) {
                return QStringLiteral("逆透视 %1 列 → %2 / %3")
                    .arg(s.unpivot.unpivot_columns.size())
                    .arg(toQ(s.unpivot.name_column), toQ(s.unpivot.value_column));
            }
            QString grp = s.group_by.empty()
                              ? QStringLiteral("全表汇总")
                              : QStringLiteral("按 %1 维度").arg(s.group_by.size());
            QString extra = s.rollup ? QStringLiteral(" · 含小计") : QString();
            return QStringLiteral("%1 · %2 项指标%3")
                .arg(grp)
                .arg(s.aggregations.size())
                .arg(extra);
        }
        case StepKind::JoinSetOp: {
            const auto& s = std::get<JoinSetOpSpec>(step.spec);
            if (s.mode == JoinSetMode::SetOp) {
                return QStringLiteral("%1 ← %2")
                    .arg(setOpLabelZh(s.set_op).section(' ', 0, 0), toQ(s.right_source));
            }
            return QStringLiteral("%1 [%2] (%3 键)")
                .arg(joinTypeLabelZh(s.join_type).section(' ', 0, 0), toQ(s.right_source))
                .arg(s.keys.size());
        }
        case StepKind::DedupeSample: {
            const auto& s = std::get<DedupeSampleSpec>(step.spec);
            if (s.mode == DedupeSampleMode::Deduplicate) {
                return QStringLiteral("按 %1 列去重（保留%2）")
                    .arg(s.key_columns.size())
                    .arg(s.keep == KeepWhich::First ? QStringLiteral("首条") : QStringLiteral("末条"));
            }
            if (s.mode == DedupeSampleMode::FindDuplicates) {
                return QStringLiteral("按 %1 列查重（≥ %2 次）")
                    .arg(s.key_columns.size())
                    .arg(s.min_dup_count);
            }
            QString unit = (s.sample_size_mode == SampleSizeMode::Percent)
                               ? QStringLiteral("%1%").arg(s.sample_value, 0, 'f', 1)
                               : QStringLiteral("%1 行").arg(static_cast<int64_t>(s.sample_value));
            return QStringLiteral("抽样 %1 (种子 %2)").arg(unit).arg(s.seed);
        }
        case StepKind::SortSlice: {
            const auto& s = std::get<SortSliceSpec>(step.spec);
            QStringList bits;
            if (!s.sort_keys.empty()) {
                QStringList ks;
                for (size_t i = 0; i < s.sort_keys.size() && i < 2; ++i) {
                    ks << QStringLiteral("%1 %2").arg(
                        toQ(s.sort_keys[i].column),
                        s.sort_keys[i].ascending ? QStringLiteral("↑") : QStringLiteral("↓"));
                }
                if (s.sort_keys.size() > 2) ks << QStringLiteral("…");
                bits << ks.join(QStringLiteral(", "));
            }
            if (s.slice_mode == SliceMode::LimitOffset) {
                bits << QStringLiteral("取 %1 行").arg(s.limit);
            } else if (s.slice_mode == SliceMode::TopN) {
                bits << QStringLiteral("Top %1").arg(s.limit);
            } else if (s.slice_mode == SliceMode::BottomN) {
                bits << QStringLiteral("Bottom %1").arg(s.limit);
            }
            return bits.isEmpty() ? QStringLiteral("未配置排序") : bits.join(QStringLiteral(" · "));
        }
        case StepKind::RawSql: {
            const auto& s = std::get<RawSqlSpec>(step.spec);
            QString compact = toQ(s.sql).simplified();
            if (compact.size() > 44) compact = compact.left(44) + QStringLiteral("…");
            return compact.isEmpty() ? QStringLiteral("自定义 SQL 节点") : compact;
        }
    }
    return {};
}

// 38px 内联 PipelineRibbon 芯片短文案（精炼单行，强制 CJK 与数字半角空格）
[[nodiscard]] inline QString describeStepChipShort(const PipelineStep& step) {
    switch (step.kind) {
        case StepKind::ColumnOps: {
            const auto& s = std::get<ColumnOpsSpec>(step.spec);
            if (!s.actions.empty()) return QStringLiteral("清洗：%1 项").arg(s.actions.size());
            if (!s.selected_columns.empty()) return QStringLiteral("选列：%1 列").arg(s.selected_columns.size());
            if (!s.hidden_columns.empty()) return QStringLiteral("隐藏：%1 列").arg(s.hidden_columns.size());
            return QStringLiteral("列管理");
        }
        case StepKind::Filter: {
            const auto& s = std::get<FilterSpec>(step.spec);
            if (s.root.is_group && s.root.children.size() == 1 && !s.root.children[0].is_group) {
                return QStringLiteral("筛选：%1").arg(summarizeFilterNode(s.root.children[0]));
            }
            if (!s.root.is_group) {
                return QStringLiteral("筛选：%1").arg(summarizeFilterNode(s.root));
            }
            return QStringLiteral("筛选：%1 条件").arg(s.root.children.size());
        }
        case StepKind::ComputeWindow: {
            const auto& s = std::get<ComputeWindowSpec>(step.spec);
            if (s.items.size() == 1) {
                return QStringLiteral("派生：%1").arg(toQ(s.items[0].output_column));
            }
            return QStringLiteral("派生：%1 列").arg(s.items.size());
        }
        case StepKind::AggregatePivot: {
            const auto& s = std::get<AggregatePivotSpec>(step.spec);
            if (s.mode == AggregateMode::Pivot) return QStringLiteral("透视：%1").arg(toQ(s.pivot.pivot_column));
            if (s.mode == AggregateMode::Unpivot) return QStringLiteral("逆透视：%1 列").arg(s.unpivot.unpivot_columns.size());
            if (s.group_by.empty()) return QStringLiteral("汇总：%1 指标").arg(s.aggregations.size());
            return QStringLiteral("汇总：%1 维度").arg(s.group_by.size());
        }
        case StepKind::JoinSetOp: {
            const auto& s = std::get<JoinSetOpSpec>(step.spec);
            return (s.mode == JoinSetMode::SetOp ? QStringLiteral("合并：%1") : QStringLiteral("关联：%1"))
                .arg(toQ(s.right_source));
        }
        case StepKind::DedupeSample: {
            const auto& s = std::get<DedupeSampleSpec>(step.spec);
            if (s.mode == DedupeSampleMode::Deduplicate) return QStringLiteral("去重：%1 列").arg(s.key_columns.size());
            if (s.mode == DedupeSampleMode::FindDuplicates) return QStringLiteral("查重：%1 列").arg(s.key_columns.size());
            return QStringLiteral("抽样");
        }
        case StepKind::SortSlice: {
            const auto& s = std::get<SortSliceSpec>(step.spec);
            if (!s.sort_keys.empty()) {
                return QStringLiteral("排序：%1 %2").arg(
                    toQ(s.sort_keys[0].column),
                    s.sort_keys[0].ascending ? QStringLiteral("↑") : QStringLiteral("↓"));
            }
            if (s.slice_mode == SliceMode::TopN) return QStringLiteral("Top %1").arg(s.limit);
            if (s.slice_mode == SliceMode::BottomN) return QStringLiteral("Bottom %1").arg(s.limit);
            if (s.slice_mode == SliceMode::LimitOffset) return QStringLiteral("取 %1 行").arg(s.limit);
            return QStringLiteral("排序切片");
        }
        case StepKind::RawSql:
            return step.label.empty() ? QStringLiteral("SQL 节点") : toQ(step.label);
    }
    return toQ(step_kind_label_zh(step.kind));
}

[[nodiscard]] inline QString formatGroupedInt(int64_t value, bool grouped = true) {
    return toQ(format_number_grouped(std::to_string(value), grouped));
}

[[nodiscard]] inline QString formatGroupedDouble(double value, bool grouped = true) {
    if (!std::isfinite(value)) return QStringLiteral("-");
    char buf[64];
    if (std::fabs(value - std::round(value)) < 1e-9 && std::fabs(value) < 1e15) {
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f", value);
    }
    return toQ(format_number_grouped(buf, grouped));
}

[[nodiscard]] inline QString formatSelectionStatsZh(const SelectionStats& st, bool grouped) {
    if (st.cell_count <= 0) {
        return QString();
    }
    QStringList parts;
    parts << QStringLiteral("%1 格").arg(formatGroupedInt(st.cell_count, grouped));
    if (st.sum.has_value()) {
        parts << QStringLiteral("求和 %1").arg(formatGroupedDouble(*st.sum, grouped));
    }
    if (st.avg.has_value()) {
        parts << QStringLiteral("均值 %1").arg(formatGroupedDouble(*st.avg, grouped));
    }
    if (!st.sum.has_value()) {
        parts << QStringLiteral("非空 %1").arg(formatGroupedInt(st.non_null_count, grouped));
        parts << QStringLiteral("去重 %1").arg(formatGroupedInt(st.distinct_count, grouped));
    }
    return parts.join(QStringLiteral(" · "));
}

// 模糊子序列匹配打分（返回 < 0 表示不匹配，越高越靠前）
[[nodiscard]] inline int fuzzyScore(const QString& query, const QString& haystack) {
    const QString q = query.trimmed().toLower();
    if (q.isEmpty()) return 100;
    const QString h = haystack.toLower();

    const qsizetype exactPos = h.indexOf(q);
    if (exactPos >= 0) {
        return 1000 - static_cast<int>(exactPos) * 5 - static_cast<int>(h.size() - q.size());
    }

    int score = 0;
    qsizetype qi = 0;
    int consecutive = 0;
    for (qsizetype hi = 0; hi < h.size() && qi < q.size(); ++hi) {
        if (h[hi] == q[qi]) {
            ++qi;
            ++consecutive;
            score += 10 + consecutive * 6;
            if (hi == 0 || h[hi - 1] == ' ' || h[hi - 1] == '_' || h[hi - 1] == '/') {
                score += 15;
            }
        } else {
            consecutive = 0;
        }
    }
    if (qi < q.size()) return -1;
    return score - static_cast<int>(h.size());
}

// 提取 SQL 中的 $param 变量名（跳过引号与注释）
[[nodiscard]] inline QStringList extractSqlParamNames(const QString& sql) {
    QStringList out;
    QSet<QString> seen;
    const std::string s = toStd(sql);
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        char c = s[i];
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            i += 2;
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) ++i;
            if (i + 1 < n) i += 2;
            continue;
        }
        if (c == '\'') {
            ++i;
            while (i < n) {
                if (s[i] == '\'') {
                    if (i + 1 < n && s[i + 1] == '\'') {
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    ++i;
                }
            }
            continue;
        }
        if (c == '"') {
            ++i;
            while (i < n) {
                if (s[i] == '"') {
                    if (i + 1 < n && s[i + 1] == '"') {
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    ++i;
                }
            }
            continue;
        }
        if (c == '$' && i + 1 < n) {
            unsigned char next = static_cast<unsigned char>(s[i + 1]);
            if (std::isalpha(next) || next == '_' || next >= 0x80) {
                size_t start = i + 1;
                size_t j = start;
                while (j < n) {
                    unsigned char uc = static_cast<unsigned char>(s[j]);
                    if (std::isalnum(uc) || uc == '_' || uc >= 0x80) {
                        ++j;
                    } else {
                        break;
                    }
                }
                QString name = toQ(std::string_view(s).substr(start, j - start));
                if (!seen.contains(name)) {
                    seen.insert(name);
                    out.append(name);
                }
                i = j;
                continue;
            }
        }
        ++i;
    }
    return out;
}

enum class SqlCompletionKind {
    General = 0,
    FromOrJoinTable,
    QualifiedColumn,
};

struct SqlCompletionContext {
    SqlCompletionKind kind = SqlCompletionKind::General;
    QString prefix;
    QString qualifier;
    std::unordered_map<std::string, std::string> aliases;
};

[[nodiscard]] inline SqlCompletionContext analyzeSqlCompletionContext(
    const QString& sql, int cursorPos) {
    SqlCompletionContext ctx;
    const int clamped = std::clamp(cursorPos, 0, static_cast<int>(sql.size()));
    const QString before = sql.left(clamped);

    int pos = static_cast<int>(before.size()) - 1;
    auto isIdentChar = [](QChar ch) {
        return ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('$') ||
               ch.unicode() >= 0x4E00;
    };
    while (pos >= 0 && isIdentChar(before[pos])) {
        --pos;
    }
    ctx.prefix = before.mid(pos + 1);

    const QStringList rawTokens = sql.simplified().split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i + 1 < rawTokens.size(); ++i) {
        const QString kw = rawTokens[i].toUpper();
        if (kw == QLatin1String("FROM") || kw == QLatin1String("JOIN")) {
            QString tbl = rawTokens[i + 1];
            tbl.remove(QLatin1Char('"'));
            tbl.remove(QLatin1Char(','));
            tbl.remove(QLatin1Char(';'));
            if (!tbl.isEmpty() && !tbl.startsWith(QLatin1Char('('))) {
                const std::string tStd = toStd(tbl);
                ctx.aliases[tStd] = tStd;
                if (i + 2 < rawTokens.size()) {
                    QString next = rawTokens[i + 2];
                    int aliasIdx = i + 2;
                    if (next.compare(QLatin1String("AS"), Qt::CaseInsensitive) == 0 &&
                        i + 3 < rawTokens.size()) {
                        aliasIdx = i + 3;
                    }
                    QString aliasTok = rawTokens[aliasIdx];
                    aliasTok.remove(QLatin1Char('"'));
                    aliasTok.remove(QLatin1Char(','));
                    aliasTok.remove(QLatin1Char(';'));
                    const QString upperAlias = aliasTok.toUpper();
                    static const QSet<QString> kStopKw = {
                        QStringLiteral("WHERE"),  QStringLiteral("ON"),    QStringLiteral("GROUP"),
                        QStringLiteral("ORDER"),  QStringLiteral("LIMIT"), QStringLiteral("JOIN"),
                        QStringLiteral("LEFT"),   QStringLiteral("RIGHT"), QStringLiteral("INNER"),
                        QStringLiteral("FULL"),   QStringLiteral("CROSS"), QStringLiteral("UNION"),
                        QStringLiteral("HAVING"), QStringLiteral("SET"),   QStringLiteral("QUALIFY"),
                    };
                    if (!aliasTok.isEmpty() && !kStopKw.contains(upperAlias)) {
                        ctx.aliases[toStd(aliasTok)] = tStd;
                    }
                }
            }
        }
    }

    if (pos >= 0 && before[pos] == QLatin1Char('.')) {
        int qEnd = pos - 1;
        while (qEnd >= 0 && before[qEnd] == QLatin1Char('"')) --qEnd;
        int qStart = qEnd;
        while (qStart >= 0 && isIdentChar(before[qStart])) --qStart;
        ctx.qualifier = before.mid(qStart + 1, qEnd - qStart);
        ctx.kind = SqlCompletionKind::QualifiedColumn;
        return ctx;
    }

    QString prevChunk = before.left(pos + 1).trimmed();
    QStringList prevTokens = prevChunk.split(' ', Qt::SkipEmptyParts);
    if (!prevTokens.isEmpty()) {
        QString lastKw = prevTokens.last().toUpper();
        if (lastKw == QLatin1String("FROM") || lastKw == QLatin1String("JOIN") ||
            lastKw == QLatin1String("INTO") || lastKw == QLatin1String("TABLE")) {
            ctx.kind = SqlCompletionKind::FromOrJoinTable;
            return ctx;
        }
    }

    ctx.kind = SqlCompletionKind::General;
    return ctx;
}

} // namespace aurry::ui::studio
