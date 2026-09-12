# KMS — Karunya Monitoring System

**KMS** is a C++20 cross-platform computer laboratory monitoring and management system designed for university environments.

> **Phase 0 Baseline Status**: Audited, remediated, zero compiler warnings, and verified by automated unit & integration test suites. Real agent ↔ server persistent socket transport, TLS 1.3/WSS, WebRTC streaming, and native OS platform abstractions are planned for Phase 1 and subsequent engineering phases.

---

## Current Phase-0 Baseline (Implemented & Verified)
- **C++20 Core Architecture**: Clean platform abstraction layer (PAL) interfaces, core data models, domain entities, and monadic `Result<T>` error handling.
- **Agent/Server Foundation**: Modular architecture dividing `kms-server`, `kms-agent`, `kms-certgen`, `kms_core`, `kms_platform`, and `kms_database`.
- **Zero-Conf Discovery**: mDNS / UDP broadcast beacon & listener foundation (`AgentDiscoveryService`).
- **Connection State Machine**: Connection lifecycle state machine (`Disconnected`, `Discovering`, `Connecting`, `Authenticating`, `Online`, `Reconnecting`).
- **Payload Generation**: Device registration and periodic heartbeat telemetry ping payload generation.
- **REST & Web Portals**: Custom raw HTTP/1.1 REST server with embedded SPA Web Portals (`/student`, `/faculty`, `/admin`, `/login`).
- **File Persistence**: JSON file-based database storage engine (`DatabaseManager`).
- **Automated Verification**: `14/14` internal unit and integration test cases passing; 1 CTest test runner passing (100%).
- **Simulated Concurrency Validation**: 60 concurrent simulated lab workstations pass the in-process load test (execution time is environment-dependent).

---

## Currently Partial / Simulated Development State
- **Agent Transport**: State machine and registration payload generation operate in simulated mode pending Phase 1 persistent socket layer.
- **Heartbeat Telemetry**: Heartbeat ping payloads are generated locally in an event loop; network transmission is unattached.
- **Windows Platform PAL**: Process enumeration and logical lock flags implemented; Win32 permissions check returns placeholder success state (`Phase 3 target`).
- **Development Security**: Bootstrap account (`admin@karunya.edu` / `admin123`) enabled for local dev testing; must be rotated/removed before production deployment.

---

## Currently Not Implemented (Target Architecture — Phase 1+)
- **Phase 1**: Real persistent Agent ↔ Server control transport (WebSocket / WSS), TLS 1.3 encryption wrapper, live heartbeat network transmission, challenge-response network authentication.
- **Phase 2**: Live socket-backed device registry and dynamic capability negotiation.
- **Phase 3**: Production Win32 permissions API checks and OS-level desktop lock curtain (`LockWorkStation`).
- **Phase 4**: Complete macOS PAL (ScreenCaptureKit, CGWindow, Accessibility TCC) and Linux PAL (X11/Wayland display capture).
- **Phase 5**: Low-latency H.264/VP8 screen frame encoding and WebRTC screen streaming engine.
- **Phase 6**: Live Veyon-like student grid view and focus UI.
- **Phase 7**: Kiosk mode exam lockdown, process termination by image name, clipboard clearing, and website filtering.
- **Phase 9**: Production authentication hardening, JWT session tokens, and optional PostgreSQL backend database migration.
- **Phase 10**: Physical multi-machine campus network deployment and 3-hour continuous soak validation.

---

## Build & Test Instructions

```bash
# 1. Clean previous build directory
rm -rf build

# 2. Configure CMake (C++20 required)
cmake -B build -DCMAKE_BUILD_TYPE=Debug

# 3. Build All Targets
cmake --build build

# 4. Run CTest Registered Test Runner
ctest --output-on-failure --test-dir build

# 5. Run Direct Test Binary
./build/tests/kms_unit_tests
```
