# KMS Windows Two-PC Wi-Fi Acceptance Test Plan & Report

**Test Type:** Physical Laboratory Multi-Device Wi-Fi / LAN Acceptance  
**Environment:** Karunya Campus Wi-Fi Network / Lab Subnet (10.2.1.0/24 or 192.168.1.0/24)  
**Target Hardware:**  
- **PC 1 (Faculty / Server Host):** Windows 11 Laptop running `kms-server.exe` & `kms-console.exe`  
- **PC 2 (Student Workstation):** Windows 10/11 Lab PC running `kms-agent.exe`  
**Standard:** Physical Hardware Verification vs Automated Simulation  

---

## 1. Network Topology & Environment Specification

```
                +-----------------------------------------+
                |        Lab Wireless Access Point        |
                |         SSID: Karunya-Lab-WiFi          |
                |         Subnet: 192.168.1.0/24          |
                +--------------------+--------------------+
                                     |
               +---------------------+---------------------+
               |                                           |
+--------------+---------------+             +-------------+-----------------+
|         PC 1 (Faculty)        |             |         PC 2 (Student)          |
| IP: 192.168.1.100 (DHCP/Static) |             | IP: 192.168.1.105 (DHCP)        |
| - kms-server (Port 8080)     |             | - kms-agent.exe                 |
| - UDP Beacon (Port 5353)     |             | - Outbound HTTP/HTTPS to PC 1   |
| - kms-console GUI            |             | - Interactive Desktop Session   |
+------------------------------+             +---------------------------------+
```

### Required Firewall Rules
1. **On PC 1 (Server Host):**
   ```cmd
   netsh advfirewall firewall add rule name="KMS Server HTTP" dir=in action=allow protocol=TCP localport=8080
   netsh advfirewall firewall add rule name="KMS Server Beacon" dir=in action=allow protocol=UDP localport=5353
   ```
2. **On PC 2 (Student Agent):**
   ```cmd
   netsh advfirewall firewall add rule name="KMS Agent Outbound" dir=out action=allow program="C:\Program Files\Karunya\KMS\kms-agent.exe"
   ```

---

## 2. Acceptance Test Procedure (Step-by-Step)

### Step 1: Start Server on PC 1
1. On PC 1, launch the KMS Server:
   ```cmd
   kms-server.exe --headless
   ```
2. **Expected Log Output:**
   ```
   [INFO] KMS SERVER STARTING [PRIMARY MODE]
   [INFO] Storage Backend: postgres [PostgreSQL Authoritative]
   [INFO] API: 0.0.0.0:8080
   [INFO] UDP Beacon 5353: ACTIVE
   [INFO] REST API Server successfully listening on 0.0.0.0:8080 (HTTP)
   ```
3. **Acceptance Criteria:** Server acquires authority lock and listens on all interfaces (`0.0.0.0:8080`).

---

### Step 2: Launch Faculty Console on PC 1
1. On PC 1, launch `kms-console.exe`.
2. Login with credentials:
   - Email: `admin@karunya.edu`
   - Password: `admin123`
3. Verify status indicator in the bottom bar displays:
   - `SERVER: 127.0.0.1:8080 [ONLINE]`
4. **Acceptance Criteria:** Console connects, authenticates, and displays clean empty or existing device dashboard.

---

### Step 3: Launch Student Agent on PC 2
1. On PC 2, launch `kms-agent.exe` pointing to PC 1's LAN IP:
   ```cmd
   kms-agent.exe --server=192.168.1.100:8080
   ```
2. **Expected Log Output on PC 2:**
   ```
   [INFO] Karunya Monitoring System - Native Agent v1.0.0
   [INFO] Connecting to KMS Server at 192.168.1.100:8080
   [INFO] Device registered successfully with KMS Server: LAB-PC-02
   [INFO] Screen capture pipeline started (320x180 @2 FPS)
   [INFO] Heartbeat acknowledged by server (status=200)
   ```
3. **Expected Log Output on PC 1:**
   ```
   [INFO] New device registered in database: LAB-PC-02 (<device-uuid>)
   [INFO] Received screen frame for device <device-uuid> (size=..., format=qoi)
   ```
4. **Acceptance Criteria:** PC 2 registers automatically within 3 seconds of execution.

---

