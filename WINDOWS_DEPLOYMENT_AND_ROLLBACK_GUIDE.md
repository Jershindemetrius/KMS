# KMS Windows Deployment and Rollback Guide

**Platform:** Windows 10 / 11 (x64)  
**Target Environment:** Karunya University Computer Laboratories & Wi-Fi Campus Infrastructure  
**Version:** 1.0.0 Release  
**Date:** October 13, 2026  

---

## 1. System Requirements & Architecture Overview

```
                      +---------------------------------------+
                      |       Central Server / Primary Host    |
                      |   - PostgreSQL 16 (Port 5432)         |
                      |   - kms-server.exe (Port 8080 / 8443)  |
                      |   - UDP Beacon Service (Port 5353)    |
                      +-------------------+-------------------+
                                          |
                +-------------------------+-------------------------+
                |                                                   |
+---------------+-------------------+             +-----------------+-----------------+
|        Faculty Console Host       |             |     Student Lab Workstations      |
|   - kms-console.exe               |             |   - kms-agent.exe (Auto-launch)   |
|   - Direct HTTPS REST to Server   |             |   - Screen Capture & Telemetry    |
+-----------------------------------+             +-----------------------------------+
```

### 1.1 Host Requirements
1. **Server Host (Faculty Workstation / Lab Server):**
   - Windows 10 or 11 (64-bit) or Windows Server 2019/2022.
   - PostgreSQL 16 installed and running on `127.0.0.1:5432`.
   - Inbound Windows Firewall rules allowed for TCP 8080 (or 8443) and UDP 5353.
2. **Student Workstations (Fleet of 30–60 PCs per Lab):**
   - Windows 10 or 11 (64-bit).
   - Network connectivity to Server IP via Ethernet switch or Lab Wi-Fi VLAN.
   - Outbound network access allowed to Server TCP port 8080/8443.
3. **Faculty Laptops / Consoles:**
   - Windows 10 or 11 (64-bit).
   - Network access to Server IP on same subnet/VLAN.

---

## 2. Server Installation & Configuration

### 2.1 Database Setup (PostgreSQL 16)
1. Ensure PostgreSQL 16 service is running:
   ```powershell
   Get-Service postgresql*
   ```
2. Create the production database and user:
   ```sql
   CREATE DATABASE kms_db;
   CREATE USER postgres WITH ENCRYPTED PASSWORD 'Zanvis@2026';
   GRANT ALL PRIVILEGES ON DATABASE kms_db TO postgres;
   ```
3. Run the schema migrations (automatically executed by `kms-server.exe` on first start, or manually via `database/migrations/001_initial_schema.sql` and `002_soft_delete_unique_partial_indexes.sql`).

### 2.2 Server Configuration (`configs/server_config.json`)
Create or edit `configs/server_config.json`:
```json
{
  "role": "primary",
  "database": {
    "storageBackend": "postgres",
    "host": "127.0.0.1",
    "port": 5432,
    "dbName": "kms_db",
    "user": "postgres",
    "password": "Zanvis@2026",
    "maxPoolSize": 20,
    "connectTimeoutSeconds": 5,
    "sslMode": "prefer"
  },
  "network": {
    "bindAddress": "0.0.0.0",
    "httpPort": 8080,
    "httpsPort": 8443,
    "enableTls": false
  },
  "monitoring": {
    "maxGridFps": 2,
    "maxFocusFps": 15,
    "heartbeatTimeoutSeconds": 15,
    "heartbeatIntervalSeconds": 5,
    "maxConcurrentDevices": 60
  }
}
```

### 2.3 Starting the Server
- **Interactive Mode:**
  ```cmd
  kms-server.exe --headless
  ```
- **Production Mode (with TLS Enforcement):**
  ```cmd
  set KMS_ENV=production
  kms-server.exe --headless --production
  ```

---

## 3. Student Agent Mass Deployment

### 3.1 Silent Installation via KMS Setup
Run `setup.exe` or `KMS-Setup-1.0.0-Windows.exe` silently across target lab PCs:
```cmd
setup.exe /SILENT /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /ROLE=agent /SERVER=192.168.1.100:8080
```

### 3.2 Automated Startup via Windows Registry
To ensure the agent launches inside the student's interactive desktop session upon login:
```cmd
reg add "HKLM\Software\Microsoft\Windows\CurrentVersion\Run" /v "KmsAgent" /t REG_SZ /d "\"C:\Program Files\Karunya\KMS\kms-agent.exe\" --server=192.168.1.100:8080" /f
```

### 3.3 Windows Firewall Outbound Rule
```cmd
netsh advfirewall firewall add rule name="KMS Agent Outbound" dir=out action=allow program="C:\Program Files\Karunya\KMS\kms-agent.exe" enable=yes
```

---

## 4. Faculty Console Deployment

1. Run `setup.exe` and choose **Console Only** or launch `kms-console.exe`.
2. Enter the server IP address (e.g. `192.168.1.100:8080`) or click **Auto-Detect** to discover via UDP beacon.
3. Sign in with faculty credentials or default administrator account:
   - **Email:** `admin@karunya.edu`
   - **Password:** `admin123`

---

## 5. Post-Deployment Verification Checklist

- [ ] PostgreSQL connection established (`[INFO] KMS Storage Mode: POSTGRESQL`).
- [ ] UDP Beacon broadcasting on port 5353 (`[INFO] UDP Beacon 5353 actively broadcasting`).
- [ ] Student agent connects and registers (`[INFO] Device registered successfully`).
- [ ] Faculty console renders 2x2 or 4x4 grid of student desktops at 2 FPS.
- [ ] Focus mode inspects single workstation at 15 FPS with remote input capability.
- [ ] Screen lock curtain deploys smoothly upon session lock command.
- [ ] Deleting a workstation or student user soft-deletes properly without blocking re-registration.

---

## 6. Rollback & Disaster Recovery Procedures

### 6.1 Server Rollback
1. Stop `kms-server.exe`:
   ```powershell
   Stop-Process -Name kms-server -Force
   ```
2. Remove authority lock file if held:
   ```powershell
   Remove-Item "$env:APPDATA\Karunya\KMS\kms-server.authority.lock" -Recurse -Force
   ```
3. Restore previous PostgreSQL backup:
   ```cmd
   dropdb -U postgres kms_db
   createdb -U postgres kms_db
   psql -U postgres -d kms_db -f backup_pre_deployment.sql
   ```
4. Restart previous version executable.

### 6.2 Agent Rollback
1. Terminate running agent instances:
   ```powershell
   Stop-Process -Name kms-agent -Force
   ```
2. Remove registry auto-start entry:
   ```cmd
   reg delete "HKLM\Software\Microsoft\Windows\CurrentVersion\Run" /v "KmsAgent" /f
   ```
3. Delete agent installation directory:
   ```cmd
   rd /s /q "C:\Program Files\Karunya\KMS"
   ```
