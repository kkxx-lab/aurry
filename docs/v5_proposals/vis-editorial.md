# Aurry v5 Bold Redesign Proposal — `vis-editorial`

> **Author**: `vis-editorial` — Contemporary Digital Typography, Precision Data-Art & Modern Information Design (Vercel Geist × Stripe Dashboard × Observable × Modern Bloomberg/FT Digital × Swiss Grid Modernism)
> **Scope**: Independent Phase 1 Redesign Proposal for Aurry v5 Supreme Redesign Council (`vis-nordic`, `vis-editorial`, `vis-spatial`, `vis-chroma`, `arch-duckqt`)
> **Hard Constraints Honored**: Pure C++26 + Qt 6.8 Widgets (`QPainter` / `QProxyStyle`) + Static DuckDB 2.0.1, 100% air-gapped offline, embedded Stack C fonts (`Inter`, `IBM Plex Sans SC`, `JetBrains Mono`), zero temp-disk writes, zero domain/audit templates, minimal orthogonal features.

---

## 0. Brutal Forensic Diagnosis: Why Real Human Judges Scored v4 at 4 / 10

Stripping away v4's poetic self-narration (*"Museum Rag & Prussian-Sumi"*, *"Leica Basalt"*, *"Kogei & Swiss Folio"*) and inspecting all **11 rendered `1440×900` screenshots** (`01_welcome_light.png` – `11_import_wizard_light.png`) alongside the exact `QPainter`/QSS implementation reveals **five unmistakable structural defects** that immediately make v4 feel dated, amateurish, noisy, and heavy to human eyes:

### 1. Dated, Dusty, Bureaucratic Color Atmosphere (Violates "年轻、专业、现代、克制")
- **Light Mode (`01`, `03`, `05`, `06`, `08`, `09`, `11`)**: `#F1F0EC` warm-beige chrome + `#F8F7F4` headers + `#E2E0DA` borders looks **dingy and yellowed** on contemporary wide-gamut displays—reading as 2005 municipal office software rather than crisp modern editorial porcelain. Paired with heavy, low-chroma institutional navy `#1D4E89` on oversized CTAs (`导入本地数据 ⌘I`, `+ 导入`, `▶ 运行 ⌘↵`, `开始对比`), muddy ochre `#9A5B13`, and dull chalkboard green `#1F6F54`, the entire application feels 15 years older than its C++26/DuckDB engine.
- **Dark Mode (`02`, `04`, `07`, `10`)**: Murky brownish-charcoal `#141413` / `#1B1B19` paired with washed-out steel blue `#2D629E` / `#6C9CD2` lacks crisp luminance separation and looks like an aging legacy IDE theme rather than deep obsidian craft.

### 2. An Epidemic of 14 Ugly 2px–4px Colored Accent Stripes, Rails & Underlines
Real human eyes immediately recoil at v4's habit of gluing colored tape onto the edges of small widgets. Our code + screenshot audit caught **14 distinct instances** across the UI:
- **`09_table_diff_light.png`** is the single worst offender: within 60 vertical pixels, v4 stacks **(a)** a `2.5px` blue underline under `总计行 23`, **(b)** a full-width `4px` green/red/orange/gray `CompositionBar`, **(c)** a colored stacked strip inside the `状态` header, **(d)** `2px` orange null stripes under `region`/`category`/`amount`/`qty` headers, AND **(e)** `2px` vertical orange/green stripes glued to the left edge of changed cells and row 0!
- **`03`/`04`/`05`/`06`/`07`**: `2px` blue top bar on sorted column headers (`region ↑`) + `2px` orange bottom null bars + `2.2px` blue left bar inside already-blue-filled sidebar rows (`2025 订单分析`).
- **`06_nonmodal_drawer_light.png`**: `2px` blue vertical rail hanging left of filter rows + a `2px` `border-left` on rounded `#filterSummaryStrip` (producing a visibly clipped corner artifact in Qt QSS!).
- **`07`/`08`/`10`**: Dated Material-2015 `2px` blue underlines on tiny 32px tab bars (`步骤 / SQL / 画像`, `查询结果 / 执行计划 / 执行消息`, Command Palette scope tabs), plus a `2px` blue left rail inside the already-blue-selected Command Palette row (`10`).
- **`11_import_wizard_light.png`**: A thick green `border-left: 2px` stripe on the rounded long-code protection banner (2016 Bootstrap callout aesthetic) + heavy dark-blue outline card.
- **Plus** `DrillBar` (`2px` left stripes), `AurryToast` (`3px` left rail), `TopValueBarRow` (hover `2px` left bar), and `EditorialLinkToken` (`05_analysis_chart_light.png`: raw 2004 blue HTML underlined text links `province ⌄` / `amount · 求和 ⌄`).

### 3. Top-Left Brand Sovereignty Violated
- Across `01`–`09`, the very top-left corner (`x = 12`) is hijacked by the `SidebarLeft` toggle button `[◫]`, shoving the Aurry BrandMark awkwardly to `x = 48`—even on the Welcome page (`01`, `02`) where no sidebar is open! And the BrandMark itself (`aurry_icons.hpp:919`) is a clunky dark-slate squircle with an old-fashioned split-tone "A".

