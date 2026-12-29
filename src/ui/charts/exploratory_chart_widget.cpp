#include "ui/charts/exploratory_chart_widget.hpp"

namespace aurry::ui {

struct ExploratoryChartWidget::Impl {
    IQueryEngine* engine = nullptr;
    ChartSpec spec;
};

ExploratoryChartWidget::ExploratoryChartWidget(IQueryEngine* engine, QWidget* parent)
    : QWidget(parent), d_(std::make_unique<Impl>()) {
    d_->engine = engine;
}

ExploratoryChartWidget::~ExploratoryChartWidget() = default;

void ExploratoryChartWidget::setSourceQuery(const QString&, const std::vector<ColumnSchema>&) {}
void ExploratoryChartWidget::setChartSpec(const ChartSpec& spec) { d_->spec = spec; }
ChartSpec ExploratoryChartWidget::chartSpec() const { return d_->spec; }
void ExploratoryChartWidget::refresh() {}
bool ExploratoryChartWidget::exportPng(const QString&) { return false; }

} // namespace aurry::ui
