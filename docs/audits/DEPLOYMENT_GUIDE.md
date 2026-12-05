# KMS Deployment Guide — LAN (Primary / Viewer)

## Architecture (verified against this tree)

One **primary** server owns the authoritative database. Consoles and agents are
thin clients of that server's API. There is no peer-to-peer database sync:
being on the same Wi-Fi does not synchronize anything by itself, and MAC
addresses do not connect databases.

```
KMS Console → HTTP(S) → KMS Server → local kms_database.json
KMS Agent   → HTTP(S) → KMS Server → (PostgreSQL planned, JSON today)
```

`ServerConfig` (`apps/kms-server/config/ServerConfig.hpp`): `role` is
`"primary"` or `"viewer"`, with `primaryHost`/`primaryPort` pointing viewers
at the primary.

## Ports and firewall

| Use | Default | Protocol |
|---|---|---|
| HTTP API | 8080 (`DEFAULT_HTTP_PORT`) | TCP inbound on primary |
| HTTPS | 8443 (`DEFAULT_HTTPS_PORT`) | TCP inbound on primary (when TLS on) |
| WSS | 8444 (`DEFAULT_WSS_PORT`) | TCP inbound on primary (when TLS on) |
| Discovery beacon | 34567 (`UDP_BEACON_PORT`) | UDP inbound on agents/consoles |

Windows example (primary at `192.168.10.10`):

```
netsh advfirewall firewall add rule name="KMS-API" dir=in action=allow protocol=TCP localport=8080
netsh advfirewall firewall add rule name="KMS-Beacon" dir=in action=allow protocol=UDP localport=34567
```

Verify from the second machine before anything else:

```
curl http://192.168.10.10:8080/api/v1/health
```

If this fails, stop: no KMS feature can work across the machines. Typical
cause on university Wi-Fi is client isolation (devices cannot reach each
other). Use a wired lab LAN or a local hotspot on the same subnet instead.

## Bring-up order

1. **Primary:** set `bindAddress` to the machine's LAN IP in
   `configs/server_config.json` (not `0.0.0.0` if you rely on UDP discovery —
   the beacon must advertise a reachable address), start
   `kms-server --headless`, confirm `/api/v1/health`.
2. **First-run admin:** `POST /api/v1/auth/setup-admin` once; it locks after
   the first admin exists. Or set `KMS_ADMIN_INITIAL_PASSWORD` for seeding.
3. **Agents:** point each agent at the primary —
   `KMS_SERVER_HOST=192.168.10.10 KMS_SERVER_PORT=8080` (agent also honors
   `KMS_SERVER_IP`; default fallback port is 8080). Start `kms-agent`.
   Devices register as pending approval; approve them in the Admin console.
4. **Assign:** create the student, assign to class, assign to the approved
   workstation. Login from any other workstation is rejected server-side
   (`DEVICE_NOT_ASSIGNED_TO_USER`); transfer invalidates old sessions.
5. **Consoles:** connect every console to the same primary address. Two
   consoles on one server see identical data; two servers never share data.

## Environment variables (all verified in source)

| Variable | Used by | Effect |
|---|---|---|
| `KMS_SERVER_HOST` / `KMS_SERVER_PORT` | server, agent, console | bind / connect address |
| `KMS_SERVER_IP` | agent discovery fallback | same as host |
| `KMS_ADMIN_INITIAL_PASSWORD` | server seeding | initial admin password |
| `KMS_DB_PASSWORD` | server config | database password (never written to config files by `serialize()`) |
| `KMS_DATABASE_PATH` | tests / database | override JSON database path |
| `KMS_TLS_ENABLED` / `KMS_SERVER_TLS` | agent transport | enable TLS client |
| `KMS_TLS_STRICT` / `KMS_TLS_CA` | agent transport | verify peer cert + hostname (recommended on shared Wi-Fi) |
| `KMS_SERVER_TLS_CERT` / `KMS_SERVER_TLS_KEY` | server | cert paths (`configs/server.crt`, `configs/server.key` defaults) |

Secrets rule: passwords and keys go in environment or uncommitted local
files only — never in committed configuration.

## Screen monitoring expectations

Agent capture → QOI → authenticated HTTP upload → server frame cache →
console polling (grid ~2fps, focus ~10fps). This is a preview pipeline, not
real-time video: expect heartbeat-granularity freshness (5s interval, 15s
timeout), not millisecond latency. Faculty see only screens their role,
class ownership, enrollment, and session policy authorize.

## Troubleshooting

- Second machine sees empty data → it started its own server (split-brain).
  Run only agents/consoles there, pointed at the primary.
- Agent stuck reconnecting → `curl` the health endpoint from that machine;
  check beacon UDP 5353 is not filtered and `KMS_SERVER_HOST` is a LAN IP,
  never `127.0.0.1` or `localhost` for remote machines.
- Login rejected after transfer → old sessions are invalidated on assign;
  retry the login; check audit log for `UNAUTHORIZED_DEVICE_ATTEMPT`.
- `ctest` hangs → run per-suite: `kms_unit_tests --list-suites`, then
  `kms_unit_tests --suite=<name>` (repeatable). Full-suite timeout is 1200s.
