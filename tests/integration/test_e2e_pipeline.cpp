#include "core/interfaces.hpp"
#include "core/json.hpp"
#include "core/pipeline_types.hpp"
#include "core/sql_utils.hpp"
#include "engine/engine_factory.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace aurry;

namespace {

bool approx_eq(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) <= eps;
}

double cell_to_double(const CellValue& c) {
    if (c.numeric_hint.has_value()) return *c.numeric_hint;
    return std::stod(c.text);
}

int64_t cell_to_i64(const CellValue& c) {
    return std::stoll(c.text);
}

QueryResultTable compile_and_run(IQueryEngine* engine,
                                 IPipelineCompiler* compiler,
                                 const PipelineDef& pipe,
                                 int32_t up_to_step = 0x7FFFFFFF) {
    auto comp = compiler->compile(pipe, up_to_step);
    AURRY_EXPECT_TRUE(comp.has_value());
    if (!comp.has_value()) {
        std::cerr << "编译失败: " << comp.error().full_message() << "\n";
        return {};
    }
    auto res = engine->execute_sync(comp->sql, 100000);
    AURRY_EXPECT_TRUE(res.has_value());
    if (!res.has_value()) {
        std::cerr << "执行失败: " << res.error().full_message() << "\nSQL:\n" << comp->sql << "\n";
        return {};
    }
    return std::move(res.value());
}

void seed_base_tables(IQueryEngine* engine) {
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE raw_clean AS
        SELECT * FROM (VALUES
            (1, '  Alice  ', '123.45', 'a-b-c', 'x1y2z3', NULL::VARCHAR),
            (2, '  Bob  ',   'N/A',    'd-e-f', 'foo9bar', '备注2'),
            (3, 'Charlie',   '67.80',  'g-h-i', 'abc',     '备注3')
        ) AS t(id, raw_name, raw_amt, code_path, messy, note);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE filter_src AS
        SELECT * FROM (VALUES
            (1, '000001', 'Alpha',      100,  80, '50%_discount',  'Alpha'),
            (2, '000002', 'Beta',       200, 250, '500X_discount', 'eta'),
            (3, '000003', '   ',        300, 300, 'path\to\file',  ''),
            (4, '000004', NULL,         400, 100, 'ABC-999',       NULL),
            (5, '000005', 'Gamma_100%', 500, 450, 'hello_world',   '100%'),
            (6, '000006', 'delta',      150, 200, 'tail_end',      'del')
        ) AS t(id, code, label, amount, budget, tag, needle);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE sales_win AS
        SELECT * FROM (VALUES
            (1, '华东', '电子', 100.00, DATE '2025-01-10'),
            (2, '华东', '电子', 200.00, DATE '2025-02-15'),
            (3, '华东', '电子', 200.00, DATE '2025-03-20'),
            (4, '华东', '办公', 500.00, DATE '2025-04-05'),
            (5, '华南', '电子', 300.00, DATE '2025-05-12'),
            (6, '华南', '电子', 700.00, DATE '2025-06-18'),
            (7, '西北', '零额',   0.00, DATE '2025-07-01')
        ) AS t(id, region, category, amount, dt);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE sales_rollup AS
        SELECT * FROM (VALUES
            (1, '华东', '江苏', '南京', '电子', DATE '2025-01-15', 100.00),
            (2, '华东', '江苏', '苏州', '电子', DATE '2025-02-14', 200.00),
            (3, '华东', '浙江', '杭州', '办公', DATE '2025-02-14', 300.00),
            (4, '华南', '广东', '深圳', '电子', DATE '2025-04-20', 400.00),
            (5, '华南', '广东', '广州', '办公', DATE '2025-07-09', 500.00),
            (6, NULL,   '未知省', '未知市', '电子', DATE '2025-02-20', 250.00),
            (7, NULL,   '未知省', '未知市', '电子', DATE '2025-10-01', 350.00)
        ) AS t(id, region, province, city, category, order_date, amount);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE wide_metrics AS
        SELECT * FROM (VALUES
            ('A', 10, NULL::INTEGER, 30),
            ('B', NULL::INTEGER, 20, 40)
        ) AS t(item, q1, q2, q3);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE join_left AS
        SELECT * FROM (VALUES
            (1, 'K1', 100),
            (2, 'K2', 200),
            (3, NULL, 300),
            (4, 'K4', 400)
        ) AS t(id, k, val);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE join_right AS
        SELECT * FROM (VALUES
            ('K1', '右一', 10),
            ('K3', '右三', 30),
            (NULL, '右空', 99)
        ) AS t(k, label, score);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE set_a AS
        SELECT * FROM (VALUES (1, 'A'), (2, 'B'), (2, 'B')) AS t(id, name);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE set_b AS
        SELECT * FROM (VALUES ('B', 2), ('C', 3)) AS t(name, id);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE set_b_same_order AS
        SELECT * FROM (VALUES (2, 'B'), (3, 'C')) AS t(id, name);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE dedupe_src AS
        SELECT * FROM (VALUES
            (1, 'A', 10),
            (2, 'A', 30),
            (3, 'A', 20),
            (4, 'B', 50),
            (5, 'C', 15),
            (6, 'C', 25)
        ) AS t(seq, grp, score);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE sample_src AS
        SELECT
            i AS id,
            CASE (i % 5)
                WHEN 0 THEN '华东'
                WHEN 1 THEN '华南'
                WHEN 2 THEN '华北'
                WHEN 3 THEN '西南'
                ELSE '东北'
            END AS region,
            CAST(i * 1.5 AS DECIMAL(18,2)) AS amount
        FROM range(1, 501) AS t(i);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE sort_src AS
        SELECT * FROM (VALUES
            (1, 'A', 30),
            (2, 'A', NULL),
            (3, 'A', 10),
            (4, 'B', 50),
            (5, 'B', 20),
            (6, 'C', 40)
        ) AS t(id, grp, score);
    )SQL").has_value());

    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE "特殊表" AS
        SELECT * FROM (VALUES
            (1, '华东', 100.50, '引"号值1'),
            (2, '华南', 200.25, '引"号值2')
        ) AS t("编号", "部门名称", "col""quote", "备注""信息");
    )SQL").has_value());
}

// ----------------------------------------------------------------------------
// 1. ColumnOps 端到端验证
// ----------------------------------------------------------------------------
void test_column_ops(IQueryEngine* engine, IPipelineCompiler* compiler) {
    PipelineDef pipe;
    pipe.source_relation = "raw_clean";

    ColumnOpsSpec spec;
    ColumnAction a_trim;
    a_trim.op = ColumnActionKind::Trim;
    a_trim.column = "raw_name";
    a_trim.trim_mode = "both";

    ColumnAction a_upper;
    a_upper.op = ColumnActionKind::Upper;
    a_upper.column = "raw_name";

    ColumnAction a_cast;
    a_cast.op = ColumnActionKind::Cast;
    a_cast.column = "raw_amt";
    a_cast.target_type = "DECIMAL(18,2)";
    a_cast.safe_try_cast = true; // 'N/A' 必须安全转为 NULL 而非报错

    ColumnAction a_fill;
    a_fill.op = ColumnActionKind::FillNull;
    a_fill.column = "note";
    a_fill.fill_value = "无备注";
    a_fill.value_type = "text";

    ColumnAction a_regex;
    a_regex.op = ColumnActionKind::RegexReplace;
    a_regex.column = "messy";
    a_regex.pattern = "[0-9]+";
    a_regex.replacement = "#";
    a_regex.regex_global = true;

    ColumnAction a_split;
    a_split.op = ColumnActionKind::Split;
    a_split.column = "code_path";
    a_split.delimiter = "-";
    a_split.parts = {SplitPartSpec{1, "part1"}, SplitPartSpec{3, "part3"}};

    ColumnAction a_rename;
    a_rename.op = ColumnActionKind::Rename;
    a_rename.column = "raw_name";
    a_rename.new_name = "姓名";

    spec.actions = {a_trim, a_upper, a_cast, a_fill, a_regex, a_split, a_rename};
    spec.selected_columns = {"id", "姓名", "raw_amt", "note", "messy", "part1", "part3"};

    pipe.steps.push_back(PipelineStep{"s1", StepKind::ColumnOps, "全量清洗", true, spec});
    SortSliceSpec ss;
    ss.sort_keys = {SortSpec{"id", true, false}};
    pipe.steps.push_back(PipelineStep{"s2", StepKind::SortSlice, "排序", true, ss});

    auto tbl = compile_and_run(engine, compiler, pipe);
    AURRY_EXPECT_EQ(tbl.columns.size(), 7u);
    AURRY_EXPECT_EQ(tbl.columns[1].name, std::string("姓名"));
    AURRY_EXPECT_EQ(tbl.rows.size(), 3u);
    AURRY_EXPECT_EQ(tbl.rows[0][1].text, std::string("ALICE"));
    AURRY_EXPECT_EQ(tbl.rows[0][2].text, std::string("123.45"));
    AURRY_EXPECT_EQ(tbl.rows[0][3].text, std::string("无备注"));
    AURRY_EXPECT_EQ(tbl.rows[0][4].text, std::string("x#y#z#"));
    AURRY_EXPECT_EQ(tbl.rows[0][5].text, std::string("a"));
    AURRY_EXPECT_EQ(tbl.rows[0][6].text, std::string("c"));
    // row 2 ('N/A') TRY_CAST -> NULL
    AURRY_EXPECT_TRUE(tbl.rows[1][2].is_null);

    // 验证 hidden_columns (EXCLUDE) + Lower + Trim left/right
    PipelineDef pipe2;
    pipe2.source_relation = "raw_clean";
    ColumnOpsSpec spec2;
    ColumnAction a_ltrim;
    a_ltrim.op = ColumnActionKind::Trim;
    a_ltrim.column = "raw_name";
    a_ltrim.trim_mode = "left";
    ColumnAction a_rtrim;
    a_rtrim.op = ColumnActionKind::Trim;
    a_rtrim.column = "raw_name";
    a_rtrim.trim_mode = "right";
    ColumnAction a_lower;
    a_lower.op = ColumnActionKind::Lower;
    a_lower.column = "raw_name";
    spec2.actions = {a_ltrim, a_rtrim, a_lower};
    spec2.hidden_columns = {"code_path", "messy"};
    pipe2.steps.push_back(PipelineStep{"h1", StepKind::ColumnOps, "隐藏列与小写", true, spec2});

    auto tbl2 = compile_and_run(engine, compiler, pipe2);
    AURRY_EXPECT_EQ(tbl2.columns.size(), 4u);
    AURRY_EXPECT_EQ(tbl2.rows[0][1].text, std::string("alice"));
}

