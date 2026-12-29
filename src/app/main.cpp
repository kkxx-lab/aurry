#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "ui/studio/main_window.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QLibraryInfo>
#include <QString>
#include <QTranslator>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Aurry"));
    app.setOrganizationName(QStringLiteral("Aurry"));

    QTranslator qtTranslator;
    if (qtTranslator.load(QStringLiteral("qtbase_zh_CN"),
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        app.installTranslator(&qtTranslator);
    }

    app.setFont(aurry::ui::ThemeManager::instance().uiFont(13));
    app.setStyleSheet(aurry::ui::ThemeManager::instance().buildStylesheet());

    auto engine = aurry::create_duckdb_engine();
    (void)engine->open_scratch();
    auto compiler = aurry::create_pipeline_compiler();
    auto ingest = aurry::create_ingest_service(engine.get());

    aurry::ui::MainWindow window(engine.get(), compiler.get(), ingest.get());
    if (argc > 1) {
        window.openWorkspaceFile(QString::fromLocal8Bit(argv[1]));
    }
    window.show();
    return app.exec();
}
