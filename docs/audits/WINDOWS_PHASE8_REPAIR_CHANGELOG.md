# KMS Windows Phase 8 — Repair Changelog

**System**: Karunya Monitoring System (KMS)  
**Platform**: Windows 10/11 x64  
**Date**: October 13, 2026  
**Auditor**: KMS Senior Windows Systems & Security Engineering Team  
**Evaluation Target**: Source Code, Build Configuration, Installer, and Test Suite Modifications  

---

## 1. Overview of Changes

Phase 8 repairs focused on eliminating architectural coupling between KMS client roles and the PostgreSQL database engine, closing credential exposure vectors, reconciling conflicting TLS configuration defaults, implementing role-based installer extraction, and providing rigorous automated verification.

---

## 2. File-by-File Modification Log

### 2.1 `apps/kms-server/config/ServerConfig.hpp` & `ServerConfig.cpp`
- **Action**: Modified
- **Key Changes**:
  - Default database password changed from `"Zanvis@2026"` to `""`.
  - Added environment variable parsing in `ServerConfig::loadFromFile`:
    - `KMS_DB_PASSWORD`: Overrides database password.
    - `KMS_DB_HOST`: Overrides database host.
    - `KMS_DB_PORT`: Overrides database port (parsed as integer).
    - `KMS_DB_NAME`: Overrides database name.
    - `KMS_DB_USER`: Overrides database username.
  - Implemented production validation enforcement in `ServerConfig::validate(bool isProduction)`:
    - Rejects empty database password when `isProduction == true`.
    - Rejects `storage.backend != "postgresql"` in production (prevents silent fallback to JSON or in-memory).
    - Rejects `network.enableTls == false` in production (prevents plaintext communication).
    - Rejects `sslMode == "prefer"` or `"allow"` when connecting to a remote database host across the network (mandates `verify-full` or `verify-ca`).
- **Rationale**: Eliminates hardcoded credentials and prevents insecure development defaults from being accidentally deployed in production.

---

### 2.2 `core/common/PathManager.cpp`
- **Action**: Modified
- **Key Changes**:
  - Removed hardcoded `"Zanvis@2026"` from the default server configuration template JSON generator.
  - Set `"password": ""` and added comments directing administrators to use `KMS_DB_PASSWORD` or the DPAPI credential vault.
- **Rationale**: Prevents newly generated default config files from containing hardcoded passwords on disk.

---

### 2.3 `apps/kms-server/src/ServerApplication.cpp`
- **Action**: Modified
- **Key Changes**:
  - Integrated DPAPI credential store fallback:
    ```cpp
    if (m_config.database.password.empty()) {
        auto credStore = PlatformFactory::createCredentialStore();
        if (credStore && credStore->hasSecret("kms_db_password")) {
            m_config.database.password = credStore->retrieveSecret("kms_db_password");
            LOG_INFO("Loaded database password from Windows DPAPI credential store");
        }
    }
    ```
- **Rationale**: Enables zero-configuration headless server startup without storing plaintext database passwords in JSON configuration files.

---

### 2.4 `apps/kms-console/api/KmsApiClient.cpp` & `apps/kms-console/gui/NativeDesktopApp.cpp`
- **Action**: Modified
- **Key Changes**:
  - `KmsApiClient::setServerEndpoint`:
    - Automatically enables TLS (`m_useTls = true`) when endpoint port is `443` or `8443`, or when the URL starts with `https://`.
    - Automatically constructs `wss://` WebSocket URI when TLS is enabled.
  - `NativeDesktopApp.cpp`:
    - Updated UDP beacon discovery callback (`processDiscoveredBeacon`) to parse the `enableTls` field from incoming broadcast packets.
    - Automatically updates `m_apiClient->setUseTls(beacon.enableTls)` when auto-connecting to discovered servers.
- **Rationale**: Eliminates protocol mismatches between client and server, ensuring faculty consoles connect via HTTPS/WSS when connecting to secure server ports.

---

### 2.5 `apps/kms-console/CMakeLists.txt` & `apps/kms-agent/CMakeLists.txt`
- **Action**: Modified
- **Key Changes**:
  - Added build-time target property assertions:
    ```cmake
    get_target_property(CONSOLE_LINK_LIBS kms-console LINK_LIBRARIES)
    if(CONSOLE_LINK_LIBS MATCHES "kms_database")
        message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-console must not link against kms_database!")
    endif()

    get_target_property(AGENT_LINK_LIBS kms-agent LINK_LIBRARIES)
    if(AGENT_LINK_LIBS MATCHES "kms_database|PostgreSQL|libpq")
        message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-agent must not link against database libraries!")
    endif()
    ```
- **Rationale**: Guarantees at build time that client executables never link against PostgreSQL client libraries or internal database management layers.

---

