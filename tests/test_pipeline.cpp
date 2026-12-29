#include "pipeline/pipeline_factory.hpp"
#include "tests/test_harness.hpp"

int main() {
    auto compiler = aurry::create_pipeline_compiler();
    AURRY_EXPECT_TRUE(compiler != nullptr);
    aurry::PipelineDef p;
    p.source_relation = "orders";
    auto res = compiler->compile(p);
    AURRY_EXPECT_TRUE(res.has_value());
    return aurry_test_summary("test_pipeline");
}
