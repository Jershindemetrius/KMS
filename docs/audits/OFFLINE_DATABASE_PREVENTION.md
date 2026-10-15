# PHASE I: Offline Database Prevention Tests

## Overview

PHASE I validates critical architectural boundary:
- Console **NEVER** creates local `kms_database.json` when server is offline
- Console properly detects server unavailability
- Console gracefully handles offline state
- No fallback to local database (critical security/functionality boundary)

## Critical Requirement

**The console is a stateless HTTP API client. It must NEVER initialize, create, or use a local database.**

This is enforced by:
1. **Architecture:** Console doesn't link `kms_database` library (compile-time)
2. **Code:** Console never calls `DatabaseManager::instance()` (code review)
3. **Testing:** This phase verifies runtime behavior (test-time)

## Test Suite

The test file `tests/integration/test_offline_database.cpp` contains 7 comprehensive tests.

### Test 1: Console Offline Detection

**Test:** `testConsoleOfflineDetection()`

**What it validates:**
- `KmsApiClient::isServerOnline()` returns false when unreachable
- `KmsApiClient::getLastConnectionError()` provides error details
- Offline state persists across multiple checks

**Implementation Pattern:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Non-existent port

bool isOnline = client.isServerOnline();  // Must return false
KMS_TEST_CHECK(!isOnline, "Must detect offline");

std::string error = client.getLastConnectionError();
KMS_TEST_CHECK(!error.empty(), "Must provide error");
```

**Expected Result:** 
- `isServerOnline()` = false
- `getLastConnectionError()` = "Connection refused" (or similar)
- Consistent across multiple calls

**Why it matters:**
- Console must know when server is unreachable
- Allows UI to show "Server Offline" state
- Prevents silent failures or data loss

---

### Test 2: No Local Database Creation on Offline

**Test:** `testNoLocalDatabaseOnOffline()`

**What it validates (CRITICAL):**
- NO `kms_database.json` created when server offline
- NO backup files (`*.bak`) created
- NO temporary files (`*.tmp`) created
- NO audit logs created locally

**Critical Verification:**
```cpp
// Simulate console with offline server
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Offline

// Attempt API operations
bool isOnline = client.isServerOnline();
KMS_TEST_CHECK(!isOnline, "Server must be offline");

auto loginResult = client.loginUser("user@example.com", "password");
auto profileResult = client.getCurrentUserProfile();
auto devicesResult = client.getDevices("user@example.com");

// VERIFY: No database files created
bool dbExists = fs::exists("/path/to/kms_database.json");
KMS_TEST_CHECK(!dbExists, "CRITICAL: No database should be created");
```

**Expected Result:** 
- Zero database files created
- No side effects from offline operations

**Why it matters (SECURITY CRITICAL):**
- If console creates local database, it becomes independent of server
- Security model breaks: console shouldn't have local data persistence
- Architectural boundary becomes blurred
- Console becomes another data source (sync issues)

---

### Test 3: Console Graceful Offline Handling

**Test:** `testConsoleGracefulOfflineHandling()`

**What it validates:**
- API calls don't crash when offline
- Methods return empty/error responses, not exceptions
- Multiple operations fail consistently without corrupting state

**Graceful Error Pattern:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Offline

// These should not throw exceptions
try {
    auto result = client.loginUser("user@example.com", "password");
    // Result should be empty/false, not crash
    
    auto profile = client.getCurrentUserProfile();
    // Should fail gracefully
    
} catch (const std::exception& e) {
    // Should not reach here (exceptions are errors)
    KMS_TEST_FAIL("API call should not throw: " + std::string(e.what()));
}
```

**Expected Result:**
- No exceptions thrown
- Empty/false responses returned
- UI can display error message

**Why it matters:**
- Crashes worse than offline errors
- User experience: "Server Offline" is better than "Application Crashed"
- Graceful degradation principle

---

### Test 4: Console vs Server Database Separation

**Test:** `testConsoleDatabaseSeparation()`

**What it validates:**
- PathManager returns different paths for console vs server
- Console path is NOT `kms_database.json`
- Server path IS `kms_database.json`
- Separation is enforced at the path level

**Path Verification:**
```cpp
auto& pathMgr = core::PathManager::instance();

std::string serverDbPath = pathMgr.getDatabaseFilePath();
// Should return: /path/to/kms_database.json

std::string consoleDbPath = pathMgr.getConsoleConfigFilePath();
// Should return: /path/to/console_config.json (or similar, NOT database)

// Verify they're different
KMS_TEST_CHECK(serverDbPath != consoleDbPath, "Paths must differ");

// Server path must contain "kms_database.json"
KMS_TEST_CHECK(serverDbPath.find("kms_database.json") != std::string::npos,
               "Server must use kms_database.json");

// Console path must NOT contain "kms_database.json"
KMS_TEST_CHECK(consoleDbPath.find("kms_database.json") == std::string::npos,
               "Console must not use kms_database.json");
```

