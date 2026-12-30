# Aurry v4 Modality, Non-Modal Interaction & Sheet Choreography Audit
**Author**: `dir-modal` — International Master of Modality, Non-Modal Interaction, Popovers, Inline Editing & Sheet Choreography (Tier-1 Overall Direction Board)  
**Design Lineage**: Jef Raskin (*The Humane Interface*) × Alan Cooper (*About Face* — "Undo, Don't Ask" & Sovereign Posture) × Apple macOS HIG (Popovers / Sheets / Inline) × Figma / Airtable / Linear / Things 3  
**Audit Mode**: 100% Read-Only Forensic Audit of Live C++26 / Qt 6 Source Code (`src/ui/` & `tests/`)  
**Harmonized Governance**: 100% compliant with `docs/ui_v4_constitution.md` (*Kogei & Swiss Folio*, Anti-AI-Slop Veto Law, Stack C Embedded Fonts `>= 12px` CJK, Zero Temp-Disk Writes) and `docs/scope_audit_v4.md` (Orthogonal Minimalism, 0 Broken CTests, 100% `verify_constraints.sh` Pass)

---

## Executive Summary — The Sovereign Data Studio Modality Credo

> **Raskin × Cooper Core Law**: *Every modal dialog is an admission of spatial failure unless proven strictly necessary.*  
> In a relational data studio, throwing an `880 × 560px` blocking `QDialog::exec()` wall squarely over the center of the Data Grid is the **#1 analytical flow-killer**: it blinds the analyst to the exact column spellings, currency formats, date masks, null distributions, and join keys they need to read while authoring a Filter, Cast, Compute, Aggregate, Join, or SQL step. Worse, stock OS `QMessageBox` and `QInputDialog` dialogs fracture Kogei visual cohesion across macOS / Windows / Linux, steal focus for trivial operations (renaming a tab, warning of an empty export), and spawn **double-nested modal-on-modal stacks** (`FilterStepDialog` → `FloatingSubSheetDialog`, `ComputeWindowStepDialog` → `FloatingSubSheetDialog`, `AggregatePivotStepDialog` → `FloatingSubSheetDialog`).

### Headline Transformation Scorecard

| Modality Metric | Before Audit (Current `src/ui/`) | After v4 Modality Reform | Net Impact |
| :--- | :---: | :---: | :--- |
| Stock OS `QMessageBox` blocking alerts | **7** *(3 files)* | **0** | **-100%** *(→ Tier 1 `AurryToast` & Tier 2 inline errors)* |
| Stock OS `QInputDialog` single-field walls | **4** *(2 files)* | **0** | **-100%** *(→ 2 Tier 0 Inline Edits + 2 Tier 2 Popovers)* |
| Double-nested modal-on-modal dialogs | **3** *(`FloatingSubSheetDialog`)* | **0** | **-100%** *(→ 1 Anchored Popover + 2 In-Drawer Sub-Pages)* |
| Detached centered sub-picker modals | **1** *(`DiffColumnPickerSheet`)* | **0** | **-100%** *(→ Tier 2 Anchored `AurryPopover`)* |
| Blocking modals covering Grid during Pipeline Step editing (`>= 960px`) | **8 / 8** *(760–900px centered)* | **0 / 8** | **100% live Data Grid visibility** *(→ Tier 3 Non-Modal Right Drawer)* |
| Unprotected irreversible destructive actions | **3** *(`DROP TABLE`, Sheet/Hierarchy delete)* | **0** | **100% safe guardrails** *(Anchored Popover / Undo Toast)* |
| True Focused Modal Sheets + Spotlight | **4** *(missing scrim & screen clamping)* | **4 + 1** *(`CommandPalette`, `ImportWizard`, `ExportDialog`, `HierarchyEditor`, `AurryConfirmSheet`)* | **Unified `AurryDimScrim` + Click-Outside + Screen Clamp + Focus Restore** |
| Native OS `QFileDialog` pickers | **7** *(4 files)* | **7** | **100% retained** *(correct desktop OS filesystem contract)* |
| **Total Blocking Modal Interruptions in Core Flow** | **27 surfaces** | **4 focused workflows** | **-85% modal friction · 0 broken CTests** |

---

## Aurry's 6-Tier Interaction Surface Grammar

Every interactive surface in Aurry MUST justify its place in the lowest sufficient tier below. **Escalating a surface to a higher tier without proving the lower tier fails is a design defect.**

| Tier | Surface Archetype | Qt 6 Mechanism | Focus & Dismissal | Visual Grammar (*Kogei & Swiss Folio*) | Exact Aurry Use Cases |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **Tier 0** | **Direct / Inline Manipulation** | `AurryInlineEdit` child `QLineEdit` / inline status strip / direct header & cell clicks | Zero popup; `Enter` commits, `Esc` cancels, `focusOut` commits | `1px` Prussian focal border (`accent`) directly in place over item/tab rect | Catalog Sheet rename; SQL Tab double-click rename; Grid `⌘F` find bar; `DrillBar` banners; `TableDiffView` inline validation banner |
| **Tier 1** | **Non-Blocking Floating Toast** | `AurryToastHost` child overlay on `MainWindow` (**bottom-center**, `12px` above `28px` statusBar) | Never steals focus (`WA_ShowWithoutActivating`); auto-dismiss `3.5s–6s` (pauses on hover); optional 1-click action (`撤销` / `打开目录`) | `paintFloatingSheet` (`8px` radius) + `3px` left semantic rail (Patina / Prussian / Ochre / Vermilion); max 3 stacked; zero collision with bottom-right `SelectionHudPill` | All 7 former `QMessageBox`es; Step deleted (`+ 撤销`); Export completed (`+ 打开目录`); Workspace saved; View/Table created; Chart PNG exported; Hierarchy deleted (`+ 撤销`) |
| **Tier 2** | **Anchored Popover & Menu** | `AurryPopover` (`Qt::Popup \| Frameless \| NoDropShadow`, `WA_TranslucentBackground`) + lightweight `QMenu` | Light-dismiss on outside click or `Esc`; smart viewport flip (below → above) & screen clamping; restores prior focus | `paintFloatingSheet` (`10px` radius, `12px` shadow gutter, `1px border_strong`), `4px` spatial gap from anchor button | `TableDiffView` Primary Key & Compare Column multi-select pickers; `TableDiffView` `[⚙ 选项]`; SQL `存为视图` & Sheet `物化/存为视图` name prompts; Bulk `IN/NOT IN` list paste; Irreversible `DROP TABLE` / Sheet delete confirmations; all context/dropdown menus |
| **Tier 3** | **Non-Modal Docked Right Drawer** | `StepEditorDrawerHost` inside `MainWindow::rightPaneStack` (`QStackedWidget` sharing `sheetSplitter` slot `[1]` with `PipelinePanel`) | **100% non-modal**: Grid stays live, scrollable & copyable; `⌘↵` applies, `Esc` (when drawer focused) closes; narrow window (`< 960px`) falls back to Tier 5 | `460–480px` default (resizable `400–640px`), `1px` left hairline seam against `AurryWorkspaceCard`, `52px` header + `QScrollArea` body + `50px` `AurrySheetFooter`, **ZERO dim scrim** | **ALL 8 Pipeline Step Editors** (`ColumnOps`, `Filter`, `ComputeWindow`, `AggregatePivot`, `JoinSetOp`, `DedupeSample`, `SortSlice`, `RawSql`) + in-drawer drill-in sub-pages (`CASE WHEN` branch, `HAVING` filter) + existing `LongTextDrawer` & `ColumnProfileDrawer` |
| **Tier 4** | **Transient Spotlight Overlay** | `AurryDialogSheet` (`dismissOnOutsideClick = true`) + `AurryDimScrim` | Centered upper-third (`y = max(56, H/7)`), **true click-outside dismiss**, `Esc` dismiss, `Tab`/`↑↓`/`⏎` full keyboard nav, focus restore | `620px` card (`648×470` w/ `14px` gutter), `10px` heavy-stock `paintFloatingSheet`, calm backdrop scrim (`18%` Light / `46%` Dark) | `CommandPalette` (`⌘K`) |
| **Tier 5** | **True Focused Modal Sheet** | `AurryDialogSheet` (`dismissOnOutsideClick = false`) + `AurryDimScrim` | Centered on parent, clamped to `screen->availableGeometry()`, `Esc` cancels (safe), `⌘↵` submits, strict focus restore | `10px` heavy-stock `paintFloatingSheet`, `52px AurrySheetHeader` + `50px AurrySheetFooter`, calm backdrop scrim | `ImportWizard` (940px live preview); `ExportDialog` (format + `QFileDialog` + streaming progress); `HierarchyEditorDialog` (master-detail); bespoke `AurryConfirmSheet` (zero-`QMessageBox` safety net); narrow `< 960px` step editor fallback |
| **OS** | **Native OS File Dialog** | `QFileDialog::getOpenFileName` / `getSaveFileName` / `getExistingDirectory` | Native macOS / Windows / Linux filesystem sheet | OS-native sandboxing, Finder/Explorer tags, Quick Access & `⌘⇧G` | All 7 local file/folder pickers (100% retained) |

