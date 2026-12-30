#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"
#include "ui/charts/exploratory_chart_widget.hpp"
#include "ui/grid/data_grid_view.hpp"
#include "ui/grid/profile_header_view.hpp"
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
#include "ui/theme/aurry_controls.hpp"
#include "ui/theme/theme_manager.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <future>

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
    bool triggeredExport = false;

    pal.setCommands({
        PaletteCommand{QStringLiteral("import"), QStringLiteral("数据"),
                       QStringLiteral("导入本地数据"), QStringLiteral("CSV / XLSX"),
                       QStringLiteral("⌘I"), QStringLiteral("import csv"),
                       [&]() { triggeredImport = true; }, IconId::LocalImport},
        PaletteCommand{QStringLiteral("sql"), QStringLiteral("视图"),
                       QStringLiteral("切换到 SQL 工作台"), QString(),
                       QStringLiteral("⌘2"), QStringLiteral("sql workbench"), {},
                       IconId::SqlTerminal},
        PaletteCommand{QStringLiteral("export"), QStringLiteral("数据"),
                       QStringLiteral("导出分析结果"), QString(),
                       QStringLiteral("⌘E"), QStringLiteral("export parquet"),
                       [&]() { triggeredExport = true; }, IconId::Export},
        PaletteCommand{QStringLiteral("rel_orders_2025"), QStringLiteral("数据表"),
                       QStringLiteral("分析数据表：orders_2025"), QStringLiteral("新建分析工作表"),
                       QString(), QStringLiteral("table orders"), {}, IconId::Table},
        PaletteCommand{QStringLiteral("sheet_s1"), QStringLiteral("工作表"),
                       QStringLiteral("切换工作表：2025 订单分析"), QStringLiteral("orders_2025 · 3 步"),
                       QString(), QStringLiteral("sheet analysis"), {}, IconId::Sheet},
        PaletteCommand{QStringLiteral("step_1"), QStringLiteral("步骤"),
                       QStringLiteral("添加步骤：条件筛选"), QString(),
                       QString(), QStringLiteral("step filter"), {}, IconId::Filter},
    });

    // 默认作用域为 "全部"（""），保留全部模糊检索断言
    AURRY_EXPECT_TRUE(pal.activeScopeFilter().isEmpty());
    AURRY_EXPECT_EQ(pal.filteredCount(), 6);

    // 验证 5 个作用域标签过滤（全部 | 操作 | 数据表 | 工作表 | 步骤）
    pal.setScopeFilter(QStringLiteral("操作"));
    AURRY_EXPECT_EQ(pal.activeScopeFilter().toStdString(), std::string("操作"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 3);

    pal.setScopeFilter(QStringLiteral("数据表"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_EQ(pal.filteredCommandIds().first().toStdString(), std::string("rel_orders_2025"));

    pal.setScopeFilter(QStringLiteral("工作表"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_EQ(pal.filteredCommandIds().first().toStdString(), std::string("sheet_s1"));

    pal.setScopeFilter(QStringLiteral("步骤"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_EQ(pal.filteredCommandIds().first().toStdString(), std::string("step_1"));

    pal.setScopeFilter(QStringLiteral("全部"));
    AURRY_EXPECT_TRUE(pal.activeScopeFilter().isEmpty());
    AURRY_EXPECT_EQ(pal.filteredCount(), 6);

    // 验证离屏渲染 2-line 浮层面板非空
    pal.show();
    pumpEventsMs(80);
    AURRY_EXPECT_FALSE(pal.grab().isNull());
    pal.hide();

    pal.setFilterText(QStringLiteral("导出"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_EQ(pal.filteredCommandIds().first().toStdString(), std::string("export"));
    AURRY_EXPECT_TRUE(pal.triggerIndex(0));
    AURRY_EXPECT_TRUE(triggeredExport);
    AURRY_EXPECT_FALSE(triggeredImport);

    pal.setFilterText(QStringLiteral("csv"));
    AURRY_EXPECT_EQ(pal.filteredCount(), 1);
    AURRY_EXPECT_TRUE(pal.triggerIndex(0));
    AURRY_EXPECT_TRUE(triggeredImport);

    // 验证 Lane M5 Tier 4：CommandPalette 继承 AurryDialogSheet，点击中性幕布外侧立即关闭并清理幕布
    AURRY_EXPECT_TRUE(qobject_cast<AurryDialogSheet*>(&pal) != nullptr);
    {
        QWidget host;
        host.resize(1000, 700);
        host.show();
        pumpEventsMs(40);

        CommandPalette hostedPal(&host);
        hostedPal.show();
        pumpEventsMs(60);

        auto* scrim = host.findChild<AurryDimScrim*>();
        AURRY_EXPECT_TRUE(scrim != nullptr);
        if (scrim) {
            AURRY_EXPECT_TRUE(scrim->isVisible());
            QMouseEvent click(QEvent::MouseButtonPress, QPointF(12.0, 12.0),
                              scrim->mapToGlobal(QPointF(12.0, 12.0)), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(scrim, &click);
            pumpEventsMs(60);
        }
        AURRY_EXPECT_FALSE(hostedPal.isVisible());
        AURRY_EXPECT_EQ(hostedPal.result(), static_cast<int>(QDialog::Rejected));
        AURRY_EXPECT_TRUE(host.findChild<AurryDimScrim*>() == nullptr);
    }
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
        a1.clean_numeric = true;
        ColumnAction a2;
        a2.op = ColumnActionKind::Rename;
        a2.column = "region";
        a2.new_name = "area";
        ColumnAction a3;
        a3.op = ColumnActionKind::Cast;
        a3.column = "order_date";
        a3.target_type = "DATE";
        a3.safe_try_cast = true;
        a3.parse_format = "%Y%m%d";
        spec.actions = {a1, a2, a3};

        PipelineStep init{"stp_1", StepKind::ColumnOps, "清洗列", true, spec};
        ColumnOpsStepDialog dlg(ctx, &init);
        PipelineStep out = dlg.buildStep();
        AURRY_EXPECT_TRUE(out.kind == StepKind::ColumnOps);
        const auto& os = std::get<ColumnOpsSpec>(out.spec);
        AURRY_EXPECT_EQ(os.selected_columns.size(), 3u);
        AURRY_EXPECT_EQ(os.actions.size(), 3u);
        AURRY_EXPECT_EQ(os.actions[0].target_type, std::string("DECIMAL(18,2)"));
        AURRY_EXPECT_TRUE(os.actions[0].safe_try_cast);
        AURRY_EXPECT_TRUE(os.actions[0].clean_numeric);
        AURRY_EXPECT_EQ(os.actions[1].new_name, std::string("area"));
        AURRY_EXPECT_EQ(os.actions[2].parse_format, std::string("%Y%m%d"));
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
        // 验证 v5 draftChanged 信号用于 LivePreviewController 防抖触发
        int draftSignals = 0;
        if (auto* ed = dlg.editorWidget()) {
            QObject::connect(ed, &StepEditorWidget::draftChanged, ed, [&]() { ++draftSignals; });
            if (auto* valEdit = ed->findChild<QLineEdit*>()) {
                valEdit->setText(QStringLiteral("999"));
            }
        }
        AURRY_EXPECT_TRUE(draftSignals >= 1);
        // 恢复原 spec 校验往返
        dlg.setSpec(spec);
        // 验证 v4/v5 实时人类可读筛选摘要条
        const QString liveSum = dlg.liveSummaryText();
        AURRY_EXPECT_TRUE(liveSum.contains(QStringLiteral("amount")));
        AURRY_EXPECT_TRUE(liveSum.contains(QStringLiteral("budget")));
        AURRY_EXPECT_TRUE(liveSum.contains(QStringLiteral("order_id")));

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

    // 3. ComputeWindowStepDialog (Expression + CaseWhen + Window + 实时 OVER 预览)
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
        // 单独校验窗口项实时 SQL 预览条（含 SlidingRows 7 期滚动帧）
        ComputeWindowSpec winOnly;
        ComputeItem w2 = w1;
        w2.window_func = WindowFunc::Sum;
        w2.frame = WindowFrameMode::SlidingRows;
        w2.frame_preceding = 6;
        w2.frame_following = 0;
        winOnly.items = {w2};
        ComputeWindowStepDialog winDlg(ctx);
        winDlg.setSpec(winOnly);
        const QString winSql = winDlg.windowPreviewSql();
        AURRY_EXPECT_TRUE(winSql.contains(QStringLiteral("SUM(\"amount\")")));
        AURRY_EXPECT_TRUE(winSql.contains(QStringLiteral("PARTITION BY \"region\"")));
        AURRY_EXPECT_TRUE(winSql.contains(QStringLiteral("ORDER BY \"amount\" DESC")));
        AURRY_EXPECT_TRUE(winSql.contains(QStringLiteral("ROWS BETWEEN 6 PRECEDING AND CURRENT ROW")));
        const PipelineStep winOut = winDlg.buildStep();
        const auto& winSpecOut = std::get<ComputeWindowSpec>(winOut.spec);
        AURRY_EXPECT_EQ(winSpecOut.items.size(), 1u);
        AURRY_EXPECT_TRUE(winSpecOut.items[0].frame == WindowFrameMode::SlidingRows);
        AURRY_EXPECT_EQ(winSpecOut.items[0].frame_preceding, 6);
        AURRY_EXPECT_EQ(winSpecOut.items[0].frame_following, 0);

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
        AURRY_EXPECT_TRUE(as.grouping_mode == GroupingMode::Rollup);
        AURRY_EXPECT_EQ(as.group_by.size(), 2u);
        AURRY_EXPECT_EQ(as.aggregations.size(), 3u);
        AURRY_EXPECT_TRUE(as.having.has_value());

        // v5 D11: CUBE 全维交叉小计 3 态下拉往返校验
        AggregatePivotSpec cubeSpec = spec;
        cubeSpec.rollup = false;
        cubeSpec.grouping_mode = GroupingMode::Cube;
        AggregatePivotStepDialog cubeDlg(ctx);
        cubeDlg.setSpec(cubeSpec);
        const PipelineStep cubeStepOut = cubeDlg.buildStep();
        const auto& cubeOut = std::get<AggregatePivotSpec>(cubeStepOut.spec);
        AURRY_EXPECT_TRUE(cubeOut.grouping_mode == GroupingMode::Cube);
        AURRY_EXPECT_FALSE(cubeOut.rollup);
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
        AURRY_EXPECT_TRUE(pf.contains(QStringLiteral("右匹配率")));
        AURRY_EXPECT_TRUE(pf.contains(QStringLiteral("扇出膨胀警示")));
        auto* gauge = dlg.findChild<JoinPreflightGauge*>();
        AURRY_EXPECT_TRUE(gauge != nullptr);
        if (gauge) {
            AURRY_EXPECT_TRUE(gauge->hasReport());
            AURRY_EXPECT_TRUE(gauge->report().has_fanout_warning);
        }

        const QByteArray shotDirEnv = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
        if (!shotDirEnv.isEmpty()) {
            QDir outDir(QString::fromUtf8(shotDirEnv));
            outDir.mkpath(QStringLiteral("."));
            dlg.show();
            pumpEventsMs(150);
            AURRY_EXPECT_TRUE(
                dlg.grab().save(outDir.filePath(QStringLiteral("v4_step_join_preflight_light.png"))));
            dlg.hide();
        }

        PipelineStep out = dlg.buildStep();
        const auto& js = std::get<JoinSetOpSpec>(out.spec);
        AURRY_EXPECT_TRUE(js.mode == JoinSetMode::Join);
        AURRY_EXPECT_EQ(js.right_source, std::string("dim_region_dup"));
        AURRY_EXPECT_EQ(js.keys.size(), 1u);
        AURRY_EXPECT_TRUE(js.keys[0].null_safe);
        AURRY_EXPECT_TRUE(js.keys[0].op == JoinOp::Eq);

        // 非等值 / 区间关联运算符 (>=, <=) 往返校验与预检优雅跳过
        JoinSetOpSpec nonEquiSpec;
        nonEquiSpec.mode = JoinSetMode::Join;
        nonEquiSpec.right_source = "dim_region";
        nonEquiSpec.join_type = JoinType::Inner;
        nonEquiSpec.keys = {
            JoinKeyPair{"region", "region", false, JoinOp::Gte},
            JoinKeyPair{"region", "tier", false, JoinOp::Neq},
        };
        JoinSetOpStepDialog nonEquiDlg(ctx);
        nonEquiDlg.setSpec(nonEquiSpec);
        nonEquiDlg.triggerPreflightNow();
        pumpEventsMs(120);
        AURRY_EXPECT_TRUE(nonEquiDlg.preflightSummaryText().contains(QStringLiteral("非等值")));
        const PipelineStep neStepOut = nonEquiDlg.buildStep();
        const auto& neOut = std::get<JoinSetOpSpec>(neStepOut.spec);
        AURRY_EXPECT_EQ(neOut.keys.size(), 2u);
        if (neOut.keys.size() == 2u) {
            AURRY_EXPECT_TRUE(neOut.keys[0].op == JoinOp::Gte);
            AURRY_EXPECT_FALSE(neOut.keys[0].null_safe);
            AURRY_EXPECT_TRUE(neOut.keys[1].op == JoinOp::Neq);
        }

        // v5 D11: ASOF LEFT JOIN 往返校验
        JoinSetOpSpec asofSpec;
        asofSpec.mode = JoinSetMode::Join;
        asofSpec.right_source = "dim_region";
        asofSpec.join_type = JoinType::AsofLeft;
        asofSpec.keys = {JoinKeyPair{"region", "region", false, JoinOp::Gte}};
        JoinSetOpStepDialog asofDlg(ctx);
        asofDlg.setSpec(asofSpec);
        const PipelineStep asofStepOut = asofDlg.buildStep();
        const auto& asofOut = std::get<JoinSetOpSpec>(asofStepOut.spec);
        AURRY_EXPECT_TRUE(asofOut.join_type == JoinType::AsofLeft);
        AURRY_EXPECT_EQ(asofOut.keys.size(), 1u);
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
        AURRY_EXPECT_TRUE(qobject_cast<AurryDialogSheet*>(&dlg) != nullptr);
        PipelineStep out = dlg.buildStep();
        const auto& rs = std::get<RawSqlSpec>(out.spec);
        AURRY_EXPECT_TRUE(rs.sql.find("_prev") != std::string::npos);
    }

    // 9. 验证 Lane M2：createStepEditorWidget 工厂支持全部 8 种步骤在 SideDrawer 模式实例化
    {
        const StepKind allKinds[] = {
            StepKind::ColumnOps, StepKind::Filter, StepKind::ComputeWindow,
            StepKind::AggregatePivot, StepKind::JoinSetOp, StepKind::DedupeSample,
            StepKind::SortSlice, StepKind::RawSql,
        };
        for (StepKind k : allKinds) {
            auto ed = createStepEditorWidget(k, nullptr, ctx, EditorLayoutMode::SideDrawer);
            AURRY_EXPECT_TRUE(ed != nullptr);
            if (ed) {
                AURRY_EXPECT_TRUE(ed->stepKind() == k);
                AURRY_EXPECT_TRUE(ed->layoutMode() == EditorLayoutMode::SideDrawer);
                AURRY_EXPECT_FALSE(ed->headerTitle().isEmpty());
                AURRY_EXPECT_TRUE(ed->preferredDrawerWidth() >= 440);
            }
        }
    }
}

void testDrillBarAndHierarchyDialog() {
    auto cols = sampleColumns();
    HierarchyEditorDialog dlg(QStringLiteral("orders_2025"), cols, {});
    AURRY_EXPECT_TRUE(qobject_cast<AurryDialogSheet*>(&dlg) != nullptr);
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
    // v3 静默隐藏规则：无层级/无穿透/无时间旅行时 isContextActive()==false 且 0px 隐藏
    AURRY_EXPECT_FALSE(bar.isContextActive());
    AURRY_EXPECT_TRUE(bar.isHidden());

    bar.setHierarchies(hiers, studio::toQ(hiers[0].id));
    DrillState st;
    st.active = true;
    st.hierarchy_id = hiers[0].id;
    st.current_level = 1;
    st.path_filters = {DrillPathFilter{0, "大区", "华东", false}};
    bar.setDrillState(hiers[0], st);
    AURRY_EXPECT_TRUE(bar.isContextActive());
    AURRY_EXPECT_FALSE(bar.isHidden());
    AURRY_EXPECT_EQ(bar.breadcrumbChipCount(), 3);

    bar.setDrillThroughBanner(true, QStringLiteral("region=华东"));
    AURRY_EXPECT_TRUE(bar.isDrillThroughActive());
    AURRY_EXPECT_TRUE(bar.isContextActive());
    bar.setDrillThroughBanner(false);
    AURRY_EXPECT_FALSE(bar.isDrillThroughActive());

    // 清除层级与时间旅行后恢复 0px 隐藏
    bar.setDrillState(std::nullopt, DrillState{});
    bar.setTimeTravelBanner(false);
    AURRY_EXPECT_FALSE(bar.isContextActive());
    AURRY_EXPECT_TRUE(bar.isHidden());

    bar.setTimeTravelBanner(true, QStringLiteral("第 1 步"));
    AURRY_EXPECT_TRUE(bar.isContextActive());
    bar.setTimeTravelBanner(false);
    AURRY_EXPECT_FALSE(bar.isContextActive());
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

    // v3 三标签右侧检查器切换 (0=步骤, 1=SQL, 2=画像)
    AURRY_EXPECT_EQ(panel.currentInspectorTab(), 0);
    panel.setInspectorTab(1);
    AURRY_EXPECT_EQ(panel.currentInspectorTab(), 1);
    panel.setInspectorTab(2);
    AURRY_EXPECT_EQ(panel.currentInspectorTab(), 2);
    AURRY_EXPECT_TRUE(panel.profileDrawer() != nullptr);
    panel.setInspectorTab(0);
    AURRY_EXPECT_EQ(panel.currentInspectorTab(), 0);

    // v3 内联 PipelineRibbon 芯片与 >5 步自动折叠
    PipelineRibbon ribbon;
    ribbon.setPipeline(pipe, 1);
    AURRY_EXPECT_EQ(ribbon.visibleStepChipCount(), 2);

    PipelineDef longPipe = pipe;
    for (int i = 0; i < 6; ++i) {
        longPipe.steps.push_back(PipelineStep{"stp_extra_" + std::to_string(i),
                                              StepKind::Filter, "筛选", true, FilterSpec{}});
    }
    ribbon.setPipeline(longPipe, 7);
    AURRY_EXPECT_TRUE(ribbon.visibleStepChipCount() <= 3);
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

    // 真实执行参数化 SQL 与 EXPLAIN ANALYZE（默认开启精简折叠模式）
    AURRY_EXPECT_TRUE(wb.isExplainCompactMode());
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

    // 验证 Lane M4 Tier 0：SQL 标签页双击原位编辑重命名（零 QInputDialog）
    wb.resize(1100, 720);
    wb.show();
    pumpEventsMs(80);
    auto* sqlTabBar = wb.findChild<AurryTabBar*>(QStringLiteral("sqlEditorTabBar"));
    AURRY_EXPECT_TRUE(sqlTabBar != nullptr);
    if (sqlTabBar) {
        const QPointF tabCenter = sqlTabBar->tabRect(0).center();
        QMouseEvent dbl(QEvent::MouseButtonDblClick, tabCenter,
                        sqlTabBar->mapToGlobal(tabCenter), Qt::LeftButton, Qt::LeftButton,
                        Qt::NoModifier);
        QApplication::sendEvent(sqlTabBar, &dbl);
        pumpEventsMs(50);

        auto* inlineEdit = sqlTabBar->findChild<QLineEdit*>();
        AURRY_EXPECT_TRUE(inlineEdit != nullptr);
        if (inlineEdit) {
            inlineEdit->setText(QStringLiteral("地区销售汇总"));
            QKeyEvent retEv(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(inlineEdit, &retEv);
            pumpEventsMs(50);
        }
    }

    auto exported = wb.exportTabs();
    AURRY_EXPECT_EQ(exported.size(), 2u);
    AURRY_EXPECT_EQ(exported[0].title, std::string("地区销售汇总"));

    // 验证 Lane M4 零 QMessageBox：空结果导出通过 AurryToastHost 非阻塞轻提示返回
    {
        QWidget toastWin;
        toastWin.resize(900, 600);
        auto* th = new AurryToastHost(&toastWin);
        auto* emptyWb = new SqlWorkbench(engine, compiler, ingest, &toastWin);
        emptyWb->resize(900, 600);
        toastWin.show();
        pumpEventsMs(40);
        emptyWb->exportLastResult();
        pumpEventsMs(40);
        AURRY_EXPECT_EQ(th->activeToastCount(), 1);
    }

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

    // v3 合并对照 / 并排双列 与 仅看差异列 切换
    AURRY_EXPECT_TRUE(diff.isMergedMode());
    diff.setMergedMode(false);
    AURRY_EXPECT_FALSE(diff.isMergedMode());
    diff.setMergedMode(true);
    AURRY_EXPECT_TRUE(diff.isMergedMode());

    AURRY_EXPECT_FALSE(diff.isOnlyChangedColumns());
    diff.setOnlyChangedColumns(true);
    AURRY_EXPECT_TRUE(diff.isOnlyChangedColumns());
    diff.setOnlyChangedColumns(false);
    AURRY_EXPECT_FALSE(diff.isOnlyChangedColumns());

    // 验证 Lane M4 Tier 2：TableDiffView 锚定 AurryPopover 列选择器（无居中模态墙 + 勾选实时生效）
    diff.resize(1200, 760);
    diff.show();
    pumpEventsMs(80);
    auto* compareColsBtn = diff.findChild<QPushButton*>(QStringLiteral("diffCompareColsBtn"));
    AURRY_EXPECT_TRUE(compareColsBtn != nullptr);
    if (compareColsBtn) {
        compareColsBtn->click();
        pumpEventsMs(60);

        QPointer<AurryPopover> cmpPop;
        for (QWidget* tl : QApplication::topLevelWidgets()) {
            if (auto* pop = qobject_cast<AurryPopover*>(tl);
                pop && pop->objectName() == QStringLiteral("diffCompareColumnsPopover") &&
                pop->isVisible()) {
                cmpPop = pop;
                break;
            }
        }
        AURRY_EXPECT_TRUE(cmpPop != nullptr);
        if (cmpPop) {
            const size_t beforeCols = diff.currentSpec().compare_columns.size();
            auto checkboxes = cmpPop->findChildren<QCheckBox*>();
            AURRY_EXPECT_TRUE(!checkboxes.isEmpty());
            if (!checkboxes.isEmpty()) {
                checkboxes.last()->toggle();
                pumpEventsMs(40);
                AURRY_EXPECT_TRUE(diff.currentSpec().compare_columns.size() != beforeCols);
                // 恢复原勾选状态
                checkboxes.last()->toggle();
                pumpEventsMs(40);
                AURRY_EXPECT_EQ(diff.currentSpec().compare_columns.size(), beforeCols);
            }
            cmpPop->dismiss();
            pumpEventsMs(40);
            AURRY_EXPECT_TRUE(!cmpPop || !cmpPop->isVisible());
        }
    }

    // 验证 Lane M4 零 QMessageBox：未执行对比时导出通过 AurryToastHost 非阻塞轻提示返回
    {
        QWidget diffToastWin;
        diffToastWin.resize(900, 600);
        auto* th = new AurryToastHost(&diffToastWin);
        auto* emptyDiff = new TableDiffView(engine, compiler, ingest, &diffToastWin);
        emptyDiff->resize(900, 600);
        diffToastWin.show();
        pumpEventsMs(40);
        emptyDiff->exportDiffResult();
        pumpEventsMs(40);
        AURRY_EXPECT_EQ(th->activeToastCount(), 1);
    }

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
    // 验证 v4 净化路径元数据（不泄露 /tmp / /var/folders 临时目录）与自适应紧凑预览高度（零白洞）
    const QString metaStr = wiz.displayedIdentityMetadata();
    AURRY_EXPECT_TRUE(metaStr.contains(QStringLiteral("CSV")));
    AURRY_EXPECT_TRUE(metaStr.contains(QStringLiteral("3 列")));
    AURRY_EXPECT_TRUE(metaStr.contains(QStringLiteral("2 行预览")));
    AURRY_EXPECT_FALSE(metaStr.contains(QStringLiteral("/tmp")));
    AURRY_EXPECT_FALSE(metaStr.contains(QStringLiteral("/var/folders")));
    wiz.show();
    pumpEventsMs(100);
    AURRY_EXPECT_TRUE(wiz.previewTableHeight() <= 140);
    AURRY_EXPECT_FALSE(wiz.grab().isNull());
    wiz.hide();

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

    // 验证 Cut #4：JSON 文件隐藏整个格式解析条，CSV 显示编码/分隔符
    AURRY_EXPECT_TRUE(wiz.isFormatStripVisible());
    AURRY_EXPECT_TRUE(wiz.isEncodingControlVisible());
    {
        const QString jsonPath = tmpDir.filePath(QStringLiteral("sample_records.json"));
        QFile jf(jsonPath);
        AURRY_EXPECT_TRUE(jf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        jf.write("[{\"code\":\"000123\",\"val\":42}]\n");
        jf.close();
        ImportWizard jsonWiz(ingest, engine);
        jsonWiz.setInitialPath(jsonPath);
        AURRY_EXPECT_FALSE(jsonWiz.isFormatStripVisible());
    }

    // 验证 Add #2：剪贴板粘贴建表（Tab 分隔 + 18 位长编码与前导零保护 + 真实入库）
    {
        ImportWizard clipWiz(ingest, engine);
        clipWiz.openClipboardMode(
            QStringLiteral("card_no\tregion\tamount\n000123456789012345\t华东\t1500.50\n000999888777666555\t华南\t3200.00\n"));
        AURRY_EXPECT_EQ(clipWiz.clipboardPreviewRowCount(), 2);
        clipWiz.setTargetName(QStringLiteral("pasted_lookup"));
        const ImportRequest clipReq = clipWiz.buildRequest();
        AURRY_EXPECT_TRUE(clipReq.format == SourceFormat::ClipboardText);
        AURRY_EXPECT_TRUE(clipReq.mode == ImportMode::ManagedTable);
        AURRY_EXPECT_EQ(clipReq.target_name, std::string("pasted_lookup"));
        AURRY_EXPECT_FALSE(clipReq.inline_text.empty());

        clipWiz.startImport();
        pumpEventsMs(400);
        AURRY_EXPECT_TRUE(clipWiz.lastResult().has_value());
        if (clipWiz.lastResult().has_value()) {
            AURRY_EXPECT_EQ(clipWiz.lastResult()->row_count, 2);
            AURRY_EXPECT_EQ(clipWiz.lastResult()->relation_name, std::string("pasted_lookup"));
        }
    }

    // 验证 Add #1：多表外部 DuckDB 分别导入选项构建与真实批量导入
    {
        const QString multiDbPath = tmpDir.filePath(QStringLiteral("multi_tables.duckdb"));
        {
            auto subEng = create_duckdb_engine();
            AURRY_EXPECT_TRUE(subEng->open_scratch().has_value());
            AURRY_EXPECT_TRUE(
                subEng->execute_ddl("CREATE TABLE alpha AS SELECT 1 AS id, 'A' AS tag;").has_value());
            AURRY_EXPECT_TRUE(
                subEng->execute_ddl("CREATE TABLE beta AS SELECT 2 AS id, 'B' AS tag;").has_value());
            AURRY_EXPECT_TRUE(subEng->save_as(multiDbPath.toStdString()).has_value());
            AURRY_EXPECT_TRUE(subEng->checkpoint().has_value());
        }

        ImportWizard multiWiz(ingest, engine);
        multiWiz.setInitialPath(multiDbPath);
        AURRY_EXPECT_FALSE(multiWiz.isFormatStripVisible());
        multiWiz.setMultiSheetMode(MultiSheetMode::SeparateTables);
        multiWiz.setSelectedSubObjects({QStringLiteral("alpha"), QStringLiteral("beta")});
        multiWiz.setTargetName(QStringLiteral("batch_src"));
        const ImportRequest multiReq = multiWiz.buildRequest();
        AURRY_EXPECT_EQ(multiReq.batch_sub_tables.size(), 2u);
        multiWiz.startImport();
        pumpEventsMs(450);
        AURRY_EXPECT_TRUE(multiWiz.lastResult().has_value());
        if (multiWiz.lastResult().has_value()) {
            AURRY_EXPECT_EQ(multiWiz.lastResult()->created_relations.size(), 2u);
        }
    }

    // 验证 Lane M5 Tier 5：ImportWizard 继承 AurryDialogSheet 且自适应最小宽度 <= 800
    {
        ImportWizard adaptiveWiz(ingest, engine);
        AURRY_EXPECT_TRUE(qobject_cast<AurryDialogSheet*>(&adaptiveWiz) != nullptr);
        AURRY_EXPECT_TRUE(adaptiveWiz.minimumWidth() <= 800);
    }

    QWidget exportHost;
    exportHost.resize(1024, 720);
    exportHost.show();
    auto* exportToastHost = new AurryToastHost(&exportHost);
    AURRY_EXPECT_EQ(exportToastHost->activeToastCount(), 0);

    ExportDialog exp(ingest, QStringLiteral("SELECT * FROM orders_2025 LIMIT 10"),
                     QStringLiteral("report_out"), &exportHost);
    AURRY_EXPECT_TRUE(qobject_cast<AurryDialogSheet*>(&exp) != nullptr);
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
    // 导出完成后向父窗口 AurryToastHost 投递非阻塞成功轻提示（含「打开目录」链接）
    AURRY_EXPECT_EQ(exportToastHost->activeToastCount(), 1);
    bool hasOpenDirLink = false;
    for (auto* btn : exportHost.findChildren<QPushButton*>()) {
        if (btn->text().contains(QStringLiteral("打开目录"))) {
            hasOpenDirLink = true;
            break;
        }
    }
    AURRY_EXPECT_TRUE(hasOpenDirLink);

    exp.setFormatChoice(ExportDialog::FormatChoice::SqlScript);
    AURRY_EXPECT_TRUE(exp.outputPath().endsWith(QStringLiteral(".sql")));
    AURRY_EXPECT_TRUE(exp.buildRequest().format == ExportFormat::SqlScript);
}

void testMainWindowFullIntegrationAndScreenshots(IQueryEngine* engine,
                                                 IPipelineCompiler* compiler,
                                                 IIngestService* ingest) {
    MainWindow win(engine, compiler, ingest);
    win.resize(1440, 900);
    AURRY_EXPECT_TRUE(win.windowTitle().contains("Aurry"));
    AURRY_EXPECT_EQ(win.currentViewMode(), 0);
    AURRY_EXPECT_TRUE(win.thousandSeparatorEnabled());

    // 先在空工作表状态渲染高颜值 Origami O3 Light Welcome 上下文感知画布截图
    const QByteArray shotDirEnv = qgetenv("AURRY_CAPTURE_SCREENSHOT_DIR");
    win.refreshCatalog();
    win.show();
    pumpEventsMs(220);

    // 验证 Welcome 空工作表状态自动收起左侧目录（零重复面板），且上下文快捷表芯片已渲染
    AURRY_EXPECT_FALSE(win.isCatalogVisible());
    auto* welcomeCanvas = win.findChild<QWidget*>(QStringLiteral("welcomeCanvas"));
    AURRY_EXPECT_TRUE(welcomeCanvas != nullptr);
    if (welcomeCanvas) {
        int tableChipButtons = 0;
        for (auto* btn : welcomeCanvas->findChildren<QPushButton*>()) {
            if (btn->property("welcomeTableChip").toBool() && !btn->isHidden()) {
                ++tableChipButtons;
            }
        }
        AURRY_EXPECT_TRUE(tableChipButtons >= 4);
    }

    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));

        pumpEventsMs(200);
        AURRY_EXPECT_TRUE(win.grab().save(outDir.filePath(QStringLiteral("v3_welcome_light.png"))));
    }

    QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                              QStringLiteral("2025 订单分析"));
    AURRY_EXPECT_FALSE(sid.isEmpty());
    AURRY_EXPECT_EQ(win.sheetCount(), 1);
    // 验证创建工作表后左侧目录自动恢复，且 Analysis Focus Mode 默认折叠右侧检查器
    AURRY_EXPECT_TRUE(win.isCatalogVisible());
    AURRY_EXPECT_FALSE(win.isInspectorVisible());

    // 校验 v3 静默隐藏 DrillBar 与默认关闭图表
    auto* mainDrillBar = win.findChild<DrillBar*>();
    AURRY_EXPECT_TRUE(mainDrillBar != nullptr);
    if (mainDrillBar) {
        AURRY_EXPECT_FALSE(mainDrillBar->isContextActive());
        AURRY_EXPECT_TRUE(mainDrillBar->isHidden());
    }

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
    if (mainDrillBar) AURRY_EXPECT_TRUE(mainDrillBar->isContextActive());
    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewSourceOnly);
    AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_1")));
    win.setActiveSheetPreviewStep(PipelinePanel::kPreviewAllSteps);
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));
    if (mainDrillBar) AURRY_EXPECT_FALSE(mainDrillBar->isContextActive());

    // 截图 1: Light Analysis Focus Mode（默认图表关闭，24+ 可见行 + 内联丝带 + 46px 步骤卡）
    pumpEventsMs(450);
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        pumpEventsMs(250);
        AURRY_EXPECT_TRUE(
            win.grab().save(outDir.filePath(QStringLiteral("v3_studio_focus_light.png"))));
    }

    // 展开探索性图表并配置按省份汇总金额的柱状图
    ChartSpec barSpec;
    barSpec.type = ChartType::Bar;
    barSpec.x_column = "province";
    barSpec.y_column = "amount";
    barSpec.title = "各省份订单金额分布";
    win.setActiveSheetChartSpec(barSpec);
    win.setActiveSheetChartVisible(true);
    pumpEventsMs(500);

    // 验证点击列画像自动展开右侧检查器并切换至 Tab 2（画像）
    AURRY_EXPECT_FALSE(win.isInspectorVisible());
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool inWbOrDiff = false;
        for (QWidget* pw = g->parentWidget(); pw; pw = pw->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(pw) || qobject_cast<TableDiffView*>(pw)) {
                inWbOrDiff = true;
                break;
            }
        }
        if (!inWbOrDiff) {
            g->inspectColumnProfile(QStringLiteral("amount"));
            break;
        }
    }
    pumpEventsMs(450);
    AURRY_EXPECT_TRUE(win.isInspectorVisible());
    AURRY_EXPECT_EQ(win.currentInspectorTab(), 2);

    // 截图 2: Origami O3 Light Chart Open + 1440x900 浮层步骤编辑截图
    if (!shotDirEnv.isEmpty()) {
        QDir outDir(QString::fromUtf8(shotDirEnv));
        outDir.mkpath(QStringLiteral("."));

        win.setInspectorVisible(false);
        pumpEventsMs(300);
        AURRY_EXPECT_TRUE(
            win.grab().save(outDir.filePath(QStringLiteral("v3_studio_chart_light.png"))));

        // 1440x900 Light 合成浮层展示：FilterStepDialog（2px 逻辑轨 + 实时筛选摘要）与 JoinSetOpStepDialog（双匹配率仪表）
        win.setInspectorVisible(false);
        win.setActiveSheetChartVisible(false);
        pumpEventsMs(250);

        StepEditorContext dlgCtx;
        dlgCtx.engine = engine;
        dlgCtx.compiler = compiler;
        dlgCtx.inputColumns = sampleColumns();
        dlgCtx.catalogRelations = {
            RelationInfo{"dim_region", RelationKind::Table, 4, 3, ""},
            RelationInfo{"dim_region_dup", RelationKind::Table, 5, 3, ""},
            RelationInfo{"orders_2025", RelationKind::Table, 240, 9, ""},
        };
        dlgCtx.prevStepSql = QStringLiteral("SELECT * FROM \"orders_2025\"");

        auto captureSheetOverMain = [&](QDialog& dlg, const QString& filename) {
            dlg.show();
            pumpEventsMs(180);
            QPixmap basePm = win.grab();
            QPixmap dlgPm = dlg.grab();
            QPainter painter(&basePm);
            painter.fillRect(basePm.rect(), ThemeManager::instance().palette().scrim_overlay);
            const int px = std::max(0, (basePm.width() - dlgPm.width()) / 2);
            const int py = std::max(0, (basePm.height() - dlgPm.height()) / 2);
            painter.drawPixmap(px, py, dlgPm);
            painter.end();
            AURRY_EXPECT_TRUE(basePm.save(outDir.filePath(filename)));
            dlg.hide();
        };

        JoinSetOpSpec jSpec;
        jSpec.mode = JoinSetMode::Join;
        jSpec.right_source = "dim_region_dup";
        jSpec.join_type = JoinType::Left;
        jSpec.keys = {JoinKeyPair{"region", "region", true}};
        jSpec.right_prefix = "维度_";
        PipelineStep jStep{"stp_shot_join", StepKind::JoinSetOp, "关联地区维表", true, jSpec};
        JoinSetOpStepDialog joinShotDlg(dlgCtx, &jStep);
        joinShotDlg.triggerPreflightNow();
        pumpEventsMs(250);
        captureSheetOverMain(joinShotDlg, QStringLiteral("v4_studio_join_sheet_light.png"));

        FilterSpec fShotSpec;
        fShotSpec.root = FilterNode::make_group(LogicOp::And, false);
        fShotSpec.root.children.push_back(
            FilterNode::make_condition("amount", FilterOp::Gte, "2000", "number"));
        FilterNode cmpCol = FilterNode::make_condition("amount", FilterOp::Gt, "budget", "number");
        cmpCol.compare_to_column = true;
        fShotSpec.root.children.push_back(cmpCol);
        FilterNode subOr = FilterNode::make_group(LogicOp::Or, false);
        subOr.children.push_back(FilterNode::make_condition("region", FilterOp::Eq, "华东", "text"));
        subOr.children.push_back(FilterNode::make_condition("region", FilterOp::Eq, "华南", "text"));
        fShotSpec.root.children.push_back(subOr);
        PipelineStep fShotStep{"stp_shot_filter", StepKind::Filter, "高额订单筛选", true, fShotSpec};
        FilterStepDialog filterShotDlg(dlgCtx, &fShotStep);
        captureSheetOverMain(filterShotDlg, QStringLiteral("v4_studio_filter_sheet_light.png"));

        win.setActiveSheetChartVisible(true);
        win.setInspectorTab(0);
        pumpEventsMs(150);
    }

    // 验证可折叠左侧目录与表对比模式自动收起目录、切回自动恢复
    AURRY_EXPECT_TRUE(win.isCatalogVisible());
    win.switchViewMode(1);
    AURRY_EXPECT_EQ(win.currentViewMode(), 1);
    AURRY_EXPECT_TRUE(win.isCatalogVisible());
    win.switchViewMode(2);
    AURRY_EXPECT_EQ(win.currentViewMode(), 2);
    AURRY_EXPECT_FALSE(win.isCatalogVisible()); // 表对比自动折叠目录释放 1440px 全宽！
    win.switchViewMode(0);
    AURRY_EXPECT_EQ(win.currentViewMode(), 0);
    AURRY_EXPECT_TRUE(win.isCatalogVisible());

    // 验证手动折叠目录与检查器 + 3-Tab 检查器切换
    win.setCatalogVisible(false);
    AURRY_EXPECT_FALSE(win.isCatalogVisible());
    win.setCatalogVisible(true);
    AURRY_EXPECT_TRUE(win.isCatalogVisible());

    win.setInspectorVisible(false);
    AURRY_EXPECT_FALSE(win.isInspectorVisible());
    win.setInspectorVisible(true);
    AURRY_EXPECT_TRUE(win.isInspectorVisible());
    win.setInspectorTab(1);
    AURRY_EXPECT_EQ(win.currentInspectorTab(), 1);
    win.setInspectorTab(2);
    AURRY_EXPECT_EQ(win.currentInspectorTab(), 2);
    win.setInspectorTab(0);
    AURRY_EXPECT_EQ(win.currentInspectorTab(), 0);

    // 验证 Add #4 (每工作表 Undo/Redo)、Add #5 (⌘F 全表筛选)、Add #3 (列头动作 find_dups)
    AURRY_EXPECT_TRUE(win.canUndoActiveSheet());
    AURRY_EXPECT_TRUE(win.undoActiveSheet());
    AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_3")));
    AURRY_EXPECT_TRUE(win.canRedoActiveSheet());
    AURRY_EXPECT_TRUE(win.redoActiveSheet());
    AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));

    DataGridView* analysisGrid = nullptr;
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool inWbOrDiff = false;
        for (QWidget* pw = g->parentWidget(); pw; pw = pw->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(pw) || qobject_cast<TableDiffView*>(pw)) {
                inWbOrDiff = true;
                break;
            }
        }
        if (!inWbOrDiff) {
            analysisGrid = g;
            break;
        }
    }
    AURRY_EXPECT_TRUE(analysisGrid != nullptr);
    if (analysisGrid) {
        // 触发全表关键词快速筛选 -> 应追加标准 FilterStep (step_4)
        emit analysisGrid->globalQuickFilterRequested(QStringLiteral("华东"), false);
        pumpEventsMs(200);
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_4")));
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("华东")));

        // 触发列头快速查重动作 -> 应追加 FindDuplicates 步骤 (step_5)
        emit analysisGrid->columnActionRequested(QStringLiteral("region"), QStringLiteral("find_dups"));
        pumpEventsMs(200);
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_5")));
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("_dup_count")));

        // 连续撤销两步恢复至 step_3，确保后续抽屉测试与 .aurrydb 保存校验稳定
        AURRY_EXPECT_TRUE(win.undoActiveSheet());
        AURRY_EXPECT_TRUE(win.undoActiveSheet());
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));
        AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_4")));
    }

    // 验证 Lane M3/M5 Tier 3：非模态右侧步骤编辑抽屉（与实时 DataGridView 并排、无幕布阻断、应用步骤、脏草稿守卫 + 1440x900 实机截图）
    AURRY_EXPECT_TRUE(AurryToastHost::forWidget(&win) != nullptr);
    {
        win.setInspectorVisible(false);
        win.setActiveSheetChartVisible(false);
        pumpEventsMs(180);

        win.openStepEditorDrawer(StepKind::Filter, 0);
        pumpEventsMs(220);
        AURRY_EXPECT_TRUE(win.isStepEditorDrawerOpen());
        AURRY_EXPECT_FALSE(win.isInspectorVisible());
        AURRY_EXPECT_TRUE(win.findChild<AurryDimScrim*>() == nullptr);
        if (analysisGrid) {
            AURRY_EXPECT_TRUE(analysisGrid->isVisible());
            AURRY_EXPECT_TRUE(analysisGrid->width() >= 600);
        }

        if (!shotDirEnv.isEmpty()) {
            QDir outDir(QString::fromUtf8(shotDirEnv));
            outDir.mkpath(QStringLiteral("."));
            AURRY_EXPECT_TRUE(
                win.grab().save(outDir.filePath(QStringLiteral("v4_nonmodal_drawer_light.png"))));
        }

        // 未修改草稿直接关闭，零拦截
        win.closeStepEditorDrawer(false);
        pumpEventsMs(80);
        AURRY_EXPECT_FALSE(win.isStepEditorDrawerOpen());

        // 通过非模态抽屉新增步骤并应用 -> 立即更新流水线并关闭抽屉，再撤销恢复 step_3
        win.openStepEditorDrawer(StepKind::SortSlice);
        pumpEventsMs(120);
        AURRY_EXPECT_TRUE(win.isStepEditorDrawerOpen());
        win.applyStepEditorDrawer();
        pumpEventsMs(220);
        AURRY_EXPECT_FALSE(win.isStepEditorDrawerOpen());
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_4")));
        AURRY_EXPECT_TRUE(win.undoActiveSheet());
        pumpEventsMs(120);
        AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("step_3")));
        AURRY_EXPECT_FALSE(win.activeSheetSql().contains(QStringLiteral("step_4")));

        // 脏草稿守卫：编辑 RawSql 抽屉内容后非强制关闭应弹出锚定 AurryPopover 保护草稿
        win.openStepEditorDrawer(StepKind::RawSql);
        pumpEventsMs(120);
        AURRY_EXPECT_TRUE(win.isStepEditorDrawerOpen());
        if (auto* ed = win.findChild<StepEditorWidget*>()) {
            if (auto* sqlEdit = ed->findChild<QPlainTextEdit*>()) {
                sqlEdit->setPlainText(QStringLiteral("SELECT * FROM _prev LIMIT 5"));
                pumpEventsMs(40);
            }
            if (ed->isDirty()) {
                win.closeStepEditorDrawer(false);
                pumpEventsMs(60);
                AURRY_EXPECT_TRUE(win.isStepEditorDrawerOpen());
                std::vector<QPointer<AurryPopover>> activePops;
                for (QWidget* tl : QApplication::topLevelWidgets()) {
                    if (auto* pop = qobject_cast<AurryPopover*>(tl); pop && pop->isVisible()) {
                        activePops.emplace_back(pop);
                    }
                }
                const bool foundDirtyGuardPopover = !activePops.empty();
                for (auto& pop : activePops) {
                    if (pop) pop->dismiss();
                }
                AURRY_EXPECT_TRUE(foundDirtyGuardPopover);
                pumpEventsMs(40);
            }
        }
        win.closeStepEditorDrawer(true);
        pumpEventsMs(60);
        AURRY_EXPECT_FALSE(win.isStepEditorDrawerOpen());

        // <960px 窄视口自动降级回 AurryDialogSheet 浮层弹窗
        const QSize savedMinSize = win.minimumSize();
        win.setMinimumWidth(860);
        win.resize(900, 700);
        pumpEventsMs(80);
        AURRY_EXPECT_TRUE(win.width() < 960);
        bool fellBackToSheet = false;
        QTimer::singleShot(120, &win, [&]() {
            if (auto* sheet = qobject_cast<AurryDialogSheet*>(QApplication::activeModalWidget())) {
                fellBackToSheet = true;
                sheet->reject();
            } else if (auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                dlg->reject();
            }
        });
        win.openStepEditorDrawer(StepKind::Filter);
        pumpEventsMs(60);
        AURRY_EXPECT_TRUE(fellBackToSheet);
        AURRY_EXPECT_FALSE(win.isStepEditorDrawerOpen());
        win.setMinimumSize(savedMinSize);
        win.resize(1440, 900);
        pumpEventsMs(80);
    }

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

