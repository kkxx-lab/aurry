# Aurry — Pure C++26 + Qt 6 + DuckDB 2.0 系统架构与接口契约规范

> **版本**: v1.0（Phase 1 锁定契约）  
> **定位**: 面向中国国家审计系统内部工作人员在完全离线/气隙环境下使用的**通用关系型数据分析桌面工具**。  
> **核心铁律**:
> 1. **零特定业务事项**: 严禁在代码、文案、注释、测试或示例中虚构或内置任何特定审计事项、业务规则、模板或检查清单；100% 通用关系型数据分析原语。
> 2. **零冗余 / 最大正交性**: “用最少的功能满足可能出现的尽可能多的需求。”无云端、无网络调用、无 Python、无 WebEngine、无仪表盘堆砌。
> 3. **100% 地道简体中文 UI**: 品牌名固定为 `Aurry`，单文件自包含项目格式为 `.aurrydb`。
> 4. **纯 C++26 + Qt 6 Widgets + DuckDB 2.0**: 零第三方网络依赖，所有读写、转码、压缩均使用原生 C++26 + DuckDB + 系统 `zlib`/`iconv`。

---

## 1. 目录结构与 Wave 2 严格互斥文件所有权

为了保证 Wave 2 多个并行开发智能体零冲突、可独立构建与单测，所有代码按严格无环依赖分层，**每个目录和文件仅归属唯一责任人**。

```text
aurry/
├── CMakeLists.txt                       # [architect] 顶层 CMake 与全部目标/测试定义
├── .gitignore                           # [env-setup] Git 忽略规则
├── docs/
│   ├── environment.md                   # [env-setup] 工具链/Qt6/DuckDB2.0 实测环境记录
│   └── architecture.md                  # [architect] 本架构与接口契约文档
├── src/
│   ├── core/                            # [architect] 共享契约层 (aurry_core: 纯 C++26 STL, 零 Qt/DuckDB 依赖)
│   │   ├── result.hpp                   #   ErrorCode, Error, Result<T>, AURRY_TRY
│   │   ├── json.hpp / json.cpp          #   RFC 8259 保序 JSON 解析与序列化
│   │   ├── sql_utils.hpp / sql_utils.cpp#   标识符/字面量转义、千分位精确格式化、长编码检测
│   │   ├── types.hpp                    #   LogicalCategory, ColumnSchema, CellValue, QueryPage, Profile, ExplainNode
│   │   ├── pipeline_types.hpp           #   8 大正交步骤、层级钻取、表对比、图表、工作区持久化结构
│   │   ├── ingest_types.hpp             #   编码、导入/导出配置、预览与结果结构
│   │   └── interfaces.hpp               #   IQueryEngine, IRowAppender, IPipelineCompiler, IIngestService
│   ├── engine/                          # [engine] DuckDB 2.0 引擎层 (aurry_engine)
│   │   ├── engine_factory.hpp           #   [architect 预建稳定头] create_duckdb_engine()
│   │   ├── duckdb_engine.hpp / .cpp     #   DuckDbEngine 实现 IQueryEngine + 连接池 + 溢出配置
│   │   ├── query_executor.hpp / .cpp    #   多泳道异步执行器 + CancelSlot 线程安全 duckdb Interrupt
│   │   ├── workspace_store.hpp / .cpp   #   .aurrydb 单文件 _aurry_* 元数据读写、暂存区另存、目录内省、EXPLAIN 解析
│   │   ├── column_profiler.hpp / .cpp   #   表头迷你分布(16分箱/Top-6) + 完整列画像统计 SQL
│   │   ├── join_analyzer.hpp / .cpp     #   实时关联匹配率与扇出膨胀(1:N/M:N)预检分析
│   │   └── type_formatter.hpp / .cpp    #   DuckDB Value -> CellValue 精确转换(无 double 科学计数法失真)
│   ├── pipeline/                        # [pipeline] 非破坏性流水线与 SQL 编译器层 (aurry_pipeline)
│   │   ├── pipeline_factory.hpp         #   [architect 预建稳定头] create_pipeline_compiler()
│   │   ├── pipeline_codec.hpp / .cpp    #   8 大步骤/层级/表对比/工作表状态的 JSON 序列化与校验
│   │   ├── sql_compiler.hpp / .cpp      #   确定性中文注释 CTE 编译器 (WITH step_1 AS ...) + 时间旅行
│   │   ├── drill_compiler.hpp / .cpp    #   聚合穿透明细(Drill-Through) + 维度层级下钻/上卷 SQL 编译
│   │   ├── diff_compiler.hpp / .cpp     #   通用表对比(新增/删除/变更/一致)与汇总 SQL 编译
│   │   └── sql_formatter.hpp / .cpp     #   纯 C++26 SQL 词法分析、多语句切分、格式化、$var 绑定、补全上下文
│   ├── ingest/                          # [ingest] 离线数据接入与导出层 (aurry_ingest)
│   │   ├── ingest_factory.hpp           #   [architect 预建稳定头] create_ingest_service()
│   │   ├── encoding_detector.hpp / .cpp #   UTF-8/BOM/UTF-16/GB18030/GBK 检测与 iconv 流式转码
│   │   ├── csv_sniffer.hpp / .cpp       #   分隔符/跳过行嗅探 + 长编码/前导零自动 VARCHAR 保护
│   │   ├── xlsx_reader.hpp / .cpp       #   纯 C++26 + zlib 离线 .xlsx(ZIP+OOXML) 多表预览与流式写入
│   │   ├── xlsx_writer.hpp / .cpp       #   纯 C++26 + zlib 离线 .xlsx 导出(保真长编码文本单元格)
│   │   ├── ingest_service.hpp / .cpp    #   外部零拷贝链接视图 + 托管流式入库 + 文件夹批量合并(_source_file)
│   │   └── export_service.hpp / .cpp    #   CSV(UTF-8-BOM/GBK)、XLSX、Parquet、JSON、可复现 .sql 导出
│   ├── ui/
│   │   ├── theme/                       # [ui-grid] 主题与视觉 Token (aurry_ui_grid)
│   │   │   └── theme_manager.hpp / .cpp #   Porcelain 浅色(默认) & Slate 深色主题、QSS 与字体度量
│   │   ├── grid/                        # [ui-grid] 高密度虚拟网格与列画像组件 (aurry_ui_grid)
│   │   │   ├── virtual_table_model.hpp / .cpp  # 滑动窗口分页缓存(支持 10M-100M+ 行)、精确数值/差异高亮
│   │   │   ├── profile_header_view.hpp / .cpp  # 自定义 QPainter 迷你分布表头 + 类型徽章 + 空值率条
│   │   │   ├── column_profile_drawer.hpp / .cpp# 完整列画像抽屉(空值/空白/零/负/分位数/Top-N 点击筛选)
│   │   │   ├── long_text_drawer.hpp / .cpp     # 长文本/JSON 侧边抽屉查看器
│   │   │   └── data_grid_view.hpp / .cpp       # 冻结列双视图、拖拽选区统计、右键快捷筛选、网格查找条
│   │   ├── charts/                      # [ui-grid] 原生 QPainter 探索性图表 (aurry_ui_grid)
│   │   │   └── exploratory_chart_widget.hpp / .cpp # 柱状/折线/散点/箱线图 + 点击反向下钻筛选
│   │   └── studio/                      # [ui-studio] 工作台外壳与交互视图 (aurry_ui_studio)
│   │       ├── main_window.hpp / .cpp          # 主窗口布局、左侧目录、顶部工具栏、状态栏、拖拽导入
│   │       ├── pipeline_panel.hpp / .cpp       # 步骤流水线轨道(启用/排序/时间旅行/分支/CTE 预览)
│   │       ├── step_editors.hpp / .cpp         # 8 大正交原语专属可视化编辑器(含关联匹配率实时预警)
│   │       ├── drill_bar.hpp / .cpp            # 维度层级面包屑下钻/上卷条 + 层级管理弹窗
│   │       ├── sql_workbench.hpp / .cpp        # 多标签 SQL 工作台(高亮/补全/格式化/中断/EXPLAIN树/$var)
│   │       ├── table_diff_view.hpp / .cpp      # 通用表对比视图(旧值 vs 新值对比与状态胶囊筛选)
│   │       ├── import_wizard.hpp / .cpp        # 多格式导入向导(CSV/XLSX/Parquet/JSON/SQLite/DuckDB/文件夹)
│   │       ├── export_dialog.hpp / .cpp        # 统一导出对话框
│   │       └── command_palette.hpp / .cpp      # 全局 Cmd/Ctrl+K 模糊命令面板
│   └── app/
│       └── main.cpp                     # [ui-studio] 程序入口、瞬时零摩擦临时工作区启动
└── tests/
    ├── test_core.cpp                    # [architect] aurry_core 基础单测
    ├── test_engine.cpp                  # [engine] DuckDB 引擎/取消/画像/关联预检/.aurrydb 单测
    ├── test_pipeline.cpp                # [pipeline] 8 步骤 CTE 编译/钻取/表对比/格式化单测
    ├── test_ingest.cpp                  # [ingest] GBK/长编码/XLSX 读写/文件夹合并/导出单测
    ├── test_ui_grid.cpp                 # [ui-grid] 虚拟模型/选区统计/表头/图表无头单测
    ├── test_ui_studio.cpp               # [ui-studio] 工作台/命令面板/向导无头单测
    └── integration/                     # [verifier] 端到端集成测试、千万行压测、合规静态审计
        ├── test_e2e_pipeline.cpp
        ├── test_e2e_ingest_roundtrip.cpp
        ├── test_e2e_ui_smoke.cpp
        └── verify_constraints.sh
```

