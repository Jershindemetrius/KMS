# KMS Phase 1 — Defect Register

All findings are source-evidenced. Nothing is marked fixed. No code was changed in Phase 1.

---

## KMS-D-001 — Shadowed `POST .../roster/import` route registration (second handler silently wins)

- **Severity:** Critical
- **Affected files/functions:** `apps/kms-server/api/ApiController.cpp` route table — `bulkStudentAssignHandler` registration at `:1391` vs `BulkImportService::importClassRosterCsv` lambda at `:2482`; `platform`: `apps/kms-server/http/HttpRouter.cpp:61-63` (`m_exactRoutes[method][path] = handler` overwrite).
- **Evidence:** `grep roster/import` returns both `:1391 router.post("/api/v1/classes/:id/roster/import", bulkStudentAssignHandler)` and `:2482 router.post("/api/v1/classes/:id/roster/import", [](...)...)`. Router map assignment overwrites — no duplicate-registration warning.
- **Root cause:** Two features registered the same path with different handlers/contracts (`{studentIds|identifiers|csv}` preview+commit vs `{totalRows,importedCount,failedCount}` CSV import).
- **User-visible impact:** Faculty/admin roster import behavior depends on registration order, not documentation; one contract is dead at runtime; preview→commit atomicity claims may not hold on the live path.
- **Recommended repair:** Keep one canonical handler (README §37: `preview` + `import`); delete the shadow; add startup assertion failing on duplicate exact-route registration; add contract test hitting the HTTP path for both preview and import.
- **Dependencies/regression risks:** BulkImportService, class-roster GUI (`promptBulkImportClassRosterModal`), classmgmt Tests 10/11 (which call services directly and would NOT catch this — they bypass the router).
- **Reproducible test:** Start server, `POST /api/v1/classes/:id/roster/import` with `{"studentIds":[...]}` then with raw CSV; observe which schema responds; assert both documented schemas work or the unsupported one returns 400 — currently one silently misbehaves.

## KMS-D-002 — `GET /api/v1/ws` WebSocket upgrade has no authentication

- **Severity:** Critical
- **Affected files/functions:** `apps/kms-server/api/ApiController.cpp:4136-4141`; `WebSocketServer::registerClient(token)` (`WebSocketServer.hpp:51-53`) exists but is never called on this path.
- **Evidence:** Handler only checks `isUpgradeRequest` → `101`, else `400`. No `getBearerToken`/`validateToken` call, unlike every neighboring route.
- **Root cause:** Transport added without wiring the existing token-to-client registration.
- **User-visible impact:** Any LAN host can hold a persistent control/signaling channel; future control messages multiplexed here bypass the bearer/device-token model.
- **Recommended repair:** Require bearer or device token on upgrade (reject 401 otherwise), call `registerClient`, log actor; add negative test (anonymous upgrade → 401).
- **Dependencies/regression risks:** WebRTC signaling flow, console/agent reconnect; low risk (endpoint currently unused by GUI media path).
- **Reproducible test:** `curl -i -H "Connection: Upgrade" -H "Upgrade: websocket" http://server:port/api/v1/ws` without token → currently `101`; must become `401`.

## KMS-D-003 — No list scrolling; unbounded fixed-position tables overflow off-screen

- **Severity:** Critical
- **Affected files/functions:** `apps/kms-console/gui/NativeDesktopApp.hpp:245` (`int m_scrollOffsetY{0}`), `NativeDesktopApp.cpp` all `renderAdmin*Tab`/`renderFacultyStudentsTab` (`rowY += 36/40` loops), `handleMessage:562-660` (no `WM_VSCROLL/WM_HSCROLL`), `onMouseWheel:997-1007` (early-return unless remote-takeover active); same on Linux (`LinuxNativeApp.cpp`, wheel only forwards takeover scroll) and macOS (`scrollWheel:` only remote input).
- **Evidence:** `grep m_scrollOffsetY NativeDesktopApp.cpp` → zero matches (declared, never used). `grep WM_VSCROLL|SetScroll|ScrollWindow apps/kms-console` → zero matches. Tables compute `tableH = 40 + N*36` with no clip/scrollbar.
- **Root cause:** Immediate-mode GDI UI renders full vectors; scroll offset state and scrollbar plumbing were never implemented.
- **User-visible impact:** With >~15 rows (faculty, students, classes, audit, hand-raises), rows render under the status bar and are unreachable — data invisible and unactionable on exam day.
- **Recommended repair:** Implement per-tab scroll offset + `WM_VSCROLL`/wheel handling + scrollbar, or paginate every table (extend the devices-tab pattern). Clip rows to content rect.
- **Dependencies/regression risks:** High — touches all `render*` + `onLButtonDown` hit-test coordinate math; must offset both paint and hit-test identically. See Layout Audit.
- **Reproducible test:** Seed 60 students, open Admin → Students at 1360×860: rows beyond viewport are painted off-screen with no scrollbar and cannot be clicked. Assert after fix: all rows reachable via scroll, hit-test matches paint.

