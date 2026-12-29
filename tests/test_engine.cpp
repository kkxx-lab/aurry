#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "tests/test_harness.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace aurry;

bool approx_eq(double a, double b, double eps = 1e-4) {
    return std::abs(a - b) <= eps;
}

std::string make_temp_test_dir() {
    auto p = fs::temp_directory_path() / ("aurry_engine_test_" + generate_id("t"));
    fs::create_directories(p);
    return p.string();
}

// ============================================================================
// 1. 离线配置与临时溢出目录验证
// ============================================================================
void test_offline_config_and_settings() {
    EngineConfig cfg;
    cfg.memory_limit = "2GB";
    cfg.threads = 4;
    auto engine = create_duckdb_engine(cfg);
    AURRY_EXPECT_TRUE(engine != nullptr);
    AURRY_EXPECT_TRUE(engine->workspace_info().is_scratch);
    AURRY_EXPECT_FALSE(engine->temp_directory().empty());
    AURRY_EXPECT_TRUE(fs::exists(engine->temp_directory()));

    auto r = engine->execute_sync(
        "SELECT name, value FROM duckdb_settings() "
        "WHERE name IN ('autoinstall_known_extensions', 'autoload_known_extensions', "
        "'enable_progress_bar', 'preserve_insertion_order', 'temp_directory') "
        "ORDER BY name;");
    AURRY_EXPECT_TRUE(r.has_value());
    if (!r.has_value()) return;

    bool saw_autoinstall = false;
    bool saw_autoload = false;
    bool saw_progress = false;
    bool saw_preserve = false;
    bool saw_tempdir = false;
    for (const auto& row : r->rows) {
        const auto& k = row[0].text;
        const auto& v = row[1].text;
        if (k == "autoinstall_known_extensions") {
            saw_autoinstall = true;
            AURRY_EXPECT_EQ(v, std::string("false"));
        } else if (k == "autoload_known_extensions") {
            saw_autoload = true;
            AURRY_EXPECT_EQ(v, std::string("false"));
        } else if (k == "enable_progress_bar") {
            saw_progress = true;
            AURRY_EXPECT_EQ(v, std::string("false"));
        } else if (k == "preserve_insertion_order") {
            saw_preserve = true;
            AURRY_EXPECT_EQ(v, std::string("true"));
        } else if (k == "temp_directory") {
            saw_tempdir = true;
            AURRY_EXPECT_EQ(v, engine->temp_directory());
        }
    }
    AURRY_EXPECT_TRUE(saw_autoinstall);
    AURRY_EXPECT_TRUE(saw_autoload);
    AURRY_EXPECT_TRUE(saw_progress);
    AURRY_EXPECT_TRUE(saw_preserve);
    AURRY_EXPECT_TRUE(saw_tempdir);
}

// ============================================================================
// 2. 精确类型保真（18位编号、HUGEINT、UHUGEINT、DECIMAL(38,6)、日期时间、前导零）
// ============================================================================
void test_exact_precision_and_schema_heuristics() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    auto ddl = engine->execute_ddl(
        "CREATE TABLE precision_t ("
        "  order_id BIGINT,"
        "  account_code VARCHAR,"
        "  u64_val UBIGINT,"
        "  huge_pos HUGEINT,"
        "  huge_neg HUGEINT,"
        "  uhuge_val UHUGEINT,"
        "  exact_dec DECIMAL(38,6),"
        "  neg_dec DECIMAL(38,6),"
        "  dt DATE,"
        "  ts TIMESTAMP,"
        "  flag BOOLEAN,"
        "  amount DOUBLE,"
        "  empty_str VARCHAR"
        ");"
        "INSERT INTO precision_t VALUES ("
        "  123456789012345678,"
        "  '000123456789012345',"
        "  18446744073709551615::UBIGINT,"
        "  170141183460469231731687303715884105727::HUGEINT,"
        "  (-170141183460469231731687303715884105727)::HUGEINT,"
        "  340282366920938463463374607431768211455::UHUGEINT,"
        "  CAST('123456789012345678901234567890.123456' AS DECIMAL(38,6)),"
        "  CAST('-999999999999999999.000001' AS DECIMAL(38,6)),"
        "  DATE '2025-03-14',"
        "  TIMESTAMP '2025-03-14 09:30:45.123456',"
        "  TRUE,"
        "  42.5,"
        "  ''"
        "), ("
        "  9007199254740993,"
        "  NULL,"
        "  0::UBIGINT,"
        "  0::HUGEINT,"
        "  NULL,"
        "  0::UHUGEINT,"
        "  CAST('0.000000' AS DECIMAL(38,6)),"
        "  NULL,"
        "  NULL,"
        "  NULL,"
        "  FALSE,"
        "  NULL,"
        "  NULL"
        ");");
    AURRY_EXPECT_TRUE(ddl.has_value());

    // describe_sql 类型分类与 is_code_like 启发式验证
    auto desc = engine->describe_sql("SELECT * FROM precision_t; -- trailing comment");
    AURRY_EXPECT_TRUE(desc.has_value());
    if (!desc.has_value()) return;
    AURRY_EXPECT_EQ(desc->size(), static_cast<size_t>(13));
    AURRY_EXPECT_TRUE((*desc)[0].category == LogicalCategory::Integer);
    AURRY_EXPECT_TRUE((*desc)[0].is_code_like);  // order_id
    AURRY_EXPECT_TRUE((*desc)[1].category == LogicalCategory::Text);
    AURRY_EXPECT_TRUE((*desc)[1].is_code_like);  // account_code
    AURRY_EXPECT_TRUE((*desc)[6].category == LogicalCategory::Decimal);
    AURRY_EXPECT_FALSE((*desc)[6].is_code_like); // exact_dec
    AURRY_EXPECT_TRUE((*desc)[8].category == LogicalCategory::Date);
    AURRY_EXPECT_TRUE((*desc)[9].category == LogicalCategory::Timestamp);
    AURRY_EXPECT_TRUE((*desc)[10].category == LogicalCategory::Boolean);
    AURRY_EXPECT_TRUE((*desc)[11].category == LogicalCategory::Float);
    AURRY_EXPECT_FALSE((*desc)[11].is_code_like); // amount

    auto res = engine->execute_sync("SELECT * FROM precision_t;");
    AURRY_EXPECT_TRUE(res.has_value());
    if (!res.has_value()) return;
    AURRY_EXPECT_EQ(res->rows.size(), static_cast<size_t>(2));
    if (res->rows.size() < 2) return;

    const auto& r0 = res->rows[0];
    AURRY_EXPECT_EQ(r0[0].text, std::string("123456789012345678"));
    AURRY_EXPECT_TRUE(r0[0].text.find('e') == std::string::npos);
    AURRY_EXPECT_TRUE(r0[0].text.find('E') == std::string::npos);
    AURRY_EXPECT_TRUE(r0[0].numeric_hint.has_value());

    AURRY_EXPECT_EQ(r0[1].text, std::string("000123456789012345"));
    AURRY_EXPECT_EQ(r0[2].text, std::string("18446744073709551615"));
    AURRY_EXPECT_EQ(r0[3].text, std::string("170141183460469231731687303715884105727"));
    AURRY_EXPECT_EQ(r0[4].text, std::string("-170141183460469231731687303715884105727"));
    AURRY_EXPECT_EQ(r0[5].text, std::string("340282366920938463463374607431768211455"));
    AURRY_EXPECT_EQ(r0[6].text, std::string("123456789012345678901234567890.123456"));
    AURRY_EXPECT_TRUE(r0[6].numeric_hint.has_value());
    AURRY_EXPECT_EQ(r0[7].text, std::string("-999999999999999999.000001"));
    AURRY_EXPECT_EQ(r0[8].text, std::string("2025-03-14"));
    AURRY_EXPECT_EQ(r0[9].text, std::string("2025-03-14 09:30:45.123456"));
    AURRY_EXPECT_EQ(r0[10].text, std::string("true"));
    AURRY_EXPECT_TRUE(r0[11].numeric_hint.has_value());
    AURRY_EXPECT_TRUE(approx_eq(*r0[11].numeric_hint, 42.5));
    AURRY_EXPECT_FALSE(r0[12].is_null);
    AURRY_EXPECT_EQ(r0[12].text, std::string(""));

    const auto& r1 = res->rows[1];
    AURRY_EXPECT_EQ(r1[0].text, std::string("9007199254740993")); // > 2^53 精确整数
    AURRY_EXPECT_TRUE(r1[1].is_null);
    AURRY_EXPECT_EQ(r1[6].text, std::string("0.000000"));
    AURRY_EXPECT_TRUE(r1[12].is_null);

    // 验证截断与中文错误提示
    auto trunc = engine->execute_sync("SELECT i FROM range(50) t(i)", 10);
    AURRY_EXPECT_TRUE(trunc.has_value());
    AURRY_EXPECT_EQ(trunc->rows.size(), static_cast<size_t>(10));
    AURRY_EXPECT_TRUE(trunc->truncated);

    auto bad = engine->execute_sync("SELECT * FROM non_existent_table_xyz");
    AURRY_EXPECT_FALSE(bad.has_value());
    AURRY_EXPECT_TRUE(bad.error().code == ErrorCode::NotFound);
    AURRY_EXPECT_FALSE(bad.error().message.empty());
}

