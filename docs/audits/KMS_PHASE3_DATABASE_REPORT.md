# KMS Phase 3 — Database Integrity, Persistence, and Recovery Report

All findings below are source-evidenced (`file:line`) and validated by executed tests. No production data was touched: PostgreSQL work used the dev instance `127.0.0.1:5432/kms_db` plus a scratch database `kms_phase3_restore` (created, verified, dropped); JSON work used unique temp files (removed).

## 1. Production storage path (verified)

Every entity flows API → service → `DatabaseManager` → one backend. Consoles/agents never touch PostgreSQL: build-time guards forbid it (`apps/kms-agent/CMakeLists.txt:55-60` fails the build on `kms_database|PostgreSQL|libpq`; `apps/kms-console/CMakeLists.txt:118-122` likewise).

| Entity | Service writes | Manager persistence |
|---|---|---|
| Users | `AuthService::createUser/updateUser/deleteUser` → `DatabaseManager::saveUser/deleteUser` (`database/src/DatabaseManager.cpp:1152,1188`) | PG: parameterized UPSERT `ON CONFLICT (user_id)` / soft-delete `UPDATE ... deleted=TRUE` (`database/src/PostgresClient.cpp:481,543`); JSON: candidate-state rewrite |
| Classes/rosters | `SessionCoordinatorService` assign/remove/transfer → `saveClass` (`DatabaseManager.cpp:1332`), `deleteClass` (`:1370`) | PG UPSERT / soft-delete (`PostgresClient.cpp:641,698`); JSON candidate rewrite |
| Devices/bindings | `DeviceRegistryService` register/assign/transfer/revoke → `saveDevice` (`DatabaseManager.cpp:1454`), `deleteDevice` (`:1473`) | PG UPSERT with `NULLIF($18,'')` / soft-delete + `status='Disabled'` (`PostgresClient.cpp:773,860`); JSON candidate rewrite |
| Sessions | `SessionCoordinatorService::startSession/endSession` → `saveSession` (`DatabaseManager.cpp:1628`) | PG UPSERT (`PostgresClient.cpp:970`); JSON in-file array |
| Audit | `AuditService::recordEvent` → `saveAuditEvent` (`DatabaseManager.cpp:1549`) | PG INSERT..ON CONFLICT (`PostgresClient.cpp:1093`); JSON append journal |

## 2. Backend selection and fail-closed behavior (verified)

- Compiled default is PostgreSQL everywhere it matters: `DatabaseConfig::storageBackend{"postgres"}` (`database/src/DatabaseManager.hpp:23`), `ServerConfig::DatabaseSettings` default `"postgres"` (`apps/kms-server/config/ServerConfig.hpp:14`).
- `ServerApplication::start` aborts (no server) when DB init fails (`apps/kms-server/src/ServerApplication.cpp:390-396`); `DatabaseManager::initialize` returns the PG error with no fallback branch (`database/src/DatabaseManager.cpp:264-281`).
- Production `ServerConfig::validate(true)` rejects: missing TLS, missing cert/key, empty PG password, `sslMode=disable`, opportunistic TLS to remote hosts, and the JSON backend outright (`apps/kms-server/config/ServerConfig.cpp:229-266`).
- JSON is dev/test-only by construction: selected only via explicit `setStorageBackend("json")`, `KMS_STORAGE_BACKEND=json`, or a `.json` file path; the startup log labels it `JSON_FILE (Development Fallback: ...)`.
- The single recognized gap is closed by test: unreachable PG leaves backend `"postgres"` and `isConnected()==false` (no silent JSON fallback).

## 3. Defects found and repaired

| ID | Severity | Finding | Repair |
|---|---|---|---|
| PDB-01 | High | Embedded `runMigrations()` v1 DDL diverged from `001_initial_schema.sql`: missing `device_assignments` table + 11 indexes (`idx_users_reg_no`, classes course/faculty, devices hostname/mac, monitoring status/class, audit actor/action). Live `kms_db` confirmed missing `device_assignments`. | New migration v3, both as `database/migrations/003_repair_missing_schema_objects.sql` and embedded in `runMigrations()` (`PostgresClient.cpp`), idempotent `IF NOT EXISTS`, recorded as version 3. v1/v2 left frozen. |
| PDB-02 | Critical | Multi-statement migration strings were sent through `PQexecParams`, which accepts exactly one command (`cannot insert multiple commands into a prepared statement`). Embedded v1/v2/v3 could never apply on a fresh database; proven by test failure before the fix. | New `PostgresClient::executeScript()` (`PostgresClient.{hpp,cpp}`) splits top-level statements quote-aware; v1/v2/v3 run through it inside the existing transaction + advisory lock. Verified by applying v1+v2+v3 to an empty database. |
| PDB-03 | Medium | `saveAuditEvent`/`setDatabaseVersion` failures swallowed (`void` returns). `commitCandidateState` ignored the version write inside its own transaction. | Both return `Result`; commit rolls back on version-write failure; manager logs `WARN` on audit-write failure (audit stays fire-and-forget by design). Migration counts only persisted audit events and rolls back on version-write failure. |
| PDB-04 | Medium | `deleteDevice` left `User.assignedDeviceId` dangling; `deleteUser` left `Device.currentUserId/assignedUserId` dangling → integrity `ERROR`s after legitimate deletes. | Both `DatabaseManager::deleteDevice/deleteUser` now clear the reciprocal bindings inside the same candidate commit (both backends). |
| PDB-05 | Medium | `checkDatabaseIntegrity` treated a *disabled* user's retained binding as `ERROR` and auto-repair *destroyed* it (unbinding on disable). | Split: missing/deleted user stays `ERROR` (+repair); disabled user is `WARNING DEVICE_USER_INACTIVE` with no destructive repair (re-enable restores access). |
| PDB-06 | Medium | `migrateFromJson` dropped session status/participants/times (parsed `status` as string only; JSON-DB files store int + `participants`/`startTimeMs`/`endTimeMs`). | Session migration now accepts int-or-string status and restores participants and timestamps when present. |
| PDB-07 | Low | Non-JSON audit `detailsJson` (e.g. plain-text messages) was rejected by the `jsonb` cast and the event lost (observed live in `winverify61` rotate test; previously silent). | Payloads are wrapped as `{"message": ...}` instead of dropped. |

