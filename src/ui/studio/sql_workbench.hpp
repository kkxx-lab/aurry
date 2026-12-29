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
#include <thread>
#include <unordered_map>
#include <vector>

class QCompleter;
class QLabel;
class QListWidget;
class QPushButton;
class QStringListModel;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace aurry::ui {

class DataGridView;

// DuckDB SQL 语法高亮器（关键字、内置函数、字符串、双引号标识符、数值、注释、$变量）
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

// 多标签 DuckDB SQL 工作台（运行全部/当前语句、真实中断、格式化、EXPLAIN 树、$变量、转零代码分析）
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

signals:
    void catalogChanged();
    void openInAnalysisRequested(const QString& title, const QString& sql);
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void queryStatusChanged(const QString& text, bool running);
    void workspaceDirty();

private:
    struct TabRecord {
        QString id;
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
    void saveCurrentAsView();
    void sendCurrentToAnalysis();
    void renameTab(int index);
    void applyTheme();
    void joinExplainThread();

    IQueryEngine* engine_ = nullptr;
    IPipelineCompiler* compiler_ = nullptr;
    IIngestService* ingest_ = nullptr;

    QTabWidget* editorTabs_ = nullptr;
    std::vector<TabRecord> tabRecords_;

    QPushButton* runAllBtn_ = nullptr;
    QPushButton* runCurBtn_ = nullptr;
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

    QTabWidget* bottomTabs_ = nullptr;
    DataGridView* resultGrid_ = nullptr;
    QTreeWidget* explainTree_ = nullptr;
    QTableWidget* logTable_ = nullptr;

    QueryHandle activeHandle_;
    std::atomic<bool> queryRunning_{false};
    std::atomic<bool> batchCancel_{false};
    std::thread explainWorker_;
    QString lastExecutedSql_;
    std::vector<RelationInfo> cachedRelations_;
    std::unordered_map<std::string, std::vector<ColumnSchema>> cachedCols_;
};

} // namespace aurry::ui
