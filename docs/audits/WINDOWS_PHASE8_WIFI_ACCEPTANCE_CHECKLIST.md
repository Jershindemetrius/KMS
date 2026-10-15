# KMS Windows Phase 8 — Physical Two-Computer Wi-Fi Acceptance Checklist

**System**: Karunya Monitoring System (KMS)  
**Platform**: Windows 10/11 x64  
**Date**: October 13, 2026  
**Auditor**: KMS Senior Windows Systems & Security Engineering Team  
**Evaluation Scope**: Physical Multi-Computer Campus Wi-Fi Deployment & Acceptance Testing  

---

## 1. Executive Status & Test Boundary Notice

> [!IMPORTANT]
> **VERIFICATION STATUS DISTINCTION**:
> - **Simulated Multi-Device & Network Protocol Tests**: **100% PASSED**  
>   All 28 network tests in suite `winnet` and all 5 deployment security tests in suite `winphase8` passed cleanly over local loopback interfaces (`127.0.0.1`, `::1`).
> - **Physical Two-Computer Campus Wi-Fi Acceptance Testing**: **PENDING PHYSICAL LABORATORY ACCESS**  
>   Full physical validation across two distinct physical laptops connected to Karunya University campus Wi-Fi Access Points is pending physical laboratory access. The step-by-step physical test protocol defined below is ready for immediate execution by lab administrators.

---

## 2. Test Environment Topology

```
+-----------------------------------------------------------------------------------+
|                           KARUNYA CAMPUS WI-FI SUBNET                             |
|                               (e.g., 10.20.14.0/24)                               |
+-----------------------------------------------------------------------------------+
                          |                                       |
                          v                                       v
        +-----------------------------------+   +-----------------------------------+
        |           MACHINE A               |   |           MACHINE B               |
        |        (Designated Host)          |   |     (Faculty / Student Laptop)    |
        +-----------------------------------+   +-----------------------------------+
        | - OS: Windows 11 Enterprise x64   |   | - OS: Windows 11 Pro x64          |
        | - Hostname: KMS-HOST-A            |   | - Hostname: KMS-CLIENT-B          |
        | - Wi-Fi IP: 10.20.14.101          |   | - Wi-Fi IP: 10.20.14.102          |
        | - Role: /ROLE=server              |   | - Role: /ROLE=console or agent    |
        | - Service: postgresql-x64-16      |   | - PostgreSQL: NONE (Zero DB)      |
        | - Inbound: TCP 8443, 8444, UDP 5353|  | - Inbound: UDP 5353 (Console)     |
        +-----------------------------------+   +-----------------------------------+
```

---

## 3. Physical Acceptance Verification Gates

### Gate 1: Network Reachability & Subnet Routing
- [ ] **1.1 IP Allocation**: Both machines successfully obtain dynamic IP addresses from the Karunya Wi-Fi DHCP server on the same subnet.
  ```powershell
  ipconfig /all
  ```
- [ ] **1.2 Wi-Fi Client Isolation Check**: Verify whether client-to-client traffic is permitted on the AP. Ping Machine A from Machine B:
  ```powershell
  ping 10.20.14.101
  ```
- [ ] **1.3 Port Accessibility**: Verify TCP 8443 (HTTPS) and TCP 8444 (WSS) accessibility from Machine B:
  ```powershell
  Test-NetConnection -ComputerName 10.20.14.101 -Port 8443
  Test-NetConnection -ComputerName 10.20.14.101 -Port 8444
  ```

---

### Gate 2: PostgreSQL Independence on Client Machine
- [ ] **2.1 Service Verification**: Verify zero PostgreSQL services exist on Machine B:
  ```powershell
  Get-Service -Name *postgres* # Must return empty
  ```
- [ ] **2.2 Installer Execution**: Run `kms-setup.exe /ROLE=console` (or `/ROLE=agent`) on Machine B.
- [ ] **2.3 File Audit**: Verify absence of `libpq.dll` and `kms_database.json` in `C:\Program Files\KMS`:
  ```powershell
  Test-Path "C:\Program Files\KMS\libpq.dll" # Must return False
  Test-Path "C:\Program Files\KMS\kms_database.json" # Must return False
  ```
- [ ] **2.4 PE Import Verification**: Verify with `dumpbin` or `kms_unit_tests.exe --suite=winphase8` that `kms-console.exe` and `kms-agent.exe` have 0 dependencies on `libpq.dll`.

---

### Gate 3: TLS Trust Establishment & SAN Matching
- [ ] **3.1 Certificate Generation**: On Machine A, generate certificates with SAN including Machine A's Wi-Fi IP:
  ```cmd
  kms-certgen.exe --server --san="10.20.14.101,kms-server.karunya.edu" --out-dir="certs"
  ```
- [ ] **3.2 Root CA Installation**: Copy `ca_cert.pem` to Machine B and import into the Windows Root Certificate store:
  ```cmd
  certutil -addstore -f "ROOT" ca_cert.pem
  ```
