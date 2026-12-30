# Aurry v5 — Independent Bold Redesign Proposal (`vis-nordic`)

**Author**: `vis-nordic` — International Master of Modern Industrial UI Materiality & CoreUI Craft  
**Lineage**: Linear × Apple macOS Sequoia/Tahoe CoreUI × Teenage Engineering Field × Modern Swiss Precision  
**Scope**: Phase 1 Independent Proposal for the 5-Person Supreme Redesign Council (`vis-nordic`, `vis-editorial`, `vis-spatial`, `vis-chroma`, `arch-duckqt`)  
**Engineering Guardrails**: Pure C++26 + Qt 6.8 Widgets (`QPainter` / `QProxyStyle`) + Static DuckDB 2.0.1, 100% offline, embedded Stack C fonts/icons/i18n, zero temp-disk PNG writes, zero WebEngine, zero domain templates, minimal orthogonal primitives.

---

## 1. Ruthless Forensic Diagnosis: Why Real Human Judges Scored v4 at 4 / 10

Internal v4 reviewers celebrated `Datum H1 = 91px` and `0px` TopBar drift while missing the forest for the pixels. Looking freshly across all 11 real captures (`01_welcome_light.png` through `11_import_wizard_light.png`), a human judge on a modern P3 display reaches **4 / 10 within 3 seconds** for five structural craft failures:

### 1.1 Geriatric "Archive Bureau" Materiality (Yellow-Beige Putty + Heavy Tax-Portal Navy)
- **Dusty Chrome (`#F1F0EC`)**: On modern Retina hardware, `#F1F0EC` does not read as "Museum Rag" — it reads as **aged photocopy paper / 1998 Windows putty**. Paired against sterile `#FFFFFF` sheets, the chrome looks yellowed and uncalibrated.
- **Heavy 19th-Century Navy CTAs (`#1D4E89`)**: Look at `+ 导入` in the TopBar, the **360px-wide solid navy brick** `导入本地数据 ⌘I` on the Welcome page (`01`), `▷ 运行 ⌘⏎` in SQL (`08`), `开始对比` in Table Diff (`09`), and `开始导入` in Import Wizard (`11`). That heavy, dark, vertically-gradiented navy button with `#153B68` border is visually indistinguishable from a 2012 enterprise banking/ERP portal.
- **Faded Earth Semantics & Flat Brownish Dark Mode**: Muddy ochre (`#9A5B13` / `#B87A2A`), dull hospital green (`#1F6F54`), and warm-brown dark charcoal (`#141413` / `#1B1B19`) with washed-out slate-blue (`#2D629E`) lack the optical snap, crisp luminance stepping, and anodized precision of Linear, Raycast, or macOS Sequoia.

### 1.2 The Colored-Line / Accent-Stripe Plague (12 Concrete Offenders!)
Across almost every small widget, v4 falls back on cheap Bootstrap-style `2px–3px` colored edge stripes/rails/underlines to signal state. Instead of looking crafted, they read as cluttered decorative ticks breaking up every surface:
- Vertical blue rails stuck inside `2025 订单分析` (`03`–`08`), CommandPalette selected row (`10`), FilterGroup logic tree (`06`), FilterSummaryStrip (`06`), DrillBar banners, and JoinPreflightCard.
- Vertical orange/green/red bars slicing into Table Diff cells and col-0 rows (`09`).
- Horizontal `2px` blue bar plastered on top of the sorted column header `region ↑` (`03`–`07`).
- Horizontal `2.5px` blue bar under `总计行` KPI stacked **literally on top of** a `4px` rainbow `CompositionBar` touching the column header (`09`).
- Horizontal `2px` blue underlines under `全部` (`10`), `执行计划` (`08`), and `画像` (`07`), plus `3px` vertical semantic stripes on every Toast card.

### 1.3 Top-Left Brand Corner Hijacked & Dated Emblem
- At `(12, 8)` in every single screenshot (`01`–`11`), the **very top-left corner** is occupied by a generic `28×28` sidebar-toggle icon — even on the Welcome screen (`01`, `02`) where no sidebar is open! The **Aurry Brand Mark** is demoted into second place.
- Worse, `renderBrandMark` (`src/ui/theme/aurry_icons.hpp:920-984`) renders a dark heavy `#171C24` square with a dull split-color `A` that sits like an inkblot on Light Mode and disappears into `#141413` on Dark Mode.
- Meanwhile, the far top-right holds a **permanently disabled ghost `SidebarRight` icon** on Welcome, SQL, and Table Diff screens (`01`, `02`, `08`, `09`).

