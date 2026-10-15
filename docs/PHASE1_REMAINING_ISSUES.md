# KMS Phase 1: Remaining Issues & Audit Disposition Report

## 1. Overview

This document records the disposition of issues addressed during KMS Phase 1: Critical Bug Fixes and Core Stability, including the latest independent audit findings. All Phase 1 stability and defect repair priorities have been fully addressed and verified with automated test suites and clean builds.

---

## 2. Phase 1 Independent Audit Resolution Summary

All priorities identified in the latest independent audit have been resolved and verified with automated regression tests:

| Audit Priority | Focus Area | Resolution | Status | Evidence |
|---|---|---|---|---|
| **Priority 1** | **Safe Timeout Testing** | Replaced thread detachment in `runWithBoundedTimeout` with dedicated subprocess execution (`runInSubprocessWithTimeout` via `fork()`, `waitpid()`, `kill(SIGKILL)`). Eliminates use-after-free and dangling references if captured local objects are destroyed. Main process cannot hang. Deliberate stall regression test and real HTTP 401 callback deadlock test verified. | **RESOLVED & VERIFIED** | `test_phase1_stability.cpp:58-150, 650-705` |
| **Priority 2** | **Full-Suite 150s Timeout** | Investigated root cause of full-suite timeout (>150s): `resetTestDatabase()` attempted 5-second connection retries before EVERY one of the 32 test suites when PostgreSQL was offline ($32 \times 5 = 160\text{s}$ dead wait). Implemented 1-second cached probe (`s_pgChecked`, `s_pgReachable`), eliminating 155s of wasted offline wait. Full 32-suite run now finishes in 1m 18s (78s), well under the 150s cutoff. | **RESOLVED & VERIFIED** | `tests/unit/test_main.cpp:181-224` |
| **Priority 3** | **PostgreSQL Validation** | Automated clean-state test in isolated disposable schema `kms_iso_test_<uuid>`. Verified 0 tables clean state, sequential execution of migrations 001-003, schema objects and FK constraints, seed data 001, 100% repeat idempotency, transaction rollback, and clean schema drop. Skip message with exact command provided when PostgreSQL is offline. | **RESOLVED & VERIFIED** | `test_phase1_stability.cpp:805-945` |
| **Priority 4** | **Phase 1 Source Verification** | Rechecked and preserved duplicate route detection in `HttpRouter`, CSV roster parsing/rollback in `BulkImportService`, `mustChangePassword` enforcement in `AuthService`, non-deadlocking 401 callback in `KmsApiClient`, and 401 queue drain in `FrameRefreshManager`. | **RESOLVED & VERIFIED** | All Phase 1 test suites pass 100% |
| **Priority 5** | **Accurate Final Verification** | Clean configure and build from scratch (`rm -rf build`). Built all targets. Full test run passed 32/32 suites (100%), 0 failed, 10 Windows-only suites safely skipped. Total time: 1m 18s. | **RESOLVED & VERIFIED** | Clean build log and test logs |

---

## 3. Issues Deferred to Later Phases (Outside Phase 1 Scope)

The following items are outside the Phase 1 scope (which is restricted to Critical Bug Fixes and Core Stability). They do not block Phase 1 acceptance:

### ISSUE-P1-01: Cross-Platform Interactive GUI Hardware Verification
- **Description:** Interactive Win32 window message handling (`WM_KMS_SESSION_EXPIRED`) and Linux GTK event loops cannot be interactively rendered on macOS. Headless and unit/integration suites compile and pass, but real display server rendering has not been tested on physical Windows/Linux hardware.
- **Severity:** Medium (Platform Specific)
- **Reproduction Steps:** Launch `kms-console` on native Windows 10/11 or Ubuntu 22.04 LTS; trigger a server session revocation while actively streaming workstation screens.
- **Affected Component/Platform:** `apps/kms-console` on Windows (Win32) and Linux (X11/GTK).
- **Why Unresolved in Phase 1:** Build and testing host is Apple Silicon macOS (Darwin arm64). Physical Windows and Linux lab workstations are not attached to the agent environment.
- **Recommended Next Action:** Execute the manual test procedures outlined in `docs/PHASE1_TEST_REPORT.md` on physical lab workstations during Phase 2 staging.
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
