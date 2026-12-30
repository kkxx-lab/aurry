# AGENTS.md — Aurry Engineering & Stitch Loop Governance

**Aurry** is a 100% offline, air-gapped universal relational data analysis desktop application built with **pure C++26 (`-std=c++26`) + Qt 6.8 Widgets + static DuckDB 2.0.1 (`duckdb_static`)**.

---

## 1. Active Stitch Loop Priorities (Read First!)

Every PR and continuous improvement cycle MUST focus on solving the following 5 mandatory product & craft objectives using your own best aesthetic, UX, and architectural judgment:

1. **Ultra-Clean Top-Right Corner**:
   - Keep **ONLY the search entry (`⌘K` search box)** at the far top-right of the top bar.
   - Remove all other top-right controls (import button, theme toggle, sidebar toggle icons, etc.) so the top bar feels extraordinarily clean, calm, and uncluttered.
   - Relocate any essential actions (such as importing data or toggling side panels) with top-tier modern desktop aesthetics and ergonomics.
2. **Remove Dark Mode Completely**:
   - Delete Dark Mode and all theme-switching UI/code.
   - Pour 100% of visual craft into making the **single Light theme** museum-grade: high-craft, youthful, professional, modern, and restrained.
3. **Eliminate ALL Popups / Modals (Popups Deduct Score!)**:
   - Remove every modal dialog and popup overlay (including `CommandPalette`, `ImportWizard`, `ExportDialog`, `HierarchyEditorDialog`, and any blocking `QDialog` / `AurryDialogSheet`).
   - Replace them with seamless, non-popup in-window surfaces (full-canvas workspace views, inline expandable panels, docked drawers, or in-place controls) using the cleanest modern desktop UX architecture.
4. **Fix All Low-Level Qt Rendering & Layout Bugs**:
   - **Immediate P0 bug (`docs/bugs/qmenu_corner_bug.png`)**: `QMenu` and `QComboBox` dropdown popups currently show **4 opaque white square corners** peeking outside their rounded QSS border on macOS/Fusion because the popup window lacks `Qt::WA_TranslucentBackground` + `Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint` (or a properly painted translucent rounded popup container). Fix this cleanly across **every** menu and combo popup in the app.
   - Visually inspect all **55 generated UI operation screenshots** to eliminate any remaining corner artifacts, text truncation/ellipsis on short labels, clipping, double borders, misalignments, or awkward spacing.
5. **50+ Real UI & Operation Screenshots Every Iteration**:
   - Maintain and run the automated offscreen capture tool (`aurry_capture_matrix`) on every change so **55+ distinct real UI & interaction screenshots** (covering every page, open menus, open dropdowns, all 8 step drawers, all chart types, SQL states, Table Diff states, import/export flows, selection HUD, toasts, and narrow viewports) are generated and visually audited before opening or updating any PR.

---

## 2. Build, Test & 55-Shot Capture Commands

```bash
# Configure & build (Release, Ninja, C++26, static DuckDB 2.0.1)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build

# Full automated test suite (11/11 CTest must pass, 0 Qt QSS warnings)
ctest --test-dir build --output-on-failure

# Mandatory compliance & air-gap constraint audit (must exit 0)
bash tests/integration/verify_constraints.sh

# Capture 55+ real UI & operation screenshots + HTML contact sheet (index.html)
QT_QPA_PLATFORM=offscreen ./build/aurry_capture_matrix --out-dir artifacts/ui_shots
```

> Note: Keep `aurry_capture_matrix` compiling and producing **>= 50 real-operation screenshots** even as Dark Mode and modal popups are removed/refactored into seamless in-window surfaces (update capture steps to exercise the new non-popup flows).

---

## 3. Immutable Competition & Engineering Guardrails

1. **Zero Domain/Vertical Contamination**: Aurry is a **100% general-purpose universal relational data studio**. NEVER introduce any specific domain/audit matters, templates, presets, buzzwords, or fabricated domain datasets. `bash tests/integration/verify_constraints.sh` enforces this strictly.
2. **100% Offline Air-Gapped Stack**: Pure C++26 + Qt 6 Widgets + static DuckDB 2.0.1 (`parquet`, `json`, `icu`, `core_functions`, `autocomplete`). NEVER add Python, Qt WebEngine, Qt Network, `libcurl`, external network calls, or temporary PNG disk writes.
3. **Minimal Orthogonal Features**: Satisfy the widest range of relational data analysis needs with the fewest orthogonal primitives—never add bloated toolbars, redundant entry points, or decorative gimmicks.
4. **Zero Code / Runtime Defects**:
   - Zero compiler warnings under `-std=c++26 -Wall -Wextra -Wpedantic`.
   - Zero Qt QSS runtime warnings under `QT_QPA_PLATFORM=offscreen`.
   - Zero `QMessageBox`, `QInputDialog`, or bare `std::thread` in `src/ui/` (use `UiChannelScope` + `QueryExecutor`).
   - Zero colored-stripe edge decorations (`2–4px` colored left/top/bottom rails or underlines) on widgets.
   - Keep the Brand Logo (`BrandMark` + `Aurry`) pinned cleanly at the far top-left corner.
5. **Embedded Cross-Platform Assets**: Keep the embedded SIL OFL 1.1 font stack (`Inter`, `IBM Plex Sans SC`, `JetBrains Mono`) and embedded `:/aurry/i18n/qtbase_zh_CN.qm` intact, enforcing `>= 12px` CJK readability.
