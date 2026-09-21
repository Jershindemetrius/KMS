# KMS Phase 1A — Networking & Peer Synchronization Baseline

## 1. Executive Summary
This document records the exact networking architecture, HTTP REST server, peer synchronization engine, authentication rules, and status handling implemented in KMS Phase 1A.

## 2. Server Networking Architecture (`apps/kms-server/http`)
- **HTTP/REST Server**: Custom HTTP/1.1 server (`HttpServer.cpp`) built on POSIX sockets (Linux/macOS) and Winsock2 (Windows).
- **Request Routing**: `HttpRouter` routes API endpoints to `ApiController` handlers and serves dynamic HTML SPA Web Portals (`/admin`, `/faculty`, `/student`, `/login`).
- **Same-Server Model**: Multiple browser dashboards (Admin, Faculty, Student) connecting to the **SAME** KMS server communicate directly via REST HTTP (`Browser -> KMS REST API -> DatabaseManager`). Client-to-client browser database sync is not used.
- **Multi-Server Node Model**: `PeerSyncService` operates strictly server-to-server between **DIFFERENT** KMS server nodes on campus LAN/Wi-Fi.

## 3. Peer Synchronization & Token Security
- **Token Configuration**: Configured via environment variable `KMS_SYNC_TOKEN` or `server_config.json` (`syncToken`). Passed during server startup from `ServerConfig` into `PeerSyncService::setSyncToken()`.
- **Unconfigured Fail-Safe**: If `KMS_SYNC_TOKEN` is missing/empty, `PeerSyncService` declines sync and logs `PEER SYNC DISABLED — KMS_SYNC_TOKEN NOT CONFIGURED`.
- **Endpoint Protection**: `/api/v1/sync/database`, `/api/v1/sync/merge`, and `/api/v1/sync/state` require valid `X-KMS-Sync-Token` header matching configured token (or active Admin session token).
- **HTTP Status Code Parsing**: `PeerSyncService::httpGet()` parses HTTP response status codes:
  - `200`: Success, process payload merge.
  - `401` / `403`: Recorded as `AUTH_FAILED` status.
  - `404` / `500`: Recorded as `FAILED` status with exact status code in error message.

## 4. Current Implementation Status Matrix

| Feature / Protocol | Phase 1A Status | Target Phase | Implementation Notes |
| :--- | :--- | :--- | :--- |
| HTTP/1.1 REST Server | **REAL** | Phase 1A | Synchronous raw socket server with dynamic JSON API. |
| Master UDP Discovery | **REAL** | Phase 1A | UDP broadcast beacon & listener for server node discovery. |
| Wireless Peer DB Sync | **REAL** | Phase 1A | PeerSyncService with HTTP status parsing and token authentication. |
| Token Security | **REAL** | Phase 1A | Enforces `KMS_SYNC_TOKEN`; fails safely when unconfigured. |
| Password Hash Auth | **REAL** | Phase 1A | Strict `CryptoUtils::verifyPassword()` without plaintext fallbacks. |
| Persistent Agent Socket (WebSocket/WSS) | **NOT IMPLEMENTED** | Phase 1B | Agent transport target for Phase 1B. |
| WebRTC Screen Streaming | **NOT IMPLEMENTED** | Phase 5 | Low-latency screen grid streaming target for Phase 5. |