### 1.1 Wave 2 文件所有权互斥表

| 智能体 | 专属拥有路径（可增删改） | 只读依赖 | 禁止触碰 |
|---|---|---|---|
| `engine` | `src/engine/*`, `tests/test_engine.cpp` | `src/core/*`, `docs/*` | 其他所有模块与 `CMakeLists.txt`（需加源文件时按固定列表或请示 coordinator） |
| `pipeline` | `src/pipeline/*`, `tests/test_pipeline.cpp` | `src/core/*`, `docs/*` | 其他所有模块 |
| `ingest` | `src/ingest/*`, `tests/test_ingest.cpp` | `src/core/*`, `src/engine/engine_factory.hpp`, `docs/*` | 其他所有模块 |
| `ui-grid` | `src/ui/theme/*`, `src/ui/grid/*`, `src/ui/charts/*`, `tests/test_ui_grid.cpp` | `src/core/*`, `docs/*` | `src/ui/studio/*`, `src/app/*` 及底层模块 |
| `ui-studio` | `src/ui/studio/*`, `src/app/main.cpp`, `tests/test_ui_studio.cpp` | `src/core/*`, `src/engine/engine_factory.hpp`, `src/pipeline/pipeline_factory.hpp`, `src/ingest/ingest_factory.hpp`, `src/ui/{theme,grid,charts}/*.hpp` | 底层实现及 `ui-grid` 源码 |
| `verifier` | `tests/integration/*` | 全部仓库代码（只读） | 任何 `src/` 生产代码（发现问题 @对应责任人修复） |

> **关键约定**：Phase 1 由 `@architect` 预先在 `CMakeLists.txt` 中登记好上述全部规划 `.cpp` 路径并放置可编译桩文件（stub），Wave 2 各成员直接在各自已登记的文件中填充完整实现，无需争抢 `CMakeLists.txt`！如确需新增内部辅助 `.hpp`（header-only），可直接放入各自目录；如需新增 `.cpp`，告知 `@coordinator` 或 `@architect` 统一登记。

### 1.2 库依赖 DAG（严格无环）

```text
aurry_core        (纯 C++26 STL)
   ▲
   ├── aurry_pipeline  (aurry_core)
   ├── aurry_engine    (aurry_core, DuckDB)
   ├── aurry_ingest    (aurry_core, aurry_engine, ZLIB::ZLIB, Iconv::Iconv, SQLite3::SQLite3)
   ├── aurry_ui_grid   (aurry_core, Qt6::Widgets, Qt6::Gui, Qt6::Core)
   └── aurry_ui_studio (aurry_core, aurry_engine, aurry_pipeline, aurry_ingest, aurry_ui_grid, Qt6::Widgets)
          ▲
       aurry (可执行目标: src/app/main.cpp -> aurry_ui_studio)
```

> 注意：`aurry_ui_grid` 仅通过 `src/core/interfaces.hpp` 中的抽象接口 `IQueryEngine*` 与引擎通信，不直接链接 DuckDB，确保单测可直接注入 Mock 引擎且编译极快。

---

## 2. C++26 模块契约与线程安全规范

所有公开符号位于命名空间 `aurry` 下（UI 组件位于 `aurry::ui`）。

### 2.1 错误处理：`Error` 与 `Result<T>`（`src/core/result.hpp`）

不依赖异常跨模块边界传播，也不赌特定 libc++ 版本对 `std::expected` 的完整支持，提供统一、零开销、符合 C++26 风格的 `aurry::Result<T>`：

```cpp
namespace aurry {

enum class ErrorCode : uint32_t {
    Ok = 0,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    IoError,
    ParseError,
    SqlError,
    Cancelled,
    EncodingError,
    FormatError,
    WorkspaceError,
    InternalError,
};

struct Error {
    ErrorCode code = ErrorCode::InternalError;
    std::string message;   // 面向用户的简体中文可读错误说明
    std::string detail;    // 可选技术细节（如 DuckDB 原始报错行号/SQL 片段）
};

template <typename T>
class Result;              // 支持 has_value(), operator bool(), value(), error(), value_or()
template <>
class Result<void>;        // 支持 ok(), err(), has_value(), error()

} // namespace aurry
```

并提供 `AURRY_TRY(var, expr)` / `AURRY_TRY_VOID(expr)` 宏用于无冗余错误传递。

### 2.2 核心数据类型与长编码/高精度保真（`src/core/types.hpp`）

