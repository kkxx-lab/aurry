# Aurry — 通用离线桌面数据分析工作台

**Aurry** 是一款基于 **纯 C++26 + Qt 6 Widgets + DuckDB 2.0** 打造的通用关系型桌面数据分析软件，面向离线与内网气隙环境下的高密度数据处理场景。设计遵循**正交极简原则**——以最精炼、可自由组合的通用数据分析原语，覆盖从多格式接入、非破坏性流水线加工、交互式探索下钻到 SQL 深度分析与结果导出的完整闭环。

- **100% 本地离线与零冗余**：零 Python、零 WebEngine、零网络请求、零云端依赖；不内置任何特定行业规则或预设模板。
- **单文件自包含工作区（`.aurrydb`）**：启动即入零摩擦临时工作区，随时拖拽文件开箱分析；一键保存为单一 `.aurrydb` 文件，完整持久化托管数据表、外部链接视图、分析步骤流水线、维度层级、SQL 标签页与书签，**源数据文件始终只读、绝不被修改**。
- **千万级行流畅体验**：原生 DuckDB 2.0 向量化执行引擎配合磁盘溢出（Out-of-Core Spilling）、多泳道异步连接池与毫秒级 `duckdb::Connection::Interrupt()` 真实查询取消；256 行滑动窗口虚拟分页网格轻松承载千万行数据集。
- **精密排版与双主题**：默认 Porcelain 精密浅色主题，支持一键切换 Slate 深色主题；等宽数字右对齐、千分位按需切换、长编号与 `DECIMAL` 高精度原样保真（彻底杜绝科学计数法失真）。

---

## 核心能力体系

### 1. 八大正交零代码 SQL 原语（非破坏性流水线）
每一步操作均确定性编译为带简体中文注释的可读 CTE SQL（`WITH _src AS (...), step_1 AS (...), step_2 AS (...)`），支持任意步骤启用/禁用、拖拽重排、时间旅行预览任意中间节点、一键分支为新工作表或送入 SQL 工作台继续编辑：

| # | 原语 | 核心能力 |
|---|---|---|
| 1 | **列管理与清洗** | 选列、重排、重命名、隐藏、`TRY_CAST` 安全类型转换、空值填充、首尾去空白、正则替换、按分隔符拆列、大小写转换 |
| 2 | **条件筛选** | 任意嵌套 `AND / OR / NOT` 条件树；20 种运算符（等于/不等/比较/区间/包含/前后缀/正则/空值/空白/列间对比），支持**剪贴板批量粘贴 `IN` 列表** |
| 3 | **派生与窗口计算** | 表达式计算、可视化 `CASE WHEN` 分支构造器、15 种可视化窗口函数（`ROW_NUMBER` / `RANK` / `DENSE_RANK` / `NTILE` / `SUM`·`AVG`·`COUNT`·`MIN`·`MAX` OVER / 组内占比 / 累计求和 / `LAG`·`LEAD` / 首尾值） |
| 4 | **分组汇总与透视** | 11 种聚合指标（`COUNT(*)` / 非空计数 / 去重计数 / 求和 / 均值 / 中位数 / 极值 / 标准差 / 分位数 / `STRING_AGG`）、`HAVING` 过滤、`ROLLUP` 小计总计、`PIVOT` 透视与 `UNPIVOT` 逆透视 |
| 5 | **多表关联与集合** | `INNER / LEFT / RIGHT / FULL / SEMI / ANTI` 六种关联，内置**实时匹配率与扇出膨胀（1:N / M:N）预警**；`UNION ALL / UNION / INTERSECT / EXCEPT` 集合运算 |
| 6 | **去重、查重与抽样** | 按排序键保留首条/末条去重；重复组隔离或全量打标（附重复次数与组号）；固定随机种子可复现随机/系统/分层抽样 |
| 7 | **排序与切片** | 多列 `ASC / DESC` 与 `NULLS FIRST / LAST`、`LIMIT / OFFSET`、`Top-N / Bottom-N` |
| 8 | **内联原生 SQL 节点** | 自由编写完整 DuckDB SQL，使用 `_prev` 引用上一步结果或任意已载入数据表/视图 |

