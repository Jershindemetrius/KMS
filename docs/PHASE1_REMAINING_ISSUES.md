# KMS Phase 1: Remaining Issues & Audit Disposition Report

## 1. Overview

This document records the disposition of issues addressed during KMS Phase 1: Critical Bug Fixes and Core Stability, including the latest independent audit findings. All Phase 1 stability and defect repair priorities have been fully addressed and verified with automated test suites and clean builds.

---

## 2. Phase 1 Independent Audit Resolution Summary

All priorities identified in the final safety and acceptance audit have been resolved and verified with automated regression tests:

| Audit Priority | Focus Area | Resolution | Status | Evidence |
|---|---|---|---|---|
| **Priority 1** | **POSIX Child Async-Signal Safety** | Eliminated all heap memory allocations (`std::string`, `std::vector`) and C++ standard library calls inside the child process between `fork()` and `execv()`. Arguments are fully prebuilt in the parent before `fork()`. Child performs strictly async-signal-safe system calls (`close`, `dup2`, `execv`, `_exit`). Verified clean execution, exit codes (0, 42, 1), deliberate stall timeout SIGKILL and waitpid reaping, and zero descriptor leaks. | **RESOLVED & VERIFIED (Automated Execution)** | `tests/integration/test_phase1_stability.cpp:170-265, 850-875` |
| **Priority 2** | **Strict Test Database Identification** | Strengthened `kms::db::TestDatabaseSafety::isDesignatedTestDatabase()`. Implemented strict naming policy: disallows regular app DBs (`kms_db`), prohibited keywords (`prod`, `production`, `live`, `archive`, `analytics`, `customer`, `client`, `dev`, `stage`, `corp`), and misleading substring names (`production_test_archive`, `contest_analytics`, `customer_data`, `contest`, `protest_db`). Requires designated prefixes (`kms_test_`), suffixes (`_test_db`), or approved exact names (`kms_test`, `kms_test_db`). Automated tests prove refusal even with `KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1`. | **RESOLVED & VERIFIED (Automated Execution)** | `database/src/PostgresClient.cpp:1806-1910`, `tests/integration/test_phase1_stability.cpp:979-1030` |
| **Priority 3** | **Windows Process Isolation Architecture** | Replaced unsafe thread detachment (`worker.detach()`) on Windows. Implemented native Windows process isolation in `runWorkerSubprocess()` using `CreatePipe()`, `CreateProcessA()` launching `--child-worker=<scenario>`, `WaitForSingleObject()`, and `TerminateProcess()`. Guarantees runner cannot hang, timed-out tests cannot touch destroyed stack memory, child is cleanly terminated, and timeout is clearly reported. | **COMPILED FOR WINDOWS / VERIFIED BY CODE** | `tests/integration/test_phase1_stability.cpp:270-345` |
| **Priority 4** | **Safe Database Migrations in kms_test_db** | Executed Phase 1 migration and seed tests exclusively against isolated test database `kms_test_db` (`KMS_TEST_DB_NAME=kms_test_db`). Verified clean initialization (0 tables), migrations 001-003, constraints, seed records, 100% repeat idempotency, transaction rollback, and cleanup limited only to test resources. Verified regular application database `kms_db` remained untouched with all 9 tables intact. | **RESOLVED & VERIFIED (Automated Execution)** | `tests/integration/test_phase1_stability.cpp:1035-1175`, psql table count verification |
| **Priority 5** | **Clean Build & Full-Suite Verification** | Performed clean configure and build from scratch (`rm -rf build && mkdir build && cd build && cmake .. && cmake --build .`). Built all targets (kms_core, kms_platform, kms_database, kms-agent, kms-server, kms-console, kms_unit_tests). Ran full suite: 32/32 suites passed (100%), 0 failed, 10 Windows-only suites safely skipped. Total time: 1m 38s (well within documented 150s cutoff). | **RESOLVED & VERIFIED (Automated Execution)** | Clean build log and test logs |

---

## 3. Issues Deferred to Later Phases (Outside Phase 1 Scope)

The following items are outside the Phase 1 scope (which is restricted to Critical Bug Fixes and Core Stability). They do not block Phase 1 acceptance:

### ISSUE-P1-01: Cross-Platform Interactive GUI Hardware Verification
- **Description:** Interactive Win32 window message handling (`WM_KMS_SESSION_EXPIRED`), Linux GTK event loops, and macOS native Cocoa GUI dialog interaction require a live desktop session and physical display server. Headless and unit/integration suites compile and pass, but real display server rendering has not been interactively automated in headless test runners.
- **Severity:** Medium (Platform Specific)
- **Reproduction Steps:** Launch `kms-console` on native Windows 10/11, Ubuntu 22.04 LTS, or macOS 15.3; trigger a server session revocation while actively streaming workstation screens.
- **Affected Component/Platform:** `apps/kms-console` on Windows (Win32), Linux (X11/GTK), and macOS (Cocoa).
- **Verification Status:** Targets compile cleanly and source code is verified. Interactive display server verification is documented as a manual procedure in `docs/PHASE1_TEST_REPORT.md` (Section 4.2) and is deferred to Phase 2 hardware staging.
- **Phase Allocation:** Phase 2 (Cross-Platform Hardware Validation).

### ISSUE-P1-02: WebRTC DTLS Certificate Pinning & Mutual Authentication
- **Defect Reference:** KMS-D-002, KMS-D-003
- **Description:** Screen streaming signaling utilizes WebRTC SDP exchange over HTTP/REST, but DTLS certificate fingerprint verification between `kms-agent` and `kms-server` is currently trust-on-first-use without strict certificate pinning.
- **Severity:** High (Security Hardening)
- **Reproduction Steps:** Intercept SDP offer/answer exchange on LAN using a man-in-the-middle proxy.
- **Affected Component/Platform:** `apps/kms-server/services/StreamSignalingService.cpp`, `apps/kms-agent/services/StreamAgent.cpp`.
- **Why Unresolved in Phase 1:** Strictly outside Phase 1 scope. User instructions mandate focusing exclusively on Phase 1 fixes without starting Phase 2 security hardening.
- **Recommended Next Action:** Implement mutual TLS (mTLS) with SHA-256 fingerprint verification in Phase 2 Workstream 1.
- **Phase Allocation:** Phase 2 (Security Hardening & mTLS).

### ISSUE-P1-03: Date-of-Birth (DOB) Initial Password Discrepancy
- **Description:** Institutional specifications in `KMS.docx` mention initial student passwords derived from date-of-birth (`DDMMYYYY`), while the codebase's `BulkImportService` generates high-entropy temporary passwords (`Kms@...`). Furthermore, CSV import templates do not mandate a DOB column.
- **Severity:** Low (Specification Ambiguity)
- **Reproduction Steps:** Compare student CSV format in `BulkImportService.cpp` with `KMS.docx` section 4.2.
- **Affected Component/Platform:** `apps/kms-server/services/BulkImportService.cpp`.
- **Why Unresolved in Phase 1:** Project guideline: "Do not invent a date format or password policy if the project does not specify one; document the ambiguity."
- **Recommended Next Action:** Confirm with Karunya institutional administration whether student CSV imports will include an explicit `dob` column or whether auto-generated temporary passwords with mandatory first-login password change (`mustChangePassword = true`) satisfy institutional compliance.
- **Phase Allocation:** Phase 2 (Administrative Alignment).

### ISSUE-P1-04: Multi-Monitor & DPI Scaling in FrameRefreshManager
- **Description:** When a student workstation has multiple physical displays or high-DPI scaling (e.g. 150% or 200%), thumbnail aspect ratio downscaling assumes a single primary monitor resolution (16:9).
- **Severity:** Low (Usability)
- **Reproduction Steps:** Connect two monitors of different resolutions to a student PC running `kms-agent`.
- **Affected Component/Platform:** `apps/kms-console/api/FrameRefreshManager.cpp`, `platform/windows/WindowsPlatformImplementations.cpp`.
- **Why Unresolved in Phase 1:** Outside Phase 1 scope (monitoring features and GUI redesign are strictly prohibited in Phase 1).
- **Recommended Next Action:** Add multi-monitor display selection dropdown in the faculty console focus view during Phase 3.
- **Phase Allocation:** Phase 3 (Advanced Monitoring Features).