// ----------------------------------------------------------------------------
// 2. Filter 全部 20 种运算符 + 嵌套 AND/OR/NOT + 列间比较 + LIKE 特殊字符 + 批量 IN
// ----------------------------------------------------------------------------
void test_filter_all_20_ops(IQueryEngine* engine, IPipelineCompiler* compiler) {
    auto count_with = [&](FilterNode node) -> int64_t {
        PipelineDef p;
        p.source_relation = "filter_src";
        FilterSpec fs;
        fs.root = std::move(node);
        p.steps.push_back(PipelineStep{"f", StepKind::Filter, "筛选", true, fs});
        auto t = compile_and_run(engine, compiler, p);
        return static_cast<int64_t>(t.rows.size());
    };

    // 1..6: Eq, Neq, Gt, Gte, Lt, Lte
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Eq, "200", "number")), 1);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Neq, "200", "number")), 5);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Gt, "200", "number")), 3);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Gte, "200", "number")), 4);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Lt, "200", "number")), 2);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("amount", FilterOp::Lte, "200", "number")), 3);

    // 7..8: Between, NotBetween
    {
        auto n = FilterNode::make_condition("amount", FilterOp::Between, "150", "number");
        n.value2 = "300";
        AURRY_EXPECT_EQ(count_with(n), 3); // 150, 200, 300
        n.op = FilterOp::NotBetween;
        AURRY_EXPECT_EQ(count_with(n), 3); // 100, 400, 500
    }

    // 9..12: Contains, NotContains, StartsWith, EndsWith + LIKE 特殊字符 %, _, '\'
    {
        // '50%_' 只能匹配 '50%_discount'，绝不能误匹配 '500X_discount'
        AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::Contains, "50%_")), 1);
        AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::NotContains, "50%_")), 5);
        AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::StartsWith, "50%_")), 1);
        AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("label", FilterOp::EndsWith, "100%")), 1);
        // 反斜杠字面量转义
        AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::Contains, "path\\to")), 1);
        // 大小写敏感 vs 不敏感
        auto cs = FilterNode::make_condition("label", FilterOp::Contains, "DELTA");
        cs.case_sensitive = false;
        AURRY_EXPECT_EQ(count_with(cs), 1);
        cs.case_sensitive = true;
        AURRY_EXPECT_EQ(count_with(cs), 0);
    }

    // 13..14: Regex, NotRegex
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::Regex, "^ABC-[0-9]{3}$")), 1);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("tag", FilterOp::NotRegex, "^ABC-[0-9]{3}$")), 5);

    // 15..18: IsNull, IsNotNull, IsBlank, IsNotBlank
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("label", FilterOp::IsNull)), 1);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("label", FilterOp::IsNotNull)), 5);
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("label", FilterOp::IsBlank)), 2);    // NULL + '   '
    AURRY_EXPECT_EQ(count_with(FilterNode::make_condition("label", FilterOp::IsNotBlank)), 4);

    // 19..20: InList, NotInList（包含批量 60 项 + 前导零文本保护）
    {
        auto in_node = FilterNode::make_condition("code", FilterOp::InList, "", "text");
        in_node.values.push_back("000001");
        in_node.values.push_back("000005");
        for (int i = 10; i < 70; ++i) {
            in_node.values.push_back("0000" + std::to_string(i));
        }
        AURRY_EXPECT_EQ(count_with(in_node), 2);
        in_node.op = FilterOp::NotInList;
        AURRY_EXPECT_EQ(count_with(in_node), 4);
    }

    // 列间比较 (compare_to_column = true): amount > budget
    {
        auto cmp = FilterNode::make_condition("amount", FilterOp::Gt, "budget", "number");
        cmp.compare_to_column = true;
        AURRY_EXPECT_EQ(count_with(cmp), 3); // id=1(100>80), 4(400>100), 5(500>450)
    }

    // 列间模糊匹配: label CONTAINS needle
    {
        auto cmp_like = FilterNode::make_condition("label", FilterOp::Contains, "needle", "text");
        cmp_like.compare_to_column = true;
        AURRY_EXPECT_EQ(count_with(cmp_like), 5); // id=1,2,3('   ' contains ''),5,6; id=4 NULL
    }

    // 嵌套 AND / OR / NOT 条件树: (amount >= 150) AND NOT (label IS NULL OR amount = 300)
    {
        FilterNode root = FilterNode::make_group(LogicOp::And, false);
        root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "150", "number"));
        FilterNode not_grp = FilterNode::make_group(LogicOp::Or, true);
        not_grp.children.push_back(FilterNode::make_condition("label", FilterOp::IsNull));
        not_grp.children.push_back(FilterNode::make_condition("amount", FilterOp::Eq, "300", "number"));
        root.children.push_back(std::move(not_grp));
        // 满足 amount >= 150 的行: id=2(200),3(300),4(400,NULL),5(500),6(150)
        // 排除 id=3 和 id=4 => 剩 id=2,5,6 (3行)
        AURRY_EXPECT_EQ(count_with(std::move(root)), 3);
    }
}

// ----------------------------------------------------------------------------
// 3. ComputeWindow: Expression + CASE WHEN + 全 15 种窗口函数 + Overwrite
// ----------------------------------------------------------------------------
void test_compute_and_all_15_windows(IQueryEngine* engine, IPipelineCompiler* compiler) {
    PipelineDef pipe;
    pipe.source_relation = "sales_win";

    ComputeWindowSpec cw;
    // Expression
    ComputeItem c_expr;
    c_expr.output_column = "含税金额";
    c_expr.mode = ComputeMode::Expression;
    c_expr.expression = "\"amount\" * 1.1";
    cw.items.push_back(c_expr);

    // CaseWhen
    ComputeItem c_case;
    c_case.output_column = "金额档位";
    c_case.mode = ComputeMode::CaseWhen;
    c_case.case_branches = {
        CaseWhenBranch{FilterNode::make_condition("amount", FilterOp::Gte, "500", "number"), "'高'"},
        CaseWhenBranch{FilterNode::make_condition("amount", FilterOp::Gt, "0", "number"), "'中'"},
    };
    c_case.else_expr = "'零'";
    cw.items.push_back(c_case);

    // Overwrite 覆盖已有列
    ComputeItem c_ow;
    c_ow.output_column = "category";
    c_ow.overwrite = true;
    c_ow.mode = ComputeMode::Expression;
    c_ow.expression = "'[' || \"category\" || ']'";
    cw.items.push_back(c_ow);

    auto add_win = [&](std::string out_col, WindowFunc fn, std::string target,
                       std::vector<std::string> part, std::vector<SortSpec> ord,
                       int32_t ntile_n = 2, int32_t offset = 1, std::string def = {}) {
        ComputeItem it;
        it.output_column = std::move(out_col);
        it.mode = ComputeMode::Window;
        it.window_func = fn;
        it.target_column = std::move(target);
        it.partition_by = std::move(part);
        it.order_by = std::move(ord);
        it.ntile_n = ntile_n;
        it.offset = offset;
        it.default_expr = std::move(def);
        cw.items.push_back(std::move(it));
    };

    const std::vector<std::string> part_r = {"region"};
    const std::vector<SortSpec> ord_amt = {SortSpec{"amount", true, false}, SortSpec{"id", true, false}};
    const std::vector<SortSpec> ord_amt_only = {SortSpec{"amount", true, false}};

    add_win("w_rn", WindowFunc::RowNumber, "", part_r, ord_amt);
    add_win("w_rank", WindowFunc::Rank, "", part_r, ord_amt_only);
    add_win("w_drank", WindowFunc::DenseRank, "", part_r, ord_amt_only);
    add_win("w_ntile", WindowFunc::Ntile, "", part_r, ord_amt, 2);
    add_win("w_sum", WindowFunc::Sum, "amount", part_r, {});
    add_win("w_avg", WindowFunc::Avg, "amount", part_r, {});
    add_win("w_cnt", WindowFunc::Count, "amount", part_r, {});
    add_win("w_min", WindowFunc::Min, "amount", part_r, {});
    add_win("w_max", WindowFunc::Max, "amount", part_r, {});
    add_win("w_pct", WindowFunc::PctOfGroup, "amount", part_r, {});
    add_win("w_runsum", WindowFunc::RunningSum, "amount", part_r, ord_amt);
    add_win("w_lag", WindowFunc::Lag, "amount", part_r, ord_amt, 4, 1, "0");
    add_win("w_lead", WindowFunc::Lead, "amount", part_r, ord_amt, 4, 1, "-1");
    add_win("w_first", WindowFunc::FirstValue, "amount", part_r, ord_amt);
    add_win("w_last", WindowFunc::LastValue, "amount", part_r, ord_amt);

    pipe.steps.push_back(PipelineStep{"cw1", StepKind::ComputeWindow, "全15窗口", true, cw});
    SortSliceSpec ss;
    ss.sort_keys = {SortSpec{"id", true, false}};
    pipe.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "按id升序", true, ss});

    auto tbl = compile_and_run(engine, compiler, pipe);
    AURRY_EXPECT_EQ(tbl.rows.size(), 7u);

    std::unordered_map<std::string, size_t> col_idx;
    for (size_t i = 0; i < tbl.columns.size(); ++i) {
        col_idx[tbl.columns[i].name] = i;
    }

    // 验证 overwrite
    AURRY_EXPECT_EQ(tbl.rows[0][col_idx["category"]].text, std::string("[电子]"));
    // 验证 CaseWhen & Expression
    AURRY_EXPECT_EQ(tbl.rows[0][col_idx["金额档位"]].text, std::string("中"));
    AURRY_EXPECT_EQ(tbl.rows[3][col_idx["金额档位"]].text, std::string("高"));
    AURRY_EXPECT_EQ(tbl.rows[6][col_idx["金额档位"]].text, std::string("零"));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(tbl.rows[0][col_idx["含税金额"]]), 110.0));

    // 华东 4 行 (id=1:100, id=2:200, id=3:200, id=4:500)，总和=1000
    // id=4 (index 3): rank=4, dense_rank=3, running_sum=1000, pct=0.5, first=100, last=500, lead=-1
    const auto& r4 = tbl.rows[3];
    AURRY_EXPECT_EQ(cell_to_i64(r4[col_idx["w_rn"]]), 4);
    AURRY_EXPECT_EQ(cell_to_i64(r4[col_idx["w_rank"]]), 4);
    AURRY_EXPECT_EQ(cell_to_i64(r4[col_idx["w_drank"]]), 3);
    AURRY_EXPECT_EQ(cell_to_i64(r4[col_idx["w_ntile"]]), 2);
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_sum"]]), 1000.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_avg"]]), 250.0));
    AURRY_EXPECT_EQ(cell_to_i64(r4[col_idx["w_cnt"]]), 4);
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_min"]]), 100.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_max"]]), 500.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_pct"]]), 0.5));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_runsum"]]), 1000.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_lag"]]), 200.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_lead"]]), -1.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_first"]]), 100.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r4[col_idx["w_last"]]), 500.0));

    // id=1 (index 0): last_value 必须覆盖整个分区尾(=500)，lag 缺省为 0
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(tbl.rows[0][col_idx["w_last"]]), 500.0));
    AURRY_EXPECT_TRUE(approx_eq(cell_to_double(tbl.rows[0][col_idx["w_lag"]]), 0.0));
    // id=7 (西北, amount=0): PctOfGroup 分母为 0 必须安全返回 NULL
    AURRY_EXPECT_TRUE(tbl.rows[6][col_idx["w_pct"]].is_null);
}

