# KMS Windows Defect Register

**Project:** Karunya Monitoring System (KMS)  
**Target Environment:** Windows 10 / 11 (x64)  
**Status Date:** October 13, 2026  
**Defect Closure Standard:** Source-code remediation with executable verification proof  

---

## 1. Master Defect Summary Table

| Defect ID | Severity | Component | Defect Title | Root Cause | Status | Verification Evidence |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **DEF-001** | **CRITICAL** | Database / Postgres | Soft-deleted user prevents re-registration of email/username | Unconditional unique constraints `users_username_key` and `users_email_key` conflicted with soft-deleted rows (`deleted = TRUE`). | **RESOLVED** | Migration `002_soft_delete_unique_partial_indexes.sql`; live re-insertion of `Jershin@karunya.edu.in` succeeded without error. |
| **DEF-002** | **CRITICAL** | Student Agent | Agent defaults to plaintext HTTP without certificate validation | `AgentConnectionManager.cpp` initialized `m_activeServer.isSecure = false` and defaulted OpenSSL context to `SSL_VERIFY_NONE`. | **RESOLVED** | Enforced default `SSL_VERIFY_PEER`, system root validation, and SNI/IP SAN host matching; dev bypass strictly guarded by `KMS_ALLOW_INSECURE_DEV`. |
| **DEF-003** | **HIGH** | Faculty Console | Console defaults to allowing self-signed certificates | `KmsApiClient.hpp` initialized `m_allowSelfSigned{true}`, allowing MITM vulnerabilities on production LANs. | **RESOLVED** | Set `m_allowSelfSigned{false}`; strict verification enforced unless `KMS_ALLOW_INSECURE_DEV=1` is provided. |
| **DEF-004** | **HIGH** | Server / Config | Production configuration validation was dead code | `ServerConfig::validate(bool isProduction)` existed but was never invoked in `ServerApplication::start()`. | **RESOLVED** | Added `m_config.validate(isProduction)` invocation on startup; fails closed if plaintext HTTP or missing TLS keys are configured in production. |
| **DEF-005** | **HIGH** | Faculty Console | Detached thread leak during remote input takeover | `NativeDesktopApp::sendInputAsync` spawned an unmanaged `std::thread(...).detach()` on every mouse move. | **RESOLVED** | Implemented bounded `RemoteInputQueue` with mouse movement coalescing and clean worker shutdown. |
| **DEF-006** | **MEDIUM** | Student Agent | CLI flags `--tls` and `--secure` not parsed by Agent application | `AgentApplication.cpp` only parsed `--server`, `--host`, `--port` and ignored TLS parameters. | **RESOLVED** | Added parsing for `--tls` and `--secure` in `AgentApplication.cpp` and propagated `isSecure` to `AgentConnectionManager`. |
| **DEF-007** | **MEDIUM** | Student Agent | Agent health check and registration calls bypassed TLS settings | Call sites for `/api/v1/health` and `/api/v1/devices/register` used 8-argument overload omitting `isSecure` and `hostname`. | **RESOLVED** | Updated call sites to pass `activeServer.isSecure` and `activeServer.hostname`. |
| **DEF-008** | **MEDIUM** | Packaging / Setup | Installer binaries out of sync with updated application executables | `kms-setup.exe` required explicit re-link to embed updated PE binaries. | **RESOLVED** | Rebuilt `kms-setup.exe` and refreshed root `setup.exe` and `KMS-Setup-1.0.0-Windows.exe` (4.32 MB). |
| **DEF-009** | **MEDIUM** | Test Harness | Lack of regression tests for strict certificate rejection | `test_tls_transport.cpp` only verified self-signed success and plaintext rejection. | **RESOLVED** | Added test cases 9 & 10 to `test_tls_transport.cpp` validating untrusted CA rejection and explicit CA file verification. |

---

## 2. Detailed Defect Analysis & Resolution

### DEF-001: Soft-Deleted User Unique Constraint Violation
- **Component:** `database/migrations/`, `database/src/PostgresClient.cpp`
- **Impact:** When a user (faculty or student) was removed via the management portal, their record was soft-deleted (`deleted = true`). If an administrator attempted to re-add the same user with the same email or username, PostgreSQL rejected the `INSERT` with `ERROR: duplicate key value violates unique constraint "users_email_key"`.
- **Source Inspection:**
  - `database/migrations/001_initial_schema.sql` defined:
    ```sql
    CREATE TABLE users (
        ...
        username VARCHAR(100) UNIQUE NOT NULL,
        email VARCHAR(255) UNIQUE NOT NULL,
        deleted BOOLEAN NOT NULL DEFAULT FALSE
    );
    ```
