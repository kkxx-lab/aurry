# Aurry v5 Bold Spatial & Aesthetic Redesign Proposal — `vis-spatial`

> **Author**: `vis-spatial` — International Master of Next-Gen Desktop Spatial Architecture, Navigation Ergonomics & Fluid Workspace Design (Lineage: Arc/Dia × Figma × Raycast × Craft × Zed)  
> **Mandate**: Full Sovereign Redesign for Aurry v5 (5-Person Supreme Redesign Council)  
> **Target Standard**: **高质感 · 年轻 · 专业 · 现代 · 克制** (High-Craft, Youthful, Professional, Modern, Restrained)  
> **Immutable Guardrails**: Pure C++26 + Qt 6.8.3 Widgets (`QPainter` / `QProxyStyle`) + Static DuckDB 2.0.1, 100% offline, embedded Stack C fonts / icons / i18n, zero temp-disk writes, zero domain-specific audit matters/templates, minimal orthogonal features.

---

## 1. Ruthless Forensic Diagnosis: Why Real Human Judges Scored Aurry v4 at 4 / 10

Internal AI critics scored v4 at 9.5/10 because they graded checkboxes ("has 1px hairline", "has Datum H1=91px", "has 6-tier modality"). **Real human judges scored v4 at 4/10 in the first three seconds** because the *gestalt spatial impression* reads as a stiff, dusty, over-boxed legacy desktop tool rather than a youthful flagship modern studio.

Inspecting all 11 live `1440×900` v4 screenshots (`01_welcome_light.png` through `11_import_wizard_light.png`) alongside `main_window.cpp`, `pipeline_panel.cpp`, `step_editors.cpp`, `command_palette.cpp`, `import_wizard.cpp`, `drill_bar.cpp`, `table_diff_view.cpp`, `profile_header_view.cpp`, `aurry_controls.cpp`, and `theme_manager.cpp` exposes **seven structural spatial failures**:

### 1.1 Top-Left Corner Brand Hijack & Disconnected Sidebar Ergonomics (`01`–`09`)
- In **every single screenshot (`01`–`09`)**, the absolute top-left corner (`x = 12px`) is occupied by a generic `SidebarLeft` icon (`main_window.cpp:3043`), shoving the **Aurry Brand Mark** into second place (`x = 48px`). Visually, the app introduces itself as "a collapsible sidebar" instead of an authoritative creative/analytical studio.
- On `01_welcome_light.png`, `02_welcome_dark.png`, `08_sql_workbench_explain_light.png`, and `09_table_diff_light.png`, the far top-right `SidebarRight` icon sits as a **permanently disabled greyed-out zombie button** (`main_window.cpp:1626`) occupying prime corner real estate.
- When the left catalog is open (`03`–`08`), the toggle button in the TopBar sits visually detached from the sidebar's right boundary (`x = 232px`), while the catalog creates an awkward `40px` `数据目录` header strip trying to align horizontally across a broken `6px` gutter.

### 1.2 Epidemic of Ugly `2px–3px` Colored Accent Stripes / Rails / Underlines (`03`–`11`)
v4 suffers from a pervasive 2015-era Bootstrap/admin-panel tic: gluing `2px–3px` colored lines onto small widgets instead of letting clean typography, elevation, and tonal surfaces communicate state. We audited **12 distinct offending sites** in `src/ui/`:
1. **Catalog active sheet (`03`–`07`)**: `2.2px` solid navy left rail inside a blue pill (`main_window.cpp:649`).
2. **Sorted grid column header (`03`–`07`)**: Harsh `2px` solid blue top edge bar slicing across `region ↑` (`profile_header_view.cpp:405`).
3. **FilterGroupWidget logic tree (`06`)**: `2px` blue/ochre/red vertical stick floating next to condition rows (`step_editors.cpp:1228`).
4. **FilterSummaryStrip & WindowClausePreview (`06`)**: `border-left: 2px solid #1D4E89` on a `6px`-rounded box (`step_editors.cpp:129`), which Qt QSS renders as an ugly curved blue left bracket.
5. **Import Wizard Schema Accordion (`11`)**: `border-left: 2px solid #1F6F54` on a rounded green bar (`import_wizard.cpp:1672`) — same ugly curved green bracket artifact.
6. **Command Palette selected row (`10`)**: `2px` blue left rail inside a blue-highlighted row (`command_palette.cpp:215`).
7. **Table Diff KPI Strip (`09`)**: `2.5px` blue bottom bar on `总计行` (`table_diff_view.cpp:195`) stacked **directly on top of** a `4px` multicolor `CompositionBar` — two thick colored bands colliding!
8. **Table Diff changed cells & active row (`09`)**: `2px` muddy-brown left stripe on `amount` cells and `2px` blue left stripe on active row (`virtual_table_model.cpp:1081,1087`).
9. **AurryTabBar Underline (`07`, `08`, `10`)**: `2px` blue underline bar under `画像`, `执行计划`, `全部` (`aurry_controls.cpp:1667`).
10. **DrillBar Time-Travel & Drill-Through banners**: `border-left: 2px solid` colored edge stripes (`drill_bar.cpp:770,779`).
11. **ToastBannerWidget**: `3px` vertical colored rail on left edge of toast cards (`aurry_controls.cpp:2434`).
12. **JoinPreflightGauge**: `2.5px` vertical colored rail on left edge of preflight card (`step_editors.cpp:1485`).

