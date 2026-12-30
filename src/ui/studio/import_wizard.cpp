#include "ui/studio/import_wizard.hpp"

#include "core/sql_utils.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMetaObject>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <numeric>
#include <vector>

namespace aurry::ui {

namespace {

bool isTempLikePath(const QString& rawPath) {
    const QString clean = QDir::cleanPath(rawPath);
    const QString lower = clean.toLower();
    const QString sysTmp = QDir::cleanPath(QDir::tempPath()).toLower();
    if (!sysTmp.isEmpty() && lower.startsWith(sysTmp)) return true;
    return lower.startsWith(QStringLiteral("/tmp")) ||
           lower.startsWith(QStringLiteral("/private/tmp")) ||
           lower.contains(QStringLiteral("/var/folders/")) ||
           lower.contains(QStringLiteral("appdata/local/temp")) ||
           lower.contains(QStringLiteral("test_e2e")) ||
           lower.contains(QStringLiteral("ui_smoke"));
}

QString formatFriendlyFileSize(qint64 bytes) {
    if (bytes < 0) return {};
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(static_cast<double>(bytes) / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
}

bool isNumericCategory(LogicalCategory cat) noexcept {
    return cat == LogicalCategory::Integer || cat == LogicalCategory::Decimal ||
           cat == LogicalCategory::Float;
}

QString delimiterLabelZh(char delim) {
    switch (delim) {
        case '\t': return QStringLiteral("Tab 分隔");
        case ',': return QStringLiteral("逗号分隔");
        case ';': return QStringLiteral("分号分隔");
        case '|': return QStringLiteral("竖线分隔");
        default: return QStringLiteral("自动分隔");
    }
}

bool looksLikeTabularText(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return false;
    return trimmed.contains(QLatin1Char('\n')) || trimmed.contains(QLatin1Char('\t')) ||
           trimmed.contains(QLatin1Char(','));
}

void stylePreviewTable(QTableWidget* table, const QString& objectName) {
    table->setObjectName(objectName);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(false);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideRight);
    table->verticalHeader()->setDefaultSectionSize(28);
    table->verticalHeader()->setFixedWidth(34);
    table->verticalHeader()->setDefaultAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->verticalHeader()->setFont(ThemeManager::instance().monoFont(11.5, false));
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeader()->setFixedHeight(42);
    table->horizontalHeader()->setHighlightSections(false);
    table->verticalHeader()->setHighlightSections(false);
    table->setFont(ThemeManager::instance().monoFont(12.0, false));
}

} // namespace

ImportWizard::ImportWizard(IIngestService* ingest, IQueryEngine* engine, QWidget* parent)
    : AurryDialogSheet(parent, /*dismissOnOutsideClick=*/false), ingest_(ingest), engine_(engine) {
    setWindowTitle(QStringLiteral("导入本地数据"));
    setObjectName(QStringLiteral("aurryImportWizard"));
    setModal(true);

    // 自适应尺寸：minW = 760 (+28 shadow gutter = 788)，默认 min(996, availW - 32) x min(640, availH - 32)
    setMinimumWidth(788);
    applyAdaptiveSheetSize(604);

    auto* outerLay = new QVBoxLayout(this);
    outerLay->setContentsMargins(14, 14, 14, 14);
    outerLay->setSpacing(0);

    // 52px typography-first AurrySheetHeader + 3-segment AurrySegmentedControl
    sheetHeader_ = new AurrySheetHeader(
        IconId::LocalImport,
        QStringLiteral("导入本地数据"),
        QStringLiteral("支持 CSV、Excel、Parquet、JSON、SQLite、DuckDB 与剪贴板建表"),
        this);

    modeSeg_ = new AurrySegmentedControl(sheetHeader_);
    modeSeg_->setCompact(true);
    modeSeg_->setSegments({
        {QStringLiteral("单文件"), std::nullopt, QStringLiteral("离线导入单个本地数据文件")},
        {QStringLiteral("文件夹合并"), std::nullopt, QStringLiteral("按通配符批量合并同类数据文件")},
        {QStringLiteral("剪贴板粘贴"), std::nullopt, QStringLiteral("直接粘贴表格文本生成托管数据表")},
    });
    sheetHeader_->setTrailingWidget(modeSeg_);
    outerLay->addWidget(sheetHeader_);

    // 主体内容区（3 层清透结构：合并源信息条 → 宽幅预览网格 → 精简入库目标区）
    auto* body = new QWidget(this);
    body->setObjectName(QStringLiteral("importBody"));
    auto* bodyLay = new QVBoxLayout(body);
    bodyLay->setContentsMargins(18, 12, 18, 10);
    bodyLay->setSpacing(8);

    modeStack_ = new QStackedWidget(body);

    auto makeMutedLbl = [](const QString& t, QWidget* pw) {
        auto* l = new QLabel(t, pw);
        l->setProperty("secondary", true);
        l->setFont(ThemeManager::instance().captionFont(12, true));
        return l;
    };

    // =========================================================================
    // Tab 0: 单文件导入（合并 44px 源信息+保护胶囊栏，释放 +92px 预览视野，零绿彩条！）
    // =========================================================================
    auto* singlePage = new QWidget(modeStack_);
    auto* sLay = new QVBoxLayout(singlePage);
    sLay->setContentsMargins(0, 0, 0, 0);
    sLay->setSpacing(8);

    // 44px 净化合并文件身份栏（文件名 + 元数据 + 浮动 🛡 长编码保护胶囊 + 更换/刷新）
    fileIdentityBar_ = new QFrame(singlePage);
    fileIdentityBar_->setObjectName(QStringLiteral("importIdentityBar"));
    fileIdentityBar_->setFixedHeight(44);
    auto* fiLay = new QHBoxLayout(fileIdentityBar_);
    fiLay->setContentsMargins(12, 0, 8, 0);
    fiLay->setSpacing(8);

    fileIdIcon_ = new QLabel(fileIdentityBar_);
    fileIdIcon_->setFixedSize(16, 16);
    fileIdIcon_->setAlignment(Qt::AlignCenter);

    auto* nameCol = new QVBoxLayout();
    nameCol->setContentsMargins(0, 0, 0, 0);
    nameCol->setSpacing(1);

    fileNameLabel_ = new QLabel(QStringLiteral("尚未选择数据文件"), fileIdentityBar_);
    fileNameLabel_->setFont(ThemeManager::instance().uiFont(13, QFont::DemiBold));

    fileMetaLabel_ = new QLabel(QStringLiteral("点击右侧按钮选择本地文件"), fileIdentityBar_);
    fileMetaLabel_->setFont(ThemeManager::instance().captionFont(12));

    nameCol->addStretch(1);
    nameCol->addWidget(fileNameLabel_);
    nameCol->addWidget(fileMetaLabel_);
    nameCol->addStretch(1);

    schemaPillBtn_ = new QPushButton(QStringLiteral("列类型 ▾"), fileIdentityBar_);
    schemaPillBtn_->setObjectName(QStringLiteral("importSchemaPillBtn"));
    schemaPillBtn_->setFixedHeight(26);
    schemaPillBtn_->setIconSize(QSize(13, 13));
    schemaPillBtn_->setCursor(Qt::PointingHandCursor);
    schemaPillBtn_->setToolTip(QStringLiteral("展开或收起列类型与长编码 VARCHAR 保护覆写表"));

    browseFileBtn_ = new QPushButton(QStringLiteral("更换"), fileIdentityBar_);
    studio::applyButtonVariant(browseFileBtn_, "ghost");
    browseFileBtn_->setFixedHeight(26);
    browseFileBtn_->setToolTip(QStringLiteral("更换要导入的本地文件"));

    refreshPreviewBtn_ = new QPushButton(fileIdentityBar_);
    refreshPreviewBtn_->setObjectName(QStringLiteral("iconOnlyBtn"));
    refreshPreviewBtn_->setFixedSize(26, 26);
    refreshPreviewBtn_->setIconSize(QSize(13, 13));
    refreshPreviewBtn_->setToolTip(QStringLiteral("刷新数据预览"));

    fiLay->addWidget(fileIdIcon_);
    fiLay->addLayout(nameCol, 1);
    fiLay->addWidget(schemaPillBtn_);
    fiLay->addWidget(browseFileBtn_);
    fiLay->addWidget(refreshPreviewBtn_);
    sLay->addWidget(fileIdentityBar_);

    // 上下文格式解析条（Cut #4：XLSX 隐藏编码/分隔符；JSON/Parquet/SQLite/DuckDB 隐藏整条！）
    formatStrip_ = new QWidget(singlePage);
    formatStrip_->setFixedHeight(30);
    auto* optRow = new QHBoxLayout(formatStrip_);
    optRow->setContentsMargins(0, 0, 0, 0);
    optRow->setSpacing(8);

    encodingLabel_ = makeMutedLbl(QStringLiteral("编码"), formatStrip_);
    encodingCombo_ = new QComboBox(formatStrip_);
    encodingCombo_->setFixedHeight(28);
    encodingCombo_->addItem(QStringLiteral("自动检测"), static_cast<int>(FileEncoding::Auto));
    encodingCombo_->addItem(QStringLiteral("UTF-8"), static_cast<int>(FileEncoding::Utf8));
    encodingCombo_->addItem(QStringLiteral("UTF-8 (BOM)"), static_cast<int>(FileEncoding::Utf8Bom));
    encodingCombo_->addItem(QStringLiteral("GB18030"), static_cast<int>(FileEncoding::Gb18030));
    encodingCombo_->addItem(QStringLiteral("GBK"), static_cast<int>(FileEncoding::Gbk));
    encodingCombo_->addItem(QStringLiteral("UTF-16 LE"), static_cast<int>(FileEncoding::Utf16Le));
    encodingCombo_->addItem(QStringLiteral("UTF-16 BE"), static_cast<int>(FileEncoding::Utf16Be));

    delimiterLabel_ = makeMutedLbl(QStringLiteral("分隔符"), formatStrip_);
    delimiterCombo_ = new QComboBox(formatStrip_);
    delimiterCombo_->setFixedHeight(28);
    delimiterCombo_->addItem(QStringLiteral("自动嗅探"), QString());
    delimiterCombo_->addItem(QStringLiteral("逗号 (,)"), QStringLiteral(","));
    delimiterCombo_->addItem(QStringLiteral("制表符 (Tab)"), QStringLiteral("\t"));
    delimiterCombo_->addItem(QStringLiteral("分号 (;)"), QStringLiteral(";"));
    delimiterCombo_->addItem(QStringLiteral("竖线 (|)"), QStringLiteral("|"));

    skipRowsLabel_ = makeMutedLbl(QStringLiteral("跳过行"), formatStrip_);
    skipRowsSpin_ = new QSpinBox(formatStrip_);
    skipRowsSpin_->setRange(-1, 200);
    skipRowsSpin_->setSpecialValueText(QStringLiteral("自动"));
    skipRowsSpin_->setValue(-1);
    skipRowsSpin_->setFixedSize(72, 28);

    hasHeaderCheck_ = new QCheckBox(QStringLiteral("首行为列名"), formatStrip_);
    hasHeaderCheck_->setChecked(true);
    protectLongIdCheck_ = new QCheckBox(QStringLiteral("自动保护长编码"), formatStrip_);
    protectLongIdCheck_->setChecked(true);

    optRow->addWidget(encodingLabel_);
    optRow->addWidget(encodingCombo_);
    optRow->addWidget(delimiterLabel_);
    optRow->addWidget(delimiterCombo_);
    optRow->addWidget(skipRowsLabel_);
    optRow->addWidget(skipRowsSpin_);
    optRow->addSpacing(4);
    optRow->addWidget(hasHeaderCheck_);
    optRow->addWidget(protectLongIdCheck_);
    optRow->addStretch(1);
    sLay->addWidget(formatStrip_);

    // 工作表 / 子表选择行（Add #1：多 Sheet / 多表时内联展示 单表 | 合并全部 | 分别导入 + 仅选部分…）
    subObjectRow_ = new QWidget(singlePage);
    subObjectRow_->setVisible(false);
    auto* subLay = new QHBoxLayout(subObjectRow_);
    subLay->setContentsMargins(0, 0, 0, 0);
    subLay->setSpacing(8);

    subObjectLabel_ = makeMutedLbl(QStringLiteral("工作表 / 子表"), subObjectRow_);
    subObjectCombo_ = new QComboBox(subObjectRow_);
    subObjectCombo_->setMinimumWidth(200);
    subObjectCombo_->setFixedHeight(28);

    multiSheetSeg_ = new AurrySegmentedControl(subObjectRow_);
    multiSheetSeg_->setCompact(true);
    multiSheetSeg_->setVisible(false);

    subObjectSelectMenu_ = new QMenu(subObjectRow_);
    subObjectSelectBtn_ = new QPushButton(QStringLiteral("仅选部分…"), subObjectRow_);
    studio::applyButtonVariant(subObjectSelectBtn_, "outline");
    subObjectSelectBtn_->setFixedHeight(26);
    subObjectSelectBtn_->setMenu(subObjectSelectMenu_);
    subObjectSelectBtn_->setVisible(false);

    addSourceSheetCheck_ = new QCheckBox(QStringLiteral("注入 _source_sheet 列"), subObjectRow_);
    addSourceSheetCheck_->setChecked(true);
    addSourceSheetCheck_->setVisible(false);

    subLay->addWidget(subObjectLabel_);
    subLay->addWidget(subObjectCombo_);
    subLay->addWidget(multiSheetSeg_);
    subLay->addWidget(subObjectSelectBtn_);
    subLay->addWidget(addSourceSheetCheck_);
    subLay->addStretch(1);
    sLay->addWidget(subObjectRow_);

    // 自适应实时数据预览网格（下方按需展开列类型覆写表，不再另占 36px 绿边手风琴条）
    previewTable_ = new QTableWidget(0, 0, singlePage);
    stylePreviewTable(previewTable_, QStringLiteral("importPreviewTable"));
    sLay->addWidget(previewTable_, 1);

    schemaTable_ = new QTableWidget(0, 4, singlePage);
    schemaTable_->setHorizontalHeaderLabels(
        {QStringLiteral("列名"), QStringLiteral("推断类型"), QStringLiteral("长编码保护"),
         QStringLiteral("强制文本 (VARCHAR)")});
    schemaTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    schemaTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    schemaTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    schemaTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    schemaTable_->verticalHeader()->setVisible(false);
    schemaTable_->verticalHeader()->setDefaultSectionSize(28);
    schemaTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    schemaTable_->setAlternatingRowColors(false);
    schemaTable_->setFixedHeight(144);
    schemaTable_->setVisible(false);
    sLay->addWidget(schemaTable_);

    modeStack_->addWidget(singlePage);

    // =========================================================================
    // Tab 1: 文件夹批量合并
    // =========================================================================
    auto* folderPage = new QWidget(modeStack_);
    auto* fLay = new QVBoxLayout(folderPage);
    fLay->setContentsMargins(0, 0, 0, 0);
    fLay->setSpacing(10);

    folderIdentityBar_ = new QFrame(folderPage);
    folderIdentityBar_->setObjectName(QStringLiteral("importFolderIdentityBar"));
    folderIdentityBar_->setFixedHeight(44);
    auto* fdLay = new QHBoxLayout(folderIdentityBar_);
    fdLay->setContentsMargins(14, 0, 10, 0);
    fdLay->setSpacing(10);

    folderIdIcon_ = new QLabel(folderIdentityBar_);
    folderIdIcon_->setFixedSize(18, 18);
    folderIdIcon_->setAlignment(Qt::AlignCenter);

    auto* fNameCol = new QVBoxLayout();
    fNameCol->setContentsMargins(0, 0, 0, 0);
    fNameCol->setSpacing(2);
    folderNameLabel_ = new QLabel(QStringLiteral("尚未选择文件夹"), folderIdentityBar_);
    folderNameLabel_->setFont(ThemeManager::instance().uiFont(14, QFont::DemiBold));
    folderParentLabel_ = new QLabel(QStringLiteral("选择包含同类数据文件的本地文件夹"), folderIdentityBar_);
    folderParentLabel_->setFont(ThemeManager::instance().captionFont(12));
    fNameCol->addStretch(1);
    fNameCol->addWidget(folderNameLabel_);
    fNameCol->addWidget(folderParentLabel_);
    fNameCol->addStretch(1);

    browseFolderBtn_ = new QPushButton(QStringLiteral("选择文件夹…"), folderIdentityBar_);
    studio::applyButtonVariant(browseFolderBtn_, "outline");
    browseFolderBtn_->setFixedHeight(28);
    scanFolderBtn_ = new QPushButton(QStringLiteral("扫描预览"), folderIdentityBar_);
    studio::applyButtonVariant(scanFolderBtn_, "outline");
    scanFolderBtn_->setFixedHeight(28);

    fdLay->addWidget(folderIdIcon_);
    fdLay->addLayout(fNameCol, 1);
    fdLay->addWidget(browseFolderBtn_);
    fdLay->addWidget(scanFolderBtn_);
    fLay->addWidget(folderIdentityBar_);

    auto* fOptRow = new QHBoxLayout();
    fOptRow->setSpacing(10);
    globCombo_ = new QComboBox(folderPage);
    globCombo_->setEditable(true);
    globCombo_->setFixedHeight(28);
    globCombo_->addItems({QStringLiteral("*.csv"), QStringLiteral("*.parquet"),
                          QStringLiteral("*.json"), QStringLiteral("*.xlsx"),
                          QStringLiteral("*.tsv")});
    recursiveCheck_ = new QCheckBox(QStringLiteral("递归子目录"), folderPage);
    addSourceColCheck_ = new QCheckBox(QStringLiteral("注入 _source_file 来源列"), folderPage);
    addSourceColCheck_->setChecked(true);
    unionByNameCheck_ = new QCheckBox(QStringLiteral("按列名对齐合并"), folderPage);
    unionByNameCheck_->setChecked(true);

    fOptRow->addWidget(makeMutedLbl(QStringLiteral("匹配模式"), folderPage));
    fOptRow->addWidget(globCombo_);
    fOptRow->addWidget(recursiveCheck_);
    fOptRow->addWidget(addSourceColCheck_);
    fOptRow->addWidget(unionByNameCheck_);
    fOptRow->addStretch(1);
    fLay->addLayout(fOptRow);

    folderSummaryLabel_ = new QLabel(QStringLiteral("请选择文件夹并点击「扫描预览」"), folderPage);
    folderSummaryLabel_->setProperty("secondary", true);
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

    modeStack_->addWidget(folderPage);

    // =========================================================================
    // Tab 2: 剪贴板粘贴建表（Add #2 — 零额外弹窗，完整长编码保护 + 实时预览）
    // =========================================================================
    auto* clipPage = new QWidget(modeStack_);
    auto* cLay = new QVBoxLayout(clipPage);
    cLay->setContentsMargins(0, 0, 0, 0);
    cLay->setSpacing(10);

    auto* clipBar = new QHBoxLayout();
    clipBar->setContentsMargins(0, 0, 0, 0);
    clipBar->setSpacing(10);

    pasteClipboardBtn_ = new QPushButton(QStringLiteral("从剪贴板粘贴"), clipPage);
    studio::applyButtonVariant(pasteClipboardBtn_, "outline");
    pasteClipboardBtn_->setFixedHeight(28);

    clipHeaderCheck_ = new QCheckBox(QStringLiteral("首行为列名"), clipPage);
    clipHeaderCheck_->setChecked(true);
    clipProtectLongIdCheck_ = new QCheckBox(QStringLiteral("自动保护长编码"), clipPage);
    clipProtectLongIdCheck_->setChecked(true);

    clipShieldIcon_ = new QLabel(clipPage);
    clipShieldIcon_->setFixedSize(15, 15);
    clipShieldIcon_->setAlignment(Qt::AlignCenter);

    clipStatusLabel_ = new QLabel(QStringLiteral("粘贴制表符 / 逗号分隔表格文本即可实时预览建表"), clipPage);
    clipStatusLabel_->setFont(ThemeManager::instance().captionFont(12));

    clipBar->addWidget(pasteClipboardBtn_);
    clipBar->addWidget(clipHeaderCheck_);
    clipBar->addWidget(clipProtectLongIdCheck_);
    clipBar->addSpacing(4);
    clipBar->addWidget(clipShieldIcon_);
    clipBar->addWidget(clipStatusLabel_, 1);
    cLay->addLayout(clipBar);

    auto* clipSplit = new QSplitter(Qt::Vertical, clipPage);
    clipTextEdit_ = new QPlainTextEdit(clipSplit);
    clipTextEdit_->setObjectName(QStringLiteral("importClipTextEdit"));
    clipTextEdit_->setFont(ThemeManager::instance().codeFont(12));
    clipTextEdit_->setPlaceholderText(
        QStringLiteral("从电子表格、网页或文本复制表格后直接粘贴至此（支持 Tab / 逗号 / 分号 / 竖线分隔，完整保留长编码前导零）…"));
    clipTextEdit_->setMinimumHeight(92);

    clipPreviewTable_ = new QTableWidget(0, 0, clipSplit);
    stylePreviewTable(clipPreviewTable_, QStringLiteral("importClipPreviewTable"));
    clipPreviewTable_->setMinimumHeight(140);

    clipSplit->addWidget(clipTextEdit_);
    clipSplit->addWidget(clipPreviewTable_);
    clipSplit->setStretchFactor(0, 2);
    clipSplit->setStretchFactor(1, 3);
    cLay->addWidget(clipSplit, 1);

    clipPreviewTimer_ = new QTimer(this);
    clipPreviewTimer_->setSingleShot(true);
    clipPreviewTimer_->setInterval(180);

    modeStack_->addWidget(clipPage);
    bodyLay->addWidget(modeStack_, 1);

    // =========================================================================
    // Zone 3: 入库方式（两张并排 68px 单色微边 AurryRadioCard）+ 目标名称
    // =========================================================================
    auto* cardsRow = new QHBoxLayout();
    cardsRow->setSpacing(10);
    managedCard_ = new AurryRadioCard(
        QStringLiteral("托管入库 (.aurrydb)"),
        QStringLiteral("写入单文件完全离线便携，原文件永不修改"),
        IconId::Database, body);
    managedCard_->setFixedHeight(68);

    externalCard_ = new AurryRadioCard(
        QStringLiteral("外部零拷贝视图"),
        QStringLiteral("秒开大文件，直接链接原路径不复制数据"),
        IconId::ExternalView, body);
    externalCard_->setFixedHeight(68);

    managedCard_->setChecked(true);
    cardsRow->addWidget(managedCard_, 1);
    cardsRow->addWidget(externalCard_, 1);
    bodyLay->addLayout(cardsRow);

    auto* nameRow = new QHBoxLayout();
    nameRow->setSpacing(10);
    targetNameEdit_ = new QLineEdit(body);
    targetNameEdit_->setFixedHeight(28);
    targetNameEdit_->setPlaceholderText(QStringLiteral("目标表或视图名称（支持中文、字母、数字）"));
    replaceExistingCheck_ = new QCheckBox(QStringLiteral("覆盖同名表 / 视图"), body);
    replaceExistingCheck_->setChecked(true);
    nameRow->addWidget(makeMutedLbl(QStringLiteral("目标名称"), body));
    nameRow->addWidget(targetNameEdit_, 1);
    nameRow->addWidget(replaceExistingCheck_);
    bodyLay->addLayout(nameRow);

    progressBar_ = new QProgressBar(body);
    progressBar_->setRange(0, 100);
    progressBar_->setFixedHeight(5);
    progressBar_->setTextVisible(false);
    progressBar_->setVisible(false);
    bodyLay->addWidget(progressBar_);

    outerLay->addWidget(body, 1);

    // 50px matte AurrySheetFooter
    sheetFooter_ = new AurrySheetFooter(QStringLiteral("开始导入"), QStringLiteral("取消"), this);
    sheetFooter_->setStatusText(QStringLiteral("所有源文件均以只读方式解析，绝不修改原始文件"));
    sheetFooter_->primaryButton()->setDefault(false);
    sheetFooter_->primaryButton()->setAutoDefault(false);
    sheetFooter_->cancelButton()->setAutoDefault(false);
    outerLay->addWidget(sheetFooter_);

    // ⌘↵ / Ctrl+Return 从任意子输入框（含剪贴板多行编辑器）立即触发导入
    auto* commitShortcut1 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    commitShortcut1->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut1, &QShortcut::activated, this, &ImportWizard::startImport);
    auto* commitShortcut2 = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
    commitShortcut2->setContext(Qt::WidgetWithChildrenShortcut);
    connect(commitShortcut2, &QShortcut::activated, this, &ImportWizard::startImport);

