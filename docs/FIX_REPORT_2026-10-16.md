# KMS Fix Report — 2026-10-16 (Phases 1–8)

Branch: `feat/windows-fix`. All changes are code + regression tests; no
build-system or schema changes.

## What was fixed

### Phase 1 — Critical Bug Fixes
- `BulkImportService.cpp`: student CSV import reported the wrong error on
  upsert failure (used `createRes` instead of `updateRes`); fixed to surface
  the update error. MACs are now normalized via `core::normalizeMac`,
  invalid MACs fail validation loudly, and intra-batch duplicate MACs are
  rejected. Provisioned workstation devices are now bound to the imported
  student via `assignDeviceToUser` (previously orphaned as unbound rows).
- `AuthService.cpp` (BUG-009): the 24h sliding-window cap mixed
  `system_clock` epoch millis with `steady_clock` arithmetic, so the cap
  never fired. Sessions now carry a `createdSteady` timestamp and the cap is
  computed purely on the steady clock.
- `FrameRefreshManager.cpp`: 401 responses and unauthenticated scheduler
  pauses now also clear every `requestInFlight` flag (previously fetches
  starved after re-login until the grid list was rebuilt). 404-with-data no
  longer sticks forever (Offline after 5 consecutive 404s); transport errors
  (status 0) are debounced (3 consecutive or empty cache before Offline).
  `getCachedFrame`/`getAllCachedFrames` now preserve sticky `Error` state
  instead of masking it as LIVE, matching `frameStatus`.
- `QoiCodec.hpp`: truncated/corrupt QOI payloads returned a full-size buffer
  with a zero tail (the server's `decoded.size() != expected` guard could
  never fire). `decodeQoi` now returns empty + zero dims on truncation.
- `build_kms.bat`: configures the `x64-release` preset on clean checkouts
  before building (previously build-only, failed without `out/build`).
- `test_phase1_stability.cpp`: bare `min()` calls (Windows macro, suppressed
  by `NOMINMAX`) replaced with `(std::min)` — the test target did not
  compile on MSVC as committed.

### Phase 2 — Authentication and Security Hardening
- `GET /api/v1/devices/grid`: removed the any-device-token fallback — any
  fleet device token could enumerate the whole lab. Grid now requires an
  authenticated user session (role matrix unchanged: admin/faculty/student
  200, anonymous 401).
- `AuthService::updateUser`: password-hash or role changes now invalidate
  all of that user's sessions (previously only deactivation did, so admin
  `PUT /users/:id` password edits and demotions left live sessions behind).
- `StreamSignalingService::updateStreamMetrics`: added
  `requestingUserId`/`requestingRole` + `authorizeStreamAccess` like every
  other stream method (was the only unauthenticated entry point).

### Phase 4 — Screen Monitoring and Remote Control
- Heartbeat policy JSON now carries `screenMonitoringFps/Width/Height` and
  `remoteControl` (agent already parsed fps/dims; they were just never sent,
  so stale values survived session changes). Agent parses `remoteControl`.
- Agent now rejects queued `input` commands while an active lab policy
  denies remote control (defense in depth behind the existing server gate;
  ad-hoc input outside sessions still allowed).
- `DeviceRegistryService`: frame-alias LRU cap raised 100 → 1024 so a
  60-workstation lab (~8 aliases/device) no longer thrashes live aliases
  into repeated O(n) registry scans.
- Thumbnails: any 4-divisible capture size downsamples to quarter
  resolution (was 1280x720-only, everything else shipped full-res as
  `?thumb=`). BMP payloads still pass through untouched.
- `PUT unlock` preserves `InSession` status (manual unlock previously
  clobbered mid-exam membership; it now only queues the unlock command).

### Phase 5 — Examination and Lab Restrictions
- `POST /api/v1/remote/enforce-rules`: missing keys now default to
  `false` (an empty body no longer locks every matched session; consoles
  always send explicit values).
- `AgentPolicyWatchdog`: `getCurrentPolicy()` returns by value (was a
  reference outliving the mutex — data race with heartbeat merges).
  `watchdogLoop` snapshots policy under lock and re-affirms clipboard/app
  restrictions outside the mutex (was: held mutex across blocking
  `lockScreen`, starving heartbeats into false timeouts; re-affirmed only
  the screen lock).

### Phase 6 — GUI and User Experience
- Windows `handleListPagerClick` now hit-tests through the shared
  `layout::hitPager` model (was a literal re-implementation that could
  drift from draw bounds).
- Linux device pager Next button moved to the shared x 450–550 geometry
  (was drawn at 330 and hit-tested at 330–440, ~120px off from Windows).

### Regression tests added
- `test_core_types.cpp::testQoiTruncationRejected` (round-trip + 3
  truncation points + garbage input).
- `test_api_contract_auth.cpp`: device-token grid access → 401.
- `test_phase4_auth_workflow.cpp` §12b: admin PUT password edit → old
  session 401, re-login with restored password works.

## Deliberately deferred (require decisions, hardware, or staging)
- **Live video transport (Phase 7):** only signaling + HTTP frame polling
  exists; no RTP/SRTP/WebRTC media stack is linked. Needs a product
  decision (is 1–10 FPS polling sufficient?) before any implementation.
- **macOS capture** is a stub; **Linux Wayland** capture/input unsupported
  (X11/XTest only); credential store exists only on Windows (DPAPI).
  Linux/macOS callers must keep null-checking.
- **Enforce-rules** still cannot set fps/dims/process lists/`remoteControl`
  per call; `CommandTypes` enum stays advisory (server/agent use string
  actions with per-endpoint validation).
- **Production TLS** defaults off; enable via `KMS_SERVER_TLS=1` +
  `kms-certgen`. Device-token flows intentionally bypass the
  `mustChangePassword` gate (machine flows, not user sessions).
- **Validation staging:** interactive GUI on real display servers, 60-machine
  load, 3-hour stability, network-loss recovery, and the DOB initial-password
  policy question (KMS.docx vs generated temp passwords) all need lab time
  and an institutional answer respectively.

## Verification
- `cmake --build out/build/x64-release --target kms_unit_tests` (via
  vcvars64 environment) then `kms_unit_tests` full suite. PostgreSQL-gated
  suites need `KMS_TEST_DB_NAME=kms_test_db` +
  `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1` per `docs/PHASE1_TEST_REPORT.md`.
