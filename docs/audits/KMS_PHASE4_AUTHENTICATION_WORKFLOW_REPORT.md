# KMS Phase 4 — Authentication Workflow Report

Date: 2026-10-14. Scope: login, first-run setup, role navigation, session state, connection state. Frontend kept (native Win32 / X11 / macOS + shared `KmsApiClient`); background execution + UI-thread completion added where needed.

## 1. Defects found (pre-phase behavior)

1. **Blocking login on the UI thread** — `NativeDesktopApp::performLogin` (`apps/kms-console/gui/NativeDesktopApp.cpp`) and the Linux equivalent ran `checkHealth → setupAdmin → login → refreshDataFromServices` synchronously inside `WM_COMMAND`/X11 event handling. A slow/offline server froze the window for the full connect + R/W timeout path.
2. **No duplicate-request guard** — repeated Sign-In clicks/keys re-issued full login sequences. `SingleFlightGuard` existed in `KmsApiClient.hpp` but was never consumed.
3. **Invisible first-run side effect** — when `health.requiresSetup` was true, ordinary login silently called `setupAdmin(email, email, pass, "System Administrator")` (Win32, Linux, macOS). No setup screen, no password-confirmation, weak-password feedback only from the server error string, and ordinary credentials were repurposed as admin credentials.
4. **No authoritative refresh after login** — the login payload alone populated role/profile state; `/auth/me` was never called post-login on Win32/Linux (macOS never refreshed either).
5. **Incomplete logout wipe** — `performLogout` left `m_authToken`, `m_cachedUsers/Classes/Audits/Sessions`, `m_studentSession`, password edit contents, and tab/page indices behind; stale dashboards could remain addressable after logout/role change.
6. **Network I/O in paint/click paths** — `renderStatusBar` called `getAllClasses()` every frame; faculty/student/class/audit render + click hit-tests called `getUsersByRole`/`getAllClasses`/`fetchAuditLogs` synchronously.
7. **Connection state conflated** — login card showed `● Server: host:port` (configured endpoint presented as live status); status bar hard-coded `KMS Core Online` regardless of reachability/TLS/auth state.
8. **Expired-credential path untested at workflow level** — `mustChangePassword` existed but no workflow test tied admin reset → login flag → forced rotation prompt.

Server APIs (`ApiController` login/setup/me/logout, `AuthService` lockout/disable/device-binding/rate-limit) were already correct and were **not** changed.

## 2. Changes by file

| File | Change |
|---|---|
| `apps/kms-console/gui/NativeDesktopApp.hpp` | Added `AuthScreen{Login,Setup}`, `m_authMode`, `m_requiresSetup`, `m_loginInProgress`, `SingleFlightGuard m_loginGuard/m_setupGuard/m_refreshGuard/m_healthGuard`, setup child controls, async method declarations (`beginLoginAsync`, `beginSetupAsync`, `probeSetupAsync`, `refreshDataAsync`, `handleLoginDone/SetupDone/RefreshDone/HealthProbeDone`, `applyLoginSuccess`, `applyLogoutCleanup`, `isValidLoginEmail`, `validateSetupInput`, `mapLoginError`, `connectionStateLine`). Added `<atomic>`. |
| `apps/kms-console/gui/NativeDesktopApp.cpp` | Login/setup/health/refresh run on detached workers, complete via `WM_APP+101..104` on the UI thread; loading text + disabled buttons; duplicate attempts rejected with "already in progress". Setup is an explicit screen (name/email/password/confirm + validation); `setupAdmin` never called from login. Post-login `getMe()` refresh; unknown role / inactive account rejected even after login success. Logout wipes token, all caches, student session, password edits, tabs, pagers, focus/takeover state. Paint/click list paths read `m_cached*` snapshots. Login card + status bar show five distinct cached states (configured endpoint, reachability, TLS, auth, session). New control IDs `2006..2011`. |
| `apps/kms-console/gui/LinuxNativeApp.cpp` | Same workflow ported to X11: `m_authMode`, setup fields (focus ids 10–13), `SingleFlightGuard`s, `m_stateMutex` + `m_stateDirty` (X calls stay on the event thread; workers only publish), async login/setup/refresh, `getMe` refresh, full logout wipe, setup-mode card/mouse/keyboard handling, five-state login + status lines, cached admin lists, refresh interval 1.5s→12s async. |
| `apps/kms-console/gui/NativeDesktopApp_mac.mm` | Already async (NSURLSession). Removed invisible `setupAdmin` from login: `requiresSetup` now opens an explicit `promptFirstRunSetupWithEmail` sheet (4 fields, validation, repeat-setup 403 surfaced as "already completed"). Added `m_loginInProgress` guard + loading titles, `m_requiresSetup` tracked in `checkServerReadiness`, `fetchCurrentUser` authoritative refresh inside `continueMacLoginWithEmail` (401 → session-expired path), `applyMacLoginRecord` as the single post-auth state setter, full cache wipe in `performLogout`/`handleSessionExpired`, distinct reachability/endpoint status pill + status bar. |
| `tests/integration/test_phase4_auth_workflow.cpp` (new) | 15-check suite over a real `ServerApplication` + real `KmsApiClient` (see §4). |
| `tests/CMakeLists.txt`, `tests/unit/test_main.cpp` | Registered `phase4auth` suite. |
| `KMS_PHASE4_AUTHENTICATION_WORKFLOW_REPORT.md` (this file) | Deliverable. |

