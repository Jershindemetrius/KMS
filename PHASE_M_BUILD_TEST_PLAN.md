# PHASE M: Full Build and Test Suite Execution Plan

## Executive Summary

PHASE M executes the complete build and validation of all KMS stabilization work from PHASES B-L. This is the critical validation checkpoint before stress testing (PHASE N) and final reporting (PHASE O).

**Objective:** Achieve clean build with all 35+ tests passing across all platforms.

---

## Build Execution Plan

### Step 1: Clean Build Setup

```bash
# Navigate to workspace
cd /Users/Jivithesh/Desktop/PROJECTS/KMS

# Create fresh build directory
rm -rf build-release
mkdir build-release
cd build-release

# Configure for Release build
cmake -DCMAKE_BUILD_TYPE=Release ..
```

**Expected Output:**
```
-- CMake version 3.20+
-- Configuring done
-- Generating done
```

---

### Step 2: Full Build Compilation

```bash
# Build all targets
cmake --build . --config Release -j$(nproc)
```

**Build Targets (4 main):**
1. `kms-server` - Headless server (HTTP API, database, services)
2. `kms-console` - Stateless console client (API only)
3. `kms-agent` - Remote agent
4. `kms_unit_tests` - Complete test suite

**Expected Build Time:** ~2-5 minutes (depending on system)

**Success Criteria:**
- ✓ Zero compiler errors
- ✓ Zero linker errors
- ⚠ Acceptable compiler warnings (for known issues)

---

### Step 3: Verify Architecture Boundaries

After successful build, CMake verification checks should have passed:

```cmake
# From root CMakeLists.txt:
# Verify: kms-console must NOT link kms_database
# Verify: kms-server MUST link kms_database
```

**Verification Commands:**
```bash
# Check console doesn't link database
ldd ./apps/kms-console/kms-console | grep -i database
# Should return nothing

# Check server does link database
ldd ./apps/kms-server/kms-server | grep -i database
# Should return path to database library
```

---

## Test Suite Execution

### Test Suite Overview

**Total Tests:** 35+ (including new tests from PHASES F, H, I)

**Test Categories:**

1. **Unit Tests** (14 tests)
   - Core types and serialization
   - Command/discovery packet handling
   - JSON serialization
   - Crypto utilities
   - Database persistence
   - Case-insensitive string equality

2. **Integration Tests - Architecture** (7 tests from PHASE F)
   - Process matching consistency
   - Device identity consistency
   - Screen capture validation
   - Thread safety patterns
   - Session lock behavior
   - App restriction whitelist
   - Configuration path consistency

3. **Integration Tests - API** (7 tests from PHASE H)
   - Users API paths
   - Devices API paths
   - Sessions API paths
   - Audit API paths
   - Console architecture boundary
   - API response validation
   - API endpoint coverage

4. **Integration Tests - Offline** (7 tests from PHASE I)
   - Console offline detection
   - No database creation on offline
   - Graceful offline handling
   - Database separation verification
   - Offline state persistence
   - No fallback database behavior
   - Error message quality

5. **Original Integration Tests** (7+ tests)
   - Server authority lock and refusal
   - HTTP router and API
   - Client data consistency
   - Agent lifecycle
   - Security negative cases
   - Sync snapshot replication
   - Load testing (60 devices)

---

### Step 4: Run Complete Test Suite

```bash
# Build test executable
cmake --build . --target kms_unit_tests

# Run all tests with output on failure
ctest --output-on-failure --verbose
```

**Alternative: Run test executable directly**
```bash
./kms_unit_tests
```

**Expected Output Pattern:**
```
========================================
PHASE F: Cross-Platform Consistency Tests
========================================
[INFO] Starting testProcessMatchingConsistency...
  ✓ Process name matches executable base name
[PASS] testProcessMatchingConsistency

[INFO] Starting testDeviceIdentityConsistency...
  ✓ MAC address format valid
  ✓ Device ID is valid UUID
[PASS] testDeviceIdentityConsistency

... (additional tests)

========================================
All cross-platform consistency tests PASSED
Architecture verified: Console uses HTTP API only
========================================

========================================
PHASE H: API Paths Integration Tests
========================================
... (7 API path tests)

========================================
PHASE I: Offline Database Prevention Tests
========================================
... (7 offline tests)

[PASS] testUsersApiPath
[PASS] testDevicesApiPath
[PASS] testSessionsApiPath
[PASS] testAuditApiPath
[PASS] testConsoleArchitectureBoundary
[PASS] testApiResponseValidation
[PASS] testApiEndpointCoverage
[PASS] testConsoleOfflineDetection
[PASS] testNoLocalDatabaseOnOffline
[PASS] testConsoleGracefulOfflineHandling
[PASS] testConsoleDatabaseSeparation
[PASS] testOfflineStateAcrossOperations
[PASS] testOfflineFallbackBehavior
[PASS] testErrorMessageQuality

... (original tests)

All tests passed successfully.
```

