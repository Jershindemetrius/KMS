# KMS Phase 1 — Baseline Audit & Defect Report

## 1. Executive Summary

This document establishes the Phase 1 baseline for **KMS (Karunya Monitoring System)**, an enterprise-grade C++20 laboratory monitoring platform. The audit was conducted prior to modifying code, inspecting the full repository structure, requirements document (`KMS.docx`), existing audit reports, server routing, authentication flows, session handling, database migrations, and existing test suites.

---

## 2. Repository Structure & Existing Architecture

The KMS codebase is organized into modular CMake targets enforcing C++20:

- **`core/`**: Shared core models, UUID utilities, cryptography (`CryptoUtils` with PBKDF2/Argon2id password hashing and HMAC-SHA256 session token generation), JSON serialization, logging, and result types.
- **`platform/`**: Cross-platform abstractions and implementations for Windows (`platform/windows`), Linux X11/XTest (`platform/linux`), and macOS Cocoa/CoreGraphics (`platform/macos`).
- **`database/`**: Persistence abstraction layer (`DatabaseManager`) with dual storage engine support:
  - High-performance atomic JSON flat-file storage with transaction journaling and `.bak` rotation.
  - Native PostgreSQL 16 client (`PostgresClient`) with libpq integration, transaction isolation, advisory locks, and migration runner.
  - Migration definitions (`database/migrations/001_initial_schema.sql`, `002_soft_delete_unique_partial_indexes.sql`, `003_repair_missing_schema_objects.sql`).
  - Seed definitions (`database/seeds/001_seed_initial_data.sql`).
- **`apps/kms-server/`**: Backend REST server (`HttpServer`, `HttpRouter`), WebSocket signaling (`WebSocketServer`), and domain services:
  - `AuthService`: Authentication, Argon2id/PBKDF2 verification, session token issuance (60-minute expiry), account lockout, brute-force throttling, and user management.
  - `SessionCoordinatorService`: Academic class and lab monitoring session lifecycle, student roster assignment, transfer, preview, and commit.
  - `DeviceRegistryService`: Lab computer registration, hardware fingerprinting, heartbeat monitoring, and approval workflows.
  - `BulkImportService`: CSV bulk import for faculty, students, and generic user batches with transactional rollback.
  - `AuditService`: Tamper-evident audit logging with SHA-256 event chaining.
  - `ApiController`: REST endpoint declarations and request dispatching.
- **`apps/kms-console/`**: Desktop GUI console for administrators, faculty, and students:
  - Windows: Native Win32/GDI immediate-mode UI (`NativeDesktopApp.cpp`).
  - Linux: Native X11 UI (`LinuxNativeApp.cpp`).
  - macOS: Native Cocoa/AppKit UI (`NativeDesktopApp_mac.mm`, `MacKmsApiClient.mm`).
  - `KmsApiClient`: HTTP REST API client with Bearer token authentication.
  - `FrameRefreshManager`: Multi-threaded background frame caching and grid refresh.
- **`apps/kms-agent/`**: Background workstation service running on student lab machines.
- **`tests/`**: Unit and integration test suite (`kms_unit_tests`) containing 31 test suites across unit and integration domains.

---

## 3. Baseline Build and Test Results

### Toolchain & Environment
- **Host OS**: macOS Darwin 25.5.0 (macOS Sequoia / arm64, Apple Silicon)
- **Compiler**: Apple Clang (`/usr/bin/clang++`, Apple clang version 17.0.0)
- **CMake**: version 4.4.4
- **Database Engine**: PostgreSQL 14/16 (running on localhost:5432, role `postgres`, database `kms_db`)
- **OpenSSL**: OpenSSL 3.3.0

### Build Execution
Command:
```bash
cmake -S . -B build -DKMS_BUILD_TESTS=ON
cmake --build build -j
```
- Compilation result: **0 errors, 0 compiler warnings**.
- Executable targets built: `kms-server`, `kms-console`, `kms-agent`, `kms-certgen`, `kms_unit_tests`.

### Baseline Test Suite Execution
Command:
```bash
./build/tests/kms_unit_tests
```
- **Test Suites Executed**: 31 suites (Layout, Core Types, Security Negative, Agent Lifecycle, Server API, TLS Transport, Load 60 PCs, Cross-Platform Consistency, Class Management, Windows Threading, Remote Input/Clipboard, Process Restriction, Network Multidevice Reliability, LAN Verification, Phase 6 Readiness, Phase 6.1 Verification, Phase 7 Pilot, Phase 8 Deployment, Phase 10 Security Hardening, Phase 3 Database, Phase 4 Auth Workflow, Phase 5 Admin Workflow, Phase 6 Faculty Monitoring, Phase 9 Remote Commands, etc.).
- **Result**: **100% PASS** on existing suite baseline (31/31 suites passed).

