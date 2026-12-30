#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <vector>

class QShowEvent;

namespace aurry::ui {

// 出版级原生 QPainter 探索性图表（自然语言标题 + 经济学人主次焦点排序条形图 + 朱砂均值参考线 + 聚光灯悬停 + 0ms 跨视图联动）
class ExploratoryChartWidget : public QWidget {
    Q_OBJECT

public:
    explicit ExploratoryChartWidget(IQueryEngine* engine, QWidget* parent = nullptr);
    ~ExploratoryChartWidget() override;

    void setSourceQuery(const QString& sql, const std::vector<ColumnSchema>& columns);
    void setChartSpec(const ChartSpec& spec);
    void setSourceAndSpec(const QString& sql, const std::vector<ColumnSchema>& cols,
                          const ChartSpec& spec);
    [[nodiscard]] ChartSpec chartSpec() const;
    void refresh();
    void cancelPendingQueries();
    bool exportPng(const QString& filePath);

    void setActiveFilterBadge(const QString& summary); // empty hides badge
    void setCloseButtonVisible(bool visible);          // true when docked inside Analysis sheet

signals:
    void chartSpecChanged(const aurry::ChartSpec& spec);
    void drillFilterRequested(const QString& column, aurry::FilterOp op, const QStringList& values);

    // 0ms live cross-brushing into DataGridView (empty column clears highlight)
    void hoverElementChanged(const QString& column, const QString& value, bool isNull);
    void clearChartFilterRequested();
    void closeChartRequested();

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