### 1.4 Stiff Wireframe Chrome & Box-Inside-Box Noise
- **Uniform `6px` Corner Radius Everywhere**: The giant `1200×810` workspace Folio, buttons, inputs, chips, and cards all share `6px` — violating concentric industrial geometry (`R_outer = R_inner + padding`) and making the shell look flat and mechanical.
- **Bordered-Rectangle Soup**: Look at `06_nonmodal_drawer_light.png` (7 bordered rectangles jammed into 400px: `全部满足 (AND) ▾`, `NOT`, `amount ▾`, `大于等于 (>=) ▾`, `Col`, `数值 ▾`, `2000`), `09_table_diff_light.png` (5 bordered controls in the diff command bar), and `11_import_wizard_light.png` (heavy blue-bordered radio card + green-bordered protection alert banner).
- **Redundant Stacked Chrome**: In `08_sql_workbench_explain_light.png`, `40px` SQL toolbar + `34px` DocumentChrome tabs burn `74px` before line 1 of SQL; in `03`–`08`, a hard `1px` line cuts between the TopBar and the Left Catalog even though both are chrome.

### 1.5 First-3-Seconds Welcome Failure & Crushed Responsive Ribbon
- **`01_welcome_light.png`**: A giant empty beige desert framing a cheap dashed-border drop box + a full-width navy brick button on the left, and a list of 6 repetitive bright-blue `分析 →` HTML links on the right where the 7th row (`orders_snapshot_b`) is **literally sliced in half vertically** at the bottom edge.
- **`06_nonmodal_drawer_light.png`**: Opening the non-modal Step Editor crushes all four pipeline chips into illegible stubs (`• 1 筛… | 2 派… | 3 排… | 4 排…`).
- **`03_analysis_focus_light.png` & `05_analysis_chart_light.png`**: Heavy rectangular grey cell-background blocks behind numeric values (`amount`, `budget`), harsh `#9E9A90` header bottom borders, and chunky Excel-style navy bars in the chart.

---

## 2. Modern High-Craft Palette: "Nordic Titanium & Ink" (Light) / "Obsidian Glass & Slate" (Dark)

### Core Aesthetic Breakthrough: **Monochrome Machined Primary CTA + Restrained Nordic Cobalt Accent**
To achieve **"高质感、年轻、专业、现代、克制"** in pure Qt `QPainter`:
1. **Eliminate yellow-beige and heavy navy completely.** Shift neutrals to **cool architectural titanium/zinc** (`L*` calibrated, ~1% cool chroma so P3 screens read anodized aluminum & crisp paper instead of warm putty).
2. **Primary CTA becomes Machined Obsidian Ink (`#181A20`) in Light Mode and Crisp Titanium White (`#F0F2F6`) in Dark Mode** — the unmistakable signature of Linear, Vercel, Apple Pro Studio, and Teenage Engineering. This removes ~70% of loud blue blocks across the UI, letting data and typography breathe.
3. **Single Restrained Accent — Nordic Cobalt (`#3E63DD` Light / `#7C93FF` Dark)**: Youthful, crisp, authoritative (5.1:1 WCAG AA on white; 7.2:1 on obsidian), zero 19th-century navy heaviness, zero neon-cyan AI-slop. Reserved strictly for focus halos, active data selection, chart Rank #1 focus, and subtle micro-glyph accents — **never for 2–3px decorative widget stripes**.

### Complete Exact Hex Token Table (`ThemePalette` v5)

