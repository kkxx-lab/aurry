#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "core/pipeline_types.hpp"
#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/studio/command_palette.hpp"
#include "ui/studio/drill_bar.hpp"
#include "ui/studio/import_wizard.hpp"
#include "ui/studio/main_window.hpp"
#include "ui/studio/pipeline_panel.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/table_diff_view.hpp"
#include "ui/theme/o3_palette.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QPainter>
#include <QPixmap>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <cstdlib>
#include <iostream>

using namespace aurry;
using namespace aurry::ui;

namespace {

void pumpEventsMs(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

void seedWorkspaceTables(IQueryEngine* engine, IIngestService* ingest, const QTemporaryDir& tmpDir) {
    // 1. 真实 CSV 文件导入作为分析主表（包含长编码、中文地区、日期与高精度金额）
    const QString csvPath = tmpDir.filePath(QStringLiteral("retail_orders_2025.csv"));
    {
        QFile f(csvPath);
        AURRY_EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("order_no,region,province,city,category,order_date,amount,budget,qty\n");
        const char* regions[4] = {"华东", "华南", "华北", "西南"};
        const char* provinces[8] = {"江苏", "广东", "北京", "四川", "浙江", "福建", "山东", "重庆"};
        const char* cities[8] = {"南京", "深圳", "朝阳", "成都", "杭州", "厦门", "青岛", "渝中"};
        const char* cats[4] = {"电子设备", "办公用品", "工业配件", "软件服务"};
        for (int i = 1; i <= 180; ++i) {
            const int r = i % 4;
            const int p = i % 8;
            const int c = (i * 3) % 4;
            const int month = 1 + (i % 6);
            const int day = 1 + (i % 27);
            const double amt = 1600.0 + ((i * 7919) % 42000) / 10.0;
            const double bud = 2200.0 + ((i * 4127) % 36000) / 10.0;
            const int qty = 1 + (i % 20);
            const QString line = QStringLiteral("0002025%1,%2,%3,%4,%5,2025-%6-%7,%8,%9,%10\n")
                                     .arg(i, 11, 10, QLatin1Char('0'))
                                     .arg(QString::fromUtf8(regions[r]))
                                     .arg(QString::fromUtf8(provinces[p]))
                                     .arg(QString::fromUtf8(cities[p]))
                                     .arg(QString::fromUtf8(cats[c]))
                                     .arg(month, 2, 10, QLatin1Char('0'))
                                     .arg(day, 2, 10, QLatin1Char('0'))
                                     .arg(amt, 0, 'f', 2)
                                     .arg(bud, 0, 'f', 2)
                                     .arg(qty);
            f.write(line.toUtf8());
        }
        f.close();
    }

    ImportRequest req;
    req.path = csvPath.toStdString();
    req.target_name = "retail_orders_2025";
    req.mode = ImportMode::ManagedTable;
    auto imp = ingest->import_data(req);
    AURRY_EXPECT_TRUE(imp.has_value());
    AURRY_EXPECT_EQ(imp->row_count, 180);

    // 2. 构造表对比基准表与新版表（确保首页即清晰呈现 新增/删除/变更/一致 四类语义差异）
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE snapshot_q1_base AS
        SELECT order_no, region, province, category, amount, qty
        FROM retail_orders_2025
        WHERE order_no <= '000202500000000024';
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE snapshot_q1_revised AS
        SELECT
            order_no,
            region,
            province,
            CASE WHEN order_no IN ('000202500000000004', '000202500000000010')
                 THEN '软件服务' ELSE category END AS category,
            CASE WHEN order_no IN ('000202500000000002', '000202500000000005',
                                   '000202500000000008', '000202500000000012')
                 THEN amount + 680.50 ELSE amount END AS amount,
            CASE WHEN order_no IN ('000202500000000005', '000202500000000014')
                 THEN qty + 4 ELSE qty END AS qty
        FROM retail_orders_2025
        WHERE order_no NOT IN ('000202500000000001', '000202500000000003', '000202500000000006')
          AND order_no <= '000202500000000029';
    )SQL").has_value());
}

} // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    QTemporaryDir tmpDir;
    AURRY_EXPECT_TRUE(tmpDir.isValid());

    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    auto compiler = create_pipeline_compiler();
    auto ingest = create_ingest_service(engine.get());

    seedWorkspaceTables(engine.get(), ingest.get(), tmpDir);

    const QByteArray envShotDir = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
    QDir shotDir;
    bool saveShots = !envShotDir.isEmpty();
    if (saveShots) {
        shotDir = QDir(QString::fromUtf8(envShotDir));
        AURRY_EXPECT_TRUE(shotDir.mkpath(QStringLiteral(".")));
    }

    // =========================================================================
    // 1. 主窗口全链路工作流：目录刷新 -> 工作表 -> 多步流水线 -> 钻取 -> 图表
    // =========================================================================
    MainWindow win(engine.get(), compiler.get(), ingest.get());
    win.resize(1440, 900);
    win.refreshCatalog();

    const QString sheetId =
        win.createSheetFromRelation(QStringLiteral("retail_orders_2025"),
                                    QStringLiteral("2025 区域订单分析"));
    AURRY_EXPECT_FALSE(sheetId.isEmpty());
    AURRY_EXPECT_EQ(win.sheetCount(), 1);

    // 步骤 1: 条件筛选 amount >= 2000
    {
        PipelineStep st;
        st.id = generate_id("stp");
        st.kind = StepKind::Filter;
        st.label = "筛选金额 >= 2,000";
        FilterSpec fs;
        fs.root.children.push_back(
            FilterNode::make_condition("amount", FilterOp::Gte, "2000", "number"));
        st.spec = fs;
        win.appendStepToActiveSheet(st);
    }

    // 步骤 2: 派生差额与区域占比窗口函数
    {
        PipelineStep st;
        st.id = generate_id("stp");
        st.kind = StepKind::ComputeWindow;
        st.label = "预算偏差与大区占比";
        ComputeWindowSpec cw;
        ComputeItem diffItem;
        diffItem.output_column = "预算偏差";
        diffItem.mode = ComputeMode::Expression;
        diffItem.expression = "\"amount\" - \"budget\"";
        ComputeItem pctItem;
        pctItem.output_column = "大区占比";
        pctItem.mode = ComputeMode::Window;
        pctItem.window_func = WindowFunc::PctOfGroup;
        pctItem.target_column = "amount";
        pctItem.partition_by = {"region"};
        cw.items = {diffItem, pctItem};
        st.spec = cw;
        win.appendStepToActiveSheet(st);
    }

    // 步骤 3: 金额降序
    {
        PipelineStep st;
        st.id = generate_id("stp");
        st.kind = StepKind::SortSlice;
        st.label = "按金额降序";
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"amount", false, false}};
        st.spec = ss;
        win.appendStepToActiveSheet(st);
    }

    // 打开探索性图表
    ChartSpec chartSpec;
    chartSpec.type = ChartType::Bar;
    chartSpec.x_column = "province";
    chartSpec.y_column = "amount";
    chartSpec.title = "各省份订单金额分布";
    win.setActiveSheetChartSpec(chartSpec);
    win.setActiveSheetChartVisible(true);

    win.show();
    pumpEventsMs(500);

    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("WITH")));
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));

    // 校验时间旅行（回退步骤 1 -> 恢复全部）
    win.setActiveSheetPreviewStep(0);
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_1")));
    AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_3")));
    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));

    // 创建第二张带 ROLLUP 汇总的工作表，验证交互钻取信号链路
    const QString aggSheetId =
        win.createSheetFromRelation(QStringLiteral("retail_orders_2025"),
                                    QStringLiteral("区域品类汇总"));
    {
        PipelineStep aggStep;
        aggStep.id = generate_id("stp");
        aggStep.kind = StepKind::AggregatePivot;
        aggStep.label = "大区品类小计";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region", "category"};
        agg.rollup = true;
        agg.aggregations = {
            AggSpec{AggFunc::CountAll, "", "订单数", 0.95, ",", false},
            AggSpec{AggFunc::Sum, "amount", "金额合计", 0.95, ",", false},
        };
        aggStep.spec = agg;
        win.appendStepToActiveSheet(aggStep);
    }
    pumpEventsMs(300);

    // 通过真实 DataGridView（排除 SqlWorkbench/TableDiffView 内部网格）触发 ROLLUP 小计穿透，并经 DrillBar 返回汇总
    DataGridView* analysisGrid = nullptr;
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool inWbOrDiff = false;
        for (QWidget* p = g->parentWidget(); p; p = p->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(p) || qobject_cast<TableDiffView*>(p)) {
                inWbOrDiff = true;
                break;
            }
        }
        if (!inWbOrDiff) {
            analysisGrid = g;
            break;
        }
    }
    auto* drillBar = win.findChild<DrillBar*>();
    AURRY_EXPECT_TRUE(analysisGrid != nullptr);
    AURRY_EXPECT_TRUE(drillBar != nullptr);
    if (analysisGrid && drillBar) {
        std::vector<std::pair<std::string, CellValue>> rowVals = {
            {"_rollup_level", CellValue::from_text("1")},
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::null_val()},
        };
        emit analysisGrid->drillThroughRequested(0, 0, rowVals);
        pumpEventsMs(250);
        AURRY_EXPECT_TRUE(drillBar->isDrillThroughActive());
        AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("_pre_agg")));
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("SELECT *\nFROM ")));
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("\"region\"")));
        emit drillBar->exitDrillThroughRequested();
        pumpEventsMs(200);
        AURRY_EXPECT_FALSE(drillBar->isDrillThroughActive());
    }

    // 切回主分析表备用
    win.activateSheet(sheetId);
    pumpEventsMs(300);

    // =========================================================================
    // 2. SQL 工作台：CTE 高亮 SQL + $var 绑定 + 执行结果网格 + EXPLAIN ANALYZE 树
    //    截图 1: sql_workbench_light.png
    // =========================================================================
    win.switchViewMode(1);
    AURRY_EXPECT_EQ(win.currentViewMode(), 1);
    auto* wb = win.findChild<SqlWorkbench*>();
    AURRY_EXPECT_TRUE(wb != nullptr);

    if (wb) {
        const QString cteSql = QStringLiteral(
            "-- 多层 CTE 区域绩效与窗口排名分析\n"
            "WITH filtered_orders AS (\n"
            "    SELECT\n"
            "        region,\n"
            "        province,\n"
            "        category,\n"
            "        amount,\n"
            "        budget,\n"
            "        qty\n"
            "    FROM retail_orders_2025\n"
            "    WHERE amount >= $min_amount\n"
            "),\n"
            "region_summary AS (\n"
            "    SELECT\n"
            "        region,\n"
            "        category,\n"
            "        COUNT(*) AS order_cnt,\n"
            "        SUM(amount) AS total_amount,\n"
            "        ROUND(AVG(amount), 2) AS avg_amount,\n"
            "        SUM(amount - budget) AS net_variance\n"
            "    FROM filtered_orders\n"
            "    GROUP BY region, category\n"
            ")\n"
            "SELECT\n"
            "    region,\n"
            "    category,\n"
            "    order_cnt,\n"
            "    total_amount,\n"
            "    avg_amount,\n"
            "    net_variance,\n"
            "    RANK() OVER (PARTITION BY region ORDER BY total_amount DESC) AS region_rank\n"
            "FROM region_summary\n"
            "ORDER BY total_amount DESC;");

        wb->setCurrentSql(cteSql);
        AURRY_EXPECT_EQ(wb->detectedParams().size(), 1);
        wb->setParamValue(QStringLiteral("min_amount"), QStringLiteral("2000"),
                          QStringLiteral("number"));

        // 先执行语句填充查询结果网格
        wb->runCurrentStatement();
        pumpEventsMs(450);

        // 再运行 EXPLAIN ANALYZE 填充可视化耗时占比树
        wb->runExplainAnalyze();
        pumpEventsMs(450);

        auto* explainTree = wb->findChild<QTreeWidget*>();
        AURRY_EXPECT_TRUE(explainTree != nullptr);
        if (explainTree) {
            AURRY_EXPECT_TRUE(explainTree->topLevelItemCount() >= 1);
        }

        if (saveShots) {
            // 为让 EXPLAIN ANALYZE 树和 CTE SQL 都充分展示，截取 1440x900 完整窗口
            pumpEventsMs(250);
            QPixmap pm = win.grab();
            AURRY_EXPECT_EQ(pm.width(), 1440);
            AURRY_EXPECT_EQ(pm.height(), 900);
            AURRY_EXPECT_TRUE(pm.save(shotDir.filePath(QStringLiteral("sql_workbench_light.png"))));
        }
    }

    // =========================================================================
    // 3. 通用表对比视图：语义 KPI 胶囊 (新增/删除/变更/一致) + 差异单元格高亮
    //    截图 2: table_diff_light.png
    // =========================================================================
    win.switchViewMode(2);
    AURRY_EXPECT_EQ(win.currentViewMode(), 2);
    auto* diffView = win.findChild<TableDiffView*>();
    AURRY_EXPECT_TRUE(diffView != nullptr);

    if (diffView) {
        diffView->refreshRelations();
        TableDiffSpec dspec;
        dspec.left_relation = "snapshot_q1_base";
        dspec.right_relation = "snapshot_q1_revised";
        dspec.key_columns = {"order_no"};
        dspec.compare_columns = {"region", "category", "amount", "qty"};
        dspec.numeric_tolerance = 0.0;
        diffView->setSpec(dspec);
        diffView->runDiff();
        pumpEventsMs(500);

        const auto sum = diffView->lastSummary();
        AURRY_EXPECT_EQ(sum.added_rows, 5);    // 25..29
        AURRY_EXPECT_EQ(sum.removed_rows, 3);  // 01, 03, 06
        AURRY_EXPECT_EQ(sum.changed_rows, 7);  // 02, 04, 05, 08, 10, 12, 14
        AURRY_EXPECT_EQ(sum.unchanged_rows, 14);
        AURRY_EXPECT_EQ(sum.total_rows, 29);

        if (saveShots) {
            pumpEventsMs(250);
            QPixmap pm = win.grab();
            AURRY_EXPECT_EQ(pm.width(), 1440);
            AURRY_EXPECT_EQ(pm.height(), 900);
            AURRY_EXPECT_TRUE(pm.save(shotDir.filePath(QStringLiteral("table_diff_light.png"))));
        }

        // 测试状态胶囊筛选 ("变更")
        diffView->setStatusFilter(QStringLiteral("变更"));
        pumpEventsMs(200);
        AURRY_EXPECT_EQ(diffView->currentSpec().status_filter, std::string("变更"));
        diffView->setStatusFilter({});
        pumpEventsMs(200);
    }

    // =========================================================================
    // 4. 主窗口 + ⌘K 命令面板浮层
    //    截图 3: command_palette_light.png
    // =========================================================================
    win.switchViewMode(0);
    win.activateSheet(sheetId);
    pumpEventsMs(450);

    bool capturedPalette = false;
    QTimer::singleShot(150, &win, [&]() {
        auto* pal = qobject_cast<CommandPalette*>(QApplication::activeModalWidget());
        if (!pal) {
            pal = win.findChild<CommandPalette*>();
        }
        AURRY_EXPECT_TRUE(pal != nullptr);
        if (pal) {
            AURRY_EXPECT_TRUE(pal->filteredCount() >= 10);
            pumpEventsMs(120);
            if (saveShots) {
                QPixmap basePm = win.grab();
                QPixmap palPm = pal->grab();
                QPainter painter(&basePm);
                // 柔和半透明 O3 遮罩突出浮层层次
                painter.fillRect(basePm.rect(), ThemeManager::instance().palette().scrim_overlay);
                const int px = (basePm.width() - palPm.width()) / 2;
                const int py = std::max(56, basePm.height() / 7);
                painter.drawPixmap(px, py, palPm);
                painter.end();
                AURRY_EXPECT_EQ(basePm.width(), 1440);
                AURRY_EXPECT_EQ(basePm.height(), 900);
                capturedPalette =
                    basePm.save(shotDir.filePath(QStringLiteral("command_palette_light.png")));
                AURRY_EXPECT_TRUE(capturedPalette);
            } else {
                capturedPalette = true;
            }
            pal->reject();
        }
    });
    win.openCommandPalette();
    AURRY_EXPECT_TRUE(capturedPalette);

    // =========================================================================
    // 4b. Porcelain Light 主窗口 + 离线数据导入向导 (长编码保护 + 实时预览)
    //     截图 4: import_wizard_light.png
    // =========================================================================
    const QString importDemoCsv = tmpDir.filePath(QStringLiteral("customer_transactions_2025.csv"));
    {
        QFile f(importDemoCsv);
        AURRY_EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("\xEF\xBB\xBF");
        f.write("交易流水号,证件编号,机构代码,大区,城市,品类,交易日期,金额\n");
        f.write("6222020200123456789,11010119900101123X,000123,华东,上海,电子设备,2025-03-01,18500.50\n");
        f.write("6222020200987654321,310101198812120019,000456,华南,深圳,软件服务,2025-03-02,24300.00\n");
        f.write("6222020200555666777,440101199205064568,001088,华北,北京,工业配件,2025-03-03,9620.75\n");
        f.write("6222020200111222333,51010119950819002X,000007,西南,成都,办公用品,2025-03-04,5480.20\n");
        f.write("6222020200444333222,330101199103240081,000219,华东,杭州,电子设备,2025-03-05,31200.00\n");
        f.write("6222020200777888999,320101199411110045,000602,华东,南京,软件服务,2025-03-06,12980.40\n");
        f.close();
    }

    win.switchViewMode(0);
    win.activateSheet(sheetId);
    pumpEventsMs(300);

    bool capturedImportWizard = false;
    QTimer::singleShot(180, &win, [&]() {
        auto* wiz = qobject_cast<ImportWizard*>(QApplication::activeModalWidget());
        if (!wiz) {
            wiz = win.findChild<ImportWizard*>();
        }
        AURRY_EXPECT_TRUE(wiz != nullptr);
        if (wiz) {
            pumpEventsMs(180);
            AURRY_EXPECT_EQ(wiz->previewRowCount(), 6);
            AURRY_EXPECT_EQ(wiz->schemaRowCount(), 8);
            if (saveShots) {
                QPixmap basePm = win.grab();
                QPixmap wizPm = wiz->grab();
                QPainter painter(&basePm);
                painter.fillRect(basePm.rect(), ThemeManager::instance().palette().scrim_overlay);
                const int px = std::max(0, (basePm.width() - wizPm.width()) / 2);
                const int py = std::max(0, (basePm.height() - wizPm.height()) / 2);
                painter.drawPixmap(px, py, wizPm);
                painter.end();
                AURRY_EXPECT_EQ(basePm.width(), 1440);
                AURRY_EXPECT_EQ(basePm.height(), 900);
                capturedImportWizard =
                    basePm.save(shotDir.filePath(QStringLiteral("import_wizard_light.png")));
                AURRY_EXPECT_TRUE(capturedImportWizard);
            } else {
                capturedImportWizard = true;
            }
            wiz->reject();
        }
    });
    win.openImportWizard(importDemoCsv);
    AURRY_EXPECT_TRUE(capturedImportWizard);

    // =========================================================================
    // 5. .aurrydb 单文件工程保存与独立 MainWindow 重载闭环
    // =========================================================================
    const QString projPath = tmpDir.filePath(QStringLiteral("e2e_smoke_project.aurrydb"));
    AURRY_EXPECT_TRUE(win.saveWorkspaceAs(projPath));
    AURRY_EXPECT_TRUE(QFile::exists(projPath));

    const auto* palBeforeReload = &ThemeManager::instance().palette();
    auto engine2 = create_duckdb_engine();
    auto ingest2 = create_ingest_service(engine2.get());
    MainWindow win2(engine2.get(), compiler.get(), ingest2.get());
    AURRY_EXPECT_TRUE(win2.openWorkspaceFile(projPath));
    AURRY_EXPECT_EQ(win2.sheetCount(), 2);
    AURRY_EXPECT_TRUE(win2.activeSheetSql().contains(QStringLiteral("step_3")));

    // 校验 .aurrydb 重载后严格保持不可变单浅色 Origami O3 调色板
    const auto& palAfterReload = ThemeManager::instance().palette();
    AURRY_EXPECT_TRUE(&palAfterReload == palBeforeReload);
    AURRY_EXPECT_EQ(palAfterReload.bg_canvas.rgb(), o3::kPaper);
    AURRY_EXPECT_EQ(palAfterReload.bg_surface.rgb(), o3::kWhite);
    AURRY_EXPECT_EQ(palAfterReload.text_primary.rgb(), o3::kBlack80);
    AURRY_EXPECT_EQ(palAfterReload.accent.rgb(), o3::kTeal);

    // 校验 SQL 工作台标签页也完整恢复
    auto* wb2 = win2.findChild<SqlWorkbench*>();
    AURRY_EXPECT_TRUE(wb2 != nullptr);
    if (wb2) {
        AURRY_EXPECT_TRUE(wb2->currentSql().contains(QStringLiteral("filtered_orders")));
    }

    return aurry_test_summary("test_e2e_ui_smoke");
}