- `LogicalCategory`: `Text`, `Integer`, `Decimal`, `Float`, `Boolean`, `Date`, `Timestamp`, `Blob`, `Other`
- `ColumnSchema`:
  - `std::string name`
  - `std::string duckdb_type`（如 `VARCHAR`, `BIGINT`, `DECIMAL(18,2)`, `DATE`）
  - `LogicalCategory category`
  - `bool nullable = true`
  - `bool is_code_like = false`（长编码/前导零保护标记，UI 禁用千分位并保持精确等宽显示）
- `CellValue`:
  - `bool is_null = true`
  - `std::string text`（**唯一展示真值**：整数/巨整数/`DECIMAL` 由 DuckDB `Value::ToString()` 精确生成，严禁经由 `double` 格式化！）
  - `std::optional<double> numeric_hint`（仅用于绘图坐标与箱线图，绝不用于单元格展示或高精度累加）
- `QueryPage`:
  - `std::vector<ColumnSchema> columns`
  - `std::vector<std::vector<CellValue>> rows`
  - `int64_t offset = 0`
  - `int64_t total_rows = -1`（`-1` 表示未知或异步估算中）
  - `double elapsed_ms = 0.0`
- `ColumnBriefProfile`（内联表头迷你图专用，单次聚合 SQL 返回）:
  - `std::string column_name`
  - `LogicalCategory category`
  - `int64_t total_count = 0`, `int64_t null_count = 0`, `int64_t distinct_count = 0`
  - `std::vector<HistogramBin> bins`（最多 16 柱：数值/日期等宽分箱或分类 Top-6，含 `label`, `count`, `min_val`, `max_val`）
- `ColumnFullProfile`（点击表头展开的完整列画像抽屉）:
  - 继承/包含计数：`total_count`, `non_null_count`, `null_count`, `blank_count`, `zero_count`, `negative_count`, `distinct_count`
  - 数值/日期极值与分位数：`min_text`, `max_text`, `mean`, `stddev`, `p05`, `p25`, `median`, `p75`, `p95`
  - `std::vector<HistogramBin> histogram`（20 分箱）
  - `std::vector<TopValueEntry> top_values`（Top-20 高频值，含 `value_text`, `is_null`, `count`, `ratio`，支持点击一键生成筛选步骤）
- `JoinPreflightReport`（多表关联实时预检卡片）:
  - `int64_t left_rows`, `int64_t right_rows`
  - `int64_t left_matched_rows`, `int64_t right_matched_rows`
  - `double left_match_rate`, `double right_match_rate`
  - `int64_t estimated_output_rows`
  - `double fanout_ratio`（`estimated_output_rows / std::max(1LL, left_matched_rows)`）
  - `bool has_fanout_warning`（当 `fanout_ratio > 1.0001` 或左/右关联键存在重复导致行膨胀时触发橙色警示）
  - `std::string warning_text`（简体中文说明，如“检测到右表关联键存在重复，关联后行数预计膨胀 2.35 倍”）
- `ExplainNode`（SQL 工作台 `EXPLAIN (ANALYZE, FORMAT JSON)` 树节点）:
  - `std::string op_name`, `std::string extra_info`
  - `double timing_ms`, `int64_t cardinality`
  - `std::vector<ExplainNode> children`

### 2.3 异步查询生命周期与 DuckDB 2.0 线程安全规则

**铁律**：`duckdb::DuckDB` 实例可多线程创建独立连接，但**单个 `duckdb::Connection` 绝不可并发执行查询**；仅 `Connection::Interrupt()` 是线程安全的，且必须在连接存活期间调用。

```text
                 ┌───────────────────────────────────────────┐
                 │             DuckDbEngine                  │
                 │  duckdb::DuckDB (唯一数据库实例)            │
                 │  配置: temp_directory / memory_limit /     │
                 │        autoinstall=false / autoload=false  │
                 └──────┬───────────────┬──────────────┬─────┘
                        │               │              │
          ┌─────────────▼──┐   ┌────────▼───────┐   ┌──▼───────────────┐
          │ Lane::Grid (1) │   │ Lane::Profile  │   │ Lane::Sql (1)    │
          │ 独立 Connection │   │ (2 独立 Conn)  │   │ 独立 Connection  │
          │ 最新优先自动取消 │   │ 低优先级后台队列│   │ 显式中断/EXPLAIN │
          └────────────────┘   └────────────────┘   └──────────────────┘
```

**取消协议 (`CancelToken` / `CancelSlot`)**：
1. 每次提交异步任务返回 `QueryHandle`（内部持 `std::shared_ptr<CancelSlot>`）。
2. `CancelSlot` 包含：`std::atomic<bool> cancelled{false}`、`std::mutex mu`、`void* active_conn`（仅在 `engine` 内部转换为 `duckdb::Connection*`）。
3. 工作线程进入查询前在锁下绑定 `slot->active_conn = &thread_local_conn`（通过 RAII 守卫在 `Query()` 返回后立即置空）。若绑定前 `cancelled` 已为 `true`，直接返回 `ErrorCode::Cancelled`。
4. UI 线程随时可调用 `handle.cancel()`：置 `cancelled = true`，加锁检查 `active_conn != nullptr` 后立即调用 `conn->Interrupt()`。
5. `Lane::Grid` 支持 `group_key`（如 `"sheet_1_viewport"`）：同 `group_key` 新任务入队时自动取消队列中及运行中的旧任务，保证快速滚动或连续调整筛选条件时界面零卡顿。
6. **UI 线程派发规则**：`IQueryEngine` 回调在工作线程触发；Qt UI 层收到回调后必须通过 `QMetaObject::invokeMethod(this, [...], Qt::QueuedConnection)` 安全切回主线程更新界面。
7. **写操作串行化**：DDL / 流式 `IRowAppender` 入库 / `_aurry_*` 元数据持久化走 `Lane::Sql` 或专用写入锁保护的独立连接，避免 DuckDB 写事务冲突。

### 2.4 离线安全策略与 DuckDB 2.0.1 实测 API 铁律（详见 `docs/environment.md`）

1. **严格离线防联网**：`DuckDbEngine` 必须在 `duckdb::DBConfig` 构造阶段及打开后关闭扩展自动联网：
   - `cfg.SetOptionByName("autoinstall_known_extensions", duckdb::Value::BOOLEAN(false));`
   - `cfg.SetOptionByName("autoload_known_extensions", duckdb::Value::BOOLEAN(false));`
   - `cfg.SetOptionByName("temp_directory", duckdb::Value(spill_dir));`
   - `cfg.SetOptionByName("memory_limit", duckdb::Value(config.memory_limit));`（8 GiB 宿主机默认 `"3GB"`，触发外部磁盘溢出防 OOM）
   - `SET enable_progress_bar = false; SET preserve_insertion_order = true;`