> **Anti-Footgun Rule (Qt `Qt::Popup` Law)**: NEVER open a native `QFileDialog` or modal sub-dialog from inside a Tier 2 `AurryPopover` (`Qt::Popup`), because OS focus transfer auto-closes the `Qt::Popup` parent on macOS and Windows. That is precisely why **`ExportDialog`** (which hosts `浏览…` → `QFileDialog::getSaveFileName` AND an async multi-GB streaming progress bar) stays a compact **Tier 5 Focused Modal Sheet** rather than being forced into an unstable `Qt::Popup`!

---

## Section 1: Complete Forensic Inventory of Every Modal, Alert & Popup Surface in `src/ui/`

Every single occurrence across all **27,747+ lines** of `src/ui/` has been audited at exact file & line level.

### 1.1 Stock `QMessageBox` Alerts (7 Call Sites → ALL ELIMINATED)

| # | File & Line | Trigger & Current Copy | Current Modality | Forensic Pain Point | **v4 Verdict** |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **M1** | `src/ui/studio/main_window.cpp:1507` | `materializeActiveSheet`: DDL error (`"操作失败"`) | `QMessageBox::warning` | Native OS alert clashes with Kogei aesthetic; wipes user's typed name so they must reopen input dialog from scratch. | **Tier 2 Inline Error** inside anchored Materialize Popover *(keeps popover open to fix name)* + **Tier 1 `AurryToast::error`** fallback |
| **M2** | `src/ui/studio/main_window.cpp:1751` | Catalog `DROP TABLE/VIEW` failure (`"删除失败"`) | `QMessageBox::warning` | Blocking native alert box for transient DDL error. | **Tier 1 `AurryToast::error`** (`6s`, dismissable) |
| **M3** | `src/ui/studio/main_window.cpp:3056` | SQL → Analysis `CREATE VIEW` failure (`"转入零代码分析失败"`) | `QMessageBox::warning` | Blocks user from reading their SQL syntax error in `SqlWorkbench` right behind the dialog! | **Tier 1 `AurryToast::error`** (`6s`) — user stays right on SQL line to fix immediately |
| **M4** | `src/ui/studio/main_window.cpp:3409` | `openExportDialog()` with empty SQL (`"当前没有可导出的活跃分析结果。"`) | `QMessageBox::information` | Interrupts flow with an OS alert modal for a trivial disabled-state guard. | **Tier 1 `AurryToast::info`** (`3.5s`) + proactively disable ribbon `exportBtn_` when SQL is empty |
| **M5** | `src/ui/studio/sql_workbench.cpp:2306` | `saveCurrentAsView` DDL failure (`"创建视图失败"`) | `QMessageBox::warning` | Blocking OS dialog hides SQL editor & `logTable_`. | **Tier 2 Inline Error** inside anchored Save-as-View Popover + append error row in `logTable_` + **Tier 1 `AurryToast::error`** |
| **M6** | `src/ui/studio/sql_workbench.cpp:2338` | `exportLastResult()` with empty SQL (`"请先编写或执行一条 SQL 查询后再导出。"`) | `QMessageBox::information` | Blocking OS modal for trivial guard. | **Tier 1 `AurryToast::info`** (`3.5s`) |
| **M7** | `src/ui/studio/table_diff_view.cpp:1032` | `exportDiffResult()` before diff run (`"请先执行表对比，再导出对比结果。"`) | `QMessageBox::information` | Blocking OS modal when `TableDiffView` ALREADY has a quiet inline banner & toast system! | **Tier 1 `AurryToast::info`** (`3.5s`) + disable `exportBtn_` until `lastDiffSql_` is populated |

### 1.2 Stock `QInputDialog` Single-Field Modals (4 Call Sites → ALL ELIMINATED)

| # | File & Line | Trigger & Current Copy | Current Modality | Forensic Pain Point | **v4 Verdict** |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **I1** | `src/ui/studio/main_window.cpp:1777` | Catalog sheet context menu → `重命名…` (`"重命名分析工作表"`) | `QInputDialog::getText` | Native OS modal popup just to edit a 6-character tree label! Teleports eye & focus away from the Catalog row. | **Tier 0 — Direct Inline Edit (`AurryInlineEdit`)** over `catalogTree->visualItemRect(item)` (`Enter` commit, `Esc` cancel; also bind `F2` on selected sheet) |
| **I2** | `src/ui/studio/sql_workbench.cpp:2350` | `editorTabBar_->tabDoubleClicked` → `renameTab` (`"重命名 SQL 标签页"`) | `QInputDialog::getText` | User double-clicked a specific tab expecting direct inline editing (Chrome / VS Code / Nova muscle memory), got slapped with a centered OS dialog! | **Tier 0 — Direct Inline Edit (`AurryInlineEdit`)** directly over `editorTabBar_->tabRect(index)` (`Enter` commit, `Esc` cancel) |
| **I3** | `src/ui/studio/main_window.cpp:1495` | Sheet → `保存为 DuckDB 视图…` / `物化为 DuckDB 托管表…` | `QInputDialog::getText` | Ugly native input dialog; hides live sanitized identifier preview & shows error in separate `QMessageBox`. | **Tier 2 — Anchored `AurryPromptPopover`** (`300px` wide, anchored to Catalog item or TopBar; shows live `sanitize_table_name` preview + inline DDL error + `[保存]`) |
| **I4** | `src/ui/studio/sql_workbench.cpp:2295` | Toolbar `存为视图` → `saveCurrentAsView()` | `QInputDialog::getText` | Centered OS dialog blocks the SQL query you're naming! | **Tier 2 — Anchored `AurryPromptPopover`** anchored directly below `saveViewBtn_` (`4px` gap) with live sanitized name preview & inline error |