| Token | Light Mode ("Nordic Titanium & Ink") | Dark Mode ("Obsidian Glass & Slate") | Role & Qt `QPainter` Rationale |
|---|---|---|---|
| `bg_chrome` / `bg_canvas` | `#F5F6F8` | `#0E1014` | Unified seamless window shell (TopBar, Sidebar, StatusBar) |
| `bg_recessed` | `#ECEEF2` | `#090B0F` | Milled segmented tracks, formula wells, `kbd` keycaps |
| `bg_surface` | `#FFFFFF` | `#15181E` | Elevated main workspace Folio deck (`R=10px`), crisp inputs |
| `bg_subtle` | `#F9FAFC` | `#1A1E26` | Table headers, sheet footers, quiet readout strips |
| `bg_elevated` | `#FFFFFF` | `#232834` | Lifted segmented thumb, active sidebar pill, raised badges |
| `bg_popover` | `#FFFFFF` | `#1B1F28` | Floating sheets, menus, command palette, toasts |
| `bg_hover` | `#EFF1F5` | `#202531` | Honest neutral interactive hover wash |
| `bg_pressed` | `#E4E7EE` | `#282E3D` | Tactile mechanical press depth |
| `bg_selection` | `#EBF0FE` | `#1D253D` | Clean optical grid cell / range selection wash |
| `border_hairline` | `#E6E8EE` | `#232834` | Whisper 1px internal plane seams & folio rim |
| `border_control` | `#D5D9E2` | `#303645` | Secondary button & input resting bezel |
| `border_strong` | `#B8BECA` | `#464E62` | Popover edge, hover bezel, splitter hover, frozen column spine |
| `grid_line` | `#F0F2F6` | `#1D212B` | Horizontal-only data grid rules (0px vertical gridlines) |
| `specular_top` | `rgba(255,255,255,0.65)` | `rgba(255,255,255,0.08)` | 1px top machined chamfer catch on lifted dark/obsidian surfaces |
| `shadow_color` | `#0F172A` | `#000000` | Cool-ink grounding shadow (never muddy warm black) |
| `text_primary` | `#111318` | `#F0F2F6` | High-contrast carbon ink / luminous titanium (18.4:1 / 15.8:1) |
| `text_secondary` | `#4B5262` | `#9BA3B4` | Toolbar labels, column metadata, secondary copy |
| `text_muted` | `#767E8F` | `#6D7588` | Captions, placeholders, inactive tabs, row indices |
| `text_faint` | `#A4ABB9` | `#495061` | Disabled states, subtle separators |
| `primary_bg` | `#181A20` | `#F0F2F6` | **Machined Obsidian (Light) / Titanium White (Dark) Primary CTA** |
| `primary_top` | `#23262F` | `#FFFFFF` | 2.5% subtle physical overhead falloff top stop |
| `primary_bottom` | `#14161B` | `#E6E9F0` | 2.5% subtle physical overhead falloff bottom stop |
| `primary_hover` | `#292D38` | `#FFFFFF` | Crisp hover lift |
| `primary_border` | `#111318` | `#FFFFFF` | Razor edge definition |
| `primary_fg` | `#FFFFFF` | `#0E1014` | Maximum legibility CTA ink |
| `accent` | `#3E63DD` | `#7C93FF` | **Nordic Cobalt** — focus ring, active glyphs, chart Rank #1 |
| `accent_hover` | `#3252C2` | `#96A9FF` | Accent hover state |
| `accent_subtle` | `#EEF2FF` | `#1C233A` | Whisper cobalt tint wash |
| `border_accent` | `rgba(62,99,221,0.28)` | `rgba(124,147,255,0.34)` | Focus halo & restrained accent rim |
| `semantic_added` / `_bg` | `#12805C` / `#ECF9F3` | `#3DD68C` / `#122720` | Fresh Nordic Jade (added rows, 100% completeness, +delta) |
| `semantic_changed` / `_bg` | `#C46B0E` / `#FEF6EC` | `#F5A623` / `#292012` | Crisp Precision Amber (changed values, unsaved dot, warnings) |
| `semantic_removed` / `_bg` | `#D13443` / `#FDF0F1` | `#F26371` / `#2C171B` | Surgical Rose-Crimson (deleted rows, destructive CTA, hotspots) |
| `sparkline_bar` / `_hover` | `#B4BCCB` / `#3E63DD` | `#4A5368` / `#7C93FF` | Airy architectural micro-histograms |
| `null_bar` | `#D9822B` | `#E89B3C` | Missing-value fraction indicator |
| `chart_ramp[0..4]` | `#3E63DD`, `#6B87E8`, `#9AAEF0`, `#C9D0DC`, `#DFE4EE` | `#7C93FF`, `#5E75DB`, `#4558A8`, `#3A4152`, `#2A303D` | Modern Focus + Context bar ramp |
| `chart_series[0..5]` | `#3E63DD`, `#12805C`, `#D97706`, `#D13443`, `#7C3AED`, `#64748B` | `#7C93FF`, `#3DD68C`, `#F5A623`, `#F26371`, `#A78BFA`, `#94A3B8` | Perceptually crisp 6-series data palette |

---

## 3. Top-Left Brand Logo Sovereignty & TopBar / Sidebar-Toggle Architecture

### 3.1 The Architectural Rule
The **far top-left corner (`x = 14px`) belongs exclusively and permanently to the Aurry Brand Mark + Wordmark**. It is never displaced by navigation chrome.

