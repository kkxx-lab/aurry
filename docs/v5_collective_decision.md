# Aurry v5 Supreme Redesign Council — Collective Decision Constitution (5–0 Unanimous)

> **Council**: `vis-nordic` · `vis-editorial` · `vis-spatial` · `vis-chroma` · `arch-duckqt` · `duckdb-master` · `cppqt-master`  
> **Vote Record**: **5–0 Unanimous on D1–D10** (`#194`–`#198`) + **7-Master Ratification on D11–D15** (`#209`–`#216`).  
> **North Star**: **高质感 · 年轻 · 专业 · 现代 · 克制** — transforming Aurry from a 4/10 dusty, stripe-cluttered, GUI-blocking v4 desktop app into a **2026 flagship native C++26 + Qt 6.8 + Static DuckDB 2.0.1 precision data studio**.  
> **Immutable Guardrails**: Pure C++26 + Qt 6.8.3 Widgets (`QPainter`/`QProxyStyle`) + Static DuckDB 2.0.1 (`duckdb_static`), 100% air-gapped offline, embedded Stack C fonts/icons/i18n, ZERO temp-disk PNG writes, ZERO domain/audit templates (`verify_constraints.sh`), minimal orthogonal primitives.

---

## Executive Summary of D1–D10 (5–0 Unanimous Resolutions)

