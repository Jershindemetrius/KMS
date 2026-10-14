# KMS Phase 12 — Windows Installer Audit

Date: 2026-10-14. Machine: single Windows 11 (10.0.26300) x64 host.
Method: source audit + binary inspection + dependency analysis + live
`kms-certgen` execution + live TLS server smoke test. The installer was
**not executed** on this machine (it writes HKLM Run keys, firewall rules,
and kills processes — unsafe side effects on a dev host), so install/uninstall
*paths* are code-verified, not executed. No second physical machine exists
here; nothing below is a two-PC result.

## 1. Artifacts audited

| Artifact | Size | Built | SHA-256 (short) | Provenance |
|---|---|---|---|---|
| `KMS-Setup-1.0.0-Windows.exe` (repo root) | 4,976,640 | 14:13 today | F6DEE9EE…BC4C3 | byte-identical to `setup.exe` and to `out/build/x64-release/apps/kms-tools/kms-setup.exe` |
| `build_phase11/.../kms-setup.exe` (clean build, OpenSSL 3.6.5) | 4,976,640 | 14:19 today | C46FAE35…1747 | same size, **different hash** (different payload build) |
| `installer/windows/kms_installer.iss` | — | — | — | Inno Setup 6 script; **Inno is not installed here** (`ISCC.exe` absent), so the shipped binary came from the `kms-setup` wizard path, not the `.iss` |

Payload embedding (`apps/kms-tools/src/installer/setup_resources.rc.in`):
server, console, agent, certgen, uninstaller are embedded as RCDATA
101–105 — the wizard is self-contained for EXEs. **OpenSSL DLLs
(`libssl-3-x64.dll`, `libcrypto-3-x64.dll`) and PostgreSQL client DLLs
(`libpq.dll`, `libintl-9.dll`) are NOT embedded**; they are sourced at
install time via `findSourceFile()` fallbacks (installer `main.cpp:450-453,
484-487, 573-584`).

## 2. Runtime dependencies (dumpbin /dependents on clean-build EXEs)

| EXE | Non-system DLLs | Verdict |
|---|---|---|
| `kms-server.exe` | `libssl-3-x64.dll`, `libcrypto-3-x64.dll`, `LIBPQ.dll` | needs 3 sidecars |
| `kms-console.exe` | `libssl-3-x64.dll`, `libcrypto-3-x64.dll` | no PG needed ✓ |
| `kms-agent.exe` | `libssl-3-x64.dll`, `libcrypto-3-x64.dll` | no PG needed ✓ |
| `kms-certgen.exe` | `libcrypto-3-x64.dll` | — |
| `kms-setup.exe` | none (system only) | self-contained ✓ |

All EXEs link the static CRT (`/MT`) — no `VCRUNTIME`/`MSVCP` dependency.
Sidecar sources verified present on a dev machine: vcpkg
`installed/x64-windows/bin` (OpenSSL 3.6.5), `C:\Program Files\PostgreSQL\16\bin`
(`libpq.dll`, `libintl-9.dll`). **Finding D12-01 (blocker): on a clean
faculty/student machine there is no vcpkg tree and no PostgreSQL install, so
`findSourceFile()` returns empty and the DLLs are silently skipped
(`copyFileSafe` swallows all errors) — the install then reports
“successfully completed” while the installed EXEs cannot start
(Windows loader error). Console/Agent roles need the two OpenSSL DLLs;
Server role additionally needs the two PG DLLs.** Fix: embed the DLLs as
RCDATA or ship them next to the wizard and fail the install loudly if a
required sidecar is missing.

## 3. Roles vs required architecture

Required: server machine = Server + PostgreSQL; faculty = Console only;
student = Agent only; no local PostgreSQL on faculty/student.

- Role radio buttons exist: Server / Faculty Console / Student Agent /
  Complete (`main.cpp:1112-1149`); silent `/ROLE=` supports
  console|faculty, agent|student, server, full|complete (`:1050-1061`).