### 4. Cluttered, Dishonest & Visually Muddy Data-Visualization Grammar
- **Micro-Histogram + Spline Collision (`profile_header_view.cpp:544`)**: Drawing a `1.2px` dark cubic curve directly on top of `15px`-tall bars creates illegible visual scribbles (`amount` in `03`, `09` looks like a black worm over tiny bumps).
- **66 Noisy Gray Blocks in Numeric Cells (`virtual_table_model.cpp:1049`)**: Drawing `22px`-tall rectangular gray blocks (`rect.top()+5` to `rect.bottom()-5`) behind every number in `amount`/`budget`/`qty` (`03`, `04`) makes the grid look choppy, muddy, and visually congested—and produces ugly cut-off gray fragments when columns scroll (`07`).
- **Header Right-Edge Text Collision (`profile_header_view.cpp:328`)**: In `03` and `06`, `+3 列 →` / `+6 列 →` visually collides with clipped column names (`nc +3 列 →`, `order_da +6 列 →`).
- **Statistically Misleading Mean-Cliff Chart Coloring (`exploratory_chart_widget.cpp:167`)**: In `05_analysis_chart_light.png`, `浙江 (11.6万)` is dark navy while `重庆 (11.2万)`—barely 3.4% lower—abruptly drops off a cliff into dead light gray solely because it sits `0.1万` below the `11.3万` mean! Meanwhile, the red dashed mean line slices straight through the value labels (`11.2万`, `11.1万`) requiring awkward halo patches.
- **Triple-Redundant, Over-Boxed Column Profile (`07_analysis_inspector_profile_dark.png`)**: Three separate signals say "100% clean" in 110px (green bar + `0 空值` + green checkmark line), followed by two separate bordered boxes repeating the exact same X-axis (`值分布` histogram + separate `boxplot`), inconsistent numeric precision (`2000.30` vs `3k` vs `4.1k`), and 20 useless `1 (0.5%)` frequency boxes on a 100%-unique continuous float column!
- **Clunky SQL EXPLAIN & Crushed Pipeline Chips (`08`, `06`)**: In `08`, an `8px` brick-red sausage bar (`热点 75.7%`), raw internal DB prefix (`very_long_annual_enterprise_workspace_2025_q4.main.orders_2025`), and a loud blue-outlined `精简视图` pill clutter the plan. In `06`, opening the right drawer crushes every step chip into unreadable 1-character stubs (`ord… > • 1 筛… > 2 派… > 3 排… > 4 排…`).

### 5. Sterile Wireframe Welcome Screen with Clipped Content (`01`, `02`)
- Sitting in a vast expanse of dingy beige (`#F1F0EC`), the Welcome page features a bloated `360px`-wide heavy navy button (`导入本地数据 ⌘I`) and a right-hand table list whose bottom row (`orders_snapshot_b`) is **literally sliced horizontally in half** (`01`, `02`)!

---

## 1. Bold Palette & Ink/Data-Color Discipline: *"Optical Porcelain & Carbon Ink"*

To make Aurry feel **unmistakably young, modern, crisp, professional, and restrained** (Vercel Geist × Stripe × Observable × Linear), we apply two decisive shifts:

1. **Achromatic Cool-Neutral Precision Surfaces (Zero Yellow Beige, Zero Muddy Brown-Black)**:
   - Light mode moves from yellowed `#F1F0EC` to crisp optical zinc-porcelain (`#F6F7F9` chrome, `#FFFFFF` pure data sheet, `#F9FAFB` subtle plane).
   - Dark mode moves from murky `#141413` to crisp deep carbon-obsidian (`#0B0C0F` chrome, `#111317` data sheet, `#161920` subtle plane, `#1D212A` elevated controls).
2. **Monochrome Carbon/Porcelain Primary CTAs + Surgical Precision Cobalt for Data & Focus**:
   - Primary buttons (`+ 导入`, `导入本地数据`, `▶ 运行`, `开始对比`, `应用步骤`) adopt **high-craft monochrome ink** (`#111318` solid carbon in Light; `#F3F4F6` crisp porcelain in Dark) — immediately stripping away the 2005 corporate-bank navy vibe and giving the UI a luxury architectural finish (Vercel / Raycast / Apple / Leica).
   - **Precision Cobalt** (`#2563EB` Light / `#5E92FF` Dark) is liberated to act strictly as a **precision analytical instrument accent**: data focus, active chart series, SQL keywords, active focus rings, and interactive scrub feedback.

### 1.1 Exact Light & Dark Palette Tokens (`ThemePalette`)

