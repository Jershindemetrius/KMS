# KMS Phase 0 — Database & Persistence Baseline

## 1. Overview
This document reconciles database documentation with the actual underlying runtime storage mechanism implemented in KMS.

## 2. Current Implementation vs. Architectural Specs

| Component | Documented / Claimed Spec | Actual Phase 0 Runtime Implementation | Status |
| :--- | :--- | :--- | :--- |
| Database Engine | PostgreSQL / SQLite Database | Custom JSON File Persistence (`DatabaseManager`) | **REAL** (JSON File Engine) |
| File Location | System DB Path | Configured via `PathManager::getDatabaseFilePath()` (`data/kms_database.json`) | **REAL** |
| Disk Atomic Commits | Transactional SQL Database | Temp File Write (`.tmp`) + Atomic Rename (`fs::rename`) | **REAL** |
| Schema Management | SQL Schema / Migrations | JSON Object Serialization (`core::json::Value`) | **REAL** |
| Master Admin Seed | Manual SQL Script | Automatic In-Memory Seed (`admin@karunya.edu` / `admin123`) | **REAL** |

## 3. Managed Entity Collections
`DatabaseManager` persists four primary JSON entity collections to disk:
1. `users`: Stores `UserRecord` objects (Admin, Faculty, Student), containing hashed passwords (`bcrypt`/`sha256`), Karunya emails, registration/employee IDs, assigned classes, and DOB passwords.
2. `classes`: Stores `ClassRecord` objects (Course Code, Course Name, Section, Academic Year, Semester, Assigned Faculty, Enrolled Students list).
3. `devices`: Stores `DeviceInfo` objects (Device ID, Hostname, IP, MAC addresses, OS type, Capabilities, Seat assignment, Status).
4. `auditEvents`: Stores `AuditEvent` append-only records (Actor ID, Role, Action, Outcome, Details, IP Address, Timestamp).

## 4. Verification Evidence
Unit test `testDatabasePersistence` in `tests/unit/test_core_types.cpp` verifies 100% disk round-trip persistence, atomic save, reload on restart, and clean data flush.