### 1.3 Unprotected Destructive Actions & Silent Status Events (8 UX Gaps Fixed)

| # | File & Line | Action | Current Behavior | Forensic Pain Point | **v4 Verdict** |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **D1** | `src/ui/studio/main_window.cpp:1738` | Catalog → `删除此表 / 视图` (`DROP TABLE/VIEW`) | **Immediate irreversible execution, ZERO confirmation, ZERO Undo!** | One accidental misclick in context menu permanently destroys an imported DuckDB table! | **Tier 2 — Anchored `AurryConfirmPopover`** (Vermilion CTA `确认删除`, anchored to Catalog row; subtitle shows row/col count & reassures raw file untouched) or **Tier 5 `AurryConfirmSheet`** if unanchored |
| **D2** | `src/ui/studio/main_window.cpp:1788` | Catalog → `删除工作表` | **Immediate erase of sheet + `sheetHistory` undo stack!** | Destroying a 5-step Analysis Sheet cannot be undone with `⌘Z`! | **Tier 2 — Anchored `AurryConfirmPopover`** when `steps.size() >= 1` (`包含 N 个步骤，删除后不可恢复`); instant delete + **Tier 1 `AurryToast`** when `steps.empty()` |
| **D3** | `src/ui/studio/main_window.cpp:1806` | Catalog → `删除此层级` | Immediate erase, zero feedback | No undo or confirmation. | **Tier 1 — Instant Delete + `AurryToast` (`[撤销]` 4.5s)** restoring the erased `DimensionHierarchy` from a 1-slot buffer |
| **D4** | `src/ui/studio/main_window.cpp:1554` | `handleDeleteStep` (Pipeline step delete) | Instant delete (already pushes `⌘Z` undo), tiny statusBar text only | Already safe via `⌘Z`, but user lacks visible 1-click undo affordance. | **Tier 1 — `AurryToast::info`** (`已删除步骤「…」「撤销」`, `4.5s`, clicking `撤销` invokes `undoActiveSheet()`) — **ZERO confirmation modal!** |
| **D5** | `src/ui/studio/export_dialog.cpp:401` | Export completed (`emit exportCompleted`) | Closes dialog silently; user must hunt Finder/Explorer for exported file | Missing completion closure & 1-click folder reveal. | **Tier 1 — `AurryToast::success`** (`已导出 219 行至 report.xlsx` + 1-click **`[打开目录]`** button via `QDesktopServices::openUrl(QUrl::fromLocalFile(dir))`) |
| **D6** | `src/ui/studio/main_window.cpp:3186,3214` | `saveWorkspace` / `saveWorkspaceAs` | Quiet statusBar text only | Easy to miss on 1440px monitors when hitting `⌘S`. | **Tier 1 — `AurryToast::success`** (`工程已保存`, `2.5s`, quiet minimal pill) |
| **D7** | `src/ui/studio/main_window.cpp:1513` & `sql_workbench.cpp:2310` | View / Materialized Table created | StatusBar / log row only | Missed opportunity for 1-click analytical chaining. | **Tier 1 — `AurryToast::success`** (`已创建视图 "xxx"` + optional **`[新建分析]`** action when triggered from SQL Workbench!) |
| **D8** | `src/ui/charts/exploratory_chart_widget.cpp:2262` | Chart `导出 2× PNG…` completed | Silent write after `QFileDialog` | No confirmation that PNG saved cleanly. | **Tier 1 — `AurryToast::success`** (`图表已导出为 2× PNG` + **`[打开目录]`**) |

### 1.4 Sub-Pickers & Double-Nested Modal-on-Modal Dialogs (4 Surfaces → ALL ELIMINATED AS MODALS)

| # | File & Line | Class / Surface | Current Size & Modality | Forensic Pain Point | **v4 Verdict** |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **S1** | `src/ui/studio/table_diff_view.cpp:39,839` | `DiffColumnPickerSheet` (Primary Key & Compare Column multi-select) | `420 × 440` centered modal `QDialog::exec()` | Detached screen-center modal wall for checkboxes — sitting 8px beside `[⚙ 选项]` which IS an anchored popover! | **ELIMINATE MODAL → Tier 2 Anchored `AurryPopover`** (`300 × 340px`, anchored `4px` below `keyColsBtn_` / `compareColsBtn_`, search filter when `> 8` cols, `[全选]`/`[清空]`, **live-apply on check** + light-dismiss!) |
| **S2** | `src/ui/studio/step_editors.cpp:195,639` | `FloatingSubSheetDialog` #1 — Bulk `IN / NOT IN` value list paste | `460 × 360` modal-on-modal `QDialog::exec()` | **Double-nested modal!** Clicking `"粘贴列表…"` inside `FilterStepDialog` stacks modal #2 on modal #1. | **ELIMINATE MODAL → Tier 2 Anchored `AurryPopover`** (`360 × 270px`) anchored directly to `pasteListBtn_` inside the Non-Modal Filter Drawer! |
| **S3** | `src/ui/studio/step_editors.cpp:195,2193` | `FloatingSubSheetDialog` #2 — `CASE WHEN` branch recursive `FilterTreeWidget` | `780 × 420` modal-on-modal `QDialog::exec()` | **Double-nested modal!** Stacks a 780px filter modal on top of a 900px Compute modal. | **ELIMINATE MODAL → Tier 3 In-Drawer Stacked Sub-Page** (`QStackedWidget` push page with crisp `← 返回 CASE WHEN 分支列表` breadcrumb header + `[完成分支条件]` button!) |
| **S4** | `src/ui/studio/step_editors.cpp:195,2635` | `FloatingSubSheetDialog` #3 — `AggregatePivot` `HAVING` filter | `780 × 420` modal-on-modal `QDialog::exec()` | **Double-nested modal!** Stacks a 780px filter modal on top of an 880px Aggregate modal. | **ELIMINATE MODAL → Tier 3 In-Drawer Stacked Sub-Page** (`QStackedWidget` push page with `← 返回分组汇总 (HAVING)` breadcrumb header!) |

### 1.5 All 8 Pipeline Step Editors (`src/ui/studio/step_editors.{hpp,cpp}`, 3,898 Lines → TIER 3 NON-MODAL RIGHT DRAWER!)

