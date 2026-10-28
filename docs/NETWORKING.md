# KMS Networking & LAN Discovery Specification

## 1. Network Topology & Ports

| Port | Protocol | Usage | Direction |
|------|----------|-------|-----------|
| **8080** (or configured) | TCP / HTTP | Authoritative REST API & WebRTC Signaling (dev/pilot without TLS) | Agent/Console ➔ Server |
| **8443** | TCP / HTTPS | Authoritative REST API & Signaling (production TLS) | Agent/Console ➔ Server |
| **8444** | TCP / WSS | Persistent Agent & Console Control Channel (`GET /api/v1/ws`, token required) | Agent/Console ➔ Server |
| **34567** | UDP Broadcast/Multicast | Local LAN Discovery Beacon | Server ➔ LAN Broadcast |

---

## 2. LAN Discovery Protocol

### 2.1 Automatic UDP Beacon Discovery
The KMS Server broadcasts UDP JSON beacon frames every 2 seconds on port 34567 to the local subnet broadcast address (`255.255.255.255`):

```json
{
  "service": "KMS_AUTHORITY",
  "version": "2.0.0",
  "serverIp": "192.168.1.100",
  "port": 8080,
  "tlsEnabled": true,
  "serverId": "kms-auth-srv-01",
  "timestamp": 1700000000000
}
```

Agents listening on port 34567 parse the beacon and automatically establish connection without requiring manual IP entry.

### 2.2 Enterprise Subnet & Wi-Fi Manual Fallback
In campus networks where UDP broadcast/multicast is filtered across VLANs, agents fall back to static environment or configuration overrides:
- `KMS_SERVER_HOST`: Hostname or IP of authoritative server (e.g. `kms.campus.karunya.edu` or `10.214.96.130`).
- `KMS_SERVER_PORT`: Port number (default `8080`, `8443` with TLS).
- `kms-agent.json` config file parameter `serverEndpoint`.

---

## 3. Persistent WebSocket Control Channel

Both KMS Agent and KMS Console establish an authenticated RFC 6455 WebSocket connection to `/api/v1/ws`.

> Phase 2 note: the upgrade handshake requires a bearer session or device
> token (anonymous upgrades get `401`); agent heartbeats currently travel as
> `POST /api/v1/devices/heartbeat`, and screen frames as authenticated HTTP
> uploads — the WS channel carries the upgrade handshake and future
> control/signaling traffic, not the heartbeat/frame pipeline.

### Message Framing:
All control messages are JSON objects containing `type`, `sessionId`, and `payload`:
- `agent.heartbeat`: Lightweight ping with CPU/RAM telemetry.
- `session.start`: Notifies agent that an exam session has begun; instructs agent to start video pipeline.
- `session.stop`: Instructs agent to halt video pipeline.
- `stream.offer` / `stream.answer` / `stream.ice`: WebRTC signaling envelope.
- `remote.command`: Remote lock, unlock, broadcast message, or power management action.
