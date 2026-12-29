#include "ui/studio/sql_workbench.hpp"

#include "core/sql_utils.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStringListModel>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QCompleter>

#include <algorithm>
#include <cmath>

namespace aurry::ui {

namespace {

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
        QStringLiteral("PARTITION"),  QStringLiteral("ROWS"),       QStringLiteral("RANGE"),
        QStringLiteral("UNBOUNDED"),  QStringLiteral("PRECEDING"),  QStringLiteral("FOLLOWING"),
        QStringLiteral("CURRENT"),    QStringLiteral("ROW"),        QStringLiteral("QUALIFY"),
        QStringLiteral("PIVOT"),      QStringLiteral("UNPIVOT"),    QStringLiteral("ROLLUP"),
        QStringLiteral("CUBE"),       QStringLiteral("EXCLUDE"),    QStringLiteral("REPLACE"),
        QStringLiteral("SAMPLE"),     QStringLiteral("REPEATABLE"), QStringLiteral("CREATE"),
        QStringLiteral("TABLE"),      QStringLiteral("VIEW"),       QStringLiteral("DROP"),
        QStringLiteral("INSERT"),     QStringLiteral("INTO"),       QStringLiteral("VALUES"),
        QStringLiteral("UPDATE"),     QStringLiteral("SET"),        QStringLiteral("DELETE"),
        QStringLiteral("EXPLAIN"),    QStringLiteral("ANALYZE"),    QStringLiteral("ASC"),
        QStringLiteral("DESC"),       QStringLiteral("NULLS"),      QStringLiteral("FIRST"),
        QStringLiteral("LAST"),       QStringLiteral("CAST"),       QStringLiteral("TRY_CAST"),
        QStringLiteral("NAME"),       QStringLiteral("VALUE"),      QStringLiteral("INCLUDE"),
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

// 内部行号槽组件（无需 Q_OBJECT）
class LineNumberGutter : public QWidget {
public:
    explicit LineNumberGutter(SqlCodeEditor* editor) : QWidget(editor), editor_(editor) {}
    QSize sizeHint() const override { return QSize(editor_->lineNumberAreaWidth(), 0); }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintLineNumberArea(this, event); }

private:
    SqlCodeEditor* editor_;
};

// 执行计划树中的耗时占比水平进度条绘制委托（左侧进度条 + 右侧独立等宽百分比列，100% 清晰零重叠）
class ExplainBarDelegate : public QStyledItemDelegate {
public:
    explicit ExplainBarDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        QStyledItemDelegate::paint(painter, option, index);
        if (index.column() != 1) return;

        const double ratio = std::clamp(index.data(Qt::UserRole).toDouble(), 0.0, 1.0);
        const auto& p = ThemeManager::instance().palette();

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const int textW = 46;
        const int barH = 8;
        const int barY = option.rect.top() + (option.rect.height() - barH) / 2;
        const int barW = std::max(24, option.rect.width() - textW - 16);
        const QRect trackRect(option.rect.left() + 8, barY, barW, barH);

        painter->setPen(Qt::NoPen);
        painter->setBrush(p.bg_subtle);
        painter->drawRoundedRect(trackRect, 4, 4);

        const int fillW = (ratio > 0.0005) ? std::max(3, static_cast<int>(std::round(barW * ratio))) : 0;
        if (fillW > 0) {
            QRect fillRect(trackRect.left(), trackRect.top(), fillW, barH);
            QColor barColor = (ratio >= 0.45) ? p.semantic_changed : p.accent;
            painter->setBrush(barColor);
            painter->drawRoundedRect(fillRect, 4, 4);
        }

        const QRect pctRect(trackRect.right() + 6, option.rect.top(), textW, option.rect.height());
        painter->setFont(ThemeManager::instance().monoFont(11.5, ratio >= 0.45));
        painter->setPen(ratio >= 0.45 ? p.semantic_changed : p.text_secondary);
        painter->drawText(pctRect, Qt::AlignVCenter | Qt::AlignRight,
                          QStringLiteral("%1%").arg(ratio * 100.0, 0, 'f', 1));
        painter->restore();
    }
};

