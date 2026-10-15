# KMS Phase 7 — Native GUI Layout, Responsiveness & Interaction Repair

Date: 2026-10-14. Scope: Windows native console only (`apps/kms-console/gui/`),
plus a portable shared-layout header also consumed by tests and Linux.
No UI framework change, no role-workflow redesign, no server/database
architecture change (zero server/database files touched).

## 1. Before → after

| Area | Before | After |
|---|---|---|
| Draw/hit-test geometry | Duplicated magic numbers per call site (tabs `165/185`, toolbar `{20,115,180,150}…`, focus-modal close/stream/buttons recomputed with 1–6px drift, devices pager inline in both places) | `GuiLayout.hpp` single-source rects: `ShellMetrics::tabRect/tabIndexAt`, `buttonRow/toolbarButtons/facultyGridActions`, `FocusModalLayout`, `pagerGeometry/hitPager`; every migrated hit-test consumes the drawn rect |
| Window sizing | No minimum; negative card/modal origins on small windows; dialogs centered on full screen, clipped on short screens | `WM_GETMINMAXINFO` 1024×640 (DPI-scaled); login card clamped into client area; dialogs fit to work area with height cap + real scrollbar (wheel/buttons/drag), Esc cancels |
| DPI/scaling | Entirely DPI-unaware (fixed-pixel fonts/coords, OS bitmap-stretch beyond 100%) | Per-Monitor-V2-ready plumbing: DPI queried per window, `WM_DPICHANGED` recreates scaled fonts + relayouts, all migrated geometry via `Dpi::px()` (pixel-identical at 96 DPI) |
| Lists/grids | Tables paged; grid paged; no scrolling anywhere on canvas | Unchanged model (pagination retained) + scrollable modal dialogs; min window keeps controls reachable |
| Long text | `TextOutW` overpainted neighbors; buttons/pills clipped silently | Ellipsis-bounded cells/buttons/pills (`drawCellText`, `DT_END_ELLIPSIS`) |
| Text encoding | ~195× lossy `wstring(s.begin(),s.end())` byte-widening (every non-ASCII name/email/room/error rendered as mojibake, e.g. `é` → `Ã©`) | Zero remaining: one correct UTF-8⇄UTF-16 codec (`W()`/`U()`), invalid input degrades to U+FFFD; Linux cuts use boundary-safe `truncateUtf8` |
| Keyboard | Canvas: mouse-only (keys forwarded to remote only); login EDITs lacked Tab stops and dialog-key handling | Tab/Shift+Tab/arrows + spatial nav + Enter/Space + Esc with a visible `DrawFocusRect` ring; actions fire the same handlers as clicks (stable IDs captured, never row indices); login/setup forms get `WS_TABSTOP` + `IsDialogMessage`; key repeat suppressed for UI and remote alike; Alt-chords never hijacked |
| Double activation | Modal OK guard (Phase 5) only | Plus: repeat-suppressed UI keys, disabled pager ends not offered to keyboard, disabled HWND buttons can't command |
| Paint cost | 3 remaining sync fetches/paint (`getAllClasses`, 2× `getMe`); frame decode per tile per paint | All three read worker caches; decoded-frame cache keyed by (device, timestamp), 40-entry bounded eviction; logout wipes it |

## 2. Changed files

- **NEW `apps/kms-console/gui/GuiLayout.hpp`** (~450 lines, header-only):
  `Rect` (+Win32 conversion), `Dpi` (+`GetDpiForWindow` query with
  fallback/clamp), `ShellMetrics` (header/tab-bar/status/logout/tab
  metrics), `MinWindow`, `buttonRow/hitButtonRow`, `TableGeometry/
  pagedTable`, `GridSpec/computeGrid/clampPage/gridTileRect`,
  `PagerRects/pagerGeometry/hitPager`, `DialogPlacement/
  fitCenteredDialog`, portable `Utf8ToWide/WideToUtf8/truncateUtf8`,
  `FocusItem/focusNext/focusPrev/focusSpatial`.
- `apps/kms-console/gui/NativeDesktopApp.hpp` — layout/DPI/focus
  members, `toolbarRow3/toolbarButtons/facultyGridActions/
  loginCardRect/focusModalLayout` decls, `KbAction/LastPager`,
  `kbAdd/kbAddPager/drawKbFocus/uiKeyDown/closeFocusModal`,
  `getDecodedFrame`, font lifecycle decls.
