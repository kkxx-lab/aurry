#include "ui/studio/import_wizard.hpp"

#include "core/sql_utils.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSet>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace aurry::ui {

ImportWizard::ImportWizard(IIngestService* ingest, IQueryEngine* engine, QWidget* parent)
    : QDialog(parent), ingest_(ingest), engine_(engine) {
    setWindowTitle(QStringLiteral("导入数据 — 支持单文件与文件夹批量合并"));
    resize(920, 680);

    auto* mainLay = new QVBoxLayout(this);
    mainLay->setContentsMargins(20, 18, 20, 18);
    mainLay->setSpacing(12);

    modeTabs_ = new QTabWidget(this);

    // =========================================================================
    // Tab 0: 单文件导入
    // =========================================================================
    auto* singlePage = new QWidget(modeTabs_);
    auto* sLay = new QVBoxLayout(singlePage);
    sLay->setContentsMargins(10, 10, 10, 10);
    sLay->setSpacing(8);

    auto* fileRow = new QHBoxLayout();
    fileRow->setSpacing(6);
    filePathEdit_ = new QLineEdit(singlePage);
    filePathEdit_->setPlaceholderText(
        QStringLiteral("选择或粘贴文件路径（CSV / TSV / TXT / XLSX / Parquet / JSON / SQLite / DuckDB）"));
    browseFileBtn_ = new QPushButton(QStringLiteral("选择文件…"), singlePage);
    refreshPreviewBtn_ = new QPushButton(QStringLiteral("刷新预览"), singlePage);
    fileRow->addWidget(new QLabel(QStringLiteral("源文件:"), singlePage));
    fileRow->addWidget(filePathEdit_, 1);
    fileRow->addWidget(browseFileBtn_);
    fileRow->addWidget(refreshPreviewBtn_);
    sLay->addLayout(fileRow);

    // 解析选项条
    auto* optRow1 = new QHBoxLayout();
    optRow1->setSpacing(8);
    detectedBadge_ = new QLabel(QStringLiteral("等待选择文件"), singlePage);

    encodingCombo_ = new QComboBox(singlePage);
    encodingCombo_->addItem(QStringLiteral("自动检测"), static_cast<int>(FileEncoding::Auto));
    encodingCombo_->addItem(QStringLiteral("UTF-8"), static_cast<int>(FileEncoding::Utf8));
    encodingCombo_->addItem(QStringLiteral("UTF-8 (BOM)"), static_cast<int>(FileEncoding::Utf8Bom));
    encodingCombo_->addItem(QStringLiteral("GB18030"), static_cast<int>(FileEncoding::Gb18030));
    encodingCombo_->addItem(QStringLiteral("GBK"), static_cast<int>(FileEncoding::Gbk));
    encodingCombo_->addItem(QStringLiteral("UTF-16 LE"), static_cast<int>(FileEncoding::Utf16Le));
    encodingCombo_->addItem(QStringLiteral("UTF-16 BE"), static_cast<int>(FileEncoding::Utf16Be));

    delimiterCombo_ = new QComboBox(singlePage);
    delimiterCombo_->addItem(QStringLiteral("自动嗅探"), QString());
    delimiterCombo_->addItem(QStringLiteral("逗号 (,)"), QStringLiteral(","));
    delimiterCombo_->addItem(QStringLiteral("制表符 (Tab)"), QStringLiteral("\t"));
    delimiterCombo_->addItem(QStringLiteral("分号 (;)"), QStringLiteral(";"));
    delimiterCombo_->addItem(QStringLiteral("竖线 (|)"), QStringLiteral("|"));

    skipRowsSpin_ = new QSpinBox(singlePage);
    skipRowsSpin_->setRange(-1, 200);
    skipRowsSpin_->setSpecialValueText(QStringLiteral("自动"));
    skipRowsSpin_->setValue(-1);
    skipRowsSpin_->setMaximumWidth(76);

    hasHeaderCheck_ = new QCheckBox(QStringLiteral("首行为列名"), singlePage);
    hasHeaderCheck_->setChecked(true);
    protectLongIdCheck_ = new QCheckBox(QStringLiteral("自动保护长编码/前导零"), singlePage);
    protectLongIdCheck_->setChecked(true);

    optRow1->addWidget(detectedBadge_);
    optRow1->addWidget(new QLabel(QStringLiteral("编码:"), singlePage));
    optRow1->addWidget(encodingCombo_);
    optRow1->addWidget(new QLabel(QStringLiteral("分隔符:"), singlePage));
    optRow1->addWidget(delimiterCombo_);
    optRow1->addWidget(new QLabel(QStringLiteral("跳过行:"), singlePage));
    optRow1->addWidget(skipRowsSpin_);
    optRow1->addWidget(hasHeaderCheck_);
    optRow1->addWidget(protectLongIdCheck_);
    optRow1->addStretch(1);
    sLay->addLayout(optRow1);

    // 工作表 / 数据库子表选择行（XLSX / SQLite / DuckDB 时显示）
    auto* subRow = new QHBoxLayout();
    subObjectLabel_ = new QLabel(QStringLiteral("工作表 / 子表:"), singlePage);
    subObjectCombo_ = new QComboBox(singlePage);
    subObjectCombo_->setMinimumWidth(220);
    subObjectLabel_->setVisible(false);
    subObjectCombo_->setVisible(false);
    subRow->addWidget(subObjectLabel_);
    subRow->addWidget(subObjectCombo_);
    subRow->addStretch(1);
    sLay->addLayout(subRow);

    // 预览网格 + 列类型与长编码保护覆写表
    auto* previewSplit = new QSplitter(Qt::Vertical, singlePage);

    previewTable_ = new QTableWidget(0, 0, previewSplit);
    previewTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    previewTable_->setAlternatingRowColors(true);
    previewTable_->verticalHeader()->setDefaultSectionSize(24);
    previewTable_->setFont(ThemeManager::instance().monoFont(12));

    auto* schemaBox = new QWidget(previewSplit);
    auto* scLay = new QVBoxLayout(schemaBox);
    scLay->setContentsMargins(0, 4, 0, 0);
    scLay->setSpacing(4);
    auto* scHint = new QLabel(
        QStringLiteral("列类型识别与长编码保护（勾选「强制文本 VARCHAR」可防止身份证/账号/前导零编码丢失精度）"),
        schemaBox);
    scHint->setFont(ThemeManager::instance().uiFont(12, true));
    scLay->addWidget(scHint);

    schemaTable_ = new QTableWidget(0, 4, schemaBox);
    schemaTable_->setHorizontalHeaderLabels(
        {QStringLiteral("列名"), QStringLiteral("推断类型"), QStringLiteral("长编码保护"),
         QStringLiteral("强制文本 (VARCHAR)")});
    schemaTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    schemaTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    schemaTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    schemaTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    schemaTable_->verticalHeader()->setVisible(false);
    schemaTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    scLay->addWidget(schemaTable_, 1);

    previewSplit->addWidget(previewTable_);
    previewSplit->addWidget(schemaBox);
    previewSplit->setStretchFactor(0, 3);
    previewSplit->setStretchFactor(1, 2);
    sLay->addWidget(previewSplit, 1);

    modeTabs_->addTab(singlePage, QStringLiteral("单文件导入"));

    // =========================================================================
    // Tab 1: 文件夹批量合并
    // =========================================================================
    auto* folderPage = new QWidget(modeTabs_);
    auto* fLay = new QVBoxLayout(folderPage);
    fLay->setContentsMargins(10, 10, 10, 10);
    fLay->setSpacing(8);

    auto* dirRow = new QHBoxLayout();
    folderPathEdit_ = new QLineEdit(folderPage);
    folderPathEdit_->setPlaceholderText(QStringLiteral("选择包含同类数据文件的文件夹"));
    browseFolderBtn_ = new QPushButton(QStringLiteral("选择文件夹…"), folderPage);
    scanFolderBtn_ = new QPushButton(QStringLiteral("扫描预览"), folderPage);
    dirRow->addWidget(new QLabel(QStringLiteral("源文件夹:"), folderPage));
    dirRow->addWidget(folderPathEdit_, 1);
    dirRow->addWidget(browseFolderBtn_);
    dirRow->addWidget(scanFolderBtn_);
    fLay->addLayout(dirRow);

    auto* fOptRow = new QHBoxLayout();
    fOptRow->setSpacing(10);
    globCombo_ = new QComboBox(folderPage);
    globCombo_->setEditable(true);
    globCombo_->addItems({QStringLiteral("*.csv"), QStringLiteral("*.parquet"),
                          QStringLiteral("*.json"), QStringLiteral("*.xlsx"),
                          QStringLiteral("*.tsv")});
    recursiveCheck_ = new QCheckBox(QStringLiteral("递归扫描子目录"), folderPage);
    addSourceColCheck_ = new QCheckBox(QStringLiteral("注入 _source_file 来源列"), folderPage);
    addSourceColCheck_->setChecked(true);
    unionByNameCheck_ = new QCheckBox(QStringLiteral("按列名对齐合并"), folderPage);
    unionByNameCheck_->setChecked(true);

    fOptRow->addWidget(new QLabel(QStringLiteral("文件匹配模式:"), folderPage));
    fOptRow->addWidget(globCombo_);
    fOptRow->addWidget(recursiveCheck_);
    fOptRow->addWidget(addSourceColCheck_);
    fOptRow->addWidget(unionByNameCheck_);
    fOptRow->addStretch(1);
    fLay->addLayout(fOptRow);

    folderSummaryLabel_ = new QLabel(QStringLiteral("请选择文件夹并点击「扫描预览」"), folderPage);
    fLay->addWidget(folderSummaryLabel_);

    auto* fSplit = new QSplitter(Qt::Horizontal, folderPage);
    matchedFilesList_ = new QListWidget(fSplit);
    folderSchemaTable_ = new QTableWidget(0, 2, fSplit);
    folderSchemaTable_->setHorizontalHeaderLabels(
        {QStringLiteral("合并后列名"), QStringLiteral("推断类型")});
    folderSchemaTable_->horizontalHeader()->setStretchLastSection(true);
    folderSchemaTable_->verticalHeader()->setVisible(false);
    folderSchemaTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fSplit->addWidget(matchedFilesList_);
    fSplit->addWidget(folderSchemaTable_);
    fSplit->setStretchFactor(0, 3);
    fSplit->setStretchFactor(1, 2);
    fLay->addWidget(fSplit, 1);

    modeTabs_->addTab(folderPage, QStringLiteral("文件夹批量合并"));
    mainLay->addWidget(modeTabs_, 1);

    // =========================================================================
    // 底部目标配置与导入进度区
    // =========================================================================
    auto* targetGroup = new QGroupBox(QStringLiteral("入库模式与目标名称"), this);
    auto* tgLay = new QVBoxLayout(targetGroup);
    tgLay->setSpacing(6);

    auto* modeRow = new QHBoxLayout();
    managedRadio_ = new QRadioButton(
        QStringLiteral("托管入库（写入 .aurrydb 单文件，完全离线便携，原文件永不修改）"),
        targetGroup);
    externalRadio_ = new QRadioButton(
        QStringLiteral("外部零拷贝链接视图（秒开大文件，不复制原数据）"), targetGroup);
    managedRadio_->setChecked(true);
    modeRow->addWidget(managedRadio_);
    modeRow->addWidget(externalRadio_);
    modeRow->addStretch(1);
    tgLay->addLayout(modeRow);

    auto* nameRow = new QHBoxLayout();
    targetNameEdit_ = new QLineEdit(targetGroup);
    targetNameEdit_->setPlaceholderText(QStringLiteral("目标表或视图名称（支持中文、字母、数字）"));
    replaceExistingCheck_ = new QCheckBox(QStringLiteral("若已存在同名表/视图则替换"), targetGroup);
    replaceExistingCheck_->setChecked(true);
    nameRow->addWidget(new QLabel(QStringLiteral("目标名称:"), targetGroup));
    nameRow->addWidget(targetNameEdit_, 1);
    nameRow->addWidget(replaceExistingCheck_);
    tgLay->addLayout(nameRow);
    mainLay->addWidget(targetGroup);

    progressBar_ = new QProgressBar(this);
    progressBar_->setRange(0, 100);
    progressBar_->setVisible(false);
    mainLay->addWidget(progressBar_);

    auto* footer = new QHBoxLayout();
    statusLabel_ = new QLabel(QStringLiteral("提示：所有源文件均以只读方式解析，绝不修改原始文件。"), this);
    cancelBtn_ = new QPushButton(QStringLiteral("取消"), this);
    studio::applyButtonVariant(cancelBtn_, "ghost");
    importBtn_ = new QPushButton(QStringLiteral("开始导入"), this);
    studio::applyButtonVariant(importBtn_, "primary");
    footer->addWidget(statusLabel_, 1);
    footer->addWidget(cancelBtn_);
    footer->addWidget(importBtn_);
    mainLay->addLayout(footer);

    connect(browseFileBtn_, &QPushButton::clicked, this, &ImportWizard::browseSingleFile);
    connect(refreshPreviewBtn_, &QPushButton::clicked, this, &ImportWizard::runSingleFilePreview);
    connect(encodingCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(delimiterCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(skipRowsSpin_, &QSpinBox::valueChanged, this, [this](int) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(hasHeaderCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(protectLongIdCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(subObjectCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !filePathEdit_->text().trimmed().isEmpty()) runSingleFilePreview();
    });

    connect(browseFolderBtn_, &QPushButton::clicked, this, &ImportWizard::browseFolder);
    connect(scanFolderBtn_, &QPushButton::clicked, this, &ImportWizard::runFolderPreview);
    connect(modeTabs_, &QTabWidget::currentChanged, this, [this](int idx) {
        if (idx == 1) {
            updateStorageModeAvailability(false);
        } else {
            updateStorageModeAvailability(lastPreview_.supports_external_view);
        }
    });

    connect(importBtn_, &QPushButton::clicked, this, &ImportWizard::startImport);
    connect(cancelBtn_, &QPushButton::clicked, this, [this]() {
        if (running_.load()) {
            cancelRequested_.store(true);
            statusLabel_->setText(QStringLiteral("正在取消导入…"));
        } else {
            reject();
        }
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { applyTheme(); });

    applyTheme();
}

ImportWizard::~ImportWizard() {
    cancelRequested_.store(true);
    finishWorker();
}

void ImportWizard::finishWorker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ImportWizard::setInitialPath(const QString& path) {
    QFileInfo fi(path);
    if (fi.isDir()) {
        modeTabs_->setCurrentIndex(1);
        folderPathEdit_->setText(path);
        targetNameEdit_->setText(studio::toQ(sanitize_table_name(studio::toStd(fi.fileName()))));
        runFolderPreview();
    } else {
        modeTabs_->setCurrentIndex(0);
        filePathEdit_->setText(path);
        targetNameEdit_->setText(
            studio::toQ(sanitize_table_name(studio::toStd(fi.completeBaseName()))));
        runSingleFilePreview();
    }
}

void ImportWizard::setTargetName(const QString& name) {
    targetNameEdit_->setText(name);
}

void ImportWizard::setImportMode(ImportMode mode) {
    if (mode == ImportMode::ExternalView && externalRadio_->isEnabled()) {
        externalRadio_->setChecked(true);
    } else {
        managedRadio_->setChecked(true);
    }
}

void ImportWizard::triggerPreview() {
    if (modeTabs_->currentIndex() == 0) {
        runSingleFilePreview();
    } else {
        runFolderPreview();
    }
}

int ImportWizard::previewRowCount() const {
    return previewTable_->rowCount();
}

int ImportWizard::schemaRowCount() const {
    return schemaTable_->rowCount();
}

void ImportWizard::browseSingleFile() {
    QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要导入的数据文件"), QDir::homePath(),
        QStringLiteral(
            "所有支持的数据文件 (*.csv *.tsv *.txt *.xlsx *.parquet *.json *.ndjson *.jsonl *.sqlite *.db *.duckdb *.aurrydb);;"
            "表格文本 (*.csv *.tsv *.txt);;Excel 工作簿 (*.xlsx);;Parquet (*.parquet);;"
            "JSON (*.json *.ndjson *.jsonl);;数据库 (*.sqlite *.db *.duckdb *.aurrydb);;所有文件 (*)"));
    if (!path.isEmpty()) {
        setInitialPath(path);
    }
}

void ImportWizard::browseFolder() {
    QString dir = QFileDialog::getExistingDirectory(
        this, QStringLiteral("选择要批量合并的文件夹"), QDir::homePath());
    if (!dir.isEmpty()) {
        setInitialPath(dir);
    }
}

void ImportWizard::runSingleFilePreview() {
    if (!ingest_) return;
    const QString path = filePathEdit_->text().trimmed();
    if (path.isEmpty()) return;

    CsvImportOptions csvOpt;
    csvOpt.encoding = static_cast<FileEncoding>(encodingCombo_->currentData().toInt());
    QString delimStr = delimiterCombo_->currentData().toString();
    csvOpt.delimiter = delimStr.isEmpty() ? '\0' : delimStr[0].toLatin1();
    csvOpt.has_header = hasHeaderCheck_->isChecked();
    csvOpt.skip_rows = skipRowsSpin_->value();
    csvOpt.protect_long_ids = protectLongIdCheck_->isChecked();

    XlsxImportOptions xlsxOpt;
    xlsxOpt.has_header = hasHeaderCheck_->isChecked();
    xlsxOpt.skip_rows = std::max(0, skipRowsSpin_->value());
    xlsxOpt.protect_long_ids = protectLongIdCheck_->isChecked();
    if (subObjectCombo_->isVisible() && subObjectCombo_->count() > 0) {
        xlsxOpt.sheet_name = studio::toStd(subObjectCombo_->currentText());
    }

    auto res = ingest_->preview_file(studio::toStd(path), csvOpt, xlsxOpt, 100);
    if (!res.has_value()) {
        statusLabel_->setText(
            QStringLiteral("预览失败: %1").arg(studio::toQ(res.error().full_message())));
        return;
    }
    lastPreview_ = res.value();
    populateSinglePreview(lastPreview_);
}

void ImportWizard::populateSinglePreview(const ImportPreview& preview) {
    updatingUi_ = true;
    const QString fmtLbl = studio::sourceFormatLabelZh(preview.detected_format);
    const QString encLbl = studio::toQ(encoding_label_zh(preview.detected_encoding));
    QString badgeText = fmtLbl;
    if (preview.detected_format == SourceFormat::Csv) {
        badgeText += QStringLiteral(" · 自动识别编码: %1").arg(encLbl);
        if (preview.suggested_skip_rows > 0) {
            badgeText += QStringLiteral(" · 建议跳过 %1 行").arg(preview.suggested_skip_rows);
        }
    }
    detectedBadge_->setText(badgeText);

    // 工作表 / 子表下拉框
    const QString prevSub = subObjectCombo_->currentText();
    subObjectCombo_->clear();
    if (!preview.xlsx_sheets.empty()) {
        subObjectLabel_->setText(QStringLiteral("Excel 工作表:"));
        for (const auto& s : preview.xlsx_sheets) {
            subObjectCombo_->addItem(studio::toQ(s.name));
        }
        int idx = subObjectCombo_->findText(prevSub);
        if (idx >= 0) subObjectCombo_->setCurrentIndex(idx);
        subObjectLabel_->setVisible(true);
        subObjectCombo_->setVisible(true);
    } else if (!preview.sub_tables.empty()) {
        subObjectLabel_->setText(QStringLiteral("数据库内部表:"));
        for (const auto& t : preview.sub_tables) {
            subObjectCombo_->addItem(studio::toQ(t));
        }
        int idx = subObjectCombo_->findText(prevSub);
        if (idx >= 0) subObjectCombo_->setCurrentIndex(idx);
        subObjectLabel_->setVisible(true);
        subObjectCombo_->setVisible(true);
    } else {
        subObjectLabel_->setVisible(false);
        subObjectCombo_->setVisible(false);
    }

    // 填充前 100 行预览网格
    const int cols = static_cast<int>(preview.columns.size());
    const int rows = static_cast<int>(preview.sample_rows.size());
    previewTable_->clear();
    previewTable_->setColumnCount(cols);
    previewTable_->setRowCount(rows);

    QStringList hdrs;
    hdrs.reserve(cols);
    for (const auto& c : preview.columns) {
        hdrs << QStringLiteral("%1\n(%2)").arg(studio::toQ(c.name), studio::toQ(c.duckdb_type));
    }
    previewTable_->setHorizontalHeaderLabels(hdrs);

    const auto& p = ThemeManager::instance().palette();
    for (int r = 0; r < rows; ++r) {
        const auto& rowData = preview.sample_rows[static_cast<size_t>(r)];
        for (int c = 0; c < cols && static_cast<size_t>(c) < rowData.size(); ++c) {
            const auto& cell = rowData[static_cast<size_t>(c)];
            auto* it = new QTableWidgetItem(cell.is_null ? QStringLiteral("NULL")
                                                         : studio::toQ(cell.text));
            if (cell.is_null) {
                it->setForeground(p.text_muted);
            }
            previewTable_->setItem(r, c, it);
        }
    }
    previewTable_->resizeColumnsToContents();
    for (int c = 0; c < cols; ++c) {
        if (previewTable_->columnWidth(c) > 220) previewTable_->setColumnWidth(c, 220);
    }

    // 填充列类型与长编码保护覆写表
    QSet<QString> protectedSet;
    for (const auto& col : preview.protected_id_columns) {
        protectedSet.insert(studio::toQ(col));
    }
    schemaTable_->setRowCount(0);
    for (const auto& col : preview.columns) {
        int r = schemaTable_->rowCount();
        schemaTable_->insertRow(r);
        const QString colQ = studio::toQ(col.name);
        const bool isProt = protectedSet.contains(colQ) || col.is_code_like;

        schemaTable_->setItem(r, 0, new QTableWidgetItem(colQ));
        schemaTable_->setItem(r, 1, new QTableWidgetItem(studio::toQ(col.duckdb_type)));
        auto* protIt = new QTableWidgetItem(
            isProt ? QStringLiteral("✓ 已自动保护（长编码/前导零）") : QStringLiteral("常规列"));
        if (isProt) protIt->setForeground(p.semantic_added);
        schemaTable_->setItem(r, 2, protIt);

        auto* chk = new QCheckBox(QStringLiteral("锁定 VARCHAR"), schemaTable_);
        chk->setChecked(isProt);
        schemaTable_->setCellWidget(r, 3, chk);
    }

    updateStorageModeAvailability(preview.supports_external_view);
    statusLabel_->setText(
        QStringLiteral("预览就绪：%1 列，展示前 %2 行；自动长编码保护 %3 列。")
            .arg(cols)
            .arg(rows)
            .arg(preview.protected_id_columns.size()));
    updatingUi_ = false;
}

void ImportWizard::runFolderPreview() {
    if (!ingest_) return;
    const QString dir = folderPathEdit_->text().trimmed();
    if (dir.isEmpty()) return;

    FolderImportOptions opts;
    opts.glob_pattern = studio::toStd(globCombo_->currentText().trimmed());
    if (opts.glob_pattern.empty()) opts.glob_pattern = "*.csv";
    opts.recursive = recursiveCheck_->isChecked();
    opts.add_source_file_column = addSourceColCheck_->isChecked();
    opts.union_by_name = unionByNameCheck_->isChecked();

    auto res = ingest_->preview_folder(studio::toStd(dir), opts);
    if (!res.has_value()) {
        folderSummaryLabel_->setText(
            QStringLiteral("扫描失败: %1").arg(studio::toQ(res.error().full_message())));
        return;
    }
    populateFolderPreview(res.value());
}

void ImportWizard::populateFolderPreview(const FolderPreview& preview) {
    matchedFilesList_->clear();
    for (const auto& f : preview.matched_files) {
        matchedFilesList_->addItem(studio::toQ(f));
    }
    folderSchemaTable_->setRowCount(0);
    for (const auto& c : preview.unified_columns) {
        int r = folderSchemaTable_->rowCount();
        folderSchemaTable_->insertRow(r);
        folderSchemaTable_->setItem(r, 0, new QTableWidgetItem(studio::toQ(c.name)));
        folderSchemaTable_->setItem(r, 1, new QTableWidgetItem(studio::toQ(c.duckdb_type)));
    }
    folderSummaryLabel_->setText(
        QStringLiteral("已匹配 %1 个文件（格式：%2，统一列数：%3）")
            .arg(preview.matched_files.size())
            .arg(studio::sourceFormatLabelZh(preview.detected_format))
            .arg(preview.unified_columns.size()));
    updateStorageModeAvailability(false);
}

void ImportWizard::updateStorageModeAvailability(bool supportsExternal) {
    externalRadio_->setEnabled(supportsExternal);
    if (!supportsExternal) {
        managedRadio_->setChecked(true);
        externalRadio_->setToolTip(
            QStringLiteral("当前格式/编码需经离线转码或流式解析，自动采用托管入库模式"));
    } else {
        externalRadio_->setToolTip(
            QStringLiteral("直接创建外部零拷贝只读视图，毫秒级打开超大文件"));
    }
}

ImportRequest ImportWizard::buildRequest() const {
    ImportRequest req;
    const bool isFolder = (modeTabs_->currentIndex() == 1);
    req.target_name = sanitize_table_name(studio::toStd(targetNameEdit_->text().trimmed()));
    req.mode = externalRadio_->isChecked() && externalRadio_->isEnabled()
                   ? ImportMode::ExternalView
                   : ImportMode::ManagedTable;
    req.replace_if_exists = replaceExistingCheck_->isChecked();

    if (isFolder) {
        req.path = studio::toStd(folderPathEdit_->text().trimmed());
        req.format = SourceFormat::FolderBatch;
        req.folder.glob_pattern = studio::toStd(globCombo_->currentText().trimmed());
        if (req.folder.glob_pattern.empty()) req.folder.glob_pattern = "*.csv";
        req.folder.recursive = recursiveCheck_->isChecked();
        req.folder.add_source_file_column = addSourceColCheck_->isChecked();
        req.folder.union_by_name = unionByNameCheck_->isChecked();
    } else {
        req.path = studio::toStd(filePathEdit_->text().trimmed());
        req.format = SourceFormat::Auto;
        req.csv.encoding = static_cast<FileEncoding>(encodingCombo_->currentData().toInt());
        QString delimStr = delimiterCombo_->currentData().toString();
        req.csv.delimiter = delimStr.isEmpty() ? '\0' : delimStr[0].toLatin1();
        req.csv.has_header = hasHeaderCheck_->isChecked();
        req.csv.skip_rows = skipRowsSpin_->value();
        req.csv.protect_long_ids = protectLongIdCheck_->isChecked();

        req.xlsx.has_header = hasHeaderCheck_->isChecked();
        req.xlsx.skip_rows = std::max(0, skipRowsSpin_->value());
        req.xlsx.protect_long_ids = protectLongIdCheck_->isChecked();
        if (subObjectCombo_->isVisible() && subObjectCombo_->count() > 0) {
            const std::string sub = studio::toStd(subObjectCombo_->currentText());
            req.xlsx.sheet_name = sub;
            req.sub_table_name = sub;
        }

        // 收集用户勾选的强制文本保护列
        for (int r = 0; r < schemaTable_->rowCount(); ++r) {
            auto* nameIt = schemaTable_->item(r, 0);
            auto* chk = qobject_cast<QCheckBox*>(schemaTable_->cellWidget(r, 3));
            if (nameIt && chk && chk->isChecked()) {
                const std::string colName = studio::toStd(nameIt->text());
                req.csv.force_varchar_columns.push_back(colName);
                req.xlsx.force_varchar_columns.push_back(colName);
            }
        }
    }
    return req;
}

void ImportWizard::startImport() {
    if (running_.load() || !ingest_) return;
    ImportRequest req = buildRequest();
    if (req.path.empty()) {
        statusLabel_->setText(QStringLiteral("请先选择要导入的文件或文件夹。"));
        return;
    }

    finishWorker();
    cancelRequested_.store(false);
    running_.store(true);
    importBtn_->setEnabled(false);
    modeTabs_->setEnabled(false);
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 0);
    statusLabel_->setText(QStringLiteral("正在导入数据…"));

    worker_ = std::thread([this, req = std::move(req)]() {
        auto res = ingest_->import_data(req, [this](double prog, std::string_view msg) -> bool {
            QString qMsg = studio::toQ(msg);
            QMetaObject::invokeMethod(
                this,
                [this, prog, qMsg]() {
                    if (prog >= 0.0) {
                        progressBar_->setRange(0, 100);
                        progressBar_->setValue(static_cast<int>(prog * 100.0));
                    }
                    if (!qMsg.isEmpty()) statusLabel_->setText(qMsg);
                },
                Qt::QueuedConnection);
            return !cancelRequested_.load();
        });

        QMetaObject::invokeMethod(
            this,
            [this, res = std::move(res)]() mutable {
                running_.store(false);
                importBtn_->setEnabled(true);
                modeTabs_->setEnabled(true);
                progressBar_->setRange(0, 100);
                if (res.has_value()) {
                    lastResult_ = res.value();
                    progressBar_->setValue(100);
                    statusLabel_->setText(
                        QStringLiteral("导入成功：%1（%2 行 · %3 列 · 耗时 %4 ms）")
                            .arg(studio::toQ(res->relation_name))
                            .arg(studio::formatGroupedInt(res->row_count))
                            .arg(res->column_count)
                            .arg(res->elapsed_ms, 0, 'f', 1));
                    emit importSucceeded(res.value());
                    accept();
                } else {
                    progressBar_->setVisible(false);
                    statusLabel_->setText(
                        QStringLiteral("导入失败：%1").arg(studio::toQ(res.error().full_message())));
                }
            },
            Qt::QueuedConnection);
    });
}

void ImportWizard::applyTheme() {
    const auto& p = ThemeManager::instance().palette();
    detectedBadge_->setStyleSheet(
        QStringLiteral("background:%1; color:%2; border-radius:4px; padding:3px 8px; font-weight:600; font-size:12px;")
            .arg(p.accent_subtle.name(), p.accent.name()));
    statusLabel_->setStyleSheet(QStringLiteral("color:%1; font-size:12px;").arg(p.text_secondary.name()));
}

} // namespace aurry::ui
