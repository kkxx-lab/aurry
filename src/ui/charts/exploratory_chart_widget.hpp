#pragma once

#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/types.hpp"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <vector>

namespace aurry::ui {

// 原生 QPainter 探索性图表（柱状图/折线图/散点图/箱线图 + 点击下钻筛选）
class ExploratoryChartWidget : public QWidget {
    Q_OBJECT

public:
    explicit ExploratoryChartWidget(IQueryEngine* engine, QWidget* parent = nullptr);
    ~ExploratoryChartWidget() override;

    void setSourceQuery(const QString& sql, const std::vector<ColumnSchema>& columns);
    void setChartSpec(const ChartSpec& spec);
    [[nodiscard]] ChartSpec chartSpec() const;
    void refresh();
    bool exportPng(const QString& filePath);

signals:
    void chartSpecChanged(const aurry::ChartSpec& spec);
    void drillFilterRequested(const QString& column, aurry::FilterOp op, const QStringList& values);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