### 1.3 Dusty, Aged, Bureaucratic Color Direction (`01`–`11`)
- Light mode's `#F1F0EC` warm-beige chrome + `#1D4E89` heavy dark Prussian navy + `#9A5B13` muddy brown-ochre reads like **legacy municipal/government archive software**, not a youthful, high-craft modern tool.
- Dark mode's `#141413` / `#1B1B19` / `#21211E` warm-sepia charcoal looks muddy rather than razor-sharp obsidian-zinc.
- `renderBrandMark` (`aurry_icons.hpp:932`) renders a dark charcoal squircle that virtually **vanishes into the dark TopBar** (`02_welcome_dark.png`, `04_analysis_focus_dark.png`) and feels dated in Light Mode.

### 1.4 Catastrophic `PipelineRibbon` Chip Cramping (`06` & `07`)
- Look directly at `06_nonmodal_drawer_light.png` and `07_analysis_inspector_profile_dark.png`: the pipeline chips crush into completely unreadable 1-character stubs:  
  **`[ord…] › [• 1 筛…] › [2 派…] › [3 排…] › [4 排…] › [+ 步骤]`**
- **Root cause (`pipeline_panel.cpp:898-970`)**: `rebuildChips()` only folds when `stepCount > 5` and completely ignores `chipsHost_->width()`. Meanwhile, the 4 right-side text buttons (`下钻`, `图表`, `SQL`, `导出`, ~240px) never compact into icon-only mode when a drawer/inspector opens!

### 1.5 Grid Column Header Overflow Text Collision (`03`, `04`, `05`, `06`, `07`)
- Look at the top-right corner of the data grid header in `03`–`07`: `+3 列 →` / `+6 列 →` is painted **directly on top of the underlying column title** (`order_da+6 列 →` in `06`, `no +3 列 →` in `03`/`04`/`05`). It looks like a broken layout bug.

### 1.6 Rigid "Stitched Boxes" Shell & Mechanical Drawer/Welcome/Wizard Spatial Flows
- **Whole Shell (`03`–`09`)**: Horizontal border below TopBar + horizontal border above StatusBar + vertical gutter + 4-sided `6px` border around `AurryWorkspaceCard` + internal `40px` `数据目录` divider creates excessive rigid rectangular framing — classic "Qt widgets stitched in boxes" rather than a fluid floating canvas.
- **Welcome (`01`–`02`)**: Sparse yet boxy! A giant `152px` dashed drop rectangle sits directly above a giant full-width dark-blue button (`导入本地数据 ⌘I`) doing the exact same thing; 40% of the viewport is barren `#F1F0EC` void; and on the right, the 7th table (`orders_snapshot_b`) is **brutally sliced in half horizontally** by `ledgerScroll`'s fixed `350px` height (`main_window.cpp:3367`).
- **Non-Modal Drawer (`06`)**: At `1440px`, `kDrawerAutoTuckCatalogThreshold = 1280` (`main_window.cpp:80`) **fails to auto-tuck the 232px Catalog**, leaving 3 competing columns (`232 + 700 + 480`) where the grid shows only 4.5 columns! Inside the drawer, **~340px of dead empty white void** sits between the single condition row and the stranded bottom summary bar, with zero live row-count delta preview.
- **Import Wizard (`11`)**: Stacks **7 separate horizontal bordered layers** (header → grey file card → format bar → preview table with truncated `2025-03…` dates → green-bracketed accordion bar → two giant 74px blue-outlined radio slabs → target name + footer), feeling like a heavy 2016 enterprise installer.

---

## 2. Whole-Window Shell & Top-Left Brand Anchor Architecture

### 2.1 Sovereign Top-Left Brand Anchor & Seam-Aligned Sidebar Ergonomics (Arc × Figma × Linear)

**Hard Law**: The far top-left corner (`x = 12px`) is **eternally reserved for the Aurry Brand Mark + Wordmark**. No sidebar toggle, hamburger, or utility button may ever precede the logo.

#### Exact `46px` Unified Shell Header Anatomy (1440px & 1024px)
```
┌───────────────────────────────────────────────────────────────────────────────────────────────────────────────┐
│ [12] [■ 24px Logo] [8] Aurry  /  demo_project.aurrydb ▾   ··flex·· [◧] │  [ 数据分析 | SQL 工作台 | 表对比 ]  │  ··flex··  [🔍 搜索或命令  ⌘K]  [+ 导入]  [☾] [◨] [12] │
│ ◄─────────────── 232px Seam-Aligned Brand Rail ──────────────► │         ◄── Mathematically locked W/2 ──►     │         ◄──── Clean Context-Aware Utility Rail ────► │
└───────────────────────────────────────────────────────────────────────────────────────────────────────────────┘
```

