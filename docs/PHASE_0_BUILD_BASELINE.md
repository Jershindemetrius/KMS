# KMS Phase 0 — Build System Baseline

## 1. Overview
This document records the exact verified build environment, compilers, toolchains, build systems, targets, and build status for the Karunya Monitoring System (KMS) repository as audited during Phase 0.

## 2. Verified Environment & Toolchain Details
- **Operating System**: macOS (Darwin 25.3.0) / ARM64 (Apple Silicon)
- **Compiler**: AppleClang 21.0.0 (clang-2100.0.1)
- **C++ Standard**: C++17 (`CMAKE_CXX_STANDARD 17`, strictly enforced across CMake configuration)
- **C Compiler**: `/usr/bin/cc`
- **CXX Compiler**: `/usr/bin/c++`
- **CMake Version**: CMake 3.28+ (Build presets supported via `CMakePresets.json`)
- **Qt Toolkit**: Qt 6.x detected at `/opt/homebrew/lib/cmake/Qt6`

## 3. Build Status by Target

| Target Name | Target Type | Platform | Compilation Status | Notes / Warning Audit |
| :--- | :--- | :--- | :--- | :--- |
| `kms_core` | Static Library (`libkms_core.a`) | Portable (Cross-platform) | **BUILD VERIFIED** | Clean build, 0 warnings. |
| `kms_platform` | Static Library (`libkms_platform.a`) | Platform-specific | **BUILD VERIFIED** | Compiles `MacOSPlatformFactory.cpp` on macOS (`#ifdef __APPLE__`). |
| `kms_database` | Static Library (`libkms_database.a`) | Portable (JSON engine) | **BUILD VERIFIED** | Clean build, 0 warnings. |
| `kms-server` | Executable | macOS / Linux / Windows | **BUILD VERIFIED** | 1 compiler warning (`AuditService.cpp:20` `-Wunused-result`). |
| `kms-agent` | Executable | macOS / Linux / Windows | **BUILD VERIFIED** | 2 compiler warnings (`AgentRegistrationService.cpp:14`, `AgentPolicyWatchdog.cpp:59`). |
| `kms-certgen` | Executable Tool | Portable | **BUILD VERIFIED** | Clean build, 0 warnings. |
| `kms_unit_tests` | Executable (Test Suite) | Portable | **BUILD VERIFIED** | 1 compiler warning (`test_server_api.cpp:76`). Executed cleanly. |
| `NativeDesktopApp` | Win32 GUI (`apps/kms-server/gui`) | Windows Only | **BUILD NOT POSSIBLE IN CURRENT ENVIRONMENT** | Guarded by `#ifdef _WIN32`. Requires MSVC + Windows SDK to compile Win32 GDI/WinHTTP UI. |

## 4. CMake Configuration Summary
- Root `CMakeLists.txt` configures subdirectories: `core`, `platform`, `database`, `apps/kms-server`, `apps/kms-agent`, `apps/kms-tools`, `tests`.
- Portable case-insensitive string comparison `kms::core::iequals` implemented in `core/common/Types.hpp` without non-standard MSVC `#define _stricmp` macro pollution.

## 5. Build Commands
```bash
# Configure
cmake -B build -DCMAKE_BUILD_TYPE=Debug

# Build
cmake --build build

# Execute Unit Tests
./build/tests/kms_unit_tests
```
