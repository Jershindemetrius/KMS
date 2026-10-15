# KMS Phase 5 — Administrator Workflow Repair Report

Date: 2026-10-14. Scope: the ten administrator workflows (§1) plus the
mandated behaviors (§2). Built on the Phase 4 tree (async auth, cached
snapshots, `SingleFlightGuard`). Server APIs repaired in place; Win32
console repaired in place; Linux/macOS consoles given targeted parity
fixes. No working feature removed.

## 1. Original state → repairs by workflow

### W1/W2. Faculty & student CRUD

- **Was:** add modals checked only non-emptiness; edit modals wrote
  **free-text class names into `assignedClassId`**, diverging the user
  record from every roster; `getUserById`/`getUserByEmail` **dropped
  `isActive`**, so deactivation was invisible and every status pill
  hard-coded Active/Enrolled; Linux deletes were immediate, unconfirmed,
  and hit-tested a **fresh fetch** (TOCTOU vs. the painted rows).
- **Repaired:**
  - `validateUserForm` (email shape, ≥8 chars + letter + digit/special,
    reg-no length) enforced in Win32 add/student-add; optional-password
    validation in both edit modals; `isValidMacAddress` in student-add,
    student-edit, device-register.
  - Both edit modals now choose the class from a **dropdown of real
    classes (stable `classId`)** with pre-selection and an explicit
    Unassigned entry; `assignedClassName` is left for the server to fill
    from the roster write.
  - `KmsApiClient::getUserById/getUserByEmail` now parse `isActive`;
    Win32 + Linux row pills show real Active/Inactive/Enrolled states.
  - Linux deletes use the cached snapshot + **two-step arm/confirm**
    (same target twice within 15 s, notice in the status bar, expiry +
    logout clearing).
  - Server: duplicates → **409** (was 400); `PUT` path/body `userId`
    mismatch → 400; side-effect-gated writes (class/device IDs recorded
    only when the roster/registry write succeeds, conflicts → 409);
    delete releases device binding + class roster first, 404 for unknown,
    and audits `USER_UPDATED`/`USER_DELETED` (previously only
    `USER_CREATED` existed).

### W3. Search, filter, sort, paginate

- **Was:** pager only; no search/filter/sort on any admin list.
- **Repaired (Win32):** per-tab `AdminListView` state + `filteredUsers /
  filteredClasses / filteredStations / filteredAudits` helpers; a
  **🔍 Search & Sort** button + modal (text, sort column, direction,
  Active/Online status filter) on all five admin tabs; pager resets on
  filter change; stat pills show `(filtered)`; empty states distinguish
  *no records* from *no matches*; click hit-testing uses the **same
  filtered vector** as paint, so actions target the stable IDs the
  operator sees. Audit search is additionally pushed server-side
  (`fetchAuditLogsFiltered` → `GET /audit?limit&search`) so paging covers
  matches beyond the cached window.

### W4/W5/W6. Classes, faculty assignment, rosters

- **Was:** class create/edit validated presence only; Mac assigned
  students by editing `assignedClassName` (bypassing the roster API, no
  unassign path); `PUT /classes` reported authorization failures as 400
  and silently accepted path/body `classId` mismatches.
- **Repaired:** `validateClassForm` (trimmed, length-checked) in both
  class modals; `PUT /classes` path/body mismatch → 400,
  Forbidden → **403**; transfer/remove/duplicate flows unchanged in
  contract but now covered by tests (409 carries `currentClassId/Name`);
  every mutation error mentioning conflict triggers
  `refreshAfterConflict()` so retries run against fresh data.

### W7. Bulk imports (preview + row-level errors)

- **Was:** `/import/faculty-csv` and `/import/students-csv` both called
  the **generic** `importUsersFromCsv` (wrong spec for both); roster
  commit reported only a flat success dialog; faculty/student CSV modals
  discarded the server's imported/failed counts.
- **Repaired:** routes call `importFacultyCsv` / `importStudentCsv`;
  new `CsvImportSummaryModel` + `importUsersCsvSummary /
  importFacultyCsvSummary / importStudentsCsvSummary` client methods;
  faculty/student modals and the roster-commit dialog now distinguish
  **success / partial success (counts + warning icon) / failure**, and
  state explicitly that only valid rows were committed. Failed commits
  are proven roster-neutral by test (§3).

### W8. Workstation lifecycle

- **Was:** approve/reject/enable had no state guards (revoked devices
  revivable, disabled approvable); revoked devices assignable; faculty
  could set `Disabled` through generic update paths, bypassing
  admin-only `/disable`.
- **Repaired:** approve refuses Revoked/Disabled (409; idempotent 200
  when already Approved); reject/enable refuse Revoked (409); assign
  refuses Revoked (409); both generic update paths return **403** when a
  non-admin requests `Disabled`; deleting a bound device clears the
  user's `assignedDeviceId`.

### W9. Examination sessions

- **Was:** unlimited concurrent sessions per class; every end-session
  error reported as 404 (ownership failures misreported); repeat ends
  succeeded silently.
- **Repaired:** empty `classId` → 400; second active session for a class
  → **409 `SESSION_ALREADY_ACTIVE`** (+ sessionId); end → 404 unknown /
  **409 already-ended** / **403** non-owner. Faculty console flows
  (`promptStartSession`, timing configure, enforce-rules, broadcast)
  unchanged apart from async refresh.

### W10. Audit + system/device status

- **Was:** the console audit tab was **permanently empty** — the client
  parsed `logs`/`userId`/`role`/`status` while the server sends
  `auditLogs`/`actorId`/`actorRole`/`outcome`. `GET /audit` ignored
  `limit` and had no search despite `AuditService::searchEvents`.
