# KMS Phase 12 — Two-PC Wi-Fi Acceptance Report

**Status: PENDING — no physical acceptance performed.** This lab has one
Windows host (Wi-Fi `10.25.188.130`, VirtualBox host-only `192.168.56.1`).
No second physical Windows computer was available, so the 12-step acceptance
below is **not executed and not claimed**. Simulated or loopback results must
never be presented as physical acceptance.

## Evidence that DOES exist (loopback only — explicitly not LAN acceptance)

- Live TLS smoke test against the freshly built `kms-server.exe` on
  `127.0.0.1:8443` with a freshly generated cert: pinned-CA client → HTTP
  200 `healthy`; strict client → `SSLCertVerificationError`; plaintext to
  TLS port → 0 bytes. `SMOKE: PASS (3/3)`.
- Fresh-DB first-run signal observed live: `requiresSetup:true`.
- In-suite real-TLS integration (10/10, prebuilt binary with OpenSSL) and
  loopback device/heartbeat/frame paths are covered by the automated suite.

None of this exercises Wi-Fi association, DHCP, cross-host firewalling,
beacon discovery across machines, or real screen-frame delivery — all remain
open gates.

## Acceptance plan (execute when two physical Windows PCs are available)

Preconditions: installer defects D12-01 (sidecar DLLs) and D12-02 (role
bundling) fixed and re-verified; TLS enabled with a cert whose CN matches
the server’s LAN identity; firewall rules scoped to the lab subnet.

| # | Step | Pass criterion | Status |
|---|---|---|---|
| 1 | Install server + PostgreSQL 16 on designated server PC | Migrations v1–v3 apply; health `healthy` | PENDING |
| 2 | Install console-only on faculty PC | No `kms-server.exe`, no PG, no server Run key on host | PENDING |
| 3 | Install agent-only on student PC | No `kms-server.exe`, no PG on host | PENDING |
| 4 | Both clients connect via server’s real LAN/Wi-Fi address | Console session + agent heartbeat over LAN IP (not localhost) | PENDING |
| 5 | Admin, faculty, class, roster, device enrollment | All workflows complete from the faculty PC | PENDING |
| 6 | Screen frame delivery + status updates | Live grid frames + Online/InSession transitions | PENDING |
| 7 | Authorized test controls on designated test workstation | Lock/unlock, message, URL; outcomes reach `EXECUTED` | PENDING |
| 8 | Interrupt and restore Wi-Fi | Agent fail-secure → reconnect → `DELIVERED` backlog, no duplicates | PENDING |
| 9 | Restart server; verify recovery | Console re-login, agent re-heartbeat, no ghost state | PENDING |
| 10 | Unauthorized + revoked devices rejected | 401/403 on API; revoked agent cannot heartbeat | PENDING |
| 11 | Persistence after restart | Roster, sessions, audit intact (PG authoritative) | PENDING |
| 12 | Logs, timestamps, failures, configuration | Bundle captured and attached | PENDING |

## Risks specific to this step

- Cert CN vs LAN identity: certgen emits CN-only certs (no SAN). Generate
  with `--cn <server-LAN-IP>` or clients will fail strict verification.
- Beacon UDP 5353 must traverse the AP; several enterprise APs isolate
  clients — fall back to explicit `KMS_SERVER_HOST` if discovery fails, and
  record which path was used.
- Plaintext default: any step run before TLS provisioning exposes
  credentials on Wi-Fi. Provision TLS before creating any account.

Record here: dates, hostnames, IPs, installer hashes, ports, firewall rules,
TLS fingerprints, per-step transcripts, and any deviation. Until then, the
release decision stays conditional.
