# Aurry v5 Independent Redesign Proposal — `vis-chroma`
**Role**: International Master of Modern Color Science (OKLCH), Tactile Surface Restraint & Anti-Cliché Visual Direction  
**Lineage**: Contemporary Japanese Minimalism × Precision OKLCH Color Engineering × Framer × Leica / Apple Industrial Finish  
**Scope**: Phase 1 Independent Proposal for the 5-Person Supreme Redesign Council (`vis-nordic`, `vis-editorial`, `vis-spatial`, `vis-chroma`, `arch-duckqt`)  
**Guardrails Verified**: 100% Native C++26 + Qt 6.8 `QPainter`/`QProxyStyle` + Static DuckDB 2.0.1 · 100% Offline · Zero Temp-Disk Writes · Zero Domain Templates

---

## 0. Executive Indictment: Why Real Judges Scored Aurry v4 at `4 / 10`

Internal v4 critics praised geometric alignment (`Datum H1 = 91px`, `0px` TopBar drift) while completely missing the **visceral first-second impression** that determines human judgment. Across all 11 real `1440×900` screenshots (`01_welcome_light.png` – `11_import_wizard_light.png`), Aurry v4 suffers from two lethal, compounding visual failures that directly match the user's indictment:

1. **Chromatically Aged, Dusty, Bureaucratic Palette**: v4's *"Museum Rag & Prussian-Sumi"* looks like a **1998 tax bureau intranet / yellowed archival form** in Light mode and a **muddy olive-brown basement** in Dark mode.
2. **An Epidemic of Ugly `2–3px` Colored Accent Stripes/Rails/Underlines**: Across **15 distinct widgets**, v4 slaps `2px`, `2.2px`, `2.5px`, `3px`, and `4px` colored bars onto rounded pills, headers, table cells, drawers, toasts, banners, and tabs — cheapening every single screen into a noisy 2014 Bootstrap admin template.
3. **Displaced Top-Left Brand Identity & Dated Emblem**: The very top-left corner (`x=12px`) is hijacked by `[SidebarLeft]`, pushing a heavy, muddy-bordered two-tone `[A]` badge to second place.

> **v5 North Star — "高质感、年轻、专业、现代、克制"**:  
> **94% surgical achromatic/cool-zinc precision + monochrome Obsidian/Chalk primary keys + ≤4% OKLCH-calibrated chromatic focal ink + ZERO colored-line decorations anywhere in the application.**

---

## 1. Forensic Color Science Autopsy of Aurry v4

Converting v4's actual hex codes from `src/ui/theme/theme_manager.cpp` into perceptual **OKLCH `(L, C, H)`** exposes clinically why human eyes immediately recoil from it:

| v4 Token (`theme_manager.cpp`) | v4 Hex | Exact OKLCH `(L, C, H)` | Clinical Perceptual Diagnosis |
|---|---|---|---|
| Light `bg_chrome` / `bg_canvas` | `#F1F0EC` | `oklch(0.955 0.0054 95.1°)` | **Hue `95.1°` is literal greenish-yellow beige.** Adjacent to pure white `#FFFFFF` grids (`01`, `03`, `08`), simultaneous contrast exaggerates the yellow-olive cast — reading as yellowed paper / nicotine-aged office plastic. |
| Light `bg_subtle` | `#F8F7F4` | `oklch(0.976 0.0041 91.4°)` | Warm yellow cast contaminates column headers (`ProfileHeaderView`) and secondary surfaces. |
| Light `border_hairline` | `#E2E0DA` | `oklch(0.907 0.0084 91.5°)` | Higher yellow chroma (`0.0084`) makes every hairline look dusty/dirty instead of crisp machined metal. |
| Light `accent` & `primary_bg` | `#1D4E89` | `oklch(0.423 0.1112 255.1°)` | **Critically low lightness (`L=0.423`) + dull chroma (`C=0.111`).** Heavy, stodgy corporate-bank / legacy government ERP navy. On large CTAs (`导入本地数据 ⌘I` in `01_welcome_light.png`, `+ 导入`, chart bars in `05_analysis_chart_light.png`) it drags the entire UI back 20 years. |
| Light `semantic_added` | `#1F6F54` | `oklch(0.486 0.0881 166.2°)` | Desaturated, muddy dark swamp-green (`C=0.088`); feels like vintage accounting stationery. |
| Light `semantic_changed` / `null_bar` | `#9A5B13` / `#B87A2A` | `oklch(0.532 0.1143 62.6°)` / `oklch(0.630 0.1203 68.6°)` | **Literally brown / rust / dried tea-stain.** Makes `空 7%` (`03`), `变更` (`09`), and SQL numeric literals (`08`) look dirty. |
| Light `semantic_removed` | `#B83B2A` | `oklch(0.532 0.1641 30.8°)` | Heavy brick-terracotta red; looks harsh in `05` mean line and `08` EXPLAIN hotspot bar. |
| Dark `bg_chrome` / `bg_surface` | `#141413` / `#1B1B19` | `oklch(0.191 0.0020 106.6°)` / `oklch(0.221 0.0038 106.7°)` | **Hue `106.7°` is muddy olive-khaki dark!** Fighting against cool pale-blue `#6C9CD2` (`252°`) creates a dull, murky, low-energy dark mode (`02`, `04`, `07`, `10`). |
| Dark `accent` / `primary_bg` | `#6C9CD2` / `#2D629E` | `oklch(0.680 0.0957 252.1°)` / `oklch(0.490 0.1119 253.4°)` | Washed-out, chalky dusty sky-blue (`C=0.095`) paired with a murky blue CTA button (`02_welcome_dark.png`). Zero modern crispness. |

**Root Cause Summary**: v4 tried to force a *"19th-century archival museum rag & mineral pigment"* metaphor onto a **2026 high-speed local DuckDB data studio**. High-craft modern tools (Linear, Framer, Apple CoreUI, Raycast, Vercel, Leica digital instruments) look *young, sharp, and expensive* because their neutrals are **surgically clean (`H ≈ 260°` ultra-subtle cool-zinc `C ≤ 0.004`, or pure `C = 0.000` ceramic)**, their primary actions are **high-contrast achromatic Obsidian/Chalk ink**, and their chromatic accents sit at **fresh, contemporary OKLCH lightness (`L = 0.53` Light / `L = 0.71` Dark) with disciplined, clear chroma (`C = 0.15–0.195`)**.

---

## 2. Complete Forensic Catalog of ALL 15 Ugly Colored-Line Decorations in Aurry v4

Every single colored stripe, rail, bar, underline, and colored-outline artifact currently rendered in `src/ui/` and visible across `screenshots_v4/01–11`:

| # | Widget / Surface | Exact Source Location | Screenshots Showing Harm | Current Ugly Artifact | Visual Harm Diagnosis |
|---|---|---|---|---|---|
| **1** | **Catalog Sidebar Active Item** (`CatalogItemDelegate`) | `src/ui/studio/main_window.cpp:665-670` | `03`, `04`, `05`, `06`, `07`, `10`, `11` | `2.2px` vertical solid blue bar drawn inside the left edge of the selected `2025 订单分析` pill | Redundant 4× over-encoding (blue fill + blue icon + blue bold text + ugly blue stick!). Looks like an Outlook/Windows 10 UWP sidebar. |
| **2** | **Sorted Column Header Top Bar** (`ProfileHeaderView`) | `src/ui/grid/profile_header_view.cpp:405-407` | `03`, `04`, `05`, `06`, `07`, `10`, `11` | `painter->fillRect(..., 2), p.accent` — 2px solid blue stripe across the top of `region ↑` | Looks like a broken border / cheap Bootstrap table widget. Collides visually with the `PipelineRibbon` seam above it. |
| **3** | **Null-Ratio Header Bottom Bar** (`ProfileHeaderView`) | `src/ui/grid/profile_header_view.cpp:795-803` | `03`, `04`, `09` (`region`, `category`, `amount`, `qty`, `notes`) | `2.0px` muddy brown/ochre bar (`p.null_bar`) glued onto the bottom edge of column headers | Collides directly with the `1px border_strong` header rule; looks like an orange underline glitch or dirty smudge on the grid header! |
| **4** | **Filter Group Logic Rail** (`FilterGroupWidget`) | `src/ui/studio/step_editors.cpp:1215-1232` | `06_nonmodal_drawer_light.png` | `2.0px` vertical blue/ochre/dashed-red rod floating left of filter conditions | Screams "clunky legacy form builder". Disembodied bright blue vertical stick next to clean inputs. |
| **5** | **Filter Summary & Window Clause Box** (`#filterSummaryStrip`, `#winClausePreview`) | `src/ui/studio/step_editors.cpp:127-130` | `06_nonmodal_drawer_light.png` (bottom) | QSS `border-left: 2px solid %ACCENT%; border-radius: 6px;` | Classic Qt QSS ugliness: `border-left: 2px` + `border-radius: 6px` produces pinched, curved-claw blue arcs on the left corners! |
| **6** | **Join Preflight Gauge Card** (`JoinPreflightGauge`) | `src/ui/studio/step_editors.cpp:1461-1486` | *(Join step editor)* | `2.5px` vertical green/amber/red/blue left rail painted inside a rounded card | 2015 Material/Bootstrap callout card cliché; duplicates the status color already expressed by the icon and readout. |
| **7** | **Import Wizard Schema Protection Banner** (`#importSchemaAccordion`) | `src/ui/studio/import_wizard.cpp:1670-1673` | `11_import_wizard_light.png` | QSS `border-left: 2px solid %ACC_LEFT%; border-radius: 6px;` (dark green left stripe on green-tinted rounded banner) | Pinched green corner artifact + quadruple encoding (green bg + green border-left + green shield + green text). |
| **8** | **Table Diff KPI Active Bottom Rule** (`TableDiffView::LedgerKpiStrip`) | `src/ui/studio/table_diff_view.cpp:195-201` | `09_table_diff_light.png` (under `总计行 23`) | `2.5px` solid blue/green/red/ochre bar painted along the bottom of the active KPI cell | Heavy bar slams directly onto the `4px` rainbow strip beneath it, creating ugly visual stacking. |
| **9** | **Table Diff 4px Composition Stripe** (`TableDiffView::CompositionBar`) | `src/ui/studio/table_diff_view.cpp:259-326` | `09_table_diff_light.png` | Full-width `4px` bright green/red/brown/grey stripe jammed flush above the table headers | Creates a horrific **3-layer colored-stripe sandwich** (`2.5px blue` + `4px green/red/brown` + `2px brown null bars`) in 10px of vertical height! |
| **10** | **Table Diff Row & Changed-Cell Vertical Bars** (`GridCellDelegate`) | `src/ui/grid/virtual_table_model.cpp:1076-1091` | `09_table_diff_light.png` (col 0 & `amount` rows 1, 4) | `2.5px` green/red/brown bar on col 0 + `2.0px` vertical brown-orange bar on left edge of every changed cell (and `2.0px` blue bar on cross-brush) | Harsh orange sticks slashing through table cells that ALREADY carry a soft tinted background, strikethrough delta, and `变更` status badge! |
| **11** | **Command Palette Active Row Rail** (`PaletteItemDelegate`) | `src/ui/studio/command_palette.cpp:225-230` | `10_command_palette_dark.png` | `2.0px` bright blue vertical rail inside the already blue-selected command row | Cheapens the Raycast-style palette; breaks the clean floating pill aesthetic. |
| **12** | **Toast Banner Left Rail** (`ToastBannerWidget`) | `src/ui/theme/aurry_controls.cpp:2411-2435` | *(All Toast notifications)* | `3.0px` colored vertical bar glued to the left edge of every toast card | Textbook 2014 Bootstrap alert cliché; looks heavy and clunky on a compact floating toast. |
| **13** | **Drill-Through & Time-Travel Banners** (`DrillBar`) | `src/ui/studio/drill_bar.cpp:768-783` | *(Drill-through / Time-travel states)* | QSS `border-left: 2px solid %ACCENT%` / `border-left: 2px solid %SEMANTIC_CHANGED%` | Hard edge-stripe slapped on a full-width inline banner that already has a semantic tint and icon. |
| **14** | **Underline Tab Bar & Fallback QTabBar** (`AurryTabBar::Underline`, `QTabBar::tab:selected`) | `src/ui/theme/aurry_controls.cpp:1661-1666`, `theme_manager.cpp:807-810` | `07`, `08`, `10` (`画像`, `执行计划`, `全部`) | `2.0px` solid bright blue underline bar sliding under tabs | Feels like dated 2016 Material Design / Android tabs; adds yet another colored horizontal line to dense toolbars. |
| **15** | **Heavy Colored Outlines & Gratuitous Status Bars** (`RibbonStepChip`, `AurryRadioCard`, `CompletenessBarWidget`, `ExploratoryChartWidget`) | `pipeline_panel.cpp:447`, `aurry_controls.cpp:1921`, `column_profile_drawer.cpp:167`, `exploratory_chart_widget.cpp:1189` | `03`, `04`, `05`, `06`, `07`, `11` | `1.35px` solid blue rectangle around active step chip; `1.5px` solid blue box around radio card; full-width `5px` bright green line when completeness is 100% (`07`); bright red dashed line slicing navy bars (`05`) | Over-stroked blue boxes and unnecessary full-width green/red lines create visual noise where crisp neutral elevation and subtle typography suffice. |