double sumExplainTiming(const ExplainNode& node) {
    double total = std::max(0.0, node.timing_ms);
    for (const auto& ch : node.children) {
        total += sumExplainTiming(ch);
    }
    return total;
}

void buildExplainTreeItems(const ExplainNode& node, double totalMs, QTreeWidgetItem* parentItem,
                           QTreeWidget* tree) {
    auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(tree);
    item->setText(0, studio::toQ(node.op_name));
    double ratio = (totalMs > 1e-6) ? std::clamp(node.timing_ms / totalMs, 0.0, 1.0) : 0.0;
    item->setData(1, Qt::UserRole, ratio);
    item->setText(2, QStringLiteral("%1 ms").arg(node.timing_ms, 0, 'f', 2));
    item->setText(3, studio::formatGroupedInt(node.cardinality));
    item->setText(4, studio::toQ(node.extra_info));
    item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    item->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
    for (const auto& ch : node.children) {
        buildExplainTreeItems(ch, totalMs, item, tree);
    }
}

} // namespace

// ============================================================================
// DuckDbSqlHighlighter
// ============================================================================

DuckDbSqlHighlighter::DuckDbSqlHighlighter(QTextDocument* parent) : QSyntaxHighlighter(parent) {
    refreshColors();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](ThemeMode) {
        refreshColors();
        rehighlight();
    });
}

void DuckDbSqlHighlighter::refreshColors() {
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);
    keywordFmt_.setForeground(dark ? QColor("#748FFC") : QColor("#3B5BDB"));
    keywordFmt_.setFontWeight(QFont::DemiBold);

    functionFmt_.setForeground(dark ? QColor("#B197FC") : QColor("#6741D9"));
    stringFmt_.setForeground(dark ? QColor("#38D9A9") : QColor("#0B7285"));
    identFmt_.setForeground(dark ? QColor("#FFD43B") : QColor("#9C4221"));
    numberFmt_.setForeground(dark ? QColor("#F783AC") : QColor("#A61E4D"));
    commentFmt_.setForeground(dark ? QColor("#5C677D") : QColor("#8C95A6"));
    commentFmt_.setFontItalic(true);

    paramFmt_.setForeground(dark ? QColor("#FFA94D") : QColor("#C2410C"));
    paramFmt_.setFontWeight(QFont::DemiBold);
}

void DuckDbSqlHighlighter::highlightBlock(const QString& text) {
    static const QSet<QString> kKeywordSet(duckDbKeywords().begin(), duckDbKeywords().end());
    static const QSet<QString> kFuncSet(duckDbFunctions().begin(), duckDbFunctions().end());

    const int n = static_cast<int>(text.size());
    int i = 0;
    int state = previousBlockState();
    if (state < 0) state = 0;

    // 延续多行块注释 /* ... */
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

        // 行注释 --
        if (c == QLatin1Char('-') && i + 1 < n && text[i + 1] == QLatin1Char('-')) {
            setFormat(i, n - i, commentFmt_);
            break;
        }
        // 块注释 /*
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
        // 单引号字符串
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
        // 双引号标识符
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
        // $param 变量
        if (c == QLatin1Char('$') && i + 1 < n &&
            (text[i + 1].isLetter() || text[i + 1] == QLatin1Char('_'))) {
            int start = i++;
            while (i < n && (text[i].isLetterOrNumber() || text[i] == QLatin1Char('_'))) ++i;
            setFormat(start, i - start, paramFmt_);
            continue;
        }
        // 数字字面量
        if (c.isDigit()) {
            int start = i++;
            while (i < n && (text[i].isDigit() || text[i] == QLatin1Char('.'))) ++i;
            setFormat(start, i - start, numberFmt_);
            continue;
        }
        // 标识符 / 关键字 / 函数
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
// SqlCodeEditor
// ============================================================================

SqlCodeEditor::SqlCodeEditor(QWidget* parent) : QPlainTextEdit(parent) {
    setFont(ThemeManager::instance().monoFont(13));
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 4);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setPlaceholderText(QStringLiteral(
        "-- 在此编写 DuckDB SQL 查询，按 ⌘⏎ / Ctrl+Enter 执行当前语句，支持 $变量 参数化"));

    lineNumberArea_ = new LineNumberGutter(this);
    highlighter_ = new DuckDbSqlHighlighter(document());

    completionModel_ = new QStringListModel(this);
    completer_ = new QCompleter(completionModel_, this);
    completer_->setWidget(this);
    completer_->setCompletionMode(QCompleter::PopupCompletion);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setFilterMode(Qt::MatchContains);

    connect(completer_, QOverload<const QString&>::of(&QCompleter::activated), this,
            &SqlCodeEditor::insertCompletion);
    connect(this, &QPlainTextEdit::blockCountChanged, this,
            &SqlCodeEditor::updateLineNumberAreaWidth);
    connect(this, &QPlainTextEdit::updateRequest, this, &SqlCodeEditor::updateLineNumberArea);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this,
            &SqlCodeEditor::highlightCurrentLine);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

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
}

