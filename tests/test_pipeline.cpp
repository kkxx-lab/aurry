#include "pipeline/diff_compiler.hpp"
#include "pipeline/drill_compiler.hpp"
#include "pipeline/pipeline_codec.hpp"
#include "pipeline/pipeline_factory.hpp"
#include "pipeline/sql_compiler.hpp"
#include "pipeline/sql_formatter.hpp"
#include "tests/test_harness.hpp"

#include <string>
#include <string_view>

using namespace aurry;

namespace {

bool contains(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

// ============================================================================
// 1. 空流水线、时间旅行、禁用步骤、标识符与注释安全转义
// ============================================================================
void test_empty_time_travel_and_quoting() {
    auto compiler = create_pipeline_compiler();
    AURRY_EXPECT_TRUE(compiler != nullptr);

    // 空数据源校验
    PipelineDef empty_src;
    auto err_empty = compiler->compile(empty_src);
    AURRY_EXPECT_FALSE(err_empty.has_value());
    AURRY_EXPECT_TRUE(contains(err_empty.error().message, "数据源"));

    // 空步骤流水线 + 含中文与双引号表名
    PipelineDef p;
    p.source_relation = "2025年\"销售\"明细";
    auto r0 = compiler->compile(p);
    AURRY_EXPECT_TRUE(r0.has_value());
    AURRY_EXPECT_EQ(r0->final_cte_name, std::string("_src"));
    AURRY_EXPECT_TRUE(r0->step_ctes.empty());
    AURRY_EXPECT_TRUE(contains(r0->sql, "-- 数据源"));
    AURRY_EXPECT_TRUE(contains(r0->sql, "\"2025年\"\"销售\"\"明细\""));
    AURRY_EXPECT_TRUE(contains(r0->sql, "SELECT * FROM _src"));

    // schema.table vs 文件名含点号
    PipelineDef p_schema;
    p_schema.source_relation = "main.orders_2025";
    auto rs = compiler->compile(p_schema);
    AURRY_EXPECT_TRUE(rs.has_value());
    AURRY_EXPECT_TRUE(contains(rs->sql, "\"main\".\"orders_2025\""));

    PipelineDef p_dotfile;
    p_dotfile.source_relation = "sales_2025.csv";
    auto rd = compiler->compile(p_dotfile);
    AURRY_EXPECT_TRUE(rd.has_value());
    AURRY_EXPECT_TRUE(contains(rd->sql, "\"sales_2025.csv\""));

    // 时间旅行与禁用步骤跳过 + 注释换行清洗防注入
    PipelineDef p_tt;
    p_tt.source_relation = "orders";
    {
        FilterSpec fs;
        fs.root = FilterNode::make_condition("amount", FilterOp::Gt, "100", "number");
        p_tt.steps.push_back(PipelineStep{"s1", StepKind::Filter, "第一步\nDROP TABLE orders;--", true, fs});
    }
    {
        FilterSpec fs;
        fs.root = FilterNode::make_condition("region", FilterOp::Eq, "华东", "text");
        p_tt.steps.push_back(PipelineStep{"s2", StepKind::Filter, "已禁用步骤", false, fs});
    }
    {
        SortSliceSpec ss;
        ss.sort_keys.push_back(SortSpec{"amount", false, false});
        ss.slice_mode = SliceMode::LimitOffset;
        ss.limit = 50;
        p_tt.steps.push_back(PipelineStep{"s3", StepKind::SortSlice, "取前50", true, ss});
    }

    // up_to_step = -1 仅编译 _src
    auto tt_src = compiler->compile(p_tt, -1);
    AURRY_EXPECT_TRUE(tt_src.has_value());
    AURRY_EXPECT_EQ(tt_src->final_cte_name, std::string("_src"));
    AURRY_EXPECT_FALSE(contains(tt_src->sql, "step_1"));

    // up_to_step = 0 仅到 step_1，且多行标签不会逃逸注释行
    auto tt_0 = compiler->compile(p_tt, 0);
    AURRY_EXPECT_TRUE(tt_0.has_value());
    AURRY_EXPECT_EQ(tt_0->final_cte_name, std::string("step_1"));
    AURRY_EXPECT_EQ(tt_0->step_ctes.size(), size_t{1});
    AURRY_EXPECT_TRUE(contains(tt_0->sql, "-- 步骤 1 [条件筛选]: 第一步 DROP TABLE orders;--\nstep_1 AS"));

    // 完整编译：跳过已禁用步骤 2，step_3 直接读取 step_1
    auto tt_all = compiler->compile(p_tt);
    AURRY_EXPECT_TRUE(tt_all.has_value());
    AURRY_EXPECT_EQ(tt_all->final_cte_name, std::string("step_3"));
    AURRY_EXPECT_EQ(tt_all->step_ctes.size(), size_t{2});
    AURRY_EXPECT_FALSE(contains(tt_all->sql, "step_2"));
    AURRY_EXPECT_TRUE(contains(tt_all->sql, "FROM step_1"));
    AURRY_EXPECT_TRUE(contains(tt_all->sql, "SELECT * FROM step_3"));
}

// ============================================================================
// 2. 原语 (1): ColumnOps — 全操作组合与链式子 CTE 防重复别名
// ============================================================================
void test_primitive_column_ops() {
    auto compiler = create_pipeline_compiler();
    PipelineDef p;
    p.source_relation = "raw_orders";

    ColumnOpsSpec co;
    // 重命名 -> 链式冲突重命名 -> 类型转换 -> 空值填充 -> 左右裁剪 -> 正则替换 -> 大小写 -> 拆分 -> 投影
    auto make_rename = [](std::string col, std::string new_name) {
        ColumnAction a;
        a.op = ColumnActionKind::Rename;
        a.column = std::move(col);
        a.new_name = std::move(new_name);
        return a;
    };
    co.actions.push_back(make_rename("amt", "amount"));
    co.actions.push_back(make_rename("amount", "总金额"));
    ColumnAction cast_act;
    cast_act.op = ColumnActionKind::Cast;
    cast_act.column = "总金额";
    cast_act.target_type = "DECIMAL(18,2)";
    cast_act.safe_try_cast = true;
    co.actions.push_back(cast_act);

    ColumnAction fill_act;
    fill_act.op = ColumnActionKind::FillNull;
    fill_act.column = "总金额";
    fill_act.fill_value = "0";
    fill_act.value_type = "number";
    co.actions.push_back(fill_act);

    ColumnAction strict_cast;
    strict_cast.op = ColumnActionKind::Cast;
    strict_cast.column = "qty";
    strict_cast.target_type = "BIGINT";
    strict_cast.safe_try_cast = false;
    co.actions.push_back(strict_cast);

    ColumnAction trim_act;
    trim_act.op = ColumnActionKind::Trim;
    trim_act.column = "remark";
    trim_act.trim_mode = "both";
    co.actions.push_back(trim_act);

    ColumnAction ltrim_act;
    ltrim_act.op = ColumnActionKind::Trim;
    ltrim_act.column = "code_a";
    ltrim_act.trim_mode = "left";
    co.actions.push_back(ltrim_act);

    ColumnAction rtrim_act;
    rtrim_act.op = ColumnActionKind::Trim;
    rtrim_act.column = "code_b";
    rtrim_act.trim_mode = "right";
    co.actions.push_back(rtrim_act);

    ColumnAction rx_act;
    rx_act.op = ColumnActionKind::RegexReplace;
    rx_act.column = "remark";
    rx_act.pattern = "\\s+";
    rx_act.replacement = " ";
    rx_act.regex_global = true;
    co.actions.push_back(rx_act);

    ColumnAction upper_act;
    upper_act.op = ColumnActionKind::Upper;
    upper_act.column = "code_a";
    co.actions.push_back(upper_act);

    ColumnAction lower_act;
    lower_act.op = ColumnActionKind::Lower;
    lower_act.column = "code_b";
    co.actions.push_back(lower_act);

    ColumnAction split_act;
    split_act.op = ColumnActionKind::Split;
    split_act.column = "full_code";
    split_act.delimiter = "-";
    split_act.parts = {{1, "前缀编码"}, {2, "后缀编码"}};
    co.actions.push_back(split_act);

    co.hidden_columns = {"raw_note"};

    p.steps.push_back(PipelineStep{"s1", StepKind::ColumnOps, "清洗列", true, co});
    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    AURRY_EXPECT_EQ(res->final_cte_name, std::string("step_1"));
    AURRY_EXPECT_TRUE(contains(res->sql, "step_1_1 AS"));
    AURRY_EXPECT_TRUE(contains(res->sql, "RENAME"));
    AURRY_EXPECT_TRUE(contains(res->sql, "COALESCE(TRY_CAST(\"总金额\" AS DECIMAL(18,2)), 0) AS \"总金额\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "CAST(\"qty\" AS BIGINT) AS \"qty\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "REGEXP_REPLACE(CAST(TRIM(\"remark\") AS VARCHAR), '\\s+', ' ', 'g') AS \"remark\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "UPPER(LTRIM(\"code_a\")) AS \"code_a\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "LOWER(RTRIM(\"code_b\")) AS \"code_b\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "SPLIT_PART(CAST(\"full_code\" AS VARCHAR), '-', 1) AS \"前缀编码\""));
    AURRY_EXPECT_TRUE(contains(res->sql, "EXCLUDE (\"raw_note\")"));

    // selected_columns 显式列重排
    ColumnOpsSpec sel_spec;
    sel_spec.selected_columns = {"总金额", "前缀编码", "remark"};
    p.steps.push_back(PipelineStep{"s2", StepKind::ColumnOps, "重排列序", true, sel_spec});
    auto res2 = compiler->compile(p);
    AURRY_EXPECT_TRUE(res2.has_value());
    AURRY_EXPECT_TRUE(contains(res2->sql, "\"总金额\",\n        \"前缀编码\",\n        \"remark\""));

    // 注入拦截：非法数据类型
    PipelineDef bad_p;
    bad_p.source_relation = "t";
    ColumnOpsSpec bad_co;
    ColumnAction bad_cast;
    bad_cast.op = ColumnActionKind::Cast;
    bad_cast.column = "x";
    bad_cast.target_type = "INT; DROP TABLE t";
    bad_co.actions.push_back(bad_cast);
    bad_p.steps.push_back(PipelineStep{"b1", StepKind::ColumnOps, "", true, bad_co});
    AURRY_EXPECT_FALSE(compiler->compile(bad_p).has_value());
}

// ============================================================================
// 3. 原语 (2): Filter — 全部 20 运算符、递归嵌套、列间对比、LIKE 转义、大批量 IN
// ============================================================================
void test_primitive_filter_all_20_ops() {
    auto compiler = create_pipeline_compiler();
    PipelineDef p;
    p.source_relation = "items";

    FilterNode root = FilterNode::make_group(LogicOp::And, false);
    root.children.push_back(FilterNode::make_condition("a", FilterOp::Eq, "O'Brien", "text"));
    root.children.push_back(FilterNode::make_condition("b", FilterOp::Neq, "10", "number"));
    root.children.push_back(FilterNode::make_condition("c", FilterOp::Gt, "2025-01-01", "date"));
    root.children.push_back(FilterNode::make_condition("d", FilterOp::Gte, "2025-01-01 08:00:00", "timestamp"));
    root.children.push_back(FilterNode::make_condition("e", FilterOp::Lt, "500", "number"));
    root.children.push_back(FilterNode::make_condition("f", FilterOp::Lte, "true", "bool"));

    auto bet = FilterNode::make_condition("g", FilterOp::Between, "10", "number");
    bet.value2 = "99.5";
    root.children.push_back(bet);

    auto nbet = FilterNode::make_condition("h", FilterOp::NotBetween, "1", "number");
    nbet.value2 = "5";
    root.children.push_back(nbet);

    // LIKE 通配符转义与大小写区分
    auto c1 = FilterNode::make_condition("txt", FilterOp::Contains, "50%_a\\b", "text");
    c1.case_sensitive = false; // ILIKE
    root.children.push_back(c1);

    auto c2 = FilterNode::make_condition("txt", FilterOp::NotContains, "test", "text");
    c2.case_sensitive = true; // NOT LIKE
    root.children.push_back(c2);

    auto sw = FilterNode::make_condition("code", FilterOp::StartsWith, "A_1", "text");
    sw.case_sensitive = true;
    root.children.push_back(sw);

    auto ew = FilterNode::make_condition("code", FilterOp::EndsWith, "%Z", "text");
    ew.case_sensitive = false;
    root.children.push_back(ew);

    auto rx1 = FilterNode::make_condition("email", FilterOp::Regex, "^[a-z]+@", "text");
    rx1.case_sensitive = false;
    root.children.push_back(rx1);

    auto rx2 = FilterNode::make_condition("email", FilterOp::NotRegex, "spam", "text");
    rx2.case_sensitive = true;
    root.children.push_back(rx2);

    // 嵌套 OR + NOT 组：空值、空白、列间比较、大批量 IN/NOT IN
    FilterNode sub_or = FilterNode::make_group(LogicOp::Or, true);
    sub_or.children.push_back(FilterNode::make_condition("n1", FilterOp::IsNull));
    sub_or.children.push_back(FilterNode::make_condition("n2", FilterOp::IsNotNull));
    sub_or.children.push_back(FilterNode::make_condition("n3", FilterOp::IsBlank));
    sub_or.children.push_back(FilterNode::make_condition("n4", FilterOp::IsNotBlank));

    auto col_cmp = FilterNode::make_condition("actual", FilterOp::Gt, "budget");
    col_cmp.compare_to_column = true;
    sub_or.children.push_back(col_cmp);

    FilterNode in_big;
    in_big.is_group = false;
    in_big.column = "account_no";
    in_big.op = FilterOp::InList;
    in_big.value_type = "text";
    for (int i = 0; i < 60; ++i) {
        in_big.values.push_back("00010000" + std::to_string(i));
    }
    sub_or.children.push_back(in_big);

    FilterNode not_in;
    not_in.is_group = false;
    not_in.column = "status";
    not_in.op = FilterOp::NotInList;
    not_in.value_type = "text";
    not_in.values = {"已关闭", "异常"};
    sub_or.children.push_back(not_in);

    root.children.push_back(sub_or);

    p.steps.push_back(PipelineStep{"f1", StepKind::Filter, "全运算符组合", true, FilterSpec{root}});
    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    const std::string& sql = res->sql;

    AURRY_EXPECT_TRUE(contains(sql, "\"a\" = 'O''Brien'"));
    AURRY_EXPECT_TRUE(contains(sql, "\"b\" <> 10"));
    AURRY_EXPECT_TRUE(contains(sql, "\"c\" > DATE '2025-01-01'"));
    AURRY_EXPECT_TRUE(contains(sql, "\"d\" >= TIMESTAMP '2025-01-01 08:00:00'"));
    AURRY_EXPECT_TRUE(contains(sql, "\"e\" < 500"));
    AURRY_EXPECT_TRUE(contains(sql, "\"f\" <= TRUE"));
    AURRY_EXPECT_TRUE(contains(sql, "\"g\" BETWEEN 10 AND 99.5"));
    AURRY_EXPECT_TRUE(contains(sql, "\"h\" NOT BETWEEN 1 AND 5"));
    AURRY_EXPECT_TRUE(contains(sql, "ILIKE '%50\\%\\_a\\\\b%' ESCAPE '\\'"));
    AURRY_EXPECT_TRUE(contains(sql, "NOT LIKE '%test%' ESCAPE '\\'"));
    AURRY_EXPECT_TRUE(contains(sql, "LIKE 'A\\_1%' ESCAPE '\\'"));
    AURRY_EXPECT_TRUE(contains(sql, "ILIKE '%\\%Z' ESCAPE '\\'"));
    AURRY_EXPECT_TRUE(contains(sql, "REGEXP_MATCHES(CAST(\"email\" AS VARCHAR), '^[a-z]+@', 'i')"));
    AURRY_EXPECT_TRUE(contains(sql, "NOT REGEXP_MATCHES(CAST(\"email\" AS VARCHAR), 'spam')"));
    AURRY_EXPECT_TRUE(contains(sql, "NOT ((\"n1\" IS NULL) OR (\"n2\" IS NOT NULL)"));
    AURRY_EXPECT_TRUE(contains(sql, "TRIM(CAST(\"n3\" AS VARCHAR)) = ''"));
    AURRY_EXPECT_TRUE(contains(sql, "TRIM(CAST(\"n4\" AS VARCHAR)) <> ''"));
    AURRY_EXPECT_TRUE(contains(sql, "\"actual\" > \"budget\""));
    AURRY_EXPECT_TRUE(contains(sql, "'0001000059'"));
    AURRY_EXPECT_TRUE(contains(sql, "\"status\" NOT IN ('已关闭', '异常')"));

    // 空 IN 列表应产生 FALSE，空 NOT IN 列表应产生 TRUE
    FilterNode empty_in;
    empty_in.column = "x";
    empty_in.op = FilterOp::InList;
    auto r_ein = pipeline::compile_filter_node(empty_in);
    AURRY_EXPECT_TRUE(r_ein.has_value());
    AURRY_EXPECT_EQ(*r_ein, std::string("FALSE"));

    FilterNode empty_nin;
    empty_nin.column = "x";
    empty_nin.op = FilterOp::NotInList;
    auto r_enin = pipeline::compile_filter_node(empty_nin);
    AURRY_EXPECT_TRUE(r_enin.has_value());
    AURRY_EXPECT_EQ(*r_enin, std::string("TRUE"));
}

// ============================================================================
// 4. 原语 (3): ComputeWindow — CASE WHEN、表达式、全部 15 个窗口函数与覆盖
// ============================================================================
void test_primitive_compute_window_all_15() {
    auto compiler = create_pipeline_compiler();
    PipelineDef p;
    p.source_relation = "sales";

    ComputeWindowSpec cw;
    // Expression + overwrite
    ComputeItem expr_ov;
    expr_ov.output_column = "amount";
    expr_ov.overwrite = true;
    expr_ov.mode = ComputeMode::Expression;
    expr_ov.expression = "ROUND(\"amount\", 2)";
    cw.items.push_back(expr_ov);

    // CaseWhen 复用 FilterNode
    ComputeItem cw_item;
    cw_item.output_column = "金额分层";
    cw_item.mode = ComputeMode::CaseWhen;
    cw_item.case_branches.push_back(CaseWhenBranch{
        FilterNode::make_condition("amount", FilterOp::Gte, "10000", "number"), "'高'"});
    cw_item.case_branches.push_back(CaseWhenBranch{
        FilterNode::make_condition("amount", FilterOp::Gte, "1000", "number"), "'中'"});
    cw_item.else_expr = "'低'";
    cw.items.push_back(cw_item);

    // 全部 15 个窗口函数
    auto add_win = [&](std::string out, WindowFunc fn, std::string col = "amount") {
        ComputeItem w;
        w.output_column = std::move(out);
        w.mode = ComputeMode::Window;
        w.window_func = fn;
        w.target_column = std::move(col);
        w.partition_by = {"region"};
        w.order_by = {SortSpec{"dt", true, true}};
        w.ntile_n = 4;
        w.offset = 2;
        w.default_expr = "0";
        cw.items.push_back(std::move(w));
    };

    add_win("w_rn", WindowFunc::RowNumber, "");
    add_win("w_rk", WindowFunc::Rank, "");
    add_win("w_drk", WindowFunc::DenseRank, "");
    add_win("w_nt", WindowFunc::Ntile, "");
    add_win("w_sum", WindowFunc::Sum);
    add_win("w_avg", WindowFunc::Avg);
    add_win("w_cnt", WindowFunc::Count, "");
    add_win("w_min", WindowFunc::Min);
    add_win("w_max", WindowFunc::Max);
    add_win("w_pct", WindowFunc::PctOfGroup);
    add_win("w_run", WindowFunc::RunningSum);
    add_win("w_lag", WindowFunc::Lag);
    add_win("w_lead", WindowFunc::Lead);
    add_win("w_fv", WindowFunc::FirstValue);
    add_win("w_lv", WindowFunc::LastValue);

    p.steps.push_back(PipelineStep{"c1", StepKind::ComputeWindow, "派生指标", true, cw});
    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    const std::string& sql = res->sql;

    AURRY_EXPECT_TRUE(contains(sql, "* REPLACE ("));
    AURRY_EXPECT_TRUE(contains(sql, "ROUND(\"amount\", 2) AS \"amount\""));
    AURRY_EXPECT_TRUE(contains(sql, "CASE WHEN (\"amount\" >= 10000) THEN '高' WHEN (\"amount\" >= 1000) THEN '中' ELSE '低' END AS \"金额分层\""));
    AURRY_EXPECT_TRUE(contains(sql, "ROW_NUMBER() OVER (PARTITION BY \"region\" ORDER BY \"dt\" ASC NULLS FIRST) AS \"w_rn\""));
    AURRY_EXPECT_TRUE(contains(sql, "RANK() OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "DENSE_RANK() OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "NTILE(4) OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "SUM(\"amount\") OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "AVG(\"amount\") OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "COUNT(*) OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "MIN(\"amount\") OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "MAX(\"amount\") OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "CAST(\"amount\" AS DOUBLE) / NULLIF(CAST(SUM(\"amount\") OVER (PARTITION BY \"region\") AS DOUBLE), 0) AS \"w_pct\""));
    AURRY_EXPECT_TRUE(contains(sql, "ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW) AS \"w_run\""));
    AURRY_EXPECT_TRUE(contains(sql, "LAG(\"amount\", 2, 0) OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "LEAD(\"amount\", 2, 0) OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "FIRST_VALUE(\"amount\") OVER ("));
    AURRY_EXPECT_TRUE(contains(sql, "LAST_VALUE(\"amount\") OVER (PARTITION BY \"region\" ORDER BY \"dt\" ASC NULLS FIRST ROWS BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING) AS \"w_lv\""));
}

// ============================================================================
// 5. 原语 (4): AggregatePivot — 全部 11 聚合函数 + ROLLUP + HAVING + PIVOT + UNPIVOT
// ============================================================================
void test_primitive_aggregate_pivot() {
    auto compiler = create_pipeline_compiler();
    PipelineDef p;
    p.source_relation = "sales";

    AggregatePivotSpec agg;
    agg.mode = AggregateMode::GroupBy;
    agg.group_by = {"大区", "品类"};
    agg.rollup = true;
    agg.aggregations = {
        {AggFunc::CountAll, "", "记录数"},
        {AggFunc::Count, "amount", "非空数"},
        {AggFunc::CountDistinct, "customer_id", "客户数"},
        {AggFunc::Sum, "amount", "金额合计"},
        {AggFunc::Avg, "amount", "均额"},
        {AggFunc::Median, "amount", "中位数"},
        {AggFunc::Min, "amount", "最小"},
        {AggFunc::Max, "amount", "最大"},
        {AggFunc::Stddev, "amount", "标准差"},
        {AggFunc::Quantile, "amount", "P95", 0.95},
        {AggFunc::StringAgg, "tag", "标签", 0.95, "|", true},
    };
    agg.having = FilterNode::make_condition("金额合计", FilterOp::Gt, "1000", "number");
    p.steps.push_back(PipelineStep{"a1", StepKind::AggregatePivot, "多维汇总", true, agg});

    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    const std::string& sql = res->sql;
    AURRY_EXPECT_TRUE(contains(sql, "GROUPING_ID(\"大区\", \"品类\") AS \"_rollup_level\""));
    AURRY_EXPECT_TRUE(contains(sql, "GROUP BY ROLLUP(\"大区\", \"品类\")"));
    AURRY_EXPECT_TRUE(contains(sql, "COUNT(*) AS \"记录数\""));
    AURRY_EXPECT_TRUE(contains(sql, "COUNT(\"amount\") AS \"非空数\""));
    AURRY_EXPECT_TRUE(contains(sql, "COUNT(DISTINCT \"customer_id\") AS \"客户数\""));
    AURRY_EXPECT_TRUE(contains(sql, "MEDIAN(\"amount\") AS \"中位数\""));
    AURRY_EXPECT_TRUE(contains(sql, "STDDEV_SAMP(\"amount\") AS \"标准差\""));
    AURRY_EXPECT_TRUE(contains(sql, "QUANTILE_CONT(\"amount\", 0.95) AS \"P95\""));
    AURRY_EXPECT_TRUE(contains(sql, "STRING_AGG(DISTINCT CAST(\"tag\" AS VARCHAR), '|') AS \"标签\""));
    AURRY_EXPECT_TRUE(contains(sql, "HAVING (\"金额合计\" > 1000)"));

    // PIVOT
    PipelineDef pp;
    pp.source_relation = "sales";
    AggregatePivotSpec pv;
    pv.mode = AggregateMode::Pivot;
    pv.pivot.row_keys = {"大区"};
    pv.pivot.pivot_column = "季度";
    pv.pivot.value_column = "amount";
    pv.pivot.agg_func = AggFunc::Sum;
    pv.pivot.in_values = {"Q1", "Q2", "Q3", "Q4"};
    pp.steps.push_back(PipelineStep{"pv1", StepKind::AggregatePivot, "透视", true, pv});
    auto rpv = compiler->compile(pp);
    AURRY_EXPECT_TRUE(rpv.has_value());
    AURRY_EXPECT_TRUE(contains(rpv->sql, "PIVOT _src"));
    AURRY_EXPECT_TRUE(contains(rpv->sql, "ON \"季度\" IN ('Q1', 'Q2', 'Q3', 'Q4')"));
    AURRY_EXPECT_TRUE(contains(rpv->sql, "USING SUM(\"amount\")"));
    AURRY_EXPECT_TRUE(contains(rpv->sql, "GROUP BY \"大区\""));

    // UNPIVOT (INCLUDE NULLS = false & true)
    PipelineDef pu;
    pu.source_relation = "quarterly";
    AggregatePivotSpec upv1;
    upv1.mode = AggregateMode::Unpivot;
    upv1.unpivot.unpivot_columns = {"q1", "q2"};
    upv1.unpivot.name_column = "季度";
    upv1.unpivot.value_column = "数值";
    upv1.unpivot.include_nulls = false;
    pu.steps.push_back(PipelineStep{"u1", StepKind::AggregatePivot, "逆透视", true, upv1});
    auto ru1 = compiler->compile(pu);
    AURRY_EXPECT_TRUE(ru1.has_value());
    AURRY_EXPECT_TRUE(contains(ru1->sql, "UNPIVOT _src"));
    AURRY_EXPECT_TRUE(contains(ru1->sql, "NAME \"季度\""));

    upv1.unpivot.include_nulls = true;
    pu.steps[0].spec = upv1;
    auto ru2 = compiler->compile(pu);
    AURRY_EXPECT_TRUE(ru2.has_value());
    AURRY_EXPECT_TRUE(contains(ru2->sql, "UNPIVOT INCLUDE NULLS"));
    AURRY_EXPECT_TRUE(contains(ru2->sql, "\"数值\" FOR \"季度\" IN (\"q1\", \"q2\")"));
}

// ============================================================================
// 6. 原语 (5): JoinSetOp — 6 种关联 + 4 种集合运算
// ============================================================================
void test_primitive_join_set_op() {
    auto compiler = create_pipeline_compiler();

    // LEFT JOIN 全列自动加右前缀 + multi-key (null_safe & =)
    {
        PipelineDef p;
        p.source_relation = "orders";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "dim_region";
        js.join_type = JoinType::Left;
        js.keys = {{"region_id", "id", false}, {"sub_code", "code", true}};
        js.right_prefix = "右_";
        p.steps.push_back(PipelineStep{"j1", StepKind::JoinSetOp, "关联地区表", true, js});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "LEFT JOIN"));
        AURRY_EXPECT_TRUE(contains(res->sql, "COLUMNS('(.*)') AS \"右_\\1\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"region_id\" = _r.\"右_id\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"sub_code\" IS NOT DISTINCT FROM _r.\"右_code\""));
    }

    // SEMI / ANTI JOIN 仅投影左表列
    for (auto jt : {JoinType::Semi, JoinType::Anti}) {
        PipelineDef p;
        p.source_relation = "orders";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "whitelist";
        js.join_type = jt;
        js.keys = {{"id", "id", false}};
        js.select_right_columns = {"should_not_appear"};
        p.steps.push_back(PipelineStep{"j", StepKind::JoinSetOp, "", true, js});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, jt == JoinType::Semi ? "SEMI JOIN" : "ANTI JOIN"));
        AURRY_EXPECT_FALSE(contains(res->sql, "should_not_appear"));
        AURRY_EXPECT_FALSE(contains(res->sql, "_r.*"));
    }

    // 显式选择右表列 + FULL OUTER JOIN
    {
        PipelineDef p;
        p.source_relation = "a";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "b";
        js.join_type = JoinType::Full;
        js.keys = {{"k", "k", true}};
        js.right_prefix = "b_";
        js.select_right_columns = {"val", "tag"};
        p.steps.push_back(PipelineStep{"j", StepKind::JoinSetOp, "", true, js});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "FULL OUTER JOIN"));
        AURRY_EXPECT_TRUE(contains(res->sql, "_r.\"val\" AS \"b_val\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_r.\"tag\" AS \"b_tag\""));
    }

    // 集合运算：UNION ALL BY NAME / UNION / INTERSECT / EXCEPT
    {
        PipelineDef p;
        p.source_relation = "t_jan";
        JoinSetOpSpec s1;
        s1.mode = JoinSetMode::SetOp;
        s1.right_source = "t_feb";
        s1.set_op = SetOpType::UnionAll;
        s1.by_name = true;
        p.steps.push_back(PipelineStep{"u1", StepKind::JoinSetOp, "合并二月", true, s1});

        JoinSetOpSpec s2 = s1;
        s2.right_source = "t_exclude";
        s2.set_op = SetOpType::Except;
        s2.by_name = true; // DuckDB 2.0 仅 UNION 支持 BY NAME，EXCEPT 不应输出 BY NAME
        p.steps.push_back(PipelineStep{"u2", StepKind::JoinSetOp, "剔除", true, s2});

        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "UNION ALL BY NAME"));
        AURRY_EXPECT_TRUE(contains(res->sql, "\n    EXCEPT\n"));
        AURRY_EXPECT_FALSE(contains(res->sql, "EXCEPT BY NAME"));
    }
}

// ============================================================================
// 7. 原语 (6): DedupeSample — 去重、查重与可复现抽样
// ============================================================================
void test_primitive_dedupe_sample() {
    auto compiler = create_pipeline_compiler();

    // 去重 KeepWhich::Last（反转排序方向与 NULLS 位置）
    {
        PipelineDef p;
        p.source_relation = "events";
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::Deduplicate;
        ds.key_columns = {"order_id"};
        ds.keep = KeepWhich::Last;
        ds.order_by = {SortSpec{"ts", true, false}};
        p.steps.push_back(PipelineStep{"d1", StepKind::DedupeSample, "留末条", true, ds});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "QUALIFY ROW_NUMBER() OVER"));
        AURRY_EXPECT_TRUE(contains(res->sql, "\"ts\" DESC NULLS FIRST"));
    }

    // 查重 IsolateOnly & FlagAll
    {
        PipelineDef p;
        p.source_relation = "events";
        DedupeSampleSpec ds;
        ds.mode = DedupeSampleMode::FindDuplicates;
        ds.key_columns = {"user_id", "day"};
        ds.dup_output_mode = DupOutputMode::IsolateOnly;
        ds.min_dup_count = 3;
        p.steps.push_back(PipelineStep{"d1", StepKind::DedupeSample, "隔离重复", true, ds});
        auto r1 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r1.has_value());
        AURRY_EXPECT_TRUE(contains(r1->sql, "AS \"_dup_count\""));
        AURRY_EXPECT_TRUE(contains(r1->sql, "AS \"_dup_group_id\""));
        AURRY_EXPECT_TRUE(contains(r1->sql, "QUALIFY COUNT(*) OVER (PARTITION BY \"user_id\", \"day\") >= 3"));

        ds.dup_output_mode = DupOutputMode::FlagAll;
        p.steps[0].spec = ds;
        auto r2 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r2.has_value());
        AURRY_EXPECT_TRUE(contains(r2->sql, "AS \"_is_duplicate\""));
        AURRY_EXPECT_FALSE(contains(r2->sql, "QUALIFY"));
    }

    // 抽样：Random(count & percent), Systematic, Stratified(count & percent)
    {
        PipelineDef p;
        p.source_relation = "big_tbl";
        DedupeSampleSpec s_cnt;
        s_cnt.mode = DedupeSampleMode::Sample;
        s_cnt.sample_method = SampleMethod::Random;
        s_cnt.sample_size_mode = SampleSizeMode::Count;
        s_cnt.sample_value = 250;
        s_cnt.seed = 2025;
        p.steps.push_back(PipelineStep{"sm1", StepKind::DedupeSample, "", true, s_cnt});
        auto r1 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r1.has_value());
        AURRY_EXPECT_TRUE(contains(r1->sql, "USING SAMPLE reservoir(250 ROWS) REPEATABLE (2025)"));

        DedupeSampleSpec s_pct = s_cnt;
        s_pct.sample_size_mode = SampleSizeMode::Percent;
        s_pct.sample_value = 12.5;
        p.steps[0].spec = s_pct;
        auto r2 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r2.has_value());
        AURRY_EXPECT_TRUE(contains(r2->sql, "USING SAMPLE bernoulli(12.5 PERCENT) REPEATABLE (2025)"));

        DedupeSampleSpec s_sys = s_cnt;
        s_sys.sample_method = SampleMethod::Systematic;
        s_sys.sample_value = 10;
        p.steps[0].spec = s_sys;
        auto r3 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r3.has_value());
        AURRY_EXPECT_TRUE(contains(r3->sql, "EXCLUDE (\"__aurry_rn\")"));
        AURRY_EXPECT_TRUE(contains(r3->sql, "% 10) = 0"));

        DedupeSampleSpec s_strat = s_cnt;
        s_strat.sample_method = SampleMethod::Stratified;
        s_strat.stratify_columns = {"region"};
        s_strat.sample_size_mode = SampleSizeMode::Percent;
        s_strat.sample_value = 20.0;
        p.steps[0].spec = s_strat;
        auto r4 = compiler->compile(p);
        AURRY_EXPECT_TRUE(r4.has_value());
        AURRY_EXPECT_TRUE(contains(r4->sql, "HASH(__aurry_row, 2025)"));
        AURRY_EXPECT_TRUE(contains(r4->sql, "GREATEST(1, CAST(CEIL("));
    }
}

// ============================================================================
// 8. 原语 (7) SortSlice & 原语 (8) RawSql (_prev 词法级安全替换)
// ============================================================================
void test_primitive_sort_slice_and_raw_sql() {
    auto compiler = create_pipeline_compiler();
    PipelineDef p;
    p.source_relation = "metrics";

    SortSliceSpec ss;
    ss.slice_mode = SliceMode::TopN;
    ss.rank_column = "score";
    ss.sort_keys = {SortSpec{"id", true, true}};
    ss.limit = 10;
    ss.offset = 5;
    p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "前10名", true, ss});

    // RawSql 测试：必须仅替换独立标识符 _prev / _PREV，绝不破坏引号/双引号/美元引号/注释/成员名
    RawSqlSpec raw;
    raw.sql =
        "-- 注释中的 _prev 不应被替换\n"
        "/* 块注释中的 _PREV 也不应被替换 */\n"
        "SELECT _prev.*, '_prev' AS s1, \"_prev\" AS s2, $$_prev$$ AS s3, t._prev AS s4\n"
        "FROM _PREV\n"
        "LEFT JOIN other_tbl AS t ON _Prev.id = t.id;";
    p.steps.push_back(PipelineStep{"s2", StepKind::RawSql, "自定义过滤", true, raw});

    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    const std::string& sql = res->sql;

    AURRY_EXPECT_TRUE(contains(sql, "ORDER BY \"score\" DESC NULLS LAST, \"id\" ASC NULLS FIRST"));
    AURRY_EXPECT_TRUE(contains(sql, "LIMIT 10 OFFSET 5"));
    AURRY_EXPECT_TRUE(contains(sql, "-- 注释中的 _prev 不应被替换"));
    AURRY_EXPECT_TRUE(contains(sql, "/* 块注释中的 _PREV 也不应被替换 */"));
    AURRY_EXPECT_TRUE(contains(sql, "'_prev' AS s1"));
    AURRY_EXPECT_TRUE(contains(sql, "\"_prev\" AS s2"));
    AURRY_EXPECT_TRUE(contains(sql, "$$_prev$$ AS s3"));
    AURRY_EXPECT_TRUE(contains(sql, "t._prev AS s4"));
    AURRY_EXPECT_TRUE(contains(sql, "SELECT step_1.*"));
    AURRY_EXPECT_TRUE(contains(sql, "FROM step_1"));
    AURRY_EXPECT_TRUE(contains(sql, "ON step_1.id = t.id"));
    // 末尾分号已被安全剥离，不能出现在 CTE 括号内部
    AURRY_EXPECT_FALSE(contains(sql, "t.id;"));
}

// ============================================================================
// 9. DrillCompiler — 穿透明细（含 ROLLUP 真假空值区分）与维度层级下钻/上卷
// ============================================================================
void test_drill_compiler() {
    auto compiler = create_pipeline_compiler();

    PipelineDef p;
    p.source_relation = "orders";
    p.steps.push_back(PipelineStep{
        "f1", StepKind::Filter, "有效记录", true,
        FilterSpec{FilterNode::make_condition("amount", FilterOp::Gt, "0", "number")}});

    AggregatePivotSpec agg;
    agg.mode = AggregateMode::GroupBy;
    agg.group_by = {"region", "category"};
    agg.rollup = true;
    agg.aggregations = {
        {AggFunc::CountAll, "", "笔数"},
        {AggFunc::Sum, "amount", "金额合计"},
    };
    agg.having = FilterNode::make_condition("笔数", FilterOp::Gte, "2", "number");
    p.steps.push_back(PipelineStep{"a1", StepKind::AggregatePivot, "地区品类汇总", true, agg});

    // 9.1 ROLLUP 小计行（_rollup_level = 1 表示 category 被上卷 -> 跳过 category，保留 region）
    {
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.group_filters = {
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::null_val()},
            {"_rollup_level", CellValue::from_text("1")},
        };
        auto res = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_FALSE(contains(*res, "_pre_agg"));
        AURRY_EXPECT_TRUE(contains(*res, "SELECT *\nFROM step_1"));
        AURRY_EXPECT_TRUE(contains(*res, "CAST(\"region\" AS VARCHAR) = '华东'"));
        AURRY_EXPECT_FALSE(contains(*res, "\"category\" IS NULL"));
        AURRY_EXPECT_FALSE(contains(*res, "_rollup_level"));
    }

