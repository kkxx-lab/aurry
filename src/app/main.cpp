#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "ui/studio/main_window.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/embedded_resources.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLibraryInfo>
#include <QString>
#include <QTimer>
#include <QTranslator>

int main(int argc, char* argv[]) {
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Aurry"));
    app.setApplicationDisplayName(QStringLiteral("Aurry — 本地关系数据工作室"));
    app.setOrganizationName(QStringLiteral("Aurry"));

    // Register embedded Inter + IBM Plex Sans SC + JetBrains Mono and :/aurry/i18n/qtbase_zh_CN.qm
    (void)aurry::ui::initializeEmbeddedResources();

    QTranslator qtFallbackTranslator;
    if (!aurry::ui::hasEmbeddedChineseTranslation()) {
        if (qtFallbackTranslator.load(QStringLiteral("qtbase_zh_CN"),
                                      QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
            app.installTranslator(&qtFallbackTranslator);
        }
    }

    auto& theme = aurry::ui::ThemeManager::instance();
    theme.setMode(aurry::ui::ThemeMode::Light);
    theme.applyToApplication(&app);
    app.setStyleSheet(theme.buildStylesheet() + QLatin1Char('\n') +
                      aurry::ui::studio::buildStudioChromeQss());

    auto engine = aurry::create_duckdb_engine();
    (void)engine->open_scratch();
    auto compiler = aurry::create_pipeline_compiler();
    auto ingest = aurry::create_ingest_service(engine.get());

    aurry::ui::MainWindow window(engine.get(), compiler.get(), ingest.get());
    window.show();

    if (argc > 1) {
        const QString argPath = QString::fromLocal8Bit(argv[1]);
        QFileInfo fi(argPath);
        if (fi.exists()) {
            if (argPath.endsWith(QStringLiteral(".aurrydb"), Qt::CaseInsensitive)) {
                window.openWorkspaceFile(argPath);
            } else {
                QTimer::singleShot(0, &window, [&window, argPath]() {
                    window.openImportWizard(argPath);
                });
            }
        }
    }

    return app.exec();
}
