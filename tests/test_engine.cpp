#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "tests/test_harness.hpp"

#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace aurry::engine_internal {
[[nodiscard]] std::vector<HistogramBin> populate_sparse_histogram_map_for_test(
    const std::vector<std::pair<double, uint64_t>>& map_entries,
    double min_v,
    double max_v,
    int32_t bins_count);
void run_with_cancel_guard_for_test(
    const std::shared_ptr<CancelSlot>& slot,
    const std::function<void(bool armed)>& body);
} // namespace aurry::engine_internal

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
        "'enable_progress_bar', 'enable_progress_bar_print', 'preserve_insertion_order', "
        "'temp_directory', 'cache_local_files', 'default_null_order', 'parquet_metadata_cache') "
        "ORDER BY name;");
    AURRY_EXPECT_TRUE(r.has_value());
    if (!r.has_value()) return;

    bool saw_autoinstall = false;
    bool saw_autoload = false;
    bool saw_progress = false;
    bool saw_progress_print = false;
    bool saw_preserve = false;
    bool saw_tempdir = false;
    bool saw_cache_local = false;
    bool saw_null_order = false;
    bool saw_parquet_cache = false;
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
            AURRY_EXPECT_EQ(v, std::string("true"));
        } else if (k == "enable_progress_bar_print") {
            saw_progress_print = true;
            AURRY_EXPECT_EQ(v, std::string("false"));
        } else if (k == "preserve_insertion_order") {
            saw_preserve = true;
            AURRY_EXPECT_EQ(v, std::string("true"));
        } else if (k == "temp_directory") {
            saw_tempdir = true;
            AURRY_EXPECT_EQ(v, engine->temp_directory());
        } else if (k == "cache_local_files") {
            saw_cache_local = true;
            AURRY_EXPECT_EQ(v, std::string("true"));
        } else if (k == "default_null_order") {
            saw_null_order = true;
            AURRY_EXPECT_EQ(v, std::string("NULLS_LAST"));
        } else if (k == "parquet_metadata_cache") {
            saw_parquet_cache = true;
            AURRY_EXPECT_EQ(v, std::string("true"));
        }
    }
    AURRY_EXPECT_TRUE(saw_autoinstall);
    AURRY_EXPECT_TRUE(saw_autoload);
    AURRY_EXPECT_TRUE(saw_progress);
    AURRY_EXPECT_TRUE(saw_progress_print);
    AURRY_EXPECT_TRUE(saw_preserve);
    AURRY_EXPECT_TRUE(saw_tempdir);
    AURRY_EXPECT_TRUE(saw_cache_local);
    AURRY_EXPECT_TRUE(saw_null_order);
    AURRY_EXPECT_TRUE(saw_parquet_cache);

    // 验证默认 RAM-aware "auto" EngineConfig 正常启动
    auto auto_engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(auto_engine != nullptr);
    auto ping = auto_engine->execute_sync("SELECT 1 AS ok;");
    AURRY_EXPECT_TRUE(ping.has_value());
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
    st.theme = "dark"; // legacy input is normalized to "light" on save/load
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
        AURRY_EXPECT_EQ(loaded->theme, std::string("light"));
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

    // 显式写入旧版 _aurry_meta.theme = 'dark'，验证打开旧工作区文件不报错且归一化为 "light"
    {
        auto upd = engine2->execute_sync(
            "UPDATE _aurry_meta SET value = 'dark' WHERE key = 'theme';");
        AURRY_EXPECT_TRUE(upd.has_value());
        auto legacyLoaded = engine2->load_workspace_state();
        AURRY_EXPECT_TRUE(legacyLoaded.has_value());
        if (legacyLoaded.has_value()) {
            AURRY_EXPECT_EQ(legacyLoaded->theme, std::string("light"));
        }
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
// 4b. ConnectionCancelGuard 可重入回调恢复 + 异步列画像实时进度与中途取消
// ============================================================================
void test_nested_connection_cancel_guard_and_profiling_cancel() {
    // 4b.1 直接验证嵌套 ConnectionCancelGuard 保存并恢复外层 interrupt_fn / progress_fn
    {
        auto slot = std::make_shared<CancelSlot>();
        int outer_interrupt_calls = 0;
        {
            std::lock_guard<std::mutex> lock(slot->mu);
            slot->interrupt_fn = [&outer_interrupt_calls]() { ++outer_interrupt_calls; };
            slot->progress_fn = []() -> QueryProgressSnapshot {
                return QueryProgressSnapshot{42.0, 10, 100};
            };
        }

        aurry::engine_internal::run_with_cancel_guard_for_test(slot, [&](bool armed) {
            AURRY_EXPECT_TRUE(armed);
            const auto inner_prog = slot->progress();
            AURRY_EXPECT_TRUE(inner_prog.percentage < 0.0);
        });

        // 内层守卫退出后，外层回调必须被完整恢复
        const auto restored_prog = slot->progress();
        AURRY_EXPECT_TRUE(approx_eq(restored_prog.percentage, 42.0));
        AURRY_EXPECT_EQ(restored_prog.rows_processed, uint64_t{10});
        AURRY_EXPECT_EQ(restored_prog.total_rows, uint64_t{100});
        slot->cancel();
        AURRY_EXPECT_EQ(outer_interrupt_calls, 1);
    }

    // 4b.2 双层嵌套守卫：内层退出时保留外层回调，外层退出后恢复为空
    {
        auto slot = std::make_shared<CancelSlot>();
        aurry::engine_internal::run_with_cancel_guard_for_test(slot, [&](bool outer_armed) {
            AURRY_EXPECT_TRUE(outer_armed);
            aurry::engine_internal::run_with_cancel_guard_for_test(slot, [&](bool inner_armed) {
                AURRY_EXPECT_TRUE(inner_armed);
            });
            std::lock_guard<std::mutex> lock(slot->mu);
            AURRY_EXPECT_TRUE(static_cast<bool>(slot->interrupt_fn));
            AURRY_EXPECT_TRUE(static_cast<bool>(slot->progress_fn));
        });
        std::lock_guard<std::mutex> lock(slot->mu);
        AURRY_EXPECT_FALSE(static_cast<bool>(slot->interrupt_fn));
        AURRY_EXPECT_FALSE(static_cast<bool>(slot->progress_fn));
    }

    // 4b.3 边界情况：已取消的 CancelSlot 构造内层守卫时 armed=false 且不破坏既有回调；空 slot 安全返回
    {
        auto slot = std::make_shared<CancelSlot>();
        {
            std::lock_guard<std::mutex> lock(slot->mu);
            slot->interrupt_fn = []() {};
            slot->progress_fn = []() -> QueryProgressSnapshot {
                return QueryProgressSnapshot{77.0, 7, 10};
            };
        }
        slot->cancelled.store(true, std::memory_order_release);

        aurry::engine_internal::run_with_cancel_guard_for_test(slot, [&](bool armed) {
            AURRY_EXPECT_FALSE(armed);
        });

        const auto untouched = slot->progress();
        AURRY_EXPECT_TRUE(approx_eq(untouched.percentage, 77.0));
        {
            std::lock_guard<std::mutex> lock(slot->mu);
            AURRY_EXPECT_TRUE(static_cast<bool>(slot->interrupt_fn));
        }

        aurry::engine_internal::run_with_cancel_guard_for_test(nullptr, [&](bool armed) {
            AURRY_EXPECT_TRUE(armed);
        });
    }

    // 4b.4 真实引擎端到端：submit_profile_columns_brief_stream 在 describe_sql 嵌套守卫退出后仍可实时上报进度并中途取消
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    const std::string heavy_profile_sql =
        "SELECT a.i * 1000 + b.j AS k, "
        "sha256(CAST(a.i * 100000 + b.j AS VARCHAR)) AS h "
        "FROM range(30000) a(i) CROSS JOIN range(1000) b(j)";

    {
        std::promise<Error> err_prom;
        auto err_fut = err_prom.get_future();
        std::atomic<bool> done_signaled{false};

        auto handle = engine->submit_profile_columns_brief_stream(
            "prof_stream_cancel", heavy_profile_sql, {0, 1}, 16,
            [&](std::vector<ColumnBriefProfile>, bool is_final) {
                if (is_final && !done_signaled.exchange(true)) {
                    err_prom.set_value(Error::make(ErrorCode::InternalError, "unexpected completion"));
                }
            },
            [&](Error err) {
                if (!done_signaled.exchange(true)) {
                    err_prom.set_value(std::move(err));
                }
            });

        // 轮询实时进度（等待内部 describe_sql_on_connection 返回且 Pass 1 进入执行）
        bool saw_live_progress = false;
        const auto poll_deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        while (std::chrono::steady_clock::now() < poll_deadline) {
            const auto prog = handle.progress();
            if (prog.percentage >= 0.0 || prog.rows_processed > 0 || prog.total_rows > 0) {
                saw_live_progress = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        AURRY_EXPECT_TRUE(saw_live_progress);

        const auto t_cancel = std::chrono::steady_clock::now();
        handle.cancel();
        const auto status = err_fut.wait_for(std::chrono::milliseconds(1500));
        AURRY_EXPECT_TRUE(status == std::future_status::ready);
        const auto elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cancel)
                .count();
        std::cout << "[bench] submit_profile_columns_brief_stream 中途取消耗时: "
                  << elapsed_ms << " ms\n";
        AURRY_EXPECT_TRUE(elapsed_ms < 500.0);
        if (status == std::future_status::ready) {
            const auto err = err_fut.get();
            AURRY_EXPECT_TRUE(err.code == ErrorCode::Cancelled);
        }
    }

    // 4b.5 真实引擎端到端：submit_profile_column_full 在 describe_sql 嵌套守卫退出后仍可中途取消
    {
        std::promise<Result<ColumnFullProfile>> prom;
        auto fut = prom.get_future();

        auto handle = engine->submit_profile_column_full(
            "prof_full_cancel", heavy_profile_sql, "h", 20,
            [&prom](Result<ColumnFullProfile> res) { prom.set_value(std::move(res)); });

        bool saw_live_progress = false;
        const auto poll_deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        while (std::chrono::steady_clock::now() < poll_deadline) {
            const auto prog = handle.progress();
            if (prog.percentage >= 0.0 || prog.rows_processed > 0 || prog.total_rows > 0) {
                saw_live_progress = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        AURRY_EXPECT_TRUE(saw_live_progress);

        const auto t_cancel = std::chrono::steady_clock::now();
        handle.cancel();
        const auto status = fut.wait_for(std::chrono::milliseconds(1500));
        AURRY_EXPECT_TRUE(status == std::future_status::ready);
        const auto elapsed_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cancel)
                .count();
        std::cout << "[bench] submit_profile_column_full 中途取消耗时: "
                  << elapsed_ms << " ms\n";
        AURRY_EXPECT_TRUE(elapsed_ms < 500.0);
        if (status == std::future_status::ready) {
            auto res = fut.get();
            AURRY_EXPECT_FALSE(res.has_value());
            if (!res.has_value()) {
                AURRY_EXPECT_TRUE(res.error().code == ErrorCode::Cancelled);
            }
        }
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

// ============================================================================
// 10. v5 响应式通信专项测试：cancel_prefix() / 4 泳道并发 / 2 阶段渐进画像 /
//     全局 min_num/max_num / 单查询 duckdb_columns() 快照 / EXPLAIN 脱敏
// ============================================================================
void test_v5_reactive_engine_upgrades(const std::string& tmp_dir) {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    const uint64_t epoch0 = engine->mutation_epoch();

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE v5_orders ("
        "  order_no VARCHAR,"
        "  region VARCHAR,"
        "  amount DECIMAL(18,2),"
        "  qty INTEGER,"
        "  biz_date DATE,"
        "  ts TIMESTAMP"
        ");"
        "INSERT INTO v5_orders VALUES"
        "  ('000202500000000001', '华东', 1250.50, 3, DATE '2025-01-05', TIMESTAMP '2025-01-05 10:00:00'),"
        "  ('000202500000000002', '华南', -420.25, 1, DATE '2025-02-10', TIMESTAMP '2025-02-10 11:30:00'),"
        "  ('000202500000000003', '华东', 9800.00, 9, DATE '2025-03-15', TIMESTAMP '2025-03-15 14:45:12'),"
        "  ('000202500000000004', NULL,   NULL,    NULL, NULL, NULL);"
        "CREATE VIEW v5_orders_view AS SELECT order_no, region, amount FROM v5_orders;"
    ).has_value());
    AURRY_EXPECT_TRUE(engine->mutation_epoch() > epoch0);

    // 10.1 向量化 DataChunk 提取保真验证（18 位前导零编码 + 负/正 DECIMAL + NULL + 日期时间）
    {
        auto res = engine->execute_sync("SELECT * FROM v5_orders ORDER BY order_no;");
        AURRY_EXPECT_TRUE(res.has_value());
        if (res.has_value() && res->rows.size() == 4) {
            AURRY_EXPECT_EQ(res->rows[0][0].text, std::string("000202500000000001"));
            AURRY_EXPECT_EQ(res->rows[0][2].text, std::string("1250.50"));
            AURRY_EXPECT_TRUE(res->rows[0][2].numeric_hint.has_value());
            AURRY_EXPECT_TRUE(approx_eq(*res->rows[0][2].numeric_hint, 1250.50));
            AURRY_EXPECT_EQ(res->rows[1][2].text, std::string("-420.25"));
            AURRY_EXPECT_EQ(res->rows[2][2].text, std::string("9800.00"));
            AURRY_EXPECT_EQ(res->rows[2][4].text, std::string("2025-03-15"));
            AURRY_EXPECT_EQ(res->rows[2][5].text, std::string("2025-03-15 14:45:12"));
            AURRY_EXPECT_TRUE(res->rows[3][1].is_null);
            AURRY_EXPECT_TRUE(res->rows[3][2].is_null);
            AURRY_EXPECT_TRUE(res->columns[0].is_code_like);
        }
    }

    // 10.2 < limit 快速路径（免二次 COUNT(*)）仍精确返回 total_rows
    {
        auto pg = engine->fetch_page_sync("SELECT * FROM v5_orders", 0, 256, true);
        AURRY_EXPECT_TRUE(pg.has_value());
        if (pg.has_value()) {
            AURRY_EXPECT_EQ(pg->rows.size(), static_cast<size_t>(4));
            AURRY_EXPECT_EQ(pg->total_rows, int64_t{4});
        }
    }

    // 10.3 cancel_prefix("sheet_42:") 与 cancel_group("sheet_42") 精确中断全部带后缀子查询（P0 修复验证）
    {
        const std::string heavy_sql =
            "SELECT SUM(length(sha256(CAST(a.i * 100000 + b.j AS VARCHAR)))) AS h "
            "FROM range(30000) a(i) CROSS JOIN range(1000) b(j)";

        std::promise<Result<QueryPage>> p_init;
        std::promise<Result<QueryPage>> p_page0;
        std::promise<Result<ExplainNode>> p_exp;
        auto f_init = p_init.get_future();
        auto f_page0 = p_page0.get_future();
        auto f_exp = p_exp.get_future();

        (void)engine->submit_page(
            QueryLane::Interactive, "sheet_42:init", heavy_sql, 0, 50, false,
            [&p_init](Result<QueryPage> r) { p_init.set_value(std::move(r)); });
        (void)engine->submit_page(
            QueryLane::Interactive, "sheet_42:p0", heavy_sql, 50, 50, false,
            [&p_page0](Result<QueryPage> r) { p_page0.set_value(std::move(r)); });
        (void)engine->submit_explain_analyze(
            "sheet_42:explain", heavy_sql,
            [&p_exp](Result<ExplainNode> r) { p_exp.set_value(std::move(r)); });

        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const auto t_cancel = std::chrono::steady_clock::now();
        engine->cancel_prefix("sheet_42:");

        AURRY_EXPECT_TRUE(f_init.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_page0.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_exp.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready);
        const double cancel_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cancel)
                .count();
        std::cout << "[bench] cancel_prefix 跨泳道 3 并发重查询中断耗时: " << cancel_ms << " ms\n";
        AURRY_EXPECT_TRUE(cancel_ms < 800.0);

        auto r_init = f_init.get();
        auto r_page0 = f_page0.get();
        auto r_exp = f_exp.get();
        AURRY_EXPECT_FALSE(r_init.has_value());
        AURRY_EXPECT_FALSE(r_page0.has_value());
        AURRY_EXPECT_FALSE(r_exp.has_value());
        if (!r_init.has_value()) AURRY_EXPECT_TRUE(r_init.error().code == ErrorCode::Cancelled);
        if (!r_page0.has_value()) AURRY_EXPECT_TRUE(r_page0.error().code == ErrorCode::Cancelled);
        if (!r_exp.has_value()) AURRY_EXPECT_TRUE(r_exp.error().code == ErrorCode::Cancelled);
    }

    // 10.4 4 泳道并发互不阻塞（Sql 重查询运行期间 Interactive + Profile + CatalogIo 均毫秒返回）
    {
        const std::string heavy_sql =
            "SELECT SUM(length(sha256(CAST(a.i * 100000 + b.j AS VARCHAR)))) AS h "
            "FROM range(30000) a(i) CROSS JOIN range(1000) b(j)";
        std::promise<Result<QueryResultTable>> p_sql;
        auto f_sql = p_sql.get_future();
        auto h_sql = engine->submit_query(
            QueryLane::Sql, "sql_heavy_lane", heavy_sql, 10,
            [&p_sql](Result<QueryResultTable> r) { p_sql.set_value(std::move(r)); });

        std::this_thread::sleep_for(std::chrono::milliseconds(25));

        std::promise<Result<QueryPage>> p_inter;
        std::promise<Result<ColumnFullProfile>> p_prof;
        std::promise<Result<void>> p_ddl;
        auto f_inter = p_inter.get_future();
        auto f_prof = p_prof.get_future();
        auto f_ddl = p_ddl.get_future();

        (void)engine->submit_page(
            QueryLane::Interactive, "lane_test:grid", "SELECT * FROM v5_orders", 0, 10, true,
            [&p_inter](Result<QueryPage> r) { p_inter.set_value(std::move(r)); });
        (void)engine->submit_profile_column_full(
            "lane_test:prof", "SELECT * FROM v5_orders", "amount", 10,
            [&p_prof](Result<ColumnFullProfile> r) { p_prof.set_value(std::move(r)); });
        (void)engine->submit_ddl(
            "lane_test:ddl", "CREATE TABLE IF NOT EXISTS v5_lane_marker (x INT);",
            [&p_ddl](Result<void> r) { p_ddl.set_value(std::move(r)); });

        AURRY_EXPECT_TRUE(f_inter.wait_for(std::chrono::milliseconds(800)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_prof.wait_for(std::chrono::milliseconds(800)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_ddl.wait_for(std::chrono::milliseconds(800)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_inter.get().has_value());
        AURRY_EXPECT_TRUE(f_prof.get().has_value());
        AURRY_EXPECT_TRUE(f_ddl.get().has_value());

        h_sql.cancel();
        AURRY_EXPECT_TRUE(f_sql.wait_for(std::chrono::milliseconds(1500)) == std::future_status::ready);
        (void)f_sql.get();
    }

    // 10.5 2 阶段渐进画像流 + 全局 min_num/max_num + 子集列画像
    {
        std::mutex mu;
        std::condition_variable cv;
        int batch_calls = 0;
        bool saw_stage1_bounds = false;
        bool finished = false;
        std::vector<ColumnBriefProfile> last_batch;

        (void)engine->submit_profile_columns_brief_stream(
            "stream_prof_test",
            "SELECT * FROM v5_orders",
            {2, 1}, // 优先 amount 与 region
            16,
            [&](std::vector<ColumnBriefProfile> batch, bool is_final) {
                std::lock_guard<std::mutex> lk(mu);
                ++batch_calls;
                if (batch_calls == 1) {
                    // Stage 1 返回全列基础统计 + 全局 min_num/max_num（用于 2.5px 微条校准）
                    for (const auto& p : batch) {
                        if (p.column_name == "amount" && p.min_num.has_value() && p.max_num.has_value()) {
                            if (approx_eq(*p.min_num, -420.25) && approx_eq(*p.max_num, 9800.0)) {
                                saw_stage1_bounds = true;
                            }
                        }
                    }
                }
                last_batch = std::move(batch);
                if (is_final) {
                    finished = true;
                    cv.notify_all();
                }
            },
            [&](Error) {
                std::lock_guard<std::mutex> lk(mu);
                finished = true;
                cv.notify_all();
            });

        std::unique_lock<std::mutex> lk(mu);
        AURRY_EXPECT_TRUE(cv.wait_for(lk, std::chrono::seconds(2), [&]() { return finished; }));
        AURRY_EXPECT_TRUE(batch_calls >= 2);
        AURRY_EXPECT_TRUE(saw_stage1_bounds);

        // 子集列画像仅返回请求的 2 列
        auto sub = engine->profile_columns_brief_subset("SELECT * FROM v5_orders", {0, 2}, 16);
        AURRY_EXPECT_TRUE(sub.has_value());
        if (sub.has_value()) {
            AURRY_EXPECT_EQ(sub->size(), static_cast<size_t>(2));
            AURRY_EXPECT_EQ((*sub)[0].column_name, std::string("order_no"));
            AURRY_EXPECT_EQ((*sub)[1].column_name, std::string("amount"));
            AURRY_EXPECT_TRUE((*sub)[1].max_num.has_value());
            AURRY_EXPECT_TRUE(approx_eq(*(*sub)[1].max_num, 9800.0));
        }
    }

    // 10.6 单查询 duckdb_columns() 目录快照验证
    {
        std::promise<Result<CatalogSnapshot>> p_cat;
        auto f_cat = p_cat.get_future();
        (void)engine->submit_catalog_snapshot(
            "cat_snap_test",
            [&p_cat](Result<CatalogSnapshot> r) { p_cat.set_value(std::move(r)); });
        AURRY_EXPECT_TRUE(f_cat.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto snap = f_cat.get();
        AURRY_EXPECT_TRUE(snap.has_value());
        if (snap.has_value()) {
            AURRY_EXPECT_TRUE(snap->relations.size() >= 2);
            AURRY_EXPECT_TRUE(snap->schemas_by_relation.contains("v5_orders"));
            AURRY_EXPECT_EQ(snap->schemas_by_relation.at("v5_orders").size(), static_cast<size_t>(6));
            AURRY_EXPECT_TRUE(snap->schemas_by_relation.at("v5_orders")[0].is_code_like);
            AURRY_EXPECT_TRUE(snap->schemas_by_relation.at("v5_orders")[2].category ==
                              LogicalCategory::Decimal);
            AURRY_EXPECT_TRUE(snap->schemas_by_relation.contains("v5_orders_view"));
            AURRY_EXPECT_EQ(snap->schemas_by_relation.at("v5_orders_view").size(), static_cast<size_t>(3));
        }
    }

    // 10.7 EXPLAIN ANALYZE 持久化长工作区库名脱敏验证（严禁泄露 <long_db>.main.v5_orders）
    {
        const std::string long_db =
            (fs::path(tmp_dir) / "very_long_annual_enterprise_workspace_2025_q4.aurrydb").string();
        AURRY_EXPECT_TRUE(engine->save_as(long_db).has_value());

        auto exp = engine->explain_analyze(
            "SELECT region, SUM(amount) FROM v5_orders GROUP BY region;");
        AURRY_EXPECT_TRUE(exp.has_value());
        if (exp.has_value()) {
            bool saw_leak = false;
            bool saw_clean_table = false;
            auto walk = [&](auto& self, const ExplainNode& n) -> void {
                if (n.extra_info.find("very_long_annual_enterprise_workspace_2025_q4") !=
                        std::string::npos ||
                    n.extra_info.find(".main.") != std::string::npos ||
                    n.extra_info.find("memory.main.") != std::string::npos) {
                    saw_leak = true;
                }
                if (n.extra_info.find("v5_orders") != std::string::npos) {
                    saw_clean_table = true;
                }
                for (const auto& ch : n.children) self(self, ch);
            };
            walk(walk, *exp);
            AURRY_EXPECT_FALSE(saw_leak);
            AURRY_EXPECT_TRUE(saw_clean_table);
        }
    }
}

// ============================================================================
// 11. Track B — DuckDB 2.0.1 超能力全栈验证（实时进度/内存、BindStatement、
//     __aurry_memo 跨连接与落盘隔离、>=500K 草图剖析、原生 sql_auto_complete、
//     结构化 ErrorData 行列定位、O(N) stream_query、ASOF/CUBE 持久化）
// ============================================================================
void test_v5_duckdb_superpowers_track_b(const std::string& tmp_dir) {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE memo_src AS "
        "SELECT i AS id, 'R_' || (i % 5)::VARCHAR AS region, (i * 1.5)::DOUBLE AS amount "
        "FROM range(20000) t(i);"
        "CREATE TABLE zh_tbl (\"金额\" DOUBLE, \"类别\" VARCHAR);"
        "INSERT INTO zh_tbl VALUES (100.0, 'A'), (200.0, 'B');"
    ).has_value());

    // 11.1 全泳道会话设置一致性：preserve_insertion_order 锁定 true（无 GLOBAL 竞态），静默进度采集开启
    {
        std::promise<Result<QueryResultTable>> p_prof, p_inter;
        auto f_prof = p_prof.get_future();
        auto f_inter = p_inter.get_future();
        const std::string q =
            "SELECT current_setting('preserve_insertion_order')::VARCHAR, "
            "current_setting('enable_progress_bar')::VARCHAR, "
            "current_setting('enable_progress_bar_print')::VARCHAR;";
        (void)engine->submit_query(
            QueryLane::Profile, "chk_prof_order", q, 5,
            [&p_prof](Result<QueryResultTable> r) { p_prof.set_value(std::move(r)); });
        (void)engine->submit_query(
            QueryLane::Interactive, "chk_inter_order", q, 5,
            [&p_inter](Result<QueryResultTable> r) { p_inter.set_value(std::move(r)); });
        AURRY_EXPECT_TRUE(f_prof.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_inter.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto r_prof = f_prof.get();
        auto r_inter = f_inter.get();
        AURRY_EXPECT_TRUE(r_prof.has_value());
        AURRY_EXPECT_TRUE(r_inter.has_value());
        if (r_prof.has_value() && !r_prof->rows.empty()) {
            AURRY_EXPECT_EQ(r_prof->rows[0][0].text, std::string("true"));
            AURRY_EXPECT_EQ(r_prof->rows[0][1].text, std::string("true"));
            AURRY_EXPECT_EQ(r_prof->rows[0][2].text, std::string("false"));
        }
        if (r_inter.has_value() && !r_inter->rows.empty()) {
            AURRY_EXPECT_EQ(r_inter->rows[0][0].text, std::string("true"));
            AURRY_EXPECT_EQ(r_inter->rows[0][1].text, std::string("true"));
            AURRY_EXPECT_EQ(r_inter->rows[0][2].text, std::string("false"));
        }
    }

    // 11.2 实时无锁 QueryHandle::progress() 采集 + engine_memory_stats()
    {
        auto mem = engine->engine_memory_stats();
        AURRY_EXPECT_TRUE(mem.has_value());
        if (mem.has_value()) {
            AURRY_EXPECT_TRUE(mem->memory_bytes >= 0);
            AURRY_EXPECT_TRUE(mem->spill_bytes >= 0);
        }

        std::atomic<bool> done{false};
        std::promise<Result<QueryResultTable>> p_prog;
        auto f_prog = p_prog.get_future();
        auto handle = engine->submit_query(
            QueryLane::Sql, "live_progress_test",
            "SELECT SUM(length(md5(CAST(i AS VARCHAR)))) FROM range(3000000) t(i);",
            10,
            [&](Result<QueryResultTable> r) {
                done.store(true, std::memory_order_release);
                p_prog.set_value(std::move(r));
            });

        int progress_samples = 0;
        double max_pct = -1.0;
        uint64_t max_rows = 0;
        for (int iter = 0; iter < 400 && !done.load(std::memory_order_acquire); ++iter) {
            auto snap = handle.progress();
            if (snap.percentage >= 0.0 || snap.rows_processed > 0) {
                ++progress_samples;
                if (snap.percentage > max_pct) max_pct = snap.percentage;
                if (snap.rows_processed > max_rows) max_rows = snap.rows_processed;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        AURRY_EXPECT_TRUE(f_prog.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        auto res = f_prog.get();
        AURRY_EXPECT_TRUE(res.has_value());
        std::cout << "[track-b] live QueryProgress samples=" << progress_samples
                  << " max_pct=" << max_pct << "% max_rows=" << max_rows << "\n";
        AURRY_EXPECT_TRUE(progress_samples > 0);
        AURRY_EXPECT_TRUE(max_pct >= 0.0);
    }

    // 11.3 BindStatement 零执行模式内省 + PIVOT metadata_deferred 自动回退
    {
        auto d1 = engine->describe_sql(
            "WITH cte AS (SELECT id, amount * 2 AS dbl_amt FROM memo_src) SELECT * FROM cte");
        AURRY_EXPECT_TRUE(d1.has_value());
        if (d1.has_value()) {
            AURRY_EXPECT_EQ(d1->size(), static_cast<size_t>(2));
            AURRY_EXPECT_EQ((*d1)[0].name, std::string("id"));
            AURRY_EXPECT_EQ((*d1)[1].name, std::string("dbl_amt"));
        }

        auto d_piv = engine->describe_sql(
            "PIVOT memo_src ON region USING SUM(amount)");
        AURRY_EXPECT_TRUE(d_piv.has_value());
        if (d_piv.has_value()) {
            AURRY_EXPECT_TRUE(d_piv->size() >= 5);
        }
    }

    // 11.4 __aurry_memo 跨 6 连接共享、用户目录不可见、LRU(6) 驱逐、epoch 自动失效与 save_as 零泄漏
    {
        const std::string prefix_sql =
            "SELECT id, region, amount, SUM(amount) OVER (PARTITION BY region ORDER BY id) AS running_amt "
            "FROM memo_src WHERE amount >= 100";

        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(prefix_sql).has_value());

        auto memo_res = engine->ensure_prefix_memo_sync(prefix_sql);
        AURRY_EXPECT_TRUE(memo_res.has_value());
        if (!memo_res.has_value()) return;
        const std::string memo_ref = *memo_res;
        AURRY_EXPECT_TRUE(memo_ref.find("__aurry_memo") != std::string::npos);

        // O(1) 缓存命中
        auto hit = engine->lookup_prefix_memo(prefix_sql);
        AURRY_EXPECT_TRUE(hit.has_value());
        if (hit.has_value()) {
            AURRY_EXPECT_EQ(*hit, memo_ref);
        }

        // 跨 Interactive / Profile / Sql 三个不同泳道连接并发读取同一 __aurry_memo 表
        std::promise<Result<QueryPage>> p1;
        std::promise<Result<QueryResultTable>> p2, p3;
        auto f1 = p1.get_future();
        auto f2 = p2.get_future();
        auto f3 = p3.get_future();
        const std::string q_memo = "SELECT COUNT(*)::BIGINT AS c FROM " + memo_ref;
        (void)engine->submit_page(
            QueryLane::Interactive, "memo_read_1", q_memo, 0, 10, false,
            [&p1](Result<QueryPage> r) { p1.set_value(std::move(r)); });
        (void)engine->submit_query(
            QueryLane::Profile, "memo_read_2", q_memo, 10,
            [&p2](Result<QueryResultTable> r) { p2.set_value(std::move(r)); });
        (void)engine->submit_query(
            QueryLane::Sql, "memo_read_3", q_memo, 10,
            [&p3](Result<QueryResultTable> r) { p3.set_value(std::move(r)); });
        AURRY_EXPECT_TRUE(f1.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f2.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f3.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto r1 = f1.get();
        auto r2 = f2.get();
        auto r3 = f3.get();
        AURRY_EXPECT_TRUE(r1.has_value());
        AURRY_EXPECT_TRUE(r2.has_value());
        AURRY_EXPECT_TRUE(r3.has_value());
        if (r1.has_value() && r2.has_value() && r3.has_value()) {
            AURRY_EXPECT_EQ(r1->rows[0][0].text, r2->rows[0][0].text);
            AURRY_EXPECT_EQ(r2->rows[0][0].text, r3->rows[0][0].text);
        }

        // 目录与快照完全不暴露 __aurry_memo
        auto rels = engine->list_relations();
        AURRY_EXPECT_TRUE(rels.has_value());
        if (rels.has_value()) {
            for (const auto& rel : *rels) {
                AURRY_EXPECT_TRUE(rel.name.find("m_") != 0);
                AURRY_EXPECT_TRUE(rel.name.find("__aurry_memo") == std::string::npos);
            }
        }

        // LRU 6 表上限驱逐验证：再写入 7 个新前缀，最早的 prefix_sql 被自动驱逐
        for (int i = 0; i < 7; ++i) {
            auto r = engine->ensure_prefix_memo_sync(
                "SELECT id FROM memo_src WHERE id < " + std::to_string(100 + i));
            AURRY_EXPECT_TRUE(r.has_value());
        }
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(prefix_sql).has_value());

        // 异步 submit_ensure_prefix_memo + save_as 零泄漏验证
        std::promise<Result<std::string>> p_memo;
        auto f_memo = p_memo.get_future();
        (void)engine->submit_ensure_prefix_memo(
            "memo_async_grp", prefix_sql,
            [&p_memo](Result<std::string> r) { p_memo.set_value(std::move(r)); });
        AURRY_EXPECT_TRUE(f_memo.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        auto m_async = f_memo.get();
        AURRY_EXPECT_TRUE(m_async.has_value());
        AURRY_EXPECT_TRUE(engine->lookup_prefix_memo(prefix_sql).has_value());

        const std::string saved_path = (fs::path(tmp_dir) / "memo_isolation_check.aurrydb").string();
        AURRY_EXPECT_TRUE(engine->save_as(saved_path).has_value());

        // 重新在全新引擎打开已保存文件：不含任何 __aurry_memo 表
        auto verifier = create_duckdb_engine();
        AURRY_EXPECT_TRUE(verifier->open_file(saved_path).has_value());
        auto v_rels = verifier->list_relations();
        AURRY_EXPECT_TRUE(v_rels.has_value());
        if (v_rels.has_value()) {
            for (const auto& rel : *v_rels) {
                AURRY_EXPECT_TRUE(rel.name.find("m_") != 0);
            }
        }

        // DDL 递增 mutation_epoch -> O(1) 自动失效
        auto m_again = engine->ensure_prefix_memo_sync(prefix_sql);
        AURRY_EXPECT_TRUE(m_again.has_value());
        AURRY_EXPECT_TRUE(engine->lookup_prefix_memo(prefix_sql).has_value());
        AURRY_EXPECT_TRUE(engine->execute_ddl("CREATE TABLE memo_epoch_bump (x INT);").has_value());
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(prefix_sql).has_value());
    }

    // 11.5 >=500K 行自适应草图剖析（HLL + T-Digest 数组分位 + 单扫 HISTOGRAM + APPROX_TOP_K）
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE big_sketch_t AS "
            "SELECT "
            "  i::BIGINT AS id, "
            "  'CAT_' || (i % 10)::VARCHAR AS low_cat, "
            "  'SKU_' || (i % 30000)::VARCHAR AS high_cat, "
            "  ((i % 10000) * 0.5)::DOUBLE AS val "
            "FROM range(600000) t(i);"
        ).has_value());

        const auto t0 = std::chrono::steady_clock::now();
        auto brief = engine->profile_columns_brief("SELECT * FROM big_sketch_t", 16);
        const double brief_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        AURRY_EXPECT_TRUE(brief.has_value());
        if (brief.has_value()) {
            AURRY_EXPECT_EQ(brief->size(), static_cast<size_t>(4));
            AURRY_EXPECT_TRUE((*brief)[0].is_approximate);
            AURRY_EXPECT_EQ((*brief)[0].total_count, int64_t{600000});
            AURRY_EXPECT_EQ((*brief)[1].distinct_count, int64_t{10});
            // 高基数分类列 (>10K) 经 APPROX_TOP_K 返回非空 Top-6
            AURRY_EXPECT_TRUE(!(*brief)[2].bins.empty());
            AURRY_EXPECT_TRUE((*brief)[2].is_approximate);
            // 数值列单扫 HISTOGRAM 16 分箱精确合计 600,000
            AURRY_EXPECT_EQ((*brief)[3].bins.size(), static_cast<size_t>(16));
            int64_t hsum = 0;
            for (const auto& b : (*brief)[3].bins) hsum += b.count;
            AURRY_EXPECT_EQ(hsum, int64_t{600000});
            std::cout << "[track-b] 600K 行自适应草图 Brief 画像: " << brief_ms << " ms\n";
        }

        const auto t1 = std::chrono::steady_clock::now();
        auto full = engine->profile_column_full("SELECT * FROM big_sketch_t", "val", 10);
        const double full_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1)
                .count();
        AURRY_EXPECT_TRUE(full.has_value());
        if (full.has_value()) {
            AURRY_EXPECT_TRUE(full->is_approximate);
            AURRY_EXPECT_TRUE(full->p05.has_value() && full->p25.has_value() &&
                              full->median.has_value() && full->p75.has_value() &&
                              full->p95.has_value());
            AURRY_EXPECT_TRUE(*full->p05 < *full->p25 && *full->p25 < *full->median &&
                              *full->median < *full->p75 && *full->p75 < *full->p95);
            AURRY_EXPECT_EQ(full->histogram.size(), static_cast<size_t>(20));
            int64_t fsum = 0;
            for (const auto& b : full->histogram) fsum += b.count;
            AURRY_EXPECT_EQ(fsum, int64_t{600000});
            std::cout << "[track-b] 600K 行自适应草图 Full 画像 (APPROX_QUANTILE+HISTOGRAM): "
                      << full_ms << " ms\n";
        }

        // 小表 (<500K) 保持 100% 精确模式（is_approximate == false）
        auto small_full = engine->profile_column_full("SELECT * FROM memo_src", "amount", 10);
        AURRY_EXPECT_TRUE(small_full.has_value());
        if (small_full.has_value()) {
            AURRY_EXPECT_FALSE(small_full->is_approximate);
            AURRY_EXPECT_TRUE(small_full->median.has_value());
        }
    }

    // 11.6 原生 sql_auto_complete($1::VARCHAR) + 动态词法表（duckdb_keywords / duckdb_functions）
    {
        auto ac = engine->sql_auto_complete("SEL", 20);
        AURRY_EXPECT_TRUE(ac.has_value());
        if (ac.has_value()) {
            AURRY_EXPECT_FALSE(ac->empty());
            bool saw_select = false;
            for (const auto& item : *ac) {
                if (item.suggestion == "SELECT") {
                    saw_select = true;
                    AURRY_EXPECT_EQ(item.suggestion_start, int32_t{0});
                    AURRY_EXPECT_EQ(item.suggestion_type, std::string("keyword"));
                    AURRY_EXPECT_EQ(item.extra_char, std::string(" "));
                }
            }
            AURRY_EXPECT_TRUE(saw_select);
        }

        // 确认内部 _aurry_* 与 __aurry_memo 绝不泄露到 SQL 补全列表中
        auto ac_internal = engine->sql_auto_complete("SELECT * FROM _aurry", 40);
        AURRY_EXPECT_TRUE(ac_internal.has_value());
        if (ac_internal.has_value()) {
            for (const auto& item : *ac_internal) {
                AURRY_EXPECT_FALSE(item.suggestion.starts_with("_aurry_"));
                AURRY_EXPECT_FALSE(item.suggestion.starts_with("__aurry_"));
            }
        }

        // 异步补全表列名
        std::promise<Result<std::vector<SqlCompletionItem>>> p_ac;
        auto f_ac = p_ac.get_future();
        (void)engine->submit_sql_autocomplete(
            "ac_grp", "SELECT * FROM memo_src WHERE amo",
            [&p_ac](Result<std::vector<SqlCompletionItem>> r) { p_ac.set_value(std::move(r)); },
            20);
        AURRY_EXPECT_TRUE(f_ac.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        auto ac_cols = f_ac.get();
        AURRY_EXPECT_TRUE(ac_cols.has_value());
        if (ac_cols.has_value()) {
            bool saw_amount = false;
            for (const auto& item : *ac_cols) {
                if (item.suggestion == "amount") saw_amount = true;
            }
            AURRY_EXPECT_TRUE(saw_amount);
        }

        auto vocab = engine->fetch_sql_vocabulary();
        AURRY_EXPECT_TRUE(vocab.has_value());
        if (vocab.has_value()) {
            AURRY_EXPECT_TRUE(vocab->keywords.size() >= 400);
            AURRY_EXPECT_TRUE(vocab->functions.size() >= 800);
            AURRY_EXPECT_TRUE(std::find(vocab->keywords.begin(), vocab->keywords.end(), "ASOF") !=
                              vocab->keywords.end());
            AURRY_EXPECT_TRUE(std::find(vocab->functions.begin(), vocab->functions.end(),
                                        "APPROX_QUANTILE") != vocab->functions.end());
            AURRY_EXPECT_TRUE(std::find(vocab->functions.begin(), vocab->functions.end(),
                                        "HISTOGRAM") != vocab->functions.end());
        }
    }

    // 11.7 结构化 Error::sql_location 精准行列定位（ASCII + 多字节中文列名 + Did-You-Mean 候选）
    {
        auto err_ascii = engine->execute_sync("SELECT id,\n  amout\nFROM memo_src");
        AURRY_EXPECT_FALSE(err_ascii.has_value());
        if (!err_ascii.has_value()) {
            AURRY_EXPECT_TRUE(err_ascii.error().sql_location.has_value());
            if (err_ascii.error().sql_location.has_value()) {
                const auto& loc = *err_ascii.error().sql_location;
                AURRY_EXPECT_EQ(loc.line, int32_t{2});
                AURRY_EXPECT_EQ(loc.column, int32_t{3});
                AURRY_EXPECT_EQ(loc.length, int32_t{5});
                AURRY_EXPECT_EQ(loc.subtype, std::string("COLUMN_NOT_FOUND"));
                AURRY_EXPECT_EQ(loc.offending, std::string("amout"));
                AURRY_EXPECT_TRUE(loc.candidates.find("amount") != std::string::npos);
            }
        }

        auto err_zh = engine->execute_sync("SELECT 1,\n  金额_错\nFROM zh_tbl");
        AURRY_EXPECT_FALSE(err_zh.has_value());
        if (!err_zh.has_value()) {
            AURRY_EXPECT_TRUE(err_zh.error().sql_location.has_value());
            if (err_zh.error().sql_location.has_value()) {
                const auto& loc = *err_zh.error().sql_location;
                AURRY_EXPECT_EQ(loc.line, int32_t{2});
                AURRY_EXPECT_EQ(loc.column, int32_t{3});
                AURRY_EXPECT_EQ(loc.length, int32_t{4}); // 精确 4 个 Unicode 字符（金 额 _ 错）
                AURRY_EXPECT_TRUE(loc.candidates.find("金额") != std::string::npos);
            }
        }
    }

    // 11.8 O(N) 单遍流式游标 stream_query + 回调早停透传
    {
        int schema_calls = 0;
        int chunk_calls = 0;
        int64_t total_streamed = 0;
        auto sr = engine->stream_query(
            "SELECT id, region, amount FROM memo_src ORDER BY id",
            [&](const std::vector<ColumnSchema>& cols) -> Result<void> {
                ++schema_calls;
                AURRY_EXPECT_EQ(cols.size(), static_cast<size_t>(3));
                return Result<void>::ok();
            },
            [&](const std::vector<std::vector<CellValue>>& rows) -> Result<void> {
                ++chunk_calls;
                total_streamed += static_cast<int64_t>(rows.size());
                return Result<void>::ok();
            });
        AURRY_EXPECT_TRUE(sr.has_value());
        AURRY_EXPECT_EQ(schema_calls, 1);
        AURRY_EXPECT_TRUE(chunk_calls >= 2);
        AURRY_EXPECT_EQ(total_streamed, int64_t{20000});
        if (sr.has_value()) {
            AURRY_EXPECT_EQ(*sr, int64_t{20000});
        }

        // 回调返回错误时必须立即中止并透传错误
        auto aborted = engine->stream_query(
            "SELECT id FROM memo_src",
            nullptr,
            [](const std::vector<std::vector<CellValue>>&) -> Result<void> {
                return Error::make(ErrorCode::IoError, "模拟写入中断");
            });
        AURRY_EXPECT_FALSE(aborted.has_value());
        if (!aborted.has_value()) {
            AURRY_EXPECT_TRUE(aborted.error().code == ErrorCode::IoError);
        }
    }

    // 11.9 ASOF 关联预检零扇出预警 + ASOF / CUBE / GROUPING SETS 工作区状态持久化往返
    {
        auto asof_rep = engine->analyze_join(
            "SELECT id, region, amount FROM memo_src", "memo_src",
            {JoinKeyPair{"region", "region", false, JoinOp::Eq},
             JoinKeyPair{"id", "id", false, JoinOp::Gte}},
            JoinType::AsofLeft);
        AURRY_EXPECT_TRUE(asof_rep.has_value());
        if (asof_rep.has_value()) {
            AURRY_EXPECT_FALSE(asof_rep->has_fanout_warning);
            AURRY_EXPECT_TRUE(approx_eq(asof_rep->fanout_ratio, 1.0));
            AURRY_EXPECT_EQ(asof_rep->estimated_output_rows, int64_t{20000});
        }

        WorkspaceState ws;
        ws.workspace_name = "TrackB_RoundTrip";
        SheetDef sh;
        sh.id = "sh_b1";
        sh.name = "ASOF与CUBE";
        sh.pipeline.source_relation = "memo_src";

        PipelineStep s_asof;
        s_asof.id = "st_asof";
        s_asof.kind = StepKind::JoinSetOp;
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "memo_src";
        js.join_type = JoinType::AsofLeft;
        js.keys = {JoinKeyPair{"region", "region", false, JoinOp::Eq},
                   JoinKeyPair{"id", "id", false, JoinOp::Gte}};
        s_asof.spec = js;
        sh.pipeline.steps.push_back(s_asof);

        PipelineStep s_cube;
        s_cube.id = "st_cube";
        s_cube.kind = StepKind::AggregatePivot;
        AggregatePivotSpec ap;
        ap.mode = AggregateMode::GroupBy;
        ap.group_by = {"region"};
        ap.grouping_mode = GroupingMode::Cube;
        ap.grouping_sets = {{"region"}, {}};
        s_cube.spec = ap;
        sh.pipeline.steps.push_back(s_cube);

        ws.sheets.push_back(sh);
        AURRY_EXPECT_TRUE(engine->save_workspace_state(ws).has_value());
        auto loaded = engine->load_workspace_state();
        AURRY_EXPECT_TRUE(loaded.has_value());
        if (loaded.has_value() && loaded->sheets.size() == 1 &&
            loaded->sheets[0].pipeline.steps.size() == 2) {
            const auto* ljs = std::get_if<JoinSetOpSpec>(&loaded->sheets[0].pipeline.steps[0].spec);
            AURRY_EXPECT_TRUE(ljs != nullptr);
            if (ljs) {
                AURRY_EXPECT_TRUE(ljs->join_type == JoinType::AsofLeft);
            }
            const auto* lap =
                std::get_if<AggregatePivotSpec>(&loaded->sheets[0].pipeline.steps[1].spec);
            AURRY_EXPECT_TRUE(lap != nullptr);
            if (lap) {
                AURRY_EXPECT_TRUE(lap->grouping_mode == GroupingMode::Cube);
                AURRY_EXPECT_EQ(lap->grouping_sets.size(), static_cast<size_t>(2));
            }
        }
    }
}

void test_memo_pinning_eviction_and_concurrency() {
    // 1. SQL 精确匹配、唯一单调表名与多读者 Pin 延迟 DROP 验证
    {
        auto engine = create_duckdb_engine();
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE memo_pin_src AS "
            "SELECT i::BIGINT AS id, ('R' || (i % 5)::VARCHAR) AS grp, (i * 2)::DOUBLE AS val "
            "FROM range(4000) t(i);").has_value());

        const std::string sql_a = "SELECT id, grp, val FROM memo_pin_src WHERE id < 1000";
        const std::string sql_b = "SELECT id, grp, val FROM memo_pin_src WHERE id >= 1000 AND id < 2000";

        auto pin_a1_res = engine->ensure_prefix_memo_pinned_sync(sql_a);
        AURRY_EXPECT_TRUE(pin_a1_res.has_value());
        if (!pin_a1_res.has_value()) return;
        PrefixMemoPin pin_a1 = std::move(pin_a1_res.value());
        AURRY_EXPECT_TRUE(pin_a1.valid());

        // 带尾分号应命中同一前缀 SQL，不重复物化
        auto pin_a2_opt = engine->pin_prefix_memo(sql_a + ";");
        AURRY_EXPECT_TRUE(pin_a2_opt.has_value());
        if (!pin_a2_opt.has_value()) return;
        PrefixMemoPin pin_a2 = std::move(*pin_a2_opt);
        AURRY_EXPECT_EQ(pin_a1.relation(), pin_a2.relation());

        // 不同 SQL 绝不误命中
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(sql_b).has_value());
        auto pin_b_res = engine->ensure_prefix_memo_pinned_sync(sql_b);
        AURRY_EXPECT_TRUE(pin_b_res.has_value());
        if (!pin_b_res.has_value()) return;
        PrefixMemoPin pin_b = std::move(pin_b_res.value());
        AURRY_EXPECT_TRUE(pin_a1.relation() != pin_b.relation());

        // 触发 LRU 驱逐（写入 7 个新前缀），被 Pin 的 sql_a 退出索引但表不得被提前 DROP
        for (int i = 0; i < 7; ++i) {
            auto r = engine->ensure_prefix_memo_sync(
                "SELECT id FROM memo_pin_src WHERE id < " + std::to_string(200 + i));
            AURRY_EXPECT_TRUE(r.has_value());
        }
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(sql_a).has_value());
        const std::string retired_a_ref = pin_a1.relation();

        // 两个读者均仍可读
        auto q_still_alive = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + retired_a_ref);
        AURRY_EXPECT_TRUE(q_still_alive.has_value());
        if (q_still_alive.has_value() && !q_still_alive->rows.empty()) {
            AURRY_EXPECT_EQ(q_still_alive->rows[0][0].text, std::string("1000"));
        }

        // 释放第一个 Pin 后仍有 pin_a2 活跃读者，表依然存在
        pin_a1.reset();
        auto q_one_reader = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + retired_a_ref);
        AURRY_EXPECT_TRUE(q_one_reader.has_value());

        // 释放最后一个 Pin 后触发延迟 DROP，表立即消失
        pin_a2.reset();
        auto q_dropped = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + retired_a_ref);
        AURRY_EXPECT_FALSE(q_dropped.has_value());

        // clear_prefix_memos() 同样不得 DROP 已 Pin 的 sql_b
        const std::string retired_b_ref = pin_b.relation();
        engine->clear_prefix_memos();
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(sql_b).has_value());
        auto q_b_alive = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + retired_b_ref);
        AURRY_EXPECT_TRUE(q_b_alive.has_value());
        pin_b.reset();
        auto q_b_dropped = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + retired_b_ref);
        AURRY_EXPECT_FALSE(q_b_dropped.has_value());

        // epoch 变更 + 重新物化同一 SQL 获得唯一单调新表名，旧 Pin 仍可读直至释放
        auto pin_old_res = engine->ensure_prefix_memo_pinned_sync(sql_a);
        AURRY_EXPECT_TRUE(pin_old_res.has_value());
        if (!pin_old_res.has_value()) return;
        PrefixMemoPin pin_old = std::move(pin_old_res.value());
        const std::string old_ref = pin_old.relation();

        AURRY_EXPECT_TRUE(engine->execute_ddl("CREATE TABLE memo_pin_bump (x INT);").has_value());
        auto pin_new_res = engine->ensure_prefix_memo_pinned_sync(sql_a);
        AURRY_EXPECT_TRUE(pin_new_res.has_value());
        if (!pin_new_res.has_value()) return;
        PrefixMemoPin pin_new = std::move(pin_new_res.value());
        AURRY_EXPECT_TRUE(old_ref != pin_new.relation());

        // 旧世代被 Pin 表仍可读，新表也可读
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + old_ref).has_value());
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + pin_new.relation()).has_value());
        pin_old.reset();
        AURRY_EXPECT_FALSE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + old_ref).has_value());
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + pin_new.relation()).has_value());
    }

    // 2. 内存压力增量 LRU 驱逐：仅逐个淘汰最旧未 Pin 条目，全部被 Pin 时保持完整
    {
        EngineConfig low_mem_cfg;
        low_mem_cfg.memory_limit = "32MB"; // 25% 阈值 = 8MB
        auto engine = create_duckdb_engine(low_mem_cfg);
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE mem_press_src AS "
            "SELECT i::BIGINT AS id, repeat('X', 64) AS payload "
            "FROM range(120000) t(i);").has_value());

        auto pin_keep_res = engine->ensure_prefix_memo_pinned_sync(
            "SELECT id, payload FROM mem_press_src WHERE id < 60000");
        AURRY_EXPECT_TRUE(pin_keep_res.has_value());
        if (!pin_keep_res.has_value()) return;
        PrefixMemoPin pin_keep = std::move(pin_keep_res.value());

        // 写入 2 个未 Pin 的大记忆表触发 >8MB 内存压力
        const std::string unpinned_1 = "SELECT id, payload FROM mem_press_src WHERE id >= 10000 AND id < 90000";
        const std::string unpinned_2 = "SELECT id, payload FROM mem_press_src WHERE id >= 20000 AND id < 100000";
        AURRY_EXPECT_TRUE(engine->ensure_prefix_memo_sync(unpinned_1).has_value());
        AURRY_EXPECT_TRUE(engine->ensure_prefix_memo_sync(unpinned_2).has_value());

        // 再写入一个新记忆表（触发 25% 内存压力检查）
        auto pin_new_res = engine->ensure_prefix_memo_pinned_sync(
            "SELECT id, payload FROM mem_press_src WHERE id >= 30000 AND id < 110000");
        AURRY_EXPECT_TRUE(pin_new_res.has_value());
        if (!pin_new_res.has_value()) return;
        PrefixMemoPin pin_new = std::move(pin_new_res.value());

        // 被 Pin 的表绝不可被内存压力误删
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + pin_keep.relation()).has_value());
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT COUNT(*)::BIGINT FROM " + pin_new.relation()).has_value());
    }

    // 3. 高并发压力测试：Interactive / Profile / Sql 三泳道并发读取被 Pin 的 __aurry_memo，
    //    同时另一线程持续触发 LRU 驱逐、epoch 递增与 clear_prefix_memos()
    {
        auto engine = create_duckdb_engine();
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE stress_src AS "
            "SELECT i::BIGINT AS id, (i % 10)::INT AS bucket, (i * 3)::BIGINT AS score "
            "FROM range(5000) t(i);").has_value());

        std::atomic<bool> stop{false};
        std::atomic<int> churn_ops{0};
        std::thread churn_thread([&]() {
            int iter = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                const int mod = iter % 5;
                if (mod == 0) {
                    engine->clear_prefix_memos();
                } else if (mod == 1) {
                    (void)engine->execute_ddl(
                        "CREATE OR REPLACE TABLE stress_epoch_t AS SELECT " + std::to_string(iter) + " AS v;");
                } else {
                    (void)engine->ensure_prefix_memo_sync(
                        "SELECT id, score FROM stress_src WHERE id < " + std::to_string(500 + (iter % 20) * 100));
                }
                ++iter;
                churn_ops.fetch_add(1, std::memory_order_relaxed);
            }
        });

        int successful_rounds = 0;
        for (int round = 0; round < 18; ++round) {
            const std::string target_sql =
                "SELECT id, bucket, score FROM stress_src WHERE bucket = " + std::to_string(round % 10);
            Result<PrefixMemoPin> pin_res = Error::make(ErrorCode::Cancelled, "init");
            if (round % 2 == 0) {
                pin_res = engine->ensure_prefix_memo_pinned_sync(target_sql);
            } else {
                std::promise<Result<PrefixMemoPin>> pm;
                auto fm = pm.get_future();
                (void)engine->submit_ensure_prefix_memo_pinned(
                    "stress_memo_grp", target_sql,
                    [&pm](Result<PrefixMemoPin> r) { pm.set_value(std::move(r)); });
                AURRY_EXPECT_TRUE(fm.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
                pin_res = fm.get();
            }

            if (!pin_res.has_value()) {
                // 物化期间若恰逢 churn_thread 递增 epoch，允许 Cancelled，绝不允许其他错误
                AURRY_EXPECT_EQ(static_cast<int>(pin_res.error().code),
                                static_cast<int>(ErrorCode::Cancelled));
                continue;
            }

            PrefixMemoPin pin = std::move(pin_res.value());
            const std::string q_memo = "SELECT COUNT(*)::BIGINT AS c FROM " + pin.relation();

            std::promise<Result<QueryPage>> p1;
            std::promise<Result<QueryResultTable>> p2, p3;
            auto f1 = p1.get_future();
            auto f2 = p2.get_future();
            auto f3 = p3.get_future();

            (void)engine->submit_page(
                QueryLane::Interactive, "stress_r1_" + std::to_string(round), q_memo, 0, 10, false,
                [&p1](Result<QueryPage> r) { p1.set_value(std::move(r)); });
            (void)engine->submit_query(
                QueryLane::Profile, "stress_r2_" + std::to_string(round), q_memo, 10,
                [&p2](Result<QueryResultTable> r) { p2.set_value(std::move(r)); });
            (void)engine->submit_query(
                QueryLane::Sql, "stress_r3_" + std::to_string(round), q_memo, 10,
                [&p3](Result<QueryResultTable> r) { p3.set_value(std::move(r)); });

            AURRY_EXPECT_TRUE(f1.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            AURRY_EXPECT_TRUE(f2.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            AURRY_EXPECT_TRUE(f3.wait_for(std::chrono::seconds(5)) == std::future_status::ready);

            auto r1 = f1.get();
            auto r2 = f2.get();
            auto r3 = f3.get();
            // 持有 Pin 期间，任何泳道绝不可出现 Catalog/表不存在错误
            AURRY_EXPECT_TRUE(r1.has_value());
            AURRY_EXPECT_TRUE(r2.has_value());
            AURRY_EXPECT_TRUE(r3.has_value());
            if (r1.has_value() && r2.has_value() && r3.has_value()) {
                AURRY_EXPECT_EQ(r1->rows[0][0].text, std::string("500"));
                AURRY_EXPECT_EQ(r2->rows[0][0].text, std::string("500"));
                AURRY_EXPECT_EQ(r3->rows[0][0].text, std::string("500"));
                ++successful_rounds;
            }
            // Pin 在作用域末尾释放，触发延迟 DROP
        }

        stop.store(true, std::memory_order_relaxed);
        churn_thread.join();
        AURRY_EXPECT_TRUE(churn_ops.load() > 0);
        AURRY_EXPECT_TRUE(successful_rounds > 0);
    }
}

void test_ast_sql_classification_and_multistatement_writes(const std::string& tmp_dir) {
    auto engine = create_duckdb_engine();
    const std::string ws_path = (fs::path(tmp_dir) / "ast_classify.aurrydb").string();
    AURRY_EXPECT_TRUE(engine->save_as(ws_path).has_value());
    AURRY_EXPECT_FALSE(engine->workspace_info().dirty);

    auto reset_clean = [&]() {
        AURRY_EXPECT_TRUE(engine->save_as(ws_path).has_value());
        AURRY_EXPECT_FALSE(engine->workspace_info().dirty);
    };

    // 1. 纯只读语句（含多语句 SELECT、WITH、EXPLAIN SELECT）不置 dirty 且不递增 mutation_epoch
    {
        const uint64_t ep0 = engine->mutation_epoch();
        AURRY_EXPECT_TRUE(engine->execute_sync("SELECT 1; WITH c AS (SELECT 2 AS v) SELECT * FROM c;").has_value());
        AURRY_EXPECT_TRUE(engine->execute_sync("EXPLAIN SELECT 1;").has_value());

        std::promise<Result<QueryResultTable>> p_ro;
        auto f_ro = p_ro.get_future();
        (void)engine->submit_query(
            QueryLane::Sql, "ast_ro", "SELECT 1; SELECT 2;", 10,
            [&p_ro](Result<QueryResultTable> r) { p_ro.set_value(std::move(r)); });
        AURRY_EXPECT_TRUE(f_ro.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        AURRY_EXPECT_TRUE(f_ro.get().has_value());

        auto s_ro = engine->stream_query(
            "WITH x AS (SELECT 42 AS a) SELECT * FROM x;",
            [](const std::vector<ColumnSchema>&) { return Result<void>::ok(); },
            [](const std::vector<std::vector<CellValue>>&) { return Result<void>::ok(); });
        AURRY_EXPECT_TRUE(s_ro.has_value());

        AURRY_EXPECT_FALSE(engine->workspace_info().dirty);
        AURRY_EXPECT_EQ(engine->mutation_epoch(), ep0);
    }

    // 2. execute_sync：以 SELECT / WITH 开头的多语句写脚本（CREATE / INSERT / UPDATE / DELETE / DROP）
    {
        const std::vector<std::string> write_scripts = {
            "SELECT 1; CREATE TABLE ast_t1 (id INT, name VARCHAR);",
            "WITH seed AS (SELECT 10 AS v) SELECT * FROM seed; INSERT INTO ast_t1 VALUES (10, 'a'), (20, 'b');",
            "SELECT * FROM ast_t1; UPDATE ast_t1 SET name = 'updated' WHERE id = 10;",
            "WITH f AS (SELECT 20 AS v) SELECT * FROM f; DELETE FROM ast_t1 WHERE id = 20;",
            "SELECT COUNT(*) FROM ast_t1; DROP TABLE ast_t1;"
        };
        for (const auto& script : write_scripts) {
            reset_clean();
            const uint64_t ep = engine->mutation_epoch();
            auto res = engine->execute_sync(script);
            AURRY_EXPECT_TRUE(res.has_value());
            AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
            AURRY_EXPECT_TRUE(engine->mutation_epoch() > ep);
        }
    }

    // 3. submit_query（异步）：以 SELECT / WITH 开头的多语句写脚本正确置 dirty + 递增 epoch
    {
        const std::vector<std::string> async_scripts = {
            "SELECT 1; CREATE TABLE ast_async_t (id INT);",
            "WITH c AS (SELECT 7 AS v) SELECT * FROM c; INSERT INTO ast_async_t VALUES (7);",
            "SELECT 1; UPDATE ast_async_t SET id = 8 WHERE id = 7;",
            "WITH c AS (SELECT 8 AS v) SELECT * FROM c; DELETE FROM ast_async_t WHERE id = 8;",
            "SELECT 1; DROP TABLE ast_async_t;"
        };
        for (size_t i = 0; i < async_scripts.size(); ++i) {
            reset_clean();
            const uint64_t ep = engine->mutation_epoch();
            std::promise<Result<QueryResultTable>> p;
            auto f = p.get_future();
            (void)engine->submit_query(
                QueryLane::Sql, "ast_async_" + std::to_string(i), async_scripts[i], 100,
                [&p](Result<QueryResultTable> r) { p.set_value(std::move(r)); });
            AURRY_EXPECT_TRUE(f.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
            auto res = f.get();
            AURRY_EXPECT_TRUE(res.has_value());
            AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
            AURRY_EXPECT_TRUE(engine->mutation_epoch() > ep);
        }
    }

    // 4. stream_query：以 SELECT / WITH 开头的多语句写脚本正确置 dirty + 递增 epoch
    {
        reset_clean();
        const uint64_t ep1 = engine->mutation_epoch();
        auto sr1 = engine->stream_query(
            "SELECT 1; CREATE TABLE ast_stream_t (id INT); INSERT INTO ast_stream_t VALUES (1);",
            [](const std::vector<ColumnSchema>&) { return Result<void>::ok(); },
            [](const std::vector<std::vector<CellValue>>&) { return Result<void>::ok(); });
        AURRY_EXPECT_TRUE(sr1.has_value());
        AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
        AURRY_EXPECT_TRUE(engine->mutation_epoch() > ep1);

        reset_clean();
        const uint64_t ep2 = engine->mutation_epoch();
        auto sr2 = engine->stream_query(
            "WITH c AS (SELECT 1) SELECT * FROM c; DROP TABLE ast_stream_t;",
            [](const std::vector<ColumnSchema>&) { return Result<void>::ok(); },
            [](const std::vector<std::vector<CellValue>>&) { return Result<void>::ok(); });
        AURRY_EXPECT_TRUE(sr2.has_value());
        AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
        AURRY_EXPECT_TRUE(engine->mutation_epoch() > ep2);
    }

    // 5. 多语句写脚本中途失败时保守调用 mark_dirty() 使过期 memo 自动失效
    {
        reset_clean();
        const std::string memo_sql = "SELECT 123 AS v";
        AURRY_EXPECT_TRUE(engine->ensure_prefix_memo_sync(memo_sql).has_value());
        AURRY_EXPECT_TRUE(engine->lookup_prefix_memo(memo_sql).has_value());
        const uint64_t ep = engine->mutation_epoch();

        auto partial = engine->execute_sync(
            "SELECT 1; CREATE TABLE ast_partial_t (id INT); SELECT * FROM definitely_missing_table_xyz;");
        AURRY_EXPECT_FALSE(partial.has_value());
        AURRY_EXPECT_TRUE(engine->workspace_info().dirty);
        AURRY_EXPECT_TRUE(engine->mutation_epoch() > ep);
        AURRY_EXPECT_FALSE(engine->lookup_prefix_memo(memo_sql).has_value());
    }

    // 6. 并发 submit_query 跨多泳道写脚本通过 write_mutex_ 严格串行化
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl("CREATE TABLE ast_serial_t (k INT);").has_value());
        constexpr int kWrites = 20;
        std::vector<std::promise<Result<QueryResultTable>>> promises(kWrites);
        std::vector<std::future<Result<QueryResultTable>>> futures;
        futures.reserve(kWrites);
        const QueryLane lanes[4] = {
            QueryLane::Interactive, QueryLane::Profile, QueryLane::Sql, QueryLane::CatalogIo};

        for (int i = 0; i < kWrites; ++i) {
            futures.push_back(promises[static_cast<size_t>(i)].get_future());
            const std::string sql =
                "WITH w AS (SELECT " + std::to_string(i) + " AS n) SELECT * FROM w; "
                "INSERT INTO ast_serial_t VALUES (" + std::to_string(i) + ");";
            (void)engine->submit_query(
                lanes[i % 4], "ast_serial_" + std::to_string(i), sql, 10,
                [&promises, i](Result<QueryResultTable> r) {
                    promises[static_cast<size_t>(i)].set_value(std::move(r));
                });
        }
        for (int i = 0; i < kWrites; ++i) {
            AURRY_EXPECT_TRUE(futures[static_cast<size_t>(i)].wait_for(std::chrono::seconds(5)) ==
                              std::future_status::ready);
            auto r = futures[static_cast<size_t>(i)].get();
            AURRY_EXPECT_TRUE(r.has_value());
        }
        auto cnt = engine->execute_sync("SELECT COUNT(*)::BIGINT FROM ast_serial_t");
        AURRY_EXPECT_TRUE(cnt.has_value());
        if (cnt.has_value() && !cnt->rows.empty()) {
            AURRY_EXPECT_EQ(cnt->rows[0][0].text, std::to_string(kWrites));
        }
    }
}

// ============================================================================
// 13. 1M+ 行 CTE/过滤流水线自适应草图 + 行数提示门控 + 折叠极值验证
// ============================================================================
void test_adaptive_sketch_on_1m_pipeline() {
    EngineConfig cfg;
    cfg.memory_limit = "2GB";
    cfg.threads = 4;
    auto engine = create_duckdb_engine(cfg);
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE pipe_src_1m2 AS "
        "SELECT "
        "  i::BIGINT AS id, "
        "  ((i % 100000) * 0.25)::DOUBLE AS amount, "
        "  'SKU_' || (i % 40000)::VARCHAR AS high_cat, "
        "  'GRP_' || (i % 5)::VARCHAR AS low_cat "
        "FROM range(1200000) t(i);"
    ).has_value());

    const std::string cte_sql =
        "WITH filtered AS ("
        "  SELECT id, amount, high_cat, low_cat FROM pipe_src_1m2 WHERE id >= 100000"
        ") SELECT * FROM filtered";

    // 1. 1.1M 行 CTE 流水线（无行数提示）：自动启用 HLL 与 APPROX_TOP_K
    const auto t0 = std::chrono::steady_clock::now();
    auto brief = engine->profile_columns_brief(cte_sql, 16);
    const double brief_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    AURRY_EXPECT_TRUE(brief.has_value());
    if (brief.has_value()) {
        AURRY_EXPECT_EQ(brief->size(), static_cast<size_t>(4));
        AURRY_EXPECT_TRUE((*brief)[0].is_approximate);
        AURRY_EXPECT_EQ((*brief)[0].total_count, int64_t{1100000});
        AURRY_EXPECT_EQ((*brief)[1].bins.size(), static_cast<size_t>(16));
        int64_t hsum = 0;
        for (const auto& b : (*brief)[1].bins) hsum += b.count;
        AURRY_EXPECT_EQ(hsum, int64_t{1100000});
        AURRY_EXPECT_TRUE((*brief)[2].is_approximate);
        AURRY_EXPECT_FALSE((*brief)[2].bins.empty());
        AURRY_EXPECT_FALSE((*brief)[3].bins.empty());
        std::cout << "[profiler] 1.1M 行 CTE 流水线 Brief 画像: " << brief_ms << " ms\n";
    }

    // 2. 1.1M 行 CTE 流水线 Full 画像（数值列）：启用 T-Digest + HISTOGRAM
    const auto t1 = std::chrono::steady_clock::now();
    auto full_amt = engine->profile_column_full(cte_sql, "amount", 10);
    const double full_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    AURRY_EXPECT_TRUE(full_amt.has_value());
    if (full_amt.has_value()) {
        AURRY_EXPECT_TRUE(full_amt->is_approximate);
        AURRY_EXPECT_EQ(full_amt->total_count, int64_t{1100000});
        AURRY_EXPECT_TRUE(full_amt->p05.has_value() && full_amt->p25.has_value() &&
                          full_amt->median.has_value() && full_amt->p75.has_value() &&
                          full_amt->p95.has_value());
        AURRY_EXPECT_TRUE(*full_amt->p05 < *full_amt->p25 && *full_amt->p25 < *full_amt->median &&
                          *full_amt->median < *full_amt->p75 && *full_amt->p75 < *full_amt->p95);
        AURRY_EXPECT_EQ(full_amt->histogram.size(), static_cast<size_t>(20));
        int64_t fsum = 0;
        for (const auto& b : full_amt->histogram) fsum += b.count;
        AURRY_EXPECT_EQ(fsum, int64_t{1100000});
        std::cout << "[profiler] 1.1M 行 CTE 流水线 Full 画像: " << full_ms << " ms\n";
    }

    // 3. 唯一连续数值列折叠 MAX(q, 3)/MIN(q, 3) 极值验证（零额外 ext_sql 扫描）
    auto full_id = engine->profile_column_full(
        "SELECT i::BIGINT AS id FROM range(100) t(i)", "id", 10, int64_t{100});
    AURRY_EXPECT_TRUE(full_id.has_value());
    if (full_id.has_value()) {
        AURRY_EXPECT_FALSE(full_id->is_approximate);
        AURRY_EXPECT_EQ(full_id->distinct_count, int64_t{100});
        AURRY_EXPECT_EQ(full_id->top_values.size(), static_cast<size_t>(6));
        if (full_id->top_values.size() == 6) {
            AURRY_EXPECT_EQ(full_id->top_values[0].value_text, std::string("99"));
            AURRY_EXPECT_EQ(full_id->top_values[1].value_text, std::string("98"));
            AURRY_EXPECT_EQ(full_id->top_values[2].value_text, std::string("97"));
            AURRY_EXPECT_EQ(full_id->top_values[3].value_text, std::string("0"));
            AURRY_EXPECT_EQ(full_id->top_values[4].value_text, std::string("1"));
            AURRY_EXPECT_EQ(full_id->top_values[5].value_text, std::string("2"));
        }
    }

    // 4. 已知小行数提示 (<500K) 在非基表 CTE 上保持精确模式；无提示时启用草图
    const std::string small_cte =
        "WITH s AS (SELECT i::BIGINT AS id, (i * 1.5)::DOUBLE AS v FROM range(500) t(i)) "
        "SELECT * FROM s";
    auto small_exact = engine->profile_columns_brief(small_cte, 8, int64_t{500});
    AURRY_EXPECT_TRUE(small_exact.has_value());
    if (small_exact.has_value()) {
        AURRY_EXPECT_EQ(small_exact->size(), static_cast<size_t>(2));
        AURRY_EXPECT_FALSE((*small_exact)[0].is_approximate);
        AURRY_EXPECT_EQ((*small_exact)[0].distinct_count, int64_t{500});
    }
    auto small_no_hint = engine->profile_columns_brief(small_cte, 8);
    AURRY_EXPECT_TRUE(small_no_hint.has_value());
    if (small_no_hint.has_value()) {
        AURRY_EXPECT_TRUE((*small_no_hint)[0].is_approximate);
    }
}

