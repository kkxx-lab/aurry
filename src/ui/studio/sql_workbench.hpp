#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QPlainTextEdit>
#include <QString>
#include <QStringList>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

class QCompleter;
class QMenu;
class QPushButton;
class QStackedWidget;
class QStringListModel;
class QTableWidget;
class QTreeWidget;

namespace aurry::ui {

class AurryHairlineSplitter;
class AurryTabBar;
class DataGridView;

// DuckDB SQL 语法高亮器（编辑部级 Mineral Petrol / Slate Indigo / Sage / Terracotta 调色盘）
class DuckDbSqlHighlighter : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit DuckDbSqlHighlighter(QTextDocument* parent = nullptr);
    void refreshColors();

protected:
    void highlightBlock(const QString& text) override;

private:
    QTextCharFormat keywordFmt_;
    QTextCharFormat functionFmt_;
    QTextCharFormat stringFmt_;
    QTextCharFormat identFmt_;
    QTextCharFormat numberFmt_;
    QTextCharFormat commentFmt_;
    QTextCharFormat paramFmt_;
};

// 带行号槽、当前行高亮、错误行标红与上下文自动补全的 SQL 代码编辑器
class SqlCodeEditor : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit SqlCodeEditor(QWidget* parent = nullptr);

    void setCatalogSchema(const std::vector<RelationInfo>& relations,
                          const std::unordered_map<std::string, std::vector<ColumnSchema>>& tableCols);
    void highlightErrorLine(int oneBasedLine);
    void clearErrorLine();
    [[nodiscard]] QStringList currentCompletionSuggestions() const;

    int lineNumberAreaWidth() const;
    void paintLineNumberArea(QWidget* area, QPaintEvent* event);

signals:
    void runShortcutTriggered();
    void runAllShortcutTriggered();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateLineNumberAreaWidth(int newBlockCount);
    void highlightCurrentLine();
    void updateLineNumberArea(const QRect& rect, int dy);
    void triggerCompletion(bool forcePopup);
    void insertCompletion(const QString& completion);
    void applyTheme();

    QWidget* lineNumberArea_ = nullptr;
    DuckDbSqlHighlighter* highlighter_ = nullptr;
    QCompleter* completer_ = nullptr;
    QStringListModel* completionModel_ = nullptr;
    int errorLine_ = -1;

    std::vector<RelationInfo> relations_;
    std::unordered_map<std::string, std::vector<ColumnSchema>> tableCols_;
};

// 多标签 DuckDB SQL 工作台（40px 三区精简工具栏 + AurryTabBar + 上下文停止按钮 + 清洁 EXPLAIN 树）
class SqlWorkbench : public QWidget {
    Q_OBJECT

public:
    SqlWorkbench(IQueryEngine* engine,
                 IPipelineCompiler* compiler,
                 IIngestService* ingest,
                 QWidget* parent = nullptr);
    ~SqlWorkbench() override;

    int addNewTab(const QString& title = {}, const QString& sql = {},
                  const std::vector<SqlParamDef>& params = {});
    void openSqlInNewTab(const QString& title, const QString& sql);
    void refreshCatalogSchema();
    void setThousandSeparatorEnabled(bool enabled);

    [[nodiscard]] std::vector<SqlTabDef> exportTabs() const;
    void restoreTabs(const std::vector<SqlTabDef>& tabs);

    // 便于单元测试与主窗口快捷操作
    [[nodiscard]] int tabCount() const;
    [[nodiscard]] QString currentSql() const;
    void setCurrentSql(const QString& sql);
    [[nodiscard]] QStringList detectedParams() const;
    void setParamValue(const QString& name, const QString& value,
                       const QString& valueType = QStringLiteral("text"));
    void formatCurrentSql();
    void runCurrentStatement();
    void runAllStatements();
    void runExplainAnalyze();
    void cancelActiveQuery();
    void showResultFindBar();
    void exportLastResult();

    // v4 EXPLAIN ANALYZE 精简折叠模式（默认开启：递归折叠耗时 < 1.5% 的单子内部 PROJECTION）
    void setExplainCompactMode(bool compact);
    [[nodiscard]] bool isExplainCompactMode() const;

