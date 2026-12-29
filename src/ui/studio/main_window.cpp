#include "ui/studio/main_window.hpp"

#include "ui/theme/theme_manager.hpp"

#include <QLabel>

namespace aurry::ui {

struct MainWindow::Impl {
    IQueryEngine* engine = nullptr;
    IPipelineCompiler* compiler = nullptr;
    IIngestService* ingest = nullptr;
};

MainWindow::MainWindow(IQueryEngine* engine,
                       IPipelineCompiler* compiler,
                       IIngestService* ingest,
                       QWidget* parent)
    : QMainWindow(parent), d_(std::make_unique<Impl>()) {
    d_->engine = engine;
    d_->compiler = compiler;
    d_->ingest = ingest;
    setWindowTitle(QStringLiteral("Aurry — 通用数据分析工作台"));
    resize(1360, 860);
    auto* placeholder = new QLabel(QStringLiteral("Aurry 工作台初始化骨架"), this);
    placeholder->setAlignment(Qt::AlignCenter);
    setCentralWidget(placeholder);
}

MainWindow::~MainWindow() = default;

bool MainWindow::openWorkspaceFile(const QString& path) {
    if (!d_->engine) return false;
    return d_->engine->open_file(path.toStdString()).has_value();
}

} // namespace aurry::ui
