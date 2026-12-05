# KMS Windows Repair Changelog

**Repository:** KMS (Karunya Monitoring System)  
**Branch / Target:** Windows C++20 Release Subsystem  
**Date:** October 13, 2026  
**Auditor / Engineer:** Senior Windows C++ Core & Security Engineering  

This changelog records all source-code modifications made to repair defects identified during the master audit. Every change is tracked by file path, functions modified, rationale, and exact code differential.

---

## 1. Database & Persistence Layer

### 1.1 `database/migrations/002_soft_delete_unique_partial_indexes.sql` (NEW FILE)
- **Status:** Created new migration script.
- **Rationale:** Allow re-registering previously deleted users without colliding with unconditional unique constraints on `username` and `email`.
- **Contents:**
  ```sql
  -- Migration 002: Soft-Delete Partial Unique Indexes for Users
  -- Replaces unconditional unique constraints with conditional indexes
  -- allowing soft-deleted accounts (deleted = TRUE) to be re-added.

  ALTER TABLE users DROP CONSTRAINT IF EXISTS users_username_key;
  ALTER TABLE users DROP CONSTRAINT IF EXISTS users_email_key;

  CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
  CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;
  ```

### 1.2 `database/src/PostgresClient.cpp`
- **Functions Modified:** `PostgresClient::runMigrations()`
- **Rationale:** Automatically execute migration v2 on database connection if not yet applied.
- **Diff Summary:**
  ```cpp
  // Migration v2: Soft-delete partial unique indexes
  if (currentVersion < 2) {
      std::string m2Sql = R"(
          ALTER TABLE users DROP CONSTRAINT IF EXISTS users_username_key;
          ALTER TABLE users DROP CONSTRAINT IF EXISTS users_email_key;
          CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
          CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;
          INSERT INTO schema_migrations (version, name) VALUES (2, 'soft_delete_unique_partial_indexes');
      )";
      auto res2 = execute(m2Sql);
      if (!res2.isOk()) {
          KMS_LOG_ERROR("PostgreSQL schema migration v2 failed: " + res2.error());
          return res2;
      }
      KMS_LOG_INFO("PostgreSQL schema migration v2 applied successfully.");
  }
  ```

---

## 2. Student Agent Subsystem

### 2.1 `apps/kms-agent/services/AgentConnectionManager.hpp`
- **Functions Modified:** `setServerEndpoint(const std::string& host, uint16_t port, bool isSecure = false)`
- **Rationale:** Accept TLS configuration parameter for server endpoint.
- **Diff Summary:**
  ```diff
  - void setServerEndpoint(const std::string& host, uint16_t port);
  + void setServerEndpoint(const std::string& host, uint16_t port, bool isSecure = false);
  ```

### 2.2 `apps/kms-agent/services/AgentConnectionManager.cpp`
- **Functions Modified:** `sendHttpRequest`, `setServerEndpoint`, `stateMachineLoop`
- **Rationale:** Enforce peer certificate validation by default, match hostnames/SANs, and propagate TLS flags through all HTTP requests.
- **Diff Summary:**
  - Added `bool isSecure = false, const std::string& expectedHost = ""` to `sendHttpRequest`.
  - Added `SSL_CTX_set_default_verify_paths(sslCtx)` and `SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER, nullptr)` when CA file is not specified.
  - Added X.509 hostname matching via `X509_check_host` and `X509_check_ip_asc`.
  - Updated health check and device registration call sites in `stateMachineLoop()` to pass `activeServer.isSecure, activeServer.hostname`.

### 2.3 `apps/kms-agent/src/AgentApplication.cpp`
- **Functions Modified:** `AgentApplication::run`
- **Rationale:** Parse `--tls` and `--secure` command line arguments, check configuration file and environment variables, and pass `isSecure` into `setServerEndpoint`.
- **Diff Summary:**
  ```cpp
  bool cliSecure = false;
  for (int i = 1; i < argc; ++i) {
      std::string_view arg(argv[i]);
      if (arg == "--tls" || arg == "--secure") {
          cliSecure = true;
      } ...
  }
  ...
  if (serverPort == 443 || serverPort == 8443) {
      isSecure = true;
  }
  m_connManager->setServerEndpoint(serverHost, serverPort, isSecure);
  ```

