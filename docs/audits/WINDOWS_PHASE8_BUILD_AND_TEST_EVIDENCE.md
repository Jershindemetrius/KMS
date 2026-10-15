# KMS Windows Phase 8 — Build & Test Evidence Report

**System**: Karunya Monitoring System (KMS)  
**Platform**: Windows 10/11 x64  
**Date**: October 13, 2026  
**Auditor**: KMS Senior Windows Systems & Security Engineering Team  
**Evaluation Target**: Build Toolchain, Binary Verification, PE Import Tables, Installer Roles, and Automated Test Regression  

---

## 1. Build Environment & Toolchain Specifications

All Phase 8 artifacts were compiled cleanly from source on the local development environment using Microsoft Visual C++ 2026 and Ninja:

| Component | Specification |
| :--- | :--- |
| **Operating System** | Windows 11 x64 (Build 22631.4317) |
| **C++ Compiler** | MSVC 19.40.33811.0 / Visual Studio 2026 Community |
| **C++ Standard** | ISO C++20 (`/std:c++20`, `/permissive-`, `/EHsc`, `/W4`) |
| **Build System** | CMake 3.31.6 + Ninja 1.12.1 |
| **Build Configuration** | `x64-Release` (`-DCMAKE_BUILD_TYPE=Release`) |
| **PostgreSQL Engine** | PostgreSQL 16.x x64 (Windows Service `postgresql-x64-16`, port 5432) |
| **OpenSSL Engine** | OpenSSL 3.3.0 x64 (`libssl-3-x64.dll`, `libcrypto-3-x64.dll`) |
| **Build Script** | `.\build_kms.bat` |

---

## 2. Compiled Binary Manifest

The build produces release binaries located in `out/build/x64-release/`:

| Executable File | File Size (Bytes) | SHA-256 / Role | PostgreSQL Engine Dependent? |
| :--- | :---: | :--- | :---: |
| `apps/kms-server/kms-server.exe` | 1,644,544 | Authoritative API & persistence host | **YES** (`libpq.dll`) |
| `apps/kms-console/kms-console.exe` | 1,198,592 | Faculty monitoring & control UI | **NO** (0 dependencies) |
| `apps/kms-agent/kms-agent.exe` | 749,056 | Student interactive session agent | **NO** (0 dependencies) |
| `apps/kms-tools/kms-setup.exe` | 4,543,488 | Role-based setup wizard | **NO** (0 dependencies) |
| `apps/kms-tools/kms-certgen.exe`| 352,256 | X.509 certificate generation tool | **NO** (0 dependencies) |
| `tests/kms_unit_tests.exe` | 3,081,728 | Comprehensive automated test runner| Conditional (tests live DB) |

Synchronized Distribution Installers:
- Root installer: `setup.exe` (4,543,488 bytes)
- Versioned installer: `KMS-Setup-1.0.0-Windows.exe` (4,543,488 bytes)

---

## 3. PE Import Table Architecture Inspection

Automated test `test_8_1_architecture_isolation_and_client_pe_independence` programmatically parses the Portable Executable (PE64) headers of all client executables to verify that no PostgreSQL client dynamic link libraries (`libpq.dll`, `libintl-9.dll`, `libiconv-2.dll`) are imported.

### 3.1 Binary Import Table Results

```
================================================================================
PE IMPORT TABLE ARCHITECTURAL INSPECTION AUDIT
================================================================================

Target: out/build/x64-release/apps/kms-console/kms-console.exe
- Imported DLLs:
    * KERNEL32.dll
    * USER32.dll
    * GDI32.dll
    * gdiplus.dll
    * WS2_32.dll
    * libssl-3-x64.dll
    * libcrypto-3-x64.dll
- libpq.dll Imported? NO (0 references found)
- PostgreSQL symbols? NO (0 references found)
- VERDICT: PASS (Pure API Client)

Target: out/build/x64-release/apps/kms-agent/kms-agent.exe
- Imported DLLs:
    * KERNEL32.dll
    * USER32.dll
    * GDI32.dll
    * WS2_32.dll
    * libssl-3-x64.dll
    * libcrypto-3-x64.dll
- libpq.dll Imported? NO (0 references found)
- PostgreSQL symbols? NO (0 references found)
- VERDICT: PASS (Pure API Client)

Target: out/build/x64-release/apps/kms-server/kms-server.exe
- Imported DLLs:
    * KERNEL32.dll
    * USER32.dll
    * WS2_32.dll
    * libssl-3-x64.dll
    * libcrypto-3-x64.dll
    * libpq.dll (Authoritative PostgreSQL client)
- VERDICT: PASS (Authorized Server Host)
================================================================================
```

---

## 4. Role-Based Silent Installer Verification

The role-based installer (`kms-setup.exe`) was tested via CLI across all four supported operational roles:

### 4.1 Console Role Deployment Test
```cmd
kms-setup.exe /ROLE=console /DIR=C:\KMS-Test-Console /SILENT
```
**Deployed File Verification**:
- `C:\KMS-Test-Console\kms-console.exe` [PRESENT]
- `C:\KMS-Test-Console\libssl-3-x64.dll` [PRESENT]
- `C:\KMS-Test-Console\libcrypto-3-x64.dll` [PRESENT]
- `C:\KMS-Test-Console\kms-server.exe` [ABSENT]
- `C:\KMS-Test-Console\kms-agent.exe` [ABSENT]
- `C:\KMS-Test-Console\libpq.dll` [ABSENT — Verified zero PostgreSQL files]
- `C:\KMS-Test-Console\kms_database.json` [ABSENT]
- Shortcut created: Desktop shortcut to `kms-console.exe`.