// ----------------------------------------------------------------------------
// 4. AggregatePivot: 全 11 种聚合 + ROLLUP + HAVING + PIVOT + UNPIVOT INCLUDE NULLS
// ----------------------------------------------------------------------------
void test_aggregate_pivot_unpivot(IQueryEngine* engine, IPipelineCompiler* compiler) {
    // 4a. 全 11 种聚合 + HAVING
    {
        PipelineDef p;
        p.source_relation = "sales_win";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region"};
        agg.aggregations = {
            AggSpec{AggFunc::CountAll, "", "c_all", 0.95, ",", false},
            AggSpec{AggFunc::Count, "amount", "c_amt", 0.95, ",", false},
            AggSpec{AggFunc::CountDistinct, "category", "c_dist", 0.95, ",", false},
            AggSpec{AggFunc::Sum, "amount", "s_amt", 0.95, ",", false},
            AggSpec{AggFunc::Avg, "amount", "a_amt", 0.95, ",", false},
            AggSpec{AggFunc::Median, "amount", "med_amt", 0.95, ",", false},
            AggSpec{AggFunc::Min, "amount", "min_amt", 0.95, ",", false},
            AggSpec{AggFunc::Max, "amount", "max_amt", 0.95, ",", false},
            AggSpec{AggFunc::Stddev, "amount", "std_amt", 0.95, ",", false},
            AggSpec{AggFunc::Quantile, "amount", "p95_amt", 0.95, ",", false},
            AggSpec{AggFunc::StringAgg, "category", "cats", 0.95, "|", true},
        };
        FilterNode hav = FilterNode::make_group(LogicOp::And, false);
        hav.children.push_back(FilterNode::make_condition("s_amt", FilterOp::Gt, "0", "number"));
        agg.having = hav;
        p.steps.push_back(PipelineStep{"ag1", StepKind::AggregatePivot, "全11聚合", true, agg});
        auto tbl = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(tbl.rows.size(), 2u); // 华东、华南（西北 s_amt=0 被 HAVING 过滤）
        AURRY_EXPECT_EQ(tbl.columns.size(), 12u);
    }

    // 4b. ROLLUP 与 _rollup_level
    {
        PipelineDef p;
        p.source_relation = "sales_rollup";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region", "category"};
        agg.rollup = true;
        agg.aggregations = {
            AggSpec{AggFunc::CountAll, "", "笔数", 0.95, ",", false},
            AggSpec{AggFunc::Sum, "amount", "总额", 0.95, ",", false},
        };
        p.steps.push_back(PipelineStep{"ru1", StepKind::AggregatePivot, "ROLLUP汇总", true, agg});
        auto tbl = compile_and_run(engine, compiler, p);
        // detail groups: (华东,电子), (华东,办公), (华南,电子), (华南,办公), (NULL,电子) -> 5 rows (_rollup_level=0)
        // subtotals: (华东,NULL), (华南,NULL), (NULL,NULL[genuine NULL region]) -> 3 rows (_rollup_level=1)
        // grand total: (NULL,NULL) -> 1 row (_rollup_level=3)
        AURRY_EXPECT_EQ(tbl.rows.size(), 9u);
        int cnt_lvl0 = 0, cnt_lvl1 = 0, cnt_lvl3 = 0;
        double grand_total = 0.0;
        for (const auto& r : tbl.rows) {
            int64_t lvl = cell_to_i64(r[2]);
            if (lvl == 0) ++cnt_lvl0;
            else if (lvl == 1) ++cnt_lvl1;
            else if (lvl == 3) {
                ++cnt_lvl3;
                grand_total = cell_to_double(r[4]);
            }
        }
        AURRY_EXPECT_EQ(cnt_lvl0, 5);
        AURRY_EXPECT_EQ(cnt_lvl1, 3);
        AURRY_EXPECT_EQ(cnt_lvl3, 1);
        AURRY_EXPECT_TRUE(approx_eq(grand_total, 2100.0));
    }

    // 4c. PIVOT
    {
        PipelineDef p;
        p.source_relation = "sales_win";
        AggregatePivotSpec pv;
        pv.mode = AggregateMode::Pivot;
        pv.pivot.row_keys = {"region"};
        pv.pivot.pivot_column = "category";
        pv.pivot.value_column = "amount";
        pv.pivot.agg_func = AggFunc::Sum;
        pv.pivot.in_values = {"电子", "办公"};
        p.steps.push_back(PipelineStep{"pv1", StepKind::AggregatePivot, "透视", true, pv});
        auto tbl = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(tbl.rows.size(), 3u);
        AURRY_EXPECT_EQ(tbl.columns.size(), 3u); // region, 电子, 办公
    }

    // 4d. UNPIVOT vs UNPIVOT INCLUDE NULLS
    {
        PipelineDef p_drop;
        p_drop.source_relation = "wide_metrics";
        AggregatePivotSpec u1;
        u1.mode = AggregateMode::Unpivot;
        u1.unpivot.unpivot_columns = {"q1", "q2", "q3"};
        u1.unpivot.name_column = "季度";
        u1.unpivot.value_column = "数值";
        u1.unpivot.include_nulls = false;
        p_drop.steps.push_back(PipelineStep{"u1", StepKind::AggregatePivot, "逆透视排空", true, u1});
        auto t_drop = compile_and_run(engine, compiler, p_drop);
        AURRY_EXPECT_EQ(t_drop.rows.size(), 4u); // 6 cells - 2 NULLs = 4

        PipelineDef p_keep = p_drop;
        std::get<AggregatePivotSpec>(p_keep.steps[0].spec).unpivot.include_nulls = true;
        auto t_keep = compile_and_run(engine, compiler, p_keep);
        AURRY_EXPECT_EQ(t_keep.rows.size(), 6u); // 保留全部 2 个 NULL 单元
        int null_vals = 0;
        for (const auto& r : t_keep.rows) {
            if (r[2].is_null) ++null_vals;
        }
        AURRY_EXPECT_EQ(null_vals, 2);
    }
}

// ----------------------------------------------------------------------------
// 5. JoinSetOp: 全 6 种关联 + 中文前缀 + null_safe + 4 种集合运算 BY NAME
// ----------------------------------------------------------------------------
void test_join_and_set_ops(IQueryEngine* engine, IPipelineCompiler* compiler) {
    auto run_join = [&](JoinType jt, bool null_safe, std::string prefix = "关联_") {
        PipelineDef p;
        p.source_relation = "join_left";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "join_right";
        js.join_type = jt;
        js.keys = {JoinKeyPair{"k", "k", null_safe}};
        js.right_prefix = std::move(prefix);
        p.steps.push_back(PipelineStep{"j1", StepKind::JoinSetOp, "关联", true, js});
        return compile_and_run(engine, compiler, p);
    };

    // join_left: (1,K1), (2,K2), (3,NULL), (4,K4)
    // join_right: (K1,右一), (K3,右三), (NULL,右空)
    auto t_inner_std = run_join(JoinType::Inner, false);
    AURRY_EXPECT_EQ(t_inner_std.rows.size(), 1u); // 仅 K1

    auto t_inner_ns = run_join(JoinType::Inner, true);
    AURRY_EXPECT_EQ(t_inner_ns.rows.size(), 2u); // K1 + NULL IS NOT DISTINCT FROM NULL
    // 检查中文前缀列
    bool found_prefix = false;
    for (const auto& c : t_inner_ns.columns) {
        if (c.name == "关联_label") found_prefix = true;
    }
    AURRY_EXPECT_TRUE(found_prefix);

    AURRY_EXPECT_EQ(run_join(JoinType::Left, false).rows.size(), 4u);
    AURRY_EXPECT_EQ(run_join(JoinType::Right, false).rows.size(), 3u);
    AURRY_EXPECT_EQ(run_join(JoinType::Full, false).rows.size(), 6u);
    AURRY_EXPECT_EQ(run_join(JoinType::Full, true).rows.size(), 5u);
    AURRY_EXPECT_EQ(run_join(JoinType::Semi, true).rows.size(), 2u); // K1, NULL
    AURRY_EXPECT_EQ(run_join(JoinType::Anti, true).rows.size(), 2u); // K2, K4

    // 4 种集合运算（含 BY NAME 乱序列合并）
    auto run_set = [&](SetOpType st, std::string right_tbl, bool by_name) {
        PipelineDef p;
        p.source_relation = "set_a";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::SetOp;
        js.right_source = std::move(right_tbl);
        js.set_op = st;
        js.by_name = by_name;
        p.steps.push_back(PipelineStep{"so1", StepKind::JoinSetOp, "集合", true, js});
        return compile_and_run(engine, compiler, p);
    };

    // set_a: (1,'A'), (2,'B'), (2,'B')  ; set_b (columns swapped: name, id): ('B',2), ('C',3)
    auto u_all = run_set(SetOpType::UnionAll, "set_b", true);
    AURRY_EXPECT_EQ(u_all.rows.size(), 5u);
    auto u_dist = run_set(SetOpType::UnionDistinct, "set_b", true);
    AURRY_EXPECT_EQ(u_dist.rows.size(), 3u);
    auto inter = run_set(SetOpType::Intersect, "set_b_same_order", false);
    AURRY_EXPECT_EQ(inter.rows.size(), 1u); // (2,'B')
    auto exc = run_set(SetOpType::Except, "set_b_same_order", false);
    AURRY_EXPECT_EQ(exc.rows.size(), 1u);   // (1,'A')
}

// ----------------------------------------------------------------------------
// 6. DedupeSample: 去重首/尾 + 查重 Isolate/Flag + 随机/系统/分层可复现抽样
// ----------------------------------------------------------------------------
void test_dedupe_and_reproducible_sample(IQueryEngine* engine, IPipelineCompiler* compiler) {
    // 6a. Deduplicate First & Last
    {
        PipelineDef p;
        p.source_relation = "dedupe_src";
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::Deduplicate;
        ds.key_columns = {"grp"};
        ds.keep = KeepWhich::First;
        ds.order_by = {SortSpec{"score", true, false}};
        p.steps.push_back(PipelineStep{"d1", StepKind::DedupeSample, "去重保留首条", true, ds});
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"grp", true, false}};
        p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "排序", true, ss});

        auto t_first = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_first.rows.size(), 3u);
        AURRY_EXPECT_EQ(cell_to_i64(t_first.rows[0][2]), 10); // grp A min score=10

        std::get<DedupeSampleSpec>(p.steps[0].spec).keep = KeepWhich::Last;
        auto t_last = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_last.rows.size(), 3u);
        AURRY_EXPECT_EQ(cell_to_i64(t_last.rows[0][2]), 30); // grp A max score=30
    }

    // 6b. FindDuplicates IsolateOnly vs FlagAll
    {
        PipelineDef p;
        p.source_relation = "dedupe_src";
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::FindDuplicates;
        ds.key_columns = {"grp"};
        ds.dup_output_mode = DupOutputMode::IsolateOnly;
        ds.min_dup_count = 2;
        p.steps.push_back(PipelineStep{"fd1", StepKind::DedupeSample, "查重隔离", true, ds});

        auto t_iso = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_iso.rows.size(), 5u); // A(3) + C(2), excludes B(1)

        std::get<DedupeSampleSpec>(p.steps[0].spec).dup_output_mode = DupOutputMode::FlagAll;
        auto t_flag = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_flag.rows.size(), 6u);
        int dup_true = 0;
        for (const auto& r : t_flag.rows) {
            if (r.back().text == "true") ++dup_true;
        }
        AURRY_EXPECT_EQ(dup_true, 5);
    }

    // 6c. 可复现抽样：Random / Systematic / Stratified 相同 seed 两次运行输出逐行一致
    auto extract_ids = [](const QueryResultTable& t) {
        std::vector<std::string> ids;
        ids.reserve(t.rows.size());
        for (const auto& r : t.rows) ids.push_back(r[0].text);
        return ids;
    };

    auto check_reproducible = [&](SampleMethod method, SampleSizeMode sm, double val,
                                  std::vector<std::string> strata, int64_t expected_exact = -1) {
        PipelineDef p;
        p.source_relation = "sample_src";
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::Sample;
        ds.sample_method = method;
        ds.sample_size_mode = sm;
        ds.sample_value = val;
        ds.seed = 20260417;
        ds.stratify_columns = std::move(strata);
        p.steps.push_back(PipelineStep{"sp1", StepKind::DedupeSample, "可复现抽样", true, ds});
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"id", true, false}};
        p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "排序", true, ss});

        auto run1 = compile_and_run(engine, compiler, p);
        auto run2 = compile_and_run(engine, compiler, p);
        auto ids1 = extract_ids(run1);
        auto ids2 = extract_ids(run2);
        AURRY_EXPECT_TRUE(!ids1.empty());
        AURRY_EXPECT_TRUE(ids1 == ids2);
        if (expected_exact >= 0) {
            AURRY_EXPECT_EQ(static_cast<int64_t>(ids1.size()), expected_exact);
        }
        return run1;
    };

    (void)check_reproducible(SampleMethod::Random, SampleSizeMode::Count, 30.0, {}, 30);
    (void)check_reproducible(SampleMethod::Random, SampleSizeMode::Percent, 10.0, {});
    (void)check_reproducible(SampleMethod::Systematic, SampleSizeMode::Count, 10.0, {}, 50);
    auto strat_tbl = check_reproducible(SampleMethod::Stratified, SampleSizeMode::Count, 5.0, {"region"}, 25);
    // 验证分层抽样覆盖全部 5 个大区且每区恰好 5 条
    std::unordered_map<std::string, int> reg_cnt;
    for (const auto& r : strat_tbl.rows) ++reg_cnt[r[1].text];
    AURRY_EXPECT_EQ(reg_cnt.size(), 5u);
    for (const auto& [reg, cnt] : reg_cnt) {
        (void)reg;
        AURRY_EXPECT_EQ(cnt, 5);
    }
    (void)check_reproducible(SampleMethod::Stratified, SampleSizeMode::Percent, 10.0, {"region"}, 50);
}

