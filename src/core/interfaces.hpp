#pragma once

#include "core/ingest_types.hpp"
#include "core/json.hpp"
#include "core/pipeline_types.hpp"
#include "core/result.hpp"
#include "core/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

// ============================================================================
// 流式行写入器（由 engine 实现，供 ingest 原生 XLSX 读取器高速写入 DuckDB）
// ============================================================================

class IRowAppender {
public:
    virtual ~IRowAppender() = default;

    virtual Result<void> begin_row() = 0;
    virtual Result<void> append_null() = 0;
    virtual Result<void> append_varchar(std::string_view val) = 0;
    virtual Result<void> append_blob(std::string_view val) = 0;
    virtual Result<void> append_int64(int64_t val) = 0;
    virtual Result<void> append_double(double val) = 0;
    virtual Result<void> append_bool(bool val) = 0;
    virtual Result<void> append_date_days(int32_t days_since_epoch) = 0;
    virtual Result<void> append_timestamp_us(int64_t micros_since_epoch) = 0;
    virtual Result<void> end_row() = 0;
    virtual Result<int64_t> finish() = 0; // 提交并返回总写入行数
};

// RAII 前缀物化缓存读锁句柄：持有期间引用计数 > 0，防止并发驱逐/epoch 刷新/clear_prefix_memos 过早 DROP 表
class PrefixMemoPin {
public:
    PrefixMemoPin() = default;
    PrefixMemoPin(std::string qualified_ref, std::function<void()> on_release)
        : qualified_ref_(std::move(qualified_ref)), on_release_(std::move(on_release)) {}
    ~PrefixMemoPin() { reset(); }

    PrefixMemoPin(const PrefixMemoPin&) = delete;
    PrefixMemoPin& operator=(const PrefixMemoPin&) = delete;

    PrefixMemoPin(PrefixMemoPin&& other) noexcept
        : qualified_ref_(std::move(other.qualified_ref_)),
          on_release_(std::move(other.on_release_)) {
        other.qualified_ref_.clear();
        other.on_release_ = nullptr;
    }

    PrefixMemoPin& operator=(PrefixMemoPin&& other) noexcept {
        if (this != &other) {
            reset();
            qualified_ref_ = std::move(other.qualified_ref_);
            on_release_ = std::move(other.on_release_);
            other.qualified_ref_.clear();
            other.on_release_ = nullptr;
        }
        return *this;
    }

    [[nodiscard]] bool valid() const noexcept { return !qualified_ref_.empty(); }
    [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
    [[nodiscard]] const std::string& relation() const noexcept { return qualified_ref_; }
    [[nodiscard]] const std::string& qualified_ref() const noexcept { return qualified_ref_; }

    void reset() noexcept {
        if (on_release_) {
            auto rel = std::move(on_release_);
            on_release_ = nullptr;
            qualified_ref_.clear();
            try {
                rel();
            } catch (...) {
            }
        } else {
            qualified_ref_.clear();
        }
    }

private:
    std::string qualified_ref_;
    std::function<void()> on_release_;
};

// ============================================================================
// DuckDB 2.0 引擎抽象接口（由 aurry_engine 实现）
// ============================================================================

class IQueryEngine {
public:
    virtual ~IQueryEngine() = default;

    // 工作区生命周期
    virtual Result<void> open_scratch() = 0;
    virtual Result<void> open_file(std::string_view aurrydb_path) = 0;
    virtual Result<void> save_as(std::string_view aurrydb_path) = 0;
    virtual Result<void> checkpoint() = 0;
    [[nodiscard]] virtual WorkspaceInfo workspace_info() const = 0;

    // 同步查询与分页
    virtual Result<QueryResultTable> execute_sync(std::string_view sql, int64_t max_rows = 50000) = 0;
    virtual Result<void> execute_ddl(std::string_view sql) = 0;
    virtual Result<QueryPage> fetch_page_sync(std::string_view sql, int64_t offset, int64_t limit,
                                              bool compute_total = false) = 0;

    // 异步查询与分页（回调在工作线程执行，支持真实 duckdb Interrupt 取消）
    virtual QueryHandle submit_query(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t max_rows,
        std::function<void(Result<QueryResultTable>)> on_done) = 0;

    virtual QueryHandle submit_page(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        int64_t offset,
        int64_t limit,
        bool compute_total,
        std::function<void(Result<QueryPage>)> on_done) = 0;

    virtual void cancel_group(std::string_view group_key) = 0;

    // 按层级通道前缀取消全部排队与运行中任务（例如 "sheet_42:" 原子中断 :init/:p0/:p1/:profile 等）
    virtual void cancel_prefix(std::string_view prefix) {
        cancel_group(prefix);
    }

