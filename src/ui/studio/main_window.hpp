#pragma once

#include "core/interfaces.hpp"

#include <QMainWindow>
#include <QString>

#include <memory>

namespace aurry::ui {

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(IQueryEngine* engine,
               IPipelineCompiler* compiler,
               IIngestService* ingest,
               QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openWorkspaceFile(const QString& path);

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace aurry::ui
