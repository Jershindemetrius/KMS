# KMS Platform: Current State and Completion Guide

**Windows, macOS and Linux** · Based on your uploaded code (KMS-feat-windows-fix) and your original KMS.docx

---

## 1. Read this first

This document replaces my earlier design document. That one proposed building KMS from scratch with Tauri, Rust and a SQLite copy on every PC. **Your real code is further along and built differently**: it is a native C++ project (CMake) with a central server, a console and an agent. Rewriting it would throw away work that already passes 32 automated test suites. So this document follows your code and shows what is done, what is missing, and how to finish it on all three operating systems.

**How this was produced:** I read the source files, SQL migrations, build scripts and your audit reports. I did **not** compile or run the project, so every status below is a reading of the code and your reports, not a live test. Where your own documents contradict each other or the code, I say so.

## 2. What you have built

| Part | Folder | Job |
| --- | --- | --- |
| **KMS Server** | `apps/kms-server` | Authoritative brain: login, roles, classes, devices, sessions, audit log, frame cache, stream signaling. Built-in HTTP/HTTPS and WebSocket server. |
| **KMS Console** | `apps/kms-console` | Admin and Faculty app (native window on Windows, Linux and macOS). A thin client that only talks to the server. |
| **KMS Agent** | `apps/kms-agent` | Runs on every student PC: finds the server, registers, sends heartbeats, captures the screen, enforces lab policy. |
| **Tools** | `apps/kms-tools` | Installer, uninstaller, certificate generator. |
| **Core** | `core/` | Shared types, JSON, crypto, discovery packet, QOI image codec, logging. |
| **Platform layer** | `platform/` | One interface per OS feature (capture, input, clipboard, app restriction, session lock, system info, permissions) with a Windows, macOS and Linux version of each. |
| **Database** | `database/` | PostgreSQL client, migrations 001 to 003, seed data, JSON storage fallback. |
| **Packaging** | `installer/` | Windows Inno Setup, macOS DMG builder, Linux .deb and tarball with a systemd unit. |
| **Tests** | `tests/` | Unit and integration tests, including a 60-PC load test. |

Your reports state that 32 of 32 test suites pass (10 Windows-only suites skipped on the macOS machine used for that run) and that a 10-PC Windows pilot got a conditional pass.

## 3. How the system works (as built)

```
   Admin / Faculty Console  (Windows, macOS, Linux)
              |  HTTPS + WebSocket (REST API)
              v
        +-------------------+        +------------------------+
        |    KMS SERVER     | <----> |  PostgreSQL (central)  |
        |  auth, classes,   |        |  or JSON file backend  |
        |  devices, audit,  |        +------------------------+
        |  frame cache      |
        +---------+---------+
                  ^   HTTPS: heartbeat, commands, screen frames
                  |   UDP beacon from server (port 5353) for discovery
     +------------+------------+------------+
     |            |            |            |
  Agent PC 1   Agent PC 2   Agent PC 3  ... Agent PC 60
 (Win/Mac/Linux)
```

The rules built into the design (from your architecture documents):

- Students and the console **never touch the database**. Everything goes through the server API.
- A device is identified by a **device ID plus a server-issued token**. The MAC address is stored as device information but is not used to log in.
- A faculty member can only see classes and screens assigned to them. A student can only see their own data.
- A student belongs to at most one active class.

## 4. How the database works (as built)

**One central database on the server.** PostgreSQL is the main engine. A JSON-file backend exists as an alternative, and the code can convert between them.

Tables created by your migrations:

| Table | Purpose |
| --- | --- |
| `roles`, `users` | Admin, Faculty, Student accounts, password hashes |
| `classes` | Class name, section, and `schedule_timing` |
| `devices` | Each registered PC (including MAC address and status) |
| `device_assignments` | Which user is allowed on which device |
| `monitoring_sessions` | Lab or exam sessions: status, start time |
| `audit_logs` | Who did what, and when |
| `schema_migrations`, `kms_metadata` | Version tracking |

**Behaviour when things go wrong:**

- If the database is unreachable the server **fails closed** (it refuses to serve) and recovers when the database returns. Your Phase 7 report verified this.
- If the console cannot reach the server it shows an offline state. It deliberately **does not create a local database** (this is enforced by a test).
- **Multi-server sync:** the server can create a snapshot of its data and another server can apply it. Each record has a revision number and deleted records are kept as tombstones, so two servers can merge safely.