void SqlCodeEditor::clearErrorLine() {
    if (errorLine_ >= 0) {
        errorLine_ = -1;
        highlightCurrentLine();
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

    // General: 优先展示当前语句已引用表的列，再展示表名、函数与关键字
    for (const auto& [alias, tbl] : ctx.aliases) {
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
    return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
}

void SqlCodeEditor::paintLineNumberArea(QWidget* area, QPaintEvent* event) {
    const auto& p = ThemeManager::instance().palette();
    QPainter painter(area);
    painter.fillRect(event->rect(), p.bg_subtle);
    painter.setPen(p.border_hairline);
    painter.drawLine(area->width() - 1, event->rect().top(), area->width() - 1,
                     event->rect().bottom());

    QTextBlock block = firstVisibleBlock();
    int blockNumber = block.blockNumber();
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    int bottom = top + qRound(blockBoundingRect(block).height());
    const int curBlock = textCursor().blockNumber();

    painter.setFont(ThemeManager::instance().monoFont(12));
    while (block.isValid() && top <= event->rect().bottom()) {
        if (block.isVisible() && bottom >= event->rect().top()) {
            if (blockNumber + 1 == errorLine_) {
                painter.setPen(p.semantic_removed);
            } else if (blockNumber == curBlock) {
                painter.setPen(p.text_primary);
            } else {
                painter.setPen(p.text_muted);
            }
            painter.drawText(0, top, area->width() - 6, fontMetrics().height(),
                             Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(blockNumber + 1));
        }
        block = block.next();
        top = bottom;
        bottom = top + qRound(blockBoundingRect(block).height());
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

    // Cmd/Ctrl + Enter 运行当前语句
    if ((event->modifiers() & Qt::ControlModifier) &&
        (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        emit runShortcutTriggered();
        return;
    }

    // Ctrl+Space 手动唤起补全
    if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Space) {
        triggerCompletion(true);
        return;
    }

    // Tab 插入 4 空格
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
    const auto& p = ThemeManager::instance().palette();

    if (!isReadOnly()) {
        QTextEdit::ExtraSelection sel;
        sel.format.setBackground(p.bg_hover);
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
    const auto& p = ThemeManager::instance().palette();
    setStyleSheet(QStringLiteral("QPlainTextEdit { background:%1; color:%2; border:none; }")
                      .arg(p.bg_surface.name(), p.text_primary.name()));
    highlightCurrentLine();
    lineNumberArea_->update();
}

// ============================================================================
// SqlWorkbench
// ============================================================================

SqlWorkbench::SqlWorkbench(IQueryEngine* engine,
                           IPipelineCompiler* compiler,
                           IIngestService* ingest,
                           QWidget* parent)
    : QWidget(parent), engine_(engine), compiler_(compiler), ingest_(ingest) {
    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(0, 0, 0, 0);
    mainLay->setSpacing(0);

    // 顶部精炼矢量图标工具栏
    auto* toolBar = new QWidget(this);
    toolBar->setObjectName(QStringLiteral("sqlToolbar"));
    toolBar->setFixedHeight(44);
    auto* tbLay = new QHBoxLayout(toolBar);
    tbLay->setContentsMargins(12, 4, 12, 4);
    tbLay->setSpacing(6);

    runCurBtn_ = new QPushButton(QStringLiteral("运行当前 (⌘⏎)"), toolBar);
    runCurBtn_->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(runCurBtn_, "primary");
    runAllBtn_ = new QPushButton(QStringLiteral("运行全部"), toolBar);
    runAllBtn_->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(runAllBtn_, "ghost");
    stopBtn_ = new QPushButton(QStringLiteral("停止"), toolBar);
    stopBtn_->setToolTip(QStringLiteral("中断当前执行中的查询 (Esc)"));
    stopBtn_->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(stopBtn_, "danger");
    stopBtn_->setEnabled(false);

    formatBtn_ = new QPushButton(QStringLiteral("格式化"), toolBar);
    formatBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(formatBtn_, "ghost");
    explainBtn_ = new QPushButton(QStringLiteral("执行计划"), toolBar);
    explainBtn_->setToolTip(QStringLiteral("运行 EXPLAIN ANALYZE 查看算子耗时树"));
    explainBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(explainBtn_, "ghost");
    paramsToggleBtn_ = new QPushButton(QStringLiteral("变量 ($var)"), toolBar);
    paramsToggleBtn_->setCheckable(true);
    paramsToggleBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(paramsToggleBtn_, "ghost");

    saveViewBtn_ = new QPushButton(QStringLiteral("存为视图"), toolBar);
    saveViewBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(saveViewBtn_, "ghost");
    toAnalysisBtn_ = new QPushButton(QStringLiteral("转入零代码分析"), toolBar);
    toAnalysisBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(toAnalysisBtn_, "ghost");
    exportBtn_ = new QPushButton(QStringLiteral("导出结果"), toolBar);
    exportBtn_->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(exportBtn_, "ghost");

    auto makeSep = [&]() {
        auto* sep = new QFrame(toolBar);
        sep->setFixedSize(1, 18);
        sep->setObjectName(QStringLiteral("sqlToolbarSep"));
        return sep;
    };

    tbLay->addWidget(runCurBtn_);
    tbLay->addWidget(runAllBtn_);
    tbLay->addWidget(stopBtn_);
    tbLay->addWidget(makeSep());
    tbLay->addWidget(formatBtn_);
    tbLay->addWidget(explainBtn_);
    tbLay->addWidget(paramsToggleBtn_);
    tbLay->addStretch(1);
    tbLay->addWidget(saveViewBtn_);
    tbLay->addWidget(toAnalysisBtn_);
    tbLay->addWidget(exportBtn_);
    mainLay->addWidget(toolBar);

    // 可折叠参数变量区 ($var)
    paramsPanel_ = new QWidget(this);
    paramsPanel_->setVisible(false);
    auto* pLay = new QVBoxLayout(paramsPanel_);
    pLay->setContentsMargins(10, 6, 10, 6);
    pLay->setSpacing(4);
    auto* pHint = new QLabel(
        QStringLiteral("参数变量绑定（自动从当前标签页 SQL 提取 $变量名，执行前安全替换）"),
        paramsPanel_);
    pHint->setFont(ThemeManager::instance().uiFont(12, true));
    pLay->addWidget(pHint);
    paramsTable_ = new QTableWidget(0, 3, paramsPanel_);
    paramsTable_->setHorizontalHeaderLabels(
        {QStringLiteral("变量名"), QStringLiteral("语义类型"), QStringLiteral("参数值")});
    paramsTable_->horizontalHeader()->setStretchLastSection(true);
    paramsTable_->verticalHeader()->setVisible(false);
    paramsTable_->setMaximumHeight(110);
    pLay->addWidget(paramsTable_);
    mainLay->addWidget(paramsPanel_);

    // 垂直分割器：上多标签 SQL 编辑器 / 下结果 + EXPLAIN + 执行消息
    auto* splitter = new QSplitter(Qt::Vertical, this);

    editorTabs_ = new QTabWidget(splitter);
    editorTabs_->setObjectName(QStringLiteral("sqlEditorTabs"));
    editorTabs_->setTabsClosable(true);
    editorTabs_->setDocumentMode(true);
    editorTabs_->setMovable(false);

    auto* addTabBtn = new QPushButton(QStringLiteral("+ 新建标签"), editorTabs_);
    studio::applyButtonVariant(addTabBtn, "ghost");
    editorTabs_->setCornerWidget(addTabBtn, Qt::TopRightCorner);

    bottomTabs_ = new QTabWidget(splitter);
    bottomTabs_->setDocumentMode(true);

    resultGrid_ = new DataGridView(engine_, bottomTabs_);
    bottomTabs_->addTab(resultGrid_, QStringLiteral("查询结果"));

    explainTree_ = new QTreeWidget(bottomTabs_);
    explainTree_->setColumnCount(5);
    explainTree_->setHeaderLabels({QStringLiteral("执行算子"), QStringLiteral("耗时占比"),
                                   QStringLiteral("耗时"), QStringLiteral("输出行数"),
                                   QStringLiteral("详细信息")});
    explainTree_->setItemDelegateForColumn(1, new ExplainBarDelegate(explainTree_));
    explainTree_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    explainTree_->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    explainTree_->header()->resizeSection(1, 168);
    explainTree_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    explainTree_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    explainTree_->header()->setStretchLastSection(true);
    explainTree_->setAlternatingRowColors(true);
    bottomTabs_->addTab(explainTree_, QStringLiteral("执行计划分析"));

    logTable_ = new QTableWidget(0, 4, bottomTabs_);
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
    bottomTabs_->addTab(logTable_, QStringLiteral("执行消息"));

    splitter->addWidget(editorTabs_);
    splitter->addWidget(bottomTabs_);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 5);
    mainLay->addWidget(splitter, 1);

    connect(addTabBtn, &QPushButton::clicked, this, [this]() {
        addNewTab();
        emit workspaceDirty();
    });
    connect(editorTabs_, &QTabWidget::tabCloseRequested, this, [this](int index) {
        if (tabRecords_.size() <= 1) return;
        if (index < 0 || static_cast<size_t>(index) >= tabRecords_.size()) return;
        editorTabs_->removeTab(index);
        tabRecords_.erase(tabRecords_.begin() + index);
        rebuildParamTable();
        emit workspaceDirty();
    });
    connect(editorTabs_->tabBar(), &QTabBar::tabBarDoubleClicked, this, &SqlWorkbench::renameTab);
    connect(editorTabs_, &QTabWidget::currentChanged, this, [this](int) {
        syncParamsFromCurrentSql();
    });

    connect(runCurBtn_, &QPushButton::clicked, this, &SqlWorkbench::runCurrentStatement);
    connect(runAllBtn_, &QPushButton::clicked, this, &SqlWorkbench::runAllStatements);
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

int SqlWorkbench::addNewTab(const QString& title, const QString& sql,
                            const std::vector<SqlParamDef>& params) {
    auto* editor = new SqlCodeEditor(editorTabs_);
    editor->setCatalogSchema(cachedRelations_, cachedCols_);
    if (!sql.isEmpty()) {
        editor->setPlainText(sql);
    }

    TabRecord rec;
    rec.id = studio::toQ(generate_id("sqltab"));
    rec.editor = editor;
    rec.params = params;
    tabRecords_.push_back(std::move(rec));

    const QString tabTitle =
        title.isEmpty() ? QStringLiteral("查询 %1").arg(tabRecords_.size()) : title;
    const int idx = editorTabs_->addTab(editor, tabTitle);
    editorTabs_->setCurrentIndex(idx);

    connect(editor, &SqlCodeEditor::runShortcutTriggered, this,
            &SqlWorkbench::runCurrentStatement);
    connect(editor, &QPlainTextEdit::textChanged, this, [this, editor]() {
        editor->clearErrorLine();
        if (auto* cur = currentTab(); cur && cur->editor == editor) {
            syncParamsFromCurrentSql();
        }
        emit workspaceDirty();
    });

    syncParamsFromCurrentSql();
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
        def.title = studio::toStd(editorTabs_->tabText(static_cast<int>(i)));
        def.sql_text = studio::toStd(tabRecords_[i].editor->toPlainText());
        def.params = tabRecords_[i].params;
        def.sort_order = static_cast<int32_t>(i);
        out.push_back(std::move(def));
    }
    return out;
}

void SqlWorkbench::restoreTabs(const std::vector<SqlTabDef>& tabs) {
    while (editorTabs_->count() > 0) {
        editorTabs_->removeTab(0);
    }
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
    editorTabs_->setCurrentIndex(0);
    syncParamsFromCurrentSql();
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
    int idx = editorTabs_->currentIndex();
    if (idx < 0 || static_cast<size_t>(idx) >= tabRecords_.size()) return nullptr;
    return &tabRecords_[static_cast<size_t>(idx)];
}

const SqlWorkbench::TabRecord* SqlWorkbench::currentTab() const {
    int idx = editorTabs_->currentIndex();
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
    // 将字符偏移转为 UTF-8 字节偏移以精确匹配 span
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
        paramsToggleBtn_->setText(QStringLiteral("变量 ($var · %1)").arg(names.size()));
    } else {
        paramsToggleBtn_->setText(QStringLiteral("变量 ($var)"));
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

    // 预替换 $param 变量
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
                bottomTabs_->setCurrentIndex(2);
                return;
            }
            sql = studio::toQ(sub.value());
        }
        resolved.emplace_back(std::move(sql), statements[i].second);
    }

    batchCancel_.store(false);
    queryRunning_.store(true);
    stopBtn_->setEnabled(true);
    runCurBtn_->setEnabled(false);
    runAllBtn_->setEnabled(false);
    emit queryStatusChanged(QStringLiteral("SQL 执行中…"), true);

    // 递归异步顺序执行每一条语句（保证全部语句支持真实取消且不阻塞 UI 线程）
    auto runNext = std::make_shared<std::function<void(size_t)>>();
    *runNext = [this, resolved, runNext](size_t idx) {
        if (batchCancel_.load() || idx >= resolved.size()) {
            queryRunning_.store(false);
            stopBtn_->setEnabled(false);
            runCurBtn_->setEnabled(true);
            runAllBtn_->setEnabled(true);
            emit queryStatusChanged(
                batchCancel_.load() ? QStringLiteral("查询已中断") : QStringLiteral("SQL 执行完成"),
                false);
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
                            bottomTabs_->setCurrentIndex(2);
                            queryRunning_.store(false);
                            stopBtn_->setEnabled(false);
                            runCurBtn_->setEnabled(true);
                            runAllBtn_->setEnabled(true);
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
                                                         ? QStringLiteral("（预览截断，可通过分页/导出获取全量）")
                                                         : QString());
                        appendLogRow(true, static_cast<int>(idx + 1), startLine, tbl.elapsed_ms,
                                     msg);

                        if (isLast && !tbl.columns.empty()) {
                            lastExecutedSql_ = sql;
                            resultGrid_->setStaticResult(tbl);
                            bottomTabs_->setCurrentIndex(0);
                        } else if (isLast) {
                            bottomTabs_->setCurrentIndex(2);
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
            bottomTabs_->setCurrentIndex(2);
            return;
        }
        sql = studio::toQ(sub.value());
    }

    joinExplainThread();
    explainBtn_->setEnabled(false);
    emit queryStatusChanged(QStringLiteral("正在分析执行计划 (EXPLAIN ANALYZE)…"), true);

    explainWorker_ = std::thread([this, sql, startLine]() {
        auto res = engine_->explain_analyze(studio::toStd(sql));
        QMetaObject::invokeMethod(
            this,
            [this, startLine, res = std::move(res)]() mutable {
                explainBtn_->setEnabled(true);
                if (!res.has_value()) {
                    appendLogRow(false, 1, startLine, 0.0,
                                 QStringLiteral("执行计划获取失败: %1")
                                     .arg(studio::toQ(res.error().full_message())));
                    bottomTabs_->setCurrentIndex(2);
                    emit queryStatusChanged(QStringLiteral("执行计划分析失败"), false);
                    return;
                }
                populateExplainTree(res.value());
                bottomTabs_->setCurrentIndex(1);
                emit queryStatusChanged(QStringLiteral("执行计划分析完成"), false);
            },
            Qt::QueuedConnection);
    });
}

