#include "tests/test_harness.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    auto& theme = aurry::ui::ThemeManager::instance();
    AURRY_EXPECT_TRUE(theme.mode() == aurry::ui::ThemeMode::Light);
    theme.toggle();
    AURRY_EXPECT_TRUE(theme.mode() == aurry::ui::ThemeMode::Dark);
    theme.toggle();

    aurry::ui::DataGridView grid(nullptr);
    grid.setFrozenColumnCount(2);
    AURRY_EXPECT_EQ(grid.frozenColumnCount(), 2);

    aurry::ui::ExploratoryChartWidget chart(nullptr);
    aurry::ChartSpec spec;
    spec.type = aurry::ChartType::Bar;
    chart.setChartSpec(spec);
    AURRY_EXPECT_TRUE(chart.chartSpec().type == aurry::ChartType::Bar);

    return aurry_test_summary("test_ui_grid");
}