    // 工作区写变更世代号（每次 DDL / Appender / 打开工作区 / 非只读 SQL 后递增，供缓存 O(1) 失效）
    [[nodiscard]] virtual uint64_t mutation_epoch() const noexcept {
        return 0;
    }

    // 元数据与模式内省
    virtual Result<std::vector<ColumnSchema>> describe_sql(std::string_view sql) = 0;
    virtual Result<std::vector<RelationInfo>> list_relations() = 0;
    virtual Result<int64_t> count_rows(std::string_view sql) = 0;

    // 单查询全库目录与列结构快照（duckdb_columns() 一次返回，取代 N+1 describe_sql）
    virtual Result<CatalogSnapshot> fetch_catalog_snapshot() {
        CatalogSnapshot snap;
        snap.mutation_epoch = mutation_epoch();
        auto rels = list_relations();
        if (!rels.has_value()) {
            return rels.error();
        }
        snap.relations = std::move(rels.value());
        return snap;
    }

    // 列画像、关联预检与执行计划分析
    virtual Result<std::vector<ColumnBriefProfile>> profile_columns_brief(
        std::string_view sql,
        int32_t max_columns = 64,
        std::optional<int64_t> known_total_rows = std::nullopt) = 0;
    virtual Result<std::vector<ColumnBriefProfile>> profile_columns_brief_subset(
        std::string_view sql,
        const std::vector<int32_t>& column_indices,
        int32_t max_columns = 64,
        std::optional<int64_t> known_total_rows = std::nullopt) {
        (void)column_indices;
        return profile_columns_brief(sql, max_columns, known_total_rows);
    }
    virtual Result<ColumnFullProfile> profile_column_full(
        std::string_view sql,
        std::string_view column_name,
        int32_t top_n = 20,
        std::optional<int64_t> known_total_rows = std::nullopt) = 0;
    virtual Result<JoinPreflightReport> analyze_join(
        std::string_view left_sql, std::string_view right_relation,
        const std::vector<JoinKeyPair>& keys,
        JoinType join_type = JoinType::Left) = 0;
    virtual Result<ExplainNode> explain_analyze(std::string_view sql) = 0;

