#include "ui/studio/sql_workbench.hpp"

#include "core/sql_utils.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QCompleter>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMetaObject>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QStackedWidget>
#include <QStringListModel>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace aurry::ui {

namespace {

constexpr int kExplainRoleOpZh = Qt::UserRole + 1;
constexpr int kExplainRoleOpRaw = Qt::UserRole + 2;
constexpr int kExplainRoleTimingRatio = Qt::UserRole + 3;
constexpr int kExplainRoleCardRatio = Qt::UserRole + 4;
constexpr int kExplainRoleCardText = Qt::UserRole + 5;
constexpr int kExplainRowHeight = 34;

const QStringList& duckDbKeywords() {
    static const QStringList kWords = {
        QStringLiteral("SELECT"),     QStringLiteral("FROM"),       QStringLiteral("WHERE"),
        QStringLiteral("GROUP"),      QStringLiteral("BY"),         QStringLiteral("ORDER"),
        QStringLiteral("HAVING"),     QStringLiteral("LIMIT"),      QStringLiteral("OFFSET"),
        QStringLiteral("WITH"),       QStringLiteral("RECURSIVE"),  QStringLiteral("AS"),
        QStringLiteral("JOIN"),       QStringLiteral("LEFT"),       QStringLiteral("RIGHT"),
        QStringLiteral("INNER"),      QStringLiteral("OUTER"),      QStringLiteral("FULL"),
        QStringLiteral("CROSS"),      QStringLiteral("SEMI"),       QStringLiteral("ANTI"),
        QStringLiteral("ON"),         QStringLiteral("USING"),      QStringLiteral("UNION"),
        QStringLiteral("ALL"),        QStringLiteral("INTERSECT"),  QStringLiteral("EXCEPT"),
        QStringLiteral("DISTINCT"),   QStringLiteral("CASE"),       QStringLiteral("WHEN"),
        QStringLiteral("THEN"),       QStringLiteral("ELSE"),       QStringLiteral("END"),
        QStringLiteral("AND"),        QStringLiteral("OR"),         QStringLiteral("NOT"),
        QStringLiteral("IN"),         QStringLiteral("IS"),         QStringLiteral("NULL"),
        QStringLiteral("TRUE"),       QStringLiteral("FALSE"),      QStringLiteral("BETWEEN"),
        QStringLiteral("LIKE"),       QStringLiteral("ILIKE"),      QStringLiteral("OVER"),
        QStringLiteral("PARTITION"),  QStringLiteral("WINDOW"),     QStringLiteral("FILTER"),
        QStringLiteral("ROWS"),       QStringLiteral("RANGE"),      QStringLiteral("UNBOUNDED"),
        QStringLiteral("PRECEDING"),  QStringLiteral("FOLLOWING"),  QStringLiteral("CURRENT"),
        QStringLiteral("ROW"),        QStringLiteral("QUALIFY"),    QStringLiteral("PIVOT"),
        QStringLiteral("UNPIVOT"),    QStringLiteral("ROLLUP"),     QStringLiteral("CUBE"),
        QStringLiteral("EXCLUDE"),    QStringLiteral("REPLACE"),    QStringLiteral("SAMPLE"),
        QStringLiteral("REPEATABLE"), QStringLiteral("CREATE"),     QStringLiteral("TABLE"),
        QStringLiteral("VIEW"),       QStringLiteral("DROP"),       QStringLiteral("INSERT"),
        QStringLiteral("INTO"),       QStringLiteral("VALUES"),     QStringLiteral("UPDATE"),
        QStringLiteral("SET"),        QStringLiteral("DELETE"),     QStringLiteral("EXPLAIN"),
        QStringLiteral("ANALYZE"),    QStringLiteral("ASC"),        QStringLiteral("DESC"),
        QStringLiteral("NULLS"),      QStringLiteral("FIRST"),      QStringLiteral("LAST"),
        QStringLiteral("CAST"),       QStringLiteral("TRY_CAST"),   QStringLiteral("NAME"),
        QStringLiteral("VALUE"),      QStringLiteral("INCLUDE"),
    };
    return kWords;
}

const QStringList& duckDbFunctions() {
    static const QStringList kFuncs = {
        QStringLiteral("COUNT"),          QStringLiteral("SUM"),
        QStringLiteral("AVG"),            QStringLiteral("MIN"),
        QStringLiteral("MAX"),            QStringLiteral("MEDIAN"),
        QStringLiteral("STDDEV"),         QStringLiteral("QUANTILE_CONT"),
        QStringLiteral("STRING_AGG"),     QStringLiteral("COALESCE"),
        QStringLiteral("NULLIF"),         QStringLiteral("ROW_NUMBER"),
        QStringLiteral("RANK"),           QStringLiteral("DENSE_RANK"),
        QStringLiteral("NTILE"),          QStringLiteral("LAG"),
        QStringLiteral("LEAD"),           QStringLiteral("FIRST_VALUE"),
        QStringLiteral("LAST_VALUE"),     QStringLiteral("TRIM"),
        QStringLiteral("LTRIM"),          QStringLiteral("RTRIM"),
        QStringLiteral("UPPER"),          QStringLiteral("LOWER"),
        QStringLiteral("LENGTH"),         QStringLiteral("SUBSTR"),
        QStringLiteral("SPLIT_PART"),     QStringLiteral("REGEXP_MATCHES"),
        QStringLiteral("REGEXP_REPLACE"), QStringLiteral("STRFTIME"),
        QStringLiteral("DATE_TRUNC"),     QStringLiteral("DATE_PART"),
        QStringLiteral("QUARTER"),        QStringLiteral("YEAR"),
        QStringLiteral("MONTH"),          QStringLiteral("DAY"),
        QStringLiteral("ABS"),            QStringLiteral("ROUND"),
        QStringLiteral("CEIL"),           QStringLiteral("FLOOR"),
        QStringLiteral("HASH"),           QStringLiteral("CONCAT_WS"),
        QStringLiteral("LIST_FILTER"),    QStringLiteral("ARRAY_TO_STRING"),
        QStringLiteral("GROUPING_ID"),    QStringLiteral("GREATEST"),
        QStringLiteral("LEAST"),          QStringLiteral("READ_CSV"),
        QStringLiteral("READ_PARQUET"),   QStringLiteral("READ_JSON"),
    };
    return kFuncs;
}

// ============================================================================
// LineNumberGutter + Editorial 22px Line-Height Keeper for SqlCodeEditor
// ============================================================================

class LineNumberGutter : public QWidget {
public:
    explicit LineNumberGutter(SqlCodeEditor* editor) : QWidget(editor), editor_(editor) {}
    QSize sizeHint() const override { return QSize(editor_->lineNumberAreaWidth(), 0); }

    void applyLineHeightToRange(int position, int charsAdded) {
        if (applyingLineHeight_ || !editor_) return;
        auto* doc = editor_->document();
        if (!doc) return;

        const int startPos = std::clamp(position, 0, std::max(0, doc->characterCount() - 1));
        const int endPos =
            std::clamp(position + std::max(0, charsAdded), startPos,
                       std::max(0, doc->characterCount() - 1));
        QTextBlock firstBlk = doc->findBlock(startPos);
        QTextBlock lastBlk = doc->findBlock(endPos);

        bool needsFormat = false;
        for (QTextBlock b = firstBlk; b.isValid(); b = b.next()) {
            const auto bf = b.blockFormat();
            if (bf.lineHeightType() != QTextBlockFormat::FixedHeight ||
                std::abs(bf.lineHeight() - 21.0) > 0.1) {
                needsFormat = true;
                break;
            }
            if (b == lastBlk) break;
        }
        if (!needsFormat) return;

        applyingLineHeight_ = true;
        const bool wasModified = doc->isModified();
        const bool hasUndo = doc->availableUndoSteps() > 0;
        QTextCursor tc(firstBlk);
        if (lastBlk.isValid()) {
            tc.setPosition(lastBlk.position() + lastBlk.length() - 1, QTextCursor::KeepAnchor);
        }
        QTextBlockFormat fmt;
        fmt.setLineHeight(21.0, QTextBlockFormat::FixedHeight);
        if (hasUndo) {
            tc.joinPreviousEditBlock();
        } else {
            tc.beginEditBlock();
        }
        tc.mergeBlockFormat(fmt);
        tc.endEditBlock();
        if (!hasUndo) {
            doc->clearUndoRedoStacks();
        }
        doc->setModified(wasModified);
        applyingLineHeight_ = false;
    }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintLineNumberArea(this, event); }

private:
    SqlCodeEditor* editor_ = nullptr;
    bool applyingLineHeight_ = false;
};

// ============================================================================
// EXPLAIN ANALYZE Bilingual Mapping, Folding Algorithm & Extra-Info Cleaner
// ============================================================================

QString explainOperatorLabelZh(const QString& upperOp) {
    if (upperOp == QLatin1String("WINDOW")) return QStringLiteral("窗口计算");
    if (upperOp == QLatin1String("HASH_GROUP_BY") ||
        upperOp == QLatin1String("PERFECT_HASH_GROUP_BY")) {
        return QStringLiteral("哈希分组");
    }
    if (upperOp == QLatin1String("SEQ_SCAN")) return QStringLiteral("全表扫描");
    if (upperOp == QLatin1String("TABLE_SCAN")) return QStringLiteral("表扫描");
    if (upperOp == QLatin1String("ORDER_BY")) return QStringLiteral("排序");
    if (upperOp == QLatin1String("TOP_N")) return QStringLiteral("Top-N 排序");
    if (upperOp == QLatin1String("HASH_JOIN")) return QStringLiteral("哈希连接");
    if (upperOp == QLatin1String("NESTED_LOOP_JOIN") ||
        upperOp == QLatin1String("BLOCKWISE_NL_JOIN")) {
        return QStringLiteral("嵌套连接");
    }
    if (upperOp == QLatin1String("PIECEWISE_MERGE_JOIN") ||
        upperOp == QLatin1String("IE_JOIN")) {
        return QStringLiteral("归并连接");
    }
    if (upperOp == QLatin1String("ASOF_JOIN")) return QStringLiteral("时序连接");
    if (upperOp == QLatin1String("CROSS_PRODUCT")) return QStringLiteral("笛卡尔连接");
    if (upperOp == QLatin1String("DELIM_JOIN") || upperOp == QLatin1String("MARK_JOIN")) {
        return QStringLiteral("半连接");
    }
    if (upperOp == QLatin1String("FILTER")) return QStringLiteral("条件过滤");
    if (upperOp == QLatin1String("PROJECTION")) return QStringLiteral("列投影");
    if (upperOp == QLatin1String("LIMIT") || upperOp == QLatin1String("STREAMING_LIMIT")) {
        return QStringLiteral("行数限制");
    }
    if (upperOp == QLatin1String("UNGROUPED_AGGREGATE")) return QStringLiteral("全局聚合");
    if (upperOp == QLatin1String("CTE_SCAN")) return QStringLiteral("CTE 扫描");
    if (upperOp == QLatin1String("EXPLAIN_ANALYZE") || upperOp == QLatin1String("QUERY")) {
        return QStringLiteral("执行根节点");
    }
    if (upperOp == QLatin1String("COLUMN_DATA_SCAN")) return QStringLiteral("内存扫描");
    if (upperOp == QLatin1String("DUMMY_SCAN")) return QStringLiteral("常量扫描");
    if (upperOp == QLatin1String("UNION")) return QStringLiteral("联合合并");
    if (upperOp == QLatin1String("DISTINCT")) return QStringLiteral("去重");
    if (upperOp == QLatin1String("SAMPLE")) return QStringLiteral("抽样");
    if (upperOp == QLatin1String("UNNEST")) return QStringLiteral("数组展开");
    if (upperOp == QLatin1String("PIVOT")) return QStringLiteral("透视汇总");
    return {};
}

// 过滤纯内部位置编号 (#0, #1, #2...)，保留真实列名与人类可读表达式
QString stripInternalIndexTokens(const QString& listText) {
    static const QRegularExpression kPureIndexRe(QStringLiteral("^#\\d+$"));
    QStringList kept;
    int depth = 0;
    QString current;
    for (int i = 0; i < listText.size(); ++i) {
        const QChar ch = listText[i];
        if (ch == QLatin1Char('(') || ch == QLatin1Char('[')) {
            ++depth;
            current.append(ch);
        } else if (ch == QLatin1Char(')') || ch == QLatin1Char(']')) {
            depth = std::max(0, depth - 1);
            current.append(ch);
        } else if (ch == QLatin1Char(',') && depth == 0) {
            const QString tok = current.trimmed();
            if (!tok.isEmpty() && !kPureIndexRe.match(tok).hasMatch()) {
                kept.append(tok);
            }
            current.clear();
        } else {
            current.append(ch);
        }
    }
    const QString lastTok = current.trimmed();
    if (!lastTok.isEmpty() && !kPureIndexRe.match(lastTok).hasMatch()) {
        kept.append(lastTok);
    }
    return kept.join(QStringLiteral(", "));
}