// ============================================================================
// 14. 100+ 宽表（混合数值与高基数文本列）分批合并扫描验证
// ============================================================================
void test_wide_table_100plus_columns() {
    EngineConfig cfg;
    cfg.memory_limit = "2GB";
    cfg.threads = 4;
    auto engine = create_duckdb_engine(cfg);
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    constexpr int kNumPairs = 52; // 104 列（52 数值 + 52 高基数文本）
    std::string ddl = "CREATE TABLE wide_104_t AS SELECT ";
    for (int i = 0; i < kNumPairs; ++i) {
        if (i > 0) ddl += ", ";
        ddl += "((r + " + std::to_string(i) + ") * 1.25)::DOUBLE AS n_" + std::to_string(i) + ", ";
        ddl += "'T" + std::to_string(i) + "_' || (r % 900)::VARCHAR AS t_" + std::to_string(i);
    }
    ddl += " FROM range(1000) tbl(r);";
    AURRY_EXPECT_TRUE(engine->execute_ddl(ddl).has_value());

    auto brief = engine->profile_columns_brief("SELECT * FROM wide_104_t", 120);
    AURRY_EXPECT_TRUE(brief.has_value());
    if (brief.has_value()) {
        AURRY_EXPECT_EQ(brief->size(), static_cast<size_t>(kNumPairs * 2));
        for (size_t idx = 0; idx < brief->size(); ++idx) {
            const auto& p = (*brief)[idx];
            AURRY_EXPECT_EQ(p.total_count, int64_t{1000});
            AURRY_EXPECT_FALSE(p.bins.empty());
            if (idx % 2 == 0) {
                AURRY_EXPECT_EQ(p.bins.size(), static_cast<size_t>(16));
                int64_t sum = 0;
                for (const auto& b : p.bins) sum += b.count;
                AURRY_EXPECT_EQ(sum, int64_t{1000});
            }
        }
    }

    // 同步验证流式 2 阶段画像（使用共享 Pass 1 助手）覆盖全部 104 列
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    std::unordered_map<std::string, ColumnBriefProfile> streamed;
    (void)engine->submit_profile_columns_brief_stream(
        "wide_stream", "SELECT * FROM wide_104_t", {0, 1, 2, 3}, 120,
        [&](std::vector<ColumnBriefProfile> batch, bool is_final) {
            std::lock_guard<std::mutex> lk(mu);
            for (auto& p : batch) {
                streamed[p.column_name] = std::move(p);
            }
            if (is_final) {
                done = true;
                cv.notify_all();
            }
        },
        [&](Error) {
            std::lock_guard<std::mutex> lk(mu);
            done = true;
            cv.notify_all();
        },
        int64_t{1000});
    {
        std::unique_lock<std::mutex> lk(mu);
        AURRY_EXPECT_TRUE(cv.wait_for(lk, std::chrono::seconds(10), [&]() { return done; }));
    }
    AURRY_EXPECT_EQ(streamed.size(), static_cast<size_t>(kNumPairs * 2));
    for (const auto& [name, p] : streamed) {
        (void)name;
        AURRY_EXPECT_EQ(p.total_count, int64_t{1000});
        AURRY_EXPECT_FALSE(p.bins.empty());
    }
}