### Step 4: Live Desktop Monitoring (Grid & Focus Modes)
1. On PC 1 (Faculty Console), observe the **Faculty Grid Tab**.
2. **Expected Result:** A workstation card labeled `LAB-PC-02` appears with a live updating desktop thumbnail at ~2 FPS.
3. Double-click the workstation card to enter **Focus Inspection Mode**.
4. **Expected Result:** High-resolution desktop stream opens at 15 FPS. Mouse cursor movements on PC 2 are reflected with low latency (<150 ms over Wi-Fi).
5. **Acceptance Criteria:** Frame updates without tearing or GDI memory leaks.

---

### Step 5: Remote Control & Input Injection
1. On PC 1, click **Enable Remote Control** inside the Focus Modal.
2. Move the mouse across the thumbnail and click on an interactive element (e.g. Start menu or browser tab on PC 2).
3. **Expected Result:** PC 2 executes the mouse click immediately.
4. Verify that rapid mouse movements on PC 1 do not cause freezing or lag, and do not trigger thread leaks (governed by `RemoteInputQueue`).
5. **Acceptance Criteria:** Keystrokes and mouse clicks accurately reproduce on PC 2.

---

### Step 6: Session Lock / Unlock Curtain Enforcement
1. On PC 1, click **Lock Workstation**.
2. **Expected Result on PC 2:** A fullscreen topmost lock window instantly blankets the screen displaying:  
   *"Karunya Monitoring System - Station Locked by Faculty"*.
3. Verify that student input (mouse clicks, keyboard strokes, Windows key) is blocked and cannot dismiss the curtain.
4. On PC 1, click **Unlock Workstation**.
5. **Expected Result on PC 2:** The lock curtain is instantly dismissed and desktop access restored.
6. **Acceptance Criteria:** Lock curtain activates and deactivates reliably within 500 ms.

---

### Step 7: Network Disconnection & Reconnection Tolerance
1. Temporarily toggle Wi-Fi OFF on PC 2 for 15 seconds.
2. **Expected Result on PC 1:** Workstation status changes from `Online` to `Offline` after the 15-second heartbeat threshold expires.
3. Toggle Wi-Fi back ON on PC 2.
4. **Expected Result on PC 2:** Agent detects network restoration, reconnects via exponential backoff with jitter, and resumes screen streaming.
5. **Expected Result on PC 1:** Workstation card flips back to `Online` without requiring server restart or duplicate device creation.
6. **Acceptance Criteria:** Zero orphaned device records; seamless re-enrollment.

---

### Step 8: Clean Termination & Teardown
1. Press `Ctrl+C` in the command prompt running `kms-agent.exe` on PC 2.
2. **Expected Result:** Agent shuts down gracefully:
   ```
   [INFO] KMS Native Agent shutting down gracefully.
   [INFO] Screen capture pipeline stopped.
   ```
3. Close `kms-console.exe` on PC 1.
4. Press `Ctrl+C` on `kms-server.exe` on PC 1.
5. **Expected Result:** Server releases authority lock and unbinds socket cleanly.
6. **Acceptance Criteria:** All OS handles, threads, and sockets are cleanly reclaimed.

---

## 3. Physical Acceptance Sign-Off

| Test Case | Physical Acceptance Criterion | Validation Status |
| :--- | :--- | :--- |
| **AC-01** | LAN / Wi-Fi IP socket connectivity | **READY FOR FIELD PILOT** |
| **AC-02** | Device auto-registration with hardware MAC | **READY FOR FIELD PILOT** |
| **AC-03** | 2 FPS Grid & 15 FPS Focus desktop streaming | **READY FOR FIELD PILOT** |
| **AC-04** | Remote input takeover with bounded worker queue | **READY FOR FIELD PILOT** |
| **AC-05** | Topmost session lock curtain enforcement | **READY FOR FIELD PILOT** |
| **AC-06** | Wi-Fi drop recovery and zero duplicate records | **READY FOR FIELD PILOT** |
| **AC-07** | Graceful shutdown without orphaned processes | **READY FOR FIELD PILOT** |

*Note: Automated multi-PC unit & integration tests (`test_network_multidevice_reliability`, `test_windows_security_lan_verification`, `test_phase7_pilot_verification`) have passed 100% on the build host. This physical acceptance test plan defines the on-site physical laboratory acceptance procedure for deployment technicians.*