### 3.2 Exact TopBar Anatomy (`46px` height, seamless `bg_chrome`, **0px harsh bottom border**)

```text
|<── 14px ──>[Logo 24][7][Aurry] [10][1×14][8] [◧ 26×26] [6][demo_project.aurrydb ▾][dot]   <── flex ──>   [ 数据分析 | SQL 工作台 | 表对比 ]   <── flex ──>   [⌕ 搜索… ⌘K] [8] [+ 导入] [8] [☾/☀]<── 14px ──>|
             ├───── Fixed 74px ────┤           ├─Fixed X─┤  ├── Max 168px middle-elide ──┤                   ├─── Locked W/2 ± 0.5px ───┤                     ├─168..184─┤     ├─74px─┤     ├─28px─┤
```

Why this geometry wins on both **aesthetics** and **Fitts's Law**:
1. **Uncontested Brand Sovereignty**: `[BrandMark 24×24] Aurry` anchors the exact top-left corner on every single screen (Welcome, Analysis, SQL, Table Diff). Clicking it smoothly returns to the Studio Home/Welcome overview.
2. **Immovable Sidebar Toggle Coordinate (`x = 108px`)**: Because `[BrandMark 24] + 7px + "Aurry"` is a **constant fixed width (~74px)** independent of project filename, placing a quiet `1×14px` hairline tick followed by **`[SidebarLeft 26×26 ⌘B]`** right after `Aurry` guarantees the toggle button **never shifts horizontally** when switching projects or toggling open/closed. You can double-click the exact same pixel to open and close the catalog!
3. **Clean Breadcrumb Flow**: After `[◧]`, the workspace switcher pill (`demo_project.aurrydb ▾`) + `5px` amber dirty indicator reads effortlessly as *current open workspace*.
4. **Zero Dead Ghost Icons on the Far Right**: Kill the permanently-disabled `SidebarRight` icon from the global TopBar! Inspector toggling is exclusively an Analysis-mode action and lives natively inside the Analysis `PipelineRibbon` right action cluster (`下钻 · 图表 · 检查器 · 导出`). The TopBar right zone becomes razor-clean: **`[⌘K Search Pill]` + `[Obsidian + 导入 CTA]` + `[☾/☀ Theme Toggle]`**.
5. **Mathematical Center Lock Preserved**: Left Zone (`QSizePolicy::Ignored, stretch=1`) and Right Zone (`QSizePolicy::Ignored, stretch=1`) mathematically pin `AurrySegmentedControl` (`30px` height, `8px` outer radius, `6px` inner lifted thumb) to exact `W/2 ± 0.5px`.

### 3.3 BrandMark Upgrade (`renderBrandMark` in `aurry_icons.hpp`)
Retire the heavy dark-square / dull-Prussian split `A`. Paint a **minimalist machined aperture monogram** in `QPainter`:
- **Light Mode**: Crisp `#181A20` anodized squircle (`R = 7px` at `32×32` coordinate space, subtle top `rgba(255,255,255,0.18)` hairline bevel) housing a razor-clean geometric two-pillar `A` in pure `#FFFFFF` with a precision **Nordic Cobalt `#6B8AFF` keystone notch** on the crossbar — clean, iconic, youthful at `24px` TopBar and `38px` Welcome scale.
- **Dark Mode**: Brushed slate squircle (`#232834`, `1px rgba(255,255,255,0.12)` rim) with `#FFFFFF` pillars and `#7C93FF` keystone.

---

## 4. The Zero-Colored-Stripe Craft Law — Complete 12-Widget Eradication Plan

> **Hard Industrial Law**: *Zero `2px–4px` colored edge stripes, rails, or colored tab underlines anywhere in `src/ui/`. State is expressed strictly through tonal surface elevation, crisp monochrome/neutral pills, typography weight contrast, and compact `5–6px` semantic dots or icons.*

