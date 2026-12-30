#include "ui/studio/export_dialog.hpp"

#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

namespace aurry::ui {

namespace {

QString extensionForChoice(ExportDialog::FormatChoice c) {
    switch (c) {
        case ExportDialog::FormatChoice::CsvUtf8Bom:
        case ExportDialog::FormatChoice::CsvGb18030:
            return QStringLiteral(".csv");
        case ExportDialog::FormatChoice::Xlsx:
            return QStringLiteral(".xlsx");
        case ExportDialog::FormatChoice::Parquet:
            return QStringLiteral(".parquet");
        case ExportDialog::FormatChoice::Json:
            return QStringLiteral(".json");
        case ExportDialog::FormatChoice::Ndjson:
            return QStringLiteral(".ndjson");
        case ExportDialog::FormatChoice::SqlScript:
            return QStringLiteral(".sql");
    }
    return QStringLiteral(".csv");
}

QString fileFilterForChoice(ExportDialog::FormatChoice c) {
    switch (c) {
        case ExportDialog::FormatChoice::CsvUtf8Bom:
        case ExportDialog::FormatChoice::CsvGb18030:
            return QStringLiteral("CSV 文件 (*.csv);;所有文件 (*)");
        case ExportDialog::FormatChoice::Xlsx:
            return QStringLiteral("Excel 工作簿 (*.xlsx);;所有文件 (*)");
        case ExportDialog::FormatChoice::Parquet:
            return QStringLiteral("Parquet 文件 (*.parquet);;所有文件 (*)");
        case ExportDialog::FormatChoice::Json:
            return QStringLiteral("JSON 文件 (*.json);;所有文件 (*)");
        case ExportDialog::FormatChoice::Ndjson:
            return QStringLiteral("NDJSON 文件 (*.ndjson *.jsonl);;所有文件 (*)");
        case ExportDialog::FormatChoice::SqlScript:
            return QStringLiteral("SQL 脚本 (*.sql);;所有文件 (*)");
    }
    return QStringLiteral("所有文件 (*)");
}

} // namespace

ExportDialog::ExportDialog(IIngestService* ingest,
                           const QString& sql,
                           const QString& defaultName,
                           QWidget* parent)
    : QWidget(parent),
      ingest_(ingest),
      sql_(sql),
      defaultName_(defaultName) {
    setObjectName(QStringLiteral("aurryExportDialog"));

    auto* outerLay = new QVBoxLayout(this);
    outerLay->setContentsMargins(0, 0, 0, 0);
    outerLay->setSpacing(0);

    sheetHeader_ = new AurrySheetHeader(
        IconId::Export,
        QStringLiteral("导出数据与脚本"),
        QStringLiteral("本地离线流式导出当前结果集或可复现 SQL 脚本"),
        this);
    outerLay->addWidget(sheetHeader_);

    auto* body = new QWidget(this);
    body->setObjectName(QStringLiteral("exportBody"));
    auto* bodyLay = new QVBoxLayout(body);
    bodyLay->setContentsMargins(28, 22, 28, 18);
    bodyLay->setSpacing(14);

    auto makeFieldLbl = [](const QString& text, QWidget* pw) {
        auto* l = new QLabel(text, pw);
        l->setProperty("secondary", true);
        l->setFont(ThemeManager::instance().captionFont(12, true));
        return l;
    };

    auto* form = new QFormLayout();
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(10);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    formatCombo_ = new QComboBox(body);
    formatCombo_->setFixedHeight(28);
    formatCombo_->addItem(QStringLiteral("CSV — UTF-8 BOM (兼容 Excel 中文与通用分析工具)"),
                          static_cast<int>(FormatChoice::CsvUtf8Bom));
    formatCombo_->addItem(QStringLiteral("CSV — GB18030 / GBK (简体中文传统编码)"),
                          static_cast<int>(FormatChoice::CsvGb18030));
    formatCombo_->addItem(QStringLiteral("Excel 工作簿 (.xlsx，长编码精确保真)"),
                          static_cast<int>(FormatChoice::Xlsx));
    formatCombo_->addItem(QStringLiteral("Parquet 列式压缩文件 (.parquet)"),
                          static_cast<int>(FormatChoice::Parquet));
    formatCombo_->addItem(QStringLiteral("JSON 数组 (.json)"),
                          static_cast<int>(FormatChoice::Json));
    formatCombo_->addItem(QStringLiteral("NDJSON 按行 JSON (.ndjson)"),
                          static_cast<int>(FormatChoice::Ndjson));
    formatCombo_->addItem(QStringLiteral("可复现 SQL 脚本 (.sql)"),
                          static_cast<int>(FormatChoice::SqlScript));
    form->addRow(makeFieldLbl(QStringLiteral("导出格式"), body), formatCombo_);

    auto* pathRow = new QHBoxLayout();
    pathRow->setSpacing(8);
    pathEdit_ = new QLineEdit(body);
    pathEdit_->setFixedHeight(28);
    const QString safeBase =
        defaultName_.trimmed().isEmpty() ? QStringLiteral("export_result") : defaultName_.trimmed();
    pathEdit_->setText(QDir::homePath() + QLatin1Char('/') + safeBase + QStringLiteral(".csv"));
    browseBtn_ = new QPushButton(QStringLiteral("浏览…"), body);
    studio::applyButtonVariant(browseBtn_, "outline");
    browseBtn_->setFixedHeight(28);
    pathRow->addWidget(pathEdit_, 1);
    pathRow->addWidget(browseBtn_);
    form->addRow(makeFieldLbl(QStringLiteral("保存路径"), body), pathRow);

    bodyLay->addLayout(form);

    auto* sep = new QFrame(body);
    sep->setObjectName(QStringLiteral("exportHairline"));
    sep->setFixedHeight(1);
    bodyLay->addWidget(sep);

    // CSV 选项行
    csvRow_ = new QWidget(body);
    auto* csvLay = new QHBoxLayout(csvRow_);
    csvLay->setContentsMargins(0, 0, 0, 0);
    includeHeaderCheck_ = new QCheckBox(QStringLiteral("包含首行列名表头"), csvRow_);
    includeHeaderCheck_->setChecked(true);
    csvLay->addWidget(includeHeaderCheck_);
    csvLay->addStretch(1);
    bodyLay->addWidget(csvRow_);

    // XLSX 选项行
    xlsxRow_ = new QWidget(body);
    auto* xlsxLay = new QHBoxLayout(xlsxRow_);
    xlsxLay->setContentsMargins(0, 0, 0, 0);
    xlsxLay->setSpacing(10);
    xlsxLay->addWidget(makeFieldLbl(QStringLiteral("工作表名称"), xlsxRow_));
    sheetNameEdit_ = new QLineEdit(QStringLiteral("数据结果"), xlsxRow_);
    sheetNameEdit_->setFixedHeight(28);
    xlsxLay->addWidget(sheetNameEdit_, 1);
    bodyLay->addWidget(xlsxRow_);

    // SQL 脚本选项与语法高亮预览
    sqlRow_ = new QWidget(body);
    auto* sqlLay = new QVBoxLayout(sqlRow_);
    sqlLay->setContentsMargins(0, 0, 0, 0);
    sqlLay->setSpacing(8);
    auto* sqlTitleRow = new QHBoxLayout();
    sqlTitleRow->setSpacing(10);
    sqlTitleRow->addWidget(makeFieldLbl(QStringLiteral("脚本标题注释"), sqlRow_));
    sqlTitleEdit_ = new QLineEdit(safeBase, sqlRow_);
    sqlTitleEdit_->setFixedHeight(28);
    sqlTitleRow->addWidget(sqlTitleEdit_, 1);
    sqlLay->addLayout(sqlTitleRow);

    sqlPreview_ = new QPlainTextEdit(sqlRow_);
    sqlPreview_->setReadOnly(true);
    sqlPreview_->setFont(ThemeManager::instance().codeFont(13));
    sqlPreview_->setPlainText(sql_);
    sqlPreview_->setMinimumHeight(180);
    sqlHighlighter_ = new DuckDbSqlHighlighter(sqlPreview_->document());
    sqlLay->addWidget(sqlPreview_, 1);
    bodyLay->addWidget(sqlRow_, 1);

    progressBar_ = new QProgressBar(body);
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    progressBar_->setFixedHeight(5);
    progressBar_->setTextVisible(false);
    progressBar_->setVisible(false);
    bodyLay->addWidget(progressBar_);

    bodyLay->addStretch(1);
    outerLay->addWidget(body, 1);

    sheetFooter_ = new AurrySheetFooter(QStringLiteral("开始导出"), QStringLiteral("取消"), this);
    sheetFooter_->setStatusText(QStringLiteral("就绪 · 导出过程全程本地离线流式执行"));
    sheetFooter_->primaryButton()->setDefault(false);
    sheetFooter_->primaryButton()->setAutoDefault(false);
    sheetFooter_->cancelButton()->setAutoDefault(false);
    outerLay->addWidget(sheetFooter_);

    // ⌘↵ / Ctrl+Return 从任意子输入框（含 SQL 预览框）立即触发导出
    auto* commitShortcut1 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    commitShortcut1->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut1, &QShortcut::activated, this, &ExportDialog::startExport);
    auto* commitShortcut2 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
    commitShortcut2->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut2, &QShortcut::activated, this, &ExportDialog::startExport);

    auto onCancelOrClose = [this]() {
        if (running_.load()) {
            cancelRequested_.store(true);
            sheetFooter_->setStatusText(QStringLiteral("正在取消导出…"));
        } else {
            emit closeRequested();
        }
    };

    connect(sheetHeader_, &AurrySheetHeader::closeRequested, this, onCancelOrClose);
    connect(sheetFooter_, &AurrySheetFooter::cancelRequested, this, onCancelOrClose);
    connect(sheetFooter_, &AurrySheetFooter::acceptRequested, this, &ExportDialog::startExport);
    connect(formatCombo_, &QComboBox::currentIndexChanged, this,
            [this](int) { updateFormatDependentUi(); });
    connect(browseBtn_, &QPushButton::clicked, this, &ExportDialog::browseOutputPath);

    updateFormatDependentUi();
    applyTheme();
}