| Item | Topic | 5–0 Adopted Resolution |
|---|---|---|
| **D1** | **Top-Left Logo Sovereignty & Sidebar Toggle** | **1C (`vis-chroma` Cursor/Zed Layout)**: Far top-left (`x=14px`) is 100% sovereign **`[BrandMark 24] Aurry / [workspace ▾]`** (dirty indicator dot nested cleanly inside workspace pill). Move `[SidebarLeft ⌘B]` to right-side utility group (`[⌘K] [+ 导入] \| [◧ ⌘B] ([◨ ⌘\] active Analysis only — ZERO dead zombie icons!) [☾/☀]`), plus optional hover collapse glyph inside Catalog header. **BrandMark upgraded** to monolithic geometric `A` + single Cobalt-Iris fulcrum (Obsidian squircle in Light; **Inverted Ceramic Alabaster `#F2F4F7` squircle in Dark**). |
| **D2** | **Modern Color System (OKLCH)** | **2A (`vis-chroma` Direction A — *"Alabaster-Zinc & Obsidian Ink + Cobalt-Iris"*)**: 100% sRGB in-gamut, 100% WCAG AA/AAA (`≥ 4.53:1` Light, `≥ 4.76:1` Dark). Zero yellow-beige (`#F1F0EC`), zero muddy olive dark (`#141413`), zero heavy navy CTAs (`#1D4E89`). **Primary CTAs become high-craft monochrome Obsidian (`#13161B` / `#FFFFFF`) in Light & Ceramic Chalk (`#EBEDEF` / `#0E1014`) in Dark**; **Cobalt-Iris (`#2E60DA` / `#729EFD`)** is strictly budgeted at `≤ 4%` for focus rings, active glyphs, SQL keywords, and chart focus. |
| **D3** | **Zero-Colored-Stripe Craft Law (17-Point Ban)** | **100% total ban on ALL 17 colored lines/rails/stripes/underlines** across `src/ui/` (including `AurryTabBar`, `AurryToastHost`, `AurryHairlineSplitter`, `CatalogItemDelegate`, `ProfileHeaderView`, `FilterGroupWidget`, `FilterSummaryStrip`, `JoinPreflightGauge`, `ImportWizard`, `TableDiffView`, `GridCellDelegate`, `CommandPalette`, `DrillBar`, `TopValueBarRow`, `ExploratoryChartWidget` links). **`AurryTabBar` switches to Elevated Tonal Pill (`24px`, `R=6px`, `bg_elevated` + `1px border_hairline` + `text_primary SemiBold`)** — zero underlines! |
| **D4** | **Seamless Shell, Concentric Radii & Welcome** | Unified seamless `bg_chrome` surround (KILL hard `border-bottom` on `studioTopBar`, hard `border-top` on `studioStatusBar`, and hard Catalog header bottom bar). All 4 modes (**including Welcome**) float inside a single **`10px` concentric-radius `AurryWorkspaceCard` Folio** (`12px` modals/popovers · `10px` Folio · `8px` nested cards · `7px` controls/segmented track · `5–6px` thumbs/pills · `4px` keycaps). Welcome kills the 360px navy slab & 7 blue `分析 →` links: sleek drop card + compact Obsidian CTA + integer-row table directory with `20px` bottom fade (zero half-sliced rows). |
| **D5** | **Data Grid, Headers & Micro-Bars** | `34px` row height (`14px` horizontal padding); IDs & dates stepped down to `text_secondary` (`12.5px`) while numeric metrics elevate in `13px Medium`. Replace 66 noisy `22px` gray blocks with **bottom-anchored `2.5px` neutral baseline micro-bars** (`data_bar_neutral`: `#D5D9E2` Light / `#323742` Dark — zero blue stripe clutter!, globally calibrated by Pass-1 `max_abs`). `62–64px` `ProfileHeaderView` uses **12 clean flat bars** (kill spline-over-bars collision!), removes heavy bar on unique keys, softens header bottom seam to `border_hairline`, and adds a `56px` fade-masked clickable `[+N 列 →]` pill. |
| **D6** | **Adaptive Ribbon, Drawer & Live Preview** | Pixel-budget width-adaptive `PipelineRibbon` (`< 820px` right tools shrink to `28×28` icons; active/editing chip floor `≥ 108px`; overflow middle steps fold into clickable `+N 步 ▾` `AurryPopover` — zero `• 1 筛…` cramping!). Auto-tuck Left Catalog at `≤ 1520px` (+284px grid room at `1440×900`). De-boxed Step Drawer with `1px` neutral structural nesting + immediate formula well + **`LivePreviewController`** (`30/140ms` dual debounce, live `240 → 184 行` delta, `0ms` commit, `0ms` Esc revert). |
| **D7** | **Charts, Column Profile, SQL & Table Diff** | **Charts**: `26px` interactive field pills `[ province ⌄ ]`, smooth continuous Cobalt lightness ramp (zero mean-cliff drop), neutral `border_strong` dashed mean rule.<br>**Column Profile**: Unified single-X-axis Histogram + Tufte Boxplot, suppress redundant 100% green bar when `null_count == 0`, consistent quantile decimals, Top-3 extremes for 100%-unique columns.<br>**SQL**: Single-layer `40px` merged Studio Header (tabs + tools + Obsidian `▷ 运行`), OKLCH syntax palette, `5px` flame bars, `2.5px` cardinality bars, sanitized `<db>.main.` table names.<br>**Table Diff**: **Delete `4px` `CompositionBar`**, `48px` elevated metric filter cards, auto-switch to **`34px` compact headers**, pure soft tonal washes (zero left orange stripes). |
| **D8** | **Command Palette, Import Wizard & Overlays** | `12px` floating sheets with 5-pass neutral grounding shadow + dark top micro-chamfer. Raycast-style neutral-pill Command Palette with pill scope tabs & `⏎` return cue. Import Wizard collapsed from 7 boxes to 3 serene planes (`44px` merged file+format strip + `🛡 3 列保护 ▾` pill + wider untruncated preview + monochrome-bordered radio tiles). Sonner-style icon Toasts (zero `3px` left rail). |
| **D9** | **DuckDB × Qt 6 C++26 Reactive Engine** | 6 mandatory pillars (`arch-duckqt`): **(1)** `cancel_prefix()` fixing P0 Cancel button no-op + 4-lane persistent `QueryExecutor` (`Interactive 2T`, `Profile 2T`, `Sql 1T`, `CatalogIo 1T`) + RAII `ConnectionCancelGuard` on EVERY op; **(2)** ZERO raw `std::thread::join()` or sync DuckDB calls in `src/ui/`; **(3)** Vectorized `UnifiedVectorFormat` + `std::to_chars` `DataChunk` extractor; **(4)** Zero-flicker Stale-While-Revalidate `VirtualTableModel` (skip `COUNT(*)` when `<256` rows, 4-slot prefetch, `>120ms` top `1.5px` shimmer via `AurryWorkspaceCard::setLoadingShimmer`); **(5)** Single-owner 2-stage viewport-first progressive profiling + global `max_abs` + epoch LRU cache; **(6)** `LivePreviewController`, 60fps+exact `SelectionHudPill`, hybrid `⌘F`, 120Hz viewport cross-brushing, single-query `duckdb_columns()` `WorkspaceCatalogCache`, async Table Diff & sanitized EXPLAIN. |
| **D10** | **Acceptance Red Lines & Anti-Inflation Gate** | Final approval requires side-by-side **v4 vs v5 `1440×900` Light & Dark visual comparison** across all 11+ screenshots + automated static grep gates (0 colored edge stripes, 0 raw `std::thread` in `src/ui/`, 0 compiler/QSS warnings) + 100% CTest pass (including new reactive tests) + `verify_constraints.sh` 100% PASS. Any regression is an instant veto. |

