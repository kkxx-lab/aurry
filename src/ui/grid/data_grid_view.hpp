#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <utility>
#include <vector>

namespace aurry::ui {

class VirtualTableModel;

// 高密度虚拟分页数据网格（Aurry v5 34px 呼吸账簿 · 冻结列 · 64px 极简画像表头 · 比例铺满 · 浮动 HUD · 0ms 联动）
class DataGridView : public QWidget {
    Q_OBJECT

public:
    explicit DataGridView(IQueryEngine* engine, QWidget* parent = nullptr);
    ~DataGridView() override;

    void setQuery(const QString& sql, const QString& groupKey = {});
    void setStaticResult(const QueryResultTable& result);
    void clear();
    void cancelPendingQueries();

    void setFrozenColumnCount(int count);
    [[nodiscard]] int frozenColumnCount() const;

    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const;

    void setDiffHighlightMode(bool enabled);
    void setDrillEnabled(bool enabled, bool isHierarchyMode = false);

    // v5 TableDiff 34px compact header mode & Step Editor live preview hook
    void setCompactHeaderMode(bool compact);
    [[nodiscard]] bool isCompactHeaderMode() const;

    void setLivePreviewMode(bool previewing);
    [[nodiscard]] bool isLivePreviewMode() const;

    [[nodiscard]] VirtualTableModel* tableModel() const noexcept;

    void showFindBar();
    void copySelectionToClipboard();

    void setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles);
    void mergeColumnProfiles(const std::vector<ColumnBriefProfile>& batch);
    [[nodiscard]] const std::vector<ColumnSchema>& columns() const;
    [[nodiscard]] int64_t totalRowCount() const;

    // When true, column profile inspection routes to external Tabbed Inspector instead of internal drawer
    void setExternalProfileHost(bool external = false);
    [[nodiscard]] bool isExternalProfileHost() const;
    void inspectColumnProfile(const QString& columnName);

    // When true, long-text/JSON inspection emits longTextInspectRequested instead of opening internal drawer
    void setExternalLongTextHost(bool external = false);
    [[nodiscard]] bool isExternalLongTextHost() const;

    // Sort indicator synchronization (persists across setQuery()/queryFinished so 2nd header click toggles ASC->DESC)
    void setSortIndicator(const QString& colName, bool ascending);
    void clearSortIndicator();

    // Table Diff presentation modes (merged "旧值 → 新值" default vs side-by-side "X · 基准 / X · 对比")
    void setDiffMergedMode(bool merged = true);
    [[nodiscard]] bool isDiffMergedMode() const;
    void setDiffOnlyChangedColumns(bool onlyChanged = false);

    // Whisper-quiet inline magnitude bars behind numeric values (ON by default for distinct > 2; OFF in Diff)
    void setInlineDataBarsEnabled(bool enabled = false);
    [[nodiscard]] bool isInlineDataBarsEnabled() const;

    // Proportional auto-stretch when total visible column width < viewport width (default true; zero right void)
    void setAutoStretchColumns(bool enabled = true);
    [[nodiscard]] bool isAutoStretchColumns() const;

    // 0ms client-side cross-brushing highlight from ExploratoryChartWidget hover
    void setHoverHighlight(const QString& column, const QString& value, bool isNull = false);
    void clearHoverHighlight();

signals:
    void queryStarted();
    void queryFinished(int64_t totalRows, int colCount, double elapsedMs);
    void queryFailed(const QString& errorMessage);
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void quickFilterRequested(const QString& column, aurry::FilterOp op, const QStringList& values);
    void globalQuickFilterRequested(const QString& keyword, bool caseSensitive);
    void quickSortRequested(const QString& column, bool ascending);
    void columnActionRequested(const QString& column, const QString& actionName);
    void drillThroughRequested(int rowIndex, int colIndex,
                               const std::vector<std::pair<std::string, aurry::CellValue>>& rowValues);
    void hierarchyDrillDownRequested(const QString& value, bool isNull);
    void columnProfileInspectRequested(const QString& column);
    void longTextInspectRequested(const QString& colName, int64_t rowIndex,
                                  const QString& rawText, bool isNull);
    void frozenColumnCountChanged(int count);

    void columnProfileLoading(const QString& columnName, const QString& typeLabel);
    void columnProfileLoaded(const aurry::ColumnFullProfile& profile);
    void columnProfileFailed(const QString& columnName, const QString& errorMessage);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
