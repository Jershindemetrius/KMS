# KMS Phase 0 — Platform Status Matrix

## 1. Executive Summary
The platform layer of KMS isolates operating system specifics behind abstract interfaces declared in `platform/interface/`. `PlatformFactory` constructs concrete instances based on compile-time platform detection flags (`_WIN32`, `__APPLE__`, `__linux__`).

## 2. Abstraction Capability Matrix

| Platform Interface | Windows (`platform/windows/`) | macOS (`platform/macos/`) | Linux (`platform/linux/`) | Phase 0 Classification |
| :--- | :--- | :--- | :--- | :--- |
| `IScreenCapture` | **PARTIAL** (GDI BitBlt capture, missing ScreenCaptureKit) | **STUB** (Returns `nullptr` from `MacOSPlatformFactory`) | **STUB** (Returns `nullptr` from `LinuxPlatformFactory`) | Windows GDI implemented; macOS/Linux stubs. |
| `IRemoteInput` | **PARTIAL** (Win32 `SendInput` keyboard/mouse injection) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Win32 API implemented; macOS/Linux stubs. |
| `IClipboardControl` | **PARTIAL** (Win32 `OpenClipboard`/`EmptyClipboard`) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Win32 API implemented; macOS/Linux stubs. |
| `IAppRestriction` | **PARTIAL** (Win32 process enum & `TerminateProcess` by image name) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Win32 process kill loop; macOS/Linux stubs. |
| `ISystemInfo` | **PARTIAL / NOT VERIFIED** (Win32 IP, MAC, Hostname info; fallback on non-Windows) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Windows sysinfo; macOS/Linux default fallback. |
| `IProcessManager` | **PARTIAL / NOT VERIFIED** (Win32 Toolhelp32 process enum) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Win32 Toolhelp32 implemented. |
| `IPermissions` | **STUB** (Hardcoded `return true` in `WindowsPermissions`) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Hardcoded true permissions on Windows. |
| `ISessionManager` | **STUB** (Internal `m_isLocked` boolean without OS desktop lock API) | **STUB** (Returns `nullptr`) | **STUB** (Returns `nullptr`) | Win32 lock screen is boolean state. |

## 3. Platform Factory Audits

### Windows (`platform/windows/`)
- Complete factory mapping in `WindowsPlatformFactory.cpp`.
- `WindowsPermissions` hardcodes `hasScreenRecordingPermission()`, `hasAccessibilityPermission()`, `isRunningAsAdministrator()` to `true` unconditionally.
- `WindowsSessionManager` toggles an internal `m_isLocked` boolean but does not invoke `LockWorkStation()` or create a secure desktop curtain.
- Win32 binaries are **NOT INDEPENDENTLY VERIFIED** in current Linux/macOS build environment.

### macOS (`platform/macos/`)
- `MacOSPlatformFactory.cpp` returns `nullptr` for all 8 interfaces.
- Packaging script (`installer/macos/KMS-Setup-1.0.0-macOS.command`) exists for installation bundling, but underlying PAL implementation is stubbed.
- ScreenCaptureKit, CGWindow, Accessibility TCC, and System Extensions belong to Phase 4.

### Linux (`platform/linux/`)
- `LinuxPlatformFactory.cpp` returns `nullptr` for all 8 interfaces.
- X11/Wayland display capture and procfs process management belong to Phase 4.