**What this means for your KMS.docx rule 4 (database syncs in real time on the same network):** it is met in the sense that every PC reads and writes the same live server over the LAN. It is **not** met in the sense of every student PC holding its own copy of the data. See section 6.

## 5. How screen sharing works (as built)

```
Student PC (agent)                    Server                     Faculty console
 capture screen  --QOI compress--> POST frame --> cache latest <-- GET frame (thumbnail)
  (1 to 3 fps)       over HTTPS     per device     with 304 caching   in a 60-tile grid
```

- The agent captures frames, compresses them with the QOI image codec (lossless and fast, but large) and **uploads them to the server** over HTTP or HTTPS.
- The server keeps the newest frame per device. The console asks for frames, and uses HTTP 304 responses to avoid re-sending unchanged images.
- The console grid works with up to about 1,000 cached frame aliases, sized so a 60-PC lab does not thrash.
- Policy from the server tells the agent the frame rate and size.

**Important gap:** your streaming document describes a WebRTC live video path (H.264, 30 fps, 1080p) with a signaling service. The signaling service exists, but I found **no WebRTC or video-encoder library anywhere in the code or build files**. So today the system really delivers a refreshing thumbnail grid through the server. A smooth, high-resolution, Veyon-style live view is **not built yet**. This is the same "workflow mixing" you noticed in the earlier version.

## 6. Your KMS.docx requirements: where each one stands

| Requirement | Status | Notes |
| --- | --- | --- |
| Admin creates class, assigns faculty and students, views faculty and student data | **Built and tested** | Admin workflow tests and class management tests exist |
| Faculty can add students | **Built** | Bulk CSV import and single create; fixed MAC handling in your last repair |
| Faculty adds class section and timing | **Built** | `section` and `schedule_timing` on classes; timing endpoints exist |
| Student sees class section and timing | **Likely built, verify** | Confirm the student portal shows it read-only |
| Profile page: view data, change password | **Built** | First-login password change supported |
| Faculty monitors about 60 screens | **Partly built** | Grid and cache work; a 60-PC load test exists; the physical pilot was only 10 PCs |
| Faculty controls student PC like Veyon | **Partly built** | Mouse and keyboard injection exists on all three OS. Live smooth video does not (section 5) |
| Student cannot switch apps during lab | **Partly built** | See section 7 |
| Copy and paste disabled | **Built on Windows, macOS and Linux (clipboard code present)** | Needs a real-hardware test on each OS |
| Monitoring by MAC and IP address | **Partly built** | MAC is stored and validated, but only as device information |
| Same network, database syncs in real time | **Met by design** | Central server on the LAN; no per-PC database |
| Screen sharing by MAC address, IP never shown | **Not built** | Frames go to the server by IP. Check that no screen in the console displays an IP |
| Offline and online auth and database (our later agreement) | **Not built** | No cloud sync, and the console refuses local data by design |
| Highest resolution | **Not built** | Capture is capped (the Linux code limits to 1920×1080 and 30 fps), and QOI frames are too heavy for big live streams |

## 7. Operating system by operating system

Your file `docs/PLATFORM_STATUS.md` says macOS and Linux are all stubs. **That file is out of date.** Both now have real code. Current picture from the source:

| Feature | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Screen capture | GDI confirmed; DXGI claimed in docs, verify | ScreenCaptureKit (real) | X11 only. Wayland returns an error |
| Remote mouse and keyboard | SendInput | CGEventPost | X11 XTest. Needs X11 |
| Clipboard block | Win32 clipboard | NSPasteboard | Implemented, verify method |
| Block app switching | Kills listed processes by name. No low-level keyboard hook found, so Alt+Tab is not blocked directly | **Not found in code** | Sends SIGTERM then SIGKILL to listed processes |
| Lock screen | LockWorkStation | Verify | Verify |
| Protected storage for device token | Windows DPAPI vault | **None (returns nothing)** | **None (returns nothing)** |
| Permissions check | Always returns true | Verify | Verify |
| Installer | Inno Setup script | DMG build script | .deb, tarball, systemd service |
| Code signing | Not in scripts | Not in scripts (no notarisation) | Not needed |

Things that will bite you in a real lab:

