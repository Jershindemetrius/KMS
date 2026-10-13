# KMS Phase 1 — Requirements Matrix

Source audit of `C:\Karunya\KITS\KMS` against README §§1–71, implementation code, and tests.
Classification: **Implemented** | **Partially Implemented** | **Missing** | **Defective** | **Unverified**.
"Unverified" = source exists but correctness cannot be confirmed without building/running the full GUI, LAN deployment, or physical lab.

## 1. Identity, Roles, Authorization

| # | Requirement (README) | Classification | Source evidence |
|---|---|---|---|
| R-01 | Admin/Faculty/Student roles | Implemented | `core/common/Types.hpp` `UserRole`; `ApiController.cpp` role checks per route; `NativeDesktopApp.hpp:32-55` role dashboards |
| R-02 | Server = sole authorization authority | Implemented | All mutations via `ApiController.cpp` + `AuthService`/`DeviceRegistryService`; console uses HTTP only (`testConsoleArchitectureBoundary`) |
| R-03 | Device-bound login (DEVICE_MISMATCH) | Implemented | `ApiController.cpp:223-353` device-binding checks; `testDeviceBindingAndAuthorization` 25 scenarios PASS (executed 2026-10-13) |
| R-04 | Faculty class ownership enforced | Implemented | `StreamSignalingService::authorizeStreamAccess`; `GET /classes/:id`, `GET .../students` ownership checks; classmgmt Tests 9/21 PASS |
| R-05 | Student cannot access other student's data/screen | Implemented | `authorizeStreamAccess` student own-device-only; classmgmt Tests 21/22 PASS |
| R-06 | One-student-one-active-class (409) | Implemented | `POST .../students` 409 `STUDENT_ALREADY_ASSIGNED`; classmgmt Tests 3/12/23/24 PASS |
| R-07 | Faculty multi-class allowed | Implemented | classmgmt Test 8 PASS |
| R-08 | Explicit student transfer | Implemented | `POST /students/:id/transfer`; classmgmt Test 23 PASS |
| R-09 | Duplicate-login control (409 ACTIVE_SESSION_EXISTS) | Partially Implemented | Server maps `ACTIVE_SESSION_EXISTS→409` (`ApiController.cpp:200-382`); no GUI handling observed; no E2E GUI test |
| R-10 | `mustChangePassword` enforcement | Missing | Parsed `KmsApiClient.cpp:717,741`, never checked in Win/Linux/Mac GUI; no forced-change flow (Defect KMS-D-012) |
| R-11 | Session expiry → forced re-login (Win/Linux) | Missing | `refreshDataFromServices:804-810` avoids 401, keeps stale grid; `FrameRefreshManager:326-331` labels 401 text only; only macOS clears auth (Defect KMS-D-005) |

## 2. Users, Classes, Rosters, Devices, Sessions