// 清洗 DuckDB EXPLAIN 内部噪声：剥离 Estimated Cardinality 与纯 #0,#1 投影，保留可读表达式
QString cleanExplainExtraInfo(const QString& raw, const QString& upperOp) {
    if (raw.trimmed().isEmpty()) {
        return QStringLiteral("—");
    }

    QString s = raw;
    static const QRegularExpression kDecompressRe(
        QStringLiteral("__internal_decompress_string\\(([^\\)]*)\\)"));
    s.replace(kDecompressRe, QStringLiteral("\\1"));
    static const QRegularExpression kInternalRe(
        QStringLiteral("__internal_[a-zA-Z0-9_]+\\(([^\\)]*)\\)"));
    s.replace(kInternalRe, QStringLiteral("\\1"));
    s.replace(QStringLiteral("count_star()"), QStringLiteral("COUNT(*)"), Qt::CaseInsensitive);
    s.replace(QStringLiteral("sum_no_overflow("), QStringLiteral("SUM("), Qt::CaseInsensitive);

    // 按顶层 ';' 或 '\n' 切分 Key: Value 片段
    QStringList rawSegments;
    int depth = 0;
    QString cur;
    for (int i = 0; i < s.size(); ++i) {
        const QChar ch = s[i];
        if (ch == QLatin1Char('(') || ch == QLatin1Char('[')) {
            ++depth;
            cur.append(ch);
        } else if (ch == QLatin1Char(')') || ch == QLatin1Char(']')) {
            depth = std::max(0, depth - 1);
            cur.append(ch);
        } else if ((ch == QLatin1Char(';') || ch == QLatin1Char('\n')) && depth == 0) {
            if (!cur.trimmed().isEmpty()) rawSegments.append(cur.trimmed());
            cur.clear();
        } else {
            cur.append(ch);
        }
    }
    if (!cur.trimmed().isEmpty()) rawSegments.append(cur.trimmed());

    QStringList meaningful;
    for (const QString& seg : rawSegments) {
        const qsizetype colon = seg.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            const QString cleaned = stripInternalIndexTokens(seg.simplified());
            if (!cleaned.isEmpty()) meaningful.append(cleaned);
            continue;
        }
        const QString key = seg.left(colon).trimmed();
        const QString keyLower = key.toLower();
        QString val = seg.mid(colon + 1).trimmed();

        // 彻底剔除估算基数与冗余扫描类型噪声（原始全量保留在 tooltip）
        if (keyLower.contains(QLatin1String("estimated cardinality")) ||
            keyLower == QLatin1String("cardinality")) {
            continue;
        }
        if (keyLower == QLatin1String("type") &&
            (val.compare(QLatin1String("Sequential Scan"), Qt::CaseInsensitive) == 0 ||
             val.compare(QLatin1String("SEQ_SCAN"), Qt::CaseInsensitive) == 0)) {
            continue;
        }

        if (keyLower == QLatin1String("projections") || keyLower == QLatin1String("projection")) {
            const QString cleaned = stripInternalIndexTokens(val);
            if (cleaned.isEmpty()) continue;
            if (upperOp == QLatin1String("SEQ_SCAN") || upperOp == QLatin1String("TABLE_SCAN")) {
                meaningful.append(QStringLiteral("读取列: %1").arg(cleaned));
            } else {
                meaningful.append(cleaned);
            }
            continue;
        }
        if (keyLower == QLatin1String("groups")) {
            const QString cleaned = stripInternalIndexTokens(val);
            if (cleaned.isEmpty()) continue;
            meaningful.append(QStringLiteral("分组: %1").arg(cleaned));
            continue;
        }
        if (keyLower == QLatin1String("table")) {
            if (val.startsWith(QLatin1String("memory.main."), Qt::CaseInsensitive)) {
                val = val.mid(12);
            } else if (val.startsWith(QLatin1String("main."), Qt::CaseInsensitive)) {
                val = val.mid(5);
            }
            if (!val.isEmpty()) meaningful.prepend(val);
            continue;
        }
        if (keyLower == QLatin1String("filters") || keyLower == QLatin1String("filter") ||
            keyLower == QLatin1String("expression") || keyLower == QLatin1String("expressions")) {
            if (!val.isEmpty()) meaningful.append(val);
            continue;
        }
        if (keyLower == QLatin1String("aggregates")) {
            if (!val.isEmpty()) meaningful.append(QStringLiteral("聚合: %1").arg(val));
            continue;
        }
        if (keyLower == QLatin1String("orders") || keyLower == QLatin1String("order by")) {
            if (!val.isEmpty()) meaningful.append(QStringLiteral("排序: %1").arg(val));
            continue;
        }
        if (keyLower == QLatin1String("join type") || keyLower == QLatin1String("conditions")) {
            if (!val.isEmpty()) meaningful.append(val);
            continue;
        }

        const QString cleanedVal = stripInternalIndexTokens(val);
        if (!cleanedVal.isEmpty()) {
            meaningful.append(cleanedVal);
        }
    }

    QString out = meaningful.join(QStringLiteral(" · ")).simplified();
    if (out.isEmpty()) {
        return QStringLiteral("—");
    }
    return out;
}

double sumExplainTiming(const ExplainNode& node) {
    double total = std::max(0.0, node.timing_ms);
    for (const auto& ch : node.children) {
        total += sumExplainTiming(ch);
    }
    return total;
}

int64_t maxExplainCardinality(const ExplainNode& node) {
    int64_t mx = std::max<int64_t>(0, node.cardinality);
    for (const auto& ch : node.children) {
        mx = std::max(mx, maxExplainCardinality(ch));
    }
    return mx;
}

void findHotspotExplainNode(const ExplainNode& node, QString& outOp, double& outMaxMs) {
    if (node.timing_ms > outMaxMs) {
        outMaxMs = node.timing_ms;
        outOp = studio::toQ(node.op_name);
    }
    for (const auto& ch : node.children) {
        findHotspotExplainNode(ch, outOp, outMaxMs);
    }
}

// 递归无损折叠耗时占比 < 1.5% 的单子内部 PROJECTION 节点（保留 100% 原始总耗时并保证至少 1 个顶层节点）
ExplainNode foldTrivialProjections(const ExplainNode& node, double totalMs, int& foldedCount) {
    std::vector<ExplainNode> foldedChildren;
    foldedChildren.reserve(node.children.size());
    for (const auto& ch : node.children) {
        foldedChildren.push_back(foldTrivialProjections(ch, totalMs, foldedCount));
    }

    const QString upperOp = studio::toQ(node.op_name).trimmed().toUpper();
    const double ratio = (totalMs > 1e-9) ? (std::max(0.0, node.timing_ms) / totalMs) : 0.0;
    const bool isTrivialProjection =
        (upperOp == QLatin1String("PROJECTION")) &&
        (foldedChildren.size() == 1) &&
        ((ratio < 0.015) ||
         (cleanExplainExtraInfo(studio::toQ(node.extra_info), upperOp) == QLatin1String("—") &&
          ratio < 0.05));

    if (isTrivialProjection) {
        ++foldedCount;
        return std::move(foldedChildren[0]);
    }

    ExplainNode out = node;
    out.children = std::move(foldedChildren);
    return out;
}

void paintExplainRowBackground(QPainter* painter, const QStyleOptionViewItem& option) {
    const auto& p = ThemeManager::instance().palette();
    QColor bg = p.bg_surface;
    if (option.state & QStyle::State_Selected) {
        bg = p.bg_selection;
    } else if (option.state & QStyle::State_MouseOver) {
        bg = p.bg_hover;
    }
    painter->fillRect(option.rect, bg);
    painter->setPen(QPen(p.grid_line, 1.0));
    painter->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
}

// ============================================================================
// ExplainOperatorDelegate — 1px Orthogonal Tree Connectors + Bare Bilingual Labels
// ============================================================================

class ExplainOperatorDelegate final : public QStyledItemDelegate {
public:
    explicit ExplainOperatorDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& /*option*/,
                   const QModelIndex& index) const override {
        const int depth = computeDepth(index);
        const QString zh = index.data(kExplainRoleOpZh).toString();
        const QString raw = index.data(kExplainRoleOpRaw).toString();
        const double ratio = index.data(kExplainRoleTimingRatio).toDouble();

        const QFont primaryFont =
            ThemeManager::instance().uiFont(13, ratio >= 0.50 ? QFont::DemiBold : QFont::Medium);
        const QFont tagFont = ThemeManager::instance().monoFont(11.0, false);

        const QString primaryText = zh.isEmpty() ? raw : zh;
        const int primaryW = QFontMetrics(primaryFont).horizontalAdvance(primaryText);
        const int tagW =
            (!zh.isEmpty() && !raw.isEmpty()) ? (8 + QFontMetrics(tagFont).horizontalAdvance(raw)) : 0;

        constexpr int kLeftPad = 14;
        constexpr int kIndentStep = 18;
        const int totalW = kLeftPad + depth * kIndentStep + (depth > 0 ? 4 : 0) + primaryW + tagW + 22;
        return QSize(std::max(196, totalW), kExplainRowHeight);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& p = ThemeManager::instance().palette();
        const auto* model = index.model();

        painter->save();
        paintExplainRowBackground(painter, option);

        constexpr int kLeftPad = 14;
        constexpr int kIndentStep = 18;

        // 收集从根到当前节点的祖先链，用于精确绘制 1px 正交树线 (│, ├─, └─)
        std::vector<QModelIndex> chain;
        for (QModelIndex cur = index; cur.isValid(); cur = cur.parent()) {
            chain.push_back(cur);
        }
        std::reverse(chain.begin(), chain.end());
        const int depth = std::max(0, static_cast<int>(chain.size()) - 1);

        const int topY = option.rect.top();
        const int botY = option.rect.bottom();
        const int midY = option.rect.top() + option.rect.height() / 2;

        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setPen(QPen(p.border_control, 1.0));

        // 1px orthogonal tree connectors (│, ├─, └─) aligned cleanly to the operator text baseline
        const auto lineX = [&](int lvl) {
            return option.rect.left() + kLeftPad + (lvl - 1) * kIndentStep + 6;
        };

        // 祖先垂直延展线 │
        for (int level = 1; level < depth; ++level) {
            const QModelIndex& anc = chain[static_cast<size_t>(level)];
            const bool ancHasNext =
                model && (anc.row() + 1 < model->rowCount(anc.parent()));
            if (ancHasNext) {
                const int x = lineX(level);
                painter->drawLine(x, topY, x, botY);
            }
        }

        // 当前节点分支肘线 ├─ / └─
        if (depth >= 1) {
            const bool hasNext =
                model && (index.row() + 1 < model->rowCount(index.parent()));
            const int x = lineX(depth);
            painter->drawLine(x, topY, x, hasNext ? botY : midY);
            painter->drawLine(x, midY, x + 12, midY);
        }

        // 若当前节点拥有子节点，向下延展至底边与子节点垂直线精准衔接
        if (model && model->rowCount(index) > 0) {
            const int childX = lineX(depth + 1);
            painter->drawLine(childX, midY + 11, childX, botY);
        }

        // 纯净双语算子标签（ZERO 彩虹分类圆点！）
        const QString zh = index.data(kExplainRoleOpZh).toString();
        const QString raw = index.data(kExplainRoleOpRaw).toString();
        const double ratio = index.data(kExplainRoleTimingRatio).toDouble();

        const QString primaryText = zh.isEmpty() ? raw : zh;
        const QFont primaryFont =
            ThemeManager::instance().uiFont(13, ratio >= 0.50 ? QFont::DemiBold : QFont::Medium);
        const QFont tagFont = ThemeManager::instance().monoFont(11.0, false);

        const int textX = option.rect.left() + kLeftPad + depth * kIndentStep + (depth > 0 ? 4 : 0);
        const int maxRight = option.rect.right() - 10;

        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setFont(primaryFont);
        painter->setPen(p.text_primary);
        const QFontMetrics primaryFm(primaryFont);
        const int primaryW = primaryFm.horizontalAdvance(primaryText);
        const QRect primaryRect(textX, option.rect.top(), std::max(0, maxRight - textX),
                                option.rect.height());
        painter->drawText(primaryRect, Qt::AlignLeft | Qt::AlignVCenter,
                          primaryFm.elidedText(primaryText, Qt::ElideRight, primaryRect.width()));

        if (!zh.isEmpty() && !raw.isEmpty()) {
            const int tagX = textX + primaryW + 8;
            if (tagX + 24 < maxRight) {
                painter->setFont(tagFont);
                painter->setPen(p.text_muted);
                const QFontMetrics tagFm(tagFont);
                const QRect tagRect(tagX, option.rect.top() + 1, maxRight - tagX,
                                    option.rect.height() - 1);
                painter->drawText(tagRect, Qt::AlignLeft | Qt::AlignVCenter,
                                  tagFm.elidedText(raw, Qt::ElideRight, tagRect.width()));
            }
        }

        painter->restore();
    }

private:
    static int computeDepth(const QModelIndex& index) {
        int d = 0;
        for (QModelIndex cur = index.parent(); cur.isValid(); cur = cur.parent()) {
            ++d;
        }
        return d;
    }
};

// ============================================================================
// ExplainWaterfallDelegate — Clean 8px Architectural Timing Waterfall (220px col)
// ============================================================================

class ExplainWaterfallDelegate final : public QStyledItemDelegate {
public:
    explicit ExplainWaterfallDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& /*option*/,
                   const QModelIndex& /*index*/) const override {
        return QSize(220, kExplainRowHeight);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& p = ThemeManager::instance().palette();
        const double ratio = std::clamp(index.data(kExplainRoleTimingRatio).toDouble(), 0.0, 1.0);
        const bool isHotspot = (ratio >= 0.50);
        const bool isWarm = (!isHotspot && ratio >= 0.15);

        painter->save();
        paintExplainRowBackground(painter, option);
        painter->setRenderHint(QPainter::Antialiasing, true);

        constexpr int kLeftMargin = 10;
        constexpr int kRightMargin = 12;
        constexpr int kTextSlotW = 84;
        constexpr int kGap = 10;
        constexpr int kBarH = 8;

        const int barW = std::max(36, option.rect.width() - kLeftMargin - kRightMargin - kTextSlotW - kGap);
        const int barY = option.rect.top() + (option.rect.height() - kBarH) / 2;
        const QRectF trackRect(option.rect.left() + kLeftMargin, barY, barW, kBarH);

        // 平滑无光泽背景轨
        painter->setPen(Qt::NoPen);
        painter->setBrush(p.bg_recessed);
        painter->drawRoundedRect(trackRect, 2.0, 2.0);

        // 三段克制矿物色：<15% 石墨灰 / 15-49% 矿物赭 / >=50% 朱砂热点（ZERO 霓虹火焰渐变）
        QColor barColor = p.sparkline_bar;
        if (isHotspot) barColor = p.semantic_removed;
        else if (isWarm) barColor = p.semantic_changed;

        const int fillW =
            (ratio > 0.0005) ? std::max(3, static_cast<int>(std::round(barW * ratio))) : 0;
        if (fillW > 0) {
            const QRectF fillRect(trackRect.left(), trackRect.top(), fillW, kBarH);
            painter->setBrush(barColor);
            painter->drawRoundedRect(fillRect, 2.0, 2.0);
        }

        // 右侧百分比与静谧「热点」字标
        const QString pctText = QStringLiteral("%1%").arg(ratio * 100.0, 0, 'f', 1);
        const QFont pctFont = ThemeManager::instance().monoFont(12.0, isHotspot || isWarm);
        const QFontMetrics pctFm(pctFont);
        const int pctW = pctFm.horizontalAdvance(pctText);
        const int textRight = option.rect.right() - kRightMargin;

        painter->setFont(pctFont);
        painter->setPen(isHotspot ? p.semantic_removed
                                  : (isWarm ? p.semantic_changed : p.text_secondary));
        painter->drawText(QRect(textRight - pctW - 2, option.rect.top(), pctW + 2,
                                option.rect.height()),
                          Qt::AlignRight | Qt::AlignVCenter, pctText);

        if (isHotspot) {
            const QFont hotFont = ThemeManager::instance().uiFont(12, QFont::DemiBold);
            const QString hotText = QStringLiteral("热点");
            const int hotW = QFontMetrics(hotFont).horizontalAdvance(hotText);
            const int hotRight = textRight - pctW - 7;
            if (hotRight - hotW > static_cast<int>(trackRect.right()) + 4) {
                painter->setFont(hotFont);
                painter->setPen(p.semantic_removed);
                painter->drawText(QRect(hotRight - hotW - 2, option.rect.top(), hotW + 2,
                                        option.rect.height()),
                                  Qt::AlignRight | Qt::AlignVCenter, hotText);
            }
        }

        painter->restore();
    }
};