    // v5 异步非阻塞反应式提交接口（全部走 4 泳道持久连接 + ConnectionCancelGuard，绝不阻塞 GUI 线程）
    virtual QueryHandle submit_count_rows(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        std::function<void(Result<int64_t>)> on_done) {
        (void)lane;
        (void)group_key;
        auto res = count_rows(sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_describe_sql(
        QueryLane lane,
        std::string group_key,
        std::string sql,
        std::function<void(Result<std::vector<ColumnSchema>>)> on_done) {
        (void)lane;
        (void)group_key;
        auto res = describe_sql(sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_catalog_snapshot(
        std::string group_key,
        std::function<void(Result<CatalogSnapshot>)> on_done) {
        (void)group_key;
        auto res = fetch_catalog_snapshot();
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    // 2 阶段渐进式迷你列画像流：
    //   Stage 1: 单次聚合扫描全列基础统计 + 全局 min_num/max_num（立即回调 on_batch）
    //   Stage 2: 按 priority_columns 视口优先顺序分批（每批 8 列）流式回调直方图/Top-6
    virtual QueryHandle submit_profile_columns_brief_stream(
        std::string group_key,
        std::string sql,
        std::vector<int32_t> priority_columns,
        int32_t max_columns,
        std::function<void(std::vector<ColumnBriefProfile>, bool is_final)> on_batch,
        std::function<void(Error)> on_error = nullptr,
        std::optional<int64_t> known_total_rows = std::nullopt) {
        (void)group_key;
        (void)priority_columns;
        auto res = profile_columns_brief(sql, max_columns, known_total_rows);
        if (res.has_value()) {
            if (on_batch) on_batch(std::move(res.value()), true);
        } else if (on_error) {
            on_error(res.error());
        }
        return QueryHandle{};
    }

    virtual QueryHandle submit_profile_column_full(
        std::string group_key,
        std::string sql,
        std::string column_name,
        int32_t top_n,
        std::function<void(Result<ColumnFullProfile>)> on_done,
        std::optional<int64_t> known_total_rows = std::nullopt) {
        (void)group_key;
        auto res = profile_column_full(sql, column_name, top_n, known_total_rows);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_analyze_join(
        std::string group_key,
        std::string left_sql,
        std::string right_relation,
        std::vector<JoinKeyPair> keys,
        std::function<void(Result<JoinPreflightReport>)> on_done,
        JoinType join_type = JoinType::Left) {
        (void)group_key;
        auto res = analyze_join(left_sql, right_relation, keys, join_type);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_explain_analyze(
        std::string group_key,
        std::string sql,
        std::function<void(Result<ExplainNode>)> on_done) {
        (void)group_key;
        auto res = explain_analyze(sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_ddl(
        std::string group_key,
        std::string sql,
        std::function<void(Result<void>)> on_done) {
        (void)group_key;
        auto res = execute_ddl(sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    // DuckDB 实时内存与溢写遥测（duckdb_memory()）
    virtual Result<EngineMemoryStats> engine_memory_stats() {
        return EngineMemoryStats{};
    }

    // 共享内存目录 __aurry_memo 流水线前缀列式物化缓存（跨 6 持久连接可见，不落盘 .aurrydb）
    [[nodiscard]] virtual std::optional<std::string> lookup_prefix_memo(
        std::string_view prefix_sql) const {
        (void)prefix_sql;
        return std::nullopt;
    }

    [[nodiscard]] virtual std::optional<PrefixMemoPin> pin_prefix_memo(
        std::string_view prefix_sql) {
        auto found = lookup_prefix_memo(prefix_sql);
        if (!found.has_value()) {
            return std::nullopt;
        }
        return PrefixMemoPin(std::move(*found), nullptr);
    }

    virtual Result<std::string> ensure_prefix_memo_sync(std::string_view prefix_sql) {
        (void)prefix_sql;
        return Error::make(ErrorCode::InternalError, "当前引擎未启用前缀物化缓存");
    }

    virtual Result<PrefixMemoPin> ensure_prefix_memo_pinned_sync(std::string_view prefix_sql) {
        auto res = ensure_prefix_memo_sync(prefix_sql);
        if (!res.has_value()) {
            return res.error();
        }
        return PrefixMemoPin(std::move(res.value()), nullptr);
    }

    virtual QueryHandle submit_ensure_prefix_memo(
        std::string group_key,
        std::string prefix_sql,
        std::function<void(Result<std::string>)> on_done) {
        (void)group_key;
        auto res = ensure_prefix_memo_sync(prefix_sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual QueryHandle submit_ensure_prefix_memo_pinned(
        std::string group_key,
        std::string prefix_sql,
        std::function<void(Result<PrefixMemoPin>)> on_done) {
        (void)group_key;
        auto res = ensure_prefix_memo_pinned_sync(prefix_sql);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual void clear_prefix_memos() {}

    // DuckDB 原生 autocomplete 扩展补全与完整词法表（duckdb_keywords() + duckdb_functions()）
    virtual Result<std::vector<SqlCompletionItem>> sql_auto_complete(
        std::string_view sql_prefix, int32_t limit = 40) {
        (void)sql_prefix;
        (void)limit;
        return std::vector<SqlCompletionItem>{};
    }

    virtual QueryHandle submit_sql_autocomplete(
        std::string group_key,
        std::string sql_prefix,
        std::function<void(Result<std::vector<SqlCompletionItem>>)> on_done,
        int32_t limit = 40) {
        (void)group_key;
        auto res = sql_auto_complete(sql_prefix, limit);
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    virtual Result<SqlVocabulary> fetch_sql_vocabulary() {
        return SqlVocabulary{};
    }

    virtual QueryHandle submit_sql_vocabulary(
        std::string group_key,
        std::function<void(Result<SqlVocabulary>)> on_done) {
        (void)group_key;
        auto res = fetch_sql_vocabulary();
        if (on_done) on_done(std::move(res));
        return QueryHandle{};
    }

    // 单次流式游标扫描（O(N) 内存，供 XLSX 导出等大结果集逐块消费，消除 OFFSET O(N^2) 重扫）
    // 返回总流式行数；on_schema/on_chunk 返回错误时立即中止扫描并透传该错误
    virtual Result<int64_t> stream_query(
        std::string_view sql,
        const std::function<Result<void>(const std::vector<ColumnSchema>&)>& on_schema,
        const std::function<Result<void>(const std::vector<std::vector<CellValue>>&)>& on_chunk) {
        auto res = execute_sync(sql, 100000000);
        if (!res.has_value()) {
            return res.error();
        }
        if (on_schema) {
            AURRY_TRY_VOID(on_schema(res->columns));
        }
        if (on_chunk && !res->rows.empty()) {
            AURRY_TRY_VOID(on_chunk(res->rows));
        }
        return static_cast<int64_t>(res->rows.size());
    }

    // 高速流式表写入（用于纯 C++26 XLSX 导入等）
    virtual Result<std::unique_ptr<IRowAppender>> create_appender(
        std::string_view table_name,
        const std::vector<ColumnSchema>& columns,
        bool replace_if_exists = true) = 0;

    // .aurrydb 内部 _aurry_* 元数据状态读写
    virtual Result<WorkspaceState> load_workspace_state() = 0;
    virtual Result<void> save_workspace_state(const WorkspaceState& state) = 0;

    // 查询会话临时溢出目录（供 ingest 存放转码临时文件等）
    [[nodiscard]] virtual std::string temp_directory() const = 0;
};

// ============================================================================
// 非破坏性流水线与 SQL 编译器接口（由 aurry_pipeline 实现）
// ============================================================================

class IPipelineCompiler {
public:
    virtual ~IPipelineCompiler() = default;

    // 编译整个或截止至 up_to_step 的流水线（up_to_step < 0 表示仅源表；>= steps.size() 表示全部）
    virtual Result<CompiledPipeline> compile(const PipelineDef& pipeline,
                                             int32_t up_to_step = 0x7FFFFFFF) const = 0;

    // 基于共享前置物化表（如 "__aurry_memo"."m_..."）增量编译后续步骤（memo_step_index + 1 .. up_to_step）
    virtual Result<CompiledPipeline> compile_from_memo(
        const PipelineDef& pipeline,
        int32_t memo_step_index,
        std::string_view memo_relation,
        int32_t up_to_step = 0x7FFFFFFF) const {
        (void)memo_step_index;
        (void)memo_relation;
        return compile(pipeline, up_to_step);
    }

    // 聚合穿透明细 SQL 编译
    virtual Result<std::string> compile_drill_through(const PipelineDef& pipeline,
                                                      const DrillThroughRequest& req) const = 0;

    // 直接基于聚合前置步骤物化表编译聚合穿透明细 SQL
    virtual Result<std::string> compile_drill_through_from_memo(
        const PipelineDef& pipeline,
        const DrillThroughRequest& req,
        std::string_view pre_agg_memo_relation) const {
        (void)pre_agg_memo_relation;
        return compile_drill_through(pipeline, req);
    }

    // 维度层级下钻 / 上卷 SQL 编译
    virtual Result<std::string> compile_hierarchy_drill(const PipelineDef& pipeline,
                                                        int32_t agg_step_index,
                                                        const DimensionHierarchy& hierarchy,
                                                        const DrillState& state) const = 0;

    // 通用表对比明细 SQL 与状态汇总 SQL
    virtual Result<std::string> compile_table_diff(const TableDiffSpec& spec) const = 0;
    virtual Result<std::string> compile_table_diff_summary(const TableDiffSpec& spec) const = 0;

    // SQL 工具（格式化、多语句切分、$var 参数替换）
    [[nodiscard]] virtual std::string format_sql(std::string_view sql) const = 0;
    [[nodiscard]] virtual std::vector<SqlStatementSpan> split_statements(std::string_view sql) const = 0;
    virtual Result<std::string> substitute_params(std::string_view sql,
                                                  const std::vector<SqlParamDef>& params) const = 0;

    // 确定性 JSON 序列化 / 反序列化
    [[nodiscard]] virtual Json pipeline_to_json(const PipelineDef& pipeline) const = 0;
    virtual Result<PipelineDef> pipeline_from_json(const Json& json) const = 0;

    [[nodiscard]] virtual Json hierarchy_to_json(const DimensionHierarchy& h) const = 0;
    virtual Result<DimensionHierarchy> hierarchy_from_json(const Json& json) const = 0;

    [[nodiscard]] virtual Json drill_state_to_json(const DrillState& s) const = 0;
    virtual Result<DrillState> drill_state_from_json(const Json& json) const = 0;

    [[nodiscard]] virtual Json diff_spec_to_json(const TableDiffSpec& spec) const = 0;
    virtual Result<TableDiffSpec> diff_spec_from_json(const Json& json) const = 0;
};

// ============================================================================
// 离线数据导入导出服务接口（由 aurry_ingest 实现）
// ============================================================================

class IIngestService {
public:
    virtual ~IIngestService() = default;

    virtual Result<ImportPreview> preview_file(std::string_view path,
                                               const CsvImportOptions& csv_hint = {},
                                               const XlsxImportOptions& xlsx_hint = {},
                                               int32_t max_sample_rows = 100) = 0;

    virtual Result<ImportPreview> preview_text(std::string_view text,
                                               const CsvImportOptions& hint = {},
                                               int32_t max_sample_rows = 100) {
        (void)text;
        (void)hint;
        (void)max_sample_rows;
        return Error::make(ErrorCode::InvalidArgument, "未实现文本预览接口");
    }

    virtual Result<FolderPreview> preview_folder(std::string_view dir_path,
                                                 const FolderImportOptions& opts = {}) = 0;

    virtual Result<ImportResult> import_data(const ImportRequest& req,
                                             ProgressCallback on_progress = nullptr) = 0;

    virtual Result<ExportResult> export_data(const ExportRequest& req,
                                             ProgressCallback on_progress = nullptr) = 0;

    virtual Result<void> export_sql_script(std::string_view output_path,
                                           std::string_view title,
                                           std::string_view sql) = 0;
};

} // namespace aurry
