#include "ui/studio/export_dialog.hpp"

#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace aurry::ui {

namespace {

QString extensionForChoice(ExportDialog::FormatChoice c) {
    switch (c) {
        case ExportDialog::FormatChoice::CsvUtf8Bom:
        case ExportDialog::FormatChoice::CsvUtf8Plain:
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
        case ExportDialog::FormatChoice::CsvUtf8Plain:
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

bool stripUtf8BomInPlace(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    QByteArray data = f.readAll();
    f.close();
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB &&
        static_cast<unsigned char>(data[2]) == 0xBF) {
        QFile out(path);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        out.write(data.mid(3));
        out.close();
    }
    return true;
}

} // namespace

ExportDialog::ExportDialog(IIngestService* ingest,
                           const QString& sql,
                           const QString& defaultName,
                           QWidget* parent)
    : QDialog(parent), ingest_(ingest), sql_(sql), defaultName_(defaultName) {
    setWindowTitle(QStringLiteral("导出数据与脚本"));
    resize(560, 400);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    auto* titleLbl = new QLabel(QStringLiteral("导出当前结果集或可复现 SQL 脚本"), this);
    titleLbl->setFont(ThemeManager::instance().uiFont(15, true));
    mainLay->addWidget(titleLbl);

    auto* form = new QFormLayout();
    form->setSpacing(10);

    formatCombo_ = new QComboBox(this);
    formatCombo_->addItem(QStringLiteral("CSV — UTF-8 (带 BOM，兼容 Excel 中文)"),
                          static_cast<int>(FormatChoice::CsvUtf8Bom));
    formatCombo_->addItem(QStringLiteral("CSV — UTF-8 (无 BOM，通用标准)"),
                          static_cast<int>(FormatChoice::CsvUtf8Plain));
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
    form->addRow(QStringLiteral("导出格式:"), formatCombo_);

    auto* pathRow = new QHBoxLayout();
    pathRow->setSpacing(6);
    pathEdit_ = new QLineEdit(this);
    const QString safeBase =
        defaultName_.trimmed().isEmpty() ? QStringLiteral("export_result") : defaultName_.trimmed();
    pathEdit_->setText(QDir::homePath() + QLatin1Char('/') + safeBase + QStringLiteral(".csv"));
    browseBtn_ = new QPushButton(QStringLiteral("浏览…"), this);
    pathRow->addWidget(pathEdit_, 1);
    pathRow->addWidget(browseBtn_);
    form->addRow(QStringLiteral("保存路径:"), pathRow);

    mainLay->addLayout(form);

    // CSV 选项行
    csvRow_ = new QWidget(this);
    auto* csvLay = new QHBoxLayout(csvRow_);
    csvLay->setContentsMargins(0, 0, 0, 0);
    includeHeaderCheck_ = new QCheckBox(QStringLiteral("包含首行列名表头"), csvRow_);
    includeHeaderCheck_->setChecked(true);
    csvLay->addWidget(includeHeaderCheck_);
    csvLay->addStretch(1);
    mainLay->addWidget(csvRow_);

    // XLSX 选项行
    xlsxRow_ = new QWidget(this);
    auto* xlsxLay = new QHBoxLayout(xlsxRow_);
    xlsxLay->setContentsMargins(0, 0, 0, 0);
    xlsxLay->addWidget(new QLabel(QStringLiteral("工作表名称:"), xlsxRow_));
    sheetNameEdit_ = new QLineEdit(QStringLiteral("数据结果"), xlsxRow_);
    xlsxLay->addWidget(sheetNameEdit_, 1);
    mainLay->addWidget(xlsxRow_);

    // SQL 脚本选项与预览
    sqlRow_ = new QWidget(this);
    auto* sqlLay = new QVBoxLayout(sqlRow_);
    sqlLay->setContentsMargins(0, 0, 0, 0);
    sqlLay->setSpacing(6);
    auto* sqlTitleRow = new QHBoxLayout();
    sqlTitleRow->addWidget(new QLabel(QStringLiteral("脚本标题注释:"), sqlRow_));
    sqlTitleEdit_ = new QLineEdit(safeBase, sqlRow_);
    sqlTitleRow->addWidget(sqlTitleEdit_, 1);
    sqlLay->addLayout(sqlTitleRow);
    sqlPreview_ = new QPlainTextEdit(sqlRow_);
    sqlPreview_->setReadOnly(true);
    sqlPreview_->setFont(ThemeManager::instance().monoFont(12));
    sqlPreview_->setPlainText(sql_);
    sqlPreview_->setMaximumHeight(110);
    sqlLay->addWidget(sqlPreview_);
    mainLay->addWidget(sqlRow_);

    progressBar_ = new QProgressBar(this);
    progressBar_->setRange(0, 100);
    progressBar_->setValue(0);
    progressBar_->setVisible(false);
    mainLay->addWidget(progressBar_);

    statusLabel_ = new QLabel(QStringLiteral("就绪，导出过程全程本地离线执行。"), this);
    mainLay->addWidget(statusLabel_);

    mainLay->addStretch(1);

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    cancelBtn_ = new QPushButton(QStringLiteral("取消"), this);
    studio::applyButtonVariant(cancelBtn_, "ghost");
    exportBtn_ = new QPushButton(QStringLiteral("开始导出"), this);
    studio::applyButtonVariant(exportBtn_, "primary");
    btnRow->addWidget(cancelBtn_);
    btnRow->addWidget(exportBtn_);
    mainLay->addLayout(btnRow);

    connect(formatCombo_, &QComboBox::currentIndexChanged, this,
            [this](int) { updateFormatDependentUi(); });
    connect(browseBtn_, &QPushButton::clicked, this, &ExportDialog::browseOutputPath);
    connect(exportBtn_, &QPushButton::clicked, this, &ExportDialog::startExport);
    connect(cancelBtn_, &QPushButton::clicked, this, [this]() {
        if (running_.load()) {
            cancelRequested_.store(true);
            statusLabel_->setText(QStringLiteral("正在取消导出…"));
        } else {
            reject();
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    updateFormatDependentUi();
    applyTheme();
}

ExportDialog::~ExportDialog() {
    cancelRequested_.store(true);
    finishWorkerThread();
}

void ExportDialog::finishWorkerThread() {
    if (worker_.joinable()) {
        worker_.join();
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
        case FormatChoice::CsvUtf8Plain:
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
    const bool isCsv = (choice == FormatChoice::CsvUtf8Bom ||
                        choice == FormatChoice::CsvUtf8Plain ||
                        choice == FormatChoice::CsvGb18030);
    const bool isXlsx = (choice == FormatChoice::Xlsx);
    const bool isSql = (choice == FormatChoice::SqlScript);

    csvRow_->setVisible(isCsv);
    xlsxRow_->setVisible(isXlsx);
    sqlRow_->setVisible(isSql);

    // 同步调整输出路径后缀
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
        statusLabel_->setText(QStringLiteral("导出服务未初始化。"));
        return;
    }
    const QString outPath = outputPath();
    if (outPath.isEmpty()) {
        statusLabel_->setText(QStringLiteral("请先指定有效的导出文件路径。"));
        return;
    }

    finishWorkerThread();
    cancelRequested_.store(false);
    running_.store(true);
    exportBtn_->setEnabled(false);
    formatCombo_->setEnabled(false);
    browseBtn_->setEnabled(false);
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 0);
    statusLabel_->setText(QStringLiteral("正在导出…"));

    const ExportRequest req = buildRequest();
    const FormatChoice choice = formatChoice();

    worker_ = std::thread([this, req, choice]() {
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
                            statusLabel_->setText(qMsg);
                        }
                    },
                    Qt::QueuedConnection);
                return !cancelRequested_.load();
            });
            if (res.has_value() && choice == FormatChoice::CsvUtf8Plain) {
                stripUtf8BomInPlace(studio::toQ(req.output_path));
            }
        }

        QMetaObject::invokeMethod(
            this,
            [this, res = std::move(res)]() mutable {
                running_.store(false);
                exportBtn_->setEnabled(true);
                formatCombo_->setEnabled(true);
                browseBtn_->setEnabled(true);
                progressBar_->setRange(0, 100);
                if (res.has_value()) {
                    lastResult_ = res.value();
                    progressBar_->setValue(100);
                    statusLabel_->setText(
                        QStringLiteral("导出成功：共 %1 行，耗时 %2 ms")
                            .arg(studio::formatGroupedInt(res->rows_exported))
                            .arg(res->elapsed_ms, 0, 'f', 1));
                    emit exportCompleted(res.value());
                    accept();
                } else {
                    progressBar_->setVisible(false);
                    statusLabel_->setText(
                        QStringLiteral("导出失败：%1").arg(studio::toQ(res.error().full_message())));
                }
            },
            Qt::QueuedConnection);
    });
}

void ExportDialog::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    statusLabel_->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(p.text_secondary.name()));
}

} // namespace aurry::ui