// ============================================================================
// ExplainCardinalityDelegate — Subtle 6% Neutral Proportion Bar behind 13px Mono
// ============================================================================

class ExplainCardinalityDelegate final : public QStyledItemDelegate {
public:
    explicit ExplainCardinalityDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& /*option*/,
                   const QModelIndex& index) const override {
        const QString text = index.data(kExplainRoleCardText).toString();
        const int tw = QFontMetrics(ThemeManager::instance().monoFont(13.0, false)).horizontalAdvance(text);
        return QSize(std::max(100, tw + 28), kExplainRowHeight);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const double ratio = std::clamp(index.data(kExplainRoleCardRatio).toDouble(), 0.0, 1.0);
        const QString text = index.data(kExplainRoleCardText).toString();

        painter->save();
        paintExplainRowBackground(painter, option);
        painter->setRenderHint(QPainter::Antialiasing, true);

        if (ratio > 0.001) {
            const int padX = 8;
            const int maxW = std::max(0, option.rect.width() - padX * 2);
            const int barW = std::max(3, static_cast<int>(std::round(maxW * ratio)));
            const int barH = std::max(12, option.rect.height() - 10);
            const int barY = option.rect.top() + (option.rect.height() - barH) / 2;
            const QRectF barRect(option.rect.right() - padX - barW, barY, barW, barH);

            QColor wash = p.text_primary;
            wash.setAlphaF(tm.mode() == ThemeMode::Dark ? 0.08 : 0.06);
            painter->setPen(Qt::NoPen);
            painter->setBrush(wash);
            painter->drawRoundedRect(barRect, 2.0, 2.0);
        }

        painter->setFont(tm.monoFont(13.0, false));
        painter->setPen(p.text_primary);
        painter->drawText(option.rect.adjusted(8, 0, -12, 0), Qt::AlignRight | Qt::AlignVCenter,
                          text);
        painter->restore();
    }
};

// ============================================================================
// ExplainTextCellDelegate — Clean Timing (col 2) & Summary (col 4) Row Hairline
// ============================================================================

class ExplainTextCellDelegate final : public QStyledItemDelegate {
public:
    explicit ExplainTextCellDelegate(bool isTimingColumn, QObject* parent = nullptr)
        : QStyledItemDelegate(parent), isTimingColumn_(isTimingColumn) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QSize base = QStyledItemDelegate::sizeHint(option, index);
        base.setHeight(kExplainRowHeight);
        if (isTimingColumn_) {
            const int tw = QFontMetrics(ThemeManager::instance().monoFont(13.0, true))
                               .horizontalAdvance(index.data(Qt::DisplayRole).toString());
            base.setWidth(std::max(88, tw + 24));
        }
        return base;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& tm = ThemeManager::instance();
        const auto& p = tm.palette();
        const QString text = index.data(Qt::DisplayRole).toString();
        const double ratio = index.data(kExplainRoleTimingRatio).toDouble();

        painter->save();
        paintExplainRowBackground(painter, option);
        painter->setRenderHint(QPainter::Antialiasing, true);

        if (isTimingColumn_) {
            const QFont f = tm.monoFont(13.0, ratio >= 0.50);
            painter->setFont(f);
            painter->setPen(ratio >= 0.50 ? p.text_primary : p.text_secondary);
            painter->drawText(option.rect.adjusted(8, 0, -12, 0),
                              Qt::AlignRight | Qt::AlignVCenter, text);
        } else {
            const QFont f = tm.captionFont(12, false);
            painter->setFont(f);
            painter->setPen(text == QLatin1String("—") ? p.text_faint : p.text_secondary);
            const QRect textRect = option.rect.adjusted(10, 0, -12, 0);
            const QString elided =
                QFontMetrics(f).elidedText(text, Qt::ElideRight, std::max(0, textRect.width()));
            painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
        }

        painter->restore();
    }

private:
    bool isTimingColumn_ = false;
};

void buildExplainTreeItems(const ExplainNode& node, double totalMs, int64_t maxCard,
                           QTreeWidgetItem* parentItem, QTreeWidget* tree) {
    auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(tree);
    const QString rawOp = studio::toQ(node.op_name).trimmed();
    const QString upperOp = rawOp.toUpper();
    const QString zhOp = explainOperatorLabelZh(upperOp);
    const double ratio = (totalMs > 1e-9) ? std::clamp(node.timing_ms / totalMs, 0.0, 1.0) : 0.0;
    const double cardRatio =
        (maxCard > 0) ? std::clamp(static_cast<double>(node.cardinality) / static_cast<double>(maxCard),
                                   0.0, 1.0)
                      : 0.0;

    // Column 0: Bilingual operator metadata (rendered by ExplainOperatorDelegate)
    item->setData(0, kExplainRoleOpZh, zhOp);
    item->setData(0, kExplainRoleOpRaw, upperOp);
    item->setData(0, kExplainRoleTimingRatio, ratio);
    item->setToolTip(0, zhOp.isEmpty() ? upperOp : QStringLiteral("%1 (%2)").arg(zhOp, upperOp));

    // Column 1: Waterfall bar (rendered by ExplainWaterfallDelegate)
    item->setData(1, kExplainRoleTimingRatio, ratio);
    item->setToolTip(
        1, QStringLiteral("耗时占比 %1% (%2 ms)")
               .arg(ratio * 100.0, 0, 'f', 1)
               .arg(node.timing_ms, 0, 'f', 2));

    // Column 2: Timing (ms)
    item->setText(2, QStringLiteral("%1 ms").arg(node.timing_ms, 0, 'f', 2));
    item->setData(2, kExplainRoleTimingRatio, ratio);

    // Column 3: Output cardinality + subtle neutral proportion bar
    const QString cardText = studio::formatGroupedInt(node.cardinality);
    item->setData(3, kExplainRoleCardRatio, cardRatio);
    item->setData(3, kExplainRoleCardText, cardText);

    // Column 4: Cleaned human-readable operator summary (raw DuckDB details preserved in tooltip)
    const QString rawExtra = studio::toQ(node.extra_info).trimmed();
    item->setText(4, cleanExplainExtraInfo(rawExtra, upperOp));
    item->setData(4, kExplainRoleTimingRatio, ratio);
    if (!rawExtra.isEmpty()) {
        item->setToolTip(4, rawExtra);
    }

    for (const auto& ch : node.children) {
        buildExplainTreeItems(ch, totalMs, maxCard, item, tree);
    }
}

// 34px 底部标签栏容器：仅在底边绘制单像素 1px border_hairline（避免 QSS border-bottom 缩减
// contentsRect 导致与 AurryTabBar 底线叠成 2px 粗线，同时延续右侧按钮区底线）
class BottomTabStripWidget final : public QWidget {
public:
    explicit BottomTabStripWidget(QWidget* parent = nullptr) : QWidget(parent) {}

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_chrome);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.drawLine(0, height() - 1, width() - 1, height() - 1);
    }
};

} // namespace

// ============================================================================
// DuckDbSqlHighlighter — v4 Kogei Mineral Editorial Syntax Palette
// ============================================================================

DuckDbSqlHighlighter::DuckDbSqlHighlighter(QTextDocument* parent) : QSyntaxHighlighter(parent) {
    refreshColors();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](ThemeMode) {
        refreshColors();
        if (auto* doc = document()) {
            const bool wasBlocked = doc->blockSignals(true);
            rehighlight();
            doc->blockSignals(wasBlocked);
        }
    });
}

void DuckDbSqlHighlighter::refreshColors() {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    // Keywords: Mineral Prussian Ink, SemiBold
    keywordFmt_.setForeground(p.accent);
    keywordFmt_.setFontWeight(QFont::DemiBold);

    // Functions: Dark Slate / Prussian-Muted (WCAG > 6.5:1 on both Light & Dark paper)
    functionFmt_.setForeground(isDark ? QColor("#8FB3D4") : QColor("#365978"));
    functionFmt_.setFontWeight(QFont::Normal);

    // Strings: Botanical Patina
    stringFmt_.setForeground(p.semantic_added);

    // Quoted identifiers: True Sumi / Archival Silver-White
    identFmt_.setForeground(p.text_primary);

    // Numbers & $params: Raw Mineral Ochre
    numberFmt_.setForeground(p.semantic_changed);
    paramFmt_.setForeground(p.semantic_changed);
    paramFmt_.setFontWeight(QFont::DemiBold);

    // Comments: Stone-Grey / Graphite-Taupe italic
    commentFmt_.setForeground(p.text_muted);
    commentFmt_.setFontItalic(true);
}

void DuckDbSqlHighlighter::highlightBlock(const QString& text) {
    static const QSet<QString> kKeywordSet(duckDbKeywords().begin(), duckDbKeywords().end());
    static const QSet<QString> kFuncSet(duckDbFunctions().begin(), duckDbFunctions().end());

    const int n = static_cast<int>(text.size());
    int i = 0;
    int state = previousBlockState();
    if (state < 0) state = 0;

    if (state == 1) {
        int endIdx = text.indexOf(QStringLiteral("*/"));
        if (endIdx < 0) {
            setFormat(0, n, commentFmt_);
            setCurrentBlockState(1);
            return;
        }
        setFormat(0, endIdx + 2, commentFmt_);
        i = endIdx + 2;
        state = 0;
    }

    while (i < n) {
        const QChar c = text[i];

        if (c == QLatin1Char('-') && i + 1 < n && text[i + 1] == QLatin1Char('-')) {
            setFormat(i, n - i, commentFmt_);
            break;
        }
        if (c == QLatin1Char('/') && i + 1 < n && text[i + 1] == QLatin1Char('*')) {
            int endIdx = text.indexOf(QStringLiteral("*/"), i + 2);
            if (endIdx < 0) {
                setFormat(i, n - i, commentFmt_);
                setCurrentBlockState(1);
                return;
            }
            setFormat(i, endIdx + 2 - i, commentFmt_);
            i = endIdx + 2;
            continue;
        }
        if (c == QLatin1Char('\'')) {
            int start = i++;
            while (i < n) {
                if (text[i] == QLatin1Char('\'')) {
                    if (i + 1 < n && text[i + 1] == QLatin1Char('\'')) {
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    ++i;
                }
            }
            setFormat(start, i - start, stringFmt_);
            continue;
        }
        if (c == QLatin1Char('"')) {
            int start = i++;
            while (i < n) {
                if (text[i] == QLatin1Char('"')) {
                    if (i + 1 < n && text[i + 1] == QLatin1Char('"')) {
                        i += 2;
                    } else {
                        ++i;
                        break;
                    }
                } else {
                    ++i;
                }
            }
            setFormat(start, i - start, identFmt_);
            continue;
        }
        if (c == QLatin1Char('$') && i + 1 < n &&
            (text[i + 1].isLetter() || text[i + 1] == QLatin1Char('_'))) {
            int start = i++;
            while (i < n && (text[i].isLetterOrNumber() || text[i] == QLatin1Char('_'))) ++i;
            setFormat(start, i - start, paramFmt_);
            continue;
        }
        if (c.isDigit()) {
            int start = i++;
            while (i < n && (text[i].isDigit() || text[i] == QLatin1Char('.'))) ++i;
            setFormat(start, i - start, numberFmt_);
            continue;
        }
        if (c.isLetter() || c == QLatin1Char('_')) {
            int start = i++;
            while (i < n && (text[i].isLetterOrNumber() || text[i] == QLatin1Char('_'))) ++i;
            const QString word = text.mid(start, i - start).toUpper();
            if (kKeywordSet.contains(word)) {
                setFormat(start, i - start, keywordFmt_);
            } else if (kFuncSet.contains(word)) {
                setFormat(start, i - start, functionFmt_);
            }
            continue;
        }
        ++i;
    }

    setCurrentBlockState(0);
}

// ============================================================================
// SqlCodeEditor — Crisp 13px JetBrains Mono (calt=0) + 22px Editorial Rhythm
// ============================================================================

SqlCodeEditor::SqlCodeEditor(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(ThemeManager::instance().codeFont(13));
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setFrameShape(QFrame::NoFrame);
    document()->setDocumentMargin(10);
    setPlaceholderText(QStringLiteral(
        "-- 在此编写 DuckDB SQL 查询，按 ⌘↵ 执行当前语句，⌘⇧↵ 运行全部，支持 $变量 参数化"));

    auto* gutter = new LineNumberGutter(this);
    lineNumberArea_ = gutter;
    highlighter_ = new DuckDbSqlHighlighter(document());

    completionModel_ = new QStringListModel(this);
    completer_ = new QCompleter(completionModel_, this);
    completer_->setWidget(this);
    completer_->setCompletionMode(QCompleter::PopupCompletion);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchContains);

    connect(document(), &QTextDocument::contentsChange, gutter,
            [gutter](int pos, int /*charsRemoved*/, int charsAdded) {
                gutter->applyLineHeightToRange(pos, charsAdded);
            });
    connect(completer_, QOverload<const QString&>::of(&QCompleter::activated), this,
            &SqlCodeEditor::insertCompletion);
    connect(this, &QPlainTextEdit::blockCountChanged, this,
            &SqlCodeEditor::updateLineNumberAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &SqlCodeEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            &SqlCodeEditor::highlightCurrentLine);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    gutter->applyLineHeightToRange(0, 0);
    updateLineNumberAreaWidth(0);
    highlightCurrentLine();
    applyTheme();
}

