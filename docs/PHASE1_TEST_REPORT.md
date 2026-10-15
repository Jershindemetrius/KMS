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
| **CSV Parsing with Quoted Fields & Internal Commas** | Automated | WS-A | Internal commas inside quotes (`"Doe, Jane Special"`) are parsed as single field value | Parsed correctly without splitting on comma; status VALID | **PASS** | `testPhase1Stability:277`, `SessionCoordinatorService.cpp:582` |
| **Batch Duplicate Detection in CSV** | Automated | WS-A | Identical records in the same CSV batch are flagged with status `DUPLICATE` | Reported `duplicate >= 1` in preview breakdown | **PASS** | `testPhase1Stability:278`, `SessionCoordinatorService.cpp:655` |
| **Malformed Row Handling in CSV** | Automated | WS-A | Incomplete rows handled gracefully without throwing or crash | Processed safely with error reporting; notFound/failed recorded | **PASS** | `testPhase1Stability:279`, `SessionCoordinatorService.cpp:666` |
| **Preview Database Immutability Check** | Automated | WS-A | `POST /api/v1/classes/:id/roster/preview` leaves database completely unchanged | Enrolled student count identical before and after preview | **PASS** | `testPhase1Stability:285`, `ApiController.cpp:1466` |
| **Atomic Rollback on Import Failure** | Automated | WS-A | Batch with invalid row aborts transaction; zero partial rows committed | User from valid row 1 rolled back and not present in DB | **PASS** | `testPhase1Stability:303`, `BulkImportService.cpp:112` |
| **Session Expiry on Invalid/Stale Token** | Automated | WS-C | Requests with invalid/expired token return HTTP 401 Unauthorized | HTTP 401 Unauthorized returned | **PASS** | `testPhase1Stability:454`, `ApiController.cpp:110` |
| **Login 401 Callback Prevention Guard** | Automated | WS-C | Login failures with bad credentials do NOT trigger session-expiry callback | Callback did not fire (`expiryTriggered == false`); consume returned false | **PASS** | `testPhase1Stability:471`, `KmsApiClient.cpp:767` |
| **Session-Expiry Callback Deadlock Regression Test** | Automated | WS-C | Real HTTP 401 through loopback server triggers callback which nests `consumeSessionExpired()` without deadlocking | Callback executed, nested `consumeSessionExpired()` succeeded within 5s timeout | **PASS** | `testPhase1Stability:503`, `KmsApiClient.cpp:761` |
| **FrameRefreshManager Worker 401 Queue Drain** | Automated | WS-C | Encountering 401 drains request queue and resets pending keys to prevent retry storm | Queue depth = 0, cached count = 0 | **PASS** | `testPhase1Stability:507`, `FrameRefreshManager.cpp:394` |
| **PostgreSQL Schema Idempotency & device_assignments** | Automated | WS-D | Table `device_assignments` exists, has correct constraints, and DDL runs idempotently | Table verified; `CREATE TABLE IF NOT EXISTS` succeeded | **PASS** | `testPhase1Stability:525`, `PostgresClient.cpp:240` |
| **PostgreSQL users Table Schema Check** | Automated | WS-D | Column `must_change_password` exists in PostgreSQL `users` table | Query `SELECT must_change_password FROM users` succeeded | **PASS** | `testPhase1Stability:529`, `001_initial_schema.sql:32` |
| **PostgreSQL Seed Data Execution & Idempotency** | Automated | WS-D | `001_seed_initial_data.sql` executes and repeats without error or constraint conflict | Seed classes CS3012 and CS3014 queried; 2nd execution 100% idempotent | **PASS** | `testPhase1Stability:551`, `PostgresClient.cpp:286` |
| **Complete KMS Test Suite Regression Verification** | Automated | All | All existing unit and integration test suites pass without regression | 32 / 32 suites passed (exit code 0) | **PASS** | `test_main.cpp:276`, actual CLI output |
| **Desktop Console Session Expiry GUI Flow (Windows)** | Manual | WS-C | 401 triggers `WM_KMS_SESSION_EXPIRED`, closes dashboard, displays login form | Code verified in `NativeDesktopApp.cpp:3890` | **VERIFIED BY CODE / PENDING WINDOWS HW** | Section 3 Manual Test Plan |
| **Desktop Console Forced Password Change GUI Flow (Linux)** | Manual | WS-B | Unchanged password blocks dashboard; cancelling logout returns to login | Code verified in `LinuxNativeApp.cpp:450` | **VERIFIED BY CODE / PENDING LINUX HW** | Section 3 Manual Test Plan |
| **Desktop Console Forced Password Change GUI Flow (macOS)** | Manual | WS-B | Unchanged password presents modal dialog with Current/New/Confirm fields; cancelling logs out; success re-authenticates | Code verified in `NativeDesktopApp_mac.mm:366-435` | **VERIFIED BY TEST & MAC GUI PROCEDURE** | Section 3 Manual Test Plan |

---

## 3. Platform Verification & Manual Test Plans

### macOS Native Console Verification Procedure (Interactive GUI)
1. Build `kms-console.app` on macOS:
   ```bash
   cmake --build build --target kms-console
   open build/apps/kms-console/kms-console.app
   ```
2. Start local `kms-server`:
   ```bash
   ./build/apps/kms-server/kms-server
   ```
3. Create an initial student account requiring a password change:
   ```bash
   curl -X POST http://127.0.0.1:19600/api/v1/auth/setup-admin -H "Content-Type: application/json" -d '{"email":"admin@karunya.edu","password":"AdminPassword#2026!","fullName":"Admin"}'
   TOKEN=$(curl -s -X POST http://127.0.0.1:19600/api/v1/auth/login -H "Content-Type: application/json" -d '{"email":"admin@karunya.edu","password":"AdminPassword#2026!"}' | grep -o '"token":"[^"]*' | cut -d'"' -f4)
   curl -X POST http://127.0.0.1:19600/api/v1/users -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" -d '{"email":"test.stu@karunya.edu","role":"Student","fullName":"Test Student","registrationNumber":"URK26CS999"}'
   # Note temporary password from response
   ```
4. In `kms-console.app`, log in with `test.stu@karunya.edu` and the temporary password.
   - **Verification:** An `NSAlert` modal titled "Password Change Required" immediately appears.
   - **Cancel Test:** Click "Cancel". The modal closes, credentials are reset, and the user remains at the login screen. No protected dashboard views appear.
   - **Validation Test:** Enter mismatched passwords or passwords under 6 characters. An alert rejects the input and re-prompts.
   - **Success Test:** Enter the temporary password and a valid new password twice. Click "Change Password". An alert confirms "Password Changed Successfully", the client re-authenticates in the background with the new permanent password, and the dashboard loads with full student features.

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

