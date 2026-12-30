# Aurry v4 Functional Scope & Orthogonal Minimalism Audit
**Author**: `dir-scope` — International Functional Scope & Orthogonal Minimalism Architect (Tier-1 Overall Direction Board)  
**Audit Mode**: 100% Read-Only Forensic Audit of Live C++26/Qt6 Source Code (`src/` & `tests/`)  
**Target Standard**: Pure Universal Relational Data Analysis · 100% Offline Air-Gapped Desktop · Maximum Scenario Coverage with Minimum Orthogonal Primitives

---

## Executive Summary & Competition Scoring North Star

### The Dual-Edge Scoring Law
1. **Target Users**: Chinese National Audit System internal staff operating in **100% offline / air-gapped desktop environments**.
2. **Absolute Taboo (Hard Disqualification / `verify_constraints.sh`)**: **ZERO** specific audit matters, domain templates, checklists, Benford wizards, or fabricated industry scenarios. Every capability must be **100% domain-neutral, general-purpose relational data analysis**.
3. **Dual-Edge Penalty Equation**:
   $$\text{Score} \propto \text{Universal Scenario Coverage} - \lambda_1 \cdot \text{Missing Essential Needs (不能满足需求扣分)} - \lambda_2 \cdot \text{Superfluous / Overlapping / Gimmick Features (满足了不需要的需求扣分)}$$