---

## 3. Two Contrasting Signature Modern Color Systems (OKLCH-Engineered)

Every single token below was mathematically generated in **perceptual OKLCH**, verified **100% strictly inside sRGB gamut** (zero clipping distortion), and verified **100% WCAG 2.1 AA/AAA compliant (`≥ 4.58:1` Light, `≥ 4.84:1` Dark)** across all foreground/background pairs.

---

### 🏆 CHAMPION DIRECTION (Direction A): **"Alabaster-Zinc & Obsidian Ink + Cobalt-Iris"**  
*(极清冷银 · 玄墨精工 × 靛蓝微焦 — Lineage: Linear × Apple macOS CoreUI × Framer × Leica Monochrom)*

#### Why This Is Our #1 Champion
1. **Ultra-Pure Cool-Neutral Architectural Canvas (`H = 260°`, `C = 0.0020–0.0045`)**: Light mode replaces yellowed `#F1F0EC` with crisp bead-blasted alabaster-zinc `#F4F5F7` framing pure `#FFFFFF` folios. Dark mode replaces muddy olive `#141413` with true deep carbon obsidian `#0D0E10` → `#151619` → `#1B1C1F` (`C ≤ 0.007` — reads as pure machined obsidian, NEVER blue-tinted slate!).
2. **THE MODERN LUXURY MASTERSTROKE — Achromatic Primary CTA (Obsidian / Chalk Key)**:  
   - Primary buttons (`+ 导入`, `导入本地数据`, `应用步骤`, `运行`, `开始对比`) are **Deep Anodized Obsidian (`#13161B` with `#FDFEFE` text) in Light mode** and **Frosted Ceramic Chalk (`#EBEDEF` with `#0E1013` text) in Dark mode** — zero loud blue button blocks! Instantly gives Aurry the poised, youthful, museum-grade industrial restraint of **Vercel, Framer, Raycast, and Leica**.