2. **静态内置扩展（已验证 100% 离线可用）**：`core_functions`, `parquet`, `json`, `icu`, `autocomplete`。
3. **未安装扩展（严禁 `INSTALL`/`LOAD`）**：`sqlite_scanner`, `excel`, `encodings`, `httpfs` 均未安装。`.xlsx` 由纯 C++26 + `ZLIB::ZLIB` 读写，GBK/GB18030/UTF-16 由 `Iconv::Iconv` 流式转码，`.sqlite`/`.db` 由 `SQLite3::SQLite3` 只读打开并经 `IQueryEngine::create_appender()` 流式入库。
4. **DuckDB 2.0.1 C++ API 变更**：无 `MaterializedQueryResult` / `PendingQueryResult` / `SendQuery`；必须使用 `Connection::Query()` / `Connection::Submit()` -> `unique_ptr<QueryResult>`、`QueryResultStream<ChunkFormat>`、`Connection::Interrupt()`、`duckdb::Identifier`（`.GetIdentifierName()`）、`Appender::Append(ptr, len)`。
5. **Apple Clang 16 / `libc++` 18.1 注意事项**：禁止使用 `std::jthread`/`std::stop_token`（统一使用 `std::thread` + `std::atomic<bool>`）与 `std::from_chars(double)`（浮点解析使用 `<xlocale.h>` `strtod_l` 配合 C locale）。

### 2.5 抽象服务契约（`src/core/interfaces.hpp`）

- **`IQueryEngine`**:
  - `open_scratch()` / `open_file(path)` / `save_as(path)` / `workspace_info()`
  - `execute_sync(sql)` / `fetch_page_sync(sql, offset, limit, compute_total)`
  - `submit_query(lane, group_key, sql, on_done)` -> `QueryHandle`
  - `submit_page(lane, group_key, sql, offset, limit, compute_total, on_done)` -> `QueryHandle`
  - `describe_sql(sql)` -> `Result<std::vector<ColumnSchema>>`
  - `list_relations()` -> `Result<std::vector<RelationInfo>>`（自动过滤 `_aurry_%` 内部表）
  - `profile_columns_brief(sql, max_cols)` -> `Result<std::vector<ColumnBriefProfile>>`
  - `profile_column_full(sql, column_name, top_n)` -> `Result<ColumnFullProfile>`
  - `analyze_join(left_sql, right_relation, keys)` -> `Result<JoinPreflightReport>`
  - `explain_analyze(sql)` -> `Result<ExplainNode>`
  - `create_appender(table_name, columns, replace_if_exists)` -> `Result<std::unique_ptr<IRowAppender>>`（供 `aurry_ingest` 纯 C++26 `.xlsx` 读取器直接高速写入 DuckDB）
  - `load_workspace_state()` / `save_workspace_state(WorkspaceState)`
- **`IPipelineCompiler`**:
  - `compile(pipeline, up_to_step)` -> `Result<CompiledPipeline>`（返回完整中文注释 CTE SQL、各步骤 CTE 名称映射、最终输出 CTE 名）
  - `compile_drill_through(pipeline, req)` -> `Result<std::string>`
  - `compile_hierarchy_drill(pipeline, agg_step_index, hierarchy, state)` -> `Result<std::string>`
  - `compile_table_diff(spec)` -> `Result<std::string>`
  - `compile_table_diff_summary(spec)` -> `Result<std::string>`
  - `format_sql(sql)` -> `std::string`
  - `split_statements(sql)` -> `std::vector<SqlStatementSpan>`
  - `substitute_params(sql, params)` -> `Result<std::string>`
  - `pipeline_to_json(pipeline)` / `pipeline_from_json(json)`
  - `hierarchy_to_json(h)` / `hierarchy_from_json(json)`
  - `diff_spec_to_json(spec)` / `diff_spec_from_json(json)`
- **`IIngestService`**:
  - `preview_file(path, hint)` -> `Result<ImportPreview>`（含编码检测、分隔符、跳过行、多工作表列表、前 100 行预览、长编码保护列清单）
  - `preview_folder(dir_path, glob_pattern)` -> `Result<FolderPreview>`
  - `import_data(req, on_progress)` -> `Result<ImportResult>`（支持 External Zero-Copy Link View 与 Managed Streaming Ingest）
  - `export_data(req, on_progress)` -> `Result<ExportResult>`
  - `export_sql_script(path, title, sql)` -> `Result<void>`

### 2.6 UI 模块公共契约（`aurry_ui_grid` ↔ `aurry_ui_studio`）

为保证 `ui-grid` 与 `ui-studio` 零冲突并行开发，下列 3 个跨模块头文件采用 PIMPL（`struct Impl; std::unique_ptr<Impl> d_;`）锁定公共接口与 Qt 信号：
- `src/ui/theme/theme_manager.hpp`：`ThemeManager::instance()`、`ThemeMode::Light/Dark`、`palette()`、`buildStylesheet()`、`uiFont()`、`monoFont()`、`themeChanged(ThemeMode)`。
- `src/ui/grid/data_grid_view.hpp`：`DataGridView` — `setQuery()`, `setStaticResult()`, `setFrozenColumnCount()`, `setThousandSeparatorEnabled()`, `setDiffHighlightMode()`, `setDrillEnabled()`, `showFindBar()`, `copySelectionToClipboard()`, `setColumnProfiles()`；信号：`queryStarted()`, `queryFinished()`, `queryFailed()`, `selectionStatsChanged()`, `quickFilterRequested()`, `quickSortRequested()`, `columnActionRequested()`, `drillThroughRequested()`, `hierarchyDrillDownRequested()`, `columnProfileInspectRequested()`, `frozenColumnCountChanged()`。
- `src/ui/charts/exploratory_chart_widget.hpp`：`ExploratoryChartWidget` — `setSourceQuery()`, `setChartSpec()`, `refresh()`, `exportPng()`；信号：`chartSpecChanged()`, `drillFilterRequested()`。

> **测试基础设施**：仓库根测试头 `tests/test_harness.hpp`（零外部依赖）提供 `AURRY_EXPECT_TRUE`、`AURRY_EXPECT_FALSE`、`AURRY_EXPECT_EQ` 与 `aurry_test_summary()`，供所有 Wave 2 单元测试与集成测试统一复用。

---

## 3. JSON 序列化规范与 `.aurrydb` 内部元数据表

### 3.1 `.aurrydb` 单文件内部元数据表（`main` schema 下 `_aurry_*` 前缀）

源数据文件**永远只读、绝不修改**。所有托管表、外部链接视图及项目状态均存储在单一 `.aurrydb`（原生 DuckDB 数据库文件）内：

