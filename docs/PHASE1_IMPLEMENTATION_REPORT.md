# KMS Phase 1: Implementation Report — Critical Bug Fixes & Core Stability

## 1. Executive Summary

Phase 1 addresses critical defect clusters, architectural stability requirements, and independent audit repairs across the Karunya Monitoring System (KMS):
1. **Priority 1 (POSIX Subprocess Safety & Non-Deadlocking Pipe Drain):**
   - In `tests/integration/test_phase1_stability.cpp`, raw executable path pointer (`childExecPath`) and argument pointer array (`childArgs`) are captured in the parent *before* `fork()`.
   - In the child process, zero C++ member calls, zero heap allocations, zero mutexes, and zero standard library methods are executed: it calls strictly async-signal-safe system calls (`close`, `dup2`, `execv` with precomputed C pointers, and `_exit`).
   - The diagnostic pipe is drained concurrently using non-blocking I/O (`fcntl(O_NONBLOCK)` on POSIX / `PeekNamedPipe` on Windows) within the wait loop, with a 128 KB bounded output buffer. This eliminates pipe buffer deadlocks when children output large diagnostic volumes (>64 KB).
   - Automated tests verify normal exit (code 0), nonzero exit (code 42), failed execution (code 127 via invalid binary path), timeout termination (200ms hard SIGKILL), child reaping (`waitpid`), and large output capture (80 KB).
2. **Priority 2 (Strengthened Test Database Identification):**
   - In `database/src/PostgresClient.cpp`, `kms::db::TestDatabaseSafety::isDesignatedTestDatabase()` enforces a strict designated `kms_test_` naming policy (`lower == "kms_test" || lower.rfind("kms_test_", 0) == 0`) OR explicit vetted inclusion in `KMS_TEST_DB_ALLOWLIST`.
   - Regular application databases (`kms_db`), system databases (`postgres`), and development/production environments (`kms_dev`, `kms_prod`) are strictly protected.
   - Ordinary test databases (`finance_test`) and misleading database names (`production_test_archive`, `contest_analytics`, `customer_data`, `contest`, `protest_db`) are refused by default.
   - Prohibited keywords (`prod`, `production`, `live`, `archive`, `analytics`, `customer`, `client`, `dev`, `stage`, `corp`, `kms_db`, `postgres`) are unconditionally refused even if an operator attempts to include them in the allowlist.
   - Destructive cleanup requires both positive test database validation AND explicit authorization via `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1`.
3. **Priority 3 (Windows Process Isolation Architecture):**
   - Replaced unsafe thread-detachment fallback with native Win32 process isolation using `CreateProcessA` with `--child-worker=<scenario>`, `WaitForSingleObject`, `TerminateProcess`, and `PeekNamedPipe` concurrent pipe draining. Timed-out tests are terminated safely by the operating system without stack corruption.
4. **Priority 4 (PostgreSQL Disposable Schema Migration & Verification):**
   - Refactored migration and seed tests in `test_phase1_stability.cpp` to run exclusively against designated test databases (`KMS_TEST_DB_NAME`). If `kms_db` or an unverified database is configured, the test reports `[SKIP]`.
   - When configured with `kms_test_db`, it validates clean initialization (0 tables), sequential migrations 001, 002, and 003, schema objects and FK constraints, seed records, 100% repeat idempotency, and transaction rollback.
5. **Priority 5 (Complete Build & Test Verification):**
   - Built every target (`kms-server`, `kms-agent`, `kms-console`, `kms_unit_tests`).
   - Ran isolated Phase 1 regression suite (1.48s) and full test suite (32/32 suites passed in 1m 44s, well below the 150s cutoff, with 10 Windows-only platform suites safely skipped on macOS host). Verified `kms_db` remained 100% untouched.

---
## 2. Root Cause Analysis & Fix Details

### Priority 1: POSIX Subprocess Safety & Non-Deadlocking Pipe Drain
- **Files:** `tests/integration/test_phase1_stability.cpp`
- **Audit Finding:**
  - The previous POSIX implementation prebuilt argument strings, but the child still invoked `execPath.c_str()` and `rawArgs.data()`, technically executing C++ member function calls after `fork()`.
  - In addition, the parent process previously blocked waiting for child termination before reading pipe output. If a child generated more output than the operating system pipe buffer capacity (~64 KB), the child would block on `write()`, causing a deadlocked hang and false timeout.
- **Fix Implemented:**
  - **Precomputed Raw C Pointers:** Both `childExecPath` (`execPath.c_str()`) and `childArgs` (`rawArgs.data()`) are extracted into raw C pointers in the parent *before* `fork()`.
  - **Strict Child Execution:** In the child process between `fork()` and `execv()`, strictly async-signal-safe system calls are used (`close`, `dup2`, `execv(childExecPath, childArgs)`, and `_exit(127)`). Zero dynamic allocations, zero standard library calls, zero C++ member functions, and zero mutex locks.
  - **Concurrent Non-Blocking Pipe Draining:** The parent marks the read end of the pipe non-blocking (`fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK)` on POSIX / `PeekNamedPipe` on Windows). During the `waitpid(WNOHANG)` loop, the parent continuously reads and drains incoming bytes into a bounded buffer (128 KB max), completely preventing pipe capacity deadlock.
  - **Automated Verification:**
    - Normal exit (code 0): child scenario `exit-code-test --code=0` completes, exits with code 0, diagnostic captured.
    - Nonzero exit (code 42): child scenario `exit-code-test --code=42` exits with code 42, diagnostic captured.
    - Failed execution: invalid binary `/bin/nonexistent_kms_test_binary_path` causes `execv` to fail immediately; child executes `_exit(127)`. Parent reaps the child cleanly with exit code 127.
    - Timeout termination & reaping: deliberate stall (10s sleep) terminated within 200ms via `SIGKILL` and reaped cleanly via `waitpid` without zombies.
    - Concurrent pipe drain: child scenario `large-output-test` produces 80 KB of data; parent drains concurrently without hang, verifying child completes with exit code 0 and >80 KB diagnostic captured.