## KMS-D-004 — Seed SQL `001_seed_initial_data.sql` references nonexistent schema (will fail on apply)

- **Severity:** Critical
- **Affected files/functions:** `database/seeds/001_seed_initial_data.sql:23-45`; schema `database/migrations/001_initial_schema.sql`.
- **Evidence:** Seed inserts into `faculty(...)`, `students(...)`, `sections(...)` and `classes(academic_year, semester)` — none exist in the migration schema (which has `users/classes/devices/device_assignments/monitoring_sessions/audit_logs`). Verified by direct read of both files.
- **Root cause:** Seed written against an older/different schema; never executed in CI (tests use JSON temp DB or live PG already migrated).
- **User-visible impact:** Fresh PostgreSQL bootstrap from docs fails; installer/seed path unusable; operators fall back to ad-hoc setup.
- **Recommended repair:** Rewrite seed to current schema (roles + users + classes + devices) or delete and document `setup-admin` API as the only bootstrap; add CI job applying migrations+seed to empty PG.
- **Dependencies/regression risks:** Deployment guides referencing seeds; low code risk.
- **Reproducible test:** `psql -f database/migrations/001_initial_schema.sql` then `-f database/seeds/001_seed_initial_data.sql` on empty DB → observe `relation "faculty" does not exist`.

## KMS-D-005 — Win/Linux GUI never enforces session expiry (stale authenticated UI)

- **Severity:** Critical
- **Affected files/functions:** `apps/kms-console/gui/NativeDesktopApp.cpp:performLogin:720-776`, `refreshDataFromServices:804-816`, `api/FrameRefreshManager.cpp:326-343`; `LinuxNativeApp.cpp:performLogout:559-575`; contrast `gui/MacKmsApiClient.mm:180-194` + `NativeDesktopApp_mac.mm:1040-1052`.
- **Evidence:** `refreshDataFromServices` early-returns when `!m_isAuthenticated` ("every fetch 401s" comment) and on fetch failure shows "Refresh Failed" while keeping the stale grid. `FrameRefreshManager::processRequest` labels 401/403 text only, never clears auth. No 401→logout path on Win/Linux. Only macOS maps 401→"Session expired" + `clearAuth`.
- **Root cause:** Expiry handling implemented on one platform, never ported.
- **User-visible impact:** Expired/revoked sessions keep a live-looking faculty grid; actions fail one-by-one with confusing errors; revoked faculty retains visibility into monitoring UI.
- **Recommended repair:** Centralize 401 handling in `KmsApiClient::request` (return typed `SESSION_EXPIRED`), force logout + login screen on all platforms; add test with short-lived token.
- **Dependencies/regression risks:** Login/logout, auto-reconnect, FrameRefreshManager threads; medium risk of logout loops — guard with single-shot expiry flag.
- **Reproducible test:** Login, expire/invalidate token server-side, trigger refresh: Win/Linux stay "authenticated" with stale data (bug); macOS returns to login (correct).

## KMS-D-006 — Anonymous vs forbidden collapsed inconsistently (bare 403 where 401 required)

- **Severity:** High
- **Affected:** `ApiController.cpp:799-803` (devices available/assigned), `:834-839`, `:1014-1018` (class create), `:1214-1218` (roster), `PUT devices/:id|status`, `lock/unlock`, `remote/*`, `sessions/*` — return `403` for anonymous callers instead of `401`.
- **Evidence:** Handlers check role without a prior `validateToken→401` branch, unlike `GET /devices`, `/auth/me`, `/users` which correctly 401 first.
- **Root cause:** Copy-pasted role guard without session guard.
- **Impact:** Clients cannot distinguish "log in" from "no permission"; console offline/expiry logic (D-005) further obscured; scanners see inconsistent surface.
- **Repair:** Insert `validateToken→401` before every role check; add matrix test (anonymous → 401 on all protected routes).
- **Regression risks:** Console error-message strings keyed on 401/403; update together.
- **Test:** Unauthenticated `GET /api/v1/devices/available` → currently 403, must be 401; authenticated student → still 403.

