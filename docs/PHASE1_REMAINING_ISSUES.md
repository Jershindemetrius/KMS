# KMS Phase 1: Remaining Issues & Deferred Items

## 1. Overview

This document records defects and design improvements that were audited, deferred, or outside the strict Phase 1 scope (Workstreams A, B, C, D). None of these issues block the Phase 1 Definition of Done, but they should be addressed during subsequent project phases.

---

## 2. Issues Deferred to Later Phases

### ISSUE-P1-01: Cross-Platform Interactive GUI Hardware Verification
- **Description:** Interactive Win32 window message handling (`WM_KMS_SESSION_EXPIRED`) and Linux GTK event loops cannot be interactively rendered on macOS. Headless and unit/integration suites compile and pass, but real display server rendering has not been tested on physical hardware.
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
- **Why Unresolved in Phase 1:** Strictly outside Phase 1 scope. Master Prompt mandates focusing exclusively on Workstreams A-D without starting Phase 2 security hardening.
- **Recommended Next Action:** Implement mutual TLS (mTLS) with SHA-256 fingerprint verification in Phase 2 Workstream 1.
- **Phase Allocation:** Phase 2 (Security Hardening & mTLS).

### ISSUE-P1-03: Date-of-Birth (DOB) Initial Password Discrepancy
- **Description:** Institutional specifications in `KMS.docx` mention initial student passwords derived from date-of-birth (`DDMMYYYY`), while the codebase's `BulkImportService` generates high-entropy temporary passwords (`Kms@...`). Furthermore, CSV import templates do not mandate a DOB column.
- **Severity:** Low (Specification Ambiguity)
- **Reproduction Steps:** Compare student CSV format in `BulkImportService.cpp` with `KMS.docx` section 4.2.
- **Affected Component/Platform:** `apps/kms-server/services/BulkImportService.cpp`.
- **Why Unresolved in Phase 1:** Master Prompt instruction: "Do not invent a date format or password policy if the project does not specify one; document the ambiguity."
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

## 3. Phase 1 Audit Follow-Up Items Status

All items identified in the independent audit have been completely resolved and verified:
- **Priority 1 (Session Expiry Callback Deadlock):** Resolved in `KmsApiClient.cpp` by releasing `m_mutex` prior to callback invocation. Verified via automated regression test using real HTTP 401 loopback server with non-deadlocking `consumeSessionExpired()` nested call and deterministic timeout.
- **Priority 2 (macOS Forced-Password-Change Flow):** Resolved in `NativeDesktopApp_mac.mm` with a complete modal dialog (Current, New, Confirm), length and mismatch validation, server-side mutation, clean session invalidation, and background re-authentication.
- **Priority 3 (Linux Compilation Defect):** Resolved in `LinuxPlatformImplementations.cpp` by removing orphaned statements and braces after `unlockScreen()`.
- **Priority 4 (Strengthened Regression Tests):** Resolved in `test_phase1_stability.cpp` with real loopback HTTP 401, login 401 guard, frame worker drain, quoted CSV parsing with internal commas, duplicate detection, preview DB immutability, and atomic rollback on import failure.
- **Priority 5 (Migrations and Seed Data Verification):** Resolved and verified; SQL script comments properly handled in `PostgresClient.cpp`, `device_assignments` schema verified, and repeat execution proven 100% idempotent.

