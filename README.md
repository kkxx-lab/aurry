# Aurry — 通用离线关系型桌面数据分析工作室

**Aurry v5** 是一款基于 **纯 C++26 + Qt 6.8.3 Widgets + 静态链接 DuckDB 2.0.1（`duckdb_static`）** 打造的通用关系型桌面数据分析工作室，专为 100% 离线与内网气隙环境下的高密度数据处理而设计。界面采用 **Alabaster-Zinc & Obsidian Ink + Cobalt-Iris** OKLCH 精密工业色彩体系，坚持**左上角 BrandMark 绝对主权**与**全界面 18 处零彩色装饰边条工艺**；核心能力严格遵循**正交最小完备核**——以最少、可自由组合的通用数据分析原语，完整覆盖从多格式接入、非破坏性流水线加工、非模态交互探索到 SQL 深度分析与结果导出的本地闭环。

- **100% 静态离线与气隙纯净**：零 Python、零 WebEngine、零 QtNetwork、零 `libcurl`、零外置 `libduckdb.dylib`；静态内嵌 DuckDB 2.0.1 核心与 5 项离线扩展（`parquet` / `json` / `icu` / `core_functions` / `autocomplete`），内嵌 SIL OFL 1.1 **Stack C 字体栈**（`Inter` + `IBM Plex Sans SC` + `JetBrains Mono`）与 Qt 简体中文翻译资源，运行期**零临时磁盘 PNG 写入**；不内置任何垂直行业规则或预设模板。
- **现代高质感 UI 与零彩条精密工艺**：
  - **Alabaster-Zinc & Obsidian Ink + Cobalt-Iris**：基于 OKLCH 恒定色相精密校准的冷静明朗浅色（`#F4F5F7 / #FFFFFF`）与深邃黑曜深色（`#0D0E11 / #15171C`），以克制的高饱和主强调色 Cobalt-Iris（`#2E5BFF / #6B8AFF`）仅用于真实焦点与核心动作。
  - **TopBar 1C 左上角 Logo 绝对主权**：`44px` 零漂移对称顶栏最左上角始终归属双菱镜几何 `BrandMark` 标识与产品名，紧邻其右为精致微分割线与侧栏切换开关；全界面清除所有 2px–3px 彩色边框/左竖条/顶条装饰（涵盖表头排序指示、筛选嵌套分组、对比视图、命令面板、列画像高频条、导入保护胶囊与 Sonner 悬浮轻提示），统一改用纯净表面层级、微圆角胶囊与排版字重表达状态。
  - **六层非模态交互架构**：`src/ui/` 零阻塞式 `QMessageBox` / `QInputDialog` / `std::thread`；所有步骤编辑支持在右侧 `480px` **非模态步骤编辑抽屉**与实时虚拟网格并排工作（含防抖实时预览），确认/输入使用锚定浮层（`AurryPopover`），目录与标签页支持原位行内改名（`beginInlineEdit`），操作反馈与撤销使用画布底部居中悬浮吐司（`AurryToastHost`）。
- **DuckDB 2.0.1 向量化引擎与千万级行流畅体验**：
  - **四泳道异步执行 + `__aurry_memo` 前缀物化缓存**：`Interactive / Prefetch / Profile / Export` 四泳道独立调度与前缀批量取消（`cancel_prefix()`），流水线中间重算节点自动物化至内存库 `__aurry_memo`，交互响应毫秒级直达。
  - **实时进度遥测与毫秒中断**：通过 `duckdb::Connection::GetQueryProgress()` 驱动底栏真实百分比进度反馈与 `duckdb_memory()` 内存监测，`Esc` 触发 `duckdb::Connection::Interrupt()` 亚毫秒级取消。
  - **自适应精准/草图列画像**：`<500K` 行采用单扫精确统计，`>=500K` 行自动切换 `APPROX_COUNT_DISTINCT`（HLL）、`APPROX_QUANTILE`（T-Digest）与 `APPROX_TOP_K` 并在界面诚实标注 `≈` 前缀；唯一连续数值/日期列自动呈现真实 Top-3 最高/最低极值速览。
  - **C++26 / Qt 6.8.3 零分配虚拟网格**：采用 SWR 双缓冲分页模型与预格式化 `FormattedPageSlot[r, c]`（滚屏 `paint()` 阶段零堆分配、零格式重算）、`QPixmapCache` 图标缓存、`UiChannelScope` 代际守卫跨线程封送以及磁盘溢出（Out-of-Core Spilling），流畅承载千万行级数据集并确保长编号与 `DECIMAL` 原样保真。