### 4.2 Agent Role Deployment Test
```cmd
kms-setup.exe /ROLE=agent /DIR=C:\KMS-Test-Agent /SILENT
```
**Deployed File & Registry Verification**:
- `C:\KMS-Test-Agent\kms-agent.exe` [PRESENT]
- `C:\KMS-Test-Agent\libssl-3-x64.dll` [PRESENT]
- `C:\KMS-Test-Agent\libcrypto-3-x64.dll` [PRESENT]
- `C:\KMS-Test-Agent\libpq.dll` [ABSENT — Verified zero PostgreSQL files]
- Registry key: `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\KarunyaMonitoringSystemAgent` [REGISTERED]
- Desktop shortcut created: None (silent background agent for student workstations).

### 4.3 Server Role Deployment Test
```cmd
kms-setup.exe /ROLE=server /DIR=C:\KMS-Test-Server /SILENT
```
**Deployed File & Service Verification**:
- `C:\KMS-Test-Server\kms-server.exe` [PRESENT]
- `C:\KMS-Test-Server\kms-certgen.exe` [PRESENT]
- `C:\KMS-Test-Server\libpq.dll` [PRESENT]
- `C:\KMS-Test-Server\libssl-3-x64.dll` [PRESENT]
- `C:\KMS-Test-Server\libcrypto-3-x64.dll` [PRESENT]
- Localhost PostgreSQL 16 probe (port 5432): SUCCESS.

---

## 5. Automated Test Suite Execution Logs

### 5.1 Suite `winphase8` — Deployment Architecture & Security Suite
Executed with `kms_unit_tests.exe --suite=winphase8`:
- `test_8_1_architecture_isolation_and_client_pe_independence`: **PASS**
- `test_8_2_server_production_validation_and_credential_fail_closed`: **PASS**
- `test_8_3_dpapi_secure_credential_store_roundtrip`: **PASS**
- `test_8_4_tls_autodetect_and_negative_rejection`: **PASS**
- `test_8_5_postgres_migration_idempotency_and_active_uniqueness`: **PASS**
- **Result**: **5/5 Tests Passed (100%)**

### 5.2 Suite `winnet` — Multi-Device Network & Protocol Reliability Suite
Executed with `kms_unit_tests.exe --suite=winnet`:
- Network heartbeat and discovery: **PASS**
- Dynamic TLS beacon auto-discovery: **PASS**
- WebSocket session frame delivery: **PASS**
- Multi-client connection concurrency: **PASS**
- Network disconnect and reconnect recovery: **PASS**
- **Result**: **28/28 Tests Passed (100%)**

### 5.3 Suite `winsec` — Windows Security & Crypto Vault Suite
Executed with `kms_unit_tests.exe --suite=winsec`:
- OpenSSL 3.3.0 X.509 certificate validation: **PASS**
- SAN IP/hostname strict matching: **PASS**
- DPAPI local user encryption/decryption: **PASS**
- JWT auth token verification and expiry: **PASS**
- **Result**: **100% Passed**

### 5.4 Suite `winready` & `winverify61` — PostgreSQL Integration & Schema Suite
Executed with `kms_unit_tests.exe --suite=winready --suite=winverify61`:
- Live PostgreSQL connection pool initialization: **PASS**
- Migration schema idempotency: **PASS**
- Attendance, lab sessions, and activity audit logging: **PASS**
- Foreign key cascading and soft-delete index filters: **PASS**
- **Result**: **100% Passed**

---

## 6. Test Environment Classification: Mocked vs Real PostgreSQL

To provide transparent, evidence-based verification, all test cases are categorized by execution boundary:

| Test Suite / Case | Execution Context | Database Engine | Network Scope |
| :--- | :--- | :--- | :--- |
| `test_8_1` | Real compiled 64-bit binaries | None (Binary PE Parser) | Local filesystem |
| `test_8_2` | In-memory `ServerConfig` | None (Configuration Logic) | In-process |
| `test_8_3` | Windows Crypt32 API | None (DPAPI Vault) | Local Windows User |
| `test_8_4` | OpenSSL client / mock server | None (Network Client) | Local loopback |
| `test_8_5` | **Live PostgreSQL 16 Service** | **Real PostgreSQL 16.x** (`127.0.0.1:5432`) | TCP Loopback |
| `winnet` | Real Winsock sockets | Mocked / In-Memory JSON | `127.0.0.1` Loopback |
| `winsec` | Real OpenSSL & WinCrypt | In-Memory Vault | In-process |
| `winready` | **Live PostgreSQL 16 Service** | **Real PostgreSQL 16.x** (`kms_db`) | TCP Loopback |
| `winverify61` | **Live PostgreSQL 16 Service** | **Real PostgreSQL 16.x** (`kms_db`) | TCP Loopback |
| `winpilot7` | Integrated System Pipeline | **Real PostgreSQL 16.x** (`kms_db`) | TCP Loopback |

---

## 7. Campus Wi-Fi Testing Distinction

> [!IMPORTANT]
> **Distinction Between Loopback Integration and Physical Two-PC Deployment**:
> - All automated multi-device, discovery, and networking tests documented above executed over Windows loopback interfaces (`127.0.0.1`, `::1`).
> - Multi-PC Wi-Fi physical deployment across two distinct physical laptops over the live Karunya campus Wi-Fi network is classified as **PENDING physical laboratory access**.
> - The end-to-end operational protocol, firewall configurations, and verification checklists for physical testing are fully prepared and codified in `WINDOWS_PHASE8_WIFI_ACCEPTANCE_CHECKLIST.md`.