void SqlCodeEditor::setCatalogSchema(
    const std::vector<RelationInfo>& relations,
    const std::unordered_map<std::string, std::vector<ColumnSchema>>& tableCols) {
    relations_ = relations;
    tableCols_ = tableCols;
}

void SqlCodeEditor::highlightErrorLine(int oneBasedLine) {
    errorLine_ = oneBasedLine;
    if (oneBasedLine >= 1) {
        QTextBlock blk = document()->findBlockByNumber(oneBasedLine - 1);
        if (blk.isValid()) {
            QTextCursor tc(blk);
            setTextCursor(tc);
            centerCursor();
        }
    }
    highlightCurrentLine();
    lineNumberArea_->update();
}

void SqlCodeEditor::clearErrorLine() {
    if (errorLine_ >= 0) {
        errorLine_ = -1;
        highlightCurrentLine();
        lineNumberArea_->update();
    }
}

QStringList SqlCodeEditor::currentCompletionSuggestions() const {
    const auto ctx =
        studio::analyzeSqlCompletionContext(toPlainText(), textCursor().position());
    QStringList items;
    QSet<QString> seen;
    auto push = [&](const QString& s) {
        if (!s.isEmpty() && !seen.contains(s)) {
            seen.insert(s);
            items.append(s);
        }
    };

    if (ctx.kind == studio::SqlCompletionKind::QualifiedColumn) {
        std::string targetTable = studio::toStd(ctx.qualifier);
        auto itAlias = ctx.aliases.find(targetTable);
        if (itAlias != ctx.aliases.end()) {
            targetTable = itAlias->second;
        }
        auto itCols = tableCols_.find(targetTable);
        if (itCols != tableCols_.end()) {
            for (const auto& c : itCols->second) push(studio::toQ(c.name));
        }
        return items;
    }

    if (ctx.kind == studio::SqlCompletionKind::FromOrJoinTable) {
        for (const auto& rel : relations_) push(studio::toQ(rel.name));
        return items;
    }

    for (const auto& [alias, tbl] : ctx.aliases) {
        (void)alias;
        auto itCols = tableCols_.find(tbl);
        if (itCols != tableCols_.end()) {
            for (const auto& c : itCols->second) push(studio::toQ(c.name));
        }
    }
    for (const auto& rel : relations_) push(studio::toQ(rel.name));
    for (const auto& [tbl, cols] : tableCols_) {
        (void)tbl;
        for (const auto& c : cols) push(studio::toQ(c.name));
    }
    for (const auto& fn : duckDbFunctions()) push(fn);
    for (const auto& kw : duckDbKeywords()) push(kw);
    return items;
}

int SqlCodeEditor::lineNumberAreaWidth() const {
    int digits = 2;
    int maxNum = std::max(1, blockCount());
    while (maxNum >= 10) {
        maxNum /= 10;
        ++digits;
    }
    const int digitW = QFontMetrics(ThemeManager::instance().monoFont(11.0, false))
                           .horizontalAdvance(QLatin1Char('9'));
    return 24 + digitW * digits;
}

void SqlCodeEditor::paintLineNumberArea(QWidget* area, QPaintEvent* event) {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    QPainter painter(area);
    painter.fillRect(event->rect(), p.bg_subtle);
    painter.setPen(p.border_hairline);
    painter.drawLine(area->width() - 1, event->rect().top(), area->width() - 1,
                     event->rect().bottom());

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int blockH = qRound(blockBoundingRect(block).height());
    int bottom = top + blockH;
    const int curBlock = textCursor().blockNumber();

    painter.setFont(tm.monoFont(11.0, false));
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            const bool isError = (blockNumber + 1 == errorLine_);
            const bool isCur = (blockNumber == curBlock);
            if (isError) {
                painter.fillRect(QRect(0, top, 2, blockH), p.semantic_removed);
                painter.setPen(p.semantic_removed);
            } else if (isCur) {
                painter.setPen(p.text_primary);
            } else {
                painter.setPen(p.text_muted);
            }
            painter.drawText(0, top, area->width() - 10, blockH,
                             Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(blockNumber + 1));
        }
        block = block.next();
        top = bottom;
        blockH = qRound(blockBoundingRect(block).height());
        bottom = top + blockH;
        ++blockNumber;
    }
}

void SqlCodeEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    QRect cr = contentsRect();
    lineNumberArea_->setGeometry(QRect(cr.left(), cr.top(), lineNumberAreaWidth(), cr.height()));
}

void SqlCodeEditor::keyPressEvent(QKeyEvent* event) {
    if (completer_ && completer_->popup()->isVisible()) {
        switch (event->key()) {
            case Qt::Key_Enter:
            case Qt::Key_Return:
            case Qt::Key_Escape:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
                event->ignore();
                return;
            default:
                break;
        }
    }

    if ((event->modifiers() & Qt::ControlModifier) &&
        (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (event->modifiers() & Qt::ShiftModifier) {
            emit runAllShortcutTriggered();
        } else {
            emit runShortcutTriggered();
        }
        return;
    }

    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Space) {
        triggerCompletion(true);
        return;
    }

    if (event->key() == Qt::Key_Tab && event->modifiers() == Qt::NoModifier) {
        insertPlainText(QStringLiteral("    "));
        return;
    }

    QPlainTextEdit::keyPressEvent(event);

    const QString txt = event->text();
    if (!txt.isEmpty() && (txt[0].isLetterOrNumber() || txt[0] == QLatin1Char('_') ||
                           txt[0] == QLatin1Char('.'))) {
        triggerCompletion(txt[0] == QLatin1Char('.'));
    } else if (completer_ && completer_->popup()->isVisible() &&
               (event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Space)) {
        completer_->popup()->hide();
    }
}

void SqlCodeEditor::updateLineNumberAreaWidth(int /*newBlockCount*/) {
    setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
}

void SqlCodeEditor::highlightCurrentLine() {
    QList<QTextEdit::ExtraSelection> extra;
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();

    if (!isReadOnly()) {
        QTextEdit::ExtraSelection sel;
        QColor lineWash = p.bg_subtle;
        lineWash.setAlpha(tm.mode() == ThemeMode::Dark ? 150 : 185);
        sel.format.setBackground(lineWash);
        sel.format.setProperty(QTextFormat::FullWidthSelection, true);
        sel.cursor = textCursor();
        sel.cursor.clearSelection();
        extra.append(sel);
    }

    if (errorLine_ >= 1) {
        QTextBlock blk = document()->findBlockByNumber(errorLine_ - 1);
        if (blk.isValid()) {
            QTextEdit::ExtraSelection errSel;
            errSel.format.setBackground(p.semantic_removed_bg);
            errSel.format.setProperty(QTextFormat::FullWidthSelection, true);
            errSel.cursor = QTextCursor(blk);
            errSel.cursor.clearSelection();
            extra.append(errSel);
        }
    }

    setExtraSelections(extra);
}

void SqlCodeEditor::updateLineNumberArea(const QRect& rect, int dy) {
    if (dy != 0) {
        lineNumberArea_->scroll(0, dy);
    } else {
        lineNumberArea_->update(0, rect.y(), lineNumberArea_->width(), rect.height());
    }
    if (rect.contains(viewport()->rect())) {
        updateLineNumberAreaWidth(0);
    }
}

void SqlCodeEditor::triggerCompletion(bool forcePopup) {
    const auto ctx =
        studio::analyzeSqlCompletionContext(toPlainText(), textCursor().position());
    if (!forcePopup && ctx.prefix.size() < 2 &&
        ctx.kind != studio::SqlCompletionKind::QualifiedColumn) {
        completer_->popup()->hide();
        return;
    }
    const QStringList suggestions = currentCompletionSuggestions();
    if (suggestions.isEmpty()) {
        completer_->popup()->hide();
        return;
    }
    completionModel_->setStringList(suggestions);
    completer_->setCompletionPrefix(ctx.prefix);
    if (completer_->completionCount() == 0) {
        completer_->popup()->hide();
        return;
    }
    completer_->popup()->setCurrentIndex(completer_->completionModel()->index(0, 0));
    QRect cr = cursorRect();
    cr.setLeft(cr.left() + lineNumberAreaWidth());
    cr.setWidth(std::max(220, completer_->popup()->sizeHintForColumn(0) +
                                  completer_->popup()->verticalScrollBar()->sizeHint().width() + 20));
    completer_->complete(cr);
}

void SqlCodeEditor::insertCompletion(const QString& completion) {
    const auto ctx =
        studio::analyzeSqlCompletionContext(toPlainText(), textCursor().position());
    QTextCursor tc = textCursor();
    if (!ctx.prefix.isEmpty()) {
        tc.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor,
                        static_cast<int>(ctx.prefix.size()));
    }
    tc.insertText(completion);
    setTextCursor(tc);
}

void SqlCodeEditor::applyTheme() {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    setFont(tm.codeFont(13));
    if (auto* gutter = static_cast<LineNumberGutter*>(lineNumberArea_)) {
        gutter->applyLineHeightToRange(0, document()->characterCount());
    }
    setStyleSheet(QStringLiteral("QPlainTextEdit { background:%1; color:%2; border:none; }")
                      .arg(p.bg_surface.name(), p.text_primary.name()));
    highlightCurrentLine();
    lineNumberArea_->update();
}

// ============================================================================
// SqlWorkbench — Kogei 40px Toolbar + 48/52 Split + Folded Print-Grade EXPLAIN
// ============================================================================