- **单文件自包含工作区（`.aurrydb`）**：启动即入零摩擦临时工作区，拖放文件或直接 `Cmd/Ctrl+V` 粘贴剪贴板表格即可开始分析；一键保存为单一 `.aurrydb` 文件，持久化托管表、外部链接视图、非破坏步骤流水线、维度层级与多标签 SQL 会话，**源数据文件始终只读、绝不被修改**。

---

## 核心能力体系

### 1. 八大正交零代码 SQL 原语（非破坏性流水线）
每一步操作均确定性编译为带简体中文注释的可读 CTE SQL（`WITH _src AS (...), step_1 AS (...), step_2 AS (...)`），支持每工作表 50 步 `Undo / Redo`、步骤启用/停用、顺序调整、时间旅行预览任意中间节点、一键分支为新工作表或送入 SQL 工作台继续编辑：

| # | 原语 | 核心能力 |
|---|---|---|
| 1 | **列管理与清洗** | 选列、重排、重命名、隐藏、安全类型转换（`TRY_CAST`，含智能数值清洗与日期格式解析）、空值填充、首尾去空白、正则替换（`REGEXP_REPLACE`）、按分隔符拆列、大小写转换（JSON 路径提取与复杂正则提取由派生表达式列或 SQL 工作台承接） |
| 2 | **条件筛选** | 任意嵌套 `AND / OR / NOT` 逻辑条件树（`R=8px` 中性嵌套卡片与轻量化 `NOT / Col / Aa` 微胶囊）；20 种运算符（等于/不等/比较/区间/包含/前后缀/正则/空值/空白/列间对比 `Col`/区分大小写 `Aa`），支持**锚定浮层批量粘贴 `IN / NOT IN` 列表** |
| 3 | **派生与窗口计算** | 表达式计算、内嵌栈页可视化 `CASE WHEN` 分支构造器、15+ 窗口函数与**可视化窗口帧（全分区 / 累计至当前行 / `ROWS BETWEEN` 滑动行数帧：滑动均值、滑动累计、组内占比、`ROW_NUMBER` / `RANK` / `DENSE_RANK` / `NTILE` / `LAG`·`LEAD` / 首尾值；完整 `RANGE` / `GROUPS` 归自定义 SQL）** |
| 4 | **分组汇总与透视** | 11 种聚合指标（`COUNT(*)` / 非空计数 / 去重计数 / 求和 / 均值 / 中位数 / 极值 / 标准差 / 分位数 / `STRING_AGG`）、内嵌栈页 `HAVING` 后筛选、**三态分组模式（标准分组 / `ROLLUP` 层级小计 / `CUBE` 全维交叉小计）**、`PIVOT` 透视与 `UNPIVOT` 逆透视 |
| 5 | **多表关联与集合** | `INNER / LEFT / RIGHT / FULL / SEMI / ANTI` 与 **`ASOF LEFT / ASOF INNER` 时序近邻关联**，支持**非等值关联运算符（`=` / `!=` / `<` / `<=` / `>` / `>=` / `IS NOT DISTINCT FROM`）**，内置**异步左/右匹配率与扇出膨胀（1:N / M:N）预检仪表**；`UNION ALL / UNION / INTERSECT / EXCEPT` 集合运算 |
| 6 | **去重、查重与抽样** | 按排序键保留首条/末条去重；重复组隔离或全量打标（附重复次数与组号）；固定随机种子可复现随机/系统/分层抽样 |
| 7 | **排序与切片** | 多列 `ASC / DESC` 与 `NULLS FIRST / LAST`、`LIMIT / OFFSET`、`Top-N / Bottom-N`（与数据网格表头排序微徽章双向锁步同步） |
| 8 | **内联原生 SQL 节点** | 自由编写完整 DuckDB SQL，使用 `_prev` 引用上一步结果或任意已载入数据表/视图 |