void testHarmonyInvariantsAndShowcase(IQueryEngine* engine,
                                      IPipelineCompiler* compiler,
                                      IIngestService* ingest) {
    const QByteArray showcaseEnv = qgetenv("AURRY_RENDER_SHOWCASE_DIR");
    QDir showcaseDir;
    const bool saveShowcase = !showcaseEnv.isEmpty();
    if (saveShowcase) {
        showcaseDir = QDir(QString::fromUtf8(showcaseEnv));
        AURRY_EXPECT_TRUE(showcaseDir.mkpath(QStringLiteral(".")));
    }

    MainWindow win(engine, compiler, ingest);
    win.resize(1440, 900);
    win.refreshCatalog();
    win.show();
    pumpEventsMs(220);

    // Showcase 01: Welcome Light (1440x900)
    if (saveShowcase) {
        pumpEventsMs(180);
        AURRY_EXPECT_TRUE(
            win.grab().save(showcaseDir.filePath(QStringLiteral("01_welcome_light.png"))));
    }

    auto* topBar = win.findChild<QWidget*>(QStringLiteral("studioTopBar"));
    auto* topLeftZone = win.findChild<QWidget*>(QStringLiteral("topBarLeftZone"));
    auto* topRightZone = win.findChild<QWidget*>(QStringLiteral("topBarRightZone"));
    auto* viewModeSeg = topBar ? topBar->findChild<AurrySegmentedControl*>() : nullptr;
    auto* cmdPaletteBtn = topBar ? topBar->findChild<QPushButton*>(QStringLiteral("cmdPalettePill"))
                                 : nullptr;
    auto* statusBar = win.findChild<QWidget*>(QStringLiteral("studioStatusBar"));
    auto* statusMetrics = win.findChild<QLabel*>(QStringLiteral("statusMetricsLabel"));

    QLabel* brandLogoLbl = nullptr;
    QPushButton* workspacePillBtn = nullptr;
    if (topLeftZone) {
        for (auto* l : topLeftZone->findChildren<QLabel*>()) {
            if (!l->pixmap().isNull()) {
                brandLogoLbl = l;
                break;
            }
        }
        workspacePillBtn = topLeftZone->findChild<QPushButton*>(QStringLiteral("workspacePillBtn"));
    }

    QPushButton* statusCatalogToggleBtn = nullptr;
    if (statusBar) {
        for (auto* b : statusBar->findChildren<QPushButton*>()) {
            if (b->toolTip().contains(QStringLiteral("数据目录"))) {
                statusCatalogToggleBtn = b;
                break;
            }
        }
    }

    AURRY_EXPECT_TRUE(topBar != nullptr);
    AURRY_EXPECT_TRUE(topLeftZone != nullptr);
    AURRY_EXPECT_TRUE(topRightZone != nullptr);
    AURRY_EXPECT_TRUE(brandLogoLbl != nullptr);
    AURRY_EXPECT_TRUE(workspacePillBtn != nullptr);
    AURRY_EXPECT_TRUE(viewModeSeg != nullptr);
    AURRY_EXPECT_TRUE(cmdPaletteBtn != nullptr);
    AURRY_EXPECT_TRUE(statusBar != nullptr);
    AURRY_EXPECT_TRUE(statusMetrics != nullptr);
    AURRY_EXPECT_TRUE(statusCatalogToggleBtn != nullptr);

    // Search-only topBarRightZone: only cmdPalettePill and zero other buttons or separator widgets
    if (topRightZone) {
        const auto rightBtns = topRightZone->findChildren<QPushButton*>();
        AURRY_EXPECT_EQ(rightBtns.size(), 1);
        AURRY_EXPECT_TRUE(rightBtns.size() == 1 && rightBtns.front() == cmdPaletteBtn);
        const auto directChildren = topRightZone->findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
        AURRY_EXPECT_EQ(directChildren.size(), 1);
        AURRY_EXPECT_TRUE(directChildren.size() == 1 && directChildren.front() == cmdPaletteBtn);
    }

    // workspaceMenu contains relocated "导入数据…\t⌘I" action
    if (workspacePillBtn && workspacePillBtn->menu()) {
        bool hasImportAction = false;
        for (QAction* act : workspacePillBtn->menu()->actions()) {
            if (act && act->text().contains(QStringLiteral("导入数据"))) {
                hasImportAction = true;
                break;
            }
        }
        AURRY_EXPECT_TRUE(hasImportAction);
    }

    // BrandMark top-left sovereignty and cmdPaletteBtn at far top-right
    if (brandLogoLbl && cmdPaletteBtn) {
        const int logoX = brandLogoLbl->mapTo(topBar, QPoint(0, 0)).x();
        const int cmdX = cmdPaletteBtn->mapTo(topBar, QPoint(0, 0)).x();
        AURRY_EXPECT_TRUE(logoX <= 20);
        AURRY_EXPECT_TRUE(logoX < cmdX);
    }

    // Status bar catalog toggle opens/closes catalogPanel on Welcome, SQL Workbench, and Table Diff
    if (statusCatalogToggleBtn) {
        AURRY_EXPECT_TRUE(statusCatalogToggleBtn->isCheckable());
        AURRY_EXPECT_EQ(statusCatalogToggleBtn->width(), 20);
        AURRY_EXPECT_EQ(statusCatalogToggleBtn->height(), 20);
        AURRY_EXPECT_FALSE(win.isCatalogVisible());
        AURRY_EXPECT_FALSE(statusCatalogToggleBtn->isChecked());

        statusCatalogToggleBtn->click();
        pumpEventsMs(80);
        AURRY_EXPECT_TRUE(win.isCatalogVisible());
        AURRY_EXPECT_TRUE(statusCatalogToggleBtn->isChecked());

        statusCatalogToggleBtn->click();
        pumpEventsMs(80);
        AURRY_EXPECT_FALSE(win.isCatalogVisible());
        AURRY_EXPECT_FALSE(statusCatalogToggleBtn->isChecked());

        win.switchViewMode(2);
        pumpEventsMs(80);
        AURRY_EXPECT_FALSE(win.isCatalogVisible());
        statusCatalogToggleBtn->click();
        pumpEventsMs(80);
        AURRY_EXPECT_TRUE(win.isCatalogVisible());
        AURRY_EXPECT_TRUE(statusCatalogToggleBtn->isChecked());
        statusCatalogToggleBtn->click();
        pumpEventsMs(80);
        AURRY_EXPECT_FALSE(win.isCatalogVisible());
        win.switchViewMode(0);
        pumpEventsMs(80);
    }

    auto verifyTopBarSymmetryAcrossModes = [&](int w, int h) {
        win.resize(w, h);
        win.switchViewMode(0);
        pumpEventsMs(120);
        const int baseCmdX = cmdPaletteBtn->mapTo(topBar, QPoint(0, 0)).x();
        for (int mode : {0, 1, 2, 0}) {
            win.switchViewMode(mode);
            pumpEventsMs(100);
            const int segCenter = viewModeSeg->geometry().center().x();
            const int barCenter = topBar->width() / 2;
            AURRY_EXPECT_TRUE(std::abs(segCenter - barCenter) <= 2);
            AURRY_EXPECT_EQ(cmdPaletteBtn->mapTo(topBar, QPoint(0, 0)).x(), baseCmdX);
        }
    };

    // 1a. Welcome 态 TopBar 0px 对称与零跳动（1440x900 & 1024x660）
    verifyTopBarSymmetryAcrossModes(1440, 900);
    verifyTopBarSymmetryAcrossModes(1024, 660);

    // 构造长文件名工作区 + 活跃分析表（3 步）+ dirty 态，复测 TopBar 0px 零跳动
    win.resize(1440, 900);
    const QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                                    QStringLiteral("2025 订单分析"));
    AURRY_EXPECT_FALSE(sid.isEmpty());

    PipelineStep s1;
    s1.id = generate_id("stp");
    s1.kind = StepKind::Filter;
    s1.label = "筛选金额 >= 2,000";
    FilterSpec fspec;
    fspec.root.children.push_back(
        FilterNode::make_condition("amount", FilterOp::Gte, "2000", "number"));
    s1.spec = fspec;
    win.appendStepToActiveSheet(s1);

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

    PipelineStep s3;
    s3.id = generate_id("stp");
    s3.kind = StepKind::SortSlice;
    s3.label = "按金额降序排列";
    SortSliceSpec sspec;
    sspec.sort_keys = {SortSpec{"amount", false, false}};
    s3.spec = sspec;
    win.appendStepToActiveSheet(s3);
    pumpEventsMs(320);

    // 1b. 长文件名 + dirty 态 TopBar 0px 对称与零跳动（1440x900 & 1024x660）
    QTemporaryDir longWsDir;
    AURRY_EXPECT_TRUE(longWsDir.isValid());
    const QString longWsFile =
        longWsDir.filePath(QStringLiteral("very_long_annual_enterprise_workspace_2025_q4.aurrydb"));
    AURRY_EXPECT_TRUE(win.saveWorkspaceAs(longWsFile));
    // 触发 dirty 态（先撤销再重做）确保 dirtyDot 激活后仍零偏移
    AURRY_EXPECT_TRUE(win.undoActiveSheet());
    AURRY_EXPECT_TRUE(win.redoActiveSheet());
    pumpEventsMs(180);
    verifyTopBarSymmetryAcrossModes(1440, 900);
    verifyTopBarSymmetryAcrossModes(1024, 660);

    win.resize(1440, 900);
    win.switchViewMode(0);
    win.setCatalogVisible(true);
    win.setInspectorVisible(false);
    win.setActiveSheetChartVisible(false);
    pumpEventsMs(260);

    // 2. Datum H1 = 91px (±1px) 水平基准线锁（跨 6 大头栏）
    auto bottomYInWin = [&](QWidget* w) -> int {
        return w ? w->mapTo(&win, QPoint(0, w->height())).y() : -1;
    };
    auto* catHdr = win.findChild<QWidget*>(QStringLiteral("catalogHeaderBar"));
    auto* ribbon = win.findChild<QWidget*>(QStringLiteral("pipelineRibbon"));
    AURRY_EXPECT_TRUE(catHdr != nullptr && catHdr->isVisible());
    AURRY_EXPECT_TRUE(ribbon != nullptr && ribbon->isVisible());
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(catHdr) - 91) <= 1);
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(ribbon) - 91) <= 1);

    // Relocated catalogHeaderBar import (+) button
    QPushButton* catImportBtn = nullptr;
    if (catHdr) {
        for (auto* b : catHdr->findChildren<QPushButton*>()) {
            if (b->toolTip().contains(QStringLiteral("导入"))) {
                catImportBtn = b;
                break;
            }
        }
    }
    AURRY_EXPECT_TRUE(catImportBtn != nullptr);
    if (catImportBtn) {
        AURRY_EXPECT_EQ(catImportBtn->width(), 24);
        AURRY_EXPECT_EQ(catImportBtn->height(), 24);
    }

    // Relocated PipelineRibbon inspector toggle button syncs with PipelinePanel & setInspectorVisible
    QPushButton* ribbonInspectorBtn = nullptr;
    if (ribbon) {
        for (auto* b : ribbon->findChildren<QPushButton*>()) {
            if (b->toolTip().contains(QStringLiteral("右侧检查器"))) {
                ribbonInspectorBtn = b;
                break;
            }
        }
    }
    AURRY_EXPECT_TRUE(ribbonInspectorBtn != nullptr);
    if (ribbonInspectorBtn) {
        AURRY_EXPECT_TRUE(ribbonInspectorBtn->isCheckable());
        AURRY_EXPECT_FALSE(win.isInspectorVisible());
        AURRY_EXPECT_FALSE(ribbonInspectorBtn->isChecked());

        ribbonInspectorBtn->click();
        pumpEventsMs(120);
        AURRY_EXPECT_TRUE(win.isInspectorVisible());
        AURRY_EXPECT_TRUE(ribbonInspectorBtn->isChecked());

        ribbonInspectorBtn->click();
        pumpEventsMs(100);
        AURRY_EXPECT_FALSE(win.isInspectorVisible());
        AURRY_EXPECT_FALSE(ribbonInspectorBtn->isChecked());
    }

    win.setInspectorVisible(true);
    pumpEventsMs(140);
    if (ribbonInspectorBtn) {
        AURRY_EXPECT_TRUE(ribbonInspectorBtn->isChecked());
    }
    auto* inspHdr = win.findChild<QWidget*>(QStringLiteral("inspectorTabHeader"));
    AURRY_EXPECT_TRUE(inspHdr != nullptr && inspHdr->isVisible());
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(inspHdr) - 91) <= 1);
    win.setInspectorVisible(false);
    pumpEventsMs(80);
    if (ribbonInspectorBtn) {
        AURRY_EXPECT_FALSE(ribbonInspectorBtn->isChecked());
    }

    win.openStepEditorDrawer(StepKind::Filter, 0);
    pumpEventsMs(180);
    auto* drawerHost = win.findChild<QWidget*>(QStringLiteral("stepEditorDrawerHost"));
    auto* drawerHdr = drawerHost ? drawerHost->findChild<AurrySheetHeader*>() : nullptr;
    AURRY_EXPECT_TRUE(drawerHdr != nullptr && drawerHdr->isVisible());
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(drawerHdr) - 91) <= 1);
    win.closeStepEditorDrawer(false);
    pumpEventsMs(80);

    win.switchViewMode(1);
    pumpEventsMs(140);
    auto* sqlToolbar = win.findChild<QWidget*>(QStringLiteral("sqlToolbar"));
    AURRY_EXPECT_TRUE(sqlToolbar != nullptr && sqlToolbar->isVisible());
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(sqlToolbar) - 91) <= 1);

    // 3. 每模式底栏记忆 + 零重复（先在 SQL 与 表对比 执行真实查询并验证模式切换无残留）
    auto* sqlWb = win.findChild<SqlWorkbench*>();
    AURRY_EXPECT_TRUE(sqlWb != nullptr);
    if (sqlWb) {
        sqlWb->setCurrentSql(QStringLiteral(
            "SELECT\n"
            "    region,\n"
            "    category,\n"
            "    COUNT(*) AS order_cnt,\n"
            "    SUM(amount) AS total_amount,\n"
            "    ROUND(AVG(amount), 2) AS avg_amount,\n"
            "    RANK() OVER (PARTITION BY region ORDER BY SUM(amount) DESC) AS region_rank\n"
            "FROM orders_2025\n"
            "WHERE amount >= 2000\n"
            "GROUP BY region, category\n"
            "ORDER BY region, region_rank;"));
        sqlWb->runCurrentStatement();
        pumpEventsMs(260);
        sqlWb->runExplainAnalyze();
        pumpEventsMs(300);
    }
    const QString sqlModeStatus = statusMetrics->text();
    AURRY_EXPECT_FALSE(sqlModeStatus.trimmed().isEmpty());

    // Showcase 08: SQL Workbench + Compact EXPLAIN Waterfall + Single StatusBar
    if (saveShowcase) {
        pumpEventsMs(160);
        AURRY_EXPECT_TRUE(win.grab().save(
            showcaseDir.filePath(QStringLiteral("08_sql_workbench_explain_light.png"))));
    }

    win.switchViewMode(2);
    pumpEventsMs(160);
    auto* diffCmdBar = win.findChild<QWidget*>(QStringLiteral("diffCommandBar"));
    AURRY_EXPECT_TRUE(diffCmdBar != nullptr && diffCmdBar->isVisible());
    AURRY_EXPECT_TRUE(std::abs(bottomYInWin(diffCmdBar) - 91) <= 1);

    auto* diffView = win.findChild<TableDiffView*>();
    AURRY_EXPECT_TRUE(diffView != nullptr);
    if (diffView) {
        diffView->refreshRelations();
        TableDiffSpec dspec;
        dspec.left_relation = "orders_snapshot_a";
        dspec.right_relation = "orders_snapshot_b";
        dspec.key_columns = {"order_no"};
        dspec.compare_columns = {"region", "category", "amount", "qty"};
        diffView->setSpec(dspec);
        diffView->setStatusFilter(QString());
        diffView->runDiff();
        pumpEventsMs(280);
    }
    const QString diffModeStatus = statusMetrics->text();
    AURRY_EXPECT_TRUE(diffModeStatus.contains(QStringLiteral("orders_snapshot_a")));
    AURRY_EXPECT_FALSE(diffModeStatus.contains(QStringLiteral("新增"))); // 不重复 4 项 KPI 计数
    // v5 D7: 验证 TableDiffView 自动启用 34px 紧凑表头模式
    if (diffView) {
        auto* diffHdr = diffView->findChild<ProfileHeaderView*>();
        AURRY_EXPECT_TRUE(diffHdr != nullptr);
        if (diffHdr) {
            AURRY_EXPECT_EQ(diffHdr->height(), 34);
        }
    }

    // Showcase 09: Table Diff Light (40px command bar + 50px ledger KPI + 4px composition bar)
    if (saveShowcase) {
        pumpEventsMs(180);
        AURRY_EXPECT_TRUE(
            win.grab().save(showcaseDir.filePath(QStringLiteral("09_table_diff_light.png"))));
    }

    // 切回模式 0 / 1 / 2 / 0，验证每模式独立记忆、零残留串台
    win.switchViewMode(0);
    pumpEventsMs(160);
    const QString analysisModeStatus = statusMetrics->text();
    AURRY_EXPECT_FALSE(analysisModeStatus.contains(QStringLiteral("orders_snapshot_a")));
    AURRY_EXPECT_FALSE(analysisModeStatus.contains(QStringLiteral("执行计划")));

    win.switchViewMode(1);
    pumpEventsMs(100);
    AURRY_EXPECT_EQ(statusMetrics->text().toStdString(), sqlModeStatus.toStdString());

    win.switchViewMode(2);
    pumpEventsMs(100);
    AURRY_EXPECT_EQ(statusMetrics->text().toStdString(), diffModeStatus.toStdString());

    win.switchViewMode(0);
    pumpEventsMs(120);
    AURRY_EXPECT_EQ(statusMetrics->text().toStdString(), analysisModeStatus.toStdString());

    // 定位分析区 DataGridView
    DataGridView* analysisGrid = nullptr;
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool inWbOrDiff = false;
        for (QWidget* pw = g->parentWidget(); pw; pw = pw->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(pw) || qobject_cast<TableDiffView*>(pw)) {
                inWbOrDiff = true;
                break;
            }
        }
        if (!inWbOrDiff) {
            analysisGrid = g;
            break;
        }
    }
    AURRY_EXPECT_TRUE(analysisGrid != nullptr);

    // 4. P0 排序二次点击稳定翻转（ASC -> DESC）
    if (analysisGrid) {
        ProfileHeaderView* mainHdr = nullptr;
        for (auto* h : analysisGrid->findChildren<ProfileHeaderView*>()) {
            if (h->isVisible() && h->count() >= 6 && h->width() > 300) {
                mainHdr = h;
                break;
            }
        }
        AURRY_EXPECT_TRUE(mainHdr != nullptr);
        if (mainHdr) {
            // 列 4 = category（或查找名为 "budget" 的可见列，避免首列冻结差异）
            int targetCol = -1;
            for (int c = 0; c < mainHdr->count(); ++c) {
                const QString hdrName =
                    mainHdr->model() ? mainHdr->model()->headerData(c, Qt::Horizontal).toString()
                                     : QString();
                if (hdrName.contains(QStringLiteral("region"))) {
                    targetCol = c;
                    break;
                }
            }
            if (targetCol < 0) targetCol = 1;

            auto clickHeaderSort = [&](int col) {
                const int vx = mainHdr->sectionViewportPosition(col) +
                               std::max(10, mainHdr->sectionSize(col) / 2);
                const QPointF pt(static_cast<qreal>(vx), 12.0);
                const QPointF gPt = mainHdr->viewport()->mapToGlobal(pt);
                QMouseEvent press(QEvent::MouseButtonPress, pt, gPt, Qt::LeftButton, Qt::LeftButton,
                                  Qt::NoModifier);
                QMouseEvent release(QEvent::MouseButtonRelease, pt, gPt, Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(mainHdr->viewport(), &press);
                QApplication::sendEvent(mainHdr->viewport(), &release);
                pumpEventsMs(260);
            };

            clickHeaderSort(targetCol);
            AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("\"region\" ASC")));
            clickHeaderSort(targetCol);
            AURRY_EXPECT_TRUE(win.activeSheetSql().contains(QStringLiteral("\"region\" DESC")));
            // 恢复原 3 步状态（单次/两次点击原位更新末尾 SortSlice 步骤，撤销一次即可恢复）
            AURRY_EXPECT_TRUE(win.undoActiveSheet());
            pumpEventsMs(180);
            if (!win.activeSheetSql().contains(QStringLiteral("\"amount\" DESC"))) {
                AURRY_EXPECT_TRUE(win.undoActiveSheet());
                pumpEventsMs(180);
            }
        }
    }

    // 5. Bottom Spatial Trinity 零碰撞（1024x660 目录展开 & 1440x900 480px 步骤抽屉展开）
    auto verifyBottomTrinityNoCollision = [&](int w, int h, bool openDrawer) {
        win.resize(w, h);
        win.setCatalogVisible(true);
        win.setInspectorVisible(false);
        win.setActiveSheetChartVisible(false);
        if (openDrawer) {
            win.openStepEditorDrawer(StepKind::Filter, 0);
        } else {
            win.closeStepEditorDrawer(true);
        }
        pumpEventsMs(220);

        QTableView* mainTv = nullptr;
        if (analysisGrid) {
            for (auto* tv : analysisGrid->findChildren<QTableView*>()) {
                if (tv->isVisible() && tv->model() && tv->model()->rowCount() >= 5 &&
                    tv->model()->columnCount() >= 4 && tv->width() > 300) {
                    mainTv = tv;
                    break;
                }
            }
        }
        AURRY_EXPECT_TRUE(mainTv != nullptr);
        if (mainTv && mainTv->selectionModel()) {
            const QModelIndex tl = mainTv->model()->index(0, 1);
            const QModelIndex br = mainTv->model()->index(4, std::min(5, mainTv->model()->columnCount() - 1));
            mainTv->selectionModel()->select(QItemSelection(tl, br),
                                             QItemSelectionModel::ClearAndSelect);
            pumpEventsMs(120);
        }

        auto* toastHost = AurryToastHost::forWidget(&win);
        AURRY_EXPECT_TRUE(toastHost != nullptr);
        if (toastHost) {
            toastHost->info(QStringLiteral("正在验证底部状态栏与多选读数胶囊零碰撞"));
            pumpEventsMs(120);
        }

        QWidget* hudPill = nullptr;
        for (auto* wCand : win.findChildren<QWidget*>(QStringLiteral("selectionHudPill"))) {
            if (wCand->isVisibleTo(&win) && wCand->width() > 0) {
                hudPill = wCand;
                break;
            }
        }
        QWidget* toastBanner = nullptr;
        for (auto* wCand : win.findChildren<QWidget*>(QStringLiteral("aurryToastBanner"))) {
            if (wCand->isVisibleTo(&win) && wCand->width() > 0) {
                toastBanner = wCand;
                break;
            }
        }
        AURRY_EXPECT_TRUE(hudPill != nullptr);
        AURRY_EXPECT_TRUE(toastBanner != nullptr);
        if (hudPill && toastBanner) {
            const int hudMargin = hudPill->property("hudShadowMargin").isValid()
                                      ? hudPill->property("hudShadowMargin").toInt()
                                      : 16;
            const QPoint hudTl = hudPill->mapTo(&win, QPoint(0, 0));
            const QRect pillCard(hudTl.x() + hudMargin, hudTl.y() + hudMargin,
                                 std::max(1, hudPill->width() - 2 * hudMargin),
                                 std::max(1, hudPill->height() - 2 * hudMargin));

            const QPoint toastTl = toastBanner->mapTo(&win, QPoint(0, 0));
            constexpr int kToastGutter = 16;
            const QRect toastCard(toastTl.x() + kToastGutter, toastTl.y() + kToastGutter,
                                  std::max(1, toastBanner->width() - 2 * kToastGutter),
                                  std::max(1, toastBanner->height() - 2 * kToastGutter));

            AURRY_EXPECT_FALSE(toastCard.intersects(pillCard));
            AURRY_EXPECT_TRUE(toastCard.bottom() + 1 <= statusBar->geometry().top() - 12);
        }

        // 清理临时吐司与选区，避免污染后续截图
        if (toastBanner) {
            if (auto* closeBtn =
                    toastBanner->findChild<QPushButton*>(QStringLiteral("aurryToastCloseBtn"))) {
                closeBtn->click();
            }
        }
        if (mainTv && mainTv->selectionModel()) {
            mainTv->selectionModel()->clearSelection();
        }
        win.closeStepEditorDrawer(true);
        pumpEventsMs(80);
    };

    verifyBottomTrinityNoCollision(1024, 660, false);
    verifyBottomTrinityNoCollision(1440, 900, true);

    // =========================================================================
    // 6. 全套剩余 Showcase 1440x900 v4 终审截图（03..07, 10, 11）
    // =========================================================================
    if (saveShowcase) {
        win.resize(1440, 900);
        win.switchViewMode(0);
        win.setCatalogVisible(true);
        win.setInspectorVisible(false);
        win.setActiveSheetChartVisible(false);

        // 03: Analysis Focus Light
        pumpEventsMs(260);
        AURRY_EXPECT_TRUE(win.grab().save(
            showcaseDir.filePath(QStringLiteral("03_analysis_focus_light.png"))));

        // 05: Analysis Chart Light
        ChartSpec barSpec;
        barSpec.type = ChartType::Bar;
        barSpec.x_column = "province";
        barSpec.y_column = "amount";
        barSpec.title = "各省份订单金额分布";
        win.setActiveSheetChartSpec(barSpec);
        win.setActiveSheetChartVisible(true);
        pumpEventsMs(380);
        AURRY_EXPECT_TRUE(win.grab().save(
            showcaseDir.filePath(QStringLiteral("05_analysis_chart_light.png"))));

        // 06: Non-Modal Step Drawer Light (1440px 自动收起左目录释放宽幅实时网格 + 无彩条抽屉 + 实时预览读数)
        win.setActiveSheetChartVisible(false);
        win.setInspectorVisible(false);
        win.openStepEditorDrawer(StepKind::Filter, 0);
        pumpEventsMs(320);
        AURRY_EXPECT_TRUE(win.grab().save(
            showcaseDir.filePath(QStringLiteral("06_nonmodal_drawer_light.png"))));
        win.closeStepEditorDrawer(false);
        pumpEventsMs(100);

        // 07: Analysis Inspector Tab 2 Profile Light (62px header aligned with Datum H3)
        if (analysisGrid) {
            analysisGrid->inspectColumnProfile(QStringLiteral("amount"));
        }
        pumpEventsMs(380);
        AURRY_EXPECT_TRUE(win.isInspectorVisible());
        AURRY_EXPECT_EQ(win.currentInspectorTab(), 2);
        AURRY_EXPECT_TRUE(win.grab().save(
            showcaseDir.filePath(QStringLiteral("07_analysis_inspector_profile_light.png"))));
        win.setInspectorVisible(false);
        pumpEventsMs(100);

        // 10: CommandPalette Light over full 1440x900 MainWindow with real AurryDimScrim
        win.setActiveSheetChartVisible(true);
        pumpEventsMs(260);
        bool capturedPalShot = false;
        QTimer::singleShot(220, &win, [&]() {
            if (auto* pal = qobject_cast<CommandPalette*>(QApplication::activeModalWidget())) {
                QPixmap basePm = win.grab();
                QPixmap palPm = pal->grab();
                QPainter painter(&basePm);
                const int px = std::max(0, (basePm.width() - palPm.width()) / 2);
                const int py = std::max(56, static_cast<int>(std::lround(basePm.height() * 0.14)));
                painter.drawPixmap(px, py, palPm);
                painter.end();
                capturedPalShot = basePm.save(
                    showcaseDir.filePath(QStringLiteral("10_command_palette_light.png")));
                pal->reject();
            }
        });
        win.openCommandPalette();
        AURRY_EXPECT_TRUE(capturedPalShot);

        // 11: ImportWizard Light over full 1440x900 MainWindow (8 unclipped cols + real AurryDimScrim)
        pumpEventsMs(220);
        QTemporaryDir impShotTmp;
        AURRY_EXPECT_TRUE(impShotTmp.isValid());
        const QString impDemoCsv =
            impShotTmp.filePath(QStringLiteral("customer_transactions_2025.csv"));
        {
            QFile f(impDemoCsv);
            AURRY_EXPECT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("\xEF\xBB\xBF");
            f.write("交易流水号,证件编号,机构代码,大区,城市,品类,交易日期,金额\n");
            f.write("6222020200123456789,11010119900101123X,000123,华东,上海,电子设备,2025-03-01,18500.50\n");
            f.write("6222020200987654321,310101198812120019,000456,华南,深圳,软件服务,2025-03-02,24300.00\n");
            f.write("6222020200555666777,440101199205064568,001088,华北,北京,工业配件,2025-03-03,9620.75\n");
            f.write("6222020200111222333,51010119950819002X,000007,西南,成都,办公用品,2025-03-04,5480.20\n");
            f.write("6222020200444333222,330101199103240081,000219,华东,杭州,电子设备,2025-03-05,31200.00\n");
            f.write("6222020200777888999,320101199411112233,000602,华东,南京,软件服务,2025-03-06,12980.40\n");
            f.close();
        }
        bool capturedImpShot = false;
        QTimer::singleShot(260, &win, [&]() {
            if (auto* wiz = qobject_cast<ImportWizard*>(QApplication::activeModalWidget())) {
                QPixmap basePm = win.grab();
                QPixmap wizPm = wiz->grab();
                QPainter painter(&basePm);
                const int px = std::max(0, (basePm.width() - wizPm.width()) / 2);
                const int py = std::max(0, (basePm.height() - wizPm.height()) / 2);
                painter.drawPixmap(px, py, wizPm);
                painter.end();
                capturedImpShot = basePm.save(
                    showcaseDir.filePath(QStringLiteral("11_import_wizard_light.png")));
                wiz->reject();
            }
        });
        win.openImportWizard(impDemoCsv);
        AURRY_EXPECT_TRUE(capturedImpShot);
    }
}

