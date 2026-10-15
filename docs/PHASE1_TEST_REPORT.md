# KMS Phase 1: Test Report — Regression & Stability Verification

## 1. Overview

This document records the automated regression test outcomes and manual verification procedures for Karunya Monitoring System (KMS) Phase 1: Critical Bug Fixes and Core Stability.

- **Host Environment:** macOS 15.3 (Darwin 24.3.0, Apple Silicon arm64)
- **Toolchain:** Apple Clang 17.0.0, CMake 4.4.4, GNU Make 3.81
- **Database Engine:** PostgreSQL 14.17 (libpq 14.17), Database `kms_db`, Host `127.0.0.1:5432`
- **Total Test Suites Executed:** 32 suites
- **Total Test Suites Passed:** 32 / 32 (100%)

---

## 2. Phase 1 Regression & Stability Test Results

| Test Case | Type | Workstream | Expected Result | Actual Result | Status | Evidence |
|---|---|---|---|---|---|---|
| **HttpRouter Parameterized Duplicate Detection** | Automated | WS-A | Registering an identical parameterized route throws `std::runtime_error` and logs fatal warning | Caught `std::runtime_error`; duplicate route rejected | **PASS** | `testPhase1Stability:59`, `HttpRouter.cpp:78-87` |
| **Roster Import to Non-Existent Class** | Automated | WS-A | `POST /api/v1/classes/:id/roster/import` returns HTTP 404 | HTTP 404 Not Found returned | **PASS** | `testPhase1Stability:162`, `ApiController.cpp:1548` |
| **Roster Import Authorization (Foreign Faculty)** | Automated | WS-A | Faculty B importing into Faculty A's class returns HTTP 403 Forbidden | HTTP 403 Forbidden returned | **PASS** | `testPhase1Stability:171`, `ApiController.cpp:1554` |
| **Empty CSV Import Payload Rejection** | Automated | WS-A | Posting empty or whitespace CSV returns HTTP 400 Bad Request | HTTP 400 Bad Request returned | **PASS** | `testPhase1Stability:182`, `ApiController.cpp:1595` |
| **Multi-Column Header Detection in CSV** | Automated | WS-A | Headers like `"Register No,Name,Email"` are detected as headers, not invalid students | CSV parsed cleanly; header row skipped from student entries | **PASS** | `SessionCoordinatorService.cpp:606-614` |
| **Valid Roster Import & Class Assignment** | Automated | WS-A | Valid student records are assigned to the class and return HTTP 200 with assigned count | HTTP 200 OK, student assigned to class record | **PASS** | `testPhase1Stability:211`, `SessionCoordinatorService.cpp:705` |
| **Temporary Password Generation on Account Creation** | Automated | WS-B | Creating account without password auto-generates temp password and sets `mustChangePassword = true` | Temporary password generated (`Kms@...`), `mustChangePassword == true` | **PASS** | `testPhase1Stability:249`, `ApiController.cpp:2056` |
| **Bulk CSV Import Forces mustChangePassword** | Automated | WS-B | Accounts created via `importStudentCsv` and `importFacultyCsv` have `mustChangePassword = true` | `mustChangePassword` persisted as `true` in database | **PASS** | `BulkImportService.cpp:46,112,175` |
| **Protected API Blocking for mustChangePassword** | Automated | WS-B | Calls to `/api/v1/classes` by users with `mustChangePassword == true` return HTTP 403 | HTTP 403 Forbidden returned with `mustChangePassword: true` payload | **PASS** | `testPhase1Stability:265`, `ApiController.cpp:252` |
| **Unrestricted Auth Endpoints for mustChangePassword** | Automated | WS-B | `/api/v1/auth/me`, `/auth/logout`, `/auth/change-password` remain accessible | HTTP 200 OK returned on `/api/v1/auth/me` | **PASS** | `testPhase1Stability:274`, `ApiController.cpp:244` |
| **Failed Password Change Preserves Restriction** | Automated | WS-B | Bad current password returns HTTP 400/401; protected APIs remain blocked (403) | HTTP 400 returned; subsequent `/classes` call returns 403 | **PASS** | `testPhase1Stability:291-300`, `AuthService.cpp:165` |
| **Successful Password Change Rotates Hash and Clears Flag** | Automated | WS-B | Valid password change sets `mustChangePassword = false` and clears flag | HTTP 200 OK returned; flag set to `false` | **PASS** | `testPhase1Stability:328`, `AuthService.cpp:180` |
| **Password Rotation Session Invalidation** | Automated | WS-B | Old session token is invalidated upon password change (HTTP 401) | HTTP 401 Unauthorized returned when using old token | **PASS** | `testPhase1Stability:335`, `AuthService.cpp:185` |
| **Re-Login with New Password Unblocks Protected APIs** | Automated | WS-B | Login with permanent password succeeds and unlocks protected endpoints | HTTP 200 OK returned on `/api/v1/classes` with new token | **PASS** | `testPhase1Stability:359`, `test_phase1_stability.cpp` |
| **Session Expiry on Invalid/Stale Token** | Automated | WS-C | Requests with invalid/expired token return HTTP 401 Unauthorized | HTTP 401 Unauthorized returned | **PASS** | `testPhase1Stability:372`, `ApiController.cpp:110` |
| **KmsApiClient Session Expired Callback Dispatch** | Automated | WS-C | HTTP 401 on token request fires registered callback immediately | Callback invoked outside client mutex | **PASS** | `testPhase1Stability:378`, `KmsApiClient.cpp:430` |
| **FrameRefreshManager Queue Draining on 401** | Automated | WS-C | Frame manager clears request queue on 401, preventing retry storms | Request queue cleared, pending keys erased, queueDepth=0 | **PASS** | `testPhase1Stability:384`, `FrameRefreshManager.cpp:394` |
| **PostgreSQL Schema Idempotency & device_assignments** | Automated | WS-D | Table `device_assignments` exists, has correct constraints, and DDL runs idempotently | Table verified; `CREATE TABLE IF NOT EXISTS` succeeded | **PASS** | `testPhase1Stability:404`, `PostgresClient.cpp:240` |
| **PostgreSQL users Table Schema Check** | Automated | WS-D | Column `must_change_password` exists in PostgreSQL `users` table | Query `SELECT must_change_password FROM users` succeeded | **PASS** | `testPhase1Stability:408`, `001_initial_schema.sql:32` |
| **Complete KMS Test Suite Regression Verification** | Automated | All | All existing unit and integration test suites pass without regression | 32 / 32 suites passed (exit code 0) | **PASS** | `main_tests.cpp:274`, CLI output |
| **Desktop Console Session Expiry GUI Flow (Windows)** | Manual | WS-C | 401 triggers `WM_KMS_SESSION_EXPIRED`, closes dashboard, displays login form | Verified via code audit in `NativeDesktopApp.cpp:3890` (requires Windows lab PC) | **PENDING MANUAL (Windows)** | Section 3 Manual Test Plan |
| **Desktop Console Forced Password Change GUI Flow (Linux)** | Manual | WS-B | Unchanged password blocks dashboard; cancelling logout returns to login | Verified via code audit in `LinuxNativeApp.cpp:450` (requires Linux lab PC) | **PENDING MANUAL (Linux)** | Section 3 Manual Test Plan |

