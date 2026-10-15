# KMS Phase 1: Implementation Report — Critical Bug Fixes & Core Stability

## 1. Executive Summary

Phase 1 addresses critical defect clusters, architectural stability requirements, and independent audit repairs across the Karunya Monitoring System (KMS):
1. **Priority 1 (PostgreSQL Data Protection Architecture):** Inspected `resetTestDatabase()` in `tests/unit/test_main.cpp`. The previous test harness connected to whatever database was configured in `KMS_DB_*` (defaulting to `"kms_db"`) and executed destructive `DELETE FROM` statements across application tables. Implemented `kms::db::TestDatabaseSafety`:
   - Never defaults destructive cleanup to the regular application database (`"kms_db"`).
   - Positively validates the database identity (`isDesignatedTestDatabase`). Protected databases (`"kms_db"`, `"kms_dev"`, `"kms_prod"`, `"postgres"`, etc.) are strictly prohibited.
   - Fails closed when the database cannot be positively identified as an isolated test database.
   - Requires an explicitly configured test database via `KMS_TEST_DB_NAME` (e.g. `kms_test_db`) AND explicit authorization via `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1`.
   - Added automated test cases proving the test harness refuses destructive cleanup when a regular application database is configured.
2. **Priority 2 (Windows Timeout Process Isolation):** Replaced the unsafe Windows thread-detachment fallback in `runWorkerSubprocess` with genuine process isolation. Using `CreateProcessA` with `--child-worker=<scenario>`, `WaitForSingleObject`, and `TerminateProcess`, a timed-out test cannot continue running in the background, cannot access destroyed stack variables, and is terminated safely by the operating system.
3. **Priority 3 (Multithread-Safe POSIX Subprocess Isolation):** Reviewed the POSIX `fork()` implementation. In a multithreaded test executable (with background HTTP servers, logger threads, and active mutexes), executing arbitrary C++ lambdas after `fork()` risks deadlocking on inherited mutexes. Resolved this by introducing a dedicated child-process entrypoint in the test executable (`--child-worker=<scenario>`). The parent spawns the child via `fork()` + `execv()`. Between `fork()` and `execv()`, only async-signal-safe calls (`dup2`, `close`, `execv`, `_exit`) are made. The `execv` call completely replaces the child process image, guaranteeing a fresh, single-threaded execution with zero inherited locks, while preserving full observable results via pipe and hard termination with `SIGKILL`.
4. **Priority 4 (Safe Database Migration & Validation):** Refactored migration and seed tests in `test_phase1_stability.cpp` to run exclusively against designated test databases (`KMS_TEST_DB_NAME`). If `kms_db` or an unverified database is configured, the test reports `[SKIP]` with explicit setup commands. When configured with `kms_test_db`, it validates clean initialization (0 tables), sequential migrations 001, 002, and 003, schema objects and FK constraints, seed records, 100% repeat idempotency, and transaction rollback.
5. **Priority 5 (Clean Build & Full-Suite Verification):** Built all targets from a clean directory (`rm -rf build`). Executed the full automated test suite: 32 of 32 suites passed (100%), 0 failed, 10 Windows-only suites safely skipped on macOS host. Full suite execution completed in **1m 05s** (well under the 150-second limit).

---

## 2. Root Cause Analysis & Fix Details

### Priority 1: PostgreSQL Data Protection Architecture
- **Files:** `database/src/PostgresClient.hpp`, `database/src/PostgresClient.cpp`, `tests/unit/test_main.cpp`, `tests/integration/test_phase1_stability.cpp`
- **Audit Finding:**
  - `resetTestDatabase()` in `test_main.cpp` previously connected using `KMS_DB_*` and ran `DELETE FROM` on `device_assignments`, `monitoring_sessions`, `audit_logs`, `devices`, `classes`, `users`, `kms_metadata` whenever PostgreSQL was reachable.
  - This defaulted to wiping `kms_db`, which may be a shared development or production database.
- **Fix Implemented:**
  - Implemented `kms::db::TestDatabaseSafety`:
    ```cpp
    bool TestDatabaseSafety::isDesignatedTestDatabase(const std::string& dbName);
    bool TestDatabaseSafety::validateOrRefuseDestructiveCleanup(
        const PostgresConfig& config, std::string& outReason);
    ```
  - Prohibited databases: `"kms_db"`, `"kms_dev"`, `"kms_development"`, `"kms_prod"`, `"kms_production"`, `"kms_staging"`, `"kms"`, `"postgres"`, `"template0"`, `"template1"`.
  - Allowed test databases: Must explicitly contain `"test"` (e.g. `kms_test_db`, `kms_test`, `kms_unit_test`).
  - Strict authorization: `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1` must be explicitly set in the environment.
  - Updated `resetTestDatabase()`:
    - Reads `KMS_TEST_DB_NAME` (NOT `KMS_DB_NAME`).
    - If `KMS_TEST_DB_NAME` is not set, logs `[test-safety] PostgreSQL destructive cleanup skipped: KMS_TEST_DB_NAME is not set. Regular application database 'kms_db' is protected.` and skips all PostgreSQL connections.
    - If `KMS_TEST_DB_NAME` is set, calls `validateOrRefuseDestructiveCleanup()`. If refused, it skips and logs the refusal reason.
  - Automated tests in `test_phase1_stability.cpp` verify:
    1. `isDesignatedTestDatabase("kms_db") == false`
    2. `isDesignatedTestDatabase("postgres") == false`
    3. `isDesignatedTestDatabase("kms_dev") == false`
    4. `isDesignatedTestDatabase("kms_prod") == false`
    5. `isDesignatedTestDatabase("") == false`
    6. `isDesignatedTestDatabase("kms_test_db") == true`
    7. `validateOrRefuseDestructiveCleanup` on `"kms_db"` returns `false` and descriptive refusal reason.
    8. `validateOrRefuseDestructiveCleanup` on `"kms_test_db"` without `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1` returns `false`.
    9. `validateOrRefuseDestructiveCleanup` returns `true` only when both test database name and authorization flag are set.

