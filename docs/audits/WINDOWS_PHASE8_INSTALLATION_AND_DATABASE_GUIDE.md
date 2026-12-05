# KMS Windows Phase 8 — Administrator Installation & Database Architecture Guide

**System**: Karunya Monitoring System (KMS)  
**Platform**: Windows 10/11 x64  
**Date**: October 13, 2026  
**Audience**: IT Administrators, Lab In-Charges, Network Engineers, Systems Auditors  

---

## 1. Architectural Topology & Role Breakdown

The Karunya Monitoring System enforces a strict single-authority deployment architecture. **Under no circumstances should PostgreSQL be installed on student workstations or faculty desktop computers.**

### 1.1 Machine Role Matrix

| Machine Type | KMS Role Component | Required Software | Database Requirement | Port Permissions |
| :--- | :--- | :--- | :--- | :--- |
| **Designated Server Host** | `ROLE_SERVER` (`kms-server.exe`, `kms-certgen.exe`) | Windows 10/11/Server x64, PostgreSQL 16 x64, OpenSSL 3.x | **YES** (Authoritative DB engine) | Inbound TCP 8443, 8444; UDP 5353 |
| **Faculty Workstations** | `ROLE_CONSOLE` (`kms-console.exe`) | Windows 10/11 x64, OpenSSL 3.x DLLs | **NONE (Zero DB software)** | Outbound TCP 8443, 8444; Inbound UDP 5353 |
| **Student Workstations** | `ROLE_AGENT` (`kms-agent.exe`) | Windows 10/11 x64, OpenSSL 3.x DLLs | **NONE (Zero DB software)** | Outbound TCP 8443, 8444; Outbound UDP 5353 |

```
                              CAMPUS WI-FI / LAN
                                       |
    +----------------------------------+----------------------------------+
    |                                                                     |
    v                                                                     v
+-------------------------------+                             +-------------------------------+
|     Faculty Workstation       |                             |      Student Workstation      |
|  - Role: /ROLE=console        |                             |  - Role: /ROLE=agent          |
|  - kms-console.exe (GUI)      |                             |  - kms-agent.exe (Session 1+) |
|  - ZERO PostgreSQL DLLs       |                             |  - ZERO PostgreSQL DLLs       |
|  - Connects to HTTPS/WSS      |                             |  - Connects to HTTPS/WSS      |
+---------------+---------------+                             +---------------+---------------+
                |                                                             |
                | Outbound TCP 8443 (HTTPS) / 8444 (WSS)                      | Outbound TCP 8443 (HTTPS) / 8444 (WSS)
                +----------------------------+--------------------------------+
                                             |
                                             v
                             +-------------------------------+
                             |      Designated Server Host   |
                             |  - Role: /ROLE=server         |
                             |  - kms-server.exe             |
                             |  - PostgreSQL 16 x64 Service  |
                             |  - Localhost TCP 5432         |
                             +-------------------------------+
```

---

## 2. Server Installation & Database Setup

### 2.1 Step 1: Install PostgreSQL 16 on the Server Host
1. Download the official PostgreSQL 16 x64 Windows installer from EnterpriseDB.
2. Install with default port `5432` and locale `English, United States` or `C.UTF-8`.
3. Set a strong password for the `postgres` user.
4. Verify that the Windows service is running:
   ```cmd
   sc query postgresql-x64-16
   ```
5. Create the KMS authoritative database:
   ```cmd
   psql -U postgres -c "CREATE DATABASE kms_db;"
   ```

### 2.2 Step 2: Run the KMS Server Installer
Execute `kms-setup.exe` on the server host:

**Option A — GUI Installation**:
1. Run `kms-setup.exe` as Administrator.
2. Select the **KMS Server** radio button.
3. Choose installation path (default: `C:\Program Files\KMS`).
4. Click **Install**.
   - The installer automatically performs a non-blocking TCP socket probe to `127.0.0.1:5432`.
   - If PostgreSQL is detected, installation proceeds cleanly. If unreachable, the wizard alerts the administrator to start the database service.

**Option B — Silent CLI Automation**:
```cmd
kms-setup.exe /ROLE=server /DIR="C:\Program Files\KMS" /SILENT
```

