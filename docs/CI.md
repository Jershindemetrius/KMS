# KMS CI/CD Pipeline

This document describes the GitHub Actions workflow (`.github/workflows/build.yml`) that builds the KMS project and runs unit tests on Windows, macOS, and Linux.

## Workflow Overview

The workflow runs on every **push** and **pull request** to `main` and `develop` branches. It uses a matrix strategy to build on three platforms in parallel:

| OS | Runner | CMake Preset | Build Type |
|----|--------|--------------|------------|
| Windows | `windows-latest` | `x64-release` | Release |
| macOS | `macos-latest` | `macos-release` | Release |
| Linux | `ubuntu-latest` | `linux-release` | Release |

Each job:
1. Installs platform-specific dependencies
2. Configures CMake with the appropriate preset
3. Builds ALL targets (server, agent, console, certgen, setup)
4. Runs the unit test suite (with CI-excluded tests skipped)
5. Uploads built binaries as workflow artifacts

## Dependencies per OS

### Windows (`windows-latest`)
- **Visual Studio 2022** (pre-installed on GitHub runners)
- **vcpkg** (pre-installed at `C:/vcpkg`) for OpenSSL
- **PostgreSQL** (optional, not required for CI build)
- Uses the `windows-base` preset with vcpkg toolchain

### macOS (`macos-latest`)
- **Xcode Command Line Tools** (pre-installed)
- **Homebrew** packages:
  - `ninja` - Build system
  - `pkg-config` - Library detection
  - `openssl@3` - TLS/HTTPS
  - `libpq` - PostgreSQL client library
  - `postgresql` - PostgreSQL client tools
  - `cmake` - CMake
- Frameworks linked automatically: CoreGraphics, ApplicationServices, AppKit, IOKit, ScreenCaptureKit, CoreMedia, CoreVideo
- Objective-C++ (`.mm`) files compiled via `enable_language(OBJCXX)`

### Linux (`ubuntu-latest`)
- **apt** packages:
  - `ninja-build` - Build system
  - `pkg-config` - Library detection
  - `libssl-dev` - OpenSSL development headers
  - `libpq-dev` - PostgreSQL client library
  - `libx11-dev` - X11 headers for screen capture
  - `libxtst-dev` - XTest extension for remote input
  - `postgresql-client` - PostgreSQL client tools
  - `cmake` - CMake
- X11/XTest detected at configure time (sets `HAVE_X11`, `HAVE_X11_XTEST`)

## Tests Skipped in CI

The following test suites are **excluded** in CI via `ctest -E` patterns because they require resources not available in headless CI environments:

| Test Suite | Reason for Exclusion |
|------------|---------------------|
| `tls_transport` | Requires running PostgreSQL and TLS certificates |
| `phase3_database` | Requires PostgreSQL database |
| `phase4_auth_workflow` | Requires PostgreSQL database |
| `phase5_admin_workflow` | Requires PostgreSQL database |
| `phase6_faculty_monitoring` | Requires PostgreSQL database |
| `stress_screen_capture` | Requires physical display / X11 server |
| `winthread` | Windows-only threading tests |
| `wininput` | Windows-only remote input/clipboard |
| `winproc` | Windows-only process restriction/UI |
| `winnet` | Windows-only network verification |
| `winsec` | Windows-only security tests |
| `winready` | Windows-only Phase 6 readiness |
| `winverify61` | Windows-only Phase 6.1 verification |
| `winpilot7` | Windows-only Phase 7 pilot |
| `winphase8` | Windows-only Phase 8 deployment |
| `winphase10` | Windows-only Phase 10 hardening |

**Note:** These tests are **not deleted or weakened**. They are simply skipped in CI where the required infrastructure (PostgreSQL, display, Windows APIs) is unavailable. They run locally on developer machines and in the full test suite.

## Artifacts

On successful build, the following binaries are uploaded as workflow artifacts (retained for 7 days):

### Windows
- `kms-server.exe`
- `kms-agent.exe`
- `kms-console.exe`
- `kms-certgen.exe`
- `kms-setup.exe`

### macOS
- `kms-server`
- `kms-agent`
- `kms-console`
- `kms-certgen`

### Linux
- `kms-server`
- `kms-agent`
- `kms-console`
- `kms-certgen`

## How to Push and View Results

### 1. Commit and Push
```bash
git add .github/workflows/build.yml CMakePresets.json
git commit -m "ci: add GitHub Actions workflow for cross-platform build and test"
git push origin <your-branch>
```

### 2. Create a Pull Request
Go to the GitHub repository and create a PR against `main` or `develop`.

### 3. Watch the Workflow
- Navigate to the **Actions** tab in your GitHub repository
- Click on the running workflow named "Build and Test"
- Each matrix job (Windows, macOS, Linux) will show its own build log

### 4. Reading a Failure
If a job fails:

1. **Click the failed job** (e.g., "Build (ubuntu-latest)")
2. **Expand the failed step** (usually "Configure CMake", "Build", or "Run unit tests")
3. **Look for:**
   - `CMake Error` - Missing dependency or configuration issue
   - `fatal error:` - Compilation error (missing header, syntax error)
   - `undefined reference` - Linker error (missing library)
   - `TEST FAILURE` - Unit test assertion failure

4. **Common fixes:**
   - **Missing dependency**: Add the `-dev` package to the apt/brew install step
   - **Compiler error**: Check if the code uses Windows-only APIs without `#ifdef _WIN32` guards
   - **Linker error**: Ensure the library is in `target_link_libraries` in the appropriate CMakeLists.txt
   - **Test failure**: Run the test locally with `--suite=<name>` to debug

### 5. Download Artifacts
After a successful run:
1. Go to the workflow run summary page
2. Scroll to the **Artifacts** section
3. Download `kms-windows.zip`, `kms-macos.zip`, or `kms-linux.zip`
4. Extract and verify the binaries run

## Local Validation

Before pushing, you can validate the CMake configuration locally:

```bash
# Windows (Developer Command Prompt)
cmake --preset x64-release
cmake --build out/build/x64-release --config Release

# macOS
cmake --preset macos-release
cmake --build out/build/macos-release --config Release

# Linux
cmake --preset linux-release
cmake --build out/build/linux-release --config Release
```

## Troubleshooting

### "vcpkg not found" on Windows
The workflow assumes vcpkg is at `C:/vcpkg`. If not, install it:
```powershell
git clone https://github.com/microsoft/vcpkg C:/vcpkg
C:/vcpkg/bootstrap-vcpkg.bat
```

### "X11 not found" on Linux
Ensure `libx11-dev` and `libxtst-dev` are installed. The build will proceed without X11 but screen capture/remote input will be disabled.

### "PostgreSQL not found" on macOS/Linux
PostgreSQL is optional for the build. The JSON file database backend is used when PostgreSQL is unavailable. Tests requiring PostgreSQL are skipped in CI.

### Objective-C++ not compiling on macOS
Ensure `enable_language(OBJCXX)` is in `platform/CMakeLists.txt` (already present). The `.mm` extension triggers ObjC++ compilation.

---

For questions about the CI pipeline, see the workflow file at `.github/workflows/build.yml` or open an issue.