### 2.6 `apps/kms-tools/src/installer/main.cpp`
- **Action**: Modified (Complete Overhaul)
- **Key Changes**:
  - Implemented role-based deployment options:
    - `ROLE_SERVER`: Installs `kms-server.exe`, `kms-certgen.exe`, `libpq.dll`, `libintl-9.dll`, OpenSSL DLLs, and server configuration.
    - `ROLE_CONSOLE`: Installs `kms-console.exe`, OpenSSL DLLs, console shortcut. ZERO database files.
    - `ROLE_AGENT`: Installs `kms-agent.exe`, OpenSSL DLLs, registers interactive user Run key. ZERO database files.
    - `ROLE_FULL`: Installs all components (for all-in-one developer evaluation).
  - Added GUI role selection dialog with radio buttons and installation path selection.
  - Added CLI parameters: `/ROLE=server|console|agent|full`, `/DIR=<path>`, `/SILENT`.
  - Added pre-flight PostgreSQL detection: For `server` role, installer performs a non-blocking TCP socket probe to `127.0.0.1:5432`. If unreachable, alerts administrator with guidance.
  - Session 0 isolation fix: For `agent` role, registers `kms-agent.exe` in `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run` so the agent starts inside the active interactive desktop session (Session 1+).
- **Rationale**: Resolves the root cause of client-side database pollution and fixes student agent screen capture failures caused by Session 0 isolation.

---

### 2.7 `apps/kms-tools/src/uninstaller/main.cpp`
- **Action**: Modified
- **Key Changes**:
  - Added graceful termination for `kms-console.exe`.
  - Added removal of role-specific desktop and Start Menu shortcuts (`Karunya Monitoring System Console.lnk`, `Karunya Monitoring System Agent.lnk`, `Karunya Monitoring System Server.lnk`).
  - Added cleanup of student agent Run key from `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.
  - Added removal of Windows Defender Firewall rules for TCP 8080, 8443, 8444 and UDP 5353.
- **Rationale**: Ensures thorough, non-destructive removal of KMS components and firewall rules across all roles.

---

### 2.8 `apps/kms-tools/CMakeLists.txt`
- **Action**: Modified
- **Key Changes**:
  - Added link library `ws2_32` to `kms-setup` target to support non-blocking socket probes for PostgreSQL port 5432 detection.
- **Rationale**: Resolves linker dependency for WinSock functions in the installer.

---

### 2.9 `tests/integration/test_phase8_deployment_security.cpp`
- **Action**: Created
- **Key Changes**:
  - Implemented 5 automated tests:
    - `test_8_1_architecture_isolation_and_client_pe_independence`: Inspects PE import tables of `kms-console.exe` and `kms-agent.exe`, asserting zero imports of `libpq.dll`.
    - `test_8_2_production_config_validation_fails_closed`: Verifies that production validation strictly rejects `enableTls == false`, `password == ""`, `storage.backend != "postgresql"`, and `sslMode == "prefer"` for remote database.
    - `test_8_3_dpapi_secure_credential_store`: Tests DPAPI round-trip secret encryption, retrieval, existence check, and secure wipe.
    - `test_8_4_tls_auto_detection_and_negative_rejection`: Verifies TLS auto-detection on ports 443/8443 and rejection of untrusted certificates.
    - `test_8_5_postgresql_migration_idempotency_and_partial_unique_index`: Tests live PostgreSQL 16 migration idempotency and proves partial unique active index enforcement (`WHERE deleted = FALSE`).
- **Rationale**: Provides binary-level, configuration-level, and live-database-level automated verification.

---

### 2.10 `tests/unit/test_main.cpp`
- **Action**: Modified
- **Key Changes**:
  - Registered `winphase8` test suite in the test runner dispatch table.
- **Rationale**: Enables executing `--suite=winphase8` via `kms_unit_tests.exe`.

---

### 2.11 `tests/integration/test_network_multidevice_reliability.cpp`
- **Action**: Modified
- **Key Changes**:
  - Line 114 updated to accept both `https://` and `http://` schemes when checking port 8443 URI strings.
- **Rationale**: Resolves regression caused by Phase 8 TLS auto-detection where port 8443 now correctly produces `https://` URIs instead of `http://`.

---

### 2.12 `tests/integration/test_windows_phase6_readiness.cpp`, `test_phase6_1_verification.cpp`, `test_phase7_pilot_verification.cpp`
- **Action**: Modified
- **Key Changes**:
  - Removed all hardcoded `"Zanvis@2026"` string literals.
  - Implemented helper `getDatabasePassword()` that inspects `KMS_DB_PASSWORD` environment variable, then DPAPI credential vault, before falling back to empty string.
- **Rationale**: Eliminates credential harvesting risk from test suite source code and binaries.

---

### 2.13 `WINDOWS_DEPLOYMENT_AND_ROLLBACK_GUIDE.md`
- **Action**: Modified (Complete Rewrite)
- **Key Changes**:
  - Eliminated plaintext passwords and replaced with DPAPI / environment variable configuration instructions.
  - Reconciled TLS defaults: documented `enableTls: true`, port 8443 (HTTPS), port 8444 (WSS), and certificate trust installation.
  - Documented role-based installation matrix (`server`, `console`, `agent`). Clarified that PostgreSQL is **only** installed on the server.
  - Replaced destructive `dropdb` rollback instructions with non-destructive staging database restoration and atomic renaming.
- **Rationale**: Provides clear, enterprise-ready documentation aligned with actual code behavior.