---

## Master Palette Specification — Direction 2A (*Alabaster-Zinc & Obsidian Ink + Cobalt-Iris*)

All tokens are OKLCH-verified **100% sRGB in-gamut** and **100% WCAG 2.1 AA/AAA (`≥ 4.53:1` Light, `≥ 4.76:1` Dark)** across both `bg_surface` and `bg_chrome` / tinted semantic surfaces.

| `ThemePalette` Token | Light Hex (*Alabaster-Zinc*) | Dark Hex (*Obsidian Ink*) | Usage / Material Role |
|---|---|---|---|
| `bg_chrome` / `bg_canvas` | `#F4F5F7` | `#0D0E10` | Unified seamless shell surround (TopBar, Catalog, StatusBar) |
| `bg_recessed` | `#ECEEF2` | `#0F1013` | Milled segmented tracks, keycaps, bar tracks, formula wells |
| `bg_surface` | `#FFFFFF` | `#151619` | Elevated `10px` Folio deck (Grid, Welcome, SQL, Diff, Drawer) |
| `bg_subtle` | `#F8F9FB` | `#1A1C20` | Grid headers, sheet footers, nested cards, subtle strips |
| `bg_elevated` | `#FFFFFF` | `#212328` | Active segmented thumb, elevated pill tabs, active sidebar pill |
| `bg_popover` | `#FFFFFF` | `#1A1C21` | `12px` Command Palette, Import Sheet, Menus, Popovers, Toasts |
| `bg_hover` | `#EFEFF3` | `#22252B` | Clean neutral interactive hover wash |
| `bg_pressed` | `#E3E5EB` | `#2A2E36` | Tactile mechanical detent press wash |
| `bg_selection` | `#EAEFF8` | `#1E2534` | Calm optical grid/editor selection wash |
| `border_hairline` | `#E5E7EB` | `#262930` | Single-owner `1px` seams, Folio rim, pill contour |
| `border_control` | `#D5D8DF` | `#31353E` | Resting inputs, combos, secondary buttons |
| `border_strong` | `#C5C9D3` | `#3D424D` | Popover outer rim, hover contour, frozen spine, splitter hover |
| `grid_line` | `#F0F2F5` | `#1D1F25` | Whisper horizontal-only grid row rules |
| `specular_top` | `rgba(255,255,255,0.75)` | `rgba(255,255,255,0.07)` | Matte machined top chamfer catch |
| `shadow_color` | `#0F1216` | `#000000` | True cool-neutral grounding shadow |
| `text_primary` | `#111318` | `#F0F2F5` | Primary headings, active labels, core metrics (`18.58:1` L / `16.13:1` D) |
| `text_secondary` | `#4B505A` | `#A6ACB8` | IDs/dates, toolbar labels, icons (`8.09:1` L / `7.94:1` D) |
| `text_muted` | `#6A6D73` | `#7D8390` | Captions, metadata, placeholders (`5.19:1` surf / `4.76:1` chrome) |
| `text_faint` | `#9BA0A8` | `#525763` | Disabled states, row indices, empty `—` |
| `primary_bg` | `#13161B` | `#EBEDEF` | **Achromatic Obsidian (Light) / Ceramic Chalk (Dark) Primary CTA** |
| `primary_top` / `primary_bottom` | `#1A1E25` / `#0F1217` | `#F4F5F7` / `#E3E5E9` | Ultra-subtle 2% physical overhead matte falloff |
| `primary_hover` / `primary_border` | `#232730` / `#0B0D12` | `#FFFFFF` / `#F7F8FA` | Tactile CTA hover & razor outer edge |
| `primary_fg` | `#FFFFFF` | `#0E1014` | Primary CTA ink (`18.13:1` L / `16.22:1` D) |
| `control_top` / `control_bottom` | `#FFFFFF` / `#FAFBFD` | `#202227` / `#1B1D22` | Subtle matte secondary hardware key |
| `accent` / `accent_hover` | `#2E60DA` / `#1F4EC4` | `#729EFD` / `#8FB3FB` | **≤4% Cobalt-Iris focal ink** (`5.52:1` L / `6.91:1` D) |
| `accent_subtle` / `border_accent` | `#EEF3FD` / `rgba(46,96,218,0.28)` | `#1B2438` / `rgba(114,158,253,0.34)` | Focus halo & restrained tonal focus wash |
| `semantic_added` / `_bg` | `#12805C` / `#EDF8F3` | `#4FC894` / `#13261E` | Modern Jade (`4.53:1` on bg L / `7.57:1` D) |
| `semantic_changed` / `_bg` | `#A85E08` / `#FDF6EC` | `#EEAC53` / `#2B2012` | Crisp Precision Amber (`4.58:1` on bg L / `8.09:1` D) |
| `semantic_removed` / `_bg` | `#C43342` / `#FDF0F2` | `#F4767E` / `#301A1D` | Modern Coral-Crimson (`4.85:1` on bg L / `5.99:1` D) |
| `sparkline_bar` / `_hover` | `#848A96` / `#2E60DA` | `#636976` / `#729EFD` | Cool-zinc header histograms & hover focus |
| `null_bar` | `#C97C24` | `#E7A64C` | Crisp amber null indicator (inline text / completeness split only) |
| `data_bar_neutral` *(v5)* | `#D5D9E2` | `#323742` | Neutral `2.5px` bottom baseline numeric micro-bar (zero colored clutter) |
| `sql_function` *(v5)* | `#6755A5` | `#B2A4F1` | SQL function syntax highlight (`6.14:1` L / `7.95:1` D) |
| `chart_series[0..5]` | `#2E60DA`, `#228676`, `#CC7219`, `#C43D4D`, `#8459BB`, `#767B82` | `#729EFD`, `#4BC7AF`, `#EEAC53`, `#F4767E`, `#BB99EE`, `#84888E` | 6-series colorblind-safe equal-weight OKLCH palette |
| `chart_ramp[0..4]` | `#2E60DA`, `#5F86D0`, `#8CA6D0`, `#B6BBC2`, `#D5D9E2` | `#729EFD`, `#5E7DBD`, `#4B628B`, `#494C51`, `#36383C` | Cobalt-Iris → Cool-Zinc rank ramp |

