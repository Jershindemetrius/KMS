# KMS (Karunya Monitoring System) — Architecture Specification

## 1. System Overview

KMS is a cross-platform, enterprise-grade classroom and examination monitoring platform designed for real-time laboratory surveillance, student-workstation management, and academic exam integrity.

```
Admin / Faculty Console (Windows / macOS / Linux)
      │
      │ REST API (JSON over HTTPS / HTTP)
      │ WebSocket (RFC 6455 WSS / WS Control Channel)
      │ WebRTC Signaling (SDP Offer/Answer & ICE Exchange)
      ▼
KMS Authoritative Server
      │
      ├─► Authentication & Role-Based Access Control (Admin, Faculty, Student)
      ├─► Session Coordinator & Academic Invariant Validation
      ├─► Device Registry & Cryptographic Token Authority
      ├─► WebRTC Signaling & Stream Authorization Broker
      ├─► Multi-Server Replication & Sync Snapshot Engine
      └─► Authoritative Database Engine (JSON Runtime & PostgreSQL Ready)
      ▲
      │ Authenticated TCP / TLS / WSS
      │ UDP Discovery Beacons (Port 34567)
      │ WebRTC Real-Time Screen Stream / QOI Fallback
      │
KMS Student Agents (Windows DXGI/GDI, macOS ScreenCaptureKit, Linux X11/PipeWire)
```

---

## 2. Core Architectural Invariants

1. **Client-Server Authoritative Architecture**: Student workstations and KMS Consoles **never** directly access or synchronize the database over LAN/Wi-Fi. All state queries and mutations flow strictly through authenticated KMS Server REST APIs and WebSocket control channels.
2. **Device Identity**: Device identity is established via a permanent cryptographic UUIDv4 paired with a server-issued high-entropy bearer token (`X-Device-Token`). Hardware MAC addresses are treated as hardware metadata/inventory attributes, never as authentication credentials.
3. **Academic Isolation & Hierarchy**:
   - **One-Student-One-Class**: A student can belong to at most one active class at any time. Violations are rejected server-side with HTTP 409 Conflict.
   - **Faculty Multi-Class & Ownership Isolation**: Faculty can teach 0..N classes, but cannot access or inspect classes or live video feeds of classes taught by other faculty. Unauthorized requests are rejected with HTTP 403 Forbidden.
   - **Student Isolation**: Students can never access class rosters, faculty lists, or monitoring feeds of other workstations.
4. **Authoritative Media Transport**:
   - Primary: Real-time WebRTC media streams (H.264 / VP8) negotiated via authenticated SDP offer/answer and ICE candidate exchange.
   - Secondary / Fallback: Low-bandwidth QOI/BMP frame captures for diagnostic thumbnails and network degradation fallback.
5. **Deterministic Multi-Server Replication**:
   - Monotonic entity revisions (`revision`) and epoch timestamps (`updatedAtMs`) with tombstone records (`deleted: true`) for conflict-free state synchronization across server instances.

---

## 3. Component Architecture

### 3.1 KMS Server (`kms-server`)
- **HTTP/REST Engine**: Built-in high-performance HTTP router supporting keep-alive, SSL/TLS encryption, and RFC 6455 WebSocket upgrades.
- **Service Layer**:
  - `AuthService`: Password hashing (PBKDF2/SHA-256 + salt), JWT-style session tokens, session invalidation on password reset or account deletion.
  - `SessionCoordinatorService`: Authoritative gateway for class assignment, student transfers, faculty binding, and active exam session lifecycle.
  - `DeviceRegistryService`: Device approval, MAC lookup, online/offline tracking, heartbeat watchdog, remote command dispatch.
  - `StreamSignalingService`: WebRTC session broker, class-isolated feed authorization, SDP offer/answer queue, ICE candidate routing.
  - `AuditService`: Tamper-evident structured audit logging (`audit.log`) tracking administrative, academic, device, and stream events.
  - `DatabaseManager`: High-performance indexed storage engine with atomic transactional commits (`.tmp` write + atomic rename) and PostgreSQL migration parity.

### 3.2 KMS Console (`kms-console`)
- **Native GUI Client**: Native Windows (Win32/DirectX) and Linux GUI providing Admin and Faculty workflows.
- **Real-Time Dashboards**:
  - Admin: User management, device approvals, audit logs, CSV roster imports, multi-server snapshot replication.
  - Faculty: My Classes, Student Roster view, Exam Session Coordinator, and Live Monitoring Video Grid with configurable FPS and telemetry.

### 3.3 KMS Agent (`kms-agent`)
- **Cross-Platform Background Service**:
  - Windows: DXGI Desktop Duplication API with GDI BitBlt fallback.
  - macOS: ScreenCaptureKit hardware-accelerated capture with display sleep/wake recovery.
  - Linux: X11 / PipeWire desktop capture.
- **Communications**:
  - Automatic LAN discovery via UDP multicast/broadcast (port 34567) with environment fallback (`KMS_SERVER_HOST`, `KMS_SERVER_PORT`).
  - Persistent WebSocket control channel with exponential reconnect backoff.
