# KMS Phase 1 — Frontend Workflow Audit

Master Win32 UI: `apps/kms-console/gui/NativeDesktopApp.cpp` (~5859 lines) + `.hpp`.
Linux: `gui/LinuxNativeApp.cpp`; macOS: `gui/NativeDesktopApp_mac.mm` + `gui/MacKmsApiClient.mm`.
API client: `api/KmsApiClient.hpp/.cpp` (~80 methods, Bearer token). Frame cache: `api/FrameRefreshManager.hpp/.cpp`.
Bootstrap: `src/ConsoleApplication.cpp`, `src/main.cpp`, `config/ConsoleConfig.*`.

## 1. Global flows

| User action | Controller/client | Server route | Service/auth/persistence |
|---|---|---|---|
| Launch console | `ConsoleApplication::run:186` → `initialize:104` (`setServerEndpoint:106`, `checkHealth:113`, auto-launch server `:115-142`, `FrameRefreshManager::start:153`) → `launchGui:165` | `GET /api/v1/health` | Open route; `requiresSetup` decides first-run |
| Login (Win BUTTON `IDC_BTN_LOGIN`) | `onCommand:700-704` → `performLogin:720-776` → `checkHealth:742` → `login:754` | `POST /api/v1/auth/login` | `AuthService::login` + device-binding checks; session stored; `m_userRole/m_authToken` set; `refreshDataFromServices:773` |
| First-run setup (Win only) | `performLogin:743-752` → `setupAdmin(email,email,pass,...)` if `health.requiresSetup` | `POST /api/v1/auth/setup-admin` | `hasAnyAdmin→403` else create; `HealthModel.requiresSetup` parsed `KmsApiClient.cpp:658` |
| Logout (all) | Win `performLogout:778-802` (+`recordEvent LOGOUT`, `clearFocusedDevice`, `logout()` POST, `clearAuth`, `showLoginControls(true)`); Linux `:559-575` (no server `logout()` call — token leaks server-side); Mac `performLogout:1065+` | `POST /api/v1/auth/logout` | Always 200 even anonymous; `AuthService::logout(token)` |
| Session expiry | Win/Linux: **none** (Defect D-005). macOS: `MacKmsApiClient.mm:180-194` 401→"Session expired"+`clearAuth` | any 401 | Server correct; clients mostly ignore |
| Change password | `promptChangePasswordModal:5244` → `changePassword`/`changePasswordByEmail` | `POST /api/v1/auth/change-password`, `POST /api/v1/users/change-password-by-email` (Admin-only) | `AuthService::changePassword/adminResetPassword`; `mustChangePassword` never enforced (D-012) |
| Server settings | `promptServerSettingsModal:5765` → Test (`checkHealth:5812-5819`) / Save (`setServerEndpoint:5843-5844`) | `GET /health` | `ConsoleConfig` file→env→CLI; TLS via `setTlsEnabled/CaPath/AllowSelfSigned` |

## 2. Administrator workflows

| GUI | Client method | Route | Auth/persist |
|---|---|---|---|
| + Add Faculty / Add Student | `createUser` | `POST /api/v1/users` | Admin-only; validates email/name/role, password strength or auto `Kms@<uuid>1!`; optional device/class bind; `saveUser` |
| Bulk import CSV | `importUsersCsv/importFacultyCsv` | `POST /api/v1/users/import`, `/import/faculty-csv|students-csv` | Admin-only; `BulkImportService::importUsersFromCsv` |
| Edit/Delete user | `updateUser/deleteUser` | `PUT|DELETE /api/v1/users/:id` | Admin-only; handles name/dept/regNo/MAC/IP/active/password/class/device + auto-provision |
| Create/Edit/Delete class | `createClass/updateClass/deleteClass` | `POST|PUT|DELETE /api/v1/classes[/:id]` | Admin/Faculty create/update; Admin-only delete; `saveClass/deleteClass` |
| Assign/remove faculty | `assignFacultyToClass/removeFacultyFromClass` | `POST|DELETE /api/v1/classes/:id/faculty` | Admin-only |
| Assign/remove student, bulk, transfer, roster preview/commit | `assignStudentToClass/removeStudentFromClass/bulkAssignStudents/transferStudent/previewRosterCsv/commitRosterCsv` | `POST /.../students`, `DELETE .../students/:sid`, `POST .../students/bulk`, `POST /students/:id/transfer`, `POST .../roster/preview`, `POST .../roster/import` | Admin/Faculty (transfer Admin-only); one-student-one-class 409; **import route shadowed** (D-001) |
| Register/Edit/Delete device; assign/unassign/transfer; approve/reject/disable/enable/revoke | `registerOrUpdateDevice/updateDevice/deleteDevice/assignDevice/unassignDevice/transferDevice/approveDevice/...` | `POST /devices/register`, `PUT /devices/:id`, `DELETE /devices/:id`, `POST /devices/:id/{assign,unassign,transfer,approve,reject,disable,enable,revoke}` | Mostly Admin-only; `saveDevice/deleteDevice` |
| Clear Test Devices | loop `deleteDevice` over offline | `DELETE /devices/:id` | Connected but dangerous (deletes ALL offline devices, no filter/confirm scope) |
| Audit tab | `fetchAuditLogs(50)` / `getRecentEvents(12)` | `GET /api/v1/audit?limit=` | Admin-only; fixed limit, no scroll (D-003) |