## KMS-D-007 — Wrong HTTP reason phrases for 409/429/413/415/500

- **Severity:** High
- **Affected:** `apps/kms-server/http/HttpResponse.hpp:49-70` — `json()` yields `"Response"` for anything but 200/201; `error()` yields `"Internal Error"` for anything but 400/401/403/404.
- **Evidence:** Direct read of both functions; login emits 409/429, screen ingest 413/415, assign 409 — all mislabeled on the wire.
- **Root cause:** Hardcoded ternary chains never extended.
- **Impact:** Strict HTTP clients/proxies misclassify; debugging harder; status-line/body disagree.
- **Repair:** Full reason-phrase map (at least 200/201/204/304/400/401/403/404/409/413/415/429/500).
- **Regression risks:** None (cosmetic wire text).
- **Test:** Raw-socket assertions on reason line for 409 login-conflict and 413 oversize frame.

## KMS-D-008 — `GET /devices/by-mac/:mac/screen` resolves MAC as device ID (likely never hits)

- **Severity:** High
- **Affected:** `ApiController.cpp:2959-2960` — handler passes `mac` string as `targetId` into `getDevice(mac)`; grid `thumbUrl` (`:3014`) points at this path.
- **Evidence:** Route param named `mac`, lookup documented as `getDeviceById`; no MAC→ID translation in the handler (per backend audit).
- **Root cause:** Grid convenience URL built without a MAC index lookup.
- **Impact:** Faculty thumbnails by MAC 404 even for online devices unless `deviceId == mac`; grid shows broken/offline images.
- **Repair:** Add `getDeviceByMac` lookup (normalized MAC, both `macAddress` + `macAddresses[]`) with fallback to ID; test both forms.
- **Regression risks:** Device lookup paths; low.
- **Test:** Register device with known MAC, fetch `/by-mac/<MAC>/screen` with valid faculty token → currently 404; must return frame/304/404-no-frame distinctly.

## KMS-D-009 — Faculty "Broadcast" button is decorative

- **Severity:** High
- **Affected:** `NativeDesktopApp.cpp:1363` (toolbar), `:5619-5621` (`promptBroadcastModal` = single `MessageBoxW` "not available in this build"); macOS mirror `NativeDesktopApp_mac.mm:2445,3197`.
- **Evidence:** Full function body is one info dialog; no API call, no state change. Server `POST /remote/broadcast` exists but GUI never calls it.
- **Root cause:** Feature deferred; button left live.
- **Impact:** Faculty believe they broadcast to the lab; nothing happens — exam-day communication failure.
- **Repair:** Either wire to `POST /remote/broadcast` (with target + result dialog) or remove/disable the button with tooltip until implemented.
- **Regression risks:** Low.
- **Test:** Click Broadcast with packet capture: currently zero HTTP traffic; after fix, `POST /api/v1/remote/broadcast` with 200 and agent delivery on next heartbeat.

## KMS-D-010 — Linux console parity gaps (first-run, toolbar wiring, pagination)

- **Severity:** High
- **Affected:** `apps/kms-console/gui/LinuxNativeApp.cpp:performLogin:537-557` (no `requiresSetup→setupAdmin` branch, cf. Win `:743-752`); `handleMouseClick:1517+` (toolbar Broadcast/Enforce/URL/Reboot drawn `1086-1161` but only SignIn/Logout/modal Lock/Takeover + hardcoded announcement wired); zero pagination (`grep m_devicePage|pageSize LinuxNativeApp.cpp` → only `XK_Page_Up/Down` key names).
- **Evidence:** Direct function comparison Win vs Linux; subagent line cites.
- **Root cause:** Parallel X11 UI reimplementation drifted from Win32 master.
- **Impact:** Linux console cannot bootstrap a fresh server; several faculty buttons dead; large labs unusable (compounds D-003).
- **Repair:** Port first-run branch, wire each toolbar button to its `KmsApiClient` method, port device pagination; add GUI-contract checklist test per platform.
- **Regression risks:** Medium (X11 event handling).
- **Test:** Fresh-server Linux login → currently fails where Win succeeds; click each Linux toolbar button with HTTP log — unwired ones emit nothing.

## KMS-D-011 — Device-status value sets disagree between update paths