SqlWorkbench::SqlWorkbench(IQueryEngine* engine,
                           IPipelineCompiler* compiler,
                           IIngestService* ingest,
                           QWidget* parent)
    : QWidget(parent), engine_(engine), compiler_(compiler), ingest_(ingest) {
    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // 40px 三区克制工具栏
    auto* toolBar = new QWidget(this);
    toolBar->setObjectName(QStringLiteral("sqlToolbar"));
    toolBar->setFixedHeight(40);
    auto* tbLay = new QHBoxLayout(toolBar);
    tbLay->setContentsMargins(12, 0, 12, 0);
    tbLay->setSpacing(6);

    // 左区：Matte Anodized Prussian 分裂运行按钮 [▶ 运行 ⌘↵ | ▾] + 上下文停止按钮（空闲隐藏）
    auto* runSplit = new QWidget(toolBar);
    auto* rsLay = new QHBoxLayout(runSplit);
    rsLay->setContentsMargins(0, 0, 0, 0);
    rsLay->setSpacing(0);

    runCurBtn_ = new QPushButton(QStringLiteral("运行 ⌘↵"), runSplit);
    runCurBtn_->setObjectName(QStringLiteral("sqlRunMainBtn"));
    runCurBtn_->setFixedHeight(28);
    runCurBtn_->setIconSize(QSize(13, 13));
    runCurBtn_->setCursor(Qt::PointingHandCursor);
    runCurBtn_->setToolTip(QStringLiteral("运行光标所在或选中 SQL 语句 (⌘↵)"));

    runDropBtn_ = new QPushButton(runSplit);
    runDropBtn_->setObjectName(QStringLiteral("sqlRunDropBtn"));
    runDropBtn_->setFixedSize(22, 28);
    runDropBtn_->setIconSize(QSize(11, 11));
    runDropBtn_->setCursor(Qt::PointingHandCursor);
    runDropBtn_->setToolTip(QStringLiteral("更多运行选项"));

    runMenu_ = new QMenu(runDropBtn_);
    auto* actRunCur = runMenu_->addAction(QStringLiteral("运行当前语句 (⌘↵)"));
    auto* actRunAll = runMenu_->addAction(QStringLiteral("运行全部语句 (⌘⇧↵)"));
    connect(actRunCur, &QAction::triggered, this, &SqlWorkbench::runCurrentStatement);
    connect(actRunAll, &QAction::triggered, this, &SqlWorkbench::runAllStatements);

    rsLay->addWidget(runCurBtn_);
    rsLay->addWidget(runDropBtn_);

    stopBtn_ = new QPushButton(QStringLiteral("停止"), toolBar);
    stopBtn_->setToolTip(QStringLiteral("中断当前执行中的查询 (Esc)"));
    stopBtn_->setFixedHeight(28);
    stopBtn_->setIconSize(QSize(12, 12));
    studio::applyButtonVariant(stopBtn_, "danger");
    stopBtn_->setVisible(false);

    // 中区：静默 Ghost 动作（格式化 / 执行计划 / 参数 $）
    formatBtn_ = new QPushButton(QStringLiteral("格式化"), toolBar);
    formatBtn_->setProperty("ribbonAction", true);
    formatBtn_->setFixedHeight(28);
    formatBtn_->setIconSize(QSize(13, 13));
    formatBtn_->setCursor(Qt::PointingHandCursor);

    explainBtn_ = new QPushButton(QStringLiteral("执行计划"), toolBar);
    explainBtn_->setProperty("ribbonAction", true);
    explainBtn_->setFixedHeight(28);
    explainBtn_->setIconSize(QSize(13, 13));
    explainBtn_->setCursor(Qt::PointingHandCursor);
    explainBtn_->setToolTip(QStringLiteral("运行 EXPLAIN ANALYZE 查看算子耗时瀑布树"));

    paramsToggleBtn_ = new QPushButton(QStringLiteral("参数 $"), toolBar);
    paramsToggleBtn_->setProperty("ribbonAction", true);
    paramsToggleBtn_->setCheckable(true);
    paramsToggleBtn_->setFixedHeight(28);
    paramsToggleBtn_->setIconSize(QSize(13, 13));
    paramsToggleBtn_->setCursor(Qt::PointingHandCursor);

    // 右区：静默 Ghost 动作（存为视图 / 转零代码 / 导出）
    saveViewBtn_ = new QPushButton(QStringLiteral("存为视图"), toolBar);
    saveViewBtn_->setObjectName(QStringLiteral("sqlSaveViewBtn"));
    saveViewBtn_->setProperty("ribbonAction", true);
    saveViewBtn_->setFixedHeight(28);
    saveViewBtn_->setIconSize(QSize(13, 13));
    saveViewBtn_->setCursor(Qt::PointingHandCursor);

    toAnalysisBtn_ = new QPushButton(QStringLiteral("转零代码"), toolBar);
    toAnalysisBtn_->setProperty("ribbonAction", true);
    toAnalysisBtn_->setFixedHeight(28);
    toAnalysisBtn_->setIconSize(QSize(13, 13));
    toAnalysisBtn_->setCursor(Qt::PointingHandCursor);
    toAnalysisBtn_->setToolTip(QStringLiteral("将当前 SQL 查询转为可视化零代码分析工作表"));

    exportBtn_ = new QPushButton(QStringLiteral("导出"), toolBar);
    exportBtn_->setProperty("ribbonAction", true);
    exportBtn_->setFixedHeight(28);
    exportBtn_->setIconSize(QSize(13, 13));
    exportBtn_->setCursor(Qt::PointingHandCursor);

    auto* sep1 = new QFrame(toolBar);
    sep1->setFixedSize(1, 16);
    sep1->setObjectName(QStringLiteral("sqlToolbarSep"));

    tbLay->addWidget(runSplit);
    tbLay->addWidget(stopBtn_);
    tbLay->addWidget(sep1);
    tbLay->addWidget(formatBtn_);
    tbLay->addWidget(explainBtn_);
    tbLay->addWidget(paramsToggleBtn_);
    tbLay->addStretch(1);
    tbLay->addWidget(saveViewBtn_);
    tbLay->addWidget(toAnalysisBtn_);
    tbLay->addWidget(exportBtn_);
    mainLay->addWidget(toolBar);

    // 可折叠参数变量面板 ($var)
    paramsPanel_ = new QWidget(this);
    paramsPanel_->setVisible(false);
    auto* pLay = new QVBoxLayout(paramsPanel_);
    pLay->setContentsMargins(12, 8, 12, 8);
    pLay->setSpacing(6);
    auto* pHint = new QLabel(
        QStringLiteral("参数变量绑定（自动从当前标签页 SQL 提取 $变量名，执行前安全替换）"),
        paramsPanel_);
    pHint->setFont(ThemeManager::instance().captionFont(12, true));
    pLay->addWidget(pHint);
    paramsTable_ = new QTableWidget(0, 3, paramsPanel_);
    paramsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("变量名"), QStringLiteral("语义类型"), QStringLiteral("参数值")});
    paramsTable_->horizontalHeader()->setStretchLastSection(true);
    paramsTable_->verticalHeader()->setVisible(false);
    paramsTable_->setMaximumHeight(116);
    pLay->addWidget(paramsTable_);
    mainLay->addWidget(paramsPanel_);

    // 平衡 48% / 52% 垂直分割器（AurryHairlineSplitter 1px 视觉细线 + 7px 磁性拖拽热区）
    splitter_ = new AurryHairlineSplitter(
        Qt::Vertical, AurryHairlineSplitter::SeamStyle::Hairline, this);

    // 上区：34px DocumentChrome AurryTabBar (内联 '+') + QStackedWidget（无容器重复底线）
    auto* topPane = new QWidget(splitter_);
    auto* topPaneLay = new QVBoxLayout(topPane);
    topPaneLay->setContentsMargins(0, 0, 0, 0);
    topPaneLay->setSpacing(0);

    editorTabStrip_ = new QWidget(topPane);
    editorTabStrip_->setObjectName(QStringLiteral("sqlEditorTabStrip"));
    editorTabStrip_->setFixedHeight(34);
    auto* etLay = new QHBoxLayout(editorTabStrip_);
    etLay->setContentsMargins(0, 0, 0, 0);
    etLay->setSpacing(0);
    editorTabBar_ = new AurryTabBar(AurryTabBar::Variant::DocumentChrome, editorTabStrip_);
    editorTabBar_->setObjectName(QStringLiteral("sqlEditorTabBar"));
    editorTabBar_->setShowAddButton(true);
    etLay->addWidget(editorTabBar_, 1);
    topPaneLay->addWidget(editorTabStrip_);

    editorStack_ = new QStackedWidget(topPane);
    topPaneLay->addWidget(editorStack_, 1);

    // 下区：34px Underline AurryTabBar + 内联 EXPLAIN 折叠切换 + 展开按钮（遥测统一由全局底栏承载）
    auto* bottomPane = new QWidget(splitter_);
    auto* botPaneLay = new QVBoxLayout(bottomPane);
    botPaneLay->setContentsMargins(0, 0, 0, 0);
    botPaneLay->setSpacing(0);

    bottomTabStrip_ = new BottomTabStripWidget(bottomPane);
    bottomTabStrip_->setObjectName(QStringLiteral("sqlBottomTabStrip"));
    bottomTabStrip_->setFixedHeight(34);
    auto* btLay = new QHBoxLayout(bottomTabStrip_);
    btLay->setContentsMargins(2, 0, 8, 0);
    btLay->setSpacing(8);

    bottomTabBar_ = new AurryTabBar(AurryTabBar::Variant::Underline, bottomTabStrip_);
    bottomTabBar_->setTabs({
        {QStringLiteral("查询结果"), QString(), false},
        {QStringLiteral("执行计划"), QString(), false},
        {QStringLiteral("执行消息"), QString(), false},
    });

    explainCompactBtn_ = new QPushButton(QStringLiteral("精简视图"), bottomTabStrip_);
    explainCompactBtn_->setObjectName(QStringLiteral("explainCompactBtn"));
    explainCompactBtn_->setCheckable(true);
    explainCompactBtn_->setChecked(true);
    explainCompactBtn_->setFixedHeight(24);
    explainCompactBtn_->setCursor(Qt::PointingHandCursor);
    explainCompactBtn_->setFont(ThemeManager::instance().captionFont(12, true));
    explainCompactBtn_->setVisible(false);

    expandBottomBtn_ = new QPushButton(bottomTabStrip_);
    expandBottomBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    expandBottomBtn_->setFixedSize(24, 24);
    expandBottomBtn_->setIconSize(QSize(13, 13));
    expandBottomBtn_->setCursor(Qt::PointingHandCursor);
    expandBottomBtn_->setToolTip(QStringLiteral("展开或恢复结果面板高度"));

    btLay->addWidget(bottomTabBar_, 0);
    btLay->addStretch(1);
    btLay->addWidget(explainCompactBtn_, 0, Qt::AlignVCenter);
    btLay->addWidget(expandBottomBtn_, 0, Qt::AlignVCenter);
    botPaneLay->addWidget(bottomTabStrip_);

    bottomStack_ = new QStackedWidget(bottomPane);

    resultGrid_ = new DataGridView(engine_, bottomStack_);
    resultGrid_->setAutoStretchColumns(true);
    bottomStack_->addWidget(resultGrid_);

    explainTree_ = new QTreeWidget(bottomStack_);
    explainTree_->setObjectName(QStringLiteral("sqlExplainTree"));
    explainTree_->setColumnCount(5);
    explainTree_->setHeaderLabels({QStringLiteral("执行算子"), QStringLiteral("耗时占比"),
                                   QStringLiteral("耗时"), QStringLiteral("输出行数"),
                                   QStringLiteral("算子摘要")});
    explainTree_->setRootIsDecorated(false);
    explainTree_->setIndentation(0);
    explainTree_->setItemsExpandable(false);
    explainTree_->setExpandsOnDoubleClick(false);
    explainTree_->setAllColumnsShowFocus(true);
    explainTree_->setSelectionBehavior(QAbstractItemView::SelectRows);
    explainTree_->setItemDelegateForColumn(0, new ExplainOperatorDelegate(explainTree_));
    explainTree_->setItemDelegateForColumn(1, new ExplainWaterfallDelegate(explainTree_));
    explainTree_->setItemDelegateForColumn(2, new ExplainTextCellDelegate(true, explainTree_));
    explainTree_->setItemDelegateForColumn(3, new ExplainCardinalityDelegate(explainTree_));
    explainTree_->setItemDelegateForColumn(4, new ExplainTextCellDelegate(false, explainTree_));
    explainTree_->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    explainTree_->headerItem()->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    explainTree_->headerItem()->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
    explainTree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    explainTree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    explainTree_->header()->resizeSection(1, 220);
    explainTree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    explainTree_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    explainTree_->header()->setStretchLastSection(true);
    explainTree_->setAlternatingRowColors(false);
    explainTree_->setUniformRowHeights(true);
    explainTree_->setFrameShape(QFrame::NoFrame);
    bottomStack_->addWidget(explainTree_);

    logTable_ = new QTableWidget(0, 4, bottomStack_);
    logTable_->setHorizontalHeaderLabels(
        {QStringLiteral("状态"), QStringLiteral("语句"), QStringLiteral("耗时"),
         QStringLiteral("执行消息（点击错误可定位行号）")});
    logTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    logTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    logTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    logTable_->horizontalHeader()->setStretchLastSection(true);
    logTable_->verticalHeader()->setVisible(false);
    logTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    logTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    logTable_->setAlternatingRowColors(false);
    logTable_->setFrameShape(QFrame::NoFrame);
    bottomStack_->addWidget(logTable_);

    botPaneLay->addWidget(bottomStack_, 1);

    splitter_->addWidget(topPane);
    splitter_->addWidget(bottomPane);
    splitter_->setStretchFactor(0, 48);
    splitter_->setStretchFactor(1, 52);
    splitter_->setSizes({480, 520});
    mainLay->addWidget(splitter_, 1);

    // 信号绑定
    connect(editorTabBar_, &AurryTabBar::addTabRequested, this, [this]() {
        addNewTab();
        emit workspaceDirty();
    });
    connect(editorTabBar_, &AurryTabBar::tabCloseRequested, this, [this](int index) {
        if (tabRecords_.size() <= 1) return;
        if (index < 0 || static_cast<size_t>(index) >= tabRecords_.size()) return;
        auto* ed = tabRecords_[static_cast<size_t>(index)].editor;
        editorStack_->removeWidget(ed);
        if (ed) ed->deleteLater();
        tabRecords_.erase(tabRecords_.begin() + index);
        editorTabBar_->removeTab(index);
        if (editorTabBar_->currentIndex() >= 0) {
            editorStack_->setCurrentIndex(editorTabBar_->currentIndex());
        }
        rebuildParamTable();
        emit workspaceDirty();
    });
    connect(editorTabBar_, &AurryTabBar::tabDoubleClicked, this, &SqlWorkbench::renameTab);
    connect(editorTabBar_, &AurryTabBar::currentChanged, this, [this](int idx) {
        if (idx >= 0 && idx < editorStack_->count()) {
            editorStack_->setCurrentIndex(idx);
            syncParamsFromCurrentSql();
            emitCurrentCursorPosition();
        }
    });

    connect(bottomTabBar_, &AurryTabBar::currentChanged, this, [this](int idx) {
        if (idx >= 0 && idx < bottomStack_->count()) {
            bottomStack_->setCurrentIndex(idx);
            updateExplainCompactToggleUi();
            emitCurrentBottomTelemetry();
        }
    });
    connect(explainCompactBtn_, &QPushButton::clicked, this, [this]() {
        setExplainCompactMode(!explainCompactMode_);
    });
    connect(expandBottomBtn_, &QPushButton::clicked, this, [this]() {
        bottomMaximized_ = !bottomMaximized_;
        const int h = std::max(400, splitter_->height());
        if (bottomMaximized_) {
            splitter_->setSizes({std::max(120, h / 5), h - std::max(120, h / 5)});
        } else {
            splitter_->setSizes({(h * 48) / 100, (h * 52) / 100});
        }
    });

    connect(runCurBtn_, &QPushButton::clicked, this, &SqlWorkbench::runCurrentStatement);
    connect(runDropBtn_, &QPushButton::clicked, this, [this]() {
        runMenu_->exec(runCurBtn_->mapToGlobal(QPoint(0, runCurBtn_->height() + 2)));
    });
    connect(stopBtn_, &QPushButton::clicked, this, &SqlWorkbench::cancelActiveQuery);
    connect(formatBtn_, &QPushButton::clicked, this, &SqlWorkbench::formatCurrentSql);
    connect(explainBtn_, &QPushButton::clicked, this, &SqlWorkbench::runExplainAnalyze);
    connect(paramsToggleBtn_, &QPushButton::toggled, this, [this](bool on) {
        paramsPanel_->setVisible(on);
        if (on) syncParamsFromCurrentSql();
    });
    connect(paramsTable_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* it) {
        if (updatingParams_ || !it || it->column() != 2) return;
        if (auto* t = currentTab(); t && static_cast<size_t>(it->row()) < t->params.size()) {
            t->params[static_cast<size_t>(it->row())].value = studio::toStd(it->text());
            emit workspaceDirty();
        }
    });
    connect(saveViewBtn_, &QPushButton::clicked, this, &SqlWorkbench::saveCurrentAsView);
    connect(toAnalysisBtn_, &QPushButton::clicked, this, &SqlWorkbench::sendCurrentToAnalysis);
    connect(exportBtn_, &QPushButton::clicked, this, &SqlWorkbench::exportLastResult);

    connect(logTable_, &QTableWidget::cellClicked, this, [this](int row, int) {
        auto* it = logTable_->item(row, 1);
        if (!it) return;
        int line = it->data(Qt::UserRole).toInt();
        if (line > 0) {
            if (auto* tab = currentTab()) {
                tab->editor->highlightErrorLine(line);
                tab->editor->setFocus();
            }
        }
    });

    connect(resultGrid_, &DataGridView::selectionStatsChanged, this,
            &SqlWorkbench::selectionStatsChanged);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    addNewTab(QStringLiteral("查询 1"), {});
    applyTheme();
}

SqlWorkbench::~SqlWorkbench() {
    cancelActiveQuery();
    joinExplainThread();
}

void SqlWorkbench::joinExplainThread() {
    if (explainWorker_.joinable()) {
        explainWorker_.join();
    }
}

void SqlWorkbench::setExplainCompactMode(bool compact) {
    if (explainCompactMode_ == compact) {
        updateExplainCompactToggleUi();
        return;
    }
    explainCompactMode_ = compact;
    if (lastExplainRoot_.has_value()) {
        rebuildExplainView();
    } else {
        updateExplainCompactToggleUi();
    }
}

