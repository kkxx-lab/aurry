#include "engine/engine_factory.hpp"
#include "tests/test_harness.hpp"

int main() {
    auto engine = aurry::create_duckdb_engine();
    AURRY_EXPECT_TRUE(engine != nullptr);
    AURRY_EXPECT_TRUE(engine->open_scratch().has_value());
    return aurry_test_summary("test_engine");
}