void SqlWorkbench::populateExplainTree(const ExplainNode& root) {
    explainTree_->clear();
    const double totalMs = sumExplainTiming(root);
    buildExplainTreeItems(root, totalMs, nullptr, explainTree_);
    explainTree_->expandAll();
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

    auto* msgIt = new QTableWidgetItem(msg);
    logTable_->setItem(r, 0, statusIt);
    logTable_->setItem(r, 1, stmtIt);
    logTable_->setItem(r, 2, timeIt);
    logTable_->setItem(r, 3, msgIt);
}

void SqlWorkbench::saveCurrentAsView() {
    auto* tab = currentTab();
    if (!engine_ || !tab || !tab->editor) return;
    QString sql = extractStatementAtCursor(tab->editor);
    if (sql.isEmpty()) return;
    if (compiler_ && !tab->params.empty()) {
        auto sub = compiler_->substitute_params(studio::toStd(sql), tab->params);
        if (sub.has_value()) sql = studio::toQ(sub.value());
    }
    while (sql.endsWith(QLatin1Char(';'))) sql.chop(1);

    bool ok = false;
    QString rawName = QInputDialog::getText(
        this, QStringLiteral("存为 DuckDB 视图"),
        QStringLiteral("请输入视图名称（将在当前工作区创建可复用视图）："), QLineEdit::Normal,
        QStringLiteral("sql_view_1"), &ok);
    if (!ok || rawName.trimmed().isEmpty()) return;

    const std::string safeName = sanitize_table_name(studio::toStd(rawName.trimmed()));
    const std::string ddl = "CREATE OR REPLACE VIEW " + quote_ident(safeName) + " AS " +
                            studio::toStd(sql);
    auto res = engine_->execute_ddl(ddl);
    if (!res.has_value()) {
        QMessageBox::warning(this, QStringLiteral("创建视图失败"),
                             studio::toQ(res.error().full_message()));
        return;
    }
    appendLogRow(true, 1, 1, 0.0,
                 QStringLiteral("已创建视图 \"%1\"").arg(studio::toQ(safeName)));
    refreshCatalogSchema();
    emit catalogChanged();
    emit workspaceDirty();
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
    const QString title = editorTabs_->tabText(editorTabs_->currentIndex());
    emit openInAnalysisRequested(title, sql);
}