// ============================================================================
// 3. 临时工作区 -> 原子 save_as(.aurrydb) -> 重新打开完整往返（含表/视图/全量状态）
// ============================================================================
void test_workspace_save_as_and_roundtrip(const std::string& tmp_dir) {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    // 准备一个外部 CSV 供外部链接视图验证
    const std::string csv_path = (fs::path(tmp_dir) / "ext_items.csv").string();
    {
        std::ofstream ofs(csv_path);
        ofs << "sku_code,price\n001001,19.50\n001002,29.00\n";
    }

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE \"销售明细\" (id BIGINT, region VARCHAR, amount DECIMAL(18,2));"
        "INSERT INTO \"销售明细\" VALUES (1, '华东', 1200.50), (2, '华南', 850.00), (3, '华东', 450.25);"
        "CREATE VIEW region_summary AS SELECT region, SUM(amount) AS total_amt FROM \"销售明细\" GROUP BY region;"
        "CREATE VIEW ext_items_v AS SELECT * FROM read_csv_auto(" + quote_literal(csv_path) + ");"
    ).has_value());

    // 构造全量 WorkspaceState（覆盖所有 6 张 _aurry_* 元数据表与 8 类步骤）
    WorkspaceState st;
    st.workspace_name = "年度数据工作区";
    st.theme = "dark";
    st.thousand_sep_enabled = false;
    st.active_sheet_id = "sh_1";

    st.sources.push_back(SourceDef{"src_1", "销售明细", "managed", "csv", "/data/sales.csv", "{\"header\":true}"});
    st.sources.push_back(SourceDef{"src_2", "ext_items_v", "external_view", "csv", csv_path, "{}"});

    SheetDef sh;
    sh.id = "sh_1";
    sh.name = "华东汇总分析";
    sh.sort_order = 1;
    sh.pipeline.version = 1;
    sh.pipeline.source_relation = "销售明细";
    {
        PipelineStep s0;
        s0.id = "stp_0";
        s0.kind = StepKind::ColumnOps;
        s0.label = "列整理";
        s0.enabled = true;
        ColumnOpsSpec co;
        co.hidden_columns = {"tmp_col"};
        ColumnAction act;
        act.op = ColumnActionKind::Trim;
        act.column = "region";
        act.trim_mode = "both";
        co.actions.push_back(std::move(act));
        s0.spec = std::move(co);
        sh.pipeline.steps.push_back(std::move(s0));
    }
    {
        PipelineStep s1;
        s1.id = "stp_1";
        s1.kind = StepKind::Filter;
        s1.label = "筛选金额";
        s1.enabled = true;
        FilterSpec fs_spec;
        fs_spec.root = FilterNode::make_group(LogicOp::And, false);
        fs_spec.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "100", "number"));
        FilterNode in_cond = FilterNode::make_condition("region", FilterOp::InList, "", "text");
        in_cond.values = {"华东", "华南"};
        fs_spec.root.children.push_back(std::move(in_cond));
        s1.spec = std::move(fs_spec);
        sh.pipeline.steps.push_back(std::move(s1));
    }
    {
        PipelineStep scw;
        scw.id = "stp_cw";
        scw.kind = StepKind::ComputeWindow;
        scw.label = "窗口排名";
        scw.enabled = true;
        ComputeWindowSpec cw;
        ComputeItem item;
        item.output_column = "rn";
        item.mode = ComputeMode::Window;
        item.window_func = WindowFunc::RowNumber;
        item.partition_by = {"region"};
        item.order_by = {SortSpec{"amount", false, false}};
        cw.items.push_back(std::move(item));
        scw.spec = std::move(cw);
        sh.pipeline.steps.push_back(std::move(scw));
    }
    {
        PipelineStep s2;
        s2.id = "stp_2";
        s2.kind = StepKind::AggregatePivot;
        s2.label = "按大区汇总";
        s2.enabled = true;
        AggregatePivotSpec ap;
        ap.mode = AggregateMode::GroupBy;
        ap.group_by = {"region"};
        ap.rollup = true;
        ap.aggregations.push_back(AggSpec{AggFunc::Sum, "amount", "金额合计", 0.95, ",", false});
        s2.spec = std::move(ap);
        sh.pipeline.steps.push_back(std::move(s2));
    }
    {
        PipelineStep sj;
        sj.id = "stp_join";
        sj.kind = StepKind::JoinSetOp;
        sj.label = "关联测试";
        sj.enabled = false;
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "region_summary";
        js.join_type = JoinType::Left;
        js.keys = {JoinKeyPair{"region", "region", true}};
        sj.spec = std::move(js);
        sh.pipeline.steps.push_back(std::move(sj));
    }
    {
        PipelineStep sds;
        sds.id = "stp_dedupe";
        sds.kind = StepKind::DedupeSample;
        sds.label = "分层抽样";
        sds.enabled = false;
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::Sample;
        ds.sample_method = SampleMethod::Stratified;
        ds.sample_size_mode = SampleSizeMode::Percent;
        ds.sample_value = 25.0;
        ds.seed = 99;
        ds.stratify_columns = {"region"};
        sds.spec = std::move(ds);
        sh.pipeline.steps.push_back(std::move(sds));
    }
    {
        PipelineStep sss;
        sss.id = "stp_sort";
        sss.kind = StepKind::SortSlice;
        sss.label = "排序切片";
        sss.enabled = true;
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"金额合计", false, false}};
        ss.slice_mode = SliceMode::LimitOffset;
        ss.limit = 50;
        ss.offset = 0;
        sss.spec = std::move(ss);
        sh.pipeline.steps.push_back(std::move(sss));
    }
    {
        PipelineStep s3;
        s3.id = "stp_3";
        s3.kind = StepKind::RawSql;
        s3.label = "自定义 SQL";
        s3.enabled = false;
        s3.spec = RawSqlSpec{"SELECT * FROM _prev"};
        sh.pipeline.steps.push_back(std::move(s3));
    }
    sh.drill_state.active = true;
    sh.drill_state.hierarchy_id = "h_1";
    sh.drill_state.current_level = 1;
    sh.drill_state.path_filters.push_back(DrillPathFilter{0, "大区", "华东", false});
    sh.view_state.frozen_columns = 2;
    sh.view_state.active_preview_step = 1;
    sh.view_state.show_chart = true;
    sh.view_state.chart = ChartSpec{ChartType::Line, "region", "金额合计", "", "区域趋势"};
    st.sheets.push_back(std::move(sh));

    DimensionHierarchy dh;
    dh.id = "h_1";
    dh.name = "区域层级";
    dh.source_relation = "销售明细";
    dh.kind = HierarchyKind::ColumnPath;
    dh.levels = {HierarchyLevel{"大区", "region", ""}, HierarchyLevel{"明细", "id", ""}};
    st.hierarchies.push_back(std::move(dh));

    DimensionHierarchy dh2;
    dh2.id = "h_2";
    dh2.name = "日期层级";
    dh2.source_relation = "销售明细";
    dh2.kind = HierarchyKind::DatePart;
    dh2.date_column = "biz_date";
    dh2.levels = {HierarchyLevel{"年", "", "year"}, HierarchyLevel{"月", "", "month"}};
    st.hierarchies.push_back(std::move(dh2));

    SqlTabDef tab;
    tab.id = "tab_1";
    tab.title = "SQL 探索";
    tab.sql_text = "SELECT * FROM \"销售明细\" WHERE amount >= $min_amt;";
    tab.params = {SqlParamDef{"min_amt", "number", "500"}};
    tab.sort_order = 0;
    st.sql_tabs.push_back(std::move(tab));

    st.bookmarks.push_back(BookmarkDef{"bm_1", "重要视角", "sheet", "sh_1", "{\"step\":1}"});

    AURRY_EXPECT_TRUE(engine->save_workspace_state(st).has_value());
    AURRY_EXPECT_TRUE(engine->workspace_info().dirty);

    // 验证 list_relations 自动隐藏所有 _aurry_* 内部表，并识别 Table / View / ExternalView
    auto rels = engine->list_relations();
    AURRY_EXPECT_TRUE(rels.has_value());
    if (rels.has_value()) {
        AURRY_EXPECT_EQ(rels->size(), static_cast<size_t>(3));
        bool found_tbl = false, found_view = false, found_ext = false;
        for (const auto& r : *rels) {
            AURRY_EXPECT_TRUE(r.name.rfind("_aurry_", 0) != 0);
            if (r.name == "销售明细") {
                found_tbl = true;
                AURRY_EXPECT_TRUE(r.kind == RelationKind::Table);
                AURRY_EXPECT_EQ(r.estimated_rows, int64_t{3});
                AURRY_EXPECT_EQ(r.column_count, int32_t{3});
            } else if (r.name == "region_summary") {
                found_view = true;
                AURRY_EXPECT_TRUE(r.kind == RelationKind::View);
                AURRY_EXPECT_EQ(r.column_count, int32_t{2});
            } else if (r.name == "ext_items_v") {
                found_ext = true;
                AURRY_EXPECT_TRUE(r.kind == RelationKind::ExternalView);
                AURRY_EXPECT_EQ(r.source_path, csv_path);
            }
        }
        AURRY_EXPECT_TRUE(found_tbl);
        AURRY_EXPECT_TRUE(found_view);
        AURRY_EXPECT_TRUE(found_ext);
    }

    // 原子另存为 .aurrydb（并验证无缝切换活跃库）
    const std::string db_path = (fs::path(tmp_dir) / "project_demo.aurrydb").string();
    AURRY_EXPECT_TRUE(engine->save_as(db_path).has_value());
    AURRY_EXPECT_TRUE(fs::exists(db_path));
    auto winfo = engine->workspace_info();
    AURRY_EXPECT_FALSE(winfo.is_scratch);
    AURRY_EXPECT_FALSE(winfo.dirty);
    AURRY_EXPECT_EQ(winfo.display_name, std::string("project_demo.aurrydb"));

    // 继续在切换后的持久化库中新增一条数据并原位 save_as + checkpoint
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "INSERT INTO \"销售明细\" VALUES (4, '华北', 300.00);").has_value());
    AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
    AURRY_EXPECT_TRUE(engine->save_as(db_path).has_value());
    AURRY_EXPECT_FALSE(engine->workspace_info().dirty);

    // 尝试打开不存在的文件不应破坏当前打开的工作区
    auto bad_open = engine->open_file((fs::path(tmp_dir) / "does_not_exist.aurrydb").string());
    AURRY_EXPECT_FALSE(bad_open.has_value());
    AURRY_EXPECT_TRUE(bad_open.error().code == ErrorCode::NotFound);
    auto still_cnt = engine->count_rows("SELECT * FROM \"销售明细\"");
    AURRY_EXPECT_TRUE(still_cnt.has_value());
    AURRY_EXPECT_EQ(*still_cnt, int64_t{4});

    // 关闭旧引擎并用全新引擎重新打开 .aurrydb 验证完整往返
    engine.reset();
    auto engine2 = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine2->open_file(db_path).has_value());
    AURRY_EXPECT_FALSE(engine2->workspace_info().is_scratch);

    auto cnt2 = engine2->count_rows("SELECT * FROM \"销售明细\"");
    AURRY_EXPECT_TRUE(cnt2.has_value());
    AURRY_EXPECT_EQ(*cnt2, int64_t{4});

    auto vres = engine2->execute_sync("SELECT region, total_amt FROM region_summary ORDER BY region;");
    AURRY_EXPECT_TRUE(vres.has_value());
    AURRY_EXPECT_EQ(vres->rows.size(), static_cast<size_t>(3));

    auto ext_res = engine2->execute_sync("SELECT COUNT(*) FROM ext_items_v;");
    AURRY_EXPECT_TRUE(ext_res.has_value());
    AURRY_EXPECT_EQ(ext_res->rows[0][0].text, std::string("2"));

    auto loaded = engine2->load_workspace_state();
    AURRY_EXPECT_TRUE(loaded.has_value());
    if (loaded.has_value()) {
        AURRY_EXPECT_EQ(loaded->workspace_name, std::string("年度数据工作区"));
        AURRY_EXPECT_EQ(loaded->theme, std::string("dark"));
        AURRY_EXPECT_FALSE(loaded->thousand_sep_enabled);
        AURRY_EXPECT_EQ(loaded->active_sheet_id, std::string("sh_1"));
        AURRY_EXPECT_EQ(loaded->sources.size(), static_cast<size_t>(2));
        AURRY_EXPECT_EQ(loaded->sheets.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(loaded->sheets[0].pipeline.steps.size(), static_cast<size_t>(8));
        AURRY_EXPECT_TRUE(loaded->sheets[0].pipeline.steps[0].kind == StepKind::ColumnOps);
        AURRY_EXPECT_TRUE(loaded->sheets[0].pipeline.steps[2].kind == StepKind::ComputeWindow);
        AURRY_EXPECT_TRUE(loaded->sheets[0].pipeline.steps[4].kind == StepKind::JoinSetOp);
        AURRY_EXPECT_TRUE(loaded->sheets[0].pipeline.steps[5].kind == StepKind::DedupeSample);
        AURRY_EXPECT_TRUE(loaded->sheets[0].pipeline.steps[6].kind == StepKind::SortSlice);
        AURRY_EXPECT_TRUE(loaded->sheets[0].drill_state.active);
        AURRY_EXPECT_EQ(loaded->sheets[0].drill_state.path_filters.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(loaded->sheets[0].view_state.frozen_columns, int32_t{2});
        AURRY_EXPECT_TRUE(loaded->sheets[0].view_state.chart.type == ChartType::Line);
        AURRY_EXPECT_EQ(loaded->hierarchies.size(), static_cast<size_t>(2));
        AURRY_EXPECT_EQ(loaded->hierarchies[0].levels.size(), static_cast<size_t>(2));
        AURRY_EXPECT_TRUE(loaded->hierarchies[1].kind == HierarchyKind::DatePart);
        AURRY_EXPECT_EQ(loaded->sql_tabs.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(loaded->sql_tabs[0].params.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(loaded->sql_tabs[0].params[0].value, std::string("500"));
        AURRY_EXPECT_EQ(loaded->bookmarks.size(), static_cast<size_t>(1));
    }

    // 另存覆盖一个已有目标文件，验证原子覆盖无残留临时文件
    const std::string db_path2 = (fs::path(tmp_dir) / "project_copy.aurrydb").string();
    {
        std::ofstream ofs(db_path2);
        ofs << "old_placeholder_content";
    }
    AURRY_EXPECT_TRUE(engine2->save_as(db_path2).has_value());
    engine2.reset();
    auto engine3 = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine3->open_file(db_path2).has_value());
    auto cnt3 = engine3->count_rows("SELECT * FROM \"销售明细\"");
    AURRY_EXPECT_TRUE(cnt3.has_value());
    AURRY_EXPECT_EQ(*cnt3, int64_t{4});
}

// ============================================================================
// 4. 异步多泳道执行器 + 真实 DuckDB 中断 (<500ms) + group_key 最新优先取消
// ============================================================================
void test_async_cancel_and_latest_wins() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    // 构造一个无法被优化器消除的重查询（千万级 MD5 计算 + 聚合，正常需数秒），验证真实 Interrupt()
    const std::string heavy_sql =
        "SELECT SUM(length(sha256(CAST(a.i * 100000 + b.j AS VARCHAR)))) "
        "FROM range(30000) a(i) CROSS JOIN range(1000) b(j)";

    // 4.1 显式 QueryHandle::cancel() 中断运行中的重查询，必须 < 500ms 响应
    {
        std::promise<Result<QueryResultTable>> prom;
        auto fut = prom.get_future();

        auto handle = engine->submit_query(
            QueryLane::Sql, "sql_tab_1", heavy_sql, 100,
            [&prom](Result<QueryResultTable> res) { prom.set_value(std::move(res)); });

        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const auto t_cancel = std::chrono::steady_clock::now();
        handle.cancel();

        auto status = fut.wait_for(std::chrono::milliseconds(1500));
        AURRY_EXPECT_TRUE(status == std::future_status::ready);
        const auto elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cancel)
                .count();
        std::cout << "[bench] 重查询真实 Interrupt 响应耗时: " << elapsed_ms << " ms\n";
        AURRY_EXPECT_TRUE(elapsed_ms < 500.0);

        if (status == std::future_status::ready) {
            auto res = fut.get();
            AURRY_EXPECT_FALSE(res.has_value());
            if (!res.has_value()) {
                AURRY_EXPECT_TRUE(res.error().code == ErrorCode::Cancelled);
            }
        }
    }

    // 4.2 Lane::Grid 同 group_key 最新优先自动取消（旧任务被中断/取消，最新任务成功返回）
    {
        std::promise<Result<QueryPage>> p1;
        std::promise<Result<QueryPage>> p2;
        std::promise<Result<QueryPage>> p3;
        auto f1 = p1.get_future();
        auto f2 = p2.get_future();
        auto f3 = p3.get_future();

        (void)engine->submit_page(
            QueryLane::Grid, "sheet_1_vp", heavy_sql, 0, 10, false,
            [&p1](Result<QueryPage> r) { p1.set_value(std::move(r)); });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        // 连续提交同 group_key 任务 #2 和 #3
        (void)engine->submit_page(
            QueryLane::Grid, "sheet_1_vp", heavy_sql, 0, 10, false,
            [&p2](Result<QueryPage> r) { p2.set_value(std::move(r)); });
        (void)engine->submit_page(
            QueryLane::Grid, "sheet_1_vp", "SELECT i AS id FROM range(100) t(i)", 10, 5, true,
            [&p3](Result<QueryPage> r) { p3.set_value(std::move(r)); });

        AURRY_EXPECT_TRUE(f1.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f2.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f3.wait_for(std::chrono::seconds(2)) == std::future_status::ready);

        auto r1 = f1.get();
        auto r2 = f2.get();
        auto r3 = f3.get();
        AURRY_EXPECT_FALSE(r1.has_value());
        if (!r1.has_value()) {
            AURRY_EXPECT_TRUE(r1.error().code == ErrorCode::Cancelled);
        }
        AURRY_EXPECT_FALSE(r2.has_value());
        if (!r2.has_value()) {
            AURRY_EXPECT_TRUE(r2.error().code == ErrorCode::Cancelled);
        }
        AURRY_EXPECT_TRUE(r3.has_value());
        if (r3.has_value()) {
            AURRY_EXPECT_EQ(r3->offset, int64_t{10});
            AURRY_EXPECT_EQ(r3->total_rows, int64_t{100});
            AURRY_EXPECT_EQ(r3->rows.size(), static_cast<size_t>(5));
            AURRY_EXPECT_EQ(r3->rows[0][0].text, std::string("10"));
        }
    }

    // 4.3 Lane::Profile 双工作线程并行执行验证
    {
        std::promise<Result<QueryResultTable>> pa, pb;
        auto fa = pa.get_future();
        auto fb = pb.get_future();
        (void)engine->submit_query(
            QueryLane::Profile, "prof_a", "SELECT SUM(i) FROM range(100000) t(i)", 10,
            [&pa](Result<QueryResultTable> r) { pa.set_value(std::move(r)); });
        (void)engine->submit_query(
            QueryLane::Profile, "prof_b", "SELECT COUNT(*) FROM range(100000) t(i)", 10,
            [&pb](Result<QueryResultTable> r) { pb.set_value(std::move(r)); });

        AURRY_EXPECT_TRUE(fa.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(fb.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        auto ra = fa.get();
        auto rb = fb.get();
        AURRY_EXPECT_TRUE(ra.has_value());
        AURRY_EXPECT_TRUE(rb.has_value());
        if (rb.has_value()) {
            AURRY_EXPECT_EQ(rb->rows[0][0].text, std::string("100000"));
        }
    }

    // 4.35 cancel_group 显式按组取消运行中的 SQL 泳道任务
    {
        std::promise<Result<QueryResultTable>> pg;
        auto fg = pg.get_future();
        (void)engine->submit_query(
            QueryLane::Sql, "explicit_grp", heavy_sql, 10,
            [&pg](Result<QueryResultTable> r) { pg.set_value(std::move(r)); });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        engine->cancel_group("explicit_grp");
        AURRY_EXPECT_TRUE(fg.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto rg = fg.get();
        AURRY_EXPECT_FALSE(rg.has_value());
        if (!rg.has_value()) {
            AURRY_EXPECT_TRUE(rg.error().code == ErrorCode::Cancelled);
        }
    }

    // 4.4 析构时若有正在运行的重查询，必须自动中断并安全回收线程
    {
        auto ep = create_duckdb_engine();
        std::atomic<bool> done{false};
        (void)ep->submit_query(QueryLane::Sql, "dtor_test", heavy_sql, 10,
                               [&done](Result<QueryResultTable>) { done.store(true); });
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto t0 = std::chrono::steady_clock::now();
        ep.reset();
        const auto dtor_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        AURRY_EXPECT_TRUE(dtor_ms < 1000.0);
        AURRY_EXPECT_TRUE(done.load());
    }
}

// ============================================================================
// 5. 列画像测试（Brief 16分箱/Top-6 & Full 空值/空白/零/负/分位数/20分箱/Top-N）
// ============================================================================
void test_column_profiling() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE prof_t ("
        "  num_val DOUBLE,"
        "  txt_val VARCHAR,"
        "  dt_val DATE,"
        "  const_val INTEGER,"
        "  all_null INTEGER"
        ");"
        "INSERT INTO prof_t VALUES"
        "  (-10.0, '苹果',   DATE '2025-01-01', 7, NULL),"
        "  (0.0,   '苹果',   DATE '2025-01-10', 7, NULL),"
        "  (0.0,   '香蕉',   DATE '2025-01-20', 7, NULL),"
        "  (10.0,  '苹果',   DATE '2025-02-01', 7, NULL),"
        "  (20.0,  '橙子',   DATE '2025-02-15', 7, NULL),"
        "  (30.0,  '',       DATE '2025-03-01', 7, NULL),"
        "  (40.0,  '   ',    DATE '2025-03-15', 7, NULL),"
        "  (50.0,  NULL,     DATE '2025-04-01', 7, NULL),"
        "  (100.0, '香蕉',   DATE '2025-04-20', 7, NULL),"
        "  (NULL,  NULL,     NULL,              7, NULL);"
    ).has_value());

    // 5.1 Brief profile
    auto brief = engine->profile_columns_brief("SELECT * FROM prof_t", 64);
    AURRY_EXPECT_TRUE(brief.has_value());
    if (brief.has_value()) {
        AURRY_EXPECT_EQ(brief->size(), static_cast<size_t>(5));

        // num_val: 10 rows, 1 null, 8 distinct, 16 bins summing to 9
        const auto& p_num = (*brief)[0];
        AURRY_EXPECT_EQ(p_num.total_count, int64_t{10});
        AURRY_EXPECT_EQ(p_num.null_count, int64_t{1});
        AURRY_EXPECT_EQ(p_num.distinct_count, int64_t{8});
        AURRY_EXPECT_EQ(p_num.bins.size(), static_cast<size_t>(16));
        int64_t sum_bins = 0;
        for (const auto& b : p_num.bins) sum_bins += b.count;
        AURRY_EXPECT_EQ(sum_bins, int64_t{9});

        // txt_val: 10 rows, 2 nulls, Top-6 categorical bars (苹果=3 first)
        const auto& p_txt = (*brief)[1];
        AURRY_EXPECT_EQ(p_txt.null_count, int64_t{2});
        AURRY_EXPECT_TRUE(!p_txt.bins.empty());
        AURRY_EXPECT_EQ(p_txt.bins[0].label, std::string("苹果"));
        AURRY_EXPECT_EQ(p_txt.bins[0].count, int64_t{3});

        // dt_val: 16 date bins summing to 9
        const auto& p_dt = (*brief)[2];
        AURRY_EXPECT_EQ(p_dt.bins.size(), static_cast<size_t>(16));
        int64_t dt_sum = 0;
        for (const auto& b : p_dt.bins) dt_sum += b.count;
        AURRY_EXPECT_EQ(dt_sum, int64_t{9});

        // const_val: min == max -> 1 bin with count 10
        const auto& p_const = (*brief)[3];
        AURRY_EXPECT_EQ(p_const.bins.size(), static_cast<size_t>(1));
        AURRY_EXPECT_EQ(p_const.bins[0].count, int64_t{10});

        // all_null: 0 bins
        const auto& p_null = (*brief)[4];
        AURRY_EXPECT_EQ(p_null.null_count, int64_t{10});
        AURRY_EXPECT_TRUE(p_null.bins.empty());
    }

    // 5.2 Full profile on numeric column
    auto f_num = engine->profile_column_full("SELECT * FROM prof_t", "num_val", 20);
    AURRY_EXPECT_TRUE(f_num.has_value());
    if (f_num.has_value()) {
        AURRY_EXPECT_EQ(f_num->total_count, int64_t{10});
        AURRY_EXPECT_EQ(f_num->non_null_count, int64_t{9});
        AURRY_EXPECT_EQ(f_num->null_count, int64_t{1});
        AURRY_EXPECT_EQ(f_num->zero_count, int64_t{2});
        AURRY_EXPECT_EQ(f_num->negative_count, int64_t{1});
        AURRY_EXPECT_EQ(f_num->distinct_count, int64_t{8});
        AURRY_EXPECT_TRUE(f_num->mean.has_value());
        AURRY_EXPECT_TRUE(approx_eq(*f_num->mean, 240.0 / 9.0, 1e-3));
        AURRY_EXPECT_TRUE(f_num->stddev.has_value());
        AURRY_EXPECT_TRUE(*f_num->stddev > 0.0);
        AURRY_EXPECT_TRUE(f_num->p05.has_value());
        AURRY_EXPECT_TRUE(f_num->p25.has_value());
        AURRY_EXPECT_TRUE(f_num->median.has_value());
        AURRY_EXPECT_TRUE(approx_eq(*f_num->median, 20.0, 1e-3));
        AURRY_EXPECT_TRUE(f_num->p75.has_value());
        AURRY_EXPECT_TRUE(f_num->p95.has_value());
        AURRY_EXPECT_EQ(f_num->histogram.size(), static_cast<size_t>(20));
        int64_t hsum = 0;
        for (const auto& b : f_num->histogram) hsum += b.count;
        AURRY_EXPECT_EQ(hsum, int64_t{9});
        AURRY_EXPECT_TRUE(!f_num->top_values.empty());
        AURRY_EXPECT_EQ(f_num->top_values[0].count, int64_t{2}); // 0.0 出现 2 次
    }

    // 5.3 Full profile on text column（检验 blank_count 与 NULL 在 top_values 中的呈现）
    auto f_txt = engine->profile_column_full("SELECT * FROM prof_t", "txt_val", 20);
    AURRY_EXPECT_TRUE(f_txt.has_value());
    if (f_txt.has_value()) {
        AURRY_EXPECT_EQ(f_txt->total_count, int64_t{10});
        AURRY_EXPECT_EQ(f_txt->non_null_count, int64_t{8});
        AURRY_EXPECT_EQ(f_txt->null_count, int64_t{2});
        AURRY_EXPECT_EQ(f_txt->blank_count, int64_t{2}); // '' 和 '   '
        AURRY_EXPECT_EQ(f_txt->top_values[0].value_text, std::string("苹果"));
        AURRY_EXPECT_EQ(f_txt->top_values[0].count, int64_t{3});
        AURRY_EXPECT_TRUE(approx_eq(f_txt->top_values[0].ratio, 0.3));
        bool saw_null_top = false;
        for (const auto& tv : f_txt->top_values) {
            if (tv.is_null) {
                saw_null_top = true;
                AURRY_EXPECT_EQ(tv.count, int64_t{2});
                AURRY_EXPECT_TRUE(approx_eq(tv.ratio, 0.2));
            }
        }
        AURRY_EXPECT_TRUE(saw_null_top);
    }

    // 空表与 NaN/Inf/高精度 DECIMAL 画像边界测试
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE empty_t (a INT, b VARCHAR);"
        "CREATE TABLE edge_num_t (f DOUBLE, d DECIMAL(38,6));"
        "INSERT INTO edge_num_t VALUES"
        "  ('nan'::DOUBLE, CAST('12345678901234567890.123456' AS DECIMAL(38,6))),"
        "  ('inf'::DOUBLE, CAST('98765432109876543210.654321' AS DECIMAL(38,6))),"
        "  (10.0, NULL);"
    ).has_value());
    auto empty_brief = engine->profile_columns_brief("SELECT * FROM empty_t", 16);
    AURRY_EXPECT_TRUE(empty_brief.has_value());
    AURRY_EXPECT_EQ(empty_brief->size(), static_cast<size_t>(2));
    AURRY_EXPECT_EQ((*empty_brief)[0].total_count, int64_t{0});

    auto edge_f = engine->profile_column_full("SELECT * FROM edge_num_t", "f", 10);
    AURRY_EXPECT_TRUE(edge_f.has_value());
    if (edge_f.has_value()) {
        AURRY_EXPECT_TRUE(edge_f->mean.has_value());
        AURRY_EXPECT_TRUE(approx_eq(*edge_f->mean, 10.0));
    }
    auto edge_d = engine->profile_column_full("SELECT * FROM edge_num_t", "d", 10);
    AURRY_EXPECT_TRUE(edge_d.has_value());
    if (edge_d.has_value()) {
        AURRY_EXPECT_EQ(edge_d->min_text, std::string("12345678901234567890.123456"));
        AURRY_EXPECT_EQ(edge_d->max_text, std::string("98765432109876543210.654321"));
    }
}