// ----------------------------------------------------------------------------
// 7. SortSlice + RawSql (_prev 安全替换) + Time-Travel + 禁用步骤 + 特殊中文/引号列名
// ----------------------------------------------------------------------------
void test_sort_rawsql_timetravel_and_special_idents(IQueryEngine* engine, IPipelineCompiler* compiler) {
    // 7a. SortSlice NULLS FIRST / NULLS LAST / LimitOffset / TopN / BottomN
    {
        PipelineDef p;
        p.source_relation = "sort_src";
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"grp", true, false}, SortSpec{"score", true, true}};
        p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "NULLS FIRST", true, ss});
        auto t_nf = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_TRUE(t_nf.rows[0][2].is_null); // grp='A', score=NULL 在最前

        std::get<SortSliceSpec>(p.steps[0].spec).sort_keys[1].nulls_first = false;
        auto t_nl = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(cell_to_i64(t_nl.rows[0][2]), 10);
        AURRY_EXPECT_TRUE(t_nl.rows[2][2].is_null); // grp='A' 第3行为 NULL

        // LimitOffset
        SortSliceSpec lo;
        lo.sort_keys = {SortSpec{"id", true, false}};
        lo.slice_mode = SliceMode::LimitOffset;
        lo.limit = 2;
        lo.offset = 2;
        p.steps[0].spec = lo;
        auto t_lo = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_lo.rows.size(), 2u);
        AURRY_EXPECT_EQ(cell_to_i64(t_lo.rows[0][0]), 3);

        // TopN & BottomN
        SortSliceSpec top;
        top.slice_mode = SliceMode::TopN;
        top.rank_column = "score";
        top.limit = 2;
        p.steps[0].spec = top;
        auto t_top = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_top.rows.size(), 2u);
        AURRY_EXPECT_EQ(cell_to_i64(t_top.rows[0][2]), 50);

        top.slice_mode = SliceMode::BottomN;
        p.steps[0].spec = top;
        auto t_bot = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(t_bot.rows.size(), 2u);
        AURRY_EXPECT_EQ(cell_to_i64(t_bot.rows[0][2]), 10);
    }

    // 7b. RawSql `_prev` 词法安全重写（不破坏字符串字面量与单行/块注释中的 `_prev`）
    {
        PipelineDef p;
        p.source_relation = "sales_win";
        FilterSpec fs;
        fs.root.children.push_back(FilterNode::make_condition("region", FilterOp::Eq, "华东"));
        p.steps.push_back(PipelineStep{"f1", StepKind::Filter, "华东", true, fs});

        RawSqlSpec rs;
        rs.sql =
            "-- 注释中的 _prev 不应被替换\n"
            "/* 块注释中的 _prev 也不应被替换 */\n"
            "SELECT id, '_prev' AS literal_tag, amount\n"
            "FROM _prev\n"
            "WHERE amount >= 200;";
        p.steps.push_back(PipelineStep{"r1", StepKind::RawSql, "原生SQL", true, rs});

        auto comp = compiler->compile(p);
        AURRY_EXPECT_TRUE(comp.has_value());
        AURRY_EXPECT_TRUE(comp->sql.find("'_prev'") != std::string::npos);
        AURRY_EXPECT_TRUE(comp->sql.find("FROM step_1") != std::string::npos);

        auto tbl = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(tbl.rows.size(), 3u);
        AURRY_EXPECT_EQ(tbl.rows[0][1].text, std::string("_prev"));
    }

    // 7c. Time-Travel Preview (up_to_step) + 禁用步骤 (enabled = false) + JSON 往返一致性
    {
        PipelineDef p;
        p.source_relation = "sales_win";
        FilterSpec f1;
        f1.root.children.push_back(FilterNode::make_condition("region", FilterOp::Eq, "华东"));
        p.steps.push_back(PipelineStep{"t1", StepKind::Filter, "华东", true, f1});

        FilterSpec f2_disabled;
        f2_disabled.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gt, "999999", "number"));
        p.steps.push_back(PipelineStep{"t2", StepKind::Filter, "已禁用步骤", false, f2_disabled});

        FilterSpec f3;
        f3.root.children.push_back(FilterNode::make_condition("amount", FilterOp::Gte, "200", "number"));
        p.steps.push_back(PipelineStep{"t3", StepKind::Filter, ">=200", true, f3});

        AURRY_EXPECT_EQ(compile_and_run(engine, compiler, p, -1).rows.size(), 7u); // 源表
        AURRY_EXPECT_EQ(compile_and_run(engine, compiler, p, 0).rows.size(), 4u);  // 仅 step 1
        AURRY_EXPECT_EQ(compile_and_run(engine, compiler, p, 1).rows.size(), 4u);  // step 2 禁用，保持 4 行
        AURRY_EXPECT_EQ(compile_and_run(engine, compiler, p).rows.size(), 3u);     // 完整流水线

        // JSON 确定性序列化往返
        Json j = compiler->pipeline_to_json(p);
        auto p2 = compiler->pipeline_from_json(j);
        AURRY_EXPECT_TRUE(p2.has_value());
        auto c1 = compiler->compile(p);
        auto c2 = compiler->compile(*p2);
        AURRY_EXPECT_TRUE(c1.has_value() && c2.has_value());
        AURRY_EXPECT_EQ(c1->sql, c2->sql);
    }

    // 7d. 中文列名与内嵌双引号列名 (`col"quote`)
    {
        PipelineDef p;
        p.source_relation = "特殊表";
        FilterSpec fs;
        fs.root.children.push_back(FilterNode::make_condition("col\"quote", FilterOp::Gt, "150", "number"));
        p.steps.push_back(PipelineStep{"q1", StepKind::Filter, "引号列筛选", true, fs});
        SortSliceSpec ss;
        ss.sort_keys = {SortSpec{"备注\"信息", true, false}};
        p.steps.push_back(PipelineStep{"q2", StepKind::SortSlice, "引号列排序", true, ss});

        auto tbl = compile_and_run(engine, compiler, p);
        AURRY_EXPECT_EQ(tbl.rows.size(), 1u);
        AURRY_EXPECT_EQ(tbl.rows[0][1].text, std::string("华南"));
        AURRY_EXPECT_EQ(tbl.rows[0][3].text, std::string("引\"号值2"));
    }
}