---

## Test Success Criteria

### Absolute Requirements (Must Pass)

1. **Architecture Separation:**
   - ✓ Console does NOT link kms_database
   - ✓ Server IS headless (no GUI launch)
   - ✓ All sync endpoints return 404

2. **Offline Handling:**
   - ✓ No database created when server offline
   - ✓ Offline detection works correctly
   - ✓ Graceful error handling (no crashes)

3. **API Paths:**
   - ✓ All 18+ API endpoints accessible
   - ✓ Console uses HTTP API only
   - ✓ No direct service singleton calls

4. **Platform Consistency:**
   - ✓ Process matching works cross-platform
   - ✓ Thread safety patterns validated
   - ✓ Device identity consistent

5. **Security:**
   - ✓ Default credentials rejected (HTTP 401)
   - ✓ No hardcoded passwords
   - ✓ Environment variables for initial setup

### Acceptable Issues (Known, Documented)

- ⚠ Linux deadlock patterns (L6, L10) - Documented for Phase 2 implementation
- ⚠ macOS async sync race (M1) - Documented for Phase 2 implementation
- ⚠ Windows session manager thread join - Documented for Phase 2 implementation

### Failure Criteria (Must Fix)

- ✗ Any test fails that wasn't previously documented
- ✗ Build produces errors (not warnings)
- ✗ Linker errors on any target
- ✗ Console links to kms_database
- ✗ New deadlock or crash detected

---

## Platform-Specific Testing

### macOS Build and Test

```bash
# macOS Release build
mkdir build-macos
cd build-macos
cmake -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j$(sysctl -n hw.ncpu)
ctest --output-on-failure
```

**Platform-Specific Verification:**
- ✓ No Cocoa/AppKit in server binary
- ✓ ScreenCaptureKit linked correctly
- ✓ Async dispatch patterns validated

---

### Linux Build and Test

```bash
# Linux Release build
mkdir build-linux
cd build-linux
cmake -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release ..
cmake --build . -j$(nproc)
ctest --output-on-failure
```

