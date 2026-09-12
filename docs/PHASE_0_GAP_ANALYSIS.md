# KMS Phase 0 — Comprehensive Gap Analysis (Post-Remediation & Freeze)

## 1. Executive Summary
This document records all remediated baseline findings from Phase 0 and itemizes all remaining architectural gaps deferred to Phase 1 through Phase 10.

## 2. Fixed in Phase 0

| Subsystem / File | Original Issue / Finding | Severity | Phase 0 Fix / Resolution |
| :--- | :--- | :--- | :--- |
| `core/common/Types.hpp` | MSVC `#define _stricmp strcasecmp` global macro hack. | MEDIUM | Removed macro hack; implemented `kms::core::iequals(std::string_view, std::string_view)` helper function. Added unit test. |
| `AuditService.cpp` | Ignored `[[nodiscard]]` database initialization result. | LOW | Handled `initialize()` `Result<void>` return value; returns error status on failure. |
| `AgentRegistrationService.cpp` | Ignored `[[nodiscard]]` device info collection result. | LOW | Handled `collectDeviceInfo()` `Result<DeviceInfo>` return value; populates info on success only. |
| `AgentPolicyWatchdog.cpp` | Ignored `[[nodiscard]]` `startCapture()` result. | LOW | Handled `Result<void>` return value; logs warning if capture initialization fails. |
| `test_server_api.cpp` | Ignored `[[nodiscard]]` `createClass()` result. | LOW | Captured result and asserted success in unit test. |
| `test_load_60_pcs.cpp` | Range-loop temporary `std::string` compiler warning. | LOW | Converted initializer loop to `const char* uname` iteration. Zero compiler warnings. |
| `AgentConnectionManager.cpp` | Log claimed successful network transport transmission. | MEDIUM | Reworded logs to explicitly state `"network transport unattached; Phase 1 target"`. |
| `AgentHeartbeatService.cpp` | Log claimed "Heartbeat sent" without active socket. | MEDIUM | Reworded logs to state `"Heartbeat ping generated (simulated transport loop)"`. |
| `SessionCoordinatorService.cpp` | Session participant initialized as `deviceId = "auto-assigned"` & `isConnected = true`. | MEDIUM | Corrected default participant state to `deviceId = "unassigned-provisional"` and `isConnected = false`. |

---

## 3. Itemized Gaps Deferred to Future Phases

### Deferred to Phase 1: Real Agent ↔ Server Transport & Protocol
- **Subsystem**: Agent Networking & Communication
- **Files**: `apps/kms-agent/services/AgentConnectionManager.cpp`, `AgentHeartbeatService.cpp`, `apps/kms-server/http/HttpServer.cpp`
- **Current Behavior**: Simulated state transitions and local heartbeat ping generator without active WebSocket/TLS transport sockets.
- **Desired Behavior**: Persistent WebSocket/WSS client-server transport over TLS 1.3 with real heartbeat network transmission, challenge-response authentication handshake, and automatic reconnection lifecycle.
- **Severity**: **HIGH** | **Target Phase**: Phase 1

### Deferred to Phase 2: Device Registry & Association
- **Subsystem**: Device Association & Capability Negotiation
- **Files**: `apps/kms-server/services/DeviceRegistryService.cpp`, `SessionCoordinatorService.cpp`
- **Current Behavior**: Session participant state defaults to `"unassigned-provisional"` and `isConnected = false`. Device capabilities hardcoded defaults.
- **Desired Behavior**: Automatic device discovery association, live socket-backed device registry, dynamic capability negotiation, and online/offline status syncing.
- **Severity**: **HIGH** | **Target Phase**: Phase 2

### Deferred to Phase 3: Production Windows Platform Controls
- **Subsystem**: Windows Platform Abstraction Layer (PAL)
- **Files**: `platform/windows/WindowsPermissions.cpp`, `WindowsSessionManager.cpp`, `WindowsPlatformFactory.cpp`
- **Current Behavior**: `WindowsPermissions` hardcodes `return true` unconditionally. `WindowsSessionManager` sets an internal boolean `m_isLocked` without OS locking.
- **Desired Behavior**: Real Win32 API token permission verification (`CheckTokenMembership`, screen recording token), OS-level desktop lock (`LockWorkStation` / custom secure desktop switch), GDI/DXGI capture optimization, and Win32 remote input injection.
- **Severity**: **HIGH** | **Target Phase**: Phase 3

