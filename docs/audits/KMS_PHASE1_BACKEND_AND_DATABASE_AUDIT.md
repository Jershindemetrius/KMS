# KMS Phase 1 — Backend and Database Audit

## 1. Route inventory (condensed)

~108 registrations in `apps/kms-server/api/ApiController.cpp` (all via `HttpRouter::{get,post,put,del}`).
Full method+path+line+auth table is in the audit working notes; key properties:

- Open (no auth): `GET|POST /health`, `POST /auth/setup-admin` (first-only, else 403), `POST /auth/login` (rate-limited, device-bound), `POST /devices/register` (120/min per IP, loopback-exempt), `POST /devices/heartbeat` + alias (device-token), `POST /devices/:id/screen` + alias (device-token, 16MB cap, QOI/BMP/raw).
- Bearer-required with role checks: devices, users, classes, roster, sessions, audit, remote/*, input/clipboard (triple check: role + `authorizeStreamAccess` + active-session `remoteControl==Allow`), streams signaling, `sync/snapshot` (Admin), `system/integrity` (Admin).
- **No auth:** `GET /api/v1/ws` (Defect D-002).
- Forwarders rewriting `r.path` then `router.route(r)`: `POST /sessions/timing→configure-timing`, `POST /commands/{lock-all,unlock-all,send-message,open-url,power,enforce-rules}→remote/*` (inherit target auth — acceptable but must be covered by auth-matrix tests).
- Aliases doubling surface: disable/block ×4 paths, `available|unassigned`, heartbeat ×2, screen ingest ×2, screen GET ×4 (id + by-mac), grid ×2, sync ×4 (Defect D-015). Shadow: `roster/import` registered twice, latter wins (Defect D-001).

## 2. AuthN/Z enforcement (verified in source + passing service tests)

- Login: IP rate-limit (429), device pre-checks (`x-device-id/deviceToken` vs `assignedDeviceId`; Disabled/Revoked/Pending→403; token mismatch→401 fail-closed constant-time); `ACTIVE_SESSION_EXISTS→409`, `DEVICE_NOT_ASSIGNED→403`, `ACCOUNT_DISABLED→403`, locked→429, else 401. Faculty vs student mismatch codes differ (Defect D-019).
- Passwords: PBKDF2 `$pbkdf2-sha256$i=10000$` + legacy/argon2id-compat verify; strength validation; auto `Kms@<uuid>1!` on admin create.
- Tokens: `hmacSha256(ephemeral-secret, userId|role|now|salt)`; device `authToken=generateSalt(32)`; rotation/invalidation on assign/transfer/revoke/delete; 60-min expiry (secbound Test 6 PASS).
- Stream/screen: `authorizeStreamAccess` (Admin bypass; Student own-bound device; Faculty class-bound or active-session participant) applied to screen GET, grid, metrics, input, clipboard, stream GETs.
- Secrets at rest: never serialized; `config file → KMS_DB_PASSWORD → DPAPI retrieveSecret("kms_db_password"|"kms_postgres_password")`; agent `agent_auth_token/agent_permanent_device_id` via DPAPI/file-0600.
- Anon handling inconsistent: many routes 401 correctly, but available/assigned/class-create/roster/PUT-device/PUT-status/lock/unlock/remote/sessions collapse to bare 403 (Defect D-006).
- Reason phrases wrong for non-basic codes (Defect D-007). Audit POST trusts caller actor fields (Defect D-018).

## 3. Persistence

`database/src/DatabaseManager.hpp:64-109` — single facade over JSON file or PG.
Services call `get*/save*/delete*` per entity; no UI touches DB directly (verified).
- JSON: whole-DB candidate + `revision/updatedAtMs/dbVersion+1` + tombstone anti-resurrection, single `commitCandidateState_locked` atomic rewrite; audit tail `*.audit.log` replay/cleanup.
- PG: parameterized `PQexecParams` UPSERT/soft-delete (`deleted` flag + partial uniques), `LOWER()=` lookups; per-entity save; `migrateFromJson/exportToJson` for JSON↔PG moves.
- Transactions: PG `BEGIN + pg_advisory_xact_lock + COMMIT/ROLLBACK` in `runMigrations` and `migrateFromJson`; JSON mutations atomic via full-doc rewrite (no per-table PG-style txn in JSON mode — acceptable for single-server dev).
- Consistency: membership mutations centralized (`assignStudentToClass/remove/bulk/transfer`); dual representation verified by tests 12/24.
- Integrity diagnostics: `GET /system/integrity[?autoRepair]` (Admin) → `checkDatabaseIntegrity()`.

## 4. Migrations (drift + broken seed)

- `database/migrations/001_initial_schema.sql` (173 lines) + `002_soft_delete_unique_partial_indexes.sql` (14 lines) vs embedded duplicates in `PostgresClient.cpp:298-459` — file has indexes (`idx_users_reg_no`, device mac/hostname, device_assignments, extra audit) missing in code; they can drift.
- `database/seeds/001_seed_initial_data.sql` inserts into `faculty/students/sections` + `classes(academic_year, semester)` — none exist in schema; will fail (Defect D-004). Also embeds `$argon2id$` test hashes (`admin123/faculty123/student123`) — must rotate for prod.

## 5. Backup / recovery / failure behavior

- JSON: `writeJsonToDiskSafely` (validate primary → rotate `.bak` → `fwrite+fflush+fsync` to `.tmp` → `MoveFileExW WRITE_THROUGH`/rename ×10 retry); load recovery (missing→restore `.bak`; corrupt→quarantine `.corrupt.<ms>`, rewrite from `.bak`); journal replay on load.
- PG migration backup: source JSON copied to `.migration.<ms>.bak`; live recovery via `exportToJson/migrateJsonToPostgres` (never restore stale `.bak` over live PG).
- Heartbeat/offline: 5s interval, 15s timeout sweep (`Online/InSession→Offline`, frame clear), DB persist throttle 15s; agent backoff `1s×2+jitter ≤10s`, 401→immediate reconnect, 3× non-401 streak→reconnect; frame queue 2 drop-oldest; server frame cache 256MB/100-frames/60s; broadcast 50/20/60s; pending 200/dev.
- Restart: JSON reload + agent reconnect verified in-process (`reconnect`, classmgmt Test 14 PASS). Bare-metal `pg_dump/pg_restore` guide exists, untested in Phase 1.

## 6. TLS / credentials

- `HttpServer`: `TLS_server_method`, disable SSLv2/3/TLS1.0/1.1, PEM cert/key + check, optional mTLS (`KMS_TLS_CA`), plaintext otherwise with log NOTICE. `ServerConfig`: default `enableTls=false`, `server.crt/key` paths; env `KMS_SERVER_TLS(1/true/yes)`, `CERT/KEY`, `HOST/PORT`; `validate(production)` requires TLS + cert/key + PG password + `sslMode∈{require,verify-ca,verify-full}` + forbids JSON.
- Gaps: default plaintext (Defect D-020); WSS unauthenticated (D-002); WS never validated.

## 7. Agent/monitoring traced (summary for backend readers)

Enroll (`register` → DPAPI token + canonical ID adopt + `Online` + heartbeat start + default policy) → heartbeat (policy+commands piggyback; 401/3-strikes reconnect) → frame upload (QOI, auth headers, zone-strip) → ingest/cache → faculty fetch. Commands: lock/unlock/input(normalized 0..10000, vk 1..255)/clipboard(≤64KB)/message(5-dialog cap, 45s dismiss)/open_url(http(s) only, metachar reject)/power. Watchdog: screen→clipboard→appRestriction→screenLock ordering; 15s-silence fail-secure re-lock; `resetToDefaultState` zero-residual. Windows specifics (GDI capture ≤7680×4320, `SendInput` UIPI errors, curtain thread + `Ctrl+Shift+F12` escape, clipboard 1s watchdog/4MB cap, app-restriction 100ms poll with critical-process safelist incl. `kms-*`, DPAPI machine→user fallback) all fail-closed with logged `Result::err`.

## 8. Unverified without deployment

TLS handshake E2E, mTLS, DPAPI across service accounts, PG failover/corruption, multi-server split-brain (sync tests are same-process), 60-agent LAN load, 3-hour soak, physical-lab pilot, `by-mac` thumbnails against real agents, class-delete-with-active-session, duplicate-login UX, server-time authority.