    // 9.2 ROLLUP 正常明细行且 category 为真实 NULL（_rollup_level = 0 -> 必须生成 "category" IS NULL）
    {
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.group_filters = {
            {"region", CellValue::from_text("华南")},
            {"category", CellValue::null_val()},
            {"_rollup_level", CellValue::from_text("0")},
        };
        auto res = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(*res, "CAST(\"region\" AS VARCHAR) = '华南'"));
        AURRY_EXPECT_TRUE(contains(*res, "\"category\" IS NULL"));
    }

    // 9.3 ROLLUP 总计行（_rollup_level = 3 -> 全部维度均被上卷，不附加 WHERE）
    {
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.group_filters = {
            {"region", CellValue::null_val()},
            {"category", CellValue::null_val()},
            {"_rollup_level", CellValue::from_text("3")},
        };
        auto res = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_FALSE(contains(*res, "_pre_agg"));
        AURRY_EXPECT_TRUE(contains(*res, "SELECT *\nFROM step_1"));
        AURRY_EXPECT_FALSE(contains(*res, "\nWHERE "));
    }

    // 9.4 维度层级下钻（ColumnPath）
    {
        DimensionHierarchy h;
        h.id = "h1";
        h.name = "地区三级层级";
        h.source_relation = "orders";
        h.kind = HierarchyKind::ColumnPath;
        h.levels = {
            {"大区", "region", ""},
            {"省份", "province", ""},
            {"城市", "city", ""},
        };

        DrillState st;
        st.active = true;
        st.hierarchy_id = "h1";
        st.current_level = 2; // 下钻到城市
        st.path_filters = {
            {0, "大区", "华东", false},
            {1, "省份", "浙江", false},
        };

        auto res = compiler->compile_hierarchy_drill(p, 1, h, st);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(*res, "_drill_filtered AS"));
        AURRY_EXPECT_TRUE(contains(*res, "CAST(\"region\" AS VARCHAR) = '华东'"));
        AURRY_EXPECT_TRUE(contains(*res, "CAST(\"province\" AS VARCHAR) = '浙江'"));
        AURRY_EXPECT_TRUE(contains(*res, "\"city\" AS \"城市\""));
        AURRY_EXPECT_TRUE(contains(*res, "SUM(\"amount\") AS \"金额合计\""));
        AURRY_EXPECT_TRUE(contains(*res, "HAVING (\"笔数\" >= 2)"));
    }

    // 9.5 日期维度层级下钻（DatePart: year -> quarter -> month -> day）
    {
        DimensionHierarchy hd;
        hd.id = "hd1";
        hd.name = "下单日期层级";
        hd.source_relation = "orders";
        hd.kind = HierarchyKind::DatePart;
        hd.date_column = "order_date";
        hd.levels = {
            {"年", "", "year"},
            {"季度", "", "quarter"},
            {"月", "", "month"},
            {"日", "", "day"},
        };

        DrillState st;
        st.active = true;
        st.hierarchy_id = "hd1";
        st.current_level = 2; // 下钻到月
        st.path_filters = {
            {0, "年", "2025", false},
            {1, "季度", "2025-Q1", false},
        };

        auto res = compiler->compile_hierarchy_drill(p, 1, hd, st);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(*res, "STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y') = '2025'"));
        AURRY_EXPECT_TRUE(contains(*res, "QUARTER(TRY_CAST(\"order_date\" AS TIMESTAMP))"));
        AURRY_EXPECT_TRUE(contains(*res, "STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y-%m') AS \"月\""));
        AURRY_EXPECT_FALSE(contains(*res, "(CAST(\"order_date\" AS TIMESTAMP)"));
    }

    // 9.6 effective_grouping_columns + GROUPING SETS（空 group_by）位序解码与 _rollup_level 对齐
    {
        PipelineDef p_gs;
        p_gs.source_relation = "orders";
        AggregatePivotSpec gs;
        gs.mode = AggregateMode::GroupBy;
        gs.group_by = {}; // 仅在 grouping_sets 中声明维度
        gs.grouping_mode = GroupingMode::GroupingSets;
        gs.grouping_sets = {{"region", "category"}, {"region"}, {"channel"}, {}};
        gs.aggregations = {{AggFunc::Sum, "amount", "s"}};
        p_gs.steps.push_back(PipelineStep{"gs1", StepKind::AggregatePivot, "自定义分组集", true, gs});

        const auto eff_cols = pipeline::effective_grouping_columns(gs);
        AURRY_EXPECT_EQ(eff_cols.size(), size_t{3});
        AURRY_EXPECT_EQ(eff_cols[0], std::string("region"));
        AURRY_EXPECT_EQ(eff_cols[1], std::string("category"));
        AURRY_EXPECT_EQ(eff_cols[2], std::string("channel"));

        auto compiled = compiler->compile(p_gs);
        AURRY_EXPECT_TRUE(compiled.has_value());
        AURRY_EXPECT_TRUE(contains(compiled->sql,
                                   "GROUPING_ID(\"region\", \"category\", \"channel\") AS \"_rollup_level\""));

        // _rollup_level = 3 (binary 011 -> region 保留, category & channel 上卷)
        DrillThroughRequest req;
        req.agg_step_index = 0;
        req.group_filters = {
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::null_val()},
            {"channel", CellValue::null_val()},
            {"_rollup_level", CellValue::from_text("3")},
        };
        auto r = compiler->compile_drill_through(p_gs, req);
        AURRY_EXPECT_TRUE(r.has_value());
        AURRY_EXPECT_TRUE(contains(*r, "CAST(\"region\" AS VARCHAR) = '华东'"));
        AURRY_EXPECT_FALSE(contains(*r, "\"category\" IS NULL"));
        AURRY_EXPECT_FALSE(contains(*r, "\"channel\" IS NULL"));

        // _rollup_level = 6 (binary 110 -> region & category 上卷, channel 保留)
        DrillThroughRequest req2;
        req2.agg_step_index = 0;
        req2.group_filters = {
            {"region", CellValue::null_val()},
            {"category", CellValue::null_val()},
            {"channel", CellValue::from_text("线上")},
            {"_rollup_level", CellValue::from_text("6")},
        };
        auto r2 = compiler->compile_drill_through(p_gs, req2);
        AURRY_EXPECT_TRUE(r2.has_value());
        AURRY_EXPECT_FALSE(contains(*r2, "\"region\" IS NULL"));
        AURRY_EXPECT_FALSE(contains(*r2, "\"category\" IS NULL"));
        AURRY_EXPECT_TRUE(contains(*r2, "CAST(\"channel\" AS VARCHAR) = '线上'"));
    }

    // 9.7 缺失 _rollup_level 时，GroupingMode::Rollup 与 GroupingMode::Cube 占位符回退检测
    {
        // Rollup（仅设置 grouping_mode = Rollup，rollup bool = false）
        PipelineDef p_ru;
        p_ru.source_relation = "orders";
        AggregatePivotSpec ru;
        ru.mode = AggregateMode::GroupBy;
        ru.group_by = {"region", "category"};
        ru.grouping_mode = GroupingMode::Rollup;
        ru.rollup = false;
        ru.aggregations = {{AggFunc::CountAll, "", "cnt"}};
        p_ru.steps.push_back(PipelineStep{"ru1", StepKind::AggregatePivot, "上卷", true, ru});

        DrillThroughRequest req_ru;
        req_ru.agg_step_index = 0;
        req_ru.group_filters = {
            {"region", CellValue::null_val()},       // 真实 NULL（在非空 category 左侧）
            {"category", CellValue::from_text("电子")},
        };
        auto r_ru_real_null = compiler->compile_drill_through(p_ru, req_ru);
        AURRY_EXPECT_TRUE(r_ru_real_null.has_value());
        AURRY_EXPECT_TRUE(contains(*r_ru_real_null, "\"region\" IS NULL"));
        AURRY_EXPECT_TRUE(contains(*r_ru_real_null, "CAST(\"category\" AS VARCHAR) = '电子'"));

        req_ru.group_filters = {
            {"region", CellValue::from_text("华东")},
            {"category", CellValue::from_text("(小计)")},
        };
        auto r_ru_sub = compiler->compile_drill_through(p_ru, req_ru);
        AURRY_EXPECT_TRUE(r_ru_sub.has_value());
        AURRY_EXPECT_TRUE(contains(*r_ru_sub, "CAST(\"region\" AS VARCHAR) = '华东'"));
        AURRY_EXPECT_FALSE(contains(*r_ru_sub, "category"));

        // Cube（缺失 _rollup_level 时左侧上卷占位符/NULL 也应被跳过）
        PipelineDef p_cb = p_ru;
        auto cb = ru;
        cb.grouping_mode = GroupingMode::Cube;
        p_cb.steps[0].spec = cb;

        DrillThroughRequest req_cb;
        req_cb.agg_step_index = 0;
        req_cb.group_filters = {
            {"region", CellValue::from_text("(小计)")},
            {"category", CellValue::from_text("数码")},
        };
        auto r_cb = compiler->compile_drill_through(p_cb, req_cb);
        AURRY_EXPECT_TRUE(r_cb.has_value());
        AURRY_EXPECT_FALSE(contains(*r_cb, "region"));
        AURRY_EXPECT_TRUE(contains(*r_cb, "CAST(\"category\" AS VARCHAR) = '数码'"));
    }

    // 9.8 类型化穿透过滤（Integer / Decimal / Boolean / Date / Timestamp / Text / NULL / untyped fallback）
    {
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.group_filters = {
            {"qty", CellValue::from_text("42")},
            {"amount", CellValue::from_text("1250.50")},
            {"is_vip", CellValue::from_text("true")},
            {"order_date", CellValue::from_text("2025-01-15")},
            {"created_at", CellValue::from_text("2025-01-15 10:20:30")},
            {"region", CellValue::from_text("华东")},
            {"nullable_col", CellValue::null_val()},
            {"untyped_col", CellValue::from_text("legacy")},
        };
        req.column_types = {
            {"qty", LogicalCategory::Integer},
            {"amount", LogicalCategory::Decimal},
            {"is_vip", LogicalCategory::Boolean},
            {"order_date", LogicalCategory::Date},
            {"created_at", LogicalCategory::Timestamp},
            {"region", LogicalCategory::Text},
            {"category", LogicalCategory::Text},
        };
        req.pivot_filter = std::make_pair(std::string("category"), std::string("办公"));

        auto res = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(*res, "(\"qty\" = 42)"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"amount\" = 1250.50)"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"is_vip\" = TRUE)"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"order_date\" = DATE '2025-01-15')"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"created_at\" = TIMESTAMP '2025-01-15 10:20:30')"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"region\" = '华东')"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"category\" = '办公')"));
        AURRY_EXPECT_TRUE(contains(*res, "(\"nullable_col\" IS NULL)"));
        AURRY_EXPECT_TRUE(contains(*res, "(CAST(\"untyped_col\" AS VARCHAR) = 'legacy')"));
        AURRY_EXPECT_FALSE(contains(*res, "CAST(\"qty\" AS VARCHAR)"));
        AURRY_EXPECT_FALSE(contains(*res, "CAST(\"order_date\" AS VARCHAR)"));
        AURRY_EXPECT_FALSE(contains(*res, "CAST(\"region\" AS VARCHAR)"));
    }

    // 9.9 DatePart 叶节点穿透（祖先路径 + 叶节点均使用 TRY_CAST）与 ColumnPath 类型化路径过滤
    {
        DimensionHierarchy hd;
        hd.id = "hd_leaf";
        hd.name = "下单日期层级";
        hd.source_relation = "orders";
        hd.kind = HierarchyKind::DatePart;
        hd.date_column = "order_date";
        hd.levels = {
            {"年", "", "year"},
            {"季度", "", "quarter"},
            {"月", "", "month"},
            {"日", "", "day"},
        };
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.hierarchy = hd;
        req.hierarchy_filters = {
            {0, "年", "2025", false},
            {1, "季度", "2025-Q1", false},
            {2, "月", "2025-02", false},
            {3, "日", "2025-02-14", false},
        };
        auto res = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(*res, "STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y') = '2025'"));
        AURRY_EXPECT_TRUE(contains(*res, "QUARTER(TRY_CAST(\"order_date\" AS TIMESTAMP))"));
        AURRY_EXPECT_TRUE(contains(*res, "STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y-%m') = '2025-02'"));
        AURRY_EXPECT_TRUE(contains(*res, "STRFTIME(TRY_CAST(\"order_date\" AS TIMESTAMP), '%Y-%m-%d') = '2025-02-14'"));

        // ColumnPath 带 column_category 类型化过滤
        DimensionHierarchy hc;
        hc.id = "hc_typed";
        hc.name = "编号层级";
        hc.source_relation = "orders";
        hc.kind = HierarchyKind::ColumnPath;
        hc.levels = {{"年份", "yr", ""}, {"城市", "city", ""}};
        DrillState st_typed;
        st_typed.active = true;
        st_typed.hierarchy_id = "hc_typed";
        st_typed.current_level = 1;
        st_typed.path_filters = {{0, "年份", "2025", false, LogicalCategory::Integer}};
        auto r_hc = compiler->compile_hierarchy_drill(p, 1, hc, st_typed);
        AURRY_EXPECT_TRUE(r_hc.has_value());
        AURRY_EXPECT_TRUE(contains(*r_hc, "(\"yr\" = 2025)"));
        AURRY_EXPECT_FALSE(contains(*r_hc, "CAST(\"yr\" AS VARCHAR)"));
    }

    // 9.10 compile_drill_through_from_memo 空白回退与去冗余 _pre_agg CTE
    {
        DrillThroughRequest req;
        req.agg_step_index = 1;
        req.group_filters = {{"region", CellValue::from_text("华东")}};
        req.column_types = {{"region", LogicalCategory::Text}};

        auto ws_fallback = compiler->compile_drill_through_from_memo(p, req, "   \t\n  ");
        auto normal = compiler->compile_drill_through(p, req);
        AURRY_EXPECT_TRUE(ws_fallback.has_value());
        AURRY_EXPECT_TRUE(normal.has_value());
        AURRY_EXPECT_EQ(*ws_fallback, *normal);

        auto trimmed_memo =
            compiler->compile_drill_through_from_memo(p, req, "  __aurry_memo.m_pre  \n");
        AURRY_EXPECT_TRUE(trimmed_memo.has_value());
        AURRY_EXPECT_FALSE(contains(*trimmed_memo, "_pre_agg"));
        AURRY_EXPECT_TRUE(contains(*trimmed_memo, "SELECT *\nFROM \"__aurry_memo\".\"m_pre\""));
        AURRY_EXPECT_TRUE(contains(*trimmed_memo, "(\"region\" = '华东')"));
    }
}

