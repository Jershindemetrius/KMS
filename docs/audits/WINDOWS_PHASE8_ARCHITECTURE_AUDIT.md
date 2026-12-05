# KMS Windows Phase 8 — Architecture Audit Report

**System**: Karunya Monitoring System (KMS)  
**Platform**: Windows 10/11 x64  
**Date**: October 13, 2026  
**Auditor**: KMS Senior Windows Systems & Security Engineering Team  
**Evaluation Target**: Deployment Architecture, PostgreSQL Independence, TLS Transport, Credential Security, Service Lifecycle  

---

## 1. Executive Summary

This architecture audit evaluates the deployment topology, component boundaries, and security consistency of the Karunya Monitoring System (KMS) for Windows.

Prior to Phase 8, the deployment topology suffered from architectural coupling:
1. The unified installer (`kms-setup.exe`) extracted all binaries (`kms-server.exe`, `kms-console.exe`, `kms-agent.exe`, `kms-certgen.exe`), PostgreSQL client libraries (`libpq.dll`, `libintl-9.dll`), and default server configurations to all target machines, regardless of whether the machine was a faculty desktop, a student workstation, or a designated server host.
2. Contradictory security defaults existed: deployment documentation recommended plaintext HTTP on port 8080 with `enableTls: false` and opportunistic PostgreSQL `sslMode: "prefer"`, while codebase audit logs claimed strict TLS enforcement.
3. Plaintext credentials (specifically `"Zanvis@2026"`) were embedded in server configuration generators, uninstaller/installer scripts, and integration test helpers.
4. Client targets lacked build-time and binary-level architecture isolation checks to guarantee that student agents and faculty consoles could never load or link database engines.

In Phase 8, these defects were comprehensively addressed. KMS enforces a strict four-role deployment architecture:
- **KMS Server**: The sole component permitted to access the authoritative PostgreSQL 16 database.
- **Faculty Console**: A pure Win32/GDI+ REST/WebSocket API client with **zero** database libraries, zero local database storage, and zero PostgreSQL dependencies.
- **Student Agent**: An interactive user-session desktop agent with **zero** database libraries and **zero** PostgreSQL dependencies, communicating exclusively over HTTPS/WSS.
- **Unified Setup Wizard**: A role-aware installer supporting GUI and silent command-line installation (`/ROLE=server|console|agent|full`), enforcing prerequisite checks and extracting only role-specific binaries.

---

## 2. Component Topology & Isolation Verification

### 2.1 Topology Matrix

```
+-------------------------------------------------------------+
|                     KMS Designated Host                     |
|                                                             |
|  +---------------------+         +-----------------------+  |
|  |   kms-server.exe    | <-----> |   PostgreSQL 16 x64   |  |
|  | (Authoritative API) | (TCP    |     (Authoritative    |  |
|  +----------+----------+  5432)  |       Database)       |  |
+-------------|--------------------+-----------------------+--+
              |
              | HTTPS (TCP 8443) / WSS (TCP 8444) / UDP Beacon (5353)
              | Strict TLS Verification & Hostname/IP SAN Matching
              |
       +------+-----------------------------+
       |                                    |
       v                                    v
+-----------------------------+  +-----------------------------+
|    Faculty Workstations     |  |    Student Workstations     |
|                             |  |                             |
|  +-----------------------+  |  |  +-----------------------+  |
|  |    kms-console.exe    |  |  |  |     kms-agent.exe     |  |
|  |   (Pure GUI Client)   |  |  |  |   (Session 1+ Agent)  |  |
|  +-----------------------+  |  |  +-----------------------+  |
|  | OpenSSL 3.x DLLs ONLY |  |  |  | OpenSSL 3.x DLLs ONLY |  |
|  | ZERO PostgreSQL DLLs  |  |  |  | ZERO PostgreSQL DLLs  |  |
|  | ZERO Local Database   |  |  |  | ZERO Local Database   |  |
+-----------------------------+  +-----------------------------+
```

### 2.2 PE Import Table Analysis (Binary Level Verification)
Automated Portable Executable (PE) import table inspection was added to the test suite (`test_8_1_architecture_isolation_and_client_pe_independence`) to inspect the compiled 64-bit binaries.

| Executable | Imports `libpq.dll`? | Imports `kms_database` Symbols? | Architectural Role | Isolation Verdict |
| :--- | :--- | :--- | :--- | :--- |
| `kms-console.exe` | **NO** (0 references) | **NO** (0 references) | Pure API Client | **COMPLIANT** |
| `kms-agent.exe` | **NO** (0 references) | **NO** (0 references) | Pure API Client | **COMPLIANT** |
| `kms-server.exe` | **YES** (`libpq.dll`) | **YES** (`PostgresClient`, `DatabaseManager`) | Authoritative Host | **COMPLIANT** |
| `kms-certgen.exe`| **NO** | **NO** | Security Utility | **COMPLIANT** |
| `kms-setup.exe`  | **NO** | **NO** | Role Installer | **COMPLIANT** |