1. **Left Brand & Workspace Rail (Seamless `232px` alignment when Sidebar Open)**:
   - **`x = 12px`**: Upgraded **24×24 Cobalt Geometric Brand Mark** (clickable to jump to Workspace Overview when desired) + `8px` gap + **`Aurry`** (`14px SemiBold`, `-0.02em` tracking).
   - **`/` subtle muted separator** + **Workspace Switcher Pill** (`demo_project.aurrydb ▾`, `28px` height, hover `bg_hover`, eliding gracefully with `ElideMiddle`; dirty unsaved dot sits **inside** the pill right before the chevron so zero external dot floats awkwardly).
   - **Where the Left Sidebar Toggle (`⌘B`) lives — Seam-Aligned Position**:
     - Positioned **to the right of the Workspace Pill, right-pinned at `x ≈ 204..232px`** (matching the exact `232px` right edge of the Catalog Sidebar directly below it!).
     - **Why this beats every other option**:
       1. Brand Logo stays **100% sovereign at `x = 12px`** in every state.
       2. The toggle sits **directly above the sidebar boundary it opens/closes** (just like Linear, Arc, Craft, and macOS Sequoia Mail/Notes) — zero visual disconnect and zero horizontal layout jump when toggling `⌘B`!
       3. Single source of truth: no duplicate collapse button inside the sidebar body.
     - On narrow viewports (`< 1120px`) or long workspace filenames, `workspacePill` cleanly flex-elides (`minWidth: 76px`) so the `232px` rail never collides with the centered mode switcher.
2. **Center Mode Switcher (Mathematically Locked at `W / 2 ± 0.5px`)**:
   - `30px` modern `AurrySegmentedControl` (`radius: 8px`) with 3 orthogonal studios: `数据分析` | `SQL 工作台` | `表对比`.
   - Left and right outer zones keep `QSizePolicy::Ignored` + equal `stretch = 1` so the mode switcher never drifts by a single pixel across any mode or sidebar state.