// ============================================================================
// 15. TIME / TIME_TZ / TIME_NS 直方图分箱与标签格式验证
// ============================================================================
void test_time_types_histograms() {
    EngineConfig cfg;
    auto engine = create_duckdb_engine(cfg);
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE time_types_t AS "
        "SELECT "
        "  CASE WHEN i < 24 THEN make_time(i, (i * 2) % 60, (i * 3) % 60) ELSE NULL END AS t_plain, "
        "  CASE WHEN i < 24 THEN CAST(make_time(i, (i * 2) % 60, (i * 3) % 60)::VARCHAR || '+00' AS TIMETZ) ELSE NULL END AS t_tz, "
        "  CASE WHEN i < 24 THEN CAST(make_time(i, (i * 2) % 60, (i * 3) % 60) AS TIME_NS) ELSE NULL END AS t_ns "
        "FROM range(26) tbl(i);"
    ).has_value());

    auto is_valid_time_edge = [](const std::string& s) -> bool {
        if (s.size() != 8 || s[2] != ':' || s[5] != ':') return false;
        for (size_t i : {size_t{0}, size_t{1}, size_t{3}, size_t{4}, size_t{6}, size_t{7}}) {
            if (s[i] < '0' || s[i] > '9') return false;
        }
        const int h = (s[0] - '0') * 10 + (s[1] - '0');
        const int m = (s[3] - '0') * 10 + (s[4] - '0');
        const int sec = (s[6] - '0') * 10 + (s[7] - '0');
        return h >= 0 && h <= 24 && m >= 0 && m <= 59 && sec >= 0 && sec <= 59;
    };

    auto brief = engine->profile_columns_brief("SELECT * FROM time_types_t", 8);
    AURRY_EXPECT_TRUE(brief.has_value());
    if (brief.has_value()) {
        AURRY_EXPECT_EQ(brief->size(), static_cast<size_t>(3));
        for (const auto& p : *brief) {
            AURRY_EXPECT_EQ(p.total_count, int64_t{26});
            AURRY_EXPECT_EQ(p.null_count, int64_t{2});
            AURRY_EXPECT_EQ(p.bins.size(), static_cast<size_t>(16));
            int64_t sum = 0;
            for (const auto& b : p.bins) {
                sum += b.count;
                AURRY_EXPECT_TRUE(is_valid_time_edge(b.min_val));
                AURRY_EXPECT_TRUE(is_valid_time_edge(b.max_val));
                AURRY_EXPECT_EQ(b.label, b.min_val + " ~ " + b.max_val);
            }
            AURRY_EXPECT_EQ(sum, int64_t{24});
        }
    }

    for (const char* col : {"t_plain", "t_tz", "t_ns"}) {
        auto full = engine->profile_column_full("SELECT * FROM time_types_t", col, 10);
        AURRY_EXPECT_TRUE(full.has_value());
        if (full.has_value()) {
            AURRY_EXPECT_EQ(full->non_null_count, int64_t{24});
            AURRY_EXPECT_EQ(full->null_count, int64_t{2});
            AURRY_EXPECT_EQ(full->histogram.size(), static_cast<size_t>(20));
            int64_t sum = 0;
            for (const auto& b : full->histogram) {
                sum += b.count;
                AURRY_EXPECT_TRUE(is_valid_time_edge(b.min_val));
                AURRY_EXPECT_TRUE(is_valid_time_edge(b.max_val));
            }
            AURRY_EXPECT_EQ(sum, int64_t{24});
            // 24 个唯一时间值 + 2 个 NULL -> 折叠极值应返回 6 条极值 + 1 条 NULL
            AURRY_EXPECT_EQ(full->top_values.size(), static_cast<size_t>(7));
        }
    }
}