### Deferred to Phase 4: macOS & Linux Platform Implementations
- **Subsystem**: macOS & Linux Platform Abstraction Layer (PAL)
- **Files**: `platform/macos/MacOSPlatformFactory.cpp`, `platform/linux/LinuxPlatformFactory.cpp`
- **Current Behavior**: `MacOSPlatformFactory` and `LinuxPlatformFactory` return `nullptr` for all 8 platform interface methods.
- **Desired Behavior**: Concrete macOS PAL implementation using ScreenCaptureKit, CGWindow, CoreGraphics remote input injection, Accessibility TCC permissions; Linux X11/Wayland display capture and procfs process management.
- **Severity**: **HIGH** | **Target Phase**: Phase 4

### Deferred to Phase 5: Low-Latency Screen Streaming & WebRTC
- **Subsystem**: Screen Capture & Video Streaming Engine
- **Files**: `apps/kms-agent/services/AgentPolicyWatchdog.cpp`, `core/` streaming components
- **Current Behavior**: Local stub frame capture interface without frame encoding or streaming.
- **Desired Behavior**: Real-time H.264/VP8 screen frame encoding, low-latency WebRTC / RTSP streaming engine for live student screen thumbnails and full-screen view.
- **Severity**: **MEDIUM** | **Target Phase**: Phase 5

### Deferred to Phase 6: Teacher Dashboard & Live Grid UI
- **Subsystem**: User Interface & Monitoring Console
- **Files**: `apps/kms-server/ui/`, Web Portal SPA
- **Current Behavior**: Static web portal templates (`/admin`, `/faculty`, `/student`) and basic Win32 GUI shell.
- **Desired Behavior**: Dynamic Veyon-like live student grid view, focused device zoom, remote command trigger UI, and real-time status indicators.
- **Severity**: **MEDIUM** | **Target Phase**: Phase 6

### Deferred to Phase 7: Exam Lockdown & Policy Enforcement
- **Subsystem**: Policy Enforcement & Security Constraints
- **Files**: `apps/kms-agent/services/AgentPolicyWatchdog.cpp`
- **Current Behavior**: Policy watchdog applies default restriction flags in memory.
- **Desired Behavior**: Active application process termination by image name, clipboard clearing, website/URL filtering, and kiosk mode exam lockdown.
- **Severity**: **MEDIUM** | **Target Phase**: Phase 7

### Deferred to Phase 8: Fail-Safe Recovery & Watchdog
- **Subsystem**: Agent Reliability & Fault Tolerance
- **Files**: `apps/kms-agent/` agent daemon service
- **Current Behavior**: Agent process handles network disconnect with local state machine reset.
- **Desired Behavior**: Background watchdog daemon, auto-restart on process crash, network drop recovery, and un-killable system service deployment.
- **Severity**: **MEDIUM** | **Target Phase**: Phase 8

### Deferred to Phase 9: Production Security & Audit Hardening
- **Subsystem**: Production Security & Cryptography
- **Files**: `apps/kms-server/services/AuthService.cpp`, `database/`
- **Current Behavior**: Development bootstrap credentials (`admin@karunya.edu` / `admin123`) enabled when DB is empty; JSON file storage.
- **Desired Behavior**: Mandatory initial admin password change prompt, JWT/HMAC token signing, database encryption at rest, PostgreSQL backend database migration option, and tamper-evident audit logs.
- **Severity**: **MEDIUM** | **Target Phase**: Phase 9

### Deferred to Phase 10: Multi-Agent Scale & 3-Hour Continuous Soak Validation
- **Subsystem**: System Validation & Quality Assurance
- **Files**: `tests/integration/test_load_60_pcs.cpp`
- **Current Behavior**: In-process load test simulates 60 concurrent worker threads registering and heartbeating in memory. Execution time is environment-dependent.
- **Desired Behavior**: Multi-machine physical lab deployment, 60+ real agent connections, 3-hour continuous continuous soak test without memory leaks or dropped frames.
- **Severity**: **HIGH** | **Target Phase**: Phase 10
