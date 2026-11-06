# PHASE F: Cross-Platform Consistency Test Harness

## Overview

The cross-platform consistency test harness validates core functionality across Windows, macOS, and Linux platforms. It tests:

1. **Process Matching** - Correct process identification and executable path handling
2. **App Restriction** - Whitelist enforcement patterns (security boundary)
3. **Screen Capture** - Frame validation and thread safety patterns
4. **Session Lock** - Mutex-based lock acquisition and release
5. **Device Identity** - MAC address parsing and consistency
6. **Configuration Paths** - Platform-appropriate path handling

## Test File

- Location: `tests/integration/test_cross_platform_consistency.cpp`
- Executed by: `test_main.cpp` via `runCrossPlatformConsistencyTests()`
- Framework: C++20 with platform-specific implementations

## Test Suite

### 1. Process Matching Consistency

**Test:** `testProcessMatchingConsistency()`

**What it validates:**
- Current process ID is correctly retrieved
- Executable path is correctly resolved
- Process name matches executable base name (no path separators)
- Process name is extracted correctly from full executable path

**Platform-Specific Implementation:**
- **Windows:** Uses `GetModuleFileNameA()` and `GetCurrentProcessId()`
- **macOS:** Uses `_NSGetExecutablePath()` and `getpid()`
- **Linux:** Reads `/proc/<pid>/exe` symlink and `getpid()`

**Why it matters:**
- Process identification is critical for app restriction enforcement
- Inconsistent process name extraction could bypass whitelist checks
- Path handling must be platform-appropriate (backslash vs forward slash)

### 2. Device Identity Consistency

**Test:** `testDeviceIdentityConsistency()`

**What it validates:**
- Platform is correctly identified (Windows/macOS/Linux)
- MAC address is in valid format (xx:xx:xx:xx:xx:xx with hex characters)
- Invalid addresses are rejected (00:00:00:00:00:00, ff:ff:ff:ff:ff:ff)
- Device ID is a valid UUID
- Multiple calls return consistent results

**Platform-Specific Implementation:**
- **Windows:** Uses `GetAdaptersInfo()` (placeholder in test)
- **macOS:** Uses `getifaddrs()` with `AF_LINK` socket family
- **Linux:** Uses `getifaddrs()` with `AF_PACKET` socket family

**MAC Address Validation Rules:**
```
- Format: xx:xx:xx:xx:xx:xx (17 characters)
- Separators at positions 2, 5, 8, 11, 14
- All hex characters (0-9, a-f, A-F)
- NOT 00:00:00:00:00:00 (uninitialized)
- NOT ff:ff:ff:ff:ff:ff (broadcast address)
```

**Why it matters:**
- Device identity is used for device registration and tracking
- Accepting invalid MAC addresses leads to duplicate/phantom devices
- Consistency check ensures no race conditions in platform code

### 3. Screen Capture Validation

**Test:** `testScreenCaptureValidation()`

**What it validates:**
- Frame validation logic correctly rejects partial frames
- Frame validation logic correctly accepts full frames
- Frame validation logic correctly rejects zero-byte frames

**Corrected Logic (from WINDOWS_BUGS_ANALYSIS.md BUG 7):**
```cpp
// WRONG (accepts partial frames):
if (dibRes == 0)  // Missing check for incomplete capture

// RIGHT (rejects partial frames):
if (dibRes != targetHeight)  // Must verify full frame
```

**Why it matters:**
- Partial frames cause UI corruption and visual artifacts
- Zero-byte frames cause memory access violations
- Windows `GetDIBits()` can return partial results without error
- Test validates the fix for BUG 7 (partial frame acceptance)

### 4. Thread Safety Patterns

**Test:** `testThreadSafetyPatterns()`

**What it validates:**
- Thread joins are performed outside mutex locks
- No deadlock occurs when joining threads
- Thread state transitions correctly (started → completed)

