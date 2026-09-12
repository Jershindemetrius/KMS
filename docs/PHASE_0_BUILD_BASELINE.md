# KMS Phase 0 — Build System Baseline

## 1. Overview
This document records the exact verified build environment, compilers, toolchains, build systems, targets, and build status for the Karunya Monitoring System (KMS) repository as audited and finalized during Phase 0.

## 2. Standard & Compiler Requirements
- **C++ Standard**: **C++20** (`CMAKE_CXX_STANDARD 20`, strictly required and enforced across all CMake targets). KMS currently requires C++20.

## 3. Environments & Toolchain Details

### A. Developer Environment (Platform Verification Target)
- **Operating System**: macOS (Darwin 25.3.0 / ARM64 Apple Silicon)
- **Compiler**: AppleClang 21.0.0 (clang-2100.0.1)
- **C++ Standard**: C++20 (`CMAKE_CXX_STANDARD 20`)
- **C Compiler**: `/usr/bin/cc`
- **CXX Compiler**: `/usr/bin/c++`
- **CMake Version**: CMake 3.28+
- **Qt Toolkit**: Qt 6.x detected at `/opt/homebrew/lib/cmake/Qt6`

### B. Independent Verification Environment (Audit Baseline Environment)
- **Operating System**: Linux (Ubuntu 22.04 LTS / x86_64) & macOS (Darwin 25.3.0 ARM64)
- **Compiler**: GCC 11+ / AppleClang 21.0.0
- **C++ Standard**: C++20
- **CMake Version**: CMake 3.28.3
- **Verification Status**: Clean build, 0 compiler warnings observed in completed build, 100% CTest pass rate.

### C. Unverified Runtime Environments
- **Windows x64 / MSVC Runtime**: **NOT INDEPENDENTLY VERIFIED IN CURRENT AUDIT RUN** (CMake config & Win32 headers audited; native MSVC compilation requires Windows build agent).
- **macOS Native PAL Execution**: **NOT INDEPENDENTLY VERIFIED** (Platform interfaces are factory stubs returning `nullptr`).
- **Linux Native PAL Execution**: **NOT INDEPENDENTLY VERIFIED** (Platform interfaces are factory stubs returning `nullptr`).

## 4. Build Status by Target

| Target Name | Target Type | Target Platform | Compilation Status | Notes / Warning Audit |
| :--- | :--- | :--- | :--- | :--- |
| `kms_core` | Static Library (`libkms_core.a`) | Portable (Cross-platform) | **VERIFIED** | Clean build, 0 warnings. Includes C++20 portable `kms::core::iequals`. |
| `kms_platform` | Static Library (`libkms_platform.a`) | Platform-specific | **VERIFIED** | Compiles platform factory stubs for active OS. |
| `kms_database` | Static Library (`libkms_database.a`) | Portable (JSON engine) | **VERIFIED** | Clean build, 0 warnings. |
| `kms-server` | Executable | macOS / Linux / Windows | **VERIFIED** | Clean build, 0 warnings (`AuditService.cpp` `[[nodiscard]]` handled). |
| `kms-agent` | Executable | macOS / Linux / Windows | **VERIFIED** | Clean build, 0 warnings (`AgentRegistrationService` & `AgentPolicyWatchdog` `[[nodiscard]]` handled). |
| `kms-certgen` | Executable Tool | Portable | **VERIFIED** | Clean build, 0 warnings. |
| `kms_unit_tests` | Executable (Test Suite) | Portable | **VERIFIED** | Clean build, 0 warnings (`test_load_60_pcs.cpp` loop & `test_server_api.cpp` handled). |
| `NativeDesktopApp` | Win32 GUI (`apps/kms-server/gui`) | Windows Only | **NOT VERIFIED IN CURRENT RUN** | Guarded by `#ifdef _WIN32`. Requires MSVC + Windows SDK. |

## 5. CMake Configuration Summary
- Root `CMakeLists.txt` configures subdirectories: `core`, `platform`, `database`, `apps/kms-server`, `apps/kms-agent`, `apps/kms-tools`, `tests`.
- Portable case-insensitive string comparison `kms::core::iequals` implemented in `core/common/Types.hpp` without non-standard MSVC `#define _stricmp` macro pollution.

## 6. Standard Build Commands
```bash
# Clean previous build artifacts
rm -rf build

# Configure
cmake -B build -DCMAKE_BUILD_TYPE=Debug

# Build all targets
cmake --build build

# Run CTest registered test runner
ctest --output-on-failure --test-dir build

# Execute direct unit test binary
./build/tests/kms_unit_tests
```