| # | Requirement | Classification | Evidence |
|---|---|---|---|
| R-12 | Admin CRUD faculty/students | Implemented | GUI `promptAdd/Edit/Delete*Modal` → `KmsApiClient::createUser/updateUser/deleteUser` → `POST/PUT/DELETE /users` (Admin-only 401/403/404) |
| R-13 | Class CRUD + faculty assign/remove | Implemented | `promptCreateClass/AssignFaculty/Edit/DeleteClassModal` → matching routes; classmgmt Tests 1-8 PASS |
| R-14 | Roster preview → commit (atomic) | Partially Implemented | BulkImport preview+commit exist and pass service tests (Tests 10/11); **route shadowed** — two registrations of `POST .../roster/import` (`ApiController.cpp:1391` vs `:2482`), later wins silently (Defect KMS-D-001) |
| R-15 | Class deletion cleans assignments | Implemented | Test 12 PASS (`Deleted class ... and cleared enrolled student assignments`) |
| R-16 | Class deletion blocked with active session | Unverified | README §19 requires block/archive; no source or test found confirming the check — `DELETE /classes/:id` handler needs targeted test |
| R-17 | Student disable revokes access | Implemented | `isActive`/`Disabled` → login 403; binding tests show disable→deny, enable→pass |
| R-18 | Device register → PendingApproval | Implemented | `POST /devices/register` new-device PendingApproval + token; agent auto-registers |
| R-19 | Device approve/reject/disable/enable/revoke/rotate | Implemented | Routes + `DeviceRegistryService:315-670`; login rejects Disabled/Revoked/Pending |
| R-20 | Device assign/transfer/unassign invalidates sessions | Implemented | `assign/transfer/unassign + invalidateUserSessions`; binding test PASS |
| R-21 | Exam session start/end + timing config | Partially Implemented | Routes + GUI `promptStartSession/ConfigureSectionTimingModal` exist; server-authoritative time, pause/cancel states, offline grace policy not evidenced in source |
| R-22 | Server-authoritative exam time | Unverified | No `serverTime` field traced in session responses; client clock trust not disproven |
| R-23 | Bulk CSV import users/faculty/students | Implemented | `POST /users/import`, `/import/faculty-csv|students-csv`; `testBulkCsvImport` PASS |
| R-24 | Audit logging (actor/action/target/result) | Partially Implemented | `AuditService`, `POST /audit/events`, Admin audit tab (limit 50); **audit POST trusts caller-supplied actor fields** (Defect KMS-D-021); no password-leak check executed |

## 3. Monitoring Pipeline

| # | Requirement | Classification | Evidence |
|---|---|---|---|
| R-25 | Agent enroll → heartbeat (5s) → offline sweep (15s) | Implemented | `AgentConnectionManager:801-887`, `AgentHeartbeatService.cpp:49-82`, `DeviceRegistryService::updateHeartbeat/sweepOfflineDevices`; constants `Constants.hpp:21-24` |
| R-26 | Screen capture → QOI → HTTP upload → latest-frame cache → console grid/focus | Implemented | `WindowsScreenCapture`, `enqueueFrameForUpload`, `updateScreenFrame` (256MB/100-frame/60s cache), `GET .../screen`, `FrameRefreshManager` (focus 100ms/grid 600ms) |
| R-27 | Screen access authorization | Implemented | `authorizeStreamAccess` on screen/grid/input/clipboard/stream routes; negative tests PASS |
| R-28 | Remote lock/unlock/message/URL/power per-device + broadcast | Implemented | `queueCommand/queueBroadcastCommand/popPendingCommands`; agent executes via session/input/clipboard managers |
| R-29 | Live video (H.264/VP8/VP9 WebRTC media) | Missing | Only signaling placeholders (`/streams/:id/offer|answer|ice-candidate`); README §30 itself says QOI latest-frame "should not be described as full live-video" |
| R-30 | Faculty broadcast (desktop share) button | Defective | `promptBroadcastModal` is a MessageBox stating "not available in this build" (Defect KMS-D-009) |
| R-31 | Enforce-rules with configurable policy | Partially Implemented | `promptVeyonEnforceRules` hardcodes `PolicyModel{lockScreens=true,...}`; server `remote/enforce-rules` audit-only `policyUpdated:true`; student Rules tab shows static `PLANNED` strings |
| R-32 | Student hand-raise flow | Implemented | `POST /student/hand-raise`, `GET /hand-raises`, `POST .../lower`; faculty + student GUI wired |
| R-33 | LAN discovery as primary path | Partially Implemented | UDP beacon + `AgentDiscoveryService` exist; production agent path requires explicit `KMS_SERVER_HOST/PORT` (`AgentApplication.cpp:139-152` fatal otherwise) — README §27 "automatic should be normal path" not met |
| R-34 | Offline bounded grace policy | Unverified | Watchdog 15s fail-secure re-lock exists; server terminates/suspends session after grace — not traced |

## 4. Database

