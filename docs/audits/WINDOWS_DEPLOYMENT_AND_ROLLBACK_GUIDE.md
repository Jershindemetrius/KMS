# KMS Windows Deployment, Security Architecture, and Safe Rollback Guide

## 1. Prerequisites & Target Architecture

| Component | Target Machine | Dependencies Required | Network Ports |
| :--- | :--- | :--- | :--- |
| **KMS Server** | Designated Server Host Only | PostgreSQL 16 x64, OpenSSL 3.x, Visual C++ 2026 Runtime | TCP 8443 (HTTPS), TCP 8444 (WSS), UDP 5353 (Discovery) |
| **Faculty Console** | Faculty Workstations | OpenSSL 3.x, Visual C++ 2026 Runtime (**ZERO PostgreSQL**) | Outbound TCP 8443 (HTTPS/WSS) |
| **Student Agent** | Student Lab Workstations | Visual C++ 2026 Runtime (**ZERO PostgreSQL**) | Outbound TCP 8443 (HTTPS/WSS), Inbound UDP 5353 (Discovery) |

> [!IMPORTANT]
> **PostgreSQL Independence**: Ordinary faculty and student workstations communicate exclusively with the KMS Server REST/WebSocket API over secure TLS. They must **never** install, configure, or connect to PostgreSQL directly.

---

## 2. KMS Server Installation & Configuration

### 2.1 Database Setup (PostgreSQL 16) — Server Host Only
1. Verify PostgreSQL 16 service is active:
   ```powershell
   Get-Service postgresql-x64-16
   ```
2. Create dedicated production database and least-privilege KMS user:
   ```sql
   CREATE DATABASE kms_db;
   CREATE USER kms_user WITH ENCRYPTED PASSWORD '<ADMIN_CHOSEN_DATABASE_PASSWORD>';
   GRANT ALL PRIVILEGES ON DATABASE kms_db TO kms_user;
   ```
3. Set the database password securely in Windows environment or DPAPI vault:
   ```powershell
   [Environment]::SetEnvironmentVariable('KMS_DB_PASSWORD', '<ADMIN_CHOSEN_DATABASE_PASSWORD>', 'Machine')
   ```
   *Never commit database credentials to configuration files, source code, or command-line scripts.*

4. Database migrations (`001_initial_schema.sql` and `002_soft_delete_unique_partial_indexes.sql`) run automatically on first server startup and are idempotent.

### 2.2 Server Configuration (`config/server_config.json`)
The production configuration enforces TLS transport and strict PostgreSQL isolation:
```json
{
  "server": {
    "name": "Karunya Monitoring System Server",
    "environment": "production",
    "version": "1.0.0"
  },
  "database": {
    "storageBackend": "postgres",
    "host": "127.0.0.1",
    "port": 5432,
    "dbName": "kms_db",
    "user": "kms_user",
    "password": "",
    "maxPoolSize": 20,
    "connectTimeoutSeconds": 5,
    "sslMode": "prefer"
  },
  "network": {
    "bindAddress": "0.0.0.0",
    "httpPort": 8080,
    "httpsPort": 8443,
    "wssPort": 8444,
    "enableTls": true,
    "tlsCertPath": "configs/server.crt",
    "tlsKeyPath": "configs/server.key"
  },
  "monitoring": {
    "maxGridFps": 2,
    "maxFocusFps": 15,
    "heartbeatTimeoutSeconds": 15,
    "heartbeatIntervalSeconds": 5,
    "maxConcurrentDevices": 120
  }
}
```
*Note on loopback security*: When PostgreSQL runs locally on `127.0.0.1`, `sslMode: "prefer"` operates safely across Windows local loopback. For remote database hosts across campus network subnets, `sslMode: "verify-full"` is mandatory.

### 2.3 Generating TLS Certificates & Client Trust
Generate trusted deployment certificates using `kms-certgen.exe`:
```cmd
kms-certgen.exe --out-dir=configs --hostname=kms-server.campus.karunya.edu --ip=192.168.1.100
```
To establish trust on faculty and student client PCs:
1. Export the generated root CA (`configs/ca.crt`).
2. Import into Windows Trusted Root Certification Authorities store:
   ```powershell
   Import-Certificate -FilePath "configs\ca.crt" -CertStoreLocation "Cert:\LocalMachine\Root"
   ```

