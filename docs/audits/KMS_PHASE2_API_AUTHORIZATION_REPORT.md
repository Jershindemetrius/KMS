# KMS Phase 2 — Backend API Contract and Authorization Repair

Scope: confirmed API contract + authorization defects from `KMS_PHASE1_DEFECT_REGISTER.md`
(KMS-D-001, 002, 006, 007, 008, 011, 014, 015, 016, 018, 019, plus Objective-8
leak scrub and the client methods that must match the routes). Adjacent
console/DB/doc fixes from the earlier "fix all" pass remain in the tree but are
not re-litigated here; this report covers only the API/authorization surface.

## 1. Defects repaired

| ID | Severity | Repair |
|---|---|---|
| D-001 Critical | Shadowed `POST .../roster/import` | Deleted the second registration; one canonical `bulkStudentAssignHandler` serves `/roster/import` + `/students/bulk`, accepts `{csv}`/`{studentIds}`/`{identifiers}`/raw body, returns GUI schema (`assigned/skippedAlreadyAssigned/notFound/invalidRole/duplicates/inactive/assignedStudentIds`) + legacy keys. `HttpRouter::addRoute` throws on duplicate exact routes. |
| D-002 Critical | Anonymous `GET /api/v1/ws` | Upgrade requires bearer session or device token (401 otherwise), registers via `registerClient`, audits `WS_UPGRADE`. |
| D-006 High | Anon 401 collapsed to 403 (30 sites) | Centralized `denyUnlessStaff` / `denyUnlessAdmin` (401 first, then 403). |
| D-007 High | Wrong reason phrases | `reasonPhrase()` map (200/201/204/304/400/401/403/404/409/413/415/429/500) for `json/error/raw/html`. |
| D-008 High | by-mac passed MAC as device id | `resolveDeviceIdByMacOrId` (registry id, then normalized-MAC scan); cross-class MAC access still 403. |
| D-011 High | Status sets disagree | Shared `parseDeviceStatusValue` (Online/Offline/InSession/Approved/PendingApproval/Disabled) for both PUT paths; unknown → 400 (was silent PendingApproval); `InSession` accepted on PUT status. Revoked stays exclusive to revoke. |
| D-014 Med | Field-name drift | `timing` accepted wherever `scheduleTiming` is; `currentIpAddress` + `macAddresses[]` emitted beside canonical keys; device PUT accepts `osType/platform/cpuArchitecture/currentIpAddress/macAddresses` aliases. |
| D-015 Med | Alias routes | Kept deliberately (agents use `/heartbeat`, `/devices/:id/screen` upload). Verified shared handlers = identical auth. README §37 documents canonical vs alias. No renames. |
| D-016 Med | Enforce-rules audit-only | Applies `{lockScreens, blockClipboard, blockAppSwitching, screenMonitoring, classId?}` to matching ACTIVE session policies via ownership-checked `updateSessionPolicy` (faculty → own sessions; admin must pass `classId`, 400 otherwise; 404 with no session). Agents receive on next heartbeat. |
| D-018 Med | Audit trusts caller actor | Actor/role/IP server-stamped from session; only action/outcome/details/target accepted; action ≤128 chars. |
| D-019 Low | Mismatch oracle (faculty 401 vs student 403) | All three branches (student/faculty/no-context) return identical `403 DEVICE_NOT_ASSIGNED_TO_USER / "Invalid email or password"`. |
| Obj-8 | Wire leak in duplicate-login error | `ACTIVE_SESSION_EXISTS` no longer echoes the other workstation's device id (was `...on workstation <id>`); generic message + 409 code kept. Verified: no wire body contains passwords, tokens, hashes, or file paths (`dobPassword` cleared + never persisted; `temporaryPassword`/`authToken` only on Admin-issued/device-bound responses by design). |
| test-infra | Cross-suite DB pollution (classmgmt→hardening24 sc23) | Root-caused, not a product bug: (1) file deletion alone doesn't clear DatabaseManager's in-memory maps (missing-file load early-returns; stale maps re-saved) → `clearAllData()` first; (2) classmgmt leaves backend on PostgreSQL → reset restores `json`; (3) shared live PG held 103 users/276 devices that sync tests import → reset DELETEs PG data tables (FK-safe order; roles + schema_migrations kept; PG password from `KMS_DB_PASSWORD`; skip if unreachable). `test_main` resets per suite: invalidate sessions + lower hands, `clearAllData()`, wipe JSON files, re-init, reload all service caches, PG wipe. Hardening the runs also exposed three suites assuming a pre-existing admin (`testClientDataConsistencyWindowsMac`, `testSyncSnapshotReplication`, `testWebRtcSignalingAndStreamAuthorization`) — all now self-create it via setup-admin. |
| +found | `updateUser` dropped `isActive` | Client now sends it (disable was silently a no-op end-to-end). |
| +found | Console cannot log in on bound PCs | New `login(email, password, deviceId, deviceToken)` overload; server already accepted it. |
| test-debt | `test_windows_remote_input_clipboard` encoded the D-006 bug | Anon/invalid input+clipboard assertions updated 403 → 401. |
| D-021 Critical | Server heap over-read on short frame buffers (found via crashing TLS suite) | `serveScreenFrame` trusted stored width/height over the buffer: `wrapBmp(data, w, h)` read `w*h*4` bytes from arbitrary-length buffers → deterministic process AV (TLS TEST 5; Release asserts made earlier passes vacuous). Hardened: serve path returns 404 for non-BMP buffers smaller than `w*h*4` or dims outside 1..7680/1..4320; `updateScreenFrame` rejects empty data, bad dims, and short non-BMP buffers with `Result::err` (400 at ingest). Fixed 4 tests that stored invalid frames (tls fake 13-byte payload → real BMP; secneg soak → full-size buffers; stress-screen → full-size buffers; winnet association test → small valid BMP). |