bool SqlWorkbench::isExplainCompactMode() const {
    return explainCompactMode_;
}

void SqlWorkbench::updateExplainCompactToggleUi() {
    if (!explainCompactBtn_) return;
    const bool showToggle =
        (bottomTabBar_ && bottomTabBar_->currentIndex() == 1) && lastExplainRoot_.has_value();
    explainCompactBtn_->setVisible(showToggle);

    QSignalBlocker blk(explainCompactBtn_);
    explainCompactBtn_->setChecked(explainCompactMode_);
    if (explainCompactMode_) {
        if (foldedExplainCount_ > 0) {
            explainCompactBtn_->setText(
                QStringLiteral("精简视图 · 已折叠 %1 个内部投影").arg(foldedExplainCount_));
            explainCompactBtn_->setToolTip(
                QStringLiteral("已自动折叠耗时占比 < 1.5% 的内部投影节点，点击切换为完整算子树"));
        } else {
            explainCompactBtn_->setText(QStringLiteral("精简视图"));
            explainCompactBtn_->setToolTip(QStringLiteral("点击切换为完整算子树"));
        }
    } else {
        explainCompactBtn_->setText(QStringLiteral("完整算子树"));
        explainCompactBtn_->setToolTip(
            QStringLiteral("当前展示全部物理算子，点击切换回精简视图（折叠内部投影）"));
    }
}

void SqlWorkbench::setExternalCancelHost(bool external) {
    externalCancelHost_ = external;
    if (stopBtn_) {
        const bool running = queryRunning_.load();
        stopBtn_->setVisible(!externalCancelHost_ && running);
        stopBtn_->setEnabled(running);
    }
}

void SqlWorkbench::insertIdentifierAtCursor(const QString& quotedIdentifier) {
    auto* tab = currentTab();
    if (!tab || !tab->editor) {
        addNewTab();
        tab = currentTab();
    }
    if (!tab || !tab->editor || quotedIdentifier.isEmpty()) return;

    SqlCodeEditor* ed = tab->editor;
    QTextCursor tc = ed->textCursor();
    QString toInsert = quotedIdentifier;

    const int selStart = std::min(tc.selectionStart(), tc.selectionEnd());
    if (selStart > 0) {
        const QString docText = ed->toPlainText();
        if (selStart - 1 < docText.size()) {
            const QChar prev = docText[selStart - 1];
            if (!prev.isSpace() && prev != QLatin1Char('(') && prev != QLatin1Char(',') &&
                prev != QLatin1Char('.')) {
                toInsert.prepend(QLatin1Char(' '));
            }
        }
    }
    tc.insertText(toInsert);
    ed->setTextCursor(tc);
    ed->setFocus(Qt::OtherFocusReason);
    emitCurrentCursorPosition();
}

void SqlWorkbench::emitCurrentBottomTelemetry() {
    if (queryRunning_.load()) return;
    const int idx = bottomTabBar_ ? bottomTabBar_->currentIndex() : 0;
    const QString tabTitle = currentTab() ? currentTab()->title : QString();

    if (idx == 0) {
        if (!lastResultTelemetry_.isEmpty()) {
            const QString msg =
                tabTitle.isEmpty()
                    ? lastResultTelemetry_
                    : QStringLiteral("%1 · %2").arg(tabTitle, lastResultTelemetry_);
            emit queryStatusChanged(msg, false);
        } else {
            const QString msg =
                tabTitle.isEmpty() ? QStringLiteral("SQL 工作台就绪")
                                   : QStringLiteral("%1 · 就绪").arg(tabTitle);
            emit queryStatusChanged(msg, false);
        }
    } else if (idx == 1) {
        if (!lastExplainTelemetry_.isEmpty()) {
            emit queryStatusChanged(
                QStringLiteral("执行计划 · %1").arg(lastExplainTelemetry_), false);
        } else {
            emit queryStatusChanged(QStringLiteral("执行计划 · 尚未运行 EXPLAIN ANALYZE"), false);
        }
    } else {
        if (!lastLogTelemetry_.isEmpty()) {
            emit queryStatusChanged(lastLogTelemetry_, false);
        } else {
            const int rows = logTable_ ? logTable_->rowCount() : 0;
            emit queryStatusChanged(
                rows > 0 ? QStringLiteral("执行消息 · 共 %1 条").arg(rows)
                         : QStringLiteral("执行消息 · 暂无日志"),
                false);
        }
    }
}

void SqlWorkbench::emitCurrentCursorPosition() {
    const auto* tab = currentTab();
    if (!tab || !tab->editor) return;
    const QTextCursor tc = tab->editor->textCursor();
    emit cursorPositionChanged(tc.blockNumber() + 1, tc.positionInBlock() + 1);
}

void SqlWorkbench::setRunningUi(bool running) {
    const bool prev = queryRunning_.exchange(running);
    stopBtn_->setVisible(!externalCancelHost_ && running);
    stopBtn_->setEnabled(running);
    runCurBtn_->setEnabled(!running);
    runDropBtn_->setEnabled(!running);
    if (prev != running) {
        emit queryRunningChanged(running);
    }
}

void SqlWorkbench::setBottomTab(int index) {
    const int clamped = std::clamp(index, 0, bottomStack_->count() - 1);
    const bool changed = (bottomTabBar_->currentIndex() != clamped);
    bottomTabBar_->setCurrentIndex(clamped, true);
    bottomStack_->setCurrentIndex(clamped);
    updateExplainCompactToggleUi();
    if (!changed) {
        emitCurrentBottomTelemetry();
    }
}

int SqlWorkbench::addNewTab(const QString& title, const QString& sql,
                            const std::vector<SqlParamDef>& params) {
    auto* editor = new SqlCodeEditor(editorStack_);
    editor->setCatalogSchema(cachedRelations_, cachedCols_);
    if (!sql.isEmpty()) {
        editor->setPlainText(sql);
    }

    const QString tabTitle =
        title.isEmpty() ? QStringLiteral("查询 %1").arg(tabRecords_.size() + 1) : title;

    TabRecord rec;
    rec.id = studio::toQ(generate_id("sqltab"));
    rec.title = tabTitle;
    rec.editor = editor;
    rec.params = params;
    tabRecords_.push_back(std::move(rec));

    editorStack_->addWidget(editor);
    const int idx = editorTabBar_->addTab(tabTitle, QString(), true);
    editorTabBar_->setCurrentIndex(idx, false);
    editorStack_->setCurrentIndex(idx);

    connect(editor, &SqlCodeEditor::runShortcutTriggered, this,
            &SqlWorkbench::runCurrentStatement);
    connect(editor, &SqlCodeEditor::runAllShortcutTriggered, this,
            &SqlWorkbench::runAllStatements);
    connect(editor, &QPlainTextEdit::textChanged, this, [this, editor]() {
        editor->clearErrorLine();
        if (auto* cur = currentTab(); cur && cur->editor == editor) {
            syncParamsFromCurrentSql();
        }
        emit workspaceDirty();
    });
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor]() {
        if (auto* cur = currentTab(); cur && cur->editor == editor) {
            emitCurrentCursorPosition();
        }
    });

    syncParamsFromCurrentSql();
    emitCurrentCursorPosition();
    return idx;
}

void SqlWorkbench::openSqlInNewTab(const QString& title, const QString& sql) {
    addNewTab(title, sql);
}

void SqlWorkbench::refreshCatalogSchema() {
    if (!engine_) return;
    auto relRes = engine_->list_relations();
    if (!relRes.has_value()) return;
    cachedRelations_ = std::move(relRes.value());
    cachedCols_.clear();
    for (const auto& rel : cachedRelations_) {
        std::string sql = "SELECT * FROM " + quote_ident(rel.name) + " LIMIT 0";
        auto cols = engine_->describe_sql(sql);
        if (cols.has_value()) {
            cachedCols_[rel.name] = std::move(cols.value());
        }
    }
    for (auto& rec : tabRecords_) {
        if (rec.editor) {
            rec.editor->setCatalogSchema(cachedRelations_, cachedCols_);
        }
    }
}

void SqlWorkbench::setThousandSeparatorEnabled(bool enabled) {
    if (resultGrid_) resultGrid_->setThousandSeparatorEnabled(enabled);
}

std::vector<SqlTabDef> SqlWorkbench::exportTabs() const {
    std::vector<SqlTabDef> out;
    out.reserve(tabRecords_.size());
    for (size_t i = 0; i < tabRecords_.size(); ++i) {
        SqlTabDef def;
        def.id = studio::toStd(tabRecords_[i].id);
        def.title = studio::toStd(tabRecords_[i].title);
        def.sql_text = studio::toStd(tabRecords_[i].editor->toPlainText());
        def.params = tabRecords_[i].params;
        def.sort_order = static_cast<int32_t>(i);
        out.push_back(std::move(def));
    }
    return out;
}

void SqlWorkbench::restoreTabs(const std::vector<SqlTabDef>& tabs) {
    while (editorStack_->count() > 0) {
        QWidget* w = editorStack_->widget(0);
        editorStack_->removeWidget(w);
        if (w) w->deleteLater();
    }
    editorTabBar_->setTabs({});
    tabRecords_.clear();
    if (tabs.empty()) {
        addNewTab(QStringLiteral("查询 1"), {});
        return;
    }
    for (const auto& t : tabs) {
        int idx = addNewTab(studio::toQ(t.title), studio::toQ(t.sql_text), t.params);
        if (idx >= 0 && static_cast<size_t>(idx) < tabRecords_.size() && !t.id.empty()) {
            tabRecords_[static_cast<size_t>(idx)].id = studio::toQ(t.id);
        }
    }
    editorTabBar_->setCurrentIndex(0, false);
    editorStack_->setCurrentIndex(0);
    syncParamsFromCurrentSql();
    emitCurrentCursorPosition();
}

int SqlWorkbench::tabCount() const {
    return static_cast<int>(tabRecords_.size());
}

QString SqlWorkbench::currentSql() const {
    if (const auto* tab = currentTab(); tab && tab->editor) {
        return tab->editor->toPlainText();
    }
    return {};
}

void SqlWorkbench::setCurrentSql(const QString& sql) {
    if (auto* tab = currentTab(); tab && tab->editor) {
        tab->editor->setPlainText(sql);
        syncParamsFromCurrentSql();
    }
}

QStringList SqlWorkbench::detectedParams() const {
    return studio::extractSqlParamNames(currentSql());
}

void SqlWorkbench::setParamValue(const QString& name, const QString& value,
                                 const QString& valueType) {
    auto* tab = currentTab();
    if (!tab) return;
    const std::string stdName = studio::toStd(name);
    for (auto& p : tab->params) {
        if (p.name == stdName) {
            p.value = studio::toStd(value);
            p.value_type = studio::toStd(valueType);
            rebuildParamTable();
            return;
        }
    }
    tab->params.push_back(
        SqlParamDef{stdName, studio::toStd(valueType), studio::toStd(value)});
    rebuildParamTable();
}

void SqlWorkbench::formatCurrentSql() {
    auto* tab = currentTab();
    if (!tab || !tab->editor || !compiler_) return;
    const QString src = tab->editor->toPlainText();
    if (src.trimmed().isEmpty()) return;
    const std::string formatted = compiler_->format_sql(studio::toStd(src));
    tab->editor->setPlainText(studio::toQ(formatted));
}

SqlWorkbench::TabRecord* SqlWorkbench::currentTab() {
    int idx = editorStack_->currentIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= tabRecords_.size()) return nullptr;
    return &tabRecords_[static_cast<size_t>(idx)];
}

const SqlWorkbench::TabRecord* SqlWorkbench::currentTab() const {
    int idx = editorStack_->currentIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= tabRecords_.size()) return nullptr;
    return &tabRecords_[static_cast<size_t>(idx)];
}

QString SqlWorkbench::extractStatementAtCursor(SqlCodeEditor* editor, int* outStartLine) const {
    if (!editor) return {};
    QTextCursor tc = editor->textCursor();
    if (tc.hasSelection()) {
        if (outStartLine) {
            int pos = std::min(tc.selectionStart(), tc.selectionEnd());
            *outStartLine = editor->document()->findBlock(pos).blockNumber() + 1;
        }
        return tc.selectedText().replace(QChar(0x2029), QLatin1Char('\n')).trimmed();
    }
    const QString fullText = editor->toPlainText();
    if (!compiler_) {
        if (outStartLine) *outStartLine = 1;
        return fullText.trimmed();
    }
    const std::string stdFull = studio::toStd(fullText);
    const auto spans = compiler_->split_statements(stdFull);
    if (spans.empty()) {
        if (outStartLine) *outStartLine = 1;
        return fullText.trimmed();
    }
    const size_t bytePos = studio::toStd(fullText.left(tc.position())).size();
    const SqlStatementSpan* chosen = &spans.back();
    for (const auto& sp : spans) {
        if (bytePos >= sp.start_offset && bytePos <= sp.end_offset + 1) {
            chosen = &sp;
            break;
        }
    }
    if (outStartLine) {
        int line = 1;
        for (size_t i = 0; i < chosen->start_offset && i < stdFull.size(); ++i) {
            if (stdFull[i] == '\n') ++line;
        }
        *outStartLine = line;
    }
    return studio::toQ(chosen->sql).trimmed();
}

void SqlWorkbench::syncParamsFromCurrentSql() {
    auto* tab = currentTab();
    if (!tab || !tab->editor) return;
    const QStringList names = studio::extractSqlParamNames(tab->editor->toPlainText());

    std::unordered_map<std::string, SqlParamDef> prev;
    for (const auto& p : tab->params) prev[p.name] = p;

    std::vector<SqlParamDef> updated;
    updated.reserve(static_cast<size_t>(names.size()));
    for (const QString& n : names) {
        std::string sn = studio::toStd(n);
        if (auto it = prev.find(sn); it != prev.end()) {
            updated.push_back(it->second);
        } else {
            updated.push_back(SqlParamDef{sn, "text", ""});
        }
    }
    tab->params = std::move(updated);

    if (!names.isEmpty()) {
        paramsToggleBtn_->setText(QStringLiteral("参数 $ (%1)").arg(names.size()));
    } else {
        paramsToggleBtn_->setText(QStringLiteral("参数 $"));
    }
    rebuildParamTable();
}

