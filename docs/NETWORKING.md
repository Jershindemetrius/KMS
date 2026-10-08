# KMS Networking & LAN Discovery Specification

## 1. Network Topology & Ports

| Port | Protocol | Usage | Direction |
|------|----------|-------|-----------|
| **19230** (or configured) | TCP / HTTP / HTTPS | Authoritative REST API & WebRTC Signaling | Agent/Console ➔ Server |
| **19230** | TCP / RFC 6455 (WSS) | Persistent Agent & Console Control Channel | Agent/Console ➔ Server |
| **5353** | UDP Broadcast/Multicast | Local LAN Discovery Beacon | Server ➔ LAN Broadcast |
| **50000–50100** | UDP | WebRTC Media / RTP Video Streams | Agent ➔ Console / SFU |

---

## 2. LAN Discovery Protocol

### 2.1 Automatic UDP Beacon Discovery
The KMS Server broadcasts UDP JSON beacon frames every 2 seconds on port 5353 to the local subnet broadcast address (`255.255.255.255`):

```json
{
  "service": "KMS_AUTHORITY",
  "version": "2.0.0",
  "serverIp": "192.168.1.100",
  "port": 19230,
  "tlsEnabled": true,
  "serverId": "kms-auth-srv-01",
  "timestamp": 1700000000000
}
```

Agents listening on port 5353 parse the beacon and automatically establish connection without requiring manual IP entry.

### 2.2 Enterprise Subnet & Wi-Fi Manual Fallback
In campus networks where UDP broadcast/multicast is filtered across VLANs, agents fall back to static environment or configuration overrides:
- `KMS_SERVER_HOST`: Hostname or IP of authoritative server (e.g. `kms.campus.karunya.edu` or `10.214.96.130`).
- `KMS_SERVER_PORT`: Port number (default `19230`).
- `kms-agent.json` config file parameter `serverEndpoint`.

---

## 3. Persistent WebSocket Control Channel

Both KMS Agent and KMS Console establish an authenticated RFC 6455 WebSocket connection to `/api/v1/ws`.

### Message Framing:
All control messages are JSON objects containing `type`, `sessionId`, and `payload`:
- `agent.heartbeat`: Lightweight ping with CPU/RAM telemetry.
- `session.start`: Notifies agent that an exam session has begun; instructs agent to start video pipeline.
- `session.stop`: Instructs agent to halt video pipeline.
- `stream.offer` / `stream.answer` / `stream.ice`: WebRTC signaling envelope.
- `remote.command`: Remote lock, unlock, broadcast message, or power management action.