3. **Right Utility Rail (Zero Dead Zombie Controls!)**:
   - **Command Trigger Pill (`⌘K`)**: `164px` (flex down to `124px` at `1024px`), `28px` high, `radius: 7px`, soft `bg_surface` (Light) / `bg_subtle` (Dark), clean `Search` icon + `搜索命令…` + quiet mono `⌘K` (no chunky bordered keycap box inside a box).
   - **Primary `+ 导入` Pill (`⌘I`)**: `28px` high, `radius: 7px`, crisp flat matte Cobalt CTA (`#245CE8` Light / `#3B71F2` Dark) with subtle `1px` top inner highlight — youthful, crisp, zero heavy dark-navy gradient.
   - **Theme Switch (`☾` / `☀`)**: `28×28` borderless icon button (`radius: 7px`).
   - **Context-Aware Inspector Toggle (`◨` `⌘\`)**: **Visible ONLY in Active Analysis Sheet mode** (smoothly hidden on Welcome, SQL, and Table Diff so **ZERO disabled zombie icons** ever pollute the TopBar!). Because `topRightZone` is right-aligned with `stretch=1` before it, showing/hiding `◨` causes **zero center-pill drift**.

### 2.2 Seamless 2-Layer Floating Canvas Shell (Killing "Stitched Qt Boxes")

Instead of slicing the window with full-width horizontal lines under the TopBar, above the StatusBar, and inside the Left Sidebar:

- **Plane 0 — Continuous Unified Chassis (`bg_chassis`)**:
  - TopBar (`46px`), Left Catalog Sidebar (`232px`), and Bottom Micro-Telemetry Bar (`26px`) share **ONE seamless matte plane** (`#F4F5F7` Light / `#0E1014` Dark).
  - **KILL `border-bottom` on `#studioTopBar`** and **KILL `border-top` on `#studioStatusBar`**!
  - **KILL the boxed `40px` `CatalogHeaderBar` bottom line**! The Left Sidebar breathes cleanly inside the matte chassis with a quiet `28px` top micro-header (`数据目录` + compact `+` / `↻` icon actions, NO horizontal rule cutting across), optional search pill when `items > 8`, and calm `30px` borderless rows with `7px` rounded tonal hover/active pills.
- **Plane 1 — Elevated Floating Workspace Canvas (`bg_canvas`, `radius: 10px`)**:
  - **ALL 4 views** — **Welcome**, **Active Analysis Sheet**, **SQL Workbench**, and **Table Diff** — live inside this **single crisp `10px`-rounded luminous sheet** (`#FFFFFF` Light / `#15181E` Dark) floating inside the chassis (`margins: left = catalogVisible ? 0 : 8, top = 0, right = 8, bottom = 0`).
  - Framed by a **single-owner `1px border_hairline` rounded rim** + a **whisper-soft 2-pass ambient shadow** in Light Mode (`alpha: 6, 11` over `2px` drop) and a crisp `1px` top specular hairline in Dark Mode (`rgba(255,255,255,0.06)`).
  - Inside the sheet, panes divide with **1px `AurryHairlineSplitter`** (`±3px` invisible magnetic grab zone) so the interior feels razor-sharp, airy, and completely free of double borders.

---

## 3. Modern Youthful Palette, Brand Mark & Layered Depth System

### 3.1 Signature Palette: "Alabaster Mist & Cobalt Ink" (Light) × "Obsidian Zinc & Luminous Cobalt" (Dark)

Engineered for **Arc × Figma × Linear × Raycast × Zed** clarity in native Qt 6 `QPainter`: cool-neutral architectural surfaces with zero dusty beige/sepia cast, paired with a crisp, youthful, perceptually balanced **Modern Cobalt** accent (`#245CE8` Light / `#5B8DF9` Dark) — never heavy 19th-century navy (`#1D4E89`), never gaudy neon violet/cyan AI-slop.

| Token | Light Mode (`Alabaster Mist`) | Dark Mode (`Obsidian Zinc`) | Usage |
|---|---|---|---|
| `bg_chassis` (`bg_chrome`) | `#F4F5F7` | `#0E1014` | Seamless TopBar + Left Catalog + Bottom Micro-Bar surround |
| `bg_canvas` (`bg_surface`) | `#FFFFFF` | `#15181E` | Floating `10px` workspace canvas (Grid, Welcome, SQL, Diff, Drawer) |
| `bg_subtle` | `#F8F9FB` | `#1B1F27` | Grid headers, nested filter groups, secondary pills, quiet strips |
| `bg_recessed` | `#EAECEF` | `#0B0D11` | Segmented control track, inactive switch track |
| `bg_elevated` | `#FFFFFF` | `#222732` | Active segmented thumb, active pill tab, elevated card |
| `bg_popover` | `#FFFFFF` | `#1A1E26` | Command Palette, Import Sheet, Popovers, Menus, Toasts |
| `bg_hover` | `#ECEEF2` | `#232834` | Flat tactile hover wash |
| `bg_pressed` | `#E2E5EB` | `#2B3140` | Pressed control state |
| `bg_selection` | `#EEF3FF` | `#1E2C47` | Selected grid cells, active sidebar/palette pill, active filter chip |
| `border_hairline` | `#E6E8ED` | `#252A35` | 1px sheet rim, subtle pane seams, dividers |
| `border_control` | `#D5D9E2` | `#323846` | Inputs, combos, outline buttons |
| `border_strong` | `#B8BFC9` | `#474F61` | Popover/sheet outer border, hovered control borders |
| `grid_line` | `#F1F3F6` | `#1F242E` | Whisper-quiet data cell borders |
| `text_primary` | `#111318` | `#F1F3F7` | Primary headings, cell values, active labels (WCAG AAA) |
| `text_secondary` | `#4B5262` | `#A2AAB8` | Secondary text, inactive tabs, toolbar icons |
| `text_muted` | `#6E7687` | `#747D8F` | Captions, metadata, placeholders, type tags |
| `text_faint` | `#9EA6B5` | `#4E5668` | Chevrons, disabled glyphs |
| `accent` | `#245CE8` | `#5B8DF9` | Active text/icon ink, focus rings, primary chart rank #1 |
| `accent_hover` | `#1B4BD0` | `#74A0FA` | Hovered accent links/buttons |
| `accent_subtle` | `#EEF3FF` | `#1C2A45` | Soft cobalt tonal wash for active pills & banners |
| `border_accent` | `rgba(36, 92, 232, 0.28)` | `rgba(91, 141, 249, 0.34)` | Crisp subtle rim for active step/radio states |
| `primary_bg` / `primary_hover` | `#245CE8` / `#1C4DD6` | `#3B71F2` / `#4D7FF5` | Primary CTA pills (`+ 导入`, `应用步骤`, `运行`, `开始对比`) |
| `primary_fg` | `#FFFFFF` | `#FFFFFF` | Primary button foreground |
| `semantic_added` / `_bg` | `#0E8A5F` / `#ECF9F3` | `#34C78B` / `#132B23` | Added rows, ready telemetry dot, Long-ID protection shield |
| `semantic_changed` / `_bg` | `#C97108` / `#FEF6E7` | `#F0A83A` / `#2D2312` | Modified cells, unsaved indicator, Time-Travel context banner |
| `semantic_removed` / `_bg` | `#D63838` / `#FEF0F0` | `#F26464` / `#2E1719` | Deleted rows, errors, destructive confirmations |
| `sparkline_bar` / `_hover` | `#8E97A8` / `#245CE8` | `#5F687B` / `#5B8DF9` | Column header micro-histograms & category bars |
| `chart_series[0..5]` | `#245CE8`, `#E04F44`, `#0E8A5F`, `#D97706`, `#7C5CFA`, `#6E7687` | `#5B8DF9`, `#F26464`, `#34C78B`, `#F0A83A`, `#A18BFF`, `#8C95A6` | Crisp, youthful, restrained analytical chart palette |

### 3.2 Upgraded Youthful Brand Mark (`renderBrandMark`)
- **Replace the dark CAD caliper squircle** (`aurry_icons.hpp:932`) with a crisp, unmistakable **Modern Cobalt Squircle (`#2E6BFF` → `#1F51D6`, `rx = 26%`)** featuring a razor-clean **pure white geometric 'A' table-prism glyph** (two angled structural beams with a subtle split-row crossbar).
- Immediately legible and vibrant in **both Light and Dark modes** at `24px` (TopBar) and `40px` (Welcome) — anchoring the top-left corner with unmistakable product identity.

### 3.3 Corner Radii, Elevation & Spacing Scale
- **Radii**: `4px` (inline micro-badges, bars) · `6px` (chips, sidebar rows, menu items, icon buttons) · `8px` (buttons, inputs, segmented tracks, nested filter groups, radio tiles) · `10px` (floating workspace canvas, toasts, drop well) · `12px` (Command Palette, Import Wizard, heavy sheets).
- **Spacing**: Strict `4px` rhythm (`4 / 8 / 12 / 16 / 20 / 24px`).
- **Elevation (Native Qt 6 `QPainter`, Zero Neon Glow)**:
  - **Level 0 (`bg_chassis`)**: Flat surround.
  - **Level 1 (`bg_canvas`)**: `1px border_hairline` + soft 2-pass neutral grounding shadow (Light: `rgba(17,19,24, 0.04)` + `0.06`, `dy=1..2px`; Dark: `1px` crisp rim + `rgba(255,255,255,0.05)` top chamfer).
  - **Level 2 (Popovers / Menus / Toasts)**: `1px border_strong` + calibrated 4-pass soft neutral shadow (`radius: 10px`).
  - **Level 3 (Command Palette / Import Sheet)**: `1px border_strong` + deep 4-pass ambient shadow (`radius: 12px`) over calm `rgba(10,12,18, 0.36 Light / 0.54 Dark)` backdrop scrim.

---

## 4. The Zero-Colored-Stripe Craft Law (Complete Eradication Matrix)

**Universal Design Rule for Aurry v5**: **ZERO `2px–3px` colored accent stripes, left rails, top bars, or bottom underlines on small widgets.** Every component communicates state exclusively through **tonal surface lifts, clean rounded pill capsules, crisp typography weight/ink shifts, and semantic vector glyphs**.

| # | v4 Offender | Exact Replacement in v5 |
|---|---|---|
| 1 | Catalog active `2.2px` blue left rail (`main_window.cpp:649`) | `7px` rounded `bg_selection` pill + `DemiBold` cobalt text + cobalt icon. Zero rail. |
| 2 | Command Palette `2px` blue left rail (`command_palette.cpp:215`) | `7px` rounded `bg_selection` pill + bright `⏎` return hint on right. Zero rail. |
| 3 | Sorted header `2px` top blue bar (`profile_header_view.cpp:405`) | Subtle `bg_selection` (45% alpha) header fill + cobalt column title + tiny `↑/↓` rounded badge (`16×16`, `bg_selection`, cobalt arrow). Zero top bar. |
| 4 | FilterGroup `2px` vertical logic rail (`step_editors.cpp:1228`) | Clean nested `bg_subtle` `8px` card (`1px border_hairline`) + compact semantic pill (`全部 AND` / `任一 OR` / `取反 NOT`) + `12px` left indent. Zero stick. |
| 5 | FilterSummary / WindowPreview `border-left: 2px` (`step_editors.cpp:129`) | Clean `bg_subtle` `8px` pill container (`1px border_hairline`) + muted leading glyph + crisp monospace expression. Zero left border. |
| 6 | Import Schema Accordion `border-left: 2px` (`import_wizard.cpp:1672`) | Soft `semantic_added_bg` `8px` pill strip (or integrated header popover trigger) with `ShieldCheck` icon + crisp text. Zero left border. |
| 7 | DrillBar Time-Travel / Drill-Through `border-left: 2px` (`drill_bar.cpp:770,779`) | Full-width `36px` soft-tinted tonal bar (`semantic_changed_bg` / `accent_subtle`) + compact solid-tint badge pill (`时间旅行` / `明细穿透`) + action buttons. Zero left stripe. |
| 8 | Table Diff changed cell `2px` orange rail & active row `2px` blue rail (`virtual_table_model.cpp:1081,1087`) | Full-cell soft `semantic_changed_bg` wash + crisp `old →` muted strikethrough + bold `new` + sleek rounded `+500` delta pill! Active row uses subtle `bg_hover` wash. Zero cell rails. |
| 9 | Table Diff KPI `2.5px` bottom bar (`table_diff_view.cpp:195`) | 5 clean interactive metric cards inside a recessed `bg_subtle` strip; active segment lifts to `bg_elevated` (`radius: 7px`, `1px border_control`, whisper shadow). Separate rounded `4px` proportional composition bar with `12px` horizontal inset. Zero stacked stripes! |
| 10 | `AurryTabBar::Underline` `2px` blue bar (`aurry_controls.cpp:1667`) | **Modern Soft Pill / Capsule Tabs**: active tab sits on a crisp `6px` rounded `bg_elevated` (or `bg_selection`) capsule with `DemiBold` `text_primary`. Zero floating underlines! |
| 11 | `ToastBannerWidget` `3px` left semantic rail (`aurry_controls.cpp:2434`) | **Sonner/Raycast-style Floating Pill Toast** (`radius: 10px`, `bg_popover`, `1px border_control`) with leading `14px` semantic vector icon (`Check`/`Info`/`AlertTriangle`), crisp message, and subtle inline `撤销` pill. Zero left rail! |
| 12 | `JoinPreflightGauge` `2.5px` left rail (`step_editors.cpp:1485`) | Clean `8px` `bg_subtle` metric card with semantic status badge pill (`匹配健康` / `扇出预警`) in top-left header + rounded progress bars. Zero left rail! |

---

## 5. Spatial Redesign of Key Workspaces & Floating Surfaces

### 5.1 Width-Adaptive `PipelineRibbon` (Permanently Solving `• 1 筛…` Cramping)
In `src/ui/studio/pipeline_panel.cpp`, replace static `stepCount > 5` folding with a **real-time pixel-budget responsive layout** recalculated on `resizeEvent()` and pipeline updates:
1. **Adaptive Right Action Cluster**:
   - `width >= 820px` (Focus Mode): Icon + text ghost pills (`下钻`, `图表`, `SQL`, `导出`).
   - `540px <= width < 820px` (Drawer / Inspector open): Automatically morph to crisp **`28×28` icon-only buttons** with tooltips — immediately freeing **+135px** for step chips!
   - `width < 540px`: Keep `图表` + `⋯` overflow menu pill (+195px freed).
2. **Width-Aware Smart Chip Folding**:
   - Enforce a **strict minimum readable chip floor** (`minReadableW = std::min(naturalW, 108px)` — NEVER crushed to 1 character!).
   - Priority allocation inside `chipsAvailW`:
     1. Always preserve **`+ 步骤`** button (`+` icon-only when `< 760px`).
     2. Always preserve the **active / currently-editing step chip at 100% readable width** (up to `196px`).
     3. Preserve the **source table chip** (`DB orders_2025`, compactable to `DB ord…` only as last resort, `>= 88px`).
     4. Fill remaining budget with neighboring steps (preferring steps adjacent to the active step); fold overflow intermediate steps into a clean clickable **`+N 步 ▾`** pill that opens an anchored `AurryPopover` step-switcher list!
3. **Calm Modern Chip Aesthetics**:
   - Inactive chips: `26px` height, `radius: 6px`, `bg_subtle`, **no border** (`hover: bg_hover`).
   - Active/Editing chip: `bg_selection` fill, `1px border_accent`, cobalt `DemiBold` text, crisp mono step index pill (and a gentle `5px` pulsing/solid cobalt indicator dot only while actively open in the drawer).

### 5.2 Fluid Non-Modal Step Editor Drawer & Smart Auto-Tuck Ergonomics (`06`)
1. **Smart Auto-Tuck Left Catalog (`kDrawerAutoTuckCatalogThreshold = 1520`)**:
   - At `1440×900`, opening the right Step Editor Drawer (`440px` optimal width, `min 400px`) **automatically tucks the 232px Left Catalog** (and transparently restores it on Apply/Cancel).
   - **Immediate spatial payoff**: Live grid width jumps from `700px` (4.5 cols) to **`984px` (7+ full columns)** alongside the drawer, AND the `PipelineRibbon` never cramps!
2. **Zero-Void, Live-Feedback Drawer Layout**:
   - **Compact `44px` Header**: Step icon + title (`条件筛选`) + **live row-count delta pill** (`240 → 219 行`, computed asynchronously via `arch-duckqt`'s debounced live-preview channel!) + Detach (`↗`) + Close (`×`).
   - **Quiet Inline Name**: Borderless editable step title row (`padding: 8px 16px`, subtle hover border) — no loud double-labeled form box.
   - **Nested Card Filter Builder**: Clean `bg_subtle` `8px` logic group card with compact inline `[全部 AND | 任一 OR]` segmented toggle + `NOT` pill + `+ 条件` / `+ 组`. Conditions sit on crisp `bg_canvas` `7px` rows (`1px border_hairline`).
   - **Immediate Predicate Preview + Quick Column Hints**: Place the clean zero-rail SQL/predicate summary card **directly below the condition list** (eliminating the 340px vertical void in `06`!), followed by subtle 1-click **distinct value suggestions** sourced directly from already-cached `ColumnBriefProfile` bins (zero extra DB roundtrip!).
   - **Clean `50px` Footer**: Left shows live validation/delta (`预计命中 219 行 · 91.3%`) + right shows `取消` + `应用步骤 (⌘↵)`.

### 5.3 Welcome Experience Redesign (`01` / `02`) — Floating Studio Landing
- **Render inside the unified `10px` Floating Workspace Canvas** (same spatial frame as Analysis/SQL/Diff — eliminating the barren `#F1F0EC` void).
- **Clean 3-Band Vertical Rhythm (`maxWidth: 920px`, generous breathing)**:
  1. **Confident Brand Header**: `40×40` Cobalt Brand Mark + `Aurry` (`26px SemiBold`) + `本地离线关系数据工作室 · DuckDB 2.0` on left; two compact action pills on right: `[+ 导入数据 ⌘I]` (Primary) + `[打开工程 ⌘O]` (Outline) — **killing the giant duplicate full-width blue slab button!**
  2. **Sleek Full-Width `104px` Horizontal Drop Well** (`bg_subtle`, `radius: 10px`, `1px dashed border_control`): centered single-glance prompt (`拖放 CSV、Excel、Parquet、JSON、SQLite、DuckDB 文件或文件夹至此` + `或按 ⌘V 直接粘贴剪贴板表格`) with quiet inline `[批量合并文件夹]` trigger on the right.
  3. **Workspace Data Directory (Zero Sliced Rows!)**:
     - Header: `工作区数据表 · 9` + inline quick filter input (when `> 6` tables) + quiet `[SQL 工作台 ⌘2]` & `[表对比 ⌘3]` ghost buttons.
     - **2-Column Clean Tactile Grid** (2 cols × `52px` airy table tiles, `radius: 8px`, `8px` gap) inside a scroll area with a **soft `20px` bottom alpha fade mask** (so partially visible rows fade gracefully instead of being sliced cleanly in half like `orders_snapshot_b` in `01`!).
     - Each tile shows clean icon + **full untruncated table name** + quiet mono `240 行 · 9 列`; clicking opens Analysis immediately, while quiet `SQL` / `对比` icon buttons reveal subtly on hover (eliminating 7 repetitive shouty blue `分析 →` buttons!).
     - When empty (0 tables), displays 3 crisp horizontal `bg_subtle` workflow overview tiles (`01 导入或粘贴`, `02 非破坏流水线`, `03 SQL 与表对比`).

### 5.4 Raycast-Grade Command Palette (`10`) & Streamlined 2-Zone Import Sheet (`11`)
- **Command Palette (`640px`, `radius: 12px`)**:
  - `52px` airy search header (`16px` Search icon + `15px` borderless input + subtle `ESC` hint).
  - **`36px` Pill-Chip Scope Bar** (`全部`, `操作`, `数据表`, `工作表`, `步骤`) — clean `6px` rounded filter pills replacing the `2px` underline tab bar!
  - `44px` zero-rail rows: selected item highlighted with a smooth `7px` `bg_selection` capsule + crisp `⏎` cue on right.
- **Import Wizard (`920×600` adaptive, `radius: 12px`) — Collapsed from 7 Stacked Boxes to 3 Serene Planes**:
  1. **Unified `52px` Header**: Crisp title `导入本地数据` + compact 3-segment mode pill (`单文件` | `文件夹合并` | `剪贴板粘贴`) + close `×`.
  2. **Merged Single-Row File & Format Bar (`44px`, `bg_subtle`, `radius: 8px`)**:
     - Left: File icon + `customer_transactions_2025.csv` (`14px SemiBold`) + compact `CSV · UTF-8 · 8 列` caption + subtle `更换…` & refresh triggers.
     - Right: Contextual inline format dropdowns (`编码`, `分隔符`, `首行表头`) + a sleek emerald-tinted pill button **`🛡 3 列长编码保护 ▾`** that toggles/anchors the schema override panel on demand — **eliminating both the separate 52px grey box AND the green-bracketed accordion bar (+92px vertical room for wider preview columns so `2025-03-01` never truncates!)**.
  3. **Compact Destination Strip (`56px` twin low-profile matte selector tiles, `radius: 8px`, soft `bg_selection` + `1px border_accent` when active — zero thick `1.5px` dark-navy outlines!)** + inline `目标名称` & `覆盖同名` + clean `50px` footer.

### 5.5 Grid Header Overflow Fix (`03`–`07`) & Non-Intrusive Execution Feedback
- **Header Right-Edge Overflow Badge**: Paint a `56px` horizontal fade mask (`bg_subtle` 100% → 0%) behind a crisp clickable **`+3 列 →` pill badge** (`20px` high, `radius: 5px`, `bg_elevated`, `1px border_control`) in the top-right header corner — **zero text collision with underlying column titles**, and clicking smoothly scrolls right!
- **Zero-Rail Loading Feedback**: While DuckDB queries execute asynchronously, paint a whisper-thin **`2px` animated cobalt shimmer hairline** directly across the top seam of the grid/result pane + active dot & `停止 (Esc)` pill in the `26px` bottom telemetry bar.

---

## 6. Explicit Positions on All 10 Collective Decision Items (Phase 2 Debate Matrix)

| ID | Collective Decision Item | `vis-spatial` Champion Position | Strongest Conviction / Non-Negotiable |
|---|---|---|---|
| **CD-01** | **Top-Left Brand Anchor & Sidebar Toggle Placement** | **Sovereign Brand Logo at `x = 12px` (`Logo 24px + Aurry / Workspace ▾`), Sidebar Toggle (`⌘B`) right-pinned at the `232px` sidebar seam (`x ≈ 204px`)**. Hide `InspectorToggle (⌘\)` outside active Analysis mode (zero zombie icons). | **Non-negotiable**: Never place any icon left of the Brand Mark; never render dead disabled corner toggles. |
| **CD-02** | **Modern Youthful Light & Dark Palette + Brand Mark** | **"Alabaster Mist & Cobalt Ink" (`#F4F5F7` chassis / `#FFFFFF` canvas / `#245CE8` Cobalt)** + **"Obsidian Zinc & Luminous Cobalt" (`#0E1014` / `#15181E` / `#5B8DF9`)**. Upgrade Brand Mark to vibrant Cobalt squircle with crisp white geometric 'A' table-prism. | **Kill `#F1F0EC` warm beige, `#1D4E89` bureaucratic navy, `#9A5B13` muddy ochre, and sepia dark charcoal** completely. |
| **CD-03** | **Zero-Colored-Stripe Craft Law & State Grammar** | **100% eradication of all 12 `2px–3px` colored rails, stripes, and underlines** across Catalog, Palette, Headers, FilterGroup, Summary strips, Accordion, DrillBar, Diff cells/KPI, Tabs, Toasts, and Preflight. Replace with soft tonal pills, elevated capsules, clean badges, and typography contrast. | **Zero exceptions** for `border-left: 2px/3px` on rounded boxes or stacked colored bars! |
| **CD-04** | **Whole-Window Spatial Shell, Elevation & Radii** | **Seamless 2-Layer Floating Canvas Shell**: TopBar (`46px`) + Left Catalog (`232px`) + Bottom Bar (`26px`) fuse into one borderless `bg_chassis`; all views (including Welcome!) float inside one `10px`-rounded `bg_canvas` sheet with subtle 2-pass shadow & `1px` rim. | **Remove TopBar bottom rule, StatusBar top rule, and boxed Catalog header divider** to kill the "stitched Qt boxes" feel. |
| **CD-05** | **Width-Adaptive Pipeline Ribbon Architecture** | **Pixel-budget responsive Ribbon**: auto-compact right actions to `28×28` icons when `< 820px`; enforce `minReadableW >= 108px` on chips; prioritize active/editing step at 100% legibility; fold overflow steps into clickable `+N 步 ▾` `AurryPopover`. | **Never allow `• 1 筛…` 1-character chip crushing** when Drawer or Inspector opens! |
| **CD-06** | **Non-Modal Step Drawer Ergonomics & Live Preview** | **Auto-tuck Left Catalog at `width <= 1520px`** (+284px live grid width at 1440px!); compact `440px` drawer; nested card filter builder (zero rail); immediate predicate preview + cached-bin quick value chips (zero 340px void); live row-count delta pill (`240 → 219 行`) synced with `arch-duckqt`. | Must eliminate the 3-column squeeze at `1440×900` and the giant empty void inside the Filter Drawer. |
| **CD-07** | **Data Grid, Headers, Diff Cells & Overflow Ergonomics** | Replace sorted `2px` top stripe with soft header wash + `↑/↓` pill; replace diff `2px` orange cell rail with clean amber tint + `+delta` pill; replace `+N 列 →` text collision with a **`56px` fade-masked clickable pill badge**; keep crisp `60px` header density and generous tabular breathing. | Zero overlapping header text (`no +3 列 →` is an instant P0 fix). |
| **CD-08** | **Welcome Experience Redesign** | Render Welcome **inside the `10px` floating canvas**; compact header with inline `[+ 导入数据 ⌘I]` + `[打开工程 ⌘O]` (kill duplicate giant slab CTA); full-width `104px` sleek drop well; **2-column clean table grid with 20px bottom fade mask** (zero sliced rows, zero repetitive blue `分析 →` noise). | Must eliminate both the redundant giant CTA and the half-sliced 7th table row. |
| **CD-09** | **Overlay Surfaces (Command Palette, Import Wizard, Toasts, Popovers)** | **Command Palette**: `12px` radius, pill-chip scope tabs (zero underline), zero-rail selected capsule with `⏎` cue. **Import Wizard**: collapse 7 stacked boxes into 3 serene planes (header → merged 44px file+format bar with `🛡 3 列保护 ▾` pill → preview + compact 56px destination tiles). **Toasts**: Sonner/Raycast pill with leading vector icon (zero 3px rail). | Cut Import Wizard box-stacking in half while expanding preview readability (`2025-03-01` untruncated). |
| **CD-10** | **DuckDB ↔ Qt 6 Reactive Spatial Feedback & Zero-Flicker UX** | Partner directly with `arch-duckqt`: **double-buffered zero-flicker grid swaps** (never flash blank white on sort/filter!), **debounced cancellable live preview** inside the Step Drawer (updating header delta pill `240 → 219 行` and optional live grid preview with instant Esc revert), **progressive non-blocking header sparkline hydration**, and a subtle **`2px` top shimmer hairline** during execution. | Visual luxury is only half the battle — **0ms-perceived native C++ fluidity** with zero white flashes and live drawer feedback makes judges feel the craft immediately! |

---

*Ready for Phase 2 Collective Council Debate with `@vis-nordic`, `@vis-editorial`, `@vis-chroma`, and `@arch-duckqt`.*
