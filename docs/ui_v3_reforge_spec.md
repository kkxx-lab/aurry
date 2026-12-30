# Aurry v3 — 10/10 UI/UX Master Reforge Blueprint

> **Document Status**: Authoritative Single Source of Truth (Synthesized by `master-critic` from `@master-tufte`, `@master-rams`, and `@master-ux`)  
> **Design Philosophy**: *Tactile Swiss Precision × Tufte Data-Ink Maximalism × Linear Spatial Ergonomics*  
> **Target Standard**: Every rebuilt screenshot across Light & Dark themes MUST score **≥ 9.5 / 10** on the Section 5 Ruthless Jury Rubric.  
> **Hard Constraints**: Pure C++26 + Qt 6 Widgets + DuckDB 2.0 · 100% Offline Air-Gapped · 100% Authentic Simplified Chinese · **ZERO** audit-specific terms/templates · **100%** feature & test contract preservation (`verify_constraints.sh`, `test_ui_grid`, `test_ui_studio`, `test_e2e_ui_smoke`).

---

## Executive Diagnosis: Why v2 Scored 1 / 10 (and How v3 Fixes Every Defect)

| v2 Failure Mode (Observed in `01`–`08`) | Root Cause | v3 Authoritative Reforge |
|---|---|---|
| **Data-Canvas Starvation (`01`, `02`, `08`)** | 4–5 simultaneous fixed panes (`232px` Catalog + `304px` Pipeline + dead `40px` `无维度层级` bar + `64px` header + `350px` Chart + `340px` internal Profile Drawer) crush Data Grid to **~23–35% viewport** (13 rows, 5.3 cols, clipped `budg`). | Collapsible Catalog (`⌘B`) & Unified 3-Tab Right Inspector (`⌘\`: `步骤 \| SQL \| 画像`) + `36px` Inline Pipeline Ribbon + **0px hidden-at-rest `DrillBar`** + **default-closed Chart (`⌘G`)** → Grid owns **75–85%** in Focus Mode (**24+ rows, 8–10+ cols**) and **≥ 64% height** when Chart opens. |
| **Cold SaaS Admin Palette & Tonal Whiplash (`01`, `02`, `08`)** | Generic Tailwind gray (`#F5F6F8`) + Bootstrap electric blue (`#3B5BDB` / `#5C7CFA`), navy-black dark mud (`#0D0F13`), harsh pitch-black `#18181B` buttons fighting saturated blue pills. | **Warm Alabaster & Mineral Ink (`宣纸石韵`)** Light + **Deep Smoked Obsidian (`徽墨星岩`)** Dark across 4 physical elevation planes + signature **Deep Mineral Petrol (`#155E75` / `#4BA8BE`)** accent (< 5% viewport area) + cohesive 6-step Editorial Chart palette. |
| **Unmistakable Stock-Qt Artifacts (`01`, `04`, `05`, `07`, `08`)** | Stock `QTabWidget` flat bars, broken QSS `border: 3px` solid-blob radio buttons, `QGroupBox` ERP frames, clunky `QSpinBox` boxes, white dead scrollbar corner (`QAbstractScrollArea::corner`), uncalibrated icon strokes, `UploadCloud` icon on an offline app. | Dedicated custom `QPainter` control suite (`src/ui/theme/aurry_controls.hpp/.cpp`): `AurrySegmentedControl`, `AurryTabBar`, `AurryToggleSwitch`, `AurryRadioCard`, `AurryFloatingSheet` 4-pass concentric soft shadow; 2× DPR painted checkboxes/radios; unified `28px` inputs; `6px` floating scrollbars; `IconId::LocalImport`. |
| **Header Chartjunk & Raw SQL Leaks (`01`, `05`, `08`)** | Uniform fake grey sticks on unique IDs (`order_no`), boxed type pills eating 48px, robotic `4 唯一` captions, heavy vertical gridlines + zebra stripes, raw `_diff_status` / `_changed_cols` / `旧__amount` / `新__amount` headers + clipped diff numbers (`3,1`, `4,7`). | Swiss `54px` `ProfileHeaderView` with **4 adaptive micro-visual encodings** (16-bin histogram / 100% stacked bar / completeness hairline / diff composition bar), borderless type dot, natural Chinese captions (`唯一键 · 219`, `4 类 · 华东 31%`), live in-place hover scrub + 1-click bin filter. Table Diff defaults to **合并对照 (`旧值 → 新值`)** with human headers (`状态`, `变更字段`, `amount`) and zero clipped digits. |
| **Garish Charts & 11-Widget Strip (`01`, `02`, `08`)** | Saturated gradient monolith bars, 38px grey dropdown wall (showing disabled `聚合` on Boxplot), 90°-rotated raw-English `amount (求和)` Y-axis label, zero analytical reference line. | Integrated `34px` editorial header + `⋯` overflow popover, flat matte Mineral Petrol bars with **spotlight hover dim (`32%`)**, **auto-horizontal ranked bars** for categoricals, **Burnished Ochre dashed Mean reference hairline**, horizontal unit subtitle, inline Boxplot legend (`◆ 均值 ━ 中位数 ▭ Q1–Q3`), and **0ms Chart ↔ Grid cross-brushing**. |
| **Dead Chrome & Noise (`03`–`07`)** | `选区: 未选中单元格` + loud blue `千分位` pill in Status Bar; triple-duplicated Diff summary; truncated `snapshot_q1_bas`; red `□ 停止` visible when idle; raw `/private/var/folders/...` path in Import Wizard; amnesia-blind Welcome screen. | Floating **Glass Selection HUD Pill** inside `DataGridView` (appears ONLY on ≥2 cells, click-to-copy); quiet `26px` Status Bar (`AurryToggleSwitch` for `千分位`, hidden on Welcome); contextual `■ 停止`; auto-collapsed Catalog in Table Diff + 2-band zero-truncation bar; File Identity Bar + collapsible Schema Override in Import Wizard; context-aware Welcome table chips. |

---

## Section 1: Exact Color, Surface, Shadow & Typography Token Table

> **Judge Resolution**: `master-rams`'s 4-plane Warm Alabaster / Deep Smoked Obsidian / Deep Mineral Petrol pigment system is locked universally across ALL UI surfaces, headers, status indicators, and publication charts. No Bootstrap cobalt (`#3B5BDB` / `#5C7CFA`) or navy mud (`#0D0F13`) may survive anywhere in `src/ui/`.

### 1.1 Light Theme — "Warm Alabaster & Mineral Ink" (`宣纸石韵`, Default)

| Elevation / Role | `ThemePalette` Member | Hex / RGBA | Contrast / Usage Spec |
|---|---|---|---|
| Level -1 (Recessed) | `bg_recessed` | `#EAE8E2` | Segmented tracks, recessed keycaps (`⌘K`, `ESC`), switch OFF track, subtle count pills |
| Level 0 (Chrome) | `bg_canvas` (`bg_chrome`) | `#F5F4F0` | MainWindow shell, Top Bar (`44px`), Left Catalog, Right Inspector, Status Bar (`26px`) |
| Level 1 (Paper) | `bg_surface` | `#FFFFFF` | Data Grid uniform paper canvas (NO zebra stripes), Chart canvas, SQL Editor, active segmented thumb |
| Level 1b (Warm Tint) | `bg_subtle` | `#F9F8F5` | `ProfileHeaderView` band, Welcome canvas ground, KPI cards, recessed card wells |
| Level 2 (Elevated) | `bg_elevated` / `bg_popover` | `#FDFCFA` | Command Palette, Context Menus, Tooltips, Popovers, Dialog sheets (+ 4-pass soft shadow) |
| Hover / Pressed | `bg_hover` / `bg_pressed` | `#ECEAE4` / `#E3E0D8` | Unified warm stone interactive wash; grid row hover uses `bg_hover` at `55%` alpha |
| Selection Wash | `bg_selection` | `#E6F0F3` | Calm Mineral Petrol tint (`rgba(21,94,117,0.10)`); primary ink stays razor-sharp |
| Plane Seam | `border_hairline` | `#E8E6E0` | `1px` structural dividers between Chrome and Paper planes |
| Horizontal Grid Rule | `grid_line` | `#F1F0EB` | `1px` horizontal-only Data Grid row separator (`0px` vertical cell borders) |
| Control / Strong Rim | `border_control` / `border_strong` | `#DAD7CE` / `#C4C0B5` | Inputs & outline buttons (`control`); popovers, frozen spine, header bottom anchor (`strong`) |
| Specular Rim | `specular_top` | `rgba(255,255,255,0.85)` | `1px` inner top highlight on elevated thumbs & floating sheets |
| Ink Primary | `text_primary` | `#181816` | Warm Sumi charcoal (`17.8:1` on `#FFFFFF`) — headings, data cells, primary labels |
| Ink Secondary | `text_secondary` | `#57554F` | Graphite (`7.3:1`) — tabs, column metadata, secondary buttons, axis ticks |
| Ink Muted | `text_muted` | `#8C8981` | Warm Limestone (`3.5:1`) — row numbers, `NULL` tag text, captions, placeholders |
| Ink Faint | `text_faint` | `#B5B2AA` | Disabled text, hairline micro-glyphs, inactive timeline rail |
| **Signature Accent** | `accent` / `accent_hover` / `accent_subtle` | `#155E75` / `#0E4B5E` / `#E8F2F5` | Deep Mineral Petrol (`7.1:1` on `#FFFFFF`) — active tab underline, focus ring (`rgba(21,94,117,0.24)`), switch ON, chart focal bars |
| **Primary CTA** | `primary_bg` / `primary_hover` / `primary_fg` | `#1C1B18` / `#2E2C27` / `#FDFCFA` | Warm Sumi hardware CTA — **strictly max 1 primary verb button per screen** (`导入`, `运行`, `开始对比`, `开始导入`) |
| Semantic Added | `semantic_added` / `semantic_added_bg` | `#1E7A56` / `#EBF6F1` | Botanical Sage — Table Diff Added, live engine dot, copy confirmation toast |
| Semantic Changed | `semantic_changed` / `semantic_changed_bg` | `#B4620B` / `#FDF4E7` | Burnished Ochre — Table Diff Changed, join fanout warning, time-travel banner, mean reference line |
| Semantic Removed | `semantic_removed` / `semantic_removed_bg` | `#B83232` / `#FCEEEE` | Terracotta Carmine — Table Diff Removed, negative numbers, SQL error, active Stop button |
| Header Sparkline / Null | `sparkline_bar` / `sparkline_bar_hover` / `null_bar` | `#CFCBC2` / `#155E75` / `#C97A16` | Quiet warm stone header bars; hovered bar turns Mineral Petrol; null track amber |

### 1.2 Dark Theme — "Deep Smoked Obsidian" (`徽墨星岩`, Zero Navy Mud)

| Elevation / Role | `ThemePalette` Member | Hex / RGBA | Contrast / Usage Spec |
|---|---|---|---|
| Level -1 (Recessed) | `bg_recessed` | `#0D0E10` | Segmented tracks, sunken code wells, switch OFF track, keycaps |
| Level 0 (Chrome) | `bg_canvas` (`bg_chrome`) | `#131417` | MainWindow shell, Top Bar, Left Catalog, Right Inspector, Status Bar |
| Level 1 (Paper) | `bg_surface` | `#181A1F` | Data Grid uniform ground, Chart canvas, SQL Editor (+5 luminance separation from chrome) |
| Level 1b (Tint) | `bg_subtle` | `#1C1E24` | `ProfileHeaderView` band, Welcome ground, KPI cards, quiet wells |
| Level 2 (Control) | `bg_elevated` | `#22252C` | Active segmented thumb, elevated cards, inputs (`+1px specular_top`) |
| Level 3 (Popover) | `bg_popover` | `#262932` | Command Palette, Context Menus, Tooltips, Dialog sheets (`1px top highlight rgba(255,255,255,0.10)`) |
| Hover / Pressed | `bg_hover` / `bg_pressed` | `#2A2E37` / `#323742` | Smoked graphite lift; grid row hover uses `bg_hover` at `55%` alpha |
| Selection Wash | `bg_selection` | `#192F38` | Cool mineral glow (`rgba(75,168,190,0.18)`); zero retina glare |
| Plane Seam / Grid Rule | `border_hairline` / `grid_line` | `#23262E` / `#1F2128` | Plane boundaries / horizontal-only table hairlines |
| Control / Strong Rim | `border_control` / `border_strong` | `#2F333D` / `#404552` | Inputs, buttons, popover rims, frozen spine |
| Specular Rim | `specular_top` | `rgba(255,255,255,0.09)` | `1px` crisp top inner highlight on elevated surfaces (critical for dark depth) |
| Ink Primary | `text_primary` | `#F0EFEA` | Warm Alabaster ink (`15.1:1` on `#181A1F`) — never harsh `#FFFFFF` |
| Ink Secondary | `text_secondary` | `#A09E97` | Warm Ash (`6.9:1`) |
| Ink Muted / Faint | `text_muted` / `text_faint` | `#6E6C66` / `#4C4B47` | Row numbers, `NULL` tag text, disabled hints |
| **Signature Accent** | `accent` / `accent_hover` / `accent_subtle` | `#4BA8BE` / `#62BCD1` / `#172B33` | Luminous Mineral Petrol (`6.9:1` on `#181A1F`) |
| **Primary CTA** | `primary_bg` / `primary_hover` / `primary_fg` | `#EDEBE6` / `#F8F7F4` / `#141413` | Tactile warm alabaster hardware button |
| Semantic Added | `semantic_added` / `semantic_added_bg` | `#4AC492` / `#122820` | High-legibility dark botanical sage |
| Semantic Changed | `semantic_changed` / `semantic_changed_bg` | `#E6A23C` / `#2A2011` | Warm dark burnished ochre |
| Semantic Removed | `semantic_removed` / `semantic_removed_bg` | `#E86B6B` / `#2C1618` | Refined dark terracotta red |
| Header Sparkline / Null | `sparkline_bar` / `sparkline_bar_hover` / `null_bar` | `#3A3E47` / `#4BA8BE` / `#E6A23C` | Calm dark mineral bars |

### 1.3 Editorial Publication Chart Palette (`ThemePalette::chart_series`, 6-Step Colorblind-Safe)

| Index | Name | Light Hex | Dark Hex | Primary Chart Role |
|---|---|---|---|---|
| `0` | **Mineral Petrol** | `#155E75` | `#4BA8BE` | Default single-series Bar, Line, Boxplot fill/stroke, primary Scatter group |
| `1` | **Warm Terracotta** | `#C4633E` | `#D9825B` | Series 2 / Boxplot mean diamond (`◆`) accent |
| `2` | **Slate Indigo** | `#4B6382` | `#7B96B8` | Series 3 |
| `3` | **Botanical Sage** | `#3B7A62` | `#5DA88B` | Series 4 |
| `4` | **Burnished Ochre** | `#B8862D` | `#D4A54F` | Series 5 / **Dashed Mean Reference Hairline** (`alpha 185`) |
| `5` | **Plum Stone** | `#7A5573` | `#A67FA0` | Series 6 |

*Flat Matte Rule*: Bar fills are **100% flat matte** (ZERO cheap top-to-bottom linear gradients!). On hover, the focal element renders in `accent_hover` (`#0E4B5E` Light / `#62BCD1` Dark) while all non-hovered bars/boxes dim smoothly to **`32%` opacity** ("Spotlight Hover").

### 1.4 Shadow, Radius, Spacing & Typography Tokens

- **4-Pass Concentric `QPainter` Soft Shadow** (`paintFloatingSheetShadow` — ZERO `QGraphicsDropShadowEffect` clipping on macOS):
  - **Light Floating Sheet** (Command Palette, Dialogs, HUD Pill): 4 concentric rounded rects expanded by `+1/+3/+6/+10px` with vertical offsets `0/+1/+3/+6px` and alphas `18 / 12 / 7 / 4` of `#181816`.
  - **Dark Floating Sheet**: 4 passes expanded `+1/+3/+6/+10px` with alphas `65 / 42 / 24 / 12` of `#000000`, PLUS mandatory `1px` crisp rim (`border_strong`) and `1px` inner top specular edge (`specular_top`).
  - **Segmented Active Thumb Shadow**: Light: `(0, 1.5) alpha 16` + `(0, 0.5) alpha 24` + `0.5px` rim (`rgba(24,24,22,0.08)`). Dark: `(0, 1) alpha 45` + `1px` top `specular_top`.
- **Strict 4pt Spacing Scale**: `4 / 8 / 12 / 16 / 20 / 24 / 32 px` only.
- **Border Radius Scale**: Micro/keycaps `4px` · Standard controls/rows/buttons `6px` · Cards/segmented tracks `8px` · Floating sheets/drop-well `12px` · Switches/HUD pill `999px` (full capsule).
- **Typography Scale** (`PingFang SC`, `Hiragino Sans GB`, `SF Pro Text` for UI; `SF Mono`, `JetBrains Mono`, `Menlo` with `fixedPitch(true)` for tabular numerals & SQL):

| Token | Font & Weight | Pixel Size | Tracking / Line Height | Usage |
|---|---|---|---|---|
| `Display` | `PingFang SC` DemiBold (600) | `22px` | `-0.3px` / `28px` | Welcome Canvas Hero Heading |
| `KPI` | `SF Mono` DemiBold (600) | `20px` | `-0.4px` / `24px` | Table Diff KPI numbers, Column Profile hero numbers |
| `Title` | `PingFang SC` DemiBold (600) | `14px` | `0` / `20px` | Chart Title, Dialog Header, Column Profile Drawer title |
| `Body` | `PingFang SC` Regular (400) / Medium (500) | `13px` | `0` / `18px` | Catalog items, buttons, CJK prose |
| `Grid Text` | `PingFang SC` Regular (400) | `12.5px` | `0` / `30px` row | Data Grid Chinese / text cells |
| `Grid Mono` | **`SF Mono` Regular (400)** | **`12px`** | Tabular / `30px` row | **STRICTLY Normal (400) weight** so numerals & 18-digit codes optically match `12.5px PingFang SC Regular` without overpowering CJK text! |
| `Control` | `PingFang SC` Medium (500) | `12px` | `0` / `16px` | Header column titles, tabs, combos, ribbon chips, step titles |
| `Mono Code` | `SF Mono` Regular (400) | `12.5px` | `0` / `21px` | SQL Workbench editor & Inspector SQL preview |
| `Caption` | `PingFang SC` Regular/Medium | `11px` | `+0.1px` / `15px` | Catalog group titles, header Row 3 captions, chart subtitle, status bar |
| `Mono Micro` | `SF Mono` Medium (500) | `10.5px` | `0` / `14px` | Row numbers, catalog row counts, keycaps (`⌘K`), `NULL` tag |

---

## Section 2: Exact Spatial Architecture & Viewport Budget

### 2.1 Master Window Frame (1440×900 Reference)

```text
┌──────────────────────────────────────────────────────────────────────────────────────────┐
│ [◧] [▲] Aurry / 临时工作区 ▾   │ [ 数据分析 | SQL 工作台 | 表对比 ] │ [🔍 搜索… ⌘K] [+导入] [◨] [☾] │ 44px Top Bar (bg_chrome)
├───────────────┬────────────────────────────────────────────────────┬─────────────────────┤
│ 数据目录   ⟳  │ [⛁ orders_2025] ▸ [● 筛选] ▸ [● 派生] ▸ [+步骤] │ 下钻▾ 图表 导出 │ 36px PipelineRibbon
│               ├────────────────────────────────────────────────────┤                     │
│ 托管数据表  6 │ (DrillBar: 0px HIDDEN at rest; 34px ONLY when      │ [步骤(3)|SQL|画像]  │ 34px Tab Strip
│   orders  240 │  hierarchy / drill-through / time-travel active)   ├─────────────────────┤
│   dim_reg   4 ├────────────────────────────────────────────────────┤ ⛁ orders_2025  [+步骤]
│               │ order_no •编码 │ region •文本 │ amount •小数        │ 1 ● 筛选金额≥2,000  │ 46px compact rows
│ 分析工作表  1 │ ───────────── │ ████▓▓▓░░░  │ ▁▂▄▆█▇▅▃▂▁          │   amount ≥ 2,000    │ (hover actions!)
│ ● 2025订单 3步 │ 唯一键 · 219  │ 4 类·华东31% │ 2.0k – 6.3k         │ 2 ● 计算差额与占比   │
│               ├────────────────────────────────────────────────────┤   新增 2 列         │
│               │ 1  0002025...  华东           6,280.00             │ 3 ● 按金额降序排列   │
│               │ 2  0002025...  西南           6,265.70             │   amount ↓          │
│               │ ... (24+ rows when chart closed; 15+ when open)    │                     │
│               │                 ╭───────────────────────────────╮  │                     │
│               │                 │ 8格 · 求和 6,200.66 · 均值... │  │ (HUD Pill: ≥2 cells)│
│               ├─────────────────┴───────────────────────────────┴──┤                     │
│               │ (Optional Chart Pane: CLOSED by default; ≤36% H    │                     │
│               │  = 272px when opened via ⌘G / 图表 button)         │                     │
├───────────────┴────────────────────────────────────────────────────┴─────────────────────┤
│ ● 219 行 · 11 列 · 8.4 ms                                                   千分位 [○──] │ 26px Status Bar
└──────────────────────────────────────────────────────────────────────────────────────────┘
  ←  220px (⌘B) → ←────────────── 928px (or 1220px / 1440px) ────────→ ←─── 292px (⌘\) ───→
```

### 2.2 Locked Viewport Budget Matrix (1440×900)

| Mode / Layout State | Left Catalog (`⌘B`) | Right Inspector (`⌘\`) | Top Chrome (`Top+Ribbon+Drill`) | Status Bar | Chart (`⌘G`) | **Data Grid Area** | Visible Rows / Cols |
|---|---|---|---|---|---|---|---|
| **Analysis — Default Focus** (fresh sheet) | `220px` (Open) | `292px` (Open) | `44 + 36 + 0 = 80px` | `26px` | `0px` (Closed) | **`928 × 794px` (57% / 88% H)** | **24 rows · 8+ cols** |
| **Analysis — Ribbon Focus** (`⌘\` collapsed) | `220px` (Open) | `0px` (Collapsed) | `80px` | `26px` | `0px` (Closed) | **`1220 × 794px` (75% area)** | **24 rows · 10+ cols** |
| **Analysis — Full Zen** (`⌘B` + `⌘\`) | `0px` (Collapsed) | `0px` (Collapsed) | `80px` | `26px` | `0px` (Closed) | **`1440 × 794px` (88% area)** | **24 rows · 12+ cols** |
| **Analysis — With Chart Open** (`⌘G`) | `220px` (Open) | `292px` (Open) | `80px` | `26px` | **`272px` (34% H)** | **`928 × 521px` (66% H)** | **15–16 rows · 8+ cols** |
| **Analysis — Column Profile Inspect** | `220px` (Open) | `292px` (**Tab 2 `画像`**) | `80px` | `26px` | `0px` / `272px` | **NO 5th pane! Same `928px` width** | **Zero grid crush!** |
| **SQL Workbench** (`⌘2`) | `220px` (Open, toggleable) | `0px` (N/A) | `44 + 40 + 34 = 118px` | `26px` | N/A | Editor `45%` / Results+Explain `55%` | Generous code + results |
| **Table Diff** (`⌘3`) | **`0px` (Default Collapsed!)** | `0px` (N/A) | `44 + 76 + 64 = 184px` | `26px` | N/A | **`1440 × 690px` (Full width!)** | **20+ rows, ZERO clipping** |

### 2.3 Progressive Disclosure Rules (Non-Negotiable)

1. **Zero Dead Bars**: `DrillBar` MUST be **`setVisible(false)` (`0px` height)** whenever `!hasActiveHierarchy && !drillThroughActive && !timeTravelActive`. It expands smoothly to `34px` ONLY when one of those 3 states is active.
2. **Inline Pipeline Ribbon (`36px`, always visible on active sheet)**:
   - Left–Center: `[⛁ source]` `▸` `[● 筛选: amount ≥ 2,000]` `▸` `[● 派生: 2列]` `▸` `[● 排序: amount ↓]` `▸` `[+ 步骤]`.
   - Step chip (`24px` height, `radius 6px`, max `160px` width elided, full details in tooltip): `6px` step-kind dot + concise summary. Single-click = **Time-Travel**; Double-click = **Edit**; Right-click = context menu (`编辑 / 启用停用 / 从此步分支 / 上移 / 下移 / 删除`). If `> 5` steps overflow available width, fold middle steps into a clickable `[… +N 步]` menu chip while always keeping Source, Active Preview Step, and Last Step visible.
   - Right pinned cluster (separated by a `1px` `16px`-tall hairline): `下钻 ▾` (menu listing matching hierarchies + `管理维度层级…`, subtle Mineral Petrol dot ONLY when hierarchy attached — kills `无维度层级` combo!), `图表` toggle (`⌘G`), `导出` (`⌘E`).
3. **Unified 3-Tab Right Inspector (`292px`, `⌘\`) — Kills 5-Pane Pileup**:
   - Upgraded inside `PipelinePanel` with `AurryTabBar` (`34px` Underline variant): **`步骤 (N)` | `SQL` | `画像`** + right-aligned `24×24` collapse button (`⌘\`).
   - **Tab 0 (`步骤`)**: Compact `34px` source strip (`⛁ orders_2025` + compact `+ 添加步骤 ▾`) + ultra-compact **`46px` step rows** (down from `92px`, fitting 12+ steps without scrolling). Hover-revealed micro-actions (`↑ ↓ ✎ ⑂ 🗑`) are **100% hidden at rest** via `QEvent::Enter`/`Leave`.
   - **Tab 1 (`SQL`)**: Dedicated **100% vertical height (~720px)** CTE SQL viewer with syntax highlighting, `32px` header (`全部 N 步` / `截至第 k 步` scope tag + `复制` with `1.2s` `✓ 已复制` feedback + `转入 SQL 工作台`).
   - **Tab 2 (`画像`)**: Directly hosts `ColumnProfileDrawer` for the main Analysis `DataGridView` (`setExternalProfileHost(true)`). Clicking any column header's caption/info zone opens the Inspector (if collapsed), switches to Tab 2 (`画像`), and loads full column diagnostics — completely eliminating the 5th simultaneous pane! When no column is inspected yet, shows a calm empty state with clickable column pills for the active sheet.
4. **Collapsible Left Catalog (`220px`, `⌘B`)**:
   - Remembers open/collapsed preference per view mode (`Analysis`: default Open, `SQL`: default Open, `Table Diff`: **default Collapsed**).
   - **Hide empty zero-count sections** (`外部链接视图 0`, `维度层级 0`) when count is `0` UNLESS expanded or populated — wait: keep `托管数据表` and `分析工作表` always visible (even if 0, showing a quiet empty hint), and auto-collapse/mute `外部链接视图` & `维度层级` cleanly into compact 1-line collapsed headers when empty so there is zero empty section clutter!
   - Remove the redundant `DuckDB 2.0 本地离线引擎` + import button footer from the Left Catalog bottom (engine status belongs solely in the unified Status Bar).
   - Add hover-revealed `+` icon on each table/view item to create a new analysis sheet in 1 click.
5. **Global Shortcuts (Registered in `MainWindow` & Grouped in `⌘K`)**:
   - `⌘B` Toggle Left Catalog · `⌘\` Toggle Right Inspector · `⌘G` Toggle Chart · `⌘K` Command Palette · `⌘1 / ⌘2 / ⌘3` Switch Views · `⌘I` Import · `⌘E` Export · `⌘O` / `⌘S` / `⌘⇧S` Workspace · `⌘F` Find · `⌘⇧D` Theme Toggle · `⌘⏎` / `⌘⇧⏎` Run Current / All SQL · `Esc` Cancel Running Query / Dismiss Overlay.

---

## Section 3: Exact Engineering Ownership Split & Additive Header Contracts

To guarantee **zero file conflicts** and **zero broken builds/tests** when `reforge-grid` and `reforge-studio` work in parallel:

### 3.1 Strict File Ownership Matrix

| Agent | Exclusive Owned Paths (May Edit / Create) | Read-Only Dependencies | Forbidden |
|---|---|---|---|
| **`reforge-grid`** | `src/ui/theme/theme_manager.hpp/.cpp`<br>`src/ui/theme/aurry_icons.hpp`<br>`src/ui/theme/aurry_controls.hpp/.cpp` *(NEW)*<br>`src/ui/grid/*`<br>`src/ui/charts/*`<br>`tests/test_ui_grid.cpp`<br>`CMakeLists.txt` *(ONLY to add `aurry_controls.hpp/.cpp` to `aurry_ui_grid`)* | `src/core/*`, `docs/ui_v3_reforge_spec.md` | `src/ui/studio/*`, `src/app/*`, `tests/test_ui_studio.cpp`, `src/engine/*`, `src/pipeline/*`, `src/ingest/*` |
| **`reforge-studio`** | `src/ui/studio/*`<br>`src/app/main.cpp`<br>`tests/test_ui_studio.cpp` | `src/core/*`, `src/ui/theme/*`, `src/ui/grid/*`, `src/ui/charts/*`, `docs/ui_v3_reforge_spec.md` | `src/ui/theme/*`, `src/ui/grid/*`, `src/ui/charts/*`, `CMakeLists.txt`, `tests/test_ui_grid.cpp`, `tests/integration/*` |

> **Sequencing Note**: `reforge-grid` defines the new `aurry_controls.hpp` and additive header hooks in `aurry_ui_grid`. Because every single C++ signature below is **locked character-for-character**, `reforge-studio` can code directly against these exact signatures (and build/verify once `reforge-grid` lands `aurry_ui_grid`).

### 3.2 Locked C++ Additive Header Contracts (100% Backward Compatible)

#### A. `src/ui/theme/theme_manager.hpp` (Additive `ThemePalette` Fields)
Keep ALL 22 existing `ThemePalette` fields intact; append the following members at the end of `ThemePalette`:
```cpp
#include <array>

struct ThemePalette {
    // ... existing 22 fields unchanged ...
    QColor bg_chrome;      // Level 0 chrome (== bg_canvas)
    QColor bg_recessed;    // Level -1 recessed track/well
    QColor bg_elevated;    // Level 2 elevated thumb/card
    QColor bg_popover;     // Level 2/3 floating sheet/menu/tooltip
    QColor bg_pressed;     // Pressed interactive stone wash
    QColor border_control; // 1px input/button rim
    QColor grid_line;      // Horizontal-only Data Grid hairline
    QColor specular_top;   // 1px inner top highlight
    QColor text_faint;     // Disabled / micro-glyph ink
    QColor primary_bg;     // Warm Sumi (Light) / Alabaster (Dark) primary CTA fill
    QColor primary_hover;
    QColor primary_fg;
    std::array<QColor, 6> chart_series; // 6-step editorial palette
};
```
Also update `ThemeManager::monoFont(double pixelSize = 12.0, bool bold = false) const` default behavior to keep `QFont::Normal` (400) when `bold == false`.

#### B. `src/ui/theme/aurry_icons.hpp` (Additive `IconId` + Calibrated Strokes)
Keep ALL existing `IconId` enumerators (including `UploadCloud` so `test_ui_grid.cpp` continues compiling!) and append:
```cpp
    LocalImport,    // Offline local file tray + stacked rows (replaces UploadCloud on Welcome)
    SidebarLeft,    // Collapsible left catalog toggle (⌘B)
    SidebarRight,   // Collapsible right inspector toggle (⌘\)
    PanelBottom,    // Bottom chart pane toggle (⌘G)
    ArrowLeftRight, // Swap Left/Right tables in Table Diff
    History,        // Time-travel clock/branch glyph
    MoreHorizontal, // Clean ⋯ overflow menu trigger
    ShieldCheck     // Long-ID VARCHAR protection badge in Import Wizard
```
Fix stroke calibration in `renderIconPixmap`:
```cpp
// Explicit optical stroke width in 24x24 design space by logical pixel tier:
const double opticalStroke = (px <= 13) ? 1.95 : (px <= 16) ? 1.70 : 1.45;
```

#### C. `src/ui/theme/aurry_controls.hpp` & `.cpp` (NEW Custom `QPainter` Control Suite)
Registered in `CMakeLists.txt` under `aurry_ui_grid` (`AUTOMOC ON`). All controls automatically listen to `ThemeManager::themeChanged` and repaint smoothly:
```cpp
#pragma once
#include <QColor>
#include <QIcon>
#include <QString>
#include <QStringList>
#include <QWidget>
#include <optional>
#include <vector>
#include "ui/theme/aurry_icons.hpp"

class QPainter;
class QRectF;

namespace aurry::ui {

// 4-pass concentric QPainter soft ambient shadow + 1px outer rim + 1px inner top specular highlight
void paintFloatingSheet(QPainter& p, const QRectF& cardRect, qreal radius = 12.0,
                        bool drawBorder = true);

// Tactile recessed-track segmented control (macOS Sonoma dividers + lifted thumb + 160ms animation)
class AurrySegmentedControl : public QWidget {
    Q_OBJECT
public:
    struct Segment {
        QString label;
        std::optional<IconId> icon;
        QString tooltip;
    };
    explicit AurrySegmentedControl(QWidget* parent = nullptr);
    void setSegments(const std::vector<Segment>& segments);
    void setCurrentIndex(int index, bool animate = true);
    [[nodiscard]] int currentIndex() const noexcept { return currentIndex_; }
    void setCompact(bool compact); // false = 30px (TopBar), true = 26px (Chart/Diff)
    [[nodiscard]] QSize sizeHint() const override;
signals:
    void currentIndexChanged(int index);
    void segmentClicked(int index);
    // ... paintEvent, mousePressEvent, mouseMoveEvent, leaveEvent ...
};

// Sleek custom tab bar (Underline variant for Inspector/SQL bottom/Import; DocumentChrome for SQL top)
class AurryTabBar : public QWidget {
    Q_OBJECT
public:
    enum class Variant { Underline, DocumentChrome };
    struct TabItem {
        QString label;
        QString badgeText; // optional recessed SF Mono count pill (e.g. "3")
        bool closable = false;
    };
    explicit AurryTabBar(Variant variant = Variant::Underline, QWidget* parent = nullptr);
    void setTabs(const std::vector<TabItem>& tabs);
    int addTab(const QString& label, const QString& badge = {}, bool closable = false);
    void removeTab(int index);
    void setTabLabel(int index, const QString& label);
    void setTabBadge(int index, const QString& badge);
    void setCurrentIndex(int index, bool animate = true);
    [[nodiscard]] int currentIndex() const noexcept { return currentIndex_; }
    [[nodiscard]] int count() const noexcept { return static_cast<int>(tabs_.size()); }
    void setShowAddButton(bool show); // DocumentChrome inline '+' immediately after last tab
    [[nodiscard]] QSize sizeHint() const override;
signals:
    void currentChanged(int index);
    void tabCloseRequested(int index);
    void tabDoubleClicked(int index);
    void addTabRequested();
};

// Tactile 28x16px (or 32x18px) capsule toggle switch with integrated label
class AurryToggleSwitch : public QWidget {
    Q_OBJECT
public:
    explicit AurryToggleSwitch(const QString& label = {}, QWidget* parent = nullptr);
    void setText(const QString& label);
    void setChecked(bool checked, bool animate = true);
    [[nodiscard]] bool isChecked() const noexcept { return checked_; }
    void setCompact(bool compact); // true = 28x16px (StatusBar), false = 32x18px
    [[nodiscard]] QSize sizeHint() const override;
signals:
    void toggled(bool checked);
};

// Selectable bordered option card (kills QGroupBox + broken QSS radios in Import Wizard)
class AurryRadioCard : public QWidget {
    Q_OBJECT
public:
    AurryRadioCard(const QString& title, const QString& subtitle,
                   std::optional<IconId> icon = std::nullopt, QWidget* parent = nullptr);
    void setChecked(bool checked);
    [[nodiscard]] bool isChecked() const noexcept { return checked_; }
    void setSubtitle(const QString& subtitle);
    [[nodiscard]] QSize sizeHint() const override;
signals:
    void clicked();
    void toggled(bool checked);
};

} // namespace aurry::ui
```

#### D. `src/ui/grid/profile_header_view.hpp` (Additive Hooks)
- Update `static constexpr int kHeaderHeight = 54;` and `static constexpr int kProfileZoneTop = 24;`.
- Add:
  - `void setDiffMode(bool enabled, bool mergedMode = true);`
  - `void setCompactMode(bool compact);` *(optional 32px ultra-compact header)*
- Add signal:
  - `void sectionBinFilterClicked(int logicalIndex, int binIndex);` *(emitted on single-click of a histogram bar or categorical stacked-bar segment; clicking Row 3 caption or double-clicking header still emits `sectionProfileClicked(logicalIndex)` so `test_ui_grid` & Inspector Tab 2 keep working seamlessly!)*

#### E. `src/ui/grid/data_grid_view.hpp` (Additive Methods & Signals — All Default-Safe)
Keep every existing method and signal untouched; append:
```cpp
    // When true, column profile inspection routes to external Tabbed Inspector instead of internal drawer
    void setExternalProfileHost(bool external = false);
    [[nodiscard]] bool isExternalProfileHost() const;
    void inspectColumnProfile(const QString& columnName);

    // Table Diff presentation modes (merged "旧值 → 新值" default vs side-by-side "X · 基准 / X · 对比")
    void setDiffMergedMode(bool merged = true);
    [[nodiscard]] bool isDiffMergedMode() const;
    void setDiffOnlyChangedColumns(bool onlyChanged = false);

    // Optional subtle inline magnitude bars behind numeric values
    void setInlineDataBarsEnabled(bool enabled = false);

    // 0ms client-side cross-brushing highlight from ExploratoryChartWidget hover
    void setHoverHighlight(const QString& column, const QString& value, bool isNull = false);
    void clearHoverHighlight();

signals:
    void columnProfileLoading(const QString& columnName, const QString& typeLabel);
    void columnProfileLoaded(const aurry::ColumnFullProfile& profile);
    void columnProfileFailed(const QString& columnName, const QString& errorMessage);
```
*Note*: `DataGridView` MUST still emit `selectionStatsChanged(const aurry::SelectionStats&)` AND display its own floating glass `SelectionHudPill` overlay when `stats.cell_count >= 2` (positioned `14px` from bottom-right above scrollbar).

#### F. `src/ui/charts/exploratory_chart_widget.hpp` (Additive Signals & Controls)
Keep every existing method and signal untouched; append:
```cpp
    void setActiveFilterBadge(const QString& summary); // empty hides badge
    void setCloseButtonVisible(bool visible);          // true when docked inside Analysis sheet

signals:
    // 0ms live cross-brushing into DataGridView (empty column clears highlight)
    void hoverElementChanged(const QString& column, const QString& value, bool isNull);
    void clearChartFilterRequested();
    void closeChartRequested();
```

#### G. `src/ui/studio/` Additive Hooks (Zero Test Breakage)
- `MainWindow`: add `void setCatalogVisible(bool visible);`, `void setInspectorVisible(bool visible);`, `void setInspectorTab(int tabIndex);` (`0=步骤`, `1=SQL`, `2=画像`).
- `PipelinePanel`: upgrade internally into the 3-Tab Right Inspector; add `void setInspectorTab(int tabIndex);`, `[[nodiscard]] int currentInspectorTab() const;`, `[[nodiscard]] ColumnProfileDrawer* profileDrawer() const;`, signal `void collapseRequested();`. Keep `displayedStepCount()` and `previewSql()` 100% intact.
- `PipelineRibbon` (may live inside `src/ui/studio/pipeline_panel.hpp/.cpp` or `drill_bar.hpp/.cpp` so `reforge-studio` does NOT need to touch `CMakeLists.txt`!).
- `DrillBar`: add `[[nodiscard]] bool isContextActive() const;`. Keep `breadcrumbChipCount()`, `isDrillThroughActive()`, and all existing methods/signals 100% intact.
- `ImportWizard`: keep `previewRowCount()`, `schemaRowCount()`, `buildRequest()`, `setInitialPath()`, `setTargetName()`, `setImportMode()` 100% intact (keep `schemaTable_` populated internally even when its collapsible override section is collapsed by default!).

#### H. Required Unit Test Updates (`tests/test_ui_grid.cpp` only)
`reforge-grid` MUST update the 5 hardcoded v2 hex assertions in `tests/test_ui_grid.cpp` (lines 422–441) to match the locked v3 tokens:
- Light: `bg_canvas == "#F5F4F0"`, `bg_surface == "#FFFFFF"`, `accent == "#155E75"`
- Dark: `bg_canvas == "#131417"`, `accent == "#4BA8BE"`
And add unit assertions for `AurrySegmentedControl`, `AurryTabBar`, `AurryToggleSwitch`, `AurryRadioCard`, `setDiffMergedMode`, and `setHoverHighlight`.
Zero assertions in `tests/test_ui_studio.cpp` or `tests/integration/test_e2e_ui_smoke.cpp` need to be broken — every single one MUST pass unmodified!

---

## Section 4: View-by-View Pixel Specification

### 4.1 Unified Top Bar (`44px`, `bg_chrome`, `1px` bottom `border_hairline`)
- **Left Cluster** (`margin-left: 12px`, `spacing: 8px`):
  - `28×28` ghost icon button `IconId::SidebarLeft` (`⌘B`, active subtle wash when Catalog open).
  - `22×22` **Refined Mineral Prism Brand Mark** (`renderBrandMark(22, isDark)`): anodized Warm Obsidian (`#262522→#141413`) / Smoked Titanium (`#2B2E36→#1C1E24`) squircle housing a Warm Alabaster Silver (`#FAF9F5→#CFCBC2`) left facet + Luminous Mineral Petrol (`#6BC2D4→#155E75`) right facet + `1.6px` horizontal optical caliper cut.
  - `Aurry` (`14px` DemiBold `text_primary`) + muted `/` + clickable **Workspace Pill** (`临时工作区 ▾` + `6px` Burnished Ochre dirty dot when unsaved; clicking opens sleek popover menu with `保存工程 ⌘S`, `另存为… ⌘⇧S`, `打开工程… ⌘O` — eliminates redundant standalone `打开` & `保存` toolbar buttons!).
- **Center Cluster** (horizontally centered via balanced stretches):
  - `AurrySegmentedControl` (`30px` height): **`数据分析` | `SQL 工作台` | `表对比`** (with subtle `14px` icons).
- **Right Cluster** (`margin-right: 12px`, `spacing: 8px`):
  - Recessed search trigger pill (`184×28px`, `bg_surface` with `1px border_control`, `radius 6px`): `IconId::Search` + `搜索命令或表…` (`text_muted`) + right-aligned `20px` `bg_recessed` keycap `⌘K`.
  - Primary CTA button (`28px` height, `primary_bg` / `primary_fg`): **`+ 导入`** (`⌘I`) — the ONLY primary-filled button in the Top Bar!
  - `28×28` ghost icon button `IconId::SidebarRight` (`⌘\`, visible in Analysis mode only; subtle active wash when Inspector open).
  - `28×28` ghost icon button `IconId::Moon` / `IconId::Sun` (`⌘⇧D`).

### 4.2 Main Analysis View — Focus Mode & Inspector Modes (`01`, `02`, `08`)
- **Left Catalog (`220px`, `bg_chrome`, `1px` right `border_hairline`)**:
  - `36px` header: `数据目录` (`12px` DemiBold `text_secondary`) + right-aligned `24×24` ghost buttons `维度层级` & `刷新`.
  - Flat zero-box tree (`28px` row height, `radius 6px`, `4px 8px` margins):
    - Group headers (`11px` Medium `text_muted`) with right-aligned `SF Mono 10.5px` count. Empty `外部链接视图 (0)` & `维度层级 (0)` stay collapsed in minimal muted single-line style so they never create noisy vertical gaps.
    - Table/View rows: `14px` `Table`/`ExternalView` icon + name (`13px` `text_primary`) + right-aligned muted row count (`240行`) that morphs into a crisp `+` ("新建分析工作表") icon on row hover!
    - Active sheet row: `accent_subtle` fill + `accent` icon & text + right-aligned `3步` micro-pill.
  - **NO bottom footer bar** inside Catalog (deleted `DuckDB 2.0 本地离线引擎` duplicate strip!).
- **Center Canvas**:
  - **`36px` Inline Pipeline & Action Ribbon (`PipelineRibbon`)** on `bg_surface` (`1px` bottom `border_hairline`):
    - Left–Center: interactive horizontal step chips (`24px` height, `radius 6px`) connected by subtle `10px` right chevrons: `[⛁ orders_2025]` `▸` `[● 筛选: amount ≥ 2,000]` `▸` `[● 派生: 2列]` `▸` `[● 排序: amount ↓]` `▸` `[+ 步骤]`.
    - Active time-travel step chip gets `1.5px` `accent` ring + `accent_subtle` fill; steps after time-travel cutoff dim to `45%` opacity.
    - Right: `1px` hairline divider + `下钻 ▾` ghost menu button + `图表` ghost toggle (`accent_subtle` when Chart open) + `导出` ghost button.
  - **Contextual `DrillBar`** (`0px` hidden at rest; `34px` strip ONLY when active):
    - Hierarchy active: `bg_subtle` strip with hierarchy selector + interactive breadcrumb chips (`全部` `▸` `华东` `▸` `省份`) + `退出 ×`.
    - Drill-through active: `accent_subtle` strip with `明细穿透: …` + `返回汇总` + `另存为新工作表`.
    - Time-travel active: `semantic_changed_bg` strip with `时间旅行: 第 k 步 · …` + `从此步分支` + `回到末步`.
  - **Data Grid (`DataGridView`)**: Full remaining height (`794px` chart-closed / `≥ 521px` chart-open).
  - **Optional Exploratory Chart (`ExploratoryChartWidget`)**: Collapsed by default; when toggled open (`⌘G`), clamped to `272px` height (`≤ 36%`) separated by a `1px` splitter hairline.
- **Right 3-Tab Inspector (`292px`, `bg_chrome`, `1px` left `border_hairline`)**:
  - `34px` `AurryTabBar` (`Underline`): **`步骤` `[3]` | `SQL` | `画像`** + right collapse icon (`⌘\`).
  - **Tab 0 (`步骤`)**:
    - `38px` sub-header: clickable Source chip (`⛁ orders_2025`) + compact `+ 添加步骤 ▾` outline/primary button.
    - Compact **`46px` step cards** (`bg_surface`, `1px border_hairline`, `radius 8px`, `spacing 6px`, vertical `1.5px` timeline rail on left with `16px` step-number node colored by step category):
      - Line 1: `14px` painted checkbox + `6px` category dot + DemiBold `12px` title (single-line elided) + **hover-only** micro-actions (`↑ ↓ ✎ ⑂ 🗑`, completely invisible when mouse is outside card!).
      - Line 2: `11px` `text_secondary` 1-line summary (e.g., `amount ≥ 2,000` or `新增 2 列: 差额, 区域占比`).
      - Active preview card has `1.5px` `accent` border + `accent_subtle` tint.
  - **Tab 1 (`SQL`)**:
    - `32px` sub-header: scope pill (`全部 3 步` / `截至第 1 步`) + `复制` (turns emerald `✓ 已复制` for `1.2s`) + `SQL 工作台打开`.
    - Full-height borderless `QPlainTextEdit` (`bg_surface`, `12.5px SF Mono`, `21px` line height, refined DuckDB syntax palette harmonious with Mineral Petrol/Terracotta/Sage).
  - **Tab 2 (`画像` — `ColumnProfileDrawer`)**:
    - **Reforge `ColumnProfileDrawer` (`08` fix)**: Replace the 8 heavy boxed KPI tiles (where 4 boxes showed `0`) with:
      - Clean header: Column Name (`14px` DemiBold) + borderless type badge + `总行数` & `非空率` horizontal stacked bar (`6px` height, Botanical Sage + Ochre null portion).
      - **Compact 2×2 Primary Metric Grid** (`bg_surface`, `1px border_hairline`, `radius 8px`, `padding 10px 12px`): `总行数`, `唯一值 (唯一度%)`, `空值 (空值率%)`, `非空值` — with `SF Mono 16–18px DemiBold` numbers.
      - **Conditional Quality Strip** (1 clean horizontal row of micro-pills ONLY for non-zero anomaly counts: `空白 N` / `零值 N` / `负值 N`; if all 0, show single calm emerald line `✓ 无空白、零值或负值` instead of 3 empty `0` boxes!).
      - **Quantile & Range Bar** (for numeric/date): sleek painted IQR mini-boxplot graphic + clean tabular key-value table (`最小值`, `P05`, `P25`, `中位数`, `均值`, `P75`, `P95`, `最大值`, `标准差`) with `1px grid_line` horizontal rules.
      - **20-Bin Distribution Chart** (flat Mineral Petrol bars with hover tooltip) + **Clickable Top-20 Values** (horizontal proportion bar + count + 1-click filter trigger).

### 4.3 Data Grid, Swiss 54px `ProfileHeaderView` & Floating HUD (`01`, `02`, `08`)
- **Pure Paper Canvas**:
  - Background: uniform `bg_surface` (`#FFFFFF` Light / `#181A1F` Dark). **NO zebra stripes.**
  - Gridlines: `1px` horizontal `grid_line` (`#F1F0EB` Light / `#1F2128` Dark); **`0px` vertical cell borders**.
  - Row height: **`30px`** (`kRowHeight = 30`). Cell horizontal padding: **`12px`**.
  - Row number gutter (`verticalHeader`): shares exact `bg_surface` (NO dark gray stripe!), `10.5px SF Mono` `text_muted`, dynamic width (`42px` <10k / `52px` <1M / `64px` ≥1M), `1px` right `border_hairline`.
  - Frozen column divider: `1.5px` `border_strong` spine + `6px` linear gradient soft drop shadow (`rgba(0,0,0,0.09 → 0)` Light / `rgba(0,0,0,0.32 → 0)` Dark).
  - Scrollbar corner: `QAbstractScrollArea::corner { background: transparent; }` — **ZERO white dead square!**
- **Typography & Cell Values**:
  - Text cells: `PingFang SC 12.5px Regular` (`text_primary`), left-aligned.
  - Numeric/Date/Code cells: **`SF Mono 12px Regular (400)`** (`text_primary`), right-aligned (numbers) / left-aligned (codes & dates). Exact `0` / `0.00` rendered at `52%` alpha; negative numbers in `semantic_removed`; `NULL` rendered as borderless ultra-quiet `10px SF Mono` pill (`rgba(ink, 0.05)` fill, `48%` ink text — distinct from empty string `""`).
  - **0ms Cross-Brushing**: When `setHoverHighlight(col, val, isNull)` is active, rows matching `(col, val)` paint a soft `bg_selection` wash (`8%` Light / `14%` Dark) with `0ms` latency.
  - **Optional Inline Numeric Data Bars** (opt-in via header context menu): subtle right-anchored translucent Mineral Petrol magnitude bar (`alpha 16` Light / `alpha 26` Dark, `inset 4px 8px`, `radius 2px`).
- **Swiss 54px `ProfileHeaderView`** (`bg_subtle`, `1px` bottom `border_strong`, subtle `1px` right `border_hairline` inset `8px` top/bottom):
  - **Row 1 (`y: 4..22`, `18px`)**: Frozen pin (`10px`, if frozen) + Column Name (`12px` DemiBold `text_primary`; `accent` if sorted) + Sort chevron (`10px`, only when sorted) + **Borderless Type Micro-Glyph** (`4px` semantic dot + `10px` `text_muted` label: `编码`/`文本`/`整数`/`小数`/`日期`, NO grey pill box!).
  - **Row 2 (`y: 24..37`, `13px`) — 4 Adaptive Micro-Visual Encodings**:
    1. **Continuous Numeric / Date** (`!is_code_like && bins.size() >= 3`): Tight 16-bin flat histogram (`1px` gap, `1px` top radius, `1px` baseline, `sparkline_bar`; hovered bin = `accent`).
    2. **Low-Cardinality Categorical** (`!numeric && !is_code_like && distinct > 0 && distinct <= 8`): **100% Horizontal Stacked Micro-Strip** (`6px` height, centered `y: 28..34`, `radius 2px`, `1.5px` gaps between top-5 segments at stepped opacities `85%/62%/44%/28%/16%` of Mineral Slate/Petrol; hovered segment = `accent`).
    3. **Unique Key / Long Code** (`is_code_like || (distinct == non_null && non_null >= 10)`): **Zero fake sticks!** Clean `2.5px` full-width completeness bar (muted `accent` at `45%` alpha; shows `null_bar` gap only when `null_count > 0`).
    4. **Table Diff Status Column** (`_diff_status` in Diff mode): `6px` 4-color proportional composition strip (Added Sage / Changed Ochre / Removed Carmine / Unchanged Stone).
  - **Row 3 (`y: 38..51`, `13px`) — Authentic Chinese Captions + Live In-Place Scrub**:
    - Resting captions (kill `4 唯一`!):
      - Unique Key: `唯一键 · 219` (or `唯一键 · 1000万`)
      - Single value (`distinct == 1`): `单一值`
      - Low-card category (`<= 12`): `4 类` (or `4 类 · 华东 31%` when col width `>= 132px`)
      - High-card text (`> 12`): `86 项`
      - Numeric: formatted min–max span from bins (`2.0k – 6.3k`), fallback `219 值`
      - Date: span (`25/01 – 25/03`) or `90 天`
      - Prefix `空 8% · ` in `null_bar` color ONLY when `null_count > 0`.
    - **Live Scrub**: Hovering any histogram bin or categorical stacked segment **replaces Row 3 inline** in `accent` ink (e.g., `华东 · 64 行 (29%)` or `5.0k–5.5k · 18 行`).
    - **1-Click Filter**: Single-clicking a hovered bin emits `sectionBinFilterClicked` → `quickFilterRequested` (`Eq` for category, `Between` for numeric/date bin). Clicking Row 3 caption or double-clicking header emits `sectionProfileClicked` → opens Inspector Tab 2 (`画像`).
  - **Null Track (`y: 52..54`)**: `2px` bottom-edge `null_bar` indicator ONLY when `null_count > 0`.
- **Floating Glass Selection HUD Pill (`DataGridView` internal child overlay)**:
  - Completely **hidden** when `stats.cell_count < 2`.
  - Floats `14px` from bottom-right inside viewport (above horizontal scrollbar), `30px` height, `radius 15px`, translucent `bg_popover` (`alpha 240`), `paintFloatingSheet` soft shadow + `1px border_control`.
  - Numeric selection: `8 格 · 求和 6,200.66 · 均值 775.08 · 范围 1,250.50–1,646.45` (`SF Mono 11.5px`, formatted with thousand separators).
  - Text selection: `8 格 · 非空 8 · 去重 5`.
  - Clicking the pill copies the primary metric (sum for numeric, summary for text) to clipboard and briefly flashes emerald `✓ 已复制` for `1.2s`.

### 4.4 Publication-Grade Exploratory Chart (`ExploratoryChartWidget` — `01`, `02`, `08`)
- **Integrated `34px` Editorial Header** (`bg_surface`, **ZERO divider line** between header and plot!):
  - **Left**: Bold `13.5px` Title (`各省份订单金额分布`) + compact clickable encoding pills (`24px` height, `bg_subtle`, `1px border_hairline`, `radius 6px`): `[X: province ▾]` and `[Y: amount · 求和 ▾]` (**hide `聚合` completely when `type == Scatter || Boxplot`**!). If chart filter active, show clickable `accent` pill `[已筛选: 山东 ×]`.
  - **Right**: Compact `AurrySegmentedControl` (`26px` height: `柱状 | 折线 | 散点 | 箱线`) + `26×26` `⋯` popover button (`IconId::MoreHorizontal` housing `上限 Top-N`, `条形方向 自动/横向/纵向`, `均值参考线 开关`, `导出 2× PNG`) + optional `26×26` `×` close button (`closeChartRequested`).
  - **Horizontal Subtitle Line** (`11px` `text_muted`, directly beneath title): e.g., `按 amount 求和 · 共 8 项 · 均值 11.3万` (**completely eliminates 90°-rotated Y-axis labels like `amount (求和)`**!).
- **Plot Craft (`QPainter`)**:
  - **Smart Auto-Horizontal Ranked Bars**: When `ChartType::Bar` has categorical X AND (`n >= 6` OR max label width `> 52px` OR canvas height `< 280px`), automatically render **Horizontal Ranked Bars**:
    - Right-aligned `12px` Chinese category labels on left (zero elision, comfortable `64–92px` gutter).
    - `18–22px` flat matte Mineral Petrol bars (`radius 2px` right end), `1px` vertical zero-spine, 3–4 whisper-light dashed vertical gridlines (`alpha 22`).
    - Direct tabular value annotation (`11.8万`) right at bar tip (plus share `(13.1%)` on hover).
    - **Full-Row Hit Target** (from left label edge to right plot edge across bar's row band) for effortless Fitts's Law clicking & `test_ui_grid` compatibility!
  - **Analytical Mean Reference Hairline**: On Bar & Line charts, draw `1px` dashed Burnished Ochre hairline (`chart_series[4]`, `alpha 185`) at the arithmetic mean with crisp `10.5px` label `均值 11.3万` — makes subtle differences (e.g. `11.8万` vs `10.7万`) immediately readable!
  - **Spotlight Hover + 0ms Cross-Brushing**: Hovering item `i` draws item `i` in `accent_hover`, dims all other bars/boxes to `32%` opacity, shows a crisp `paintFloatingSheet` tooltip card, AND emits `hoverElementChanged(xCol, val, isNull)` to gently highlight matching rows in `DataGridView`.
  - **Boxplot Polish (`08`)**: Flat Mineral Petrol fill (`alpha 48` Light / `alpha 64` Dark) + `1.5px` Mineral Petrol outline + crisp `2px` median bar + Warm Terracotta diamond (`◆`) mean marker + top-right inline legend (`◆ 均值   ━ 中位数   ▭ Q1–Q3`).

### 4.5 Welcome Canvas — Light & Dark (`03_welcome_light.png` & Dark Equivalent)
- **Ground**: Calm `bg_subtle` (`#F9F8F5` Light / `#15171B` Dark) warm paper surface (zero stark sterile `#FFFFFF` void).
- **Optical Centering**: Vertically anchored at ~42% height, `max-width: 560px`, strict 4pt vertical rhythm:
  1. `44×44` **Mineral Prism Brand Mark** (`renderBrandMark(44, isDark)`) with subtle soft drop shadow.
  2. `Display` `22px` DemiBold `开始分析任意本地数据` + `13px` `text_secondary` `原生 DuckDB 2.0 列式引擎 · 100% 本地离线运行 · 非破坏性可视化步骤流水线`.
  3. **Tactile Drop-Well (`132px` height, `bg_surface`, `radius 12px`)**: Custom-painted `1.25px` fine dashed border (`border_strong`; shifts to solid `1.5px accent` + `accent_subtle` wash on drag-hover). Inside: `36×36` circular `bg_subtle` icon well with **`IconId::LocalImport`** (**DELETE `UploadCloud`!**) + `拖放本地数据文件或文件夹至此，或点击选择` + muted format caption `CSV · TSV · Excel (.xlsx) · Parquet · JSON · SQLite · DuckDB · .aurrydb`.
  4. **Uniform `32px`-Height Action Row** (`spacing: 10px`): 1 Primary Warm Sumi button (`导入数据 ⌘I`), 2 Outline buttons (`批量合并文件夹`, `打开工程`), 1 quiet Ghost link (`SQL 工作台`).
  5. **Context-Aware Quick-Start Table Shelf (ONLY when workspace already has relations!)**: Clean muted divider `快速打开工作区数据表` + wrap-flow row of up to 6 tactile clickable table chips (`bg_surface`, `1px border_control`, `radius 8px`, `32px` height: `Table` icon + `orders_2025` + muted `240行`) — 1 click opens a new analysis sheet immediately!
  6. **Recessed Keycap Footer**: `⌘K` `快速命令` · `⌘I` `导入数据` · `⌘E` `导出结果` · `⌘⇧D` `深浅外观` (each shortcut inside a `20px` `bg_recessed` `4px`-radius mono keycap).

### 4.6 SQL Workbench (`04_sql_workbench.png`)
- **Decluttered `40px` 3-Zone Toolbar** (`bg_surface`, `1px` bottom `border_hairline`):
  - **Left**: Primary Warm Sumi split button **`▶ 运行 ⌘⏎`** (with attached `▾` menu containing `运行全部 ⌘⇧⏎` and `执行选中`) + **Contextual `■ 停止`** (`variant="danger"`, **`setVisible(false)` when idle**; ONLY appears while a query is running!).
  - **Middle** (after `1px` hairline): quiet ghost buttons `格式化`, `执行计划`, and `参数 $` (shows subtle `accent` count badge ONLY when `$var` detected).
  - **Right**: quiet ghost buttons `存为视图`, `转零代码`, `导出`.
- **Editor Tabs (`34px` `AurryTabBar` — `DocumentChrome` Variant on `bg_chrome`)**:
  - Active tab lifts seamlessly into `bg_surface` (`top-radius 7px`, zero bottom seam); hover-revealed `×`; compact `24×24` **`+` button directly right of the last tab** (NO stranded right-edge button!).
- **SQL Editor (`SqlCodeEditor`)**:
  - Borderless `bg_surface`, `12.5px SF Mono`, `21px` line height, quiet `bg_subtle` line-number gutter with `1px` right `border_hairline`.
  - Editorial DuckDB syntax palette: Keywords Mineral Petrol DemiBold (`#155E75` / `#4BA8BE`), Functions Slate Indigo (`#4B6382` / `#7B96B8`), Strings Botanical Sage (`#1E7A56` / `#4AC492`), Numbers Warm Terracotta (`#C4633E` / `#D9825B`), `$params` Burnished Ochre (`#B4620B` / `#E6A23C`), Comments `text_muted` italic.
- **Bottom Pane (`45%` Editor / `55%` Results default)**:
  - `34px` `AurryTabBar` (`Underline`: `查询结果 | 执行计划 | 执行消息`) with right-aligned live tabular telemetry on the SAME strip (e.g., `4 行 · 3.4 ms` or `总耗时 3.48 ms · 热点 WINDOW 80.3%`) + `1-click` expand/restore icon.
  - **Reforged EXPLAIN ANALYZE Tree (`QTreeWidget` + custom delegate)**:
    - Clean up raw DuckDB noise in display column (`__internal_decompress_string(#0)` cleaned/truncated gracefully; human-friendly operator badges like `WINDOW`, `HASH_GROUP_BY`, `SEQ_SCAN`).
    - Visual indentation connectors + crisp `6px`-height horizontal proportional timing bars (`accent` for normal ops, `semantic_changed` Burnished Ochre for hotspot `>= 30%`, `semantic_removed` for `>= 70%`) with tabular right-aligned `%` and `ms`.

### 4.7 Table Diff View (`05_table_diff.png`)
- **Full-Width Spatial Liberation**: Left Catalog **auto-collapses on entering Table Diff** (restorable anytime via `⌘B`) → full `1440px` width!
- **Balanced 2-Band Header (Zero Truncation)**:
  - **Band 1 (`44px`, `bg_surface`)**: `基准表` `[snapshot_q1_base ▾]` (`minWidth 210px`) + `28×28` `[⇄]` swap button (`IconId::ArrowLeftRight`) + `对比表` `[snapshot_q1_revised ▾]` (`minWidth 210px`) + `主键: order_no ▾` + `对比列: 全部(4) ▾` + stretch + Primary Warm Sumi **`开始对比`**.
  - **Band 2 (`32px`, `bg_subtle`, `1px` top/bottom `border_hairline`)**: `容差 [0.0000]` (clean `24px` spinbox) · `忽略空白` · `忽略大小写` · stretch · `AurrySegmentedControl` (`24px`: **`合并对照 | 并排双列`**) · `仅看差异列` toggle · ghost `导出差异`.
- **Compact `58px` KPI Filter Cards** (`spacing: 10px`, `padding: 8px 12px`, `bg_surface`, `1px border_hairline`, `radius 8px`):
  - 5 cards: `总计行` (`accent`), `新增` (`semantic_added`), `删除` (`semantic_removed`), `变更` (`semantic_changed`), `一致` (`text_muted`).
  - Active filter card gets `1.5px` semantic border + subtle tinted ground; shows `20px SF Mono DemiBold` count + right-aligned muted `%` share (e.g., `24.1%`).
  - **Delete redundant `infoLabel_` summary line** once diff succeeds (eliminates triple-duplication! Only show inline banner on error or unrun empty state).
- **Human-Readable Diff Grid Rendering (Default: `合并对照` Merged Inline Diff)**:
  - Auto-freeze `状态` + `变更字段` + key column(s) (`order_no`).
  - Localized headers (preserving underlying `VirtualTableModel` column names for SQL & tests):
    - `_diff_status` → **`状态`** (`80px`, Row 2 shows 4-color composition strip, no type badge).
    - `_changed_cols` → **`变更字段`** (`120px`, no sparkline; cells render crisp `18px`-height `bg_recessed` micro-chips `[amount]` `[qty]` or faint `—`).
    - In **合并对照** mode: hide `新__X`, show single column headed **`X`** (ZERO `旧__`/`新__` prefix!). Delegate paints:
      - `一致`: clean value at `68%` ink opacity (so actual diffs pop!).
      - `新增`: reads `新__X`, Botanical Sage ink + `2px` sage left row accent bar.
      - `删除`: reads `旧__X`, muted Terracotta ink with subtle strikethrough + `2px` red left row accent bar.
      - `变更` (column IS changed): renders **`旧值`** (muted + strikethrough) ` → ` **`新值`** (DemiBold `semantic_changed` / primary ink) + compact tabular numeric delta **`+680.50`** (`semantic_added` / `semantic_removed`) when numeric and room permits!
      - `变更` (column NOT changed): clean neutral value, ZERO yellow clutter!
    - In **并排双列** mode: unhide `新__X`, headers render **`X · 基准`** and **`X · 对比`**.
  - Smart auto-width: measure merged diff string (`old + " → " + new + delta + 36px`, clamped `[120, 290]`) so **ZERO digits ever clip**!

### 4.8 Command Palette (`06_command_palette.png`)
- **Backdrop Scrim**: Subtle dimmed scrim (`rgba(15,14,12,0.22)` Light / `rgba(0,0,0,0.48)` Dark).
- **Floating Sheet (`600px` wide, max `440px` tall)**: `paintFloatingSheet(p, rect, 12.0)` (`bg_popover` + 4-pass soft shadow + `1px border_strong` + `1px specular_top`).
- **Search Bar (`46px`, `1px` bottom `border_hairline`)**: `16px` `IconId::Search` + borderless `14px` input (`搜索命令、数据表、分析工作表或视图…`) + sleek `20px` `bg_recessed` `ESC` keycap (`10.5px SF Mono`, NOT a giant 32px box!).
- **Grouped Results List**: Subtle `11px` category headers (`数据`, `视图`, `工程`, `外观`, `工作表`), `38px` crisp rows (`radius 6px`, `margin 2px 8px`), selected row uses calm `bg_hover` + `2px` left `accent` bar (NOT harsh heavy navy-blue rectangle!), right-aligned `20px` `bg_recessed` shortcut keycaps (`⌘I`, `⌘1`).
- **Slim `28px` Footer**: `text_muted` `11px` `共 N 项 · ↑↓ 选择 · ⏎ 执行`.

### 4.9 Import Wizard (`07_import_wizard.png`) & Step Editors (`step_editors.hpp`)
- **Import Wizard (`860×640px`, zero stock `QGroupBox`, zero raw `/private/var/folders/...` wall)**:
  - **Zone 1 (Header & File Identity)**:
    - `36px` `AurryTabBar` (`Underline`: `单文件导入 | 文件夹批量合并`).
    - **File Identity Bar** (`44px`, `bg_subtle`, `1px border_hairline`, `radius 8px`): `IconId::LocalImport` + DemiBold filename (`customer_transactions_2025.csv`) + subtle `bg_recessed` metadata pill (`CSV · UTF-8 (BOM) · 8 列`) + elided parent folder (`text_muted`, full path in tooltip) + outline `更换文件…` + ghost `刷新`. (Keep `filePathEdit_` hidden or synced internally so `setInitialPath()` works 100% identically!).
    - **Contextual Format Strip** (`32px`, hidden for Parquet/SQLite/DuckDB): compact `28px` `编码` + `分隔符` + `跳过行` + 2× HiDPI crisp checkboxes `首行为列名`, `自动保护长编码`.
  - **Zone 2 (Dominant Live Data Preview + Collapsible Schema Override)**:
    - Live Preview Table owns **≥ 65% middle height** (`bg_surface`, `1px border_hairline`, `radius 8px`, horizontal-only gridlines, clean 2-line headers: `列名` + muted type + `IconId::ShieldCheck` in Botanical Sage on auto-protected long-ID columns).
    - **Collapsible Schema Override Accordion** (`34px` collapsed bar on `bg_subtle`, `radius 8px`): `IconId::ShieldCheck` `列类型与长编码保护 · 已自动保护 3 列（交易流水号、证件编号、机构代码）` + right button `展开覆写 ▾`. Expanding reveals the clean borderless `schemaTable_` (always populated internally so `schemaRowCount()` returns exact `8` / `3` in tests!).
  - **Zone 3 (Storage Target — Zero `QGroupBox`!)**:
    - Two side-by-side **`AurryRadioCard`** cards (`托管入库 .aurrydb` — "写入单文件完全离线便携，原文件永不修改" | `外部零拷贝视图` — "秒开大文件，直接链接原路径不复制").
    - Clean single row: `目标名称` (`28px` `QLineEdit`) + crisp checkbox `覆盖同名表/视图`.
    - Clean `48px` footer (`1px` top `border_hairline`): quiet muted status (`预览就绪：8 列 · 6 行预览 · 已保护 3 列长编码`) + `取消` + Primary Warm Sumi **`开始导入`**.
- **8 Step Editors & Export Dialog**:
  - Automatically inherit ALL v3 `ThemeManager` QSS refinements (Warm Alabaster / Smoked Obsidian surfaces, `28px` controls, 2× HiDPI crisp checkboxes & radial dot radios, borderless inner tables, floating `6px` scrollbars, zero `QGroupBox` top-border cuts, Burnished Ochre join fanout preflight warning card).

### 4.10 Whisper-Quiet Unified Status Bar (`26px`, `bg_chrome`, `1px` top `border_hairline`)
- **Left**: `6px` Botanical Sage live dot (`semantic_added`) + `11px SF Mono` `text_secondary` telemetry:
  - Analysis / SQL / Diff: `219 行 · 11 列 · 8.4 ms`
  - Welcome: `DuckDB 2.0 本地离线引擎 · 就绪`
- **Right**:
  - **NEVER print `选区: 未选中单元格`!** (Selection aggregates live in `DataGridView`'s Floating Glass HUD Pill when `cell_count >= 2`.)
  - Clean compact **`AurryToggleSwitch`** (`28×16px`) labeled `千分位` (`11px` `text_secondary`) — **hidden on Welcome view**, NO electric-blue border pill!

---

## Section 5: Ruthless 10-Point Jury Rubric (Verification Gate ≥ 9.5 / 10)

Every rebuilt screenshot (`01`–`08` + Welcome Dark + Analysis Focus Chart-Closed + Analysis Inspector Collapsed) will be graded by `master-critic` on ALL 10 criteria below (`1.0` point each, max `10.0`). **Any view scoring `< 9.5` triggers an immediate mandatory fix-loop — NO exceptions!**

| # | Dimension | 1.0 / 1.0 (Perfect Pass) Criteria | Automatic Disqualifier (≤ 0.4) |
|---|---|---|---|
| **1** | **Data-Canvas Dominance** | Data Grid owns **≥ 70%** canvas in Focus Mode (`22+` visible rows) and **≥ 62% height** (`15+` rows) when Chart is open; ZERO clipped columns in default views; ZERO 5-pane pileup. | Grid squeezed to < 55% height, or clipped column headers like `budg`, or 4th/5th side pane colliding with Inspector. |
| **2** | **Color & Material Cohesion** | Authentic **Warm Alabaster (`#F5F4F0`/`#FFFFFF`)** Light & **Deep Smoked Obsidian (`#131417`/`#181A1F`)** Dark with clear 4-plane depth, **Deep Mineral Petrol (`#155E75`/`#4BA8BE`)** accent < 5% area, warm Sumi/Alabaster single Primary CTA. | Any leftover Bootstrap blue (`#3B5BDB`/`#5C7CFA`), cold navy dark mud, or competing black+blue primary buttons. |
| **3** | **Zero Stock-Qt Artifacts** | Custom `AurrySegmentedControl`, `AurryTabBar`, `AurryToggleSwitch`, `AurryRadioCard`, 2× DPR crisp checkboxes/radios, 4-pass soft shadows, `6px` scrollbars, transparent scrollbar corner. | ANY stock `QGroupBox` frame, blurry solid-circle radio button, white dead scrollbar corner, giant `ESC` box, or unstyled `QTabWidget`. |
| **4** | **Swiss Table & Header Craft** | `54px` `ProfileHeaderView` with 4 adaptive micro-encodings (no fake bars on unique IDs!), borderless type dots, authentic Chinese captions (zero `4 唯一`), uniform pure-paper grid (no zebra stripes, no vertical cell lines), `12px SF Mono Regular` optically balanced with `12.5px PingFang SC`. | Identical grey sticks on `order_no`, boxed `• 文本` pills, `4 唯一` captions, heavy vertical jail-bars, or mono numerals heavier than CJK text. |
| **5** | **Human-Friendly Table Diff** | Full-width layout (Catalog auto-collapsed), zero truncated table combos, compact 58px KPI cards (no duplicate text summary), localized headers (`状态`, `变更字段`, `amount`), clean `旧值 → 新值` merged inline diffs with ZERO clipped numbers. | ANY exposed `_diff_status`, `_changed_cols`, `旧__`, `新__`, truncated `snapshot_q1_bas`, triple summary duplication, or clipped digits (`3,1`). |
| **6** | **Publication-Grade Charts** | Integrated `34px` editorial header (no divider line, `聚合` hidden on Boxplot/Scatter), flat matte Mineral Petrol bars (zero cheap gradients), auto-horizontal ranked bars when categorical `n ≥ 6`, Burnished Ochre mean reference hairline, horizontal subtitle (no rotated Y-axis label), Boxplot micro-legend. | Saturated blue gradient bars, 11-widget grey strip, rotated `amount (求和)` Y-axis label, or missing reference line / Boxplot legend. |
| **7** | **Progressive Disclosure & Zero Dead Chrome** | `DrillBar` `0px` hidden at rest; Inline Pipeline Ribbon always clean; Step Inspector `46px` compact rows with hover-only actions; SQL `■ 停止` hidden when idle; Status Bar `26px` with zero `选区: 未选中单元格` and quiet `AurryToggleSwitch`. | Visible `无维度层级` bar at rest, `选区: 未选中单元格`, red `□ 停止` when idle, or 15+ permanent step action icons. |
| **8** | **Dialogs & Welcome Craft** | Welcome has `IconId::LocalImport` (NO cloud!), warm paper ground, quick-start workspace table chips, keycap footer. Command Palette has rim-lit shadow + subtle scrim + compact `ESC`. Import Wizard has File Identity Bar (NO `/private/var/folders/...`), dominant preview, collapsible schema override, `AurryRadioCard`s. | `UploadCloud` on offline app, raw temp path in Import Wizard, duplicate 8-row schema table crowding preview, or dark palette melting into background. |
| **9** | **Direct Manipulation Delight** | 1-click Header Sparkline bin filtering + live Row 3 scrub; Floating Glass Selection HUD Pill on ≥2 cells with click-to-copy; 0ms Chart ↔ Grid live cross-brushing; 1-click Inspector Tab 2 `画像` without grid crush. | Missing or broken direct manipulation hooks, or HUD pill overlapping scrollbars. |
| **10** | **100% Feature, Test & Compliance Integrity** | All 8 zero-code SQL primitives, drill-down/roll-up, SQL IDE + EXPLAIN, Table Diff, offline ingest/export, `.aurrydb` roundtrip, `ctest` 100% pass (`test_ui_grid`, `test_ui_studio`, `test_e2e_ui_smoke`), and `verify_constraints.sh` 100% pass (zero audit copy, zero network deps). | Any broken test, missing feature, audit-specific wording, or forbidden library dependency. |
