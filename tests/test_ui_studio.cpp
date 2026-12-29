#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"
#include "ui/studio/command_palette.hpp"
#include "ui/studio/drill_bar.hpp"
#include "ui/studio/export_dialog.hpp"
#include "ui/studio/import_wizard.hpp"
#include "ui/studio/main_window.hpp"
#include "ui/studio/pipeline_panel.hpp"
#include "ui/studio/sql_workbench.hpp"
#include "ui/studio/step_editors.hpp"
#include "ui/studio/studio_helpers.hpp"
#include "ui/studio/table_diff_view.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPixmap>
#include <QTemporaryDir>
#include <QThread>

#include <cstdlib>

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

std::vector<ColumnSchema> sampleColumns() {
    return {
        ColumnSchema{"order_id", "VARCHAR", LogicalCategory::Text, false, true},
        ColumnSchema{"region", "VARCHAR", LogicalCategory::Text, true, false},
        ColumnSchema{"province", "VARCHAR", LogicalCategory::Text, true, false},
        ColumnSchema{"amount", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        ColumnSchema{"budget", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        ColumnSchema{"order_date", "DATE", LogicalCategory::Date, true, false},
    };
}

void seedUniversalTables(IQueryEngine* engine) {
    // 100% 通用零售/订单与地区维表数据集（零特定业务模板）
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_2025 AS
        SELECT
            '0002025' || LPAD(CAST(i AS VARCHAR), 11, '0') AS order_no,
            CASE (i % 4)
                WHEN 0 THEN '华东'
                WHEN 1 THEN '华南'
                WHEN 2 THEN '华北'
                ELSE '西南'
            END AS region,
            CASE (i % 8)
                WHEN 0 THEN '江苏'
                WHEN 1 THEN '广东'
                WHEN 2 THEN '北京'
                WHEN 3 THEN '四川'
                WHEN 4 THEN '浙江'
                WHEN 5 THEN '福建'
                WHEN 6 THEN '山东'
                ELSE '重庆'
            END AS province,
            CASE (i % 4)
                WHEN 0 THEN '电子设备'
                WHEN 1 THEN '办公用品'
                WHEN 2 THEN '工业配件'
                ELSE '软件服务'
            END AS category,
            DATE '2025-01-01' + CAST((i % 90) AS INTEGER) AS order_date,
            CAST(ROUND(1500.0 + ((i * 7919) % 48000) / 10.0, 2) AS DECIMAL(18,2)) AS amount,
            CAST(ROUND(2000.0 + ((i * 4127) % 42000) / 10.0, 2) AS DECIMAL(18,2)) AS budget,
            CAST(1 + (i % 25) AS INTEGER) AS qty,
            CASE WHEN (i % 13) = 0 THEN NULL ELSE '常规批次-' || CAST((i % 6) + 1 AS VARCHAR) END AS note
        FROM range(1, 241) AS t(i);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_snapshot_a AS
        SELECT order_no, region, category, amount, qty
        FROM orders_2025
        WHERE order_no <= '000202500000000020';
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE orders_snapshot_b AS
        SELECT
            order_no,
            region,
            category,
            CASE WHEN order_no IN ('000202500000000002', '000202500000000005')
                 THEN amount + 500.00 ELSE amount END AS amount,
            qty
        FROM orders_2025
        WHERE order_no > '000202500000000001' AND order_no <= '000202500000000023';
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE dim_region AS
        SELECT * FROM (VALUES
            ('华东', '华东中心', 'A级'),
            ('华南', '华南中心', 'A级'),
            ('华北', '华北中心', 'B级'),
            ('西南', '西南中心', 'B级')
        ) AS t(region, center_name, tier);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE dim_region_dup AS
        SELECT * FROM dim_region
        UNION ALL
        SELECT '华东', '华东分中心', 'A+级';
    )SQL").has_value());
}

void testCommandPalette() {
    CommandPalette pal;
    bool triggeredImport = false;
    bool triggeredTheme = false;

    pal.setCommands({
        PaletteCommand{QStringLiteral("import"), QStringLiteral("数据"),
                       QStringLiteral("导入本地数据"), QStringLiteral("CSV/XLSX"),
                       QStringLiteral("⌘I"), QStringLiteral("import csv"),
                       [&]() { triggeredImport = true; }, std::nullopt},
        PaletteCommand{QStringLiteral("sql"), QStringLiteral("视图"),
                       QStringLiteral("切换到 SQL 工作台"), QString(),
                       QStringLiteral("⌘2"), QStringLiteral("sql workbench"), {}, std::nullopt},
        PaletteCommand{QStringLiteral("theme"), QStringLiteral("外观"),
                       QStringLiteral("切换浅色/深色主题"), QString(),
                       QStringLiteral("⌘⇧D"), QStringLiteral("dark light theme"),
                       [&]() { triggeredTheme = true; }, std::nullopt},
    });

    AURRY_EXPECT_EQ(pal.filteredCount(), 3);
    pal.setFilterText(QStringLiteral("深色"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_EQ(pal.filteredCommandIds().first().toStdString(), std::string("theme"));
    AURRY_EXPECT_TRUE(pal.triggerIndex(0));
    AURRY_EXPECT_TRUE(triggeredTheme);
    AURRY_EXPECT_FALSE(triggeredImport);

    pal.setFilterText(QStringLiteral("csv"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_TRUE(pal.triggerIndex(0));
    AURRY_EXPECT_TRUE(triggeredImport);
}

void testAllEightStepEditors(IQueryEngine* engine, IPipelineCompiler* compiler) {
    StepEditorContext ctx;
    ctx.engine = engine;
    ctx.compiler = compiler;
    ctx.inputColumns = sampleColumns();
    ctx.catalogRelations = {
        RelationInfo{"dim_region", RelationKind::Table, 4, 3, ""},
        RelationInfo{"dim_region_dup", RelationKind::Table, 5, 3, ""},
        RelationInfo{"orders_2025", RelationKind::Table, 240, 9, ""},
    };
    ctx.prevStepSql = QStringLiteral("SELECT * FROM \"orders_2025\"");

    // 1. ColumnOpsStepDialog
    {
        ColumnOpsSpec spec;
        spec.selected_columns = {"order_id", "region", "amount"};
        ColumnAction a1;
        a1.op = ColumnActionKind::Cast;
        a1.column = "amount";
        a1.target_type = "DECIMAL(18,2)";
        a1.safe_try_cast = true;
        ColumnAction a2;
        a2.op = ColumnActionKind::Rename;
        a2.column = "region";
        a2.new_name = "area";
        spec.actions = {a1, a2};

        PipelineStep init{"stp_1", StepKind::ColumnOps, "清洗列", true, spec};
        ColumnOpsStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        AURRY_EXPECT_TRUE(out.kind == StepKind::ColumnOps);
        const auto& os = std::get<ColumnOpsSpec>(out.spec);
        AURRY_EXPECT_EQ(os.selected_columns.size(), 3u);
        AURRY_EXPECT_EQ(os.actions.size(), 2u);
        AURRY_EXPECT_EQ(os.actions[0].target_type, std::string("DECIMAL(18,2)"));
        AURRY_EXPECT_TRUE(os.actions[0].safe_try_cast);
        AURRY_EXPECT_EQ(os.actions[1].new_name, std::string("area"));
    }

    // 2. FilterStepDialog (嵌套组 + 按列对比 + 批量 IN 保留前导零)
    {
        FilterSpec spec;
        spec.root = FilterNode::make_group(LogicOp::And, false);
        FilterNode c1 = FilterNode::make_condition("amount", FilterOp::Gt, "budget", "number");
        c1.compare_to_column = true;
        FilterNode c2 = FilterNode::make_condition("order_id", FilterOp::InList, "", "text");
        c2.values = {"000123456789012345", "000987654321098765"};
        FilterNode sub = FilterNode::make_group(LogicOp::Or, true);
        sub.children.push_back(FilterNode::make_condition("region", FilterOp::IsNull));
        spec.root.children = {c1, c2, sub};

        PipelineStep init{"stp_2", StepKind::Filter, "组合筛选", true, spec};
        FilterStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& fs = std::get<FilterSpec>(out.spec);
        AURRY_EXPECT_EQ(fs.root.children.size(), 3u);
        AURRY_EXPECT_TRUE(fs.root.children[0].compare_to_column);
        AURRY_EXPECT_EQ(fs.root.children[0].value, std::string("budget"));
        AURRY_EXPECT_EQ(fs.root.children[1].values.size(), 2u);
        AURRY_EXPECT_EQ(fs.root.children[1].values[0], std::string("000123456789012345"));
        AURRY_EXPECT_TRUE(fs.root.children[2].is_group);
        AURRY_EXPECT_TRUE(fs.root.children[2].negate);
    }

    // 3. ComputeWindowStepDialog (Expression + CaseWhen + Window)
    {
        ComputeWindowSpec spec;
        ComputeItem e1;
        e1.output_column = "variance";
        e1.mode = ComputeMode::Expression;
        e1.expression = "\"amount\" - \"budget\"";

        ComputeItem w1;
        w1.output_column = "region_share";
        w1.mode = ComputeMode::Window;
        w1.window_func = WindowFunc::PctOfGroup;
        w1.target_column = "amount";
        w1.partition_by = {"region"};
        w1.order_by = {SortSpec{"amount", false, false}};
        spec.items = {e1, w1};

        PipelineStep init{"stp_3", StepKind::ComputeWindow, "派生与占比", true, spec};
        ComputeWindowStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& cs = std::get<ComputeWindowSpec>(out.spec);
        AURRY_EXPECT_EQ(cs.items.size(), 2u);
        AURRY_EXPECT_EQ(cs.items[0].expression, std::string("\"amount\" - \"budget\""));
        AURRY_EXPECT_TRUE(cs.items[1].window_func == WindowFunc::PctOfGroup);
        AURRY_EXPECT_EQ(cs.items[1].partition_by.size(), 1u);
    }

    // 4. AggregatePivotStepDialog (GroupBy + Rollup + Agg + Having)
    {
        AggregatePivotSpec spec;
        spec.mode = AggregateMode::GroupBy;
        spec.group_by = {"region", "province"};
        spec.rollup = true;
        spec.aggregations = {
            AggSpec{AggFunc::CountAll, "", "笔数", 0.95, ",", false},
            AggSpec{AggFunc::Sum, "amount", "金额合计", 0.95, ",", false},
            AggSpec{AggFunc::Quantile, "amount", "P95金额", 0.95, ",", false},
        };
        FilterNode hav = FilterNode::make_group(LogicOp::And, false);
        hav.children.push_back(FilterNode::make_condition("金额合计", FilterOp::Gt, "5000", "number"));
        spec.having = hav;

        PipelineStep init{"stp_4", StepKind::AggregatePivot, "地区汇总", true, spec};
        AggregatePivotStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& as = std::get<AggregatePivotSpec>(out.spec);
        AURRY_EXPECT_TRUE(as.rollup);
        AURRY_EXPECT_EQ(as.group_by.size(), 2u);
        AURRY_EXPECT_EQ(as.aggregations.size(), 3u);
        AURRY_EXPECT_TRUE(as.having.has_value());
    }

    // 5. JoinSetOpStepDialog + 真实异步关联匹配率与扇出膨胀预检！
    {
        JoinSetOpSpec spec;
        spec.mode = JoinSetMode::Join;
        spec.right_source = "dim_region_dup";
        spec.join_type = JoinType::Left;
        spec.keys = {JoinKeyPair{"region", "region", true}};
        spec.right_prefix = "维度_";

        PipelineStep init{"stp_5", StepKind::JoinSetOp, "关联地区维表", true, spec};
        JoinSetOpStepDialog dlg(ctx, &init);
        dlg.triggerPreflightNow();
        pumpEventsMs(250);
        const QString pf = dlg.preflightSummaryText();
        AURRY_EXPECT_TRUE(pf.contains(QStringLiteral("左匹配率")));
        AURRY_EXPECT_TRUE(pf.contains(QStringLiteral("扇出膨胀警示")));

        PipelineStep out = dlg.buildStep();
        const auto& js = std::get<JoinSetOpSpec>(out.spec);
        AURRY_EXPECT_TRUE(js.mode == JoinSetMode::Join);
        AURRY_EXPECT_EQ(js.right_source, std::string("dim_region_dup"));
        AURRY_EXPECT_EQ(js.keys.size(), 1u);
        AURRY_EXPECT_TRUE(js.keys[0].null_safe);
    }

    // 6. DedupeSampleStepDialog
    {
        DedupeSampleSpec spec;
        spec.mode = DedupeSampleMode::Sample;
        spec.sample_method = SampleMethod::Stratified;
        spec.sample_size_mode = SampleSizeMode::Percent;
        spec.sample_value = 10.0;
        spec.seed = 2025;
        spec.stratify_columns = {"region"};

        PipelineStep init{"stp_6", StepKind::DedupeSample, "分层抽样", true, spec};
        DedupeSampleStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& ds = std::get<DedupeSampleSpec>(out.spec);
        AURRY_EXPECT_TRUE(ds.mode == DedupeSampleMode::Sample);
        AURRY_EXPECT_TRUE(ds.sample_method == SampleMethod::Stratified);
        AURRY_EXPECT_EQ(ds.seed, 2025);
        AURRY_EXPECT_EQ(ds.stratify_columns.size(), 1u);
    }

    // 7. SortSliceStepDialog
    {
        SortSliceSpec spec;
        spec.sort_keys = {SortSpec{"amount", false, false}, SortSpec{"order_id", true, true}};
        spec.slice_mode = SliceMode::TopN;
        spec.limit = 50;
        spec.rank_column = "amount";

        PipelineStep init{"stp_7", StepKind::SortSlice, "Top 50 金额", true, spec};
        SortSliceStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& ss = std::get<SortSliceSpec>(out.spec);
        AURRY_EXPECT_EQ(ss.sort_keys.size(), 2u);
        AURRY_EXPECT_TRUE(ss.slice_mode == SliceMode::TopN);
        AURRY_EXPECT_EQ(ss.limit, 50);
        AURRY_EXPECT_EQ(ss.rank_column, std::string("amount"));
    }

    // 8. RawSqlStepDialog
    {
        RawSqlSpec spec;
        spec.sql = "SELECT * FROM _prev WHERE amount > 0";
        PipelineStep init{"stp_8", StepKind::RawSql, "自定义过滤 SQL", true, spec};
        RawSqlStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        const auto& rs = std::get<RawSqlSpec>(out.spec);
        AURRY_EXPECT_TRUE(rs.sql.find("_prev") != std::string::npos);
    }
}

void testDrillBarAndHierarchyDialog() {
    auto cols = sampleColumns();
    HierarchyEditorDialog dlg(QStringLiteral("orders_2025"), cols, {});
    dlg.addColumnPathHierarchy(QStringLiteral("地区三级"),
                               {{QStringLiteral("大区"), QStringLiteral("region")},
                                {QStringLiteral("省份"), QStringLiteral("province")}});
    dlg.addDatePartHierarchy(QStringLiteral("下单日期"), QStringLiteral("order_date"));
    auto hiers = dlg.hierarchies();
    AURRY_EXPECT_EQ(hiers.size(), 2u);
    AURRY_EXPECT_TRUE(hiers[0].kind == HierarchyKind::ColumnPath);
    AURRY_EXPECT_EQ(hiers[0].levels.size(), 2u);
    AURRY_EXPECT_TRUE(hiers[1].kind == HierarchyKind::DatePart);
    AURRY_EXPECT_EQ(hiers[1].levels.size(), 4u);

    DrillBar bar;
    bar.setHierarchies(hiers, studio::toQ(hiers[0].id));
    DrillState st;
    st.active = true;
    st.hierarchy_id = hiers[0].id;
    st.current_level = 1;
    st.path_filters = {DrillPathFilter{0, "大区", "华东", false}};
    bar.setDrillState(hiers[0], st);
    AURRY_EXPECT_EQ(bar.breadcrumbChipCount(), 3);

    bar.setDrillThroughBanner(true, QStringLiteral("region=华东"));
    AURRY_EXPECT_TRUE(bar.isDrillThroughActive());
    bar.setDrillThroughBanner(false);
    AURRY_EXPECT_FALSE(bar.isDrillThroughActive());
}

void testPipelinePanel() {
    PipelinePanel panel;
    PipelineDef pipe;
    pipe.source_relation = "orders_2025";
    PipelineStep s1{"stp_a", StepKind::Filter, "金额筛选", true, FilterSpec{}};
    PipelineStep s2{"stp_b", StepKind::SortSlice, "金额降序", true, SortSliceSpec{}};
    pipe.steps = {s1, s2};

    QString sampleSql = QStringLiteral("WITH _src AS (SELECT * FROM \"orders_2025\") SELECT * FROM _src");
    panel.setPipeline(pipe, 1, sampleSql);
    AURRY_EXPECT_EQ(panel.displayedStepCount(), 2);
    AURRY_EXPECT_EQ(panel.previewSql().toStdString(), sampleSql.toStdString());
}

void testSqlWorkbench(IQueryEngine* engine, IPipelineCompiler* compiler, IIngestService* ingest) {
    SqlWorkbench wb(engine, compiler, ingest);
    wb.refreshCatalogSchema();
    AURRY_EXPECT_EQ(wb.tabCount(), 1);

    wb.setCurrentSql(QStringLiteral(
        "-- 参数化地区订单查询\n"
        "/* 块注释中 $ignored 不会被提取 */\n"
        "SELECT region, COUNT(*) AS cnt, SUM(amount) AS total_amt\n"
        "FROM orders_2025\n"
        "WHERE region = $region AND amount >= $min_amt\n"
        "GROUP BY region;"));

    auto params = wb.detectedParams();
    AURRY_EXPECT_EQ(params.size(), 2);
    AURRY_EXPECT_EQ(params[0].toStdString(), std::string("region"));
    AURRY_EXPECT_EQ(params[1].toStdString(), std::string("min_amt"));

    wb.setParamValue(QStringLiteral("region"), QStringLiteral("华东"), QStringLiteral("text"));
    wb.setParamValue(QStringLiteral("min_amt"), QStringLiteral("2000"), QStringLiteral("number"));

    wb.formatCurrentSql();
    AURRY_EXPECT_TRUE(wb.currentSql().contains(QStringLiteral("SELECT")));

    // 真实执行参数化 SQL 与 EXPLAIN ANALYZE
    wb.runCurrentStatement();
    pumpEventsMs(250);
    wb.runExplainAnalyze();
    pumpEventsMs(250);

    const QByteArray shotDirEnv = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));
        wb.resize(1200, 760);
        wb.show();
        pumpEventsMs(200);
        AURRY_EXPECT_TRUE(wb.grab().save(outDir.filePath(QStringLiteral("verify_sql_workbench.png"))));
    }

    wb.addNewTab(QStringLiteral("查询 2"), QStringLiteral("SELECT 1 AS a;"));
    AURRY_EXPECT_EQ(wb.tabCount(), 2);

    auto exported = wb.exportTabs();
    AURRY_EXPECT_EQ(exported.size(), 2u);

    SqlWorkbench wb2(engine, compiler, ingest);
    wb2.restoreTabs(exported);
    AURRY_EXPECT_EQ(wb2.tabCount(), 2);

    // 上下文补全分析
    auto ctx1 = studio::analyzeSqlCompletionContext(QStringLiteral("SELECT * FROM ord"), 17);
    AURRY_EXPECT_TRUE(ctx1.kind == studio::SqlCompletionKind::FromOrJoinTable);
    AURRY_EXPECT_EQ(ctx1.prefix.toStdString(), std::string("ord"));

    auto ctx2 = studio::analyzeSqlCompletionContext(
        QStringLiteral("SELECT o.am FROM orders_2025 AS o"), 11);
    AURRY_EXPECT_TRUE(ctx2.kind == studio::SqlCompletionKind::QualifiedColumn);
    AURRY_EXPECT_EQ(ctx2.qualifier.toStdString(), std::string("o"));
    AURRY_EXPECT_EQ(ctx2.prefix.toStdString(), std::string("am"));
    AURRY_EXPECT_EQ(ctx2.aliases["o"], std::string("orders_2025"));
}

void testTableDiffViewReal(IQueryEngine* engine, IPipelineCompiler* compiler, IIngestService* ingest) {
    TableDiffView diff(engine, compiler, ingest);
    diff.refreshRelations();

    TableDiffSpec spec;
    spec.left_relation = "orders_snapshot_a";
    spec.right_relation = "orders_snapshot_b";
    spec.key_columns = {"order_no"};
    spec.compare_columns = {"region", "category", "amount", "qty"};
    spec.numeric_tolerance = 0.0;
    spec.ignore_whitespace = false;
    spec.ignore_case = false;

    diff.setSpec(spec);
    diff.runDiff();
    pumpEventsMs(200);

    const auto sum = diff.lastSummary();
    AURRY_EXPECT_EQ(sum.added_rows, 3);    // 21, 22, 23
    AURRY_EXPECT_EQ(sum.removed_rows, 1);  // 01
    AURRY_EXPECT_EQ(sum.changed_rows, 2);  // 02, 05
    AURRY_EXPECT_EQ(sum.unchanged_rows, 17);
    AURRY_EXPECT_EQ(sum.total_rows, 23);

    diff.setStatusFilter(QStringLiteral("变更"));
    AURRY_EXPECT_EQ(diff.currentSpec().status_filter, std::string("变更"));

    const QByteArray shotDirEnv = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));
        diff.setStatusFilter(QString());
        diff.resize(1200, 760);
        diff.show();
        pumpEventsMs(250);
        AURRY_EXPECT_TRUE(diff.grab().save(outDir.filePath(QStringLiteral("verify_table_diff_kpi.png"))));
    }
}