void SqlWorkbench::exportLastResult() {
    QString sql = lastExecutedSql_;
    if (sql.isEmpty()) {
        if (auto* tab = currentTab(); tab && tab->editor) {
            sql = extractStatementAtCursor(tab->editor);
        }
    }
    if (sql.trimmed().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("请先编写或执行一条 SQL 查询后再导出。"));
        return;
    }
    while (sql.endsWith(QLatin1Char(';'))) sql.chop(1);
    ExportDialog dlg(ingest_, sql, QStringLiteral("sql_result"), this);
    dlg.exec();
}

void SqlWorkbench::renameTab(int index) {
    if (index < 0 || index >= editorTabs_->count()) return;
    bool ok = false;
    QString newName = QInputDialog::getText(
        this, QStringLiteral("重命名 SQL 标签页"), QStringLiteral("标签页名称："),
        QLineEdit::Normal, editorTabs_->tabText(index), &ok);
    if (ok && !newName.trimmed().isEmpty()) {
        editorTabs_->setTabText(index, newName.trimmed());
        emit workspaceDirty();
    }
}

void SqlWorkbench::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    if (auto* tb = findChild<QWidget*>(QStringLiteral("sqlToolbar"))) {
        tb->setStyleSheet(
            QStringLiteral("QWidget#sqlToolbar { background:%1; border-bottom:1px solid %2; }"
                           "QFrame#sqlToolbarSep { background:%2; }")
                .arg(p.bg_surface.name(), p.border_hairline.name()));
    }
    paramsPanel_->setStyleSheet(
        QStringLiteral("background:%1; border-bottom:1px solid %2;")
            .arg(p.bg_subtle.name(), p.border_hairline.name()));

    // 2x HiDPI 极简矢量标签页关闭图标（替换 Qt 默认橙色方块）
    const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);
    const QString closeNormalPath =
        QDir::tempPath() +
        (dark ? QStringLiteral("/aurry_v2_tab_close_dark_2x.png")
              : QStringLiteral("/aurry_v2_tab_close_light_2x.png"));
    const QString closeHoverPath =
        QDir::tempPath() +
        (dark ? QStringLiteral("/aurry_v2_tab_close_hover_dark_2x.png")
              : QStringLiteral("/aurry_v2_tab_close_hover_light_2x.png"));
    renderIconPixmap(IconId::Close, p.text_muted, 11, 1.65).save(closeNormalPath, "PNG");
    renderIconPixmap(IconId::Close, p.text_primary, 11, 1.75).save(closeHoverPath, "PNG");

    QString tabQss = QStringLiteral(
        "QTabWidget#sqlEditorTabs QTabBar::close-button { image: url(%NORMAL%); "
        "subcontrol-position: right; padding: 2px; border-radius: 4px; width: 14px; height: 14px; }\n"
        "QTabWidget#sqlEditorTabs QTabBar::close-button:hover { image: url(%HOVER%); background: %HBG%; }\n");
    tabQss.replace(QStringLiteral("%NORMAL%"), closeNormalPath);
    tabQss.replace(QStringLiteral("%HOVER%"), closeHoverPath);
    tabQss.replace(QStringLiteral("%HBG%"), p.bg_hover.name());
    editorTabs_->setStyleSheet(tabQss);

    runCurBtn_->setIcon(renderIcon(IconId::Play, studio::primaryButtonFgColor(), 13, 1.7));
    runAllBtn_->setIcon(renderIcon(IconId::PlayAll, p.text_secondary, 13, 1.6));
    stopBtn_->setIcon(renderIcon(IconId::Stop, p.semantic_removed, 13, 1.6));
    formatBtn_->setIcon(renderIcon(IconId::Format, p.text_secondary, 14, 1.55));
    explainBtn_->setIcon(renderIcon(IconId::Explain, p.text_secondary, 14, 1.55));
    paramsToggleBtn_->setIcon(renderIcon(IconId::Sliders, p.text_secondary, 14, 1.55));
    saveViewBtn_->setIcon(renderIcon(IconId::Database, p.text_secondary, 14, 1.55));
    toAnalysisBtn_->setIcon(renderIcon(IconId::Sheet, p.text_secondary, 14, 1.55));
    exportBtn_->setIcon(renderIcon(IconId::Export, p.text_secondary, 14, 1.55));
}

} // namespace aurry::ui