void testDrillThroughStudioWiring(IQueryEngine* engine,
                                  IPipelineCompiler* compiler,
                                  IIngestService* ingest) {
    auto findAnalysisGrid = [](MainWindow& win) -> DataGridView* {
        for (auto* g : win.findChildren<DataGridView*>()) {
            bool inWbOrDiff = false;
            for (QWidget* p = g->parentWidget(); p != nullptr; p = p->parentWidget()) {
                if (qobject_cast<SqlWorkbench*>(p) || qobject_cast<TableDiffView*>(p)) {
                    inWbOrDiff = true;
                    break;
                }
            }
            if (!inWbOrDiff) return g;
        }
        return nullptr;
    };

    // 1. GroupingSets（空 group_by）+ 类型化列提示（VirtualTableModel::columns()）
    {
        MainWindow win(engine, compiler, ingest);
        win.resize(1280, 800);
        win.show();
        pumpEventsMs(150);

        const QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                                        QStringLiteral("GS穿透验证"));
        AURRY_EXPECT_FALSE(sid.isEmpty());
        pumpEventsMs(180);

        AggregatePivotSpec gs;
        gs.mode = AggregateMode::GroupBy;
        gs.group_by = {};
        gs.grouping_mode = GroupingMode::GroupingSets;
        gs.grouping_sets = {{"region", "qty"}, {"region"}, {}};
        gs.aggregations = {{AggFunc::Sum, "amount", "sum_amt"}};
        win.appendStepToActiveSheet(
            PipelineStep{"gs_ui", StepKind::AggregatePivot, "分组集汇总", true, gs});
        pumpEventsMs(300);

        auto* grid = findAnalysisGrid(win);
        auto* drillBar = win.findChild<DrillBar*>();
        AURRY_EXPECT_TRUE(grid != nullptr);
        AURRY_EXPECT_TRUE(drillBar != nullptr);
        if (grid && drillBar) {
            // 小计行：_rollup_level = 1（qty 上卷，region 保留）且使用类型化字符串等值
            std::vector<std::pair<std::string, CellValue>> subRow = {
                {"region", CellValue::from_text("华东")},
                {"qty", CellValue::null_val()},
                {"_rollup_level", CellValue::from_text("1")},
            };
            emit grid->drillThroughRequested(0, 0, subRow);
            pumpEventsMs(250);
            AURRY_EXPECT_TRUE(drillBar->isDrillThroughActive());
            const QString sqlSub = win.activeSheetSql();
            AURRY_EXPECT_FALSE(sqlSub.contains(QStringLiteral("_pre_agg")));
            AURRY_EXPECT_TRUE(sqlSub.contains(QStringLiteral("(\"region\" = '华东')")));
            AURRY_EXPECT_FALSE(sqlSub.contains(QStringLiteral("CAST(\"region\" AS VARCHAR)")));
            AURRY_EXPECT_FALSE(sqlSub.contains(QStringLiteral("\"qty\" IS NULL")));
            auto execSub = engine->execute_sync(sqlSub.toStdString());
            AURRY_EXPECT_TRUE(execSub.has_value());
            AURRY_EXPECT_EQ(execSub->rows.size(), size_t{60}); // 240 rows / 4 regions

            emit drillBar->exitDrillThroughRequested();
            pumpEventsMs(200);
            AURRY_EXPECT_FALSE(drillBar->isDrillThroughActive());

            // 明细行：_rollup_level = 0（region + 整数 qty 均使用类型化过滤）
            std::vector<std::pair<std::string, CellValue>> detRow = {
                {"region", CellValue::from_text("华东")},
                {"qty", CellValue::from_text("5")},
                {"_rollup_level", CellValue::from_text("0")},
            };
            emit grid->drillThroughRequested(0, 0, detRow);
            pumpEventsMs(250);
            const QString sqlDet = win.activeSheetSql();
            AURRY_EXPECT_TRUE(sqlDet.contains(QStringLiteral("(\"region\" = '华东')")));
            AURRY_EXPECT_TRUE(sqlDet.contains(QStringLiteral("(\"qty\" = 5)")));
            AURRY_EXPECT_FALSE(sqlDet.contains(QStringLiteral("CAST(\"qty\" AS VARCHAR)")));
            auto execDet = engine->execute_sync(sqlDet.toStdString());
            AURRY_EXPECT_TRUE(execDet.has_value());
            AURRY_EXPECT_TRUE(!execDet->rows.empty());
        }
    }

    // 2. Pivot 穿透：点击透视值列同时附加 row_keys + pivot_filter；点击 row_keys 列跳过 pivot_filter
    {
        MainWindow win(engine, compiler, ingest);
        win.resize(1280, 800);
        win.show();
        pumpEventsMs(150);

        const QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                                        QStringLiteral("Pivot穿透验证"));
        AURRY_EXPECT_FALSE(sid.isEmpty());
        pumpEventsMs(180);

        AggregatePivotSpec pv;
        pv.mode = AggregateMode::Pivot;
        pv.pivot.row_keys = {"region"};
        pv.pivot.pivot_column = "category";
        pv.pivot.value_column = "amount";
        pv.pivot.agg_func = AggFunc::Sum;
        win.appendStepToActiveSheet(
            PipelineStep{"pv_ui", StepKind::AggregatePivot, "地区品类透视", true, pv});
        pumpEventsMs(350);

        auto* grid = findAnalysisGrid(win);
        auto* drillBar = win.findChild<DrillBar*>();
        AURRY_EXPECT_TRUE(grid != nullptr);
        AURRY_EXPECT_TRUE(drillBar != nullptr);
        if (grid && drillBar) {
            const auto& cols = grid->columns();
            int rowKeyColIdx = -1;
            int pivotValColIdx = -1;
            std::string pivotValName;
            for (size_t i = 0; i < cols.size(); ++i) {
                if (cols[i].name == "region") {
                    rowKeyColIdx = static_cast<int>(i);
                } else if (pivotValColIdx < 0) {
                    pivotValColIdx = static_cast<int>(i);
                    pivotValName = cols[i].name;
                }
            }
            AURRY_EXPECT_TRUE(rowKeyColIdx >= 0);
            AURRY_EXPECT_TRUE(pivotValColIdx >= 0);

            std::vector<std::pair<std::string, CellValue>> pvRow = {
                {"region", CellValue::from_text("华东")},
                {pivotValName, CellValue::from_text("1000")},
            };

            // 点击透视值列 -> 同时过滤 region 与 category
            emit grid->drillThroughRequested(0, pivotValColIdx, pvRow);
            pumpEventsMs(250);
            AURRY_EXPECT_TRUE(drillBar->isDrillThroughActive());
            const QString sqlCell = win.activeSheetSql();
            AURRY_EXPECT_TRUE(sqlCell.contains(QStringLiteral("(\"region\" = '华东')")));
            AURRY_EXPECT_TRUE(sqlCell.contains(QStringLiteral("\"category\"")));
            AURRY_EXPECT_TRUE(sqlCell.contains(QString::fromStdString(pivotValName)));
            auto execCell = engine->execute_sync(sqlCell.toStdString());
            AURRY_EXPECT_TRUE(execCell.has_value());

            emit drillBar->exitDrillThroughRequested();
            pumpEventsMs(200);

            // 点击 row_keys 列 -> 跳过 pivot_filter，仅按 region 过滤
            emit grid->drillThroughRequested(0, rowKeyColIdx, pvRow);
            pumpEventsMs(250);
            const QString sqlRowKey = win.activeSheetSql();
            AURRY_EXPECT_TRUE(sqlRowKey.contains(QStringLiteral("(\"region\" = '华东')")));
            AURRY_EXPECT_FALSE(sqlRowKey.contains(QStringLiteral("\"category\"")));
            auto execRowKey = engine->execute_sync(sqlRowKey.toStdString());
            AURRY_EXPECT_TRUE(execRowKey.has_value());
            AURRY_EXPECT_EQ(execRowKey->rows.size(), size_t{60});
        }
    }

    // 3. DatePart 叶节点穿透（含脏日期字符串）：完整祖先路径 + 叶节点，使用 TRY_CAST 安全过滤
    {
        QTemporaryDir wsTmp;
        AURRY_EXPECT_TRUE(wsTmp.isValid());
        const QString wsPath = wsTmp.filePath(QStringLiteral("datepart_leaf_test.aurrydb"));

        auto wsEngine = create_duckdb_engine();
        AURRY_EXPECT_TRUE(wsEngine->open_scratch().has_value());
        AURRY_EXPECT_TRUE(wsEngine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE dirty_dates_ui AS
            SELECT * FROM (VALUES
                (1, '2025-02-14', 100),
                (2, '2025-02-14', 250),
                (3, '2025-02-20', 300),
                (4, '2024-02-14', 400),
                (5, 'bad-date',   500)
            ) AS t(id, order_date, amount);
        )SQL").has_value());

        WorkspaceState ws;
        DimensionHierarchy dh;
        dh.id = "hd_ui_leaf";
        dh.name = "订单日期层级";
        dh.source_relation = "dirty_dates_ui";
        dh.kind = HierarchyKind::DatePart;
        dh.date_column = "order_date";
        dh.levels = {
            HierarchyLevel{"年", "", "year"},
            HierarchyLevel{"月", "", "month"},
            HierarchyLevel{"日", "", "day"},
        };
        ws.hierarchies.push_back(dh);

        SheetDef sheet;
        sheet.id = "sh_date";
        sheet.name = "脏日期分析";
        sheet.pipeline.source_relation = "dirty_dates_ui";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"order_date"};
        agg.aggregations = {{AggFunc::Sum, "amount", "sum_amt"}};
        sheet.pipeline.steps.push_back(
            PipelineStep{"agg_d", StepKind::AggregatePivot, "日期汇总", true, agg});
        ws.sheets.push_back(sheet);
        ws.active_sheet_id = sheet.id;
        AURRY_EXPECT_TRUE(wsEngine->save_workspace_state(ws).has_value());
        AURRY_EXPECT_TRUE(wsEngine->save_as(wsPath.toStdString()).has_value());
        wsEngine.reset();

        auto uiEngine = create_duckdb_engine();
        auto uiIngest = create_ingest_service(uiEngine.get());
        MainWindow win(uiEngine.get(), compiler, uiIngest.get());
        win.resize(1280, 800);
        win.show();
        AURRY_EXPECT_TRUE(win.openWorkspaceFile(wsPath));
        pumpEventsMs(250);

        auto* grid = findAnalysisGrid(win);
        auto* drillBar = win.findChild<DrillBar*>();
        AURRY_EXPECT_TRUE(grid != nullptr);
        AURRY_EXPECT_TRUE(drillBar != nullptr);
        if (grid && drillBar) {
            emit drillBar->hierarchySelected(QStringLiteral("hd_ui_leaf"));
            pumpEventsMs(200);
            emit grid->hierarchyDrillDownRequested(QStringLiteral("2025"), false);
            pumpEventsMs(200);
            emit grid->hierarchyDrillDownRequested(QStringLiteral("2025-02"), false);
            pumpEventsMs(200);
            // 点击叶节点 2025-02-14 -> 触发 DatePart 叶节点穿透明细
            emit grid->hierarchyDrillDownRequested(QStringLiteral("2025-02-14"), false);
            pumpEventsMs(250);

            AURRY_EXPECT_TRUE(drillBar->isDrillThroughActive());
            const QString leafSql = win.activeSheetSql();
            AURRY_EXPECT_TRUE(leafSql.contains(
                QStringLiteral("STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y') = '2025'")));
            AURRY_EXPECT_TRUE(leafSql.contains(
                QStringLiteral("STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y-%m') = '2025-02'")));
            AURRY_EXPECT_TRUE(leafSql.contains(
                QStringLiteral("STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y-%m-%d') = '2025-02-14'")));

            auto execLeaf = uiEngine->execute_sync(leafSql.toStdString());
            AURRY_EXPECT_TRUE(execLeaf.has_value());
            AURRY_EXPECT_EQ(execLeaf->rows.size(), size_t{2});
        }
    }
}

