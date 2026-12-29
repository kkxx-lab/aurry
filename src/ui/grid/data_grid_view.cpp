#include "ui/grid/data_grid_view.hpp"

namespace aurry::ui {

struct DataGridView::Impl {
    IQueryEngine* engine = nullptr;
    std::vector<ColumnSchema> columns;
    int64_t total_rows = 0;
    int frozen_cols = 0;
    bool thousand_sep = true;
};

DataGridView::DataGridView(IQueryEngine* engine, QWidget* parent)
    : QWidget(parent), d_(std::make_unique<Impl>()) {
    d_->engine = engine;
}

DataGridView::~DataGridView() = default;

void DataGridView::setQuery(const QString&, const QString&) {}
void DataGridView::setStaticResult(const QueryResultTable& result) {
    d_->columns = result.columns;
    d_->total_rows = static_cast<int64_t>(result.rows.size());
}
void DataGridView::clear() {
    d_->columns.clear();
    d_->total_rows = 0;
}
void DataGridView::setFrozenColumnCount(int count) { d_->frozen_cols = count; }
int DataGridView::frozenColumnCount() const { return d_->frozen_cols; }
void DataGridView::setThousandSeparatorEnabled(bool enabled) { d_->thousand_sep = enabled; }
bool DataGridView::thousandSeparatorEnabled() const { return d_->thousand_sep; }
void DataGridView::setDiffHighlightMode(bool) {}
void DataGridView::setDrillEnabled(bool, bool) {}
void DataGridView::showFindBar() {}
void DataGridView::copySelectionToClipboard() {}
void DataGridView::setColumnProfiles(const std::vector<ColumnBriefProfile>&) {}
const std::vector<ColumnSchema>& DataGridView::columns() const { return d_->columns; }
int64_t DataGridView::totalRowCount() const { return d_->total_rows; }

} // namespace aurry::ui