### 2. 六项高频探索与工程能力
1. **多级交互钻取与上卷**：任意聚合单元格双击或右键一键**穿透明细（Drill-Through）**；支持自定义多列维度层级（如 `L1 → L2 → L3`）与日期层级（`年 → 季 → 月 → 日`）双击逐级下钻、面包屑一键上卷。
2. **内联列画像表头与画像抽屉**：自定义 `QPainter` 表头直接呈现类型徽章、16 柱迷你分布图（数值直方图 / 分类 Top-6）及空值率指示条；点击展开完整列画像抽屉（空值/空白/零值/负值/分位数/Top-20 高频值点击一键生成筛选步骤）。
3. **高密度虚拟数据网格**：冻结列联动滚动、鼠标拖拽选区即时状态栏统计（计数/非空/去重/求和/均值/最小/最大）、右键快捷筛选/排除/粘贴 `IN`/TSV 复制、长文本与 JSON 侧边抽屉、网格内查找条（`Cmd/Ctrl+F`）。
4. **通用双表对比（Table Diff）**：任选两张表及主键列，即时统计**新增 / 删除 / 变更 / 一致**四态分布，支持数值容差、忽略空白/大小写，并排展示旧值与新值并精确高亮变更单元格。
5. **轻量原生探索性图表**：纯 `QPainter` 高清绘制柱状图、折线图、散点图与箱线图，支持点击图元反向下钻筛选网格及 2x PNG 导出。
6. **全功能多标签 SQL 工作台**：DuckDB SQL 语法高亮、表/列/函数智能补全、SQL 格式化、多语句切分执行、真实中断取消、`EXPLAIN ANALYZE` 算子耗时树、`$var` 参数绑定、一键保存结果为视图或转入零代码工作表。

### 3. 全离线多格式接入与导出
- **接入模式**：支持**外部零拷贝链接视图**（Parquet / UTF-8 CSV / JSON 毫秒级直连）与**托管流式入库**（写入 `.aurrydb`）。
- **接入格式**：
  - `CSV / TSV / TXT`：自动检测 `UTF-8 / UTF-8-BOM / UTF-16 / GB18030 / GBK`（基于系统 `iconv` 流式无损转码）、自动嗅探分隔符与前导说明行、自动对前导零与 `>=15` 位长编号锁定 `VARCHAR` 保护。
  - `Excel (.xlsx)`：纯 C++26 + `zlib` 离线 ZIP/OOXML 解析器与写入器，支持多工作表预览与长编号保真。
  - `Parquet`、`JSON / NDJSON`、`SQLite (.sqlite/.db)`（基于原生 `SQLite3` 只读流式入库）、`DuckDB (.duckdb/.aurrydb)`、以及**文件夹批量合并**（自动注入 `_source_file` 来源列）。
- **导出格式**：`CSV (UTF-8-BOM / GBK)`、`XLSX`、`Parquet`、`JSON / NDJSON`、以及带完整中文注释的可复现 `.sql` CTE 脚本。

---

## 系统架构

模块按严格无环 DAG 分层，详细接口契约与 JSON / SQL 规范见 [`docs/architecture.md`](docs/architecture.md)，工具链实测说明见 [`docs/environment.md`](docs/environment.md)。

```text
aurry_core        (纯 C++26 STL 共享契约层: Result<T> / 保序 JSON / 转义与精确格式化 / 抽象接口)
   ▲
   ├── aurry_pipeline   (8 大原语确定性 CTE SQL 编译器 / 钻取 / 表对比 / 词法格式化 / JSON 编解码)
   ├── aurry_engine     (DuckDB 2.0.1 多泳道异步执行器 / CancelSlot 真实中断 / 列画像 / 关联预检 / .aurrydb 存储)
   ├── aurry_ingest     (GBK·GB18030·UTF-16 转码 / CSV 嗅探 / 纯 C++26 XLSX 读写 / SQLite / 文件夹合并 / 导出)
   ├── aurry_ui_grid    (Porcelain·Slate 主题与 55 枚矢量图标 / 虚拟分页网格 / 迷你表头 / 画像抽屉 / 原生图表)
   └── aurry_ui_studio  (主工作台 / 流水线轨道 / 8 步骤编辑器 / SQL 工作台 / 表对比 / 导入导出向导 / 命令面板)
          ▲
       aurry            (原生桌面可执行程序: src/app/main.cpp)
```