---

## Complete 17-Point Zero-Colored-Stripe Craft Law

| # | v4 Offender | v5 Approved Zero-Stripe Replacement | Owner Lane |
|---|---|---|---|
| 1 | `AurryTabBar::Underline` & `QTabBar` `2px` blue underline | Elevated Tonal Pill (`24px`, `R=6px`, `bg_elevated` + `1px border_hairline` + `text_primary SemiBold`) | Lane V1 (`vis-chroma`) |
| 2 | `ToastBannerWidget` `3px` colored left rail | Sonner-style `10px` floating capsule + soft semantic circular vector icon badge | Lane V1 (`vis-chroma`) |
| 3 | `AurryHairlineSplitter` hover/drag blue line | Crisp `1.5px` neutral `border_strong` guide line | Lane V1 (`vis-chroma`) |
| 4 | `AurryRadioCard` heavy `1.5px` bright blue box | Monochrome `1.5px text_primary` sharp rim + `bg_subtle` lift + clean radio dot | Lane V1 (`vis-chroma`) |
| 5 | `CatalogItemDelegate` `2.2px` blue left bar | Lifted neutral/elevated pill (`bg_elevated` + `1px border_hairline`) + `text_primary SemiBold` + Cobalt glyph | Lane V4 (`vis-spatial`) |
| 6 | `ProfileHeaderView` `2px` blue top sort bar | Whisper tonal header tint + `16×16` rounded sort arrow pill (`↑`/`↓`) + SemiBold title | Lane V3 (`vis-editorial`) |
| 7 | `ProfileHeaderView` `2px` brown bottom null bar | Deleted completely — crisp inline `空 X%` amber caption only | Lane V3 (`vis-editorial`) |
| 8 | `GridCellDelegate` col-0 `2.5px` row & `2px` cross-brush bars | Deleted — subtle 3–6% tonal row wash + clean `_diff_status` soft pill | Lane V3 (`vis-editorial`) |
| 9 | `GridCellDelegate` `2px` orange changed-cell left bar | Deleted — soft `semantic_changed_bg` full-cell wash + `old → new +delta` typography | Lane V3 (`vis-editorial`) |
| 10 | `TopValueBarRow` hover `2px` left bar & 100% green bar | Clean hover wash + suppress redundant 100% green bar when `null_count == 0` | Lane V3 (`vis-editorial`) |
| 11 | `ExploratoryChartWidget` 2004 blue underlined HTML links | Tactile `26px` interactive field pills `[ province ⌄ ]` + neutral dashed mean line | Lane V3 (`vis-editorial`) |
| 12 | `TableDiffView::LedgerKpiStrip` `2.5px` colored bottom bar | `48px` `bg_subtle` tray with elevated `bg_surface` (`1px border_control`) active filter card | Lane V5 (`vis-nordic`) |
| 13 | `TableDiffView::CompositionBar` `4px` full-width rainbow bar | Deleted completely (KPI filter cards already display exact counts & `%`) | Lane V5 (`vis-nordic`) |
| 14 | `FilterGroupWidget` `2px` colored vertical logic rail | Clean nested `bg_subtle` `8px` card (`1px border_hairline`) + `AND`/`OR`/`NOT` tonal pill | Lane V4 (`vis-spatial`) |
| 15 | `#filterSummaryStrip` / `#winClausePreview` `border-left: 2px` | Uniform `1px border_hairline` `bg_recessed` rounded-8 formula well | Lane V4 (`vis-spatial`) |
| 16 | `JoinPreflightGauge` `2.5px` left colored rail & `ImportWizard` `border-left: 2px` | Uniform `1px`-bordered tonal readout card / `🛡 N 列保护 ▾` soft emerald pill | Lane V4 (`vis-spatial`) |
| 17 | `CommandPalette` `2px` blue left rail & `DrillBar` `border-left: 2px` | Neutral elevated capsule (`bg_hover`/`bg_elevated`) + `⏎` hint; calm `bg_subtle` inline status strip + soft badge | Lane V4 (`vis-spatial`) |
| 18 | `SqlWorkbench` error-line `2px` red left gutter bar (`sql_workbench.cpp:1138`) & error banner left stripe | Crisp `1.2px` Coral-Crimson `QTextCharFormat::WaveUnderline` + red line number in gutter + clean `1px` top-bordered bottom diagnostic strip (`Did you mean` hover pill — zero left red stripe!) | Lane V5 (`vis-nordic`) |