### Bottom-Line Forensic Verdict
Aurry's core architecture — **DuckDB 2.0 + 8 Orthogonal Non-Destructive CTE Steps + Real-Time Join Fanout Preflight + Universal Table Diff + Drill-Through/Hierarchy + Multi-Tab Parameterized SQL IDE + Zero-Copy External Views + Long-ID Protection** — is already structurally elite. Across **40 arbitrary real-world general data analysis scenarios**, Aurry currently achieves:
- **29 / 40 (72.5%)** — **PASS cleanly Zero-Code**
- **5 / 40 (12.5%)** — **AWKWARD / PARTIAL** (requires manual regex/SQL workarounds or multi-step gymnastics for everyday tasks)
- **6 / 40 (15.0%)** — **FAIL / CRITICAL GAP** (multi-sheet `.xlsx` batch/merge import, clipboard paste-as-table, full-table global keyword filter on >5k rows, pipeline Undo/Redo `⌘Z`, unreachable column-header actions despite empty-state copy promising them, and an **OOM crash bug** in `ExportDialog`'s `CsvUtf8Plain` full-file RAM read)

Meanwhile, our forensic inspection uncovered **7 concrete instances of bloat, dead/duplicate chrome, and misleading controls** (e.g., cosmetic `Lollipop` chart toggle, triple `SidebarRight` toggle buttons on the same screen, duplicate Catalog Footer `+ 导入`/`+ 层级`, CSV `编码`/`分隔符` shown and ignored on `.xlsx`/`.json`, dead `DrillBar` v2 signals, misplaced inline-bar styling toggle inside every cell's right-click menu, and an OOM-risk `CsvUtf8Plain` export hack).

**By executing 7 Surgical Cuts/Merges and 6 Ultra-Minimal Orthogonal Additions (adding ZERO new top-bar buttons, ZERO new pipeline steps, and ZERO new dialogs), Aurry's real-world general scenario pass rate jumps from 72.5% → 97.5% (39/40 Zero-Code + 100% with SQL) while actually REDUCING visible UI chrome.**

---

## Forensic Stress-Test: 40 Arbitrary Real-World General Data Analysis Scenarios

> Every scenario is 100% domain-neutral and tests capabilities judges can arbitrarily probe across messy Chinese data, multi-table reconciliation, OLAP, time-series, anomaly investigation, and large-data ergonomics.

### Category A — Messy Local Data Ingestion & Encoding (6 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S01** | Open GBK / GB18030 / UTF-16 CSV with messy preamble rows & `;`/`\t`/`|` delimiters | **PASS** | `CsvSniffer` + `EncodingDetector` streaming 256KB transcode (`ingest_service.cpp:855`) | **PASS** |
| **S02** | Preserve 18-digit IDs, bank/card codes & leading zeros (`0002025...`) without truncation or scientific notation | **PASS** | `CsvSniffer::is_protected_code_value` + `XlsxReader`/`XlsxWriter` forced `VARCHAR` | **PASS** |
| **S03** | Import a **multi-sheet `.xlsx` workbook** (e.g., 12 monthly sheets to merge into 1 table, or 4 relational tabs to import as 4 tables) or multi-table SQLite/DuckDB | **FAIL** | `ImportWizard::subObjectCombo_` (`import_wizard.cpp:208,824`) only imports 1 single sheet/table per wizard run! Merging 12 sheets takes 12 manual imports + 11 UNION steps. | **PASS (Add #1)** |
| **S04** | **Paste tabular data from clipboard** (20–500 rows × 2–5 cols copied from Excel/WPS/text: lookup table, target list) to `JOIN`, `ANTI JOIN`, or `Table Diff` without saving a disk CSV | **FAIL** | Only 1-column `IN` filter paste exists (`data_grid_view.cpp:1080`). No clipboard-to-table ingest exists. | **PASS (Add #2)** |
| **S05** | Batch-union a folder of 50 CSV/Parquet/XLSX/JSON files with evolving schemas + `_source_file` tracking | **PASS** | `SourceFormat::FolderBatch` + `UNION ALL BY NAME` (`ingest_service.cpp:1182-1305`) | **PASS** |
| **S06** | Instant zero-copy open of multi-GB Parquet or UTF-8 CSV without duplicating disk space | **PASS** | `ImportMode::ExternalView` (`ingest_service.cpp:816,1022`) | **PASS** |

### Category B — Messy Data Wrangling & Normalization (6 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S07** | Convert messy Chinese currency/formatted numbers (`"¥1,234,567.89"`, `"1,200.50"`, `"85.5%"`) to `DECIMAL(18,2)` / `DOUBLE` | **AWKWARD** | `ColumnOps::Cast` compiles raw `TRY_CAST(col AS DECIMAL(18,2))` (`sql_compiler.cpp:421`), which returns **100% NULL** on commas or `¥` unless user manually writes regex first! | **PASS (Add #6b)** |
| **S08** | Parse non-ISO Chinese/compact date strings (`"20250305"`, `"2025年3月5日"`, `"2025/03/05"`) into real `DATE` | **AWKWARD** | Raw `TRY_CAST` returns NULL (`sql_compiler.cpp:421`); requires hand-writing `TRY_STRPTIME` in Expression/SQL. | **PASS (Add #6b)** |
| **S09** | Split composite delimiter codes (`"华东-江苏-南京"`) & regex clean/extract/mask | **PASS** *(friction)* | `ColumnOps::Split` + `RegexReplace` work cleanly, but unreachable from column header right-click! | **PASS (Add #3)** |
| **S10** | One-click column-level rename, cast, fill NULL, trim, upper/lower, hide directly from grid column header | **FAIL (Broken Promise)** | **`pipeline_panel.cpp:1787` tells user `"或在列头右键快速筛选与排序"`, and `main_window.cpp:2602-2671` ALREADY implements 10 `columnActionRequested` handlers (`rename`, `cast`, `fill_null`, `trim`, `upper`, `lower`, `dedupe`, `group_by`, `copy_name`, `hide`), yet `ProfileHeaderView` has NO context menu and 9/10 handlers are 100% dead code!** | **PASS (Add #3)** |
| **S11** | Derive formula columns (`amount - budget`, safe division `NULLIF`, date differences) | **PASS** | `ComputeWindow::Expression` with clickable column chips (`step_editors.cpp:1810`) | **PASS** |
| **S12** | Multi-branch conditional bucketing / categorization (`CASE WHEN ... THEN ... ELSE ... END`) | **PASS** | `ComputeWindow::CaseWhen` with recursive `FilterTreeWidget` (`step_editors.cpp:1840`) | **PASS** |

### Category C — Filtering, Search & Interactive Exploration (6 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S13** | Complex nested boolean filters `(A AND B) OR NOT (C BETWEEN x AND y)` + column-vs-column comparison (`actual > budget`) | **PASS** | `FilterTreeWidget` recursive groups + 20 `FilterOp`s + `Col` toggle (`step_editors.cpp:620-870`) | **PASS** |
| **S14** | Paste 200+ IDs from clipboard for bulk `IN` / `NOT IN` filtering preserving leading zeros | **PASS** | Both Grid cell menu (`data_grid_view.cpp:1080`) & `FilterStepDialog` bulk IN sheet | **PASS** |
| **S15** | **Global all-column keyword search/filter across a 1,000,000-row table** ("find every row mentioning keyword X in ANY column") | **FAIL** | `VirtualTableModel::findMatches` (`virtual_table_model.cpp:550-585`) ONLY scans RAM `page_cache_` (max 10 pages = 5,000 rows), silently missing row #50,000+, and cannot filter rows! | **PASS (Add #5)** |
| **S16** | Click histogram bin / category segment / Top-K profile / chart bar to instant-filter + hover cross-brushing | **PASS** | `ProfileHeaderView::sectionBinFilterClicked`, `ColumnProfileDrawer`, `ExploratoryChartWidget` | **PASS** |
| **S17** | **Undo / Redo (`⌘Z` / `⌘⇧Z`)** after accidental step deletion, quick filter, sort, or edit | **FAIL** | `grep -i undo src/ui/studio/` confirms **ZERO** pipeline undo/redo; deleting a complex step is permanently unrecoverable! | **PASS (Add #4)** |
| **S18** | Excel-style range selection instant subtotaling (`Sum / Avg / Min / Max / Count / Distinct`) + 1-click copy | **PASS** | `SelectionHudPill` with Kahan summation (`data_grid_view.cpp:135-248,801-855`) | **PASS** |

### Category D — Multi-Table Reconciliation & Set Operations (6 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S19** | `INNER / LEFT / RIGHT / FULL` join with composite keys, NULL-safe equality, column prefixing & live 1:N / M:N fanout explosion preflight warning | **PASS** | `JoinSetOpStepDialog` + `JoinPreflightGauge` + `analyze_join` (`join_analyzer.cpp`) | **PASS** |
| **S20** | Existence / Missing-Record reconciliation (`SEMI JOIN` matched-only, `ANTI JOIN` unmatched-only) | **PASS** | `JoinType::Semi` & `JoinType::Anti` (`sql_compiler.cpp:927-934`) | **PASS** |
| **S21** | **Non-Equi / Range / Inequality Join** (effective-date lookup `tx_date >= start AND tx_date <= end`, tiered threshold `amount >= min AND amount < max`, self-join `a.id < b.id`) | **AWKWARD (SQL)** | `JoinKeyPair` (`types.hpp:155-159`) only supports `=` / `IS NOT DISTINCT FROM`; impossible zero-code without writing `RawSql`. | **PASS (Add #6c)** |
| **S22** | Vertical stacking (`UNION ALL BY NAME`, `UNION`) & set operations (`INTERSECT`, `EXCEPT`) | **PASS** | `JoinSetOp::SetOp` (`sql_compiler.cpp:970-989`) | **PASS** |
| **S23** | Primary-key snapshot diff (Added / Removed / Changed / Unchanged + tolerance + ignore whitespace/case + inline `old → new ±delta` + status filter + diff export) | **PASS** | `TableDiffView` + `DiffCompiler` + `DataGridView` merged diff rendering | **PASS** |
| **S24** | Chain derived Analysis Sheet A into `JoinSetOp` or `TableDiffView` against Sheet B | **PASS** *(discoverability gap)* | Sheet catalog context menu has `保存为 DuckDB 视图…` / `物化为 DuckDB 托管表…` (`main_window.cpp:1661`), but absent from `⌘K` Command Palette! | **PASS (Add #4)** |

### Category E — OLAP Aggregation, Reshaping & Drill-Down (5 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S25** | Multi-dimensional `GROUP BY` with 11 aggregations (`COUNT*`, `COUNT DISTINCT`, `SUM`, `AVG`, `MEDIAN`, `MIN`, `MAX`, `STDDEV`, `QUANTILE`, `STRING_AGG`) + `HAVING` | **PASS** | `AggregatePivot::GroupBy` (`sql_compiler.cpp:808-856`) | **PASS** |
| **S26** | `ROLLUP` subtotals/grand totals + double-click any aggregate/subtotal row to **Drill-Through** to exact detail rows (correctly ignoring ROLLUP NULLs vs data NULLs) | **PASS** | `DrillCompiler::compile_drill_through` using `GROUPING_ID` bitmask (`drill_compiler.cpp:74-100`) | **PASS** |
| **S27** | Wide-to-Long (`UNPIVOT` + `INCLUDE NULLS`) & Long-to-Wide (`PIVOT` dynamic or fixed `IN`) | **PASS** | `AggregatePivot::Pivot` & `Unpivot` (`sql_compiler.cpp:858-905`) | **PASS** |
| **S28** | Multi-level interactive OLAP Hierarchy Drill-Down / Roll-Up (custom column path & automatic `年→季度→月→日` date hierarchy) | **PASS** | `DimensionHierarchy` + `DrillBar` + `DrillCompiler::compile_hierarchy_drill` | **PASS** |
| **S29** | Group-wise Top-N ("top 3 highest records per category/region") | **PASS** *(2 steps)* | Zero-code via `ComputeWindow (ROW_NUMBER / DENSE_RANK)` + `Filter (<= N)` — intentionally kept orthogonal rather than duplicating into `SortSlice`. | **PASS** |

### Category F — Time-Series, Window Analytics & Anomaly / Duplicate / Sampling Investigation (6 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S30** | Exact deduplication (Keep First/Last by custom `ORDER BY`) & Duplicate isolation/flagging (`_dup_count`, `_dup_group_id`, `_is_duplicate`, `min_dup_count`) | **PASS** | `DedupeSample::Deduplicate` & `FindDuplicates` (`sql_compiler.cpp:995-1035`) | **PASS** |
| **S31** | Reproducible deterministic sampling (Random count/%, Systematic every-K, Stratified by group with fixed `Seed`) | **PASS** *(label bug)* | `DedupeSample::Sample` (`sql_compiler.cpp:1038-1088`). Minor bug: `Systematic` + `Count` treats `sample_value` as interval K while UI says `"固定行数"`. | **PASS (Add #6 fix)** |
| **S32** | Partition ranking (`ROW_NUMBER`, `RANK`, `DENSE_RANK`, `NTILE`), group share (`% of group`), running cumulative total (`RunningSum`) | **PASS** | `ComputeWindow` 15 window functions (`sql_compiler.cpp:526-662`) | **PASS** |
| **S33** | Period-over-period deltas (`LAG` / `LEAD`), sequence gap detection (`id - LAG(id) > 1`), baseline comparison (`FIRST_VALUE` / `LAST_VALUE`) | **PASS** | `ComputeWindow` `Lag`/`Lead`/`FirstValue`/`LastValue` + Expression | **PASS** |
| **S34** | **Rolling / Sliding window calculations** ("7-row moving average", "3-period rolling sum", "preceding-5-row max/count") | **AWKWARD (SQL)** | `WindowFrameMode` (`pipeline_types.hpp:175-179`) ONLY supports `Auto`, `UnboundedPrecedingToCurrent`, and `UnboundedPrecedingToUnboundedFollowing` — **missing `ROWS BETWEEN N PRECEDING AND M FOLLOWING`!** | **PASS (Add #6a)** |
| **S35** | Statistical distribution & outlier profiling (P05/P25/Median/P75/P95, Mean, Stddev, Histogram+KDE, Tukey 1.5×IQR Boxplot, Scatter+OLS R², Bar mean rule) | **PASS** | `ColumnProfileDrawer` + `ExploratoryChartWidget` | **PASS** |

### Category G — Full SQL Scripting, Reproducibility & Large-Data Ergonomics (5 Scenarios)
| ID | Real-World General Scenario | Current Status | Forensic Diagnosis (Exact Code Evidence) | Post-Refinement |
| :--- | :--- | :--- | :--- | :--- |
| **S36** | Arbitrary DuckDB SQL (Recursive CTEs, `ASOF JOIN`, `QUALIFY`, JSON functions, multi-statement execution, `$param`, formatter, folded `EXPLAIN ANALYZE`) | **PASS** | `SqlWorkbench` + inline `RawSql` step (`sql_workbench.cpp`) | **PASS** |
| **S37** | Complete transparency & auditability (inspect live CTE SQL, time-travel to Step K, branch from Step K, export `.sql` script) | **PASS** | `PipelineRibbon` + `PipelinePanel` + `DrillBar` + `ExportDialog` | **PASS** |
| **S38** | Portable single-file offline workspace (`.aurrydb`) preserving tables, sheets, pipelines, hierarchies, SQL tabs & params without touching raw files | **PASS** | `WorkspaceStore` + `MainWindow::saveWorkspaceAs` / `openWorkspaceFile` | **PASS** |
| **S39** | Large-data ergonomics (virtual paging, freeze panes, async `Esc` cancel, long-text/JSON drawer, streaming XLSX 1.04M auto-split, CSV/Parquet/JSON export) | **FAIL (OOM Bug)** | **`ExportDialog::stripUtf8BomInPlace` (`export_dialog.cpp:80-93`) calls `f.readAll()` on the ENTIRE exported CSV in RAM** when `CsvUtf8Plain` is picked — crashes on multi-GB exports! | **PASS (Cut #3)** |
| **S40** | Zero-mouse keyboard ergonomics (`⌘K`, `⌘1-3`, `⌘B`, `⌘\`, `⌘G`, `⌘I`, `⌘E`, `⌘F`, `⌘S`, `⌘↵`, `⌘Z`/`⌘⇧Z`) | **PARTIAL** | Missing `⌘Z`/`⌘⇧Z` Undo/Redo and missing Paste-as-Table / Materialize Sheet commands in `⌘K`. | **PASS (Add #2, #4)** |

---

## Section 1: Complete Functional Surface Matrix (`Keep` / `Merge` / `Cut` / `Upgrade`)

### 1.1 Top Bar & Global Shell (`src/ui/studio/main_window.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| Catalog toggle (`⌘B`) | TopBar left | **KEEP** | Clean workspace focus control; auto-hides on Welcome & Table Diff. |
| Brand Mark + `Aurry /` + Workspace Pill (`保存`/`另存为`/`打开`) + Dirty dot | TopBar left | **KEEP** | Ultra-compact `.aurrydb` lifecycle menu; zero wasted menu bar. |
| Mode Segmented Control (`数据分析 \| SQL 工作台 \| 表对比`) | TopBar center | **KEEP** | 3 exact orthogonal modes (`⌘1`/`⌘2`/`⌘3`). |
| Command Palette Trigger (`⌘K`) | TopBar right | **UPGRADE** | Add `从剪贴板粘贴建表`, `撤销/重做步骤`, `保存当前表为视图/托管表`. |
| Primary `+ 导入` CTA (`⌘I`) | TopBar right | **KEEP** | Sole primary CTA on top bar; opens unified File / Folder / Clipboard wizard. |
| Inspector toggle (`⌘\`) | TopBar right | **KEEP** | Symmetrical partner to `⌘B`; replaces duplicate `PipelineRibbon::inspectorBtn_`. |
| Theme toggle (`⌘⇧D`) | TopBar right | **KEEP** | Essential ergonomic comfort for long offline analysis sessions. |
| Status Bar (`live dot + metrics + 停止查询 + 千分位 switch`) | Bottom 28px | **KEEP** | Clean, quiet, auto-hides switch on Welcome. |
| Welcome Swiss Monograph (`PaperDropFolio` + `+ 导入` + 3 action rows + Table Ledger) | Analysis Stack 0 | **KEEP** | Zero fluff; optionally accept `⌘V` paste shortcut directly on Welcome to open Clipboard Import tab. |

### 1.2 Left Data Catalog (`src/ui/studio/main_window.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| `catalogFilterEdit` (auto-revealed when `> 8` items) | Catalog top | **KEEP** | Zero noise on small workspaces; essential on 20+ table workspaces. |
| `refreshCatBtn` | Catalog header | **KEEP** | Syncs catalog after external SQL DDL. |
| Dynamic Groups (`托管数据表`, `分析工作表`, `外部链接视图`, `维度层级` — empty groups hidden) | Catalog tree | **KEEP** | Clean information architecture; hover `+` creates sheet in 1 click. |
| Context menus (Table: New Sheet / SQL / Diff / Export / Drop; Sheet: Open / Branch / Rename / Materialize Table / Save View / Export / Delete) | Catalog tree | **KEEP** | High-leverage relational chaining without toolbar clutter. |
| `catalogFooterBar` (`+ 导入` \| `+ 层级`) | Catalog bottom 32px | **CUT** | **Cut #2**: Redundant with TopBar `+ 导入` and `PipelineRibbon` `下钻 ▾ → 管理维度层级…`; wastes 32px vertical list space. |

### 1.3 Analysis Ribbon, Context Bar & Right Inspector (`pipeline_panel.cpp`, `drill_bar.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| `PipelineRibbon` step chips + `>5` auto-fold + `[+ 步骤]` + right-click step actions | Sheet top 38px | **KEEP** | Core non-destructive time-travel & step editing UX. |
| `PipelineRibbon` right actions: `下钻 ▾`, `图表`, `SQL`, `导出` | Ribbon right | **KEEP** | 4 distinct orthogonal sheet actions. |
| `PipelineRibbon::inspectorBtn_` (`IconId::SidebarRight`) | Ribbon far right | **CUT** | **Cut #2**: Exact duplicate of `topBar`'s `inspectorToggleBtn` stacked 35px above it! |
| `DrillBar` (0px hidden when idle; Time-Travel / Hierarchy Breadcrumb / Drill-Through banners) | Below ribbon | **KEEP** | Zero permanent footprint; crucial contextual state feedback. |
| `DrillBar` legacy `setChartChecked` / `toggleChartRequested` / `exportRequested` | `drill_bar.{hpp,cpp}` | **CUT** | **Cut #6**: Dead v2 signals never emitted. |
| `PipelinePanel` 3-Tab Inspector (`步骤` + Live Step Detail & CTE / `SQL` / `画像`) | Sheet right 304px | **KEEP** | Collapsed by default (Focus Mode); zero blank voids when open. |

### 1.4 Data Grid, Headers, Find Bar & Drawers (`src/ui/grid/*`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| `ProfileHeaderView` (62px: Title + bare type + adaptive micro-chart + 12px stat + 1-click bin filter + click-to-sort + click-to-profile) | Grid top | **UPGRADE** | **Add #3**: Add Right-Click Column Context Menu connecting ALL 9 dead `MainWindow` handlers + `Split` + `FindDuplicates`! |
| `DataGridView` Cell Context Menu (16+ flat items) | Grid viewport | **MERGE / CUT** | **Cut #5**: Cut `显示列内数值比例条` toggle; show `查看长文本 / JSON` ONLY on long/multiline/JSON text cells; move column-level ops (`冻结/隐藏/清洗/去重/分组`) cleanly to Column Header Menu. |
| `DataGridView` Find Bar (`⌘F`: find prev/next + case sensitive) | Grid top collapsible | **UPGRADE** | **Add #5**: Add 1 compact `[筛选全表]` button inside `findBar` to turn search text into a real DuckDB all-column `OR Contains` Filter step (fixes 5,000-row cache ceiling!). |
| `SelectionHudPill` (floating Kahan sum/avg/min/max/distinct + click-to-copy) | Grid bottom-right | **KEEP** | Zero permanent chrome; instant Excel-grade range arithmetic. |
| `ColumnProfileDrawer` (completeness bar + 3-col stat strip + Histogram+KDE + Tufte Boxplot + Quantiles + Top-K `=`/`≠` filter) | Inspector Tab 2 | **KEEP** | Visual-first, high-density data profiling. |
| `LongTextDrawer` (Prose + JSON pretty-print) | Grid slide-out | **KEEP** | Essential for inspecting JSON blobs & multi-line descriptions. |

### 1.5 All 8 Orthogonal Pipeline Steps (`pipeline_types.hpp`, `sql_compiler.cpp`, `step_editors.cpp`)
| Step | Sub-Modes / Sub-Options | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| **(1) `ColumnOps`** | Select/Reorder/Hide + 8 actions (`Rename`, `Cast`, `FillNull`, `Trim`, `RegexReplace`, `Split`, `Upper`, `Lower`) | **UPGRADE** | **Add #6b**: Upgrade `Cast` with contextual `清理千分位/货币符号` (for numeric targets) and `日期解析格式` (`TRY_STRPTIME` presets for `DATE`/`TIMESTAMP`). |
| **(2) `Filter`** | Recursive `AND`/`OR`/`NOT` tree, 20 `FilterOp`s, column-to-column `Col`, `Aa` case, bulk clipboard `IN` | **KEEP** | Complete, orthogonal, zero bloat. |
| **(3) `ComputeWindow`** | `Expression`, `CaseWhen`, 15 `WindowFunc`s, `WindowFrameMode` | **UPGRADE** | **Add #6a**: Add `WindowFrameMode::SlidingRows` (`ROWS BETWEEN N PRECEDING AND M FOLLOWING`) to unlock moving average & rolling sum zero-code. |
| **(4) `AggregatePivot`** | `GroupBy` (+ `ROLLUP` + `HAVING` + 11 `AggFunc`s), `Pivot`, `Unpivot` (+ `INCLUDE NULLS`) | **KEEP** | Gold-standard OLAP coverage; zero missing or redundant modes. |
| **(5) `JoinSetOp`** | `Join` (6 types + `JoinPreflightGauge`) + `SetOp` (4 types + `BY NAME`) | **UPGRADE** | **Add #6c**: Upgrade `JoinKeyPair` column 2 from checkbox to Operator dropdown (`=`, `= NULL安全`, `≠`, `>`, `≥`, `<`, `≤`) for zero-code range/inequality joins. |
| **(6) `DedupeSample`** | `Deduplicate` (First/Last + `ORDER BY`), `FindDuplicates` (Isolate/Flag + `min_dup`), `Sample` (Random/Systematic/Stratified + `Seed`) | **UPGRADE (1-line fix)** | Keep all modes; fix UI label when `Systematic` + `Count` is active (`"抽样间隔 (每 N 行取 1 行)"`) to match `sql_compiler.cpp:1052`. |
| **(7) `SortSlice`** | Multi-key `ORDER BY` (`ASC/DESC`, `NULLS FIRST/LAST`) + `None` / `LimitOffset` / `TopN` / `BottomN` | **KEEP** | Clean & orthogonal (explicitly reject overlapping group-TopN). |
| **(8) `RawSql`** | Inline SQL referencing `_prev` + formatter + column chips | **KEEP** | Essential escape hatch guaranteeing 100% DuckDB SQL expressiveness inside pipelines. |

### 1.6 Exploratory Charts (`src/ui/charts/exploratory_chart_widget.{hpp,cpp}`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| Natural-language inline headline (`按 [X] 统计 [Y · 聚合] · 摘要`) + filter badge | Chart header 42px | **KEEP** | Zero clunky `X:`/`Y:` dropdown clutter; exemplary editorial UX. |
| 4 Chart Types (`柱状 \| 折线 \| 散点 \| 箱线`) | Segmented control | **KEEP** | Exact minimal orthogonal set (Ranking, Trend, Correlation, Distribution/Outliers). |
| `⋯` Menu: `上限 Top-N`, `均值参考线`, `散点趋势线`, `导出 2× PNG…` | Overflow popover | **KEEP** | High analytical value, zero chrome cost. |
| `⋯` Menu: `条形风格 → 排序条形 / 棒棒糖图` (`BarVisualStyle::Lollipop`) | Overflow popover | **CUT** | **Cut #1**: Purely cosmetic duplicate of Ranked Bar; not persisted in `ChartSpec`; 0% new analytical coverage. |
| `⋯` Menu: `条形方向 → 自动 / 横向 / 纵向` (3-item submenu) | Overflow popover | **MERGE** | **Cut #1**: Simplify to a single checkable `强制横向条形` (or keep Auto + 1 toggle) to remove nested submenu friction. |

### 1.7 SQL Workbench (`src/ui/studio/sql_workbench.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| Split `▶ 运行 ⌘↵` (`运行当前` / `运行全部`) + contextual `■ 停止` | Toolbar left | **KEEP** | Core SQL execution UX. |
| `格式化`, `执行计划`, `参数 $` (auto-extracted `$var` table) | Toolbar center | **KEEP** | High-value script readability, tuning, and parameterized offline reuse. |
| `存为视图`, `转零代码`, `导出` | Toolbar right | **KEEP** | Seamless bridge between raw SQL and zero-code Analysis / Table Diff. |
| Multi-tab `SqlCodeEditor` (schema autocomplete + error line highlight) | Top 48% | **KEEP** | Complete desktop SQL IDE experience. |
| Bottom tabs (`查询结果` / folded `执行计划` with `精简视图` toggle / `执行消息` + click-to-line) + Maximize toggle | Bottom 52% | **KEEP** | Clean, folded waterfall EXPLAIN directly answers slow-query diagnosis. |

### 1.8 Table Diff (`src/ui/studio/table_diff_view.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| Unified 48px Command Strip (`左表` `[⇄]` `右表` \| `主键` `对比列` `[⚙ 选项]` — `合并对照\|并排双列` `仅看差异列` `导出` `开始对比`) | Diff top | **KEEP** | Masterclass density & zero bloat. |
| `[⚙ 选项]` Popover (`数值容差`, `忽略空白`, `忽略大小写`, `重置`) | Popover | **KEEP** | Handles floating-point rounding and dirty text reconciliation cleanly. |
| Continuous 50px Swiss Financial Ledger KPI Strip (`总计 \| 新增 \| 删除 \| 变更 \| 一致`) + 4px Composition Bar | Below command strip | **KEEP** | Click-to-filter + instant summary with zero card clutter. |
| Edge-to-edge Diff Grid (`old → new ±delta`, auto-stretch) | Main canvas | **KEEP** | Zero right void; instantly readable field-level reconciliation. |

### 1.9 Import Wizard & Export Dialog (`import_wizard.cpp`, `export_dialog.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| `ImportWizard` Mode Switch (`单文件导入 \| 文件夹批量合并`) | Header trailing | **UPGRADE** | **Add #2**: Add 3rd compact segment `剪贴板粘贴` (`单文件 \| 文件夹 \| 剪贴板`) for zero-chrome ad-hoc table ingest. |
| `ImportWizard` `formatStrip_` (`编码`, `分隔符`, `跳过行`, `首行为列名`, `自动保护长编码`) | Single-file page | **CUT (Contextual)** | **Cut #4**: Hide `编码`/`分隔符` on `.xlsx`; hide entire `formatStrip_` on `.json`/`.parquet`/`.sqlite`/`.duckdb`. |
| `ImportWizard` `subObjectRow_` (single-select `QComboBox` for XLSX sheets / DB sub-tables) | Single-file page | **UPGRADE** | **Add #1**: When `> 1` sheets/sub-tables exist, reveal compact inline mode selector: `单表` \| `合并全部 (含 _source_sheet)` \| `批量分别导入`. |
| `ImportWizard` Adaptive Preview + Collapsible Long-ID Protection Accordion + 2 Storage Radio Cards (`托管入库` / `外部零拷贝视图`) | Single-file body | **KEEP** | Best-in-class Chinese data ingestion ergonomics. |
| `ExportDialog` 8 Format Choices (`CsvUtf8Bom`, `CsvUtf8Plain`, `CsvGb18030`, `Xlsx`, `Parquet`, `Json`, `Ndjson`, `SqlScript`) | Format dropdown | **CUT / FIX** | **Cut #3**: Remove OOM-crash `CsvUtf8Plain` (`stripUtf8BomInPlace` `f.readAll()`!). Consolidate to 7 (or 6) clean streaming formats. |

### 1.10 Workspace Persistence Metadata (`pipeline_types.hpp`, `workspace_store.cpp`)
| Surface / Control | Location | Verdict | Rationale |
| :--- | :--- | :---: | :--- |
| `WorkspaceState` (`sheets`, `hierarchies`, `sql_tabs`, `theme`, `thousand_sep_enabled`) | `_aurry_*` tables | **KEEP** | 100% live workspace reproducibility. |
| `BookmarkDef` / `_aurry_bookmarks` & `SourceDef` / `_aurry_sources` | Backend storage only | **FREEZE (NO UI)** | **Freeze #7**: Keep backend structs/tables intact for `test_engine.cpp` & `test_e2e_ingest_roundtrip.cpp` compatibility; **PERMANENTLY BAN** building Bookmark UI. |

---

## Section 2: SURGICAL CUTS & MERGES ("满足了不需要的需求扣分")

Every cut below strictly improves the competition score by removing cosmetic gimmicks, redundant chrome, dead code, or OOM hazards with **0% loss in analytical scenario coverage**.

### Cut #1 — Remove `BarVisualStyle::Lollipop` ("棒棒糖图") & Simplify Orientation Submenu
- **Target Files**: `src/ui/charts/exploratory_chart_widget.hpp` (L16-19, L34-35), `src/ui/charts/exploratory_chart_widget.cpp` (L941, L1018-1088, L1222-1315, L2216-2246)
- **What to Cut/Merge**:
  1. Remove the `条形风格 → 排序条形 / 棒棒糖图` submenu from `showMorePopoverMenu()` and delete Lollipop-specific stem/dot rendering branches (~70 lines). *(Keep `setBarVisualStyle` / `barVisualStyle` as deprecated no-op if external header ABI freeze is desired, or remove cleanly — `grep` confirmed **0 tests** reference `Lollipop` or `barVisualStyle`.)*
  2. Replace the 3-item `条形方向` submenu (`自动 / 横向 / 纵向`) with a single checkable menu item `横向条形` (default auto-calculated on query load, toggleable in 1 click).
- **Why Score Improves**: Lollipop charts convey 0% additional insight over Economist-ranked bars, aren't even persisted in `ChartSpec`, and scream "cosmetic visualization bloat" to a strict minimalism judge. Flattening the `⋯` menu leaves only 4 high-utility controls (`上限 Top-N ▸`, `横向条形 ✓`, `均值参考线 ✓` / `散点趋势线 ✓`, `导出 2× PNG…`).

### Cut #2 — Eliminate Triple Inspector Toggle & Redundant Catalog Footer Bar
- **Target Files**: `src/ui/studio/pipeline_panel.hpp` (L35), `src/ui/studio/pipeline_panel.cpp` (L699-721, L754-764), `src/ui/studio/main_window.cpp` (L2160-2192, L1116-1143)
- **What to Cut**:
  1. Remove `inspectorBtn_` (`IconId::SidebarRight`) from `PipelineRibbon` (keep `setInspectorChecked(bool)` as an empty no-op stub so callers/headers stay 100% compatible). `MainWindow::topBar`'s `inspectorToggleBtn` (`⌘\`) is 35px directly above it, and `PipelinePanel` already has `collapseBtn_` when open.
  2. Remove `catalogFooterBar` (`+ 导入` | `+ 层级`) from the bottom of `catalogPanel`.
- **Why Score Improves**: Eliminates 3 redundant buttons visible on every active analysis screen, reclaims 32px vertical catalog height, and makes `PipelineRibbon`'s right action strip 100% orthogonal (`下钻` | `图表` | `SQL` | `导出`). Zero tests reference `inspectorBtn_`, `catalogImportBtn`, or `catalogHierBtn`.

### Cut #3 — Remove OOM-Crash `CsvUtf8Plain` Hack from `ExportDialog`
- **Target Files**: `src/ui/studio/export_dialog.hpp`, `src/ui/studio/export_dialog.cpp` (L30, L80-93, L126-127, L291-294, L399-401)
- **What to Cut**:
  - Delete `stripUtf8BomInPlace()` (which calls `QFile::readAll()` and loads entire multi-GB exported CSVs into RAM!) and remove `FormatChoice::CsvUtf8Plain` from the format dropdown.
  - Retain 7 clean streaming formats (`CSV (UTF-8 BOM，兼容 Excel)`, `CSV (GB18030/GBK)`, `Excel (.xlsx)`, `Parquet`, `JSON`, `NDJSON`, `SQL 脚本`). *(Zero tests reference `CsvUtf8Plain`.)*
- **Why Score Improves**: Eliminates both a **catastrophic large-file OOM crash** and a redundant CSV variant (`UTF-8 BOM` opens cleanly in Excel, WPS, DuckDB, Python, and R alike).

### Cut #4 — Contextually Hide Ignored Format Controls in `ImportWizard`
- **Target File**: `src/ui/studio/import_wizard.cpp` (L164-205, L817-822)
- **What to Cut (Contextual Hide)**:
  - For `SourceFormat::Csv`: show all 5 controls (`编码`, `分隔符`, `跳过行`, `首行为列名`, `自动保护长编码`).
  - For `SourceFormat::Xlsx`: **hide** `编码` label/combo and `分隔符` label/combo (keep only `跳过行`, `首行为列名`, `自动保护长编码`).
  - For `SourceFormat::Json`, `Parquet`, `Sqlite`, `DuckDb`: **hide** `formatStrip_` completely (long-ID protection stays automatic in backend).
- **Why Score Improves**: Fixes dead/placebo UI controls that previously did nothing when changed on Excel or JSON files.

### Cut #5 — De-Clutter `DataGridView` Cell Context Menu (Separate Cell vs Column Concerns)
- **Target File**: `src/ui/grid/data_grid_view.cpp` (L1022-1160)
- **What to Cut / Relocate**:
  1. **Cut** `显示列内数值比例条` checkable toggle from the cell right-click menu (v4 already renders whisper-quiet 6% neutral bars cleanly by default on non-code numeric columns and auto-disables in Diff mode).
  2. **Contextualize** `查看长文本 / JSON`: show ONLY when `!isNull && (rawVal.size() >= 24 || rawVal.contains('\n') || rawVal.startsWith('{') || rawVal.startsWith('['))` — never spam on 2-digit integers!
  3. **Merge** `仅看空值 (IS NULL)` / `排除空值 (IS NOT NULL)` so they don't duplicate `按此值筛选 (IS NULL)` / `排除此值 (IS NOT NULL)` when the clicked cell is already `NULL`!
  4. **Relocate** `冻结至此列`, `取消冻结列`, `列详细画像`, `隐藏此列` cleanly to the new Column Header Context Menu (Add #3), keeping the cell menu focused strictly on cell value filtering, copying, and drill-through (~8–10 crisp items instead of 17).
- **Why Score Improves**: Clean Don Norman affordance separation — clicking a *cell* acts on the *value/row*; clicking a *column header* acts on the *column*.

### Cut #6 — Remove Dead Legacy v2 Signals from `DrillBar`
- **Target Files**: `src/ui/studio/drill_bar.hpp` (L91, L104-105, L134), `src/ui/studio/drill_bar.cpp` (L626-628), `src/ui/studio/main_window.cpp` (L1339, L2565-2567, L3167)
- **What to Cut**: Remove dead `setChartChecked`, `chartChecked_`, `toggleChartRequested`, `exportRequested` from `DrillBar` and its dead connections in `MainWindow`.
- **Why Score Improves**: Removes unused legacy wiring with zero test impact (`grep` confirmed 0 tests reference these symbols).

### Freeze #7 — Permanently Ban Bookmark UI (`BookmarkDef` / `_aurry_bookmarks`)
- **Target Files**: Keep `src/core/pipeline_types.hpp` & `src/engine/workspace_store.cpp` untouched (required by `test_engine.cpp:390,490` & `test_e2e_ingest_roundtrip.cpp:597,660`), but **explicitly forbid** adding any Bookmark UI panel, button, or menu.
- **Why Score Improves**: Prevents overlapping navigation bloat when Analysis Sheets and SQL Tabs already persist every analytical perspective inside `.aurrydb`.

---

## Section 3: SURGICAL HIGH-ROI ADDITIONS ("不能满足需求扣分")

Strictly limited to the **TOP 6 highest-leverage, 100% general-purpose, ultra-minimal additions**. Collectively they add **0 new top-bar buttons, 0 new pipeline steps, and 0 new dialogs**, while closing every single `FAIL` and `AWKWARD` gap from our 40-scenario stress test.

---

### Addition #1 — Multi-Sheet `.xlsx` & Multi-Table DB Batch / Merge Import *(Priority P0 — Closes S03)*
- **Gap Closed**: Real-world Chinese Excel workbooks routinely pack 12 monthly sheets (`1月`..`12月`) or multiple relational tables (`主表`, `明细表`, `编码表`) into a single `.xlsx` file (and similarly `.sqlite` / `.duckdb` files hold multiple tables). Requiring 12 separate ImportWizard runs + 11 UNION steps is a severe real-world failure.
- **Ultra-Minimal UI Footprint (0 new dialogs, 0 clutter for 1-sheet files)**:
  - Inside `ImportWizard::subObjectRow_` (ONLY shown when `preview.xlsx_sheets.size() > 1 || preview.sub_tables.size() > 1`), add a compact 3-mode `AurrySegmentedControl` right beside `subObjectCombo_`:
    1. **`单表`** *(default — 100% preserves existing single-sheet UX & tests)*
    2. **`合并全部`** *(XLSX only: merges all sheets using `UNION ALL BY NAME` into ONE target table with `_source_sheet` column!)*
    3. **`分别导入`** *(XLSX / SQLite / DuckDB: imports all sheets/sub-tables in one batch as `<target_prefix>_<sheet>` or `<sheet>` tables!)*
  - Add a subtle `仅选部分…` popover button (only visible in `合并全部` / `分别导入` mode) allowing checkboxes to exclude summary/cover sheets (e.g., uncheck `封面` / `汇总`).
- **Clean Backend Design**:
  - Extend `XlsxImportOptions` (`ingest_types.hpp`) with additive defaulted fields:
    - `enum class MultiSheetMode : uint8_t { Single = 0, UnionAll = 1, SeparateTables = 2 };`
    - `MultiSheetMode multi_sheet_mode = MultiSheetMode::Single;`
    - `std::vector<std::string> selected_sheets;` (empty = all sheets)
    - `bool add_source_sheet_column = true;`
  - Extend `ImportRequest` with `std::vector<std::string> batch_sub_tables;` (for SQLite/DuckDB multi-table batch import) and `ImportResult` with `std::vector<std::string> created_relations;` (default empty; `relation_name` keeps the primary/first table name for 100% backward compatibility!).
  - In `IngestService::import_data` (`Xlsx` branch):
    - `UnionAll`: stream each selected sheet into temp tables `_aurry_tmp_sh_<i>` (reusing existing `XlsxReader::stream_sheet_to_appender` + `TempTableGuard`), then execute `CREATE OR REPLACE TABLE <target> AS (SELECT *, '<sheet>' AS "_source_sheet" FROM ... UNION ALL BY NAME ...)`, identical to the battle-tested `FolderBatch` implementation (`ingest_service.cpp:1265-1295`)!
    - `SeparateTables`: iterate selected sheets (or `batch_sub_tables` for SQLite/DuckDB) and create each table cleanly with progress reporting and cancellation support.

---

### Addition #2 — Clipboard Paste-as-Table ("剪贴板粘贴建表") *(Priority P0 — Closes S04, S40)*
- **Gap Closed**: Analysts constantly copy ad-hoc 2-to-10 column lookup tables, mapping lists, or reconciliation extracts from Excel/WPS/PDF/text. Currently Aurry only supports 1-column `IN` filter pasting — users cannot `LEFT JOIN`, `ANTI JOIN`, or `Table Diff` against pasted data without manually creating a temporary `.csv` file on disk first.
- **Ultra-Minimal UI Footprint (0 top-bar buttons, 0 new dialogs)**:
  - Add a 3rd compact segment to `ImportWizard`'s existing header `modeSeg_`: **`单文件导入 | 文件夹批量合并 | 剪贴板粘贴`**.
  - Tab 2 (`剪贴板粘贴`) layout:
    - Top bar: `[从剪贴板粘贴]` button + `首行为列名` checkbox + `自动保护长编码` checkbox + delimiter auto-detect status (`已识别：Tab 分隔 · 4 列 · 12 行`).
    - Split pane: compact `QPlainTextEdit` (paste area, auto-populated from `QApplication::clipboard()` when switching to Tab 2 if clipboard has multi-line/tab text) + live preview `QTableWidget` showing inferred columns, types, and Patina ShieldCheck long-ID protection.
    - Reuses `ImportWizard`'s existing `targetNameEdit_` (defaults to `clipboard_table_1`), `replaceExistingCheck_`, and `开始导入` footer!
  - Register `"从剪贴板粘贴建表"` in `CommandPalette` (`⌘K`) and allow `⌘V` on the Welcome canvas (when clipboard contains tabular text) to open `ImportWizard` directly on Tab 2!
- **Clean Backend Design**:
  - Add `SourceFormat::ClipboardText` + `std::string inline_text;` to `ImportRequest` (and `preview_text(std::string_view text, const CsvImportOptions& hint, int32_t max_sample_rows)` to `IIngestService`, or write to a `TempFileGuard` UTF-8 `.csv` inside `temp_directory()` and delegate straight to existing `CsvSniffer::sniff_file` + `SourceFormat::Csv` `ManagedTable` path!).
  - Delegating via `TempFileGuard` reuses **100% of existing delimiter sniffing (`\t`/`,`/`;`/`|`), header detection, type inference, and 15+ digit / leading-zero long-ID protection** in ~45 lines of backend code!

---

### Addition #3 — Column Header Right-Click Context Menu *(Priority P0 — Closes S09, S10; Unlocks 9 Dead Handlers)*
- **Gap Closed**: `pipeline_panel.cpp:1787` literally instructs users `"或在列头右键快速筛选与排序"`, and `main_window.cpp:2602-2671` ALREADY implements 10 `columnActionRequested` handlers (`copy_name`, `hide`, `trim`, `upper`, `lower`, `dedupe`, `group_by`, `rename`, `cast`, `fill_null`), yet `ProfileHeaderView` has NO right-click menu and 9 of those 10 handlers are unreachable!
- **Ultra-Minimal UI Footprint (0 visible chrome)**:
  - Add `sectionContextMenuRequested(int logicalIndex, const QPoint& globalPos)` signal to `ProfileHeaderView` (emitted from `contextMenuEvent` / right-click `mousePressEvent`).
  - Handle it in `DataGridView` to show a crisp, categorized **Column Header Context Menu**:
    - `升序排列` / `降序排列`
    - `列详细画像`
    - ---
    - `清洗与转换 ▸`
      - `重命名列…` (`"rename"`)
      - `转换数据类型…` (`"cast"`)
      - `填充空值…` (`"fill_null"`)
      - `拆分列…` (`"split"` — add 3 lines in `main_window.cpp`!)
      - `去除首尾空白` (`"trim"`) *(shown for Text columns)*
      - `转为大写` / `转为小写` (`"upper"`, `"lower"`) *(shown for Text columns)*
    - `快速分析 ▸`
      - `按此列分组计数` (`"group_by"`)
      - `按此列去重` (`"dedupe"`)
      - `按此列查重` (`"find_dups"` — add 6 lines in `main_window.cpp`!)
    - `空值筛选 ▸` (`仅看空值 IS NULL`, `排除空值 IS NOT NULL`)
    - ---
    - `冻结至此列` / `取消冻结列`
    - `隐藏此列` (`"hide"`)
    - `复制列名` (`"copy_name"`)
- **Why ROI is Astronomical**: Unlocks **13 high-frequency zero-code column workflows** in ~80 lines of Qt glue code with **ZERO visual chrome** and **ZERO backend changes**!

---

### Addition #4 — Per-Sheet Pipeline Undo / Redo (`⌘Z` / `⌘⇧Z`) + Materialize Commands in `⌘K` *(Priority P1 — Closes S17, S24, S40)*
- **Gap Closed**: Accidental click-filters, sorts, step edits, or step deletions cannot be undone (`⌘Z` does nothing!). Additionally, chaining an Analysis Sheet into `JoinSetOp` or `TableDiffView` via `保存为 DuckDB 视图…` / `物化为 DuckDB 托管表…` is hidden inside the Catalog right-click menu instead of `⌘K`.
- **Ultra-Minimal UI Footprint (0 permanent chrome)**:
  - Add per-sheet `std::unordered_map<std::string, UndoHistory>` (each entry storing `{PipelineDef, DrillState, int32_t active_preview_step}`, capped at 50 snapshots) inside `MainWindow::Impl`.
  - Push snapshot before every mutating pipeline action (`appendStepToActiveSheet`, `handleEditStep`, `handleDeleteStep`, `handleToggleStepEnabled`, `handleMoveStep`, `handleHierarchySelected`).
  - Bind `QKeySequence::Undo` (`⌘Z` / `Ctrl+Z`) and `QKeySequence::Redo` (`⌘⇧Z` / `Ctrl+Y`) at window scope — firing ONLY when `currentViewMode() == 0` AND no text input widget (`QLineEdit`, `QPlainTextEdit`, `QTextEdit`) has focus!
  - Show a quiet 1.5s telemetry confirmation in `statusMetricsLabel` (`已撤销：删除步骤「筛选金额」` / `已重做`).
  - Add `撤销上一步操作 (⌘Z)`, `重做步骤操作 (⌘⇧Z)`, `将当前工作表保存为视图…`, and `将当前工作表物化为托管表…` to `CommandPalette` (`⌘K`) when an active sheet exists.

---

### Addition #5 — Full-Table All-Column Quick Filter (`[筛选全表]` in existing `⌘F` Find Bar) *(Priority P1 — Closes S15)*
- **Gap Closed**: `⌘F` currently scans only cached RAM pages (`<= 5,000` rows) in `VirtualTableModel::findMatches`. On a 500,000-row table, searching for a keyword/ID across unknown columns silently returns `"无匹配"` if the row lies beyond page 10!
- **Ultra-Minimal UI Footprint (0 permanent chrome, 0 new pipeline primitives)**:
  - Inside `DataGridView`'s existing collapsible `findBar` (hidden until `⌘F`), add ONE crisp button right beside `区分大小写`: **`筛选全表`** (visible only when `findEdit` is non-empty and the grid is in Analysis mode; tooltip: `"在全量数据所有列中筛选包含此关键词的行"`).
  - Clicking **`筛选全表`** emits `globalQuickFilterRequested(const QString& keyword, bool caseSensitive)`.
  - `MainWindow` converts it into a **100% standard `StepKind::Filter`** (`LogicOp::Or` group containing `FilterOp::Contains` across every visible column in `activeColumns`, with `label = "全列包含「" + keyword + "」"`).
  - **Bonus**: Also display a truthful indicator in `findCountLabel` when `total_rows > cached_rows` (e.g., `已缓冲页 3 处 · 点击「筛选全表」搜全量`) so users are never misled!
- **Why ROI is Astronomical**: Works at full DuckDB vectorized speed on 10,000,000-row datasets, requires **ZERO** changes to `pipeline_types.hpp`, `sql_compiler.cpp`, `pipeline_codec.cpp`, or `workspace_store.cpp`, and produces a transparent, undoable, inspectable SQL Filter step!

---

### Addition #6 — Surgical Analytical Precision Upgrades Inside Existing Step Dialogs *(Priority P1 — Closes S07, S08, S21, S34)*
Three razor-thin, 100% additive compiler + dialog upgrades that close the final real-world zero-code gaps with **ZERO new steps and ZERO new dialogs**:

1. **6a. Rolling / Sliding Window Frame (`ComputeWindow`) — Closes S34**:
   - Append `WindowFrameMode::SlidingRows = 3` + `int32_t frame_preceding = 6;` (`-1` = UNBOUNDED) + `int32_t frame_following = 0;` (`-1` = UNBOUNDED) to `ComputeItem` (`pipeline_types.hpp`).
   - `sql_compiler.cpp` compiles: `ROWS BETWEEN 6 PRECEDING AND CURRENT ROW` (or `N PRECEDING AND M FOLLOWING`).
   - `ComputeWindowStepDialog`: add 1 item to existing `frameCombo_` (`"自定义滚动行数 (ROWS BETWEEN N PRECEDING AND M FOLLOWING)"`); reveal 2 tiny inline spinboxes (`前 N 行`, `后 M 行`, default `6` & `0` for 7-period moving avg/sum) ONLY when selected. Live SQL preview updates instantly!
2. **6b. Messy Chinese Number & Date Smart Cast (`ColumnOps::Cast`) — Closes S07, S08**:
   - Append `bool clean_numeric = false;` and `std::string parse_format;` to `ColumnAction` (`pipeline_types.hpp`).
   - In `sql_compiler.cpp` (`ColumnActionKind::Cast`):
     - When `clean_numeric == true` (numeric targets `DECIMAL`/`DOUBLE`/`BIGINT`/`INTEGER`): strip commas, `¥`, `￥`, `$`, full-width commas/spaces via `REGEXP_REPLACE(TRIM(CAST(expr AS VARCHAR)), '[¥￥$,，\\s\\u3000]', '', 'g')` (and optionally convert trailing `%` via `/ 100.0` or cleanly strip currency/thousands) BEFORE `TRY_CAST(...)`!
     - When `!parse_format.empty()` (`DATE` / `TIMESTAMP` targets): compile `CAST(TRY_STRPTIME(TRIM(CAST(expr AS VARCHAR)), '<fmt>') AS <dtype>)`!
   - In `ColumnOpsStepDialog` (`castBox_`):
     - When target type is numeric → show 1 compact checkbox `自动剥离千分位逗号与货币符号 (¥ / $ / ,)`.
     - When target type is `DATE` / `TIMESTAMP` → show 1 editable format combo (`自动解析`, `%Y%m%d (20250305)`, `%Y/%m/%d`, `%Y.%m.%d`, `%Y年%m月%d日`, `%Y-%m-%d %H:%M:%S`).
3. **6c. Non-Equi / Range Join Operators (`JoinSetOp`) — Closes S21**:
   - Add `enum class JoinOp : uint8_t { Eq = 0, Neq, Gt, Gte, Lt, Lte };` and append `JoinOp op = JoinOp::Eq;` to `JoinKeyPair` (`types.hpp`, preserving default member init so every existing aggregate initializer `JoinKeyPair{"a", "b", true}` compiles untouched!).
   - `sql_compiler.cpp`: emit `=`, `IS NOT DISTINCT FROM` (when `op == Eq && null_safe`), `<>`, `>`, `>=`, `<`, `<=`.
   - `join_analyzer.cpp`: when all keys are `Eq`, run full exact match-rate & fanout analysis as today; when any key is non-equi, gracefully return a clear info status (`"含区间/非等值关联条件，跳过等值扇出预检"`) without throwing SQL errors.
   - `JoinSetOpStepDialog::keysTable_`: replace column 2 (`NULL 安全相等` checkbox) with a clean **Operator Dropdown** (`=`, `= (NULL安全)`, `≠`, `>`, `≥`, `<`, `≤`) — **ZERO extra columns or height!**
4. **6d. 1-Line Label Precision Fix (`DedupeSampleStepDialog`)**:
   - When `SampleMethod::Systematic` + `SampleSizeMode::Count` is selected, update the value row label from `"抽样数值"` to `"抽样间隔 (每 N 行取 1 行)"` so the UI matches `sql_compiler.cpp:1052` truthfully.

---

### Explicitly Rejected Candidates (Anti-Bloat Shield Against "满足了不需要的需求扣分")

| Rejected Candidate | Why Ruthlessly Rejected |
| :--- | :--- |
| **Domain / Audit Templates, Checklists, Benford's Law, Split-Tx Wizards** | **ABSOLUTE TABOO** — violates `verify_constraints.sh` & competition universality law. |
| **Multi-Chart BI Dashboard / Pie / Donut / Treemap / Radar / Map / Heatmap** | Overlapping visual fluff. Bar + Line + Scatter + Boxplot cover 100% of analytical tasks (rank, trend, correlation, distribution). |
| **In-Cell Data Editing / Writeback** | Violates non-destructive SQL reproducibility & evidence immutability. |
| **Group Top-N (`partition_by`) inside `SortSlice`** | Directly overlaps existing zero-code `ComputeWindow (ROW_NUMBER / RANK)` + `Filter (<= N)`. |
| **Separate Date-Part / Formula / Binning Wizard Dialogs or 9th Pipeline Step** | Overlaps existing `ComputeWindow` (`Expression`, `CaseWhen`, `NTILE`) and `DatePart` Hierarchy. |
| **Bookmarks Panel / Cell Comments / PDF Report Builder** | Office-suite bloat; Analysis Sheets + SQL Tabs already persist all analytical views. |
| **Cross Join / ASOF Join UI Sub-Modes** | Low frequency; trivially expressed in 1 line inside existing `RawSql` step (`SELECT * FROM _prev CROSS JOIN ...` / `ASOF JOIN ...`). |
| **Table Diff Cross-Schema Column Mapper** | Overlaps `ColumnOps::Rename` + `Save as View`; would clutter `TableDiffView`'s pristine 48px bar. |
| **SQL History Drawer / Snippet Library** | Overlaps persistent multi-tab SQL Workbench + `$param` binding + `.sql` export. |

---

## Section 4: Concrete Zero-Conflict Execution Spec

Designed for parallel zero-collision execution AFTER Wave 2 UI v4 merges, preserving **100% of existing CTest suites (10/10 PASS)**, **0 compiler warnings (`-std=c++26 -Wall -Wextra -Wpedantic`)**, and **100% `tests/integration/verify_constraints.sh` compliance**.

### 4.1 Ownership Lanes & Exact File Mapping

| Lane | Owned Files | Approved Scope Items |
| :--- | :--- | :--- |
| **Lane A (`core-pipeline`)** | `src/core/types.hpp`, `src/core/pipeline_types.hpp`, `src/pipeline/sql_compiler.cpp`, `src/pipeline/pipeline_codec.cpp`, `src/engine/workspace_store.cpp`, `src/engine/join_analyzer.cpp`, `tests/test_pipeline.cpp` | **Add #6a** (`WindowFrameMode::SlidingRows`, `frame_preceding`, `frame_following`), **Add #6b** (`ColumnAction::clean_numeric`, `parse_format`), **Add #6c** (`JoinOp` on `JoinKeyPair` + non-equi compiler/codec/store/preflight guard). |
| **Lane B (`ingest`)** | `src/core/ingest_types.hpp`, `src/core/interfaces.hpp`, `src/ingest/ingest_service.{hpp,cpp}`, `tests/test_ingest.cpp` | **Add #1** (Multi-sheet `.xlsx` `Single`/`UnionAll`/`SeparateTables` + SQLite/DuckDB `batch_sub_tables` + `ImportResult::created_relations`), **Add #2** (`SourceFormat::ClipboardText` + `inline_text` + `preview_text()` via existing `CsvSniffer`). |
| **Lane C (`ui-grid`)** | `src/ui/grid/profile_header_view.{hpp,cpp}`, `src/ui/grid/data_grid_view.{hpp,cpp}`, `tests/test_ui_grid.cpp` | **Cut #5** (De-clutter cell context menu: remove `显示列内数值比例条`, contextualize `查看长文本`, dedupe NULL filter), **Add #3** (`ProfileHeaderView::sectionContextMenuRequested` + Column Header Context Menu wiring all 10+ actions), **Add #5** (`[筛选全表]` button in `findBar` + `globalQuickFilterRequested` signal + cached-page notice). |
| **Lane D (`ui-charts`)** | `src/ui/charts/exploratory_chart_widget.{hpp,cpp}` | **Cut #1** (Remove `BarVisualStyle::Lollipop` UI menu item & rendering branches; flatten `条形方向` submenu to 1 checkable `横向条形` item). |
| **Lane E (`ui-studio-shell`)** | `src/ui/studio/main_window.{hpp,cpp}`, `src/ui/studio/pipeline_panel.{hpp,cpp}`, `src/ui/studio/drill_bar.{hpp,cpp}` | **Cut #2** (Remove `PipelineRibbon::inspectorBtn_` & `catalogFooterBar`), **Cut #6** (Remove dead `DrillBar` chart/export signals), **Add #3** (Wire `"split"` & `"find_dups"` in `columnActionRequested`), **Add #4** (Per-sheet Undo/Redo stack `⌘Z`/`⌘⇧Z` + `⌘K` Undo/Redo/Paste/Materialize commands), **Add #5** (Handle `globalQuickFilterRequested` → standard `FilterStep`), **Add #2** (Welcome `⌘V` shortcut opens Clipboard Import). |
| **Lane F (`ui-studio-dialogs`)** | `src/ui/studio/import_wizard.{hpp,cpp}`, `src/ui/studio/export_dialog.{hpp,cpp}`, `src/ui/studio/step_editors.{hpp,cpp}`, `tests/test_ui_studio.cpp` | **Cut #3** (Remove OOM `CsvUtf8Plain` / `stripUtf8BomInPlace` from `ExportDialog`), **Cut #4** (Contextually hide `编码`/`分隔符`/`formatStrip_` by file format), **Add #1** (Multi-sheet `单表 \| 合并全部 \| 分别导入` inline selector in `ImportWizard::subObjectRow_`), **Add #2** (3rd `剪贴板粘贴` segment/page in `ImportWizard`), **Add #6a/b/c/d** (Rolling frame spinboxes, Smart Cast clean/date-format controls, Non-Equi operator combo in `keysTable_`, Systematic interval label fix). |

### 4.2 Backward-Compatibility & JSON Serialization Guarantees
1. **Default Member Initializers Everywhere**:
   - `JoinKeyPair`: `JoinOp op = JoinOp::Eq;` appended AFTER `null_safe` → every existing `JoinKeyPair{"a", "b", true}` compiles unchanged.
   - `ComputeItem`: `int32_t frame_preceding = 6; int32_t frame_following = 0;` defaulted → existing JSON without these keys deserializes identically.
   - `ColumnAction`: `bool clean_numeric = false; std::string parse_format;` defaulted → existing `ColumnOps` JSON round-trips identically.
   - `XlsxImportOptions`: `MultiSheetMode multi_sheet_mode = MultiSheetMode::Single;` defaulted → existing `ImportWizard` & `test_ingest` tests pass untouched.
   - `ImportResult`: `std::vector<std::string> created_relations;` defaulted → `relation_name` remains populated with primary table name.
2. **Existing CTest Invariants Preserved 100%**:
   - `test_core`, `test_engine` (including `_aurry_bookmarks` & `_aurry_sources`), `test_pipeline`, `test_ingest`, `test_ui_grid`, `test_ui_studio` (all 160+ assertions including `JoinPreflightGauge`, `ImportWizard::previewRowCount/schemaRowCount`, `ExportDialog` XLSX/SQL, `DrillBar::isHidden()`, `MainWindow` Catalog/Inspector/Welcome), and `test_e2e_ingest_roundtrip` remain **100% green**.
   - **Recommended Additive Unit Tests**:
     - `test_pipeline.cpp`: rolling frame `ROWS BETWEEN 6 PRECEDING AND CURRENT ROW`, smart cast numeric (`¥1,234.50` → `1234.50`) & date (`20250305` → `DATE '2025-03-05'`), non-equi join (`>=` & `<=`).
     - `test_ingest.cpp`: multi-sheet `.xlsx` `UnionAll` (verifying `_source_sheet`) & `SeparateTables`; clipboard text preview & import with leading-zero ID protection.
     - `test_ui_studio.cpp`: pipeline Undo/Redo (`⌘Z`/`⌘⇧Z`), global all-column filter step generation, column header menu action dispatch (`cast`/`split`/`find_dups`).
3. **Compliance Verification (`tests/integration/verify_constraints.sh`)**:
   - All new UI labels, tooltips, SQL comments, and identifiers are **100% domain-neutral** (zero audit/accounting terminology, zero network APIs, zero external dependencies).

---

## Net Scope Balance Scorecard

| Metric | Before Audit (v4 Wave 2) | After Scope Audit Execution |
| :--- | :---: | :---: |
| Top-Bar Permanent Buttons | 9 | **9** *(+0)* |
| Pipeline Step Types | 8 | **8** *(+0)* |
| Modal Dialog Classes | 11 | **11** *(+0)* |
| Visible Redundant / Dead Chrome Removed | 0 | **-7 surgical cuts/merges** *(incl. OOM fix)* |
| Real-World General Scenarios Passing Zero-Code | **29 / 40 (72.5%)** | **39 / 40 (97.5%)** *(40/40 w/ SQL)* |
| Critical Real-World Failures (`FAIL`) | **6** | **0** |
| Existing CTest & `verify_constraints.sh` Regressions | — | **0** |
