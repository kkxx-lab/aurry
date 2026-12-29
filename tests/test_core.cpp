#include "core/json.hpp"
#include "core/result.hpp"
#include "core/sql_utils.hpp"
#include "tests/test_harness.hpp"

using namespace aurry;

namespace {

Result<int> helper_ok() { return 42; }
Result<int> helper_err() { return Error::make(ErrorCode::InvalidArgument, "参数无效"); }

Result<int> helper_try_chain(bool fail) {
    AURRY_TRY(v, fail ? helper_err() : helper_ok());
    return v + 1;
}

void test_result() {
    auto r1 = helper_try_chain(false);
    AURRY_EXPECT_TRUE(r1.has_value());
    AURRY_EXPECT_EQ(r1.value(), 43);

    auto r2 = helper_try_chain(true);
    AURRY_EXPECT_FALSE(r2.has_value());
    AURRY_EXPECT_EQ(static_cast<uint32_t>(r2.error().code),
                    static_cast<uint32_t>(ErrorCode::InvalidArgument));

    auto rv = Result<void>::ok();
    AURRY_EXPECT_TRUE(rv.has_value());
}

void test_json_roundtrip() {
    Json obj = Json::object();
    obj.set("name", "测试工作表");
    obj.set("count", static_cast<int64_t>(123456789012345LL));
    obj.set("ratio", 0.95);
    obj.set("enabled", true);
    obj.set("empty", nullptr);
    Json arr = Json::array();
    arr.push_back("华东");
    arr.push_back("a\"b\\c\n行");
    obj.set("tags", std::move(arr));

    std::string dumped = obj.dump(2);
    auto parsed = Json::parse(dumped);
    AURRY_EXPECT_TRUE(parsed.has_value());
    AURRY_EXPECT_EQ(parsed->at_or_null("name").as_string(), std::string("测试工作表"));
    AURRY_EXPECT_EQ(parsed->at_or_null("count").as_int(), 123456789012345LL);
    AURRY_EXPECT_TRUE(parsed->at_or_null("enabled").as_bool());
    AURRY_EXPECT_TRUE(parsed->at_or_null("empty").is_null());
    AURRY_EXPECT_EQ(parsed->at_or_null("tags").as_array().size(), size_t{2});
    AURRY_EXPECT_EQ(parsed->at_or_null("tags").as_array()[1].as_string(),
                    std::string("a\"b\\c\n行"));

    // Unicode 转义与代理对解析
    auto u = Json::parse(R"("\u4e2d\u6587\uD83D\uDE00")");
    AURRY_EXPECT_TRUE(u.has_value());
    AURRY_EXPECT_EQ(u->as_string(), std::string("中文😀"));

    // 非法 JSON 报错
    auto bad = Json::parse("{bad}");
    AURRY_EXPECT_FALSE(bad.has_value());
}

void test_sql_utils() {
    AURRY_EXPECT_EQ(quote_ident("col\"name"), std::string("\"col\"\"name\""));
    AURRY_EXPECT_EQ(quote_literal("O'Brien"), std::string("'O''Brien'"));
    AURRY_EXPECT_TRUE(is_valid_number_literal("-12345.67"));
    AURRY_EXPECT_FALSE(is_valid_number_literal("12; DROP TABLE t"));

    // 千分位精确格式化（不损失大数精度与小数尾零）
    AURRY_EXPECT_EQ(format_number_grouped("12345678901234567890.50", true),
                    std::string("12,345,678,901,234,567,890.50"));
    AURRY_EXPECT_EQ(format_number_grouped("-9876543.10", true), std::string("-9,876,543.10"));
    AURRY_EXPECT_EQ(format_number_grouped("12345", false), std::string("12345"));

    // 长编码与前导零保护检测
    AURRY_EXPECT_TRUE(is_long_id_candidate("001234"));
    AURRY_EXPECT_TRUE(is_long_id_candidate("123456789012345678"));
    AURRY_EXPECT_FALSE(is_long_id_candidate("0"));
    AURRY_EXPECT_FALSE(is_long_id_candidate("12345678"));

    // 表名清洗（保留中文、隔离 _aurry_）
    AURRY_EXPECT_EQ(sanitize_table_name("2025年销售明细.xlsx"), std::string("t_2025年销售明细_xlsx"));
    AURRY_EXPECT_EQ(sanitize_table_name("_aurry_meta"), std::string("u_aurry_meta"));
}

} // namespace

int main() {
    test_result();
    test_json_roundtrip();
    test_sql_utils();
    return aurry_test_summary("test_core");
}