---

## 编译、测试与运行

### 环境要求（macOS arm64 已验证）
- **编译器**：Apple Clang 16.0+（`-std=c++26`）
- **构建工具**：CMake 3.28+、Ninja
- **原生依赖**：Qt 6.8+（`Core`, `Gui`, `Widgets`, `Concurrent`, `Svg`, `SvgWidgets`, `Test`）、DuckDB 2.0.1、系统 `zlib` / `iconv` / `sqlite3`

### 构建与运行
```bash
# 配置（如 Qt6/DuckDB 位于非默认路径，可通过 -DCMAKE_PREFIX_PATH 指定）
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="/Users/kkxx/Qt/6.8.3/macos;/opt/homebrew"

# 编译全部库、主程序及测试目标
cmake --build build

# 运行全部 10 项单元、端到端集成与合规审计测试（支持无头离屏执行）
ctest --test-dir build --output-on-failure

# 启动 Aurry（零摩擦临时工作区）或直接打开指定 .aurrydb 项目
./build/aurry
./build/aurry /path/to/project.aurrydb
```

---

## 快捷键速查

| 快捷键（macOS / Windows·Linux） | 功能 |
|---|---|
| `Cmd / Ctrl + K` | 打开全局模糊命令面板 |
| `Cmd / Ctrl + O` | 打开 `.aurrydb` 项目文件 |
| `Cmd / Ctrl + S` | 保存 / 另存为 `.aurrydb` 项目文件 |
| `Cmd / Ctrl + I` | 打开多格式数据导入向导 |
| `Cmd / Ctrl + E` | 导出当前视图结果或 `.sql` 脚本 |
| `Cmd / Ctrl + F` | 打开数据网格或 SQL 编辑器查找条 |
| `Cmd / Ctrl + Enter` | 在 SQL 工作台执行当前选中或光标所在语句 |
| `Esc` | 中断正在执行的查询 / 关闭查找条或弹窗 |
| `Cmd / Ctrl + 1 / 2 / 3` | 切换视图：数据工作表 / SQL 工作台 / 表对比 |
| `Cmd / Ctrl + Shift + D` | 切换 Porcelain 浅色 / Slate 深色主题 |
| `Cmd / Ctrl + C` | 复制选区为 TSV（可直接粘贴至电子表格） |

---

## 实测性能与质量基准

在 Apple Silicon `arm64`（8 核 / 8 GiB 内存，DuckDB `memory_limit=2.7 GiB` + 独立磁盘溢出目录，离线气隙模式）下实测：

| 指标项 | 实测结果 |
|---|---|
| 5,000,000 行测试集生成 | `297.6 ms` |
| 500 万行中段分页（`OFFSET 2,500,000 LIMIT 200` + `COUNT(*)`） | `1.81 ms` |
| 500 万行尾段分页（`OFFSET 4,999,800 LIMIT 200`） | `1.56 ms` |
| 500 万行 4 列迷你画像（16 分箱 + Top-6） | `180.0 ms` |
| 500 万行 4 步 CTE 流水线（筛选 + 汇总 + 组内占比窗口 + 排序） | `48.4 ms` |
| 重查询异步取消延迟（`QueryHandle::cancel()` → `Connection::Interrupt()`） | `0.095 ms` |
| 全量测试通过率（10 项 CTest，含单元、端到端、UI 冒烟与合规审计） | **10 / 10 通过（401,889 项断言 0 失败，0 编译警告）** |