### 2.4 Starting the Server
- **Production Service Mode:**
  ```cmd
  set KMS_ENV=production
  "C:\Program Files\KMS\bin\kms-server.exe" --production
  ```
- **Initial Administrator Setup:**
  On first run, the server starts in unprovisioned state (`requiresSetup: true`). Connect using `kms-console.exe` or browse to `https://127.0.0.1:8443/api/v1/auth/setup-admin` to establish primary administrator credentials. No default passwords exist.

---

## 3. Student Agent Mass Deployment

### 3.1 Silent Role Installation
Execute the unified installer in student workstation agent mode:
```cmd
KMS-Setup-1.0.0-Windows.exe /SILENT /ROLE=agent /DIR="C:\Program Files\KMS"
```
The installer automatically:
- Extracts `kms-agent.exe` and OpenSSL TLS runtime DLLs.
- Omits all PostgreSQL DLLs (`libpq.dll`) and database files.
- Registers auto-start in the interactive student session (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).
- Preserves Session 1+ interactive desktop capture without Session 0 isolation issues.

### 3.2 Server Discovery
The agent discovers the server automatically via UDP beacon on port 5353. For segmented subnets, administrators can provide an environment override:
```cmd
setx KMS_SERVER_HOST "kms-server.campus.karunya.edu" /M
setx KMS_SERVER_PORT "8443" /M
setx KMS_SERVER_TLS "true" /M
```

---

## 4. Faculty Console Deployment

1. Run `KMS-Setup-1.0.0-Windows.exe` and select **Faculty Console Only** (or CLI `/ROLE=console`).
2. No PostgreSQL database, service, or driver is installed or required.
3. Launch `kms-console.exe` from Desktop shortcut or Start Menu.
4. Enter designated KMS Server address or allow automatic beacon discovery.
5. Authenticate using authorized faculty credentials.

---

## 5. Post-Deployment Verification Checklist

- [ ] KMS Server starts with PostgreSQL 16 authoritative persistence (`[INFO] KMS Storage Mode: POSTGRESQL`).
- [ ] TLS HTTPS listener active on port 8443 (`[INFO] HTTPS server running on port 8443`).
- [ ] No client PCs have PostgreSQL installed or connected.
- [ ] Student agent connects and enrolls (`[INFO] Workstation registered via secure API`).
- [ ] Faculty console Live Grid renders active workstation streams.
- [ ] Partial unique active indexes verify: soft-deleted students or workstations do not prevent re-registration.
- [ ] Windows DPAPI credential store verified for zero plaintext secret persistence.

---

## 6. Safe Rollback and Disaster Recovery Procedures

> [!WARNING]
> **Data Safety Mandatory Rule**: Never drop a production database (`dropdb`) as a routine upgrade rollback step. Dropping the database causes irreversible data loss of student sessions, audit trails, and device enrollments.

### 6.1 Pre-Upgrade Verification Snapshot
Always take a verified binary dump before performing upgrades or schema changes:
```cmd
pg_dump.exe -U kms_user -h 127.0.0.1 -Fc kms_db > C:\KMS_Backups\kms_db_pre_upgrade_%DATE:~10,4%%DATE:~4,2%%DATE:~7,2%.dump
```
Verify the dump file is non-empty and readable:
```cmd
pg_restore.exe --list C:\KMS_Backups\kms_db_pre_upgrade_*.dump
```

### 6.2 Safe Rollback Procedure
If an upgrade fails or must be rolled back:
1. **Stop Application Service**:
   ```powershell
   Stop-Process -Name kms-server -Force -ErrorAction SilentlyContinue
   ```
2. **Preserve Current Database**:
   Rename the current database for forensic audit rather than dropping it:
   ```sql
   ALTER DATABASE kms_db RENAME TO kms_db_failed_upgrade_preserved;
   ```
3. **Restore Verified Snapshot to Staging Database**:
   ```cmd
   createdb.exe -U kms_user -h 127.0.0.1 kms_db
   pg_restore.exe -U kms_user -h 127.0.0.1 -d kms_db -v C:\KMS_Backups\kms_db_pre_upgrade_*.dump
   ```
4. **Deploy Previous Known-Good Application Binaries**:
   Restore previous binaries from backup or re-run setup with the previous release.
5. **Verify Data Integrity Before Cutover**:
   Run database connectivity and record checks before restoring user traffic.
6. **Start Previous Version Service**:
   Start `kms-server.exe` and confirm healthy startup status on `/api/v1/health`.