// ============================================================================
// 10. DiffCompiler — 通用表对比明细与汇总
// ============================================================================
void test_diff_compiler() {
    auto compiler = create_pipeline_compiler();
    TableDiffSpec spec;
    spec.left_relation = "snapshot_jan";
    spec.right_relation = "snapshot_feb";
    spec.key_columns = {"record_id", "sub_id"};
    spec.compare_columns = {"name", "amount", "status"};
    spec.numeric_tolerance = 0.01;
    spec.ignore_whitespace = true;
    spec.ignore_case = true;
    spec.status_filter = "变更";

    auto diff_sql = compiler->compile_table_diff(spec);
    AURRY_EXPECT_TRUE(diff_sql.has_value());
    AURRY_EXPECT_TRUE(contains(*diff_sql, "FULL OUTER JOIN"));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "IS NOT DISTINCT FROM"));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "AS \"_diff_status\""));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "AS \"_changed_cols\""));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "COALESCE(_l.\"record_id\", _r.\"record_id\") AS \"record_id\""));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "_l.\"amount\" AS \"旧__amount\""));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "_r.\"amount\" AS \"新__amount\""));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "TRY_CAST(_l.\"amount\" AS DOUBLE)"));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "<= 0.01"));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "LOWER(TRIM(CAST("));
    AURRY_EXPECT_TRUE(contains(*diff_sql, "WHERE \"_diff_status\" = '变更'"));

    auto sum_sql = compiler->compile_table_diff_summary(spec);
    AURRY_EXPECT_TRUE(sum_sql.has_value());
    AURRY_EXPECT_TRUE(contains(*sum_sql, "GROUP BY \"_diff_status\""));
    AURRY_EXPECT_TRUE(contains(*sum_sql, "COUNT(*) AS \"行数\""));
    // 汇总不应受单状态过滤器限制
    AURRY_EXPECT_FALSE(contains(*sum_sql, "WHERE \"_diff_status\" = '变更'"));

    // 非法状态值报错
    TableDiffSpec bad = spec;
    bad.status_filter = "无效状态";
    AURRY_EXPECT_FALSE(compiler->compile_table_diff(bad).has_value());
}