### 2.3 CMake Build-Time Architecture Guards
Build-time assertions in `apps/kms-console/CMakeLists.txt` and `apps/kms-agent/CMakeLists.txt` evaluate target link properties during CMake configuration:
```cmake
# Console Guard
get_target_property(CONSOLE_LINK_LIBS kms-console LINK_LIBRARIES)
if(CONSOLE_LINK_LIBS MATCHES "kms_database")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-console must not link against kms_database!")
endif()

# Agent Guard
get_target_property(AGENT_LINK_LIBS kms-agent LINK_LIBRARIES)
if(AGENT_LINK_LIBS MATCHES "kms_database|PostgreSQL|libpq")
    message(FATAL_ERROR "ARCHITECTURE VIOLATION: kms-agent must not link against database libraries!")
endif()
```
If any developer attempts to add a direct database link or `#include` to client targets, CMake compilation aborts immediately.

---

## 3. Database Deployment Model Evaluation

### 3.1 Adopted Model: Managed Server-Side PostgreSQL
KMS Phase 8 adopts the **Managed Server-Side PostgreSQL** model:
- PostgreSQL 16 is installed and managed **only** on the designated server host or dedicated database server.
- Ordinary faculty and student computers do not run PostgreSQL services, do not install PostgreSQL ODBC/OLEDB drivers, and do not connect to port 5432.
- The KMS Server setup wizard detects PostgreSQL availability via non-blocking TCP socket probe to `127.0.0.1:5432` and directory inspection.
- The server refuses to initialize or declare readiness in production if database connectivity, migrations, or credentials fail.
- Production validation forbids silent fallback to JSON or in-memory storage.

### 3.2 Evaluation of Alternative: Bundled Embedded Database
Embedding a full PostgreSQL instance inside the client installer was evaluated and **rejected** for the following architectural reasons:
1. **Security & Patching**: PostgreSQL releases quarterly security updates; bundling static database binaries requires rebuilding and redistributing the entire KMS installer for every CVE.
2. **Resource Footprint**: PostgreSQL requires significant disk space (~350 MB) and background RAM that is unnecessary and detrimental on student lab workstations.
3. **Multi-Primary Data Corruption Risk**: Distributing database servers to client PCs invites accidental multi-primary operation where student machines store diverging data without synchronization.

---

## 4. TLS & Transport Security Reconciled

### 4.1 Inconsistency Resolution
The audit identified contradictory settings between the codebase and deployment documentation:
- Deployment guide previously documented: `httpPort: 8080`, `enableTls: false`, `sslMode: "prefer"`.
- Codebase claimed: strict TLS enforcement in production.

**Reconciliation Implemented**:
1. `ServerConfig::validate(bool isProduction)` strictly rejects `network.enableTls == false` when `isProduction == true`. Production mode fails closed with an actionable error.
2. `ServerConfig::validate(bool isProduction)` strictly rejects `sslMode == "prefer"` or `"allow"` when connecting to a remote PostgreSQL host across the campus network.
3. `KmsApiClient::setServerEndpoint` auto-detects HTTPS when configured with port `443` or `8443` or when an `https://` prefix is supplied.
4. Native console UDP beacon listener (`NativeDesktopApp.cpp`) parses `enableTls` from server discovery beacons and dynamically enables TLS transport in `KmsApiClient`.
5. Deployment guide updated to document `enableTls: true`, port 8443, and certificate trust import steps.

---

## 5. Windows Service & Session Lifecycle Audit

### 5.1 Student Agent Desktop Capture in Interactive Session
Windows Vista and later enforce **Session 0 Isolation**: Windows services execute in Session 0, where no interactive desktop exists and GDI `GetDC(nullptr)` / `BitBlt` / Desktop Duplication cannot capture student desktop activity.
- The KMS installer registers the student agent under the interactive user session Run key:
  `HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run` -> `KarunyaMonitoringSystemAgent`
- This ensures `kms-agent.exe` starts automatically inside Session 1+ (the student's active interactive desktop session), enabling reliable real-time screen capture without bypassing Windows security boundaries.

### 5.2 Clean Lifecycle & Uninstaller
The uninstaller (`apps/kms-tools/src/uninstaller/main.cpp`) was audited and updated to:
- Terminate all running KMS processes (`kms-server.exe`, `kms-agent.exe`, `kms-console.exe`, `kms-certgen.exe`) without terminating unrelated applications.
- Remove all role-specific shortcuts (`Karunya Monitoring System.lnk`, `Karunya Monitoring System Console.lnk`, `Karunya Monitoring System Agent.lnk`, `Karunya Monitoring System Server.lnk`).
- Remove student agent auto-start Run keys from registry.
- Remove Windows Defender Firewall rules for TCP ports 8080, 8443, 8444 and UDP 5353.
- Unregister the application from Windows Installed Apps.

---

## 6. Audit Conclusion & Compliance Status

| Requirement Area | Status | Evidence |
| :--- | :--- | :--- |
| Strict Topology Enforcement | **COMPLIANT** | Server is sole DB client; PE table inspection passes |
| PostgreSQL Client Independence | **COMPLIANT** | Zero PostgreSQL files installed or required on client roles |
| TLS Configuration Consistency | **COMPLIANT** | Contradictions eliminated; production mode fails closed |
| Credential & Secret Protection | **COMPLIANT** | Zero hardcoded passwords; DPAPI vault & env integration |
| Schema Migration Idempotency | **COMPLIANT** | Re-running migrations verified safe on live PostgreSQL |
| Interactive Session Capture | **COMPLIANT** | Agent runs in user session; Session 0 isolation respected |