```sql
CREATE TABLE IF NOT EXISTS _aurry_meta (
    key        VARCHAR PRIMARY KEY,
    value      VARCHAR NOT NULL,
    updated_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
-- 固定键: schema_version("1"), workspace_name, theme("light"|"dark"),
--        thousand_sep("1"|"0"), active_sheet_id

CREATE TABLE IF NOT EXISTS _aurry_sources (
    id            VARCHAR PRIMARY KEY,
    name          VARCHAR NOT NULL,       -- DuckDB 中的表/视图名
    mode          VARCHAR NOT NULL,       -- "managed" | "external_view"
    format        VARCHAR NOT NULL,       -- "csv"|"xlsx"|"parquet"|"json"|"sqlite"|"duckdb"|"folder"
    original_path VARCHAR NOT NULL,
    options_json  VARCHAR NOT NULL,
    created_at    TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS _aurry_sheets (
    id               VARCHAR PRIMARY KEY,
    name             VARCHAR NOT NULL,
    source_relation  VARCHAR NOT NULL,
    pipeline_json    VARCHAR NOT NULL,    -- PipelineDef JSON
    drill_state_json VARCHAR NOT NULL,    -- DrillState JSON
    view_state_json  VARCHAR NOT NULL,    -- frozen_cols, active_preview_step, chart_spec
    sort_order       INTEGER NOT NULL DEFAULT 0,
    updated_at       TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS _aurry_hierarchies (
    id              VARCHAR PRIMARY KEY,
    name            VARCHAR NOT NULL,
    source_relation VARCHAR NOT NULL,
    definition_json VARCHAR NOT NULL,     -- DimensionHierarchy JSON
    updated_at      TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS _aurry_sql_tabs (
    id          VARCHAR PRIMARY KEY,
    title       VARCHAR NOT NULL,
    sql_text    VARCHAR NOT NULL,
    params_json VARCHAR NOT NULL,         -- [{"name":"var","type":"text|number|date","value":"..."}]
    sort_order  INTEGER NOT NULL DEFAULT 0,
    updated_at  TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS _aurry_bookmarks (
    id           VARCHAR PRIMARY KEY,
    title        VARCHAR NOT NULL,
    target_type  VARCHAR NOT NULL,        -- "sheet" | "sql_tab" | "diff"
    target_id    VARCHAR NOT NULL,
    payload_json VARCHAR NOT NULL,
    created_at   TIMESTAMP DEFAULT CURRENT_TIMESTAMP
);
```

### 3.2 8 大正交流水线步骤 JSON Schema

顶层 `PipelineDef`:
```json
{
  "version": 1,
  "source_relation": "orders_2025",
  "steps": [
    {
      "id": "stp_01",
      "kind": "column_ops | filter | compute_window | aggregate_pivot | join_set_op | dedupe_sample | sort_slice | raw_sql",
      "label": "清洗并规范列类型",
      "enabled": true,
      "spec": { ... }
    }
  ]
}
```

#### (1) `column_ops`（列管理与清洗）
```json
{
  "selected_columns": ["id", "region", "amount", "remark"],
  "hidden_columns": ["raw_note"],
  "actions": [
    { "op": "rename", "column": "amt", "new_name": "amount" },
    { "op": "cast", "column": "amount", "target_type": "DECIMAL(18,2)", "safe_try_cast": true },
    { "op": "fill_null", "column": "region", "fill_value": "未分类", "value_type": "text" },
    { "op": "trim", "column": "remark", "trim_mode": "both" },
    { "op": "regex_replace", "column": "remark", "pattern": "\\s+", "replacement": " ", "global": true },
    { "op": "split", "column": "full_code", "delimiter": "-", "parts": [
      { "index": 1, "output_column": "code_prefix" },
      { "index": 2, "output_column": "code_suffix" }
    ]}
  ]
}
```

#### (2) `filter`（条件筛选，支持递归嵌套 AND/OR/NOT 与剪贴板批量 IN）
```json
{
  "root": {
    "node_type": "group",
    "logic": "AND",
    "negate": false,
    "children": [
      {
        "node_type": "condition",
        "column": "amount",
        "op": "between",
        "compare_to_column": false,
        "value": "1000",
        "value2": "50000",
        "value_type": "number",
        "case_sensitive": false
      },
      {
        "node_type": "condition",
        "column": "account_id",
        "op": "in_list",
        "values": ["000123456789012345", "000987654321098765"],
        "value_type": "text"
      },
      {
        "node_type": "condition",
        "column": "actual_amount",
        "op": "gt",
        "compare_to_column": true,
        "value": "budget_amount"
      }
    ]
  }
}
```
支持操作符 `op` 枚举：`eq`, `neq`, `gt`, `gte`, `lt`, `lte`, `between`, `not_between`, `contains`, `not_contains`, `starts_with`, `ends_with`, `regex`, `not_regex`, `is_null`, `is_not_null`, `is_blank`, `is_not_blank`, `in_list`, `not_in_list`。

#### (3) `compute_window`（派生计算与可视化窗口函数）
```json
{
  "items": [
    {
      "output_column": "amount_tier",
      "overwrite": false,
      "mode": "case_when",
      "case_branches": [
        { "when": { "node_type": "condition", "column": "amount", "op": "gte", "value": "10000", "value_type": "number" }, "then_expr": "'高'" }
      ],
      "else_expr": "'常规'"
    },
    {
      "output_column": "net_margin",
      "mode": "expression",
      "expression": "\"revenue\" - \"cost\""
    },
    {
      "output_column": "region_share",
      "mode": "window",
      "window_func": "pct_of_group",
      "target_column": "amount",
      "partition_by": ["region"],
      "order_by": [{ "column": "amount", "ascending": false, "nulls_first": false }],
      "ntile_n": 4,
      "offset": 1,
      "default_expr": "0",
      "frame": "auto"
    }
  ]
}
```
`window_func` 枚举：`row_number`, `rank`, `dense_rank`, `ntile`, `sum`, `avg`, `count`, `min`, `max`, `pct_of_group`, `running_sum`, `lag`, `lead`, `first_value`, `last_value`。

#### (4) `aggregate_pivot`（分组汇总与透视/逆透视）
```json
{
  "mode": "group_by | pivot | unpivot",
  "group_by": ["region", "category"],
  "rollup": true,
  "aggregations": [
    { "func": "count_all", "column": "", "alias": "记录数" },
    { "func": "count_distinct", "column": "customer_id", "alias": "去重数" },
    { "func": "sum", "column": "amount", "alias": "金额合计" },
    { "func": "quantile", "column": "amount", "quantile": 0.95, "alias": "P95金额" },
    { "func": "string_agg", "column": "tag", "separator": ",", "distinct": true, "alias": "标签汇总" }
  ],
  "having": null,
  "pivot": {
    "row_keys": ["region"],
    "pivot_column": "quarter",
    "value_column": "amount",
    "agg_func": "sum",
    "in_values": []
  },
  "unpivot": {
    "unpivot_columns": ["q1", "q2", "q3", "q4"],
    "name_column": "季度",
    "value_column": "数值",
    "include_nulls": false
  }
}
```
`agg_func` 枚举：`count_all`, `count`, `count_distinct`, `sum`, `avg`, `median`, `min`, `max`, `stddev`, `quantile`, `string_agg`。

#### (5) `join_set_op`（多表关联与集合运算）
```json
{
  "mode": "join | set_op",
  "right_source": "dim_region",
  "join_type": "inner | left | right | full | semi | anti",
  "keys": [{ "left_column": "region_id", "right_column": "id", "null_safe": false }],
  "right_prefix": "右_",
  "select_right_columns": [],
  "set_op": "union_all | union_distinct | intersect | except",
  "by_name": true
}
```

