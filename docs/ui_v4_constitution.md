# Aurry v4 UI/UX Master Constitution
**Design Language: "Kogei & Swiss Folio" (纸墨工造 · 瑞士精工)**  
**Authors**: 4-Master Tier-1 Overall Direction Board — `dir-craft` (Anti-AI-Slop & Human Artistic Craft Veto), `dir-visual` (Visual Identity & Material Physics), `dir-ux` (Desktop UX & Spatial Architecture), `dir-data` (Data Visualization & Analytical Storytelling)  
**Target Standard**: Pure C++26 + Qt 6 Widgets · 100% Offline Air-Gapped · Universal Relational Data Studio · Global Flagship **9.2–10.0 / 10**

> **Baseline Reality Anchor**: Human competition judges scored Aurry v3 at **3.0 / 10** due to lifeless chrome, dead-black brick CTAs, 70%+ blank voids, duplicated step/table panels, washed-out `<10px` header dust, cramped monochrome barcode charts, raw pasted Qt dialogs, and unfolded `PROJECTION` EXPLAIN dumps. Simultaneously, generic 2025–2026 "AI-slop" (Tailwind neon indigo/violet, fake radial glows, Dribbble Bento cards, tinted icon-square soup, SaaS bragging pills) is **PERMANENTLY BANNED**. Aurry v4 is authored as a quiet, timeless, human-crafted desktop instrument in the lineage of **Dieter Rams × Kenya Hara 原研哉 × Josef Müller-Brockmann × Things 3 / iA Writer / Panic Nova / Leica / The Economist**.

---

## 1. Human-Authored Visual Identity, Material Physics & Token Table

### 1.1 Aesthetic Philosophy — "Kogei & Swiss Folio"
- **Light Mode — "Museum Rag & Prussian-Sumi" (宣纸普鲁士蓝 · 墨韵精工)**: Architectural limestone chrome (`#F1F0EC`) framing calm, luminous museum folio paper (`#FFFFFF`) divided by razor-crisp `1px` Swiss pencil-rules (`#E2E0DA`), grounded in **True Sumi Ink (`#181715`)**, ONE cultured heritage pigment — **Mineral Prussian Ink (`#1D4E89`)** — and ONE surgical focal mark — **Editorial Vermilion (`#B83B2A`, 印泥朱砂)** reserved exclusively for mean reference rules, `>=50%` EXPLAIN bottlenecks, and deletion/error telemetry.
- **Dark Mode — "Leica Basalt & Silver Print" (徕卡玄岩 · 银盐暗房)**: True neutral matte photographic carbon (`#141413` chrome / `#1B1B19` charcoal paper — **ZERO blue/purple cast!**), warm archival silver-white ink (`#ECEAE4`), pewter-silver metadata (`#A6A29A`), muted **Prussian Silver-Blue (`#6C9CD2`)**, and surgical **Editorial Vermilion (`#D96B5C`)**.
- **Matte Anodized Prussian Primary CTAs (Kills BOTH v3 Dead-Black Bricks AND Glossy Neon Web Buttons)**: Primary actions (`+ 导入`, `▶ 运行`, `开始对比`, `开始导入`) use Matte Anodized Prussian (`#1D4E89` Light / `#2D629E` Dark) with an ultra-subtle `4%` overhead physical light falloff (`primary_top → primary_bottom`), crisp `1px` anodized edge (`primary_border`), and **ZERO colored drop-shadow glow**.

### 1.2 Locked Human-Authored Pigment & Material Token Table (`ThemePalette`)

| Token Field | Light (*Museum Rag & Prussian-Sumi*) | Dark (*Leica Basalt & Silver Print*) | Role & WCAG Contrast Guarantee |
| :--- | :--- | :--- | :--- |
| `bg_canvas` / `bg_chrome` | `#F1F0EC` | `#141413` | Level 0 architectural limestone / matte photographic carbon (ZERO blue/purple cast) |
| `bg_recessed` | `#E6E4DE` | `#1C1C1A` | Level -1 milled segmented track & subtle recessed wells |
| `bg_surface` | `#FFFFFF` | `#1B1B19` | Level 1 museum folio paper / darkroom charcoal paper (grid, SQL editor, charts) |
| `bg_subtle` | `#F8F7F4` | `#21211E` | Uncoated rag column headers, sheet footer strip, ledger bands |
| `bg_elevated` | `#FFFFFF` | `#282825` | Level 2 lifted segmented thumb & matte secondary controls |
| `bg_popover` | `#FCFBF9` | `#222220` | Level 3 heavy-stock floating sheets, Command Palette, menus, tooltips |
| `bg_hover` | `#EAE8E2` | `#2B2B28` | Honest tonal hover wash |
| `bg_pressed` | `#E0DDD5` | `#33332F` | Honest tonal pressed wash |
| `bg_selection` | `#EBF1F8` | `#1F2D3D` | Calm watercolor Prussian selection wash |
| `border_hairline` | `#E2E0DA` | `#2A2A27` | Crisp `1px` Swiss pencil-rule plane divider |
| `border_control` | `#CCC9C0` | `#3A3A36` | Milled physical input/control rim & tree connectors |
| `border_strong` | `#9E9A90` | `#52514C` | Floating sheet contour & focused control rim |
| `border_accent` *(v4)* | `rgba(29,78,137,0.28)` | `rgba(108,156,210,0.34)` | Quiet Prussian focal hairline |
| `grid_line` | `#EFEDE8` | `#242421` | Horizontal-only ledger hairlines |
| `specular_top` | `rgba(255,255,255,0.55)` | `rgba(255,255,255,0.045)` | Whisper-subtle chamfered light catch (NEVER glossy plastic glass) |
| `text_primary` | `#181715` | `#ECEAE4` | True Sumi ink (**17.6:1** AAA) / warm silver-white (**14.8:1** AAA) |
| `text_secondary` | `#4E4B45` | `#A6A29A` | Architectural graphite (**8.6:1** AAA) / pewter-silver (**6.7:1** AA+) |
| `text_muted` | `#6B6760` | `#827E77` | Stone-grey (**5.5:1** AA+) / graphite-taupe (**4.6:1** AA) |
| `text_faint` | `#9C9890` | `#575550` | Disabled-only glyphs & faint dividers |
| `accent` | `#1D4E89` | `#6C9CD2` | **Mineral Prussian Ink** (**8.4:1** Light / **6.1:1** Dark) |
| `accent_hover` | `#163D6B` | `#84B0E0` | Prussian hover state |
| `accent_subtle` | `#EDF2F8` | `#1E2C3C` | Calm Prussian tint wash |
| `primary_bg` | `#1D4E89` | `#2D629E` | Matte Anodized Prussian primary CTA base |
| `primary_hover` | `#163D6B` | `#3772B5` | Primary CTA hover |
| `primary_fg` | `#FFFFFF` | `#F5F4F0` | Primary CTA ink (**8.4:1** Light / **5.8:1** Dark) |
| `primary_top` *(v4)* | `#225899` | `#346CAD` | Ultra-subtle 4% overhead physical falloff top stop |
| `primary_bottom` *(v4)* | `#19457A` | `#27578E` | Ultra-subtle 4% overhead physical falloff bottom stop |
| `primary_border` *(v4)* | `#153B68` | `#4A82C0` | Crisp anodized outer edge |
| `primary_shadow` *(v4)* | `rgba(0,0,0,0)` | `rgba(0,0,0,0)` | **ZERO colored CTA drop-shadow glow** |
| `control_top` *(v4)* | `#FFFFFF` | `#252522` | Subtle matte paper/metal secondary key top |
| `control_bottom` *(v4)* | `#FAF9F6` | `#20201D` | Subtle matte paper/metal secondary key bottom |
| `ambient_glow` *(v4)* | `rgba(0,0,0,0)` | `rgba(0,0,0,0)` | **DISABLED (`alpha = 0`) — ZERO radial neon aura anywhere** |
| `shadow_color` *(v4)* | `#181715` | `#000000` | True neutral paper/charcoal grounding shadow |
| `semantic_added` / `_bg` | `#1F6F54` / `#EEF6F2` | `#5EA88A` / `#182922` | Botanical Patina green (added rows, positive delta, protection shield) |
| `semantic_changed` / `_bg` | `#9A5B13` / `#FBF5EC` | `#D49B4B` / `#2B2316` | Raw Mineral Ochre (modified cells, warnings) |
| `semantic_removed` / `_bg` | `#B83B2A` / `#FBF0EE` | `#D96B5C` / `#2D1B19` | **Editorial Vermilion** (removed rows, negative delta, mean-line, `>=50%` hotspot) |
| `sparkline_bar` / `_hover` | `#636A73` / `#1D4E89` | `#807D75` / `#6C9CD2` | **Graphite-Ink header charts (`>= 4.2:1`) → Prussian on hover/sort** |
| `null_bar` | `#B87A2A` | `#C89242` | Muted mineral ochre null indicator |