// ============================================================================
// 16. populate_histogram_from_map 稀疏直方图 MAP 键索引映射单元测试
// ============================================================================
void test_sparse_histogram_map_mapping() {
    // 1. 直接单元测试：仅包含稀疏键 10.0(bin 0)、60.0(bin 5)、160.0(bin 15)，省略所有中间空桶
    auto bins = aurry::engine_internal::populate_sparse_histogram_map_for_test(
        {{10.0, 5}, {60.0, 3}, {160.0, 7}}, 0.0, 160.0, 16);
    AURRY_EXPECT_EQ(bins.size(), static_cast<size_t>(16));
    for (size_t i = 0; i < bins.size(); ++i) {
        if (i == 0) {
            AURRY_EXPECT_EQ(bins[i].count, int64_t{5});
        } else if (i == 5) {
            AURRY_EXPECT_EQ(bins[i].count, int64_t{3});
        } else if (i == 15) {
            AURRY_EXPECT_EQ(bins[i].count, int64_t{7});
        } else {
            AURRY_EXPECT_EQ(bins[i].count, int64_t{0});
        }
    }

    // 2. 端到端稀疏分布 SQL 验证
    EngineConfig cfg;
    auto engine = create_duckdb_engine(cfg);
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    AURRY_EXPECT_TRUE(engine->execute_ddl(
        "CREATE TABLE sparse_hist_t (v DOUBLE); "
        "INSERT INTO sparse_hist_t VALUES (0.0), (1.0), (55.0), (159.0), (160.0);"
    ).has_value());
    auto brief = engine->profile_columns_brief("SELECT * FROM sparse_hist_t", 4);
    AURRY_EXPECT_TRUE(brief.has_value());
    if (brief.has_value() && !brief->empty()) {
        const auto& h = (*brief)[0].bins;
        AURRY_EXPECT_EQ(h.size(), static_cast<size_t>(16));
        AURRY_EXPECT_EQ(h[0].count, int64_t{2});
        AURRY_EXPECT_EQ(h[5].count, int64_t{1});
        AURRY_EXPECT_EQ(h[15].count, int64_t{2});
        for (size_t i = 0; i < h.size(); ++i) {
            if (i != 0 && i != 5 && i != 15) {
                AURRY_EXPECT_EQ(h[i].count, int64_t{0});
            }
        }
    }
}

