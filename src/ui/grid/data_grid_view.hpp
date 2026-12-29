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

// 高密度虚拟分页数据网格（冻结列 + 迷你分布表头 + 列画像抽屉 + 长文本抽屉 + 选区统计 + 查找条）
class DataGridView : public QWidget {
    Q_OBJECT

public:
    explicit DataGridView(IQueryEngine* engine, QWidget* parent = nullptr);
    ~DataGridView() override;

    void setQuery(const QString& sql, const QString& groupKey = {});
    void setStaticResult(const QueryResultTable& result);
    void clear();

    void setFrozenColumnCount(int count);
    [[nodiscard]] int frozenColumnCount() const;

    void setThousandSeparatorEnabled(bool enabled);
    [[nodiscard]] bool thousandSeparatorEnabled() const;

    void setDiffHighlightMode(bool enabled);
    void setDrillEnabled(bool enabled, bool isHierarchyMode = false);

    void showFindBar();
    void copySelectionToClipboard();

    void setColumnProfiles(const std::vector<ColumnBriefProfile>& profiles);
    [[nodiscard]] const std::vector<ColumnSchema>& columns() const;
    [[nodiscard]] int64_t totalRowCount() const;

signals:
    void queryStarted();
    void queryFinished(int64_t totalRows, int colCount, double elapsedMs);
    void queryFailed(const QString& errorMessage);
    void selectionStatsChanged(const aurry::SelectionStats& stats);
    void quickFilterRequested(const QString& column, aurry::FilterOp op, const QStringList& values);
    void quickSortRequested(const QString& column, bool ascending);
    void columnActionRequested(const QString& column, const QString& actionName);
    void drillThroughRequested(int rowIndex, int colIndex,
                               const std::vector<std::pair<std::string, aurry::CellValue>>& rowValues);
    void hierarchyDrillDownRequested(const QString& value, bool isNull);
    void columnProfileInspectRequested(const QString& column);
    void frozenColumnCountChanged(int count);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