void SqlWorkbench::rebuildParamTable() {
    updatingParams_ = true;
    paramsTable_->setRowCount(0);
    auto* tab = currentTab();
    if (!tab) {
        updatingParams_ = false;
        return;
    }
    for (size_t i = 0; i < tab->params.size(); ++i) {
        const auto& p = tab->params[i];
        int r = paramsTable_->rowCount();
        paramsTable_->insertRow(r);

        auto* nameIt = new QTableWidgetItem(QStringLiteral("$") + studio::toQ(p.name));
        nameIt->setFont(ThemeManager::instance().monoFont(12.0, true));
        nameIt->setFlags(nameIt->flags() & ~Qt::ItemIsEditable);
        paramsTable_->setItem(r, 0, nameIt);

        auto* typeCombo = new QComboBox(paramsTable_);
        typeCombo->addItem(QStringLiteral("文本 (text)"), QStringLiteral("text"));
        typeCombo->addItem(QStringLiteral("数值 (number)"), QStringLiteral("number"));
        typeCombo->addItem(QStringLiteral("日期 (date)"), QStringLiteral("date"));
        typeCombo->addItem(QStringLiteral("时间 (timestamp)"), QStringLiteral("timestamp"));
        typeCombo->addItem(QStringLiteral("布尔 (bool)"), QStringLiteral("bool"));
        int tidx = typeCombo->findData(studio::toQ(p.value_type));
        if (tidx >= 0) typeCombo->setCurrentIndex(tidx);
        paramsTable_->setCellWidget(r, 1, typeCombo);

        auto* valIt = new QTableWidgetItem(studio::toQ(p.value));
        valIt->setFont(ThemeManager::instance().monoFont(12.0, false));
        paramsTable_->setItem(r, 2, valIt);

        const size_t paramIndex = i;
        connect(typeCombo, &QComboBox::currentIndexChanged, this, [this, paramIndex, typeCombo](int) {
            if (updatingParams_) return;
            if (auto* t = currentTab(); t && paramIndex < t->params.size()) {
                t->params[paramIndex].value_type =
                    studio::toStd(typeCombo->currentData().toString());
                emit workspaceDirty();
            }
        });
    }
    updatingParams_ = false;
}

void SqlWorkbench::runCurrentStatement() {
    auto* tab = currentTab();
    if (!tab || !tab->editor) return;
    int startLine = 1;
    const QString stmt = extractStatementAtCursor(tab->editor, &startLine);
    if (stmt.isEmpty()) return;
    executeSqlBatch({{stmt, startLine}});
}

void SqlWorkbench::runAllStatements() {
    auto* tab = currentTab();
    if (!tab || !tab->editor) return;
    const QString fullText = tab->editor->toPlainText();
    if (fullText.trimmed().isEmpty()) return;

    std::vector<std::pair<QString, int>> batch;
    if (compiler_) {
        const std::string stdFull = studio::toStd(fullText);
        const auto spans = compiler_->split_statements(stdFull);
        for (const auto& sp : spans) {
            QString q = studio::toQ(sp.sql).trimmed();
            if (q.isEmpty()) continue;
            int line = 1;
            for (size_t i = 0; i < sp.start_offset && i < stdFull.size(); ++i) {
                if (stdFull[i] == '\n') ++line;
            }
            batch.emplace_back(std::move(q), line);
        }
    } else {
        batch.emplace_back(fullText.trimmed(), 1);
    }
    if (!batch.empty()) {
        executeSqlBatch(batch);
    }
}

void SqlWorkbench::executeSqlBatch(const std::vector<std::pair<QString, int>>& statements) {
    if (!engine_ || statements.empty()) return;
    auto* tab = currentTab();
    if (!tab) return;
    tab->editor->clearErrorLine();
    logTable_->setRowCount(0);
    lastLogTelemetry_.clear();
    lastStatementElapsedMs_ = 0.0;

    std::vector<std::pair<QString, int>> resolved;
    resolved.reserve(statements.size());
    for (size_t i = 0; i < statements.size(); ++i) {
        QString sql = statements[i].first;
        if (compiler_ && !tab->params.empty()) {
            auto sub = compiler_->substitute_params(studio::toStd(sql), tab->params);
            if (!sub.has_value()) {
                appendLogRow(false, static_cast<int>(i + 1), statements[i].second, 0.0,
                             studio::toQ(sub.error().full_message()));
                tab->editor->highlightErrorLine(statements[i].second);
                setBottomTab(2);
                return;
            }
            sql = studio::toQ(sub.value());
        }
        resolved.emplace_back(std::move(sql), statements[i].second);
    }

    batchCancel_.store(false);
    setRunningUi(true);
    emit queryStatusChanged(QStringLiteral("SQL 执行中…"), true);

    auto runNext = std::make_shared<std::function<void(size_t)>>();
    *runNext = [this, resolved, runNext](size_t idx) {
        if (batchCancel_.load() || idx >= resolved.size()) {
            setRunningUi(false);
            if (batchCancel_.load()) {
                emit queryStatusChanged(QStringLiteral("查询已中断"), false);
            } else {
                emitCurrentBottomTelemetry();
            }
            return;
        }
        const QString sql = resolved[idx].first;
        const int startLine = resolved[idx].second;
        const bool isLast = (idx + 1 == resolved.size());

        activeHandle_ = engine_->submit_query(
            QueryLane::Sql, "sql_workbench_exec", studio::toStd(sql), 50000,
            [this, idx, startLine, isLast, sql, runNext](Result<QueryResultTable> res) {
                QMetaObject::invokeMethod(
                    this,
                    [this, idx, startLine, isLast, sql, runNext, res = std::move(res)]() mutable {
                        if (!res.has_value()) {
                            appendLogRow(false, static_cast<int>(idx + 1), startLine, 0.0,
                                         studio::toQ(res.error().full_message()));
                            if (auto* t = currentTab(); t && t->editor) {
                                t->editor->highlightErrorLine(startLine);
                            }
                            setBottomTab(2);
                            setRunningUi(false);
                            emit queryStatusChanged(
                                QStringLiteral("SQL 错误: %1").arg(studio::toQ(res.error().message)),
                                false);
                            return;
                        }

                        const auto& tbl = res.value();
                        const QString upper = sql.trimmed().toUpper();
                        const bool maybeDdl = upper.startsWith(QLatin1String("CREATE")) ||
                                              upper.startsWith(QLatin1String("DROP")) ||
                                              upper.startsWith(QLatin1String("ALTER")) ||
                                              upper.startsWith(QLatin1String("ATTACH")) ||
                                              upper.startsWith(QLatin1String("DETACH"));
                        if (maybeDdl) {
                            refreshCatalogSchema();
                            emit catalogChanged();
                        }

                        QString msg = tbl.columns.empty()
                                          ? QStringLiteral("语句执行成功（影响 %1 行）")
                                                .arg(tbl.affected_rows)
                                          : QStringLiteral("返回 %1 行 · %2 列%3")
                                                .arg(studio::formatGroupedInt(
                                                    static_cast<int64_t>(tbl.rows.size())))
                                                .arg(tbl.columns.size())
                                                .arg(tbl.truncated
                                                         ? QStringLiteral("（预览截断，可导出获取全量）")
                                                         : QString());
                        appendLogRow(true, static_cast<int>(idx + 1), startLine, tbl.elapsed_ms,
                                     msg);

                        if (isLast && !tbl.columns.empty()) {
                            lastExecutedSql_ = sql;
                            lastResultTelemetry_ =
                                QStringLiteral("%1 行 · %2 列 · %3 ms")
                                    .arg(studio::formatGroupedInt(
                                        static_cast<int64_t>(tbl.rows.size())))
                                    .arg(tbl.columns.size())
                                    .arg(tbl.elapsed_ms, 0, 'f', 1);
                            resultGrid_->setStaticResult(tbl);
                            setBottomTab(0);
                        } else if (isLast) {
                            lastResultTelemetry_ =
                                QStringLiteral("影响 %1 行 · %2 ms")
                                    .arg(tbl.affected_rows)
                                    .arg(tbl.elapsed_ms, 0, 'f', 1);
                            setBottomTab(2);
                        }
                        (*runNext)(idx + 1);
                    },
                    Qt::QueuedConnection);
            });
    };
    (*runNext)(0);
}

void SqlWorkbench::runExplainAnalyze() {
    auto* tab = currentTab();
    if (!engine_ || !tab || !tab->editor) return;
    int startLine = 1;
    QString sql = extractStatementAtCursor(tab->editor, &startLine);
    if (sql.isEmpty()) return;

    if (compiler_ && !tab->params.empty()) {
        auto sub = compiler_->substitute_params(studio::toStd(sql), tab->params);
        if (!sub.has_value()) {
            appendLogRow(false, 1, startLine, 0.0, studio::toQ(sub.error().full_message()));
            setBottomTab(2);
            return;
        }
        sql = studio::toQ(sub.value());
    }

    joinExplainThread();
    explainBtn_->setEnabled(false);
    emit queryRunningChanged(true);
    emit queryStatusChanged(QStringLiteral("正在分析执行计划 (EXPLAIN ANALYZE)…"), true);

    explainWorker_ = std::thread([this, sql, startLine]() {
        auto res = engine_->explain_analyze(studio::toStd(sql));
        QMetaObject::invokeMethod(
            this,
            [this, startLine, res = std::move(res)]() mutable {
                explainBtn_->setEnabled(true);
                emit queryRunningChanged(false);
                if (!res.has_value()) {
                    appendLogRow(false, 1, startLine, 0.0,
                                 QStringLiteral("执行计划获取失败: %1")
                                     .arg(studio::toQ(res.error().full_message())));
                    setBottomTab(2);
                    emit queryStatusChanged(QStringLiteral("执行计划分析失败"), false);
                    return;
                }
                populateExplainTree(res.value());
                setBottomTab(1);
            },
            Qt::QueuedConnection);
    });
}

void SqlWorkbench::populateExplainTree(const ExplainNode& root) {
    lastExplainRoot_ = root;
    rebuildExplainView();
}

void SqlWorkbench::rebuildExplainView() {
    explainTree_->clear();
    if (!lastExplainRoot_.has_value()) {
        foldedExplainCount_ = 0;
        lastExplainTelemetry_.clear();
        updateExplainCompactToggleUi();
        return;
    }

    const ExplainNode& rawRoot = *lastExplainRoot_;
    // 始终基于原始完整树计算 100% 精确总耗时
    const double totalMs = sumExplainTiming(rawRoot);

    int foldedCount = 0;
    const ExplainNode compactRoot = foldTrivialProjections(rawRoot, totalMs, foldedCount);
    foldedExplainCount_ = foldedCount;

    const ExplainNode& displayedRoot = explainCompactMode_ ? compactRoot : rawRoot;
    const int64_t maxCard = maxExplainCardinality(displayedRoot);

    QString hotspotRawOp;
    double hotspotMs = -1.0;
    findHotspotExplainNode(displayedRoot, hotspotRawOp, hotspotMs);
    const QString hotspotZh = explainOperatorLabelZh(hotspotRawOp.trimmed().toUpper());
    const QString hotspotDisplay = hotspotZh.isEmpty() ? hotspotRawOp : hotspotZh;

    if (totalMs > 1e-6 && !hotspotDisplay.isEmpty()) {
        const double pct = std::clamp(hotspotMs / totalMs * 100.0, 0.0, 100.0);
        lastExplainTelemetry_ = QStringLiteral("总耗时 %1 ms · 热点 %2 %3%")
                                    .arg(totalMs, 0, 'f', 2)
                                    .arg(hotspotDisplay)
                                    .arg(pct, 0, 'f', 1);
    } else {
        lastExplainTelemetry_ = QStringLiteral("总耗时 %1 ms").arg(totalMs, 0, 'f', 2);
    }

    buildExplainTreeItems(displayedRoot, totalMs, maxCard, nullptr, explainTree_);
    explainTree_->expandAll();
    explainTree_->resizeColumnToContents(0);
    explainTree_->resizeColumnToContents(2);
    explainTree_->resizeColumnToContents(3);

    if (bottomTabBar_ && bottomTabBar_->currentIndex() == 1) {
        emitCurrentBottomTelemetry();
    }
    updateExplainCompactToggleUi();
}

void SqlWorkbench::cancelActiveQuery() {
    batchCancel_.store(true);
    if (activeHandle_.valid()) {
        activeHandle_.cancel();
    }
    if (engine_) {
        engine_->cancel_group("sql_workbench_exec");
    }
}

void SqlWorkbench::showResultFindBar() {
    if (resultGrid_) {
        resultGrid_->showFindBar();
    }
}

void SqlWorkbench::appendLogRow(bool ok, int stmtIdx, int startLine, double elapsedMs,
                                const QString& msg) {
    int r = logTable_->rowCount();
    logTable_->insertRow(r);
    const auto& p = ThemeManager::instance().palette();

    auto* statusIt = new QTableWidgetItem(ok ? QStringLiteral("✓ 成功") : QStringLiteral("✗ 失败"));
    statusIt->setForeground(ok ? p.semantic_added : p.semantic_removed);

    auto* stmtIt = new QTableWidgetItem(
        QStringLiteral("语句 #%1 (第 %2 行)").arg(stmtIdx).arg(startLine));
    stmtIt->setData(Qt::UserRole, startLine);

    auto* timeIt = new QTableWidgetItem(QStringLiteral("%1 ms").arg(elapsedMs, 0, 'f', 1));
    timeIt->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    timeIt->setFont(ThemeManager::instance().monoFont(12.0, false));

    auto* msgIt = new QTableWidgetItem(msg);
    logTable_->setItem(r, 0, statusIt);
    logTable_->setItem(r, 1, stmtIt);
    logTable_->setItem(r, 2, timeIt);
    logTable_->setItem(r, 3, msgIt);

    lastStatementElapsedMs_ = elapsedMs;
    lastLogTelemetry_ = QStringLiteral("执行消息 · 共 %1 条 · 最近耗时 %2 ms")
                            .arg(logTable_->rowCount())
                            .arg(lastStatementElapsedMs_, 0, 'f', 1);
}

