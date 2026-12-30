# Aurry v4 Inter-Region Interaction, Top/Bottom Bar Architecture & Cross-Pane Harmony Audit

**Author**: `dir-harmony` — International Master of Inter-Region Interaction, Top/Bottom Bar Architecture & Cross-Pane Cohesion (Tier-1 Overall Direction Board)  
**Design Lineage**: Hiroshi Ishii (*Tangible Continuity*) × Bret Victor (*Immediate Reactive Linkage*) × Apple macOS CoreUI Window/Toolbar Architecture × Figma / Linear / Things 3 Cross-Panel Choreography  
**Audit Mode**: 100% Read-Only Forensic Audit of Live C++26 / Qt 6 Source Code (`src/ui/` & `tests/`)  
**Harmonized Governance**: 100% compliant with [`docs/ui_v4_constitution.md`](file:///Users/kkxx/Documents/antigravity/aurry/docs/ui_v4_constitution.md) (*Kogei & Swiss Folio*, Anti-AI-Slop Veto Law, Stack C Embedded Fonts `>= 12px` CJK, Zero Temp-Disk Writes), [`docs/scope_audit_v4.md`](file:///Users/kkxx/Documents/antigravity/aurry/docs/scope_audit_v4.md), and [`docs/modality_audit_v4.md`](file:///Users/kkxx/Documents/antigravity/aurry/docs/modality_audit_v4.md)

---

## Executive Summary — Closing the Gap From "Clean Widgets" to a "10/10 Unified Instrument"

A desktop instrument is judged subconsciously within the first 300 milliseconds not by individual widgets in isolation, but by its **seams, datums, bars, and cause-and-effect lockstep**: whether the Top Bar stays rock-steady when switching modes, whether horizontal rules sweep cleanly across adjacent columns without jagged 7–14px stair-steps, whether two neighboring panels share a single `1px` Swiss rule instead of colliding into a `2–3px` muddy trench, whether the Bottom Status Bar speaks with singular authority rather than echoing mode-local bars 20px above it, and whether every cross-pane interaction reacts instantaneously without stale indicators, redundant queries, or floating-overlay collisions.

Our line-by-line forensic inspection of `src/ui/` uncovered **26 concrete boundary, datum, bar, and choreography defects** hiding directly at the seams between Aurry's panes:

| Audit Pillar | Concrete Forensic Defects Found in Live `src/ui/` | Post-Harmony Target State |
| :--- | :--- | :--- |
| **A. Top Bar (`44px`) Architecture** | **4 defects**: `viewModeSeg` sits **`-70.5px` off-center** in Analysis and **jumps `+18px`** on mode switch; `cmdPaletteBtn` & `+ 导入` **lurch `+36px`** when `inspectorToggleBtn` hides; dirty dot shifts center `+7px` and collides with `232px` Catalog seam; long `.aurrydb` filenames overflow without elision. | **True `0.0px`-drift 3-column symmetric center** (`1024px–3840px`), outer mirror symmetry (`SidebarLeft` ↔ `SidebarRight`), fixed-slot right cluster (`0px` horizontal jump across all 4 modes), clean elided workspace pill. |
| **B. Bottom Status Bar (`28px`) & Spatial Trinity** | **5 defects**: SQL EXPLAIN repeats `"总耗时 … · 热点 …"` **twice**; SQL Results repeats row/col/ms **twice**; Table Diff repeats the 4 KPI counts already shown in `22px` Ledger; switching modes leaves **stale StatusBar text from previous mode**; **`AurryToastHost` directly collides with `SelectionHudPill`** (`130×27px` overlap at `1024px` and **100% full-body overlap at `1440px`** when `480px` Step Drawer is open!); `12px` shadow gutters clip `4px` of `paintFloatingSheet`'s bottom drop shadow. | Single-source-of-truth per-mode telemetry matrix (`0` duplicates, `0` cross-mode bleed), live semantic status dot (Patina/Prussian/Ochre/Vermilion), unified `Esc` cancel (incl. Table Diff), canvas-centered `AurryToastHost` with automatic lift above `SelectionHudPill` (**`0px` collision at every width**) and `16px` shadow gutter. |
| **C. Horizontal Datums, Planes & Splitters** | **8 defects**: Jagged **`82px` / `89px` / `79px` / `96px`** stair-step across Catalog / Ribbon / Inspector / Step Drawer; **7 distinct `2px`–`3px` double/triple-border seam collisions**; `AurryWorkspaceCard` `2px` inner margin creates **notched divider ends & sharp corners poking through `6px` arcs**; flush `StepEditorDrawerHost` clashes with floating center folio; all 5 `QSplitter`s have **`1px` impossible-to-grab handles**. | **Single Immutable Horizontal Datum System** (`H0 = 44px`, `H1 = 91px`, `H2 = 125px`, `H3 = 153px`) across ALL 3 columns & ALL 4 modes; unified `AurryWorkspaceCard` folio housing `[centerInner \| rightPaneStack]`; **0 double borders**; `AurryHairlineSplitter` (`1px` crisp visual rule + **`7px` magnetic drag hit-target**). |
| **D. Cross-Block Interactive Choreography** | **9 defects**: **Sort indicator bug** (`DataGridView::setQuery()` erases sort state so clicking column header twice NEVER toggles ASC→DESC!); **5× redundant DuckDB chart queries** per step execution causing flicker; Chart filter badge stays **stale** after Undo/Disable/Time-Travel; `LongTextDrawer` spawns a **4th column** colliding with `StepEditorDrawerHost`; missing dirty-draft drawer guards on mode/sheet/profile switch & header quick-actions; Catalog active highlight & double-click break in SQL mode; `DrillBar` nested rounded box artifact. | **100% deterministic 5-way lockstep** (`Catalog ↔ Ribbon ↔ Grid ↔ Chart ↔ RightPane`), single-pass chart refresh, persistent pipeline-derived sort indicator, unified `rightPaneStack` (`[Inspector \| StepDrawer \| LongText]`), full dirty-draft guard coverage, SQL-aware Catalog interaction. |

---

## Audit A — Top Bar (`44px`) Architecture & Zero-Jump Stability Across All 4 Modes

### A.1 Forensic Diagnosis of Current `main_window.cpp:2513-2625`

In [`main_window.cpp:2610-2624`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L2610-L2624), `studioTopBar` (`44px`) uses a single flat `QHBoxLayout` with two equal springs (`addStretch(1)` on left and right of `viewModeSeg`):

```
[SidebarLeft 28] [Mark 22] [Aurry 39] [/ 6] [workspacePill ~88..280] [dirty 0|6] <-- stretch --> [viewModeSeg ~324] <-- stretch --> [⌘K 210] [+导入 66] [SidebarRight 0|28] [☾ 28]
```

**Exact Measured Horizontal Failures at `1440×900` (`W_inner = 1416px`)**:
1. **Severe Mathematical Off-Center Drift**: With equal springs, `viewModeSeg` centers at $X = W/2 + (W_{\text{left}} - W_{\text{right}})/2$.
   - **Analysis Mode** (`W_left = 215px`, `W_right = 356px`): `viewModeSeg` is shifted **`-70.5px` LEFT of true window center**!
   - **Welcome / SQL / Table Diff** (`inspectorToggleBtn` hidden → `W_right = 320px`): `viewModeSeg` is shifted **`-52.5px` LEFT** — **jumping `+18px` horizontally on every mode switch!**
   - **Long `.aurrydb` filename** (e.g., `2025_q4_consolidated_ledger.aurrydb`, `~230px` pill): `workspacePillBtn` has no `maximumWidth` or elision, pushing `W_left` to `360px` and **shoving `viewModeSeg` `+72.5px` rightward**!
   - **Dirty state toggle** (`dirtyDot->setVisible(true)`): adds `6px + 8px spacing = 14px` to `W_left`, **jittering `viewModeSeg` `+7px` right** on the first edit!
2. **Right-Cluster Horizontal Lurch (`36px`)**: Hiding `inspectorToggleBtn` (`main_window.cpp:1399`) when switching `数据分析 → SQL / 表对比 / 欢迎页` causes `cmdPaletteBtn` (`⌘K`) and `importBtn` (`+ 导入`) to **jump `36px` rightward**, breaking spatial muscle memory.
3. **Asymmetrical Sidebar Controls**: `catalogToggleBtn` (`SidebarLeft`) is pinned to the far-left edge (`x = 12`), whereas `inspectorToggleBtn` (`SidebarRight`) is awkwardly wedged *between* `+ 导入` and `Theme ☾` instead of mirroring `SidebarLeft` at the far-right edge (`x = W - 40`).
4. **Catalog Seam Collision (`x = 232px`)**: `workspacePillBtn` ends at `x ≈ 227px` and `dirtyDot` sits at `x = 235..241px`, straddling straight across the `232px` Left Catalog vertical seam below.
5. **Narrow `1024px` Overflow Risk**: In a true 3-column symmetric layout at `W = 1024px`, each outer zone receives `(1024 - 24 - 324 - 16) / 2 = 330px`. A fixed `210px` `cmdPaletteBtn` pushes the right cluster to `356px`, clipping by `26px` unless `cmdPaletteBtn` flexes responsively!

### A.2 Locked Top Bar (`44px`) Contract — True 3-Column Symmetric CoreUI Geometry

Replace the flat `QHBoxLayout` on `studioTopBar` with a **3-column true-center architecture**:

```
┌───────────────────────────────────────────────────────────────────────────────────────────────────────────────┐
│ TopBar (44px, bg_chrome, 1px bottom hairline at y = 43.5 — Datum H0)                                          │
│                                                                                                               │
│ [Left Zone: stretch=1, Ignored]        [Center Zone: stretch=0]          [Right Zone: stretch=1, Ignored]     │
│ [⌘B] [Mark] Aurry / [workspace ▾]      [ 数据分析 | SQL 工作台 | 表对比 ]   [🔍 搜索… ⌘K] [+导入] | [☾] [⌘\]     │
│  ^x=12                                      ^EXACT W/2 ± 0.0px                                         ^W-40  │
└───────────────────────────────────────────────────────────────────────────────────────────────────────────────┘
```

**Binding Implementation Rules**:
1. **Exact Mathematical Centering (`0.0px` Drift from `1024px` to `3840px`)**:
   - Place `leftZone` (`QWidget`, `QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed)`), `viewModeSeg` (`QSizePolicy::Fixed`), and `rightZone` (`QWidget`, `QSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed)`) in `topLay` with stretch factors **`1 : 0 : 1`**, `margins(12, 0, 12, 0)`, `spacing(8)`.
   - Because `leftZone` and `rightZone` both declare `QSizePolicy::Ignored` horizontally, Qt's `QBoxLayout` ALWAYS assigns them **mathematically identical pixel widths** $\lfloor(W_{\text{win}} - 24 - W_{\text{seg}} - 16) / 2\rfloor$, locking `viewModeSeg` to **exact `W / 2 ± 0.5px`** regardless of filename length, dirty state, or mode!
2. **Outer Mirror Symmetry & Zero-Jump Right Cluster**:
   - Reorder Right Zone to: `[addStretch(1)] [cmdPaletteBtn] [8px] [importBtn] [6px] [1×16px hairline sep] [6px] [themeToggleBtn] [4px] [inspectorToggleBtn]`.
   - `catalogToggleBtn` (`SidebarLeft`) sits at `x = 12..40`; `inspectorToggleBtn` (`SidebarRight`) mirrors it at `x = W - 40 .. W - 12`.
   - **NEVER hide `inspectorToggleBtn`** on Welcome / SQL / Table Diff! Instead, keep its `28×28` slot permanently occupied with `setEnabled(mode == 0 && !onWelcome)` (rendering `IconId::SidebarRight` in `text_faint` when disabled, tooltip `"右侧检查器（打开分析工作表后可用）"`, mirroring Apple Xcode / Keynote / Nova). **Result: `0px` horizontal jump of `⌘K`, `+ 导入`, `☾`, and `viewModeSeg` across all 4 modes!**
3. **Responsive `cmdPaletteBtn` Width Budget (`1024px` Safe)**:
   - Replace `setFixedSize(210, 28)` with `setFixedHeight(28)`, `setMinimumWidth(144)`, `setMaximumWidth(196)`, `QSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed)`.
   - Verified `1024px` budget: Right Zone available = **`330px`**; needed at `cmdPaletteBtn = 152px`: `152 + 8 + 66 + 6 + 1 + 6 + 28 + 4 + 28 =` **`299px <= 330px`** (31px safety margin!). At `1440px`: available = `538px`, needed = `343px`.
4. **Zero-Jitter Elided Workspace Pill**:
   - Tighten brand rhythm: `[SidebarLeft 28] [8px] [BrandMark 22] [6px] [Aurry] [6px] [/] [4px] [workspacePillBtn]`.
   - Clamp `workspacePillBtn` to `setMaximumWidth(184)` and elide display text via `QFontMetrics::elidedText(name, Qt::ElideMiddle, 142)` (preserving full filename + `.aurrydb` extension in tooltip).
   - Keep `dirtyDot` (`6×6` ochre indicator) **permanently occupying its `6px` layout width** (`alpha = 0` transparent when clean, `semantic_changed` when dirty) so first-edit dirty transition causes **`0px` horizontal jitter**.
5. **Zero Action Duplication Across Top Bar vs Mode Bars**:
   - Top Bar exclusively owns global shell navigation (`⌘B`, Workspace `.aurrydb`, `数据分析 | SQL | 表对比`, `⌘K`, `+ 导入`, `☾`, `⌘\`).
   - Change `PipelinePanel::collapseBtn_` icon (`pipeline_panel.cpp:1914`) from duplicate `IconId::SidebarRight` to **`IconId::Close`** (`12px` quiet `✕`), matching `StepEditorDrawerHost`, `ColumnProfileDrawer`, and `LongTextDrawer`.

---

## Audit B — Bottom Status Bar (`28px`) Global Cohesion, Anti-Duplication & Bottom Spatial Trinity

### B.1 Forensic Diagnosis of Status Bar Duplications & Stale State Bugs

1. **Double-Printed SQL EXPLAIN & Result Telemetry** ([`sql_workbench.cpp:1512, 2046, 2116`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/sql_workbench.cpp#L2116) + [`main_window.cpp:3542`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L3542)):
   - `SqlWorkbench` paints `"总耗时 1.32 ms · 热点 窗口计算 78.1%"` in `bottomTelemetryLabel_` AND immediately emits the **exact same string** via `queryStatusChanged(...)` into `MainWindow::statusMetricsLabel` right below it! Same exact duplication occurs for `"219 行 · 11 列 · 4.2 ms"` on SQL Results.
2. **Double-Printed Table Diff Counts** ([`table_diff_view.cpp:1182`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/table_diff_view.cpp#L1182)):
   - `TableDiffView` renders a full-width `50px` Swiss Financial Ledger KPI strip with `22px` counts (`总计行 23 | 新增 3 | 删除 1 | 变更 2 | 一致 17`), then echoes `"表对比 · 共 23 行 · 新增 3 · 删除 1 · 变更 2"` in the Bottom Status Bar!
3. **Cross-Mode Stale Telemetry Bleed Bug** ([`main_window.cpp:1395-1413, 3707-3720`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L3707-L3720)):
   - `MainWindow` holds only a single `statusMetricsLabel` with NO per-mode memory. Running Table Diff and pressing `⌘1` (Analysis) or `⌘2` (SQL) leaves `"表对比 · 共 23 行…"` stuck permanently in the Status Bar while viewing an unrelated Analysis sheet or SQL tab!
4. **Hardcoded Static Green Status Dot & Dual Stop Buttons**:
   - `statusLiveDot` ([`main_window.cpp:1503`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L1503)) stays green (`semantic_added`) even while a query is running or after an error!
   - During SQL execution, BOTH `SqlWorkbench::stopBtn_` (`停止`) AND `MainWindow::cancelQueryBtn` (`停止查询`) appear simultaneously as two separate red danger buttons. Meanwhile, Table Diff grid queries aren't wired to `cancelQueryBtn` at all!

### B.2 Locked Mode-by-Mode Bottom Status Bar (`28px`) Contract (ZERO Duplication!)

Maintain **`std::array<StatusEntry, 3> statusPerMode_`** (`{StatusTone tone, QString leftText, QString rightContextText, bool running}`) inside `MainWindow::Impl`. Switching modes swaps Status Bar content instantaneously (`0ms` stale bleed).

**Status Dot Semantic Color Grammar (`6×6px` solid dot)**:
- `Ready`: `semantic_added` (Botanical Patina)
- `Running`: `accent` (Mineral Prussian Ink) + `cancelQueryBtn` (`■ 停止 (Esc)`) shown
- `Warning / Time-Travel / Drill`: `semantic_changed` (Mineral Ochre)
- `Error`: `semantic_removed` (Editorial Vermilion)

| Mode | Mode-Local Strip Owns (Zero Overlap!) | Global `28px` Status Bar — Left Telemetry | Global `28px` Status Bar — Right Utility |
| :--- | :--- | :--- | :--- |
| **Welcome (0 sheets)** | Monograph footer: **Shortcuts ONLY** (`⌘K 命令 · ⌘I 导入 · ⌘E 导出 · ⌘⇧D 外观`) — remove duplicate `welcomeFooterEngine` label! | `[● Patina] DuckDB 2.0 本地引擎 · N 张数据表 · 100% 离线就绪` | Quiet workspace state (`临时工作区` or `.aurrydb` filename); `千分位` hidden |
| **Analysis (Active Sheet)** | `PipelineRibbon` (steps + actions); `DrillBar` (active banner) | `[●] 219 行 · 11 列 · 8.7 ms` (or `[● Prussian] 查询执行中… [■ 停止 (Esc)]`, `[● Ochre] 时间旅行预览 · 第 1 步 · 219 行`, `[● Vermilion] 查询失败…`) | Quiet `3 步` (or `已筛选`) · `千分位` switch |
| **SQL Workbench** | `bottomTabStrip_` owns **ONLY** tab switching + `[精简视图 · 已折叠 N 个内部投影]` + `[展开]` — **REMOVE `bottomTelemetryLabel_` completely!** | Dynamically synced with active `bottomTabBar_` index:<br>• Tab 0 (`查询结果`): `[●] 查询 1 · 219 行 · 11 列 · 4.2 ms`<br>• Tab 1 (`执行计划`): `[●] 执行计划 · 总耗时 1.32 ms · 热点 窗口计算 78.1%`<br>• Tab 2 (`执行消息`): `[●] 执行消息 · 共 N 条 · 最近耗时 4.2 ms` | Live SQL cursor telemetry **`行 4, 列 12`** (`11px monoFont`, `text_muted`) · `千分位` switch *(hide duplicate `SqlWorkbench::stopBtn_` when embedded, or keep ONLY toolbar `■ 停止` and suppress `cancelQueryBtn` in SQL mode — **recommended: single unified StatusBar `[■ 停止 (Esc)]` across ALL 3 modes**, hiding `SqlWorkbench::stopBtn_` when hosted inside `MainWindow`!)* |
| **Table Diff** | `50px LedgerKpiStrip` owns `总计 / 新增 / 删除 / 变更 / 一致` + `%` | `[●] 基准 orders_snapshot_a ⇄ 对比 orders_snapshot_b · 主键 order_no` + active filter/tolerance ONLY when non-default (`· 筛选：仅变更 · 容差 0.01`) — **ZERO repetition of KPI counts!** | `合并对照` / `并排双列` · `千分位` switch |

### B.3 Bottom Spatial Trinity Collision Audit & Zero-Collision Geometry Math

Forensic pixel audit of the 4 bottom-edge layers in `MainWindow` (`y = 0` at window top, `H` = window height):

| Layer | Current Code Source | Current Coordinates (`H = 900`, `W = 1024` / `1440`) | Exact Forensic Failure |
| :--- | :--- | :--- | :--- |
| **1. `StatusBar`** | `main_window.cpp:3034` | `y = [H - 28, H]` (`28px`) | Clean anchor (`H - 28 = 872`). |
| **2. `DataGridView` H-ScrollBar** | `theme_manager.cpp:1143` | `y = [H - 43, H - 35]` (`8px` inside `AurryWorkspaceCard` bottom at `H - 35`) | Viewport shrinks upward to `vp.bottom() = H - 43` when horizontal overflow exists. |
| **3. `SelectionHudPill`** | `data_grid_view.cpp:178-186, 567-576` | Card `y = [H - 79, H - 49]` (no H-bar) or `[H - 87, H - 57]` (with H-bar); `innerW` up to **`660px`**; right edge at `vp.right() - 14`. | **a)** `kShadowMargin = 12px` clips `4px` of `paintFloatingSheet`'s outer drop shadow (`kExpand[0]=10 + kOffsetY[0]=6 = 16px`!).<br>**b)** At `W = 1024px` (Catalog open), a `410px` pill spans **`x = [592, 1002]`**.<br>**c)** At `W = 1440px` (`480px` Step Drawer open), a `410px` pill spans **`x = [528, 938]`**. |
| **4. `AurryToastHost`** | `aurry_controls.cpp:2092-2114` | Card `y = [H - 76, H - 40]` (`12px` above StatusBar); centered to **full `hostWindow_` width**:<br>• At `W = 1024` (`420px` card): **`x = [302, 722]`**<br>• At `W = 1440` (`420px` card): **`x = [510, 930]`** | **CRITICAL COLLISIONS**:<br>• At **`1024px` Analysis**: overlaps `SelectionHudPill` by **`130px × 27px`**!<br>• At **`1440px` + Step Drawer (`480px`)**: **100% FULL-BODY OVERLAP** (`x = 510..930` vs `528..938`, `y = H-76..H-40` vs `H-79..H-49`)!<br>• `kToastShadowGutter = 12px` clips `4px` of the `16px` bottom drop shadow! |

**Locked Spatial Trinity Zero-Collision Protocol (4 Surgical Fixes)**:
1. **Fix `16px` Bottom Shadow Gutter Across All Floating Surfaces**:
   - In `aurry_controls.cpp`, raise `kToastShadowGutter` (`12 → 16`) and `kPopoverShadowGutter` (`12 → 16`), and in `data_grid_view.cpp`, raise `SelectionHudPill::kShadowMargin` (`12 → 16`) — matching `paintFloatingSheet`'s exact `kExpand[0] + kOffsetY[0] = 10 + 6 = 16px` shadow envelope (**zero hard shadow clipping!**).
2. **Center `AurryToastHost` Over Active Workspace Folio (Not Full Window)**:
   - Add `void setAnchorBoundsProvider(std::function<QRect()> provider)` on `AurryToastHost`.
   - `MainWindow` supplies the live horizontal rect of the active content canvas (`analysisFolio` / `sqlFolio` / `diffFolio` / `welcomeCanvas`, mapped to `MainWindow` coords).
   - Toast X-center aligns optically to the active data canvas (never straddling Catalog or Step Drawer vertical seams!).
3. **Deterministic Vertical De-Confliction With `SelectionHudPill`**:
   - Inside `AurryToastHost::relayoutToasts()`, query any visible `QWidget` named `"selectionHudPill"` inside `hostWindow_`:
     - Compute the pill's visible card rect in `hostWindow_` coordinates (`pillCardRect`).
     - If the toast's horizontal span `[toastCardLeft, toastCardRight]` intersects `[pillCardRect.left() - 8, pillCardRect.right() + 8]`, automatically set `curCardBottom = std::min(curCardBottom, pillCardRect.top() - 8)`!
   - **Result**: When no selection HUD overlaps, Toast sits gracefully at `12px` above StatusBar (`y_bottom = H - 40`); when a wide selection HUD is active at `1024px` or inside a Drawer-narrowed folio, Toast lifts cleanly `8px` above the Selection HUD (`y_bottom = H - 87` / `H - 95`) — **0px overlap guaranteed across every resolution & pane state!**
4. **Adaptive Compact `SelectionHudPill` at Narrow Viewports**:
   - Clamp `SelectionHudPill` `innerW <= std::min(460, vp.width() - 32)`. When `vp.width() < 640`, drop the trailing `· 范围 min–max` clause (keeping `%1 格 · 求和 %2 · 均值 %3` at `~220px` wide) so even with a `480px` drawer open at `1024px`, the HUD stays featherweight and legible.

---

## Audit C — Unified Horizontal Datum System, Folio Plane Continuity & Magnetic Hairline Splitters

### C.1 Forensic Pixel Map — Current Jagged Stair-Steps & 7 Double-Border Collisions

Measured directly from live source code (`y = 0` at `MainWindow` top, `TopBar` ends at `y = 44`):

```
CURRENT STATE (Jagged Stair-Steps + Half-Floating/Half-Flush + Double Borders):
y=44  ═══════════════════════════ TopBar Bottom (H0) ═════════════════════════════
      │ Catalog (bg_chrome) │ 6px moat │ AurryWorkspaceCard (6px r) │ Flush Drawer!
y=50  │ [catHdr 32px]       │          │ ┌────────────────────────┐ │ [SheetHdr 52px]
      │                     │          │ │ [Ribbon 38px]          │ │ (bg_surface,
y=79  │                     │          │ │         (Inspector 35px│─┼── square corner!)
y=82  │ (no rule)           │          │ │          ends at y=79!)│ │
y=89  │                     │          │ ├────────────────────────┤ │
y=96  │                     │          │ │ (2px notch at ends!)   │ ├── (StepDrawer
      │                     │          │ │                        │ │    ends at y=96!)
      └── 2px double seam ──┘          └─── 2px/3px double seam ──┴──
```

**Complete Inventory of ALL 7 Double/Triple-Border Collisions Caught in `src/ui/`**:

| # | Exact Seam | Border #1 (Source) | Border #2 / #3 (Source) | Visual Artifact |
| :-: | :--- | :--- | :--- | :--- |
| **B1** | `catalogPanel` ↔ `bodySplitter` | `QWidget#catalogPanel { border-right: 1px }` ([`studio_helpers.hpp:100`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/studio_helpers.hpp#L100)) | `bodySplitter->setHandleWidth(1)` (`QSplitter::handle` `border_hairline`, [`theme_manager.cpp:900`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/theme/theme_manager.cpp#L900)) | `2px` thick seam + `6px` chrome moat + `1px` folio left rim = **triple boundary!** |
| **B2** | `sheetSplitter` ↔ `PipelinePanel` | `sheetSplitter->setHandleWidth(1)` ([`main_window.cpp:2983`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L2983)) | `QWidget#pipelinePanel { border-left: 1px }` ([`studio_helpers.hpp:103`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/studio_helpers.hpp#L103)) | `2px` muddy vertical seam |
| **B3** | `sheetSplitter` ↔ `StepEditorDrawerHost` | `sheetSplitter->setHandleWidth(1)` | `StepEditorDrawerHost::paintEvent` `drawLine(0.5, 0, 0.5, h)` ([`main_window.cpp:179`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L179)) | `2px` vertical seam + floating-vs-flush corner clash |
| **B4** | `PipelinePanel` Tab 2 ↔ `ColumnProfileDrawer` | `sheetSplitter` (`1px`) + `pipelinePanel` (`1px`) | `ColumnProfileDrawer { border-left: 1px }` ([`column_profile_drawer.cpp:1043`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/grid/column_profile_drawer.cpp#L1043)) | **TRIPLE `3px` vertical border** on Inspector Tab 2 (`画像`)! |
| **B5** | `PipelinePanel::stepsSplitter_` ↔ `stepDetailPane` | `stepsSplitter_->setHandleWidth(1)` ([`pipeline_panel.cpp:1141`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/pipeline_panel.cpp#L1141)) | `QWidget#stepDetailPane { border-top: 1px }` ([`pipeline_panel.cpp:1895`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/pipeline_panel.cpp#L1895)) | `2px` thick horizontal seam |
| **B6** | `SqlWorkbench::splitter_` ↔ `bottomTabStrip_` | `splitter_->setHandleWidth(1)` ([`sql_workbench.cpp:1460`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/sql_workbench.cpp#L1460)) | `QWidget#sqlBottomTabStrip { border-top: 1px }` ([`sql_workbench.cpp:2497`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/sql_workbench.cpp#L2497)) | `2px` thick horizontal seam |
| **B7** | Every `AurryTabBar` Container (`tabHeader_`, `editorTabStrip_`, `bottomTabStrip_`) | `AurryTabBar::paintEvent` draws `1px` bottom rule ([`aurry_controls.cpp:950`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/theme/aurry_controls.cpp#L950)) | Container QSS ALSO sets `border-bottom: 1px` ([`pipeline_panel.cpp:1877`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/pipeline_panel.cpp#L1877), [`sql_workbench.cpp:2494, 2497`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/sql_workbench.cpp#L2494)) | **`2px` bottom border** AND slices right through lifted `DocumentChrome` active SQL tab! |

**Plus `AurryWorkspaceCard` Corner & Notch Defect** ([`main_window.cpp:745-761`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp#L745-L761)):
- `wrapInArchitecturalFolio()` puts `cardLay->setContentsMargins(2, 2, 2, 2)` inside a `6px`-radius `AurryWorkspaceCard`.
- Every internal full-width hairline (`PipelineRibbon`, `DrillBar`, `DataGridView`, `SqlToolbar`, `TableDiffView` `LedgerKpiStrip` & `4px CompositionBar`) stops **`2px` short** of the outer folio frame, leaving visible corner notches, while opaque rectangular children (`bg_subtle` headers / `bg_chrome` tab strips) poke straight through the `6px` rounded arcs!

### C.2 The Locked Unified Architectural Plane & Pixel Datum Blueprint

```
POST-HARMONY UNIFIED ARCHITECTURE (Zero Stair-Steps · Single-Owner 1px Rules · Unified 6px Folio):
y=0   ┌──────────────────────────────────────────────────────────────────────────────────────────┐
      │ TopBar (44px, bg_chrome)                                                                 │
y=44  ═══════════════════════════════ DATUM H0 (y = 43.5) ════════════════════════════════════════
      │ Left Catalog (bg_chrome, │6px │ ┌──────────────────────────────────────────────────────┐ │
y=50  │ NO border-right!)        │gap │ │ AurryWorkspaceCard Folio (6px r, 1px rim, bg_surface)│ │
y=51  │  [数据目录 40px]         │(drg│ │ [PipelineRibbon 40px] │ [Inspector TabBar 40px  OR   │ │
      │                          │hdl)│ │  (or SqlToolbar 40px) │  StepDrawer Header 40px]     │ │
y=91  ├──────────────────────────┤    ├─┼───────────────────────┼──────────────────────────────┤─┤ DATUM H1 (y = 90.5)
      │  [catalogTree]           │    │ │ [DrillBar 0|34px]     │ [SubBar 34px]                │ │
y=125 │                          │    │ ├───────────────────────┼──────────────────────────────┤ │ DATUM H2 (y = 124.5)
      │                          │    │ │ [ProfileHeader 62px]  │ [ProfileDrawer Header 62px]  │ │
y=153 │                          │    │ ├───────────────────────┼──────────────────────────────┤ │ DATUM H3 (y = 152.5)
      │                          │    │ │ [DataGridView]        │ [Body]                       │ │
      │                          │    │ │ ──── 1px/7px hit ──── │                              │ │
      │                          │    │ │ [ExploratoryChart]    │ [50px Footer (if Drawer)]    │ │
y=H-34│                          │    │ └───────────────────────┴──────────────────────────────┘ │
y=H-28═══════════════════════════════ DATUM H_bot (y = H - 28.0) ═════════════════════════════════
      │ StatusBar (28px, bg_chrome)                                                              │
y=H   └──────────────────────────────────────────────────────────────────────────────────────────┘
```

#### Master Pixel Datum Table (Verified Exact Y-Coordinates Across ALL 4 Modes)

| Datum ID | Exact Window Y-Line | Left Catalog (`bg_chrome`) | Center Folio Interior (`y_start = 51`) | Right Pane Inside Folio (`y_start = 51`) |
| :---: | :---: | :--- | :--- | :--- |
| **`H0`** | **`y = 43.5`** | TopBar bottom `1px` rule (full width) | TopBar bottom `1px` rule (full width) | TopBar bottom `1px` rule (full width) |
| **`F_top`** | **`y = 50.0`** | `7px` top breathing pad (`y=44..50`) aligning content start to `y=51` | `6px` `bg_chrome` top moat (`y=44..49`) + `1px` folio top rim (`y=50`) | **Unified inside same `AurryWorkspaceCard`** (`y=50` continuous top rim!) |
| **`H1`** | **`y = 90.5`** | `catHdrW` **`40px`** (`y=51..90`) + crisp `1px` bottom rule at `y=90.5` | • **Analysis**: `PipelineRibbon` **`40px`** *(was 38px)*<br>• **SQL**: `sqlToolbar` **`40px`**<br>• **Diff**: `commandBar_` **`40px`** *(was 48px; standard `28px` combos/CTA!)* | • **Inspector**: `tabHeader_` **`40px`** *(was 35px)*<br>• **Step Drawer**: `AurrySheetHeader(compact=true)` **`40px`** *(was 52px)*<br>• **LongText**: `#longTextHeader` **`40px`** |
| **`H2`** | **`y = 124.5`** | Optional `catalogFilterEdit` (`28px` + `6px` pad = `34px`, when `> 8` items) | • **Analysis**: `DrillBar` **`34px`** (when active)<br>• **SQL**: `editorTabStrip_` **`34px`** (single bottom rule)<br>• **SQL Bottom**: `bottomTabStrip_` **`34px`** | • **Inspector Tab 0**: `sourceSubBar_` **`34px`** *(was 38px)*<br>• **Inspector Tab 1**: `sqlSubBar_` **`34px`** *(was 36px)* |
| **`H3`** | **`y = 152.5`** | — | • **Analysis Grid**: `ProfileHeaderView` **`62px`** (`y=91..152`, when DrillBar idle) | • **Inspector Tab 2**: `ColumnProfileDrawer` `#drawerHeader` **`62px`** (`y=91..152`, exact alignment!) |
| **`F_bot`** | **`y = H - 34.5`** | Flush to `H_bot` (`bottom pad 6px`) | `1px` folio bottom rim + `6px` `bg_chrome` bottom moat | **Unified inside same `AurryWorkspaceCard`** (symmetrical `6px` bottom-right rounded corner!) |
| **`H_bot`** | **`y = H - 28.0`** | StatusBar top `1px` rule (full width) | StatusBar top `1px` rule (full width) | StatusBar top `1px` rule (full width) |

#### Single-Owner Border & Plane Rules (Eliminates ALL 7 Double Borders!)

1. **Unified Folio Ownership (`AurryWorkspaceCard`)**:
   - Move `sheetSplitter` (`[centerInner | rightPaneStack]`) **INSIDE** `AurryWorkspaceCard` (wrapping the entire Analysis workspace into ONE symmetrical `6px`-radius museum-paper folio!).
   - Outer folio margins: `(left = catalogVisible ? 0 : 6, top = 6, right = 6, bottom = 6)` — updated dynamically in `applyCatalogVisibilityForMode()` and `setCatalogVisible()` so the left moat is **always visually `6px`** (supplied by the `6px` `bodySplitter` chrome channel when Catalog is open, or `6px` outer margin when Catalog is closed!).
   - Inner folio layout margin: **`(1, 1, 1, 1)`** (replacing `(2, 2, 2, 2)`), with an event-filtered `AurryFolioFrameOverlay` (transparent for mouse events, raised on top of children inside `AurryWorkspaceCard`) that clips/masks the `4` outer `6px` corners cleanly to `bg_chrome` and paints the crisp `1px` `border_hairline` rounded rim on top! **Kills BOTH the `2px` divider-end notches AND sharp child corners poking through `6px` arcs!**
2. **Border Ownership Matrix (Zero Touching Borders)**:
   - `catalogPanel`: **REMOVE `border-right`** (`studio_helpers.hpp:100`) — lives purely on `bg_chrome` like macOS Sequoia / Linear!
   - `bodySplitter` (Catalog ↔ Folio): **`6px` `bg_chrome` channel** (`AurryHairlineSplitter` with `ChromeGutter` style) — invisible at rest (acting as the `6px` left folio moat!), reveals a crisp `1.5px` centered Prussian guide line on hover/drag!
   - `sheetSplitter` (Center ↔ `rightPaneStack`), `gridChartSplitter` (Grid ↔ Chart), `sqlWorkbench::splitter_` (Editor ↔ Bottom), `pipelinePanel::stepsSplitter_` (Timeline ↔ StepDetail): ALL use **`AurryHairlineSplitter` (`Hairline` style)** — **`1px` visual `border_hairline` in layout + `7px` (`±3px` transparent overlay) magnetic drag hit-target**, turning `1.5px` Prussian on hover/drag!
   - **REMOVE redundant borders on every pane adjacent to a splitter**:
     - `QWidget#pipelinePanel`: remove `border-left` (`studio_helpers.hpp:103`) — `sheetSplitter` owns it.
     - `StepEditorDrawerHost::paintEvent`: remove `drawLine(0.5, 0, 0.5, h)` (`main_window.cpp:179`) — `sheetSplitter` owns it.
     - `ColumnProfileDrawer`: remove `border-left` when embedded inside `PipelinePanel` (add `setShowLeftBorder(bool)` default `true`, set `false` inside `PipelinePanel`) — eliminates the **triple `3px` border**!
     - `LongTextDrawer`: add `setShowLeftBorder(bool)` (`false` when hosted in `rightPaneStack[2]`, `true` when standalone inside SQL/Diff `DataGridView`).
     - `QWidget#stepDetailPane`: remove `border-top` (`pipeline_panel.cpp:1895`) — `stepsSplitter_` owns it.
     - `QWidget#sqlBottomTabStrip`: remove `border-top` (`sql_workbench.cpp:2497`) — `sqlWorkbench::splitter_` owns it.
     - `QWidget#inspectorTabHeader`, `QWidget#sqlEditorTabStrip`, `QWidget#sqlBottomTabStrip`: **REMOVE `border-bottom`** — `AurryTabBar` is the **sole owner** of the `1px` bottom rule (preserving seamless lifted `DocumentChrome` SQL tabs!).
   - **`AurrySheetHeader` Compact Drawer Mode**:
     - Add `void setCompactDrawerMode(bool compact)` to `AurrySheetHeader` (`aurry_controls.{hpp,cpp}`): when `compact == true`, height = **`40px`** (locking `Datum H1 = 90.5px`!), `14px SemiBold` title, hides subtitle row in header (Step Drawer renders subtitle as a subtle top caption inside `bodyScroll_`), `1px` bottom rule at `y = 39.5`. Modal `AurryDialogSheet` keeps `52px` default unchanged!

---

## Audit D — Cross-Block Interactive Choreography & Live Synchronization

Forensic trace of all 4 inter-block choreography chains uncovered **9 live synchronization bugs** that break the illusion of a single unified instrument:

### D.1 Choreography Chain 1 — Left Catalog ↔ All 4 Modes
| Bug ID | Exact Code Location | Live Failure | Surgical Fix |
| :---: | :--- | :--- | :--- |
| **D1-a** | `main_window.cpp:1665` (`rebuildCatalogTree`) + `CatalogItemDelegate` | When switching to **SQL Workbench (`⌘2`)**, the active Analysis Sheet stays highlighted in Prussian blue (`kRoleActive = true`) in Left Catalog — falsely signaling that the Analysis Sheet is active! | Pass `bool isAnalysisMode` into `CatalogItemDelegate` (or clear `kRoleActive` styling to subtle muted ring when `currentViewMode() != 0`); refresh `catalogTree->viewport()->update()` inside `switchViewMode()`. |
| **D1-b** | `main_window.cpp:3089` (`catalogTree::itemDoubleClicked`) | Double-clicking a Table/View in Left Catalog while working in **SQL Workbench** yanks the user OUT of SQL mode and creates a new Analysis Sheet! | When `currentViewMode() == 1`, double-clicking a Table/View inserts its quoted identifier (`quote_ident(id)`) directly at the active `SqlCodeEditor` cursor (like DataGrip / TablePlus / Nova)! Right-click `"新建分析工作表"` remains 1 click away. |
| **D1-c** | `main_window.cpp:3707, 3773, 3789` (`switchViewMode`, `createSheetFromRelation`, `activateSheet`) | Switching mode or clicking another sheet in Catalog while `StepEditorDrawerHost` has an unsaved dirty draft leaves the drawer orphaned on the wrong sheet/mode! | Wrap `switchViewMode`, `activateSheet`, and `createSheetFromRelation` with `d_->guardDrawerTransition(...)` (clean drawer closes silently in 0ms; dirty drawer shows anchored confirmation popover!). |

### D.2 Choreography Chain 2 — 5-Way Analysis Lockstep (`Ribbon ↔ Grid ↔ Chart ↔ Inspector ↔ StepDrawer`)
| Bug ID | Exact Code Location | Live Failure | Surgical Fix |
| :---: | :--- | :--- | :--- |
| **D2-a (P0)** | `data_grid_view.cpp:1680, 1762` + `main_window.cpp:3209` | **Broken Sort Toggle & Vanishing Sort Bar!** Clicking a column header sets `ProfileHeaderView` sort state → appends `SortSlice` step → `executeActiveSheet()` calls `dataGrid->setQuery()` → **`setQuery()` calls `mainHeader->clearSortState()`**, immediately wiping the Prussian sort bar and making a 2nd click append `"升序"` again instead of toggling `"降序"`! | Add `void DataGridView::setSortIndicator(const QString& colName, bool ascending)` / `clearSortIndicator()`. In `MainWindow`'s `dataGrid::queryFinished`, inspect the last enabled `SortSlice` step (within `compileCutoff`) and restore the exact `ProfileHeaderView` Prussian sort bar & toggle direction — automatically staying in lockstep across **Undo, Redo, and Time-Travel**! |
| **D2-b (P0)** | `main_window.cpp:1244-1247` + `3186-3188` + `exploratory_chart_widget.cpp:2704, 2714` | **5× Redundant Chart Queries per Step Execution!** `executeActiveSheet()` calls `setSourceQuery` (→ `refresh()` #1) + `setChartSpec` (→ `refresh()` #2) + `refresh()` (#3); then 50ms later `dataGrid::queryFinished` calls `setSourceQuery` (#4) + `refresh()` (#5) — causing visible chart loading flicker! | Add single atomic `ExploratoryChartWidget::setSourceAndSpec(sql, cols, spec)` (triggers **1** refresh), and invoke it **ONCE** (in `dataGrid::queryFinished`, removing the duplicate call block from `executeActiveSheet()`). |
| **D2-c (P1)** | `main_window.cpp:925, 1615, 3492, 3816` | **Stale Chart Filter Badge!** After clicking a chart bar to filter, pressing `⌘Z` (Undo), disabling that filter step, or Time-Traveling before it leaves `"已筛选: province：浙江 ✕"` stuck permanently in the chart header! | Add `syncChartFilterBadge()` inside `executeActiveSheet()`: verify `lastChartFilterStepId` still exists, is `enabled`, and `index <= compileCutoff`; otherwise clear badge immediately. Also, if the user clicks a 2nd bar on the chart while `lastChartFilterStepId` is the final step, replace that chart-filter step in place instead of stranding orphaned filter steps! |
| **D2-d (P1)** | `main_window.cpp:3284, 3448-3470` | **Modal Bypass & Draft Hijack!** Header right-click (`rename`/`cast`/`fill_null`/`split`) still opens blocking modal `editStepDialog(...)` instead of `openStepEditor(...)`; clicking a column profile while `StepEditorDrawerHost` is dirty hijacks `rightPaneStack` without guarding! | Route `rename`/`cast`/`fill_null`/`split` through `d_->openStepEditor(StepKind::ColumnOps, -1, &prefill)`; wrap `columnProfileInspectRequested` / `setInspectorVisible` / `setInspectorTab` through `d_->guardDrawerTransition(...)`. |
| **D2-e (P1)** | `pipeline_panel.cpp:1505, 1732` | **Inspector Selection Lag & Dual Highlight!** Adding a new step while inspecting Step 1 leaves `PipelinePanel` stuck showing Step 1's CTE; inspecting Step 1 while previewing Step 3 lights **two** step cards simultaneously in identical Prussian blue! | Advance `selectedStepIndex_` to newly appended step when `pipeline_.steps.size()` increases; give `selectedStepIndex_` the Prussian card highlight and mark `activePreviewStep_` (when different) with a distinct subtle `"预览点"` tag only. |

### D.3 Choreography Chain 3 — `DataGridView` ↔ `Chart` ↔ `LongTextDrawer` ↔ `DrillBar`
| Bug ID | Exact Code Location | Live Failure | Surgical Fix |
| :---: | :--- | :--- | :--- |
| **D3-a (P1)** | `data_grid_view.cpp:1224, 1615` (`LongTextDrawer`) | **4-Column Claustrophobia!** Double-clicking a JSON cell while `PipelinePanel` or `StepEditorDrawerHost` is open spawns `DataGridView`'s internal `304px` `LongTextDrawer` right beside the right pane (`Catalog 232 | Grid 424 | LongText 304 | Drawer 480`)! | Add `setExternalLongTextHost(bool)` + `longTextInspectRequested(col, row, raw, isNull)` on `DataGridView` and host `LongTextDrawer` as `rightPaneStack[2]` inside the unified Analysis folio (`40px` header aligned to `Datum H1`, `setShowLeftBorder(false)`), keeping internal `drawerStack` for standalone SQL/Diff grids! |
| **D3-b (P1)** | `drill_bar.cpp:635-652` + `main_window.cpp:1395` | **Nested Boxed Banner & Chart Split Drift!** `DrillBar`'s tinted banners (`border-radius: 4px`) sit inside `10px` side margins on `bg_subtle`, creating a cramped box-in-bar look; toggling `DrillBar` (`0px ↔ 34px`) while Chart is visible doesn't re-clamp chart height. | Render `DrillBar` banners **full-bleed** across the `34px` strip (`accent_subtle` / `semantic_changed_bg` + flush `2px` left rail + `1px` bottom `border_hairline`, zero inner radius); invoke `clampChartHeight()` after `DrillBar` visibility changes when chart is open. |
| **D3-c (P2)** | `main_window.cpp:3548-3565` (`TableDiffView` query cancel) | `TableDiffView`'s grid queries aren't wired to `MainWindow`'s StatusBar running dot or `cancelQueryBtn` / `Esc` cancellation! | Forward `diffGrid_`'s `queryStarted` / `queryFinished` / `queryFailed` from `TableDiffView` (`queryRunningChanged(bool, QString)`) and add `mode == 2 → engine->cancel_group("table_diff_grid")` to `cancelQueryBtn`. |

---

## Additive C++ Interface Contracts & Surgical File-by-File Fix List

Designed for **zero ABI breaks**, **100% CTest compatibility** (`test_core`, `test_engine`, `test_pipeline`, `test_ingest`, `test_ui_grid`, `test_ui_studio`, `test_e2e_ui_smoke`, `verify_constraints.sh`), **zero temp-disk writes**, and clean execution in **2 sequential/parallel micro-waves** after Wave 3 merges:

### Additive Controls Contract (`src/ui/theme/aurry_controls.hpp`)

```cpp
namespace aurry::ui {

// 1. AurryHairlineSplitter — 1px visual Swiss seam + 7px invisible magnetic grab target
class AurryHairlineSplitter : public QSplitter {
    Q_OBJECT
public:
    enum class SeamStyle : uint8_t {
        Hairline = 0,     // 1px border_hairline at rest, 1.5px accent on hover/drag (7px grab zone)
        ChromeGutter = 1  // 6px bg_chrome moat at rest (Catalog <-> Folio), 1.5px accent on hover/drag
    };
    explicit AurryHairlineSplitter(Qt::Orientation orientation,
                                   SeamStyle style = SeamStyle::Hairline,
                                   QWidget* parent = nullptr);
    void setSeamStyle(SeamStyle style);
protected:
    QSplitterHandle* createHandle() override;
private:
    SeamStyle seamStyle_ = SeamStyle::Hairline;
};

// 2. Additive hooks on existing controls (100% backward compatible):
// - AurryWorkspaceCard:
//     installs 1px rounded corner frame overlay so internal hairlines run edge-to-edge with 0px notch!
// - AurrySheetHeader:
//     void setCompactDrawerMode(bool compact); // true = 40px Datum H1 lock; false = 52px modal default
// - AurryToastHost:
//     void setAnchorBoundsProvider(std::function<QRect()> provider); // active folio X-center + HUD lift
//     (kToastShadowGutter = 16, kPopoverShadowGutter = 16)
} // namespace aurry::ui
```

### Concrete File-by-File Surgical Fix Matrix

| Lane | Target File | Exact Surgical Changes (Zero Scope Creep, 100% Constitution-Compliant) |
| :--- | :--- | :--- |
| **H1 — Theme & Primitives** *(lands first)* | [`src/ui/theme/aurry_controls.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/theme/aurry_controls.cpp) | 1. Add `AurryHairlineSplitter` (`Hairline` 1px `border_hairline` visual + strictly `±3px` centered 7px magnetic overlay grab zone that never eclipses adjacent `24–28px` corner buttons or scrollbar thumbs; `ChromeGutter` 6px quiet `bg_chrome` moat; hover/drag lights ONLY a crisp matte `1.5px` Prussian line at `~70%` alpha — ZERO glow or thick bar!).<br>2. Upgrade `AurryWorkspaceCard` to `1px` inner margin + antialiased rounded corner border overlay (`bg_chrome` corner anti-bleed + `1px` `border_hairline` on top, verified crisp on `QWidget::grab()` in both Light & Dark!) so children never notch or poke through `6px` corners.<br>3. Add `AurrySheetHeader::setCompactDrawerMode(bool)` (`40px` height locking `Datum H1`, `14px SemiBold` title, `28×28` `Qt::NoFocus` close button so focus lands on `StepEditorWidget::focusPrimaryField()`).<br>4. Add `AurryToastHost::setAnchorBoundsProvider(...)` + visible `selectionHudPill` horizontal-overlap vertical lift (`8px` clearance) + bump `kToastShadowGutter` & `kPopoverShadowGutter` `12 → 16px` *(preserving `AurryPopover::showAnchoredTo` visual-card `4px` anchor gap by subtracting `kPopoverShadowGutter`)*. |
| **H1** | [`src/ui/studio/studio_helpers.hpp`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/studio_helpers.hpp) | Remove redundant `border-right` from `#catalogPanel` (L100) and `border-left` from `#pipelinePanel` (L103) — single-owner borders delegated to `AurryHairlineSplitter`. |
| **H2 — Shell & Bars** *(parallel)* | [`src/ui/studio/main_window.cpp`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/main_window.cpp) | 1. **TopBar 3-Column True Center**: `leftZone (Ignored, stretch=1)` + `viewModeSeg (Fixed, 0)` + `rightZone (Ignored, stretch=1)`; reorder right zone `[⌘K (min 144..max 196)] [+ 导入] | [☾] [SidebarRight (always present, enabled only on Analysis sheet)]`; elide `workspacePillBtn` (`maxW 184`) + fixed-slot `dirtyDot`.<br>2. **Unified Folio + `Datum H1 = 91px`**: Move `sheetSplitter` (`AurryHairlineSplitter::Hairline`) **inside** `AurryWorkspaceCard`; set `bodySplitter` to `AurryHairlineSplitter::ChromeGutter`; adjust folio left margin (`0px` when Catalog open / `6px` when hidden); set `catHdrW` to `40px` with `7px` top pad + `1px` bottom rule at `y = 90.5`; set `StepEditorDrawerHost` header to `setCompactDrawerMode(true)` (`40px`, subtitle moved cleanly to top of `bodyScroll_`, detach `[↗]` & close `[✕]` `28×28` with `Qt::NoFocus` preserving primary field focus) and remove its duplicate left line; add `LongTextDrawer` as `rightPaneStack[2]`.<br>3. **StatusBar Anti-Duplication & Per-Mode Memory**: Store `statusPerMode_[3]` + `StatusTone`; live dot colors; wire `table_diff_grid` cancel; wire `AurryToastHost::setAnchorBoundsProvider` to active folio; remove duplicate `welcomeFooterEngine` label.<br>4. **Choreography Lockstep**: Restore `DataGridView` sort indicator from the primary sort key of the last enabled `SortSlice` step within `compileCutoff` (clearing cleanly on disable/undo/time-travel); call `chartWidget->setSourceAndSpec` ONCE in `queryFinished`; sync `chartWidget` filter badge on every `executeActiveSheet()`; route header `rename`/`cast`/`fill_null`/`split` to `openStepEditor(...)`; guard `switchViewMode` / `activateSheet` / `createSheetFromRelation` / `inspectColumnProfile` with `guardDrawerTransition`; dim Catalog active sheet highlight in SQL mode & insert quoted identifier on table double-click in SQL mode with a whisper-quiet status hint (`已插入表名 "…"`). |
| **H2** | [`src/ui/studio/pipeline_panel.cpp`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/pipeline_panel.cpp) & [`src/ui/studio/drill_bar.cpp`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/drill_bar.cpp) | 1. `PipelineRibbon`: height `38 → 40px` (`Datum H1`).<br>2. `PipelinePanel`: `tabHeader_` `35 → 40px` (`Datum H1`), remove duplicate `border-bottom`; change `collapseBtn_` icon `SidebarRight → Close`; unify `sourceSubBar_` (`38 → 34px`) & `sqlSubBar_` (`36 → 34px`) to `Datum H2`; convert `stepsSplitter_` to `AurryHairlineSplitter::Hairline` and remove `stepDetailPane` `border-top`; call `profileDrawer_->setShowLeftBorder(false)` and `setCompactHeaderHeight(62)`; advance `selectedStepIndex_` on step append & visually distinguish inspect vs time-travel preview.<br>3. `DrillBar`: full-bleed `34px` tinted banner with flush `2px` left rail (no nested rounded box). |
| **H3 — SQL, Diff, Grid & Charts** *(parallel)* | [`src/ui/studio/sql_workbench.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/sql_workbench.cpp) | 1. Convert `splitter_` to `AurryHairlineSplitter::Hairline`.<br>2. Remove duplicate `border-bottom` from `sqlEditorTabStrip` & `sqlBottomTabStrip`, and duplicate `border-top` from `sqlBottomTabStrip` (restoring seamless `DocumentChrome` active tab!).<br>3. Remove duplicate `bottomTelemetryLabel_`; emit `queryStatusChanged` dynamically on `bottomTabBar_` switch; emit `cursorPositionChanged(line, col)` for StatusBar right slot; add `setExternalCancelHost(bool)` to suppress duplicate red `stopBtn_` when hosted in `MainWindow`. |
| **H3** | [`src/ui/studio/table_diff_view.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/studio/table_diff_view.cpp) | 1. Set `commandBar_` height `48 → 40px` (`Datum H1`) with standard `28px` combos & CTA.<br>2. Emit non-duplicating StatusBar text (`"基准 A ⇄ 对比 B · 主键 …"`) instead of echoing the 4 KPI counts.<br>3. Forward `diffGrid_` running/error state to `MainWindow` StatusBar for live dot + `Esc` cancel. |
| **H3** | [`src/ui/grid/data_grid_view.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/grid/data_grid_view.cpp), [`src/ui/grid/column_profile_drawer.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/grid/column_profile_drawer.cpp), [`src/ui/grid/long_text_drawer.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/grid/long_text_drawer.cpp), [`src/ui/charts/exploratory_chart_widget.{hpp,cpp}`](file:///Users/kkxx/Documents/antigravity/aurry/src/ui/charts/exploratory_chart_widget.cpp) | 1. `DataGridView`: add `setSortIndicator(col, asc)` / `clearSortIndicator()`; add `setExternalLongTextHost(bool)` + `longTextInspectRequested(...)`; bump `SelectionHudPill::kShadowMargin` `12 → 16px` + adaptive compact width at `< 640px` viewport.<br>2. `ColumnProfileDrawer`: add `setShowLeftBorder(bool)` & `setHeaderFixedHeight(int)` (`62px` in Inspector Tab 2 locking `Datum H3 = 152.5px`!).<br>3. `LongTextDrawer`: add `setShowLeftBorder(bool)` & `setCompactHeaderHeight(int)` (`40px` in `rightPaneStack[2]`).<br>4. `ExploratoryChartWidget`: add atomic `setSourceAndSpec(sql, cols, spec)` firing exactly **1** DuckDB query. |

---

## Mandatory CTest & Visual Verification Checklist (Zero-Regression Guarantee)

Every single fix above MUST preserve 100% compatibility with existing tests AND pass these new harmony pixel invariants:
1. **Top Bar Symmetry Gate**: At BOTH `1440×900` and `1024×660`, across all 4 modes (`Welcome`, `Analysis`, `SQL`, `Table Diff`) and with a 36-char `.aurrydb` filename + dirty state:
   - `|viewModeSeg.geometry().center().x() - topBar.width() / 2| <= 1px`.
   - `cmdPaletteBtn.x()` and `importBtn.x()` shift by **`0px`** across all 4 mode switches.
2. **Datum Lock Gate**: At `1440×900`:
   - `catalogHeader.mapTo(win, bottom) == pipelineRibbon.mapTo(win, bottom) == pipelinePanelTabHeader.mapTo(win, bottom) == stepDrawerHeader.mapTo(win, bottom) == sqlToolbar.mapTo(win, bottom) == diffCommandBar.mapTo(win, bottom) == 91px` (`±0px` tolerance!).
   - `profileHeader.mapTo(win, bottom) == columnProfileHeader.mapTo(win, bottom) == 153px` (when `DrillBar` idle).
3. **Zero-Collision Spatial Trinity Gate**: At `1024×660` (Catalog open) AND `1440×900` (`StepEditorDrawerHost` open), with multi-cell selection (`SelectionHudPill` visible) + active `AurryToastHost` banner:
   - `toastCardRect.intersects(selectionHudCardRect) == false` AND `toastCardRect.bottom() <= statusBar.top() - 12`.
4. **Zero-Duplication & Choreography Gate**:
   - Switching `Table Diff → Analysis → SQL` restores each mode's exact telemetry (zero cross-mode stale text).
   - Clicking a column header twice toggles `ASC → DESC` with Prussian top bar intact.
   - Executing a step with Chart visible triggers **1** chart query (not 5); pressing `⌘Z` clears stale chart filter badge.
   - All 10 existing CTest suites + `tests/integration/verify_constraints.sh` pass `100%` with `0` compiler/QSS warnings and `0` temp-disk writes.