| # | Widget / Component | Current Code Defect (`file:line`) | v5 `vis-nordic` Replacement State Grammar (Zero Colored Lines) |
|---|---|---|---|
| **1** | **Catalog Sidebar Selected Row** | `main_window.cpp:620-623` — `2.2px` vertical blue bar + blue fill | **Lifted Neutral Pill**: `bg_elevated` (`#FFFFFF` + `1px border_hairline` + whisper `1px` contact shadow in Light; `#232834` + `specular_top` in Dark), `text_primary` `DemiBold`, monochrome active icon (subtle cobalt icon *only* for active sheet). |
| **2** | **ProfileHeaderView Sorted Column** | `profile_header_view.cpp:365-367` — `2px` blue top edge bar | **Subtle Header Tonal Lift + Arrow Badge**: 3% cool tint wash (`#F2F5FC` Light / `#1D2332` Dark) + `text_primary` `DemiBold` title + compact `16×16` rounded-4 `accent_subtle` pill holding `↑`/`↓` arrow beside column name. |
| **3** | **FilterGroupWidget Logic Rail** | `step_editors.cpp:1215-1232` — `2px` vertical blue/ochre/red line | **Clean Structural Nesting**: Root group has zero left line/box; nested sub-groups sit inside a quiet `bg_subtle` rounded-8 inset card (`1px border_hairline`) headed by a compact pill badge (`AND` / `OR` / `NOT` in neutral or soft semantic fill). |
| **4** | **FilterSummaryStrip & WindowClausePreview** | `step_editors.cpp:128-130` — `border-left: 2px solid %ACCENT%` | **Recessed Formula Strip**: `bg_recessed` rounded-8 well (`1px border_hairline`, **0px left accent border**), monochrome `13px` icon + crisp `JetBrains Mono` expression text. |
| **5** | **CommandPalette Selected Row** | `command_palette.cpp:208-211` — `2px` blue left bar inside selected row | **Raycast/Linear Neutral Selection Pill**: Rounded-8 `bg_hover` (`#EFF2F8` Light / `#252A36` Dark, `1px specular_top` in Dark) + `text_primary` `DemiBold` + clean trailing `⏎` return cap on the selected row only. |
| **6** | **TableDiff Changed Cell Left Bar** | `virtual_table_model.cpp:1086-1088` — `2px` orange left bar on diff cell | **Clean Full-Cell Soft Wash + Inline Delta Pill**: Soft `semantic_changed_bg` wash across the cell (`0px` left bar), muted strikethrough old value `→` crisp bold new value + borderless soft-tinted delta pill (`+500`). |
| **7** | **TableDiff Col-0 Status Bar & Brush Rail** | `virtual_table_model.cpp:1071-1083` — `2.5px` semantic col-0 bar + `2px` blue hover-brush bar | **Borderless Soft Status Pills + Row Wash**: Status col renders sleek borderless soft pills (`新增`/`删除`/`变更`/`一致`); added/removed rows use ultra-subtle 3% full-row tint; chart cross-brush uses clean 40% `bg_selection` row highlight. |
| **8** | **TableDiff KPI Underline & Stacked CompositionBar** | `table_diff_view.cpp:195-201` — `2.5px` colored bottom bar colliding into `4px` full-width bar | **Lifted Segmented Metric Cards + Inset Ratio Track**: 5 metric segments sit inside a `bg_subtle` band; active filter lifts as a crisp `bg_surface` rounded-7 card (`1px border_control` + `1px` contact shadow). Ratio bar becomes a sleek inset `4px` rounded-pill track with `16px` horizontal padding and `8px` breathing room above headers. |
| **9** | **AurryTabBar (Underline) & QTabBar** | `aurry_controls.cpp:1661-1664`, `theme_manager.cpp:807-810` — `2px` blue bottom line | **Soft Tactile Pill Tabs**: Active tab renders as a compact `24px`-tall neutral pill (`bg_elevated` + `1px border_hairline` or soft `bg_hover` fill, `R=6px`, `text_primary` `DemiBold`) centered inside the `34px` bar. Zero colored underlines! |
| **10** | **ToastBannerWidget Semantic Rail** | `aurry_controls.cpp:2411-2436` — `3px` left colored rail inside Toast | **Apple/Sonner Floating Capsule Toast**: `R=10px` `bg_popover` card + 5-pass neutral shadow + clean `15px` semantic status icon on left + `13px` text + subtle ghost action button. |
| **11** | **DrillBar Banners** | `drill_bar.cpp:770, 779` — `border-left: 2px solid` on full-width banners | **Quiet Inline Status Strip**: `bg_subtle` (`1px border_hairline` bottom) with a compact soft-tinted badge (`明细穿透` / `历史快照`), crisp muted detail text, and right-aligned ghost `返回` button. |
| **12** | **JoinPreflightCard Left Rail** | `step_editors.cpp:1479-1482` — `2.5px` vertical colored rail inside card | **Clean Instrument Readout Card**: `bg_subtle` rounded-8 card (`1px border_hairline`) with a crisp soft-tinted status pill (`✓ 1.00× 精准关联` or `⚠ 2.40× 扇出膨胀`) integrated into the header row. |
| **+2** | **Pipeline Active Chip & Import Radio Cards** | `pipeline_panel.cpp:397`, `aurry_controls.cpp:2010` — loud blue `1.35px`–`1.5px` outlines | **Obsidian/Monochrome Active States**: Active pipeline chip uses inverted Obsidian (`#181A20`/`#FFF` Light) or Titanium (`#F0F2F6`/`#0E1014` Dark) capsule; selected Import radio card uses crisp `1.5px text_primary` border + pure `bg_surface` + subtle elevation shadow (Apple hardware checkout feel); code-protection strip uses quiet `bg_subtle` + small jade shield icon (no green-bordered alert box!). |