1. **Discovery uses UDP port 5353**, which is the standard mDNS port used by Apple Bonjour and Linux Avahi. If the code does not bind with address reuse, it will fail on Macs and many Linux PCs. Test this early, or move to an unused port.
2. **macOS needs one-time permissions** (Screen Recording and Accessibility). The agent should detect a missing permission and report it to the server, not fail quietly. The Windows permission check currently always says yes.
3. **Linux Wayland** (the default on recent Ubuntu and Fedora) blocks both capture and input injection. Labs should be set to an X11 session until PipeWire support is added.
4. **Tokens stored without protection** on macOS and Linux means a student with file access could copy a device token. Use the macOS Keychain and a root-only file on Linux.
5. **TLS is optional.** If certificates are missing the server runs plain HTTP. For a college lab this should refuse to start in production.

## 8. What is left, in priority order

### Priority 1: make it usable in a real lab

1. **Decide how live video works, then build it.** Two honest options:
   - **Option A (recommended):** keep the server-relayed thumbnails for the 60-tile grid, and add a hardware H.264 encode for the single selected student (Windows Media Foundation or NVENC, macOS VideoToolbox, Linux VAAPI), delivered over the LAN. That gives high resolution without overloading the network.
   - **Option B:** add a WebRTC library (such as libdatachannel) and finish the signaling that already exists. Either way, remove the WebRTC claims from the docs until it works.
2. **Finish app locking on macOS** and add a Windows low-level keyboard block (Alt+Tab, Windows key) so the rule is enforced, not just approximated by killing programs. Add an allowed-apps list so the lab does not break needed tools.
3. **Real-hardware tests on macOS and Linux.** Your reports already list this as deferred (ISSUE-P1-01).
4. **Run the three physical lab tests still blocked** from your Phase 7 pilot: network cable pull, cross-VLAN discovery, power cycle.

### Priority 2: close the gaps against KMS.docx

5. **MAC-based screen sharing:** keep MAC as the visible identity (seat plus MAC in the UI) and make sure no screen shows an IP. Resolve MAC to IP only inside the server. A pure MAC-only network path is not realistic across switches and is not worth building.
6. **Offline and online mode:** this only matters if you need each PC to log in when the server is down. If you do, add a signed offline login cache on the agent. If you do not, drop the requirement; your fail-closed server design is the safer choice.
7. **Highest resolution:** lift the 1080p and 30 fps caps when the encoder from step 1 exists.

### Priority 3: security, tidy-up and release

8. Certificate pinning and mutual TLS between agent and server (your ISSUE-P1-02). Make TLS required in production.
9. Platform-protected token storage on macOS and Linux (section 7).
10. A real permission check on Windows, macOS and Linux.
11. Multi-monitor and high-DPI handling in the thumbnail grid (ISSUE-P1-04).
12. **Confirm the student password rule with the college:** KMS.docx mentions date-of-birth passwords, the code generates random ones with forced change (ISSUE-P1-03).
13. **Build automation:** there is no CI. Add a GitHub Actions build for Windows, macOS and Linux, plus code signing for Windows and signing and notarisation for macOS (about USD 99 per year for the Apple developer account).
14. **Clean the documents.** You have about 70 reports; several contradict the code. Keep five: architecture, network, security, deployment, status.

## 9. Suggested order of work

| Step | Work | Why first |
| --- | --- | --- |
| 1 | Fix discovery port and test on real Mac and Linux PCs | Everything depends on agents finding the server |
| 2 | Permission checks and protected token storage | Needed before real students use it |
| 3 | App locking on all three OS | Core lab rule |
| 4 | Live focus view with H.264 | The Veyon-style feature you asked for |
| 5 | Physical lab tests (10 PCs, then 60) | Proves the numbers |
| 6 | TLS required, pinning, CI, signing | Release readiness |
| 7 | Wayland, multi-monitor, polish | Nice to have |

## 10. Decisions I need from you

1. **Live video:** Option A (H.264 for the selected student) or Option B (WebRTC)?
2. **Offline login:** do student PCs need to log in when the server is down, or is a fail-closed server acceptable?
3. **Which OS is the lab?** Mostly Windows, mixed, or mostly Linux? That sets the order of the OS work.
4. **Linux session type:** can lab PCs run X11 instead of Wayland?
5. **Allowed apps during class:** block everything except a list, or block only a list?
6. **Monitoring notice:** will students see a visible indicator that they are being monitored? I recommend yes, for legal and trust reasons.
