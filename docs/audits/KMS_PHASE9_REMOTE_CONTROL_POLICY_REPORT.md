# KMS Phase 9 — Remote Control & Policy Report

## 1. Scope and method

Audited server, agent, platform, and console code for all remote controls and
examination policy workflows, repaired the defects found, added a regression
suite, and recorded what remains limited by design or platform.

Key files inspected:

- `apps/kms-server/api/ApiController.cpp` — all remote endpoints, heartbeat,
  session start/end, command-result intake.
- `apps/kms-server/services/DeviceRegistryService.hpp/.cpp` — command queues,
  broadcast history, outcome store.
- `apps/kms-server/services/SessionCoordinatorService.cpp` — session/policy lifecycle.
- `apps/kms-agent/services/AgentConnectionManager.cpp/.hpp` — command
  execution, policy merge, lifecycle.
- `apps/kms-agent/services/AgentPolicyWatchdog.cpp` — policy apply/restore,
  fail-secure loop.
- `platform/windows|linux|macos` input, clipboard, session, app-restriction
  implementations and `platform/interface/*`.
- `apps/kms-console/api/KmsApiClient.cpp`,
  `apps/kms-console/gui/NativeDesktopApp.cpp`,
  `NativeDesktopApp_mac.mm`, `LinuxNativeApp.cpp`, `MacKmsApiClient.mm`.
- `core/commands/CommandTypes.hpp`, `core/policies/PolicyModel.hpp`,
  `core/sessions/SessionState.hpp`.
- `tests/unit/test_phase9_remote_commands.cpp` (new), `tests/unit/test_main.cpp`,
  `tests/CMakeLists.txt`.

## 2. Supported controls

| Control | Server endpoint | Authz | Validation | Agent behavior |
|---|---|---|---|---|
| Remote mouse/keyboard/text/scroll | `POST /api/v1/devices/:id/input` | Faculty/Admin + `authorizeStreamAccess` + active-session `remoteControl` policy gate | kind allowlist; x/y 0..10000; button left/right/middle; state down/up; vk 1..255; scroll non-zero ±1200; text 1..256 bytes | Clamps/scales to virtual desktop; strict reject of unknown button/state (never defaults); per-kind outcome report |
| Clipboard set | `POST /api/v1/devices/:id/clipboard` | Faculty/Admin + stream scope + `clipboardAccess` policy gate | text ≤ 65536 bytes | Skips when clipboard locked by policy; reports EXECUTED/REJECTED |
| Lock / unlock (single) | `POST /api/v1/devices/:id/lock`, `/unlock` | Staff + device must exist + faculty stream scope | — | Curtain overlay (Windows), `loginctl` (Linux), curtain + displaysleep (macOS); outcome reported |
| Lock / unlock all | `POST /api/v1/remote/lock-all`, `/unlock-all` | Faculty scoped to owned classes + own active sessions; admin fleet-wide | Empty scope → 404, never silent success | Per-device targeted queue (faculty) or broadcast (admin) |
| Announcements | `POST /api/v1/remote/message`, `/remote/broadcast` | Staff; faculty scoped (single targets validated, fleet narrowed to scope) | message/content 1..2048 chars; title 1..128 | Bounded display; empty payload rejected |
| Open URL | `POST /api/v1/remote/open-url` | Staff; faculty scoped; single targets validated | http(s) only, ≤ 2048 chars, no shell/quote/angle chars (server AND agent) | Fixed-arg launch (`ShellExecute` / `open` / `xdg-open`); rejects + reports |
| Power (reboot/shutdown/logoff) | `POST /api/v1/remote/power` | Staff; faculty scoped; **requires `confirm:true`** | allowlist only; missing confirmation → 400 | Fixed-command shutdown; unknown actions rejected; `logoff` Windows-only (POSIX reports REJECTED) |
| Process restrictions | Policy only (`AgentPolicyWatchdog` + heartbeat policy) | Session owner/admin via `updateSessionPolicy` / `enforce-rules` | Names ≤ 128 chars, ≤ 256 entries | Foreground poll minimize/close, guarded terminate; PID-reuse safe (Windows) |
| Website restrictions | **Not supported** (see §7) | — | — | — |
| Hand-raise | `POST /student/hand-raise`, `GET /hand-raises`, `POST /hand-raises/:userId/lower` | Any authed user raises; faculty lowers for own classes | — | n/a (server in-memory state) |
| Exam start/end/policy | `POST /api/v1/sessions/start`, `/sessions/:id/end`, `updateSessionPolicy`, `/remote/enforce-rules` | Faculty own classes only; admin unrestricted; one active session per class (409 on conflict) | classId required; admin `enforce-rules` requires classId | Policy delivered on heartbeat; **session end queues `unlock` + `restore_normal`** to every participant device |

## 3. Execution semantics

Command lifecycle (new in this phase):

- `QUEUED` — recorded when the server queues the command; the response
  returns the `commandId` (`DeviceRegistryService::queueCommandTracked` /
  `queueBroadcastTracked`, outcome store capped at 2000 entries).
