# KMS Phase 6 — Faculty Monitoring and Classroom Workflow Report

Date: 2026-10-14. Scope: the faculty monitoring workflow (§1) and the
eight device states (§2) plus the mandated repairs (§3). The Win32
console, the shared frame engine, and the server frame/command routes
were repaired in place; Linux/macOS received targeted parity fixes.
No continuous-video claim is made (see §5).

## 1. Workflow results (steps 1–10)

| # | Step | Result |
|---|---|---|
| 1 | Faculty logs in | Unchanged (Phase 4 async login); login seeds `m_authProfile` and resets grid picks |
| 2 | Only authorized classes/sessions load | `GET /classes` already faculty-scoped server-side; console adds `facultyOwnClasses()` identity match with full-cache fallback + new `phase6faculty` assertions |
| 3 | Select class + active session | New Class:/Session: picker modals listing only owned classes / live-or-ended sessions; ended sessions are unselectable; selection IDs are stable, never row indices |
| 4 | Assigned workstations load | `refreshDataAsync` fetches per-class rosters (faculty only, bounded) into `m_facultyRosterCache`; grid shows only devices bound to enrolled students; frame engine is fed scoped IDs only |
| 5 | Online state + freshness per tile | Eight-state pills from `frameStatus()` + online flag + capture capability (§2); timestamps/ages rendered; placeholders never pose as screenshots |
| 6 | Focused workstation view | Rewritten stream section: state-aware badge + outcome line, QOI/BMP(real `bfOffBits`)/exact-raw decode, honest empty states, local-screen fallback removed |
| 7 | Authorized remote action | Lock/unlock/input now share the screen-access rule for faculty (403 otherwise); takeover probe + capability gates kept |
| 8 | Actual outcome reported | Per-device outcomes (`recordDeviceOutcome`, 60 s window) on tiles + focus header; server answers `queued:true` with "applies on next heartbeat" wording — never "executed" on HTTP 200 alone |
| 9 | Connectivity without freezing | All grid/paint/click paths use caches + the bounded 6-worker engine; 20 post-modal sync refreshes were already async (Phase 5); faculty roster/hands/profile paint-path fetches eliminated |
| 10 | Session termination | `ensureFacultyGridSelection()` runs on every refresh: an ended/missing selection clears the pick, closes the focus view (access revoked), and posts an explicit notice banner |

## 2. Device states

