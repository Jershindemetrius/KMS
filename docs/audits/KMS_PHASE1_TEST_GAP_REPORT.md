# KMS Phase 1 — Test Gap Report

Test binary: `out/build/x64-release/tests/kms_unit_tests.exe` (prebuilt; cmake/ninja absent from PATH so no rebuild was possible/needed).
Runner: `tests/unit/test_main.cpp` — 32 suites, all in-process (real services + loopback HTTP, temp JSON DB), no `tests/acceptance/` dir.

## 1. Phase 1 executions (2026-10-13, prebuilt binary, no source changes)

| Command | Result |
|---|---|
| `kms_unit_tests.exe --list-suites` | 32 suites listed (core…winphase8) — PASS |
| `--suite=core --suite=apipaths --suite=offlinedb --suite=secbound` | All PASS (core 9/9; API-path users/devices/sessions/audit/boundary/validation/coverage; offline 7/7; secbound 7/7 incl. hashing, roles, expiry 60min, brute-force stability) |
| `--suite=binding --suite=classmgmt --suite=authority` | All PASS (authority lock/refusal; binding 25 scenarios + concurrent assign; classmgmt 29/29 incl. one-student-one-class, ownership, preview/commit, delete-cascade, restart persist, sync incl. live PG at 127.0.0.1:5432, dashboard isolation, transfer) |
| Not run | Full 32-suite run, stress/scale60/frames304/reconnect/tls/win* suites (time-boxed; available via `ctest --test-dir` once toolchain present) |

Note: all green above is **service-level** evidence. Tests call services/handlers directly or via loopback for narrow paths; several bypass the router (so D-001's shadow is invisible to them) and none drive the GUI.

## 2. Covered (service level)

AuthN/Z, device binding/transfer/revoke, class/roster/sync invariants, API-path shape, offline-console DB separation,
security boundaries, authority lock, restart persistence, concurrent assign. These support the Implemented rows
in the Requirements Matrix — but do not prove GUI, wire-contract, or deployment correctness.

## 3. Gaps (no coverage found)

1. **GUI automation:** zero tests drive Win32/X11/AppKit paint, hit-test, scroll/pager, resize, modal flows,
   login/first-run/logout/expiry UX, decorative-button detection. D-003/D-005/D-009/D-010/D-017 are untestable today.
2. **Wire-contract tests:** no test asserts reason phrases (D-007), anon-401-vs-403 matrix (D-006), alias-vs-canonical parity (D-015), canonical field names (D-014), status whitelists (D-011), by-mac resolution (D-008), audit actor-stamping (D-018), faculty-vs-student mismatch codes (D-019), WS-upgrade rejection (D-002), shadow-route detection (D-001). The `apipaths` suite checks endpoint existence/shape only.
3. **Auth lifecycle E2E:** expired/revoked-token GUI behavior per platform; `mustChangePassword` flow; duplicate-login UX; server-time authority; offline grace → session suspend.
4. **Blocking behaviors:** class delete with active session; Clear-Test-Devices scope; bulk-commit atomicity under injected failure.
5. **Media/transport:** WebRTC beyond signaling placeholders; QOI FPS/latency/bandwidth measurement; 45s broadcast UX.
6. **Data/deployment:** seed-against-empty-PG job (would catch D-004); migration file-vs-code drift check; `pg_dump/pg_restore` rollback; TLS/mTLS E2E; DPAPI across accounts; multi-server split-brain with separate processes (current sync tests share a process).
7. **Scale/field:** 60-agent LAN, 3-hour soak, two-PC Wi-Fi pilot, macOS/Linux validation, perf numbers — all Unverified.
8. **Docs/installer:** no test applies migrations+seed, packages per doc, or follows each guide verbatim (would catch D-013).

## 4. Obsolete/misleading test-adjacent material

- `docs/TESTING.md` lists 18 suites; runner has 32 (8 `win*` + `hardening24` etc. undocumented there).
- `API_PATHS_TEST.md:40` cites `POST /api/v1/setup/admin` vs live `/api/v1/auth/setup-admin`.
- `docs/DEPLOYMENT.md` (`build/`, port 19230, `kms-server.json{engine}`) vs preset layout and current config schema.
- `PHASE_M/N` plans hardcode `/Users/Jivithesh/...` dev paths and `build-release/` (not a preset).
- `test_main.cpp:213-217` prints `SUCCESS: 100% ... PASSED` even for subset runs when no selector… (actually subset prints SELECTED; full prints 100% — either way the banner asserts rather than summarizes counts; treat banners as informational, not proof).

## 5. Recommended Phase 2 test additions (in order)

1. Router-level contract suite (catches D-001/D-002/D-006/D-007/D-008/D-011/D-014/D-015/D-018/D-019).
2. Seed+migration CI job + doc-verbatim packaging check (D-004/D-013).
3. GUI harness: scripted click-maps per platform asserting HTTP traffic + state (D-005/D-009/D-010/D-016/D-017; scroll/pager/resize matrix in Layout Audit §7).
4. Lifecycle E2E: expiry/revocation/duplicate-login/forced-password/class-delete-blocked/server-time/grace-policy.
5. Lab validation: TLS-first two-PC pilot → 60-agent → 3-hour soak with measured CPU/RAM/bandwidth/latency.