## 3. Faculty workflows

| GUI | Client | Route | Notes |
|---|---|---|---|
| Live grid + focus modal | `fetchScreenFrame` (via `FrameRefreshManager`: focus 100ms, grid 600ms, 6 workers; 401→`UNAUTHORIZED` label only) | `GET /devices/:id/screen`, `/by-mac/:mac/screen` | `authorizeStreamAccess`; **by-mac lookup suspect** (D-008) |
| Lock/Unlock all + single | `remoteLockAll/remoteUnlockAll/lockDevice/unlockDevice` | `POST /remote/lock-all|unlock-all`, `POST /devices/:id/lock|unlock` | Faculty/Admin; queues command + sets status |
| Takeover (mouse/key/scroll/text) | `sendInputAsync→RemoteInputQueue→sendRemote*` | `POST /devices/:id/input` (kind-validated, session `remoteControl==Allow`) | `normalizeToRemote` 0..10000 mapping verified |
| Message / URL / Power / Enforce | `remoteSendMessage/remoteOpenUrl/remotePowerAction/remoteEnforceRules` | `POST /remote/message|open-url|power|enforce-rules` | Connected; Broadcast button dead (D-009); Enforce hardcoded (D-016) |
| Timing configure / Start session | `configureActiveTiming/startSession` | `POST /sessions/configure-timing|/sessions/start` | Faculty/Admin + ownership |
| Hand-raises Lower/Resolve | `lowerHandRaise` inline + MessageBox on fail | `POST /hand-raises/:userId/lower` | Faculty own-class scoped |
| Students tab add/import | same as admin student create | same | Works but bypasses class-centric flow (README §16 prefers class roster path) |

## 4. Student workflows

| GUI | Client | Route | Notes |
|---|---|---|---|
| Active session view | `fetchSessions` + `student/active-session` (Mac; Win uses session list) | `GET /sessions`, `GET /student/active-session` | Any authenticated role |
| Raise/Lower hand | `setStudentHandRaised` → toggle | `POST /student/hand-raise` | Any role (server does not restrict to Student — acceptable, low risk) |
| Rules / Telemetry tabs | none | none | Static `PLANNED` text, zero handlers (D-017) |
| Profile change password | same as §1 | same | Works |

## 5. Decorative / disconnected / incomplete (summary)

1. **Broadcast** — info-box only, zero traffic (D-009). 2. **Student Rules/Telemetry** — static text, no handlers (D-017).
3. **Enforce Rules** — hardcoded policy, implies configurability (D-016). 4. **Linux toolbar** — most buttons drawn but unwired (D-010).
5. **`mustChangePassword`** — parsed, never acted on (D-012). 6. **Clear Test Devices** — connected but over-broad (deletes all offline).
Everything else inspected (all Add/Edit/Delete, roster ops, lock/unlock/message/URL/power/takeover/hand-raise/server-settings/change-password) traces to a real `KmsApiClient` call with success/error dialog.

## 6. Unverified at runtime (not built/run in Phase 1)

Actual pixels, GDI text truncation (`DT_END_ELLIPSIS`), DPI scaling, IME/keyboard layouts in takeover,
45s broadcast auto-dismiss UX, modal focus behavior, multi-window flows — require running `kms-console`
against a live server on each OS. Frame FPS/latency claims (2/10fps, 100/600ms) are code constants, not measured.