| # | Class & File Line | Current Modal Dimensions | Current Internal Layout | Grid Visibility Need While Authoring | **v4 Verdict & Responsive Drawer Adaptation (`460–480px`)** |
| :-: | :--- | :---: | :--- | :---: | :--- |
| **P1** | `ColumnOpsStepDialog` (`step_editors.cpp:1167`) | `840 × 560` centered modal | Horizontal `QSplitter` (Left: col list; Right: actions + form) | **CRITICAL** — inspect `"¥1,234.50"`, `"20250305"`, whitespace & delimiters live while configuring Cast / Regex / Split | **Tier 3 Non-Modal Right Drawer (`460px`)**: In `SideDrawer` mode, switch horizontal splitter to a crisp 2-tab `AurryTabBar` (`清洗与转换动作 \| 列显示与排序`) inside `QScrollArea`! Right-click header (`rename`/`cast`/`fill_null`/`split`) opens straight on Tab 0! |
| **P2** | `FilterStepDialog` (`step_editors.cpp:1684`) | `880 × 446` centered modal | Vertical `FilterTreeWidget` (single-line `556px` rows) + live summary strip | **CRITICAL (#1 pain!)** — read exact string spellings, category names & dates directly on grid | **Tier 3 Non-Modal Right Drawer (`460px`)**: In `SideDrawer` mode, `FilterRowWidget` uses a clean **2-line compact card** (`Row 1: [列 ▾] [运算符 ▾] [✕]`; `Row 2: [类型 ▾] [值/右列] [Col] [Aa]`). Zero horizontal clipping at `460px`! Bulk `IN` opens Tier 2 `AurryPopover`! |
| **P3** | `ComputeWindowStepDialog` (`step_editors.cpp:1834`) | `900 × 610` centered modal | Horizontal `QSplitter` (Left: item list; Right: Expr / CASE / Window + `OVER()` preview) | **HIGH** — read column names & numeric magnitudes while writing expressions & rolling frames | **Tier 3 Non-Modal Right Drawer (`480px`)**: Replace left sidebar with a compact horizontal item strip (`[+ 新增] [1. variance] [2. share ✕]`), giving full `448px` width to Expression / CASE WHEN / Window + live monospace `OVER(...)` bar! `CASE WHEN` pushes in-drawer sub-page! |
| **P4** | `AggregatePivotStepDialog` (`step_editors.cpp:2444`) | `880 × 566` centered modal | 3 mode tabs, each 2-column `QHBoxLayout` | **HIGH** — verify group cardinality & numeric columns on grid | **Tier 3 Non-Modal Right Drawer (`480px`)**: Stack GroupBy checklist (`136px` compact height) above Aggregations table vertically inside `QScrollArea`; `HAVING` pushes in-drawer sub-page! |
| **P5** | `JoinSetOpStepDialog` (`step_editors.cpp:2808`) | `900 × 564` centered modal | Top form + Horizontal `QSplitter` (Keys table + Right cols) + `JoinPreflightGauge` | **HIGH** — inspect left-table key formats (leading zeros, case) live while watching Match-Rate & Fanout Gauge | **Tier 3 Non-Modal Right Drawer (`480px`)**: Vertical stack: Right-table/JoinType/Prefix (2 neat rows) → Join Keys Table (`左列 \| 运算 \| 右列`) → Collapsible Right Columns checklist → **`JoinPreflightGauge` pinned directly above footer** (always visible without scrolling!). |
| **P6** | `DedupeSampleStepDialog` (`step_editors.cpp:3237`) | `840 × 536` centered modal | 3 mode tabs, each 2-column `QHBoxLayout` | **HIGH** — inspect candidate keys & duplicate clusters on grid | **Tier 3 Non-Modal Right Drawer (`460px`)**: Stack key column checklist (`150px`) above Keep-First/Order-By or Sample params vertically inside `QScrollArea`! |
| **P7** | `SortSliceStepDialog` (`step_editors.cpp:3529`) | `760 × 496` centered modal | Single vertical stack (`sortTable_` + slice radios) | **HIGH** — observe sort results & top rows beside drawer | **Tier 3 Non-Modal Right Drawer (`460px`)**: Fits natively at `460px` with zero structural rewrite! |
| **P8** | `RawSqlStepDialog` (`step_editors.cpp:3718`) | `780 × 500` centered modal | Vertical stack (col chips + SQL editor + `_prev` hint) | **CRITICAL** — read live column names & sample cell data while writing `_prev` SQL | **Tier 3 Non-Modal Right Drawer (`460px`, resizable to `620px`)**: Fits natively! Bonus: clicking a column chip or copying from live grid pastes directly into SQL editor. |

> **Dual-Host Guarantee**: Every one of P1–P8 keeps its standalone `XxxStepDialog` (`QDialog`) wrapper and `editStepDialog(...)` intact as a thin shell over the inner `StepEditorWidget`. On viewports `< 960px` OR when the analyst clicks the subtle **`[↗ 独立窗口]`** detach icon in the Drawer header, the exact same editor pops out cleanly as a Tier 5 `AurryDialogSheet` — **and all 8 `test_ui_studio.cpp` modal tests remain 100% green without changing a single existing assertion!**

### 1.6 Focused Overlays, Popovers, Context Menus & Native OS File Dialogs (24 Remaining Surfaces)

| Category | Exact File & Line | Surface | Current State | **v4 Verdict** |
| :--- | :--- | :--- | :--- | :--- |
| **Spotlight** | `command_palette.cpp:300` | `CommandPalette` (`⌘K`, `648×470`) | Modal `QDialog`; scrim has `WA_TransparentForMouseEvents=true` (**click-outside broken!**); no screen clamp | **Tier 4 Spotlight Overlay** — upgrade to `AurryDialogSheet` with **true click-outside dismiss**, screen clamp, & focus restore |
| **Focused Sheet** | `import_wizard.cpp:113` | `ImportWizard` (`968×656`, 3 modes) | Modal `QDialog`; **no parent dim scrim**; hard `setMinimumWidth(968)` clips on narrow screens | **Tier 5 `AurryDialogSheet`** — add `AurryDimScrim`, relax `minW` to `760` + adaptive `min(968, availW-40)`, `⌘↵` import |
| **Focused Sheet** | `export_dialog.cpp:74` | `ExportDialog` (`620×332..464`) | Modal `QDialog`; **no parent dim scrim**; silent on completion | **Tier 5 `AurryDialogSheet`** — add `AurryDimScrim`, screen clamp, + post-export **Tier 1 `AurryToast` with `[打开目录]`** |
| **Focused Sheet** | `drill_bar.cpp:43` | `HierarchyEditorDialog` (`828×536`) | Modal `QDialog`; **no parent dim scrim**; no screen clamp | **Tier 5 `AurryDialogSheet`** — add `AurryDimScrim`, clamp to `min(828, availW-40)`, focus restore |
| **Focused Sheet** | *(NEW)* `aurry_controls.{hpp,cpp}` | `AurryConfirmSheet` (`400px`) | Did not exist (fallback was OS `QMessageBox`) | **Tier 5 Bespoke Safety Net** — replaces any unanchored critical confirm/error across macOS/Win/Linux |
| **Existing Drawer** | `long_text_drawer.cpp:19`, `column_profile_drawer.cpp` | `LongTextDrawer` & `ColumnProfileDrawer` | Already non-modal drawers! | **KEEP (Tier 3)** — already exemplary non-modal citizens |
| **Popover** | `table_diff_view.cpp:514,661` | `[⚙ 选项]` (`optionsMenu_` + `QWidgetAction`) | Anchored `QMenu` popover (good!) | **UPGRADE to shared Tier 2 `AurryPopover`** for unified `10px` heavy-stock `paintFloatingSheet` contour |
| **Popover** | `import_wizard.cpp:278` | `subObjectSelectMenu_` (`仅选部分…`) | Anchored checkable `QMenu` | **KEEP (Tier 2)** — clean checkable popover inside `ImportWizard` |
| **Context/Drop Menus** | `pipeline_panel.cpp:671,680,882,945,972,1058` | `PipelineRibbon` & `PipelinePanel` step/drill/fold menus | `addStepMenu_` & fold menu `fm` open at `QCursor::pos()` instead of chip edge | **KEEP (Tier 2 `QMenu`)** — fix `fm` & `addStepMenu_` anchoring to `chip->mapToGlobal(QPoint(0, chip->height() + 4))` |
| **Context/Drop Menus** | `main_window.cpp:1683,1832,1902`, `sql_workbench.cpp:1609`, `data_grid_view.cpp:1297,1417`, `exploratory_chart_widget.cpp:2137,2212,2270` | Workspace pill, Catalog context, SQL Run split, Grid header/cell context, Chart X/Y/`⋯` tokens | Already spatially anchored `QMenu`s (`QPoint(0, btn->height() + 4)`) | **KEEP (Tier 2 `QMenu`)** — clean, keyboard-accessible, light-dismiss |
| **OS File Dialogs** | `import_wizard.cpp:863,875`, `main_window.cpp:1669,2348,3197`, `export_dialog.cpp:324`, `exploratory_chart_widget.cpp:2262` | 7 `QFileDialog` open/save/folder pickers | Native OS filesystem pickers | **KEEP ALL 7 (OS Native)** — required desktop filesystem ergonomics |

---

## Section 2: Exact C++ Additive Architecture & Zero-Conflict Ownership Split

Designed so implementation runs cleanly in **5 non-overlapping parallel lanes** with **0 compiler/QSS warnings**, **0 temp-disk writes**, **0 broken CTests** (`test_core`, `test_engine`, `test_pipeline`, `test_ingest`, `test_ui_grid`, `test_ui_studio`, `test_e2e_ui_smoke`, `verify_constraints.sh`), and **100% Kogei & Swiss Folio visual cohesion**.

### 2.1 Exact Additive C++ Interfaces (`src/ui/theme/aurry_controls.hpp`)

```cpp
namespace aurry::ui {

// ============================================================================
// TIER 0 — AurryInlineEdit (In-Place Rename Overlay for Tree Items & Tabs)
// ============================================================================
// Spawns a transient 1px-Prussian-bordered QLineEdit directly over `targetRect`
// inside `host` (e.g. catalogTree->viewport() or AurryTabBar).
// Enter commits; Esc cancels; focusOut commits if non-empty & changed.
void beginInlineEdit(QWidget* host,
                     const QRect& targetRect,
                     const QString& initialText,
                     std::function<void(const QString& newText)> onCommit,
                     std::function<void()> onCancel = {});

// Additive 1-method hook on existing AurryTabBar (zero breaking changes):
// [[nodiscard]] QRectF tabRect(int index) const;

// ============================================================================
// TIER 1 — AurryToastHost (Non-Blocking Bottom-Center Kogei Toast Stack)
// ============================================================================
enum class ToastTone : uint8_t { Info = 0, Success, Warning, Error };

struct ToastSpec {
    ToastTone tone = ToastTone::Info;
    QString message;                   // 12–13px IBM Plex Sans SC, max 2 lines
    QString actionLabel;               // optional 1-click button ("撤销" / "打开目录" / "新建分析")
    std::function<void()> onAction;    // invoked & dismisses toast when action clicked
    int durationMs = 3500;             // 0 = sticky; Info/Success=3500, Undo=4500, Error=6000
};

class AurryToastHost : public QObject {
    Q_OBJECT
public:
    explicit AurryToastHost(QWidget* hostWindow);
    // Convenience singleton-per-window resolver (walks window() for installed host)
    static AurryToastHost* forWidget(QWidget* anyChildWidget);

    void showToast(const ToastSpec& spec);
    void info(const QString& msg, int durationMs = 3500);
    void success(const QString& msg, const QString& actionLabel = {},
                 std::function<void()> onAction = {}, int durationMs = 3800);
    void warning(const QString& msg, int durationMs = 5000);
    void error(const QString& msg, int durationMs = 6000);
    void dismissAll();
    [[nodiscard]] int activeToastCount() const noexcept;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // tracks hostWindow resize
};

// ============================================================================
// TIER 2 — AurryPopover (Anchored Light-Dismiss Heavy-Stock Popover)
// ============================================================================
// Window flags: Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint
// + Qt::WA_TranslucentBackground. Paints 10px paintFloatingSheet in 12px gutter.
// Auto-flips bottom -> top and clamps inside QScreen::availableGeometry().
class AurryPopover : public QWidget {
    Q_OBJECT
public:
    explicit AurryPopover(QWidget* parent = nullptr);

    void setContentWidget(QWidget* content);
    void setPreferredWidth(int widthPx);
    void showAnchoredTo(QWidget* anchor, Qt::Edge preferredEdge = Qt::BottomEdge, int gapPx = 4);
    void showAtGlobalPos(const QPoint& globalPos, QWidget* screenContext = nullptr);
    void dismiss();

signals:
    void aboutToShow();
    void dismissed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    QPointer<QWidget> previousFocus_;
    QWidget* content_ = nullptr;
    int preferredWidth_ = 300;
};

// Reusable Tier 2 Anchored Popover Builders (eliminate QInputDialog & destructive walls):
// 1) Anchored single-field prompt with live sanitized-name preview & inline error (stays open on false!)
void showAnchoredPromptPopover(QWidget* anchor,
                               const QString& title,
                               const QString& placeholder,
                               const QString& initialValue,
                               const QString& primaryLabel,
                               std::function<QString(const QString& raw)> previewFormatter,
                               std::function<QString(const QString& value)> onSubmitReturningError);

// 2) Anchored destructive confirmation popover (Vermilion confirm button, safe Esc default)
void showAnchoredConfirmPopover(QWidget* anchor,
                                const QString& title,
                                const QString& detail,
                                const QString& confirmLabel,
                                bool destructive,
                                std::function<void()> onConfirm);

// ============================================================================
// TIER 4 & 5 — AurryDimScrim, AurryDialogSheet & AurryConfirmSheet
// ============================================================================
class AurryDialogSheet : public QDialog {
    Q_OBJECT
public:
    explicit AurryDialogSheet(QWidget* parent = nullptr, bool dismissOnOutsideClick = false);
    ~AurryDialogSheet() override;

    void setDismissOnOutsideClick(bool enabled);
    void setTopOffsetRatio(qreal ratio); // -1.0 = vertical center (Tier 5); 0.14 = Spotlight (Tier 4)
    void positionOverParent();           // centers + clamps to QScreen::availableGeometry()
    void done(int r) override;

protected:
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override; // parent resize + scrim outside click

private:
    void ensureScrim(bool visible);
    QPointer<QWidget> scrim_;
    QPointer<QWidget> previousFocus_;
    bool dismissOnOutsideClick_ = false;
    qreal topOffsetRatio_ = -1.0;
};

// Bespoke Kogei replacement for ANY remaining unanchored QMessageBox::question / critical
class AurryConfirmSheet final : public AurryDialogSheet {
    Q_OBJECT
public:
    enum class Tone : uint8_t { Info = 0, Warning, Destructive };

    AurryConfirmSheet(Tone tone,
                      const QString& title,
                      const QString& message,
                      const QString& confirmLabel,
                      const QString& cancelLabel = QStringLiteral("取消"),
                      QWidget* parent = nullptr);

    static bool confirm(QWidget* parent, Tone tone, const QString& title,
                        const QString& message, const QString& confirmLabel,
                        const QString& cancelLabel = QStringLiteral("取消"));
};

} // namespace aurry::ui
```

### 2.2 Dual-Host Non-Modal Step Editor Architecture (`src/ui/studio/step_editors.hpp`)

To move **all 8 Pipeline Step Editors** into the **Tier 3 Non-Modal Right Drawer** with **ZERO code duplication** and **100% backward compatibility** for `test_ui_studio.cpp`:

```cpp
namespace aurry::ui {

enum class EditorLayoutMode : uint8_t {
    FloatingSheet = 0, // Wide 760–900px standalone QDialog layout (preserves all existing tests)
    SideDrawer = 1     // Compact 440–520px vertical-flow layout beside live scrollable DataGridView
};

// Base QWidget for all 8 step editor bodies (hosted EITHER in StepEditorDrawerHost OR XxxStepDialog)
class StepEditorWidget : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    [[nodiscard]] virtual StepKind stepKind() const noexcept = 0;
    [[nodiscard]] virtual PipelineStep buildStep() const = 0;
    [[nodiscard]] virtual QString headerTitle() const = 0;
    [[nodiscard]] virtual QString headerSubtitle() const = 0;
    [[nodiscard]] virtual QString primaryActionLabel() const = 0;
    [[nodiscard]] virtual QString stepLabelText() const = 0;
    virtual void setStepLabelText(const QString& label) = 0;
    [[nodiscard]] virtual bool isDirty() const noexcept { return dirty_; }
    virtual void setLayoutMode(EditorLayoutMode mode) { layoutMode_ = mode; }

signals:
    void dirtyChanged(bool dirty);
    void statusTextChanged(const QString& status);
    void submitRequested(); // triggered by Ctrl+Enter / Cmd+Return inside editor

protected:
    EditorLayoutMode layoutMode_ = EditorLayoutMode::FloatingSheet;
    bool dirty_ = false;
};

// Factory used by MainWindow's Non-Modal StepEditorDrawerHost:
std::unique_ptr<StepEditorWidget> createStepEditorWidget(
    StepKind kind,
    const PipelineStep* existing,
    const StepEditorContext& ctx,
    EditorLayoutMode layoutMode = EditorLayoutMode::SideDrawer,
    QWidget* parent = nullptr);

// Existing 8 classes (ColumnOpsStepDialog .. RawSqlStepDialog) stay 100% intact
// as thin ~25-line AurryDialogSheet wrappers around the corresponding StepEditorWidget!
// Existing editStepDialog(...) stays 100% intact for <960px fallback, detach, & unit tests!

} // namespace aurry::ui
```

#### `MainWindow` Right-Slot Choreography (`sheetSplitter`)
```
┌─────────────────────────────────────────────────────────────────────────────────┐
│ TopBar (44px)                                                                   │
├────────────┬───────────────────────────────────────────┬────────────────────────┤
│ Left       │ Architectural Folio (AurryWorkspaceCard)  │ rightPaneStack         │
│ Catalog    │  ├─ PipelineRibbon (38px, editing badge)  │ (QStackedWidget)       │
│ (232px)    │  ├─ DrillBar (0px / 34px)                 │  [0] PipelinePanel     │
│ *auto-tuck │  └─ DataGridView (LIVE, SCROLLABLE,       │      (304px Inspector) │
│  if winW   │      732px–964px wide!)                   │  [1] StepEditorDrawer  │
│  < 1280px* │      + Optional ExploratoryChart          │      (460–480px)       │
├────────────┴───────────────────────────────────────────┴────────────────────────┤
│ StatusBar (28px)          [ AurryToastHost: bottom-center pill ]                │
└─────────────────────────────────────────────────────────────────────────────────┘
```

**Exact Drawer Lifecycle & Edge-Case Rules (`MainWindow`)**:
1. **Open**: `handleAddStep(kind)` / `handleEditStep(index)` / header quick-action (`rename`/`cast`/`fill_null`/`split`):
   - If `width() < 960`: fallback cleanly to `editStepDialog(...)` (`AurryDialogSheet`).
   - Otherwise: snapshot `wasInspectorOpenBeforeDrawer_` & `wasCatalogOpenBeforeDrawer_`; if `width() < 1280 && isCatalogVisible()`, temporarily auto-collapse Catalog; construct `StepEditorWidget` in `SideDrawer` mode inside `StepEditorDrawerHost`; switch `rightPaneStack->setCurrentIndex(1)` and show at `460px` (`480px` for `ComputeWindow` / `AggregatePivot` / `JoinSetOp`); highlight editing chip on `PipelineRibbon`.
2. **Apply (`应用步骤` / `⌘↵`)**: Calls `editor->buildStep()`, pushes `⌘Z` Undo snapshot, mutates sheet pipeline, executes live query right beside the drawer, closes drawer, and restores prior `inspectorOpen` & `catalogVisible` state!
3. **Cancel (`取消` / `Esc` when drawer has focus / `✕`)**: If `!editor->isDirty()`, closes immediately and restores prior pane state. If `editor->isDirty()`, shows **Tier 2 Anchored Popover** (`放弃未应用的步骤修改？` `[继续编辑]` `[放弃]`).
4. **Detach (`[↗]` ghost button in Drawer Header)**: Extracts `editor->buildStep()` draft, closes drawer, opens `editStepDialog(kind, &draft, ctx, this)` so power users on ultrawide screens can still expand to a 900px floating sheet on demand!
5. **Switching Step / Sheet / Mode while Drawer Open**:
   - Clean draft → closes/switches immediately.
   - Dirty draft → anchored popover (`先应用` / `放弃并切换`) — NEVER silently overwrites another sheet's pipeline!
6. **Live Grid Protection & Chart Coexistence (`@dir-ux` #131 Binding Guardrails)**:
   - While `StepEditorDrawerHost` is open, scrolling, cell selection, range HUD, and `⌘C` copying inside `DataGridView` work seamlessly; clicking a column header or cell MUST NOT silently hijack `rightPaneStack` back to Tab 2 (`画像`) and discard an unsaved draft — explicit `inspectColumnProfile` / `setInspectorTab` MUST invoke the dirty-draft guard first (or close clean drawer before switching).
   - When `StepEditorDrawerHost` (`460–480px`) and `ExploratoryChartWidget` are open simultaneously at `1440×900`, keep `gridChartSplitter` balanced (`DataGrid` retains `>= 42%` height) and let `DataGridView::setAutoStretchColumns` re-layout cleanly on drawer open/close without flicker.
7. **Backward-Compatible Inspector API (`test_ui_studio.cpp` invariant)**:
   - `MainWindow::isInspectorVisible()` returns `true` when `rightPaneStack` is visible on index `0` (`PipelinePanel`).
   - Calling `setInspectorVisible(true)` or `setInspectorTab(2)` switches cleanly to `PipelinePanel` (guarding/closing drawer first).

### 2.3 Exact Zero-Conflict 5-Lane Ownership Split

| Lane | Strictly Owned Files | Deliverables | Verification Gate |
| :--- | :--- | :--- | :--- |
| **Lane M1 (`modal-controls`)** *(Wave 1 — lands first)* | `src/ui/theme/aurry_controls.{hpp,cpp}`, `src/ui/theme/theme_manager.cpp` *(minor `danger` button QSS if needed)*, `tests/test_ui_grid.cpp` *(append modality control tests only)* | Implement `beginInlineEdit`, `AurryTabBar::tabRect`, `AurryToastHost`, `AurryPopover` (+ `showAnchoredPromptPopover` / `showAnchoredConfirmPopover`), `AurryDialogSheet` (+ `AurryDimScrim`), `AurryConfirmSheet`. | `test_ui_grid` 100% PASS, 0 warnings, 0 temp-disk writes |
| **Lane M2 (`modal-steps`)** *(Wave 2 parallel)* | `src/ui/studio/step_editors.{hpp,cpp}` | Extract `StepEditorWidget` + `createStepEditorWidget(..., SideDrawer)` for all 8 step editors; convert `FloatingSubSheetDialog` #1 (Bulk IN) → `AurryPopover` & #2/#3 (`CASE WHEN`, `HAVING`) → in-drawer stacked sub-pages; responsive 2-row `FilterRowWidget` & vertical drawer layouts; keep all 8 `XxxStepDialog`s as thin `AurryDialogSheet` shells! | All 8 `test_ui_studio` step editor tests 100% PASS, `grep FloatingSubSheetDialog` = 0 |
| **Lane M3 (`modal-shell`)** *(Wave 2 parallel)* | `src/ui/studio/main_window.{hpp,cpp}`, `src/ui/studio/pipeline_panel.{hpp,cpp}`, `src/ui/studio/drill_bar.{hpp,cpp}`, `src/ui/charts/exploratory_chart_widget.cpp` *(1-line toast on PNG export)* | Install `AurryToastHost` on `MainWindow`; add `rightPaneStack` + `StepEditorDrawerHost` (Tier 3 non-modal editing + `<960px` fallback + detach); kill all 4 `QMessageBox` & 2 `QInputDialog` in `main_window.cpp` (Catalog sheet `beginInlineEdit`, Materialize `showAnchoredPromptPopover`, `DROP TABLE`/Sheet `showAnchoredConfirmPopover`, Step/Hierarchy delete Undo `AurryToast`); fix `PipelineRibbon` menu anchoring; upgrade `HierarchyEditorDialog` to `AurryDialogSheet`. | `MainWindow` tests & `test_e2e_ui_smoke` 100% PASS; `grep QMessageBox\|QInputDialog main_window.cpp` = 0 |
| **Lane M4 (`modal-sql-diff`)** *(Wave 2 parallel)* | `src/ui/studio/table_diff_view.{hpp,cpp}`, `src/ui/studio/sql_workbench.{hpp,cpp}` | Convert `DiffColumnPickerSheet` → Tier 2 `AurryPopover` (live-apply + search filter); upgrade `optionsMenu_` → `AurryPopover`; replace `sql_workbench.cpp` tab rename `QInputDialog` → `beginInlineEdit` over `editorTabBar_->tabRect(index)`; replace `saveCurrentAsView` `QInputDialog` → anchored `showAnchoredPromptPopover` on `saveViewBtn_`; replace all 3 `QMessageBox`es → `AurryToastHost`. | `testTableDiffViewReal` & `testSqlWorkbench` 100% PASS; `grep QMessageBox\|QInputDialog table_diff_view.cpp sql_workbench.cpp` = 0 |
| **Lane M5 (`modal-sheets`)** *(Wave 2 parallel)* | `src/ui/studio/command_palette.{hpp,cpp}`, `src/ui/studio/import_wizard.{hpp,cpp}`, `src/ui/studio/export_dialog.{hpp,cpp}`, `tests/test_ui_studio.cpp` *(append new modality tests)* | Upgrade `CommandPalette` to `AurryDialogSheet(parent, /*dismissOnOutsideClick=*/true)` (fixing outside-click dismiss & screen clamping); upgrade `ImportWizard` (`minW 760` adaptive) & `ExportDialog` to `AurryDialogSheet` with `AurryDimScrim` + post-export `AurryToast` (`打开目录`); append unit tests for Non-Modal Step Drawer, `TableDiffView` Popover, Inline Tab Rename, and zero-`QMessageBox` paths. | Full 10/10 CTest + `test_e2e_ui_smoke` + `verify_constraints.sh` 100% PASS |

> **FORBIDDEN TO TOUCH**: `src/core/*`, `src/engine/*`, `src/pipeline/*`, `src/ingest/*`, `tests/integration/verify_constraints.sh`.

---

## Section 3: Binding Visual, Spatial, Keyboard & Cross-Platform Rules

Every remaining surface MUST obey these non-negotiable physical and interaction laws:

### 3.1 Backdrop Scrim & Elevation Physics (*Kogei & Swiss Folio*)
1. **No Scrim on Tiers 0–3**: Inline edits, Toasts, Anchored Popovers, and the Non-Modal Right Step Drawer NEVER dim the canvas — the analyst's data table remains at 100% legibility and interactivity.
2. **Calibrated Scrim on Tiers 4–5 ONLY**:
   - **Light (*Museum Rag*)**: `rgba(24, 23, 21, 0.18)` (`alpha = 46`, warm Sumi ink veil — NEVER cool slate-blue `#0F172A`!).
   - **Dark (*Leica Basalt*)**: `rgba(0, 0, 0, 0.46)` (`alpha = 117`, neutral carbon veil — NEVER indigo-tinted `#020617`!).
   - Scrim automatically tracks `MainWindow` resize and cleans up deterministically in `done(int)` and `~AurryDialogSheet()`.
3. **Heavy-Stock Contour & Anti-AI-Slop Craft (`paintFloatingSheet`, `@dir-craft` #134 Binding Guardrails)**:
   - Tier 1 Toast: `8px` radius, `12px` shadow gutter, matte `bg_popover`, `1px border_strong`, thin `2.5–3px` left semantic rail (`semantic_added` / `accent` / `semantic_changed` / `semantic_removed`), `12px` text (max 2 lines), **plain text / underlined Prussian action link (`撤销` / `打开目录`) — NEVER a bright filled button inside a toast**, ZERO tinted icon circles, ZERO gradient/glow.
   - Tier 2 Popover: `10px` radius, `12px` shadow gutter, `bg_popover`, `1px border_strong`, `paintFloatingSheet(..., radialTopGlow = false)`, `Qt::NoDropShadowWindowHint` (kills OS double-shadow artifact on macOS/Windows).
   - Tier 4 & 5 Sheets: `10px` radius, `14px` shadow gutter, `bg_popover`, `1px border_strong`, `specular_top` whisper chamfer, `radialTopGlow` strictly OFF.
   - Tier 3 Non-Modal Drawer: Flush architectural plane (`bg_surface`, `0px` shadow gutter, crisp `1px` `border_hairline` left seam against `AurryWorkspaceCard`, **ZERO rounded card-inside-drawer wrapping**); compact 2-line `FilterRowWidget` in `SideDrawer` mode uses calm `1px` hairlines with **NO bulky boxed nested cards**.

### 3.2 Keyboard, Click-Outside & Focus Discipline (Zero Trap Law)
1. **Universal `Esc` Hierarchy** *(innermost surface wins — NEVER fires multiple handlers on one `Esc`!)*:
   - Open `QMenu` / `AurryPopover` / `AurryInlineEdit` → closes ONLY that popover/inline edit, restores focus to its trigger widget.
   - Open Tier 4 `CommandPalette` or Tier 5 `AurryDialogSheet` → `reject()`s sheet (or requests async cancel if `ImportWizard`/`ExportDialog` worker is active), restores focus to `previousFocus_`.
   - Focused Tier 3 `StepEditorDrawerHost` → closes drawer (with anchored dirty guard if modified), restores focus to `DataGridView`.
   - Running async query (`cancelQueryBtn` visible) → cancels DuckDB query.
2. **Commit Shortcuts**:
   - Tier 0 Inline Edit & Tier 2 Prompt Popover: `Enter` / `Return` commits immediately.
   - Tier 3 Non-Modal Step Drawer & Tier 5 Focused Sheets: `⌘↵` (`Ctrl+Return` on Windows/Linux) commits immediately from ANY child input (even inside `QPlainTextEdit` SQL/Expression editors!); plain `Enter` inside single-line `QLineEdit` does NOT accidentally submit multi-field forms unless focus is on the primary button.
3. **Click-Outside Law**:
   - **Tier 2 (`AurryPopover`) & Tier 4 (`CommandPalette`)**: Clicking outside ALWAYS dismisses cleanly (zero silent ignore, zero macOS beep!).
   - **Tier 3 (`StepEditorDrawerHost`)**: Clicking outside interacts LIVE with the `DataGridView`, Catalog, or Ribbon — NEVER closes the drawer!
   - **Tier 5 (`ImportWizard`, `ExportDialog`, `HierarchyEditorDialog`, `AurryConfirmSheet`)**: Clicking outside on the dim scrim does NOT dismiss (protects multi-field user input from accidental data loss).
4. **Cooper's Safe Default Focus Law**:
   - On destructive confirmations (`DROP TABLE`, delete multi-step sheet), initial keyboard focus lands on **`取消`** — NEVER on the Vermilion **`确认删除`** button!
   - On `CommandPalette`, focus lands on `searchEdit_`.
   - On `AurryInlineEdit` / `AurryPromptPopover`, focus lands on the text input with full text selected (`selectAll()`).
   - On `StepEditorDrawerHost`, focus lands on the primary configuration field (e.g., first filter value / SQL editor / rename box — NOT the step-name header field!).
5. **Inline Rename Drift Guard & Undo Toast Stale-Action Guard (`@dir-ux` #131 Binding Guardrails)**:
   - `beginInlineEdit` installs an event filter on `host` (and enclosing scrollbars) to commit/dismiss immediately on parent `QEvent::Resize`, `QEvent::Wheel`, or scrollbar value change so the overlay `QLineEdit` NEVER drifts off its `QTreeWidgetItem` or `AurryTabBar` tab.
   - Any `[撤销]` action attached to a step-delete `AurryToast` MUST capture `{targetSheetId, expectedUndoDepth}` and verify both match before invoking `undoActiveSheet()` (no-op + dismiss if the analyst already switched sheets or manually pressed `⌘Z`). Per `@dir-scope` (#132), wire `[撤销]` strictly to existing per-sheet `undoActiveSheet()` + 1-slot hierarchy undo — NEVER add a separate global undo manager or notification history drawer.

### 3.3 Viewport Clamping, Multi-Monitor & Cross-Platform Safety
1. **Zero Screen Clipping**: Every Tier 2 `AurryPopover`, Tier 4 `CommandPalette`, and Tier 5 `AurryDialogSheet` clamps its target `QRect` inside `QGuiApplication::screenAt(anchorOrParentCenter)->availableGeometry().adjusted(8, 8, -8, -8)` (falling back to `QGuiApplication::primaryScreen()`).
2. **Adaptive Sheet Sizing**: `ImportWizard` sizes to `min(968, availW - 32) × min(656, availH - 32)` (`minW = 760`); `HierarchyEditorDialog` sizes to `min(828, availW - 32) × min(536, availH - 32)` so 13" laptops at `125%/150%` DPI scaling never lose the `AurrySheetFooter`.
3. **Zero OS Alert Boxes & Zero Cross-Platform Drift**:
   - Enforced static audit gate:
     - `grep -rn "QMessageBox" src/` → **0 matches**
     - `grep -rn "QInputDialog" src/` → **0 matches**
     - `grep -rn "FloatingSubSheetDialog" src/` → **0 matches**
   - All typography uses embedded Stack C fonts (`Inter`, `IBM Plex Sans SC`, `JetBrains Mono`) with strict `>= 12px` CJK floor, exact integer `px`, and CJK+digit half-spaces (`240 行 · 9 列`, `共 4 列`).
   - All custom indicators draw in-memory via `AurryCraftStyle` (`QProxyStyle` over `Fusion`) + `QPainter` — **0 temp-disk writes**, **100% deterministic in `QT_QPA_PLATFORM=offscreen` CI & screenshots**, **0 `verify_constraints.sh` violations**.

---

## Appendix — Quick Verification Gate for Post-Merge Audit

1. **Static Modality Purity Check**:
   - `grep -rnE "QMessageBox|QInputDialog|FloatingSubSheetDialog|DiffColumnPickerSheet" src/ui/` returns **0 lines**.
2. **Live Ergonomics Check (`1440×900` Light & Dark)**:
   - Open `orders_2025` → click `+ 步骤 → 条件筛选`: `460px` Non-Modal Right Drawer opens beside live `~732–964px` scrollable `DataGridView`; scrolling grid & copying cells works live; bulk `IN` opens `AurryPopover` without stacking modals; `⌘↵` applies & closes drawer.
   - Double-click SQL tab or right-click Catalog sheet → `重命名`: edits **directly inline** (zero popup).
   - Click `TableDiffView` `[主键]` / `[对比列]` / `[⚙ 选项]`: all three open cohesive anchored `AurryPopover`s directly beneath their buttons.
   - Delete a pipeline step → bottom-center `AurryToast` appears with `[撤销]` button without blocking grid; export finishes → `AurryToast` appears with `[打开目录]` button.
   - Press `⌘K` → click dimmed canvas outside `CommandPalette` → dismisses instantly and restores prior focus.
3. **Automated Test & Compliance Gate**:
   - `ctest --output-on-failure` (**100% PASS, 0 compiler/QSS warnings**) + `tests/integration/verify_constraints.sh` (**100% PASS**).
