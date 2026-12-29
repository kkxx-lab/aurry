#include "ui/studio/main_window.hpp"

#include "core/sql_utils.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/command_palette.hpp"
#include "ui/studio/drill_bar.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/import_wizard.hpp"
#include "ui/studio/pipeline_panel.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/step_editors.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/studio/table_diff_view.hpp"
#include "ui/theme/aurry_icons.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace aurry::ui {

namespace {

enum class CatalogItemKind : int {
    Group = 0,
    Table = 1,
    ExternalView = 2,
    Sheet = 3,
    Hierarchy = 4,
};

constexpr int kRoleKind = Qt::UserRole;
constexpr int kRoleId = Qt::UserRole + 1;
constexpr int kRoleMeta = Qt::UserRole + 2;
constexpr int kRoleActive = Qt::UserRole + 3;
constexpr int kRoleCount = Qt::UserRole + 4;

// 可点击的欢迎页拖放区域容器
class ClickableDropZone : public QFrame {
public:
    explicit ClickableDropZone(std::function<void()> onClick, QWidget* parent = nullptr)
        : QFrame(parent), onClick_(std::move(onClick)) {
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && onClick_) {
            onClick_();
        }
        QFrame::mousePressEvent(event);
    }

private:
    std::function<void()> onClick_;
};

// 精致 Linear / macOS Sonoma 侧栏目录项渲染委托（30px 行高、6px 圆角胶囊、2x 矢量图标、右侧等宽微字计数、零分支锯齿）
class CatalogItemDelegate final : public QStyledItemDelegate {
public:
    explicit CatalogItemDelegate(QTreeWidget* tree) : QStyledItemDelegate(tree), tree_(tree) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        Q_UNUSED(option);
        const auto kind = static_cast<CatalogItemKind>(index.data(kRoleKind).toInt());
        if (kind == CatalogItemKind::Group) {
            return QSize(180, 28);
        }
        return QSize(180, 30);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const auto& p = ThemeManager::instance().palette();
        const auto kind = static_cast<CatalogItemKind>(index.data(kRoleKind).toInt());
        const bool isHover = (option.state & QStyle::State_MouseOver) != 0;
        const bool isSelected =
            (option.state & QStyle::State_Selected) != 0 || index.data(kRoleActive).toBool();

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const QRect fullRect(4, option.rect.top(), tree_->viewport()->width() - 8,
                             option.rect.height());

        if (kind == CatalogItemKind::Group) {
            const bool expanded = tree_->isExpanded(index);
            const QString title = index.data(Qt::DisplayRole).toString();
            const int cnt = index.data(kRoleCount).toInt();

            // 精致小折叠箭头
            const QPixmap chev = renderIconPixmap(
                expanded ? IconId::ChevronDown : IconId::ChevronRight, p.text_muted, 11, 1.6);
            const int chevY = fullRect.top() + (fullRect.height() - 11) / 2 + 2;
            painter->drawPixmap(fullRect.left() + 4, chevY, chev);

            // 组标题
            QFont gf = ThemeManager::instance().uiFont(11, true);
            gf.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
            painter->setFont(gf);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(fullRect.left() + 20, fullRect.top() + 4,
                                    fullRect.width() - 56, fullRect.height() - 4),
                              Qt::AlignVCenter | Qt::AlignLeft, title);

            // 右侧微计数
            QFont cf = ThemeManager::instance().monoFont(10.5, false);
            painter->setFont(cf);
            painter->setPen(p.text_muted);
            painter->drawText(QRect(fullRect.right() - 32, fullRect.top() + 4, 26,
                                    fullRect.height() - 4),
                              Qt::AlignVCenter | Qt::AlignRight, QString::number(cnt));
            painter->restore();
            return;
        }

        // 数据项 6px 圆角胶囊悬停 / 选中态
        const QRect pillRect = fullRect.adjusted(2, 1, -2, -1);
        if (isSelected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.accent_subtle);
            painter->drawRoundedRect(pillRect, 6, 6);
        } else if (isHover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.bg_hover);
            painter->drawRoundedRect(pillRect, 6, 6);
        }

        // 左侧 2x 矢量图标
        IconId iconId = IconId::Table;
        if (kind == CatalogItemKind::ExternalView) iconId = IconId::ExternalView;
        else if (kind == CatalogItemKind::Sheet) iconId = IconId::Sheet;
        else if (kind == CatalogItemKind::Hierarchy) iconId = IconId::Hierarchy;

        const QColor iconColor = isSelected ? p.accent : p.text_secondary;
        const QPixmap iconPm = renderIconPixmap(iconId, iconColor, 14, 1.55);
        const int iconX = pillRect.left() + 10;
        const int iconY = pillRect.top() + (pillRect.height() - 14) / 2;
        painter->drawPixmap(iconX, iconY, iconPm);

        // 右侧等宽微字统计
        const QString meta = index.data(kRoleMeta).toString();
        int metaWidth = 0;
        if (!meta.isEmpty()) {
            QFont mf = ThemeManager::instance().monoFont(11, false);
            painter->setFont(mf);
            QFontMetrics fm(mf);
            metaWidth = std::min(74, fm.horizontalAdvance(meta) + 8);
            painter->setPen(isSelected ? p.accent : p.text_muted);
            painter->drawText(QRect(pillRect.right() - metaWidth - 8, pillRect.top(),
                                    metaWidth, pillRect.height()),
                              Qt::AlignVCenter | Qt::AlignRight, meta);
        }

        // 主名称（自动省略防溢出）
        const QString text = index.data(Qt::DisplayRole).toString();
        QFont tf = ThemeManager::instance().uiFont(12, isSelected);
        painter->setFont(tf);
        painter->setPen(isSelected ? p.accent : p.text_primary);
        const int textLeft = iconX + 20;
        const int textAvail = std::max(24, pillRect.right() - textLeft - metaWidth - 12);
        const QString elided = QFontMetrics(tf).elidedText(text, Qt::ElideRight, textAvail);
        painter->drawText(QRect(textLeft, pillRect.top(), textAvail, pillRect.height()),
                          Qt::AlignVCenter | Qt::AlignLeft, elided);

        painter->restore();
    }

private:
    QTreeWidget* tree_ = nullptr;
};

} // namespace

struct MainWindow::Impl {
    MainWindow* q = nullptr;
    IQueryEngine* engine = nullptr;
    IPipelineCompiler* compiler = nullptr;
    IIngestService* ingest = nullptr;

    WorkspaceState state;
    bool dirty = false;
    std::vector<RelationInfo> relations;
    std::vector<ColumnSchema> activeColumns;
    QString activeCompiledSql;
    QString activeDrillThroughSql;
    bool inDrillThrough = false;

    // 顶部 macOS Sonoma 48px 一体化导航栏
    QWidget* topBar = nullptr;
    QLabel* brandIcon = nullptr;
    QLabel* brandTitle = nullptr;
    QLabel* brandSlash = nullptr;
    QPushButton* workspacePillBtn = nullptr;
    QLabel* dirtyDot = nullptr;

    QButtonGroup* viewModeGroup = nullptr;
    QPushButton* modeAnalysisBtn = nullptr;
    QPushButton* modeSqlBtn = nullptr;
    QPushButton* modeDiffBtn = nullptr;

    QPushButton* openWsBtn = nullptr;
    QPushButton* saveWsBtn = nullptr;
    QPushButton* cmdPaletteBtn = nullptr;
    QLabel* cmdSearchIcon = nullptr;
    QPushButton* importBtn = nullptr;
    QPushButton* themeToggleBtn = nullptr;

    // 左侧数据目录（232px，自定义 Delegate + 底部引擎状态脚标）
    QWidget* catalogPanel = nullptr;
    QTreeWidget* catalogTree = nullptr;
    QPushButton* newHierBtn = nullptr;
    QPushButton* refreshCatBtn = nullptr;
    QFrame* catalogFooter = nullptr;
    QLabel* engineStatusDot = nullptr;
    QLabel* engineStatusText = nullptr;
    QPushButton* footerImportBtn = nullptr;

    // 中央主视图栈 (0=数据分析, 1=SQL 工作台, 2=表对比)
    QStackedWidget* mainStack = nullptr;

    // 数据分析内部栈 (0=高颜值空态欢迎画布, 1=活跃工作表页)
    QStackedWidget* analysisStack = nullptr;
    QWidget* welcomeCanvas = nullptr;
    QLabel* welcomeBrandMark = nullptr;
    QLabel* welcomeSubLabel = nullptr;
    ClickableDropZone* welcomeDropZone = nullptr;
    QLabel* welcomeCloudIcon = nullptr;
    QLabel* welcomeDropHint = nullptr;
    QLabel* welcomeFormatsLabel = nullptr;
    QPushButton* welcomeImportBtn = nullptr;
    QPushButton* welcomeFolderBtn = nullptr;
    QPushButton* welcomeOpenBtn = nullptr;
    QPushButton* welcomeSqlBtn = nullptr;

    QSplitter* sheetSplitter = nullptr;
    QSplitter* gridChartSplitter = nullptr;
    DrillBar* drillBar = nullptr;
    DataGridView* dataGrid = nullptr;
    ExploratoryChartWidget* chartWidget = nullptr;
    PipelinePanel* pipelinePanel = nullptr;

    // SQL 工作台 & 表对比
    SqlWorkbench* sqlWorkbench = nullptr;
    TableDiffView* tableDiffView = nullptr;

    // 精密状态栏
    QWidget* statusBarWidget = nullptr;
    QLabel* statusMetricsLabel = nullptr;
    QPushButton* cancelQueryBtn = nullptr;
    QLabel* statusSelectionLabel = nullptr;
    QPushButton* thousandSepBtn = nullptr;

    // 后台列画像工作线程
    std::atomic<uint64_t> profileGen{0};
    std::thread profileWorker;

    ~Impl() {
        profileGen.fetch_add(1);
        if (profileWorker.joinable()) {
            profileWorker.join();
        }
    }

    void joinProfileWorker() {
        if (profileWorker.joinable()) {
            profileWorker.join();
        }
    }

    SheetDef* activeSheet() {
        if (state.active_sheet_id.empty()) return nullptr;
        for (auto& s : state.sheets) {
            if (s.id == state.active_sheet_id) return &s;
        }
        return nullptr;
    }

    const SheetDef* activeSheet() const {
        if (state.active_sheet_id.empty()) return nullptr;
        for (const auto& s : state.sheets) {
            if (s.id == state.active_sheet_id) return &s;
        }
        return nullptr;
    }

    DimensionHierarchy* findHierarchy(const std::string& id) {
        for (auto& h : state.hierarchies) {
            if (h.id == id) return &h;
        }
        return nullptr;
    }

    void markDirty(bool d = true) {
        dirty = d;
        updateWorkspacePill();
    }

    void updateWorkspacePill() {
        QString name = QStringLiteral("临时工作区");
        if (engine) {
            auto info = engine->workspace_info();
            if (!info.is_scratch && !info.file_path.empty()) {
                name = QFileInfo(studio::toQ(info.file_path)).fileName();
            } else if (!info.display_name.empty()) {
                name = studio::toQ(info.display_name);
            }
        }
        workspacePillBtn->setText(name);
        if (dirtyDot) dirtyDot->setVisible(dirty);
        q->setWindowTitle(
            QStringLiteral("Aurry — %1%2").arg(name, dirty ? QStringLiteral(" •") : QString()));
    }

    void updateSegmentedIcons() {
        const auto& p = ThemeManager::instance().palette();
        const int cur = mainStack ? mainStack->currentIndex() : 0;
        modeAnalysisBtn->setIcon(
            renderIcon(IconId::Table, cur == 0 ? p.text_primary : p.text_secondary, 14, 1.55));
        modeSqlBtn->setIcon(
            renderIcon(IconId::SqlTerminal, cur == 1 ? p.text_primary : p.text_secondary, 14, 1.55));
        modeDiffBtn->setIcon(
            renderIcon(IconId::TableDiff, cur == 2 ? p.text_primary : p.text_secondary, 14, 1.55));
    }

