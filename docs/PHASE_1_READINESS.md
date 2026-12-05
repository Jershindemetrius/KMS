# KMS Phase 1A Readiness & Baseline Status Report

## 1. Readiness Conclusion

> **READINESS STATUS**: **PHASE 1A COMPLETE — READY FOR PHASE 1B**
>
> The Karunya Monitoring System (KMS) Phase 1A baseline is fully stabilized, verified from clean builds on both Debug and Release configurations with 0 compiler warnings and 0 errors, hardened against credential leakage, and validated via explicit non-`assert()` test macros across all core, integration, and two-server propagation scenarios.

---

## 2. Architecture & Lifecycle Implementation

### A. Real Server Application Startup & Shutdown Wiring
File: `apps/kms-server/src/ServerApplication.cpp`
- **Startup Order**:
  1. `PathManager` environment initialization & logger binding
  2. `acquireAuthorityLock()` registration (directory lock with owner PID tracking)
  3. `DatabaseManager` persistent storage initialization
  4. `ServerConfig` configuration load
  5. Peer sync token resolution (`m_config.network.syncToken` $\rightarrow$ `KMS_SYNC_TOKEN` $\rightarrow$ persistent `PeerSyncService::ensureSyncTokenInitialized()`)
  6. `PeerSyncService::instance().setSyncToken(token)`
  7. `PeerSyncService::instance().start(httpPort, discoveryPort)`
  8. `MasterDiscoveryBroadcaster::instance().start(httpPort, discoveryPort)`
  9. `HttpServer` binding and route registration (`ApiController::registerRoutes`)
  10. Native GUI initialization (headless-safe)
- **Shutdown Order**:
  1. `MasterDiscoveryBroadcaster::instance().stop()`
  2. `PeerSyncService::instance().stop()`
  3. `HttpServer::stop()`
  4. `releaseAuthorityLock()`

### B. Campus Peer Sync Token Strategy
File: `apps/kms-server/services/PeerSyncService.cpp`
- Allowed Sources:
  1. Configured `ServerConfig::network::syncToken`
  2. Environment variable `KMS_SYNC_TOKEN`
  3. Cryptographically secure random 48-character token via `ensureSyncTokenInitialized()`
- Hardcoded default secrets are eliminated.
- The sync token is never logged or exposed via diagnostic APIs.
- Runtime sync token (`data/sync_token.txt`) and runtime database (`data/kms_database.json`) are excluded from repository tracking and ignored in `.gitignore`.

### C. Peer Password-Hash Replication & Plaintext Eradication
Files: `database/src/DatabaseManager.cpp`, `core/authentication/UserRecord.hpp`, `apps/kms-server/services/AuthService.cpp`
- **Replication Rationale**: Salted Argon2id `passwordHash` replication is strictly required to enable offline multi-server campus authentication across lab buildings without an external internet connection. When students or faculty roam between labs (Server A and Server B), each local server can verify credentials locally via `CryptoUtils::verifyPassword()`.
- **Protection Boundaries**:
  - Replicated strictly across authenticated peer channels (`X-KMS-Sync-Token` protected).
  - Never logged to console or log files.
  - Never exposed to browser clients (filtered out by `UserResponseDto`).
  - Never returned by `/api/v1/users` or any client-facing REST endpoint.
- **Plaintext Eradication**: `dobPassword` has been eradicated from disk serialization, database load paths, and UI registration flows. Authentication strictly verifies `password` $\rightarrow$ `CryptoUtils::verifyPassword()` $\rightarrow$ `stored passwordHash`.

### D. Multi-Server Peer Propagation & Conflict Resolution
File: `tests/integration/test_server_api.cpp`
- **Two Real Server Sockets**: Validated with Server A (port 19182) and Server B (port 19180/19185).
- **CRUD Propagation**:
  - Server A creates Faculty (`testfaculty@karunya.edu`) & Student (`teststudent@karunya.edu`).
  - Server B syncs and lists both on `GET /api/v1/users`.
  - Server A updates Faculty $\rightarrow$ Server B receives updated profile.
  - Server A deletes Student $\rightarrow$ Server B excludes Student from user list, preserves internal tombstone (`deleted=true`), and rejects subsequent login attempts with HTTP 401.
- **Runtime Auth Reload**: `AuthService::instance().reloadFromDatabase()` runs upon peer merge, allowing immediate login of propagated accounts without process restart. `/api/v1/auth/me` returns verified `userId`, `email`, `fullName`, and `role`.
- **Revision & Tombstone Protection**:
  - Revision 10 cannot overwrite Revision 11.
  - Tombstone (Revision 12 `deleted=true`) cannot be resurrected by Revision 11/12 (`deleted=false`).
  - `updatedAtMs` tie-breaking correctly breaks revision ties (older timestamp rejected, newer timestamp accepted).
- **HTTP Error Diagnostics**:
  - 200 $\rightarrow$ `SUCCESS`
  - 401/403 $\rightarrow$ `AUTH_FAILED` (token never exposed in error text)
  - 404 $\rightarrow$ `ENDPOINT_FAILED`
  - 500 $\rightarrow$ `SERVER_FAILED`
  - Network failure $\rightarrow$ `NETWORK_FAILED`
  - Error bodies are never parsed as valid database payloads.

### E. Linux X11 and XTest Build Detection
Files: `platform/CMakeLists.txt`, `platform/linux/LinuxPlatformImplementations.cpp`
- `X11_XTest` extension detection is decoupled from base `X11`.
- `HAVE_X11_XTEST=1` is defined and `X11_XTest_LIB` linked only when XTest headers and libraries are present.
- Source code conditionally includes `<X11/extensions/XTest.h>` and provides safe fallbacks when XTest is absent.

---

## 3. Scope Boundaries (Strict Phase 1A)

The following components remain reserved for Phase 1B and subsequent phases:
- **Phase 1B Agent Transport**: WebSocket/WSS control transport socket.
- **WebRTC**: Live screen streaming and grid transport.
- **Remote Control**: Remote keyboard/mouse injection and active screen manipulation.

---

## 4. Verification Evidence & Test Matrix

| Check | Target / Suite | Configuration | Result |
| :--- | :--- | :--- | :--- |
| **Clean Debug Compilation** | `cmake -S . -B build` | MSVC 2026 / C++20 | **PASS** (0 warnings, 0 errors) |
| **Clean Release Compilation** | `cmake -S . -B build-release` | MSVC 2026 / C++20 | **PASS** (0 warnings, 0 errors) |
| **Debug Direct Tests** | `kms_unit_tests.exe` | Debug (`build`) | **PASS** (100% tests passed) |
| **Release Direct Tests** | `kms_unit_tests.exe` | Release (`build-release`) | **PASS** (100% tests passed, NDEBUG-safe) |
| **CTest Debug** | `ctest --test-dir build` | Debug | **PASS** (1/1 passed) |
| **CTest Release** | `ctest --test-dir build-release` | Release | **PASS** (1/1 passed, ~7.16s) |
| **60-Device Scale Test** | Heartbeat Concurrency | Release | **PASS** (60 concurrent devices in ~2.6s) |
| **Two-Server Propagation** | Loopback P2P Mesh | Debug & Release | **PASS** (CREATE, UPDATE, DELETE, Auth, Stale Rev) |