// ----------------------------------------------------------------------------
// 8. 真实交互穿透 (Drill-Through) + 多级维度层级钻取 (ColumnPath & DatePart)
// ----------------------------------------------------------------------------
void test_drill_through_and_hierarchies(IQueryEngine* engine, IPipelineCompiler* compiler) {
    PipelineDef pipe;
    pipe.source_relation = "sales_rollup";
    AggregatePivotSpec agg;
    agg.mode = AggregateMode::GroupBy;
    agg.group_by = {"region", "category"};
    agg.rollup = true;
    agg.aggregations = {
        AggSpec{AggFunc::CountAll, "", "笔数", 0.95, ",", false},
        AggSpec{AggFunc::Sum, "amount", "总额", 0.95, ",", false},
    };
    pipe.steps.push_back(PipelineStep{"agg0", StepKind::AggregatePivot, "区域品类ROLLUP", true, agg});

    // 8a. 普通明细分组行穿透: region='华东', category='电子', _rollup_level='0' -> 2 行 (100+200)
    {
        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {
            {"_rollup_level", CellValue::from_text("0")},
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::from_text("电子")},
        };
        auto sql = compiler->compile_drill_through(pipe, req);
        AURRY_EXPECT_TRUE(sql.has_value());
        auto res = engine->execute_sync(*sql);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 2u);
    }

    // 8b. 真实 NULL 维度值行穿透: region=NULL, category='电子', _rollup_level='0' -> 仅 id=6,7 (2 行)
    {
        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {
            {"_rollup_level", CellValue::from_text("0")},
            {"region", CellValue::null_val()},
            {"category", CellValue::from_text("电子")},
        };
        auto sql = compiler->compile_drill_through(pipe, req);
        AURRY_EXPECT_TRUE(sql.has_value());
        auto res = engine->execute_sync(*sql);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 2u);
        AURRY_EXPECT_TRUE(res->rows[0][1].is_null);
    }

    // 8c. ROLLUP 小计行穿透: region='华东', category=NULL(上卷), _rollup_level='1' -> 华东全部 3 行
    {
        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {
            {"_rollup_level", CellValue::from_text("1")},
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::null_val()},
        };
        auto sql = compiler->compile_drill_through(pipe, req);
        AURRY_EXPECT_TRUE(sql.has_value());
        auto res = engine->execute_sync(*sql);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 3u);
    }

    // 8d. ROLLUP 总计行穿透: region=NULL(上卷), category=NULL(上卷), _rollup_level='3' -> 全部 7 行
    {
        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {
            {"_rollup_level", CellValue::from_text("3")},
            {"region", CellValue::null_val()},
            {"category", CellValue::null_val()},
        };
        auto sql = compiler->compile_drill_through(pipe, req);
        AURRY_EXPECT_TRUE(sql.has_value());
        auto res = engine->execute_sync(*sql);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 7u);
    }

    // 8e. PIVOT 单元格穿透
    {
        PipelineDef pv_pipe;
        pv_pipe.source_relation = "sales_rollup";
        AggregatePivotSpec pv;
        pv.mode = AggregateMode::Pivot;
        pv.pivot.row_keys = {"region"};
        pv.pivot.pivot_column = "category";
        pv.pivot.value_column = "amount";
        pv.pivot.agg_func = AggFunc::Sum;
        pv_pipe.steps.push_back(PipelineStep{"pv0", StepKind::AggregatePivot, "透视", true, pv});

        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {{"region", CellValue::from_text("华东")}};
        req.pivot_filter = std::make_pair(std::string("category"), std::string("办公"));
        auto sql = compiler->compile_drill_through(pv_pipe, req);
        AURRY_EXPECT_TRUE(sql.has_value());
        auto res = engine->execute_sync(*sql);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 1u); // id=3, 杭州 办公 300
    }

    // 8f. ColumnPath 3 级维度下钻 (大区 -> 省份 -> 城市) 与上卷
    {
        DimensionHierarchy h;
        h.id = "h_geo";
        h.name = "地理三级";
        h.source_relation = "sales_rollup";
        h.kind = HierarchyKind::ColumnPath;
        h.levels = {
            HierarchyLevel{"大区", "region", ""},
            HierarchyLevel{"省份", "province", ""},
            HierarchyLevel{"城市", "city", ""},
        };

        // L0: 大区 (华东=600, 华南=900, NULL=600)
        DrillState st0{true, h.id, 0, {}};
        auto s0 = compiler->compile_hierarchy_drill(pipe, 0, h, st0);
        AURRY_EXPECT_TRUE(s0.has_value());
        auto r0 = engine->execute_sync(*s0);
        AURRY_EXPECT_TRUE(r0.has_value());
        AURRY_EXPECT_EQ(r0->rows.size(), 3u);

        // 下钻到 L1 (大区='华东'): 江苏=300, 浙江=300
        DrillState st1{true, h.id, 1, {DrillPathFilter{0, "大区", "华东", false}}};
        auto s1 = compiler->compile_hierarchy_drill(pipe, 0, h, st1);
        AURRY_EXPECT_TRUE(s1.has_value());
        auto r1 = engine->execute_sync(*s1);
        AURRY_EXPECT_TRUE(r1.has_value());
        AURRY_EXPECT_EQ(r1->rows.size(), 2u);

        // 继续下钻到 L2 (大区='华东', 省份='江苏'): 南京=100, 苏州=200
        DrillState st2{true, h.id, 2, {
            DrillPathFilter{0, "大区", "华东", false},
            DrillPathFilter{1, "省份", "江苏", false},
        }};
        auto s2 = compiler->compile_hierarchy_drill(pipe, 0, h, st2);
        AURRY_EXPECT_TRUE(s2.has_value());
        auto r2 = engine->execute_sync(*s2);
        AURRY_EXPECT_TRUE(r2.has_value());
        AURRY_EXPECT_EQ(r2->rows.size(), 2u);
        double sum_js = cell_to_double(r2->rows[0][2]) + cell_to_double(r2->rows[1][2]);
        AURRY_EXPECT_TRUE(approx_eq(sum_js, 300.0));

        // 上卷回 L0 验证与初始一致
        auto s_up = compiler->compile_hierarchy_drill(pipe, 0, h, st0);
        AURRY_EXPECT_TRUE(s_up.has_value());
        AURRY_EXPECT_EQ(*s_up, *s0);
    }

    // 8g. DatePart 4 级日期下钻 (年 -> 季度 -> 月 -> 日) 与上卷
    {
        DimensionHierarchy dh;
        dh.id = "h_date";
        dh.name = "下单时间";
        dh.source_relation = "sales_rollup";
        dh.kind = HierarchyKind::DatePart;
        dh.date_column = "order_date";
        dh.levels = {
            HierarchyLevel{"年", "", "year"},
            HierarchyLevel{"季度", "", "quarter"},
            HierarchyLevel{"月", "", "month"},
            HierarchyLevel{"日", "", "day"},
        };

        // L0 (year): 2025 -> 7 rows, 2100
        auto r_y = engine->execute_sync(
            *compiler->compile_hierarchy_drill(pipe, 0, dh, DrillState{true, dh.id, 0, {}}));
        AURRY_EXPECT_TRUE(r_y.has_value());
        AURRY_EXPECT_EQ(r_y->rows.size(), 1u);
        AURRY_EXPECT_EQ(r_y->rows[0][0].text, std::string("2025"));

        // L1 (quarter in 2025): Q1, Q2, Q3, Q4 -> 4 rows
        auto r_q = engine->execute_sync(*compiler->compile_hierarchy_drill(
            pipe, 0, dh, DrillState{true, dh.id, 1, {DrillPathFilter{0, "年", "2025", false}}}));
        AURRY_EXPECT_TRUE(r_q.has_value());
        AURRY_EXPECT_EQ(r_q->rows.size(), 4u);

        // L2 (month in 2025-Q1): 2025-01, 2025-02 -> 2 rows
        auto r_m = engine->execute_sync(*compiler->compile_hierarchy_drill(
            pipe, 0, dh, DrillState{true, dh.id, 2, {
                DrillPathFilter{0, "年", "2025", false},
                DrillPathFilter{1, "季度", "2025-Q1", false},
            }}));
        AURRY_EXPECT_TRUE(r_m.has_value());
        AURRY_EXPECT_EQ(r_m->rows.size(), 2u);

        // L3 (day in 2025-02): 2025-02-14 (2 rows, sum=500), 2025-02-20 (1 row, sum=250)
        auto r_d = engine->execute_sync(*compiler->compile_hierarchy_drill(
            pipe, 0, dh, DrillState{true, dh.id, 3, {
                DrillPathFilter{0, "年", "2025", false},
                DrillPathFilter{1, "季度", "2025-Q1", false},
                DrillPathFilter{2, "月", "2025-02", false},
            }}));
        AURRY_EXPECT_TRUE(r_d.has_value());
        AURRY_EXPECT_EQ(r_d->rows.size(), 2u);
        AURRY_EXPECT_EQ(r_d->rows[0][0].text, std::string("2025-02-14"));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(r_d->rows[0][2]), 500.0));

        // 8h. DatePart 叶节点穿透 + 脏日期字符串（TRY_CAST 容错不报错，仅返回精确匹配日明细）
        AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE dirty_dates AS
            SELECT * FROM (VALUES
                (1, '2025-02-14', 100),
                (2, '2025-02-14', 200),
                (3, '2025-02-20', 300),
                (4, 'not-a-date', 400),
                (5, '',           500)
            ) AS t(id, order_date, amount);
        )SQL").has_value());

        PipelineDef dirty_pipe;
        dirty_pipe.source_relation = "dirty_dates";
        AggregatePivotSpec dagg;
        dagg.mode = AggregateMode::GroupBy;
        dagg.group_by = {"order_date"};
        dagg.aggregations = {{AggFunc::Sum, "amount", "total_amt"}};
        dirty_pipe.steps.push_back(PipelineStep{"da0", StepKind::AggregatePivot, "汇总", true, dagg});

        // 层级下钻在含脏日期时不应抛转换错误
        auto r_dirty_y = engine->execute_sync(
            *compiler->compile_hierarchy_drill(dirty_pipe, 0, dh, DrillState{true, dh.id, 0, {}}));
        AURRY_EXPECT_TRUE(r_dirty_y.has_value());

        // 叶节点穿透 2025 -> 2025-Q1 -> 2025-02 -> 2025-02-14 应仅返回 id=1,2 两行
        DrillThroughRequest dreq;
        dreq.agg_step_index = 0;
        dreq.hierarchy = dh;
        dreq.hierarchy_filters = {
            DrillPathFilter{0, "年", "2025", false},
            DrillPathFilter{1, "季度", "2025-Q1", false},
            DrillPathFilter{2, "月", "2025-02", false},
            DrillPathFilter{3, "日", "2025-02-14", false},
        };
        auto dirty_leaf_sql = compiler->compile_drill_through(dirty_pipe, dreq);
        AURRY_EXPECT_TRUE(dirty_leaf_sql.has_value());
        auto dirty_leaf_res = engine->execute_sync(*dirty_leaf_sql);
        AURRY_EXPECT_TRUE(dirty_leaf_res.has_value());
        AURRY_EXPECT_EQ(dirty_leaf_res->rows.size(), 2u);
    }
}