// ============================================================================
// 11. PipelineCodec — 全对象无损 JSON 往返与严格校验
// ============================================================================
void test_pipeline_codec_roundtrip_and_validation() {
    auto compiler = create_pipeline_compiler();

    PipelineDef orig;
    orig.version = 1;
    orig.source_relation = "sales_2025";

    // 涵盖全部 8 种步骤类型
    ColumnOpsSpec s1;
    s1.selected_columns = {"id", "amount"};
    s1.hidden_columns = {"tmp"};
    ColumnAction rn1;
    rn1.op = ColumnActionKind::Rename;
    rn1.column = "amt";
    rn1.new_name = "amount";
    s1.actions.push_back(rn1);
    {
        ColumnAction sp;
        sp.op = ColumnActionKind::Split;
        sp.column = "code";
        sp.delimiter = "-";
        sp.parts = {{1, "p1"}, {2, "p2"}};
        s1.actions.push_back(sp);
    }
    orig.steps.push_back(PipelineStep{"stp_1", StepKind::ColumnOps, "列清洗", true, s1});

    FilterNode fn = FilterNode::make_group(LogicOp::Or, true);
    auto cond = FilterNode::make_condition("region", FilterOp::InList, "", "text");
    cond.values = {"华东", "华南"};
    fn.children.push_back(cond);
    orig.steps.push_back(PipelineStep{"stp_2", StepKind::Filter, "筛选", true, FilterSpec{fn}});

    ComputeWindowSpec s3;
    ComputeItem ci;
    ci.output_column = "rn";
    ci.mode = ComputeMode::Window;
    ci.window_func = WindowFunc::RunningSum;
    ci.target_column = "amount";
    ci.partition_by = {"region"};
    ci.order_by = {SortSpec{"dt", false, true}};
    ci.frame = WindowFrameMode::UnboundedPrecedingToCurrent;
    s3.items.push_back(ci);
    orig.steps.push_back(PipelineStep{"stp_3", StepKind::ComputeWindow, "窗口", true, s3});

    AggregatePivotSpec s4;
    s4.mode = AggregateMode::GroupBy;
    s4.group_by = {"region"};
    s4.rollup = true;
    s4.aggregations = {{AggFunc::Quantile, "amount", "p90", 0.9}, {AggFunc::StringAgg, "tag", "tags", 0.95, ";", true}};
    s4.having = FilterNode::make_condition("p90", FilterOp::Gt, "50", "number");
    orig.steps.push_back(PipelineStep{"stp_4", StepKind::AggregatePivot, "汇总", false, s4});

    JoinSetOpSpec s5;
    s5.mode = JoinSetMode::Join;
    s5.right_source = "dim_x";
    s5.join_type = JoinType::Full;
    s5.keys = {{"k1", "k2", true}};
    s5.right_prefix = "r_";
    s5.select_right_columns = {"label"};
    orig.steps.push_back(PipelineStep{"stp_5", StepKind::JoinSetOp, "关联", true, s5});

    DedupeSampleSpec s6;
    s6.mode = DedupeSampleMode::Sample;
    s6.sample_method = SampleMethod::Stratified;
    s6.sample_size_mode = SampleSizeMode::Percent;
    s6.sample_value = 15.5;
    s6.seed = 777;
    s6.stratify_columns = {"region"};
    orig.steps.push_back(PipelineStep{"stp_6", StepKind::DedupeSample, "分层抽样", true, s6});

    SortSliceSpec s7;
    s7.sort_keys = {SortSpec{"amount", false, false}};
    s7.slice_mode = SliceMode::TopN;
    s7.limit = 20;
    s7.offset = 2;
    s7.rank_column = "amount";
    orig.steps.push_back(PipelineStep{"stp_7", StepKind::SortSlice, "前20", true, s7});

    orig.steps.push_back(PipelineStep{"stp_8", StepKind::RawSql, "自定义", true, RawSqlSpec{"SELECT * FROM _prev"}});

    // 序列化 -> 字符串 -> 解析 -> 反序列化 -> 再次序列化，字节级完全一致
    Json j1 = compiler->pipeline_to_json(orig);
    std::string dump1 = j1.dump(2);
    auto parsed_json = Json::parse(dump1);
    AURRY_EXPECT_TRUE(parsed_json.has_value());
    auto decoded = compiler->pipeline_from_json(*parsed_json);
    AURRY_EXPECT_TRUE(decoded.has_value());
    std::string dump2 = compiler->pipeline_to_json(*decoded).dump(2);
    AURRY_EXPECT_EQ(dump1, dump2);

    // DimensionHierarchy / DrillState / TableDiffSpec / ChartSpec / SheetViewState 往返
    DimensionHierarchy h{"h1", "地区", "sales", HierarchyKind::ColumnPath, {{"大区", "region", ""}}, ""};
    auto h2 = compiler->hierarchy_from_json(compiler->hierarchy_to_json(h));
    AURRY_EXPECT_TRUE(h2.has_value());
    AURRY_EXPECT_EQ(compiler->hierarchy_to_json(h).dump(), compiler->hierarchy_to_json(*h2).dump());

    DrillState ds{true, "h1", 1, {{0, "大区", "华东", false}}};
    auto ds2 = compiler->drill_state_from_json(compiler->drill_state_to_json(ds));
    AURRY_EXPECT_TRUE(ds2.has_value());
    AURRY_EXPECT_EQ(compiler->drill_state_to_json(ds).dump(), compiler->drill_state_to_json(*ds2).dump());

    TableDiffSpec diff;
    diff.left_relation = "l";
    diff.right_relation = "r";
    diff.key_columns = {"id"};
    diff.compare_columns = {"amt"};
    diff.numeric_tolerance = 0.05;
    diff.ignore_whitespace = true;
    diff.ignore_case = true;
    diff.status_filter = "新增";
    auto diff2 = compiler->diff_spec_from_json(compiler->diff_spec_to_json(diff));
    AURRY_EXPECT_TRUE(diff2.has_value());
    AURRY_EXPECT_EQ(compiler->diff_spec_to_json(diff).dump(), compiler->diff_spec_to_json(*diff2).dump());

    SheetViewState vs{2, 1, true, ChartSpec{ChartType::Boxplot, "region", "amount", "cat", "分布图"}};
    auto vs2 = PipelineCodec::sheet_view_state_from_json(PipelineCodec::sheet_view_state_to_json(vs));
    AURRY_EXPECT_TRUE(vs2.has_value());
    AURRY_EXPECT_EQ(PipelineCodec::sheet_view_state_to_json(vs).dump(),
                    PipelineCodec::sheet_view_state_to_json(*vs2).dump());

    // 严格校验错误拦截
    auto bad_ver = Json::parse(R"({"version":99,"source_relation":"t","steps":[]})");
    AURRY_EXPECT_FALSE(compiler->pipeline_from_json(*bad_ver).has_value());

    auto bad_kind = Json::parse(R"({"version":1,"source_relation":"t","steps":[{"kind":"unknown","spec":{}}]})");
    AURRY_EXPECT_FALSE(compiler->pipeline_from_json(*bad_kind).has_value());

    auto bad_op = Json::parse(R"({"node_type":"condition","column":"a","op":"hacked_op"})");
    AURRY_EXPECT_FALSE(PipelineCodec::filter_node_from_json(*bad_op).has_value());

    auto bad_chart = Json::parse(R"({"type":"pie_3d"})");
    AURRY_EXPECT_FALSE(PipelineCodec::chart_spec_from_json(*bad_chart).has_value());
}