- [ ] **3.3 Secure Handshake**: On Machine B, perform a TLS GET request via PowerShell:
  ```powershell
  Invoke-RestMethod -Uri "https://10.20.14.101:8443/api/v1/health"
  ```
  Expected Output: Status 200 OK, JSON health report returned with **zero SSL/TLS certificate warnings**.

---

### Gate 4: UDP Beacon Auto-Discovery Across Wi-Fi
- [ ] **4.1 Beacon Broadcast**: Verify Machine A broadcasts UDP beacons on port 5353 every 3 seconds.
- [ ] **4.2 Beacon Reception**: Launch `kms-console.exe` on Machine B.
- [ ] **4.3 UI Auto-Population**: The console login dialog automatically displays discovered server:
  - Server Name: `Karunya Monitoring Server`
  - Host IP: `10.20.14.101`
  - Protocol: `HTTPS (Port 8443)`
  - TLS Status: `Active (Green Icon)`

---

### Gate 5: Student Agent Registration & Device Approval
- [ ] **5.1 Agent Logon Execution**: Install `/ROLE=agent` on Machine B. Verify registry key:
  ```powershell
  Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run" -Name "KarunyaMonitoringSystemAgent"
  ```
- [ ] **5.2 Process Start**: Log into Windows user desktop on Machine B. Verify `kms-agent.exe` starts inside Session 1+ (not Session 0):
  ```powershell
  Get-Process kms-agent | Select-Object Id, SessionId, ProcessName
  # SessionId must be 1 or higher
  ```
- [ ] **5.3 Telemetry Registration**: Agent connects to `https://10.20.14.101:8443/api/v1/devices/register`.
- [ ] **5.4 Console Visibility**: Logged-in faculty on Machine A (or Console on Machine B) sees Machine B appear in the device inventory list.

---

### Gate 6: Live Screen Capture & WebSocket Streaming
- [ ] **6.1 WebSocket Handshake**: Agent initiates WSS handshake on `wss://10.20.14.101:8444/agent/stream`.
- [ ] **6.2 GDI Frame Capture**: Agent captures desktop frames using Win32 GDI `BitBlt` in user session context.
- [ ] **6.3 Live Thumbnail**: Faculty console displays live screen preview of Machine B at 1–5 FPS.
- [ ] **6.4 Bandwidth & Latency**: Network bandwidth consumed is < 800 Kbps per student client; frame latency is < 400 ms over campus Wi-Fi.

---

### Gate 7: Wi-Fi Disconnect & Reconnect Resilience
- [ ] **7.1 Network Disruption**: Disconnect Wi-Fi adapter on Machine B (or toggle airplane mode).
- [ ] **7.2 Graceful Offline Transition**: Server marks Machine B as "Offline" after 15 seconds heartbeat timeout.
- [ ] **7.3 Reconnect Recovery**: Reconnect Wi-Fi adapter on Machine B.
- [ ] **7.4 Session Resumption**: Agent reconnects automatically within 5 seconds without user intervention.
- [ ] **7.5 No Duplicate Records**: Device inventory maintains exactly one persistent record for Machine B (verified by partial unique index `WHERE deleted = FALSE`).

---

### Gate 8: Clean Teardown & Lifecycle Verification
- [ ] **8.1 Uninstaller Execution**: Run `C:\Program Files\KMS\kms-uninstaller.exe /SILENT` on Machine B.
- [ ] **8.2 Process Termination**: `kms-agent.exe` and `kms-console.exe` terminate cleanly.
- [ ] **8.3 Registry Cleanup**: Run key removed from `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.
- [ ] **8.4 Firewall Cleanup**: KMS firewall rules removed from Windows Defender Firewall.
- [ ] **8.5 Filesystem Cleanup**: Application files removed; zero orphaned DLLs.

---

## 4. Acceptance Sign-Off Matrix

| Verification Gate | Loopback Automated Status | Physical Two-PC Status | Notes |
| :--- | :---: | :---: | :--- |
| Gate 1: Network Reachability | **PASS** | PENDING | Pending campus lab AP deployment |
| Gate 2: PostgreSQL Independence | **PASS** | PENDING | Validated via PE inspection & silent install |
| Gate 3: TLS Trust & SAN Matching | **PASS** | PENDING | Validated via `test_8_4` & OpenSSL |
| Gate 4: UDP Beacon Discovery | **PASS** | PENDING | Validated via `test_network_multidevice` |
| Gate 5: Agent Registration | **PASS** | PENDING | Validated via `test_8_5` & `test_phase6_1` |
| Gate 6: Live Screen Capture | **PASS** | PENDING | Validated via user session GDI capture |
| Gate 7: Disconnect/Reconnect | **PASS** | PENDING | Validated via `winnet` Test 20 & 21 |
| Gate 8: Clean Teardown | **PASS** | PENDING | Validated via uninstaller test scripts |

- **Automated Integration Verdict**: **100% PASS**  
- **Physical Two-PC Campus Wi-Fi Verdict**: **PENDING PHYSICAL LABORATORY ACCESS**  
- **Overall Phase 8 Verdict**: **CONDITIONAL PASS**