// ----------------------------------------------------------------------------
// 9. 通用表对比 (Table Diff + Summary + 容差 + 忽略空白/大小写)
// ----------------------------------------------------------------------------
void test_universal_table_diff(IQueryEngine* engine, IPipelineCompiler* compiler) {
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE diff_l AS
        SELECT * FROM (VALUES
            ('K1', '  Alpha ', 100.000),
            ('K2', 'Beta',     200.000),
            ('K3', 'Gamma',    300.000),
            ('K4', 'Delta',    400.000)
        ) AS t(pk, label, amt);
        CREATE OR REPLACE TABLE diff_r AS
        SELECT * FROM (VALUES
            ('K1', 'alpha',    100.005),
            ('K2', 'Beta',     200.500),
            ('K4', 'Delta',    400.000),
            ('K5', 'Epsilon',  500.000)
        ) AS t(pk, label, amt);
    )SQL").has_value());

    // 严格模式（容差=0，不忽略空白与大小写）：K1变更(label,amt), K2变更(amt), K3删除, K4一致, K5新增
    TableDiffSpec strict;
    strict.left_relation = "diff_l";
    strict.right_relation = "diff_r";
    strict.key_columns = {"pk"};
    strict.compare_columns = {"label", "amt"};

    auto sum_strict = engine->execute_sync(*compiler->compile_table_diff_summary(strict));
    AURRY_EXPECT_TRUE(sum_strict.has_value());
    std::unordered_map<std::string, int64_t> sc;
    for (const auto& r : sum_strict->rows) sc[r[0].text] = cell_to_i64(r[1]);
    AURRY_EXPECT_EQ(sc["新增"], 1);
    AURRY_EXPECT_EQ(sc["删除"], 1);
    AURRY_EXPECT_EQ(sc["变更"], 2);
    AURRY_EXPECT_EQ(sc["一致"], 1);

    // 验证 _changed_cols 内容
    strict.status_filter = "变更";
    auto det_strict = engine->execute_sync(*compiler->compile_table_diff(strict));
    AURRY_EXPECT_TRUE(det_strict.has_value());
    AURRY_EXPECT_EQ(det_strict->rows.size(), 2u);
    std::unordered_map<std::string, std::string> changed_map;
    for (const auto& r : det_strict->rows) changed_map[r[2].text] = r[1].text;
    AURRY_EXPECT_EQ(changed_map["K1"], std::string("label,amt"));
    AURRY_EXPECT_EQ(changed_map["K2"], std::string("amt"));

    // 宽容模式（tolerance=0.01, ignore_whitespace=true, ignore_case=true）：K1 变为 一致！
    TableDiffSpec relaxed = strict;
    relaxed.status_filter.clear();
    relaxed.numeric_tolerance = 0.01;
    relaxed.ignore_whitespace = true;
    relaxed.ignore_case = true;

    auto sum_rel = engine->execute_sync(*compiler->compile_table_diff_summary(relaxed));
    AURRY_EXPECT_TRUE(sum_rel.has_value());
    sc.clear();
    for (const auto& r : sum_rel->rows) sc[r[0].text] = cell_to_i64(r[1]);
    AURRY_EXPECT_EQ(sc["新增"], 1);
    AURRY_EXPECT_EQ(sc["删除"], 1);
    AURRY_EXPECT_EQ(sc["变更"], 1); // 仅 K2
    AURRY_EXPECT_EQ(sc["一致"], 2); // K1 + K4

    // 9.2 宽表跨类型（INT32/INT64/DECIMAL/DOUBLE >= 4 列）：汇总与明细严格一致
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE diff_wide_l AS
        SELECT * FROM (VALUES
            (1::INTEGER, 10::INTEGER, 100.50::DECIMAL(18,2), 1.25::DOUBLE, 'ok'::VARCHAR),
            (2::INTEGER, 20::INTEGER, 200.00::DECIMAL(18,2), 2.50::DOUBLE, 'old'::VARCHAR),
            (3::INTEGER, 30::INTEGER, 300.00::DECIMAL(18,2), 3.75::DOUBLE, 'del'::VARCHAR)
        ) AS t(pk, c_int, c_dec, c_flt, c_txt);
        CREATE OR REPLACE TABLE diff_wide_r AS
        SELECT * FROM (VALUES
            (1::BIGINT, 10::BIGINT, 100.5::DOUBLE, 1.25::DECIMAL(18,2), 'ok'::VARCHAR),
            (2::BIGINT, 20::BIGINT, 201.0::DOUBLE, 2.50::DECIMAL(18,2), 'new'::VARCHAR),
            (4::BIGINT, 40::BIGINT, 400.0::DOUBLE, 4.00::DECIMAL(18,2), 'add'::VARCHAR)
        ) AS t(pk, c_int, c_dec, c_flt, c_txt);
    )SQL").has_value());
    {
        TableDiffSpec wide;
        wide.left_relation = "diff_wide_l";
        wide.right_relation = "diff_wide_r";
        wide.key_columns = {"pk"};
        wide.compare_columns = {"c_int", "c_dec", "c_flt", "c_txt"};

        auto w_sum = engine->execute_sync(*compiler->compile_table_diff_summary(wide));
        auto w_det = engine->execute_sync(*compiler->compile_table_diff(wide));
        AURRY_EXPECT_TRUE(w_sum.has_value());
        AURRY_EXPECT_TRUE(w_det.has_value());

        std::unordered_map<std::string, int64_t> sum_counts;
        for (const auto& r : w_sum->rows) sum_counts[r[0].text] = cell_to_i64(r[1]);
        std::unordered_map<std::string, int64_t> det_counts;
        for (const auto& r : w_det->rows) det_counts[r[0].text]++;

        AURRY_EXPECT_EQ(sum_counts["一致"], 1);
        AURRY_EXPECT_EQ(sum_counts["变更"], 1);
        AURRY_EXPECT_EQ(sum_counts["删除"], 1);
        AURRY_EXPECT_EQ(sum_counts["新增"], 1);
        AURRY_EXPECT_EQ(det_counts["一致"], sum_counts["一致"]);
        AURRY_EXPECT_EQ(det_counts["变更"], sum_counts["变更"]);
        AURRY_EXPECT_EQ(det_counts["删除"], sum_counts["删除"]);
        AURRY_EXPECT_EQ(det_counts["新增"], sum_counts["新增"]);
    }

    // 9.3 重复键与 NULL 键压力测试（每侧 100 条重复键 + 100 条 NULL 键，杜绝笛卡尔爆炸）
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE diff_dup_l AS
        SELECT 'DUP'::VARCHAR AS pk, i::INTEGER AS v FROM range(100) t(i)
        UNION ALL
        SELECT NULL::VARCHAR AS pk, i::INTEGER AS v FROM range(100) t(i)
        UNION ALL
        SELECT 'ASYM'::VARCHAR AS pk, i::INTEGER AS v FROM range(3) t(i);

        CREATE OR REPLACE TABLE diff_dup_r AS
        SELECT 'DUP'::VARCHAR AS pk, i::INTEGER AS v FROM range(100) t(i)
        UNION ALL
        SELECT NULL::VARCHAR AS pk, i::INTEGER AS v FROM range(100) t(i)
        UNION ALL
        SELECT 'ASYM'::VARCHAR AS pk, i::INTEGER AS v FROM range(2) t(i);
    )SQL").has_value());
    {
        TableDiffSpec dup;
        dup.left_relation = "diff_dup_l";
        dup.right_relation = "diff_dup_r";
        dup.key_columns = {"pk"};
        dup.compare_columns = {"v"};

        auto d_sum = engine->execute_sync(*compiler->compile_table_diff_summary(dup));
        auto d_det = engine->execute_sync(*compiler->compile_table_diff(dup));
        AURRY_EXPECT_TRUE(d_sum.has_value());
        AURRY_EXPECT_TRUE(d_det.has_value());
        AURRY_EXPECT_EQ(d_det->rows.size(), 203u); // 100 DUP + 100 NULL + max(3,2) ASYM

        std::unordered_map<std::string, int64_t> dc;
        for (const auto& r : d_sum->rows) dc[r[0].text] = cell_to_i64(r[1]);
        AURRY_EXPECT_EQ(dc["一致"], 202);
        AURRY_EXPECT_EQ(dc["删除"], 1);
        AURRY_EXPECT_EQ(dc["新增"], 0);
        AURRY_EXPECT_EQ(dc["变更"], 0);
    }

    // 9.4 数值容差精度保护：>53-bit BIGINT 精确比较 + VARCHAR 前导零编码不误判相等
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE diff_prec_l AS
        SELECT * FROM (VALUES
            (1, 9007199254740992::BIGINT, '00100'::VARCHAR, 100.00::DECIMAL(18,2)),
            (2, 9007199254740992::BIGINT, '00200'::VARCHAR, 200.00::DECIMAL(18,2))
        ) AS t(pk, big_id, code, amt);
        CREATE OR REPLACE TABLE diff_prec_r AS
        SELECT * FROM (VALUES
            (1, 9007199254740993::BIGINT, '100'::VARCHAR,   100.005::DECIMAL(18,3)),
            (2, 9007199254740992::BIGINT, '00200'::VARCHAR, 200.005::DECIMAL(18,3))
        ) AS t(pk, big_id, code, amt);
    )SQL").has_value());
    {
        // 无 schema 元数据（走 typeof() 运行时保护）
        TableDiffSpec prec;
        prec.left_relation = "diff_prec_l";
        prec.right_relation = "diff_prec_r";
        prec.key_columns = {"pk"};
        prec.compare_columns = {"big_id", "code", "amt"};
        prec.numeric_tolerance = 0.01;

        auto p_det = engine->execute_sync(*compiler->compile_table_diff(prec));
        auto p_sum = engine->execute_sync(*compiler->compile_table_diff_summary(prec));
        AURRY_EXPECT_TRUE(p_det.has_value());
        AURRY_EXPECT_TRUE(p_sum.has_value());

        std::unordered_map<std::string, std::string> p_status, p_changed;
        for (const auto& r : p_det->rows) {
            p_status[r[2].text] = r[0].text;
            p_changed[r[2].text] = r[1].text;
        }
        AURRY_EXPECT_EQ(p_status["1"], std::string("变更"));
        AURRY_EXPECT_EQ(p_changed["1"], std::string("big_id,code"));
        AURRY_EXPECT_EQ(p_status["2"], std::string("一致"));

        // 带 schema 元数据 + 空 compare_columns 自动解析共同非键列
        TableDiffSpec auto_cols;
        auto_cols.left_relation = "diff_prec_l";
        auto_cols.right_relation = "diff_prec_r";
        auto_cols.key_columns = {"pk"};
        auto_cols.numeric_tolerance = 0.01;
        auto_cols.left_schema = {
            {"pk", "INTEGER", LogicalCategory::Integer, false, false},
            {"big_id", "BIGINT", LogicalCategory::Integer, true, false},
            {"code", "VARCHAR", LogicalCategory::Text, true, true},
            {"amt", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
        };
        auto_cols.right_schema = {
            {"pk", "INTEGER", LogicalCategory::Integer, false, false},
            {"big_id", "BIGINT", LogicalCategory::Integer, true, false},
            {"code", "VARCHAR", LogicalCategory::Text, true, true},
            {"amt", "DECIMAL(18,3)", LogicalCategory::Decimal, true, false},
        };
        auto a_sum = engine->execute_sync(*compiler->compile_table_diff_summary(auto_cols));
        AURRY_EXPECT_TRUE(a_sum.has_value());
        std::unordered_map<std::string, int64_t> ac;
        for (const auto& r : a_sum->rows) ac[r[0].text] = cell_to_i64(r[1]);
        AURRY_EXPECT_EQ(ac["变更"], 1);
        AURRY_EXPECT_EQ(ac["一致"], 1);
    }

    // 9.5 内部列别名防冲突：用户表含 __aurry_l_exists 列仍可正常编译执行
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE diff_clash_l AS
        SELECT * FROM (VALUES (1, 'a'), (2, 'b')) AS t(pk, "__aurry_l_exists");
        CREATE OR REPLACE TABLE diff_clash_r AS
        SELECT * FROM (VALUES (1, 'a'), (2, 'c')) AS t(pk, "__aurry_l_exists");
    )SQL").has_value());
    {
        TableDiffSpec clash;
        clash.left_relation = "diff_clash_l";
        clash.right_relation = "diff_clash_r";
        clash.key_columns = {"pk"};
        clash.compare_columns = {"__aurry_l_exists"};

        auto c_det = engine->execute_sync(*compiler->compile_table_diff(clash));
        auto c_sum = engine->execute_sync(*compiler->compile_table_diff_summary(clash));
        AURRY_EXPECT_TRUE(c_det.has_value());
        AURRY_EXPECT_TRUE(c_sum.has_value());
        AURRY_EXPECT_EQ(c_det->rows.size(), 2u);
        std::unordered_map<std::string, int64_t> cc;
        for (const auto& r : c_sum->rows) cc[r[0].text] = cell_to_i64(r[1]);
        AURRY_EXPECT_EQ(cc["一致"], 1);
        AURRY_EXPECT_EQ(cc["变更"], 1);
    }
}

// ----------------------------------------------------------------------------
// 10. 关联预检 (analyze_join: 1:1 / 1:N / M:N 扇出膨胀警示)
// ----------------------------------------------------------------------------
void test_join_preflight(IQueryEngine* engine) {
    AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
        CREATE OR REPLACE TABLE jp_l1 AS SELECT * FROM (VALUES (1), (2), (3), (4)) AS t(k);
        CREATE OR REPLACE TABLE jp_r_1to1 AS SELECT * FROM (VALUES (1), (2), (5)) AS t(k);
        CREATE OR REPLACE TABLE jp_r_1ton AS SELECT * FROM (VALUES (1), (1), (2), (2), (2)) AS t(k);
        CREATE OR REPLACE TABLE jp_l_mn AS SELECT * FROM (VALUES (1), (1), (1), (2), (2)) AS t(k);
        CREATE OR REPLACE TABLE jp_r_mn AS SELECT * FROM (VALUES (1), (1), (1), (1), (2), (2)) AS t(k);
    )SQL").has_value());

    // 1:1 无膨胀
    auto r1 = engine->analyze_join("SELECT * FROM jp_l1", "jp_r_1to1", {JoinKeyPair{"k", "k", false}});
    AURRY_EXPECT_TRUE(r1.has_value());
    AURRY_EXPECT_EQ(r1->left_rows, 4);
    AURRY_EXPECT_EQ(r1->right_rows, 3);
    AURRY_EXPECT_EQ(r1->left_matched_rows, 2);
    AURRY_EXPECT_TRUE(approx_eq(r1->left_match_rate, 0.5));
    AURRY_EXPECT_EQ(r1->estimated_output_rows, 2);
    AURRY_EXPECT_FALSE(r1->has_fanout_warning);

    // 1:N 膨胀 (k=1: 1*2=2, k=2: 1*3=3 => est=5, matched=2, fanout=2.5)
    auto r2 = engine->analyze_join("SELECT * FROM jp_l1", "jp_r_1ton", {JoinKeyPair{"k", "k", false}});
    AURRY_EXPECT_TRUE(r2.has_value());
    AURRY_EXPECT_EQ(r2->estimated_output_rows, 5);
    AURRY_EXPECT_TRUE(r2->has_fanout_warning);
    AURRY_EXPECT_TRUE(approx_eq(r2->fanout_ratio, 2.5));

    // M:N 爆炸 (k=1: 3*4=12, k=2: 2*2=4 => est=16, matched=5, fanout=3.2)
    auto r3 = engine->analyze_join("SELECT * FROM jp_l_mn", "jp_r_mn", {JoinKeyPair{"k", "k", false}});
    AURRY_EXPECT_TRUE(r3.has_value());
    AURRY_EXPECT_EQ(r3->estimated_output_rows, 16);
    AURRY_EXPECT_TRUE(r3->has_fanout_warning);
    AURRY_EXPECT_TRUE(!r3->warning_text.empty());
}