| # | Requirement | Classification | Evidence |
|---|---|---|---|
| R-35 | JSON dev persistence + atomic write + .bak recovery + audit journal | Implemented | `writeJsonToDiskSafely`, `loadFromDisk_locked`, `commitCandidateState_locked`; restart test PASS |
| R-36 | PostgreSQL authoritative backend + migrations + transactions | Partially Implemented | `PostgresClient` UPSERT/soft-delete, `BEGIN/advisory-lock/COMMIT/ROLLBACK`, migrations v1+v2; code-embedded DDL drifts from `migrations/*.sql`; seed file broken (Defects KMS-D-004, KMS-D-014b) |
| R-37 | Dual-representation consistency (user.assignedClassId ↔ class.enrolledStudentIds) | Implemented | Centralized service mutations; classmgmt Tests 12/24 verify dual clearing |
| R-38 | Sync snapshot (LWW revision/timestamp/tombstone) | Implemented | `POST|GET /sync/snapshot`; classmgmt Tests 15-20 PASS (incl. live PG connection during test) |
| R-39 | Production selection forbids JSON, requires TLS+PG password | Implemented | `ServerConfig::validate(production)` rejects JSON/`sslMode=disable`/empty password |
| R-40 | Backup/recovery procedure | Partially Implemented | JSON `.bak`/`.corrupt.<ms>`/`.migration.<ms>.bak` + PG `migrateFromJson/exportToJson`; bare-metal `pg_dump/pg_restore` guide exists but no automated test |

## 5. Security / Transport

| # | Requirement | Classification | Evidence |
|---|---|---|---|
| R-41 | PBKDF2 hashing + constant-time compares + DPAPI secrets | Implemented | `CryptoUtils`, `WindowsCredentialStore` (DPAPI machine→user fallback); secbound Tests 1/2/4 PASS |
| R-42 | TLS/HTTPS/WSS in production | Partially Implemented | `HttpServer` TLS (`TLS_server_method`, mTLS optional, cert/key checks); default `enableTls=false` so dev/test traffic is plaintext; WSS route exists but **unauthenticated** (Defect KMS-D-002) |
| R-43 | Structured errors | Partially Implemented | Codes like `DEVICE_*`, `STUDENT_ALREADY_ASSIGNED`, `ACTIVE_SESSION_EXISTS` exist; reason-phrase mapping wrong for 409/429/413/415/500 and anon 401/403 collapsed inconsistently (Defects KMS-D-006/007/022) |
| R-44 | Single authoritative API contract | Defective | Alias/shadow routes, field-name variants, divergent status whitelists (Defects KMS-D-001/006/008/011/014/015) |

## 6. Console UX / Layout

| # | Requirement | Classification | Evidence |
|---|---|---|---|
| R-45 | Login / first-run setup / logout / role tabs | Partially Implemented | Win full flow incl. first-run `setupAdmin`; Linux lacks first-run branch; Win/Linux lack expiry logout (Defects KMS-D-005/010) |
| R-46 | Admin device inventory table | Implemented | Devices tab with status/assignee + pagination |
| R-47 | Scrollable lists + pagination + resize-safe layout | Defective | No scrolling anywhere (`m_scrollOffsetY` declared, zero uses); pagination only on Win devices tab; fixed-coordinate hit-testing (Defect KMS-D-003; see Layout Audit) |
| R-48 | Student dashboard (own data only) | Partially Implemented | Session/hand-raise/profile live; Rules/Telemetry tabs static `PLANNED` text, zero click handlers (Defect KMS-D-017) |

## 7. Scale / Validation (all Unverified — not executed in Phase 1)

R-49 60-machine test, R-50 3-hour stability, R-51 real-LAN two-PC Wi-Fi, R-52 macOS/Linux validation,
R-53 network-failure injection, R-54 performance measurement. Unit coverage exists (`scale60`, stress suites)
but these are in-process simulations, not the README §§56-59 physical deployments.