### 1.3 Editorial Print Chart Ramp & Multi-Series Mineral Palette
- **`chart_ramp[0..4]` — Focus + Context Print Ramp (The Economist × Financial Times)**:
  - Light: `#1D4E89` (Rank #1 Prussian Focus), `#4E749E`, `#7C96B4`, `#A8B0BA` (Below-Mean Architectural Stone), `#C5C9CE`
  - Dark: `#6C9CD2` (Rank #1 Prussian Silver-Blue), `#557CA8`, `#446080`, `#4F4E4A`, `#3C3B38`
- **`chart_series[0..5]` — Colorblind-Safe Mineral Palette** *(strictly for multi-series Scatter/Line grouping — NEVER for categorical header strips, column type dots, or step-chip rainbow dots!)*:
  - `[0]` Prussian `#1D4E89` / `#6C9CD2`
  - `[1]` Editorial Vermilion `#B83B2A` / `#D96B5C`
  - `[2]` Botanical Patina `#2B7A62` / `#5EA88A`
  - `[3]` Mineral Ochre `#B57614` / `#D49B4B`
  - `[4]` Slate-Plum `#6B5B8A` / `#9D8EC0`
  - `[5]` Warm Graphite `#6E6A63` / `#969188`

### 1.4 Honest Material Physics & Brand Craft
- **Architectural Folio Plane (`AurryWorkspaceCard`)**: Calm **`6px` radius** folio plane (`4–6px` inset from `bg_chrome`), crisp `1px` `border_hairline` rim, single whisper-light grounding pass (`alpha = 5` Light / `16` Dark). Inside the folio, divide regions ONLY with crisp `1px` Swiss hairlines — **NO cards-inside-cards, NO glossy white plastic top stripes, NO neon halos**. `setAmbientGlowEnabled(...)` is an API-compatible visual no-op.
- **Heavy-Stock Floating Sheet (`paintFloatingSheet`)**: Refined **`10px` radius**, `14px` transparent shadow gutter around `cardRect`, matte `bg_popover`, crisp `1px` `border_strong` contour, calibrated neutral `shadow_color` 4-pass drop shadow (Light alphas `{4,8,13,18}`, Dark alphas `{14,24,42,66}`), whisper chamfer top edge (`specular_top`). `radialTopGlow` is **forced OFF** (no-op).
- **Monolithic Brand Emblem (`renderBrandMark`)**: Braun × Leica precision matte Sumi-Prussian anodized squircle hosting a crisp, geometric architectural caliper `'A'` with subtle silver-paper vs Prussian-ink tonal contrast — **ZERO glossy crystal facets, ZERO hero halo**.
- **Tactile Controls**:
  - *Primary CTA*: Matte Anodized Prussian (`primary_top → primary_bottom`, `1px` `primary_border`, zero drop shadow).
  - *Secondary / Outline Button*: Matte paper/metal sheen (`control_top → control_bottom`, `1px` `border_control`).
  - *`AurrySegmentedControl`*: Milled `bg_recessed` track with subtle `1px` recessed upper inner edge + matte `bg_elevated` lifted thumb + Prussian active icon + crisp semibold text.
  - *Shortcut Indicators*: Quiet typographic monospace (`⌘K`, `⌘I`, `ESC`) with hairline micro-border (`bg_recessed`, `1px` `border_hairline`, `11px` embedded **`JetBrains Mono`**) — NO heavy 3D keycap blocks cluttering footers.

### 1.5 Embedded Open Font Stack, Chinese-First Integer Type Scale & CJK Optical Rules (BINDING)
- **Zero OS Font Dependency & 100% Embedded UI Symbol Coverage (Pixel-Identical Across macOS / Windows / Linux)**: All UI, CJK, and monospace typography is compiled directly into Qt Resource `:/aurry/fonts/` as **9 pure SIL OFL 1.1 static TTFs (`400 Regular / 500 Medium / 600 SemiBold`)** and registered at startup via `initializeEmbeddedResources()` (`QFontDatabase::addApplicationFont`). **NEVER depend on macOS-only `PingFang SC` / `SF Mono` or unhinted CJK Variable Fonts!**
  - **UI Latin & Punctuation (`ui_latin`)**: Embedded **`Inter` v4.1** (`Regular 400 / Medium 500 / SemiBold 600`, OFL 1.1 — `useTypoMetrics=True`, `capHeight=0.728`, `xHeight=0.546`, OpenType `tnum=1` zero-jitter tabular UI figures + `cv05=1` hooked `l`, cap-height-matched `⌘ ⇧ ⏎ ↵`).
  - **UI Simplified Chinese (`ui_cjk`)**: Embedded **`IBM Plex Sans SC` v1.1.0** Hinted Static TTF (`Regular 400 / Medium 500 / SemiBold 600`, OFL 1.1 — `capHeight=0.733`, `xHeight=0.541–0.548`, open `12–14px` Hanzi counters, 100% native static `600 SemiBold` in both QSS & C++ across macOS CoreText, Windows DirectWrite, and Linux FreeType).
  - **Tabular Numbers, SQL & Shortcuts (`mono`)**: Embedded **`JetBrains Mono` v2.304** (`Regular 400 / Medium 500 / SemiBold 600`, OFL 1.1 — `useTypoMetrics=True`, `capHeight=0.730`, `xHeight=0.550`, unambiguous `0/O/1/l/I`, `calt=0` so SQL operators `>=`, `<=`, `!=`, `<>`, `--` render 100% literal ASCII).
  - **Locked Tri-Script Optical Triad & Zero OS Fallback**: Fallback chains `{"Inter", "IBM Plex Sans SC", "JetBrains Mono"}` (UI) and `{"JetBrains Mono", "IBM Plex Sans SC", "Inter"}` (Mono) lock cap-height within `< 0.7%` across all three scripts and cover `38/38` rendered UI symbols (`⌘ ⇧ ⏎ ↵ ▾ ▸ ▴ › → ← ↑ ↓ ⇄ ≥ ≤ ≠ ∈ ∉ × ✓ ✕ ✗ — – · • ◆ ━ … ¥ ￥ ⚠ ⋯ ▶ ▲ ⌫ ⌥ ⌃`) with **ZERO OS fallback escapes** (`PreferAntialias` + `PreferVerticalHinting`). Non-text icons (`▭`, `☾`, `⚙`) MUST always be vector-painted via `aurry_icons.hpp`, NEVER Unicode glyphs.
- **Strict Chinese-First Integer Pixel Floor (ZERO Fractional `.5px` Sizes!)**:
  - **Chinese Text Floor = `>= 12px` EVERYWHERE** (`uiFont()` / `captionFont()` clamp at `12px`). Zero `9px`, `10px`, or `11px` Hanzi prose/captions anywhere in the app!
  - **`11px` Pure-Latin / Digit Micro-Tags ONLY** (`monoFont(11.0)`): Permitted strictly for `⌘K` / `ESC` shortcut tags, row index gutters, bare Latin type tags (`NUM` / `STR`), and numeric count badges (`3`).
  - All QSS & C++ sizes MUST be **exact integers (`px`)** so macOS (72 DPI), Windows (96 DPI), and Linux (96 DPI) render identically without Qt `.5px` rounding drift.
- **Locked Golden Chinese-First Type Scale (`1440×900` High-Density Data Studio)**:
  - Welcome Brand Title (`Aurry`): **`28px`** `displayFont(28)` SemiBold (`600`, tracking `-0.5px`, lh `34px`)
  - KPI Hero Tabular Figures (Diff / Profile): **`22px`** `monoFont(22.0, true)` SemiBold (`600`, tracking `-0.3px`, lh `28px`)
  - Sheet / Dialog Title (`AurrySheetHeader`): **`16px`** `displayFont(16)` SemiBold (`600`, tracking `-0.2px`, lh `22px`)
  - Section / Chart Headline / Panel Title: **`15px`** `uiFont(15, QFont::DemiBold)` (`600`, lh `21px`)
  - Long-Text Prose Drawer & Welcome Reading Copy: **`14px`** `uiFont(14, QFont::Normal)` (`400`, lh `22px`)
  - Dense Grid CJK Cells (`32px` row), TopBar / Catalog / Tabs / Command Row 1: **`13px`** (`400 Regular` in grid cells; `500 Medium` / `600 SemiBold` active in chrome — sub-pixel `0.07px` cap-height lock with `13px` `JetBrains Mono` numerals while showing `21–22` rows at `1440×900`!)
  - Grid Column Header Titles (`62px` header): **`13px`** `uiFont(13, QFont::DemiBold)` (`600`, lh `18px`)
  - Buttons / Inputs / Combos / Spinners / Checkboxes / Radios / Ribbon Actions: **`13px`** `500 Medium` (`600` Primary CTA)
  - Grid Tabular Numerals, 18-Digit Codes & SQL Editor: **`13px`** `monoFont(13.0)` / `codeFont(13)` (`400 Regular`, `calt=0`, SQL lh `22px`)
  - Header Micro-Stats, Sheet Subtitles, Ribbon Filter Chips, Command Row 2, Status Bar, Footers, Tooltips, Inline Diff Deltas: **`12px`** `captionFont(12)` (`400`/`500`; `monoFont(12.0, true)` for deltas)
  - Pure-Latin/Digit Micro-Tags (`⌘K`, `ESC`, row numbers, count pills): **`11px`** `monoFont(11.0)`
- **Mandatory CJK + Latin/Digit Half-Space**: Always space CJK and numbers/Latin tokens (`240 行`, `4 类`, `3 步`, `219 行 · 11 列 · 8.7 ms`, `筛选：amount ≥ 2,000`). Never write cramped `240行`, `4类`, `3步`, `2列`.

### 1.6 Cross-Platform Zero-Intrusion & Embedded Packaging Law (BINDING)
- **Zero Disk Intrusion (ZERO Temp-Dir Icon PNG Writes)**: Eliminate ALL runtime writes of QSS icon PNGs to `QDir::tempPath()` (remove `ensureIconPng` in `theme_manager.cpp` and `menuChevronIconPath` in `studio_helpers.hpp`). Every checkbox, radio indicator, combo chevron, spinbox arrow, and menu indicator MUST be drawn directly in-memory via **`AurryCraftStyle`** (`QProxyStyle` wrapping Qt `Fusion`) + `aurry_icons.hpp` / compiled `:/aurry/` QRC assets!
- **Cross-Platform Zero-Drift Base**:
  - Force **`QStyleFactory::create("Fusion")`** wrapped in **`AurryCraftStyle`** inside `ThemeManager` so macOS, Windows, and Linux never introduce divergent native control geometry, focus halos, or padding.
  - Embed Qt Chinese localization directly at **`:/aurry/i18n/qtbase_zh_CN.qm`** (installed idempotently inside `initializeEmbeddedResources()`).
  - Statically link **`duckdb_static`** (`AURRY_STATIC_DUCKDB=ON`) into `aurry_engine` — ZERO external `libduckdb.dylib` / `.dll` / `.so` runtime path dependency while keeping offline built-in extensions (`parquet`, `json`, `icu`, `core_functions`, `autocomplete`) 100% functional!

---

## 2. Unified Zero-Redundancy Spatial Architecture

| Mode / Surface | Left Catalog (`232px`) | Main Architectural Folio (`AurryWorkspaceCard`) | Right Inspector (`304px`) | Spatial & Craft Outcome |
| :--- | :--- | :--- | :--- | :--- |
| **Welcome Home (0 sheets)** | **Auto-hidden** (`catalogPrefPerMode[0]` kept `true` so creating a sheet restores it) | Quiet centered **`860px` Asymmetric Swiss Monograph** on `bg_chrome` divided by a single `1px` vertical hairline (Left: Paper Drop Folio + 1 Prussian button + 3 borderless rows; Right: Full-Name Editorial Table Ledger) | Hidden | Zero duplication, zero marketing fluff, zero Bento clutter |
| **Analysis Focus (default)** | Visible (`232px`, `0`-count sections hidden!) | `38px PipelineRibbon` + `0px` silent `DrillBar` + Full-Width `DataGridView` (`~1192px` wide — displays all 10–11 cols!) | **Collapsed by default (`0px`)** | Kills duplicate step list + 75% blank sidebar void |
| **Analysis + Chart** | Visible (`232px`) | `DataGridView` (`60%`) + `ExploratoryChartWidget` (`40%`, **min `310px`** at `1440×900`) | Collapsed (opens on demand) | Breathing `18–22px` Economist-style bars + `42px` natural-language header |
| **Analysis + Inspector Open** | Visible (`232px`) | `DataGridView` (`~888px`+) | Open (`304px`): Tab 0 `步骤` (Top 52% clean timeline + Bottom 44% **Live Step Detail & CTE Card**), Tab 1 `SQL`, Tab 2 `画像` (Visual-first, zero clipping) | Zero blank voids in ANY inspector tab |
| **SQL Workbench** | Visible (`232px`) | `40px` single-tier toolbar + `34px DocumentChrome` tabs + `48%` SQL Editor / `52%` Bottom Pane (`查询结果` / **Folded Print-Grade `执行计划`** / `执行消息`) | Hidden | Crisp 4-row folded EXPLAIN bottleneck waterfall |
| **Table Diff** | **Auto-collapsed (`0px`)** | **ONE Unified `48px` Command Strip** (with `[⚙ 选项]` popover) + **ONE Continuous `50px` Hairline-Divided Swiss Financial Ledger KPI Strip** + `4px` Composition Bar + **100% Full-Width Diff Grid** | Hidden | Reclaims `82px` vertical chrome, kills 5 floating KPI boxes & `300px+` right void |

**1-Click Contextual Inspector Open Triggers**:
1. Click any column header profile action → auto-opens Inspector (`304px`) on **Tab 2 (`画像`)**.
2. Click sleek **`SQL`** toggle in `PipelineRibbon` → toggles Inspector on **Tab 1 (`SQL`)**.
3. Click Inspector toggle (`⌘\`) or ribbon step chip context menu `"检视步骤详情"` → opens **Tab 0 (`步骤`)**.

---

## 3. Exact Additive C++ Interface Contracts & File Ownership (6-Sector Parallel Matrix)

### 3.1 Non-Negotiable File Ownership (Zero Collisions)
- **Wave 0 / Parallel Packaging Infra**:
  - **`sec-embed`**: `resources/*` (`fonts/*`, `i18n/qtbase_zh_CN.qm`), `cmake/*`, `CMakeLists.txt`, `src/ui/theme/embedded_resources.{hpp,cpp}`.
- **Wave 1 (Foundation — lands before Wave 2 so all 5 sectors compile against v4 theme/controls & embedded fonts)**:
  - **`sec-theme`**: `src/ui/theme/theme_manager.{hpp,cpp}`, `src/ui/theme/aurry_controls.{hpp,cpp}`, `src/ui/theme/aurry_icons.hpp`, `src/ui/studio/studio_helpers.hpp`, `tests/test_ui_grid.cpp` (L483–620 theme/control assertions ONLY).
- **Wave 2 (5 Parallel Sector Teams — treat `src/ui/theme/*`, `resources/*`, `CMakeLists.txt` & `studio_helpers.hpp` as READ-ONLY)**:
  - **`sec-grid`**: `src/ui/grid/{profile_header_view,data_grid_view,virtual_table_model,column_profile_drawer,long_text_drawer}.{hpp,cpp}`, `tests/test_ui_grid.cpp` (L860–885 header height & grid assertions ONLY).
  - **`sec-charts`**: `src/ui/charts/exploratory_chart_widget.{hpp,cpp}`.
  - **`sec-shell`**: `src/ui/studio/{main_window,pipeline_panel,drill_bar}.{hpp,cpp}`.
  - **`sec-sql-diff`**: `src/ui/studio/{sql_workbench,table_diff_view}.{hpp,cpp}`.
  - **`sec-dialogs`**: `src/ui/studio/{command_palette,import_wizard,export_dialog,step_editors}.{hpp,cpp}`.
- **FORBIDDEN TO TOUCH BY UI SECTORS**: `src/core/*`, `src/engine/*`, `src/pipeline/*`, `src/ingest/*`, `tests/integration/verify_constraints.sh`.

### 3.2 Exact Additive C++ Contracts (100% Preserving All Existing Public Symbols)

```cpp
// ==================== sec-embed / dir-type: src/ui/theme/embedded_resources.hpp ====================
struct EmbeddedFontFamilies {
    QString ui_latin;   // "Inter" (v4.1 static 400/500/600)
    QString ui_cjk;     // "IBM Plex Sans SC" (v1.1.0 hinted static 400/500/600)
    QString mono;       // "JetBrains Mono" (v2.304 static 400/500/600)
};
const EmbeddedFontFamilies& initializeEmbeddedResources(); // idempotent; Q_INIT_RESOURCE + 9 OFL TTFs + qtbase_zh_CN.qm
bool hasEmbeddedChineseTranslation();

// ==================== sec-theme / dir-type: src/ui/theme/theme_manager.hpp ====================
// Preserve ALL 22 core fields + 12 v3 fields + chart_series; APPEND v4 fields:
// ThemeManager::setMode() / ctor invokes initializeEmbeddedResources() and installs
// AurryCraftStyle (QProxyStyle over Fusion) once on qApp with ZERO temp-disk writes.
// uiFont() uses {"Inter", "IBM Plex Sans SC", "JetBrains Mono"} (tnum=1, cv05=1, >=12px CJK floor);
// monoFont() / codeFont() use {"JetBrains Mono", "IBM Plex Sans SC", "Inter"} (calt=0, >=11px micro-tag floor);
// Additive semantic helpers: uiFont(int, QFont::Weight), displayFont(int=28), captionFont(int=12, bool=false), codeFont(int=13, bool=false).
struct ThemePalette {
    // ... existing v1/v3 fields unchanged ...
    QColor border_accent;
    QColor primary_top;
    QColor primary_bottom;
    QColor primary_border;
    QColor primary_shadow;   // rgba(0,0,0,0) — zero colored CTA glow
    QColor control_top;
    QColor control_bottom;
    QColor ambient_glow;     // rgba(0,0,0,0) — disabled, zero neon aura
    QColor shadow_color;
    std::array<QColor, 5> chart_ramp;
};

// ==================== sec-theme: src/ui/theme/aurry_icons.hpp ====================
// Append to enum class IconId (preserve all existing enumerator order):
//   Key, ArrowRight, Flame, Layers, SlidersTune

// ==================== sec-theme: src/ui/theme/aurry_controls.hpp ====================
void paintFloatingSheet(QPainter& p, const QRectF& cardRect, qreal radius = 10.0,
                        bool drawBorder = true, bool radialTopGlow = false); // radialTopGlow forced OFF
void paintSculptedSurface(QPainter& p, const QRectF& rect, qreal radius,
                          const QColor& topCol, const QColor& botCol,
                          const QColor& borderCol, const QColor& topSpecular,
                          bool drawShadow = false, const QColor& shadowCol = QColor());

class AurryWorkspaceCard : public QWidget {
    Q_OBJECT
public:
    explicit AurryWorkspaceCard(QWidget* parent = nullptr);
    void setCornerRadius(qreal radius);           // default 6.0px architectural folio
    void setAmbientGlowEnabled(bool enabled);     // API-compatible no-op (zero neon glow)
};

class AurrySheetHeader : public QWidget {
    Q_OBJECT
public:
    // 52px typography-first header: bare 16px monochrome glyph (ZERO 34x34 tinted icon box!),
    // 15.5px DemiBold title, 11.5px muted subtitle, optional trailing slot, borderless close button,
    // 1px hairline bottom rule, drag-to-move parent frameless QDialog.
    AurrySheetHeader(IconId icon, const QString& title, const QString& subtitle = {},
                     QWidget* parent = nullptr);
    void setTitle(const QString& title);
    void setSubtitle(const QString& subtitle);
    void setIcon(IconId icon, const QColor& accentOverride = QColor());
    void setTrailingWidget(QWidget* widget);
signals:
    void closeRequested();
};

class AurrySheetFooter : public QWidget {
    Q_OBJECT
public:
    // 50px matte rag footer (bg_subtle + 1px top hairline), left telemetry + right Cancel & Prussian CTA
    AurrySheetFooter(const QString& primaryLabel, const QString& cancelLabel = QStringLiteral("取消"),
                     QWidget* parent = nullptr);
    void setStatusText(const QString& text);
    void setLeadingWidget(QWidget* widget);
    [[nodiscard]] QPushButton* primaryButton() const noexcept;
    [[nodiscard]] QPushButton* cancelButton() const noexcept;
    [[nodiscard]] QLabel* statusLabel() const noexcept;
signals:
    void acceptRequested();
    void cancelRequested();
};

// ==================== sec-grid: src/ui/grid/profile_header_view.hpp ====================
// Update static constexpr int kHeaderHeight = 62; kProfileZoneTop = 24;
// Vertical budget: Row 1 y:4..22 (13px SemiBold title), Row 2 y:24..39 (15px micro-chart), Row 3 y:41..59 (12px CJK stat).
// All existing methods & signals preserved 100%.

// ==================== sec-grid: src/ui/grid/data_grid_view.hpp ====================
// Additive methods (all existing methods & signals preserved 100%):
void setAutoStretchColumns(bool enabled = true);
[[nodiscard]] bool isAutoStretchColumns() const;
// Default internal state: inlineDataBars_ = true (subtle 6%/9% neutral graphite wash; off in Diff/code cols),
//                         autoStretchColumns_ = true.

// ==================== sec-charts: src/ui/charts/exploratory_chart_widget.hpp ====================
// Additive enum & control (ChartSpec / ChartType unchanged):
enum class BarVisualStyle { RankedBar = 0, Lollipop = 1 };
void setBarVisualStyle(BarVisualStyle style);
[[nodiscard]] BarVisualStyle barVisualStyle() const;

// ==================== sec-shell: src/ui/studio/pipeline_panel.hpp ====================
// PipelineRibbon additive hooks:
void setInspectorChecked(bool checked);
void setHasDrillableContext(bool drillable);
// Additive signals:
//   void inspectSqlRequested();
//   void inspectStepRequested(int index);
//   void toggleInspectorRequested();

// ==================== sec-sql-diff: src/ui/studio/sql_workbench.hpp ====================
// Additive hooks (default compact = true):
void setExplainCompactMode(bool compact);
[[nodiscard]] bool isExplainCompactMode() const;

// ==================== sec-dialogs: src/ui/studio/command_palette.hpp ====================
// Additive scope filter hooks (default "" = "全部"):
void setScopeFilter(const QString& scope);
[[nodiscard]] QString activeScopeFilter() const;
```

### 3.3 Mandatory Test & Compliance Invariants (Zero Regressions)
1. **`tests/integration/verify_constraints.sh` — 100% PASS**:
   - **Zero domain/audit-specific copy** in `src/` (forbidden terms: `审计*`, `底稿`, `抽凭`, `穿行测试`, `舞弊`, `函证`, `内部控制`, `会计科目`, `科目余额表`, `序时账`, `总账`, `明细账`, `凭证号`, `借方/贷方发生额`, `本福特`, `benford`, `audit_*`).
   - **Zero network / extension / webview APIs** (`httpfs`, `curl`, `QNetwork*`, `QTcpSocket`, `INSTALL `, `WebEngine`, `Python`).
2. **Existing CTest Suite (10/10 PASS, 0 compiler/QSS warnings)**:
   - `welcomeCanvas` preserves `objectName` & `>= 4` visible `QPushButton`s with `property("welcomeTableChip") = true`.
   - `MainWindow::isCatalogVisible()` = `true` whenever a sheet exists in Analysis/SQL and `false` in Table Diff (`test_ui_studio.cpp` L768–778); `isInspectorVisible()` defaults `false` in Focus mode, auto-opens on `inspectColumnProfile()` (Dark shot L745), obeys `setInspectorVisible()` / `setInspectorTab(0|1|2)`.
   - `DrillBar::isHidden() == true` whenever `!isContextActive()`.
   - `JoinSetOpStepDialog::preflightSummaryText()` keeps exact substrings `"左匹配率"` and `"扇出膨胀警示"` when fanout > 1 (`test_ui_studio.cpp` L253–254).
   - `SqlWorkbench::explainTree_` always has `topLevelItemCount() >= 1` even in compact folded mode.
   - `CommandPalette::filteredCount()` defaults to scope `"全部"`, preserving all fuzzy search assertions.
   - `TableDiffView`, `ImportWizard`, `ExportDialog`, `DataGridView`, `ExploratoryChartWidget` preserve all existing public accessors & signals.

---

## 4. Concrete Sector-by-Sector 10/10 Craft Briefs

### Sector 1: `sec-theme` — Kogei & Swiss Folio Pigment, Embedded Fonts & `AurryCraftStyle` Foundation
- Replace v3 tokens in `theme_manager.cpp` with the exact Section 1.2 **Museum Rag & Prussian-Sumi (Light)** and **Leica Basalt & Silver Print (Dark)** hex tables + Section 1.3 `chart_ramp` & `chart_series`.
- **Cross-Platform Embedded Fonts & Zero Disk Intrusion**:
  - Call `initializeEmbeddedResources()` during `ThemeManager` initialization and wire `uiFont()` (`Inter` + `IBM Plex Sans SC` + `JetBrains Mono`) and `monoFont()` / `codeFont()` (`JetBrains Mono` + `IBM Plex Sans SC` + `Inter`) + QSS `font-family` strictly to the 9 embedded OFL 1.1 static TTFs (`400/500/600`).
  - **Delete ALL temp-directory PNG generation (`ensureIconPng` in `theme_manager.cpp`, `menuChevronIconPath` in `studio_helpers.hpp`)!** Implement **`AurryCraftStyle`** (`QProxyStyle(QStyleFactory::create("Fusion"))`) installed on `qApp` to directly paint crisp HiDPI checkboxes, radio buttons, combo drop-down chevrons, spinbox arrows, and menu button chevrons in memory using `QPainter` + `aurry_icons.hpp` — **ZERO disk writes at startup, ZERO OS widget drift across macOS / Windows / Linux!**
- Update `buildStylesheet()` & `studio_helpers.hpp`:
  - Matte Anodized Prussian primary buttons (`qlineargradient(y1:0,y2:1, 0:primary_top, 1:primary_bottom)` + `1px` `primary_border`, zero drop shadow); tactile matte secondary buttons (`control_top → control_bottom`); quiet hairline shortcut badges (`QLabel[kbd="true"]`); strict **`>= 12px` CJK floor** (`11px` pure-Latin/digit micro-tags ONLY) and exact integer `px` sizes across ALL QSS rules.
- Upgrade `aurry_controls.{hpp,cpp}`:
  - `paintFloatingSheet`: `10px` radius, matte `bg_popover`, `1px` `border_strong`, calibrated neutral `shadow_color` 4-pass grounding shadow, whisper chamfer top edge (`specular_top`), `radialTopGlow` forced OFF.
  - `AurryWorkspaceCard`: calm `6px` architectural folio plane (`bg_surface`, `1px` `border_hairline`, single whisper grounding pass, `setAmbientGlowEnabled` no-op).
  - `AurrySheetHeader` (`52px`): typography-first `16px DemiBold` (`displayFont(16)`) title + `12px` muted subtitle (`captionFont(12)`) + bare `16px` monochrome glyph (**ZERO `34×34px` tinted icon-square box!**) + optional trailing widget + quiet borderless `✕` button + `1px` bottom hairline rule + frameless dialog drag support.
  - `AurrySheetFooter` (`50px`): matte `bg_subtle` + `1px` top hairline, left status telemetry, right Cancel + Matte Anodized Prussian primary CTA.
  - `AurrySegmentedControl`: milled `bg_recessed` track + subtle upper inner shadow + matte lifted thumb + Prussian active icon.
- Upgrade `renderBrandMark()` in `aurry_icons.hpp` to the **Monolithic Matte Architectural Emblem** (Braun × Leica precision caliper `'A'` on matte Sumi-Prussian squircle — zero crystal facets, zero hero halo) + append new `IconId`s.
- Update `studio_helpers.hpp`: map `accentForStepKind()` to calm graphite/Prussian/mineral ink without rainbow noise; fix CJK+digit spacing in `describeStepChipShort()` (`2 列`, `1 项`, `3 条件`).
- Update `tests/test_ui_grid.cpp` L483–620 for exact Kogei v4 hex assertions and unit tests covering `AurryWorkspaceCard`, `AurrySheetHeader`, `AurrySheetFooter`.

### Sector 2: `sec-grid` — Swiss 62px Monochrome-Graphite Header, Proportional Fill, Whisper Bars & Tufte Profile Drawer
- **`ProfileHeaderView` (`62px` tall, `kProfileZoneTop = 24`)**:
  - Row 1 (`y: 4..22`): **`13px DemiBold`** column title (`accent` + crisp `2px` Prussian top bar when sorted) + right-aligned **bare `11px` `monoFont(11.0)` `text_muted` Latin type label** (**ZERO rainbow type dots!**).
  - Row 2 (`y: 24..39`, `15px` tall, `>= 4.0:1` contrast):
    - *Histogram (Numeric/Date)*: 16 razor-sharp **Graphite-Ink** (`sparkline_bar`) vertical bars crowned by a `1.2px` smooth density silhouette; **turns Prussian Ink (`accent`) on hover or when sorted**, spotlighting hovered bin at 100%, dimming peers to 28%, and live-scrubbing Row 3 (`5.2k–5.6k · 18 行 (8%)`).
    - *StackedBar (Categorical `<= 8`)*: `7px` crisp strip in **4-step monochrome-graphite tonal harmony** (`#4E4B45` → `#75716A` → `#9E9A90` → `#C6C3BB` Light; `#B8B4AC` → `#8F8B83` → `#68655E` → `#45433E` Dark; `1.5px` gaps; hovered segment lights in Prussian Ink — **ZERO rainbow categorical candy!**).
    - *Completeness (Unique Key / Code)*: `3.5px` clean completeness bar (`sparkline_bar` + `null_bar` tail) — strictly restricted to `is_code_like || ((Text || Integer) && distinct >= non_null && non_null >= 10)` so `Decimal`/`Float` (`amount`, `budget`) ALWAYS show histograms & min–max spans!
    - *DiffStatusStrip*: `6px` 4-color editorial semantic strip (`新增` Patina / `变更` Ochre / `删除` Vermilion / `一致` Stone).
  - Row 3 (`y: 41..59`, `18px`): Strictly **`12px` `captionFont(12)` `text_secondary`** (`>= 5.0:1`), CJK-spaced (`4 类 · 华东 28%`, `2.0k – 6.3k`, `25/01 – 25/03`). In Diff mode `_changed_cols` displays truthful changed-row count (`7 行含变更` or `字段级差异明细`), NEVER `29 行有变更`.
- **`DataGridView` & `GridCellDelegate`**:
  - Row height `32px` (**`13px` `IBM Plex Sans SC` CJK + `13px` `JetBrains Mono` Regular tabular numerals** — sub-pixel `0.07px` cap-height lock across mixed rows, fitting `21–22` visible rows at `1440×900`!).
  - **Zero Right Void (`setAutoStretchColumns(true)` default)**: When total visible column width `< viewport()->width()`, proportionally distribute slack across flexible data/diff columns (priority: merged-diff > text > numeric; keep narrow status/pin columns crisp).
  - **Horizontal Overflow Indicator**: When columns overflow right (`hbar->value() < hbar->maximum()`), paint a subtle `16px` neutral paper fade along header + viewport right edge AND a quiet `+N 列 →` text cue at top-right header corner.
  - **Whisper-Quiet Inline Numeric Magnitude Bars (ON by default for non-code numeric cols `distinct > 2`, off in Diff mode)**: Right-aligned flat **`6%` Light / `9%` Dark neutral graphite-stone wash** (`rect.height() - 10px`, `2px` radius — **ZERO blue tint, ZERO gradient, ZERO right tick**) so tabular numerals remain **100% sovereign**!
  - **Editorial Diff Cells (Zero Pill-Box Clutter!)**: Unchanged rows whisper-calm (`bg_surface`, `76%` neutral ink, clean `—`); `变更` cells paint a calm **`semantic_changed_bg` ochre paper wash** + **`2px` crisp left vertical ochre rule** (**NO inset rounded pill-box around every cell!**), muted strikethrough `old` + ochre `→` + **razor-sharp `text_primary` DemiBold `new`** + clean tabular Patina/Vermilion delta (`+680.50` / `-120.00`, `12px` embedded `JetBrains Mono` DemiBold). Status pills use subtle paper-tinted tags with quiet semantic text.
- **Visual-First `ColumnProfileDrawer` (`304px`, Zero Clipping)**:
  - Replace 4 bloated KPI cards (`145px`) with ONE `5px` completeness bar + **hairline-separated 3-column typographic stat strip (`总计 | 唯一 | 空值`)** + quiet quality line (reclaims `~85px` above the fold!).
  - **`124px` Graphite Histogram + Prussian KDE Curve**: 20 crisp graphite bars overlaid with a `1.5px` smooth Prussian cubic-spline density curve + vertical **Prussian Median** & **Vermilion Mean** hairline ticks with unclipped axis labels (`min` / `max`).
  - **`52px` Tufte Mini-Boxplot**: Subtle graphite/Prussian IQR box, `2px` Median bar, `4px` Vermilion Mean diamond `◆`, whisker caps, hollow outlier dots.
  - Compact 2-column Quantile Grid + interactive Top-K horizontal graphite proportion bars (Prussian on hover, `=`/`≠` filter).
- Update `tests/test_ui_grid.cpp` L1153 (`kHeaderHeight == 62`).

### Sector 3: `sec-charts` — The Economist × Financial Times × Tufte Editorial Graphics
- **Natural-Language Editorial Headline (`42px`, ZERO `X:`/`Y:` grey buttons & ZERO redundant subtitle row)**:
  - Bar/Line: **`按`** `[ 省份 ▾ ]` **`统计`** `[ 金额 · 求和 ▾ ]` `· 共 8 项 · 均值 11.3万`
  - Scatter: **`探索`** `[ 金额 ▾ ]` **`与`** `[ 预算 ▾ ]` **`相关性`** `· 共 219 点`
  - Boxplot: **`按`** `[ 区域 ▾ ]` **`分布`** `[ 金额 ▾ ]` `· 共 5 组`
  - Inline tokens are **quiet editorial underlined/hairline Prussian interactive links** (`13px DemiBold` Prussian ink + `1px` subtle bottom rule / hover `accent_subtle` wash + micro-chevron — NOT bulky bubbly pills!).
- **Ranked Bar & Lollipop (`BarVisualStyle::RankedBar | Lollipop` in `⋯` menu)**:
  - Breathing `40%` height (`min 310px` at `1440×900`), crisp **`2px` architectural bar corners**, whisper `3%` neutral track rails.
  - **Economist Focus + Context Ramp (`chart_ramp[0..4]`)**: Rank #1 in flat matte **Prussian Ink (`chart_ramp[0]`)**, above-mean bars stepping cleanly through muted slate-blue (`chart_ramp[1..2]`), below-mean bars calming to **Architectural Stone (`chart_ramp[3..4]`)** — **ZERO glossy top white highlights, ZERO Dribbble gradients!** Hover snaps bar to crisp Prussian, dims peers to `24%`, shows clean inline `%` + `% vs mean`.
  - **Razor-Thin Dashed Editorial Vermilion Mean Rule** (`semantic_removed`) topped by plain crisp Vermilion text (`均值 11.3万`, `11px Medium`, `bg_surface` halo behind overlapping bar digits — **NO chunky orange pill badge!**).
  - Lollipop option: `2px` architectural stem + crisp `6px` Prussian focal dot.
- **Editorial Area-Line**: Fritsch-Carlson monotone cubic spline in `2px` Prussian Ink + whisper `10%→0%` flat-fade wash + crisp min/max annotations + single-ring focus dot on hover.
- **Ringed Scatter**: Crisp translucent mineral dots (`chart_series`, `32%` fill + `1.4px` stroke) + optional thin dashed graphite OLS linear trendline with quiet `R²` label (toggleable in `⋯` menu).
- **Tufte Boxplot**: Clean matte Prussian-tinted IQR box (`20%` fill + `1.25px` stroke), crisp `2.2px` Median bar, `4.5px` Vermilion Mean diamond `◆`, fine whiskers, hollow outlier circles, quiet inline legend.

### Sector 4: `sec-shell` — Swiss Monograph Welcome, Architectural Folio Frame, Clutter-Free Catalog & Zero-Void Inspector
- **Architectural Shell (`MainWindow`)**:
  - `44px` TopBar on `bg_chrome` (Monolithic Matte Brand Mark + Workspace pill + centered `AurrySegmentedControl` + quiet `⌘K` search field + Matte Anodized Prussian `+ 导入` CTA + Inspector toggle + Theme toggle).
  - Active workspace wrapped inside calm `6px` `AurryWorkspaceCard` (`4–6px` inset from `bg_chrome`) — crisp architectural planes, zero over-boxing.
  - Default Analysis Chart Dock height = **`40%` (`min 310px` at `1440×900`)**.
- **Quiet Swiss Monograph Welcome Home (`welcomeCanvas`, 0 sheets — iA Writer × Things 3 × Swiss Book Cover!)**:
  - Auto-hide Left Catalog (`catalogPrefPerMode_[0] = true` so creating/activating a sheet restores Catalog automatically).
  - Centered **`860px` asymmetric monograph** on calm `bg_chrome` (**ZERO radial glow, ZERO SaaS slogan, ZERO 3 engine capability pills, ZERO 2×2 Bento grid!**):
    - *Left-Aligned Masthead*: `32px` matte Brand Mark + `Aurry` (`26px` refined weight) + ONE quiet 9-char subtitle (`本地关系数据工作室`, `text_muted`).
    - *2-Column Swiss Split divided by a SINGLE `1px` vertical hairline (`border_hairline`)*:
      - *Left (`46%`)*: Clean `152px` Paper Drop Folio (`bg_surface`, `1px` dashed `border_control`, minimal icon + `拖放数据文件或文件夹至此` + quiet format line `CSV · Excel · Parquet · JSON · SQLite · DuckDB`) + ONE Matte Anodized Prussian button (`导入本地数据 ⌘I`) + 3 calm `36px` borderless hairline-separated action rows (`批量合并文件夹`, `打开工程 (.aurrydb)`, `SQL 工作台 ⌘2`).
      - *Right (`54%`)*: Editorial Table Ledger (`工作区数据表 · N` quiet caption + full-width `44px` hairline-separated rows showing **FULL UNTRUNCATED table names** like `orders_snapshot_a`, `orders_snapshot_b`, tabular `240 行 · 11 列`, and quiet `分析 →` button with `property("welcomeTableChip") = true` + subtle borderless `SQL` / `对比` icons; or quiet 3-line Getting Started monograph when 0 tables).
    - *Quiet Footer*: Plain typographic shortcut legend (`⌘K 命令  ·  ⌘I 导入  ·  ⌘E 导出  ·  ⌘⇧D 外观`) — no bulky keycap blocks.
- **Clutter-Free Left Catalog (`232px`)**:
  - **Hide empty `0`-count sections** (`外部链接视图`, `维度层级`) completely until `count > 0`! Add quiet bottom utility strip (`+ 导入` · `+ 层级`).
  - Auto-reveal `28px` inline quick-filter input ONLY when total catalog items `> 8`.
  - Refined `30px` rows with `2px` Prussian active left bar, CJK-spaced counts (`240 行`, `3 步`), right-click `"与另一张表对比…"` direct handoff to Table Diff.
- **Zero-Redundancy `PipelineRibbon` (`38px`) & Zero-Void `PipelinePanel` (`304px`, Collapsed by Default!)**:
  - Default `inspectorOpen_ = false` in Analysis Focus Mode (returns `+296px` to grid!).
  - `PipelineRibbon` (`38px`): quiet hairline-framed editorial step pills (`bg_subtle` + `1px` `border_hairline`, crisp Prussian active rim — **ZERO 6-color rainbow step dots!**); right actions: context-lit `下钻`, `图表`, sleek `SQL` toggle, `导出`, and Inspector toggle.
  - `PipelinePanel` Tab 0 (`步骤`, when open): kill double-bullet `✓ •` bug on step cards (use clean numbered monochrome/Prussian index circle); split vertically — **Top (max 52%)** compact timeline + **Bottom (min 44%)** hairline-separated **Live Step Detail & CTE Preview Pane** (structured parameter rows, syntax-highlighted step CTE SQL snippet, `[编辑参数]` `[启用/禁用]` `[分支为新表]` `[删除]`). Zero blank bottom void!
- **Discoverable `DrillBar` & Sculpted `HierarchyEditorDialog`**:
  - `DrillBar` stays `0px` hidden when inactive; renders crisp `34px` editorial banner for Time-Travel (dimming downstream ribbon chips to `45%` + dashed border), Hierarchy Drill-Down breadcrumbs, and ROLLUP Drill-Through.
  - Upgrade `HierarchyEditorDialog` with frameless floating sheet + typography-first `AurrySheetHeader` + `AurrySheetFooter`.

### Sector 5: `sec-sql-diff` — Mineral SQL Workbench, Folded Print-Grade EXPLAIN & Continuous Swiss Ledger Table Diff
- **SQL Workbench (`sql_workbench.{hpp,cpp}`)**:
  - Mineral syntax highlighting (`DuckDbSqlHighlighter`: Prussian keywords, Patina strings, Ochre numbers & `$params`, Graphite italic comments), Matte Anodized Prussian `▶ 运行 ⌘↵` primary CTA, balanced `48% / 52%` vertical split.
  - **Folded Print-Grade Waterfall `EXPLAIN ANALYZE`**:
    - Default-ON **`[ 精简视图 · 已折叠 N 个内部投影 ]`** toggle (`setExplainCompactMode(true)` default). Losslessly collapses `<1.5%` internal `PROJECTION` wrappers while preserving 100% exact total timing and keeping `>= 1` top-level row.
    - `ExplainOperatorDelegate`: custom `QPainter` `1px` orthogonal tree connectors (`├─`, `└─`, `│` in `border_control`) + **bare crisp bilingual operator labels** + quiet monospace tag (**ZERO rainbow category dots!**): `窗口计算 WINDOW`, `哈希分组 GROUP_BY`, `全表扫描 SCAN`, `排序 ORDER_BY`, `哈希连接 JOIN`, `条件过滤 FILTER`, `列投影 PROJECTION`, `行数限制 LIMIT`, `全局聚合 AGGREGATE`, `CTE 扫描 CTE_SCAN`.
    - `ExplainWaterfallDelegate`: clean `8px` architectural bars (`220px` col, `2px` radius) — `<15%` graphite-stone bar, `15–49%` Mineral Ochre bar, **`>=50%` crisp Editorial Vermilion (`semantic_removed`) bar + quiet Vermilion `热点` text** (**ZERO glowing crimson flame gradients!**).
    - Subtle neutral cardinality bar behind `输出行数`; human-clean `算子摘要` (strip `Projections: #0, #1...` & `Estimated Cardinality: ...` into hover tooltip; show crisp expression).
- **Table Diff (`table_diff_view.{hpp,cpp}`)**:
  - **Collapse Band 1 + Band 2 → ONE Unified `48px` Command Strip**: `[基准表 Combo]` `[⇄]` `[对比表 Combo]` `|` `[主键: order_no]` `[对比列: 4 列]` **`[⚙ 选项]` Popover** `— stretch —` `[合并对照 | 并排双列]` `[仅看差异列 switch]` `[导出]` **`[开始对比]`** (Matte Anodized Prussian CTA).
  - `[⚙ 选项]` popover (`QMenu` + `QWidgetAction`) hosts `toleranceSpin_`, `ignoreWsCheck_`, `ignoreCaseCheck_` (keeps `setSpec()`/`currentSpec()` 100% live; subtle dot indicator when non-default).
  - **ONE Continuous `50px` Hairline-Divided Swiss Financial Ledger KPI Strip** (**KILLS the 5 floating white SaaS KPI cards!**): 5 equal-width seamless ledger segments (`总计行 | 新增 | 删除 | 变更 | 一致`) separated by `1px` vertical hairlines inside a single paper strip, active filter marked by a crisp `2.5px` bottom Prussian/semantic rule + quiet `bg_subtle` wash, paired directly with a **`4px` full-width proportional composition bar** (`新增` Patina | `删除` Vermilion | `变更` Ochre | `一致` Stone).
  - Enable `diffGrid_->setAutoStretchColumns(true)` → **100% full-width edge-to-edge Diff Grid with ZERO right void!**

### Sector 6: `sec-dialogs` — Surgical Command Palette, Heavy-Stock Floating Sheets & 8 Visual Step Builders
- **Surgical `CommandPalette` (`620px` heavy-stock floating sheet, `radialTopGlow = false`)**:
  - `50px` Search Bar (`16px` monochrome search glyph + `15px` crisp input + quiet `ESC` hint) + **`32px` Hairline-Underlined Scope Tabs** (`全部 | 操作 | 数据表 | 工作表 | 步骤` — crisp `2px` Prussian underline like `AurryTabBar`, NOT bubbly pills; `Tab`/`Shift+Tab` cycles; defaults `全部`).
  - **Crisp `46px` 2-Line Structured Rows (ZERO horizontal collision & ZERO `28×28` tinted icon squares!)**:
    - Left: **bare `15px` monochrome outline glyph** (`text_secondary`, turning `accent` on selection).
    - Center: Line 1 `13px Medium` crisp title + Line 2 `11px text_muted` concise subtitle (every command has a clean subtitle!).
    - Right: quiet category text (in `全部`) + quiet monospace shortcut (`⌘I`).
    - Active row: calm `bg_selection` wash + crisp `2px` solid Prussian left bar (**NO glow!**).
  - `30px` Footer: quiet count on left + plain typographic hints (`↑↓ 选择  ·  Tab 分类  ·  ⏎ 执行  ·  ESC 关闭`) on right.
- **Unified Heavy-Stock Floating Sheet Grammar (`ImportWizard`, `ExportDialog`, all 8 `step_editors`)**:
  - Frameless translucent floating sheet (`Qt::FramelessWindowHint | Qt::Dialog` + `Qt::WA_TranslucentBackground` + `14px` shadow gutter + `paintFloatingSheet(p, cardRect, 10.0)`) + shared **`52px` typography-first `AurrySheetHeader`** + **`50px AurrySheetFooter`** (renders impeccably in BOTH live macOS AND `QWidget::grab()` captures!).
- **`ImportWizard` Precision Polish (`900px` wide)**:
  - `AurrySheetHeader` (`导入本地数据` + inline `AurrySegmentedControl` for `[单文件导入 | 文件夹批量合并]`).
  - **Sanitize Parent Path**: Never display raw temp folders (`/tmp`, `/var/folders`, `test_e2e_ui_smoke-*`); show crisp metadata line (`CSV · UTF-8 (BOM) · 8 列 · 6 行预览`) and keep full path in hover tooltip.
  - **Adaptive Preview Table**: Fit all 8 columns cleanly without clipping; cap preview height tightly when `previewRowCount() <= 8` (eliminates the `100px` blank white void under row 6!); style long-ID protection accordion as a calm Patina-accented hairline bar.
- **`ExportDialog` & 8 Visual Step Editors (`step_editors.cpp`)**:
  - Replace raw `QTabWidget` with sleek `AurryTabBar` / `AurrySegmentedControl`; integrate step name cleanly into header/sub-strip instead of raw top form row.
  - **`JoinSetOpStepDialog` → `JoinPreflightGauge`**: Custom-painted **dual horizontal Match-Rate Bars** (clean matte Prussian/Patina bars, `左匹配率 100%` / `右匹配率 80%`) + clear editorial **Fanout Readout** (`✓ 1.00× 精准关联` Patina vs `⚠ 2.40× 扇出膨胀警示` Ochre/Vermilion), preserving exact `preflightSummaryText()` substrings (`"左匹配率"`, `"扇出膨胀警示"`).
  - **`FilterStepDialog` → Architectural Condition Rows**: `2px` left vertical logic rail on `FilterGroupWidget` (`AND` Prussian / `OR` Ochre / `NOT` Vermilion dashed), clean `36px` hairline condition rows with compact `Col`/`Aa` toggle chips + bottom **Live Human-Readable Filter Summary Line**.
  - **`ComputeWindowStepDialog` → Live Window Clause Preview**: Dynamic monospace preview bar (`SUM("amount") OVER (PARTITION BY "region" ORDER BY "amount" DESC)`) updating live for all 15 window functions.

---

## 5. Calibrated Anti-Inflation & Anti-AI-Slop Jury Rubric (BINDING LAW)

> **ANTI-INFLATION & ANTI-AI-SLOP OATH**: Self-flattery ("9.8/10" on a 3/10 build) AND generic AI-generated web-SaaS clichés are PERMANENTLY BANNED. Every visual audit MUST enforce the real human jury scale below and ALL SEVEN Hard Auto-Cap Penalties without mercy.

### 5.1 Anchored 10-Point Calibration Scale
| Score Band | Real-World Human Reference Anchor |
| :--- | :--- |
| **1.0 – 3.0** | **Aurry v2/v3 baseline**: flat Qt utility, dead-black bricks, blank voids, duplicate panels, raw modals, unfolded EXPLAIN spam. |
| **4.5 – 5.5** | **AI-Slop Tailwind / Dribbble clone**: neon indigo/violet, fake radial glow, tinted icon-square soup, SaaS Bento cards, rainbow candy dots. |
| **6.0 – 7.0** | **Polished commercial utility** (DBeaver / Navicat / TablePlus): clean, serviceable, lacks artistic poise. |
| **7.5 – 8.4** | **Modern category leader** (Hex / Observable / DuckDB UI): intelligent, cohesive, pleasant daily driver. |
| **8.5 – 9.2** | **Flagship human craft** (Things 3 / iA Writer / Panic Nova / Craft): honest materiality, surgical typography, calm authority. |
| **9.3 – 10.0** | **Once-in-a-decade competition masterpiece**: stops human judges cold in 2 seconds — *"An actual human master artist built THIS in pure C++26 + Qt 6 Widgets?!"* |

### 5.2 Weighted Evaluation Dimensions (Pass Gate: Weighted Mean `>= 9.2` AND Every Single View `>= 8.8`)
1. **Human Artistic Poise, Pigment Restraint & Honest Materiality (`25%`)**: Museum Rag & Prussian-Sumi (Light) / Leica Basalt & Silver Print (Dark), calm architectural planes, hairline discipline, Matte Anodized Prussian CTAs, zero AI clichés.
2. **Spatial Economy & Flow-State UX (`20%`)**: Zero panel duplication, zero `>20%` dead voids, collapsed default Inspector, Swiss Monograph Welcome, single-bar Table Diff + continuous ledger KPI strip, surgical 2-line Command Palette.
3. **Data Density, Typographic Rhythm & Grid Craft (`20%`)**: Crisp `62px` monochrome-graphite Swiss headers (`13px SemiBold` titles, `12px` CJK micro-stats `>= 5.0:1`, `>= 4.0:1` sparklines), `13px` `IBM Plex Sans SC` + `13px` `JetBrains Mono` sub-pixel optical lock on `32px` rows, CJK-digit spacing, 100% full-width proportional column fill, whisper `6%/9%` neutral magnitude bars, editorial Diff cells, unclipped Profile Drawer.
4. **Publication-Grade Analytical Storytelling (`20%`)**: Natural-language editorial chart headline, breathing `40%` height, Economist Prussian→Stone ranked focus + Vermilion hairline mean rule, smooth KDE/Line/Scatter/Boxplot craft, 4-row folded print-grade `EXPLAIN ANALYZE`.
5. **Engineering, Cross-Platform Zero-Intrusion & Detail Perfection (`15%`)**: Zero compiler/QSS warnings, 10/10 CTest PASS, `verify_constraints.sh` 100% PASS, embedded `Inter v4.1` / `IBM Plex Sans SC` (hinted static 400-500-600) / `JetBrains Mono v2.304` + `qtbase_zh_CN.qm` + `duckdb_static` + `Fusion`/`AurryCraftStyle` with ZERO temp-disk PNG writes, ZERO OS-fallback symbol escapes, zero clipped/overlapping glyphs across all `1440×900` Light & Dark captures.

### 5.3 Seven Binding Hard Auto-Cap Penalties (Instant Ceiling — Zero Exceptions!)
1. **Blank Void (`Cap <= 6.0`)**: `> 20%` unmotivated empty area on any primary canvas, open sidebar, preview table bottom, or table right edge.
2. **Duplication (`Cap <= 6.5`)**: Identical step lists or table lists shown simultaneously in two panes without rich distinct utility.
3. **Micro-Dust / Low Contrast (`Cap <= 6.5`)**: Any Chinese text `< 12px`, any Latin/digit micro-tag `< 11px`, any readable label `< 4.5:1` contrast, or any header sparkline `< 3.0:1` contrast.
4. **Raw Engine / Path Leak (`Cap <= 6.0`)**: Unfolded `< 1.5%` `PROJECTION #0,#1` spam in default EXPLAIN, `旧__`/`新__` leaks, `唯一键` on Float/Decimal, wrong diff row count (`29 行有变更`), or raw temp dir (`test_e2e_ui_smoke-*`) shown in UI.
5. **Flat Wireframe / Clunky Chrome (`Cap <= 7.0`)**: Dead-black brick CTAs, monochrome barcode charts, raw `X:`/`Y:` grey dropdown buttons, sharp unstyled raw Qt modal boxes without `AurrySheetHeader`, or colliding single-line Command Palette rows.
6. **Build / Visual / Compliance Defect (`Instant FAIL`)**: Any compiler or QSS warning, any failing test, any `verify_constraints.sh` violation, or any clipped/truncated/overlapping glyph in any Light or Dark `1440×900` screenshot.
7. **THE ANTI-AI-SLOP VETO LAW (`Cap <= 5.5` — INSTANT REJECTION, enforced by `@dir-craft`)**: Any view exhibiting:
   - Tailwind default neon indigo/blue/violet (`#2563EB`/`#7C3AED`/`#5B8DEF`) or cyberpunk blue-black `#0B0D12` dark slabs;
   - Any radial neon `ambient_glow` halo, glowing left bar, glossy candy-gradient CTA, or colored CTA drop shadow;
   - Any `34×34` tinted sheet-header icon square, `28×28` tinted Command Palette icon tile, or rainbow categorical/header/step-chip dots;
   - Any SaaS marketing fluff (`开始分析任意本地数据`, 3 engine capability pills, `2×2` Bento launch tiles) on Welcome;
   - Over-boxed card-in-card-in-island clutter (floating white KPI cards in Table Diff, inset rounded pill-boxes around diff cells, loud blue numeric bars drowning digits).
