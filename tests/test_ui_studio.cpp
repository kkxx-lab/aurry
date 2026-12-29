#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"
#include "ui/studio/main_window.hpp"

#include <QApplication>

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    auto engine = aurry::create_duckdb_engine();
    auto compiler = aurry::create_pipeline_compiler();
    auto ingest = aurry::create_ingest_service(engine.get());

    aurry::ui::MainWindow win(engine.get(), compiler.get(), ingest.get());
    AURRY_EXPECT_TRUE(win.windowTitle().contains("Aurry"));
    return aurry_test_summary("test_ui_studio");
}