    void refreshThemeStyles() {
        const auto& p = ThemeManager::instance().palette();
        const bool dark = (ThemeManager::instance().mode() == ThemeMode::Dark);

        QString qss = ThemeManager::instance().buildStylesheet() + QLatin1Char('\n') +
                      studio::buildStudioChromeQss();
        if (qApp) {
            qApp->setStyleSheet(qss);
        }
        q->setStyleSheet(studio::buildStudioChromeQss());

        // 顶栏精致矢量品牌徽标与全部 2x 矢量图标
        brandIcon->setPixmap(renderBrandMark(26, dark));
        brandTitle->setStyleSheet(
            QStringLiteral("color:%1; font-weight:700; font-size:15px; letter-spacing:-0.3px; "
                           "background:transparent;")
                .arg(p.text_primary.name()));
        brandSlash->setStyleSheet(
            QStringLiteral("color:%1; font-size:14px; background:transparent;")
                .arg(p.border_strong.name()));
        if (dirtyDot) {
            dirtyDot->setStyleSheet(
                QStringLiteral("background:%1; border-radius:3px;").arg(p.semantic_changed.name()));
        }

        openWsBtn->setIcon(renderIcon(IconId::FolderOpen, p.text_secondary, 14, 1.55));
        saveWsBtn->setIcon(renderIcon(IconId::Save, p.text_secondary, 14, 1.55));
        importBtn->setIcon(renderIcon(IconId::Plus, studio::primaryButtonFgColor(), 13, 1.8));
        themeToggleBtn->setIcon(
            renderIcon(dark ? IconId::Sun : IconId::Moon, p.text_secondary, 15, 1.6));
        if (cmdSearchIcon) {
            cmdSearchIcon->setPixmap(renderIconPixmap(IconId::Search, p.text_muted, 13, 1.6));
        }
        updateSegmentedIcons();

        // 左侧目录头部与底部引擎状态脚标
        newHierBtn->setIcon(renderIcon(IconId::Hierarchy, p.text_secondary, 14, 1.55));
        refreshCatBtn->setIcon(renderIcon(IconId::Refresh, p.text_secondary, 14, 1.55));
        footerImportBtn->setIcon(renderIcon(IconId::Import, p.text_secondary, 13, 1.55));
        if (catalogFooter) {
            catalogFooter->setStyleSheet(
                QStringLiteral("QFrame#catalogFooter { background:transparent; "
                               "border-top:1px solid %1; }")
                    .arg(p.border_hairline.name()));
        }
        if (engineStatusDot) {
            engineStatusDot->setStyleSheet(
                QStringLiteral("background:%1; border-radius:3.5px;").arg(p.semantic_added.name()));
        }
        if (engineStatusText) {
            engineStatusText->setStyleSheet(
                QStringLiteral("color:%1; font-size:11px; background:transparent;")
                    .arg(p.text_muted.name()));
        }

        // 高颜值空态欢迎画布
        if (welcomeBrandMark) {
            welcomeBrandMark->setPixmap(renderBrandMark(56, dark));
        }
        if (welcomeSubLabel) {
            welcomeSubLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:13px; background:transparent;")
                    .arg(p.text_secondary.name()));
        }
        if (welcomeCloudIcon) {
            welcomeCloudIcon->setPixmap(renderIconPixmap(IconId::UploadCloud, p.accent, 28, 1.5));
        }
        if (welcomeDropZone) {
            const QString dzBg = dark ? QStringLiteral("#151923") : QStringLiteral("#F9FAFC");
            const QString dzHover = dark ? QStringLiteral("#191F2D") : QStringLiteral("#F3F6FC");
            welcomeDropZone->setStyleSheet(
                QStringLiteral("QFrame#welcomeDropZone { background:%1; border:1.5px dashed %2; "
                               "border-radius:14px; }\n"
                               "QFrame#welcomeDropZone:hover { background:%3; border-color:%4; }")
                    .arg(dzBg, p.border_strong.name(), dzHover, p.accent.name()));
        }
        if (welcomeDropHint) {
            welcomeDropHint->setStyleSheet(
                QStringLiteral("color:%1; font-size:13px; font-weight:500; background:transparent;")
                    .arg(p.text_primary.name()));
        }
        if (welcomeFormatsLabel) {
            welcomeFormatsLabel->setStyleSheet(
                QStringLiteral("color:%1; font-size:11px; background:transparent;")
                    .arg(p.text_muted.name()));
        }
        if (welcomeImportBtn) {
            welcomeImportBtn->setIcon(
                renderIcon(IconId::Import, studio::primaryButtonFgColor(), 14, 1.65));
        }
        if (welcomeFolderBtn) {
            welcomeFolderBtn->setIcon(renderIcon(IconId::FolderOpen, p.text_secondary, 14, 1.55));
        }
        if (welcomeOpenBtn) {
            welcomeOpenBtn->setIcon(renderIcon(IconId::Database, p.text_secondary, 14, 1.55));
        }
        if (welcomeSqlBtn) {
            welcomeSqlBtn->setIcon(renderIcon(IconId::SqlTerminal, p.text_secondary, 14, 1.55));
        }