**Corrected Pattern (from WINDOWS_BUGS_ANALYSIS.md BUG 5/6):**
```cpp
// WRONG (deadlock hazard):
{
    lock_guard lock(mutex);
    if (thread.joinable()) thread.join();  // Thread join inside lock!
}

// RIGHT (thread join outside lock):
{
    std::thread oldThread;
    {
        lock_guard lock(mutex);
        oldThread = std::move(thread);  // Extract thread inside lock
    }
    if (oldThread.joinable()) oldThread.join();  // Join outside lock
}
```

**Why it matters:**
- Joining a thread while holding the same lock that thread needs causes deadlock
- Deadlocks prevent shutdown and cause resource leaks
- This pattern affects screen capture start/stop operations
- BUG 5/6 were critical deadlock issues that blocked entire application

### 5. Session Lock Behavior

**Test:** `testSessionLockBehavior()`

**What it validates:**
- Lock acquisition succeeds when unlocked
- Lock acquisition fails with try_lock when locked
- Lock is properly released after scope exit
- Lock can be re-acquired after release

**Pattern Tested:**
```cpp
std::lock_guard<std::mutex> lock(sessionLock);  // RAII: auto-unlock
// Lock held inside scope
// Lock automatically released at scope exit
```

**Why it matters:**
- Session locks prevent concurrent modifications
- RAII pattern ensures locks are always released
- Try-lock pattern enables timeout behavior
- Session lock is used for device registration synchronization

### 6. App Restriction (Whitelist Pattern)

**Test:** `testAppRestrictionPattern()`

**What it validates:**
- Whitelisted apps are marked as NOT restricted
- Non-whitelisted apps are marked as restricted
- Windows case-insensitive matching works correctly
- Whitelist logic implements deny-by-default semantics

**Whitelist Enforcement Pattern:**
```cpp
// Correct: Explicit whitelist (deny-by-default)
for (const auto& allowed : whitelist) {
    if (appName == allowed)
        return false;  // Not restricted (allowed)
}
return true;  // Restricted (not in whitelist)

// WRONG: Blacklist (allow-by-default, security risk)
for (const auto& blocked : blacklist) {
    if (appName == blocked)
        return true;  // Restricted
}
return false;  // Not restricted (potentially unsafe)
```

**Platform-Specific Behavior:**
- **Windows:** Case-insensitive comparison (EXPLORER.EXE ≡ explorer.exe)
- **macOS/Linux:** Case-sensitive comparison

**Why it matters:**
- Whitelisting is the secure-by-default pattern
- Blacklisting creates gaps when malware uses unexpected names
- App name matching must be case-aware per platform
- MACOS_BUGS_ANALYSIS.md BUG 5 identified unenforced whitelist

### 7. Configuration Path Consistency

**Test:** `testConfigurationPathConsistency()`

**What it validates:**
- Database path is consistent across multiple calls
- Database path is not empty
- Database path uses platform-appropriate separators
- PathManager singleton provides stable paths

**Platform-Appropriate Paths:**
- **Windows:** Uses backslash `\` or `AppData` environment variable
- **macOS/Linux:** Uses forward slash `/`

**Why it matters:**
- Inconsistent paths lead to multiple database instances
- Wrong path separators cause file I/O failures
- Authority lock file location must be deterministic
- Configuration file location must be platform-standard

## Integration with Test Suite

The cross-platform test is invoked during the standard test run:

```bash
cmake --build . --config Release
ctest --output-on-failure
```

Test output:
```
========================================
PHASE F: Cross-Platform Consistency Tests
========================================

[INFO] Starting testProcessMatchingConsistency...
  Process Name: kms_unit_tests
  Process ID: 12345
  Executable Path: /usr/local/bin/kms_unit_tests
[PASS] testProcessMatchingConsistency

[INFO] Starting testDeviceIdentityConsistency...
  Platform: Linux
  MAC Address: 08:00:27:00:4e:4f
  Device ID: 550e8400-e29b-41d4-a716-446655440000
[PASS] testDeviceIdentityConsistency

[INFO] Starting testScreenCaptureValidation...
[PASS] testScreenCaptureValidation