// ============================================================================
// 6. 实时关联预检分析（1:1、1:N、M:N 扇出膨胀警示、NULL 安全键）
// ============================================================================
void test_join_analyzer() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE j_left (k INT, v VARCHAR);"
        "INSERT INTO j_left VALUES (1,'a'), (2,'b'), (3,'c'), (NULL,'n');"
        "CREATE TABLE j_right_1to1 (k INT, r VARCHAR);"
        "INSERT INTO j_right_1to1 VALUES (1,'x'), (2,'y'), (4,'z'), (NULL,'rn');"
        "CREATE TABLE j_right_1ton (k INT, r VARCHAR);"
        "INSERT INTO j_right_1ton VALUES (1,'x1'), (1,'x2'), (1,'x3'), (2,'y1');"
    ).has_value());

    // 6.1 1:1 关联（无扇出膨胀，非 NULL-safe）
    {
        auto r = engine->analyze_join("SELECT * FROM j_left", "j_right_1to1",
                                      {JoinKeyPair{"k", "k", false}});
        AURRY_EXPECT_TRUE(r.has_value());
        if (r.has_value()) {
            AURRY_EXPECT_EQ(r->left_rows, int64_t{4});
            AURRY_EXPECT_EQ(r->right_rows, int64_t{4});
            AURRY_EXPECT_EQ(r->left_matched_rows, int64_t{2});
            AURRY_EXPECT_EQ(r->right_matched_rows, int64_t{2});
            AURRY_EXPECT_TRUE(approx_eq(r->left_match_rate, 0.5));
            AURRY_EXPECT_TRUE(approx_eq(r->right_match_rate, 0.5));
            AURRY_EXPECT_EQ(r->estimated_output_rows, int64_t{2});
            AURRY_EXPECT_TRUE(approx_eq(r->fanout_ratio, 1.0));
            AURRY_EXPECT_FALSE(r->has_fanout_warning);
            AURRY_EXPECT_TRUE(r->warning_text.empty());
        }
    }

    // 6.2 NULL-safe 关联（NULL 与 NULL 匹配）
    {
        auto r = engine->analyze_join("SELECT * FROM j_left", "j_right_1to1",
                                      {JoinKeyPair{"k", "k", true}});
        AURRY_EXPECT_TRUE(r.has_value());
        if (r.has_value()) {
            AURRY_EXPECT_EQ(r->left_matched_rows, int64_t{3});
            AURRY_EXPECT_EQ(r->estimated_output_rows, int64_t{3});
            AURRY_EXPECT_FALSE(r->has_fanout_warning);
        }
    }

    // 6.3 1:N 关联（右表重复导致扇出膨胀 2.0 倍，触发中文警示）
    {
        auto r = engine->analyze_join("SELECT * FROM j_left", "j_right_1ton",
                                      {JoinKeyPair{"k", "k", false}});
        AURRY_EXPECT_TRUE(r.has_value());
        if (r.has_value()) {
            AURRY_EXPECT_EQ(r->left_matched_rows, int64_t{2});
            AURRY_EXPECT_EQ(r->estimated_output_rows, int64_t{4}); // 1*3 + 1*1 = 4
            AURRY_EXPECT_TRUE(approx_eq(r->fanout_ratio, 2.0));
            AURRY_EXPECT_TRUE(r->has_fanout_warning);
            AURRY_EXPECT_FALSE(r->warning_text.empty());
        }
    }

    // 6.4 M:N 爆炸关联（5,000 x 5,000 = 25,000,000 行，O(N) 毫秒级计算而不物化）
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE j_mn_l AS SELECT (i % 1) AS k, i AS id FROM range(5000) t(i);"
        "CREATE TABLE j_mn_r AS SELECT (i % 1) AS k, i AS id FROM range(5000) t(i);"
    ).has_value());
    {
        const auto t0 = std::chrono::steady_clock::now();
        auto r = engine->analyze_join("SELECT * FROM j_mn_l", "j_mn_r",
                                      {JoinKeyPair{"k", "k", false}});
        const auto ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        AURRY_EXPECT_TRUE(r.has_value());
        AURRY_EXPECT_TRUE(ms < 500.0);
        if (r.has_value()) {
            AURRY_EXPECT_EQ(r->left_rows, int64_t{5000});
            AURRY_EXPECT_EQ(r->right_rows, int64_t{5000});
            AURRY_EXPECT_EQ(r->estimated_output_rows, int64_t{25000000});
            AURRY_EXPECT_TRUE(approx_eq(r->fanout_ratio, 5000.0));
            AURRY_EXPECT_TRUE(r->has_fanout_warning);
            AURRY_EXPECT_TRUE(r->warning_text.find("多对多") != std::string::npos);
        }
    }
}