// ============================================================================
// 14. 区域无关解析、未展平块向量化格式化、非 ASOF 区间关联扇出预检与 EXPLAIN 边界清洗
// ============================================================================
void test_locale_chunk_formatting_range_join_and_explain_sanitize() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    // 14.1 非 C 区域设置下 DECIMAL / HUGEINT numeric_hint 解析必须保持点号格式
    {
        const char* prev_c_loc = std::setlocale(LC_NUMERIC, nullptr);
        const std::string saved_c_loc = prev_c_loc ? prev_c_loc : "C";
        struct LocaleGuard {
            std::string loc;
            ~LocaleGuard() { std::setlocale(LC_NUMERIC, loc.c_str()); }
        } guard{saved_c_loc};

        static constexpr const char* kCommaLocales[] = {
            "de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8",
        };
        for (const char* loc : kCommaLocales) {
            if (std::setlocale(LC_NUMERIC, loc) != nullptr) {
                break;
            }
        }

        auto r = engine->execute_sync(
            "SELECT CAST('1234.5678' AS DECIMAL(18,4)) AS dec_v, "
            "CAST('98765432101234567890' AS HUGEINT) AS huge_v, "
            "CAST(3.25 AS DOUBLE) AS dbl_v");
        AURRY_EXPECT_TRUE(r.has_value());
        if (r.has_value() && !r->rows.empty()) {
            AURRY_EXPECT_EQ(r->rows[0][0].text, std::string("1234.5678"));
            AURRY_EXPECT_TRUE(r->rows[0][0].numeric_hint.has_value());
            if (r->rows[0][0].numeric_hint.has_value()) {
                AURRY_EXPECT_TRUE(approx_eq(*r->rows[0][0].numeric_hint, 1234.5678, 1e-6));
            }
            AURRY_EXPECT_EQ(r->rows[0][1].text, std::string("98765432101234567890"));
            AURRY_EXPECT_TRUE(r->rows[0][1].numeric_hint.has_value());
            AURRY_EXPECT_EQ(r->rows[0][2].text, std::string("3.25"));
            AURRY_EXPECT_TRUE(r->rows[0][2].numeric_hint.has_value());
            if (r->rows[0][2].numeric_hint.has_value()) {
                AURRY_EXPECT_TRUE(approx_eq(*r->rows[0][2].numeric_hint, 3.25, 1e-9));
            }
        }
    }

    // 14.2 常量向量与字典/筛选向量（未调用 Flatten）上的 FLOAT/DOUBLE/特殊浮点与多精度 TIMESTAMP 格式化
    {
        auto r = engine->execute_sync(
            "SELECT "
            "  1.5::FLOAT AS f_const, "
            "  CAST('-0.0' AS DOUBLE) AS d_negzero, "
            "  'nan'::DOUBLE AS d_nan, "
            "  'inf'::DOUBLE AS d_inf, "
            "  '-inf'::DOUBLE AS d_ninf, "
            "  TIMESTAMP_S '2025-03-14 09:30:45' AS ts_s, "
            "  TIMESTAMP_MS '2025-03-14 09:30:45.123' AS ts_ms, "
            "  TIMESTAMP_NS '2025-03-14 09:30:45.123456789' AS ts_ns, "
            "  TIMESTAMPTZ '2025-03-14 09:30:45+00' AS ts_tz "
            "FROM range(6) t(i) WHERE i % 2 = 0",
            100);
        AURRY_EXPECT_TRUE(r.has_value());
        if (r.has_value()) {
            AURRY_EXPECT_EQ(r->rows.size(), static_cast<size_t>(3));
            for (const auto& row : r->rows) {
                AURRY_EXPECT_EQ(row[0].text, std::string("1.5"));
                AURRY_EXPECT_TRUE(row[0].numeric_hint.has_value());
                AURRY_EXPECT_TRUE(row[1].text.starts_with("-0"));
                AURRY_EXPECT_EQ(row[2].text, std::string("nan"));
                AURRY_EXPECT_FALSE(row[2].numeric_hint.has_value());
                AURRY_EXPECT_EQ(row[3].text, std::string("inf"));
                AURRY_EXPECT_FALSE(row[3].numeric_hint.has_value());
                AURRY_EXPECT_EQ(row[4].text, std::string("-inf"));
                AURRY_EXPECT_FALSE(row[4].numeric_hint.has_value());
                AURRY_EXPECT_EQ(row[5].text, std::string("2025-03-14 09:30:45"));
                AURRY_EXPECT_EQ(row[6].text, std::string("2025-03-14 09:30:45.123"));
                AURRY_EXPECT_EQ(row[7].text, std::string("2025-03-14 09:30:45.123456789"));
                AURRY_EXPECT_TRUE(row[8].text.find("2025-03-14") != std::string::npos);
            }
        }

        // 流式接口 stream_query 同样在不调用 Flatten 的情况下正确处理筛选后的向量
        int64_t streamed = 0;
        auto sr = engine->stream_query(
            "SELECT i::FLOAT * 0.5 AS fv, TIMESTAMP_MS '2025-01-01 00:00:00.250' AS tms "
            "FROM range(20) t(i) WHERE i % 3 = 0",
            nullptr,
            [&](const std::vector<std::vector<CellValue>>& rows) -> Result<void> {
                for (const auto& row : rows) {
                    AURRY_EXPECT_EQ(row[1].text, std::string("2025-01-01 00:00:00.25"));
                    ++streamed;
                }
                return Result<void>::ok();
            });
        AURRY_EXPECT_TRUE(sr.has_value());
        AURRY_EXPECT_EQ(streamed, int64_t{7});
    }

    // 14.3 非 ASOF 区间/不等式关联必须报告真实扇出预警，仅 AsofLeft/AsofInner 走 ASOF 零扇出路径
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE rj_l (grp INT, ts INT);"
            "INSERT INTO rj_l VALUES (1, 10), (1, 20), (1, 30);"
            "CREATE TABLE rj_r (grp INT, ts INT, ts_hi INT);"
            "INSERT INTO rj_r VALUES (1, 5, 25), (1, 10, 35), (1, 15, 40);"
        ).has_value());

        const std::vector<JoinKeyPair> ineq_keys = {
            JoinKeyPair{"grp", "grp", false, JoinOp::Eq},
            JoinKeyPair{"ts", "ts", false, JoinOp::Gte},
        };

        // LEFT JOIN 带单个 >= 不等式：ts=10 匹配 2 行，ts=20 匹配 3 行，ts=30 匹配 3 行 -> 共 8 行，扇出 8/3 ≈ 2.67
        auto left_rep = engine->analyze_join("SELECT * FROM rj_l", "rj_r", ineq_keys, JoinType::Left);
        AURRY_EXPECT_TRUE(left_rep.has_value());
        if (left_rep.has_value()) {
            AURRY_EXPECT_EQ(left_rep->left_rows, int64_t{3});
            AURRY_EXPECT_EQ(left_rep->right_rows, int64_t{3});
            AURRY_EXPECT_EQ(left_rep->left_matched_rows, int64_t{3});
            AURRY_EXPECT_EQ(left_rep->estimated_output_rows, int64_t{8});
            AURRY_EXPECT_TRUE(left_rep->fanout_ratio > 2.5);
            AURRY_EXPECT_TRUE(left_rep->has_fanout_warning);
            AURRY_EXPECT_FALSE(left_rep->warning_text.empty());
        }

        // INNER JOIN 同样报告真实扇出
        auto inner_rep = engine->analyze_join("SELECT * FROM rj_l", "rj_r", ineq_keys, JoinType::Inner);
        AURRY_EXPECT_TRUE(inner_rep.has_value());
        if (inner_rep.has_value()) {
            AURRY_EXPECT_EQ(inner_rep->estimated_output_rows, int64_t{8});
            AURRY_EXPECT_TRUE(inner_rep->has_fanout_warning);
        }

        // ASOF LEFT JOIN 才视为 ASOF 最近邻（无扇出预警）
        auto asof_rep = engine->analyze_join("SELECT * FROM rj_l", "rj_r", ineq_keys, JoinType::AsofLeft);
        AURRY_EXPECT_TRUE(asof_rep.has_value());
        if (asof_rep.has_value()) {
            AURRY_EXPECT_FALSE(asof_rep->has_fanout_warning);
            AURRY_EXPECT_TRUE(approx_eq(asof_rep->fanout_ratio, 1.0));
            AURRY_EXPECT_EQ(asof_rep->estimated_output_rows, int64_t{3});
        }

        // 双重区间条件（左列 ts 重复引用：ts >= r.ts AND ts <= r.ts_hi）
        const std::vector<JoinKeyPair> between_keys = {
            JoinKeyPair{"ts", "ts", false, JoinOp::Gte},
            JoinKeyPair{"ts", "ts_hi", false, JoinOp::Lte},
        };
        auto range_rep =
            engine->analyze_join("SELECT * FROM rj_l", "rj_r", between_keys, JoinType::Left);
        AURRY_EXPECT_TRUE(range_rep.has_value());
        if (range_rep.has_value()) {
            AURRY_EXPECT_EQ(range_rep->estimated_output_rows, int64_t{7});
            AURRY_EXPECT_TRUE(range_rep->has_fanout_warning);
        }

        // 大表区间关联走有界采样路径，必须在毫秒级返回并报扇出预警
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE rj_big_l AS SELECT i AS ts FROM range(2000) t(i);"
            "CREATE TABLE rj_big_r AS SELECT i AS ts FROM range(2000) t(i);"
        ).has_value());
        const auto t0 = std::chrono::steady_clock::now();
        auto big_rep = engine->analyze_join(
            "SELECT * FROM rj_big_l", "rj_big_r",
            {JoinKeyPair{"ts", "ts", false, JoinOp::Gte}}, JoinType::Inner);
        const auto ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                .count();
        AURRY_EXPECT_TRUE(big_rep.has_value());
        AURRY_EXPECT_TRUE(ms < 1000.0);
        if (big_rep.has_value()) {
            AURRY_EXPECT_TRUE(big_rep->has_fanout_warning);
            AURRY_EXPECT_TRUE(big_rep->fanout_ratio > 10.0);
        }
    }

    // 14.4 EXPLAIN 清洗仅在标识符边界剥离 main.，保留 domain.com / remain.csv / main.parquet 等内容
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(
            "CREATE TABLE domain_events (url VARCHAR, fname VARCHAR, val INT);"
            "INSERT INTO domain_events VALUES "
            "  ('domain.com', 'remain.csv', 1), "
            "  ('https://domain.com/main.parquet', 'main.parquet', 2);"
        ).has_value());

        auto exp = engine->explain_analyze(
            "SELECT * FROM domain_events "
            "WHERE url = 'domain.com' OR fname = 'remain.csv' OR fname = 'main.parquet'");
        AURRY_EXPECT_TRUE(exp.has_value());
        if (exp.has_value()) {
            std::string all_extra;
            auto collect = [&](auto&& self, const ExplainNode& node) -> void {
                if (!node.extra_info.empty()) {
                    all_extra += node.extra_info;
                    all_extra += "\n";
                }
                for (const auto& ch : node.children) {
                    self(self, ch);
                }
            };
            collect(collect, *exp);

            AURRY_EXPECT_TRUE(all_extra.find("domain.com") != std::string::npos);
            AURRY_EXPECT_TRUE(all_extra.find("remain.csv") != std::string::npos);
            AURRY_EXPECT_TRUE(all_extra.find("main.parquet") != std::string::npos);
            AURRY_EXPECT_TRUE(all_extra.find("memory.main.") == std::string::npos);
            AURRY_EXPECT_TRUE(all_extra.find("main.domain_events") == std::string::npos);
        }
    }
}