### 2.3 Step 3: Secure Credential Management (No Hardcoded Passwords)
Never store database passwords in plaintext JSON files on disk. KMS provides two secure configuration methods:

#### Method A: Windows DPAPI Vault (Recommended for Windows Services)
Use the KMS DPAPI utility to store the database password in an encrypted file protected by the machine or user DPAPI master key (`CryptProtectData`):
```cmd
"C:\Program Files\KMS\kms-tools.exe" --vault-store --key="kms_db_password" --secret="<STRONG_POSTGRES_PASSWORD>"
```
The secret is securely saved at `%APPDATA%\Karunya\KMS\config\vault\kms_db_password.dpapi`. `kms-server.exe` automatically reads this vault on startup.

#### Method B: Environment Variable (Recommended for Container/CI/Service Scripts)
Set a system environment variable before starting the service:
```cmd
setx KMS_DB_PASSWORD "<STRONG_POSTGRES_PASSWORD>" /M
```
or run directly in an administrative command prompt:
```cmd
set KMS_DB_PASSWORD=<STRONG_POSTGRES_PASSWORD>
"C:\Program Files\KMS\kms-server.exe" --production
```

### 2.4 Server Database Detection & Automated Migration
When `kms-server.exe` starts:
1. Connects to `127.0.0.1:5432` with database `kms_db`.
2. Inspects `schema_migrations` table.
3. Automatically executes missing schema migrations in numerical sequence:
   - Migration `v1`: Core tables (users, classes, devices, sessions, audit_logs).
   - Migration `v2`: Soft-deletion partial unique indexes (`WHERE deleted = FALSE`) and foreign key constraints.
4. Migration execution is fully idempotent; re-running against an existing schema is a verified non-destructive no-op.

---

## 3. HTTPS / TLS Certificate Generation & Trust Establishment

In production mode (`--production`), KMS enforces strict TLS 1.3/1.2 encryption. Unencrypted HTTP is prohibited.

### 3.1 Step 1: Generate Root CA and Server Certificates
On the KMS Server host, run `kms-certgen.exe`:
```cmd
cd "C:\Program Files\KMS"
kms-certgen.exe --ca --out-dir="certs" --days=1825
kms-certgen.exe --server --ca-dir="certs" --san="10.0.0.5,kms-server.karunya.edu,localhost" --out-dir="certs" --days=825
```
This generates:
- `certs/ca_cert.pem` (Public Root CA Certificate)
- `certs/ca_key.pem` (Private CA Key — Protect securely!)
- `certs/server_cert.pem` (Server Certificate containing SAN IP and DNS names)
- `certs/server_key.pem` (Server Private Key)

### 3.2 Step 2: Distribute & Trust Root CA on Faculty and Student Computers
To prevent certificate validation rejections (`CERT_UNTRUSTED` or `X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY`), install `ca_cert.pem` on each faculty and student workstation:

```cmd
certutil -addstore -f "ROOT" "ca_cert.pem"
```
Or distribute `ca_cert.pem` via Active Directory Group Policy (GPO):
- **Computer Configuration** -> **Policies** -> **Windows Settings** -> **Security Settings** -> **Public Key Policies** -> **Trusted Root Certification Authorities**.

---

## 4. Faculty Workstation Deployment (`ROLE_CONSOLE`)

Faculty computers only require the Win32 native monitoring application.

### 4.1 Installation
Run the installer on the faculty PC:
```cmd
kms-setup.exe /ROLE=console /DIR="C:\Program Files\KMS" /SILENT
```
**Files Deployed**:
- `kms-console.exe`
- `libssl-3-x64.dll`, `libcrypto-3-x64.dll`
- Desktop & Start Menu shortcuts: `Karunya Monitoring System Console.lnk`

**PostgreSQL Check**:
- Verified: Zero database files installed.
- No PostgreSQL service, ODBC drivers, or `libpq.dll` required.

### 4.2 Connecting to KMS Server
1. Launch `kms-console.exe`.
2. Enter the KMS Server address (e.g., `https://kms-server.karunya.edu:8443` or IP `https://10.0.0.5:8443`).
   - If server discovery is active, the console automatically detects UDP beacons on port 5353 and populates the server endpoint.
3. Log in with faculty credentials.

---