### Priority 2: Windows Timeout Process Isolation
- **Files:** `tests/integration/test_phase1_stability.cpp`
- **Audit Finding:**
  - The previous Windows fallback in `runInSubprocessWithTimeout` detached a worker thread (`worker.detach()`) on timeout.
  - A detached worker thread capturing local objects by reference continues executing in the parent process, leading to use-after-free and memory corruption when the stack frame unwinds.
- **Fix Implemented:**
  - Implemented safe Windows process isolation in `runWorkerSubprocess()` using the Win32 Process API:
    1. Creates anonymous pipe (`CreatePipe`) for stdout/stderr redirection.
    2. Launches the test executable in a separate process: `CreateProcessA(NULL, "kms_unit_tests.exe --child-worker=<scenario> ...", ...)`.
    3. Waits for completion with hard timeout: `WaitForSingleObject(pi.hProcess, timeoutMs)`.
    4. If the process times out, terminates it immediately via `TerminateProcess(pi.hProcess, 1)`.
    5. Closes all process, thread, and pipe handles (`CloseHandle`).
  - Guarantees:
    - The runner process cannot hang indefinitely.
    - The child has a separate virtual address space; no local parent variables can be accessed.
    - Timed-out processes are killed cleanly by the kernel.
    - Subsequent tests are completely unaffected.
    - Return value explicitly marks `result.timedOut = true` and `result.completed = false`.

### Priority 3: Multithread-Safe POSIX Subprocess Isolation
- **Files:** `tests/unit/test_main.cpp`, `tests/integration/test_phase1_stability.cpp`
- **Audit Finding:**
  - The previous POSIX implementation called `fork()` and executed arbitrary C++ test lambdas directly in the child process.
  - In a multithreaded test executable (active HTTP loopback server threads, logger mutexes, libpq client pools), POSIX `fork()` duplicates only the calling thread. Any mutex held by another thread at the moment of `fork()` remains permanently locked in the child, causing potential deadlocks in heap allocations or logging.
- **Fix Implemented:**
  - Introduced a dedicated child-process worker entrypoint in `test_main.cpp`:
    ```cpp
    for (int i = 1; i < argc; ++i) {
        if (arg.rfind("--child-worker=", 0) == 0) {
            return kms::tests::runChildWorkerScenario(scenario, argc, argv);
        }
    }
    ```
  - Supported child worker scenarios:
    1. `"deliberate-stall"`: Deliberately sleeps for 10 seconds to test timeout termination.
    2. `"http-401-deadlock"`: Connects `KmsApiClient` to the specified `--port`, sets expired bearer token, sets session expired callback nesting `consumeSessionExpired()`, performs `GET /api/v1/classes`, verifies 401 response and callback execution, and exits with code 0.
  - In `runWorkerSubprocess()`:
    1. Child redirects stdout/stderr via `dup2(pipefd[1], STDOUT_FILENO)` and `dup2(pipefd[1], STDERR_FILENO)`.
    2. Immediately invokes `execv(execPath, args)`.
    3. Between `fork()` and `execv()`, ONLY async-signal-safe system calls are made.
    4. `execv` completely replaces the process image with a clean, single-threaded execution.
    5. Parent monitors the child with `waitpid(WNOHANG)`. If timed out, terminates child with `kill(pid, SIGKILL)` and reaps with `waitpid(pid, &status, 0)`.
    6. Captures child diagnostic output through the pipe.

### Priority 4: Safe Database Migration & Validation
- **Files:** `tests/integration/test_phase1_stability.cpp`
- **Verification Details:**
  - Reads `KMS_TEST_DB_NAME` from environment.
  - If `KMS_TEST_DB_NAME` is not set or matches `"kms_db"`, reports `[SKIP]` with exact setup commands (`createdb -U postgres -h 127.0.0.1 kms_test_db`).
  - When configured with `kms_test_db`:
    1. Connects to `kms_test_db` (never `kms_db`).
    2. Creates disposable isolated schema `kms_iso_test_<uuid>` and sets `search_path`.
    3. Verifies initial clean state: 0 tables in schema.
    4. Executes migrations in sequence from disk: `001_initial_schema.sql`, `002_soft_delete_unique_partial_indexes.sql`, `003_repair_missing_schema_objects.sql`.
    5. Verifies schema objects: `schema_migrations` (versions 1, 2, 3), tables, columns (`must_change_password`, `deleted`, `revision`), indexes, and foreign key constraints.
    6. Applies `001_seed_initial_data.sql` and verifies seed roles and lab classes.
    7. Re-executes migrations and seed to prove 100% idempotency.
    8. Verifies transaction rollback (uncommitted user record absent after rollback).
    9. Drops test schema with `DROP SCHEMA kms_iso_test_<uuid> CASCADE`.
    10. Verified that `kms_db` remains completely untouched.

### Priority 5: Complete Build and Test Verification
- **Fresh Configure & Build:**
  - `rm -rf build && cmake -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8`
  - Exit code: 0
  - Targets built: `kms_core`, `kms-certgen`, `kms_platform`, `kms_database`, `kms-agent`, `kms-console`, `kms-server`, `kms_unit_tests`.
- **Automated Test Run:**
  - Full suite (`./build/tests/kms_unit_tests`): 32/32 suites passed (100%), 0 failed, 10 Windows-only suites safely skipped.
  - Total elapsed time: **1m 05s** (well under the 150-second limit).