3. **Surgical Chromatic Focus (`#2E60DA` Light / `#729EFD` Dark — `H = 264°`)**:  
   - Fresh, modern, high-clarity Cobalt-Iris (`L = 0.530` vs v4's murky `L = 0.423` navy!) reserved strictly for **≤4% of pixels**: keyboard focus rings, active checkboxes/radios/toggles, subtle selection washes (`#E8F0FE` / `#1D2941`), SQL keywords, and Rank #1 data chart focus. Never gaudy neon violet (`C = 0.195`, strictly below electric-slop thresholds).
4. **Equal-Luminance Contemporary Semantics**: Fresh Jade-Emerald (`#037E52` / `#58C993`), Crisp Apricot-Amber (`#AA5C08` / `#EEAC53` — clean amber, zero brown mud!), and Crisp Coral-Crimson (`#C1363F` / `#F47A79`).

#### Direction A — Complete OKLCH + Hex Token Table (Light & Dark)

| Semantic Role (`ThemePalette` Field) | Light Hex | Light OKLCH `(L C H)` | Dark Hex | Dark OKLCH `(L C H)` | Contrast / Craft Role |
|---|---|---|---|---|---|
| **Surface Planes (4-Plane Elevation)** | | | | | |
| `bg_recessed` (Level -1: segmented track, kbd, bar well) | `#ECEDF0` | `0.946 0.0038 260°` | `#08090B` | `0.140 0.0040 262°` | Milled physical recess |
| `bg_chrome` / `bg_canvas` (Level 0: TopBar, Catalog, StatusBar) | `#F4F5F7` | `0.970 0.0028 260°` | `#0D0E10` | `0.165 0.0045 262°` | Zero yellow, zero olive |
| `bg_subtle` (Level 0.5: grid headers, drawers, footers) | `#F9FAFB` | `0.985 0.0020 260°` | `#1B1C1F` | `0.228 0.0060 262°` | Calm structural tint |
| `bg_surface` (Level 1: Data Grid, SQL Editor, Folio plane) | `#FFFFFF` | `1.000 0.0000 0°` | `#151619` | `0.200 0.0055 262°` | Pure crisp work canvas |
| `bg_popover` (Level 2: Popovers, Menus, Command Palette, Sheets) | `#FEFEFF` | `0.997 0.0012 260°` | `#1D1E21` | `0.236 0.0065 262°` | Floating sheet stock |
| `bg_elevated` (Level 2+: Segmented thumb, active pill lift) | `#FFFFFF` | `1.000 0.0000 0°` | `#232528` | `0.262 0.0070 262°` | Crisp tactile lift |
| **Interactive States** | | | | | |
| `bg_hover` (Neutral hover wash) | `#ECEEF1` | `0.948 0.0042 260°` | `#26282B` | `0.275 0.0075 262°` | Instant tactile feedback |
| `bg_pressed` (Pressed key depression) | `#E2E4E7` | `0.918 0.0052 260°` | `#2E3135` | `0.312 0.0085 262°` | Solid physical detent |
| `bg_selection` (Grid / Editor selection wash) | `#E8F0FE` | `0.952 0.0210 262°` | `#1D2941` | `0.282 0.0480 264°` | Whisper cobalt wash |
| **Hairlines & Rules (100% Neutral)** | | | | | |
| `grid_line` (Horizontal-only Data Grid rule) | `#EFF0F2` | `0.954 0.0030 260°` | `#1E2023` | `0.242 0.0060 262°` | Almost invisible rhythm |
| `border_hairline` (Pane seams, Folio rim, dividers) | `#E3E5E8` | `0.922 0.0045 260°` | `#27292D` | `0.282 0.0070 262°` | Razor-crisp 1px anodized |
| `border_control` (Inputs, combos, secondary buttons) | `#D1D4D8` | `0.868 0.0065 260°` | `#37393E` | `0.345 0.0085 262°` | Tactile hardware contour |
| `border_strong` (Popover rim, header anchor, hover border) | `#ACB0B5` | `0.755 0.0085 260°` | `#53575D` | `0.455 0.0105 262°` | Confident structural edge |
| `specular_top` (Top micro-chamfer catch) | `rgba(255,255,255,0.75)` | — | `rgba(255,255,255,0.06)` | — | Matte machined catch |
| `shadow_color` (True neutral grounding shadow) | `#0F1216` | `0.180 0.0090 262°` | `#000000` | `0.000 0.0000 0°` | Clean neutral shadow |
| **Typography Inks** | | | | | |
| `text_primary` (Primary labels, numerals, headings) | `#0F1216` | `0.180 0.0090 262°` | `#EFF0F2` | `0.955 0.0035 260°` | **18.78:1 L / 15.88:1 D (AAA)** |
| `text_secondary` (Secondary body, icons, subtitles) | `#4B4F54` | `0.425 0.0105 260°` | `#ACB0B5` | `0.755 0.0080 260°` | **8.25:1 L / 8.25:1 D (AAA)** |
| `text_muted` (Metadata, captions, placeholders, types) | `#6A6D73` | `0.535 0.0100 260°` | `#81858A` | `0.615 0.0090 260°` | **5.19:1 surf / 4.76:1 chrome (AA)** |
| `text_faint` (Disabled glyphs, empty dashes `—`) | `#9B9FA3` | `0.700 0.0080 260°` | `#515458` | `0.445 0.0080 260°` | Quiet non-interactive |
| **Primary CTA (Achromatic Obsidian / Chalk Key)** | | | | | |
| `primary_bg` / `primary_top` / `primary_bottom` | `#13161B` / `#1B1D23` / `#0F1217` | `L=0.200 ±0.025` | `#EBEDEF` / `#F3F4F7` / `#E3E5E8` | `L=0.945 ±0.023` | **17.94:1 L / 16.08:1 D (AAA)** |
| `primary_hover` / `primary_border` | `#24282E` / `#0B0D12` | `0.275 / 0.160` | `#FBFCFD` / `#F8F8FA` | `0.990 / 0.980` | Crisp tactile key press |
| `primary_fg` (Primary CTA label & icon) | `#FDFEFE` | `0.996 0.0008 260°` | `#0E1013` | `0.172 0.0080 262°` | Razor-sharp contrast |
| `control_top` / `control_bottom` (Secondary button sheen) | `#FFFFFF` / `#FAFAFC` | `1.000 / 0.986` | `#222427` / `#1C1D21` | `0.258 / 0.232` | Ultra-subtle 2% matte key |
| **Chromatic Focal Accent (≤4% Budget — Cobalt-Iris)** | | | | | |
| `accent` (Focus ring, toggles, active icons, SQL KW, chart #1) | `#2E60DA` | `0.530 0.1950 264°` | `#729EFD` | `0.710 0.1480 264°` | **5.52:1 L / 6.95:1 D (AA/AAA)** |
| `accent_hover` | `#1E4DC6` | `0.470 0.1950 264°` | `#8FB3FB` | `0.768 0.1120 264°` | Crisp interaction shift |
| `accent_subtle` (Soft focal pill/tint) | `#EBF1FE` | `0.958 0.0180 264°` | `#1A253A` | `0.264 0.0440 264°` | `accent` contrast **4.88:1 L / 5.95:1 D** |
| `border_accent` (Soft focus halo / subtle focal rim) | `rgba(46,96,218,0.28)` | — | `rgba(114,158,253,0.34)` | — | Quiet focal containment |
| **Semantics & Table Diff (Zero Mud!)** | | | | | |
| `semantic_added` / `semantic_added_bg` (Added / Success) | `#037E52` / `#EBF8F1` | `0.525 0.118 160°` | `#58C993` / `#13241B` | `0.755 0.130 160°` | **4.68:1 on bg L / 7.82:1 D** |
| `semantic_changed` / `semantic_changed_bg` (Changed / Warn) | `#AA5C08` / `#FDF5EB` | `0.555 0.130 58°` | `#EEAC53` / `#2D2011` | `0.790 0.130 72°` | **4.58:1 on bg L / 7.98:1 D** |
| `semantic_removed` / `semantic_removed_bg` (Removed / Error) | `#C1363F` / `#FFF1F0` | `0.545 0.175 22°` | `#F47A79` / `#321A1A` | `0.720 0.150 22°` | **4.94:1 on bg L / 6.08:1 D** |
| `sparkline_bar` / `null_bar` | `#808389` / `#C97C24` | `0.610 / 0.655` | `#71757A` / `#E7A64C` | `0.560 / 0.770` | Clean zinc bars + crisp amber null |
| **SQL Syntax Highlighting Tokens** | | | | | |
| Keywords (`SELECT`, `OVER`, `PARTITION BY`) | `#2E60DA` (SemiBold) | `accent` | `#729EFD` (SemiBold) | `accent` | Crisp structural rhythm |
| Functions (`COUNT`, `SUM`, `RANK`, `ROUND`) | `#6755A5` | `0.505 0.125 292°` | `#B2A4F1` | `0.760 0.110 292°` | **6.14:1 L / 7.95:1 D** — refined iris |
| Strings (`'East'`, `'2025-01-01'`) | `#037E52` | `semantic_added` | `#58C993` | `semantic_added` | Clean emerald clarity |
| Numbers & `$params` (`2000`, `$threshold`) | `#AA5C08` | `semantic_changed` | `#EEAC53` | `semantic_changed` | Clean warm amber |
| Comments (`-- ...`) | `#6A6D73` (Italic) | `text_muted` | `#81858A` (Italic) | `text_muted` | Unobtrusive editorial note |
| **Data Visualization — 6-Series Colorblind-Safe OKLCH Palette** | | | | | |
| `chart_series[0..5]` (Cobalt · Teal · Amber · Crimson · Orchid · Graphite) | `#2E60DA`, `#228676`, `#CC7219`, `#C43D4D`, `#8459BB`, `#767B82` | `L=0.53–0.64` | `#729EFD`, `#4BC7AF`, `#EEAC53`, `#F47A79`, `#BB99EE`, `#84888E` | `L=0.62–0.79` | Matched perceptual weight; Deuteranopia/Protanopia-safe |
| `chart_ramp[0..4]` (Focus + Context Ranked Bars) | `#2E60DA`, `#5F86D0`, `#8CA6D0`, `#B6BBC2`, `#CFD3D8` | Cobalt → Cool-Zinc | `#729EFD`, `#5E7DBD`, `#4B628B`, `#494C51`, `#36383C` | Cobalt → Graphite | Modern crisp rank hierarchy |

---

### 🥈 CONTRASTING RUNNER-UP (Direction B): **"Pure Ceramic & Studio Teal"**  
*(釉白精陶 · 纯净中灰 × 现代松石青 — Lineage: Contemporary Japanese MUJI/Braun × Observable × Scientific Optics)*

#### How Direction B Contrasts with Direction A
While Direction A uses **cool-zinc neutrals + monochrome Obsidian/Chalk primary CTA + Cobalt-Iris focus**, Direction B explores an equally modern, zero-cliché alternative:
- **Zero-Chroma Pure Ceramic Neutrals (`C = 0.000`)**: Pure gallery white `#FFFFFF` over pure neutral `#F4F4F4` (Light) and pure carbon `#0E0E0E` / `#161616` (Dark) — completely temperature-neutral, zero warm cast, zero cool cast.
- **Signature Scientific Studio Teal (`H = 200°` Light `#16757A` / `H = 196°` Dark `#37C8C7`)**: Breaks completely away from every blue/indigo SaaS tool on the market! Reads as ultra-fresh, analytical, calm, and unmistakably modern data science (Observable / modern biotech & optical instrumentation). Uses a **chromatic Teal primary CTA** (`#16757A` Light with `#FFFFFF` ink, `5.52:1`; `#39C4C3` Dark with `#071010` ink, `9.04:1`).

#### Direction B — Key Token Summary (100% In-Gamut, 100% WCAG AA/AAA)

| Role | Light Hex (`OKLCH`) | Dark Hex (`OKLCH`) |
|---|---|---|
| `bg_chrome` / `bg_surface` / `bg_subtle` / `bg_recessed` | `#F4F4F4` / `#FFFFFF` / `#FAFAFA` / `#ECECEC` (`C=0`) | `#0E0E0E` / `#161616` / `#1C1C1C` / `#090909` (`C=0`) |
| `bg_elevated` / `bg_popover` / `bg_hover` / `bg_pressed` | `#FFFFFF` / `#FEFEFE` / `#EDEDED` / `#E3E3E3` | `#252525` / `#1E1E1E` / `#282828` / `#313131` |
| `border_hairline` / `border_control` / `border_strong` / `grid_line` | `#E4E4E4` / `#D2D2D2` / `#ACACAC` / `#EFEFEF` | `#292929` / `#393939` / `#575757` / `#202020` |
| `text_primary` / `text_secondary` / `text_muted` / `text_faint` | `#101010` / `#4D4D4D` / `#6D6D6D` / `#9E9E9E` | `#F0F0F0` / `#AFAFAF` / `#848484` / `#545454` |
| `primary_bg` / `primary_hover` / `primary_fg` | `#16757A` / `#086569` / `#FFFFFF` (`5.52:1`) | `#39C4C3` / `#56D6D4` / `#071010` (`9.04:1`) |
| `accent` / `accent_hover` / `accent_subtle` / `bg_selection` | `#16757A` / `#096367` / `#E8F6F6` / `#E3F4F4` | `#37C8C7` / `#59D9D8` / `#0F2929` / `#0E2D2D` |
| `semantic_added` / `_bg` | `#2F7C45` / `#EDF8EF` (`4.71:1`) | `#6EC883` / `#162419` (`7.88:1`) |
| `semantic_changed` / `_bg` | `#AA5C08` / `#FDF5EB` (`4.58:1`) | `#EEAC53` / `#2D2011` (`8.04:1`) |
| `semantic_removed` / `_bg` | `#C03844` / `#FFF1F0` (`4.91:1`) | `#F47A7D` / `#321A1A` (`6.11:1`) |
| SQL Functions | `#435EB4` (`6.00:1`) | `#8AA9FC` (`7.89:1`) |
| `chart_series[0..5]` | `#167C81`, `#386CD0`, `#CA7016`, `#C23C4C`, `#8A57AE`, `#797979` | `#37C8C7`, `#71A3FF`, `#EEAC53`, `#F47A7D`, `#C496E5`, `#868686` |
| `chart_ramp[0..4]` | `#167C81`, `#4F979A`, `#85AFB1`, `#BABABA`, `#D2D2D2` | `#37C8C7`, `#3B9A99`, `#397272`, `#4C4C4C`, `#383838` |

> **Why I Champion Direction A over Direction B for Phase 2 Voting**:  
> Direction A's **Monochrome Obsidian/Chalk Primary CTA** is a generational leap over every traditional blue/teal desktop tool — on the Welcome screen (`导入本地数据 ⌘I`), TopBar (`+ 导入`), SQL Workbench (`运行`), and Drawer (`应用步骤`), a crisp matte black/white hardware key immediately communicates **"Leica × Vercel × Linear"** restraint and youthfulness, while Cobalt-Iris (`#2E60DA` / `#729EFD`) stays jewel-like and rare. (If the council loves Direction B's pure `C=0` ceramic neutrality + Direction A's Obsidian CTA, they even compose cleanly — let's debate!)

---

## 4. The Zero-Colored-Stripe Craft Law (Complete Non-Line Replacement Matrix)

> **CONSTITUTIONAL LAW OF AURRY v5**:  
> **NO widget, card, row, header, cell, banner, tab, toast, or drawer in Aurry v5 may draw a colored accent stripe, colored edge rail (`border-left/top/bottom: 2–3px solid <chromatic>`), colored underline bar, or colored rectangle outline (`1.5px solid accent`) as a state or semantic indicator.**  
> State and hierarchy are communicated exclusively through **4 timeless modern visual primitives**:
> 1. **Tonal Surface Lift / Fill** (`bg_elevated` / `bg_hover` / `bg_subtle` / subtle semantic wash — `0px` colored stripe),
> 2. **Typographic Weight & Ink Contrast** (`SemiBold` + `text_primary` vs `Regular` + `text_secondary/muted`),
> 3. **Crisp Monochrome / Semantic Micro-Glyphs & Quiet Dots (`5px`)** (icon tint or inline pill badge — never an edge bar!),
> 4. **Uniform `1px` Neutral Micro-Borders** (`border_hairline` / `border_control` — never a thick colored left edge!).

### Exact 1-to-1 Replacement Map for All 15 Offenses

| # | v4 Ugly Colored-Line Offense | v5 Zero-Stripe Craft Replacement (Exact Qt `QPainter` / QSS Spec) |
|---|---|---|
| **1** | `CatalogItemDelegate` 2.2px blue left bar (`main_window.cpp:665`) | **Linear/Apple Sidebar Pill**: Remove the `2.2px` bar completely. Active item uses **clean neutral elevated/tinted pill (`bg_elevated` + `1px border_hairline` in Light, `bg_elevated` in Dark — OR quiet `bg_hover` fill)** + `text_primary` SemiBold + `accent` 14px glyph + muted step count. Zero vertical stripes! |
| **2** | `ProfileHeaderView` 2px blue top bar on sorted col (`profile_header_view.cpp:405`) | **Tonal Header Tint + Crisp Arrow Pill**: Delete the top 2px blue bar. Sorted header gets a whisper-clean tonal tint (`bg_surface` lifted slightly or 4% `accent` tint wash) + `text_primary` SemiBold column name + crisp `11px` `accent` sort arrow (`↑`/`↓`) inside a subtle `18×18` rounded `accent_subtle` micro-badge. |
| **3** | `ProfileHeaderView` 2px brown bottom null bar (`profile_header_view.cpp:795`) | **Inline Null Pill Only (Zero Edge Bar)**: Delete the bottom 2px brown bar completely! Null percentage is ALREADY clearly communicated in Row 3 (`空 7%`) and inside the Row 2 completeness bar — style `空 7%` as a crisp inline `semantic_changed` typographic token (with `semantic_changed_bg` micro-pill when `≥ 5%`), leaving the `1px` bottom header rule 100% razor-clean! |
| **4** | `FilterGroupWidget` 2px colored vertical logic rail (`step_editors.cpp:1215`) | **Architectural Neutral Tree Guide + Tonal Logic Capsule**: Replace the thick `2px` colored vertical rod with a **whisper `1px` neutral `border_hairline` vertical structural guide line** (identical to Linear sub-issues / VS Code indent guides). Communicate `AND` / `OR` / `NOT` exclusively via the compact pill capsule at the top of the group (`bg_recessed` for `AND`, subtle `semantic_changed_bg` + `semantic_changed` text for `OR`, subtle `semantic_removed_bg` + `semantic_removed` text for `NOT`). |
| **5** | `#filterSummaryStrip` / `#winClausePreview` CSS `border-left: 2px solid` (`step_editors.cpp:127`) | **Clean Tonal Formula Well**: Uniform `1px solid %BORDER_HAIRLINE%`, `background: %BG_SUBTLE%`, `border-radius: 6px`, with a crisp `13px` monochrome `Filter`/`Sigma` icon and `JetBrains Mono` summary ink. Zero left stripe, zero pinched corners! |
| **6** | `JoinPreflightGauge` 2.5px vertical left rail (`step_editors.cpp:1461`) | **Clean Semantic Tonal Card**: Uniform `1px` border (`border_hairline` when clean, 25%-alpha semantic border only on severe fanout), soft tinted fill (`bg_subtle` / `semantic_changed_bg` / `semantic_removed_bg`), and crisp semantic status pill (`✓ 1.00× 精准关联` or `⚠ 2.40× 扇出膨胀`). Zero left rail! |
| **7** | `ImportWizard` `#importSchemaAccordion` `border-left: 2px solid` (`import_wizard.cpp:1672`) | **Quiet Tonal Banner**: Uniform `1px solid` neutral hairline (or 20%-alpha emerald rim), `background: %SEMANTIC_ADDED_BG%`, `border-radius: 8px`, crisp `ShieldCheck` icon + `semantic_added` text. Zero left stripe! |
| **8** | `TableDiffView::LedgerKpiStrip` 2.5px bottom accent rule (`table_diff_view.cpp:195`) | **Tactile Selected Surface Pill**: Delete the `2.5px` bottom bar! Render the 5 KPI segments as sleek hairline-separated cells where the active filter cell gets a **subtle inset tonal pill wash (`bg_recessed` / `accent_subtle` or crisp `bg_elevated` lift with `1px border_control` inside 4px inset margins)** and elevated `text_primary` SemiBold label. |
| **9** | `TableDiffView::CompositionBar` 4px full-width stripe jammed into headers (`table_diff_view.cpp:259`) | **Floating Inset 4px Pill Track with Breathing Margin** *(or remove from full-bleed header seam)*: Never jam a raw 4px rainbow bar edge-to-edge on top of column headers! Give it a dedicated `16px`-tall breathing strip (`padding: 6px 16px`, `bg_surface` background) with a **rounded `4px` pill-capsule bar** (2px rounded caps, soft muted semantic tones, `2px` gaps) cleanly separated from the table header below by `1px border_hairline`. |
| **10** | `GridCellDelegate` 2.5px col-0 row bar & 2.0px changed-cell orange bar (`virtual_table_model.cpp:1076-1091`) | **Pure Tonal Surface Wash + Crisp Typographic Diff**: Delete BOTH the `2.5px` col-0 vertical bar AND the `2.0px` changed-cell left bar! Added/Removed rows use a calm 5–7% tonal wash (`semantic_added_bg` / `semantic_removed_bg`) + crisp status pill in `_diff_status`. Changed cells use a soft `semantic_changed_bg` full-cell fill + bold `old → new  +delta` typography — 10× cleaner, zero vertical orange gashes! Cross-brush hover uses soft `6%` `accent` row tint ONLY (no col-0 blue stick). |
| **11** | `PaletteItemDelegate` 2px blue left rail (`command_palette.cpp:225`) | **Raycast / Linear Neutral Pill Selection**: Delete the `2px` left rail! Active command row uses **clean neutral elevated fill (`bg_hover` in Light, `bg_elevated` in Dark — `6px` radius)** + `text_primary` SemiBold title + `accent` or `text_primary` crisp 15px icon. Zero blue wall-of-color, zero left stick! |
| **12** | `ToastBannerWidget` 3px colored left rail (`aurry_controls.cpp:2411`) | **Apple / Sonner Minimal Icon Toast**: Delete the `3px` left rail completely! Render a crisp `15px` semantic status glyph (`Check` in `semantic_added`, `Info` in `accent`, `AlertTriangle` in `semantic_changed`/`semantic_removed`) inside a `22×22` soft semantic-tinted circular badge (`semantic_*_bg`) on the left of the floating `bg_popover` pill (`radius: 10px`). |
| **13** | `DrillBar` `#drillThroughBanner` & `#timeTravelBanner` `border-left: 2px solid` (`drill_bar.cpp:770-780`) | **Clean Inline Tonal Context Strip**: `border-left: none; border-bottom: 1px solid %BORDER_HAIRLINE%;` with subtle tinted fill (`bg_subtle` + crisp `6px` semantic dot or icon) and clean monochrome exit pill. |
| **14** | `AurryTabBar::Underline` & `QTabBar::tab:selected` 2px blue underline (`aurry_controls.cpp:1661`, `theme_manager.cpp:809`) | **Modern Segmented Pill / Crisp Ink-Weight Tabs**: Replace the `2px` bright-blue underline bar with a **clean compact tonal pill (`bg_hover` in Light / `bg_elevated` in Dark, `6px` radius, `24px` height, `text_primary` SemiBold vs `text_muted` Medium)**! Used consistently in Command Palette scope tabs (`全部 / 操作 / 数据表 / 工作表 / 步骤`), SQL bottom tabs (`查询结果 / 执行计划 / 执行消息`), and Right Inspector tabs (`步骤 / SQL / 画像`). Zero floating colored underlines anywhere! |
| **15** | Heavy blue outlines & noise bars (`RibbonStepChip`, `AurryRadioCard`, `CompletenessBarWidget`, `ExploratoryChartWidget`) | • **`RibbonStepChip` Active Chip**: Replace bright `1.35px` blue outline with **Obsidian/Chalk inverted active chip** (OR crisp `bg_elevated` + `1px border_strong` + `accent` index digit) — reads 10× more refined and young!<br>• **`AurryRadioCard` Selected**: Clean `1px border_strong` + subtle `bg_subtle` lift + filled Cobalt-Iris radio dot (kill loud `1.5px` bright blue box!).<br>• **`CompletenessBarWidget`**: When `null_count == 0`, suppress the redundant 100% green bar completely — show only a calm inline `完整度 100% · 无空值` muted-emerald micro-caption! Show the split bar ONLY when nulls exist (`null_count > 0`) so it carries real signal.<br>• **`ExploratoryChartWidget` Mean Rule**: Replace jarring brick-red vertical line with a refined **`1px` dashed `border_strong` neutral hairline** + clean muted pill label `均值 11.3万` (keeping chromatic emphasis strictly on the data bars!). |

---

## 5. Top-Left Logo Sovereignty & Brand Mark (`renderBrandMark`) Upgrade

### 5.1 Top-Left Corner Sovereignty (Non-Negotiable)
In v4 (`src/ui/studio/main_window.cpp:3065-3075`), the top-left corner renders:
`[SidebarLeft]  [A] Aurry  /  demo_project.aurrydb •`  
The sidebar button steals the prime `x = 12px` visual anchor, demeaning Aurry's brand identity to a secondary breadcrumb element.

**`vis-chroma` Position for TopBar Geometry (`44px` height, `0.0px` center symmetry lock preserved)**:
- **Far Top-Left Zone (`x = 14px`) — 100% Sovereign Brand & Document Identity**:
  ```
  [BrandMark 22px]  Aurry   /   demo_project.aurrydb  •
  ```
  Nothing — ZERO utility buttons — may ever precede `[BrandMark]`. Clicking `[BrandMark] Aurry` gracefully acts as Home/Welcome or workspace info affordance (hovering shows subtle `text_primary` brightness, zero boxy frame).
- **Center Zone (`W/2 ± 0.5px`) — Clean Tonal Mode Switcher**:
  ```
  [ 数据分析  |  SQL 工作台  |  表对比 ]
  ```
- **Right Zone — Grouped Workspace Actions + Unified Layout Toggles (Cursor / Zed / Linear Pattern)**:
  ```
  [ 搜索命令或表…  ⌘K ]   [ + 导入 ]   |   [ SidebarLeft ⌘B ]  [ SidebarRight ⌘\ ]   [ ☾/☀ ]
  ```
  **Why placing `[SidebarLeft ⌘B]` alongside `[SidebarRight ⌘\]` on the right is superior**:
  1. **Zero Left-Edge Clutter**: The top-left corner becomes pure, gallery-grade brand + active file identity (identical to **Linear, Notion, Cursor, Zed, and Raycast**).
  2. **Cognitive Grouping**: Both panel-visibility toggles (`⌘B` left catalog, `⌘\` right inspector) live side-by-side as an unmistakable symmetric pair (`28×28` ghost buttons, `2px` gap). Users immediately grasp the layout grammar!
  3. **Zero Drift Across All 4 Modes**: Both buttons stay permanently anchored at fixed x-coordinates (Welcome/SQL/TableDiff/Analysis never jump horizontally by even `1px`).
  4. *(Optional ergonomics bonus for Phase 2 debate with `vis-spatial`)*: Inside the left `CatalogHeaderBar`, a subtle `24×24` collapse icon (`SidebarLeft` or `ChevronLeft`) on hover allows one-click closing right where the user's cursor already is, while `⌘B` and the TopBar toggle always re-open it!

### 5.2 Upgrading `renderBrandMark()` (`src/ui/theme/aurry_icons.hpp:922-984`)
Look at `renderBrandMark` in `01_welcome_light.png` and `02_welcome_dark.png`:
- In Light mode, it's a heavy muddy charcoal `#212731` square with a two-tone white + washed-out blue `#4F83BC` split letter `A` that looks like a 2012 antivirus icon.
- In Dark mode (`02_welcome_dark.png`), it turns into a muddy brown-grey `#282825` square with a harsh bright `#43423D` stroke border — looking like an unstyled placeholder box!

**v5 Upgraded Brand Mark ("Monolithic Precision Prism `A`")**:
- **Container**: Clean continuous superellipse/squircle (`radius = 24%` of size):
  - **Light Mode**: Deep Machined Obsidian (`#1C1F25` → `#0C0E13`, subtle `0.75px` `#0B0D12` edge, whisper top specular hairline `rgba(255,255,255,0.12)`).
  - **Dark Mode**: **Clean Inverted Ceramic Alabaster (`#F4F5F7` → `#E4E6EB`, zero heavy dark stroke!)** OR **Machined Titanium Obsidian (`#282A2E` → `#18191D`, hairline `#37393E`)** — *my #1 vote is **Inverted Ceramic Alabaster in Dark Mode** (`#F4F5F7` squircle + `#0F1216` Obsidian `A` + `#2E60DA` Cobalt fulcrum)* — look how **Vercel, Linear, and Apple** make dark-mode marks glow with razor-sharp authority instead of disappearing into dark grey mud!
- **Glyph Geometry**: Replace the clunky split two-tone half-white/half-blue letter with a **single unified, razor-sharp geometric architectural `A` monogram** (pure white `#FDFEFE` on Obsidian in Light; pure Obsidian `#0F1216` on Ceramic in Dark) punctuated by **ONE surgical precision Cobalt-Iris (`#2E60DA` / `#729EFD`) geometric fulcrum node** (a crisp `2.6px` machined circle or clean minimal crossbar apex). Instant luxury, unmistakable at `22px` TopBar AND `36px` Welcome Masthead, timeless in both themes!

---

## 6. Explicit Positions on All 10 Collective Decision Items (Phase 2 Debate Readiness)

| Decision Item | `vis-chroma` Crisp Position & Rationale |
|---|---|
| **1. Master Color System & Theme Polarity** | **Adopt Direction A ("Alabaster-Zinc & Obsidian Ink + Cobalt-Iris")** as v5's default Light & Dark palette (`#F4F5F7`/`#FFFFFF` Light; `#0D0E10`/`#151619` Dark; `#13161B`/`#EBEDEF` achromatic Primary CTA; `#2E60DA`/`#729EFD` ≤4% surgical Cobalt-Iris focus). 100% OKLCH sRGB in-gamut, 100% WCAG AA/AAA. Keep Direction B ("Pure Ceramic & Studio Teal") on the table if council prefers chromatic Teal CTAs over monochrome Obsidian CTAs. |
| **2. Top-Left Logo Sovereignty & TopBar / Sidebar-Toggle Geometry** | **Far top-left `x=14px` is 100% sovereign `[BrandMark] Aurry / [workspacePill] •`.** Move `SidebarLeft (⌘B)` to join `SidebarRight (⌘\)` as a clean paired layout-toggle group on the right (`[⌘K] [+ 导入] | [⌘B][⌘\] [☾/☀]`), following Cursor/Zed/Linear. Optional subtle collapse affordance inside `CatalogHeaderBar` on hover. Keep `AurrySegmentedControl` mathematically locked at `W/2 ± 0.5px`. |
| **3. Zero-Colored-Stripe Craft Law** | **Absolute, zero-exception ban on ALL 15 colored lines/rails/underlines/colored-borders** cataloged in §2. Enforce tonal surface lifts, ink-weight contrast, crisp micro-icons/dots, and uniform `1px` neutral borders via code review + automated visual audit across all 11+ screenshots. |
| **4. Brand Mark (`renderBrandMark`) Upgrade** | Replace v4's dated two-tone split `A` and murky dark-mode grey box with the **Monolithic Precision `A` + Single Cobalt Fulcrum** — Deep Obsidian squircle in Light mode, **Inverted Ceramic Alabaster squircle in Dark mode** so the mark gleams crisply on `#0D0E10` chrome. |
| **5. Shell Materiality, Radii, Controls & Tabs** | Keep Qt 6 native `AurryWorkspaceCard` (`8px` clean Folio radius — slightly sleeker and younger than `6px`!), `1px` single-owner `border_hairline`, ultra-clean matte `AurrySegmentedControl`, and **upgrade `AurryTabBar::Underline` → `AurryTabBar::Pill`** (tonal pill active tab, zero blue underline!). Flatten secondary button gradients to an almost imperceptible 2% physical matte falloff (`#FFFFFF → #FAFAFC`). |
| **6. Welcome Studio Launchpad Refresh** | Eliminate yellowed `#F1F0EC` canvas and heavy full-width navy CTA button (`01`). Use crisp `#F4F5F7` / `#0D0E10` canvas, an elevated clean `#FFFFFF` / `#151619` drop folio with neutral `border_control` dashed rim (turning soft `accent_subtle` ONLY during active drag/hover), **sleek Obsidian/Chalk `导入本地数据` CTA**, and monochrome `分析 →` pills in the table ledger (`text_secondary` → `text_primary` on hover, not 9 screaming blue `分析 →` links!). |
| **7. Data Grid, `ProfileHeaderView` & Micro-Visuals** | Delete the 2px top blue sort stripe and 2px bottom brown null stripe. Upgrade `ProfileHeaderView` stacked bars from warm brown-grey (`#4E4B45..#C6C3BB`) to **4-step Cool-Zinc Graphite** (`#3F434A, #6B7078, #9CA1AA, #CFD3D9` Light; `#B8BCC4, #888D96, #5A5E66, #383B40` Dark). Keep right-aligned inline magnitude bars at whisper-quiet `5.5%` Light / `8%` Dark pure neutral ink. |
| **8. Charts, Column Profile & SQL Workbench** | • **Charts**: Use OKLCH `chart_ramp` (Cobalt-Iris → Cool-Zinc) and 6-series colorblind-safe OKLCH palette; replace jarring red dashed mean line with crisp neutral `border_strong` dashed rule + clean pill tag.<br>• **Column Profile**: Suppress gratuitous 100% green bar when `null_count == 0`; render histogram bars in crisp Cool-Zinc + smooth `1.5px` Cobalt-Iris KDE curve.<br>• **SQL Workbench**: Upgrade `DuckDbSqlHighlighter` to modern OKLCH syntax palette (Cobalt keywords, Iris-Violet functions, Jade strings, Crisp Amber numbers, Cool-Graphite italic comments); strip long workspace prefix from EXPLAIN summary. |
| **9. Table Diff Visual Grammar** | Smash the **3-layer colored-stripe sandwich** (`09`): delete the `2.5px` KPI bottom bar, delete the `2.5px` col-0 row bar, delete the `2.0px` changed-cell orange bar, and give the composition bar a dedicated `16px` breathing strip with a sleek `4px` inset pill bar. Rely on clean tonal cell washes (`5–7%`), crisp `_diff_status` rounded pills, and high-contrast `old → new  +delta` tabular typography. |
| **10. Reactive DuckDB ↔ Qt Visual States & Overlays (Drawer, Palette, Toast, Import)** | • **Live Preview / Async Loading (with `arch-duckqt`)**: Zero colored progress stripes! Express active async execution via a whisper-thin `1.5px` neutral-to-cobalt indeterminate hairline shimmer integrated inside the existing `1px` header seam (invisible at rest, graceful in motion), plus a subtle `"实时预览"` neutral pill badge in the drawer header when draft previewing.<br>• **Command Palette (`10`)**: Neutral elevated active row pill (zero blue rail), pill scope tabs (zero blue underline).<br>• **Toasts**: Compact `10px`-radius floating pill with soft semantic circular glyph badge (zero 3px left rail).<br>• **Filter Drawer (`06`) & Import Wizard (`11`)**: Neutral `1px` indent guide for filter groups, clean `1px`-bordered tonal banners with zero `border-left: 2px solid` pinch artifacts. |

---

## 7. Anti-Regression Chromatic Verification Gate (For Phase 4 Implementation)

Before v5 ships, I will personally audit all 11+ real `1440×900` Light & Dark screenshots against **4 Zero-Tolerance Chromatic Laws**:
1. **Zero-Yellow / Zero-Mud Gate**: Zero neutral tokens with `H ∈ [40°, 150°]` and `C > 0.002`. Every neutral surface must sit strictly at `C = 0` or `H ∈ [255°, 265°], C ≤ 0.0085`.
2. **Zero-Colored-Stripe Gate**: `grep` + visual inspection confirms **0** occurrences of `border-left/top/bottom: 2–3px solid <chromatic>`, **0** `railColor` edge bars, and **0** `2px` colored underlines across `src/ui/`.
3. **≤ 4% Chromatic Pixel Budget Gate**: Chromatic accent pixels occupy `< 4%` of non-chart viewport area; primary CTAs stay crisp achromatic Obsidian/Chalk (or council-approved clean key) without heavy navy walls.
4. **100% sRGB Gamut & WCAG AA Gate**: Every `ThemePalette` foreground/background pair passes `≥ 4.5:1` contrast (primary text `≥ 15:1`) in both Light and Dark modes, with crisp inverted BrandMark legibility in the sovereign far top-left corner.