- **Finding D12-02 (blocker): Console and Agent roles also extract
  `kms-server.exe` (“so it runs in background”, `:472-477`, `:512-517`),
  and the (uncommitted) working-tree change makes the server Run-key +
  immediate launch **unconditional on exe presence** (`:706-718`), ignoring
  role. A faculty or student machine therefore gets a server binary that
  autostarts at logon — directly violating the required topology and
  creating rogue-server risk on the LAN (extra UDP beacons, extra API
  endpoints).** Fix: extract and autostart `kms-server.exe` for Server/Full
  roles only.
- Default-selected role is **Full** (`g_installRole` default + `:1147-1149`),
  so an inattentive Next-Next-Next install puts a server everywhere.
- PG DLL copy falls back to `C:\Program Files\PostgreSQL\16\bin`
  (`:577-584`); on non-server machines the copy is skipped — correct
  direction, but see D12-01.
- Server role probes `127.0.0.1:5432` and warns (does not block) when
  PostgreSQL is absent (`:541-550`) — acceptable, message is honest.

## 4. Elevation, services, startup

- `kms-setup` and `kms-uninstall` link
  `/MANIFESTUAC:level='requireAdministrator'` (`apps/kms-tools/CMakeLists.txt`).
  A non-elevated launch raises UAC; declining means the installer never
  runs — **no false “service installed” claim is possible through that
  path.** No runtime `IsUserAnAdmin` check exists; none is needed given the
  manifest, but all subsequent failures are silent (below).
- **No Windows Service (SCM) is created anywhere** — grep for
  `CreateService/OpenSCManager` in `apps/kms-tools/src` returns zero hits.
  “Background services” in UI text and comments are **HKLM/HKCU Run-key
  autostarts** (`KarunyaMonitoringSystemServer`, `KarunyaMonitoringSystemAgent`)
  plus immediate `ShellExecuteW(..., SW_HIDE)` launch. Report accurately:
  nothing will appear in `services.msc`; autostart requires a user logon;
  `SW_HIDE` console processes are visible in Task Manager. Status text
  claiming otherwise should be reworded.
- **Finding D12-03 (major): install success is unconditional.**
  `performInstallationThread` ends with “Installation successfully
  completed!” (`:752-754`) regardless of payload-extraction, copy, registry,
  or firewall failures — every helper swallows errors (`copyFileSafe`,
  `extractResourceToFile` fallbacks, ignored `runNetshHidden` return values
  at `:611-614`, `:685-688`). A partial install is indistinguishable from a
  good one. Fix: accumulate step errors and fail loudly.

## 5. Silent install (verified against the actual parser, `:1035-1069`)

Supported: `/S /SILENT /VERYSILENT /quiet -s /q`, `/DIR=<path>` (`-d=`),
`/ROLE=<console|faculty|agent|student|server|full|complete>`.
Verified in source, not executed. Gaps:

- Prefix match for the role flag is case-sensitive (`/ROLE=`, `-role=`);
  `/role=console` is silently ignored (role stays Full). Minor.
- **No firewall opt-out flag exists**, and the firewall checkbox is created
  without `WS_VISIBLE` (`:1175-1181`) and hidden on the Welcome page
  (`:775`) — the user cannot decline; silent installs always apply the rules.
  Wishlist: `/NOFIREWALL`.
- Silent mode returns 0 unconditionally (`:1066-1069`) — same D12-03 issue
  for scripted fleet deployment; callers cannot detect failure.

## 6. Firewall

Allow-only inbound rules, firewall never disabled ✓:
`TCP 8080,8443,8444` + `UDP 5353`, deleted-then-recreated on install,
removed on uninstall (uninstaller also removes two legacy rule names,
`:145-151`). Ports match server defaults (8080/8443/8444, beacon 5353,
`core/common/Constants.hpp:13-17`). Gaps: rules apply to **all profiles**
(domain/private/public) with no remote-IP scope — on Wi-Fi this exposes the
API to the whole broadcast domain. Recommend profile=private,domain and, for
pilots, a remote-IP scope covering only the lab subnet. The ISS script
(`installer/windows/kms_installer.iss:89-95,100-104`) mirrors the same rules
as an opt-in task.

## 7. Secrets, provisioning, TLS

- Binary string scan of the shipped 4.9 MB installer (110 keyword hits):
  **no embedded passwords, connection strings, private keys, or
  certificates.** Only the config template (`"password": ""`), env-var names
  (`KMS_DB_PASSWORD/HOST/PORT/NAME/USER/SSLMode`, `KMS_ADMIN_INITIAL_PASSWORD`),
  and validation messages.