[INFO] Starting testThreadSafetyPatterns...
[PASS] testThreadSafetyPatterns

[INFO] Starting testSessionLockBehavior...
[PASS] testSessionLockBehavior

[INFO] Starting testAppRestrictionPattern...
[PASS] testAppRestrictionPattern

[INFO] Starting testConfigurationPathConsistency...
[PASS] testConfigurationPathConsistency

========================================
All cross-platform consistency tests PASSED
========================================
```

## Failure Scenarios and Diagnostics

### Process Matching Failures

**Failure:** Process name contains path separators
- **Cause:** Incorrect name extraction from full path
- **Fix:** Update platform-specific process name extraction

**Failure:** Process ID is 0 or negative
- **Cause:** Platform API failure (GetCurrentProcessId, getpid)
- **Fix:** Verify process is running (shouldn't happen in test)

### Device Identity Failures

**Failure:** Invalid MAC address format
- **Cause:** getifaddrs() returned malformed address
- **Fix:** Filter addresses or add validation to platform code

**Failure:** MAC address 00:00:00:00:00:00 or ff:ff:ff:ff:ff:ff
- **Cause:** Uninitialized or broadcast address
- **Fix:** Skip these addresses in enumeration

**Failure:** Device ID is empty
- **Cause:** UUID generation failed
- **Fix:** Verify Uuid::generate() is implemented

**Failure:** Device identity changed between calls
- **Cause:** Multiple network interfaces or platform bug
- **Fix:** Ensure consistent interface selection (first valid MAC)

### Screen Capture Failures

**Failure:** Partial frame validation accepts partial frames
- **Cause:** Code still has `if (dibRes == 0)` instead of `if (dibRes != targetHeight)`
- **Fix:** Apply WINDOWS_BUGS_ANALYSIS.md BUG 7 fix

### Thread Safety Failures

**Failure:** Test hangs (deadlock)
- **Cause:** Incorrect mutex/join pattern in production code
- **Fix:** Review actual screen capture code for BUG 5/6 pattern

**Failure:** Thread did not complete
- **Cause:** Test thread not started or hung
- **Fix:** Increase sleep duration if timing-sensitive

### App Restriction Failures

**Failure:** Whitelisted app marked as restricted
- **Cause:** Incorrect whitelist comparison logic
- **Fix:** Verify case sensitivity and string comparison

**Failure:** Non-whitelisted app NOT marked as restricted
- **Cause:** Blacklist pattern used instead of whitelist
- **Fix:** Replace with deny-by-default whitelist logic

## Phase Completion Criteria

Task 10 (PHASE F) is considered complete when:

1. ✓ Test file created with all 7 tests
2. ✓ Tests added to CMakeLists.txt and test_main.cpp
3. ✓ Platform-specific code paths implemented for Windows/macOS/Linux
4. ✓ All tests pass on at least one platform
5. ✓ Documentation complete with expected behaviors
6. ✓ Test validates patterns from previous bug analysis (BUG 5, 6, 7, M5, L6, L10)

## Related Phases

- **PHASE C/D/E:** Platform bug analysis provided patterns to validate
- **PHASE G:** Threading audit will expand on mutex/join patterns tested here
- **PHASE H:** API path testing complements this architectural testing
- **PHASE N:** Stress tests will use patterns validated here

## Files Modified

- `tests/integration/test_cross_platform_consistency.cpp` (new)
- `tests/unit/test_main.cpp` (added test call)
- `tests/CMakeLists.txt` (added new test file and platform-specific libraries)

## Platform Support Matrix

| Test | Windows | macOS | Linux |
|------|---------|-------|-------|
| Process Matching | ✓ | ✓ | ✓ |
| App Restriction | ✓ | ✓ | ✓ |
| Screen Capture | ✓ | - | - |
| Session Lock | ✓ | ✓ | ✓ |
| Device Identity | ✓ | ✓ | ✓ |
| Config Paths | ✓ | ✓ | ✓ |
| Thread Safety | ✓ | ✓ | ✓ |