- `DELIVERED` — recorded when the agent picks the command up on heartbeat
  (`popPendingCommands` transitions `QUEUED → DELIVERED`).
- `EXECUTED` / `REJECTED` / `FAILED` — reported by the agent via
  `POST /api/v1/devices/:id/command-results` (device-token auth, detail
  capped at 512 chars).
- `TIMEOUT` — vocabulary reserved in the outcome store and the results
  endpoint; no server-side expiry timer is implemented yet (see §7).
- Console polls `GET /api/v1/remote/commands/:id` (staff only; unknown id → 404).

Idempotency and retries:

- Server `queueCommand` ignores an exact duplicate `commandId` already
  pending; every queued command starts `QUEUED`.
- Agent keeps a bounded seen-set (1000 ids, oldest-half eviction);
  re-delivered ids are acknowledged as `DELIVERED / duplicate suppressed`
  and never re-executed.
- Terminal outcomes (`EXECUTED`, `REJECTED`, `TIMEOUT`, `FAILED`) never
  regress on late/duplicate reports.
- Per-command `try/catch` isolation: one malformed payload reports
  `REJECTED` without dropping the rest of the batch (previously one bad
  payload silently dropped the remainder).
- Broadcasts remain TTL-based (60 s, exactly-once per device while in
  history); targeted queues are at-most-once per pop. Offline > 60 s agents
  can miss broadcasts — unchanged, documented limitation.

Session/policy lifecycle:

- Start: class-owned, single active session per class, provisional
  participants resolved to bound devices.
- Policy delivery on heartbeat (screen monitoring, clipboard, screen lock,
  app switching, blocked/allowed process lists). Lists are now **replaced**,
  not appended, per heartbeat; fps clamped 1..30; dimensions clamped
  160..1920 × 144..1080; list entries ≤ 128 chars, ≤ 256 entries.
- End: server queues `unlock` + `restore_normal` to every participant
  device and resets status to Online (`ApiController.cpp:1734-1757`).
  Agents also self-restore on the next policy-less heartbeat
  (`resetToDefaultState`), which is now unconditional and idempotent.
- Offline-at-end agents restore on next contact; the watchdog fail-secure
  loop (> 15 s no contact) re-affirms exam locks instead of unlocking.

Confirmation:

- Server enforces `confirm:true` for `/remote/power` (400 without it);
  Win/Mac consoles send it only after their modal YES dialogs
  (`KmsApiClient.cpp:1892`, `MacKmsApiClient.mm:758`).
- Lock-all / unlock-all / power keep their Windows `MessageBoxW`
  confirmations; macOS confirms power; Linux has no modal dialogs
  (see §7).

## 4. Security boundaries (validated, not bypassed)

- Every command is authorized for caller role, target device, faculty scope,
  and current session policy before queueing. Previously unscoped
  message/broadcast/URL/power endpoints (faculty fleet-wide, blind targets)
  are now scoped and target-validated (`facultyCommandScope`,
  `checkCommandTarget`).
- The agent validates before execution: scheme/charset allowlists for URLs,
  strict input enums, clipboard bounds, power allowlist. Unknown actions and
  malformed payloads are `REJECTED`, never executed.
- OS controls are not bypassed and no secure-desktop control is claimed:
  Windows input fails closed via `verifyDesktopAccessible`
  (`WindowsRemoteInput.cpp:78-97`) with UIPI errors surfaced; the
  workstation "lock" is a topmost curtain overlay, **not** `LockWorkStation`
  (no credential barrier); Linux remote unlock is `loginctl` and is
  documented as privileged-by-design; macOS lock is curtain + display sleep.
- Audit never logs secrets: message/broadcast audits record sizes and
  truncated titles (≤ 64 chars), URL audits record host only, clipboard
  audits record size only, input audits record kind only, outcome details
  are capped at 512/200 chars. Device tokens are compared in constant time
  and never logged.
- Payload bounds: input text 256 B, clipboard 64 KB (agent) / 4 MB (Windows
  platform), announcements 2048 chars, URL 2048 chars, frames 16 MB,
  per-device queue 200, broadcast history 20–50 with 60 s TTL, outcomes 2000.

## 5. Repairs made (this phase)

Server (`ApiController.cpp`, `DeviceRegistryService.*`):

1. Scoped + bounded `/remote/message`, `/remote/broadcast`, `/remote/open-url`,
   `/remote/power`; server-side URL validation; power `confirm:true` gate and
   allowlist; honest `QUEUED` outcomes with `commandId` in every response;
   truncated audit details.
2. Command outcome store (`QUEUED/ACCEPTED/DELIVERED/EXECUTED/REJECTED/
   TIMEOUT/FAILED`), `queueCommandTracked`/`queueBroadcastTracked`,
   `reportCommandResult` with terminal-state protection, queue dedup,
   `DELIVERED` marking on pop; new routes `POST
   /devices/:id/command-results` (`ApiController.cpp:3094`) and `GET
   /remote/commands/:id` (`:3127`); fixed a double-close-brace defect in
   `queueBroadcastCommand`.
