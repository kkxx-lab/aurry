#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace aurry::engine_internal {

// O(N) 关联键频次分组预检：计算左右匹配率、预计输出行数 SUM(l_cnt * r_cnt) 与扇出膨胀预警
// 全路径受 CancelSlot + ConnectionCancelGuard 中断保护
[[nodiscard]] Result<JoinPreflightReport> analyze_join_on_connection(
    duckdb::Connection& conn,
    std::string_view left_sql,
    std::string_view right_relation,
    const std::vector<JoinKeyPair>& keys,
    JoinType join_type = JoinType::Left,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

} // namespace aurry::engine_internal