// ============================================================================
// 12. SqlFormatter — 词法分析、格式化、多语句切分、参数绑定、智能补全上下文
// ============================================================================
void test_sql_formatter_and_lexer() {
    auto compiler = create_pipeline_compiler();

    // 12.1 格式化：保留字面量、双引号标识符、中文注释、一元负号、BETWEEN ... AND 不折行、幂等性
    std::string raw_sql =
        "-- 查询华东大区数据\n"
        "select \"select\", 'select from where', -1, count(*) from sales where amount between 10 and 20 and region = '华东' /* 嵌套 /* 注释 */ 保留 */ order by amount desc;";
    std::string fmt1 = compiler->format_sql(raw_sql);
    AURRY_EXPECT_TRUE(contains(fmt1, "-- 查询华东大区数据"));
    AURRY_EXPECT_TRUE(contains(fmt1, "SELECT \"select\""));
    AURRY_EXPECT_TRUE(contains(fmt1, "'select from where'"));
    AURRY_EXPECT_TRUE(contains(fmt1, "-1"));
    AURRY_EXPECT_TRUE(contains(fmt1, "COUNT(*)"));
    AURRY_EXPECT_TRUE(contains(fmt1, "BETWEEN 10 AND 20"));
    AURRY_EXPECT_TRUE(contains(fmt1, "\n    AND region = '华东'"));
    AURRY_EXPECT_TRUE(contains(fmt1, "/* 嵌套 /* 注释 */ 保留 */"));
    AURRY_EXPECT_TRUE(contains(fmt1, "ORDER BY amount DESC;"));
    // 幂等性校验
    std::string fmt2 = compiler->format_sql(fmt1);
    AURRY_EXPECT_EQ(fmt1, fmt2);

    // 12.2 多语句切分（忽略引号/美元引号/注释内分号与空语句）
    std::string multi =
        " ; \n"
        "-- 第一条\n"
        "SELECT 'a;b' AS s1, \"c;d\" AS s2;\n"
        "/* 含分号 ; 注释 */;\n"
        "SELECT $$x;y$$ AS s3, $tag$m;n$tag$ AS s4;\n"
        "-- 末尾纯注释不应产生空语句";
    auto spans = SqlFormatter::split_statements_detailed(multi);
    AURRY_EXPECT_EQ(spans.size(), size_t{2});
    AURRY_EXPECT_TRUE(contains(spans[0].sql, "'a;b'"));
    AURRY_EXPECT_EQ(spans[0].start_line, size_t{2});
    AURRY_EXPECT_EQ(spans[0].end_line, size_t{3});
    AURRY_EXPECT_TRUE(contains(spans[1].sql, "$$x;y$$"));
    AURRY_EXPECT_TRUE(contains(spans[1].sql, "$tag$m;n$tag$"));
    AURRY_EXPECT_EQ(spans[1].start_line, size_t{5});
    AURRY_EXPECT_EQ(multi.substr(spans[1].start_offset, spans[1].end_offset - spans[1].start_offset),
                    spans[1].sql);

    // 12.3 $var 参数安全替换与提取
    std::string param_sql =
        "-- 注释中 $ignored\n"
        "SELECT '$not_param', \"$also_not\", $$ $dollar_ignored $$, *\n"
        "FROM $tbl\n"
        "WHERE region = $region AND amount >= $min_amt AND dt >= $start_dt AND active = $flag AND $extra_cond";
    auto extracted = SqlFormatter::extract_param_names(param_sql);
    AURRY_EXPECT_EQ(extracted.size(), size_t{6});
    AURRY_EXPECT_EQ(extracted[0], std::string("tbl"));
    AURRY_EXPECT_EQ(extracted[1], std::string("region"));

    std::vector<SqlParamDef> params = {
        {"tbl", "ident", "销售\"表"},
        {"region", "text", "O'Brien"},
        {"min_amt", "number", "100.5"},
        {"start_dt", "date", "2025-01-01"},
        {"flag", "bool", "true"},
        {"extra_cond", "raw", "status <> '删除'"},
    };
    auto sub = compiler->substitute_params(param_sql, params);
    AURRY_EXPECT_TRUE(sub.has_value());
    AURRY_EXPECT_TRUE(contains(*sub, "-- 注释中 $ignored"));
    AURRY_EXPECT_TRUE(contains(*sub, "'$not_param'"));
    AURRY_EXPECT_TRUE(contains(*sub, "\"$also_not\""));
    AURRY_EXPECT_TRUE(contains(*sub, "$$ $dollar_ignored $$"));
    AURRY_EXPECT_TRUE(contains(*sub, "FROM \"销售\"\"表\""));
    AURRY_EXPECT_TRUE(contains(*sub, "region = 'O''Brien'"));
    AURRY_EXPECT_TRUE(contains(*sub, "amount >= 100.5"));
    AURRY_EXPECT_TRUE(contains(*sub, "dt >= DATE '2025-01-01'"));
    AURRY_EXPECT_TRUE(contains(*sub, "active = TRUE"));
    AURRY_EXPECT_TRUE(contains(*sub, "status <> '删除'"));

    // 缺失参数报中文错误
    auto sub_missing = compiler->substitute_params("SELECT * FROM t WHERE a = $missing_var", {});
    AURRY_EXPECT_FALSE(sub_missing.has_value());
    AURRY_EXPECT_TRUE(contains(sub_missing.error().message, "缺少 SQL 参数定义"));
    AURRY_EXPECT_TRUE(contains(sub_missing.error().message, "$missing_var"));

    // 数值参数防 SQL 注入拦截
    auto sub_inj = compiler->substitute_params(
        "SELECT * FROM t WHERE x = $n", {{"n", "number", "1 OR 1=1"}});
    AURRY_EXPECT_FALSE(sub_inj.has_value());
    AURRY_EXPECT_TRUE(contains(sub_inj.error().message, "格式无效"));

    // 12.4 智能补全上下文分析
    {
        std::string s = "SELECT * FROM ord";
        auto ctx = SqlFormatter::analyze_completion_context(s, s.size());
        AURRY_EXPECT_EQ(static_cast<uint8_t>(ctx.kind), static_cast<uint8_t>(CompletionKind::TableOrView));
        AURRY_EXPECT_EQ(ctx.prefix, std::string("ord"));
        AURRY_EXPECT_EQ(ctx.replace_start, size_t{14});
    }
    {
        std::string s = "SELECT o.am FROM orders AS o JOIN regions r ON o.rid = r.id";
        auto ctx = SqlFormatter::analyze_completion_context(s, 11); // 光标位于 "o.am" 末尾
        AURRY_EXPECT_EQ(static_cast<uint8_t>(ctx.kind), static_cast<uint8_t>(CompletionKind::ColumnOfTable));
        AURRY_EXPECT_EQ(ctx.qualifier_alias, std::string("o"));
        AURRY_EXPECT_EQ(ctx.qualifier_table, std::string("orders"));
        AURRY_EXPECT_EQ(ctx.prefix, std::string("am"));
    }
    {
        std::string s = "SELECT 'hello world' FROM t";
        auto ctx = SqlFormatter::analyze_completion_context(s, 12); // 光标位于字符串内部
        AURRY_EXPECT_TRUE(ctx.inside_string_or_comment);
    }
    {
        std::string s = "SELECT sum";
        auto ctx = SqlFormatter::analyze_completion_context(s, s.size());
        AURRY_EXPECT_EQ(static_cast<uint8_t>(ctx.kind),
                        static_cast<uint8_t>(CompletionKind::KeywordOrFunctionOrColumn));
        AURRY_EXPECT_EQ(ctx.prefix, std::string("sum"));
    }
}