    // 信号连接
    auto onCancelOrClose = [this]() {
        if (running_.load()) {
            cancelRequested_.store(true);
            sheetFooter_->setStatusText(QStringLiteral("正在取消导入…"));
        } else {
            reject();
        }
    };
    connect(sheetHeader_, &AurrySheetHeader::closeRequested, this, onCancelOrClose);
    connect(sheetFooter_, &AurrySheetFooter::cancelRequested, this, onCancelOrClose);
    connect(sheetFooter_, &AurrySheetFooter::acceptRequested, this, &ImportWizard::startImport);

    connect(modeSeg_, &AurrySegmentedControl::currentIndexChanged, this, [this](int idx) {
        modeStack_->setCurrentIndex(idx);
        if (idx == 0) {
            updateStorageModeAvailability(lastPreview_.supports_external_view &&
                                          !(availableSubObjects_.size() > 1 &&
                                            multiSheetSeg_->currentIndex() > 0));
        } else if (idx == 1) {
            updateStorageModeAvailability(false);
        } else {
            updateStorageModeAvailability(false);
            if (targetNameEdit_->text().trimmed().isEmpty()) {
                targetNameEdit_->setText(QStringLiteral("clipboard_table_1"));
            }
            if (clipTextEdit_->toPlainText().trimmed().isEmpty()) {
                if (auto* cb = QApplication::clipboard()) {
                    const QString t = cb->text();
                    if (looksLikeTabularText(t)) {
                        clipTextEdit_->setPlainText(t);
                    }
                }
            }
            if (!clipTextEdit_->toPlainText().trimmed().isEmpty()) {
                runClipboardPreview();
            }
        }
    });