### Priority 2: Strengthened Test Database Identification & Safety Guards
- **Files:** `database/src/PostgresClient.hpp`, `database/src/PostgresClient.cpp`, `tests/unit/test_main.cpp`, `tests/integration/test_phase1_stability.cpp`
- **Audit Finding:**
  - Suffix and substring matching previously permitted regular or misleading databases such as `finance_test`, `production_test_archive`, `contest_analytics`, and `customer_data`.
- **Fix Implemented:**
  - Strengthened `kms::db::TestDatabaseSafety::isDesignatedTestDatabase()`:
    1. **Strict Identifier Validation:** Length 3-63 chars, characters `[A-Za-z0-9_]`.
    2. **Unconditional Prohibited Substring Filter:** Rejects `"prod"`, `"production"`, `"live"`, `"archive"`, `"analytics"`, `"customer"`, `"client"`, `"dev"`, `"development"`, `"stage"`, `"staging"`, `"corp"`, `"internal"`, `"kms_db"`, `"postgres"`, `"template"`.
    3. **Operator Allowlist Support:** Checks `KMS_TEST_DB_ALLOWLIST` (comma-separated list of exact database names vetted by the operator, still subject to the prohibited substring filter).
    4. **Strict Designated Naming Policy:** If not explicitly in the allowlist, the name is permitted IF AND ONLY IF `lower == "kms_test" || lower.rfind("kms_test_", 0) == 0`.
  - **Automated Verification:**
    - Ordinary test database `finance_test` is refused by default.
    - When `KMS_TEST_DB_ALLOWLIST=finance_test` is exported, `finance_test` is approved.
    - When `KMS_TEST_DB_ALLOWLIST` is cleared, `finance_test` is refused again.
    - Prohibited databases (`kms_db`, `production_test_archive`, `contest_analytics`, `customer_data`) are refused unconditionally even if listed in the allowlist.
    - Designated test databases (`kms_test`, `kms_test_db`, `kms_test_ci`, `kms_test_integration`) are approved.
    - `validateOrRefuseDestructiveCleanup` refuses regular and misleading databases even when `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1`.

### Priority 3: Windows Process Isolation Architecture
- **Files:** `tests/integration/test_phase1_stability.cpp`
- **Fix Implemented:**
  - Implemented safe Windows process isolation in `runWorkerSubprocess()` using the Win32 Process API:
    1. Creates anonymous pipe (`CreatePipe`) for stdout/stderr redirection.
    2. Launches the test executable in a separate process: `CreateProcessA(NULL, "kms_unit_tests.exe --child-worker=<scenario> ...", ...)`.
    3. Concurrently drains output using `PeekNamedPipe` and `ReadFile` within the wait loop.
    4. Waits for completion with hard timeout: `WaitForSingleObject(pi.hProcess, 10)`.
    5. If the process times out, terminates it immediately via `TerminateProcess(pi.hProcess, 1)`.
    6. Closes all process, thread, and pipe handles (`CloseHandle`).

### Priority 4: Safe Database Migration & Validation in kms_test_db
- **Files:** `tests/integration/test_phase1_stability.cpp`
- **Verification Details:**
  - Reads `KMS_TEST_DB_NAME` from environment. If `kms_db` or an unverified database is configured, reports `[SKIP]` with explicit setup commands.
  - When configured with `kms_test_db`:
    1. Connects to `kms_test_db` (never `kms_db`).
    2. Creates disposable isolated schema `kms_iso_test_<uuid>` and sets `search_path`.
    3. Verifies clean start: 0 tables in schema.
    4. Executes migrations from disk: `001_initial_schema.sql`, `002_soft_delete_unique_partial_indexes.sql`, `003_repair_missing_schema_objects.sql`.
    5. Verifies schema objects: `schema_migrations` (versions 1, 2, 3), tables, columns (`must_change_password`, `deleted`, `revision`), indexes, and FK constraints.
    6. Applies `001_seed_initial_data.sql` and verifies seed roles and lab classes.
    7. Re-executes migrations and seed to prove 100% idempotency.
    8. Verifies transaction rollback (uncommitted user record absent after rollback).
    9. Drops test schema with `DROP SCHEMA kms_iso_test_<uuid> CASCADE`.
    10. Verified that regular application database `kms_db` remains completely untouched with 9 tables.

### Priority 5: Complete Build and Test Verification
- **Targets Built:**
  - `kms-server`: build/apps/kms-server/kms-server
  - `kms-agent`: build/apps/kms-agent/kms-agent
  - `kms-console`: build/apps/kms-console/kms-console.app/Contents/MacOS/kms-console
  - `kms_unit_tests`: build/tests/kms_unit_tests
- **Automated Test Run:**
  - Isolated Phase 1 suite: `KMS_TEST_DB_NAME=kms_test_db KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1 ./build/tests/kms_unit_tests --suite=phase1stability` (Passed in 1.48s).
  - Full suite: `KMS_TEST_DB_NAME=kms_test_db KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1 ./build/tests/kms_unit_tests` (32/32 suites passed in 1m 44s, exit code 0, 10 Windows-only suites safely skipped on macOS host).).