ExportDialog::~ExportDialog() {
    cancelAndWait();
}

void ExportDialog::configureExport(const QString& sql, const QString& defaultName) {
    cancelAndWait();
    sql_ = sql;
    defaultName_ = defaultName;
    lastResult_.reset();

    const QString safeBase =
        defaultName_.trimmed().isEmpty() ? QStringLiteral("export_result") : defaultName_.trimmed();
    const QString ext = extensionForChoice(formatChoice());
    if (pathEdit_) {
        pathEdit_->setText(QDir::homePath() + QLatin1Char('/') + safeBase + ext);
    }
    if (sqlTitleEdit_) {
        sqlTitleEdit_->setText(safeBase);
    }
    if (sqlPreview_) {
        sqlPreview_->setPlainText(sql_);
    }
    if (progressBar_) {
        progressBar_->setVisible(false);
        progressBar_->setRange(0, 100);
        progressBar_->setValue(0);
    }
    if (sheetFooter_) {
        sheetFooter_->primaryButton()->setEnabled(true);
        sheetFooter_->setStatusText(QStringLiteral("就绪 · 导出过程全程本地离线流式执行"));
    }
    if (formatCombo_) formatCombo_->setEnabled(true);
    if (browseBtn_) browseBtn_->setEnabled(true);
    updateFormatDependentUi();
}

