#pragma once

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wpedantic"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif

#include "duckdb.hpp"
#include "duckdb/main/appender.hpp"
#include "duckdb/main/config.hpp"
#include "duckdb/main/query_result_stream.hpp"

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace aurry::engine_internal {

inline void configure_session_connection(duckdb::Connection& conn) {
    // 禁用 CLI 进度条并保持插入顺序，确保分页确定性且零多余输出
    (void)conn.Query("SET enable_progress_bar = false;");
    (void)conn.Query("SET preserve_insertion_order = true;");
}

} // namespace aurry::engine_internal