void testSheetCancelCancelsAllScopes(IQueryEngine* engine,
                                     IPipelineCompiler* compiler,
                                     IIngestService* ingest) {
    MainWindow win(engine, compiler, ingest);
    win.resize(1280, 800);
    win.show();
    pumpEventsMs(150);

    const QString sid = win.createSheetFromRelation(QStringLiteral("orders_2025"),
                                                    QStringLiteral("Sheet取消全前缀验证"));
    AURRY_EXPECT_FALSE(sid.isEmpty());
    pumpEventsMs(200);

    DataGridView* grid = nullptr;
    for (auto* g : win.findChildren<DataGridView*>()) {
        bool inWbOrDiff = false;
        for (QWidget* p = g->parentWidget(); p != nullptr; p = p->parentWidget()) {
            if (qobject_cast<SqlWorkbench*>(p) || qobject_cast<TableDiffView*>(p)) {
                inWbOrDiff = true;
                break;
            }
        }
        if (!inWbOrDiff) {
            grid = g;
            break;
        }
    }
    auto* chart = win.findChild<ExploratoryChartWidget*>();
    QPushButton* cancelBtn = nullptr;
    for (auto* btn : win.findChildren<QPushButton*>()) {
        if (btn->text() == QStringLiteral("停止 (Esc)")) {
            cancelBtn = btn;
            break;
        }
    }

    AURRY_EXPECT_TRUE(grid != nullptr);
    AURRY_EXPECT_TRUE(chart != nullptr);
    AURRY_EXPECT_TRUE(cancelBtn != nullptr);
    if (!grid || !chart || !cancelBtn) return;

    win.switchViewMode(0);
    pumpEventsMs(50);

    const std::string heavySql =
        "SELECT SUM(length(sha256(CAST(a.i * 100000 + b.j AS VARCHAR)))) "
        "FROM range(30000) a(i) CROSS JOIN range(1000) b(j)";

    const std::string gridGroup =
        "grid_" + std::to_string(reinterpret_cast<uintptr_t>(grid)) + ":brief";
    const std::string chartGroup =
        "chart_" + std::to_string(reinterpret_cast<uintptr_t>(chart)) + ":fetch";
    const std::string previewGroup = "main_live_preview:memo";
    const std::string joinGroup = "join_preflight:step_test";

    auto pGrid = std::make_shared<std::promise<Result<QueryResultTable>>>();
    auto pChart = std::make_shared<std::promise<Result<QueryResultTable>>>();
    auto pPreview = std::make_shared<std::promise<Result<QueryResultTable>>>();
    auto pJoin = std::make_shared<std::promise<Result<QueryResultTable>>>();
    auto fGrid = pGrid->get_future();
    auto fChart = pChart->get_future();
    auto fPreview = pPreview->get_future();
    auto fJoin = pJoin->get_future();

    (void)engine->submit_query(
        QueryLane::Profile, gridGroup, heavySql, 10,
        [pGrid](Result<QueryResultTable> r) { pGrid->set_value(std::move(r)); });
    (void)engine->submit_query(
        QueryLane::Grid, chartGroup, heavySql, 10,
        [pChart](Result<QueryResultTable> r) { pChart->set_value(std::move(r)); });
    (void)engine->submit_query(
        QueryLane::Grid, previewGroup, heavySql, 10,
        [pPreview](Result<QueryResultTable> r) { pPreview->set_value(std::move(r)); });
    (void)engine->submit_query(
        QueryLane::Profile, joinGroup, heavySql, 10,
        [pJoin](Result<QueryResultTable> r) { pJoin->set_value(std::move(r)); });

    QThread::msleep(40);
    cancelBtn->click();
    pumpEventsMs(50);

    auto verifyCancelled = [](std::future<Result<QueryResultTable>>& fut) {
        const auto st = fut.wait_for(std::chrono::milliseconds(1500));
        AURRY_EXPECT_TRUE(st == std::future_status::ready);
        if (st == std::future_status::ready) {
            auto res = fut.get();
            AURRY_EXPECT_FALSE(res.has_value());
            if (!res.has_value()) {
                AURRY_EXPECT_TRUE(res.error().code == ErrorCode::Cancelled);
            }
        }
    };

    verifyCancelled(fGrid);
    verifyCancelled(fChart);
    verifyCancelled(fPreview);
    verifyCancelled(fJoin);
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
    testHarmonyInvariantsAndShowcase(engine.get(), compiler.get(), ingest.get());
    testDrillThroughStudioWiring(engine.get(), compiler.get(), ingest.get());
    testSheetCancelCancelsAllScopes(engine.get(), compiler.get(), ingest.get());

    return aurry_test_summary("test_ui_studio");
}