- **Severity:** High
- **Affected:** `ApiController.cpp:2229-2235` (`PUT .../status` allows only Online/Offline/Approved/Disabled) vs `:2347-2354` (`PUT .../:id` maps unknown→PendingApproval, allows InSession); DB default `'PENDING_APPROVAL'` vs code `PendingApproval`.
- **Evidence:** Whitelists read directly; `deriveDisplayStatus:29-40` further remaps on some reads but not others.
- **Root cause:** Two update handlers evolved separately.
- **Impact:** Same device shows different status via different endpoints; automation setting `InSession` via one path gets 400 on the other.
- **Repair:** Single `parseDeviceStatus` + single allowed-set (document PendingApproval/Revoked handling); unify display mapping.
- **Regression risks:** Grid/status tests keyed on strings; update together.
- **Test:** Set `InSession` via `PUT /devices/:id` (succeeds) then via `PUT /devices/:id/status` (400) — must agree.

## KMS-D-012 — `mustChangePassword` parsed but never enforced

- **Severity:** Medium
- **Affected:** `apps/kms-console/api/KmsApiClient.cpp:717,741` (parsed twice); no check in Win/Linux/Mac login flows.
- **Impact:** Compromised/first-credential passwords remain valid indefinitely despite server flag.
- **Repair:** On login, if flag set, force change-password modal before any dashboard; block API use until changed.
- **Regression risks:** Login flow; low.
- **Test:** Create user with forced-change flag, login → must land on password change, dashboard blocked until success.

## KMS-D-013 — Installer/docs reference missing artifacts; build docs diverge

- **Severity:** Medium
- **Affected:** `installer/windows/kms_installer.iss:65`, `installer/linux/build_deb.sh:28,38`, `installer/linux/build_deb.py:53` (copy `data/kms_database.json` — only `.bak` exists); `README.md:1763-1770` (`build/`) vs presets (`out/build/*`); `docs/DEPLOYMENT.md` (`KMS_HTTP_PORT=19230`, `kms-server.json {database:{engine}}`) vs `DEPLOYMENT_GUIDE.md`/`WINDOWS_DEPLOYMENT...` (8080, `server_config.json {storageBackend}`); `setup_and_packaging_guide.md` (2.37MB, UDP 8081, `admin123` seed) vs `package_all.bat` (5.0MB), `.iss` (8080/8443/8444/5353), deployment guide (no default passwords); checked-in binaries (`KMS-Setup-1.0.0-Windows.exe`, `setup.exe`, `.obj`, `.log`, `.png`) violate `BUILD_SYSTEM_CLEANUP.md:46-64`.
- **Impact:** Fresh operators follow stale ports/schemas/credentials; packaging from docs fails; repo bloat.
- **Repair:** Single packaging path doc; fix/remove stale refs; gitignore build outputs; decide Inno vs `kms-setup` (currently both).
- **Regression risks:** Docs-only.
- **Test:** Follow each doc verbatim on clean checkout; record failures (Phase 1 did partial: `data/kms_database.json`, `configs/server_config.json`, `configs/server.crt/key` all confirmed absent).

## KMS-D-014 — Field-name variants across client/server/DB (contract drift)

- **Severity:** Medium
- **Affected:** `currentIp` (API) vs `currentIpAddress` (DB/JSON) with `ipAddress` fallback; `os`↔`osType`+`platform`; `timing`+`scheduleTiming` on read vs `scheduleTiming`-only on update; `deviceId` vs `deviceUuid`; `assignedUserId`+`currentUserId` duplicated; `assignedClassId|classId|assignedClass`, `assignedDeviceId|deviceId`; `macAddress` + `macAddresses[]`.
- **Evidence:** `ApiController.cpp:464-546,811-899,939-1051,1767-1770,2347,2564-2594,3659-3695`; `DatabaseManager.cpp:685,1004`; `PostgresClient.cpp:1319`.
- **Impact:** Lenient parsing masks drift until a strict client breaks; roster/timing/device-link bugs surface at exam time.
- **Repair:** Publish one canonical schema (README §37 extended), accept-warn on aliases, return canonical only; add schema assertion tests.
- **Regression risks:** All clients; do alias-tolerant read + canonical write first, then tighten.
- **Test:** Round-trip each entity through create→get→update→get asserting canonical field names.

## KMS-D-015 — Non-`/api/v1` alias routes double the attack surface