### Workflow: login (all consoles)

```
UI event → field validation (email format, non-empty)
  → SingleFlightGuard.tryAcquire() else "already in progress"
  → loading state (button disabled, "Signing in…", window keeps pumping)
  → worker: checkHealth → (requiresSetup? report mode-switch, NO setupAdmin)
           → login → getMe (authoritative role/profile)
  → UI-thread completion: error mapping (invalid creds / disabled /
     locked-429 / unreachable / TLS-cert) OR applyLoginSuccess
     (role tabs reset, password cleared, async data refresh,
      mustChangePassword → forced-rotation modal)
```

### Workflow: first-run setup

```
health.requiresSetup (startup probe or login worker)
  → explicit Setup screen/sheet (name, email, password, confirm)
  → client validation (email shape, ≥8 chars + letter + digit/special, match)
  → worker: setupAdmin → completion:
      ok → "Administrator created. Please sign in." (email prefilled)
      already/locked/exists → back to Login ("already completed…")
```

### Workflow: session/expiry/logout

Token-bearing 401 → `m_sessionExpired` → `checkSessionExpiry` → `performLogout` (server invalidate best-effort, then full local wipe) → login screen with reason. Tab clicks only set the active tab + reset pagers (no network, no mutating calls); row clicks hit-test the cached snapshot; destructive actions stay behind modal confirmations.

### Connection states (paint reads cached state only)

`Cfg:host:port | Reachable/Unreachable | TLS-ON verified / TLS-OFF plain HTTP / TLS-FAILED | Auth:role/email or signed-out | Session:active or none (+ last error hint)`.

## 3. Test results

Built `kms_unit_tests` + `kms-console` with VS 18 MSVC (cmake 4.3.1, ninja 1.13.2): **0 errors** (only pre-existing `getenv` C4996 warnings).

New suite `phase4auth` — **PASS** (exit 0), all 15 checks:

- first-run setup succeeds from fresh DB; `requiresSetup` clears after.
- repeat setup rejected (client error names lock; raw HTTP 403).
- login success + `getMe` authoritative role/email match; token held.
- invalid credentials (wrong + unknown): fail, HTTP 401, **no token stored**.
- empty/missing fields: HTTP 400.
- disabled account: login fails naming `ACCOUNT_DISABLED`; re-enable works.
- admin password reset → login returns `mustChangePassword=true` (expired-credential path).
- dead port: health fails, `wasServerOnline=false`, error recorded, login fails unauthenticated.
- TLS-on vs plaintext server: status 0 naming TLS/OpenSSL/certificate, not online, login fails.
- logout: token cleared, `getMe` fails (server invalidated).
- disable-during-session: authed request 401, `consumeSessionExpired` true once then false; token-less client never flags.
- roles: admin users 200 / faculty devices 200 / student devices+audit 403 / faculty audit 403 / anon 401.
- `SingleFlightGuard`: sequential + 8-thread contention correct.
- slow-response: background login while caller ticks; duplicate flight rejected in <50ms; success only via server.

Regression: `--suite=apicontract --suite=tls --suite=secbound` — **PASS** (exit 0).

Manual/GUI evidence: not executed (no display harness in this environment); GUI paths verified by build + code inspection. Responsiveness is covered by the slow-response test pattern plus the removal of all paint/click-path blocking calls listed above.

## 4. Unresolved issues / follow-ups

1. **Modal-dialog refreshes remain synchronous** — ~20 `refreshDataFromServices()` calls inside modal success handlers (user-initiated, dialog context). Acceptable for this phase; a follow-up could route them through `refreshDataAsync`.
2. **Hand-raise / roster-detail reads stay live** — faculty hand-raise list and class-roster dialogs fetch on demand (explicit user action, small payloads). Candidates for caching later.
3. **Detached-thread lifetime** — workers capture `this`/HWND and `PostMessage`; if the window closes mid-flight the completion is dropped and the heap result leaks (bounded, one small alloc). A generation counter or weak-handle would remove this.
4. **Linux/macOS GUI compile not verified here** — no X11/macOS toolchain on this Windows machine; changes mirror the compiled Win32 logic but need a Linux/macOS build pass.
5. **No server password-expiry policy** — "expired credentials" is currently represented by admin reset → `mustChangePassword`; true time-based expiry would be a server feature.
6. **Logout server call is best-effort synchronous** (~5s connect cap) on the UI thread in Win32 `performLogout`; kept for ordering guarantees, flagged for a fire-and-forget pass.