// ============================================================================
// 7. EXPLAIN (ANALYZE, FORMAT JSON) 树解析
// ============================================================================
void test_explain_analyze() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE ex_a AS SELECT i AS id, (i % 10) AS grp, i * 2.0 AS val FROM range(5000) t(i);"
        "CREATE TABLE ex_b AS SELECT i AS grp, 'G_' || i::VARCHAR AS name FROM range(10) t(i);"
    ).has_value());

    auto exp = engine->explain_analyze(
        "SELECT b.name, SUM(a.val) AS s "
        "FROM ex_a a INNER JOIN ex_b b ON a.grp = b.grp "
        "WHERE a.id >= 100 GROUP BY b.name ORDER BY s DESC;");
    AURRY_EXPECT_TRUE(exp.has_value());
    if (exp.has_value()) {
        AURRY_EXPECT_FALSE(exp->op_name.empty());
        AURRY_EXPECT_TRUE(exp->timing_ms >= 0.0);
        AURRY_EXPECT_TRUE(exp->cardinality >= 0);
        AURRY_EXPECT_TRUE(!exp->children.empty());

        // 递归统计节点数，确保整棵物理计划树被完整解析
        auto count_nodes = [](auto& self, const ExplainNode& n) -> int {
            int c = 1;
            for (const auto& ch : n.children) c += self(self, ch);
            return c;
        };
        const int total_nodes = count_nodes(count_nodes, *exp);
        AURRY_EXPECT_TRUE(total_nodes >= 4);
    }
}