## 4. Verified as sound (no change)

- All PG values bound via `$n`/`PQexecParams` (`PostgresClient.cpp:170-195`); no interpolated values (subagent-verified statement by statement).
- Constraints: PKs on all tables; FKs `users.role→roles`, `devices.assigned_user_id→users ON DELETE SET NULL`, `monitoring_sessions.class_id/faculty_id ON DELETE SET NULL`, `device_assignments.* ON DELETE CASCADE`; partial uniques `idx_users_username_active/email_active WHERE deleted=FALSE`; upserts preserve tombstones; resurrection guarded by revision checks (`DatabaseManager.cpp:1173,1354`).
- No hardcoded/default passwords: seeds contain no users; admin only via `KMS_ADMIN_INITIAL_PASSWORD` (env-gated, `mustChangePassword=true`) or locked `setup-admin`; `serialize()` never emits passwords; `buildSanitizedConnInfo` omits passwords; no secret values in any `KMS_LOG_*` (verified by grep).
- Transactions: migrations under `BEGIN` + advisory lock + rollback-on-any-failure; `migrateFromJson` fully transactional with post-migration validation; candidate-state commits atomic on both backends; audit/journal + `.bak` recovery on JSON (covered by existing `winsec` test_11).
- Architecture: viewer mode skips local persistence by design (queries primary via API).

## 5. Test evidence

New suite `phase3db` (`tests/integration/test_phase3_database.cpp`, registered in `tests/CMakeLists.txt` + `test_main.cpp`): 8/8 PASS —
1. backend defaults + production validation rules;
2. JSON CRUD + disconnect/re-init restart persistence + failed-write atomicity;
3. unreachable-PG init fails, backend stays `postgres`, client ops fail closed;
4. PG CRUD, FK rejection, duplicate-active-username rejection, reuse-after-soft-delete, delete-side binding cleanup both directions;
5. disabled binding = WARNING (healthy), auto-repair preserves it; deleted binding = repaired;
6. v3 objects present + v1..v3 idempotent reruns;
7. FK-violating manager save fails with stored row byte-identical (rollback);
8. `exportPostgresToJson` artifact validated → `CREATE DATABASE kms_phase3_restore` → migrations v1+v2+v3 on empty DB → canary restore verified → database dropped (absence asserted).

Regression: full suite `SUCCESS: 100% OF KMS TEST SUITES PASSED CLEANLY!` (all 33 suites incl. `winready`, `winverify61`, `winphase8`, `classmgmt`, `hardening24`, `apicontract`).

Commands executed:
```cmd
cmd.exe /c "build_kms.bat"
out\build\x64-release\tests\kms_unit_tests.exe --suite=phase3db
out\build\x64-release\tests\kms_unit_tests.exe   (full suite)
psql-only reads: \dt-equivalent table/index checks; CREATE/DROP of kms_phase3_restore
```

## 6. Unresolved risks (not claimed as fixed)

1. `device_assignments` history table is schema-complete but nothing writes it — reserved for future assignment auditing; assignment history currently lives only in audit events.
2. Session `policy_json` is not carried by JSON↔PG migration (JSON-DB format has no policy field); migrated sessions keep default policy until reconfigured.
3. PG `saveSession`/`saveAuditEvent` remain single-statement autocommit outside multi-entity service flows; atomicity across roster+session changes relies on service ordering, not one DB transaction.
4. JSON dev files store hashes/tokens in plaintext at rest — acceptable for labeled dev/test mode only; production path is PostgreSQL.
5. No 60-machine PG load profile or multi-server split-brain validation in this phase; long-haul backup retention (pg_dump/pg_basebackup scheduling) is an operator procedure, not code.