---

## 3. Faculty Console Subsystem

### 3.1 `apps/kms-console/api/KmsApiClient.hpp`
- **Members Modified:** `m_allowSelfSigned`
- **Rationale:** Change default security posture from permissive (self-signed accepted) to strict (peer verification enforced).
- **Diff Summary:**
  ```diff
  - mutable bool m_allowSelfSigned{true};
  + mutable bool m_allowSelfSigned{false};
  ```

### 3.2 `apps/kms-console/api/KmsApiClient.cpp`
- **Functions Modified:** `KmsApiClient::request`
- **Rationale:** Default `allowSelfSigned` to `false` and support `KMS_ALLOW_INSECURE_DEV=1` environment variable.
- **Diff Summary:**
  ```cpp
  bool allowSelfSigned = false;
  {
      std::lock_guard<std::mutex> lock(m_mutex);
      ...
      allowSelfSigned = m_allowSelfSigned;
  }
  if (!allowSelfSigned) {
      if (const char* envInsecure = std::getenv("KMS_ALLOW_INSECURE_DEV")) {
          allowSelfSigned = (std::strcmp(envInsecure, "1") == 0 || std::strcmp(envInsecure, "true") == 0);
      }
  }
  ```

### 3.3 `apps/kms-console/gui/NativeDesktopApp.cpp`
- **Functions Modified:** `~NativeDesktopApp()`, `sendInputAsync()`
- **Classes Added:** `RemoteInputQueue`
- **Rationale:** Eliminate unmanaged `std::thread(...).detach()` in `sendInputAsync` to prevent thread handle leaks during mouse movement during remote control.
- **Diff Summary:**
  - Implemented `RemoteInputQueue` with a single worker thread and bounded FIFO queue.
  - Added mouse movement coalescing: when high-frequency `WM_MOUSEMOVE` events are queued for the same workstation, previous un-dispatched coordinates are replaced by the newest coordinate.
  - Replaced `std::thread(...).detach()` with `RemoteInputQueue::instance().enqueue(...)`.
  - Added clean shutdown join in `~NativeDesktopApp()`.

---

## 4. Headless Server Subsystem

### 4.1 `apps/kms-server/src/ServerApplication.cpp`
- **Functions Modified:** `ServerApplication::start()`, `ServerApplication::run()`
- **Rationale:** Enforce server configuration validation upon startup; parse `--production` CLI argument.
- **Diff Summary:**
  ```cpp
  bool isProduction = false;
  if (const char* envProd = std::getenv("KMS_ENV")) {
      isProduction = (std::strcmp(envProd, "production") == 0 || std::strcmp(envProd, "prod") == 0);
  } else if (const char* envProd2 = std::getenv("KMS_PRODUCTION")) {
      isProduction = (std::strcmp(envProd2, "1") == 0 || std::strcmp(envProd2, "true") == 0);
  }

  auto valRes = m_config.validate(isProduction);
  if (!valRes.isOk()) {
      m_lastError = "KMS Server configuration validation failed: " + valRes.error();
      KMS_LOG_ERROR(m_lastError);
      return false;
  }
  ```

---

## 5. Test Harness & Regression Suite

### 5.1 `tests/integration/test_tls_transport.cpp`
- **Functions Modified:** `testTlsTransportFullSuite()`
- **Rationale:** Add test cases for strict peer certificate rejection of untrusted self-signed certificates and verification success with trusted CA bundles.
- **Diff Summary:**
  - Added Test Case 9: Verify `strictClient` with `setAllowSelfSigned(false)` rejects un-anchored self-signed certificate.
  - Added Test Case 10: Verify `strictClient` with explicit `setTlsCaPath(certPath)` successfully establishes connection.

---

## 6. Windows Packaging & Installer

### 6.1 `apps/kms-tools/kms-setup.exe`, `setup.exe`, `KMS-Setup-1.0.0-Windows.exe`
- **Rationale:** Recompile setup binary embedding updated release executables with all source fixes.
- **Status:** All binaries synchronized (4,527,616 bytes).
