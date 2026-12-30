#pragma once

#include "core/ingest_types.hpp"
#include "core/json.hpp"
#include "core/pipeline_types.hpp"
#include "core/result.hpp"
#include "core/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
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
    virtual Result<void> append_int64(int64_t val) = 0;
    virtual Result<void> append_double(double val) = 0;
    virtual Result<void> append_bool(bool val) = 0;
    virtual Result<void> append_date_days(int32_t days_since_epoch) = 0;
    virtual Result<void> append_timestamp_us(int64_t micros_since_epoch) = 0;
    virtual Result<void> end_row() = 0;
    virtual Result<int64_t> finish() = 0; // 提交并返回总写入行数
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

    // 元数据与模式内省
    virtual Result<std::vector<ColumnSchema>> describe_sql(std::string_view sql) = 0;
    virtual Result<std::vector<RelationInfo>> list_relations() = 0;
    virtual Result<int64_t> count_rows(std::string_view sql) = 0;

    // 列画像、关联预检与执行计划分析
    virtual Result<std::vector<ColumnBriefProfile>> profile_columns_brief(
        std::string_view sql, int32_t max_columns = 64) = 0;
    virtual Result<ColumnFullProfile> profile_column_full(
        std::string_view sql, std::string_view column_name, int32_t top_n = 20) = 0;
    virtual Result<JoinPreflightReport> analyze_join(
        std::string_view left_sql, std::string_view right_relation,
        const std::vector<JoinKeyPair>& keys) = 0;
    virtual Result<ExplainNode> explain_analyze(std::string_view sql) = 0;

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

    // 聚合穿透明细 SQL 编译
    virtual Result<std::string> compile_drill_through(const PipelineDef& pipeline,
                                                      const DrillThroughRequest& req) const = 0;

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