#### (6) `dedupe_sample`（去重、查重与可复现抽样）
```json
{
  "mode": "deduplicate | find_duplicates | sample",
  "key_columns": ["order_id"],
  "keep": "first | last",
  "order_by": [{ "column": "updated_at", "ascending": false, "nulls_first": false }],
  "dup_output_mode": "isolate_only | flag_all",
  "min_dup_count": 2,
  "sample_method": "random | systematic | stratified",
  "sample_size_mode": "count | percent",
  "sample_value": 500,
  "seed": 42,
  "stratify_columns": ["region"]
}
```

#### (7) `sort_slice`（排序与切片）
```json
{
  "sort_keys": [
    { "column": "amount", "ascending": false, "nulls_first": false },
    { "column": "id", "ascending": true, "nulls_first": false }
  ],
  "slice_mode": "none | limit_offset | top_n | bottom_n",
  "limit": 100,
  "offset": 0,
  "rank_column": "amount"
}
```

#### (8) `raw_sql`（内联原生 SQL 节点）
```json
{
  "sql": "SELECT *, amount / NULLIF(qty, 0) AS unit_price FROM _prev WHERE qty > 0"
}
```

### 3.3 维度层级 (`DimensionHierarchy`)、钻取状态 (`DrillState`) 与表对比 (`TableDiffSpec`) JSON

```json
// DimensionHierarchy
{
  "id": "hier_01",
  "name": "地区三级层级",
  "source_relation": "sales",
  "kind": "column_path | date_part",
  "levels": [
    { "label": "大区", "column": "region", "date_part": "" },
    { "label": "省份", "column": "province", "date_part": "" },
    { "label": "城市", "column": "city", "date_part": "" }
  ],
  "date_column": ""
}
// 当 kind == "date_part" 时，date_column = "order_date"，levels 默认自动为:
// [年(year), 季度(quarter), 月(month), 日(day)]

// DrillState
{
  "active": true,
  "hierarchy_id": "hier_01",
  "current_level": 1,
  "path_filters": [
    { "level_index": 0, "label": "大区", "value": "华东", "is_null": false }
  ]
}

// TableDiffSpec
{
  "left_relation": "snapshot_jan",
  "right_relation": "snapshot_feb",
  "key_columns": ["record_id"],
  "compare_columns": ["name", "amount", "status"],
  "numeric_tolerance": 0.0,
  "ignore_whitespace": false,
  "ignore_case": false
}
```

---

## 4. 确定性 SQL CTE 编译规范（DuckDB 2.0）

### 4.1 标识符与字面量安全转义规则
- **标识符**：一律双引号包裹，内部 `"` 转义为 `""`：`quote_ident("a\"b")` -> `"a""b"`。支持带 schema 限定的关系名时按段分别引用（若不含点号则整段引用，避免含点号文件名表名被误拆）。
- **字符串字面量**：一律单引号包裹，内部 `'` 转义为 `''`；禁止未转义拼接用户输入。
- **数字字面量**：校验合法十进制数字正则 `^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?$` 后直接输出，防止 SQL 注入。
- **日期/时间字面量**：输出 `DATE 'YYYY-MM-DD'` 或 `TIMESTAMP '...'`（内部经单引号转义）。

### 4.2 CTE 生成与时间旅行预览
给定源关系 `source_relation` 和步骤列表 `steps`（以及预览截止下标 `up_to_step`，`-1` 表示仅源表，`steps.size()-1` 表示全部步骤）：
1. 仅编译 `index <= up_to_step` 且 `step.enabled == true` 的步骤。
2. 输出统一格式、可直接复制运行的可复现 CTE SQL：
```sql
WITH
-- 数据源
_src AS (
    SELECT * FROM "orders_2025"
),
-- 步骤 1 [条件筛选]: 筛选金额区间
step_1 AS (
    SELECT *
    FROM _src
    WHERE ("amount" BETWEEN 1000 AND 50000)
),
-- 步骤 2 [分组汇总]: 按地区汇总金额
step_2 AS (
    SELECT
        "region",
        COUNT(*) AS "记录数",
        SUM("amount") AS "金额合计"
    FROM step_1
    GROUP BY "region"
)
SELECT * FROM step_2
```
3. **内联原生 SQL 节点（Step 8）**：使用 SQL 词法扫描器识别非引号、非注释中的独立标识符 `_prev`（大小写不敏感），安全替换为前一个有效 CTE 名（如 `step_1` 或 `_src`），从而支持同一流水线中串联任意多个原生 SQL 节点。

### 4.3 关键步骤 DuckDB 2.0 SQL 惯用法
- **Safe Cast**：`TRY_CAST("col" AS DECIMAL(18,2))`
- **列清洗（保留其余列）**：当只对部分列做清洗而未显式剔除列时，使用 `SELECT * REPLACE (TRY_CAST("amount" AS DECIMAL(18,2)) AS "amount")` 与 `EXCLUDE ("hidden_col")`；若指定了 `selected_columns` 重排，则按显式列序生成投影列表。
- **组内占比 (`pct_of_group`)**：
  `CAST("amount" AS DOUBLE) / NULLIF(CAST(SUM("amount") OVER (PARTITION BY "region") AS DOUBLE), 0)`
- **累计求和 (`running_sum`)**：
  `SUM("amount") OVER (PARTITION BY "region" ORDER BY "dt" ASC ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW)`
- **去重 (`Deduplicate`)**：
  `SELECT * FROM step_prev QUALIFY ROW_NUMBER() OVER (PARTITION BY "k1", "k2" ORDER BY "ts" DESC NULLS LAST) = 1`
  （若 `keep == Last`，反转排序方向或按 `ROW_NUMBER() ... DESC`）。
- **查重 (`FindDuplicates`)**：
  - `IsolateOnly`：
    ```sql
    SELECT *,
        COUNT(*) OVER (PARTITION BY "k1") AS "_dup_count",
        DENSE_RANK() OVER (ORDER BY "k1") AS "_dup_group_id"
    FROM step_prev
    QUALIFY COUNT(*) OVER (PARTITION BY "k1") >= 2
    ```
  - `FlagAll`：同上但不加 `QUALIFY`，附加 `(COUNT(*) OVER (PARTITION BY "k1") >= 2) AS "_is_duplicate"`。
- **可复现抽样 (`Sample`)**：
  - `Random` (Count `N`): `SELECT * FROM step_prev USING SAMPLE reservoir(N ROWS) REPEATABLE (seed)`
  - `Random` (Percent `P`): `SELECT * FROM step_prev USING SAMPLE bernoulli(P PERCENT) REPEATABLE (seed)`
  - `Systematic` (每 `K` 行取 1 行): `SELECT * FROM (SELECT *, ROW_NUMBER() OVER () AS __rn FROM step_prev) WHERE ((__rn - 1) % K) = 0`（外层用 `EXCLUDE (__rn)`）
  - `Stratified` (按分层列固定数/比例，100% 确定性可复现):
    `SELECT * FROM step_prev QUALIFY ROW_NUMBER() OVER (PARTITION BY "region" ORDER BY HASH(CONCAT_WS('|', *), seed)) <= N`（按比例时用 `<= GREATEST(1, CAST(CEIL(COUNT(*) OVER (PARTITION BY "region") * (P / 100.0)) AS BIGINT))`）。