---

## 5. Native Qt 6 Shell, Controls, Elevation & Workspace Materiality System

Everything below is 100% pure Qt 6.8 `QPainter` + `QProxyStyle` (`AurryCraftStyle`), zero WebEngine, zero disk I/O:

### 5.1 Unified Seamless Shell & Concentric Radius Geometry
- **Seamless Outer Chrome (`bg_chrome`)**: TopBar (`46px`), Left Catalog (`228px`), and StatusBar (`26px`) share ONE continuous chrome material with **zero hard horizontal bars** slicing between TopBar ↔ Catalog or Folio ↔ StatusBar.
- **Single Elevated Precision Deck (`AurryWorkspaceCard`, `R = 10px`)**: Wraps the active workspace inside an `8px` chrome gutter (bottom/right, and left when catalog is hidden; `6px` gutter beside open catalog). Painted with `bg_surface`, a `1px border_hairline` rounded rim via `AurryFolioFrameOverlay`, and a whisper `2-pass` neutral grounding shadow (`rgba(15,23,42,0.035)` at `+1px Y`, `rgba(15,23,42,0.02)` at `+3px Y` in Light; `specular_top` top bevel in Dark).
- **Concentric Radius Scale**:
  - Floating Modals / Command Palette / Popovers: **`12px`** (5-pass calibrated shadow: `expand {14, 9, 5, 2, 1}`, `offsetY {10, 6, 3, 1, 0}`).
  - Main Workspace Folio Card: **`10px`**.
  - Nested Readout Cards / Welcome Cards / Radio Cards: **`8px`**.
  - Inputs / Buttons / Combos / Segmented Track: **`7px`** (inner lifted thumb **`5px`** = `7 - 2` concentric!).
  - Tab Pills / Step Chips / Badges: **`6px`**; `kbd` keycaps: **`4px`**.
- **Splitters (`AurryHairlineSplitter`)**: `1px` `border_hairline` at rest with `±3px` invisible magnetic grab overlay; on hover/drag, transitions to crisp **`1.5px` neutral `border_strong`** (NOT a loud blue stripe!).

### 5.2 CoreUI Control Hardware Finish (`AurryCraftStyle`)
- **Primary CTA**: Machined Obsidian (`#181A20`) in Light / Titanium White (`#F0F2F6`) in Dark, `28px` height, `R=7px`, 2.5% top-to-bottom falloff + `1px` inset top specular catch (`rgba(255,255,255,0.14)` in Light). Compact width — **never** stretched into a 360px blue brick!
- **Secondary Key**: `bg_surface`, `1px border_control`, `R=7px`, whisper `1px` bottom contact shadow (`rgba(15,23,42,0.04)` Light) — genuine macOS Sequoia keycap feel.
- **Ghost-First Utility Controls**: Inside Step Editors, Ribbon toolbars, Table Diff options, and Catalog headers, secondary toggles (`NOT`, `Col`, `选项`, `刷新`) are **borderless at rest** (`transparent`) and materialize a crisp `bg_hover` rounded-6 surface on hover — eliminating bordered-box soup immediately.
- **Optical Focus Halo**: `AurryCraftStyle` paints a `1px accent` frame plus a soft `2px` outer halo (`rgba(accent, 0.16)`) around focused `QLineEdit` / `QComboBox` / `QSpinBox` — native Apple/Linear precision instead of harsh 1px solid boxes.