- `writeDefaultServerConfigIfMissing` (`:348-388`): `bindAddress 0.0.0.0`,
  ports 8080/8443/8444, `enableTls:false`, `storageBackend:postgres`,
  `password:""` — secure default (empty, must come from `KMS_DB_PASSWORD` env
  or DPAPI vault). Only written when missing — never overwrites.
- First-run admin: no default password; env-seeded admin forces
  `mustChangePassword` (`AuthService.cpp:147-189`); `/setup-admin` locks after
  the first admin. Live smoke test confirms fresh DB reports
  `requiresSetup:true`.
- **Finding D12-04 (was blocker, FIXED + verified this session):**
  `kms-certgen` aborted on Windows with `OPENSSL_Uplink: no OPENSSL_Applink`
  (exit 1, 0-byte key file) because `PEM_write_*` received `fopen()` FILE*
  across the OpenSSL DLL boundary. Fixed by linking `openssl/applink.c`
  (same pattern as `tests/unit/test_main.cpp`), rebuilt (`BUILD_EXIT:0`),
  re-ran: exit 0, real RSA-2048 PEM outputs (crt 1062 B, key 1704 B, valid
  headers/footers). Note: without `OPENSSL_FOUND` the tool still writes
  files literally containing `MockDevelopmentKeyOnly` and reports SUCCESS —
  misleading; it must fail loudly instead (left as defect D12-06).
- Cert properties: RSA-2048, SHA-256, fixed serial 1, `C=IN/O=Karunya`,
  CN-only (no SAN). On a LAN pilot the CN must equal the name clients use,
  or clients must pin the cert (`setTlsCaPath`, tested 10/10 in-suite).
  IP-literal CNs work if generated with `--cn <server-LAN-IP>`.

## 8. Uninstall

`kms-uninstall` (also requireAdministrator): confirmation dialog, kills all
four processes, removes both Run values from HKLM+HKCU, removes firewall
rules, removes Add/Remove Programs key, removes shortcuts + install
binaries/data/share dirs, self-deletes via delayed `cmd`. User-data deletion
(`%LOCALAPPDATA%/Karunya/KMS`, roaming twin) is **opt-in, unchecked by
default** (`main.cpp:63`, `:445-450`) ✓. PostgreSQL data is never touched ✓
(rollback-safe). **Finding D12-05 (minor):** shortcut-removal lists use stale
names (`KMS ... Console/Agent/Server.lnk`) while the installer now creates
`(Faculty Console) / (Student Agent) / (Admin Console)` variants — orphans
remain. Sync the lists.

## 9. Live verifications performed (this machine, loopback only)

| Check | Command | Result |
|---|---|---|
| Clean configure (Ninja/Release, `OPENSSL_ROOT_DIR`=vcpkg) | `phase11_config.bat` | `CONFIG_EXIT:0`, OpenSSL 3.6.5, PG found |
| Full clean build (108 steps) | `phase11_build.bat` | `BUILD_EXIT:0`, warnings only (C4996 `getenv`/`fopen`, C4505 unused fn) |
| certgen after applink fix | `kms-certgen.exe --out-cert … --cn 10.25.188.130 --days 30` | exit 0, valid PEM pair |
| TLS smoke vs real server (127.0.0.1:8443, fresh JSON DB) | `tls_smoke.py` | PASS 3/3: pinned-CA → HTTP 200 `healthy`; strict client → `SSLCertVerificationError`; plaintext → 0 bytes |
| Installer execution / two-PC network | — | **NOT performed** (side effects; single machine) |

## 10. Audit verdict

Installer architecture is sound (self-contained EXE payloads, static CRT, no
embedded secrets, opt-in data wipe, firewall allow-only, secure defaults)
but **D12-01 (missing sidecar DLLs fail silently), D12-02 (server bundled +
autostarted on faculty/student roles), and D12-03 (unconditional success)**
block unattended/clean-machine deployment. D12-04 fixed and verified.
Details and deferred items feed `KMS_PHASE12_RELEASE_DECISION.md`.