- **透视 / 逆透视**：
  - `PIVOT`: `PIVOT step_prev ON "quarter" USING SUM("amount") GROUP BY "region"`（若指定 `in_values` 则 `ON "quarter" IN ('Q1','Q2')`）。
  - `UNPIVOT`: `UNPIVOT step_prev ON "q1", "q2" INTO NAME "季度" VALUE "数值"`（`include_nulls` 时加 `UNPIVOT INCLUDE NULLS`）。
- **ROLLUP 小计总计**：
  `GROUP BY ROLLUP("region", "category")`，并附加 `GROUPING_ID("region", "category") AS "_rollup_level"` 辅助列供前端渲染加粗小计/总计行及钻取识别。

### 4.4 钻取（Drill-Through / Hierarchy Drill-Down）编译规则
1. **Drill-Through（穿透明细）**：
   - 将步骤 `0 .. agg_step_index - 1` 编译为前缀 CTE（末节点记为 `_pre_agg`）。
   - 对用户点击行的每一个非 ROLLUP-NULL 分组键 `(col, cell_val)` 生成谓词：
     - 若 `cell_val.is_null` -> `"col" IS NULL`
     - 否则 -> `CAST("col" AS VARCHAR) = '<escaped>'`（或当字段类型为数值/日期时精确等值比较，避免精度丢失；字符串用单引号转义）。
   - 输出：`WITH ... SELECT * FROM _pre_agg WHERE <predicates>`。
2. **Hierarchy Drill-Down / Roll-Up**：
   - 日期层级各层表达式固定为：
     - `year`: `STRFTIME(CAST("date_col" AS TIMESTAMP), '%Y')`
     - `quarter`: `STRFTIME(CAST("date_col" AS TIMESTAMP), '%Y') || '-Q' || CAST(QUARTER(CAST("date_col" AS TIMESTAMP)) AS VARCHAR)`
     - `month`: `STRFTIME(CAST("date_col" AS TIMESTAMP), '%Y-%m')`
     - `day`: `STRFTIME(CAST("date_col" AS TIMESTAMP), '%Y-%m-%d')`
   - 路径过滤 `path_filters` 编译为 `WHERE` 子句（位于聚合前），当前层 `levels[current_level]` 作为分组维度表达式并起别名为层级 `label`，复用当前聚合步骤的全部指标聚合与 `HAVING`。

### 4.5 通用表对比（Table Diff）编译规则
给定左表 `L`、右表 `R`、主键列 `K = [k1, ...]`、比较列 `C = [c1, ...]`:
1. 对每一比较列 `c_i` 定义相等判断 `eq(l.c_i, r.c_i)`：
   - 默认：`l."c_i" IS NOT DISTINCT FROM r."c_i"`
   - 若 `ignore_whitespace` / `ignore_case`（针对文本列）：归一化 `TRIM`/`LOWER` 后用 `IS NOT DISTINCT FROM`
   - 若 `numeric_tolerance > 0`（针对数值列）：`(l."c_i" IS NULL AND r."c_i" IS NULL) OR ABS(CAST(l."c_i" AS DOUBLE) - CAST(r."c_i" AS DOUBLE)) <= tol`
2. 以 `FULL OUTER JOIN` 关联 `_L` 与 `_R`（主键用 `IS NOT DISTINCT FROM`），生成：
   - `_diff_status`:
     - 左表主键全空 -> `'新增'`
     - 右表主键全空 -> `'删除'`
     - 任一 `NOT eq(l.c_i, r.c_i)` -> `'变更'`
     - 否则 -> `'一致'`
   - `_changed_cols`: `LIST_FILTER([CASE WHEN NOT eq(c1) THEN 'c1' END, ...], x -> x IS NOT NULL)` 拼成逗号分隔文本，供 UI 精确高亮变更单元格！
   - 键列 `COALESCE(l."k", r."k") AS "k"`，比较列成对输出 `l."c" AS "旧__c"`, `r."c" AS "新__c"`。
3. 汇总查询直接统计各 `_diff_status` 计数（新增/删除/变更/一致/总计）。

---

## 5. UI 布局线框、视觉设计系统与快捷键

### 5.1 主窗口精密布局线框

```text
┌──────────────────────────────────────────────────────────────────────────────────┐
│ [Aurry]  工作区: 临时工作区* [保存 .aurrydb]  [+ 导入数据]  │ [数据表|SQL|表对比] │ [⌘K] [☾] │
├──────────────┬───────────────────────────────────────────────────┬───────────────┤
│ 数据目录      │ 面包屑钻取条: 全部 ▸ 华东 ▸ [省份]   [切换图表] [导出]│ 步骤流水线 (3) │
│ ───────────  ├───────────────────────────────────────────────────┤ [+ 添加步骤]  │
│ ▸ 托管数据表  │ [列画像迷你表头: 名称 | 类型徽章 | 16柱分布 | 空值率]│ ☑ 1. 条件筛选 │
│   orders     │ ╔═══════╦══════════╤══════════╤══════════════╗    │ ☑ 2. 派生计算 │
│   regions    │ ║ id 🔒 ║ region   │ amount   │ order_date   ║    │ ● 3. 分组汇总 │
│ ▸ 外部链接视图│ ╠═══════╬══════════╪══════════╪══════════════╣    │ ───────────── │
│   raw_2025   │ ║ 00123 ║ 华东      │ 12,450.00│ 2025-03-14   ║    │ 编译 SQL 预览 │
│ ▸ 分析工作表  │ ║ 00124 ║ 华南      │  8,300.50│ 2025-03-15   ║    │ WITH _src AS  │
│   ● 汇总表    │ ╚═══════╩══════════╧══════════╧══════════════╝    │ (SELECT ...)  │
│ ▸ 维度层级    │ [可选底部折叠区: 原生 QPainter 探索性图表(点击下钻)] │ [复制][入SQL] │
├──────────────┴───────────────────────────────────────────────────┴───────────────┤
│ 共 12,480,320 行 · 14 列 · 耗时 42 ms │ 选区: 计数 18 · 非空 17 · 求和 284,120.50 │ [千分位 ✓] │
└──────────────────────────────────────────────────────────────────────────────────┘
```

### 5.2 Porcelain（浅色默认）& Slate（深色一键切换）色彩 Token