---

## 4. Phase 1 Defects Confirmed by Source Inspection

### Workstream A: Roster-Import Route Registration & CSV Import Workflow
1. **Parameterized Route Shadowing in Router (`HttpRouter.cpp`)**:
   - Location: `apps/kms-server/http/HttpRouter.cpp:63-79`
   - Inspection Finding: `HttpRouter::addRoute` only checks `!entry.isParameterized` for duplicate registrations before storing exact routes in `m_exactRoutes`. For parameterized routes (`entry.isParameterized == true`, e.g. `/api/v1/classes/:id/roster/import`), `addRoute` silently pushes entries onto `m_parameterizedRoutes` without checking for duplicates.
   - Consequence: If two handlers are registered for the same parameterized pattern, both exist in `m_parameterizedRoutes`. During routing, the first registered handler matches, or if registration order varies, behavior becomes unpredictable.
2. **Missing Authorization and Class Existence Check in Roster Commit**:
   - Location: `apps/kms-server/api/ApiController.cpp:1508-1588` (`bulkStudentAssignHandler`)
   - Inspection Finding: `bulkStudentAssignHandler` checks `denyUnlessStaff(sess)`, but never verifies whether `classId` exists via `getClassById(classId)`. Furthermore, for faculty callers (`sess->role == Faculty`), it never validates whether `clsOpt->assignedFacultyId == sess->userId`.
   - Consequence: A faculty member can commit roster imports into another faculty member's class, or commit against an invalid/nonexistent class ID without a 404 or 403 error.
3. **CSV Header Detection Defect in `previewRosterImport`**:
   - Location: `apps/kms-server/services/SessionCoordinatorService.cpp:606-618`
   - Inspection Finding: `previewRosterImport` checks `core::iequals(trimmed, "Register No")` against the entire line `trimmed`. When a CSV header line contains multiple columns (such as `Register No, Student Name, Email`), `trimmed` contains commas and does not equal `"Register No"`. The parser takes `trimmed.substr(0, commaPos)` as `"Register No"`, searches for a student with identifier `"Register No"`, fails, and reports the header row as an invalid `NOT_FOUND` student row.
   - Consequence: Any multi-column CSV roster with a standard header row miscounts total rows and reports a spurious `NOT_FOUND` error for row 1.
4. **Naive CSV Line Splitting**:
   - Location: `apps/kms-server/services/SessionCoordinatorService.cpp:615`
   - Inspection Finding: Uses `trimmed.find(',')` directly without handling quoted fields (e.g. `"Doe, Jane", 23CS001`), unlike `BulkImportService::parseCsvLine`.

### Workstream B: Password Initialization & Forced Password Change
1. **Missing `mustChangePassword` Initialization in User Creation Paths**:
   - Location: `apps/kms-server/api/ApiController.cpp:2020-2045` (`POST /api/v1/users`)
   - Location: `apps/kms-server/services/BulkImportService.cpp:121-133, 260-273, 426-440`
   - Inspection Finding: When administrators create users with auto-generated temporary credentials (`temporaryPassword = "Kms@..."`), `u.mustChangePassword` is left at default `false`. In `BulkImportService` (`importFacultyCsv`, `importStudentCsv`, `importUsersFromCsv`), imported records created with initial DOB passwords never set `u.mustChangePassword = true`.
   - Consequence: Accounts created via bulk CSV import or admin temporary provisioning never require password change, leaving initial DOB passwords active indefinitely (Defect KMS-D-012).
2. **Missing Server-Side Enforcement of `mustChangePassword`**:
   - Location: `apps/kms-server/api/ApiController.cpp`
   - Inspection Finding: While `AuthService::login` populates `session.mustChangePassword`, no server route ever validates whether `sess->mustChangePassword` is true before processing requests.
   - Consequence: A user requiring a password change can bypass any GUI prompt and directly execute protected REST API operations (classes, devices, remote commands) without rotating credentials.
3. **Bypassable GUI Password Change Workflow**:
   - Location: `apps/kms-console/gui/NativeDesktopApp.cpp:1554-1556`
   - Location: `apps/kms-console/gui/LinuxNativeApp.cpp`
   - Location: `apps/kms-console/gui/NativeDesktopApp_mac.mm`
   - Inspection Finding: In Windows GUI, `promptChangePasswordModal()` is shown, but if the user cancels or dismisses the dialog, execution continues and the user remains in the dashboard. In Linux GUI and macOS GUI, `mustChangePassword` is not checked at all upon login.
   - Consequence: Users can easily bypass the forced password change by canceling the modal.