| Token | Light Mode (*Optical Porcelain*) | Dark Mode (*Carbon Obsidian*) | Role & Contrast Discipline |
| :--- | :--- | :--- | :--- |
| `bg_chrome` / `bg_canvas` | `#F6F7F9` | `#0B0C0F` | TopBar, Sidebar, StatusBar, outer frame (<1% cool chroma) |
| `bg_surface` | `#FFFFFF` | `#111317` | Primary data grid, SQL editor, chart canvas, cards |
| `bg_subtle` | `#F8F9FB` | `#161920` | Column headers, subtle inset strips, table footers |
| `bg_recessed` | `#ECEEF2` | `#1B1F27` | Segmented tracks, keycap badges, quiet bar tracks |
| `bg_elevated` | `#FFFFFF` | `#1E222B` | Active segmented thumb, active pill tabs, floating pills |
| `bg_popover` | `#FFFFFF` | `#181B22` | Command Palette, Popovers, Menus, Floating Sheets |
| `bg_hover` | `#EFF1F5` | `#222732` | Calm neutral hover wash |
| `bg_pressed` | `#E4E7EE` | `#2A303D` | Tactile press feedback |
| `bg_selection` | `#EDF3FF` | `#1B2842` | Grid cell selection wash (airy, never heavy) |
| `border_hairline` | `#E6E8EE` | `#232732` | Crisp 1px Swiss structural seams |
| `border_control` | `#D4D8E1` | `#303644` | Input, combo, secondary button contours |
| `border_strong` | `#B8BFCE` | `#444C5E` | Frozen spine, zero-axis rules, popover outer rims |
| `grid_line` | `#F1F3F6` | `#1B1E26` | Whisper-quiet horizontal-only row rules |
| `text_primary` | `#0F1117` (18.9:1) | `#F2F4F8` (16.8:1) | Primary headings, active tabs, core data values |
| `text_secondary` | `#4B5262` (7.8:1) | `#A1A8B8` (7.8:1) | IDs/dates, body subtitles, inactive icons |
| `text_muted` | `#6E7687` (4.6:1) | `#7D8596` (5.0:1) | Captions, axis ticks, column summaries (AA on both!) |
| `text_faint` | `#9CA3B2` | `#525A6B` | Row indices, type micro-tags, empty `—`, disabled |
| `primary_bg` (CTA) | `#111318` | `#F2F4F8` | **Monochrome luxury primary CTA** (zero heavy navy!) |
| `primary_hover` | `#242833` | `#FFFFFF` | Crisp primary CTA hover |
| `primary_fg` | `#FFFFFF` | `#0D0F14` | Primary CTA ink (>16:1 contrast) |
| `accent` (Data Focus) | `#2563EB` (5.17:1) | `#5E92FF` (6.5:1) | Active data focus, scrub highlight, focus borders, SQL keywords |
| `accent_hover` | `#1D4ED8` | `#7BA8FF` | Interactive data accent hover |
| `accent_subtle` | `#EFF4FF` | `#17233B` | Quiet data highlight wash (cross-brush, sorted header tint) |
| `semantic_added` / `_bg` | `#0E8A5F` / `#ECFDF5` | `#34D399` / `#102620` | Diff Added, Positive Delta, Valid/Clean state |
| `semantic_changed` / `_bg` | `#C26B0A` / `#FFF7ED` | `#F59E0B` / `#281E10` | Diff Changed, Null Warning, Warm EXPLAIN node |
| `semantic_removed` / `_bg` | `#DC2626` / `#FEF2F2` | `#F87171` / `#2B1619` | Diff Removed, Negative Delta/Number, EXPLAIN Hotspot |
| `sparkline_bar` | `#C5CCD9` | `#353D4D` | Calm cool-graphite header micro-bars at rest |
| `sparkline_bar_hover` | `#2563EB` | `#5E92FF` | Surgical Cobalt activation on hover/scrub |
| `null_bar` | `#D97706` | `#F59E0B` | Crisp amber ONLY for inline null caption/completeness split |