| Token | Porcelain 浅色 (默认) | Slate 深色 | 用途 |
|---|---|---|---|
| `bg_canvas` | `#F6F7F9` | `#0E1117` | 主窗口背景、停靠栏底色 |
| `bg_surface` | `#FFFFFF` | `#141923` | 表格单元格、SQL 编辑器、卡片表面 |
| `bg_subtle` | `#F1F3F6` | `#1B2230` | 表头底色、斑马纹、工具栏 |
| `bg_hover` | `#E9EEF5` | `#242E40` | 行/按钮悬停态 |
| `bg_selection` | `#DCEAFE` | `#1E3A5F` | 表格选区填充 |
| `border_hairline` | `#E2E6ED` | `#263042` | 1px 网格线与分割线 |
| `border_strong` | `#CBD2DC` | `#364359` | 冻结列分界线、输入框边框 |
| `text_primary` | `#0F172A` | `#EDF2F7` | 主正文与表格数值 |
| `text_secondary` | `#475569` | `#94A3B8` | 次要标签、列类型说明 |
| `text_muted` | `#8592A6` | `#64748B` | `NULL` 徽章文字、占位提示 |
| `accent` | `#1D4ED8` | `#3B82F6` | 主操作按钮、激活步骤、焦点框 |
| `accent_hover` | `#1E40AF` | `#60A5FA` | 主操作悬停 |
| `accent_subtle` | `#EFF6FF` | `#172554` | 激活标签/徽章背景 |
| `semantic_added` | `#0F766E` / bg `#ECFDF5` | `#34D399` / bg `#0A2E26` | 表对比新增、成功状态 |
| `semantic_changed` | `#B45309` / bg `#FFFBEB` | `#FBBF24` / bg `#2E2209` | 表对比变更、关联扇出警告 |
| `semantic_removed` | `#B91C1C` / bg `#FEF2F2` | `#F87171` / bg `#331215` | 表对比删除、错误、查询中断 |
| `sparkline_bar` | `#94A3B8` (hover `#1D4ED8`) | `#64748B` (hover `#60A5FA`) | 表头迷你直方图柱色 |
| `null_bar` | `#F59E0B` | `#F59E0B` | 表头空值率提示细条 |

### 5.3 字体与高密度排版规范
- **界面字体**：macOS 优先 `PingFang SC`, `-apple-system`, `Helvetica Neue`（字号 `13px`；侧栏/表单标签 `12px`；状态栏 `12px`）。
- **数据/等宽数字字体**：优先 `SF Mono`, `JetBrains Mono`, `Menlo`, `Monaco`（表格默认 `12.5px`，行高 `26px` 紧凑精密密度；SQL 编辑器 `13px`）。
- **数值对齐与呈现**：
  - `Integer` / `Decimal` / `Float`：右对齐、等宽数字、支持全局千分位切换（默认开启），严禁出现 `1.23e+17`。
  - `Text`（含长编码保护列）：左对齐、永远原样显示全部数字和前导零。
  - `NULL` 值：绘制圆角浅灰小胶囊 `NULL`（与空字符串区分）。

### 5.4 全局快捷键规范
| 快捷键 (macOS / Win·Linux) | 功能 |
|---|---|
| `Cmd/Ctrl + K` | 打开全局命令面板（跳转表/工作表/步骤/SQL/对比/主题/导入导出） |
| `Cmd/Ctrl + O` | 打开 `.aurrydb` 项目文件 |
| `Cmd/Ctrl + S` | 保存当前 `.aurrydb`（临时工作区首次按弹出另存为） |
| `Cmd/Ctrl + I` | 打开数据导入向导 |
| `Cmd/Ctrl + E` | 导出当前视图结果 |
| `Cmd/Ctrl + F` | 在数据网格或 SQL 编辑器内打开查找条 |
| `Cmd/Ctrl + Enter` | SQL 工作台执行当前选中或光标所在语句 |
| `Esc` | 取消当前运行中的查询 / 关闭弹窗与查找条 |
| `Cmd/Ctrl + 1 / 2 / 3` | 切换视图模式：数据工作表 / SQL 工作台 / 表对比 |
| `Cmd/Ctrl + Shift + D` | 切换浅色 (Porcelain) / 深色 (Slate) 主题 |
| `Cmd/Ctrl + C` | 复制选中单元格/区域（TSV 格式，可直接粘贴到电子表格） |

---

## 6. 离线导入导出工程细节（`aurry_ingest`）

1. **CSV / TSV / TXT**：
   - 读取前 128 KB 字节流：先识别 BOM（`UTF-8-BOM`, `UTF-16LE`, `UTF-16BE`），否则验证完整 UTF-8 字节合法性，不合法则评分 GB18030/GBK 双字节/四字节有效序列并自动选定 `GB18030`。
   - 非 UTF-8 文件使用系统 `iconv("UTF-8", "GB18030//IGNORE")` 流式转码至临时缓存文件再由 DuckDB `read_csv` 并行吞吐（零乱码、零内存爆仓）。
   - **长编码保护**：前 2,000 行嗅探中，凡某列存在前导零纯数字（`^0\d+$`）或长度 >= 15 位纯数字（`^[+-]?\d{15,}$`），自动在 `read_csv(..., types={'col': 'VARCHAR'})` 中显式锁定为 `VARCHAR`。
   - **跳过前导说明行**：统计前 30 行每行字段数众数，自动定位首条结构稳定表头行并建议 `skip_rows`。
2. **纯 C++26 离线 Excel `.xlsx`**：
   - 读取：解析 ZIP End-of-Central-Directory 与 Central Directory，支持 Store(0) 与 Deflate(8, `zlib::inflateInit2(-MAX_WBITS)`)；解析 `workbook.xml` + `_rels/workbook.xml.rels` 列出全部 Sheet；解析 `sharedStrings.xml` 与 `styles.xml`（识别内置日期 `numFmtId` 14–22, 45–47 及自定义日期格式串）；流式状态机解析 `sheetN.xml`，支持 Sheet 预览与通过 `IQueryEngine::create_appender()` 直接高速流式写入 DuckDB，同时执行长编码/前导零 `VARCHAR` 保护。
   - 写入：纯 C++26 生成合规 ZIP + OOXML，整数/小数精确写出，文本及长编码（>=15 位数字或前导零）显式写成 `inlineStr` 文本单元格，确保用任何办公软件打开都不变科学计数法。
3. **SQLite / DuckDB 源导入**：
   - `.sqlite` / `.db`：使用系统 `SQLite3::SQLite3`（`sqlite3_open_v2(..., SQLITE_OPEN_READONLY, nullptr)`）离线列出全部用户表、预览前 100 行，并通过 `IQueryEngine::create_appender()` 流式托管入库（零 `sqlite_scanner` 扩展依赖）。
   - `.duckdb` / `.aurrydb`：通过 DuckDB `ATTACH '<path>' AS _ext_src (READ_ONLY)` 列出表并支持外部只读视图或托管复制导入。
4. **文件夹批量合并**：
   - 递归/非递归扫描同类型文件（CSV/Parquet/JSON/XLSX），使用 DuckDB `union_by_name = true` 并在结果中注入 `_source_file` 列记录来源相对路径。
5. **外部零拷贝链接视图 vs 托管流式入库**：
   - 链接视图模式：`CREATE OR REPLACE VIEW "name" AS SELECT ... FROM read_parquet(...) / read_csv(...) / read_json(...)`（支持 Parquet、UTF-8 CSV、JSON 毫秒级打开 GB 级文件；`.xlsx`、`.sqlite` 与非 UTF-8 文本自动采用托管入库模式并在预览中标明）。
   - 托管入库模式：物化进 `.aurrydb` 内部表，随 `.aurrydb` 单文件完全便携离线流转。