// ============================================================================
// 8. IRowAppender 流式高速写入测试
// ============================================================================
void test_row_appender() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    std::vector<ColumnSchema> cols = {
        {"id", "BIGINT", LogicalCategory::Integer, false, true},
        {"code", "VARCHAR", LogicalCategory::Text, true, true},
        {"score", "DOUBLE", LogicalCategory::Float, true, false},
        {"active", "BOOLEAN", LogicalCategory::Boolean, true, false},
        {"dt", "DATE", LogicalCategory::Date, true, false},
        {"ts", "TIMESTAMP", LogicalCategory::Timestamp, true, false},
    };

    auto app_res = engine->create_appender("stream_tbl", cols, true);
    AURRY_EXPECT_TRUE(app_res.has_value());
    if (!app_res.has_value()) return;

    auto& app = *app_res.value();
    constexpr int64_t kRows = 50000;
    for (int64_t i = 0; i < kRows; ++i) {
        AURRY_EXPECT_TRUE(app.begin_row().has_value());
        AURRY_EXPECT_TRUE(app.append_int64(100000000000000000LL + i).has_value());
        if (i % 10 == 0) {
            AURRY_EXPECT_TRUE(app.append_null().has_value());
        } else {
            std::string code = "000" + std::to_string(i);
            AURRY_EXPECT_TRUE(app.append_varchar(code).has_value());
        }
        AURRY_EXPECT_TRUE(app.append_double(static_cast<double>(i) * 0.5).has_value());
        AURRY_EXPECT_TRUE(app.append_bool((i % 2) == 0).has_value());
        AURRY_EXPECT_TRUE(app.append_date_days(20089 + static_cast<int32_t>(i % 365)).has_value());
        AURRY_EXPECT_TRUE(app.append_timestamp_us(1735689600000000LL + i * 1000000LL).has_value());
        AURRY_EXPECT_TRUE(app.end_row().has_value());
    }

    auto fin = app.finish();
    AURRY_EXPECT_TRUE(fin.has_value());
    if (fin.has_value()) {
        AURRY_EXPECT_EQ(*fin, kRows);
    }

    auto cnt = engine->count_rows("SELECT * FROM stream_tbl");
    AURRY_EXPECT_TRUE(cnt.has_value());
    AURRY_EXPECT_EQ(*cnt, kRows);

    auto check = engine->execute_sync("SELECT id, code, dt FROM stream_tbl LIMIT 2;");
    AURRY_EXPECT_TRUE(check.has_value());
    if (check.has_value()) {
        AURRY_EXPECT_EQ(check->rows[0][0].text, std::string("100000000000000000"));
        AURRY_EXPECT_TRUE(check->rows[0][1].is_null);
        AURRY_EXPECT_EQ(check->rows[0][2].text, std::string("2025-01-01"));
        AURRY_EXPECT_EQ(check->rows[1][1].text, std::string("0001"));
    }

    // replace_if_exists = false 时表已存在应返回 AlreadyExists
    auto dup_app = engine->create_appender("stream_tbl", cols, false);
    AURRY_EXPECT_FALSE(dup_app.has_value());
    AURRY_EXPECT_TRUE(dup_app.error().code == ErrorCode::AlreadyExists);

    // 未调用 finish() 即析构流式写入器时，必须安全释放写入锁且无死锁
    {
        auto abandoned = engine->create_appender("abandoned_tbl", cols, true);
        AURRY_EXPECT_TRUE(abandoned.has_value());
        if (abandoned.has_value()) {
            AURRY_EXPECT_TRUE(abandoned.value()->begin_row().has_value());
            AURRY_EXPECT_TRUE(abandoned.value()->append_int64(1).has_value());
        }
    }
    AURRY_EXPECT_TRUE(engine->execute_ddl("DROP TABLE IF EXISTS abandoned_tbl;").has_value());
}