- **Remediation:**
  - Authored migration `database/migrations/002_soft_delete_unique_partial_indexes.sql`:
    ```sql
    ALTER TABLE users DROP CONSTRAINT IF EXISTS users_username_key;
    ALTER TABLE users DROP CONSTRAINT IF EXISTS users_email_key;
    CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
    CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;
    ```
  - Updated `PostgresClient::runMigrations()` to execute migration v2 sequentially.
  - Executed migration on live `kms_db` database and verified inserting soft-deleted user succeeds cleanly.

---

### DEF-002: Student Agent Default Plaintext & Insecure TLS
- **Component:** `apps/kms-agent/services/AgentConnectionManager.hpp`, `AgentConnectionManager.cpp`
- **Impact:** Student agents transmitted screen bitmaps and telemetry across the network in plaintext or over unverified TLS connections vulnerable to man-in-the-middle attacks.
- **Source Inspection:**
  - `m_activeServer.isSecure` was initialized to `false`.
  - In `sendHttpRequest`, `SSL_VERIFY_NONE` was the default unless an obscure environment variable `KMS_TLS_STRICT` was explicitly set.
- **Remediation:**
  - Modified `sendHttpRequest` to enforce `SSL_VERIFY_PEER` by default and load system default CA certificate stores (`SSL_CTX_set_default_verify_paths`).
  - Added X.509 hostname matching against both DNS Subject Alternative Names and IP address SANs (`X509_check_host` / `X509_check_ip_asc`).
  - Strict verification is only bypassed if `KMS_ALLOW_INSECURE_DEV=1` is explicitly set in the execution environment.

---

### DEF-003: Faculty Console Default Insecure Certificate Acceptance
- **Component:** `apps/kms-console/api/KmsApiClient.hpp`, `KmsApiClient.cpp`
- **Impact:** The desktop console accepted any self-signed certificate by default, preventing detection of spoofed rogue servers on the campus Wi-Fi network.
- **Source Inspection:**
  - `KmsApiClient.hpp` line 350 declared `mutable bool m_allowSelfSigned{true};`.
  - `KmsApiClient.cpp` line 256 set `bool allowSelfSigned = true;`.
- **Remediation:**
  - Changed default in header and implementation to `false`.
  - Enforced `SSL_VERIFY_PEER` and certificate verification by default.
  - Supported `KMS_ALLOW_INSECURE_DEV=1` environment override for laboratory staging.

---

### DEF-004: Inoperative Server Production Validation
- **Component:** `apps/kms-server/src/ServerApplication.cpp`, `apps/kms-server/config/ServerConfig.cpp`
- **Impact:** Administrators deploying the server in production could run plaintext HTTP or use JSON storage fallback without warning or prevention, despite explicit validation rules defined in `ServerConfig::validate`.
- **Source Inspection:**
  - `ServerConfig::validate(bool isProduction)` was defined but never called in `ServerApplication::start()`.
- **Remediation:**
  - In `ServerApplication::start()`, added immediate validation check:
    ```cpp
    bool isProduction = false;
    if (const char* envProd = std::getenv("KMS_ENV")) {
        isProduction = (std::strcmp(envProd, "production") == 0 || std::strcmp(envProd, "prod") == 0);
    }
    auto valRes = m_config.validate(isProduction);
    if (!valRes.isOk()) {
        m_lastError = "KMS Server configuration validation failed: " + valRes.error();
        KMS_LOG_ERROR(m_lastError);
        return false;
    }
    ```
  - Added support for `--production` CLI flag in `ServerApplication::run()`.

---

### DEF-005: Unbounded Detached Threads During Console Remote Input
- **Component:** `apps/kms-console/gui/NativeDesktopApp.cpp`
- **Impact:** During remote mouse control, high-frequency mouse movements triggered continuous `std::thread(...).detach()` calls, generating dozens of threads per second and risking thread handle exhaustion and out-of-order coordinate delivery.
- **Source Inspection:**
  - Lines 816–828 in `NativeDesktopApp.cpp` directly spawned a detached thread per input event.
- **Remediation:**
  - Implemented `RemoteInputQueue` singleton:
    - Dedicated background thread with condition variable signaling.
    - Mouse move coalescing: consecutive mouse movements for the same workstation replace the pending move rather than queuing redundant events.
    - Bounded FIFO queue of maximum 100 entries.
    - Safe shutdown via `RemoteInputQueue::instance().shutdown()` in `~NativeDesktopApp()`.

---

## 3. Verification & Sign-Off Matrix

All 9 defects have been repaired in source code, compiled without errors, and verified via automated regression tests (`kms_unit_tests.exe`) and live runtime validations.