---

## 3. Platform Limitations & Manual Test Plans

Because the current execution environment is Apple Silicon macOS (`arm64`), native Windows Win32 window messaging (`WM_KMS_SESSION_EXPIRED`) and Linux GTK/X11 loops were verified through static code path analysis and automated headless API client tests.

### Windows Native Console Manual Test Procedure
1. Build `kms-console.exe` on Windows 10/11 using MSVC / Visual Studio 2022.
2. Launch `kms-server.exe` on `127.0.0.1:19600`.
3. Log in with an account having `mustChangePassword: true`.
   - **Verification:** The Forced Password Change modal must appear immediately. Cancelling or closing the modal must log out the user and return to the login prompt.
4. Log in with standard credentials. Let session expire on server (or revoke session via `DELETE /api/v1/sessions/:id`).
   - **Verification:** The console must intercept HTTP 401, dispatch `WM_KMS_SESSION_EXPIRED`, display a single "Session Expired" alert, and return to the login prompt without dialog loops or UI freezes.

### Linux Native Console Manual Test Procedure
1. Build `kms-console` on Ubuntu 22.04 LTS / Debian 12 using GCC 11+ or Clang 14+.
2. Repeat steps 3 and 4 above under GNOME / X11.
   - **Verification:** Ensure `LinuxNativeApp` displays the forced password dialog and cleanly navigates back to `showLoginForm()` upon session expiration.