// ============================================================================
// 13. Lane A (v4 Scope Audit #6a/#6b/#6c) — 滚动窗口、智能 Cast、非等值关联与往返
// ============================================================================
void test_v4_sliding_window_smart_cast_non_equi_and_roundtrip() {
    auto compiler = create_pipeline_compiler();

    // 13.1 WindowFrameMode::SlidingRows — 滚动行数（含 0->CURRENT ROW 与 -1->UNBOUNDED）
    {
        PipelineDef p;
        p.source_relation = "daily_sales";
        ComputeWindowSpec cw;

        ComputeItem ma7;
        ma7.output_column = "ma_7";
        ma7.mode = ComputeMode::Window;
        ma7.window_func = WindowFunc::Avg;
        ma7.target_column = "amount";
        ma7.partition_by = {"region"};
        ma7.order_by = {SortSpec{"dt", true, false}};
        ma7.frame = WindowFrameMode::SlidingRows;
        ma7.frame_preceding = 6;
        ma7.frame_following = 0;
        cw.items.push_back(ma7);

        ComputeItem centered;
        centered.output_column = "win_3_2";
        centered.mode = ComputeMode::Window;
        centered.window_func = WindowFunc::Sum;
        centered.target_column = "amount";
        centered.order_by = {SortSpec{"dt", true, false}};
        centered.frame = WindowFrameMode::SlidingRows;
        centered.frame_preceding = 3;
        centered.frame_following = 2;
        cw.items.push_back(centered);

        ComputeItem tail_unbounded;
        tail_unbounded.output_column = "fwd_sum";
        tail_unbounded.mode = ComputeMode::Window;
        tail_unbounded.window_func = WindowFunc::Sum;
        tail_unbounded.target_column = "amount";
        tail_unbounded.order_by = {SortSpec{"dt", true, false}};
        tail_unbounded.frame = WindowFrameMode::SlidingRows;
        tail_unbounded.frame_preceding = 0;
        tail_unbounded.frame_following = -1;
        cw.items.push_back(tail_unbounded);

        ComputeItem head_unbounded;
        head_unbounded.output_column = "upto_next1";
        head_unbounded.mode = ComputeMode::Window;
        head_unbounded.window_func = WindowFunc::Max;
        head_unbounded.target_column = "amount";
        head_unbounded.order_by = {SortSpec{"dt", true, false}};
        head_unbounded.frame = WindowFrameMode::SlidingRows;
        head_unbounded.frame_preceding = -1;
        head_unbounded.frame_following = 1;
        cw.items.push_back(head_unbounded);

        p.steps.push_back(PipelineStep{"cw_s", StepKind::ComputeWindow, "滚动窗口", true, cw});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "AVG(\"amount\") OVER (PARTITION BY \"region\" ORDER BY \"dt\" ASC NULLS LAST "
            "ROWS BETWEEN 6 PRECEDING AND CURRENT ROW) AS \"ma_7\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "SUM(\"amount\") OVER (ORDER BY \"dt\" ASC NULLS LAST "
            "ROWS BETWEEN 3 PRECEDING AND 2 FOLLOWING) AS \"win_3_2\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "SUM(\"amount\") OVER (ORDER BY \"dt\" ASC NULLS LAST "
            "ROWS BETWEEN CURRENT ROW AND UNBOUNDED FOLLOWING) AS \"fwd_sum\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "MAX(\"amount\") OVER (ORDER BY \"dt\" ASC NULLS LAST "
            "ROWS BETWEEN UNBOUNDED PRECEDING AND 1 FOLLOWING) AS \"upto_next1\""));

        // 非法窗口行数 (< -1) 报错拦截
        PipelineDef bad_p = p;
        auto bad_cw = cw;
        bad_cw.items[0].frame_preceding = -2;
        bad_p.steps[0].spec = bad_cw;
        AURRY_EXPECT_FALSE(compiler->compile(bad_p).has_value());
    }

    // 13.2 Smart Cast: clean_numeric (千分位/货币符号) 与 parse_format (TRY_STRPTIME / STRPTIME)
    {
        PipelineDef p;
        p.source_relation = "messy_cn";
        ColumnOpsSpec co;

        ColumnAction clean_dec;
        clean_dec.op = ColumnActionKind::Cast;
        clean_dec.column = "金额文本";
        clean_dec.target_type = "DECIMAL(18,2)";
        clean_dec.safe_try_cast = true;
        clean_dec.clean_numeric = true;
        co.actions.push_back(clean_dec);

        ColumnAction clean_int_strict;
        clean_int_strict.op = ColumnActionKind::Cast;
        clean_int_strict.column = "数量文本";
        clean_int_strict.target_type = "BIGINT";
        clean_int_strict.safe_try_cast = false;
        clean_int_strict.clean_numeric = true;
        co.actions.push_back(clean_int_strict);

        ColumnAction parse_dt;
        parse_dt.op = ColumnActionKind::Cast;
        parse_dt.column = "日期文本";
        parse_dt.target_type = "DATE";
        parse_dt.safe_try_cast = true;
        parse_dt.parse_format = "%Y年%m月%d日";
        co.actions.push_back(parse_dt);

        ColumnAction parse_ts_strict;
        parse_ts_strict.op = ColumnActionKind::Cast;
        parse_ts_strict.column = "时间文本";
        parse_ts_strict.target_type = "TIMESTAMP";
        parse_ts_strict.safe_try_cast = false;
        parse_ts_strict.parse_format = "%Y/%m/%d %H:%M:%S";
        co.actions.push_back(parse_ts_strict);

        // clean_numeric 对非数值类型 (VARCHAR) 不应套 REGEXP_REPLACE
        ColumnAction non_num_cast;
        non_num_cast.op = ColumnActionKind::Cast;
        non_num_cast.column = "代码";
        non_num_cast.target_type = "VARCHAR";
        non_num_cast.clean_numeric = true;
        co.actions.push_back(non_num_cast);

        p.steps.push_back(PipelineStep{"co_s", StepKind::ColumnOps, "智能转换", true, co});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "TRY_CAST(REGEXP_REPLACE(REGEXP_REPLACE(TRIM(CAST(\"金额文本\" AS VARCHAR)), "
            "'[€£%¥￥$,，\\s\\x{3000}]', '', 'g'), '^\\(([^()]+)\\)$', '-\\1') AS DECIMAL(18,2)) AS \"金额文本\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "CAST(REGEXP_REPLACE(REGEXP_REPLACE(TRIM(CAST(\"数量文本\" AS VARCHAR)), "
            "'[€£%¥￥$,，\\s\\x{3000}]', '', 'g'), '^\\(([^()]+)\\)$', '-\\1') AS BIGINT) AS \"数量文本\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "CAST(TRY_STRPTIME(TRIM(CAST(\"日期文本\" AS VARCHAR)), '%Y年%m月%d日') AS DATE) AS \"日期文本\""));
        AURRY_EXPECT_TRUE(contains(
            res->sql,
            "CAST(STRPTIME(TRIM(CAST(\"时间文本\" AS VARCHAR)), '%Y/%m/%d %H:%M:%S') AS TIMESTAMP) AS \"时间文本\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "TRY_CAST(\"代码\" AS VARCHAR) AS \"代码\""));
    }

    // 13.3 Non-Equi / Range Join Operators (Eq / null_safe / Neq / Gt / Gte / Lt / Lte)
    {
        PipelineDef p;
        p.source_relation = "tx";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "rate_tiers";
        js.join_type = JoinType::Left;
        js.right_prefix = "tier_";
        js.keys = {
            JoinKeyPair{"category", "cat", false, JoinOp::Eq},
            JoinKeyPair{"sub_cat", "sub", true, JoinOp::Eq},
            JoinKeyPair{"tx_date", "start_date", false, JoinOp::Gte},
            JoinKeyPair{"tx_date", "end_date", false, JoinOp::Lte},
            JoinKeyPair{"amount", "min_amt", false, JoinOp::Gt},
            JoinKeyPair{"amount", "max_amt", false, JoinOp::Lt},
            JoinKeyPair{"status", "excluded_status", false, JoinOp::Neq},
        };
        p.steps.push_back(PipelineStep{"j_ne", StepKind::JoinSetOp, "区间关联", true, js});
        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"category\" = _r.\"tier_cat\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"sub_cat\" IS NOT DISTINCT FROM _r.\"tier_sub\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"tx_date\" >= _r.\"tier_start_date\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"tx_date\" <= _r.\"tier_end_date\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"amount\" > _r.\"tier_min_amt\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"amount\" < _r.\"tier_max_amt\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"status\" <> _r.\"tier_excluded_status\""));
    }

    // 13.4 无损 JSON 往返（含全部新字段）+ 缺省旧版本 JSON 100% 向后兼容
    {
        PipelineDef orig;
        orig.version = 1;
        orig.source_relation = "raw_t";

        ColumnOpsSpec co;
        ColumnAction ca;
        ca.op = ColumnActionKind::Cast;
        ca.column = "price";
        ca.target_type = "DECIMAL(18,2)";
        ca.safe_try_cast = true;
        ca.clean_numeric = true;
        ca.parse_format = "%Y%m%d";
        co.actions.push_back(ca);
        orig.steps.push_back(PipelineStep{"s_co", StepKind::ColumnOps, "智能转型", true, co});

        ComputeWindowSpec cw;
        ComputeItem ci;
        ci.output_column = "ma7";
        ci.mode = ComputeMode::Window;
        ci.window_func = WindowFunc::Avg;
        ci.target_column = "price";
        ci.order_by = {SortSpec{"dt", true, false}};
        ci.frame = WindowFrameMode::SlidingRows;
        ci.frame_preceding = 6;
        ci.frame_following = 1;
        cw.items.push_back(ci);
        orig.steps.push_back(PipelineStep{"s_cw", StepKind::ComputeWindow, "滚动均值", true, cw});

        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "tiers";
        js.join_type = JoinType::Inner;
        js.keys = {
            JoinKeyPair{"dt", "start_dt", false, JoinOp::Gte},
            JoinKeyPair{"dt", "end_dt", false, JoinOp::Lte},
            JoinKeyPair{"tag", "bad_tag", false, JoinOp::Neq},
        };
        orig.steps.push_back(PipelineStep{"s_js", StepKind::JoinSetOp, "区间关联", true, js});

        Json j1 = compiler->pipeline_to_json(orig);
        std::string dump1 = j1.dump(2);
        auto parsed = Json::parse(dump1);
        AURRY_EXPECT_TRUE(parsed.has_value());
        auto decoded = compiler->pipeline_from_json(*parsed);
        AURRY_EXPECT_TRUE(decoded.has_value());
        AURRY_EXPECT_EQ(dump1, compiler->pipeline_to_json(*decoded).dump(2));

        const auto& dec_co = std::get<ColumnOpsSpec>(decoded->steps[0].spec);
        AURRY_EXPECT_TRUE(dec_co.actions[0].clean_numeric);
        AURRY_EXPECT_EQ(dec_co.actions[0].parse_format, std::string("%Y%m%d"));

        const auto& dec_cw = std::get<ComputeWindowSpec>(decoded->steps[1].spec);
        AURRY_EXPECT_TRUE(dec_cw.items[0].frame == WindowFrameMode::SlidingRows);
        AURRY_EXPECT_EQ(dec_cw.items[0].frame_preceding, int32_t{6});
        AURRY_EXPECT_EQ(dec_cw.items[0].frame_following, int32_t{1});

        const auto& dec_js = std::get<JoinSetOpSpec>(decoded->steps[2].spec);
        AURRY_EXPECT_EQ(dec_js.keys.size(), size_t{3});
        AURRY_EXPECT_TRUE(dec_js.keys[0].op == JoinOp::Gte);
        AURRY_EXPECT_TRUE(dec_js.keys[1].op == JoinOp::Lte);
        AURRY_EXPECT_TRUE(dec_js.keys[2].op == JoinOp::Neq);

        // 向后兼容：旧版 JSON 不含 clean_numeric / parse_format / frame_preceding / frame_following / op
        auto legacy_json = Json::parse(R"({
            "version": 1,
            "source_relation": "legacy_t",
            "steps": [
                {
                    "id": "st1",
                    "kind": "column_ops",
                    "spec": {
                        "actions": [{"op": "cast", "column": "amt", "target_type": "DOUBLE"}]
                    }
                },
                {
                    "id": "st2",
                    "kind": "compute_window",
                    "spec": {
                        "items": [{
                            "output_column": "s",
                            "mode": "window",
                            "window_func": "sum",
                            "target_column": "amt",
                            "frame": "auto"
                        }]
                    }
                },
                {
                    "id": "st3",
                    "kind": "join_set_op",
                    "spec": {
                        "mode": "join",
                        "right_source": "r",
                        "keys": [{"left_column": "k", "right_column": "k", "null_safe": true}]
                    }
                }
            ]
        })");
        AURRY_EXPECT_TRUE(legacy_json.has_value());
        auto leg = compiler->pipeline_from_json(*legacy_json);
        AURRY_EXPECT_TRUE(leg.has_value());
        if (leg.has_value()) {
            const auto& lco = std::get<ColumnOpsSpec>(leg->steps[0].spec);
            AURRY_EXPECT_FALSE(lco.actions[0].clean_numeric);
            AURRY_EXPECT_TRUE(lco.actions[0].parse_format.empty());

            const auto& lcw = std::get<ComputeWindowSpec>(leg->steps[1].spec);
            AURRY_EXPECT_EQ(lcw.items[0].frame_preceding, int32_t{6});
            AURRY_EXPECT_EQ(lcw.items[0].frame_following, int32_t{0});

            const auto& ljs = std::get<JoinSetOpSpec>(leg->steps[2].spec);
            AURRY_EXPECT_TRUE(ljs.keys[0].null_safe);
            AURRY_EXPECT_TRUE(ljs.keys[0].op == JoinOp::Eq);
        }

        // 非法 op 字符串应被拒绝
        auto bad_op_json = Json::parse(R"({
            "version": 1,
            "source_relation": "t",
            "steps": [{
                "id": "j1",
                "kind": "join_set_op",
                "spec": {
                    "mode": "join",
                    "right_source": "r",
                    "keys": [{"left_column": "a", "right_column": "b", "op": "like"}]
                }
            }]
        })");
        AURRY_EXPECT_TRUE(bad_op_json.has_value());
        AURRY_EXPECT_FALSE(compiler->pipeline_from_json(*bad_op_json).has_value());
    }
}

// ============================================================================
// 14. v5 DuckDB 2.0.1 Superpowers — ASOF JOIN / CUBE / GROUPING SETS /
//     __aurry_memo 增量编译与穿透 / 宽表 HASH 短路 DiffCompiler / 格式化器升级
// ============================================================================
void test_v5_duckdb_superpowers() {
    auto compiler = create_pipeline_compiler();

    // 14.1 ASOF LEFT JOIN & ASOF INNER JOIN（编译 + 严格 1-不等式键校验 + JSON 往返）
    {
        PipelineDef p;
        p.source_relation = "trades";
        JoinSetOpSpec js;
        js.mode = JoinSetMode::Join;
        js.right_source = "fx_rates";
        js.join_type = JoinType::AsofLeft;
        js.right_prefix = "fx_";
        js.keys = {
            JoinKeyPair{"currency", "currency", false, JoinOp::Eq},
            JoinKeyPair{"trade_ts", "effective_ts", false, JoinOp::Gte},
        };
        p.steps.push_back(PipelineStep{"asof1", StepKind::JoinSetOp, "时序汇率匹配", true, js});

        auto res = compiler->compile(p);
        AURRY_EXPECT_TRUE(res.has_value());
        AURRY_EXPECT_TRUE(contains(res->sql, "ASOF LEFT JOIN"));
        AURRY_EXPECT_TRUE(contains(res->sql, "COLUMNS('(.*)') AS \"fx_\\1\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"currency\" = _r.\"fx_currency\""));
        AURRY_EXPECT_TRUE(contains(res->sql, "_l.\"trade_ts\" >= _r.\"fx_effective_ts\""));

        // ASOF INNER JOIN + 显式挑选右表列
        js.join_type = JoinType::AsofInner;
        js.select_right_columns = {"rate"};
        p.steps[0].spec = js;
        auto res_in = compiler->compile(p);
        AURRY_EXPECT_TRUE(res_in.has_value());
        AURRY_EXPECT_TRUE(contains(res_in->sql, "ASOF INNER JOIN"));
        AURRY_EXPECT_TRUE(contains(res_in->sql, "_r.\"rate\" AS \"fx_rate\""));

        // JSON 往返校验
        Json j1 = compiler->pipeline_to_json(p);
        std::string dump1 = j1.dump(2);
        auto parsed = Json::parse(dump1);
        AURRY_EXPECT_TRUE(parsed.has_value());
        auto dec = compiler->pipeline_from_json(*parsed);
        AURRY_EXPECT_TRUE(dec.has_value());
        AURRY_EXPECT_EQ(dump1, compiler->pipeline_to_json(*dec).dump(2));
        const auto& dec_js = std::get<JoinSetOpSpec>(dec->steps[0].spec);
        AURRY_EXPECT_TRUE(dec_js.join_type == JoinType::AsofInner);

        // 严格校验拦截：0 个不等式键 -> 报错
        JoinSetOpSpec bad_zero = js;
        bad_zero.keys = {JoinKeyPair{"currency", "currency", false, JoinOp::Eq}};
        p.steps[0].spec = bad_zero;
        auto err0 = compiler->compile(p);
        AURRY_EXPECT_FALSE(err0.has_value());
        AURRY_EXPECT_TRUE(contains(err0.error().message, "ASOF JOIN"));

        // 严格校验拦截：2 个不等式键 -> 报错
        JoinSetOpSpec bad_two = js;
        bad_two.keys = {
            JoinKeyPair{"ts1", "ts1", false, JoinOp::Gte},
            JoinKeyPair{"ts2", "ts2", false, JoinOp::Lte},
        };
        p.steps[0].spec = bad_two;
        AURRY_EXPECT_FALSE(compiler->compile(p).has_value());

        // 严格校验拦截：含 <> 运算符 -> 报错
        JoinSetOpSpec bad_neq = js;
        bad_neq.keys = {
            JoinKeyPair{"currency", "currency", false, JoinOp::Neq},
            JoinKeyPair{"trade_ts", "effective_ts", false, JoinOp::Gte},
        };
        p.steps[0].spec = bad_neq;
        AURRY_EXPECT_FALSE(compiler->compile(p).has_value());
    }

    // 14.2 CUBE 与 GROUPING SETS（编译 + GROUPING_ID 穿透明细 + JSON 往返）
    {
        PipelineDef p;
        p.source_relation = "sales";

        AggregatePivotSpec cube_spec;
        cube_spec.mode = AggregateMode::GroupBy;
        cube_spec.group_by = {"region", "category"};
        cube_spec.grouping_mode = GroupingMode::Cube;
        cube_spec.aggregations = {{AggFunc::Sum, "amount", "total_amt"}};
        p.steps.push_back(PipelineStep{"agg_c", StepKind::AggregatePivot, "全维小计", true, cube_spec});

        auto r_cube = compiler->compile(p);
        AURRY_EXPECT_TRUE(r_cube.has_value());
        AURRY_EXPECT_TRUE(contains(r_cube->sql, "GROUPING_ID(\"region\", \"category\") AS \"_rollup_level\""));
        AURRY_EXPECT_TRUE(contains(r_cube->sql, "GROUP BY CUBE(\"region\", \"category\")"));

        // CUBE 穿透明细：_rollup_level = 2 (binary 10 -> region 上卷，category 保留)
        DrillThroughRequest dreq;
        dreq.agg_step_index = 0;
        dreq.group_filters = {
            {"region", CellValue::null_val()},
            {"category", CellValue::from_text("数码")},
            {"_rollup_level", CellValue::from_text("2")},
        };
        auto r_drill = compiler->compile_drill_through(p, dreq);
        AURRY_EXPECT_TRUE(r_drill.has_value());
        AURRY_EXPECT_FALSE(contains(*r_drill, "\"region\" IS NULL"));
        AURRY_EXPECT_TRUE(contains(*r_drill, "CAST(\"category\" AS VARCHAR) = '数码'"));

        // GROUPING SETS
        AggregatePivotSpec gs_spec;
        gs_spec.mode = AggregateMode::GroupBy;
        gs_spec.group_by = {"region", "category"};
        gs_spec.grouping_mode = GroupingMode::GroupingSets;
        gs_spec.grouping_sets = {{"region", "category"}, {"region"}, {}};
        gs_spec.aggregations = {{AggFunc::CountAll, "", "cnt"}};
        p.steps[0].spec = gs_spec;

        auto r_gs = compiler->compile(p);
        AURRY_EXPECT_TRUE(r_gs.has_value());
        AURRY_EXPECT_TRUE(contains(r_gs->sql, "GROUP BY GROUPING SETS ((\"region\", \"category\"), (\"region\"), ())"));
        AURRY_EXPECT_TRUE(contains(r_gs->sql, "GROUPING_ID(\"region\", \"category\") AS \"_rollup_level\""));

        // JSON 往返验证（保留 grouping_mode & grouping_sets）
        Json j1 = compiler->pipeline_to_json(p);
        std::string dump1 = j1.dump(2);
        auto parsed = Json::parse(dump1);
        AURRY_EXPECT_TRUE(parsed.has_value());
        auto dec = compiler->pipeline_from_json(*parsed);
        AURRY_EXPECT_TRUE(dec.has_value());
        AURRY_EXPECT_EQ(dump1, compiler->pipeline_to_json(*dec).dump(2));
        const auto& dec_ap = std::get<AggregatePivotSpec>(dec->steps[0].spec);
        AURRY_EXPECT_TRUE(dec_ap.grouping_mode == GroupingMode::GroupingSets);
        AURRY_EXPECT_EQ(dec_ap.grouping_sets.size(), size_t{3});

        // 空 grouping_sets 应报错
        gs_spec.grouping_sets.clear();
        p.steps[0].spec = gs_spec;
        AURRY_EXPECT_FALSE(compiler->compile(p).has_value());
    }

    // 14.3 __aurry_memo 增量前缀记忆化编译与穿透明细（compile_from_memo / compile_drill_through_from_memo）
    {
        PipelineDef p;
        p.source_relation = "big_ledger";
        p.steps.push_back(PipelineStep{
            "s1", StepKind::Filter, "金额大于零", true,
            FilterSpec{FilterNode::make_condition("amount", FilterOp::Gt, "0", "number")}});
        {
            ComputeWindowSpec cw;
            ComputeItem ci;
            ci.output_column = "run_sum";
            ci.mode = ComputeMode::Window;
            ci.window_func = WindowFunc::RunningSum;
            ci.target_column = "amount";
            ci.partition_by = {"region"};
            ci.order_by = {SortSpec{"dt", true, false}};
            cw.items.push_back(ci);
            p.steps.push_back(PipelineStep{"s2", StepKind::ComputeWindow, "累计求和", true, cw});
        }
        p.steps.push_back(PipelineStep{
            "s3", StepKind::Filter, "高额筛选", true,
            FilterSpec{FilterNode::make_condition("run_sum", FilterOp::Gte, "5000", "number")}});

        auto prefix_compiled = compiler->compile(p, 1);
        AURRY_EXPECT_TRUE(prefix_compiled.has_value());
        const uint64_t h1 = pipeline::compute_prefix_hash(prefix_compiled->sql);
        const uint64_t h2 = pipeline::compute_prefix_hash(prefix_compiled->sql);
        AURRY_EXPECT_EQ(h1, h2);
        AURRY_EXPECT_TRUE(h1 != 0ULL);

        auto memo_compiled = compiler->compile_from_memo(p, 1, "__aurry_memo.m_abc123", 2);
        AURRY_EXPECT_TRUE(memo_compiled.has_value());
        AURRY_EXPECT_EQ(memo_compiled->final_cte_name, std::string("step_3"));
        AURRY_EXPECT_TRUE(contains(memo_compiled->sql, "\"__aurry_memo\".\"m_abc123\""));
        AURRY_EXPECT_TRUE(contains(memo_compiled->sql, "step_2 AS ("));
        AURRY_EXPECT_TRUE(contains(memo_compiled->sql, "step_3 AS ("));
        AURRY_EXPECT_FALSE(contains(memo_compiled->sql, "big_ledger"));
        AURRY_EXPECT_FALSE(contains(memo_compiled->sql, "RUNNING"));

        // 引擎 ensure_prefix_memo_sync 返回已加双引号的 `"__aurry_memo"."m_abc123"` 也不能二次加引号
        auto memo_quoted =
            compiler->compile_from_memo(p, 1, "\"__aurry_memo\".\"m_abc123\"", 2);
        AURRY_EXPECT_TRUE(memo_quoted.has_value());
        AURRY_EXPECT_TRUE(contains(memo_quoted->sql, "FROM \"__aurry_memo\".\"m_abc123\""));
        AURRY_EXPECT_FALSE(contains(memo_quoted->sql, "\"\"\"__aurry_memo"));

        // Drill-through from memo
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region"};
        agg.aggregations = {{AggFunc::Sum, "amount", "s"}};
        p.steps.push_back(PipelineStep{"s4", StepKind::AggregatePivot, "汇总", true, agg});
        DrillThroughRequest dreq;
        dreq.agg_step_index = 3;
        dreq.group_filters = {{"region", CellValue::from_text("华东")}};
        auto memo_drill =
            compiler->compile_drill_through_from_memo(p, dreq, "__aurry_memo.m_preagg");
        AURRY_EXPECT_TRUE(memo_drill.has_value());
        AURRY_EXPECT_TRUE(contains(*memo_drill, "\"__aurry_memo\".\"m_preagg\""));
        AURRY_EXPECT_TRUE(contains(*memo_drill, "CAST(\"region\" AS VARCHAR) = '华东'"));
        AURRY_EXPECT_FALSE(contains(*memo_drill, "big_ledger"));
    }

    // 14.4 宽表 DiffCompiler（移除物理类型 HASH 短路，统一谓词 + 出现序号 + 显式列投影 + 汇总零 CONCAT_WS）
    {
        TableDiffSpec wide;
        wide.left_relation = "snap_a";
        wide.right_relation = "snap_b";
        wide.key_columns = {"id"};
        wide.compare_columns = {"c1", "c2", "c3", "c4", "c5", "c6"};
        wide.numeric_tolerance = 0.0;

        auto det_sql = compiler->compile_table_diff(wide);
        AURRY_EXPECT_TRUE(det_sql.has_value());
        AURRY_EXPECT_FALSE(contains(*det_sql, "HASH("));
        AURRY_EXPECT_FALSE(contains(*det_sql, "__aurry_l_hash"));
        AURRY_EXPECT_FALSE(contains(*det_sql, ",\n        *\n"));
        AURRY_EXPECT_TRUE(contains(*det_sql, "ROW_NUMBER() OVER (PARTITION BY \"id\" ORDER BY \"c1\", \"c2\", \"c3\", \"c4\", \"c5\", \"c6\") AS \"__aurry_occ\""));
        AURRY_EXPECT_TRUE(contains(*det_sql, "_l.\"__aurry_occ\" = _r.\"__aurry_occ\""));
        AURRY_EXPECT_TRUE(contains(*det_sql, "_diff_raw AS ("));
        AURRY_EXPECT_TRUE(contains(*det_sql, "WHEN \"_changed_cols\" <> '' THEN '变更'"));

        auto sum_sql = compiler->compile_table_diff_summary(wide);
        AURRY_EXPECT_TRUE(sum_sql.has_value());
        AURRY_EXPECT_FALSE(contains(*sum_sql, "HASH("));
        AURRY_EXPECT_FALSE(contains(*sum_sql, "__aurry_l_hash"));
        AURRY_EXPECT_FALSE(contains(*sum_sql, "CONCAT_WS"));
        AURRY_EXPECT_FALSE(contains(*sum_sql, "旧__c1"));
        AURRY_EXPECT_TRUE(contains(*sum_sql, "ROW_NUMBER() OVER (PARTITION BY \"id\" ORDER BY \"c1\", \"c2\", \"c3\", \"c4\", \"c5\", \"c6\") AS \"__aurry_occ\""));
        AURRY_EXPECT_TRUE(contains(*sum_sql, "_l.\"__aurry_occ\" = _r.\"__aurry_occ\""));

        // 有容差时同样保持汇总零 CONCAT_WS 且零 HASH
        wide.numeric_tolerance = 0.01;
        auto tol_sum = compiler->compile_table_diff_summary(wide);
        AURRY_EXPECT_TRUE(tol_sum.has_value());
        AURRY_EXPECT_FALSE(contains(*tol_sum, "HASH("));
        AURRY_EXPECT_FALSE(contains(*tol_sum, "CONCAT_WS"));
        AURRY_EXPECT_TRUE(contains(*tol_sum, "typeof(_l.\"c1\")"));
    }

    // 14.5 SqlFormatter 识别 ASOF LEFT JOIN 为独立连接子句
    {
        std::string fmt = compiler->format_sql(
            "select l.id, r.rate from trades l asof left join fx_rates r on l.ccy = r.ccy and l.ts >= r.ts;");
        AURRY_EXPECT_TRUE(contains(fmt, "\nASOF LEFT JOIN fx_rates"));
        AURRY_EXPECT_EQ(fmt, compiler->format_sql(fmt));
    }
}

void test_diff_compiler_unified_predicates_occurrence_and_tolerance() {
    auto compiler = create_pipeline_compiler();

    // 1. Schema-aware typed tolerance: Integer/Decimal -> DECIMAL(38, 10), Float -> DOUBLE, Text -> exact base_eq
    {
        TableDiffSpec spec;
        spec.left_relation = "t_left";
        spec.right_relation = "t_right";
        spec.key_columns = {"id"};
        spec.compare_columns = {"big_id", "amount", "ratio", "code"};
        spec.numeric_tolerance = 0.01;
        spec.left_schema = {
            {"id", "INTEGER", LogicalCategory::Integer, false, false},
            {"big_id", "BIGINT", LogicalCategory::Integer, true, false},
            {"amount", "DECIMAL(18,2)", LogicalCategory::Decimal, true, false},
            {"ratio", "DOUBLE", LogicalCategory::Float, true, false},
            {"code", "VARCHAR", LogicalCategory::Text, true, true},
        };
        spec.right_schema = {
            {"id", "BIGINT", LogicalCategory::Integer, false, false},
            {"big_id", "BIGINT", LogicalCategory::Integer, true, false},
            {"amount", "DECIMAL(18,4)", LogicalCategory::Decimal, true, false},
            {"ratio", "DOUBLE", LogicalCategory::Float, true, false},
            {"code", "VARCHAR", LogicalCategory::Text, true, true},
        };

        auto det = compiler->compile_table_diff(spec);
        AURRY_EXPECT_TRUE(det.has_value());
        AURRY_EXPECT_TRUE(contains(*det, "TRY_CAST(_l.\"big_id\" AS DECIMAL(38, 10))"));
        AURRY_EXPECT_TRUE(contains(*det, "TRY_CAST(_l.\"amount\" AS DECIMAL(38, 10))"));
        AURRY_EXPECT_TRUE(contains(*det, "TRY_CAST(_l.\"ratio\" AS DOUBLE)"));
        AURRY_EXPECT_FALSE(contains(*det, "TRY_CAST(_l.\"ratio\" AS DECIMAL(38, 10))"));
        AURRY_EXPECT_FALSE(contains(*det, "TRY_CAST(_l.\"code\" AS"));
        AURRY_EXPECT_FALSE(contains(*det, "typeof("));

        auto sum = compiler->compile_table_diff_summary(spec);
        AURRY_EXPECT_TRUE(sum.has_value());
        AURRY_EXPECT_TRUE(contains(*sum, "TRY_CAST(_l.\"big_id\" AS DECIMAL(38, 10))"));
        AURRY_EXPECT_FALSE(contains(*sum, "TRY_CAST(_l.\"code\" AS"));
        AURRY_EXPECT_FALSE(contains(*sum, "CONCAT_WS"));
    }

    // 2. Empty compare_columns contract: auto-resolve with schemas, fail fast without schemas, allow explicit key-only
    {
        TableDiffSpec no_cols;
        no_cols.left_relation = "a";
        no_cols.right_relation = "b";
        no_cols.key_columns = {"id"};

        auto err_det = compiler->compile_table_diff(no_cols);
        AURRY_EXPECT_FALSE(err_det.has_value());
        AURRY_EXPECT_TRUE(err_det.error().code == ErrorCode::InvalidArgument);

        auto err_sum = compiler->compile_table_diff_summary(no_cols);
        AURRY_EXPECT_FALSE(err_sum.has_value());
        AURRY_EXPECT_TRUE(err_sum.error().code == ErrorCode::InvalidArgument);

        // Supply schemas -> automatically resolves common non-key columns in left order
        TableDiffSpec with_schemas = no_cols;
        with_schemas.left_schema = {
            {"id", "INTEGER", LogicalCategory::Integer, false, false},
            {"only_left", "VARCHAR", LogicalCategory::Text, true, false},
            {"val_a", "DOUBLE", LogicalCategory::Float, true, false},
            {"val_b", "VARCHAR", LogicalCategory::Text, true, false},
        };
        with_schemas.right_schema = {
            {"id", "INTEGER", LogicalCategory::Integer, false, false},
            {"val_b", "VARCHAR", LogicalCategory::Text, true, false},
            {"only_right", "INTEGER", LogicalCategory::Integer, true, false},
            {"val_a", "DOUBLE", LogicalCategory::Float, true, false},
        };
        auto resolved_det = compiler->compile_table_diff(with_schemas);
        AURRY_EXPECT_TRUE(resolved_det.has_value());
        AURRY_EXPECT_TRUE(contains(*resolved_det, "_l.\"val_a\" AS \"旧__val_a\""));
        AURRY_EXPECT_TRUE(contains(*resolved_det, "_l.\"val_b\" AS \"旧__val_b\""));
        AURRY_EXPECT_FALSE(contains(*resolved_det, "only_left"));
        AURRY_EXPECT_FALSE(contains(*resolved_det, "only_right"));

        // Explicit key-only opt-in
        TableDiffSpec key_only = no_cols;
        key_only.allow_key_only_diff = true;
        auto ko_det = compiler->compile_table_diff(key_only);
        AURRY_EXPECT_TRUE(ko_det.has_value());
        AURRY_EXPECT_TRUE(contains(*ko_det, "ORDER BY 1"));
    }

    // 3. Collision-safe internal aliases when user columns match __aurry_l_exists / __aurry_r_exists / __aurry_occ
    {
        TableDiffSpec col_clash;
        col_clash.left_relation = "clash_l";
        col_clash.right_relation = "clash_r";
        col_clash.key_columns = {"__aurry_l_exists"};
        col_clash.compare_columns = {"__aurry_r_exists", "__aurry_occ"};

        auto det = compiler->compile_table_diff(col_clash);
        AURRY_EXPECT_TRUE(det.has_value());
        AURRY_EXPECT_TRUE(contains(*det, "1 AS \"__aurry_l_exists_1\""));
        AURRY_EXPECT_TRUE(contains(*det, "1 AS \"__aurry_r_exists_1\""));
        AURRY_EXPECT_TRUE(contains(*det, "AS \"__aurry_occ_1\""));
        AURRY_EXPECT_TRUE(contains(*det, "_l.\"__aurry_occ_1\" = _r.\"__aurry_occ_1\""));
        AURRY_EXPECT_TRUE(contains(*det, "* EXCLUDE (\"__aurry_l_exists_1\", \"__aurry_r_exists_1\")"));

        auto sum = compiler->compile_table_diff_summary(col_clash);
        AURRY_EXPECT_TRUE(sum.has_value());
        AURRY_EXPECT_TRUE(contains(*sum, "1 AS \"__aurry_l_exists_1\""));
        AURRY_EXPECT_TRUE(contains(*sum, "1 AS \"__aurry_r_exists_1\""));
        AURRY_EXPECT_TRUE(contains(*sum, "AS \"__aurry_occ_1\""));
    }

    // 4. PipelineCodec backward compatibility with legacy JSON (without allow_key_only_diff)
    {
        auto parsed_legacy = Json::parse(
            R"({"left_relation":"a","right_relation":"b","key_columns":["id"],"compare_columns":["v"],"numeric_tolerance":0.01,"ignore_whitespace":false,"ignore_case":false,"status_filter":""})");
        AURRY_EXPECT_TRUE(parsed_legacy.has_value());
        auto spec_res = compiler->diff_spec_from_json(*parsed_legacy);
        AURRY_EXPECT_TRUE(spec_res.has_value());
        AURRY_EXPECT_FALSE(spec_res->allow_key_only_diff);

        spec_res->allow_key_only_diff = true;
        auto roundtrip = compiler->diff_spec_from_json(compiler->diff_spec_to_json(*spec_res));
        AURRY_EXPECT_TRUE(roundtrip.has_value());
        AURRY_EXPECT_TRUE(roundtrip->allow_key_only_diff);
    }
}

void test_v6_duckdb_analytics_extensions_and_codec() {
    auto compiler = create_pipeline_compiler();

    // 1. SortSlice with partition_by (QUALIFY ROW_NUMBER()) vs global LIMIT
    {
        PipelineDef p;
        p.source_relation = "orders";
        SortSliceSpec ss;
        ss.partition_by = {"region"};
        ss.sort_keys = {SortSpec{"amount", false, false}};
        ss.slice_mode = SliceMode::TopN;
        ss.rank_column = "amount";
        ss.limit = 3;
        p.steps.push_back(PipelineStep{"s1", StepKind::SortSlice, "分组Top3", true, ss});

        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        AURRY_EXPECT_TRUE(contains(
            compiled->sql,
            "QUALIFY ROW_NUMBER() OVER (PARTITION BY \"region\" ORDER BY \"amount\" DESC NULLS LAST) <= 3"));
        AURRY_EXPECT_FALSE(contains(compiled->sql, "LIMIT 3"));

        // BottomN partitioned
        ss.slice_mode = SliceMode::BottomN;
        ss.limit = 2;
        p.steps[0].spec = ss;
        auto bot = compiler->compile(p);
        AURRY_EXPECT_TRUE(bot.has_value());
        AURRY_EXPECT_TRUE(contains(
            bot->sql,
            "QUALIFY ROW_NUMBER() OVER (PARTITION BY \"region\" ORDER BY \"amount\" ASC NULLS LAST) <= 2"));

        // LimitOffset partitioned with offset > 0
        ss.slice_mode = SliceMode::LimitOffset;
        ss.limit = 5;
        ss.offset = 2;
        p.steps[0].spec = ss;
        auto lo = compiler->compile(p);
        AURRY_EXPECT_TRUE(lo.has_value());
        AURRY_EXPECT_TRUE(contains(
            lo->sql,
            "QUALIFY ROW_NUMBER() OVER (PARTITION BY \"region\" ORDER BY \"amount\" DESC NULLS LAST) > 2 "
            "AND ROW_NUMBER() OVER (PARTITION BY \"region\" ORDER BY \"amount\" DESC NULLS LAST) <= 7"));

        // Global (empty partition_by) preserves ORDER BY ... LIMIT
        ss.partition_by.clear();
        p.steps[0].spec = ss;
        auto glob = compiler->compile(p);
        AURRY_EXPECT_TRUE(glob.has_value());
        AURRY_EXPECT_TRUE(contains(glob->sql, "LIMIT 5 OFFSET 2"));
        AURRY_EXPECT_FALSE(contains(glob->sql, "QUALIFY"));
    }

    // 2. ComputeWindow RangeInterval, CumulativePct, PctChange + validation
    {
        PipelineDef p;
        p.source_relation = "daily_sales";
        ComputeWindowSpec cw;

        ComputeItem rng;
        rng.output_column = "rolling_7d";
        rng.mode = ComputeMode::Window;
        rng.window_func = WindowFunc::Sum;
        rng.target_column = "amount";
        rng.partition_by = {"region"};
        rng.order_by = {SortSpec{"dt", true, false}};
        rng.frame = WindowFrameMode::RangeInterval;
        rng.range_preceding_value = 7;
        rng.range_following_value = 0;
        rng.range_unit = "DAY";
        cw.items.push_back(rng);

        ComputeItem rng_both = rng;
        rng_both.output_column = "rolling_pm";
        rng_both.range_preceding_value = 2;
        rng_both.range_following_value = 3;
        rng_both.range_unit = "MONTH";
        cw.items.push_back(rng_both);

        ComputeItem cpct;
        cpct.output_column = "cum_pct";
        cpct.mode = ComputeMode::Window;
        cpct.window_func = WindowFunc::CumulativePct;
        cpct.target_column = "amount";
        cpct.partition_by = {"region"};
        cpct.order_by = {SortSpec{"dt", true, false}};
        cw.items.push_back(cpct);

        ComputeItem pdelta;
        pdelta.output_column = "pct_chg";
        pdelta.mode = ComputeMode::Window;
        pdelta.window_func = WindowFunc::PctChange;
        pdelta.target_column = "amount";
        pdelta.partition_by = {"region"};
        pdelta.order_by = {SortSpec{"dt", true, false}};
        pdelta.offset = 1;
        cw.items.push_back(pdelta);

        p.steps.push_back(PipelineStep{"s1", StepKind::ComputeWindow, "窗口分析", true, cw});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        AURRY_EXPECT_TRUE(contains(compiled->sql, "RANGE BETWEEN INTERVAL 7 DAY PRECEDING AND CURRENT ROW"));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "RANGE BETWEEN INTERVAL 2 MONTH PRECEDING AND INTERVAL 3 MONTH FOLLOWING"));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "NULLIF(CAST(SUM(\"amount\") OVER (PARTITION BY \"region\") AS DOUBLE), 0)"));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "LAG(\"amount\", 1) OVER (PARTITION BY \"region\" ORDER BY \"dt\" ASC NULLS LAST)"));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "NULLIF(CAST(LAG(\"amount\", 1)"));

        // RangeInterval validation: order_by.size() != 1
        PipelineDef bad;
        bad.source_relation = "daily_sales";
        ComputeWindowSpec bad_cw;
        ComputeItem bad_rng = rng;
        bad_rng.order_by.clear();
        bad_cw.items.push_back(bad_rng);
        bad.steps.push_back(PipelineStep{"b1", StepKind::ComputeWindow, "err", true, bad_cw});
        auto err0 = compiler->compile(bad);
        AURRY_EXPECT_FALSE(err0.has_value());
        AURRY_EXPECT_TRUE(err0.error().code == ErrorCode::InvalidArgument);

        bad_rng.order_by = {SortSpec{"dt", true, false}, SortSpec{"id", true, false}};
        bad_cw.items[0] = bad_rng;
        bad.steps[0].spec = bad_cw;
        auto err2 = compiler->compile(bad);
        AURRY_EXPECT_FALSE(err2.has_value());
        AURRY_EXPECT_TRUE(err2.error().code == ErrorCode::InvalidArgument);

        // Invalid range_unit (SQL injection attempt)
        bad_rng.order_by = {SortSpec{"dt", true, false}};
        bad_rng.range_unit = "DAY; DROP TABLE x";
        bad_cw.items[0] = bad_rng;
        bad.steps[0].spec = bad_cw;
        auto err_unit = compiler->compile(bad);
        AURRY_EXPECT_FALSE(err_unit.has_value());
        AURRY_EXPECT_TRUE(err_unit.error().code == ErrorCode::InvalidArgument);

        // range_preceding_value < -1 (-1 means UNBOUNDED)
        bad_rng.range_unit = "DAY";
        bad_rng.range_preceding_value = -2;
        bad_cw.items[0] = bad_rng;
        bad.steps[0].spec = bad_cw;
        AURRY_EXPECT_FALSE(compiler->compile(bad).has_value());

        // PctChange offset < 1
        ComputeItem bad_pct = pdelta;
        bad_pct.offset = 0;
        bad_cw.items[0] = bad_pct;
        bad.steps[0].spec = bad_cw;
        AURRY_EXPECT_FALSE(compiler->compile(bad).has_value());
    }

    // 3. AggregatePivot: ArgMax, ArgMin, AggSpec::filter, and multi-metric PivotSpec
    {
        PipelineDef p;
        p.source_relation = "orders";
        AggregatePivotSpec agg;
        agg.mode = AggregateMode::GroupBy;
        agg.group_by = {"region"};

        AggSpec paid_sum;
        paid_sum.func = AggFunc::Sum;
        paid_sum.column = "amount";
        paid_sum.alias = "paid_total";
        paid_sum.filter = FilterNode::make_condition("status", FilterOp::Eq, "paid", "text");
        agg.aggregations.push_back(paid_sum);

        AggSpec latest;
        latest.func = AggFunc::ArgMax;
        latest.column = "status";
        latest.order_column = "order_date";
        latest.alias = "latest_status";
        agg.aggregations.push_back(latest);

        AggSpec earliest;
        earliest.func = AggFunc::ArgMin;
        earliest.column = "amount";
        earliest.order_column = "order_date";
        earliest.alias = "first_amount";
        earliest.filter = FilterNode::make_condition("amount", FilterOp::Gt, "0", "number");
        agg.aggregations.push_back(earliest);

        p.steps.push_back(PipelineStep{"s1", StepKind::AggregatePivot, "条件聚合", true, agg});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        AURRY_EXPECT_TRUE(contains(compiled->sql, "SUM(\"amount\") FILTER (WHERE (\"status\" = 'paid')) AS \"paid_total\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "ARG_MAX(\"status\", \"order_date\") AS \"latest_status\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "ARG_MIN(\"amount\", \"order_date\") FILTER (WHERE (\"amount\" > 0)) AS \"first_amount\""));

        // ArgMax missing order_column -> InvalidArgument
        AggregatePivotSpec bad_agg = agg;
        bad_agg.aggregations = {AggSpec{}};
        bad_agg.aggregations[0].func = AggFunc::ArgMax;
        bad_agg.aggregations[0].column = "status";
        bad_agg.aggregations[0].order_column = "";
        PipelineDef bad_p;
        bad_p.source_relation = "orders";
        bad_p.steps.push_back(PipelineStep{"b1", StepKind::AggregatePivot, "err", true, bad_agg});
        auto err_arg = compiler->compile(bad_p);
        AURRY_EXPECT_FALSE(err_arg.has_value());
        AURRY_EXPECT_TRUE(err_arg.error().code == ErrorCode::InvalidArgument);

        // Multi-metric PivotSpec
        AggregatePivotSpec mpiv;
        mpiv.mode = AggregateMode::Pivot;
        mpiv.pivot.row_keys = {"region"};
        mpiv.pivot.pivot_column = "quarter";
        mpiv.pivot.in_values = {"Q1", "Q2"};
        AggSpec pa1;
        pa1.func = AggFunc::Sum;
        pa1.column = "amount";
        pa1.alias = "rev";
        AggSpec pa2;
        pa2.func = AggFunc::CountAll;
        pa2.alias = "paid_cnt";
        pa2.filter = FilterNode::make_condition("status", FilterOp::Eq, "paid", "text");
        mpiv.pivot.aggregations = {pa1, pa2};

        PipelineDef piv_p;
        piv_p.source_relation = "orders";
        piv_p.steps.push_back(PipelineStep{"p1", StepKind::AggregatePivot, "多指标透视", true, mpiv});
        auto piv_sql = compiler->compile(piv_p);
        AURRY_EXPECT_TRUE(piv_sql.has_value());
        AURRY_EXPECT_TRUE(contains(
            piv_sql->sql,
            "USING SUM(\"amount\") AS \"rev\", COUNT(*) FILTER (WHERE (\"status\" = 'paid')) AS \"paid_cnt\""));
    }

    // 4. ColumnOps: JsonExtract, DateTrunc, NullIfBlank, FillFromColumn, clean_numeric
    {
        PipelineDef p;
        p.source_relation = "raw_events";
        ColumnOpsSpec co;

        ColumnAction je1;
        je1.op = ColumnActionKind::JsonExtract;
        je1.column = "payload";
        je1.json_path = "$.user.city";
        je1.json_extract_as_string = true;
        je1.output_column = "user_city";
        co.actions.push_back(je1);

        ColumnAction je2;
        je2.op = ColumnActionKind::JsonExtract;
        je2.column = "payload";
        je2.json_path = "$.score";
        je2.json_extract_as_string = false;
        je2.output_column = "score_json";
        co.actions.push_back(je2);

        ColumnAction je3;
        je3.op = ColumnActionKind::JsonExtract;
        je3.column = "meta_struct";
        je3.json_path = "items[1].sku";
        je3.output_column = "first_sku";
        co.actions.push_back(je3);

        ColumnAction dt;
        dt.op = ColumnActionKind::DateTrunc;
        dt.column = "created_at";
        dt.date_trunc_unit = "month";
        dt.output_column = "created_month";
        co.actions.push_back(dt);

        ColumnAction nib;
        nib.op = ColumnActionKind::NullIfBlank;
        nib.column = "note";
        co.actions.push_back(nib);

        ColumnAction ffc;
        ffc.op = ColumnActionKind::FillFromColumn;
        ffc.column = "phone";
        ffc.fallback_column = "backup_phone";
        ffc.output_column = "contact_phone";
        co.actions.push_back(ffc);

        ColumnAction cn;
        cn.op = ColumnActionKind::Cast;
        cn.column = "raw_amt";
        cn.target_type = "DOUBLE";
        cn.safe_try_cast = true;
        cn.clean_numeric = true;
        co.actions.push_back(cn);

        p.steps.push_back(PipelineStep{"c1", StepKind::ColumnOps, "清洗与提取", true, co});
        auto compiled = compiler->compile(p);
        AURRY_EXPECT_TRUE(compiled.has_value());
        AURRY_EXPECT_TRUE(contains(compiled->sql, "json_extract_string(\"payload\", '$.user.city') AS \"user_city\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "json_extract(\"payload\", '$.score') AS \"score_json\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "\"meta_struct\".\"items\"[1].\"sku\" AS \"first_sku\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "DATE_TRUNC('month', \"created_at\") AS \"created_month\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "CASE WHEN TRIM(CAST(\"note\" AS VARCHAR)) = '' THEN NULL ELSE \"note\" END AS \"note\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "COALESCE(\"phone\", \"backup_phone\") AS \"contact_phone\""));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "'^\\(([^()]+)\\)$', '-\\1'"));
        AURRY_EXPECT_TRUE(contains(compiled->sql, "€£%¥￥$,，"));

        // Validation: invalid date_trunc_unit, empty json_path, unsafe nested path, empty fallback_column
        auto expect_invalid_action = [&](const ColumnAction& bad_act) {
            PipelineDef bp;
            bp.source_relation = "raw_events";
            ColumnOpsSpec bco;
            bco.actions.push_back(bad_act);
            bp.steps.push_back(PipelineStep{"b", StepKind::ColumnOps, "err", true, bco});
            auto r = compiler->compile(bp);
            AURRY_EXPECT_FALSE(r.has_value());
            AURRY_EXPECT_TRUE(r.error().code == ErrorCode::InvalidArgument);
        };
        ColumnAction bad_dt = dt;
        bad_dt.date_trunc_unit = "month'; DROP TABLE x;--";
        expect_invalid_action(bad_dt);

        ColumnAction bad_jp = je1;
        bad_jp.json_path = "";
        expect_invalid_action(bad_jp);

        ColumnAction bad_nested = je3;
        bad_nested.json_path = "items[1]; DROP TABLE x";
        expect_invalid_action(bad_nested);

        ColumnAction bad_ffc = ffc;
        bad_ffc.fallback_column = "";
        expect_invalid_action(bad_ffc);
    }

    // 5. PipelineCodec full JSON round-trip + legacy v1 JSON backward compatibility
    {
        PipelineDef full;
        full.version = 1;
        full.source_relation = "t_src";

        ColumnOpsSpec co;
        ColumnAction a1;
        a1.op = ColumnActionKind::JsonExtract;
        a1.column = "j";
        a1.json_path = "$.a.b";
        a1.json_extract_as_string = false;
        a1.output_column = "ab";
        ColumnAction a2;
        a2.op = ColumnActionKind::DateTrunc;
        a2.column = "ts";
        a2.date_trunc_unit = "quarter";
        a2.output_column = "qtr";
        ColumnAction a3;
        a3.op = ColumnActionKind::NullIfBlank;
        a3.column = "txt";
        ColumnAction a4;
        a4.op = ColumnActionKind::FillFromColumn;
        a4.column = "c1";
        a4.fallback_column = "c2";
        co.actions = {a1, a2, a3, a4};
        full.steps.push_back(PipelineStep{"s1", StepKind::ColumnOps, "colops", true, co});

        ComputeWindowSpec cw;
        ComputeItem w1;
        w1.output_column = "r7";
        w1.mode = ComputeMode::Window;
        w1.window_func = WindowFunc::Sum;
        w1.target_column = "v";
        w1.order_by = {SortSpec{"dt", true, false}};
        w1.frame = WindowFrameMode::RangeInterval;
        w1.range_preceding_value = 14;
        w1.range_following_value = 1;
        w1.range_unit = "DAY";
        ComputeItem w2;
        w2.output_column = "cp";
        w2.mode = ComputeMode::Window;
        w2.window_func = WindowFunc::CumulativePct;
        w2.target_column = "v";
        w2.order_by = {SortSpec{"dt", true, false}};
        ComputeItem w3;
        w3.output_column = "pc";
        w3.mode = ComputeMode::Window;
        w3.window_func = WindowFunc::PctChange;
        w3.target_column = "v";
        w3.order_by = {SortSpec{"dt", true, false}};
        w3.offset = 2;
        cw.items = {w1, w2, w3};
        full.steps.push_back(PipelineStep{"s2", StepKind::ComputeWindow, "win", true, cw});

        AggregatePivotSpec ap;
        ap.mode = AggregateMode::Pivot;
        ap.pivot.row_keys = {"grp"};
        ap.pivot.pivot_column = "cat";
        AggSpec pa;
        pa.func = AggFunc::ArgMax;
        pa.column = "v";
        pa.order_column = "dt";
        pa.alias = "latest_v";
        pa.filter = FilterNode::make_condition("v", FilterOp::Gt, "0", "number");
        ap.pivot.aggregations = {pa};
        full.steps.push_back(PipelineStep{"s3", StepKind::AggregatePivot, "piv", true, ap});

        SortSliceSpec ss;
        ss.partition_by = {"grp"};
        ss.sort_keys = {SortSpec{"latest_v", false, true}};
        ss.slice_mode = SliceMode::TopN;
        ss.rank_column = "latest_v";
        ss.limit = 5;
        full.steps.push_back(PipelineStep{"s4", StepKind::SortSlice, "top5", true, ss});

        auto sql_before = compiler->compile(full);
        AURRY_EXPECT_TRUE(sql_before.has_value());

        Json serialized = compiler->pipeline_to_json(full);
        auto restored = compiler->pipeline_from_json(serialized);
        AURRY_EXPECT_TRUE(restored.has_value());
        auto sql_after = compiler->compile(*restored);
        AURRY_EXPECT_TRUE(sql_after.has_value());
        AURRY_EXPECT_EQ(sql_before->sql, sql_after->sql);

        // Legacy v1 JSON without any new keys
        const std::string legacy_v1 = R"JSON({
            "version": 1,
            "source_relation": "legacy_tbl",
            "steps": [
                {
                    "id": "st1",
                    "kind": "column_ops",
                    "label": "cast",
                    "enabled": true,
                    "spec": {
                        "selected_columns": [],
                        "hidden_columns": [],
                        "actions": [{"op": "trim", "column": "name", "trim_mode": "both"}]
                    }
                },
                {
                    "id": "st2",
                    "kind": "aggregate_pivot",
                    "label": "piv",
                    "enabled": true,
                    "spec": {
                        "mode": "pivot",
                        "group_by": [],
                        "aggregations": [],
                        "pivot": {
                            "row_keys": ["region"],
                            "pivot_column": "qtr",
                            "value_column": "amt",
                            "agg_func": "sum",
                            "in_values": ["Q1", "Q2"]
                        }
                    }
                },
                {
                    "id": "st3",
                    "kind": "sort_slice",
                    "label": "top",
                    "enabled": true,
                    "spec": {
                        "sort_keys": [{"column": "region", "ascending": true, "nulls_first": false}],
                        "slice_mode": "limit_offset",
                        "limit": 10,
                        "offset": 0
                    }
                }
            ]
        })JSON";
        auto legacy_json = Json::parse(legacy_v1);
        AURRY_EXPECT_TRUE(legacy_json.has_value());
        auto legacy_pipe = compiler->pipeline_from_json(*legacy_json);
        AURRY_EXPECT_TRUE(legacy_pipe.has_value());
        auto legacy_sql = compiler->compile(*legacy_pipe);
        AURRY_EXPECT_TRUE(legacy_sql.has_value());
        AURRY_EXPECT_TRUE(contains(legacy_sql->sql, "USING SUM(\"amt\")"));
        AURRY_EXPECT_TRUE(contains(legacy_sql->sql, "LIMIT 10"));
        AURRY_EXPECT_FALSE(contains(legacy_sql->sql, "QUALIFY"));
    }
}

} // namespace

int main() {
    test_empty_time_travel_and_quoting();
    test_primitive_column_ops();
    test_primitive_filter_all_20_ops();
    test_primitive_compute_window_all_15();
    test_primitive_aggregate_pivot();
    test_primitive_join_set_op();
    test_primitive_dedupe_sample();
    test_primitive_sort_slice_and_raw_sql();
    test_drill_compiler();
    test_diff_compiler();
    test_pipeline_codec_roundtrip_and_validation();
    test_sql_formatter_and_lexer();
    test_v4_sliding_window_smart_cast_non_equi_and_roundtrip();
    test_v5_duckdb_superpowers();
    test_diff_compiler_unified_predicates_occurrence_and_tolerance();
    test_v6_duckdb_analytics_extensions_and_codec();
    return aurry_test_summary("test_pipeline");
}
