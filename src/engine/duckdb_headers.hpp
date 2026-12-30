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
#include "duckdb/common/error_data.hpp"
#include "duckdb/common/operator/convert_to_string.hpp"
#include "duckdb/common/types/decimal.hpp"
#include "duckdb/common/types/hugeint.hpp"
#include "duckdb/common/types/uhugeint.hpp"
#include "duckdb/main/appender.hpp"
#include "duckdb/main/config.hpp"
#include "duckdb/main/query_result_stream.hpp"
#include "duckdb/parser/statement/explain_statement.hpp"

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace aurry::engine_internal {

inline void configure_session_connection(duckdb::Connection& conn) {
    // 仅设置 LOCAL 会话级选项：启用静默原子进度采集（供 QueryHandle::progress() 实时读取 0–100%，零 stdout/stderr 输出）
    // 注：preserve_insertion_order 在 DuckDB 2.0.1 中为 GLOBAL 选项，已于 DBConfig 统一锁定为 true，杜绝泳道间竞态
    (void)conn.Query("SET enable_progress_bar = true;");
    (void)conn.Query("SET enable_progress_bar_print = false;");
    (void)conn.Query("SET progress_bar_time = 0;");
}

} // namespace aurry::engine_internal