        // 状态栏
        statusMetricsLabel->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; background:transparent;")
                .arg(p.text_secondary.name()));
        statusSelectionLabel->setStyleSheet(
            QStringLiteral("color:%1; font-size:12px; background:transparent;")
                .arg(p.text_primary.name()));
        cancelQueryBtn->setIcon(renderIcon(IconId::Stop, p.semantic_removed, 11, 1.7));

        catalogTree->viewport()->update();
    }

    int findLastEnabledAggregateStep(const PipelineDef& pipe, int upTo) const {
        int limit = std::min(upTo, static_cast<int>(pipe.steps.size()) - 1);
        for (int i = limit; i >= 0; --i) {
            const auto& st = pipe.steps[static_cast<size_t>(i)];
            if (st.enabled && st.kind == StepKind::AggregatePivot) {
                return i;
            }
        }
        return -1;
    }

    StepEditorContext makeStepEditorContext(int upToStepBeforeEdit) {
        StepEditorContext ctx;
        ctx.engine = engine;
        ctx.compiler = compiler;
        ctx.catalogRelations = relations;

        auto* sheet = activeSheet();
        if (!sheet || !compiler || !engine) return ctx;

        auto comp = compiler->compile(sheet->pipeline, upToStepBeforeEdit);
        if (comp.has_value()) {
            ctx.prevStepSql = studio::toQ(comp->sql);
            auto desc = engine->describe_sql(comp->sql);
            if (desc.has_value()) {
                ctx.inputColumns = std::move(desc.value());
            }
        }
        if (ctx.inputColumns.empty()) {
            ctx.inputColumns = activeColumns;
        }
        return ctx;
    }

    void triggerBriefProfileAsync(const QString& sql) {
        if (!engine || sql.trimmed().isEmpty()) return;
        const uint64_t gen = profileGen.fetch_add(1) + 1;
        joinProfileWorker();

        const std::string stdSql = studio::toStd(sql);
        profileWorker = std::thread([this, gen, stdSql]() {
            auto res = engine->profile_columns_brief(stdSql, 48);
            QMetaObject::invokeMethod(
                q,
                [this, gen, res = std::move(res)]() mutable {
                    if (profileGen.load() != gen) return;
                    if (res.has_value() && dataGrid) {
                        dataGrid->setColumnProfiles(res.value());
                    }
                },
                Qt::QueuedConnection);
        });
    }

    void rebuildCatalogTree() {
        catalogTree->clear();

        auto makeGroup = [&](const QString& title, int count) {
            auto* g = new QTreeWidgetItem(catalogTree);
            g->setText(0, title);
            g->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Group));
            g->setData(0, kRoleCount, count);
            g->setFlags(g->flags() & ~Qt::ItemIsSelectable);
            g->setExpanded(true);
            return g;
        };

        std::vector<RelationInfo> managed;
        std::vector<RelationInfo> external;
        for (const auto& r : relations) {
            if (r.kind == RelationKind::ExternalView) external.push_back(r);
            else managed.push_back(r);
        }

        auto* gManaged = makeGroup(QStringLiteral("托管数据表"), static_cast<int>(managed.size()));
        for (const auto& r : managed) {
            auto* it = new QTreeWidgetItem(gManaged);
            it->setText(0, studio::toQ(r.name));
            QString meta;
            if (r.estimated_rows >= 0) {
                meta = QStringLiteral("%1行").arg(studio::formatGroupedInt(r.estimated_rows));
            } else if (r.column_count > 0) {
                meta = QStringLiteral("%1列").arg(r.column_count);
            }
            it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Table));
            it->setData(0, kRoleId, studio::toQ(r.name));
            it->setData(0, kRoleMeta, meta);
            it->setToolTip(
                0, QStringLiteral("%1（%2 行 · %3 列）")
                       .arg(studio::toQ(r.name))
                       .arg(r.estimated_rows >= 0 ? studio::formatGroupedInt(r.estimated_rows)
                                                  : QStringLiteral("?"))
                       .arg(r.column_count));
        }

        auto* gExt = makeGroup(QStringLiteral("外部链接视图"), static_cast<int>(external.size()));
        for (const auto& r : external) {
            auto* it = new QTreeWidgetItem(gExt);
            it->setText(0, studio::toQ(r.name));
            it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::ExternalView));
            it->setData(0, kRoleId, studio::toQ(r.name));
            it->setData(0, kRoleMeta, QStringLiteral("%1列").arg(r.column_count));
            it->setToolTip(0, studio::toQ(r.source_path));
        }

        auto* gSheets = makeGroup(QStringLiteral("分析工作表"), static_cast<int>(state.sheets.size()));
        for (const auto& s : state.sheets) {
            auto* it = new QTreeWidgetItem(gSheets);
            const bool isCur = (s.id == state.active_sheet_id);
            it->setText(0, studio::toQ(s.name));
            it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Sheet));
            it->setData(0, kRoleId, studio::toQ(s.id));
            it->setData(0, kRoleMeta, QStringLiteral("%1步").arg(s.pipeline.steps.size()));
            it->setData(0, kRoleActive, isCur);
            if (isCur) {
                catalogTree->setCurrentItem(it);
            }
        }

        auto* gHier =
            makeGroup(QStringLiteral("维度层级"), static_cast<int>(state.hierarchies.size()));
        for (const auto& h : state.hierarchies) {
            auto* it = new QTreeWidgetItem(gHier);
            it->setText(0, studio::toQ(h.name));
            it->setData(0, kRoleKind, static_cast<int>(CatalogItemKind::Hierarchy));
            it->setData(0, kRoleId, studio::toQ(h.id));
            it->setData(0, kRoleMeta, QStringLiteral("%1级").arg(h.levels.size()));
        }
    }

    void executeActiveSheet() {
        auto* sheet = activeSheet();
        if (!sheet || !compiler || !engine) {
            analysisStack->setCurrentIndex(0);
            pipelinePanel->clear();
            activeCompiledSql.clear();
            return;
        }

        analysisStack->setCurrentIndex(1);
        const int stepCount = static_cast<int>(sheet->pipeline.steps.size());
        const int rawPreview = sheet->view_state.active_preview_step;
        int compileCutoff = stepCount - 1;
        int panelPreviewState = PipelinePanel::kPreviewAllSteps;
        bool isTimeTravel = false;

        if (rawPreview == PipelinePanel::kPreviewSourceOnly) {
            compileCutoff = -1;
            panelPreviewState = PipelinePanel::kPreviewSourceOnly;
            isTimeTravel = (stepCount > 0);
        } else if (rawPreview >= 0 && rawPreview < stepCount) {
            compileCutoff = rawPreview;
            panelPreviewState = rawPreview;
            isTimeTravel = (rawPreview < stepCount - 1);
        } else {
            compileCutoff = stepCount - 1;
            panelPreviewState = (stepCount > 0) ? (stepCount - 1) : PipelinePanel::kPreviewSourceOnly;
            isTimeTravel = false;
        }

        auto compRes = compiler->compile(sheet->pipeline, compileCutoff);
        if (!compRes.has_value()) {
            statusMetricsLabel->setText(
                QStringLiteral("步骤编译失败: %1").arg(studio::toQ(compRes.error().full_message())));
            return;
        }
        QString compiledSql = studio::toQ(compRes->sql);

        if (isTimeTravel) {
            QString lbl = (compileCutoff < 0)
                              ? QStringLiteral("原始表 %1").arg(studio::toQ(sheet->pipeline.source_relation))
                              : QStringLiteral("第 %1 步: %2")
                                    .arg(compileCutoff + 1)
                                    .arg(studio::toQ(sheet->pipeline.steps[static_cast<size_t>(compileCutoff)].label));
            drillBar->setTimeTravelBanner(true, lbl);
        } else {
            drillBar->setTimeTravelBanner(false);
        }

        std::vector<DimensionHierarchy> matchingHiers;
        for (const auto& h : state.hierarchies) {
            if (h.source_relation.empty() || h.source_relation == sheet->pipeline.source_relation) {
                matchingHiers.push_back(h);
            }
        }
        drillBar->setHierarchies(matchingHiers, studio::toQ(sheet->drill_state.hierarchy_id));

        std::optional<DimensionHierarchy> activeHier;
        if (sheet->drill_state.active && !sheet->drill_state.hierarchy_id.empty()) {
            if (auto* h = findHierarchy(sheet->drill_state.hierarchy_id)) {
                activeHier = *h;
            }
        }
        drillBar->setDrillState(activeHier, sheet->drill_state);

        QString sqlToRun = compiledSql;
        const int aggIdx = findLastEnabledAggregateStep(sheet->pipeline, compileCutoff);
        bool hierarchyMode = false;

        if (inDrillThrough && !activeDrillThroughSql.isEmpty()) {
            sqlToRun = activeDrillThroughSql;
        } else if (activeHier.has_value()) {
            auto hSql = compiler->compile_hierarchy_drill(sheet->pipeline, aggIdx, *activeHier,
                                                          sheet->drill_state);
            if (hSql.has_value()) {
                sqlToRun = studio::toQ(hSql.value());
                hierarchyMode = true;
            }
        }

        activeCompiledSql = sqlToRun;
        pipelinePanel->setPipeline(sheet->pipeline, panelPreviewState, sqlToRun);

        dataGrid->setFrozenColumnCount(sheet->view_state.frozen_columns);
        dataGrid->setDrillEnabled(!inDrillThrough && (aggIdx >= 0 || hierarchyMode), hierarchyMode);
        dataGrid->setQuery(sqlToRun, QStringLiteral("sheet_%1").arg(studio::toQ(sheet->id)));

        drillBar->setChartChecked(sheet->view_state.show_chart);
        chartWidget->setVisible(sheet->view_state.show_chart);
        if (auto desc = engine->describe_sql(studio::toStd(sqlToRun)); desc.has_value()) {
            activeColumns = std::move(desc.value());
            if (sheet->view_state.show_chart) {
                chartWidget->setSourceQuery(sqlToRun, activeColumns);
                chartWidget->setChartSpec(sheet->view_state.chart);
                chartWidget->refresh();
            }
        }
    }

    void applyQuickFilter(const QString& column, FilterOp op, const QStringList& values) {
        auto* s = activeSheet();
        if (!s) return;
        FilterNode cond;
        cond.is_group = false;
        cond.column = studio::toStd(column);
        cond.op = op;
        cond.value_type = "text";
        for (const auto& c : activeColumns) {
            if (studio::toQ(c.name) == column) {
                cond.value_type = studio::toStd(studio::valueTypeFromCategory(c.category));
                break;
            }
        }
        if (studio::filterOpIsList(op)) {
            for (const QString& v : values) cond.values.push_back(studio::toStd(v));
        } else if (studio::filterOpNeedsTwoValues(op) && values.size() >= 2) {
            cond.value = studio::toStd(values[0]);
            cond.value2 = studio::toStd(values[1]);
        } else if (!values.isEmpty()) {
            cond.value = studio::toStd(values[0]);
        }
        FilterSpec spec;
        spec.root = FilterNode::make_group(LogicOp::And, false);
        spec.root.children.push_back(std::move(cond));

        PipelineStep step;
        step.id = generate_id("stp");
        step.kind = StepKind::Filter;
        step.label = studio::toStd(QStringLiteral("筛选 %1").arg(column));
        step.enabled = true;
        step.spec = std::move(spec);
        q->appendStepToActiveSheet(step);
    }

    void openHierarchyManager() {
        auto* sheet = activeSheet();
        QString srcRel = sheet ? studio::toQ(sheet->pipeline.source_relation) : QString();
        std::vector<ColumnSchema> cols = activeColumns;
        if (engine && !srcRel.isEmpty()) {
            if (auto d = engine->describe_sql("SELECT * FROM " + quote_ident(studio::toStd(srcRel)) +
                                              " LIMIT 0");
                d.has_value()) {
                cols = std::move(d.value());
            }
        }
        HierarchyEditorDialog dlg(srcRel, cols, state.hierarchies, q);
        if (dlg.exec() == QDialog::Accepted) {
            state.hierarchies = dlg.hierarchies();
            markDirty();
            rebuildCatalogTree();
            if (sheet) executeActiveSheet();
        }
    }

    void materializeActiveSheet(bool asView) {
        auto* sheet = activeSheet();
        if (!sheet || !engine || activeCompiledSql.isEmpty()) return;
        bool ok = false;
        QString defaultName =
            studio::toQ(sanitize_table_name(sheet->name + (asView ? "_view" : "_table")));
        QString raw = QInputDialog::getText(
            q, asView ? QStringLiteral("保存为 DuckDB 视图") : QStringLiteral("物化为 DuckDB 托管表"),
            QStringLiteral("请输入目标%1名称：").arg(asView ? QStringLiteral("视图") : QStringLiteral("数据表")),
            QLineEdit::Normal, defaultName, &ok);
        if (!ok || raw.trimmed().isEmpty()) return;

        const std::string safeName = sanitize_table_name(studio::toStd(raw.trimmed()));
        const std::string ddl =
            (asView ? "CREATE OR REPLACE VIEW " : "CREATE OR REPLACE TABLE ") +
            quote_ident(safeName) + " AS " + studio::toStd(activeCompiledSql);
        auto res = engine->execute_ddl(ddl);
        if (!res.has_value()) {
            QMessageBox::warning(q, QStringLiteral("操作失败"),
                                 studio::toQ(res.error().full_message()));
            return;
        }
        markDirty();
        q->refreshCatalog();
        statusMetricsLabel->setText(
            QStringLiteral("已生成%1 \"%2\"")
                .arg(asView ? QStringLiteral("视图") : QStringLiteral("托管表"),
                     studio::toQ(safeName)));
    }

    void branchActiveSheet(int upToStep) {
        auto* cur = activeSheet();
        if (!cur) return;
        SheetDef copy;
        copy.id = generate_id("sheet");
        copy.name = cur->name + " (分支)";
        copy.pipeline.version = cur->pipeline.version;
        copy.pipeline.source_relation = cur->pipeline.source_relation;
        int limit = std::min(upToStep, static_cast<int>(cur->pipeline.steps.size()) - 1);
        for (int i = 0; i <= limit; ++i) {
            PipelineStep st = cur->pipeline.steps[static_cast<size_t>(i)];
            st.id = generate_id("stp");
            copy.pipeline.steps.push_back(std::move(st));
        }
        copy.sort_order = static_cast<int32_t>(state.sheets.size());
        const std::string newId = copy.id;
        state.sheets.push_back(std::move(copy));
        inDrillThrough = false;
        activeDrillThroughSql.clear();
        drillBar->setDrillThroughBanner(false);
        markDirty();
        q->activateSheet(studio::toQ(newId));
    }

    void showCatalogContextMenu(const QPoint& pos) {
        auto* item = catalogTree->itemAt(pos);
        QMenu menu(q);
        if (!item) {
            auto* actImport = menu.addAction(QStringLiteral("导入数据…"));
            auto* actHier = menu.addAction(QStringLiteral("管理维度层级…"));
            connect(actImport, &QAction::triggered, q, [this]() { q->openImportWizard(); });
            connect(actHier, &QAction::triggered, q, [this]() { openHierarchyManager(); });
            menu.exec(catalogTree->viewport()->mapToGlobal(pos));
            return;
        }

        const auto kind = static_cast<CatalogItemKind>(item->data(0, kRoleKind).toInt());
        const QString id = item->data(0, kRoleId).toString();

        if (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView) {
            auto* actNewSheet = menu.addAction(QStringLiteral("新建分析工作表"));
            auto* actSql = menu.addAction(QStringLiteral("在 SQL 工作台查询"));
            auto* actDiff = menu.addAction(QStringLiteral("设为表对比基准表"));
            auto* actExport = menu.addAction(QStringLiteral("导出此表数据…"));
            menu.addSeparator();
            auto* actDrop = menu.addAction(QStringLiteral("删除此表 / 视图"));

            connect(actNewSheet, &QAction::triggered, q,
                    [this, id]() { q->createSheetFromRelation(id); });
            connect(actSql, &QAction::triggered, q, [this, id]() {
                sqlWorkbench->openSqlInNewTab(
                    id, QStringLiteral("SELECT *\nFROM %1\nLIMIT 200;")
                            .arg(studio::toQ(quote_ident(studio::toStd(id)))));
                q->switchViewMode(1);
            });
            connect(actDiff, &QAction::triggered, q, [this, id]() {
                TableDiffSpec sp = tableDiffView->currentSpec();
                sp.left_relation = studio::toStd(id);
                tableDiffView->setSpec(sp);
                q->switchViewMode(2);
            });
            connect(actExport, &QAction::triggered, q, [this, id]() {
                ExportDialog dlg(ingest,
                                 QStringLiteral("SELECT * FROM %1")
                                     .arg(studio::toQ(quote_ident(studio::toStd(id)))),
                                 id, q);
                dlg.exec();
            });
            connect(actDrop, &QAction::triggered, q, [this, id, kind]() {
                if (!engine) return;
                const bool isView = (kind == CatalogItemKind::ExternalView);
                std::string ddl = (isView ? "DROP VIEW IF EXISTS " : "DROP TABLE IF EXISTS ") +
                                  quote_ident(studio::toStd(id));
                auto res = engine->execute_ddl(ddl);
                if (!res.has_value()) {
                    res = engine->execute_ddl("DROP VIEW IF EXISTS " +
                                              quote_ident(studio::toStd(id)));
                }
                if (res.has_value()) {
                    markDirty();
                    q->refreshCatalog();
                } else {
                    QMessageBox::warning(q, QStringLiteral("删除失败"),
                                         studio::toQ(res.error().full_message()));
                }
            });
        } else if (kind == CatalogItemKind::Sheet) {
            auto* actOpen = menu.addAction(QStringLiteral("打开工作表"));
            auto* actBranch = menu.addAction(QStringLiteral("复制分支工作表"));
            auto* actRename = menu.addAction(QStringLiteral("重命名…"));
            menu.addSeparator();
            auto* actMatTable = menu.addAction(QStringLiteral("物化为 DuckDB 托管表…"));
            auto* actMatView = menu.addAction(QStringLiteral("保存为 DuckDB 视图…"));
            auto* actExport = menu.addAction(QStringLiteral("导出当前结果…"));
            menu.addSeparator();
            auto* actDel = menu.addAction(QStringLiteral("删除工作表"));

            connect(actOpen, &QAction::triggered, q, [this, id]() { q->activateSheet(id); });
            connect(actBranch, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                if (auto* s = activeSheet()) {
                    branchActiveSheet(static_cast<int>(s->pipeline.steps.size()) - 1);
                }
            });
            connect(actRename, &QAction::triggered, q, [this, id]() {
                for (auto& s : state.sheets) {
                    if (studio::toQ(s.id) == id) {
                        bool ok = false;
                        QString nm = QInputDialog::getText(
                            q, QStringLiteral("重命名分析工作表"), QStringLiteral("工作表名称："),
                            QLineEdit::Normal, studio::toQ(s.name), &ok);
                        if (ok && !nm.trimmed().isEmpty()) {
                            s.name = studio::toStd(nm.trimmed());
                            markDirty();
                            rebuildCatalogTree();
                        }
                        break;
                    }
                }
            });
            connect(actMatTable, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                materializeActiveSheet(false);
            });
            connect(actMatView, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                materializeActiveSheet(true);
            });
            connect(actExport, &QAction::triggered, q, [this, id]() {
                q->activateSheet(id);
                q->openExportDialog();
            });
            connect(actDel, &QAction::triggered, q, [this, id]() {
                const std::string sid = studio::toStd(id);
                std::erase_if(state.sheets, [&](const SheetDef& s) { return s.id == sid; });
                if (state.active_sheet_id == sid) {
                    state.active_sheet_id = state.sheets.empty() ? "" : state.sheets.front().id;
                }
                markDirty();
                rebuildCatalogTree();
                executeActiveSheet();
            });
        } else if (kind == CatalogItemKind::Hierarchy) {
            auto* actEdit = menu.addAction(QStringLiteral("编辑维度层级…"));
            auto* actApply = menu.addAction(QStringLiteral("应用到当前工作表"));
            auto* actDel = menu.addAction(QStringLiteral("删除此层级"));
            connect(actEdit, &QAction::triggered, q, [this]() { openHierarchyManager(); });
            connect(actApply, &QAction::triggered, q, [this, id]() {
                if (auto* s = activeSheet()) {
                    s->drill_state = DrillState{true, studio::toStd(id), 0, {}};
                    inDrillThrough = false;
                    drillBar->setDrillThroughBanner(false);
                    markDirty();
                    executeActiveSheet();
                }
            });
            connect(actDel, &QAction::triggered, q, [this, id]() {
                const std::string hid = studio::toStd(id);
                std::erase_if(state.hierarchies,
                              [&](const DimensionHierarchy& h) { return h.id == hid; });
                markDirty();
                rebuildCatalogTree();
                if (activeSheet()) executeActiveSheet();
            });
        } else {
            auto* actHier = menu.addAction(QStringLiteral("管理维度层级…"));
            connect(actHier, &QAction::triggered, q, [this]() { openHierarchyManager(); });
        }

        if (!menu.isEmpty()) {
            menu.exec(catalogTree->viewport()->mapToGlobal(pos));
        }
    }

    std::vector<PaletteCommand> buildPaletteCommands() {
        std::vector<PaletteCommand> cmds;
        cmds.push_back({QStringLiteral("import_data"), QStringLiteral("数据"),
                        QStringLiteral("导入数据（文件或文件夹批量合并）"),
                        QStringLiteral("CSV / Excel / Parquet / JSON / SQLite / DuckDB"),
                        QStringLiteral("⌘I"), QStringLiteral("import csv xlsx parquet"),
                        [this]() { q->openImportWizard(); }, IconId::Import});
        cmds.push_back({QStringLiteral("open_ws"), QStringLiteral("工程"),
                        QStringLiteral("打开 .aurrydb 分析工程文件"), QString(),
                        QStringLiteral("⌘O"), QStringLiteral("open project workspace"),
                        [this]() {
                            QString path = QFileDialog::getOpenFileName(
                                q, QStringLiteral("打开 Aurry 工程"), QDir::homePath(),
                                QStringLiteral("Aurry 工程 (*.aurrydb);;所有文件 (*)"));
                            if (!path.isEmpty()) q->openWorkspaceFile(path);
                        },
                        IconId::FolderOpen});
        cmds.push_back({QStringLiteral("save_ws"), QStringLiteral("工程"),
                        QStringLiteral("保存当前工作区 (.aurrydb)"), QString(),
                        QStringLiteral("⌘S"), QStringLiteral("save workspace"),
                        [this]() { q->saveWorkspace(); }, IconId::Save});
        cmds.push_back({QStringLiteral("export_cur"), QStringLiteral("导出"),
                        QStringLiteral("导出当前结果集或 SQL 脚本"),
                        QStringLiteral("CSV / XLSX / Parquet / JSON / SQL"),
                        QStringLiteral("⌘E"), QStringLiteral("export csv xlsx"),
                        [this]() { q->openExportDialog(); }, IconId::Export});
        cmds.push_back({QStringLiteral("view_analysis"), QStringLiteral("视图"),
                        QStringLiteral("切换到：数据分析工作表"), QString(),
                        QStringLiteral("⌘1"), QStringLiteral("analysis grid pipeline"),
                        [this]() { q->switchViewMode(0); }, IconId::Table});
        cmds.push_back({QStringLiteral("view_sql"), QStringLiteral("视图"),
                        QStringLiteral("切换到：多标签 SQL 工作台"), QString(),
                        QStringLiteral("⌘2"), QStringLiteral("sql ide workbench"),
                        [this]() { q->switchViewMode(1); }, IconId::SqlTerminal});
        cmds.push_back({QStringLiteral("view_diff"), QStringLiteral("视图"),
                        QStringLiteral("切换到：通用表对比视图"), QString(),
                        QStringLiteral("⌘3"), QStringLiteral("table diff compare"),
                        [this]() { q->switchViewMode(2); }, IconId::TableDiff});
        cmds.push_back({QStringLiteral("toggle_theme"), QStringLiteral("外观"),
                        QStringLiteral("切换浅色 (Porcelain) / 深色 (Slate) 主题"), QString(),
                        QStringLiteral("⌘⇧D"), QStringLiteral("theme dark light"),
                        [this]() { q->toggleTheme(); },
                        ThemeManager::instance().mode() == ThemeMode::Dark ? IconId::Sun
                                                                           : IconId::Moon});
        cmds.push_back({QStringLiteral("toggle_sep"), QStringLiteral("外观"),
                        QStringLiteral("切换数值千分位分隔符显示"), QString(), QString(),
                        QStringLiteral("thousand separator number format"),
                        [this]() { q->setThousandSeparatorEnabled(!state.thousand_sep_enabled); },
                        IconId::Sliders});
        cmds.push_back({QStringLiteral("manage_hier"), QStringLiteral("钻取"),
                        QStringLiteral("管理维度层级（多列路径 / 日期年季月日）"), QString(),
                        QString(), QStringLiteral("hierarchy drill down roll up"),
                        [this]() { openHierarchyManager(); }, IconId::Hierarchy});

        if (activeSheet()) {
            const StepKind allKinds[] = {
                StepKind::ColumnOps,      StepKind::Filter,       StepKind::ComputeWindow,
                StepKind::AggregatePivot, StepKind::JoinSetOp,    StepKind::DedupeSample,
                StepKind::SortSlice,      StepKind::RawSql,
            };
            for (StepKind k : allKinds) {
                const QString lbl = studio::toQ(step_kind_label_zh(k));
                cmds.push_back({QStringLiteral("step_%1").arg(static_cast<int>(k)),
                                QStringLiteral("步骤"),
                                QStringLiteral("添加步骤：%1").arg(lbl),
                                QStringLiteral("向当前工作表流水线追加步骤"), QString(),
                                QStringLiteral("step add ") + lbl,
                                [this, k]() {
                                    q->switchViewMode(0);
                                    auto* s = activeSheet();
                                    if (!s) return;
                                    auto ctx = makeStepEditorContext(
                                        static_cast<int>(s->pipeline.steps.size()) - 1);
                                    if (auto st = editStepDialog(k, nullptr, ctx, q)) {
                                        q->appendStepToActiveSheet(*st);
                                    }
                                },
                                studio::iconForStepKind(k)});
            }
        }

        for (const auto& r : relations) {
            const QString rName = studio::toQ(r.name);
            cmds.push_back({QStringLiteral("rel_%1").arg(rName), QStringLiteral("数据表"),
                            QStringLiteral("分析数据表：%1").arg(rName),
                            QStringLiteral("新建工作表并打开此表"), QString(),
                            QStringLiteral("table relation ") + rName,
                            [this, rName]() {
                                q->switchViewMode(0);
                                q->createSheetFromRelation(rName);
                            },
                            r.kind == RelationKind::ExternalView ? IconId::ExternalView
                                                                 : IconId::Table});
        }

        for (const auto& s : state.sheets) {
            const QString sid = studio::toQ(s.id);
            const QString sname = studio::toQ(s.name);
            cmds.push_back({QStringLiteral("sheet_%1").arg(sid), QStringLiteral("工作表"),
                            QStringLiteral("切换工作表：%1").arg(sname),
                            QStringLiteral("源表: %1 · %2 步")
                                .arg(studio::toQ(s.pipeline.source_relation))
                                .arg(s.pipeline.steps.size()),
                            QString(), QStringLiteral("sheet ") + sname,
                            [this, sid]() {
                                q->switchViewMode(0);
                                q->activateSheet(sid);
                            },
                            IconId::Sheet});
        }
        return cmds;
    }
};

