# KMS Administrator Override (Offline) — Local Release Tool

## Purpose
When the KMS server is unreachable and the agent has auto-released restrictions (after the configurable timeout `KMS_RESTRICTION_RELEASE_TIMEOUT_SEC`, default 60s), an administrator with local console access can manually re-apply restrictions using a local tool. This tool runs entirely offline — it does not contact the KMS server.

## Tool: `kms-admin-override`

### Location
Installed to `{app}\bin\kms-admin-override.exe` (Windows) or `/opt/kms/bin/kms-admin-override` (Linux/macOS).

### Usage
```cmd
# Re-apply all active session restrictions (process blocking, keyboard hooks, key grabs)
kms-admin-override --reapply

# Release all restrictions immediately (admin override)
kms-admin-override --release

# Show current restriction status
kms-admin-override --status

# Show help
kms-admin-override --help
```

### Requirements
- **Must run as Administrator / root**. The tool checks for elevated privileges and exits with an error if not elevated.
- **Local confirmation required**. On Windows, a UAC prompt appears. On Linux/macOS, the tool must be run with `sudo`.
- **No network access required**. The tool reads the local agent state directly.

### How It Works
The tool connects to the running `kms-agent` process via a local IPC mechanism (named pipe on Windows, Unix domain socket on Linux/macOS) and invokes the `IAppRestriction::administratorOverrideRelease()` or `IAppRestriction::applyRestrictions()` methods.

### Windows Implementation Details
- The agent must be running in a **user session** (not Session 0) for the keyboard hook (`WH_KEYBOARD_LL`) to function.
- If the agent is running as a service in Session 0, the keyboard hook is **disabled** and a warning is logged. The process-blocking restriction still works.
- The override tool communicates with the agent via a named pipe: `\\.\pipe\kms_agent_admin_<session_id>`

### Linux Implementation Details
- The agent runs as root (systemd service, `User=root`).
- X11 key grabs (`XGrabKey`) only work on X11, not Wayland.
- The override tool communicates via Unix domain socket: `/run/kms/agent_admin.sock`

### macOS Implementation Details
- The agent runs as a LaunchAgent in the user session (not as root daemon) to enable `NSApplicationPresentationOptions`.
- Process monitoring works from root daemon, but app-switching restriction requires GUI agent.
- The override tool communicates via Unix domain socket: `/var/run/kms/agent_admin.sock`

## When to Use
1. Server is down, but you need to re-enable restrictions for an ongoing exam.
2. Agent auto-released restrictions after `KMS_RESTRICTION_RELEASE_TIMEOUT_SEC` (default 60s) of server downtime.
3. You have physical/local admin access to the student workstation.

## Configuration
- Timeout: `KMS_RESTRICTION_RELEASE_TIMEOUT_SEC` (default 60 seconds)
- Environment variable can be set in:
  - Windows: System environment variables or agent config
  - Linux: `/etc/kms/agent.env` or systemd `Environment=` directive
  - macOS: `launchd.plist` `EnvironmentVariables` or `~/.config/kms/agent.env`

## Log Events
When restrictions are auto-released:
```
[WARN] Server unreachable for 60s (65s elapsed) - releasing ALL restrictions (process blocking, keyboard hooks, key grabs). Restrictions will be re-applied automatically when server returns.
```

When server returns and restrictions are re-applied:
```
[INFO] Server connection restored - re-applying active session restrictions.
```

When admin override is used:
```
[WARN] Administrator override: all application restrictions forcefully released.
```
or
```
[INFO] Administrator override: re-applying active session restrictions.
```