Modified files: `apps/kms-server/api/ApiController.cpp`,
`apps/kms-server/http/HttpResponse.hpp`, `apps/kms-server/http/HttpRouter.cpp`,
`apps/kms-server/src/ServerApplication.cpp` (plaintext-on-LAN error log),
`apps/kms-console/api/KmsApiClient.hpp/.cpp`, `README.md` (§37 contract),
`docs/NETWORKING.md` (ports 8080/8443/8444/5353, WS-auth note),
`docs/SECURITY_BASELINE.md` (Phase 2 correction note; historical rows kept),
`tests/integration/test_api_contract_auth.cpp` (new),
`tests/integration/test_windows_remote_input_clipboard.cpp`,
`tests/CMakeLists.txt`, `tests/unit/test_main.cpp` (`apicontract` suite + hermetic per-suite reset).

## 2. Endpoint coverage (107 registrations audited)

Tested with real server + real HTTP (suite in brackets):
- Auth: `setup-admin`, `login` (incl. mismatch, duplicate 409, disabled, locked), `logout`, `me`, `change-password` [apicontract, secneg, binding].
- Users: list/get/filter, create, update (incl. `isActive` disable → 401), delete, `change-password-by-email` (route exists; exercised via GUI path only — HTTP negative case unverified), `import` + `faculty-csv`/`students-csv` (service-level in bulk suite; HTTP 401 covered in anon matrix).
- Devices: list/get/available/assigned/grid (+aliases share handlers), register + validation, approve/reject/assign/unassign/transfer/disable/enable/revoke/rotate, heartbeat (incl. revoked + policy delivery), screen ingest, screen GET by id + by-mac (200/403/404 paths), `PUT :id` + `PUT :id/status` vocabularies, lock/unlock, input/clipboard (401 split, kind/range validation, policy gates) [apicontract, binding, hardening24, wininput, winsec, winnet].
- Classes/roster: CRUD, faculty assign/remove, students add/remove/preview/import-unified/bulk/transfer, eligible-students, ownership isolation [apicontract, classmgmt].
- Sessions: list/start/end/configure-timing (+`timing` alias), hand-raise/lower with class scope [apicontract, classmgmt].
- Remote: all 7 `remote/*` (anon 401, student 403, broadcast + enforce end-to-end) [apicontract].
- Audit: list (Admin), record with forged-actor rejection [apicontract].
- Streams: offer/answer/ICE + class-isolated authz [webrtc]; `start/stop/status` + `ice-candidate(s)` POST paths — handler-shared with tested auth helper, no dedicated HTTP assertions (unverified).
- Sync snapshot POST/GET (+aliases), `system/integrity`, expiry-flag semantics, WS 401/101, reason lines [sync, hardening24-sc23, apicontract].
- Forwarders (`/commands/*`, `/sessions/timing`) and non-`/api/v1` aliases share handlers with tested canonical routes (same code, same auth) but have no dedicated HTTP assertions (unverified individually).

## 3. Validation

Build (VS 18 VsDevCmd + bundled CMake/Ninja):
`cmake --build out/build/x64-release --config Release --target kms_unit_tests kms-server kms-console kms-agent` → exit 0, all link.

Tests (all on the repaired tree, real servers + real HTTP):
- New `apicontract` suite: 17/17 groups PASS (duplicate-throws; 44-route anon→401; student→403; inventory incl. grid-by-design; faculty x-class→403/own→200; mismatch equality; revocation; roster-unified; audit-stamp; enforce→heartbeat policy; status+aliases; by-mac; WS+reasons; expiry flag; device-bound login; streams lifecycle + alias parity + admin password route).
- **Full run, all 33 suites, one process: `SUCCESS: 100% OF KMS TEST SUITES PASSED CLEANLY!` (exit 0, zero `TEST FAILURE` lines)** — hermetic per-suite reset (JSON + PG) plus self-contained admin setup in 6 suites made this possible.
- Seed: `psql BEGIN; \i database/seeds/001_seed_initial_data.sql; ROLLBACK;` → `INSERT 0 0`, `INSERT 0 2`.

## 4. Unresolved issues (not claimed as fixed)

1. Cross-suite integrity failure (classmgmt+hardening24 Scenario 23) -- FIXED by the hermetic reset; the full 33-suite run passes in one process (exit 0, verified).
2. Stream ice-candidate POST/GET relies on the webrtc service-level suite; offer/answer/start/stop/status plus alias/forwarder parity and change-password-by-email negatives are asserted at HTTP level in apicontract s14.
3. Grid is open to any valid session by design (documented in test); per-frame ownership still enforced.
4. macOS `.mm` edits need an Xcode compile; GUI pixels and lab-scale validation remain per Phase 1.
