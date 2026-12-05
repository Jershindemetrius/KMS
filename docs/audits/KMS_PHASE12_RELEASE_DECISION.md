# KMS Phase 12 — Release Decision: CONDITIONAL PASS

**Decision: CONDITIONAL PASS for controlled lab pilot only. Not production
ready.** No critical security or data-integrity failure was found (no stop
condition triggered), but hard gates remain open — see blockers. Nothing in
the Wi-Fi acceptance plan has been executed.

## Evidence for

- Clean configure + full clean build from `build_phase11`: `CONFIG_EXIT:0`
  (OpenSSL 3.6.5 via in-repo vcpkg, PostgreSQL 16), `BUILD_EXIT:0` (108/108
  Ninja steps; warnings only: C4996 `getenv`/`fopen`, C4505 unused fn).
- Dependency analysis: static CRT, system DLLs + documented sidecars; setup
  wizard itself dependency-free; no embedded secrets in the 4.9 MB installer
  (110-hit string scan: config template + env names + messages only).
- Secure provisioning verified in code and live: no default password,
  env-seeded admin forces password change, setup-admin locks, fresh DB
  reports `requiresSetup:true`.
- TLS provisioning verified live after fixing `kms-certgen`
  (`OPENSSL_Applink`, exit 1 → exit 0, real RSA-2048 PEM): pinned-CA HTTPS
  200, strict-client rejection, plaintext rejection (3/3 PASS, loopback).
- Backups precede migrations (timestamped `.bak`, validated JSON `.bak`);
  migrations versioned + idempotent; uninstall never touches PG data and its
  data-wipe is opt-in/unchecked; firewall allow-only, never disabled.
- Baseline regression (prebuilt suite): 177 PASS, 1 failure — the single
  failure is environmental (`generateCertWithCn` needs OpenSSL at build;
  prebuilt binary predates it), not a product defect; dedicated TLS suite
  passed 10/10 in that binary.

## Blockers (must close before production; pilots may proceed only under conditions)

1. **B12-1 — Two-PC Wi-Fi acceptance not performed** (no second machine).
   All 12 acceptance steps PENDING. Real-network behavior (beacon across AP,
   cross-host firewalling, frame delivery, Wi-Fi interruption, recovery) is
   unverified.
2. **B12-2 — Role-bundling violation (installer D12-02).** Console/Agent
   roles ship and autostart `kms-server.exe`. Until fixed, every
   faculty/student install must be manually verified server-free.
3. **B12-3 — Silent missing sidecar DLLs (installer D12-01).** OpenSSL/PG
   DLLs are not embedded and absence is not an error; clean-machine installs
   will fail to launch while reporting success.
4. **B12-4 — Unconditional install success (installer D12-03).** No step
   verification; silent-fleet exit codes meaningless until fixed.
5. **B12-5 — Plaintext-by-default + CN-only certs.** Any pilot must enable
   TLS first (procedure verified this session) and generate the cert with
   `--cn <server-LAN-IP>`; firewall rules should be scoped to the lab subnet,
   not any-source.
6. **B12-6 — `kms-certgen` mock-cert path.** Without OpenSSL it writes fake
   PEM files yet reports SUCCESS. Must fail loudly (minor, dev-only builds).
7. **B12-7 — Shipped installer hash differs from this session’s clean build**
   (F6DE… vs C46F…); rebuild from a clean tree, re-verify, and tag before
   any pilot distribution.
8. **Phase 11 clean-tree suite run still pending** at time of writing
   (build finished; full `kms_unit_tests` with OpenSSL + `phase9remote`
   suite not yet executed here).

## Conditions for a controlled pilot (single lab, designated test workstation)

TLS on with LAN-IP CN; admin/faculty/class/device workflows on the test
workstation first; scoped firewall; nightly PG backup; installer roles
hand-verified per host (no stray servers); no production data; acceptance
steps 1–12 executed and attached. Revisit this decision after B12-1 closes.
