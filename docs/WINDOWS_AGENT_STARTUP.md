# KMS Windows Agent Startup Analysis

## Current Startup Mechanism

The Windows KMS agent (`kms-agent.exe`) is **NOT installed as a Windows service**. It runs as a regular user-session process.

### Installer Evidence (`installer/windows/kms_installer.iss`)

The Inno Setup installer:
- Copies `kms-agent.exe` to `{app}\bin\`
- Creates a Start Menu shortcut: `{autoprograms}\KMS Workstation Agent`
- Creates an optional Desktop shortcut (unchecked by default): `{autodesktop}\KMS Workstation Agent`
- **No `CreateService` or `sc create` calls** — no Windows service is registered
- No `ServiceMain`, `RegisterServiceCtrlHandler`, or `--service` flag handling in code

### Agent Startup Code (`apps/kms-agent/src/AgentApplication.cpp`)

The agent is a standard console application:
- Entry point: `AgentApplication::run(argc, argv)`
- No `--service` flag handling
- No `ServiceMain` or `RegisterServiceCtrlHandlerEx` calls
- Single-instance mutex: `Global\KarunyaMonitoringSystemAgentSingleInstance`
- Runs in the **interactive user session** (the session of the user who launches it)

### Keyboard Hook Limitation

The Windows app restriction uses a **low-level keyboard hook** (`WH_KEYBOARD_LL`) via `SetWindowsHookExW`:

```cpp
m_keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc, GetModuleHandle(nullptr), 0);
```

**Critical limitation**: `WH_KEYBOARD_LL` hooks **only work in the interactive desktop session** (the session with the logged-on user's desktop). They **do not work in Session 0** (the isolated session where Windows services run).

- **If agent runs as user process (current)**: Hook works, Alt+Tab/Win keys blocked
- **If agent runs as service (Session 0)**: Hook fails/does nothing, keys NOT blocked

### Current Agent Behavior in Session 0

The agent is **not currently installed as a service**, so it never runs in Session 0. It runs in the interactive user session where the keyboard hook works.

**If the agent were converted to a service:**
1. The low-level keyboard hook would fail silently (or return error 0)
2. App-switching keys (Alt+Tab, Win, Ctrl+Esc) would NOT be blocked
3. Process-based restrictions (blocked/allowed apps) would still work
4. A warning is logged: "Failed to install low-level keyboard hook (Win32 Error X). App switching keys cannot be blocked."

### Recommendation

For the keyboard hook to work, the agent **must run in an interactive user session**. Options:
1. **Current approach (recommended)**: Run as user-session process via Start Menu shortcut / Run key / Group Policy logon script
2. **Service + user helper**: Service runs in Session 0 for process monitoring; separate user-session helper installs the keyboard hook
3. **RunAsUser service**: Use `CreateProcessAsUser` with the logged-on user's token (complex, requires SeAssignPrimaryTokenPrivilege)

## Current Protected Process List (Windows)

```cpp
static const char* const criticalSystemApps[] = {
    "smss.exe", "csrss.exe", "wininit.exe", "services.exe",
    "lsass.exe", "svchost.exe", "winlogon.exe", "explorer.exe",
    "dwm.exe", "fontdrvhost.exe", "sihost.exe", "taskhostw.exe",
    "shellexperiencehost.exe", "searchhost.exe", "ctfmon.exe",
    "conhost.exe", "kms-agent.exe", "kms-server.exe",
    "kms-console.exe", "kms_unit_tests.exe", "kms-setup.exe",
    "system"
};
```

**All required processes present** per requirements: `csrss.exe`, `winlogon.exe`, `services.exe`, `lsass.exe`, `svchost.exe`, `dwm.exe`, `explorer.exe`, `wininit.exe`, `smss.exe`, plus agent and console.

## Summary

| Aspect | Current State |
|--------|---------------|
| Windows service? | **No** — runs as user-session process |
| Keyboard hook works? | **Yes** (in user session) |
| Session 0 compatible? | **No** — keyboard hook fails in Session 0 |
| Process restrictions work? | **Yes** (any session) |
| Installed as service? | **No** — only Start Menu shortcut created |