3. Session end queues `unlock` + `restore_normal` and resets device status.

Agent (`AgentConnectionManager.*`, `AgentPolicyWatchdog.cpp`):

4. CommandId dedup set, per-command isolation, strict input validation
   (unknown button/state/kind → `REJECTED`), scroll ±1200 bound, clipboard
   and announcement bounds, URL launch result reporting, power allowlist
   with `logoff` correctly reported unsupported on POSIX, outcome reporting
   for every action (`finish(...)`), unknown-action rejection.
5. Policy merge fixes (replace lists, clamp fps/dimensions, cap entries);
   `resetToDefaultState` unconditional + resets held input state;
   `stop()` releases held keys/buttons first, then stops the watchdog;
   `start()` runs the fail-secure watchdog.

Console:

6. `remotePowerAction` sends `confirm:true` (Win/Linux client and Mac
   client), matching the new server gate. No other console call paths for
   `/remote/power` exist.

Tests:

7. New hermetic suite `testPhase9RemoteCommands`
   (`tests/unit/test_phase9_remote_commands.cpp`, suite `phase9remote`)
   covering: 401/403 authorization rejection, power validation + confirm
   gate, QUEUED→DELIVERED→EXECUTED lifecycle, terminal-state protection,
   duplicate suppression, message/broadcast/URL bounds, unknown-target 404,
   faculty scoping (404 fleet / 403 foreign device), input validation, and
   session-end unlock + `restore_normal` delivery. Registered in
   `tests/CMakeLists.txt` and `tests/unit/test_main.cpp`.

## 6. Test results

- New suite `phase9remote`: written and statically reviewed (request shapes,
  status codes, and service APIs cross-checked against existing suites
  `test_security_negative` / `test_server_api` / `test_class_management`).
  **Not executed here: no C/C++ toolchain is installed in this environment
  (`cmake`, `ninja`, MSVC all absent), so `kms_unit_tests` could not be
  built or run.** Run `kms_unit_tests --suite=phase9remote` on a dev machine
  before merging.
- Static verification performed: brace/paren balance equal-or-better vs HEAD
  for all edited files; endpoint↔client contract check (`confirm:true`,
  `restore_normal`, `command-results` path/status vocabulary match on both
  sides); no new `std::system`/shell paths introduced (power/URL launchers
  unchanged in mechanism, allowlisted in validation).
- Manual acceptance matrix for dedicated test workstations
  (non-destructive first; never reboot/lock production labs without
  authorization):
  1. Rejection: bad/no token, student role, out-of-scope faculty.
  2. Success: announcement + `open-url` to a test workstation, outcome
     reaches `EXECUTED` via `GET /remote/commands/:id`.
  3. Disconnect: stop agent mid-exam, confirm fail-secure re-lock and
     restore on reconnect.
  4. Timeout: queue while agent offline > 60 s, confirm broadcast expiry
     behavior is understood before relying on targeted commands.
  5. Duplicate: replay a heartbeat response, confirm single execution.
  6. Policy change mid-session + session end, confirm restore.
  7. Partial input failure (invalid kind/button), confirm `REJECTED` and no
     stuck keys; shutdown mid-takeover, confirm clean release.

## 7. Remaining limitations

1. **Website/application restrictions**: no URL allow/block model exists
   (`PolicyModel` has only process lists + `appSwitching`); `enforce-rules`
   and `start-session` never populate blocked/allowed lists from the
   console, so process restrictions are policy-plumbed but console-unreachable.
   `TerminateProcess`-as-remote-command does not exist (only policy-driven).
2. **No server-side command timeout sweeper**: `TIMEOUT` is accepted
   vocabulary but nothing transitions stale `QUEUED`/`DELIVERED` commands
   automatically; broadcast TTL (60 s) can lose offline agents.
3. **Linux console has no confirmation dialogs** (X11 has no modals; noted
   in code). It sends `confirm:true` mechanically — human confirmation for
   Linux power actions is procedural only.
4. **Platform gaps**: Linux clipboard/input lack the Windows size/encoding/
   coordinate checks (agent-level clamps partially cover input);
   Linux `setText`/`getText` unbounded; macOS `injectText` truncates to
   `char→UniChar` (non-Latin/emoji); Wayland input unsupported (fails closed).
5. **Lock semantics**: Windows lock is a curtain overlay with a local
   `Ctrl+Shift+F12` bypass — a classroom deterrent, not a security boundary.
   Do not represent it as OS-level workstation lock.
6. **Hand-raise** state is in-memory, unexpiring, and not bound to sessions.
7. `PolicyLifecycleState` (`NormalMode…RestoredNormalMode`) remains
   unreferenced; lifecycle is expressed through `SessionStatus` + policy
   presence instead.
8. Outcome reports add one synchronous HTTP POST per executed command on the
   agent heartbeat path (best-effort, failure-safe); at lab scale this is
   negligible but unmeasured.