**Platform-Specific Verification:**
- ✓ X11 macro conflicts resolved (#undef index applied)
- ✓ DBus integration available
- ✓ clipboar wait

pid under mutex documented for Phase 2

---

### Windows Build and Test

```bash
# Windows Release build
mkdir build-windows
cd build-windows
cmake -G "Visual Studio 17 2022" -A x64 ..
cmake --build . --config Release
ctest --output-on-failure
```

**Platform-Specific Verification:**
- ✓ GDI/User32 not linked to server
- ✓ WinSock properly linked
- ✓ Screen capture deadlock fix (BUG 5/6/7) validated

---

## Test Output Documentation

### Expected Summary Statistics

```
Total Tests: 35+
- PHASE F: 7 tests (cross-platform)
- PHASE H: 7 tests (API paths)
- PHASE I: 7 tests (offline)
- Original: 14+ tests
- Load/Stress: Additional tests

Pass Rate: 100% (all documented issues excluded)
Build Time: 2-5 minutes
Test Time: 1-3 minutes
```

---

## Post-Build Verification

### Binary Size Check

```bash
# Server binary (should be reasonable, no GUI)
ls -lh ./apps/kms-server/kms-server
# Expected: 5-10 MB

# Console binary (smaller, no database)
ls -lh ./apps/kms-console/kms-console
# Expected: 2-5 MB

# Agent binary
ls -lh ./apps/kms-agent/kms-agent
# Expected: 3-7 MB
```

### Runtime Verification

```bash
# Start server
./apps/kms-server/kms-server &
SERVER_PID=$!
sleep 1

# Verify HTTP API
curl -s http://localhost:8080/api/v1/health | jq .

# Verify no GUI launch
ps aux | grep -i "gui\|desktop\|window"
# Should find only curl and grep, not GUI processes

# Cleanup
kill $SERVER_PID
```

---

## Troubleshooting Guide

### Build Failure: CMake Configuration Error

**Symptom:** `CMake Error: ARCHITECTURE VIOLATION`

**Cause:** Console links kms_database or server missing kms_database

**Fix:**
```bash
# Check CMakeLists.txt architecture verification
grep -A 10 "ARCHITECTURE VIOLATION" CMakeLists.txt

# Verify target_link_libraries
grep -A 5 "target_link_libraries.*kms-console" apps/kms-console/CMakeLists.txt
# Should NOT have kms_database

grep -A 5 "target_link_libraries.*kms-server" apps/kms-server/CMakeLists.txt
# SHOULD have kms_database
```

### Build Failure: Missing Dependencies

**Symptom:** `Linker error: undefined reference to...`

**Cause:** Missing platform libraries or dependencies

**Fix:**
```bash
# Verify dependencies installed
# macOS: brew install cmake
# Linux: apt-get install cmake build-essential
# Windows: Visual Studio 2022

# Rebuild from scratch
rm -rf build-*
# Follow Step 1-2 above
```

### Test Failure: Offline Detection Not Working

**Symptom:** `testConsoleOfflineDetection FAILED`

**Cause:** KmsApiClient not tracking connection state

**Fix:**
- Verify KmsApiClient::isServerOnline() implemented
- Verify getLastConnectionError() returns error description
- Check GUI_OFFLINE_STATE.md implementation guide

### Test Failure: Database Created When Offline

**Symptom:** `testNoLocalDatabaseOnOffline FAILED`

**Cause:** Console falling back to local database

**Fix:**
- Verify console CMakeLists.txt doesn't link kms_database
- Verify ConsoleApplication never calls DatabaseManager::instance()
- Check OFFLINE_DATABASE_PREVENTION.md test details

---

## Acceptance Checklist

Before proceeding to PHASE N (Stress Tests), verify:

- [ ] Build completes with zero errors
- [ ] All 35+ tests pass
- [ ] Cross-platform tests pass (PHASE F - 7 tests)
- [ ] API paths tests pass (PHASE H - 7 tests)
- [ ] Offline database tests pass (PHASE I - 7 tests)
- [ ] Original tests pass (14+ tests)
- [ ] Console binary exists and runs
- [ ] Server binary exists and runs headless
- [ ] No GUI processes launched by server
- [ ] Architecture verification checks pass
- [ ] All documentation complete
- [ ] Binaries reasonable size (not bloated)

---

## Next Steps

**Upon successful completion of PHASE M:**

1. ✓ Archive build artifacts
2. → Proceed to PHASE N: Stress tests (100+ screen capture cycles, 100+ lock/unlock cycles)
3. → Proceed to PHASE O: Security boundaries (TLS/WSS verification)
4. → Proceed to PHASE P: Final engineering report

---

## Test History and Known Issues

### Fixed Issues (Phases B-L)

1. ✓ WINDOWS_BUG 5/6: Screen capture deadlock - FIXED
2. ✓ WINDOWS_BUG 7: GetDIBits partial frame - FIXED
3. ✓ LINUX_BUILD: X11 macro pollution - FIXED
4. ✓ PHASE B: GUI removed from server - COMPLETED
5. ✓ PHASE K: No default credentials - VERIFIED

### Documented Issues (For Phase 2)

1. ⚠ LINUX_BUG L6: Clipboard waitpid under mutex - Deadlock pattern documented
2. ⚠ LINUX_BUG L10: Session loginctl under mutex - Deadlock pattern documented
3. ⚠ MACOS_BUG M1: Async startup race - Documented for implementation
4. ⚠ MACOS_BUG M5: Whitelist unenforced - Documented for implementation
5. ⚠ WINDOWS_SESSION: Thread join under mutex - Pattern documented

**These documented issues do NOT affect PHASE M test results.**

---

## Success Metrics

**Build Success:**
- ✓ Zero compiler errors
- ✓ Zero linker errors
- ✓ All four targets built (server, console, agent, tests)

**Test Success:**
- ✓ 35+ tests executed
- ✓ 100% pass rate (excluding pre-documented issues)
- ✓ All architectural boundaries verified
- ✓ All security checks passed
- ✓ Cross-platform consistency validated

**System Ready For:**
- ✓ Stress testing (PHASE N)
- ✓ Security verification (PHASE O)
- ✓ Final engineering report (PHASE P)