### 2. 探索、可视化、SQL 与表对比全闭环
1. **交互式多级钻取与上卷**：任意聚合单元格双击或右键一键**穿透明细（Drill-Through）**；支持自定义多列维度层级（如 `L1 → L2 → L3`）与日期层级（`年 → 季 → 月 → 日`）双击逐级下钻、`34px` 平面化 `DrillBar` 面包屑一键上卷与时间旅行分支。
2. **内联列画像表头与三标签检查器**：`62px` 自定义 `QPainter` 列头呈现纯净 12 柱迷你分布图（数值直方图 / 分类堆叠条 / 完整度指示）、无边框类型标签与 `14×14` 排序微徽章；右侧统一检查器集成 **步骤（零空白时间线 + CTE 预览）｜ SQL ｜ 画像** 三标签，点击列头分布区即时展开完整列画像（共轴 20 柱直方图 + Tufte 箱线图、统一精度分位数矩阵、唯一连续列真实极值速览及 Top-20 高频值一键筛选）。
3. **高密度虚拟数据网格**：`34px` 呼吸行高、冻结列联动滚动、鼠标拖拽选区悬浮统计胶囊（`SelectionHudPill`，跨未缓冲页自动异步精确升级）、右键快捷筛选/排除/粘贴 `IN`/TSV 复制、长文本与 JSON 路由至右侧统一槽位、网格内查找条（`Cmd/Ctrl+F` 支持全表异步精确计数）。
4. **轻量原生探索性图表**：纯 `QPainter` 高清绘制柱状图、折线图、散点图（含 OLS 趋势线）与箱线图；自然语言交互标题点击切换轴与聚合、支持点击图元原位反向下钻筛选、单次原子查询零闪烁、一键导出 `2× PNG`。
5. **通用双表对比（Table Diff）**：`40px` 紧凑命令条 + `34px` 紧凑对比列头 + 单行瑞士账簿 KPI 汇总带，后端内置宽表 `HASH(...)` 高速变更检测编译器，支持锚定多选比较列浮层、数值容差、忽略空白/大小写、合并对照/并排双列视图及差异结果直出。
6. **多标签 SQL 工作台**：内置 DuckDB 2.0.1 原生 `sql_auto_complete()` 智能补全弹窗、SQL 语法高亮与目录表名双击插入、多语句执行、全局底栏统一 `Esc` 真实中断与进度条、`EXPLAIN ANALYZE` 精简折叠中文耗时瀑布、`$var` 参数绑定、一键保存结果为视图或转入零代码分析工作表。

### 3. 全离线多格式接入与单遍流式导出
- **接入模式**：支持**外部零拷贝链接视图**（Parquet / UTF-8 CSV / JSON 毫秒级直连）、**托管流式入库**（写入 `.aurrydb`）以及**欢迎页剪贴板粘贴（`Cmd/Ctrl+V`）即时解析入表**；导入向导精简为 3 层清透平面（`44px` 文件身份与长编码保护胶囊栏 → 宽幅自适应预览网格 → 精简目标配置栏）。
- **接入格式**：
  - `CSV / TSV / TXT`：自动检测 `UTF-8 / UTF-8-BOM / UTF-16 / GB18030 / GBK`（基于原生 `iconv` 流式无损转码）、自动嗅探分隔符与前导说明行、自动对前导零与 `>=15` 位长编号锁定 `VARCHAR` 保真。
  - `Excel (.xlsx)`：纯 C++26 + `zlib` 离线 ZIP/OOXML 解析器，支持**多工作表勾选批量导入、按工作表分别建表或纵向合并并注入 `_source_sheet` 来源列**、共享字符串与长编号保真。
  - `Parquet`、`JSON / NDJSON`、`SQLite (.sqlite/.db)`（多表勾选与原生只读流式入库）、`DuckDB (.duckdb/.aurrydb)`、以及**DuckDB 原生多文件并行批量合并**（支持合并或分表导入，自动注入 `_source_file`）。