### Workstream C: Session Expiry and Re-Login Handling
1. **Stale UI and Missing Centralized Expiry Dispatch**:
   - Location: `apps/kms-console/api/KmsApiClient.cpp:760`
   - Location: `apps/kms-console/api/FrameRefreshManager.cpp:325-400`
   - Location: `apps/kms-console/gui/NativeDesktopApp.cpp:630, 1905`
   - Location: `apps/kms-console/gui/LinuxNativeApp.cpp:582`
   - Inspection Finding: `KmsApiClient::request` sets `m_sessionExpired = true` on 401, but the GUI only acts if a polling loop explicitly invokes `checkSessionExpiry()`. Background worker threads in `FrameRefreshManager` continue queueing `fetchScreenFrame` requests, repeatedly receiving 401 errors ("UNAUTHORIZED (401)") without triggering a logout.
   - Consequence: When a session expires or is revoked server-side, the faculty monitoring grid remains visible with stale frames and "UNAUTHORIZED (401)" badges. The user is not transitioned back to the login screen until manual interaction occurs.
2. **Distinction Between Server Unreachable (503/Network Error) vs Session Expired (401)**:
   - Location: `apps/kms-console/api/KmsApiClient.cpp`
   - Inspection Finding: Connection timeouts or server restarts set `m_serverOnline = false`, whereas 401 specifically indicates invalid/expired token. The UI must distinguish the two: offline state should preserve read-only view with "Offline" label, while 401 must wipe sensitive cached state and force login.

### Workstream D: Reconcile Database Schema, Migrations, and Seed Data
1. **Discrepancy Between Embedded Migration 1 in `PostgresClient.cpp` and `001_initial_schema.sql`**:
   - Location: `database/src/PostgresClient.cpp:374-511` vs `database/migrations/001_initial_schema.sql:118-165`
   - Inspection Finding: `001_initial_schema.sql` defines `device_assignments` table and secondary indexes on devices, sessions, and audit logs. The embedded SQL string in `PostgresClient::runMigrations()` omitted `device_assignments` and several indexes. A separate migration (`003_repair_missing_schema_objects.sql`) was added to compensate, but migration 1 embedded DDL should match the canonical schema.
2. **Seed Data Schema Verification**:
   - Location: `database/seeds/001_seed_initial_data.sql`
   - Inspection Finding: Verified against `001_initial_schema.sql`. The seed references valid tables `roles` and `classes` with matching column names and data types. Verified via `psql` that `001_seed_initial_data.sql` applies without errors and is idempotent.

---

## 5. Baseline Defect Reproduction Matrix

| Defect ID | Description | Source Inspection Confirmation | Reproduction Evidence |
|---|---|---|---|
| **WS-A-1** | Parameterized routes lack duplicate registration check in `HttpRouter` | Confirmed in `HttpRouter.cpp:63-79` | `router.post("/test/:id", h1); router.post("/test/:id", h2);` succeeds silently without error. |
| **WS-A-2** | Missing class ownership / 404 check in roster import commit | Confirmed in `ApiController.cpp:1508-1588` | Faculty user can POST to `/classes/<foreign-id>/roster/import` without 403. |
| **WS-A-3** | Multi-column CSV header row parsed as student row in `previewRosterImport` | Confirmed in `SessionCoordinatorService.cpp:606-618` | CSV with header `Register No,Name,Email` produces row 1 status `NOT_FOUND`. |
| **WS-A-4** | Naive comma split in `previewRosterImport` fails on quoted fields | Confirmed in `SessionCoordinatorService.cpp:615` | Line `"Smith, John",23CS001` split incorrectly. |
| **WS-B-1** | Bulk import and admin user creation do not set `mustChangePassword=true` | Confirmed in `BulkImportService.cpp` and `ApiController.cpp:2020` | Users created via CSV have `mustChangePassword == false`. |
| **WS-B-2** | Server does not enforce `mustChangePassword` on protected routes | Confirmed in `ApiController.cpp` route table | Authenticated session with `mustChangePassword=true` successfully invokes `GET /api/v1/devices`. |
| **WS-B-3** | GUI allows cancel/bypass of forced password change modal | Confirmed in `NativeDesktopApp.cpp:1554` and `LinuxNativeApp.cpp` | Dismissing modal enters dashboard without changing password. |
| **WS-C-1** | `FrameRefreshManager` spams 401s without triggering UI logout on expiry | Confirmed in `FrameRefreshManager.cpp:381` | 401 on frame refresh displays error badge but leaves grid active. |
| **WS-C-2** | Absence of instant 401 event callback in `KmsApiClient` | Confirmed in `KmsApiClient.hpp` | Client polls `consumeSessionExpired()` instead of reactive event dispatch. |
| **WS-D-1** | Embedded migration 1 DDL diverges from `001_initial_schema.sql` | Confirmed in `PostgresClient.cpp:374-511` | `device_assignments` omitted from embedded migration 1 string. |