// ----------------------------------------------------------------------------
// 11. SQL 工作台后端: 多语句切分、格式化幂等、$var 参数绑定、EXPLAIN ANALYZE、真实取消 < 500ms
// ----------------------------------------------------------------------------
void test_sql_workbench_backend(IQueryEngine* engine, IPipelineCompiler* compiler) {
    // 11a. 多语句切分（字符串与注释中的分号不切分）
    const std::string script =
        "-- 首条; 注释\n"
        "SELECT 'a;b' AS s1;\n"
        "/* 块;注释 */\n"
        "SELECT 2 AS n2;\n"
        "SELECT 3 AS n3";
    auto spans = compiler->split_statements(script);
    AURRY_EXPECT_EQ(spans.size(), 3u);
    AURRY_EXPECT_TRUE(spans[0].sql.find("'a;b'") != std::string::npos);

    // 11b. 格式化幂等性与执行等价性
    const std::string messy_sql =
        "with t1 as (select region, sum(amount) as total_amt from sales_win "
        "where amount >= 100 group by region) select region, total_amt from t1 order by total_amt desc";
    const std::string fmt1 = compiler->format_sql(messy_sql);
    const std::string fmt2 = compiler->format_sql(fmt1);
    AURRY_EXPECT_EQ(fmt1, fmt2);
    auto orig_res = engine->execute_sync(messy_sql);
    auto fmt_res = engine->execute_sync(fmt1);
    AURRY_EXPECT_TRUE(orig_res.has_value() && fmt_res.has_value());
    AURRY_EXPECT_EQ(orig_res->rows.size(), fmt_res->rows.size());

    // 11c. $var 参数替换（忽略字符串和注释中的 $var，支持转义防注入）
    const std::string param_sql =
        "-- $ignored_in_comment\n"
        "SELECT '$not_a_param' AS tag, COUNT(*) AS cnt\n"
        "FROM sales_win\n"
        "WHERE region = $reg AND amount >= $min_amt AND dt >= $since_dt";
    auto sub = compiler->substitute_params(
        param_sql,
        {
            SqlParamDef{"reg", "text", "华东"},
            SqlParamDef{"min_amt", "number", "200"},
            SqlParamDef{"since_dt", "date", "2025-02-01"},
        });
    AURRY_EXPECT_TRUE(sub.has_value());
    AURRY_EXPECT_TRUE(sub->find("'$not_a_param'") != std::string::npos);
    auto pres = engine->execute_sync(*sub);
    AURRY_EXPECT_TRUE(pres.has_value());
    AURRY_EXPECT_EQ(pres->rows[0][0].text, std::string("$not_a_param"));
    AURRY_EXPECT_EQ(cell_to_i64(pres->rows[0][1]), 3);

    // 11d. EXPLAIN ANALYZE 树解析
    auto ex = engine->explain_analyze(
        "SELECT region, COUNT(*) AS cnt, SUM(amount) AS total FROM sales_win GROUP BY region ORDER BY total DESC");
    AURRY_EXPECT_TRUE(ex.has_value());
    AURRY_EXPECT_TRUE(!ex->op_name.empty());
    AURRY_EXPECT_TRUE(ex->timing_ms >= 0.0);
    AURRY_EXPECT_TRUE(!ex->children.empty());

    // 11e. 真实重型查询 QueryHandle::cancel() 延迟验证 (< 500ms)
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    bool was_cancelled = false;
    auto cancel_req_time = std::chrono::steady_clock::now();
    double cancel_latency_ms = 0.0;

    // 真实 CPU 密集型大笛卡尔积哈希聚合，正常执行需要数秒以上
    const std::string heavy_sql =
        "SELECT COUNT(*), SUM(HASH(a.i, b.i)) "
        "FROM range(0, 60000) AS a(i) CROSS JOIN range(0, 10000) AS b(i)";

    QueryHandle handle = engine->submit_query(
        QueryLane::Sql, "cancel_bench", heavy_sql, 100,
        [&](Result<QueryResultTable> res) {
            auto end_t = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lk(mu);
            cancel_latency_ms =
                std::chrono::duration<double, std::milli>(end_t - cancel_req_time).count();
            was_cancelled = (!res.has_value() && res.error().code == ErrorCode::Cancelled);
            done = true;
            cv.notify_one();
        });

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    cancel_req_time = std::chrono::steady_clock::now();
    handle.cancel();

    {
        std::unique_lock<std::mutex> lk(mu);
        bool finished = cv.wait_for(lk, std::chrono::seconds(5), [&] { return done; });
        AURRY_EXPECT_TRUE(finished);
    }
    AURRY_EXPECT_TRUE(was_cancelled);
    AURRY_EXPECT_TRUE(cancel_latency_ms < 500.0);
    std::cout << "[e2e_pipeline] 重型查询真实 Interrupt 取消延迟: "
              << cancel_latency_ms << " ms (< 500 ms)\n";
}