- **导出格式**：`CSV (UTF-8-BOM / GBK)`、**单遍 `O(N)` 恒定内存流式 `XLSX` 写入器**（纯 C++26 + `zlib` 零内存膨胀）、`Parquet`、`JSON / NDJSON`、以及带完整中文注释的可复现 `.sql` CTE 脚本；导出完成后投递非阻塞轻提示并支持一键打开目标目录。

---

## 系统架构与设计规范

模块按严格无环 DAG 分层，详细架构契约与 v5 集体架构/视觉决策见 [`docs/architecture.md`](docs/architecture.md) 与 [`docs/v5_collective_decision.md`](docs/v5_collective_decision.md)。

```text
aurry_core        (纯 C++26 STL 共享契约层: Result<T> / 保序 JSON / sql_utils 共享引号与转义 / 编译器提示 / 抽象接口)
   ▲
   ├── aurry_pipeline   (8 大原语确定性 CTE SQL 编译器 / ASOF·非等值 Join / CUBE·ROLLUP / 窗口帧 / 宽表 HASH Diff / 钻取 / JSON 编解码)
   ├── aurry_engine     (静态 DuckDB 2.0.1 四泳道执行器 / __aurry_memo 缓存 / GetQueryProgress / sql_auto_complete / 自适应 HLL·T-Digest 画像 / .aurrydb 存储)
   ├── aurry_ingest     (GBK·GB18030·UTF-16 转码 / CSV 嗅探 / 多 Sheet XLSX 解析 / 原生多文件合并 / 单遍 O(N) 流式 XLSX 导出 / 剪贴板 / SQLite)
   ├── aurry_ui_grid    (Alabaster-Zinc & Obsidian Ink OKLCH 主题 / Stack C 字体 / QPixmapCache 图标 / UiChannelScope / SWR 零分配虚拟网格 / 迷你画像表头 / 原生图表)
   └── aurry_ui_studio  (TopBar 1C Logo 主权顶栏 / 流水线丝带 / 8 双宿主实时预览步骤编辑器 / sql_auto_complete SQL 工作台 / 表对比 / 3 层导入导出向导 / 命令面板)
          ▲
       aurry            (原生桌面可执行程序: src/app/main.cpp，内嵌字体与 zh_CN 翻译，支持 deploy_portable 便携打包)
```

---

## 编译、测试、便携打包与运行

### 环境要求（macOS arm64 已验证）
- **编译器**：Apple Clang 16.0+（`-std=c++26 -Wall -Wextra -Wpedantic`）
- **构建工具**：CMake 3.28+、Ninja
- **原生依赖**：Qt 6.8.3（`Core`, `Gui`, `Widgets`, `Concurrent`, `Svg`, `SvgWidgets`, `Test`）、静态 `libduckdb_static.a` 2.0.1（5 离线扩展内嵌）、系统 `zlib` / `iconv` / `sqlite3`