**Expected Result:**
- Paths are distinct
- Naming reflects purpose (database vs config)

**Why it matters:**
- Even if console accidentally calls DatabaseManager, wrong path prevents corruption
- Defense in depth: multiple layers prevent database initialization

---

### Test 5: Offline State Across Operations

**Test:** `testOfflineStateAcrossOperations()`

**What it validates:**
- Offline state persists across different API operations
- Console doesn't mysteriously recover (no automatic retry/fallback)
- Multiple operations confirm consistent offline state

**Operations Tested:**
```
- loginUser
- createUser
- getDevices
- registerDevice
- lockSession
- unlockSession
- getAuditLogs
```

**Verification Pattern:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Offline

std::vector<std::string> operations = {
    "loginUser",
    "createUser",
    "getDevices",
    // ... more operations
};

for (const auto& op : operations) {
    bool isOnline = client.isServerOnline();
    KMS_TEST_CHECK(!isOnline, "Must remain offline during " + op);
}
```

**Expected Result:**
- Offline state consistent
- No operations magically succeed
- No spontaneous database creation

**Why it matters:**
- User should see consistent "Server Offline" message
- No data loss from partially completed operations
- Predictable behavior

---

### Test 6: Offline Fallback Behavior

**Test:** `testOfflineFallbackBehavior()`

**What it validates (CRITICAL):**
- Console does NOT fall back to local database
- Even after multiple operations, no database created
- No cached data stored locally

**Fallback Prevention Test:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Offline

// Simulate many operations that might trigger fallback
for (int i = 0; i < 10; ++i) {
    client.loginUser("user" + std::to_string(i) + "@example.com", "password");
    client.getDevices("user" + std::to_string(i) + "@example.com");
}

// VERIFY: No local database created as fallback
bool dbExists = fs::exists("/path/to/kms_database.json");
KMS_TEST_CHECK(!dbExists, "No fallback database should exist");
```

**Expected Result:**
- Zero database files after 10+ operations
- Consistent offline state
- No cache corruption

**Why it matters (CRITICAL):**
- This is the architectural boundary test
- If console ever creates local database, it's no longer a stateless client
- Server becomes source of truth (no sync needed)

---

### Test 7: Error Message Quality

**Test:** `testErrorMessageQuality()`

**What it validates:**
- Error messages are descriptive (not generic)
- Users understand why operation failed
- Messages suggest remediation ("Server Offline" vs "Error")

**Error Message Pattern:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Offline

std::string error = client.getLastConnectionError();

// Must be descriptive
bool descriptive = error.find("connection") != std::string::npos ||
                   error.find("unreachable") != std::string::npos ||
                   error.find("refused") != std::string::npos ||
                   error.find("timeout") != std::string::npos;

KMS_TEST_CHECK(descriptive, "Error: " + error);

// Must have detail (not just "error" or "failed")
bool detailed = error.length() > 10;
KMS_TEST_CHECK(detailed, "Error too short: " + error);
```

**Example Good Error Messages:**
- "Connection refused: No server at 127.0.0.1:65432"
- "DNS lookup failed: Cannot resolve server.example.com"
- "Connection timeout: Server did not respond within 5 seconds"

**Example Bad Error Messages:**
- "Error"
- "Failed"
- "Network error" (too vague)

**Expected Result:**
- Error messages are actionable
- Users understand the problem
- UI can display helpful guidance

**Why it matters:**
- User experience
- Support burden reduction
- Easier troubleshooting

---

## Architecture Validation

### What Console CANNOT Do (Verified by Tests)

```cpp
// ✗ WRONG: Create or use local database
DatabaseManager::instance().initialize();  // Not allowed
db::DatabaseManager::instance().saveUser(...);  // Not allowed
auto db = db::DatabaseManager::instance();  // Not allowed

// ✗ WRONG: Initialize database even when offline
if (!server.isOnline()) {
    database.initializeLocal();  // Still not allowed!
}

// ✗ WRONG: Fallback to local data
if (serverOffline && !hasLocalCache()) {
    database.cacheServerResponse();  // Still not allowed!
}
```

### What Console MUST Do (Verified by Tests)

```cpp
// ✓ CORRECT: HTTP API only
KmsApiClient client;
client.setServerAddress("localhost", 8080);

// ✓ CORRECT: Detect offline
if (!client.isServerOnline()) {
    ui.showOfflineMessage(client.getLastConnectionError());
    return;  // Don't proceed
}

// ✓ CORRECT: API call
auto result = client.loginUser("user@example.com", "password");
if (result.empty()) {
    ui.showError("Login failed or server offline");
}
```

---

## Integration with Test Suite

The offline database test runs as part of standard suite:

```bash
# Run all tests
ctest --output-on-failure