// ----------------------------------------------------------------------------
// 12. DuckDB 2.0.1 分析原语扩展端到端验证
//     (分组 Top-N、RANGE 间隔窗口、CumulativePct/PctChange、FILTER/ArgMax/ArgMin、
//      多指标 PIVOT、会计负数解析、DateTrunc/NullIfBlank/FillFromColumn、JSON/STRUCT/LIST 提取)
// ----------------------------------------------------------------------------
void test_v6_duckdb_analytics_e2e(IQueryEngine* engine, IPipelineCompiler* compiler) {
    // 12a. SortSlice 分组 Top-N 与带偏移 LimitOffset (QUALIFY ROW_NUMBER)
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE grp_scores AS
            SELECT * FROM (VALUES
                ('A', 'p1', 100),
                ('A', 'p2', 300),
                ('A', 'p3', 200),
                ('A', 'p4', 50),
                ('B', 'q1', 400),
                ('B', 'q2', 150),
                ('B', 'q3', 250)
            ) AS t(grp, item, score);
        )SQL").has_value());

        PipelineDef p;
        p.source_relation = "grp_scores";
        SortSliceSpec ss;
        ss.partition_by = {"grp"};
        ss.slice_mode = SliceMode::TopN;
        ss.rank_column = "score";
        ss.limit = 2;
        p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "每组Top2", true, ss});

        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        auto res = engine->execute_sync(compiled->sql + " ORDER BY \"grp\" ASC, \"score\" DESC");
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 4u);
        AURRY_EXPECT_EQ(res->rows[0][1].text, std::string("p2")); // A: 300
        AURRY_EXPECT_EQ(res->rows[1][1].text, std::string("p3")); // A: 200
        AURRY_EXPECT_EQ(res->rows[2][1].text, std::string("q1")); // B: 400
        AURRY_EXPECT_EQ(res->rows[3][1].text, std::string("q3")); // B: 250

        // Per-group LimitOffset (rank 2 only: limit=1, offset=1)
        ss.slice_mode = SliceMode::LimitOffset;
        ss.sort_keys = {SortSpec{"score", false, true}};
        ss.limit = 1;
        ss.offset = 1;
        p.steps[0].spec = ss;
        auto lo_sql = compiler->compile(p);
        AURRY_EXPECT_TRUE(lo_sql.has_value());
        auto lo_res = engine->execute_sync(lo_sql->sql + " ORDER BY \"grp\" ASC");
        AURRY_EXPECT_TRUE(lo_res.has_value());
        AURRY_EXPECT_EQ(lo_res->rows.size(), 2u);
        AURRY_EXPECT_EQ(lo_res->rows[0][1].text, std::string("p3")); // A #2
        AURRY_EXPECT_EQ(lo_res->rows[1][1].text, std::string("q3")); // B #2
    }

    // 12b. Gapped-date RANGE INTERVAL 窗口 + CumulativePct + PctChange
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE gapped_ts AS
            SELECT * FROM (VALUES
                ('East', DATE '2025-01-01', 100.0),
                ('East', DATE '2025-01-03', 200.0),
                ('East', DATE '2025-01-15', 300.0),
                ('Zero', DATE '2025-01-01', 0.0),
                ('Zero', DATE '2025-01-02', 0.0)
            ) AS t(region, dt, amt);
        )SQL").has_value());

        PipelineDef p;
        p.source_relation = "gapped_ts";
        ComputeWindowSpec cw;

        ComputeItem rng;
        rng.output_column = "roll_7d";
        rng.mode = ComputeMode::Window;
        rng.window_func = WindowFunc::Sum;
        rng.target_column = "amt";
        rng.partition_by = {"region"};
        rng.order_by = {SortSpec{"dt", true, false}};
        rng.frame = WindowFrameMode::RangeInterval;
        rng.range_preceding_value = 7;
        rng.range_following_value = 0;
        rng.range_unit = "DAY";
        cw.items.push_back(rng);

        ComputeItem cp;
        cp.output_column = "cum_pct";
        cp.mode = ComputeMode::Window;
        cp.window_func = WindowFunc::CumulativePct;
        cp.target_column = "amt";
        cp.partition_by = {"region"};
        cp.order_by = {SortSpec{"dt", true, false}};
        cw.items.push_back(cp);

        ComputeItem pc;
        pc.output_column = "pct_chg";
        pc.mode = ComputeMode::Window;
        pc.window_func = WindowFunc::PctChange;
        pc.target_column = "amt";
        pc.partition_by = {"region"};
        pc.order_by = {SortSpec{"dt", true, false}};
        pc.offset = 1;
        cw.items.push_back(pc);

        p.steps.push_back(PipelineStep{"w1", StepKind::ComputeWindow, "时序窗口", true, cw});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        auto res = engine->execute_sync(compiled->sql + " ORDER BY \"region\" ASC, \"dt\" ASC");
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 5u);

        // East 2025-01-01: roll_7d=100, cum_pct=100/600, pct_chg=NULL
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[0][3]), 100.0));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[0][4]), 100.0 / 600.0));
        AURRY_EXPECT_TRUE(res->rows[0][5].is_null);

        // East 2025-01-03 (2 days after 01-01 -> within 7 DAY): roll_7d=300, cum_pct=300/600=0.5, pct_chg=(200-100)/100=1.0
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][3]), 300.0));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][4]), 0.5));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][5]), 1.0));

        // East 2025-01-15 (12 days after 01-03 -> outside 7 DAY!): roll_7d=300 (NOT 600!), cum_pct=1.0, pct_chg=(300-200)/200=0.5
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[2][3]), 300.0));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[2][4]), 1.0));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[2][5]), 0.5));

        // Zero partition: NULLIF guards divide-by-zero -> cum_pct=NULL, pct_chg=NULL
        AURRY_EXPECT_TRUE(res->rows[3][4].is_null);
        AURRY_EXPECT_TRUE(res->rows[4][4].is_null);
        AURRY_EXPECT_TRUE(res->rows[4][5].is_null);
    }

    // 12c. Conditional FILTER aggregates, ArgMax/ArgMin, and Multi-metric PIVOT
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE agg_orders AS
            SELECT * FROM (VALUES
                ('East', 'Q1', DATE '2025-01-10', 'paid',     100.0),
                ('East', 'Q1', DATE '2025-02-20', 'refunded', 40.0),
                ('East', 'Q2', DATE '2025-04-05', 'paid',     250.0),
                ('West', 'Q1', DATE '2025-01-15', 'paid',     300.0),
                ('West', 'Q2', DATE '2025-05-01', 'pending',  120.0)
            ) AS t(region, qtr, order_date, status, amount);
        )SQL").has_value());

        PipelineDef p;
        p.source_relation = "agg_orders";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region"};

        AggSpec paid_sum;
        paid_sum.func = AggFunc::Sum;
        paid_sum.column = "amount";
        paid_sum.alias = "paid_sum";
        paid_sum.filter = FilterNode::make_condition("status", FilterOp::Eq, "paid", "text");
        agg.aggregations.push_back(paid_sum);

        AggSpec latest_st;
        latest_st.func = AggFunc::ArgMax;
        latest_st.column = "status";
        latest_st.order_column = "order_date";
        latest_st.alias = "latest_status";
        agg.aggregations.push_back(latest_st);

        AggSpec first_amt;
        first_amt.func = AggFunc::ArgMin;
        first_amt.column = "amount";
        first_amt.order_column = "order_date";
        first_amt.alias = "first_amount";
        agg.aggregations.push_back(first_amt);

        p.steps.push_back(PipelineStep{"a1", StepKind::AggregatePivot, "条件与极值", true, agg});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        auto res = engine->execute_sync(compiled->sql + " ORDER BY \"region\" ASC");
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 2u);
        // East: paid_sum=350, latest_status='paid' (2025-04-05), first_amount=100 (2025-01-10)
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[0][1]), 350.0));
        AURRY_EXPECT_EQ(res->rows[0][2].text, std::string("paid"));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[0][3]), 100.0));
        // West: paid_sum=300, latest_status='pending' (2025-05-01), first_amount=300 (2025-01-15)
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][1]), 300.0));
        AURRY_EXPECT_EQ(res->rows[1][2].text, std::string("pending"));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][3]), 300.0));

        // Multi-metric PIVOT: SUM(amount) AS rev, COUNT(*) FILTER (WHERE status='paid') AS paid_cnt
        PipelineDef mp;
        mp.source_relation = "agg_orders";
        AggregatePivotSpec mpiv;
        mpiv.mode = AggregateMode::Pivot;
        mpiv.pivot.row_keys = {"region"};
        mpiv.pivot.pivot_column = "qtr";
        mpiv.pivot.in_values = {"Q1", "Q2"};
        AggSpec m1;
        m1.func = AggFunc::Sum;
        m1.column = "amount";
        m1.alias = "rev";
        AggSpec m2;
        m2.func = AggFunc::CountAll;
        m2.alias = "paid_cnt";
        m2.filter = FilterNode::make_condition("status", FilterOp::Eq, "paid", "text");
        mpiv.pivot.aggregations = {m1, m2};
        mp.steps.push_back(PipelineStep{"p1", StepKind::AggregatePivot, "多指标透视", true, mpiv});

        auto mp_sql = compiler->compile(mp);
        AURRY_EXPECT_TRUE(mp_sql.has_value());
        auto mp_res = engine->execute_sync(mp_sql->sql + " ORDER BY \"region\" ASC");
        AURRY_EXPECT_TRUE(mp_res.has_value());
        AURRY_EXPECT_EQ(mp_res->rows.size(), 2u);
        // Columns: region, Q1_rev, Q1_paid_cnt, Q2_rev, Q2_paid_cnt
        AURRY_EXPECT_EQ(mp_res->columns.size(), 5u);
        // East: Q1_rev=140, Q1_paid_cnt=1, Q2_rev=250, Q2_paid_cnt=1
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(mp_res->rows[0][1]), 140.0));
        AURRY_EXPECT_EQ(cell_to_i64(mp_res->rows[0][2]), 1);
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(mp_res->rows[0][3]), 250.0));
        AURRY_EXPECT_EQ(cell_to_i64(mp_res->rows[0][4]), 1);
        // West: Q1_rev=300, Q1_paid_cnt=1, Q2_rev=120, Q2_paid_cnt=0
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(mp_res->rows[1][1]), 300.0));
        AURRY_EXPECT_EQ(cell_to_i64(mp_res->rows[1][2]), 1);
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(mp_res->rows[1][3]), 120.0));
        AURRY_EXPECT_EQ(cell_to_i64(mp_res->rows[1][4]), 0);
    }

    // 12d. ColumnOps: accounting negatives clean_numeric, DateTrunc, NullIfBlank,
    //      FillFromColumn, JSON extraction, and nested STRUCT / LIST extraction
    {
        AURRY_EXPECT_TRUE(engine->execute_ddl(R"SQL(
            CREATE OR REPLACE TABLE semi_struct AS
            SELECT
                1 AS id,
                '(1,234.50)' AS raw_amt,
                TIMESTAMP '2025-03-19 14:25:00' AS ts,
                '   ' AS note,
                CAST(NULL AS VARCHAR) AS phone,
                '138-0000-0001' AS backup_phone,
                '{"user":{"name":"Alice"},"score":98}' AS json_col,
                {'address': {'city': 'Shanghai'}} AS profile_struct,
                [{'sku': 'SKU-1'}, {'sku': 'SKU-2'}] AS items_list
            UNION ALL
            SELECT
                2,
                '€99.50',
                TIMESTAMP '2025-07-04 08:00:00',
                'ok',
                '139-1111-2222',
                '138-0000-0002',
                '{"user":{"name":"Bob"},"score":85}',
                {'address': {'city': 'Beijing'}},
                [{'sku': 'SKU-9'}]
            UNION ALL
            SELECT
                3,
                '£1,000.00',
                TIMESTAMP '2025-11-22 23:59:59',
                '',
                NULL,
                '138-0000-0003',
                '{"user":{"name":"Cara"},"score":77}',
                {'address': {'city': 'Shenzhen'}},
                [{'sku': 'SKU-7'}, {'sku': 'SKU-8'}]
            UNION ALL
            SELECT
                4,
                '45.5%',
                TIMESTAMP '2025-01-05 00:00:00',
                'hi',
                '137-3333-4444',
                NULL,
                '{"user":{"name":"Dan"},"score":91}',
                {'address': {'city': 'Hangzhou'}},
                [{'sku': 'SKU-3'}];
        )SQL").has_value());

        PipelineDef p;
        p.source_relation = "semi_struct";
        ColumnOpsSpec co;

        ColumnAction cn;
        cn.op = ColumnActionKind::Cast;
        cn.column = "raw_amt";
        cn.target_type = "DOUBLE";
        cn.safe_try_cast = true;
        cn.clean_numeric = true;
        co.actions.push_back(cn);

        ColumnAction dt;
        dt.op = ColumnActionKind::DateTrunc;
        dt.column = "ts";
        dt.date_trunc_unit = "month";
        dt.output_column = "ts_month";
        co.actions.push_back(dt);

        ColumnAction nib;
        nib.op = ColumnActionKind::NullIfBlank;
        nib.column = "note";
        co.actions.push_back(nib);

        ColumnAction ffc;
        ffc.op = ColumnActionKind::FillFromColumn;
        ffc.column = "phone";
        ffc.fallback_column = "backup_phone";
        ffc.output_column = "best_phone";
        co.actions.push_back(ffc);

        ColumnAction jname;
        jname.op = ColumnActionKind::JsonExtract;
        jname.column = "json_col";
        jname.json_path = "$.user.name";
        jname.json_extract_as_string = true;
        jname.output_column = "uname";
        co.actions.push_back(jname);

        ColumnAction jscore;
        jscore.op = ColumnActionKind::JsonExtract;
        jscore.column = "json_col";
        jscore.json_path = "$.score";
        jscore.json_extract_as_string = false;
        jscore.output_column = "score_raw";
        co.actions.push_back(jscore);

        ColumnAction scity;
        scity.op = ColumnActionKind::JsonExtract;
        scity.column = "profile_struct";
        scity.json_path = "address.city";
        scity.output_column = "city";
        co.actions.push_back(scity);

        ColumnAction lsku;
        lsku.op = ColumnActionKind::JsonExtract;
        lsku.column = "items_list";
        lsku.json_path = "[1].sku";
        lsku.output_column = "first_sku";
        co.actions.push_back(lsku);

        p.steps.push_back(PipelineStep{"c1", StepKind::ColumnOps, "半结构化清洗", true, co});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        auto res = engine->execute_sync(compiled->sql + " ORDER BY \"id\" ASC");
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_EQ(res->rows.size(), 4u);

        auto col_idx = [&](const std::string& name) -> size_t {
            for (size_t i = 0; i < res->columns.size(); ++i) {
                if (res->columns[i].name == name) return i;
            }
            return res->columns.size();
        };
        const size_t i_amt = col_idx("raw_amt");
        const size_t i_month = col_idx("ts_month");
        const size_t i_note = col_idx("note");
        const size_t i_phone = col_idx("best_phone");
        const size_t i_uname = col_idx("uname");
        const size_t i_score = col_idx("score_raw");
        const size_t i_city = col_idx("city");
        const size_t i_sku = col_idx("first_sku");

        // Accounting negative & currency/percent parsing
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[0][i_amt]), -1234.50));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[1][i_amt]), 99.50));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[2][i_amt]), 1000.00));
        AURRY_EXPECT_TRUE(approx_eq(cell_to_double(res->rows[3][i_amt]), 45.5));

        // DateTrunc('month')
        AURRY_EXPECT_TRUE(res->rows[0][i_month].text.starts_with("2025-03-01"));
        AURRY_EXPECT_TRUE(res->rows[1][i_month].text.starts_with("2025-07-01"));

        // NullIfBlank
        AURRY_EXPECT_TRUE(res->rows[0][i_note].is_null);
        AURRY_EXPECT_EQ(res->rows[1][i_note].text, std::string("ok"));
        AURRY_EXPECT_TRUE(res->rows[2][i_note].is_null);

        // FillFromColumn
        AURRY_EXPECT_EQ(res->rows[0][i_phone].text, std::string("138-0000-0001"));
        AURRY_EXPECT_EQ(res->rows[1][i_phone].text, std::string("139-1111-2222"));

        // JSON extraction (string & raw)
        AURRY_EXPECT_EQ(res->rows[0][i_uname].text, std::string("Alice"));
        AURRY_EXPECT_EQ(res->rows[1][i_uname].text, std::string("Bob"));
        AURRY_EXPECT_EQ(res->rows[0][i_score].text, std::string("98"));

        // Nested STRUCT & LIST extraction
        AURRY_EXPECT_EQ(res->rows[0][i_city].text, std::string("Shanghai"));
        AURRY_EXPECT_EQ(res->rows[2][i_city].text, std::string("Shenzhen"));
        AURRY_EXPECT_EQ(res->rows[0][i_sku].text, std::string("SKU-1"));
        AURRY_EXPECT_EQ(res->rows[1][i_sku].text, std::string("SKU-9"));
    }
}

} // namespace

int main() {
    auto engine = create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    auto compiler = create_pipeline_compiler();

    seed_base_tables(engine.get());

    test_column_ops(engine.get(), compiler.get());
    test_filter_all_20_ops(engine.get(), compiler.get());
    test_compute_and_all_15_windows(engine.get(), compiler.get());
    test_aggregate_pivot_unpivot(engine.get(), compiler.get());
    test_join_and_set_ops(engine.get(), compiler.get());
    test_dedupe_and_reproducible_sample(engine.get(), compiler.get());
    test_sort_rawsql_timetravel_and_special_idents(engine.get(), compiler.get());
    test_drill_through_and_hierarchies(engine.get(), compiler.get());
    test_universal_table_diff(engine.get(), compiler.get());
    test_join_preflight(engine.get());
    test_sql_workbench_backend(engine.get(), compiler.get());
    test_v6_duckdb_analytics_e2e(engine.get(), compiler.get());

    return aurry_test_summary("test_e2e_pipeline");
}
