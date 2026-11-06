# KMS Phase 12 — Windows Deployment Guide

Target topology (mandatory):

- **Server machine**: `kms-server.exe` + authoritative PostgreSQL 16
  (local install or managed server reachable from the host). This is the
  ONLY machine that talks to the database.
- **Faculty machine**: `kms-console.exe` (+ OpenSSL DLLs) ONLY.
- **Student machine**: `kms-agent.exe` (+ OpenSSL DLLs) ONLY.

Faculty/student machines must not install PostgreSQL. (Current installer
violates this in the role-bundling sense — see Installer Audit D12-02;
until fixed, choose roles explicitly and verify no `kms-server.exe` remains
on faculty/student hosts.)

## 1. Prerequisites

- Windows 10/11 x64 on all hosts; administrator rights for installation
  (installer manifest requires elevation).
- Server host: PostgreSQL 16 listening (default `127.0.0.1:5432`, db `kms_db`).
  Create the database and a least-privilege login; do NOT use the
  `postgres` superuser for the service in production.
- Lab LAN/Wi-Fi: note the server's real LAN IPv4 (this audit host: Wi-Fi
  `10.25.188.130`). DHCP reservation for the server is strongly advised.
- Build used for this guide: clean `build_phase11` (MSVC 19.51, Release,
  OpenSSL 3.6.5 from `vcpkg/installed/x64-windows`, libpq from PostgreSQL 16).

## 2. Install per role

Interactive: run `KMS-Setup-1.0.0-Windows.exe` elevated, pick the role
(default is Complete — change it on faculty/student machines), set the
directory (default `C:\Program Files\KMS`).

Unattended (flags verified against the parser):

```bat
KMS-Setup-1.0.0-Windows.exe /S /ROLE=server  /DIR="C:\Program Files\KMS"
KMS-Setup-1.0.0-Windows.exe /S /ROLE=console /DIR="C:\Program Files\KMS"
KMS-Setup-1.0.0-Windows.exe /S /ROLE=agent   /DIR="C:\Program Files\KMS"
```

Caveats: exit code is 0 even on partial failure (D12-03) — verify
`bin\` contents afterwards; firewall rules are always applied (no opt-out
flag); `/role=` (lowercase prefix) is ignored, use `/ROLE=`.

Required sidecars (installer does NOT embed these — copy next to `bin\` if
the installer skipped them): `libssl-3-x64.dll`, `libcrypto-3-x64.dll`
(all roles); plus `libpq.dll`, `libintl-9.dll` (server only).

## 3. TLS provisioning (verified end-to-end this session)

1. On the server host, generate a cert whose CN is the name clients will use
   (LAN IP or hostname):
   `kms-certgen.exe --out-cert C:\ProgramData\KMS\certs\server.crt --out-key C:\ProgramData\KMS\certs\server.key --cn <SERVER_LAN_IP> --days 365`
   (Requires an OpenSSL-enabled build; fixed this session — exit 0, real PEM.)
2. Restrict key ACLs to Administrators + the service account.
3. Set on the server host:
   `KMS_SERVER_TLS=1`, `KMS_SERVER_TLS_CERT=<crt>`, `KMS_SERVER_TLS_KEY=<key>`.
4. Distribute the `.crt` to faculty/student hosts as the trust anchor
   (console `setTlsCaPath` / agent CA configuration); OR join all hosts to a
   setup where the server name resolves and clients pin this cert.
5. Restart the server; expect `listening on ... (HTTPS/TLS)` and NO
   plaintext warning. A plaintext startup logs an explicit SECURITY ERROR —
   treat it as a deployment failure for any pilot handling credentials.

## 4. Server configuration

`config\server_config.json` (created with secure defaults only if missing —
never overwritten): bind `0.0.0.0`, HTTP 8080 / HTTPS 8443 / WSS 8444,
`enableTls:false` default, `storageBackend:postgres`, empty DB password
(supply via `KMS_DB_PASSWORD` env or DPAPI vault). Overrides:
`KMS_SERVER_HOST/PORT/TLS/TLS_CERT/TLS_KEY`, `KMS_DB_HOST/PORT/NAME/USER/PASSWORD/SSLMode`,
`KMS_STORAGE_BACKEND`, `KMS_DATABASE_PATH`. Autostart is via Run keys
(`KarunyaMonitoringSystemServer/Agent`), not Windows Services — plan logon
requirements and monitoring accordingly.

## 5. First-run and enrollment

1. Start the server; confirm migrations v1–v3 apply and health reports
   `requiresSetup:true` on a fresh DB.
2. Create the first admin via `POST /api/v1/auth/setup-admin` (locked
   afterwards) or pre-seed with `KMS_ADMIN_INITIAL_PASSWORD` (forces password
   change at first login).
3. Create faculty/student accounts, class + roster, approve/bind/revoke
   devices from the console; enroll one **designated test workstation** first.
4. Faculty console and student agent point at the server via Connection
   Settings or `KMS_SERVER_HOST` (+`KMS_SERVER_PORT`); agents also honor the
   UDP 5353 discovery beacon.

## 6. Firewall

Installer adds allow-only inbound `TCP 8080,8443,8444` + `UDP 5353` (removed
on uninstall). Never disables the firewall. For Wi-Fi pilots, tighten to
`profile=private,domain` and scope remote IPs to the lab subnet instead of
the installer’s any-source default.

## 7. Backup, migration, rollback

- JSON backend keeps a validated `.bak`; PG migration first copies the JSON
  DB to a timestamped `.migration.<ms>.bak` (verified in code + test logs).
- Migrations are versioned (`schema_migrations` v1–v3) and idempotent on
  rerun (covered by `phase3db` suite).
- Rollback = restore the pre-migration `.bak` / PG backup, then restart —
  never a destructive reset. Uninstall never touches PostgreSQL data; user
  data wipe is opt-in and unchecked by default.

## 8. What was NOT validated here

Installer execution, two-PC networking, and physical acceptance are
**pending** — see `KMS_PHASE12_WIFI_ACCEPTANCE_REPORT.md`. Do not treat the
loopback TLS smoke test as LAN acceptance.