void testImportWizardAndExportDialog(IIngestService* ingest, IQueryEngine* engine) {
    QTemporaryDir tmpDir;
    AURRY_EXPECT_TRUE(tmpDir.isValid());
    const QString csvPath = tmpDir.filePath(QStringLiteral("sample_records.csv"));
    {
        QFile f(csvPath);
        AURRY_EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("account_no,region,amount\n000123456789012345,华东,12500.50\n000987654321098765,华南,8300.00\n");
        f.close();
    }

    ImportWizard wiz(ingest, engine);
    wiz.setInitialPath(csvPath);
    AURRY_EXPECT_EQ(wiz.previewRowCount(), 2);
    AURRY_EXPECT_EQ(wiz.schemaRowCount(), 3);
    wiz.setTargetName(QStringLiteral("sample_records"));
    wiz.setImportMode(ImportMode::ManagedTable);
    ImportRequest req = wiz.buildRequest();
    AURRY_EXPECT_EQ(req.target_name, std::string("sample_records"));
    AURRY_EXPECT_TRUE(req.mode == ImportMode::ManagedTable);
    AURRY_EXPECT_TRUE(req.csv.protect_long_ids);

    wiz.startImport();
    pumpEventsMs(400);
    AURRY_EXPECT_TRUE(wiz.lastResult().has_value());
    if (wiz.lastResult().has_value()) {
        AURRY_EXPECT_EQ(wiz.lastResult()->row_count, 2);
    }

    ExportDialog exp(ingest, QStringLiteral("SELECT * FROM orders_2025 LIMIT 10"),
                     QStringLiteral("report_out"));
    exp.setFormatChoice(ExportDialog::FormatChoice::Xlsx);
    const QString xlsxOut = tmpDir.filePath(QStringLiteral("report_out.xlsx"));
    exp.setOutputPath(xlsxOut);
    AURRY_EXPECT_TRUE(exp.outputPath().endsWith(QStringLiteral(".xlsx")));
    ExportRequest er = exp.buildRequest();
    AURRY_EXPECT_TRUE(er.format == ExportFormat::Xlsx);
    exp.startExport();
    pumpEventsMs(400);
    AURRY_EXPECT_TRUE(exp.lastResult().has_value());
    AURRY_EXPECT_TRUE(QFile::exists(xlsxOut));

    exp.setFormatChoice(ExportDialog::FormatChoice::SqlScript);
    AURRY_EXPECT_TRUE(exp.outputPath().endsWith(QStringLiteral(".sql")));
    AURRY_EXPECT_TRUE(exp.buildRequest().format == ExportFormat::SqlScript);
}

