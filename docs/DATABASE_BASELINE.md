# KMS Phase 1A — Database & Persistence Baseline

## 1. Overview
This document records the exact runtime storage, revisioning, tombstone logic, and peer synchronization payload security implemented in KMS Phase 1A.

## 2. Runtime Implementation vs. Architectural Specs

| Component | Documented / Claimed Spec | Actual Phase 1A Implementation | Status |
| :--- | :--- | :--- | :--- |
| Database Engine | PostgreSQL / SQLite Database | Custom JSON File Persistence (`DatabaseManager`) | **REAL** (JSON File Engine) |
| File Location | System DB Path | Configured via `PathManager::getDatabaseFilePath()` (`data/kms_database.json`) | **REAL** |
| Disk Atomic Commits | Transactional SQL Database | Temp File Write (`.tmp`) + Atomic Rename (`fs::rename`) | **REAL** |
| Schema Management | SQL Schema / Migrations | JSON Object Serialization (`core::json::Value`) | **REAL** |
| Master Admin Seed | Manual SQL Script | Automatic In-Memory Seed (`admin@karunya.edu` / `admin123`) | **REAL** (Dev Warning Logged) |
| Peer Sync Export | Full DB Backup | Excludes `dobPassword`; Includes `passwordHash` over authenticated sync | **REAL** (Sanitized) |
| Revision & Tombstones | Version Control | Deterministic Conflict Resolution (Revision + Timestamp, Soft Tombstones) | **REAL** |

## 3. Managed Entity Collections
`DatabaseManager` persists four primary JSON entity collections to disk:
1. `users`: Stores `UserRecord` objects (Admin, Faculty, Student), containing hashed passwords (`Argon2id`), Karunya emails, registration/employee IDs, assigned classes, `revision`, `updatedAtMs`, and `deleted` flags.
2. `classes`: Stores `ClassRecord` objects (Course Code, Course Name, Section, Academic Year, Semester, Assigned Faculty, Enrolled Students list).
3. `devices`: Stores `DeviceInfo` objects (Device ID, Hostname, IP, MAC addresses, OS type, Capabilities, Seat assignment, Status).
4. `auditEvents`: Stores `AuditEvent` append-only records (Actor ID, Role, Action, Outcome, Details, IP Address, Timestamp).

## 4. Revisioning & Tombstone Rules
- **CREATE**: Assigns initial `revision = 1` and system timestamp `updatedAtMs`.
- **UPDATE**: Increments `revision += 1` and updates `updatedAtMs`.
- **DELETE**: Sets `deleted = true`, increments `revision += 1`, and retains soft tombstone record to prevent stale peer resurrects.
- **Conflict Resolution**: "Highest revision wins; latest `updatedAtMs` on tie". Stale lower-revision peer updates are rejected.
- **Query Filtering**: `getAllUsers()` and REST API `GET /api/v1/users` filter out deleted tombstone records (`!u.deleted`).

## 5. Verification Evidence
Integration tests in `tests/integration/test_server_api.cpp` verify disk save/reload, user CRUD, Student registration number auth, and peer CREATE/UPDATE/DELETE tombstone propagation.