// ============================================================================
// MainWindow 构造与 Aurry Studio v2 完整装配
// ============================================================================

MainWindow::MainWindow(IQueryEngine* engine,
                       IPipelineCompiler* compiler,
                       IIngestService* ingest,
                       QWidget* parent)
    : QMainWindow(parent), d_(std::make_unique<Impl>()) {
    d_->q = this;
    d_->engine = engine;
    d_->compiler = compiler;
    d_->ingest = ingest;

    setAcceptDrops(true);
    resize(1440, 900);
    setMinimumSize(1024, 660);

    auto* root = new QWidget(this);
    auto* rootLay = new QVBoxLayout(root);
    rootLay->setContentsMargins(0, 0, 0, 0);
    rootLay->setSpacing(0);

    // =========================================================================
    // 1. macOS Sonoma 级 48px 一体化顶栏
    // =========================================================================
    d_->topBar = new QWidget(root);
    d_->topBar->setObjectName(QStringLiteral("studioTopBar"));
    d_->topBar->setFixedHeight(48);
    auto* topLay = new QHBoxLayout(d_->topBar);
    topLay->setContentsMargins(14, 0, 14, 0);
    topLay->setSpacing(8);

    d_->brandIcon = new QLabel(d_->topBar);
    d_->brandIcon->setFixedSize(26, 26);
    d_->brandIcon->setAlignment(Qt::AlignCenter);

    d_->brandTitle = new QLabel(QStringLiteral("Aurry"), d_->topBar);
    d_->brandSlash = new QLabel(QStringLiteral("/"), d_->topBar);

    d_->workspacePillBtn = new QPushButton(QStringLiteral("临时工作区"), d_->topBar);
    d_->workspacePillBtn->setObjectName(QStringLiteral("workspacePillBtn"));
    d_->workspacePillBtn->setToolTip(QStringLiteral("当前工作区工程（点击保存）"));

    d_->dirtyDot = new QLabel(d_->topBar);
    d_->dirtyDot->setFixedSize(6, 6);
    d_->dirtyDot->setToolTip(QStringLiteral("存在未保存的更改"));
    d_->dirtyDot->setVisible(false);

    // 中间：柔和凹槽胶囊分段切换器（数据分析 | SQL 工作台 | 表对比）
    auto* segHost = new QWidget(d_->topBar);
    segHost->setObjectName(QStringLiteral("segmentedHost"));
    segHost->setFixedHeight(34);
    auto* segLay = new QHBoxLayout(segHost);
    segLay->setContentsMargins(3, 3, 3, 3);
    segLay->setSpacing(2);

    d_->viewModeGroup = new QButtonGroup(this);
    d_->viewModeGroup->setExclusive(true);

    auto makeSegBtn = [&](const QString& txt, int id) {
        auto* b = new QPushButton(txt, segHost);
        b->setCheckable(true);
        b->setProperty("segment", true);
        b->setIconSize(QSize(14, 14));
        d_->viewModeGroup->addButton(b, id);
        segLay->addWidget(b);
        return b;
    };
    d_->modeAnalysisBtn = makeSegBtn(QStringLiteral("数据分析"), 0);
    d_->modeSqlBtn = makeSegBtn(QStringLiteral("SQL 工作台"), 1);
    d_->modeDiffBtn = makeSegBtn(QStringLiteral("表对比"), 2);
    d_->modeAnalysisBtn->setChecked(true);

    // 右侧：Ghost 打开/保存 + Raycast 搜索命令胶囊 + 深炭墨主行动按钮 + 纯图标主题切换
    d_->openWsBtn = new QPushButton(QStringLiteral("打开"), d_->topBar);
    d_->openWsBtn->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(d_->openWsBtn, "ghost");
    d_->openWsBtn->setToolTip(QStringLiteral("打开 .aurrydb 工程文件 (⌘O)"));

    d_->saveWsBtn = new QPushButton(QStringLiteral("保存"), d_->topBar);
    d_->saveWsBtn->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(d_->saveWsBtn, "ghost");
    d_->saveWsBtn->setToolTip(QStringLiteral("保存工作区到 .aurrydb (⌘S)"));

    d_->cmdPaletteBtn = new QPushButton(d_->topBar);
    d_->cmdPaletteBtn->setObjectName(QStringLiteral("cmdPalettePill"));
    d_->cmdPaletteBtn->setFixedSize(196, 30);
    d_->cmdPaletteBtn->setToolTip(QStringLiteral("打开全局命令面板 (⌘K / Ctrl+K)"));
    auto* cmdLay = new QHBoxLayout(d_->cmdPaletteBtn);
    cmdLay->setContentsMargins(9, 0, 7, 0);
    cmdLay->setSpacing(6);
    d_->cmdSearchIcon = new QLabel(d_->cmdPaletteBtn);
    d_->cmdSearchIcon->setFixedSize(14, 14);
    d_->cmdSearchIcon->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* cmdText = new QLabel(QStringLiteral("搜索命令或表…"), d_->cmdPaletteBtn);
    cmdText->setProperty("secondary", true);
    cmdText->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* cmdKbd = new QLabel(QStringLiteral("⌘K"), d_->cmdPaletteBtn);
    cmdKbd->setProperty("kbd", true);
    cmdKbd->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    cmdLay->addWidget(d_->cmdSearchIcon);
    cmdLay->addWidget(cmdText, 1);
    cmdLay->addWidget(cmdKbd);

    d_->importBtn = new QPushButton(QStringLiteral("导入数据"), d_->topBar);
    d_->importBtn->setIconSize(QSize(13, 13));
    studio::applyButtonVariant(d_->importBtn, "primary");
    d_->importBtn->setToolTip(
        QStringLiteral("导入 CSV / Excel / Parquet / JSON / SQLite / DuckDB 或文件夹 (⌘I)"));

    d_->themeToggleBtn = new QPushButton(d_->topBar);
    d_->themeToggleBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->themeToggleBtn->setFixedSize(30, 30);
    d_->themeToggleBtn->setIconSize(QSize(15, 15));
    d_->themeToggleBtn->setToolTip(QStringLiteral("切换 Porcelain 浅色 / Slate 深色主题 (⌘⇧D)"));

    topLay->addWidget(d_->brandIcon);
    topLay->addWidget(d_->brandTitle);
    topLay->addWidget(d_->brandSlash);
    topLay->addWidget(d_->workspacePillBtn);
    topLay->addWidget(d_->dirtyDot);
    topLay->addStretch(1);
    topLay->addWidget(segHost);
    topLay->addStretch(1);
    topLay->addWidget(d_->openWsBtn);
    topLay->addWidget(d_->saveWsBtn);
    topLay->addWidget(d_->cmdPaletteBtn);
    topLay->addWidget(d_->importBtn);
    topLay->addWidget(d_->themeToggleBtn);
    rootLay->addWidget(d_->topBar);

    // =========================================================================
    // 2. 主内容区（Flat Hairline Architecture：左侧 232px 侧栏 + 中央纯净主画布）
    // =========================================================================
    auto* bodySplitter = new QSplitter(Qt::Horizontal, root);
    bodySplitter->setHandleWidth(1);

    // 左侧数据目录（零外框、自定义 Delegate + 底部引擎状态脚标）
    d_->catalogPanel = new QWidget(bodySplitter);
    d_->catalogPanel->setObjectName(QStringLiteral("catalogPanel"));
    d_->catalogPanel->setMinimumWidth(216);
    d_->catalogPanel->setMaximumWidth(320);
    auto* catLay = new QVBoxLayout(d_->catalogPanel);
    catLay->setContentsMargins(8, 12, 8, 8);
    catLay->setSpacing(6);

    auto* catHdr = new QHBoxLayout();
    catHdr->setContentsMargins(6, 0, 2, 2);
    catHdr->setSpacing(4);
    auto* catTitle = new QLabel(QStringLiteral("数据目录"), d_->catalogPanel);
    catTitle->setFont(ThemeManager::instance().uiFont(12, true));
    d_->newHierBtn = new QPushButton(d_->catalogPanel);
    d_->newHierBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->newHierBtn->setFixedSize(26, 26);
    d_->newHierBtn->setIconSize(QSize(14, 14));
    d_->newHierBtn->setToolTip(QStringLiteral("管理维度层级"));

    d_->refreshCatBtn = new QPushButton(d_->catalogPanel);
    d_->refreshCatBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->refreshCatBtn->setFixedSize(26, 26);
    d_->refreshCatBtn->setIconSize(QSize(14, 14));
    d_->refreshCatBtn->setToolTip(QStringLiteral("刷新数据目录"));

    catHdr->addWidget(catTitle);
    catHdr->addStretch(1);
    catHdr->addWidget(d_->newHierBtn);
    catHdr->addWidget(d_->refreshCatBtn);
    catLay->addLayout(catHdr);

    d_->catalogTree = new QTreeWidget(d_->catalogPanel);
    d_->catalogTree->setObjectName(QStringLiteral("catalogTree"));
    d_->catalogTree->setColumnCount(1);
    d_->catalogTree->setHeaderHidden(true);
    d_->catalogTree->setIndentation(0);
    d_->catalogTree->setRootIsDecorated(false);
    d_->catalogTree->setMouseTracking(true);
    d_->catalogTree->setItemDelegate(new CatalogItemDelegate(d_->catalogTree));
    d_->catalogTree->setContextMenuPolicy(Qt::CustomContextMenu);
    catLay->addWidget(d_->catalogTree, 1);

    // 侧栏底部精致离线引擎状态脚标（彻底消除左侧底部死白空白）
    d_->catalogFooter = new QFrame(d_->catalogPanel);
    d_->catalogFooter->setObjectName(QStringLiteral("catalogFooter"));
    auto* cfLay = new QHBoxLayout(d_->catalogFooter);
    cfLay->setContentsMargins(6, 10, 4, 2);
    cfLay->setSpacing(6);
    d_->engineStatusDot = new QLabel(d_->catalogFooter);
    d_->engineStatusDot->setFixedSize(7, 7);
    d_->engineStatusText = new QLabel(QStringLiteral("DuckDB 2.0 本地离线引擎"), d_->catalogFooter);
    d_->footerImportBtn = new QPushButton(d_->catalogFooter);
    d_->footerImportBtn->setObjectName(QStringLiteral("iconOnlyBtn"));
    d_->footerImportBtn->setFixedSize(24, 24);
    d_->footerImportBtn->setIconSize(QSize(13, 13));
    d_->footerImportBtn->setToolTip(QStringLiteral("快捷导入数据"));
    cfLay->addWidget(d_->engineStatusDot, 0, Qt::AlignVCenter);
    cfLay->addWidget(d_->engineStatusText, 1);
    cfLay->addWidget(d_->footerImportBtn);
    catLay->addWidget(d_->catalogFooter);

    // 中央主视图栈
    d_->mainStack = new QStackedWidget(bodySplitter);

    // --- 视图 0: 数据分析工作区 ---
    d_->analysisStack = new QStackedWidget(d_->mainStack);

    // 0.0 编辑部级高颜值空态欢迎画布
    d_->welcomeCanvas = new QWidget(d_->analysisStack);
    d_->welcomeCanvas->setObjectName(QStringLiteral("welcomeCanvas"));
    auto* wLay = new QVBoxLayout(d_->welcomeCanvas);
    wLay->setContentsMargins(48, 40, 48, 40);
    wLay->addStretch(1);

    auto* heroCol = new QVBoxLayout();
    heroCol->setSpacing(12);
    heroCol->setAlignment(Qt::AlignHCenter);

    d_->welcomeBrandMark = new QLabel(d_->welcomeCanvas);
    d_->welcomeBrandMark->setFixedSize(56, 56);
    d_->welcomeBrandMark->setAlignment(Qt::AlignCenter);

    auto* wTitle = new QLabel(QStringLiteral("开始分析任意本地数据"), d_->welcomeCanvas);
    wTitle->setFont(ThemeManager::instance().uiFont(24, true));
    wTitle->setAlignment(Qt::AlignCenter);

    d_->welcomeSubLabel = new QLabel(
        QStringLiteral("原生 DuckDB 2.0 列式引擎 · 100% 本地离线运行 · 非破坏性可视化步骤流水线"),
        d_->welcomeCanvas);
    d_->welcomeSubLabel->setAlignment(Qt::AlignCenter);

    // 雅致可点击虚线拖拽导入区
    d_->welcomeDropZone = new ClickableDropZone([this]() { openImportWizard(); }, d_->welcomeCanvas);
    d_->welcomeDropZone->setObjectName(QStringLiteral("welcomeDropZone"));
    d_->welcomeDropZone->setFixedWidth(560);
    d_->welcomeDropZone->setMinimumHeight(176);
    auto* dzLay = new QVBoxLayout(d_->welcomeDropZone);
    dzLay->setContentsMargins(32, 28, 32, 28);
    dzLay->setSpacing(10);
    dzLay->setAlignment(Qt::AlignCenter);

    d_->welcomeCloudIcon = new QLabel(d_->welcomeDropZone);
    d_->welcomeCloudIcon->setFixedSize(32, 32);
    d_->welcomeCloudIcon->setAlignment(Qt::AlignCenter);

    d_->welcomeDropHint = new QLabel(
        QStringLiteral("拖放数据文件或文件夹到此处，或点击选择本地数据"), d_->welcomeDropZone);
    d_->welcomeDropHint->setAlignment(Qt::AlignCenter);

    d_->welcomeFormatsLabel = new QLabel(
        QStringLiteral("支持 CSV · TSV · Excel (.xlsx) · Parquet · JSON / NDJSON · SQLite · DuckDB · .aurrydb 工程"),
        d_->welcomeDropZone);
    d_->welcomeFormatsLabel->setAlignment(Qt::AlignCenter);

    dzLay->addWidget(d_->welcomeCloudIcon, 0, Qt::AlignHCenter);
    dzLay->addWidget(d_->welcomeDropHint);
    dzLay->addWidget(d_->welcomeFormatsLabel);

    // 快捷动作胶囊组
    auto* wActionsRow = new QHBoxLayout();
    wActionsRow->setSpacing(10);
    wActionsRow->setAlignment(Qt::AlignCenter);

    d_->welcomeImportBtn = new QPushButton(QStringLiteral("导入文件"), d_->welcomeCanvas);
    d_->welcomeImportBtn->setIconSize(QSize(14, 14));
    studio::applyButtonVariant(d_->welcomeImportBtn, "primary");

    d_->welcomeFolderBtn = new QPushButton(QStringLiteral("批量合并文件夹"), d_->welcomeCanvas);
    d_->welcomeFolderBtn->setIconSize(QSize(14, 14));

    d_->welcomeOpenBtn = new QPushButton(QStringLiteral("打开工程"), d_->welcomeCanvas);
    d_->welcomeOpenBtn->setIconSize(QSize(14, 14));

    d_->welcomeSqlBtn = new QPushButton(QStringLiteral("打开 SQL 工作台"), d_->welcomeCanvas);
    d_->welcomeSqlBtn->setIconSize(QSize(14, 14));

    wActionsRow->addWidget(d_->welcomeImportBtn);
    wActionsRow->addWidget(d_->welcomeFolderBtn);
    wActionsRow->addWidget(d_->welcomeOpenBtn);
    wActionsRow->addWidget(d_->welcomeSqlBtn);

    auto* shortcutHint = new QLabel(
        QStringLiteral("⌘K 快速命令  ·  ⌘I 导入数据  ·  ⌘E 导出结果  ·  ⌘⇧D 切换深浅外观"),
        d_->welcomeCanvas);
    shortcutHint->setProperty("muted", true);
    shortcutHint->setAlignment(Qt::AlignCenter);

    heroCol->addWidget(d_->welcomeBrandMark, 0, Qt::AlignHCenter);
    heroCol->addWidget(wTitle);
    heroCol->addWidget(d_->welcomeSubLabel);
    heroCol->addSpacing(12);
    heroCol->addWidget(d_->welcomeDropZone, 0, Qt::AlignHCenter);
    heroCol->addSpacing(10);
    heroCol->addLayout(wActionsRow);
    heroCol->addSpacing(14);
    heroCol->addWidget(shortcutHint);

    wLay->addLayout(heroCol);
    wLay->addStretch(1);

    d_->analysisStack->addWidget(d_->welcomeCanvas);

    // 0.1 活跃工作表页（左中: DrillBar + Grid/Chart，右: 296px Timeline PipelinePanel）
    d_->sheetSplitter = new QSplitter(Qt::Horizontal, d_->analysisStack);
    d_->sheetSplitter->setHandleWidth(1);

    auto* centerCol = new QWidget(d_->sheetSplitter);
    auto* cLay = new QVBoxLayout(centerCol);
    cLay->setContentsMargins(0, 0, 0, 0);
    cLay->setSpacing(0);

    d_->drillBar = new DrillBar(centerCol);
    cLay->addWidget(d_->drillBar);

    d_->gridChartSplitter = new QSplitter(Qt::Vertical, centerCol);
    d_->gridChartSplitter->setHandleWidth(1);
    d_->dataGrid = new DataGridView(engine, d_->gridChartSplitter);
    d_->chartWidget = new ExploratoryChartWidget(engine, d_->gridChartSplitter);
    d_->chartWidget->setVisible(false);
    d_->gridChartSplitter->addWidget(d_->dataGrid);
    d_->gridChartSplitter->addWidget(d_->chartWidget);
    d_->gridChartSplitter->setStretchFactor(0, 5);
    d_->gridChartSplitter->setStretchFactor(1, 3);
    cLay->addWidget(d_->gridChartSplitter, 1);

    d_->pipelinePanel = new PipelinePanel(d_->sheetSplitter);

    d_->sheetSplitter->addWidget(centerCol);
    d_->sheetSplitter->addWidget(d_->pipelinePanel);
    d_->sheetSplitter->setStretchFactor(0, 1);
    d_->sheetSplitter->setStretchFactor(1, 0);
    d_->sheetSplitter->setSizes({904, 304});

    d_->analysisStack->addWidget(d_->sheetSplitter);
    d_->mainStack->addWidget(d_->analysisStack);

    // --- 视图 1: 多标签 SQL 工作台 ---
    d_->sqlWorkbench = new SqlWorkbench(engine, compiler, ingest, d_->mainStack);
    d_->mainStack->addWidget(d_->sqlWorkbench);

    // --- 视图 2: 通用表对比 ---
    d_->tableDiffView = new TableDiffView(engine, compiler, ingest, d_->mainStack);
    d_->mainStack->addWidget(d_->tableDiffView);

    bodySplitter->addWidget(d_->catalogPanel);
    bodySplitter->addWidget(d_->mainStack);
    bodySplitter->setStretchFactor(0, 0);
    bodySplitter->setStretchFactor(1, 1);
    bodySplitter->setSizes({232, 1208});
    rootLay->addWidget(bodySplitter, 1);

    // =========================================================================
    // 3. 底部精密状态栏
    // =========================================================================
    d_->statusBarWidget = new QWidget(root);
    d_->statusBarWidget->setObjectName(QStringLiteral("studioStatusBar"));
    d_->statusBarWidget->setFixedHeight(32);
    auto* stLay = new QHBoxLayout(d_->statusBarWidget);
    stLay->setContentsMargins(14, 0, 14, 0);
    stLay->setSpacing(10);

    d_->statusMetricsLabel = new QLabel(QStringLiteral("就绪 · 临时工作区"), d_->statusBarWidget);
    d_->cancelQueryBtn = new QPushButton(QStringLiteral("停止查询"), d_->statusBarWidget);
    d_->cancelQueryBtn->setIconSize(QSize(11, 11));
    studio::applyButtonVariant(d_->cancelQueryBtn, "danger");
    d_->cancelQueryBtn->setFixedHeight(22);
    d_->cancelQueryBtn->setVisible(false);

    d_->statusSelectionLabel = new QLabel(QStringLiteral("选区: 未选中单元格"), d_->statusBarWidget);

    d_->thousandSepBtn = new QPushButton(QStringLiteral("千分位"), d_->statusBarWidget);
    d_->thousandSepBtn->setCheckable(true);
    d_->thousandSepBtn->setChecked(true);
    d_->thousandSepBtn->setProperty("chip", true);
    d_->thousandSepBtn->setFixedHeight(22);

    stLay->addWidget(d_->statusMetricsLabel, 0, Qt::AlignVCenter);
    stLay->addWidget(d_->cancelQueryBtn, 0, Qt::AlignVCenter);
    stLay->addStretch(1);
    stLay->addWidget(d_->statusSelectionLabel, 0, Qt::AlignVCenter);
    stLay->addWidget(d_->thousandSepBtn, 0, Qt::AlignVCenter);
    rootLay->addWidget(d_->statusBarWidget);

    setCentralWidget(root);

    // =========================================================================
    // 4. 全部信号与交互连接（零死按钮）
    // =========================================================================
    connect(d_->workspacePillBtn, &QPushButton::clicked, this, [this]() { saveWorkspace(); });
    connect(d_->saveWsBtn, &QPushButton::clicked, this, [this]() { saveWorkspace(); });
    connect(d_->openWsBtn, &QPushButton::clicked, this, [this]() {
        QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("打开 Aurry 工程文件"), QDir::homePath(),
            QStringLiteral("Aurry 工程 (*.aurrydb);;所有文件 (*)"));
        if (!path.isEmpty()) openWorkspaceFile(path);
    });
    connect(d_->importBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->footerImportBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->welcomeImportBtn, &QPushButton::clicked, this, [this]() { openImportWizard(); });
    connect(d_->welcomeFolderBtn, &QPushButton::clicked, this, [this]() {
        QString dir = QFileDialog::getExistingDirectory(
            this, QStringLiteral("选择要批量合并的文件夹"), QDir::homePath());
        if (!dir.isEmpty()) openImportWizard(dir);
    });
    connect(d_->welcomeOpenBtn, &QPushButton::clicked, d_->openWsBtn, &QPushButton::click);
    connect(d_->welcomeSqlBtn, &QPushButton::clicked, this, [this]() { switchViewMode(1); });

    connect(d_->viewModeGroup, &QButtonGroup::idClicked, this, &MainWindow::switchViewMode);
    connect(d_->cmdPaletteBtn, &QPushButton::clicked, this, &MainWindow::openCommandPalette);
    connect(d_->themeToggleBtn, &QPushButton::clicked, this, &MainWindow::toggleTheme);
    connect(d_->thousandSepBtn, &QPushButton::toggled, this,
            &MainWindow::setThousandSeparatorEnabled);

    connect(d_->refreshCatBtn, &QPushButton::clicked, this, &MainWindow::refreshCatalog);
    connect(d_->newHierBtn, &QPushButton::clicked, this, [this]() { d_->openHierarchyManager(); });
    connect(d_->catalogTree, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& pos) { d_->showCatalogContextMenu(pos); });
    connect(d_->catalogTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it, int) {
        if (!it) return;
        const auto kind = static_cast<CatalogItemKind>(it->data(0, kRoleKind).toInt());
        if (kind == CatalogItemKind::Group) {
            it->setExpanded(!it->isExpanded());
            d_->catalogTree->viewport()->update();
            return;
        }
        if (kind == CatalogItemKind::Sheet) {
            switchViewMode(0);
            activateSheet(it->data(0, kRoleId).toString());
        }
    });
    connect(d_->catalogTree, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* it, int) {
                if (!it) return;
                const auto kind = static_cast<CatalogItemKind>(it->data(0, kRoleKind).toInt());
                const QString id = it->data(0, kRoleId).toString();
                if (kind == CatalogItemKind::Table || kind == CatalogItemKind::ExternalView) {
                    switchViewMode(0);
                    createSheetFromRelation(id);
                } else if (kind == CatalogItemKind::Sheet) {
                    switchViewMode(0);
                    activateSheet(id);
                } else if (kind == CatalogItemKind::Hierarchy) {
                    d_->openHierarchyManager();
                }
            });

    // DrillBar 全部信号
    connect(d_->drillBar, &DrillBar::hierarchySelected, this, [this](const QString& hierId) {
        auto* s = d_->activeSheet();
        if (!s) return;
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        if (hierId.isEmpty()) {
            s->drill_state = DrillState{};
        } else {
            s->drill_state = DrillState{true, studio::toStd(hierId), 0, {}};
        }
        d_->markDirty();
        d_->executeActiveSheet();
    });
    connect(d_->drillBar, &DrillBar::manageHierarchiesRequested, this,
            [this]() { d_->openHierarchyManager(); });
    connect(d_->drillBar, &DrillBar::rollUpRequested, this, [this](int targetLevel) {
        auto* s = d_->activeSheet();
        if (!s || !s->drill_state.active) return;
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        s->drill_state.current_level = std::max(0, targetLevel);
        if (static_cast<size_t>(s->drill_state.current_level) <
            s->drill_state.path_filters.size()) {
            s->drill_state.path_filters.resize(static_cast<size_t>(s->drill_state.current_level));
        }
        d_->markDirty();
        d_->executeActiveSheet();
    });
    connect(d_->drillBar, &DrillBar::exitDrillThroughRequested, this, [this]() {
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        d_->executeActiveSheet();
    });
    connect(d_->drillBar, &DrillBar::saveDrillThroughAsSheetRequested, this, [this]() {
        if (!d_->inDrillThrough || d_->activeDrillThroughSql.isEmpty()) return;
        auto* cur = d_->activeSheet();
        SheetDef detail;
        detail.id = generate_id("sheet");
        detail.name = (cur ? cur->name : std::string("穿透")) + " - 穿透明细";
        detail.pipeline.source_relation = cur ? cur->pipeline.source_relation : "";
        PipelineStep rawStep;
        rawStep.id = generate_id("stp");
        rawStep.kind = StepKind::RawSql;
        rawStep.label = "穿透明细快照";
        rawStep.enabled = true;
        rawStep.spec = RawSqlSpec{studio::toStd(d_->activeDrillThroughSql)};
        detail.pipeline.steps.push_back(std::move(rawStep));
        detail.sort_order = static_cast<int32_t>(d_->state.sheets.size());
        const QString newId = studio::toQ(detail.id);
        d_->state.sheets.push_back(std::move(detail));
        d_->inDrillThrough = false;
        d_->activeDrillThroughSql.clear();
        d_->drillBar->setDrillThroughBanner(false);
        d_->markDirty();
        activateSheet(newId);
    });
    connect(d_->drillBar, &DrillBar::exitTimeTravelRequested, this, [this]() {
        setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    });
    connect(d_->drillBar, &DrillBar::toggleChartRequested, this,
            &MainWindow::setActiveSheetChartVisible);
    connect(d_->drillBar, &DrillBar::exportRequested, this, &MainWindow::openExportDialog);

    // DataGridView 全部信号
    connect(d_->dataGrid, &DataGridView::queryStarted, this, [this]() {
        d_->statusMetricsLabel->setText(QStringLiteral("查询执行中…"));
        d_->cancelQueryBtn->setVisible(true);
    });
    connect(d_->dataGrid, &DataGridView::queryFinished, this,
            [this](int64_t totalRows, int colCount, double elapsedMs) {
                d_->cancelQueryBtn->setVisible(false);
                QString rowTxt = (totalRows >= 0)
                                     ? QStringLiteral("共 %1 行")
                                           .arg(studio::formatGroupedInt(
                                               totalRows, d_->state.thousand_sep_enabled))
                                     : QStringLiteral("已加载");
                d_->statusMetricsLabel->setText(
                    QStringLiteral("%1 · %2 列 · 耗时 %3 ms")
                        .arg(rowTxt)
                        .arg(colCount)
                        .arg(elapsedMs, 0, 'f', 1));
                d_->activeColumns = d_->dataGrid->columns();
                d_->triggerBriefProfileAsync(d_->activeCompiledSql);
                if (auto* s = d_->activeSheet(); s && s->view_state.show_chart) {
                    d_->chartWidget->setSourceQuery(d_->activeCompiledSql, d_->activeColumns);
                    d_->chartWidget->refresh();
                }
            });
    connect(d_->dataGrid, &DataGridView::queryFailed, this, [this](const QString& err) {
        d_->cancelQueryBtn->setVisible(false);
        d_->statusMetricsLabel->setText(QStringLiteral("查询失败: %1").arg(err));
    });
    connect(d_->dataGrid, &DataGridView::selectionStatsChanged, this,
            [this](const SelectionStats& stats) {
                d_->statusSelectionLabel->setText(
                    studio::formatSelectionStatsZh(stats, d_->state.thousand_sep_enabled));
            });
    connect(d_->dataGrid, &DataGridView::quickFilterRequested, this,
            [this](const QString& column, FilterOp op, const QStringList& values) {
                d_->applyQuickFilter(column, op, values);
            });
    connect(d_->dataGrid, &DataGridView::quickSortRequested, this,
            [this](const QString& column, bool ascending) {
                auto* s = d_->activeSheet();
                if (!s) return;
                SortSliceSpec spec;
                spec.sort_keys.push_back(SortSpec{studio::toStd(column), ascending, false});
                PipelineStep step;
                step.id = generate_id("stp");
                step.kind = StepKind::SortSlice;
                step.label = studio::toStd(
                    QStringLiteral("按 %1 %2")
                        .arg(column, ascending ? QStringLiteral("升序") : QStringLiteral("降序")));
                step.enabled = true;
                step.spec = std::move(spec);
                appendStepToActiveSheet(step);
            });
    connect(d_->dataGrid, &DataGridView::columnActionRequested, this,
            [this](const QString& column, const QString& actionName) {
                auto* s = d_->activeSheet();
                if (!s) return;
                const std::string colStd = studio::toStd(column);
                if (actionName == QLatin1String("copy_name")) {
                    if (auto* cb = QApplication::clipboard()) cb->setText(column);
                    return;
                }
                if (actionName == QLatin1String("hide")) {
                    ColumnOpsSpec spec;
                    spec.hidden_columns.push_back(colStd);
                    PipelineStep st{generate_id("stp"), StepKind::ColumnOps,
                                    studio::toStd(QStringLiteral("隐藏列 %1").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("trim") || actionName == QLatin1String("upper") ||
                    actionName == QLatin1String("lower")) {
                    ColumnOpsSpec spec;
                    ColumnAction act;
                    act.column = colStd;
                    if (actionName == QLatin1String("trim")) act.op = ColumnActionKind::Trim;
                    else if (actionName == QLatin1String("upper")) act.op = ColumnActionKind::Upper;
                    else act.op = ColumnActionKind::Lower;
                    spec.actions.push_back(std::move(act));
                    PipelineStep st{generate_id("stp"), StepKind::ColumnOps,
                                    studio::toStd(QStringLiteral("清洗列 %1").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("dedupe")) {
                    DedupeSampleSpec spec;
                    spec.mode = DedupeSampleMode::Deduplicate;
                    spec.key_columns.push_back(colStd);
                    PipelineStep st{generate_id("stp"), StepKind::DedupeSample,
                                    studio::toStd(QStringLiteral("按 %1 去重").arg(column)), true,
                                    spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                if (actionName == QLatin1String("group_by")) {
                    AggregatePivotSpec spec;
                    spec.mode = AggregateMode::GroupBy;
                    spec.group_by.push_back(colStd);
                    spec.aggregations.push_back(AggSpec{AggFunc::CountAll, "", "记录数", 0.95, ",", false});
                    PipelineStep st{generate_id("stp"), StepKind::AggregatePivot,
                                    studio::toStd(QStringLiteral("按 %1 分组计数").arg(column)),
                                    true, spec};
                    appendStepToActiveSheet(st);
                    return;
                }
                auto ctx = d_->makeStepEditorContext(static_cast<int>(s->pipeline.steps.size()) - 1);
                PipelineStep prefill;
                prefill.id = generate_id("stp");
                prefill.kind = StepKind::ColumnOps;
                prefill.label = studio::toStd(QStringLiteral("列变换 %1").arg(column));
                ColumnOpsSpec cspec;
                ColumnAction act;
                act.column = colStd;
                if (actionName == QLatin1String("rename")) act.op = ColumnActionKind::Rename;
                else if (actionName == QLatin1String("cast")) {
                    act.op = ColumnActionKind::Cast;
                    act.target_type = "VARCHAR";
                } else if (actionName == QLatin1String("fill_null")) {
                    act.op = ColumnActionKind::FillNull;
                }
                cspec.actions.push_back(std::move(act));
                prefill.spec = std::move(cspec);
                if (auto res = editStepDialog(StepKind::ColumnOps, &prefill, ctx, this)) {
                    appendStepToActiveSheet(*res);
                }
            });
    connect(d_->dataGrid, &DataGridView::drillThroughRequested, this,
            [this](int /*rowIndex*/, int /*colIndex*/,
                   const std::vector<std::pair<std::string, CellValue>>& rowValues) {
                auto* s = d_->activeSheet();
                if (!s || !d_->compiler) return;
                const int previewIdx =
                    (s->view_state.active_preview_step < 0 ||
                     s->view_state.active_preview_step >=
                         static_cast<int>(s->pipeline.steps.size()))
                        ? static_cast<int>(s->pipeline.steps.size()) - 1
                        : s->view_state.active_preview_step;
                const int aggIdx = d_->findLastEnabledAggregateStep(s->pipeline, previewIdx);
                if (aggIdx < 0) return;

                const auto& aggSpec =
                    std::get<AggregatePivotSpec>(s->pipeline.steps[static_cast<size_t>(aggIdx)].spec);
                DrillThroughRequest req;
                req.agg_step_index = aggIdx;

                QStringList summaryParts;
                for (const auto& [col, val] : rowValues) {
                    if (col == "_rollup_level") {
                        req.group_filters.emplace_back(col, val);
                    }
                }
                for (const auto& grpCol : aggSpec.group_by) {
                    for (const auto& [col, val] : rowValues) {
                        if (col == grpCol) {
                            req.group_filters.emplace_back(col, val);
                            summaryParts << QStringLiteral("%1=%2")
                                                .arg(studio::toQ(col),
                                                     val.is_null ? QStringLiteral("NULL")
                                                                 : studio::toQ(val.text));
                            break;
                        }
                    }
                }
                auto dtRes = d_->compiler->compile_drill_through(s->pipeline, req);
                if (!dtRes.has_value()) {
                    d_->statusMetricsLabel->setText(
                        QStringLiteral("穿透编译失败: %1")
                            .arg(studio::toQ(dtRes.error().full_message())));
                    return;
                }
                d_->inDrillThrough = true;
                d_->activeDrillThroughSql = studio::toQ(dtRes.value());
                d_->drillBar->setDrillThroughBanner(true, summaryParts.join(QStringLiteral(" · ")));
                d_->executeActiveSheet();
            });
    connect(d_->dataGrid, &DataGridView::hierarchyDrillDownRequested, this,
            [this](const QString& value, bool isNull) {
                auto* s = d_->activeSheet();
                if (!s || !s->drill_state.active) return;
                auto* h = d_->findHierarchy(s->drill_state.hierarchy_id);
                if (!h || h->levels.empty()) return;

                const int curLvl = s->drill_state.current_level;
                if (curLvl < 0 || static_cast<size_t>(curLvl) >= h->levels.size()) return;

                DrillPathFilter pf;
                pf.level_index = curLvl;
                pf.label = h->levels[static_cast<size_t>(curLvl)].label;
                pf.value = studio::toStd(value);
                pf.is_null = isNull;

                if (static_cast<size_t>(curLvl + 1) < h->levels.size()) {
                    s->drill_state.path_filters.push_back(std::move(pf));
                    s->drill_state.current_level = curLvl + 1;
                    d_->markDirty();
                    d_->executeActiveSheet();
                } else {
                    if (!d_->compiler) return;
                    const int aggIdx = d_->findLastEnabledAggregateStep(
                        s->pipeline, static_cast<int>(s->pipeline.steps.size()) - 1);
                    if (aggIdx < 0) return;
                    DrillThroughRequest req;
                    req.agg_step_index = aggIdx;
                    if (h->kind == HierarchyKind::ColumnPath) {
                        for (const auto& f : s->drill_state.path_filters) {
                            if (f.level_index >= 0 &&
                                static_cast<size_t>(f.level_index) < h->levels.size()) {
                                const auto& col =
                                    h->levels[static_cast<size_t>(f.level_index)].column;
                                CellValue cv = f.is_null ? CellValue::null_val()
                                                         : CellValue::from_text(f.value);
                                req.group_filters.emplace_back(col, std::move(cv));
                            }
                        }
                        const auto& leafCol = h->levels[static_cast<size_t>(curLvl)].column;
                        req.group_filters.emplace_back(
                            leafCol, isNull ? CellValue::null_val()
                                            : CellValue::from_text(studio::toStd(value)));
                    }
                    if (auto dtSql = d_->compiler->compile_drill_through(s->pipeline, req);
                        dtSql.has_value()) {
                        d_->inDrillThrough = true;
                        d_->activeDrillThroughSql = studio::toQ(dtSql.value());
                        d_->drillBar->setDrillThroughBanner(
                            true, QStringLiteral("%1=%2").arg(studio::toQ(pf.label), value));
                        d_->executeActiveSheet();
                    }
                }
            });
    connect(d_->dataGrid, &DataGridView::columnProfileInspectRequested, this,
            [this](const QString& column) {
                d_->statusMetricsLabel->setText(
                    QStringLiteral("已打开列画像抽屉：%1").arg(column));
            });
    connect(d_->dataGrid, &DataGridView::frozenColumnCountChanged, this, [this](int count) {
        if (auto* s = d_->activeSheet()) {
            s->view_state.frozen_columns = count;
            d_->markDirty();
        }
    });

    // ExploratoryChartWidget 全部信号
    connect(d_->chartWidget, &ExploratoryChartWidget::chartSpecChanged, this,
            [this](const ChartSpec& spec) {
                if (auto* s = d_->activeSheet()) {
                    s->view_state.chart = spec;
                    d_->markDirty();
                }
            });
    connect(d_->chartWidget, &ExploratoryChartWidget::drillFilterRequested, this,
            [this](const QString& column, FilterOp op, const QStringList& values) {
                d_->applyQuickFilter(column, op, values);
            });

    // PipelinePanel 全部信号
    connect(d_->pipelinePanel, &PipelinePanel::addStepRequested, this, [this](StepKind kind) {
        auto* s = d_->activeSheet();
        if (!s) return;
        auto ctx = d_->makeStepEditorContext(static_cast<int>(s->pipeline.steps.size()) - 1);
        if (auto st = editStepDialog(kind, nullptr, ctx, this)) {
            appendStepToActiveSheet(*st);
        }
    });
    connect(d_->pipelinePanel, &PipelinePanel::editStepRequested, this, [this](int index) {
        auto* s = d_->activeSheet();
        if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) return;
        auto ctx = d_->makeStepEditorContext(index - 1);
        auto& existing = s->pipeline.steps[static_cast<size_t>(index)];
        if (auto updated = editStepDialog(existing.kind, &existing, ctx, this)) {
            updated->enabled = existing.enabled;
            existing = std::move(*updated);
            d_->inDrillThrough = false;
            d_->drillBar->setDrillThroughBanner(false);
            d_->markDirty();
            d_->executeActiveSheet();
        }
    });
    connect(d_->pipelinePanel, &PipelinePanel::deleteStepRequested, this, [this](int index) {
        auto* s = d_->activeSheet();
        if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) return;
        s->pipeline.steps.erase(s->pipeline.steps.begin() + index);
        s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
        d_->inDrillThrough = false;
        d_->drillBar->setDrillThroughBanner(false);
        d_->markDirty();
        d_->rebuildCatalogTree();
        d_->executeActiveSheet();
    });
    connect(d_->pipelinePanel, &PipelinePanel::toggleStepEnabledRequested, this,
            [this](int index, bool enabled) {
                auto* s = d_->activeSheet();
                if (!s || index < 0 || static_cast<size_t>(index) >= s->pipeline.steps.size()) {
                    return;
                }
                s->pipeline.steps[static_cast<size_t>(index)].enabled = enabled;
                d_->inDrillThrough = false;
                d_->drillBar->setDrillThroughBanner(false);
                d_->markDirty();
                d_->executeActiveSheet();
            });
    connect(d_->pipelinePanel, &PipelinePanel::moveStepRequested, this,
            [this](int fromIndex, int toIndex) {
                auto* s = d_->activeSheet();
                if (!s) return;
                const int n = static_cast<int>(s->pipeline.steps.size());
                if (fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n) return;
                std::swap(s->pipeline.steps[static_cast<size_t>(fromIndex)],
                          s->pipeline.steps[static_cast<size_t>(toIndex)]);
                s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
                d_->markDirty();
                d_->executeActiveSheet();
            });
    connect(d_->pipelinePanel, &PipelinePanel::previewStepSelected, this,
            &MainWindow::setActiveSheetPreviewStep);
    connect(d_->pipelinePanel, &PipelinePanel::branchSheetRequested, this,
            [this](int upToStep) { d_->branchActiveSheet(upToStep); });
    connect(d_->pipelinePanel, &PipelinePanel::sendSqlToWorkbenchRequested, this,
            [this](const QString& sql) {
                auto* s = d_->activeSheet();
                QString title = s ? studio::toQ(s->name) + QStringLiteral(" SQL")
                                  : QStringLiteral("流水线 SQL");
                d_->sqlWorkbench->openSqlInNewTab(title, sql);
                switchViewMode(1);
            });

    // SQL 工作台信号
    connect(d_->sqlWorkbench, &SqlWorkbench::catalogChanged, this, &MainWindow::refreshCatalog);
    connect(d_->sqlWorkbench, &SqlWorkbench::openInAnalysisRequested, this,
            [this](const QString& title, const QString& sql) {
                if (!d_->engine) return;
                const std::string viewName =
                    sanitize_table_name(studio::toStd(title) + "_" + generate_id("v").substr(0, 6));
                auto ddlRes = d_->engine->execute_ddl("CREATE OR REPLACE VIEW " +
                                                      quote_ident(viewName) + " AS " +
                                                      studio::toStd(sql));
                if (!ddlRes.has_value()) {
                    QMessageBox::warning(this, QStringLiteral("转入零代码分析失败"),
                                         studio::toQ(ddlRes.error().full_message()));
                    return;
                }
                refreshCatalog();
                switchViewMode(0);
                createSheetFromRelation(studio::toQ(viewName), title);
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::selectionStatsChanged, this,
            [this](const SelectionStats& stats) {
                d_->statusSelectionLabel->setText(
                    studio::formatSelectionStatsZh(stats, d_->state.thousand_sep_enabled));
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::queryStatusChanged, this,
            [this](const QString& txt, bool running) {
                d_->statusMetricsLabel->setText(txt);
                d_->cancelQueryBtn->setVisible(running);
            });
    connect(d_->sqlWorkbench, &SqlWorkbench::workspaceDirty, this, [this]() { d_->markDirty(); });

    // 表对比视图信号
    connect(d_->tableDiffView, &TableDiffView::selectionStatsChanged, this,
            [this](const SelectionStats& stats) {
                d_->statusSelectionLabel->setText(
                    studio::formatSelectionStatsZh(stats, d_->state.thousand_sep_enabled));
            });
    connect(d_->tableDiffView, &TableDiffView::statusMessageChanged, this,
            [this](const QString& txt) { d_->statusMetricsLabel->setText(txt); });

    // 取消查询按钮
    connect(d_->cancelQueryBtn, &QPushButton::clicked, this, [this]() {
        if (d_->mainStack->currentIndex() == 1) {
            d_->sqlWorkbench->cancelActiveQuery();
        } else if (d_->engine) {
            if (auto* s = d_->activeSheet()) {
                d_->engine->cancel_group("sheet_" + s->id);
            }
        }
        d_->cancelQueryBtn->setVisible(false);
        d_->statusMetricsLabel->setText(QStringLiteral("已请求取消当前查询"));
    });

    // 主题监听
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            [this](ThemeMode) { d_->refreshThemeStyles(); });

    // =========================================================================
    // 5. 全局快捷键注册
    // =========================================================================
    auto bindKey = [this](const QKeySequence& seq, auto fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(Qt::WindowShortcut);
        connect(sc, &QShortcut::activated, this, std::move(fn));
    };
    bindKey(QKeySequence(QStringLiteral("Ctrl+K")), [this]() { openCommandPalette(); });
    bindKey(QKeySequence::Open, [this]() { d_->openWsBtn->click(); });
    bindKey(QKeySequence::Save, [this]() { saveWorkspace(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this]() { saveWorkspaceAs(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+I")), [this]() { openImportWizard(); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+E")), [this]() { openExportDialog(); });
    bindKey(QKeySequence::Find, [this]() {
        if (d_->mainStack->currentIndex() == 0) d_->dataGrid->showFindBar();
        else if (d_->mainStack->currentIndex() == 1) d_->sqlWorkbench->showResultFindBar();
        else d_->tableDiffView->showFindBar();
    });
    bindKey(QKeySequence(QStringLiteral("Ctrl+1")), [this]() { switchViewMode(0); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+2")), [this]() { switchViewMode(1); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+3")), [this]() { switchViewMode(2); });
    bindKey(QKeySequence(QStringLiteral("Ctrl+Shift+D")), [this]() { toggleTheme(); });
    bindKey(QKeySequence(Qt::Key_Escape), [this]() {
        if (d_->cancelQueryBtn->isVisible()) {
            d_->cancelQueryBtn->click();
        }
    });

    d_->refreshThemeStyles();
    d_->updateWorkspacePill();
    refreshCatalog();
}

MainWindow::~MainWindow() = default;

bool MainWindow::openWorkspaceFile(const QString& path) {
    if (!d_->engine || path.trimmed().isEmpty()) return false;
    auto res = d_->engine->open_file(studio::toStd(path));
    if (!res.has_value()) {
        d_->statusMetricsLabel->setText(
            QStringLiteral("打开工程失败: %1").arg(studio::toQ(res.error().full_message())));
        return false;
    }

    if (auto stRes = d_->engine->load_workspace_state(); stRes.has_value()) {
        d_->state = std::move(stRes.value());
    } else {
        d_->state = WorkspaceState{};
    }

    ThemeManager::instance().setMode(d_->state.theme == "dark" ? ThemeMode::Dark : ThemeMode::Light);
    setThousandSeparatorEnabled(d_->state.thousand_sep_enabled);
    d_->sqlWorkbench->restoreTabs(d_->state.sql_tabs);

    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->markDirty(false);
    refreshCatalog();

    if (!d_->state.active_sheet_id.empty()) {
        activateSheet(studio::toQ(d_->state.active_sheet_id));
    } else if (!d_->state.sheets.empty()) {
        activateSheet(studio::toQ(d_->state.sheets.front().id));
    } else {
        d_->executeActiveSheet();
    }
    return true;
}

bool MainWindow::saveWorkspace() {
    if (!d_->engine) return false;
    auto info = d_->engine->workspace_info();
    if (info.is_scratch || info.file_path.empty()) {
        return saveWorkspaceAs();
    }
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->state.sql_tabs = d_->sqlWorkbench->exportTabs();
    auto sv = d_->engine->save_workspace_state(d_->state);
    if (!sv.has_value()) {
        d_->statusMetricsLabel->setText(
            QStringLiteral("保存状态失败: %1").arg(studio::toQ(sv.error().full_message())));
        return false;
    }
    (void)d_->engine->checkpoint();
    d_->markDirty(false);
    d_->statusMetricsLabel->setText(QStringLiteral("工程已保存"));
    return true;
}

bool MainWindow::saveWorkspaceAs(const QString& path) {
    if (!d_->engine) return false;
    QString targetPath = path;
    if (targetPath.isEmpty()) {
        targetPath = QFileDialog::getSaveFileName(
            this, QStringLiteral("另存为 Aurry 单文件工程 (.aurrydb)"),
            QDir::homePath() + QStringLiteral("/workspace.aurrydb"),
            QStringLiteral("Aurry 工程 (*.aurrydb);;所有文件 (*)"));
        if (targetPath.isEmpty()) return false;
        if (!targetPath.endsWith(QStringLiteral(".aurrydb"), Qt::CaseInsensitive)) {
            targetPath += QStringLiteral(".aurrydb");
        }
    }

    d_->state.workspace_name = studio::toStd(QFileInfo(targetPath).completeBaseName());
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->state.sql_tabs = d_->sqlWorkbench->exportTabs();
    (void)d_->engine->save_workspace_state(d_->state);

    auto res = d_->engine->save_as(studio::toStd(targetPath));
    if (!res.has_value()) {
        d_->statusMetricsLabel->setText(
            QStringLiteral("另存失败: %1").arg(studio::toQ(res.error().full_message())));
        return false;
    }
    (void)d_->engine->save_workspace_state(d_->state);
    (void)d_->engine->checkpoint();
    d_->markDirty(false);
    d_->statusMetricsLabel->setText(QStringLiteral("工程已保存至 %1").arg(targetPath));
    return true;
}

void MainWindow::refreshCatalog() {
    if (!d_->engine) return;
    if (auto res = d_->engine->list_relations(); res.has_value()) {
        d_->relations = std::move(res.value());
    }
    d_->rebuildCatalogTree();
    d_->sqlWorkbench->refreshCatalogSchema();
    d_->tableDiffView->refreshRelations();
}

void MainWindow::switchViewMode(int modeIndex) {
    const int clamped = std::clamp(modeIndex, 0, 2);
    d_->mainStack->setCurrentIndex(clamped);
    if (auto* btn = d_->viewModeGroup->button(clamped)) {
        btn->setChecked(true);
    }
    d_->updateSegmentedIcons();
    if (clamped == 1) {
        d_->sqlWorkbench->refreshCatalogSchema();
    } else if (clamped == 2) {
        d_->tableDiffView->refreshRelations();
    }
}

int MainWindow::currentViewMode() const {
    return d_->mainStack->currentIndex();
}

QString MainWindow::createSheetFromRelation(const QString& relationName, const QString& sheetName) {
    SheetDef s;
    s.id = generate_id("sheet");
    s.name = sheetName.trimmed().isEmpty()
                 ? studio::toStd(relationName)
                 : studio::toStd(sheetName.trimmed());
    s.pipeline.version = 1;
    s.pipeline.source_relation = studio::toStd(relationName);
    s.sort_order = static_cast<int32_t>(d_->state.sheets.size());
    const QString sid = studio::toQ(s.id);
    d_->state.sheets.push_back(std::move(s));
    d_->markDirty();
    activateSheet(sid);
    return sid;
}

void MainWindow::activateSheet(const QString& sheetId) {
    d_->state.active_sheet_id = studio::toStd(sheetId);
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->rebuildCatalogTree();
    d_->executeActiveSheet();
}

void MainWindow::appendStepToActiveSheet(const PipelineStep& step) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->pipeline.steps.push_back(step);
    s->view_state.active_preview_step = PipelinePanel::kPreviewAllSteps;
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->markDirty();
    d_->rebuildCatalogTree();
    d_->executeActiveSheet();
}

void MainWindow::setActiveSheetPreviewStep(int upToStep) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.active_preview_step = upToStep;
    d_->inDrillThrough = false;
    d_->activeDrillThroughSql.clear();
    d_->drillBar->setDrillThroughBanner(false);
    d_->executeActiveSheet();
}

void MainWindow::setActiveSheetChartVisible(bool visible) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.show_chart = visible;
    d_->chartWidget->setVisible(visible);
    d_->drillBar->setChartChecked(visible);
    if (visible && !d_->activeCompiledSql.isEmpty()) {
        d_->chartWidget->setSourceQuery(d_->activeCompiledSql, d_->activeColumns);
        d_->chartWidget->setChartSpec(s->view_state.chart);
        d_->chartWidget->refresh();
    }
    d_->markDirty();
}

void MainWindow::setActiveSheetChartSpec(const ChartSpec& spec) {
    auto* s = d_->activeSheet();
    if (!s) return;
    s->view_state.chart = spec;
    if (s->view_state.show_chart && !d_->activeCompiledSql.isEmpty()) {
        d_->chartWidget->setSourceQuery(d_->activeCompiledSql, d_->activeColumns);
        d_->chartWidget->setChartSpec(spec);
        d_->chartWidget->refresh();
    }
    d_->markDirty();
}

void MainWindow::openImportWizard(const QString& initialPath) {
    ImportWizard dlg(d_->ingest, d_->engine, this);
    if (!initialPath.isEmpty()) {
        dlg.setInitialPath(initialPath);
    }
    connect(&dlg, &ImportWizard::importSucceeded, this, [this](const ImportResult& res) {
        d_->markDirty();
        refreshCatalog();
        switchViewMode(0);
        createSheetFromRelation(studio::toQ(res.relation_name));
    });
    dlg.exec();
}

void MainWindow::openExportDialog() {
    if (d_->mainStack->currentIndex() == 1) {
        d_->sqlWorkbench->exportLastResult();
        return;
    }
    if (d_->mainStack->currentIndex() == 2) {
        d_->tableDiffView->exportDiffResult();
        return;
    }
    if (d_->activeCompiledSql.trimmed().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("提示"),
                                 QStringLiteral("当前没有可导出的活跃分析结果。"));
        return;
    }
    auto* s = d_->activeSheet();
    QString defName = s ? studio::toQ(s->name) : QStringLiteral("analysis_result");
    ExportDialog dlg(d_->ingest, d_->activeCompiledSql, defName, this);
    dlg.exec();
}