# Or specifically:
./kms_unit_tests | grep "PHASE I"
```

**Expected Output:**
```
========================================
PHASE I: Offline Database Prevention Tests
========================================

[INFO] Starting testConsoleOfflineDetection...
  ✓ Offline detection: isServerOnline() = false
  ✓ Connection error: Connection refused
  ✓ Consistent offline state across multiple calls
[PASS] testConsoleOfflineDetection

[INFO] Starting testNoLocalDatabaseOnOffline...
  Test database path: /tmp/kms_console_test_db.json
  ✓ No local database created
  ✓ No database backup created
  ✓ No temp database created
  ✓ No audit log created when offline
[PASS] testNoLocalDatabaseOnOffline

[INFO] Starting testConsoleGracefulOfflineHandling...
  ✓ loginUser() doesn't crash when offline
  ✓ getHealth() fails gracefully when offline
  ✓ createUser() call 1 handled gracefully
  ... (5 operations verified)
[PASS] testConsoleGracefulOfflineHandling

[INFO] Starting testConsoleDatabaseSeparation...
  Server database path: /home/user/.local/share/kms/kms_database.json
  Console config path:  /home/user/.local/share/kms/console_config.json
  ✓ Paths are distinct
  ✓ Console path is not server database file
  ✓ Server path is database file
[PASS] testConsoleDatabaseSeparation

[INFO] Starting testOfflineStateAcrossOperations...
  ✓ Offline state persistent across 7 operations
  ✓ New client can attempt connection with different endpoint
[PASS] testOfflineStateAcrossOperations

[INFO] Starting testOfflineFallbackBehavior...
  ✓ Offline before operation
  ✓ Offline after operation
  ✓ No fallback database created after 10 operations
[PASS] testOfflineFallbackBehavior

[INFO] Starting testErrorMessageQuality...
  ✓ Descriptive error message: Connection refused
  ✓ Error message has adequate detail
[PASS] testErrorMessageQuality

========================================
All offline database tests PASSED
Console verified to:
  - Detect server offline state
  - NOT create local kms_database.json
  - Handle errors gracefully
  - Maintain separation from server database
========================================
```

---

## Failure Scenarios

### Scenario 1: Console Creates Database When Offline

**Failure Symptom:**
```
[TEST FAILURE] Console must NOT create kms_database.json when server offline
               (!dbExists) at test_offline_database.cpp:85
```

**Root Cause:**
- Console code has fallback to local database
- Or: Console links kms_database library and initializes it

**Fix:**
1. Remove any fallback database initialization
2. Verify CMakeLists.txt: console does NOT link `kms_database`
3. Ensure console only uses HTTP API via KmsApiClient

### Scenario 2: Offline Detection Fails

**Failure Symptom:**
```
[TEST FAILURE] isServerOnline() must return false when server unreachable
               (!isOnline) at test_offline_database.cpp:56
```

**Root Cause:**
- KmsApiClient not properly tracking connection state
- Timeout not implemented
- No error handling in HTTP client

**Fix:**
1. Verify KmsApiClient implements isServerOnline() correctly
2. Ensure connection failures set offline state
3. Verify GUI_OFFLINE_STATE.md patterns implemented

### Scenario 3: API Crashes Instead of Failing

**Failure Symptom:**
```
[WARNING] Exception thrown: std::runtime_error at test_offline_database.cpp:120
[TEST FAILURE] loginUser() doesn't crash when offline
```

**Root Cause:**
- API methods throw exceptions on connection errors
- No try-catch for socket operations
- Unhandled network errors propagate

**Fix:**
1. Add exception handling in API methods
2. Return empty/error responses instead of throwing
3. Verify graceful error handling in KmsApiClient

---

## Phase Completion Criteria

**PHASE I: Verify No Local Database Created When Server Offline** is complete when:

1. ✓ Created test_offline_database.cpp with 7 comprehensive tests
2. ✓ Tests added to CMakeLists.txt and test_main.cpp
3. ✓ All tests pass (CRITICAL: testNoLocalDatabaseOnOffline)
4. ✓ Offline detection verified (isServerOnline, getLastConnectionError)
5. ✓ Graceful error handling verified (no crashes)
6. ✓ Database separation verified (paths differ, console ≠ database)
7. ✓ Documentation complete
8. ✓ No local database files created during any test

## Related Phases

- **PHASE B:** Console separation and architecture
- **PHASE H:** API paths testing (confirms HTTP-only)
- **PHASE M:** Full build and test suite (includes these tests)

## Files Modified

- `tests/integration/test_offline_database.cpp` (new)
- `tests/unit/test_main.cpp` (added test call)
- `tests/CMakeLists.txt` (added new test file)
- `OFFLINE_DATABASE_PREVENTION.md` (this file)