    connect(multiSheetSeg_, &AurrySegmentedControl::currentIndexChanged, this, [this](int) {
        updateSubObjectControls();
    });

    connect(schemaPillBtn_, &QPushButton::clicked, this, [this]() {
        setSchemaAccordionExpanded(!schemaExpanded_);
    });
    connect(managedCard_, &AurryRadioCard::clicked, this, [this]() {
        managedCard_->setChecked(true);
        externalCard_->setChecked(false);
    });
    connect(externalCard_, &AurryRadioCard::clicked, this, [this]() {
        if (!externalCard_->isEnabled()) return;
        managedCard_->setChecked(false);
        externalCard_->setChecked(true);
    });

    connect(browseFileBtn_, &QPushButton::clicked, this, &ImportWizard::browseSingleFile);
    connect(refreshPreviewBtn_, &QPushButton::clicked, this, &ImportWizard::runSingleFilePreview);
    connect(encodingCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(delimiterCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(skipRowsSpin_, &QSpinBox::valueChanged, this, [this](int) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(hasHeaderCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(protectLongIdCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });
    connect(subObjectCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        if (!updatingUi_ && !currentFilePath_.trimmed().isEmpty()) runSingleFilePreview();
    });

    connect(browseFolderBtn_, &QPushButton::clicked, this, &ImportWizard::browseFolder);
    connect(scanFolderBtn_, &QPushButton::clicked, this, &ImportWizard::runFolderPreview);

    connect(pasteClipboardBtn_, &QPushButton::clicked, this, [this]() {
        if (auto* cb = QApplication::clipboard()) {
            const QString t = cb->text();
            if (!t.trimmed().isEmpty()) {
                clipTextEdit_->setPlainText(t);
                runClipboardPreview();
            } else {
                clipStatusLabel_->setText(QStringLiteral("剪贴板当前为空，请先复制表格内容"));
            }
        }
    });
    connect(clipTextEdit_, &QPlainTextEdit::textChanged, this, [this]() {
        if (!updatingUi_) clipPreviewTimer_->start();
    });
    connect(clipPreviewTimer_, &QTimer::timeout, this, &ImportWizard::runClipboardPreview);
    connect(clipHeaderCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !clipTextEdit_->toPlainText().trimmed().isEmpty()) {
            runClipboardPreview();
        }
    });
    connect(clipProtectLongIdCheck_, &QCheckBox::toggled, this, [this](bool) {
        if (!updatingUi_ && !clipTextEdit_->toPlainText().trimmed().isEmpty()) {
            runClipboardPreview();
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

void ImportWizard::applyAdaptiveSheetSize(int desiredCardHeight) {
    QScreen* scr = nullptr;
    if (parentWidget()) {
        if (QWidget* win = parentWidget()->window(); win && win->windowHandle()) {
            scr = win->windowHandle()->screen();
        }
    }
    if (!scr) scr = QGuiApplication::primaryScreen();

    int availW = 1280;
    int availH = 800;
    if (scr) {
        const QRect g = scr->availableGeometry();
        if (g.width() > 320 && g.height() > 240) {
            availW = g.width();
            availH = g.height();
        }
    }
    if (parentWidget()) {
        if (QWidget* win = parentWidget()->window();
            win && win->width() > 320 && win->height() > 240) {
            availW = std::max(availW, win->width());
            availH = std::max(availH, win->height());
        }
    }
    const int totalW = std::max(788, std::min(1008, availW - 32));
    const int totalH = std::max(496, std::min(desiredCardHeight + 28, availH - 32));
    resize(totalW, totalH);
}

void ImportWizard::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && running_.load()) {
        cancelRequested_.store(true);
        sheetFooter_->setStatusText(QStringLiteral("正在取消导入…"));
        event->accept();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
        (event->modifiers() & Qt::ControlModifier)) {
        startImport();
        event->accept();
        return;
    }
    AurryDialogSheet::keyPressEvent(event);
}

void ImportWizard::resizeEvent(QResizeEvent* event) {
    AurryDialogSheet::resizeEvent(event);
    fitPreviewColumns(previewTable_);
    fitPreviewColumns(clipPreviewTable_);
}

void ImportWizard::finishWorker() {
    if (worker_) {
        if (worker_->isRunning()) {
            worker_->wait();
        }
        delete worker_;
        worker_.clear();
    }
}

void ImportWizard::setSchemaAccordionExpanded(bool expanded) {
    schemaExpanded_ = expanded;
    schemaTable_->setVisible(expanded);
    if (schemaPillBtn_) {
        const QString chevron = expanded ? QStringLiteral("▴") : QStringLiteral("▾");
        if (hasProtectedCols_) {
            schemaPillBtn_->setText(
                QStringLiteral("已保护 %1 列长编码 %2").arg(protectedColCount_).arg(chevron));
        } else {
            schemaPillBtn_->setText(
                QStringLiteral("列类型 (%1) %2").arg(schemaTable_->rowCount()).arg(chevron));
        }
    }
    updateAdaptivePreviewHeight();
}

void ImportWizard::updateFileIdentityDisplay() {
    if (currentFilePath_.trimmed().isEmpty()) {
        fileNameLabel_->setText(QStringLiteral("尚未选择数据文件"));
        fileMetaLabel_->setText(QStringLiteral("点击右侧按钮选择本地文件"));
        fileNameLabel_->setToolTip(QString());
        fileMetaLabel_->setToolTip(QString());
        return;
    }
    const QFileInfo fi(currentFilePath_);
    fileNameLabel_->setText(fi.fileName());
    fileNameLabel_->setToolTip(fi.absoluteFilePath());
    fileMetaLabel_->setToolTip(fi.absoluteFilePath());

    const QString szStr = formatFriendlyFileSize(fi.size());
    fileMetaLabel_->setText(szStr.isEmpty()
                                ? QStringLiteral("正在解析本地文件元数据…")
                                : QStringLiteral("本地文件 · %1 · 正在解析预览…").arg(szStr));
}

void ImportWizard::updateFolderIdentityDisplay() {
    if (currentFolderPath_.trimmed().isEmpty()) {
        folderNameLabel_->setText(QStringLiteral("尚未选择文件夹"));
        folderParentLabel_->setText(QStringLiteral("选择包含同类数据文件的本地文件夹"));
        folderParentLabel_->setToolTip(QString());
        return;
    }
    const QFileInfo fi(currentFolderPath_);
    const QString leafName = fi.fileName().isEmpty() ? currentFolderPath_ : fi.fileName();
    folderNameLabel_->setText(isTempLikePath(currentFolderPath_) ? QStringLiteral("本地批量文件夹")
                                                                 : leafName);
    if (isTempLikePath(currentFolderPath_)) {
        folderParentLabel_->setText(QStringLiteral("离线只读扫描目录（完整路径见悬停提示）"));
    } else {
        const QString absParent = fi.absolutePath();
        const QString homePath = QDir::homePath();
        QString friendlyDir;
        if (absParent.startsWith(homePath + QLatin1Char('/'))) {
            const QString rel = QStringLiteral("~") + absParent.mid(homePath.size());
            const QFontMetrics fm(ThemeManager::instance().captionFont(12));
            friendlyDir = fm.elidedText(rel, Qt::ElideMiddle, 420);
        } else {
            const QString parentDir = QDir(absParent).dirName();
            friendlyDir = parentDir.isEmpty()
                              ? QStringLiteral("本地文件夹")
                              : QStringLiteral("上级目录：%1").arg(parentDir);
        }
        folderParentLabel_->setText(friendlyDir);
    }
    folderParentLabel_->setToolTip(fi.absoluteFilePath());
    folderNameLabel_->setToolTip(fi.absoluteFilePath());
}

void ImportWizard::setInitialPath(const QString& path) {
    QFileInfo fi(path);
    if (fi.isDir()) {
        modeSeg_->setCurrentIndex(1, false);
        modeStack_->setCurrentIndex(1);
        currentFolderPath_ = path;
        updateFolderIdentityDisplay();
        targetNameEdit_->setText(studio::toQ(sanitize_table_name(studio::toStd(fi.fileName()))));
        runFolderPreview();
    } else {
        modeSeg_->setCurrentIndex(0, false);
        modeStack_->setCurrentIndex(0);
        currentFilePath_ = path;
        updateFileIdentityDisplay();
        targetNameEdit_->setText(
            studio::toQ(sanitize_table_name(studio::toStd(fi.completeBaseName()))));
        runSingleFilePreview();
    }
}

void ImportWizard::openClipboardMode(const QString& initialText) {
    modeSeg_->setCurrentIndex(2, false);
    modeStack_->setCurrentIndex(2);
    updateStorageModeAvailability(false);
    if (targetNameEdit_->text().trimmed().isEmpty()) {
        targetNameEdit_->setText(QStringLiteral("clipboard_table_1"));
    }
    QString textToUse = initialText;
    if (textToUse.trimmed().isEmpty()) {
        if (auto* cb = QApplication::clipboard()) {
            const QString cbText = cb->text();
            if (looksLikeTabularText(cbText)) {
                textToUse = cbText;
            }
        }
    }
    if (!textToUse.trimmed().isEmpty()) {
        setClipboardText(textToUse);
    }
}

void ImportWizard::setClipboardText(const QString& text) {
    modeSeg_->setCurrentIndex(2, false);
    modeStack_->setCurrentIndex(2);
    updateStorageModeAvailability(false);
    if (targetNameEdit_->text().trimmed().isEmpty()) {
        targetNameEdit_->setText(QStringLiteral("clipboard_table_1"));
    }
    {
        const QSignalBlocker block(clipTextEdit_);
        clipTextEdit_->setPlainText(text);
    }
    clipPreviewTimer_->stop();
    runClipboardPreview();
}

void ImportWizard::setMultiSheetMode(MultiSheetMode mode) {
    if (!multiSheetSeg_ || availableSubObjects_.size() <= 1) return;
    if (subObjectsAreXlsx_) {
        multiSheetSeg_->setCurrentIndex(static_cast<int>(mode), false);
    } else {
        multiSheetSeg_->setCurrentIndex(mode == MultiSheetMode::Single ? 0 : 1, false);
    }
    updateSubObjectControls();
}

void ImportWizard::setSelectedSubObjects(const QStringList& names) {
    if (!subObjectSelectMenu_) return;
    const QSet<QString> want(names.begin(), names.end());
    for (QAction* act : subObjectSelectMenu_->actions()) {
        if (!act->isCheckable()) continue;
        act->setChecked(want.contains(act->data().toString()));
    }
    updateSubObjectSelectBtnLabel();
}

void ImportWizard::setTargetName(const QString& name) {
    targetNameEdit_->setText(name);
}

void ImportWizard::setImportMode(ImportMode mode) {
    if (mode == ImportMode::ExternalView && externalCard_->isEnabled()) {
        managedCard_->setChecked(false);
        externalCard_->setChecked(true);
    } else {
        managedCard_->setChecked(true);
        externalCard_->setChecked(false);
    }
}

void ImportWizard::triggerPreview() {
    const int idx = modeStack_->currentIndex();
    if (idx == 0) {
        runSingleFilePreview();
    } else if (idx == 1) {
        runFolderPreview();
    } else {
        runClipboardPreview();
    }
}

int ImportWizard::previewRowCount() const {
    return previewTable_->rowCount();
}

int ImportWizard::schemaRowCount() const {
    return schemaTable_->rowCount();
}

int ImportWizard::clipboardPreviewRowCount() const {
    return clipPreviewTable_ ? clipPreviewTable_->rowCount() : 0;
}

QString ImportWizard::displayedIdentityMetadata() const {
    return fileMetaLabel_ ? fileMetaLabel_->text() : QString();
}

int ImportWizard::previewTableHeight() const {
    return previewTable_ ? previewTable_->height() : 0;
}

bool ImportWizard::isFormatStripVisible() const {
    return formatStrip_ && !formatStrip_->isHidden();
}

bool ImportWizard::isEncodingControlVisible() const {
    return isFormatStripVisible() && encodingCombo_ && !encodingCombo_->isHidden();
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
    const QString path = currentFilePath_.trimmed();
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
    if (!subObjectRow_->isHidden() && subObjectCombo_->count() > 0) {
        xlsxOpt.sheet_name = studio::toStd(subObjectCombo_->currentText());
    }

    auto res = ingest_->preview_file(studio::toStd(path), csvOpt, xlsxOpt, 100);
    if (!res.has_value()) {
        sheetFooter_->setStatusText(
            QStringLiteral("预览失败：%1").arg(studio::toQ(res.error().full_message())));
        return;
    }
    lastPreview_ = res.value();
    populateSinglePreview(lastPreview_);
}

void ImportWizard::fitPreviewColumns(QTableWidget* table) {
    if (!table || table->columnCount() <= 0) return;
    const int cols = table->columnCount();
    const int rows = table->rowCount();

    const QFont cellFont = ThemeManager::instance().monoFont(12.0, false);
    const QFontMetrics cellFm(cellFont);
    const QFont hdrFont = ThemeManager::instance().uiFont(12, QFont::DemiBold);
    const QFontMetrics hdrFm(hdrFont);

    std::vector<int> ideal(static_cast<size_t>(cols), 76);
    std::vector<int> headerMin(static_cast<size_t>(cols), 72);

    for (int c = 0; c < cols; ++c) {
        int hdrW = 64;
        if (auto* hi = table->horizontalHeaderItem(c)) {
            const QStringList lines = hi->text().split(QLatin1Char('\n'));
            const int iconExtra = hi->icon().isNull() ? 0 : 20;
            if (!lines.isEmpty()) {
                hdrW = std::max(hdrW, hdrFm.horizontalAdvance(lines[0]) + iconExtra + 18);
            }
            if (lines.size() > 1) {
                hdrW = std::max(hdrW, hdrFm.horizontalAdvance(lines[1]) + iconExtra + 18);
            }
        }
        int cellW = hdrW;
        int maxTextLen = 0;
        const int sampleLimit = std::min(rows, 24);
        for (int r = 0; r < sampleLimit; ++r) {
            if (auto* it = table->item(r, c)) {
                const QString txt = it->text();
                maxTextLen = std::max(maxTextLen, static_cast<int>(txt.size()));
                cellW = std::max(cellW, cellFm.horizontalAdvance(txt) + 20);
            }
        }
        // Protect medium/short fixed-format columns (ISO dates `2025-03-01`, amounts `18500.50`,
        // city/category labels) from ever being truncated by 18-digit code columns!
        const bool isCompactExactCol = (maxTextLen > 0 && maxTextLen <= 12);
        const int minW = isCompactExactCol ? std::clamp(std::max(hdrW, cellW), 72, 128)
                                           : std::clamp(hdrW, 74, 136);
        headerMin[static_cast<size_t>(c)] = minW;
        ideal[static_cast<size_t>(c)] = std::clamp(cellW, minW, isCompactExactCol ? 132 : 168);
    }

    int availW = table->viewport()->width();
    if (availW < 400) {
        availW = std::max(400, width() - 28 - 36 - 34 - 4);
    }

    const int sumIdeal = std::accumulate(ideal.begin(), ideal.end(), 0);
    if (sumIdeal <= availW) {
        const int extra = availW - sumIdeal;
        int distributed = 0;
        for (int c = 0; c < cols; ++c) {
            const int share = (c == cols - 1)
                                  ? (extra - distributed)
                                  : static_cast<int>(static_cast<int64_t>(extra) *
                                                     ideal[static_cast<size_t>(c)] /
                                                     std::max(1, sumIdeal));
            distributed += share;
            table->setColumnWidth(c, ideal[static_cast<size_t>(c)] + share);
        }
    } else if (cols <= 10) {
        const int sumHdr = std::accumulate(headerMin.begin(), headerMin.end(), 0);
        if (sumHdr <= availW) {
            const int slack = availW - sumHdr;
            const int totalSpan = std::max(1, sumIdeal - sumHdr);
            int distributed = 0;
            for (int c = 0; c < cols; ++c) {
                const int span = ideal[static_cast<size_t>(c)] - headerMin[static_cast<size_t>(c)];
                const int add = (c == cols - 1)
                                    ? (slack - distributed)
                                    : static_cast<int>(static_cast<int64_t>(slack) * span / totalSpan);
                distributed += add;
                table->setColumnWidth(c, headerMin[static_cast<size_t>(c)] + add);
            }
        } else {
            int distributed = 0;
            for (int c = 0; c < cols; ++c) {
                const int w = (c == cols - 1)
                                  ? std::max(64, availW - distributed)
                                  : std::max(64, static_cast<int>(static_cast<int64_t>(availW) *
                                                                  headerMin[static_cast<size_t>(c)] /
                                                                  std::max(1, sumHdr)));
                distributed += w;
                table->setColumnWidth(c, w);
            }
        }
    } else {
        for (int c = 0; c < cols; ++c) {
            table->setColumnWidth(c, ideal[static_cast<size_t>(c)]);
        }
    }
}

void ImportWizard::updateAdaptivePreviewHeight() {
    if (!previewTable_) return;
    const int rows = previewTable_->rowCount();
    constexpr int kHeaderH = 42;
    constexpr int kRowH = 28;

    if (rows > 0 && rows <= 8) {
        const int exactH = std::min(268, kHeaderH + rows * kRowH + 4);
        previewTable_->setMinimumHeight(exactH);
        previewTable_->setMaximumHeight(exactH);
        previewTable_->setVerticalScrollBarPolicy(
            (kHeaderH + rows * kRowH + 4 <= 268) ? Qt::ScrollBarAlwaysOff
                                                 : Qt::ScrollBarAsNeeded);

        const int formatH = !formatStrip_->isHidden() ? 36 : 0;
        const int subH = !subObjectRow_->isHidden() ? 36 : 0;
        const int schemaH = schemaExpanded_ ? 152 : 0;
        const int targetCardH =
            std::clamp(324 + formatH + subH + exactH + schemaH, 456, 720);
        applyAdaptiveSheetSize(targetCardH);
    } else {
        previewTable_->setMinimumHeight(200);
        previewTable_->setMaximumHeight(350);
        previewTable_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        if (height() < 620) {
            applyAdaptiveSheetSize(604);
        }
    }
}

void ImportWizard::rebuildSubObjectSelectionMenu(const QStringList& items) {
    if (!subObjectSelectMenu_) return;
    QSet<QString> prevUnchecked;
    for (QAction* act : subObjectSelectMenu_->actions()) {
        if (act->isCheckable() && !act->isChecked()) {
            prevUnchecked.insert(act->data().toString());
        }
    }
    subObjectSelectMenu_->clear();

    auto* selAllAct = subObjectSelectMenu_->addAction(QStringLiteral("全选全部"));
    connect(selAllAct, &QAction::triggered, this, [this]() {
        for (QAction* a : subObjectSelectMenu_->actions()) {
            if (a->isCheckable()) a->setChecked(true);
        }
        updateSubObjectSelectBtnLabel();
    });
    subObjectSelectMenu_->addSeparator();

    for (const QString& name : items) {
        QAction* act = subObjectSelectMenu_->addAction(name);
        act->setCheckable(true);
        act->setData(name);
        act->setChecked(!prevUnchecked.contains(name));
        connect(act, &QAction::toggled, this, [this](bool) { updateSubObjectSelectBtnLabel(); });
    }
    updateSubObjectSelectBtnLabel();
}

QStringList ImportWizard::checkedSubObjects() const {
    QStringList out;
    if (!subObjectSelectMenu_) return out;
    for (QAction* act : subObjectSelectMenu_->actions()) {
        if (act->isCheckable() && act->isChecked()) {
            out.append(act->data().toString());
        }
    }
    return out;
}

void ImportWizard::updateSubObjectSelectBtnLabel() {
    if (!subObjectSelectBtn_) return;
    const int total = static_cast<int>(availableSubObjects_.size());
    const int selected = static_cast<int>(checkedSubObjects().size());
    if (selected == total) {
        subObjectSelectBtn_->setText(QStringLiteral("全部 (%1) ▾").arg(total));
    } else {
        subObjectSelectBtn_->setText(QStringLiteral("已选 %1 / %2 ▾").arg(selected).arg(total));
    }
}

void ImportWizard::updateSubObjectControls() {
    const bool hasMultiple = (availableSubObjects_.size() > 1);
    const int segIdx = multiSheetSeg_->currentIndex();
    const bool isMultiMode = hasMultiple && (segIdx > 0);
    const bool isXlsxUnion = subObjectsAreXlsx_ && hasMultiple && (segIdx == 1);

    multiSheetSeg_->setVisible(hasMultiple);
    subObjectCombo_->setEnabled(!isMultiMode);
    subObjectSelectBtn_->setVisible(isMultiMode);
    addSourceSheetCheck_->setVisible(isXlsxUnion);

    if (modeStack_->currentIndex() == 0) {
        updateStorageModeAvailability(lastPreview_.supports_external_view && !isMultiMode);
    }
}

void ImportWizard::populateSinglePreview(const ImportPreview& preview) {
    updatingUi_ = true;
    const int cols = static_cast<int>(preview.columns.size());
    const int rows = static_cast<int>(preview.sample_rows.size());

    // 净化文件身份栏元数据条（严禁显示 /tmp / /var/folders / test_e2e_ui_smoke-* 等临时目录！）
    const QString fmtLbl = studio::sourceFormatLabelZh(preview.detected_format);
    const QString encLbl = studio::toQ(encoding_label_zh(preview.detected_encoding));
    QStringList metaParts;
    metaParts << fmtLbl;
    if (preview.detected_format == SourceFormat::Csv) {
        metaParts << encLbl;
    }
    metaParts << QStringLiteral("%1 列").arg(cols);
    metaParts << QStringLiteral("%1 行预览").arg(rows);
    if (!currentFilePath_.trimmed().isEmpty()) {
        const QFileInfo fi(currentFilePath_);
        const QString sz = formatFriendlyFileSize(fi.size());
        if (!sz.isEmpty()) metaParts << sz;
    }
    fileMetaLabel_->setText(metaParts.join(QStringLiteral(" · ")));

    // Cut #4：上下文按格式隐藏无效控件
    // CSV/Auto: 全 5 项；XLSX: 隐藏编码与分隔符；JSON/Parquet/SQLite/DuckDB: 隐藏整条 formatStrip_
    const bool isCsvLike =
        (preview.detected_format == SourceFormat::Csv ||
         preview.detected_format == SourceFormat::Auto);
    const bool isXlsx = (preview.detected_format == SourceFormat::Xlsx);
    formatStrip_->setVisible(isCsvLike || isXlsx);
    encodingLabel_->setVisible(isCsvLike);
    encodingCombo_->setVisible(isCsvLike);
    delimiterLabel_->setVisible(isCsvLike);
    delimiterCombo_->setVisible(isCsvLike);

    // Add #1：工作表 / 子表下拉框 + 多 Sheet 合并/分表分段控制器
    const QString prevSub = subObjectCombo_->currentText();
    const QStringList prevItems = availableSubObjects_;
    subObjectCombo_->clear();
    availableSubObjects_.clear();

    if (!preview.xlsx_sheets.empty()) {
        subObjectsAreXlsx_ = true;
        subObjectLabel_->setText(QStringLiteral("Excel 工作表"));
        for (const auto& s : preview.xlsx_sheets) {
            const QString sn = studio::toQ(s.name);
            subObjectCombo_->addItem(sn);
            availableSubObjects_.append(sn);
        }
        int idx = subObjectCombo_->findText(prevSub);
        if (idx >= 0) subObjectCombo_->setCurrentIndex(idx);
        subObjectRow_->setVisible(true);
        if (availableSubObjects_ != prevItems) {
            const QSignalBlocker block(multiSheetSeg_);
            multiSheetSeg_->setSegments({
                {QStringLiteral("单表"), std::nullopt, QStringLiteral("仅导入当前选中的单个工作表")},
                {QStringLiteral("合并全部"), std::nullopt, QStringLiteral("按列名纵向合并所选工作表并注入 _source_sheet")},
                {QStringLiteral("分别导入"), std::nullopt, QStringLiteral("将所选工作表批量导入为独立托管表")},
            });
            multiSheetSeg_->setCurrentIndex(0, false);
            rebuildSubObjectSelectionMenu(availableSubObjects_);
        }
    } else if (!preview.sub_tables.empty()) {
        subObjectsAreXlsx_ = false;
        subObjectLabel_->setText(QStringLiteral("数据库内部表"));
        for (const auto& t : preview.sub_tables) {
            const QString tn = studio::toQ(t);
            subObjectCombo_->addItem(tn);
            availableSubObjects_.append(tn);
        }
        int idx = subObjectCombo_->findText(prevSub);
        if (idx >= 0) subObjectCombo_->setCurrentIndex(idx);
        subObjectRow_->setVisible(true);
        if (availableSubObjects_ != prevItems) {
            const QSignalBlocker block(multiSheetSeg_);
            multiSheetSeg_->setSegments({
                {QStringLiteral("单表"), std::nullopt, QStringLiteral("仅导入当前选中的单个子表")},
                {QStringLiteral("分别导入"), std::nullopt, QStringLiteral("将所选内部表批量导入为独立托管表")},
            });
            multiSheetSeg_->setCurrentIndex(0, false);
            rebuildSubObjectSelectionMenu(availableSubObjects_);
        }
    } else {
        subObjectsAreXlsx_ = false;
        subObjectRow_->setVisible(false);
        multiSheetSeg_->setVisible(false);
        subObjectSelectBtn_->setVisible(false);
        addSourceSheetCheck_->setVisible(false);
    }
    updateSubObjectControls();

    QSet<QString> protectedSet;
    for (const auto& col : preview.protected_id_columns) {
        protectedSet.insert(studio::toQ(col));
    }

    // 填充预览网格 + 受保护列 Patina ShieldCheck 徽标
    const auto& p = ThemeManager::instance().palette();
    previewTable_->clear();
    previewTable_->setColumnCount(cols);
    previewTable_->setRowCount(rows);

    const QIcon shieldIcon = renderIcon(IconId::ShieldCheck, p.semantic_added, 13, 1.7);
    QStringList protectedNames;
    for (int c = 0; c < cols; ++c) {
        const auto& col = preview.columns[static_cast<size_t>(c)];
        const QString colQ = studio::toQ(col.name);
        const bool isProt = protectedSet.contains(colQ) || col.is_code_like;
        if (isProt) protectedNames << colQ;

        auto* hItem = new QTableWidgetItem(
            QStringLiteral("%1\n%2").arg(colQ, studio::toQ(col.duckdb_type)));
        if (isProt) {
            hItem->setIcon(shieldIcon);
            hItem->setToolTip(QStringLiteral("已自动锁定为文本 VARCHAR，保护前导零与长编码精度"));
        }
        previewTable_->setHorizontalHeaderItem(c, hItem);
    }

    for (int r = 0; r < rows; ++r) {
        auto* vh = new QTableWidgetItem(QString::number(r + 1));
        vh->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        previewTable_->setVerticalHeaderItem(r, vh);

        const auto& rowData = preview.sample_rows[static_cast<size_t>(r)];
        for (int c = 0; c < cols && static_cast<size_t>(c) < rowData.size(); ++c) {
            const auto& col = preview.columns[static_cast<size_t>(c)];
            const auto& cell = rowData[static_cast<size_t>(c)];
            auto* it = new QTableWidgetItem(cell.is_null ? QStringLiteral("NULL")
                                                         : studio::toQ(cell.text));
            if (cell.is_null) {
                it->setForeground(p.text_muted);
            }
            const bool rightAlign = !col.is_code_like && isNumericCategory(col.category);
            it->setTextAlignment((rightAlign ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            previewTable_->setItem(r, c, it);
        }
    }

    fitPreviewColumns(previewTable_);
    updateAdaptivePreviewHeight();

    // 始终填充内部 schemaTable_（即使折叠，确保 schemaRowCount() 与 buildRequest() 100% 精准）
    schemaTable_->setRowCount(0);
    for (const auto& col : preview.columns) {
        int r = schemaTable_->rowCount();
        schemaTable_->insertRow(r);
        const QString colQ = studio::toQ(col.name);
        const bool isProt = protectedSet.contains(colQ) || col.is_code_like;

        schemaTable_->setItem(r, 0, new QTableWidgetItem(colQ));
        schemaTable_->setItem(r, 1, new QTableWidgetItem(studio::toQ(col.duckdb_type)));
        auto* protIt = new QTableWidgetItem(
            isProt ? QStringLiteral("已自动保护（长编码 / 前导零）") : QStringLiteral("常规列"));
        if (isProt) protIt->setForeground(p.semantic_added);
        schemaTable_->setItem(r, 2, protIt);

        auto* chk = new QCheckBox(QStringLiteral("锁定 VARCHAR"), schemaTable_);
        chk->setChecked(isProt);
        schemaTable_->setCellWidget(r, 3, chk);
    }

    protectedColCount_ = static_cast<int>(protectedNames.size());
    hasProtectedCols_ = !protectedNames.isEmpty();
    if (schemaPillBtn_) {
        const QString chevron = schemaExpanded_ ? QStringLiteral("▴") : QStringLiteral("▾");
        if (hasProtectedCols_) {
            schemaPillBtn_->setText(
                QStringLiteral("已保护 %1 列长编码 %2").arg(protectedColCount_).arg(chevron));
            schemaPillBtn_->setToolTip(
                QStringLiteral("已自动锁定为文本 VARCHAR：%1（点击展开或收起覆写表）")
                    .arg(protectedNames.join(QStringLiteral("、"))));
        } else {
            schemaPillBtn_->setText(QStringLiteral("列类型 (%1) %2").arg(cols).arg(chevron));
            schemaPillBtn_->setToolTip(
                QStringLiteral("共 %1 列，点击展开手动锁定文本列").arg(cols));
        }
    }

    const bool multiActive = availableSubObjects_.size() > 1 && multiSheetSeg_->currentIndex() > 0;
    updateStorageModeAvailability(preview.supports_external_view && !multiActive);
    sheetFooter_->setStatusText(
        QStringLiteral("预览就绪：%1 列 · %2 行预览 · 已保护 %3 列长编码")
            .arg(cols)
            .arg(rows)
            .arg(protectedNames.size()));
    applyTheme();
    updatingUi_ = false;
}

void ImportWizard::runFolderPreview() {
    if (!ingest_) return;
    const QString dir = currentFolderPath_.trimmed();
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
            QStringLiteral("扫描失败：%1").arg(studio::toQ(res.error().full_message())));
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

void ImportWizard::runClipboardPreview() {
    if (!ingest_) return;
    const QString rawText = clipTextEdit_->toPlainText();
    if (rawText.trimmed().isEmpty()) {
        clipPreviewTable_->clear();
        clipPreviewTable_->setRowCount(0);
        clipPreviewTable_->setColumnCount(0);
        clipHasProtectedCols_ = false;
        clipStatusLabel_->setText(QStringLiteral("粘贴制表符 / 逗号分隔表格文本即可实时预览建表"));
        applyTheme();
        return;
    }

    CsvImportOptions hint;
    hint.encoding = FileEncoding::Utf8;
    hint.has_header = clipHeaderCheck_->isChecked();
    hint.skip_rows = 0;
    hint.protect_long_ids = clipProtectLongIdCheck_->isChecked();

    auto res = ingest_->preview_text(studio::toStd(rawText), hint, 100);
    if (!res.has_value()) {
        clipHasProtectedCols_ = false;
        clipStatusLabel_->setText(
            QStringLiteral("解析失败：%1").arg(studio::toQ(res.error().full_message())));
        applyTheme();
        return;
    }
    lastClipPreview_ = res.value();
    populateClipboardPreview(lastClipPreview_);
}

void ImportWizard::populateClipboardPreview(const ImportPreview& preview) {
    const auto& p = ThemeManager::instance().palette();
    const int cols = static_cast<int>(preview.columns.size());
    const int rows = static_cast<int>(preview.sample_rows.size());

    QSet<QString> protectedSet;
    for (const auto& col : preview.protected_id_columns) {
        protectedSet.insert(studio::toQ(col));
    }

    clipPreviewTable_->clear();
    clipPreviewTable_->setColumnCount(cols);
    clipPreviewTable_->setRowCount(rows);

    const QIcon shieldIcon = renderIcon(IconId::ShieldCheck, p.semantic_added, 13, 1.7);
    int protectedCount = 0;
    for (int c = 0; c < cols; ++c) {
        const auto& col = preview.columns[static_cast<size_t>(c)];
        const QString colQ = studio::toQ(col.name);
        const bool isProt = protectedSet.contains(colQ) || col.is_code_like;
        if (isProt) ++protectedCount;

        auto* hItem = new QTableWidgetItem(
            QStringLiteral("%1\n%2").arg(colQ, studio::toQ(col.duckdb_type)));
        if (isProt) {
            hItem->setIcon(shieldIcon);
            hItem->setToolTip(QStringLiteral("已自动锁定为文本 VARCHAR，保护前导零与长编码精度"));
        }
        clipPreviewTable_->setHorizontalHeaderItem(c, hItem);
    }

    for (int r = 0; r < rows; ++r) {
        auto* vh = new QTableWidgetItem(QString::number(r + 1));
        vh->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        clipPreviewTable_->setVerticalHeaderItem(r, vh);

        const auto& rowData = preview.sample_rows[static_cast<size_t>(r)];
        for (int c = 0; c < cols && static_cast<size_t>(c) < rowData.size(); ++c) {
            const auto& col = preview.columns[static_cast<size_t>(c)];
            const auto& cell = rowData[static_cast<size_t>(c)];
            auto* it = new QTableWidgetItem(cell.is_null ? QStringLiteral("NULL")
                                                         : studio::toQ(cell.text));
            if (cell.is_null) it->setForeground(p.text_muted);
            const bool rightAlign = !col.is_code_like && isNumericCategory(col.category);
            it->setTextAlignment((rightAlign ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            clipPreviewTable_->setItem(r, c, it);
        }
    }
    fitPreviewColumns(clipPreviewTable_);

    clipHasProtectedCols_ = (protectedCount > 0);
    const QString delimStr = delimiterLabelZh(preview.detected_delimiter);
    if (clipHasProtectedCols_) {
        clipStatusLabel_->setText(
            QStringLiteral("已识别：%1 · %2 列 · %3 行 · 已保护 %4 列长编码")
                .arg(delimStr)
                .arg(cols)
                .arg(rows)
                .arg(protectedCount));
    } else {
        clipStatusLabel_->setText(
            QStringLiteral("已识别：%1 · %2 列 · %3 行").arg(delimStr).arg(cols).arg(rows));
    }
    sheetFooter_->setStatusText(
        QStringLiteral("剪贴板预览就绪：%1 列 · %2 行 · 将物化为本地托管表").arg(cols).arg(rows));
    updateStorageModeAvailability(false);
    applyTheme();
}

void ImportWizard::updateStorageModeAvailability(bool supportsExternal) {
    externalCard_->setEnabled(supportsExternal);
    if (!supportsExternal) {
        managedCard_->setChecked(true);
        externalCard_->setChecked(false);
        externalCard_->setSubtitle(QStringLiteral("当前模式需离线解析或合并，自动使用托管入库"));
    } else {
        externalCard_->setSubtitle(QStringLiteral("秒开大文件，直接链接原路径不复制数据"));
    }
}

ImportRequest ImportWizard::buildRequest() const {
    ImportRequest req;
    const int pageIdx = modeStack_->currentIndex();
    req.target_name = sanitize_table_name(studio::toStd(targetNameEdit_->text().trimmed()));
    req.mode = (externalCard_->isChecked() && externalCard_->isEnabled())
                   ? ImportMode::ExternalView
                   : ImportMode::ManagedTable;
    req.replace_if_exists = replaceExistingCheck_->isChecked();

    if (pageIdx == 1) {
        req.path = studio::toStd(currentFolderPath_.trimmed());
        req.format = SourceFormat::FolderBatch;
        req.folder.glob_pattern = studio::toStd(globCombo_->currentText().trimmed());
        if (req.folder.glob_pattern.empty()) req.folder.glob_pattern = "*.csv";
        req.folder.recursive = recursiveCheck_->isChecked();
        req.folder.add_source_file_column = addSourceColCheck_->isChecked();
        req.folder.union_by_name = unionByNameCheck_->isChecked();
    } else if (pageIdx == 2) {
        req.format = SourceFormat::ClipboardText;
        req.mode = ImportMode::ManagedTable;
        req.inline_text = studio::toStd(clipTextEdit_->toPlainText());
        req.csv.encoding = FileEncoding::Utf8;
        req.csv.has_header = clipHeaderCheck_->isChecked();
        req.csv.skip_rows = 0;
        req.csv.protect_long_ids = clipProtectLongIdCheck_->isChecked();
        if (req.target_name.empty()) {
            req.target_name = "clipboard_table_1";
        }
    } else {
        req.path = studio::toStd(currentFilePath_.trimmed());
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
        if (!subObjectRow_->isHidden() && subObjectCombo_->count() > 0) {
            const std::string sub = studio::toStd(subObjectCombo_->currentText());
            req.xlsx.sheet_name = sub;
            req.sub_table_name = sub;

            if (availableSubObjects_.size() > 1 && multiSheetSeg_->currentIndex() > 0) {
                const QStringList chosen = checkedSubObjects();
                const QStringList effective = chosen.isEmpty() ? availableSubObjects_ : chosen;
                if (subObjectsAreXlsx_) {
                    req.xlsx.multi_sheet_mode =
                        (multiSheetSeg_->currentIndex() == 1) ? MultiSheetMode::UnionAll
                                                              : MultiSheetMode::SeparateTables;
                    req.xlsx.add_source_sheet_column = addSourceSheetCheck_->isChecked();
                    for (const QString& sn : effective) {
                        req.xlsx.selected_sheets.push_back(studio::toStd(sn));
                    }
                    req.mode = ImportMode::ManagedTable;
                } else {
                    for (const QString& tn : effective) {
                        req.batch_sub_tables.push_back(studio::toStd(tn));
                    }
                    req.mode = ImportMode::ManagedTable;
                }
            }
        }

        // 从 schemaTable_ 收集全部强制文本保护列（无论是否折叠）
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
    if (req.format == SourceFormat::ClipboardText) {
        if (QString::fromStdString(req.inline_text).trimmed().isEmpty()) {
            sheetFooter_->setStatusText(QStringLiteral("请先粘贴表格文本再开始导入。"));
            return;
        }
    } else if (req.path.empty()) {
        sheetFooter_->setStatusText(QStringLiteral("请先选择要导入的文件或文件夹。"));
        return;
    }

    finishWorker();
    cancelRequested_.store(false);
    running_.store(true);
    sheetFooter_->primaryButton()->setEnabled(false);
    modeSeg_->setEnabled(false);
    progressBar_->setVisible(true);
    progressBar_->setRange(0, 0);
    sheetFooter_->setStatusText(QStringLiteral("正在导入数据…"));

    worker_ = QThread::create([this, req = std::move(req)]() {
        auto res = ingest_->import_data(req, [this](double prog, std::string_view msg) -> bool {
            QString qMsg = studio::toQ(msg);
            QMetaObject::invokeMethod(
                this,
                [this, prog, qMsg]() {
                    if (prog >= 0.0) {
                        progressBar_->setRange(0, 100);
                        progressBar_->setValue(static_cast<int>(prog * 100.0));
                    }
                    if (!qMsg.isEmpty()) sheetFooter_->setStatusText(qMsg);
                },
                Qt::QueuedConnection);
            return !cancelRequested_.load();
        });

        QMetaObject::invokeMethod(
            this,
            [this, res = std::move(res)]() mutable {
                running_.store(false);
                sheetFooter_->primaryButton()->setEnabled(true);
                modeSeg_->setEnabled(true);
                progressBar_->setRange(0, 100);
                if (res.has_value()) {
                    lastResult_ = res.value();
                    progressBar_->setValue(100);
                    const size_t createdCount = res->created_relations.size();
                    if (createdCount > 1) {
                        sheetFooter_->setStatusText(
                            QStringLiteral("批量导入成功：共创建 %1 张表 · 合计 %2 行 · 耗时 %3 ms")
                                .arg(createdCount)
                                .arg(studio::formatGroupedInt(res->row_count))
                                .arg(res->elapsed_ms, 0, 'f', 1));
                    } else {
                        sheetFooter_->setStatusText(
                            QStringLiteral("导入成功：%1（%2 行 · %3 列 · 耗时 %4 ms）")
                                .arg(studio::toQ(res->relation_name))
                                .arg(studio::formatGroupedInt(res->row_count))
                                .arg(res->column_count)
                                .arg(res->elapsed_ms, 0, 'f', 1));
                    }
                    emit importSucceeded(res.value());
                    accept();
                } else {
                    progressBar_->setVisible(false);
                    sheetFooter_->setStatusText(
                        QStringLiteral("导入失败：%1").arg(studio::toQ(res.error().full_message())));
                }
            },
            Qt::QueuedConnection);
    });
    worker_->start();
}

void ImportWizard::applyTheme() {
    const auto& p = ThemeManager::instance().palette();

    fileIdIcon_->setPixmap(renderIconPixmap(IconId::Table, p.text_secondary, 15, 1.55));
    folderIdIcon_->setPixmap(renderIconPixmap(IconId::FolderOpen, p.text_secondary, 15, 1.55));
    refreshPreviewBtn_->setIcon(renderIcon(IconId::Refresh, p.text_secondary, 13, 1.55));
    if (schemaPillBtn_) {
        schemaPillBtn_->setIcon(
            renderIcon(IconId::ShieldCheck,
                       hasProtectedCols_ ? p.semantic_added : p.text_muted, 13, 1.65));
    }
    if (clipShieldIcon_) {
        clipShieldIcon_->setPixmap(
            renderIconPixmap(IconId::ShieldCheck,
                             clipHasProtectedCols_ ? p.semantic_added : p.text_muted, 15, 1.65));
    }

    const QColor pillBg = hasProtectedCols_ ? p.semantic_added_bg : p.bg_elevated;
    const QColor pillFg = hasProtectedCols_ ? p.semantic_added : p.text_secondary;
    const QColor pillHover = hasProtectedCols_ ? p.semantic_added_bg : p.bg_hover;

    QString qss = QStringLiteral(R"(
QDialog#aurryImportWizard { background: transparent; border: none; }
QWidget#importBody { background: transparent; }
QFrame#importIdentityBar, QFrame#importFolderIdentityBar {
    background: %BG_SUBTLE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QPushButton#importSchemaPillBtn {
    background: %PILL_BG%; color: %PILL_FG%;
    border: 1px solid %BORDER_HAIRLINE%; border-radius: 6px;
    padding: 0px 9px; font-size: 12px; font-weight: 500; min-height: 0px;
}
QPushButton#importSchemaPillBtn:hover {
    background: %PILL_HOVER%; border-color: %BORDER_CONTROL%;
}
QPlainTextEdit#importClipTextEdit {
    background: %BG_SURFACE%; color: %TEXT_PRIMARY%;
    border: 1px solid %BORDER_CONTROL%; border-radius: 8px; padding: 6px 8px;
}
QTableWidget#importPreviewTable, QTableWidget#importClipPreviewTable {
    background: %BG_SURFACE%; border: 1px solid %BORDER_HAIRLINE%; border-radius: 8px;
}
QTableWidget#importPreviewTable::item, QTableWidget#importClipPreviewTable::item {
    border-bottom: 1px solid %GRID_LINE%; padding: 0px 8px;
}
QTableWidget#importPreviewTable QHeaderView::section:horizontal,
QTableWidget#importClipPreviewTable QHeaderView::section:horizontal {
    background: %BG_SUBTLE%; color: %TEXT_PRIMARY%;
    border: none; border-bottom: 1px solid %BORDER_HAIRLINE%; border-right: 1px solid %GRID_LINE%;
    padding: 4px 8px; font-size: 12px; font-weight: 600;
}
QTableWidget#importPreviewTable QHeaderView::section:vertical,
QTableWidget#importClipPreviewTable QHeaderView::section:vertical {
    background: %BG_SURFACE%; color: %TEXT_MUTED%;
    border: none; border-right: 1px solid %BORDER_HAIRLINE%; border-bottom: 1px solid %GRID_LINE%;
    padding: 0px 8px 0px 4px;
    font-family: "JetBrains Mono", "IBM Plex Sans SC", "Inter";
    font-size: 11px; font-weight: 400;
}
)");
    qss.replace(QStringLiteral("%BG_SUBTLE%"), p.bg_subtle.name());
    qss.replace(QStringLiteral("%BG_SURFACE%"), p.bg_surface.name());
    qss.replace(QStringLiteral("%BORDER_HAIRLINE%"), p.border_hairline.name());
    qss.replace(QStringLiteral("%BORDER_CONTROL%"), p.border_control.name());
    qss.replace(QStringLiteral("%GRID_LINE%"), p.grid_line.name());
    qss.replace(QStringLiteral("%TEXT_PRIMARY%"), p.text_primary.name());
    qss.replace(QStringLiteral("%TEXT_MUTED%"), p.text_muted.name());
    qss.replace(QStringLiteral("%PILL_BG%"), pillBg.name());
    qss.replace(QStringLiteral("%PILL_FG%"), pillFg.name());
    qss.replace(QStringLiteral("%PILL_HOVER%"), pillHover.name());
    setStyleSheet(qss);

    fileNameLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 13px; font-weight: 600; background: transparent;")
            .arg(p.text_primary.name()));
    fileMetaLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent;")
            .arg(p.text_muted.name()));
    folderNameLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 13px; font-weight: 600; background: transparent;")
            .arg(p.text_primary.name()));
    folderParentLabel_->setStyleSheet(
        QStringLiteral("color: %1; font-size: 12px; background: transparent;")
            .arg(p.text_muted.name()));
    if (clipStatusLabel_) {
        clipStatusLabel_->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px; font-weight: 500; background: transparent;")
                .arg(clipHasProtectedCols_ ? p.semantic_added.name() : p.text_secondary.name()));
    }

    update();
}

} // namespace aurry::ui