### 构建、验证与运行
```bash
# 1. Release 配置与构建（自动静态链接 duckdb_static 并内嵌 Stack C 字体与中文翻译）
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build

# 2. 运行全部 11 项单元、C++26/Qt6 零分配契约、端到端集成、UI 不变量与气隙合规审计测试（支持无头离屏执行）
ctest --test-dir build --output-on-failure

# 3. 静态与二进制气隙合规审查（校验零 libduckdb.dylib / Python / WebEngine / QtNetwork / libcurl）
bash tests/integration/verify_constraints.sh

# 4. 可选：构建自包含离线便携包
cmake --build build --target deploy_portable

# 5. 启动 Aurry（零摩擦临时工作区）或直接打开指定 .aurrydb 工程
./build/aurry
./build/aurry /path/to/project.aurrydb
```

---

## 快捷键速查

| 快捷键（macOS / Windows·Linux） | 功能 |
|---|---|
| `Cmd / Ctrl + K` | 打开全局模糊命令面板（Tier 4 中性墨幕布） |
| `Cmd / Ctrl + B` | 展开 / 收起左侧数据目录 |
| `Cmd / Ctrl + \` | 展开 / 收起右侧三标签检查器（步骤 / SQL / 画像） |
| `Cmd / Ctrl + G` | 展开 / 收起底部探索性图表 |
| `Cmd / Ctrl + O` | 打开 `.aurrydb` 工程文件 |
| `Cmd / Ctrl + S` / `Cmd / Ctrl + Shift + S` | 保存 / 另存为 `.aurrydb` 工程文件 |
| `Cmd / Ctrl + I` | 打开多格式数据导入向导 |
| `Cmd / Ctrl + E` | 导出当前视图结果或 `.sql` 脚本 |
| `Cmd / Ctrl + Z` / `Cmd / Ctrl + Shift + Z` | 分析工作表 50 步撤销 / 重做 |
| `Cmd / Ctrl + F` | 打开数据网格、SQL 结果或表对比查找条 |
| `Cmd / Ctrl + Enter` | 应用右侧步骤编辑抽屉 / 执行 SQL 工作台当前语句 |
| `F2` | 原位重命名左侧目录工作表 |
| `Esc` | 关闭当前抽屉或浮层 / 中断任意模式正在执行的查询 |
| `Cmd / Ctrl + 1 / 2 / 3` | 切换视图：数据分析 / SQL 工作台 / 表对比 |
| `Cmd / Ctrl + Shift + D` | 切换 *Alabaster-Zinc* 浅色 / *Obsidian Ink* 深色外观 |
| `Cmd / Ctrl + C` / `Cmd / Ctrl + V` | 复制选区为 TSV / 欢迎页直接粘贴表格数据建表 |

---

## 实测性能与质量基准

在 Apple Silicon `arm64`（8 核 / 8 GiB 内存，静态 DuckDB 2.0.1 `memory_limit=2.7 GiB` + 独立磁盘溢出目录，离线气隙模式）下实测：

| 指标项 | 实测结果 |
|---|---|
| 5,000,000 行测试集生成 | `297.6 ms` |
| 500 万行中段分页（`OFFSET 2,500,000 LIMIT 200` + `COUNT(*)`） | `1.81 ms` |
| 500 万行尾段分页（`OFFSET 4,999,800 LIMIT 200`） | `1.56 ms` |
| 500 万行 4 列自适应迷你画像（HLL + 单扫原生 `HISTOGRAM` + Top-6） | `< 180 ms` |
| 500 万行 4 步 CTE 流水线（筛选 + 汇总 + 组内占比窗口 + 排序） | `48.4 ms` |
| 重查询异步取消延迟（`QueryHandle::cancel()` → `Connection::Interrupt()`） | `0.095 ms` |
| 编译器、Qt 运行时与源码洁净度（`-std=c++26 -Wall -Wextra -Wpedantic`） | **0 编译警告 · 0 Qt QSS 警告 · `src/ui/` 0 `std::thread` / 0 系统弹窗** |
| 全量测试通过率（11 项 CTest，含 `test_cpp26_qt6`、`test_ui_grid`、`test_ui_studio` 457/457、端到端冒烟与气隙合规审计） | **11 / 11 通过（0 失败）** |
