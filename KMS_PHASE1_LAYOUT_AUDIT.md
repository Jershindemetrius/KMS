# KMS Phase 1 — Layout Audit

Scope: `apps/kms-console/gui/NativeDesktopApp.cpp/.hpp` (Win32 GDI), `LinuxNativeApp.cpp/.hpp` (X11),
`NativeDesktopApp_mac.mm` (AppKit). No shared layout core exists (`core/*`, `platform/*` have no GUI code).

## 1. Rendering model

All three platforms are immediate-mode fixed-coordinate painters: per-frame full-window repaint
(double-buffered `CreateCompatibleBitmap/BitBlt` on Win `:1469-1495`; X11 back-buffer pixmap; AppKit `drawRect:`).
Every control is a literal `RECT{x1,y1,x2,y2}` + `TextOutW/drawString` — e.g. login card
(`cardW=480`, fields at `cardX+35,cardY+100/168/220`, `onSize:669-684`), top nav (`topRc={0,0,width,54}`,
logout `{width-120,10,width-20,44}`), tabs (`tabW=165/185`, `tabRc={20+i*tabW,60,...}`),
admin tables (buttons `{20,115,180,150}`, columns at x=35/250/490/700/`width-300`/`width-180`,
`rowY+=36/40`), faculty toolbar (7 buttons `{20..1010,112..145}`), grid (`cols=10` fixed Win;
Linux adaptive 8/6/4; `tileW=(availW-gaps)/cols` clamped 90..180 Win), focus modal
(`modalW=min(width-60,1160)`, 16:9 letterboxed stream, 5 buttons at `modalX+20..870,modalH-55..-15`),
modal dialogs (`runKmsModalDialog` centered via `SM_CXSCREEN`, fields at literal x/y/w/h).

## 2. Hit-testing (mirrored coordinate math — brittle)

`onLButtonDown:1070-1462` (+`onLButtonUp/onRButtonDown/onMButtonDown/onCommand` for the real login BUTTON;
`normalizeToRemote:896`, `focusStreamRect:878`, `UiStationCard{cardRect,btnFocusRect,btnLockRect,btnMsgRect}`
`hpp:71-74`). Every button/row/tab is a manual range check duplicating the paint coordinates
(e.g. `:1086` logout, `:1099` modal ✕, `:1137-1167` modal buttons, `:1176-1202` tabs,
`:1206-1347` admin rows + device pager, `:1361-1422` faculty toolbar/cards, `:1428` hand-raise,
`:1353-1458` profile/hand buttons). Linux `handleMouseClick:1517+` and macOS `mouseDown/mouseUp`
(+`NSPointInRect` on stored `cardRect`) follow the same pattern. No child-window controls except
login edits; text truncation uses `DT_END_ELLIPSIS` so labels can shrink below their hit rects on
narrow windows/DPI — paint and hit-test can disagree.

## 3. Scrolling — absent (Critical, D-003)

- `m_scrollOffsetY` declared (`hpp:245`), **zero references** in `NativeDesktopApp.cpp` (verified by grep).
- No `WM_VSCROLL/WM_HSCROLL/SetScroll/ScrollWindow/ShowScrollBar` anywhere in `apps/kms-console` (verified).
- `onMouseWheel:997-1007` returns unless remote-takeover modal active (then forwards to agent);
  `WM_MOUSEHWHEEL:600` drops its delta. Linux wheel (`ButtonPress 4/5`) and macOS `scrollWheel:` likewise
  only forward takeover scroll, else ignore. No `NSScrollView`.
- Consequence: all `rowY+=36/40` table loops grow `tableH=40+N*36` past the status bar with no clip or
  scrollbar; faculty grid shrinks tiles to a 45px minimum then overflows; audit capped at 50/12 rows
  (API limit, not UI scroll). Linux grid `if(y+tileH>m_height-38)break` silently drops cards.

## 4. Pagination — one table only

Win devices tab: `m_devicePageIndex` (`hpp:247`), `pageSize=10`, `totalPages=(N+9)/10`, clamp, `startIdx`,
`prev {20..130}/info/next {450..550}` bar at `tableY+tableH+12`, reset on refresh (`:5721`).
Faculty/students/classes/audit/hands/students-tab: full-vector render, no pager, no limit/offset UI.
Linux/macOS: no pagination at all.

## 5. Resize behavior — partial

- Win: `WM_SIZE→onSize` stores size + invalidates; only login edits are `MoveWindow`-repositioned;
  authenticated layout recomputes from `width/height` each paint (anchors like `width-20` adapt, but
  fixed column x-positions and `tabW` do not reflow). No min-size, `WM_SIZING/MINMAXINFO`, DPI-changed handling.
  Initial 1360×860. Modal dialogs are fixed-size.
- Linux: `ConfigureNotify` resizes back-buffer; fixed 900×620 focus modal clips on small windows.
- macOS: `resizeSubviewsWithOldSize` repositions login fields only; canvas uses current size; no constraints.

## 6. Recommendations (no code changed in Phase 1)

1. Introduce per-tab `scrollOffsetY` + wheel/`WM_VSCROLL` + scrollbar, clip to content rect, and offset
   hit-test identically (fixes D-003; high regression risk — paint/hit-test must move together).
2. Extend the devices-tab pager pattern (or scroll) to every unbounded table; add API limit/offset.
3. Add min-window size, DPI-aware metrics, and responsive column/tab reflow; make focus modal scale, not clip.
4. Replace decorative buttons (Broadcast) and static tabs (Rules/Telemetry) per D-009/D-017 so layout
   matches capability.

## 7. Validation procedure

Seed 10/30/60 rows per table at 1360×860 and 1024×600 on each OS; assert every row reachable and clickable,
hit-test == paint rects, no overlap with status bar, resize preserves reachability. None of this was
executed in Phase 1 (requires running GUI — Unverified at pixel level).