- **Severity:** Medium
- **Affected:** `POST /devices/:id/{disable,block,screen}`, `GET /devices/:id/screen|by-mac|grid`, `POST /heartbeat`, `POST|GET /sync/snapshot` aliases in `ApiController.cpp:741-744,2770-2771,2831-2832,2938-2960,3024-3025,3612-3615`.
- **Impact:** Prefix-based firewall/auth filters on `/api/v1` are bypassable; audit shows two paths for one action.
- **Repair:** Remove aliases or gate them identically and document; prefer single canonical prefix.
- **Regression risks:** Agent firmware using short paths (`/heartbeat`, `/devices/:id/screen` upload) — coordinate with agent release.
- **Test:** Call each alias anonymously and authenticated; assert identical auth behavior to canonical.

## KMS-D-016 — `Enforce Rules` implies configurability; actually hardcoded + audit-only

- **Severity:** Medium
- **Affected:** `NativeDesktopApp.cpp:promptVeyonEnforceRules:5604-5617` (hardcoded `PolicyModel{lockScreens=true, blockUsb=false, ...}`); `ApiController.cpp:4043` (`remote/enforce-rules` audit-only, `policyUpdated:true`).
- **Impact:** Admin believes clipboard/USB/network restrictions applied; only screen-lock flows through policy.
- **Repair:** Add policy editor UI (or label button "Lock screens"); make server distribute actual policy deltas; confirm agent `applyPolicy` receipt in UI.
- **Regression risks:** Policy pipeline; medium.
- **Test:** Enforce Rules → inspect agent-applied policy: only lockScreens changes.

## KMS-D-017 — Student Rules/Telemetry tabs are static display text

- **Severity:** Low
- **Affected:** `NativeDesktopApp.cpp:renderStudentRulesTab:3124-3166` (`Status: PLANNED` literals), `renderStudentTelemetryTab:3168+` (static "5 FPS" text); `onLButtonDown:1447-1461` has zero handlers for these tabs; `m_ruleAppSwitchLocked/m_ruleClipboardLocked` (`hpp:222-223`) never read/written elsewhere.
- **Impact:** Students see placeholder policy/telemetry, not their actual enforcement state.
- **Repair:** Bind to live policy/heartbeat data or mark tabs "Planned" and hide until implemented.
- **Regression risks:** Low.
- **Test:** Apply restrictive policy, open student Rules tab → still shows PLANNED (bug).

## KMS-D-018 — `POST /api/v1/audit/events` trusts caller-supplied actor identity

- **Severity:** Medium
- **Affected:** `ApiController.cpp:1537` — accepts caller `userId/role/resourceId/clientIp` though route is Admin-only + 401-gated.
- **Impact:** Compromised admin token (or malicious admin) can forge audit attribution; forensic value degraded.
- **Repair:** Server-stamp actor/time/IP from session; accept only action/target/details from client.
- **Regression risks:** Console `recordEvent` call sites; low.
- **Test:** POST event with `userId` of another admin → currently stored as-supplied; must be overwritten with caller.

## KMS-D-019 — Faculty/student login device-mismatch codes disagree (401 vs 403)

- **Severity:** Low
- **Affected:** `ApiController.cpp:282` (student wrong-device → 403) vs `:304` (faculty wrong-device → generic 401).
- **Impact:** Role oracle: attacker distinguishes faculty vs student binding state by code.
- **Repair:** Single `DEVICE_MISMATCH` code for both (recommend 403 with structured error, no role hint).
- **Regression risks:** Console login error strings; low.
- **Test:** Wrong-device login as faculty vs student → codes must match.

## KMS-D-020 — TLS defaults off; tests and default configs run plaintext

- **Severity:** Medium (by design for dev; risk is operational)
- **Affected:** `ServerConfig::NetworkSettings enableTls=false`; every test run logs `SECURITY NOTICE: TLS is disabled... LAN in plaintext` (observed in Phase 1 test output); `validate(production)` is opt-in.
- **Impact:** LAN pilots following quick-start guides expose passwords/tokens/screens.
- **Repair:** Ship `kms-certgen` in default bring-up docs; make pilot guide TLS-first; consider `KMS_TLS_STRICT` default-on when binding non-loopback.
- **Regression risks:** Agent/console TLS CA setup friction; document `KMS_TLS_CA`/`KMS_ALLOW_INSECURE_DEV`.
- **Test:** Bind server to LAN IP with default config → assert loud refusal or auto-TLS; currently starts plaintext with only a log line.