void SqlWorkbench::saveCurrentAsView() {
    auto* tab = currentTab();
    if (!engine_ || !tab || !tab->editor) return;
    QString sql = extractStatementAtCursor(tab->editor);
    if (sql.isEmpty()) {
        if (auto* toast = AurryToastHost::forWidget(this)) {
            toast->warning(QStringLiteral("请先编写一条 SQL 查询后再存为视图。"));
        } else {
            emit queryStatusChanged(QStringLiteral("请先编写一条 SQL 查询后再存为视图。"), false);
        }
        return;
    }
    if (compiler_ && !tab->params.empty()) {
        auto sub = compiler_->substitute_params(studio::toStd(sql), tab->params);
        if (!sub.has_value()) {
            const QString errMsg = studio::toQ(sub.error().full_message());
            appendLogRow(false, 1, 1, 0.0, errMsg);
            setBottomTab(2);
            if (auto* toast = AurryToastHost::forWidget(this)) {
                toast->error(QStringLiteral("参数替换失败：%1").arg(errMsg));
            }
            return;
        }
        sql = studio::toQ(sub.value());
    }
    while (sql.endsWith(QLatin1Char(';'))) sql.chop(1);

    // 推荐一个不与现有工作区表/视图冲突的默认名称
    QSet<QString> existingNames;
    for (const auto& rel : cachedRelations_) {
        existingNames.insert(studio::toQ(rel.name));
    }
    QString defaultName = QStringLiteral("sql_view_1");
    for (int idx = 1; idx <= 999; ++idx) {
        const QString candidate = QStringLiteral("sql_view_%1").arg(idx);
        if (!existingNames.contains(candidate)) {
            defaultName = candidate;
            break;
        }
    }

    auto hasValidIdentifierChar = [](const QString& text) {
        for (const QChar ch : text) {
            if (ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch.unicode() >= 0x80) {
                return true;
            }
        }
        return false;
    };

    auto previewFormatter = [hasValidIdentifierChar](const QString& raw) -> QString {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) {
            return QStringLiteral("实际视图名：—");
        }
        if (!hasValidIdentifierChar(trimmed)) {
            return QStringLiteral("实际视图名：需包含字母、数字、下划线或中文字符");
        }
        const QString safe = studio::toQ(sanitize_table_name(studio::toStd(trimmed)));
        return QStringLiteral("实际视图名：%1").arg(safe);
    };

    QPointer<SqlWorkbench> self(this);
    showAnchoredPromptPopover(
        saveViewBtn_,
        QStringLiteral("存为 DuckDB 视图"),
        QStringLiteral("输入视图名称，例如 sales_summary"),
        defaultName,
        QStringLiteral("创建视图"),
        previewFormatter,
        [self, sql, hasValidIdentifierChar](const QString& rawName) -> QString {
            if (!self || !self->engine_) return QString();
            const QString trimmed = rawName.trimmed();
            if (trimmed.isEmpty()) {
                return QStringLiteral("请输入视图名称。");
            }
            if (!hasValidIdentifierChar(trimmed)) {
                return QStringLiteral("视图名称需包含字母、数字、下划线或中文字符。");
            }

            const std::string safeName = sanitize_table_name(studio::toStd(trimmed));
            const QString safeQ = studio::toQ(safeName);
            const std::string ddl = "CREATE OR REPLACE VIEW " + quote_ident(safeName) + " AS " +
                                    studio::toStd(sql);
            auto res = self->engine_->execute_ddl(ddl);
            if (!res.has_value()) {
                const QString errMsg = studio::toQ(res.error().full_message());
                self->appendLogRow(false, 1, 1, 0.0,
                                   QStringLiteral("创建视图失败：%1").arg(errMsg));
                if (auto* toast = AurryToastHost::forWidget(self)) {
                    toast->error(QStringLiteral("创建视图失败：%1").arg(errMsg));
                }
                return QStringLiteral("创建视图失败：%1").arg(errMsg);
            }

            self->appendLogRow(true, 1, 1, 0.0,
                               QStringLiteral("已创建视图 \"%1\"").arg(safeQ));
            self->refreshCatalogSchema();
            emit self->catalogChanged();
            emit self->workspaceDirty();

            if (auto* toast = AurryToastHost::forWidget(self)) {
                const QString viewSelectSql =
                    QStringLiteral("SELECT * FROM %1").arg(studio::toQ(quote_ident(safeName)));
                toast->success(
                    QStringLiteral("已创建视图 \"%1\"").arg(safeQ),
                    QStringLiteral("新建分析"),
                    [self, safeQ, viewSelectSql]() {
                        if (self) {
                            emit self->openInAnalysisRequested(safeQ, viewSelectSql);
                        }
                    });
            }
            return QString();
        });
}

void SqlWorkbench::sendCurrentToAnalysis() {
    auto* tab = currentTab();
    if (!tab || !tab->editor) return;
    QString sql = extractStatementAtCursor(tab->editor);
    if (sql.isEmpty()) return;
    if (compiler_ && !tab->params.empty()) {
        auto sub = compiler_->substitute_params(studio::toStd(sql), tab->params);
        if (sub.has_value()) sql = studio::toQ(sub.value());
    }
    while (sql.endsWith(QLatin1Char(';'))) sql.chop(1);
    emit openInAnalysisRequested(tab->title, sql);
}

void SqlWorkbench::exportLastResult() {
    QString sql = lastExecutedSql_;
    if (sql.isEmpty()) {
        if (auto* tab = currentTab(); tab && tab->editor) {
            sql = extractStatementAtCursor(tab->editor);
        }
    }
    if (sql.trimmed().isEmpty()) {
        if (auto* toast = AurryToastHost::forWidget(this)) {
            toast->info(QStringLiteral("请先编写或执行一条 SQL 查询后再导出。"));
        } else {
            emit queryStatusChanged(QStringLiteral("请先编写或执行一条 SQL 查询后再导出。"), false);
        }
        return;
    }
    while (sql.endsWith(QLatin1Char(';'))) sql.chop(1);
    ExportDialog dlg(ingest_, sql, QStringLiteral("sql_result"), this);
    dlg.exec();
}

void SqlWorkbench::renameTab(int index) {
    if (!editorTabBar_ || index < 0 || static_cast<size_t>(index) >= tabRecords_.size()) return;
    const QString tabId = tabRecords_[static_cast<size_t>(index)].id;
    const QString currentTitle = tabRecords_[static_cast<size_t>(index)].title;
    QRect rect = editorTabBar_->tabRect(index).toRect();
    if (rect.width() > 20 && rect.height() > 16) {
        rect.adjust(2, 2, -2, -2);
    }

    QPointer<SqlWorkbench> self(this);
    beginInlineEdit(
        editorTabBar_, rect, currentTitle,
        [self, tabId](const QString& newText) {
            if (!self || !self->editorTabBar_) return;
            const QString trimmed = newText.trimmed();
            if (trimmed.isEmpty()) return;
            for (size_t i = 0; i < self->tabRecords_.size(); ++i) {
                if (self->tabRecords_[i].id == tabId) {
                    if (self->tabRecords_[i].title != trimmed) {
                        self->tabRecords_[i].title = trimmed;
                        self->editorTabBar_->setTabLabel(static_cast<int>(i), trimmed);
                        emit self->workspaceDirty();
                    }
                    break;
                }
            }
        });
}

void SqlWorkbench::applyTheme() {
    const auto& tm = ThemeManager::instance();
    const auto& p = tm.palette();
    const bool isDark = (tm.mode() == ThemeMode::Dark);

    if (auto* tb = findChild<QWidget*>(QStringLiteral("sqlToolbar"))) {
        tb->setStyleSheet(
            QStringLiteral("QWidget#sqlToolbar { background:%1; border-bottom:1px solid %2; }"
                           "QFrame#sqlToolbarSep { background:%2; }")
                .arg(p.bg_surface.name(), p.border_hairline.name()));
    }

    // Matte Anodized Prussian 分裂主运行按钮（4% 顶光微降，ZERO 霓虹投影）
    const QColor splitSep = isDark ? QColor(0, 0, 0, 56) : QColor(255, 255, 255, 52);
    runCurBtn_->setStyleSheet(
        QStringLiteral("QPushButton#sqlRunMainBtn {"
                       "  background-color: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:1 %2);"
                       "  color:%3; border:1px solid %4; border-right:none;"
                       "  border-top-left-radius:6px; border-bottom-left-radius:6px;"
                       "  border-top-right-radius:0px; border-bottom-right-radius:0px;"
                       "  padding:0px 12px; font-size:13px; font-weight:600; min-height:28px; }"
                       "QPushButton#sqlRunMainBtn:hover { background-color:%5; }"
                       "QPushButton#sqlRunMainBtn:pressed { background-color:%2; }"
                       "QPushButton#sqlRunMainBtn:disabled { background-color:%6; color:%7; border-color:%8; }")
            .arg(p.primary_top.name(), p.primary_bottom.name(), p.primary_fg.name(),
                 p.primary_border.name(), p.primary_hover.name(), p.bg_recessed.name(),
                 p.text_faint.name(), p.border_hairline.name()));

    runDropBtn_->setStyleSheet(
        QStringLiteral("QPushButton#sqlRunDropBtn {"
                       "  background-color: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:1 %2);"
                       "  color:%3; border:1px solid %4;"
                       "  border-left:1px solid rgba(%5,%6,%7,%8);"
                       "  border-top-left-radius:0px; border-bottom-left-radius:0px;"
                       "  border-top-right-radius:6px; border-bottom-right-radius:6px;"
                       "  padding:0px; min-height:28px; }"
                       "QPushButton#sqlRunDropBtn:hover { background-color:%9; }"
                       "QPushButton#sqlRunDropBtn:pressed { background-color:%2; }"
                       "QPushButton#sqlRunDropBtn:disabled { background-color:%10; border-color:%11; }")
            .arg(p.primary_top.name(), p.primary_bottom.name(), p.primary_fg.name(),
                 p.primary_border.name())
            .arg(splitSep.red())
            .arg(splitSep.green())
            .arg(splitSep.blue())
            .arg(splitSep.alpha())
            .arg(p.primary_hover.name(), p.bg_recessed.name(), p.border_hairline.name()));

    editorTabStrip_->setStyleSheet(
        QStringLiteral("QWidget#sqlEditorTabStrip { background:%1; border:none; }")
            .arg(p.bg_chrome.name()));
    bottomTabStrip_->setStyleSheet(
        QStringLiteral("QWidget#sqlBottomTabStrip { background:%1; border:none; }")
            .arg(p.bg_chrome.name()));
    bottomTabStrip_->update();

    explainCompactBtn_->setStyleSheet(
        QStringLiteral("QPushButton#explainCompactBtn {"
                       "  background:%1; color:%2; border:1px solid %3; border-radius:5px;"
                       "  padding:0px 10px; font-size:12px; font-weight:500; min-height:22px; }"
                       "QPushButton#explainCompactBtn:hover { background:%4; color:%5; border-color:%6; }"
                       "QPushButton#explainCompactBtn:checked {"
                       "  background:%7; color:%8; border:1px solid rgba(%9,%10,%11,%12); font-weight:500; }"
                       "QPushButton#explainCompactBtn:checked:hover { background:%4; }")
            .arg(p.bg_subtle.name(), p.text_secondary.name(), p.border_control.name(),
                 p.bg_hover.name(), p.text_primary.name(), p.border_strong.name(),
                 p.accent_subtle.name(), p.accent.name())
            .arg(p.border_accent.red())
            .arg(p.border_accent.green())
            .arg(p.border_accent.blue())
            .arg(p.border_accent.alpha()));

    paramsPanel_->setStyleSheet(
        QStringLiteral("background:%1; border-bottom:1px solid %2;")
            .arg(p.bg_subtle.name(), p.border_hairline.name()));

    explainTree_->setStyleSheet(
        QStringLiteral("QTreeWidget#sqlExplainTree { background:%1; color:%2; border:none; outline:none; }"
                       "QTreeWidget#sqlExplainTree::branch { width:0px; image:none; border:none; background:transparent; }"
                       "QTreeWidget#sqlExplainTree::item { height:%3px; border:none; padding:0px; }"
                       "QTreeWidget#sqlExplainTree QHeaderView::section { background:%4; color:%5; "
                       "border:none; border-bottom:1px solid %6; border-right:1px solid %7; "
                       "padding:5px 10px; font-size:12px; font-weight:600; }")
            .arg(p.bg_surface.name(), p.text_primary.name())
            .arg(kExplainRowHeight)
            .arg(p.bg_subtle.name(), p.text_secondary.name(), p.border_hairline.name(),
                 p.grid_line.name()));

    runCurBtn_->setIcon(renderIcon(IconId::Play, p.primary_fg, 12, 1.75));
    runDropBtn_->setIcon(renderIcon(IconId::ChevronDown, p.primary_fg, 11, 1.75));
    stopBtn_->setIcon(renderIcon(IconId::Stop, p.semantic_removed, 12, 1.65));
    formatBtn_->setIcon(renderIcon(IconId::Format, p.text_secondary, 13, 1.55));
    explainBtn_->setIcon(renderIcon(IconId::Explain, p.text_secondary, 13, 1.55));
    paramsToggleBtn_->setIcon(renderIcon(IconId::Sliders, p.text_secondary, 13, 1.55));
    saveViewBtn_->setIcon(renderIcon(IconId::Database, p.text_secondary, 13, 1.55));
    toAnalysisBtn_->setIcon(renderIcon(IconId::Sheet, p.text_secondary, 13, 1.55));
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 13, 1.55));
    expandBottomBtn_->setIcon(renderIcon(IconId::Maximize, p.text_secondary, 13, 1.55));

    if (explainTree_->viewport()) {
        explainTree_->viewport()->update();
    }
}

// 34px 底部标签栏容器：仅在底边绘制单像素 1px border_hairline（避免 QSS border-bottom 缩减
// contentsRect 导致与 AurryTabBar 底线叠成 2px 粗线，同时延续右侧按钮区底线）
class BottomTabStripWidget final : public QWidget {
public:
    explicit BottomTabStripWidget(QWidget* parent = nullptr) : QWidget(parent) {}

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        const auto& p = ThemeManager::instance().palette();
        QPainter painter(this);
        painter.fillRect(rect(), p.bg_chrome);
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(p.border_hairline, 1.0));
        painter.drawLine(0, height() - 1, width() - 1, height() - 1);
    }
};

} // namespace aurry::ui