void MainWindow::openCommandPalette() {
    CommandPalette palette(this);
    palette.setCommands(d_->buildPaletteCommands());
    palette.openPalette();
}

void MainWindow::toggleTheme() {
    ThemeManager::instance().toggle();
    d_->state.theme = (ThemeManager::instance().mode() == ThemeMode::Dark) ? "dark" : "light";
    d_->markDirty();
}

void MainWindow::setThousandSeparatorEnabled(bool enabled) {
    d_->state.thousand_sep_enabled = enabled;
    {
        QSignalBlocker blk(d_->thousandSepBtn);
        d_->thousandSepBtn->setChecked(enabled);
    }
    d_->thousandSepBtn->setText(enabled ? QStringLiteral("千分位") : QStringLiteral("无千分位"));
    const auto& p = ThemeManager::instance().palette();
    d_->thousandSepBtn->setIcon(
        enabled ? renderIcon(IconId::Check, p.accent, 12, 1.8) : QIcon());
    d_->thousandSepBtn->setIconSize(QSize(12, 12));
    d_->dataGrid->setThousandSeparatorEnabled(enabled);
    d_->sqlWorkbench->setThousandSeparatorEnabled(enabled);
    d_->tableDiffView->setThousandSeparatorEnabled(enabled);
}

bool MainWindow::thousandSeparatorEnabled() const {
    return d_->state.thousand_sep_enabled;
}

QString MainWindow::activeSheetSql() const {
    return d_->activeCompiledSql;
}

int MainWindow::sheetCount() const {
    return static_cast<int>(d_->state.sheets.size());
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() && event->mimeData()->hasUrls()) {
        for (const QUrl& u : event->mimeData()->urls()) {
            if (u.isLocalFile()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (!event->mimeData() || !event->mimeData()->hasUrls()) {
        QMainWindow::dropEvent(event);
        return;
    }
    for (const QUrl& u : event->mimeData()->urls()) {
        if (!u.isLocalFile()) continue;
        const QString local = u.toLocalFile();
        event->acceptProposedAction();
        if (local.endsWith(QStringLiteral(".aurrydb"), Qt::CaseInsensitive)) {
            openWorkspaceFile(local);
        } else {
            openImportWizard(local);
        }
        return;
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    d_->profileGen.fetch_add(1);
    d_->joinProfileWorker();
    QMainWindow::closeEvent(event);
}

} // namespace aurry::ui