- **Repaired:** client parses both schemas; `GET /audit` honors
  `?limit=` (cap 500) and `?search=`/`?q=`; audit tab has search/order UI
  with filtered-empty states; status bar carries a **Data: fresh/STALE**
  label (§2).

## 2. Cross-cutting behaviors

| Requirement | Implementation |
|---|---|
| Validate before submit, enforce again on server | §W1/W2/W4 + server keeps authoritative checks (strength, email, role, 400/409/403 above) |
| Loading / empty / success / partial / failure | Modal OK-button disable during save (new `KmsModalWndProc` guard fixes double-click/Enter resubmits); roster + CSV imports show all five states; lists show empty vs. filtered-empty |
| Stale-not-wiped refresh | `KmsRefreshDone` per-source failure flags → `markDataStale(reason)`; caches swap only on success; status bar + pills show `[STALE]` (Win32 + Linux) |
| Refresh after mutation | All 20 post-modal/confirm refreshes converted `refreshDataFromServices()` → `refreshDataAsync()` (UI thread never blocks on slow/offline servers) |
| No duplicate submissions | Modal OK guard (Win32); `SingleFlightGuard` retained for login/setup/refresh; Mac `runModal` + async completions unchanged |
| Confirm destructive actions | Win32/Mac confirms kept; Linux two-step arm/confirm added for user/class/device deletes |
| Stable identifiers | Click paths use `userId`/`classId`/`deviceId` from the filtered snapshot everywhere (Linux TOCTOU fixed; device pager already ID-based) |
| Conflicts → refresh | `refreshAfterConflict()` on 409/already-exists/already-assigned/ALREADY in all mutation dialogs (9 Win32 sites, 2 Mac sites) |
| Audit of sensitive actions | Added `USER_UPDATED`, `USER_DELETED`; verified `USER_CREATED`, device, session, import events in tests |

## 3. Tests

New suite `phase5admin`
(`tests/integration/test_phase5_admin_workflow.cpp`, real
`ServerApplication` + real `KmsApiClient`, hermetic DB) — **PASS**
(exit 0), six groups:

1. User CRUD: create faculty/student, read, rename persisted, duplicate
   → **409**, path/body mismatch → 400, deactivate persisted, delete →
   gone from API **and** `DatabaseManager`, re-delete → 404,
   `USER_CREATED/UPDATED/DELETED` in audit.
2. Class assignment: create ×2, assign faculty, enroll, duplicate
   enrollment → **409 `STUDENT_ALREADY_ASSIGNED`**, transfer moves the
   single enrollment, unassign faculty + remove student reflected in
   `getClassStudents`, class path/body mismatch → 400.
3. Roster: preview breakdown (2 valid / 1 duplicate / 1 notFound /
   1 invalidRole / 1 inactive), commit assigns only valid rows, roster
   exactly the valid set, all-invalid commit assigns 0 and **roster
   unchanged**, unknown-class preview → 404.
4. Devices: register → approve → assign → transfer (A unbound, B bound)
   → disable/enable → revoke; enable/approve/assign of revoked → 409;
   faculty generic-disable → **403** on both update paths; device delete
   clears the user's binding.
5. Sessions: start, duplicate start → 409, end, double end → 409,
   non-owner end → 403, missing end → 404.
6. Audit: `?limit=5`, `?limit=500`, `?search=USER_CREATED` all 200 with
   expected content.

GUI-state verification: headless here — verified through the same
client calls and caches the GUI renders (`fetchUsers`, `getClassStudents`,
`getDevice`, audit reads); interactive rendering verified by build +
inspection only. Regressions: `apicontract`, `phase4auth`, `classmgmt`,
`tls` — **all PASS**. `kms-console` + `kms_unit_tests` build with
**0 errors** (pre-existing `getenv` C4996 warnings only).

## 4. Outstanding defects (deferred, not regressions)

1. Faculty silent-replace: assigning a faculty to a class that already
   has one still overwrites without 409; incoming faculty's previous
   class keeps a dangling `assignedFacultyId`. Needs a product decision
   (replace-with-warning vs. conflict).
2. `DELETE class` user-unassign saves are best-effort (`(void)`) —
   partial failure is silent; needs a warnings array like user-create.
3. `BulkImportService` still skips `validatePasswordStrength` on CSV
   paths, sets faculty `employeeId = email`, never rolls back
   already-mutated existing users on later-row failure, and provisions
   unbound `PendingApproval` devices (no `assignDeviceToUser`).
4. `GET /devices/available` includes Revoked/PendingApproval; device
   lookup by hostname/IP can collide; stale `m_macIndex` entries linger
   after MAC edits; `transferDevice` has a race window + triple audit.
5. `PUT /users` auto-provisioning on MAC/IP typos creates real registry
   entries with no format validation (client now pre-validates; server
   still trusts the strings).
6. Linux has no Add/Edit/assign modals (render + confirmed-delete only);
   Mac has no roster manager, device register, or pagers, and its
   faculty-student view still writes `assignedClassName` directly.
7. Session start persists best-effort (`WARN`-only DB failure) and audit
   logs the full request body; `transferStudentClass` errors all map to
   400 (not-found should be 404).
8. Audit `outcome`/`details` are free text (no enum); device-service
   fallbacks record actor `admin`/`system` without `clientIp`;
   `DEVICE_LOCKED` vs `DEVICE_DISABLED` double-recording remains.
9. Modal `onSave` network calls still run synchronously inside the modal
   loop (OK-button now disables, but no cancel); logout's server call is
   best-effort synchronous.