void ExportDialog::cancelAndWait() {
    cancelRequested_.store(true);
    finishWorkerThread();
    running_.store(false);
}

void ExportDialog::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        if (running_.load()) {
            cancelRequested_.store(true);
            sheetFooter_->setStatusText(QStringLiteral("正在取消导出…"));
        } else {
            emit closeRequested();
        }
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        (event->modifiers() & Qt::ControlModifier)) {
        startExport();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void ExportDialog::finishWorkerThread() {
    if (worker_) {
        if (worker_->isRunning()) {
            worker_->wait();
        }
        delete worker_;
        worker_.clear();
    }
}

void ExportDialog::setFormatChoice(FormatChoice choice) {
    int idx = formatCombo_->findData(static_cast<int>(choice));
    if (idx >= 0) {
        formatCombo_->setCurrentIndex(idx);
    }
}

ExportDialog::FormatChoice ExportDialog::formatChoice() const {
    return static_cast<FormatChoice>(formatCombo_->currentData().toInt());
}

void ExportDialog::setOutputPath(const QString& path) {
    pathEdit_->setText(path);
}

QString ExportDialog::outputPath() const {
    return pathEdit_->text().trimmed();
}

ExportRequest ExportDialog::buildRequest() const {
    ExportRequest req;
    req.sql = studio::toStd(sql_);
    req.output_path = studio::toStd(outputPath());
    req.include_header = includeHeaderCheck_->isChecked();
    req.sheet_name = studio::toStd(sheetNameEdit_->text().trimmed());
    if (req.sheet_name.empty()) req.sheet_name = "数据结果";
    req.title = studio::toStd(sqlTitleEdit_->text().trimmed());
    switch (formatChoice()) {
        case FormatChoice::CsvUtf8Bom:
            req.format = ExportFormat::CsvUtf8Bom;
            break;
        case FormatChoice::CsvGb18030:
            req.format = ExportFormat::CsvGbk;
            break;
        case FormatChoice::Xlsx:
            req.format = ExportFormat::Xlsx;
            break;
        case FormatChoice::Parquet:
            req.format = ExportFormat::Parquet;
            break;
        case FormatChoice::Json:
            req.format = ExportFormat::Json;
            break;
        case FormatChoice::Ndjson:
            req.format = ExportFormat::Ndjson;
            break;
        case FormatChoice::SqlScript:
            req.format = ExportFormat::SqlScript;
            break;
    }
    return req;
}

void ExportDialog::updateFormatDependentUi() {
    const auto choice = formatChoice();
    const bool isCsv =
        (choice == FormatChoice::CsvUtf8Bom || choice == FormatChoice::CsvGb18030);
    const bool isXlsx = (choice == FormatChoice::Xlsx);
    const bool isSql = (choice == FormatChoice::SqlScript);

    csvRow_->setVisible(isCsv);
    xlsxRow_->setVisible(isXlsx);
    sqlRow_->setVisible(isSql);

    const QString curPath = pathEdit_->text().trimmed();
    if (!curPath.isEmpty()) {
        QFileInfo fi(curPath);
        const QString newExt = extensionForChoice(choice);
        const QString rebuilt = fi.path() + QLatin1Char('/') + fi.completeBaseName() + newExt;
        pathEdit_->setText(rebuilt);
    }
}

void ExportDialog::browseOutputPath() {
    const auto choice = formatChoice();
    QString selected = QFileDialog::getSaveFileName(
        this, QStringLiteral("选择导出文件位置"), pathEdit_->text(),
        fileFilterForChoice(choice));
    if (!selected.isEmpty()) {
        const QString ext = extensionForChoice(choice);
        if (!selected.endsWith(ext, Qt::CaseInsensitive)) {
            selected += ext;
        }
        pathEdit_->setText(selected);
    }
}

void ExportDialog::startExport() {
    if (running_.load()) return;
    if (!ingest_) {
        sheetFooter_->setStatusText(QStringLiteral("导出服务未初始化。"));
        return;
    }
    const QString outPath = outputPath();
    if (outPath.isEmpty()) {
        sheetFooter_->setStatusText(QStringLiteral("请先指定有效的导出文件路径。"));
        return;
    }

    finishWorkerThread();
    cancelRequested_.store(false);
    running_.store(true);
    sheetFooter_->primaryButton()->setEnabled(false);
    formatCombo_->setEnabled(false);
    browseBtn_->setEnabled(false);
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 0);
    sheetFooter_->setStatusText(QStringLiteral("正在导出…"));

    const ExportRequest req = buildRequest();
    const FormatChoice choice = formatChoice();

    worker_ = QThread::create([this, req, choice]() {
        Result<ExportResult> res = Result<ExportResult>::err(ErrorCode::InternalError, "未执行");
        if (choice == FormatChoice::SqlScript) {
            auto r = ingest_->export_sql_script(req.output_path, req.title, req.sql);
            if (r.has_value()) {
                res = ExportResult{req.output_path, 0, 0.0};
            } else {
                res = r.error();
            }
        } else {
            res = ingest_->export_data(req, [this](double prog, std::string_view msg) -> bool {
                QString qMsg = studio::toQ(msg);
                QMetaObject::invokeMethod(
                    this,
                    [this, prog, qMsg]() {
                        if (prog >= 0.0) {
                            progressBar_->setRange(0, 100);
                            progressBar_->setValue(static_cast<int>(prog * 100.0));
                        }
                        if (!qMsg.isEmpty()) {
                            sheetFooter_->setStatusText(qMsg);
                        }
                    },
                    Qt::QueuedConnection);
                return !cancelRequested_.load();
            });
        }

        QMetaObject::invokeMethod(
            this,
            [this, choice, res = std::move(res)]() mutable {
                running_.store(false);
                sheetFooter_->primaryButton()->setEnabled(true);
                formatCombo_->setEnabled(true);
                browseBtn_->setEnabled(true);
                progressBar_->setRange(0, 100);
                if (res.has_value()) {
                    lastResult_ = res.value();
                    progressBar_->setValue(100);
                    const QString outPathQ = studio::toQ(res->output_path);
                    const QFileInfo outFi(outPathQ);
                    const QString dirPath = outFi.absolutePath();
                    const QString toastMsg =
                        (choice == FormatChoice::SqlScript)
                            ? QStringLiteral("已导出 SQL 脚本至 %1").arg(outFi.fileName())
                            : QStringLiteral("已导出 %1 行至 %2")
                                  .arg(studio::formatGroupedInt(res->rows_exported))
                                  .arg(outFi.fileName());
                    sheetFooter_->setStatusText(
                        QStringLiteral("导出成功：共 %1 行 · 耗时 %2 ms")
                            .arg(studio::formatGroupedInt(res->rows_exported))
                            .arg(res->elapsed_ms, 0, 'f', 1));
                    emit exportCompleted(res.value());
                    if (auto* host = AurryToastHost::forWidget(this)) {
                        host->success(
                            toastMsg,
                            QStringLiteral("打开目录"),
                            [dirPath]() {
                                QDesktopServices::openUrl(QUrl::fromLocalFile(dirPath));
                            });
                    }
                } else {
                    progressBar_->setVisible(false);
                    sheetFooter_->setStatusText(
                        QStringLiteral("导出失败：%1").arg(studio::toQ(res.error().full_message())));
                }
            },
            Qt::QueuedConnection);
    });
    worker_->start();
}

void ExportDialog::applyTheme() {
    const auto& p = ThemeManager::instance().palette();

    QString qss = QStringLiteral(R"(
QWidget#aurryExportDialog { background: %BG_SURFACE%; border: none; }
QWidget#exportBody { background: transparent; }
QFrame#exportHairline { background: %BORDER_HAIRLINE%; border: none; }
)");
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    setStyleSheet(qss);

    if (sqlPreview_) {
        sqlPreview_->setStyleSheet(
            QStringLiteral("background: %1; color: %2; border: 1px solid %3; "
                           "border-radius: 8px; padding: 6px 10px;")
                .arg(p.bg_recessed.name(), p.text_primary.name(), p.border_hairline.name()));
    }
    update();
}

} // namespace aurry::ui