`classifyTile()` (Win32) implements exactly the required vocabulary with
fixed priority access-denied → capture-failed → offline → capture-
unavailable → awaiting/refreshing → stale → live. Offline-with-frame
renders the last-known pixels **labeled** ("Offline — last frame Ns
ago"); every other non-live case renders dark-well state text. Linux
`drawScreenFrame` and the macOS tile map the same engine states to
text (Denied/Failed/Syncing/Awaiting) instead of "Live Monitor" /
"Live Feed Active".

## 3. Repairs

- **Layout-aware grid:** fixed `cols=10` replaced by
  `clamp(availW/230, 2, 8)` with a shared pager (`pageSize =
  cols×rowsPerPage`, overflow impossible); per-card Lock/Msg buttons got
  real geometry (previously zeroed rects with dead hit-test branches);
  label-strip geometry bug (`thumbH` vs shrunk height) fixed by
  construction; `m_gridPageSource` is shared by paint and hit-test.
- **Status filters + focus view:** All/Online/Attention filter
  (attention = offline/locked/denied/failed/stale/awaiting, evaluated on
  the cheap `frameStatus()` probe); focus modal exists and now closes on
  session end.
- **Bounded parallelism:** engine unchanged at 1 scheduler + 6 workers +
  120-slot queue; new `queueDepth()/inFlightCount()/cachedCount()`
  observability; test asserts `queueDepth ≤ 120` with 150 devices.
- **Stale requests:** generation guard now applies to **focus requests
  only** (grid thumbnails carry generation 0 and were previously
  discarded on every focus change, starving the grid).
- **Freshness rule unified:** `getCachedFrame`, `getAllCachedFrames`,
  and `frameStatus` all use timestamp-else-fetch-time; Live < 3 s,
  Stale ≥ 3 s (verified by test: Live after ingest, Stale after 3.5 s
  silence).
- **Confirmations:** Lock All / Unlock All now require YES/NO (power
  already double-confirms; message/URL/broadcast keep single confirm
  via their modals).
- **Server audit:** lock/unlock validate first, then audit the real
  outcome (`QUEUED` + `DEVICE_LOCK_DENIED`/`DEVICE_UNLOCK_DENIED`;
  SUCCESS-before-validation removed); input/clipboard/remote routes were
  already audited. Per-frame reads are deliberately **not** audited
  (1–2 fps × 60 devices would evict the 5000-entry log in minutes).
- **Server correctness:** single lock/unlock scoped to faculty's own
  classes/sessions (fleet-wide faculty lock closed); unknown device →
  404; screen GET serves the cached frame whenever one exists (Offline
  no longer suppresses fresh data; 404 only when empty); grid items
  carry `lastSeenMs` + `frameAgeMs` (-1 = never).

## 4. Tests (`phase6faculty`, all PASS, exit 0)

Real `ServerApplication` + real `KmsApiClient` + real
`FrameRefreshManager` (BMP frames ingested over device-token HTTP):

1. Ingest 200 / wrong-token 401 / fetch 200 + BMP body +
   `X-Frame-Timestamp` / `sinceMs` → 304 with empty body.
2. Foreign faculty 403 / anonymous 401 / unknown device 404 /
   empty frame 404-or-403 (never phantom 200).
3. Offline device serves its cached frame with timestamp (stale ≠ missing).
4. Lock: own 200, foreign 403, missing 404, anon 401; unlock restores.
5. Input queues 200; bad coords 400; foreign 403; heartbeat delivers
   `commands[]` once (second heartbeat clean); post-heartbeat device
   reads back Online (reconnect).
6. Grid `frameAgeMs ≥ 0` for the ingested device, `-1` for the
   never-ingested one.
7. Manager: queue ≤ 120 with 150 devices; Live delivery; Stale after
   3.5 s; deterministic stop.
8. Latency (methodology: `steady_clock` around `fetchScreenFrame`,
   loopback, plaintext HTTP, 320×180 BMP payload 230,454 B):
   **20× thumb mean 13.1 ms, p95 17.0 ms, max 17.0 ms** (assert p95 <
   2000 ms); **10× 304 mean 11.1 ms**, zero-byte bodies.

Regressions: `apicontract`, `phase4auth`, `phase5admin`, `classmgmt`,
`tls` — all PASS. `kms-console` + `kms_unit_tests` build with 0 errors
(pre-existing `getenv` C4996 warnings only).

## 5. Media-transport statement

There is **no continuous video** in this system and none is claimed.
What is implemented and tested: **periodic still-frame polling**
(focus ≈10 Hz scheduler, grid ≈1.6 Hz, 304-conditional, 6 bounded
workers) over plain HTTPS/HTTP, plus a WebRTC signaling API surface
whose transport was not exercised here. UI copy reflects this
("Receiving frames", "Stale frame", never "Live video" or frame rates).

## 6. Remaining gaps (deferred, not regressions)

1. Fleet-wide faculty broadcast actions (`lock-all`, `unlock-all`,
   `message`, `open-url`, `power`, `broadcast`) remain unscoped by
   class — now confirmation-gated and audited, but still lab-wide by
   design; per-class targeting is future work.
2. `GET /devices`, `/available`, `/assigned` list the fleet to any
   faculty (screen/input/frame paths are scoped; enumeration is not).
3. Grid `thumb=320x180` downsamples only exact 1280×720 raws; other
   sizes transfer full frames (bandwidth, not correctness).
4. Raw (non-BMP/QOI) uploads default to 1280×720 dimensions — mismatched
   raws are rejected at serve time (safe 404) rather than at ingest.
5. Linux/macOS consoles were edited but **cannot be compiled on this
   Windows machine** — they need a Linux/macOS build pass; Linux grid
   still shows the unscoped fleet and macOS tiles lack state pills.
6. Tile pixel copies per paint (`getCachedFrame`) are O(frame) each;
   a decoded-thumb cache would cut paint cost for 60-station grids.
7. `RemoteInputQueue` overflow still drops only `move` events; input
   failures surface only in dialogs, not in `m_deviceOutcomes`.
8. Session participant `deviceId` is `"unassigned-provisional"`, so
   session-scoped monitoring falls back to class scoping; true
   participant→device resolution awaits agent session join reporting.
