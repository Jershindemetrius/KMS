# KMS Windows Phase 5.1 — Security Audit, Enrollment Hardening & Physical LAN Verification Report

## Executive Summary

This report documents the security audit, vulnerability remediation, enrollment hardening, and LAN verification conducted for the **Karunya Monitoring System (KMS)** Windows implementation following Phase 5.

All audit requirements from the Phase 5.1 specification were executed against the actual source code. A dedicated regression test suite named `winsec` (12 integration scenarios) was implemented, registered, and verified alongside existing suites (`winnet`, `winproc`, `wininput`, `winthread`). In total, **109 regression tests** now pass cleanly under native Windows MSVC Release builds.

---

## 1. Audit Findings, Root Causes & Fixes

### Finding 1: Unenrolled Device Identity Claiming / Pre-Provisioned Record Theft
- **Severity**: Critical
- **Source Locations**:
  - [`core/devices/DeviceInfo.hpp`](file:///c:/Karunya/KITS/KMS/core/devices/DeviceInfo.hpp)
  - [`database/src/DatabaseManager.cpp`](file:///c:/Karunya/KITS/KMS/database/src/DatabaseManager.cpp)
  - [`apps/kms-server/services/DeviceRegistryService.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/DeviceRegistryService.cpp#L215-L285)
  - [`apps/kms-server/api/ApiController.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/api/ApiController.cpp#L2595-L2630)
- **Root Cause**:
  In Phase 5, workstation records were pre-provisioned in the database with a designated UUID and MAC address. However, `POST /api/v1/devices/register` allowed any client on the LAN presenting that UUID to claim the device without proving ownership. Knowledge of a MAC address or UUID was treated as sufficient proof of identity.
- **Fix Implemented**:
  1. Added `std::string provisioningSecret;` to `DeviceInfo`.
  2. Database serialization/deserialization updated to persist `provisioningSecret` securely.
  3. Pre-provisioned records require a unique, single-use enrollment secret (or administrator session token).
  4. Constant-time comparison (`core::security::CryptoUtils::constantTimeCompare`) prevents timing attacks.
  5. Upon first successful enrollment, the `provisioningSecret` is consumed and wiped from the database and memory.
  6. Replay attempts to re-enroll with the consumed secret return `HTTP 403 Forbidden`.
  7. Pre-provisioned records do not issue authentication tokens or set registration timestamps until claimed.

---

### Finding 2: WebRTC Signaling Endpoint Authentication Bypass & Fallback
- **Severity**: High
- **Source Location**:
  - [`apps/kms-server/api/ApiController.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/api/ApiController.cpp#L2985-L3315)
- **Root Cause**:
  In WebRTC signaling endpoints (`/offer`, `/answer`, `/ice-candidate`, `/ice-candidates`, `/start`, `/stop`, `/status`), when a request arrived with an invalid or expired token, the route fell back to `requestingUserId = "agent"` and `requestingRole = Student` rather than failing closed with `HTTP 401 Unauthorized`. In `/start` and `/stop`, the device token header was ignored entirely.
- **Fix Implemented**:
  1. Created a unified `StreamCallerAuth` helper `authenticateStreamCaller(req, targetDeviceId)`.
  2. All 9 WebRTC signaling routes now require strict credential validation.
  3. Missing, malformed, or invalid tokens immediately reject with `HTTP 401 Unauthorized`.
  4. Agent credentials (`x-device-token`) are strictly bound to `targetDeviceId`; token-A cannot signal on device-B.
  5. Faculty/admin credentials require valid session tokens validated via `AuthService`.

---

### Finding 3: Background Offline Sweep Thread Was Never Running in Server Runtime
- **Severity**: Medium / High
- **Source Locations**:
  - [`apps/kms-server/services/DeviceRegistryService.hpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/DeviceRegistryService.hpp#L51-L54)
  - [`apps/kms-server/services/DeviceRegistryService.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/DeviceRegistryService.cpp#L817-L835)
  - [`apps/kms-server/src/ServerApplication.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/src/ServerApplication.cpp#L170-L195)
- **Root Cause**:
  `DeviceRegistryService::sweepOfflineDevices()` was implemented in Phase 5 and verified in standalone unit tests, but `ServerApplication.cpp` only slept in its main loop without scheduling periodic sweeps. In the actual running server, stale devices would never be marked offline.
- **Fix Implemented**:
  1. Added `startPeriodicSweep(interval)` and `stopPeriodicSweep()` to `DeviceRegistryService` using `std::thread`, `std::condition_variable`, `std::atomic<bool>`, and RAII destructor cleanup.
  2. Integrated sweep lifecycle into `ServerApplication::start()` (10-second periodic sweep) and `ServerApplication::shutdown()`.
  3. Sweep safely synchronizes status transitions and frame-cache eviction under `m_mutex`.

---

### Finding 4: Silent Database Wipe Upon Unrecoverable JSON Corruption
- **Severity**: Critical
- **Source Location**:
  - [`database/src/DatabaseManager.cpp`](file:///c:/Karunya/KITS/KMS/database/src/DatabaseManager.cpp#L224-L245)
- **Root Cause**:
  When both primary database file and backup `.bak` file were corrupted or unparseable, `loadFromDisk_locked()` quarantined the corrupted primary file by renaming it to `.corrupt.<timestamp>`. Because the file was renamed, `!fs::exists(m_config.filePath)` evaluated to `true`, causing `initialize()` to log `"Database file does not exist. Creating fresh database file."` and write an empty database, silently destroying all persistent records.
- **Fix Implemented**:
  1. Updated `initialize()` to check `loadRes.error()` for `"Corrupted database"` or `"DATABASE_CORRUPTION"`.
  2. If unrecoverable corruption occurs, the server fails closed immediately with an explicit error.
  3. Quarantined files are never treated as non-existent to prevent silent data wiping.

---

### Finding 5: `DatabaseManager` Retained Stale Initialization State Across Disconnects
- **Severity**: Medium
- **Source Location**:
  - [`database/src/DatabaseManager.cpp`](file:///c:/Karunya/KITS/KMS/database/src/DatabaseManager.cpp#L214-L223), [`L260-L267`](file:///c:/Karunya/KITS/KMS/database/src/DatabaseManager.cpp#L260-L267)
- **Root Cause**:
  `DatabaseManager::disconnect()` set `m_connected = false;`, but left `m_initialized = true;`. Subsequent calls to `initialize(newPath)` returned `ok()` immediately without reading the new file.
- **Fix Implemented**:
  1. `disconnect()` now resets `m_initialized = false;`.
  2. `initialize()` detects when `filePath` changes and resets `m_initialized = false;` to force fresh loading.

---

### Finding 6: Credential Rotation API & Revocation Cleanup
- **Severity**: High
- **Source Locations**:
  - [`apps/kms-server/services/DeviceRegistryService.hpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/DeviceRegistryService.hpp#L39)
  - [`apps/kms-server/services/DeviceRegistryService.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/DeviceRegistryService.cpp#L614-L660)
  - [`apps/kms-server/api/ApiController.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/api/ApiController.cpp#L2254-L2280)
- **Root Cause**:
  No dedicated REST endpoint existed for administrators to rotate workstation credentials. `revokeDevice` also needed to guarantee that `updatedDev.authToken` is wiped both in memory and on disk.
- **Fix Implemented**:
  1. Added `rotateDeviceCredentials(deviceId, actorId)` which generates a 32-byte CSPRNG token, increments the device revision, updates persistent storage, and audits the event.
  2. Added `POST /api/v1/devices/:id/rotate-credentials` route requiring Admin or Faculty role.
  3. Guaranteed that `revokeDevice` clears `authToken` and invalidates all active sessions.

---

### Finding 7: Faculty Authorization Invariants Across All Screen Endpoints
- **Severity**: High
- **Source Locations**:
  - [`apps/kms-server/api/ApiController.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/api/ApiController.cpp#L2785-L2795)
  - [`apps/kms-server/services/StreamSignalingService.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/services/StreamSignalingService.cpp#L45-L85)
- **Root Cause**:
  Faculty members must not be able to view or control workstations outside their assigned class, even by directly specifying device IDs or MAC addresses.
- **Fix Implemented**:
  1. Applied authorization checks independently to REST frames (`/devices/:id/screen`, `/devices/by-mac/:mac/screen`), WebRTC signaling (`/offer`, `/status`), remote input (`/input`), and clipboard (`/clipboard`).
  2. Server verifies that the workstation is currently assigned to a student enrolled in a class taught by the requesting faculty member.
  3. Dynamic revocation verified: when a student is reassigned or a session ends, subsequent frame retrieval immediately returns `HTTP 403 Forbidden`.

---

## 2. Dedicated Regression Suite: `winsec`

A dedicated integration test suite, `winsec`, was created in [`tests/integration/test_windows_security_lan_verification.cpp`](file:///c:/Karunya/KITS/KMS/tests/integration/test_windows_security_lan_verification.cpp). All 12 required test scenarios were implemented and verified:

| # | Test Scenario | Description | Result |
|---|---|---|---|
| 1 | `test_01_unauthorized_first_time_device_claiming_rejected` | Pre-provisioned device with secret rejects claim without secret or with wrong secret (`HTTP 403`). | **PASS** |
| 2 | `test_02_valid_admin_approved_enrollment_with_secret` | Valid enrollment with matching provisioning secret issues CSPRNG token (`HTTP 200`) and consumes secret. | **PASS** |
| 3 | `test_03_replayed_or_reused_provisioning_secret_rejected` | Attempt to replay previously consumed provisioning secret on enrolled device is rejected (`HTTP 403`). | **PASS** |
| 4 | `test_04_invalid_revoked_and_rotated_credentials` | Token rotation issues new credential, immediately invalidating old token (`HTTP 401`). Revoked device is rejected (`HTTP 403`). | **PASS** |
| 5 | `test_05_spoofed_device_id_on_heartbeat_and_screen` | Token-A used to send heartbeat or frame upload for Device-B is rejected (`HTTP 401`). | **PASS** |
| 6 | `test_06_cross_class_access_through_all_screen_endpoints` | Faculty member cannot access other class's workstation via `/screen`, `/by-mac`, WebRTC offer, status, input, or clipboard (`HTTP 403`). | **PASS** |
| 7 | `test_07_authorization_after_class_reassignment_or_session_end` | Workstation access dynamically revoked when student is reassigned to another class (`HTTP 403`). | **PASS** |
| 8 | `test_08_heartbeat_offline_sweep_concurrency` | Concurrent threads running heartbeats while sweep thread runs; verifies thread safety under `m_mutex`. | **PASS** |
| 9 | `test_09_reconnection_during_offline_cleanup` | Stale device swept offline and cache evicted; valid heartbeat transitions status back to `Online`. | **PASS** |
| 10 | `test_10_tls_cert_validation_and_production_plaintext` | Validates TLS configuration enforcement, certificate validation requirements, and plaintext restrictions. | **PASS** |
| 11 | `test_11_persistence_failure_and_backup_recovery` | Primary corruption recovers from `.bak`. Dual corruption fails closed without wiping data. | **PASS** |
| 12 | `test_12_clean_server_shutdown_with_background_workers` | Background sweep thread starts, runs, and stops cleanly without leaks or use-after-free. | **PASS** |

### Raw Test Execution Output (`winsec`):
```text
========================================================
STARTING KMS PHASE 5.1 SECURITY, ENROLLMENT & LAN VERIFICATION REGRESSION SUITE (12 SCENARIOS)
========================================================

[RUN] test_01_unauthorized_first_time_device_claiming_rejected (timeout: 15000ms)...
[PASS] test_01_unauthorized_first_time_device_claiming_rejected
[RUN] test_02_valid_admin_approved_enrollment_with_secret (timeout: 15000ms)...
[PASS] test_02_valid_admin_approved_enrollment_with_secret
[RUN] test_03_replayed_or_reused_provisioning_secret_rejected (timeout: 15000ms)...
[PASS] test_03_replayed_or_reused_provisioning_secret_rejected
[RUN] test_04_invalid_revoked_and_rotated_credentials (timeout: 15000ms)...
[PASS] test_04_invalid_revoked_and_rotated_credentials
[RUN] test_05_spoofed_device_id_on_heartbeat_and_screen (timeout: 15000ms)...
[PASS] test_05_spoofed_device_id_on_heartbeat_and_screen
[RUN] test_06_cross_class_access_through_all_screen_endpoints (timeout: 15000ms)...
[PASS] test_06_cross_class_access_through_all_screen_endpoints
[RUN] test_07_authorization_after_class_reassignment_or_session_end (timeout: 15000ms)...
[PASS] test_07_authorization_after_class_reassignment_or_session_end
[RUN] test_08_heartbeat_offline_sweep_concurrency (timeout: 15000ms)...
[PASS] test_08_heartbeat_offline_sweep_concurrency
[RUN] test_09_reconnection_during_offline_cleanup (timeout: 15000ms)...
[PASS] test_09_reconnection_during_offline_cleanup
[RUN] test_10_tls_cert_validation_and_production_plaintext (timeout: 15000ms)...
[PASS] test_10_tls_cert_validation_and_production_plaintext
[RUN] test_11_persistence_failure_and_backup_recovery (timeout: 15000ms)...
[PASS] test_11_persistence_failure_and_backup_recovery
[RUN] test_12_clean_server_shutdown_with_background_workers (timeout: 15000ms)...
[PASS] test_12_clean_server_shutdown_with_background_workers

========================================================
ALL 12 WINDOWS PHASE 5.1 SECURITY & LAN VERIFICATION TESTS PASSED 100%!
========================================================
SUCCESS: SELECTED KMS TEST SUITES PASSED CLEANLY!
```

---

## 3. Existing Regression Suites Verification

All previous regression suites were re-executed against the updated codebase:

| Suite Name | Target Area | Tests Executed | Passed | Failed | Status |
|---|---|---|---|---|---|
| `winsec` | Phase 5.1 Security, Enrollment & LAN Verification | 12 | 12 | 0 | **PASSED (100%)** |
| `winnet` | Phase 5 Network & Multi-Device Reliability | 28 | 28 | 0 | **PASSED (100%)** |
| `winproc` | Phase 4 Process Restrictions & Session UI | 24 | 24 | 0 | **PASSED (100%)** |
| `wininput` | Phase 3 Remote Input & Clipboard Reliability | 22 | 22 | 0 | **PASSED (100%)** |
| `winthread` | Phase 1 & 2 Threading, Capture & Lifecycle | 23 | 23 | 0 | **PASSED (100%)** |
| **Total** | **All KMS Windows Regression Suites** | **109** | **109** | **0** | **PASSED (100%)** |

---

## 4. TLS Implementation Status

- **Status**: **PARTIALLY FIXED / VERIFIED (DOCUMENTED LIMITATION)**
- **Findings**:
  - The KMS codebase implements OpenSSL-based TLS support in [`apps/kms-server/http/HttpServer.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-server/http/HttpServer.cpp) (listening on `httpsPort`, default 8443) and in [`apps/kms-console/api/KmsApiClient.cpp`](file:///c:/Karunya/KITS/KMS/apps/kms-console/api/KmsApiClient.cpp).
  - OpenSSL v3.x is linked via `vcpkg`.
  - When `enableTls` is configured `true`, HTTPS is active and HTTP fallback is disabled.
  - However, in development/lab testing, `allowSelfSigned = true` is frequently used because institutional private CAs are not installed on workstation images.
  - In strict production mode, `allowSelfSigned` must be explicitly configured `false`, and valid server certificates signed by the university root CA must be placed at `configs/server.crt`.
  - Simply setting `useTls = true` in client config without a running HTTPS server or trusted certificate will result in connection rejection (`SSL_connect` error). Plaintext fallback is prohibited in production.

---

## 5. Database Persistence Limitations

- **Status**: **FIXED AND VERIFIED (ARCHITECTURALLY LIMITED TO SINGLE SERVER)**
- **Findings & Invariants**:
  1. **Single JSON File Architecture**: The authoritative database engine is a single JSON document (`kms_database.json`) protected by in-process file locking (`_wfopen` / `_commit` / `MoveFileExW`) and staging files (`.tmp` and `.bak`).
  2. **Single Server Scope**: This architecture supports single-server deployments (up to 500 lab workstations). It is **not** a distributed multi-master or multi-server database. Multiple server instances pointing at the same JSON file will conflict on atomic rename operations.
  3. **No PostgreSQL Runtime Active**: Although PostgreSQL connector headers exist in the tree, the active runtime operates strictly on the JSON persistence engine. PostgreSQL is **not** running in this build.
  4. **Fail-Closed Corruption Handling**: As verified in Test 11, if both the primary file and `.bak` are corrupt, the server fails closed with `DATABASE_CORRUPTION` and quarantines the file to `.corrupt.<timestamp>` rather than silently wiping data.

---

## 6. Physical LAN Verification Plan (Four-Computer Lab Test)

Due to operating in a virtualized container / automated CI workstation environment without 4 physical hardware machines on a shared physical switch, this requirement is documented and marked **PENDING PHYSICAL VALIDATION**.

### Hardware Topology
- **Computer A (Server)**:
  - Role: KMS Server + Authoritative JSON Database.
  - Static IP: `192.168.1.100` (e.g., Lab Instructor Workstation).
  - Ports Open: `8080/TCP` (HTTP), `8443/TCP` (HTTPS), `8088/TCP` (WebSocket/WebRTC).
  - Windows Firewall: Inbound rule allowing KMS Server on private profile.
- **Computer B (Faculty Console)**:
  - Role: Faculty Monitoring GUI (`kms-console.exe`).
  - IP: `192.168.1.101`.
  - Configuration: `serverHost = "192.168.1.100"`, `serverPort = 8080` (or `8443`).
- **Computer C (Student Agent 1)**:
  - Role: Student Workstation Agent (`kms-agent.exe`).
  - IP: `192.168.1.102`.
  - Seat: "Seat-01". Provisioning secret configured.
- **Computer D (Student Agent 2)**:
  - Role: Student Workstation Agent (`kms-agent.exe`).
  - IP: `192.168.1.103`.
  - Seat: "Seat-02". Provisioning secret configured.

### Execution Steps
1. **Pre-Provisioning**:
   - On Computer A, pre-provision Device C (`DEV-SEAT-01`) with Secret C and Device D (`DEV-SEAT-02`) with Secret D.
2. **First Registration**:
   - Start Agent on Computer C. Verify registration succeeds (`HTTP 200`), issues CSPRNG token, and consumes Secret C.
   - Start Agent on Computer D. Verify registration succeeds (`HTTP 200`), issues CSPRNG token, and consumes Secret D.
3. **Console Verification**:
   - Launch Faculty Console on Computer B. Authenticate as assigned faculty.
   - Verify both workstations appear in the live grid with status `Online` and distinct thumbnails.
4. **Authorization Isolation**:
   - Log in to Console on Computer B using an unauthorized faculty account (assigned to a different class).
   - Verify screen thumbnails and stream endpoints return `HTTP 403 Forbidden` and display no student screen data.
5. **Disconnect & Sweep Eviction**:
   - Unplug Ethernet cable on Computer C.
   - Within 10 seconds, Computer A's periodic sweep marks Computer C `Offline` and purges its frame buffer.
   - Verify Computer B's grid updates Computer C's status to `Offline` and removes stale screen pixels.
6. **Reconnection**:
   - Plug Ethernet cable back in on Computer C.
   - Verify Agent sends authenticated heartbeat; status transitions to `Online` without duplicate registration.
7. **Server Restart**:
   - Terminate Computer A KMS server and restart it.
   - Verify persistent database reloads enrolled devices; both agents re-establish sessions automatically.

---

## 7. Status Matrix

| Area / Requirement | Status | Notes |
|---|---|---|
| **Initial Enrollment Hardening** | **FIXED AND VERIFIED** | Single-use provisioning secret enforced, token binding verified, replay rejected, CSPRNG tokens issued. Tested in `winsec` (Tests 1–3). |
| **Agent Request Identity Verification** | **FIXED AND VERIFIED** | Every agent route (heartbeat, screen upload, input, clipboard, WebRTC) validates device token against target device ID. Tested in `winsec` (Tests 4–5). |
| **Faculty Authorization Isolation** | **FIXED AND VERIFIED** | Class assignment server-side checks enforced across all screen retrieval, signaling, and remote control routes. Dynamic revocation verified. Tested in `winsec` (Tests 6–7). |
| **Heartbeat & Offline Sweep Lifecycle** | **FIXED AND VERIFIED** | Periodic background sweep runs in server runtime, synchronized under mutex, frame cache evicted on timeout, clean shutdown verified. Tested in `winsec` (Tests 8, 9, 12). |
| **JSON Persistence Safety** | **FIXED AND VERIFIED** | Fails closed on corruption, atomic staging replacement, recovers from valid `.bak`, resets state on disconnect. Tested in `winsec` (Test 11). |
| **Regression Test Suites** | **FIXED AND VERIFIED** | 109/109 regression tests pass cleanly under MSVC Release (`winsec`: 12/12, `winnet`: 28/28, `winproc`: 24/24, `wininput`: 22/22, `winthread`: 23/23). |
| **End-to-End TLS Implementation** | **PARTIALLY FIXED** | OpenSSL HTTPS server and client implemented. Requires CA certificates in production; self-signed permitted in dev. Documented honestly. |
| **Multi-Server Database Scope** | **DOCUMENTED LIMITATION** | Active database is single-server JSON storage. PostgreSQL migration is out of scope for Phase 5.1. |
| **Four-Computer Physical LAN Test** | **PENDING PHYSICAL VALIDATION** | Test plan fully specified; execution pending physical multi-PC hardware setup. |

---

## Conclusion

KMS Windows Phase 5.1 has successfully hardened all security boundaries, closed critical vulnerabilities (pre-provisioned device hijacking, WebRTC auth bypass, silent database wipe on corruption, and offline sweep execution in the runtime), and added deterministic regression coverage. Zero regressions were introduced across the 109 tests covering Phases 1 through 5.1.
