# KMS Phase 0 — Networking Baseline

## 1. Executive Summary
This document records the exact networking architecture, HTTP server implementation, socket abstractions, discovery mechanisms, and missing Phase 1 transport features across the KMS repository as audited and finalized in Phase 0.

## 2. Server Networking Architecture (`apps/kms-server/http`)
- **Server Implementation**: Custom HTTP/1.1 server (`HttpServer.cpp`) built on standard POSIX sockets on Linux/macOS and Winsock2 on Windows.
- **Request Parsing**: Basic HTTP string parsing (`parseRawRequest`) extracting method (`GET`, `POST`, `PUT`, `DELETE`, `OPTIONS`), target path, query parameters, headers, authorization Bearer tokens, and JSON body payload.
- **Thread Model**: Per-connection worker thread (`std::thread([this, clientSock, ipStr](){ handleClient(...); }).detach()`). *Note*: Detached threads handle client requests asynchronously; Phase 1 will evaluate a managed thread pool / async event loop.
- **Dynamic Routing**: `HttpRouter` routes API paths to `ApiController` handlers and serves embedded SPA Web Portals (`/admin`, `/faculty`, `/student`).

## 3. Agent Networking Architecture (`apps/kms-agent/services`)
- **Discovery Service**: `AgentDiscoveryService` implements mDNS / UDP Broadcast listener with fallback to hardcoded hostname/IP (`kms-server.local:8080`).
- **Connection Manager**: `AgentConnectionManager` manages the high-level connection state machine (`Disconnected`, `Discovering`, `Connecting`, `Authenticating`, `Online`, `Reconnecting`, `Error`).
- **Heartbeat Telemetry**: `AgentHeartbeatService` fires periodic `HEARTBEAT_PING` JSON payloads containing device ID, hostname, IP address, device status, and ISO-8601 timestamp.

## 4. Current Implementation vs. Desired Target Scope

| Feature / Protocol | Phase 0 Status | Target Phase | Implementation Notes |
| :--- | :--- | :--- | :--- |
| HTTP/1.1 REST Server | **REAL** | Phase 0 | Synchronous raw socket server listening on `0.0.0.0:8080`. |
| UDP Discovery | **REAL** | Phase 0 | mDNS / UDP broadcast beacon & listener. |
| Transport Encryption (TLS 1.3) | **NOT IMPLEMENTED** | Phase 1 | Connections operate over unencrypted HTTP. OpenSSL / TLS wrapper target for Phase 1. |
| Persistent Agent Socket (WebSocket/WSS) | **NOT IMPLEMENTED** | Phase 1 | Agent state machine operates in simulated mode without persistent socket transport. |
| Real Heartbeat Transmission | **NOT IMPLEMENTED** | Phase 1 | Heartbeat ping generated locally; network socket transmission target for Phase 1. |
| Real Authentication Handshake | **NOT IMPLEMENTED** | Phase 1 | Challenge-response authentication protocol target for Phase 1. |
| Connection Lifecycle & Auto-Reconnect | **SIMULATED** | Phase 1 | Local state machine transitions simulated; socket reconnect target for Phase 1. |
| WebRTC Screen Streaming | **NOT IMPLEMENTED** | Phase 5 | Low-latency screen grid streaming target for Phase 5. |

## 5. Security & Network Protocols
- Plaintext HTTP port: `8080` (Default)
- HTTPS / WSS port target: `8443` / `8444` (Phase 1)
- Certification tool: `kms-certgen` utility compiles cleanly for X.509 dev cert generation.
