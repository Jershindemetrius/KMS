# KMS Device Registration & Identity Specification

## 1. Device Identity Model

KMS implements a cryptographically secure, multi-attribute identity model for student workstations:

$$\text{Identity} = \text{Device UUIDv4} + \text{Cryptographic Bearer Token} + \text{Host/MAC Attributes}$$

- **Device UUIDv4**: Permanent client-generated unique identifier stored persistently on the agent workstation (`kms-agent.json`).
- **Auth Token (`X-Device-Token`)**: 256-bit cryptographic token issued by KMS Server upon registration. All subsequent agent REST and WebSocket requests must supply this header.
- **Hardware Inventory Attributes**: MAC addresses, hostname, OS version, CPU architecture, and local IP addresses are cataloged as inventory metadata. MAC addresses are **never** used as authentication credentials.

---

## 2. Registration Workflow

```
┌───────────┐                     ┌────────────┐                     ┌─────────────┐
│ KMS Agent │                     │ KMS Server │                     │ Admin / GUI │
└─────┬─────┘                     └─────┬──────┘                     └──────┬──────┘
      │                                 │                                   │
      │ 1. POST /api/v1/devices/register│                                   │
      │ { deviceId, hostname, macs... } │                                   │
      ├────────────────────────────────►│                                   │
      │                                 │ 2. Insert as PendingApproval      │
      │ 3. 200 OK { authToken, status } │                                   │
      │◄────────────────────────────────┤                                   │
      │                                 │                                   │
      │                                 │ 4. GET /api/v1/devices/pending    │
      │                                 │◄──────────────────────────────────┤
      │                                 │ 5. POST /devices/:id/approve      │
      │                                 │◄──────────────────────────────────┤
      │                                 │ 6. Status updated to Approved     │
      │ 7. POST /api/v1/devices/heartbeat                                   │
      │    Header: X-Device-Token       │                                   │
      ├────────────────────────────────►│                                   │
      │ 8. 200 OK (Device Online)       │                                   │
      │◄────────────────────────────────┤                                   │
```

---

## 3. Heartbeat & Liveness State Machine

The server maintains a 30-second sliding heartbeat watchdog:
- **Heartbeat Interval**: 5 seconds.
- **`Online`**: Heartbeat received within the last 15 seconds.
- **`Reconnecting` / Degraded**: No heartbeat for 15–30 seconds.
- **`Offline`**: No heartbeat for >30 seconds. Workstation status automatically transitions to offline and active stream sessions are halted.

---

## 4. Workstation Security & Revocation

Administrators can reject, disable, or revoke workstation credentials from the KMS Console:
- **Disable (`POST /api/v1/devices/:id/disable`)**: Blocks all agent requests; returns HTTP 403.
- **Revoke / Regenerate Token**: Forces agent re-registration.
- **Hardware Collision Check**: If an agent attempts to register with an existing UUID but mismatched hardware fingerprints, the server flags an identity warning and requires administrator re-approval.