// ============================================================================
// 9. 1,000,000 行分页与表头画像性能基准测试
// ============================================================================
void test_one_million_row_benchmark() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    const auto t_build0 = std::chrono::steady_clock::now();
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE bench_1m AS "
        "SELECT "
        "  (100000000000000000::BIGINT + i) AS record_id, "
        "  '区域_' || (i % 12)::VARCHAR AS region, "
        "  CAST((i % 10000) * 1.37 AS DECIMAL(18,2)) AS amount, "
        "  DATE '2020-01-01' + INTERVAL (i % 1800) DAY AS biz_date "
        "FROM range(1000000) t(i);"
    ).has_value());
    const double build_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_build0)
            .count();

    auto page1 = engine->fetch_page_sync("SELECT * FROM bench_1m", 500000, 200, true);
    AURRY_EXPECT_TRUE(page1.has_value());
    if (page1.has_value()) {
        AURRY_EXPECT_EQ(page1->total_rows, int64_t{1000000});
        AURRY_EXPECT_EQ(page1->offset, int64_t{500000});
        AURRY_EXPECT_EQ(page1->rows.size(), static_cast<size_t>(200));
        AURRY_EXPECT_EQ(page1->rows[0][0].text, std::string("100000000000500000"));
        std::cout << "[bench] 1,000,000 行建表: " << build_ms << " ms | "
                  << "中段分页 (offset=500000, limit=200, with COUNT): " << page1->elapsed_ms
                  << " ms\n";
    }

    auto page2 = engine->fetch_page_sync("SELECT * FROM bench_1m", 999800, 200, false);
    AURRY_EXPECT_TRUE(page2.has_value());
    if (page2.has_value()) {
        AURRY_EXPECT_EQ(page2->total_rows, int64_t{-1});
        AURRY_EXPECT_EQ(page2->rows.size(), static_cast<size_t>(200));
        AURRY_EXPECT_EQ(page2->rows[199][0].text, std::string("100000000000999999"));
        std::cout << "[bench] 1,000,000 行尾段分页 (offset=999800, limit=200, no COUNT): "
                  << page2->elapsed_ms << " ms\n";
    }

    const auto t_prof0 = std::chrono::steady_clock::now();
    auto prof = engine->profile_columns_brief("SELECT * FROM bench_1m", 16);
    const double prof_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_prof0)
            .count();
    AURRY_EXPECT_TRUE(prof.has_value());
    if (prof.has_value()) {
        AURRY_EXPECT_EQ(prof->size(), static_cast<size_t>(4));
        AURRY_EXPECT_EQ((*prof)[0].total_count, int64_t{1000000});
        AURRY_EXPECT_EQ((*prof)[1].distinct_count, int64_t{12});
        AURRY_EXPECT_EQ((*prof)[2].bins.size(), static_cast<size_t>(16));
        std::cout << "[bench] 1,000,000 行 4 列迷你画像 (16分箱+Top-6): " << prof_ms << " ms\n";
    }
}

} // namespace

int main() {
    const std::string tmp_dir = make_temp_test_dir();

    test_offline_config_and_settings();
    test_exact_precision_and_schema_heuristics();
    test_workspace_save_as_and_roundtrip(tmp_dir);
    test_async_cancel_and_latest_wins();
    test_column_profiling();
    test_join_analyzer();
    test_explain_analyze();
    test_row_appender();
    test_one_million_row_benchmark();

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    return aurry_test_summary("test_engine");
}