## 5. Student Workstation Deployment (`ROLE_AGENT`)

Student computers run the lightweight telemetry and screen monitoring agent.

### 5.1 Installation
Run the installer on the student PC under an Administrator prompt:
```cmd
kms-setup.exe /ROLE=agent /DIR="C:\Program Files\KMS" /SILENT
```
**Files Deployed**:
- `kms-agent.exe`
- `libssl-3-x64.dll`, `libcrypto-3-x64.dll`

### 5.2 Interactive Desktop Session Execution (Session 0 Isolation Resolution)
- Windows Services run in **Session 0**, which has no display context. Screen capture APIs (`BitBlt`, `CreateCompatibleDC`) in Session 0 return black screens or failure codes.
- `kms-setup.exe` registers `kms-agent.exe` under:
  ```
  HKCU\Software\Microsoft\Windows\CurrentVersion\Run
  Value: KarunyaMonitoringSystemAgent = "C:\Program Files\KMS\kms-agent.exe"
  ```
- When the student logs into Windows (Session 1+), `kms-agent.exe` starts automatically in the active user desktop context, enabling reliable GDI desktop capture.

---

## 6. Windows Firewall Port Configuration

Execute the following PowerShell commands on the respective machines:

### 6.1 Server Host Inbound Rules
```powershell
New-NetFirewallRule -DisplayName "KMS HTTPS API Server" -Direction Inbound -LocalPort 8443 -Protocol TCP -Action Allow
New-NetFirewallRule -DisplayName "KMS WSS Streaming Server" -Direction Inbound -LocalPort 8444 -Protocol TCP -Action Allow
New-NetFirewallRule -DisplayName "KMS Discovery Beacon" -Direction Inbound -LocalPort 5353 -Protocol UDP -Action Allow
```

### 6.2 Faculty & Student Outbound Rules
Standard Windows Firewall allows outbound TCP traffic by default. If outbound filtering is enforced:
```powershell
New-NetFirewallRule -DisplayName "KMS Outbound HTTPS" -Direction Outbound -RemotePort 8443 -Protocol TCP -Action Allow
New-NetFirewallRule -DisplayName "KMS Outbound WSS" -Direction Outbound -RemotePort 8444 -Protocol TCP -Action Allow
```

---

## 7. Safe Non-Destructive Database Rollback Procedure

> [!CAUTION]
> **NEVER USE `dropdb kms_db` in production!**  
> Running `dropdb` destroys all attendance records, lab sessions, and student telemetry. Follow this non-destructive enterprise rollback procedure instead.

### 7.1 Pre-Upgrade Snapshot (Mandatory Step Before Any Upgrade)
```cmd
pg_dump -h 127.0.0.1 -p 5432 -U postgres -Fc -f "C:\KMS-Backups\kms_db_pre_upgrade_%DATE:~-4,4%%DATE:~-10,2%%DATE:~-7,2%.dump" kms_db
```

### 7.2 Staging Database Restoration & Verification
If a post-upgrade failure occurs:
1. Stop the KMS Server service:
   ```cmd
   sc stop kms-server
   ```
2. Restore the pre-upgrade snapshot into a temporary staging database:
   ```cmd
   createdb -h 127.0.0.1 -p 5432 -U postgres kms_db_rollback_staging
   pg_restore -h 127.0.0.1 -p 5432 -U postgres -d kms_db_rollback_staging "C:\KMS-Backups\kms_db_pre_upgrade_20261013.dump"
   ```
3. Verify integrity of the restored staging data:
   ```cmd
   psql -h 127.0.0.1 -p 5432 -U postgres -d kms_db_rollback_staging -c "SELECT count(*) FROM users; SELECT count(*) FROM devices;"
   ```
4. Perform an atomic database swap:
   ```cmd
   psql -h 127.0.0.1 -p 5432 -U postgres -c "ALTER DATABASE kms_db RENAME TO kms_db_failed_upgrade;"
   psql -h 127.0.0.1 -p 5432 -U postgres -c "ALTER DATABASE kms_db_rollback_staging RENAME TO kms_db;"
   ```
5. Revert binary files to the previous stable release.
6. Restart the KMS Server service:
   ```cmd
   sc start kms-server
   ```
7. Verify normal server operation via `/api/v1/health`.