---

## Addendum — 7-Master Collective Resolutions (D11–D15, Ratified in `#209`–`#216`)

| Item | Topic | 7-Master Ratified Resolution | Visual & Zero-Noise Guardrails |
|---|---|---|---|
| **D11** | **Minimalist Exposure of DuckDB 2.0.1 Superpowers** | • **`ASOF LEFT / INNER JOIN` (7–0)**: Exposed inside existing `JoinSetOp` join-type combo (0 new step kinds, 0 new buttons; displays single inequality-key row only when ASOF is selected; `JoinAnalyzer` reports `fanout_ratio = 1.0`).<br>• **`ROLLUP / CUBE` Subtotals (6–1)**: In-place upgrade of existing `AggregatePivot` `rollup` checkbox into a single compact 3-item combo (`无小计 / 层级小计 ROLLUP / 全维小计 CUBE`, 0 added form rows; `GROUPING SETS` stays in compiler & SQL Workbench).<br>• **Cross-Connection Columnar Prefix Memoization (7–0)**: `ATTACH ':memory:' AS __aurry_memo;` shared across all 6 persistent connections (6-table LRU, `<= 25%` memory guardrail, O(1) `mutation_epoch()` invalidation, 100% isolated from `current_database()` & `save_as()`, completely invisible with 0 UI buttons). | Zero extra toolbar buttons, zero added modal height; unlocks 30× faster `<3ms` LivePreview and DuckDB's flagship temporal/numeric join. |
| **D12** | **Noise-Free Real Progress (`GetQueryProgress()`) & Engine Memory (`duckdb_memory()`)** | • **Progress (`0–100%`, 7–0)**: `<120ms` strictly invisible (0ms-feel); `>=120ms` drives `AurryWorkspaceCard::setLoadingProgress(qreal)` `1.5px` deterministic top-seam sweep + tabular bottom-bar caption `42% · 停止 (Esc)` (60ms poll active only while running, 0 idle timers).<br>• **Memory Telemetry (7–0)**: `duckdb_memory()` lives exclusively inside the bottom-bar status-dot hover Tooltip (`DuckDB 2.0.1 · 内存 XX MB · 6 持久连接 · 100% 离线`). Bottom bar stays 100% serene, appending quiet `· 溢写 XX MB` ONLY when real out-of-core `spill_bytes > 0` occurs. | Top-seam progress sweep uses subtle **65%-alpha feathered Cobalt-Iris** (`1.5px` clipped to 4px dirty band, zero 3px solid bar, zero coarse progress bar). |
| **D13** | **Parser-Native `sql_auto_complete` & Structured `ErrorData` Diagnostics** | • **Completion Popup (7–0)**: Async `sql_auto_complete($1::VARCHAR)` + dynamic `duckdb_keywords()` / `duckdb_functions()` + `WorkspaceCatalogCache` (`40ms` debounce / `Ctrl+Space`).<br>• **Error Location & Did-You-Mean (7–0)**: Structured DuckDB `ErrorData` line/column (`LINE N:` + `^^^^`) + `candidates` one-click replacement inside a quiet single-line bottom strip (collapsed `0px` when clean). | Completion popup: `10px` `bg_popover`, `28px` rows, neutral elevated selection pill (**zero left blue bar**), right-aligned monochrome `text_muted` type tags (`表 / 列 / 函数 / 关键字`, zero colorful icon boxes). Error: `semantic_removed` (`#C43342`/`#F4767E`) `WaveUnderline` + **delete `2px` left red gutter bar** + `1px border_hairline` top-bordered strip (zero left red stripe!). |
| **D14** | **Honest Typography for `>=500K` Approximate Sketches & Reservoir Scatter Sampling** | • **Adaptive Profiling (7–0)**: `<500K` rows stay 100% exact (array `QUANTILE_CONT`); `>=500K` rows auto-switch to DuckDB `APPROX_COUNT_DISTINCT` + `APPROX_QUANTILE` + single-pass `HISTOGRAM` with `is_approximate = true`.<br>• **Scatter Sampling (7–0)**: Unbiased `USING SAMPLE reservoir(2000 ROWS) REPEATABLE (42)` for large scatter plots. | Marked purely with quiet same-ink/`text_muted` `≈` prefix (`≈ 4.1k` / `≈ 4.2 万`) and subtle chart meta text `· 抽样 2,000 点`. **Strictly forbid amber warning tint or alert badges** — approximation is statistical honesty, not an error. |
| **D15** | **Unified C++26/Qt 6.8.3 Foundation & Deterministic Launch Theme** | • **Mandatory Foundation (7–0)**: Every Wave 3B lane adopts `@cppqt-master`'s 5 pillars: `UiChannelScope` (0 raw `std::thread`, 0 worker-thread `QPointer` data races, 0 UAF), `hidpi_paint.hpp` (`snapToDevicePixel`/`snapHairlineCoord`/`snapStrokeRect`), `QPixmapCache` vector icon/BrandMark caching, `motionDuration(ms)` (`0ms` under `offscreen` for deterministic captures), and `VirtualTableModel` zero-alloc `FormattedPageSlot[r, c]` + SWR double buffering.<br>• **Default First-Launch Theme (7–0)**: Locked to **Light `Alabaster-Zinc`** on first launch (decoupled from host OS dark/light variance for 100% deterministic judge impressions & visual regression captures; instant `⌘⇧D` toggle to Dark `Obsidian Ink`). | 100% preservation of Direction 2A OKLCH exact hex tokens, dark-mode inverted ceramic BrandMark, Elevated Tonal Pill tabs, and Sonner icon toasts. |

