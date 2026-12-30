#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "engine/duckdb_headers.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace aurry::engine_internal {

// RAII 取消绑定守卫：在工作线程执行查询前于锁下绑定 duckdb::Connection::Interrupt()，
// 支持嵌套可重入：进入时保存旧回调，退出时仅在已武装（armed_）时恢复，彻底杜绝 UAF 与竞态。
class ConnectionCancelGuard {
public:
    ConnectionCancelGuard(std::shared_ptr<CancelSlot> slot, duckdb::Connection* conn);
    ~ConnectionCancelGuard();

    ConnectionCancelGuard(const ConnectionCancelGuard&) = delete;
    ConnectionCancelGuard& operator=(const ConnectionCancelGuard&) = delete;

    [[nodiscard]] bool armed() const noexcept { return armed_; }

private:
    std::shared_ptr<CancelSlot> slot_;
    std::function<void()> prev_interrupt_fn_;
    std::function<QueryProgressSnapshot()> prev_progress_fn_;
    bool armed_ = false;
};

// 单元测试辅助：在指定 CancelSlot 上构造局部 ConnectionCancelGuard 并回调测试断言
void run_with_cancel_guard_for_test(
    const std::shared_ptr<CancelSlot>& slot,
    const std::function<void(bool armed)>& body);

// 在指定连接上执行通用查询（支持 CancelSlot 真实 DuckDB 中断与 max_rows 流式截断）
[[nodiscard]] Result<QueryResultTable> execute_query_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int64_t max_rows,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

// 在指定连接上执行分页查询（可选精确 COUNT(*)）
[[nodiscard]] Result<QueryPage> fetch_page_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    int64_t offset,
    int64_t limit,
    bool compute_total,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

// 在指定连接上单遍流式扫描结果集（O(1) 块级内存，供 XLSX 导出等消除 O(N^2) OFFSET 重扫）
[[nodiscard]] Result<int64_t> stream_query_on_connection(
    duckdb::Connection& conn,
    std::string_view sql,
    const std::function<Result<void>(const std::vector<ColumnSchema>&)>& on_schema,
    const std::function<Result<void>(const std::vector<std::vector<CellValue>>&)>& on_chunk,
    const std::shared_ptr<CancelSlot>& cancel_slot = nullptr);

// 4 泳道持久连接异步查询执行器：
//   - QueryLane::Interactive / Grid (2 线程，各自独立 Connection，同 group_key 自动取消旧任务)
//   - QueryLane::Profile            (2 线程，各自独立 Connection，同 group_key 可替换取消旧任务)
//   - QueryLane::Sql                (1 线程，独立 Connection，支持显式与前缀取消)
//   - QueryLane::CatalogIo          (1 线程，独立 Connection，DDL/工作区 I/O/导入预览串行安全)
class QueryExecutor {
public:
    explicit QueryExecutor(duckdb::DuckDB& db);
    ~QueryExecutor();

    QueryExecutor(const QueryExecutor&) = delete;
    QueryExecutor& operator=(const QueryExecutor&) = delete;

    QueryHandle submit_query(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t max_rows,
        std::function<void(Result<QueryResultTable>)> on_done);

    QueryHandle submit_page(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t offset,
        int64_t limit,
        bool compute_total,
        std::function<void(Result<QueryPage>)> on_done);

    // 通用连接任务提交：允许在指定持久泳道连接上执行任意受 CancelSlot 保护的引擎算子
    QueryHandle submit_custom(
        QueryLane lane,
        std::string group_key,
        bool replace_same_group,
        std::function<void(duckdb::Connection&, const std::shared_ptr<CancelSlot>&)> run,
        std::function<void()> on_cancelled = nullptr);

    // 按精确 group_key 取消排队与运行中任务
    void cancel_group(std::string_view group_key);

    // 按层级通道前缀取消所有排队与运行中任务（例如 "sheet_42:" 同时取消 :init/:p0/:p1/:profile）
    void cancel_prefix(std::string_view prefix);

    // 取消全部排队与运行中任务并干净回收所有工作线程
    void shutdown();

private:
    struct Task {
        std::string group_key;
        bool replace_same_group = false;
        std::shared_ptr<CancelSlot> slot;
        std::function<void(duckdb::Connection&, const std::shared_ptr<CancelSlot>&)> run;
        std::function<void()> on_cancelled;
    };

    struct LaneState {
        std::mutex mu;
        std::condition_variable cv;
        std::deque<Task> queue;
        bool stopping = false;
        std::vector<std::thread> workers;
        // 仅追踪尚未完成的任务槽（用于 group / prefix 取消与 shutdown）
        std::vector<std::shared_ptr<CancelSlot>> in_flight;
        std::unordered_map<std::string, std::vector<std::shared_ptr<CancelSlot>>> group_slots;
    };

    static size_t lane_index(QueryLane lane) noexcept;
    QueryHandle enqueue(QueryLane lane, Task task);
    void worker_loop(size_t idx);
    void unregister_slot(LaneState& lane, const std::string& group_key,
                         const std::shared_ptr<CancelSlot>& slot);

    duckdb::DuckDB& db_;
    std::array<LaneState, 4> lanes_;
    bool shut_down_ = false;
};

} // namespace aurry::engine_internal