### 1.2 Data-Visualization & SQL Syntax Color Discipline
- **Ranked Bar Continuous Magnitude Scale** (replaces v4's jarring Navy-to-Gray mean cliff):
  - Single-hue **Precision Cobalt** modulated smoothly in lightness/opacity by normalized value $t = \mathrm{clamp}(v / v_{\max}, 0, 1)$:
    - Light: continuous interpolation from `#93B8FA` ($t \to 0$) to `#2563EB` ($t = 1$); Rank #1 uses crisp `#1D4ED8`; negative values use `#EF4444`.
    - Dark: continuous interpolation from `#2D4A7C` ($t \to 0$) to `#5E92FF` ($t = 1$); Rank #1 uses `#7AA8FF`; negative values use `#F87171`.
  - Hover state: hovered bar locks to 100% `#2563EB` / `#7AA8FF`; all peer bars smoothly dim to `0.24` alpha.
- **Categorical Multi-Series Palette (Scatter groups, up to 6 series)**:
  - Light: `#2563EB` (Cobalt), `#E11D48` (Rose), `#0D9488` (Teal), `#D97706` (Amber), `#7C3AED` (Iris), `#64748B` (Slate).
  - Dark: `#5E92FF`, `#FB7185`, `#2DD4BF`, `#FBBF24`, `#A78BFA`, `#94A3B8`.
- **SQL Syntax Palette (Modern Crisp IDE)**:
  - Keywords (`SemiBold`): `#1D4ED8` (Light) / `#7AA8FF` (Dark)
  - Functions (`Medium`): `#6D28D9` (Light) / `#C4B5FD` (Dark)
  - Strings: `#0F766E` (Light) / `#5EEAD4` (Dark)
  - Numbers & `$params`: `#C2410C` (Light) / `#FBBF24` (Dark)
  - Identifiers: `text_primary`; Comments (`Italic`): `#8A92A3` (Light) / `#646D80` (Dark).

---

## 2. The Zero-Colored-Stripe Craft Law (Complete 14-Point Eradication Matrix)

Every `2px`–`4px` colored accent stripe/rail/underline in v4 is **unconditionally banned** and replaced with calm contemporary state grammar (elevated neutral pill, subtle tonal wash, clean icon/badge, or typographic weight):

| # | Current v4 Offense (Exact File & Line) | Visual Harm | v5 Modern Replacement Grammar |
| :-: | :--- | :--- | :--- |
| 1 | **Sorted Header `2px` blue top bar** (`profile_header_view.cpp:395`) | Sticky blue tape on table top edge | Subtle `accent_subtle` (55% alpha) header tint + `16×16` tonal sort chevron pill (`↑`/`↓`) + Cobalt SemiBold column title |
| 2 | **Header `2px` orange bottom null bar** (`profile_header_view.cpp:691`) | Orange underlines colliding with header seam | Quiet inline `空 7%` in amber text with a `4px` dot in the caption row; zero edge stripe |
| 3 | **Table Diff KPI `2.5px` colored underline** (`table_diff_view.cpp:173`) | Material-2015 colored tab bar under big numbers | Active filter lifts into a crisp elevated pill card (`bg_surface` + `1px border_control`, `radius: 7px`) inside a `bg_subtle` metric tray |
| 4 | **Table Diff `4px` full-width `CompositionBar`** (`table_diff_view.cpp:230`) | Redundant rainbow ribbon stacked directly onto KPI strip | **DELETE completely** — each metric pill already shows exact count + `%` share with total visual clarity |
| 5 | **Diff col-0 `2.5px` & changed-cell `2px` left stripes** (`virtual_table_model.cpp:1074-1088`) | Cuts vertical colored slashes through grid cells | Borderless soft semantic wash (`semantic_changed_bg` / `added_bg` / `removed_bg`) + crisp status badge + inline typographic diff (`old → new +delta`) |
| 6 | **Sidebar Catalog `2.2px` blue left bar** (`main_window.cpp:635`) | 4× redundant active markers on a 30px item | Clean neutral elevated pill (`#E9ECF2` Light / `#222732` Dark, `radius: 6px`) + `text_primary` SemiBold + crisp Cobalt icon (Linear style) |
| 7 | **Command Palette `2px` blue left rail** (`command_palette.cpp:200`) | Heavy bar glued inside a blue selection pill | Crisp neutral elevated pill (`#F1F3F7` Light / `#222733` Dark) + `1px border_hairline` + Cobalt icon + `text_primary` SemiBold (Raycast style) |
| 8 | **FilterGroup `2px` colored vertical logic rail** (`step_editors.cpp:1280`) | Thick blue/orange/red line hanging left of controls | Ultra-fine `1px` **monochrome `border_hairline`** tree spine inside a subtle `bg_subtle` group container (`radius: 8px`) + crisp tonal `AND` / `OR` / `NOT` pill badge |
| 9 | **`#filterSummaryStrip` & `#winClausePreview` `2px` left border** (`step_editors.cpp:129`) | Clipped corner artifact in Qt QSS rounded box | Uniform `1px border_hairline` rounded formula surface (`bg_subtle`, `radius: 8px`) with clean `11px` muted label + `JetBrains Mono` preview |
| 10 | **Import Wizard `2px` green left banner stripe** (`import_wizard.cpp:1672`) | Dated Bootstrap callout box with broken corners | Soft full-perimeter hairline pill bar (`semantic_added_bg` + uniform `1px` soft emerald border, `radius: 8px`) + `ShieldCheck` glyph |
| 11 | **`AurryTabBar::Underline` `2px` blue underline** (`aurry_controls.cpp:1681`, `theme_manager.cpp:809`) | Dated Material underline on compact 32px toolbars | **Soft Pill Tabs** (`24px` height, `radius: 6px`: active = `bg_elevated` + `1px border_hairline` + `text_primary` SemiBold; inactive = transparent + `text_muted`) |
| 12 | **`DrillBar` `2px` left banner stripe** (`drill_bar.cpp:770, 779`) | Heavy stripe on context banner | Full-width calm `bg_subtle` bar + crisp compact status pill (`明细穿透` / `时间旅行`) + ghost actions on right |
| 13 | **`AurryToast` `3px` left colored rail** (`aurry_controls.cpp:2427`) | Clunky 2017 web-toast bar | **Sonner / Raycast Floating Pill Toast** (`bg_popover`, `radius: 10px`, `1px border_control`, leading `14px` semantic icon—zero side rail!) |
| 14 | **`TopValueBarRow` hover `2px` bar** (`column_profile_drawer.cpp:702`) & **`EditorialLinkToken` blue underline** (`exploratory_chart_widget.cpp:365`) | Popping hover tick; 2004 HTML blue links in charts | Clean hover wash + Cobalt bar tint; replace chart text links with tactile `26px` **Interactive Field Pills** (`[ province ⌄ ]`) |

---

## 3. Bold Redesign of Core Data-Art & Analytical Surfaces

### 3.1 Data Grid (`DataGridView` & `GridCellDelegate`)
- **Breathable Precision Geometry**:
  - Row height: **`34px`** (up from `32px`, keeping 19–20 rows visible on `1440×900` while giving `13px` CJK + tabular digits Swiss breathing room). Horizontal cell padding: **`14px`**. Vertical row-index gutter: `40px`, `11px JetBrains Mono`, `text_faint`.
  - Pure uniform paper surface (`bg_surface`), `1px` whisper horizontal rules (`grid_line`), `0px` vertical cell dividers (except `1px border_strong` + `6px` soft gradient shadow at frozen-column boundary).
- **Typographic Semantic Layering inside Every Row**:
  - **Code-like / Long ID columns (`order_no`)**: `12.5px JetBrains Mono Regular` in **`text_secondary`** so 18-digit keys stay effortlessly scannable without overpowering primary metrics.
  - **Date / Timestamp columns**: `12.5px JetBrains Mono Regular` in `text_secondary`.
  - **Text / Categorical columns**: `13px Inter / IBM Plex Sans SC Regular` in `text_primary`.
  - **Numeric Metric columns (`amount`, `budget`, `qty`)**: **`13px JetBrains Mono Medium (500)`** in `text_primary`, right-aligned, tabular digits. Negative numbers in `semantic_removed`; exact `0` in `text_muted`.
  - **`NULL` display**: Ultra-quiet `11px JetBrains Mono` `NULL` in `text_faint` inside a whisper `16px` borderless tint (`rgba(ink, 0.04)`).
- **Replacing 66 Noisy Gray Boxes with Precision `2.5px` Baseline Micro-Bars**:
  - Kill the `22px`-tall gray rectangular block behind every numeric cell!
  - Render a razor-clean **`2.5px` height, `1.25px` radius right-anchored micro-bar** sitting neatly along the **bottom edge of numeric cells** (`bottom: 3px`, `right: 14px`, max width `cellW - 28px`) in calm translucent Cobalt-Slate (`rgba(37, 99, 235, 0.22)` Light / `rgba(94, 146, 255, 0.30)` Dark; crimson for negatives).
  - Result: the entire upper `28px` of every numeric cell is **100% pure uncluttered paper** for crystal-clear numeral scanning, while peripheral vision still instantly perceives column distribution & outliers!

### 3.2 Column Headers & Micro-Distributions (`ProfileHeaderView`)
- **Two Clean Modes**: **`64px` Analytical Header** (Analysis & SQL Result Grid) and **`34px` Compact Header** (auto-enabled in Table Diff where histograms on diff columns are pure clutter!).
- **Single-Signal Micro-Visuals (Kill the Muddy Histogram+Spline Collision!)**:
  - **Continuous Numeric / Date**: **12 crisp flat vertical bars** (`16px` band, `2px` gaps, `1.5px` top radius, **ZERO spline curve on top!**). Calm cool-graphite (`sparkline_bar`) at rest; snaps cleanly to Precision Cobalt (`accent`) on column hover or individual bin scrub (non-hovered bins dim to `0.25` alpha) with live scrub readout in Row 3 (`3.2k–3.8k · 28 行 (13%)`).
  - **Low-Cardinality Categorical (`<= 8` distinct)**: Sleek **`5px` segmented proportion strip** (`radius: 2.5px`, `1.5px` paper gaps) in a refined 4-step cool-slate tonal scale (`#475569` → `#CBD5E1` Light; `#94A3B8` → `#334155` Dark). Hover highlights active segment in Cobalt.
  - **Unique Keys / Code-like (`order_no`)**: **KILL the heavy full-width dark gray bar!** Leave the visual band airy or render a single subtle `2px` hairline ONLY when `null_count > 0`; display crisp caption `唯一键 · 219` (with tiny muted key glyph) so ID columns stop screaming visually.
- **Zero-Collision Horizontal Overflow Pill**:
  - Fix `nc +3 列 →` / `order_da +6 列 →` permanently! Paint an opaque `bg_subtle` gradient mask (`width = pillW + 28px`) along the right edge of the header viewport and mount a crisp **`20px` floating micro-pill `[ +3 列 → ]`** (`bg_elevated`, `1px border_control`, `radius: 10px`, `11.5px` medium ink) cleanly in the top-right corner so underlying truncated letters are 100% masked out.

### 3.3 Exploratory Charts (`ExploratoryChartWidget`)
- **Interactive Inline Field Pills (Kill 2004 Blue HTML Links!)**:
  - Header bar (`40px`): `按` `[ province ⌄ ]` `统计` `[ amount · 求和 ⌄ ]` `·  8 项 · 均值 11.3万` where `[ province ⌄ ]` and `[ amount · 求和 ⌄ ]` are tactile `26px` rounded pills (`bg_subtle`, `1px border_hairline` → `border_strong` on hover, `text_primary SemiBold`, quiet chevron).
- **Observable-Grade Plot Aesthetics**:
  - **Smooth Continuous Cobalt Bars** (Section 1.2) — completely eliminating the dishonest dark-navy-to-dead-gray mean cliff in `05_analysis_chart_light.png`!
  - **Zero Full-Width Gray Background Rails** behind bars — pure open canvas with whisper `1px` dashed gridlines (`border_hairline` at `0.65` alpha) and crisp `1px border_strong` zero spine.
  - **Collision-Free Mean Rule**: `1px` dashed coral/slate reference rule with a clean floating pill tag (`均值 11.3万`) placed in the dedicated `26px` top headroom; bar tip value labels (`12px JetBrains Mono`) automatically flip slightly left/inside the bar end if they would ever collide with the mean rule—zero ugly white halo boxes!
  - **Area-Line / Scatter / Boxplot**: Fritsch-Carlson monotone spline with `8% → 0%` Cobalt vertical fade, translucent ringed scatter markers with clean `R²` badge pill, and crisp vector Tufte boxplots.

### 3.4 Column Profile Inspector (`ColumnProfileDrawer`)
- **Eliminate Box-Stacking & Redundancy (Fixing `07_analysis_inspector_profile_dark.png`)**:
  - **Compact Header**: `amount` (`15px SemiBold`) + monochrome `DECIMAL(18,2)` micro-pill (`11px mono` on `bg_recessed`). Single status line: `219 行 · 唯一度 100% · 100% 完整` (**ONLY render the `4px` completeness bar or anomaly tags when `null_count > 0` or `blank/zero/negative > 0`!** Eliminates 3 redundant green "clean" elements in `07`!).
  - **Borderless 3-Column Typographic Stat Strip**: `总计` | `唯一` | `空值` in `18px JetBrains Mono SemiBold` separated by delicate `1px` hairlines (`48px` height).
  - **ONE Unified Observable Distribution Unit (`146px`, zero double-boxing!)**:
    - Combines the **20-bin Crisp Flat Histogram** (top `86px`, no chaotic thick KDE spaghetti over bars; clean median tick + mean diamond along top rail) directly above a **pixel-aligned `22px` Integrated Tufte Boxplot** sharing the **exact same `min..max` horizontal scale** and a **single shared `11.5px` mono axis** (`2,000.30` / `中位 4,100` / `6,280.00`).
  - **Consistent Precision Quantile Ledger**: Borderless 2-column hairline table where all 9 quantiles (`最小 / 最大 / P05 / P25 / 中位数 / 均值 / P75 / P95 / 标准差`) format with **uniform scale & decimals** (no more `2000.30` next to `3k` next to `4.1k`!).
  - **Intelligent Top-K Section**: If `distinct_count == non_null_count` (100% unique column), replace 20 pointless `1 (0.5%)` boxes with a crisp **"唯一连续列 · 极值速览"** block showing Top-3 Highest & Top-3 Lowest values as 1-click filter pills! For categorical or duplicated columns, render borderless hover-tinted frequency bars (zero 2px left bar!).

### 3.5 SQL Workbench & EXPLAIN ANALYZE (`SqlWorkbench`)
- **Modern Editorial IDE Feel**:
  - `13.5px JetBrains Mono` (`calt=0`) with `22px` line height, `bg_surface` line-number gutter (separated by a whisper `1px border_hairline` — zero gray gutter slab), crisp monochrome-carbon `[▶ 运行 ⌘↵ | ▾]` split CTA.
  - Bottom tabs (`查询结果 | 执行计划 | 执行消息`) use our new **Soft Pill Tabs** (zero 2px blue underline).
- **Precision EXPLAIN Flame Table**:
  - **Operator Tree**: Fine `1px border_hairline` rounded elbow connectors (`radius: 3px`), crisp `13px Medium` Chinese label (`窗口计算`) paired with quiet `11px` mono token (`WINDOW`) in `text_muted`.
  - **Timing Waterfall**: Slim **`5px` rounded flame bar** (`<15%` cool slate, `15–49%` amber, `>=50%` crimson) + tabular `75.7%` + tiny soft-rose `热点` pill (`11px`, `semantic_removed_bg`).
  - **Output Rows**: Right-aligned `13px` mono + matching **`2.5px` bottom-right micro-bar** (killing the gray highlight box behind `219`).
  - **Clean Operator Summary**: Strip full catalog/database prefixes (`very_long_...main.orders_2025` → `orders_2025 · 列: amount, region, category`).
  - **Fold Toggle**: Quiet ghost pill (`精简 · 已折叠 7 步`) instead of a loud blue-bordered button.

### 3.6 Table Diff (`TableDiffView`)
- **Clean 3-Layer Layout (Zero Stacked Stripes!)**:
  1. **Unified `40px` Command Strip**: Baseline/Compare combos + swap + `主键` / `对比列` / `选项` pills + `合并对照 | 并排双列` segmented toggle + `仅看差异列` switch + `导出` + monochrome-carbon `开始对比` CTA.
  2. **`48px` Interactive Metric Filter Tray** (replaces BOTH the `2.5px`-underlined Ledger Strip AND the `4px` `CompositionBar`!): `bg_subtle` tray containing 5 selectable metric cards (`全部`, `新增`, `删除`, `变更`, `一致`) with `6px` gutter; the **active filter card elevates cleanly onto `bg_surface` with `1px border_control`** (`radius: 7px`). Crisp `20px` mono counts + muted `%` shares.
  3. **Full-Width Diff Grid with Compact `34px` Headers**: Auto-switches `ProfileHeaderView` to compact `34px` mode (no histograms or orange null bars cluttering a diff table!). Zero vertical left stripes on cells or col 0; surgical tinted washes + clean `old → new` typography + soft tinted delta pills (`+500`).

---

## 4. Typography Scale, Spacing Rhythm & Welcome Monograph Refresh

### 4.1 Embedded Stack C Editorial Type Scale (`Inter` + `IBM Plex Sans SC` + `JetBrains Mono`)

| Tier | Size / Line-Height | Font & Weight | Tracking / OpenType | Usage |
| :--- | :--- | :--- | :--- | :--- |
| **Display Hero** | `26px / 32px` | `Inter` + `IBM Plex Sans SC` `600` | `-0.6px`, `tnum=1` | Welcome `Aurry` masthead |
| **Hero Stat** | `20px / 24px` | `JetBrains Mono` `600` | `-0.4px`, `calt=0` | Table Diff KPIs, Column Profile stats |
| **Panel Title** | `15px / 20px` | `Inter` + `IBM Plex Sans SC` `600` | `-0.2px` | Drawer/Sheet headers, Column Profile title, Palette input |
| **UI Body / Nav** | `13px / 18px` | `Inter` + `IBM Plex Sans SC` `400`/`500`/`600` | `0px`, `tnum=1`, `cv05=1` | TopBar, Sidebar, Buttons, Grid text cells, Column names |
| **Code & Metrics** | `13px` (`13.5px` SQL) / `22px` | `JetBrains Mono` `500` (metrics) / `400` (IDs/SQL) | `calt=0` | Numeric cells, IDs, dates, SQL editor |
| **Caption / Meta** | `12px / 16px` | `IBM Plex Sans SC` `400`/`500` (CJK floor `>=12px`) | `0px` | Header captions, StatusBar, Chart labels, Subtitles |
| **Micro-Tag** | `11px / 14px` | `JetBrains Mono` `500` (Latin/Digits ONLY) | `+0.2px`, `calt=0` | `⌘K`, `ESC`, `NULL`, `VARCHAR`, `WINDOW`, Row indices |

### 4.2 Welcome Monograph Refresh (From Sterile Wireframe to Editorial Studio Launchpad)
- **Grounded Studio Canvas**: Render inside a crisp **`900px` centered Swiss Editorial Layout** sitting cleanly on the pure workspace plane (`bg_surface` `#FFFFFF` / `#111317` framed in `bg_chrome`—consistent with every active workspace mode, killing the barren beige ocean!).
- **Masthead**: Upgraded `36px` geometric BrandMark + `Aurry` (`26px SemiBold`) + concise single-line subtitle (`本地关系数据工作室 · 100% 离线 DuckDB 2.0 引擎`), balanced on the right by a clean workspace status badge (`demo_project.aurrydb · 9 张表`).
- **Left Column (`360px`)**:
  - **Sleek `160px` Drag-and-Drop Well** (`bg_subtle`, `1px` crisp dashed `border_control`, `radius: 10px`): clean `22px` tray glyph, `拖放数据文件或文件夹至此`, subtle `11px` mono format pills (`CSV` `Excel` `Parquet` `JSON` `SQLite` `DuckDB`), and an **integrated compact monochrome-ink CTA button (`+ 导入本地数据  ⌘I`, `180px` wide, centered inside the well!)** — killing the bloated `360px`-wide dark-navy wall button!
  - **Clean 4-Row Action Index** (`38px` rows, `1px border_hairline` dividers): `批量合并文件夹`, `从剪贴板粘贴建表`, `打开工程 (.aurrydb)`, `打开 SQL 工作台` with quiet `11px` mono keycaps.
- **Right Column (`1fr`, "工作区数据表 · 9")**:
  - Header with live search micro-input (when `> 6` tables) + quiet `表对比 →` link.
  - **Exact Row-Snap Viewport + Subtle Bottom Scroll Fade**: Size the scroll viewport to an exact integer multiple of `44px` rows (`7 × 44px = 308px`) with a delicate `18px` bottom gradient fade whenever scrollable—**permanently eliminating the half-sliced `orders_snapshot_b` row bug seen in `01` & `02`!**
  - Each row shows: clean `14px` monochrome table icon, `13px SemiBold` table name, inline `12px` muted `240 行 · 9 列` metadata, and crisp hover-revealed/quiet `分析 →`, `SQL`, `对比` triggers.

---

## 5. Top-Left Brand Logo Sovereignty, BrandMark Upgrade & Pipeline Ribbon Fix

### 5.1 Top-Left Logo Sovereignty & Zero-Jump TopBar (`44px`)
- **BrandMark owns `(0, 0)` Top-Left unconditionally across ALL 4 modes!**
- **Proposed Left-to-Right TopBar Anatomy (`44px`, `bg_chrome`, `1px border_hairline` bottom)**:
  - **Left Zone (`stretch = 1`)**: `[14px] [BrandMark 22px] [7px] [Aurry 14px SemiBold] [10px] [1px×16px sep] [8px] [SidebarLeft ◫ (⌘B)] [6px] [workspace.aurrydb ⌄] [6px] [dirtyDot]`
    - Why this beats putting `[◫]` inside the sidebar: **Logo is sovereign at far top-left**, AND the sidebar toggle stays **100% stationary at one exact pixel coordinate** whether the catalog is open or collapsed (zero pointer chasing, zero mode-switch jump!).
  - **Center Zone (`Fixed, mathematically locked to W/2 ± 0.5px`)**: Sleek `30px` `AurrySegmentedControl` (`数据分析` | `SQL 工作台` | `表对比`) with flatter modern contrast (`bg_recessed` track + crisp `bg_elevated` thumb + `text_primary` SemiBold + Cobalt active icon).
  - **Right Zone (`stretch = 1`)**: `[stretch] [⌘K Search Pill 188×28] [8px] [+ 导入 Monochrome-Carbon CTA 28px] [8px] [1px×16px sep] [6px] [☾/☀ Theme 28×28] [4px] [SidebarRight ◫ (⌘\) 28×28] [12px]`
- **BrandMark Upgrade (`renderBrandMark`)**:
  - Replace the dated dark-slate/steel-blue caliper "A" with a **Timeless Monochrome Geometric Emblem**: matte `#111318` squircle (Light) / `#F2F4F8` squircle (Dark) containing a razor-sharp minimal geometric `A` prism crafted from two precision strokes + a single crisp **Precision Cobalt apex/fulcrum dot** (`#2563EB` / `#5E92FF`)—unmistakably modern, legible at `22px` and iconic at `36px`.

### 5.2 Fixing Crushed Pipeline Ribbon Chips (`06_nonmodal_drawer_light.png`)
- Enforce readable chip floors (`minW >= 88px` for active/editing chip, `>= 64px` for adjacent chips).
- **Adaptive Ribbon Compression when Step Drawer Opens**:
  1. Collapse the 4 right-side ribbon buttons (`下钻`, `图表`, `SQL`, `导出`) to crisp `26×26` **icon-only buttons** with tooltips whenever center pane width `< 760px` — instantly reclaiming **`+140px`**!
  2. Fold middle inactive step chips into one clean clickable overflow pill (`… 2 步`) so `[源表] › [… 2 步] › [● 1 筛选: amount ≥ 2,000] › [+ 步骤]` stays **100% legible without ever crushing to `• 1 筛…`**!

---

## 6. Explicit Stances on All 10 Collective Decision Items (Ready for Phase 2 Debate)

| # | Decision Item | `vis-editorial` Concrete Stance & Non-Negotiable Principle |
| :-: | :--- | :--- |
| **D1** | **Color System & Theme Direction (Light & Dark)** | **Champion *"Optical Porcelain & Carbon Ink"***: `#F6F7F9`/`#FFFFFF` Light & `#0B0C0F`/`#111317` Dark + **monochrome Carbon/Porcelain primary CTAs** + surgical **Precision Cobalt** (`#2563EB` / `#5E92FF`) strictly for data & focus. Hard veto on yellowed beige `#F1F0EC`, muddy `#141413`, and heavy 2005 navy `#1D4E89`. |
| **D2** | **Zero-Colored-Stripe Craft Law** | **100% Zero Tolerance**: eradicate all **14** `2px`–`4px` colored stripes/rails/underlines across headers, diff cells, KPI strips, sidebar, command palette, filter groups, tabs, toasts, banners, and import wizard. Replace with tonal elevation, soft pill tabs, monochrome `1px` structural spines, and clean semantic icons/badges. |
| **D3** | **Top-Left Logo Sovereignty & Sidebar Toggle** | **BrandMark + `Aurry` unconditionally owns `(14px, center)` top-left** across all 4 modes; upgrade BrandMark to monochrome squircle + Cobalt fulcrum geometric `A`. Place stationary `[SidebarLeft ◫]` immediately after a `1px` divider (`[Logo][Aurry] \| [◫] [Workspace ⌄]`) for zero-jump toggle ergonomics. |
| **D4** | **Shell, Surface Elevation & Framing** | Keep the calm `6px` architectural folio framing, unify border contrast (`border_hairline` `#E6E8EE` / `#232732` — drop harsh dark header bottom borders), flatten 3D button/segmented gradients into crisp matte solid fills with `1px` calibrated micro-borders. |
| **D5** | **Typography Scale & Welcome Monograph** | Lock Stack C (`Inter` + `IBM Plex Sans SC` + `JetBrains Mono`) into a crisp 7-tier scale (`12px` CJK floor, `13px Medium` mono metrics vs `12.5px Regular text_secondary` IDs/dates). Refresh Welcome into a centered `900px` Editorial Launchpad with integrated compact CTA inside the drop well and integer-snapped table rows + scroll fade (zero half-sliced rows!). |
| **D6** | **Data Grid, Headers & Micro-Distributions** | `34px` row height, `14px` cell padding. Replace `22px` gray cell blocks with sleek **`2.5px` bottom-right micro-baseline bars**. In `64px` headers: **12 flat bars only** (kill spline-over-bars collision!), kill heavy gray bar on unique keys, add opaque-masked `[+N 列 →]` pill. Auto-switch to **`34px` compact headers** in Table Diff. |
| **D7** | **Charts, Column Profile, SQL EXPLAIN & Table Diff** | Charts: replace blue HTML links with tactile `26px` field pills + smooth continuous Cobalt bars (kill mean-cliff drop!) + collision-free mean rule. Profile: merge Histogram + Boxplot into **one unified X-aligned unit**, deduplicate clean banners, uniform quantile precision, smart extremes for 100%-unique columns. EXPLAIN: `5px` flame bars + baseline cardinality bars + clean table names. Diff: kill `4px` CompositionBar & left cell stripes; use elevated `48px` metric filter cards. |
| **D8** | **Pipeline Ribbon, Step Drawer & Floating Overlays** | Adaptive ribbon compression (icon-only right tools `<760px` + middle-step `… N 步` folding) so chips never crush to `1 筛…`. Monochrome `1px` filter tree spine + rounded formula preview without left stripe. Soft Pill Tabs in Command Palette, Inspector, and SQL bottom strip; Sonner-style icon toasts. |
| **D9** | **DuckDB × Qt 6 Reactive Architecture & Live UX** | Strongly endorse `arch-duckqt` on: **(a)** zero-flicker double-buffered `VirtualTableModel` transitions (keep previous rows dimmed slightly until new page arrives—never flash blank white!), **(b)** progressive non-blocking header profiling, **(c)** debounced live preview row-count delta & live grid preview inside the Step Drawer, and **(d)** ultra-subtle animated top hairline progress shimmer (`1.5px` neutral/cobalt sweep inside the existing header divider, never a clunky progress bar!) during long queries. |
| **D10** | **Scope Restraint & Human-Calibrated Acceptance Bar** | Zero new bloated features; 100% pure C++26 + Qt 6 + static DuckDB offline compliance. Replace inflated AI self-scoring with a **strict Blind Human-Judge Checklist**: (1) zero colored accent stripes verified by grep + screenshot audit, (2) logo at `(0,0)` on every screen, (3) zero clipped text/rows (`+N 列`, Welcome bottom row, crushed chips), (4) light & dark both read unmistakably as 2026 Stripe/Vercel/Observable craft. |
