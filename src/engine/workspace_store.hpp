#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace aurry::engine_internal {

// 确保 6 张 _aurry_* 内部元数据表存在
[[nodiscard]] Result<void> ensure_internal_tables(duckdb::Connection& conn);

// 原子事务持久化整个 WorkspaceState 到 _aurry_* 表
[[nodiscard]] Result<void> save_workspace_state_on_connection(
    duckdb::Connection& conn, const WorkspaceState& state);

// 从 _aurry_* 表加载 WorkspaceState（不存在元数据表时返回默认空状态）
[[nodiscard]] Result<WorkspaceState> load_workspace_state_on_connection(
    duckdb::Connection& conn);

// 列举用户数据表与视图（自动排除 _aurry_% 内部表，并关联外部视图来源路径）
[[nodiscard]] Result<std::vector<RelationInfo>> list_relations_on_connection(
    duckdb::Connection& conn);

// 单查询拉取全库目录与表/视图列模式（duckdb_columns() 一次性拉取，取代 N+1 describe_sql）
[[nodiscard]] Result<CatalogSnapshot> fetch_catalog_snapshot_on_connection(
    duckdb::Connection& conn,
    uint64_t mutation_epoch,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

// 执行 EXPLAIN (ANALYZE, FORMAT JSON) 并递归解析 DuckDB 2.0 JSON 执行计划树（自动脱敏 <db>.main. 前缀，支持中断）
[[nodiscard]] Result<ExplainNode> explain_analyze_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

} // namespace aurry::engine_internal
