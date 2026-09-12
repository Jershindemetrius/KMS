# KMS — Karunya Monitoring System

**KMS** is a production-quality, cross-platform, offline-first computer laboratory monitoring and management platform built for university environments.

## Features
- **Offline-First**: Operates seamlessly in private, air-gapped university campus networks (Ethernet & Wi-Fi).
- **Cross-Platform C++20 Core**: Clean platform abstraction layer (PAL) supporting Windows, macOS, and Linux.
- **Zero-Conf Discovery**: Automatic local network server discovery via mDNS / DNS-SD.
- **Adaptive Screen Monitoring**: Low-bandwidth thumbnail grid mode for up to 60 concurrent lab PCs + high-FPS focus mode.
- **Fail-Safe Policy Engine**: Non-destructive temporary restrictions (app switching, clipboard, screen lock) with automatic fail-safe restoration.
- **Enterprise Security**: Argon2id password hashing, TLS 1.3/WSS encryption, server-enforced role-based access control (RBAC), and tamper-evident audit logging.

## Build Instructions (Windows / MSVC)

```powershell
# 1. Initialize Visual Studio Developer Environment
Import-Module "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath "C:\Program Files\Microsoft Visual Studio\18\Community" -SkipAutomaticLocation -DevCmdArguments "-arch=x64"

# 2. Configure with CMake Presets
cmake --preset x64-debug

# 3. Build All Targets
cmake --build --preset x64-debug

# 4. Run Automated Unit Tests
ctest --preset x64-debug --output-on-failure
```