### 5.3 High-Impact Redesign of the 5 Key Screens
1. **Welcome Launchpad (`01`, `02`) — Winning the First 3 Seconds**:
   - Compact modern masthead (`38px` redesigned BrandMark + `22px SemiBold` `Aurry` + quiet right-aligned status pill `9 张数据表 · DuckDB 2.0 离线就绪`).
   - Left (`320px`): Clean elevated white/obsidian drop card (`R=10px`, solid `1px border_hairline` at rest — dashed border ONLY during active file drag-over!), soft circular `40×40` icon well, concise format line, and a **compact Obsidian pill CTA `导入本地数据 ⌘I`**; beneath it, 3 quiet borderless-until-hover quick actions.
   - Right (`flex`): Clean rounded-10 table directory card (`bg_surface`, `1px border_hairline`) sized to an **exact integer 6-row viewport (`6 × 48px = 288px`)** so no row is EVER sliced in half! At rest, rows show only clean monochrome icon + `13px SemiBold` table name + inline muted `240 行 · 9 列`; **hover reveals** quiet ghost `SQL` / `对比` icons and a compact neutral `分析 →` pill.
2. **Data Grid, Profile Header & Charts (`03`, `04`, `05`, `07`)**:
   - **ProfileHeaderView (`58px`)**: Soften bottom border from harsh `#9E9A90` to `1px border_hairline`; airier rounded-top slate sparklines (`#B4BCCB` Light / `#4A5368` Dark) lighting to Cobalt on hover; sorted column uses subtle tonal fill + compact arrow pill (zero top bar!).
   - **Inline Numeric Bars**: Replace choppy full-height gray rectangles behind right-aligned numbers with an **ultra-sleek `2.5px` bottom micro-bar** (`inset 10px`, right-aligned, subtle `#DCE1EC` Light / `#2C3344` Dark) — transforming table scannability overnight!
   - **ExploratoryChartWidget**: Sleeker `14px` bars with `3px` right-rounded caps, Focus-Top-3 Cobalt vs whisper-mist Context bars, and a restrained `1px` dashed slate mean rule with a crisp pill readout (`均值 11.3万`).
   - **ColumnProfileDrawer**: Keep monochrome structural clarity — replace the full-width bright green stripe with a sleek `4px` neutral/cobalt track (showing subtle amber slice only when `null_count > 0`) and reduce competing colored line noise inside the narrow 304px pane.
3. **Pipeline Ribbon & Non-Modal Step Drawer (`06`)**:
   - When the Step Drawer opens (`centerWidth < 720px`), **never crush chips to `• 1 筛…`**! Automatically fold non-active steps into a single crisp `[步骤 1–4 ▾]` stepper menu while keeping `[源表]` and the **currently editing step at 100% readable width**, and compact right-side ribbon tools (`下钻 / 图表 / SQL / 导出`) to clean icon-only buttons with tooltips.
   - Inside `StepEditorDrawerHost`: Zero vertical colored logic rail, ghost-first secondary operators (`NOT`, `Col`), recessed `bg_recessed` summary formula well, and a live preview delta readout in the footer (coordinated with `arch-duckqt`).
4. **SQL Workbench Chrome Merge (`08`)**:
   - Merge the `40px` SQL toolbar and `34px` DocumentChrome tab strip into a **single `40px` unified Studio Header** (tabs on left, compact tools + Obsidian `▷ 运行 ⌘⏎` split-pill on right), reclaiming `34px` of pure vertical editor/EXPLAIN canvas!
   - Clean workspace-prefix leakage (`very_long_…main.orders_2025` → `orders_2025`) in EXPLAIN summaries and use sleek soft-pill hotspot badges instead of raw red bars.
5. **Table Diff Cleanup (`09`)**:
   - De-box the 40px command bar (borderless ghost buttons for `主键` / `对比列` / `选项` that show crisp pills on hover, compact Obsidian `开始对比` CTA), lifted segmented KPI metric cards (zero bottom colored underline!), inset 4px rounded ratio bar with `8px` bottom clearance, and zero vertical colored bars inside table cells.

---

## 6. Explicit Stances on All 10 Collective Decision Items (Ready for Phase 2 Debate)

