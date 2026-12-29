#include "engine/engine_factory.hpp"
#include "ingest/ingest_factory.hpp"
#include "tests/test_harness.hpp"

int main() {
    auto engine = aurry::create_duckdb_engine();
    auto ingest = aurry::create_ingest_service(engine.get());
    AURRY_EXPECT_TRUE(ingest != nullptr);
    return aurry_test_summary("test_ingest");
}
