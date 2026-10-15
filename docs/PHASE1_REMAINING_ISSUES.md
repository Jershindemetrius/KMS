# KMS Phase 1: Remaining Issues & Deferred Items

## 1. Overview

This document records the disposition of issues addressed during KMS Phase 1: Critical Bug Fixes and Core Stability, as well as items audited, deferred, or outside the strict Phase 1 scope (Workstreams A, B, C, D). None of these deferred items block the Phase 1 Definition of Done, but they are scheduled for subsequent project phases.

---

## 2. Issues Deferred to Later Phases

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

---

## 3. Phase 1 Independent Audit Items Status

All six priorities identified in the independent audit have been resolved and verified with automated tests and successful clean builds:

| Audit Priority | Focus Area | Resolution | Status |
|---|---|---|---|
| **Priority 1** | **Direct Header Dependencies** | Added direct `#include <functional>` to `KmsApiClient.hpp` and `#include <cstring>` to `PostgresClient.cpp`. Updated CMake configuration to properly resolve PostgreSQL includes/libraries on Apple Clang. Clean configure and build verified. | **RESOLVED & VERIFIED** |
| **Priority 2** | **Genuinely Bounded HTTP 401 Test** | Implemented `runWithBoundedTimeout` helper that safely detaches stalled/deadlocked threads so `~future()` / thread joining cannot hang the test suite. Demonstrated with a 200ms deliberate stall test. Verified real loopback 401, callback execution, and nested `consumeSessionExpired()` without deadlock. | **RESOLVED & VERIFIED** |
| **Priority 3** | **Real FrameRefreshManager 401 Path** | Implemented full worker pool regression test hitting live loopback server with pre-registered workstations. Verified worker receives wire 401, drains pending request queue, erases pending keys, reports `FrameState::Error` and `"UNAUTHORIZED (401)"`, stops repeat requests, and cleanly joins threads. | **RESOLVED & VERIFIED** |
| **Priority 4** | **Clean State Database Initialization** | Implemented automated test using isolated disposable schema `kms_iso_test_<uuid>`. Verified clean state (0 tables), execution of migrations 001-003, schema object existence (tables, columns, indexes, FK constraints), seed 001 execution, 100% repeat idempotency, rollback on error, and clean schema drop. Skip message with exact command provided when PostgreSQL is offline. | **RESOLVED & VERIFIED** |
| **Priority 5** | **macOS Forced-Password-Change Flow** | Verified `NativeDesktopApp_mac.mm`. Protected dashboard is blocked while `mustChangePassword == true`; cancel logs out and clears auth; validation errors re-prompt modal; server errors clear session; successful rotation re-authenticates with permanent password before entering dashboard. | **RESOLVED & VERIFIED** |
| **Priority 6** | **Clean Build & Full Test Verification** | Executed clean build from empty directory (`rm -rf build`). Built all targets (`kms_core`, `kms_platform`, `kms_database`, `kms-server`, `kms-agent`, `kms-console`, `kms_unit_tests`). Executed full automated suite: 32/32 suites passed (100%), 0 failed, 10 Windows-only suites safely skipped on macOS host, exit code 0. | **RESOLVED & VERIFIED** |