// ============================================================================
// 13. IRowAppender::append_blob 二进制保真测试（含空字节与非 UTF-8 字节）
// ============================================================================
void test_row_appender_blob() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());

    std::vector<ColumnSchema> cols = {
        {"id", "BIGINT", LogicalCategory::Integer, false, true},
        {"payload", "BLOB", LogicalCategory::Blob, true, false},
    };

    auto app_res = engine->create_appender("blob_stream_tbl", cols, true);
    AURRY_EXPECT_TRUE(app_res.has_value());
    if (!app_res.has_value()) return;

    const std::string raw_bin("\x00\x01\x7F\x80\xFE\xFF\x00\x42", 8);
    auto& app = *app_res.value();

    AURRY_EXPECT_TRUE(app.begin_row().has_value());
    AURRY_EXPECT_TRUE(app.append_int64(1).has_value());
    AURRY_EXPECT_TRUE(app.append_blob(raw_bin).has_value());
    AURRY_EXPECT_TRUE(app.end_row().has_value());

    AURRY_EXPECT_TRUE(app.begin_row().has_value());
    AURRY_EXPECT_TRUE(app.append_int64(2).has_value());
    AURRY_EXPECT_TRUE(app.append_null().has_value());
    AURRY_EXPECT_TRUE(app.end_row().has_value());

    AURRY_EXPECT_TRUE(app.begin_row().has_value());
    AURRY_EXPECT_TRUE(app.append_int64(3).has_value());
    AURRY_EXPECT_TRUE(app.append_blob(std::string_view{}).has_value());
    AURRY_EXPECT_TRUE(app.end_row().has_value());

    auto fin = app.finish();
    AURRY_EXPECT_TRUE(fin.has_value());
    if (fin.has_value()) {
        AURRY_EXPECT_EQ(*fin, int64_t{3});
    }

    auto q = engine->execute_sync(
        "SELECT id, octet_length(payload), hex(payload) FROM blob_stream_tbl ORDER BY id");
    AURRY_EXPECT_TRUE(q.has_value());
    if (q.has_value()) {
        AURRY_EXPECT_EQ(q->rows.size(), static_cast<size_t>(3));
        AURRY_EXPECT_EQ(q->rows[0][1].text, std::string("8"));
        AURRY_EXPECT_EQ(q->rows[0][2].text, std::string("00017F80FEFF0042"));
        AURRY_EXPECT_TRUE(q->rows[1][1].is_null);
        AURRY_EXPECT_TRUE(q->rows[1][2].is_null);
        AURRY_EXPECT_EQ(q->rows[2][1].text, std::string("0"));
        AURRY_EXPECT_EQ(q->rows[2][2].text, std::string(""));
    }
}


} // namespace

int main() {
    const std::string tmp_dir = make_temp_test_dir();

    test_offline_config_and_settings();
    test_exact_precision_and_schema_heuristics();
    test_workspace_save_as_and_roundtrip(tmp_dir);
    test_async_cancel_and_latest_wins();
    test_nested_connection_cancel_guard_and_profiling_cancel();
    test_column_profiling();
    test_join_analyzer();
    test_explain_analyze();
    test_row_appender();
    test_one_million_row_benchmark();
    test_v5_reactive_engine_upgrades(tmp_dir);
    test_v5_duckdb_superpowers_track_b(tmp_dir);
    test_memo_pinning_eviction_and_concurrency();
    test_ast_sql_classification_and_multistatement_writes(tmp_dir);
    test_adaptive_sketch_on_1m_pipeline();
    test_wide_table_100plus_columns();
    test_time_types_histograms();
    test_sparse_histogram_map_mapping();
    test_locale_chunk_formatting_range_join_and_explain_sanitize();
    test_row_appender_blob();

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    return aurry_test_summary("test_engine");
}