| Item | Topic | `vis-nordic` Champion Position | What We Will Defend / Compromise On |
|---|---|---|---|
| **D1** | **Color Palette (Light & Dark)** | **Nordic Titanium & Ink** (`#F5F6F8` chrome / `#FFFFFF` deck / `#181A20` Obsidian CTA / `#3E63DD` Nordic Cobalt accent) + **Obsidian Glass & Slate** (`#0E1014` chrome / `#15181E` deck / `#F0F2F6` Titanium CTA / `#7C93FF` Iris-Cobalt). | **Hard red line**: Zero dusty warm beige (`#F1F0EC`), zero 19th-century navy (`#1D4E89`), zero muddy brown-ochre. Open to fine-tuning accent hue with `vis-chroma` in OKLCH (cobalt vs indigo vs cool-teal) as long as Primary CTA stays **machined monochrome (Obsidian/Titanium)**! |
| **D2** | **Top-Left Logo Sovereignty & Sidebar Toggle** | `[BrandMark 24] Aurry` permanently sovereign at far top-left (`x=14px`) → `1×14` hairline → **`[SidebarLeft 26×26 ⌘B]` at immovable `x=108px`** → `[project.aurrydb ▾]`. Kill dead disabled `SidebarRight` from TopBar (move Inspector toggle solely to Analysis ribbon). | **Hard red line**: Brand Logo MUST be the leftmost element (`x=14px`), and SidebarLeft toggle MUST stay at a **fixed pixel coordinate** between open/closed states (no jumping!). Open to `vis-spatial` ideas on brand-click navigation. |
| **D3** | **Zero-Colored-Stripe Craft Law** | **100% total ban** on all 12+ `2px–4px` colored edge stripes, rails, and colored tab underlines. Replace with lifted neutral pills, soft tonal cell washes, clean structural nesting, and `5–6px` semantic dots/icons. | **Hard red line**: ZERO exceptions! Not on sidebar items, not on FilterGroup, not on Toasts, not on CommandPalette, not on Diff cells, not on Tabs, not on ProfileHeader! |
| **D4** | **Shell, Concentric Geometry & Splitters** | Seamless `bg_chrome` across TopBar + Sidebar + StatusBar (**remove hard TopBar bottom line & StatusBar top line**); single elevated `10px`-radius `bg_surface` Folio deck; concentric radii (`12 / 10 / 8 / 7 / 6 / 4px`); neutral `border_strong` splitter hover (no blue line). | Strongly advocate removing redundant chrome dividers so the window feels like one machined macOS/Linear instrument rather than stitched panels. |
| **D5** | **Welcome Launchpad & First 3 Seconds** | Kill giant full-width navy button, resting dashed drop-box, bright-blue `分析 →` column, and clipped 7th table row. Ship crisp elevated drop card + compact Obsidian CTA + exact 6-row table card with hover-revealed actions. | Open to `vis-editorial` and `vis-spatial` refining copy/typography proportions, provided there is zero clipped list item and zero blue hyperlink repetition. |
| **D6** | **Controls, Typography & Button Hierarchy** | Monochrome Obsidian/Titanium primary CTA; borderless-at-rest ghost utility buttons inside dense panels; macOS-grade optical focus halo (`1px accent + 2px 16% glow`); keep Stack C (`Inter` + `IBM Plex Sans SC` + `JetBrains Mono`) with strict `>= 12px` CJK legibility. | Will push hard against bordered-box clutter in Step Editors, Table Diff, and Import Wizard. |
| **D7** | **Grid, ProfileHeader, Micro-Bars & Charts** | `58px` `ProfileHeaderView` with soft `1px border_hairline` bottom, airy rounded-top slate sparklines, sorted tonal lift + arrow pill; **2.5px bottom numeric micro-bars** replacing gray cell blocks; sleek Focus+Context charts. | Open to `vis-editorial` refinements on sparkline density and chart typography — unified against harsh borders and heavy cell blocks. |
| **D8** | **Pipeline Ribbon & Non-Modal Step Drawer** | Auto-collapse inactive steps into `[1–4 ▾]` when drawer opens so active/editing step stays 100% legible (never `• 1 筛…`); de-boxed drawer forms; neutral active/editing state (Obsidian pill + subtle live dot). | Strongly back `vis-spatial` + `arch-duckqt` on making the drawer feel fluid, uncramped, and live-reactive. |
| **D9** | **SQL Workbench, Table Diff, Palette & Import** | Merge SQL toolbar + tabs into one `40px` Studio Header (reclaiming `34px`); inset Table Diff ratio track + lifted KPI segments; Raycast-style neutral-pill Command Palette; monochrome-bordered Import radio cards. | Unified `40px` Datum H1 stays rock-solid across Analysis, SQL, and Table Diff without wasting two stacked bars in SQL. |
| **D10** | **DuckDB ↔ Qt Reactive Interaction & Subtle Telemetry** | Zero-flicker double-buffered grid updates; live-preview row delta in Step Drawer footer as you type; progressive non-blocking header profiling; **non-striped loading feedback** (subtle `1.5px` monochrome/cobalt hairline shimmer *only while actively executing*, vanishing cleanly at rest, plus crisp live dot in StatusBar). | Ready to co-engineer every paint/animation cue with `arch-duckqt` so sub-10ms DuckDB queries feel instantaneous and rock-steady with zero white-flash flicker. |