void testMainWindowFullIntegrationAndScreenshots(IQueryEngine* engine,
                                                 IPipelineCompiler* compiler,
                                                 IIngestService* ingest) {
    ThemeManager::instance().setMode(ThemeMode::Light);
    MainWindow win(engine, compiler, ingest);
    win.resize(1440, 900);
    AURRY_EXPECT_TRUE(win.windowTitle().contains("Aurry"));
    AURRY_EXPECT_EQ(win.currentViewMode(), 0);
    AURRY_EXPECT_TRUE(win.thousandSeparatorEnabled());

    // 先在空工作表状态渲染高颜值 Welcome 空态画布截图
    const QByteArray shotDirEnv = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));
        win.refreshCatalog();
        win.show();
        pumpEventsMs(220);
        QPixmap welcomePm = win.grab();
        AURRY_EXPECT_TRUE(welcomePm.save(outDir.filePath(QStringLiteral("studio_welcome_light.png"))));
    }

    win.refreshCatalog();
    QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                              QStringLiteral("2025 订单分析"));
    AURRY_EXPECT_FALSE(sid.isEmpty());
    AURRY_EXPECT_EQ(win.sheetCount(), 1);

    // 步骤 1: 条件筛选 amount >= 2000
    PipelineStep s1;
    s1.id = generate_id("stp");
    s1.kind = StepKind::Filter;
    s1.label = "筛选金额 >= 2,000";
    FilterSpec fspec;
    fspec.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "2000", "number"));
    s1.spec = fspec;
    win.appendStepToActiveSheet(s1);

    // 步骤 2: 派生计算与窗口占比
    PipelineStep s2;
    s2.id = generate_id("stp");
    s2.kind = StepKind::ComputeWindow;
    s2.label = "计算差额与区域占比";
    ComputeWindowSpec cspec;
    ComputeItem cDiff;
    cDiff.output_column = "差额";
    cDiff.mode = ComputeMode::Expression;
    cDiff.expression = "\"amount\" - \"budget\"";
    ComputeItem cShare;
    cShare.output_column = "区域占比";
    cShare.mode = ComputeMode::Window;
    cShare.window_func = WindowFunc::PctOfGroup;
    cShare.target_column = "amount";
    cShare.partition_by = {"region"};
    cspec.items = {cDiff, cShare};
    s2.spec = cspec;
    win.appendStepToActiveSheet(s2);

    // 步骤 3: 按金额降序排列
    PipelineStep s3;
    s3.id = generate_id("stp");
    s3.kind = StepKind::SortSlice;
    s3.label = "按金额降序排列";
    SortSliceSpec sspec;
    sspec.sort_keys = {SortSpec{"amount", false, false}};
    s3.spec = sspec;
    win.appendStepToActiveSheet(s3);

    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("WITH")));
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));

    // 校验时间旅行（回溯到步骤 1 与原始数据源，再恢复全部步骤）
    win.setActiveSheetPreviewStep(0);
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_1")));
    AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_3")));
    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewSourceOnly);
    AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_1")));
    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));

    // 展开探索性图表并配置按省份汇总金额的柱状图
    ChartSpec barSpec;
    barSpec.type = ChartType::Bar;
    barSpec.x_column = "province";
    barSpec.y_column = "amount";
    barSpec.title = "各省份订单金额分布";
    win.setActiveSheetChartSpec(barSpec);
    win.setActiveSheetChartVisible(true);
    win.show();
    pumpEventsMs(500);

    // 若指定了截图输出目录，则渲染真实 1440x900 Light / Dark 全窗体截屏
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));

        ThemeManager::instance().setMode(ThemeMode::Light);
        pumpEventsMs(300);
        QPixmap lightPm = win.grab();
        AURRY_EXPECT_TRUE(lightPm.save(outDir.filePath(QStringLiteral("studio_porcelain_light.png"))));

        ThemeManager::instance().setMode(ThemeMode::Dark);
        pumpEventsMs(300);
        QPixmap darkPm = win.grab();
        AURRY_EXPECT_TRUE(darkPm.save(outDir.filePath(QStringLiteral("studio_slate_dark.png"))));

        ThemeManager::instance().setMode(ThemeMode::Light);
        pumpEventsMs(150);
    }

    // 验证视图切换、主题切换与千分位切换
    win.switchViewMode(1);
    AURRY_EXPECT_EQ(win.currentViewMode(), 1);
    win.switchViewMode(2);
    AURRY_EXPECT_EQ(win.currentViewMode(), 2);
    win.switchViewMode(0);
    AURRY_EXPECT_EQ(win.currentViewMode(), 0);

    win.toggleTheme();
    AURRY_EXPECT_TRUE(ThemeManager::instance().mode() == ThemeMode::Dark);
    win.toggleTheme();
    AURRY_EXPECT_TRUE(ThemeManager::instance().mode() == ThemeMode::Light);

    win.setThousandSeparatorEnabled(false);
    AURRY_EXPECT_FALSE(win.thousandSeparatorEnabled());
    win.setThousandSeparatorEnabled(true);
    AURRY_EXPECT_TRUE(win.thousandSeparatorEnabled());

    // 验证 .aurrydb 单文件工程保存与完整恢复
    QTemporaryDir wsDir;
    AURRY_EXPECT_TRUE(wsDir.isValid());
    const QString wsFile = wsDir.filePath(QStringLiteral("demo_project.aurrydb"));
    AURRY_EXPECT_TRUE(win.saveWorkspaceAs(wsFile));
    AURRY_EXPECT_TRUE(QFile::exists(wsFile));

    auto engine2 = create_duckdb_engine();
    auto ingest2 = create_ingest_service(engine2.get());
    MainWindow win2(engine2.get(), compiler, ingest2.get());
    AURRY_EXPECT_TRUE(win2.openWorkspaceFile(wsFile));
    AURRY_EXPECT_EQ(win2.sheetCount(), 1);
    AURRY_EXPECT_TRUE(win2.activeSheetSql().contains(QStringLiteral("step_3")));
}

} // namespace

int main(int argc, char* argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    seedUniversalTables(engine.get());
    auto compiler = create_pipeline_compiler();
    auto ingest = create_ingest_service(engine.get());

    testCommandPalette();
    testAllEightStepEditors(engine.get(), compiler.get());
    testDrillBarAndHierarchyDialog();
    testPipelinePanel();
    testSqlWorkbench(engine.get(), compiler.get(), ingest.get());
    testTableDiffViewReal(engine.get(), compiler.get(), ingest.get());
    testImportWizardAndExportDialog(ingest.get(), engine.get());
    testMainWindowFullIntegrationAndScreenshots(engine.get(), compiler.get(), ingest.get());

    return aurry_test_summary("test_ui_studio");
}