    // v4 Harmony 跨区协同：外部托管全局底栏停止按钮 & SQL 模式目录双击插入表名
    void setExternalCancelHost(bool external);
    [[nodiscard]] bool isExternalCancelHost() const noexcept { return externalCancelHost_; }
    void insertIdentifierAtCursor(const QString& quotedIdentifier);

signals:
    void catalogChanged();
    void openInAnalysisRequested(const QString& title, const QString& sql);
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void queryStatusChanged(const QString& text, bool running);
    void queryRunningChanged(bool running);
    void cursorPositionChanged(int line, int column);
    void workspaceDirty();

private:
    struct TabRecord {
        QString id;
        QString title;
        SqlCodeEditor* editor = nullptr;
        std::vector<SqlParamDef> params;
    };

    TabRecord* currentTab();
    const TabRecord* currentTab() const;
    QString extractStatementAtCursor(SqlCodeEditor* editor, int* outStartLine = nullptr) const;
    void syncParamsFromCurrentSql();
    void rebuildParamTable();
    void executeSqlBatch(const std::vector<std::pair<QString, int>>& statements);
    void appendLogRow(bool ok, int stmtIdx, int startLine, double elapsedMs, const QString& msg);
    void populateExplainTree(const ExplainNode& root);
    void rebuildExplainView();
    void updateExplainCompactToggleUi();
    void emitCurrentBottomTelemetry();
    void emitCurrentCursorPosition();
    void setRunningUi(bool running);
    void setBottomTab(int index);
    void saveCurrentAsView();
    void sendCurrentToAnalysis();
    void renameTab(int index);
    void applyTheme();
    void joinExplainThread();

    IQueryEngine* engine_ = nullptr;
    IPipelineCompiler* compiler_ = nullptr;
    IIngestService* ingest_ = nullptr;

    AurryHairlineSplitter* splitter_ = nullptr;
    QWidget* editorTabStrip_ = nullptr;
    AurryTabBar* editorTabBar_ = nullptr;
    QStackedWidget* editorStack_ = nullptr;
    std::vector<TabRecord> tabRecords_;

    QPushButton* runCurBtn_ = nullptr;
    QPushButton* runDropBtn_ = nullptr;
    QMenu* runMenu_ = nullptr;
    QPushButton* stopBtn_ = nullptr;
    QPushButton* formatBtn_ = nullptr;
    QPushButton* explainBtn_ = nullptr;
    QPushButton* paramsToggleBtn_ = nullptr;
    QPushButton* saveViewBtn_ = nullptr;
    QPushButton* toAnalysisBtn_ = nullptr;
    QPushButton* exportBtn_ = nullptr;

    QWidget* paramsPanel_ = nullptr;
    QTableWidget* paramsTable_ = nullptr;
    bool updatingParams_ = false;

    QWidget* bottomTabStrip_ = nullptr;
    AurryTabBar* bottomTabBar_ = nullptr;
    QPushButton* explainCompactBtn_ = nullptr;
    QPushButton* expandBottomBtn_ = nullptr;
    bool bottomMaximized_ = false;
    bool externalCancelHost_ = false;
    QStackedWidget* bottomStack_ = nullptr;

    DataGridView* resultGrid_ = nullptr;
    QTreeWidget* explainTree_ = nullptr;
    QTableWidget* logTable_ = nullptr;

    QueryHandle activeHandle_;
    std::atomic<bool> queryRunning_{false};
    std::atomic<bool> batchCancel_{false};
    std::thread explainWorker_;
    bool explainCompactMode_ = true;
    int foldedExplainCount_ = 0;
    std::optional<ExplainNode> lastExplainRoot_;
    QString lastExecutedSql_;
    QString lastResultTelemetry_;
    QString lastExplainTelemetry_;
    QString lastLogTelemetry_;
    double lastStatementElapsedMs_ = 0.0;
    std::vector<RelationInfo> cachedRelations_;
    std::unordered_map<std::string, std::vector<ColumnSchema>> cachedCols_;
};

} // namespace aurry::ui