- `apps/kms-console/gui/NativeDesktopApp.cpp` — all migrations above;
  `drawListPager` unified onto `pagerGeometry` and records `LastPager`;
  `KmsModalWndProc/runKmsModalDialog` fit+scroll+Esc; main loop
  `IsDialogMessage` for logged-out forms.
- `apps/kms-console/gui/LinuxNativeApp.cpp` — include + 4
  boundary-safe truncations (timestamp cut left: provably ASCII).
- `tests/unit/test_phase7_layout.cpp` (NEW), `tests/CMakeLists.txt`,
  `tests/unit/test_main.cpp` — `phase7layout` suite.

Untouched by this phase (pre-existing working-tree edits, left alone):
`apps/kms-agent/src/AgentApplication.cpp`,
`apps/kms-console/api/KmsApiClient.cpp` (connect-timeout tuning),
`KMS_PHASE8_CONNECTIVITY_MONITORING_REPORT.md`.

## 3. Supported layout ranges (all covered by unit tests)

- Window sizes 800–1920px wide (min enforced 1024×640 @96 DPI, scaled
  above); tab rects tile without overlap and every drawn tab pixel
  hit-tests back to its index; content/status bars meet exactly.
- DPI 96/120/144/192: scaled metrics asserted (`165→248 @144`,
  symmetric negatives); shell identical to legacy constants at 96.
- Grid: columns clamp to 2…8, tiles always fit available width,
  `pageSize = cols × rows`, narrowest input still yields ≥120px tiles.
- Pager hidden on single/empty pages; disabled ends reject hits and are
  withheld from keyboard focus.
- Dialogs center when space allows, clamp to the work area otherwise
  (floors 320×200), never negative-origin.
- Tables slice pages identically in render and hit paths; empty vs.
  filtered-empty states distinct.

## 4. Test results

- `phase7layout`: 12/12 PASS — rect math, DPI scaling, shell/tabs
  (5 widths × 4 DPIs × draw/hit agreement), tables, grid, pager,
  modal fit, UTF-8 codec (ASCII/2-byte/3-byte/emoji-surrogates/
  stray/truncated/overlong), safe truncation, focus order + spatial
  nav, button rows.
- `core` suite: PASS (no regressions from shared-header inclusion).
- `kms-console` + `kms_unit_tests`: build clean, 0 errors; only the
  pre-existing `getenv` C4996 warning.
- Mouse-hit parity for every migrated surface was verified by
  construction (hit-test consumes the drawn rect object, not a copy)
  plus the agreement assertions in `testLayoutShellTabs/
  testLayoutPager/testLayoutButtonRows/testLayoutFocus`.

## 5. Validation honesty statement

No screenshots and no live runtime GUI inspection were performed:
this environment is headless (no display server for the Win32 GUI).
Visual validation therefore rests on (a) pixel-identity proofs at
96 DPI checked inline in code review (every migrated literal reproduces
its legacy value; the layout suite asserts the legacy constants), (b)
the headless unit suite above, and (c) clean builds. DPR-scaled
rendering (>100%), keyboard walkthrough, and short-screen dialog
scrolling still need eyes-on verification on real hardware.

## 6. Known limitations / follow-ups

1. Student tabs and secondary faculty tabs (Section/Students/Controls/
   Telemetry/Rules) keep raw-pixel geometry except fonts/text/codec;
   they are internally draw/hit-consistent but not yet DPI-migrated.
2. Table column x-offsets remain fixed (ellipsis prevents overpaint but
   narrow windows will clip trailing columns rather than reflow).
3. Modal scroll moves HWND children; combo-box dropdown popups and
   tooltips are unaffected (acceptable) — very tall forms remain
   paging-free by design.
4. `m_gridPageSource` and row-action lambdas rebuild every paint;
   `m_kbIndex` re-clamps (focus can jump to item 0 after a tab switch).
5. Linux X11 keyboard input still drops non-ASCII (`XLookupString`
   byte path) and core-font text has no shaping; macOS GUI untouched.
6. No-permission states rely on role tabs (non-admins never see admin
   surfaces); a denied-action toast for 403s on shared surfaces is
   future work.
7. `handleListPagerClick` (admin tabs) and `layout::hitPager`
   (devices) coexist; full convergence to one pager call is follow-up.
