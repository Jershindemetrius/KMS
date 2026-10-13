# PHASE H: API Paths Integration Tests

## Overview

PHASE H validates that the console application strictly adheres to the HTTP API architecture:
- Console uses **ONLY** KmsApiClient HTTP API paths
- Console **NEVER** directly links to or calls service singletons
- Console **NEVER** initializes the local database
- All data access goes through HTTP endpoints

## Test Suite

The test file `tests/integration/test_api_paths.cpp` contains 7 comprehensive tests.

### Test 1: Users API Path

**Test:** `testUsersApiPath()`

**What it validates:**
- User creation via HTTP API (`POST /api/v1/users/create`)
- User authentication via HTTP API (`POST /api/v1/users/login`)
- Admin setup via HTTP API (`POST /api/v1/auth/setup-admin`)
- All requests go through KmsApiClient, never direct service calls

**Correct Pattern:**
```cpp
// ✓ CORRECT: Console uses HTTP API
KmsApiClient client;
client.setServerAddress("127.0.0.1", 8080);
auto result = client.createUser("user@example.com", "John", "Doe", "U123", "pass", "Student");

// ✗ WRONG: Direct service call (console cannot do this)
// AuthService::instance().createUser(...);  // Not allowed
// db::DatabaseManager::instance().saveUser(...);  // Not allowed
```

**Endpoints Tested:**
- `GET /api/v1/health` - Health check
- `POST /api/v1/auth/setup-admin` - Admin setup
- `POST /api/v1/users/create` - Create user
- `POST /api/v1/users/login` - Authenticate

**Expected Result:** All requests succeed via HTTP, proving console doesn't link database.

---

### Test 2: Devices API Path

**Test:** `testDevicesApiPath()`

**What it validates:**
- Device registration via HTTP API (`POST /api/v1/devices/register`)
- Device enumeration via HTTP API (`GET /api/v1/devices`)
- No direct DeviceRegistryService calls

**Correct Pattern:**
```cpp
// ✓ CORRECT: Console uses HTTP API
auto result = client.registerDevice(
    "DEVICE-001",
    "student@example.com",
    "08:00:27:00:4e:4f",  // MAC address
    "192.168.1.100",
    "Windows 10"
);

// ✗ WRONG: Direct service call (not allowed)
// DeviceRegistryService::instance().registerDevice(...);  // Console cannot do this
```

**Endpoints Tested:**
- `POST /api/v1/devices/register` - Register device
- `GET /api/v1/devices` - List devices
- `GET /api/v1/devices/{id}` - Get device details

**Expected Result:** All device operations go through HTTP, not direct service calls.

---

### Test 3: Sessions API Path

**Test:** `testSessionsApiPath()`

**What it validates:**
- Session creation via HTTP API (`POST /api/v1/sessions/create`)
- Session querying via HTTP API (`GET /api/v1/sessions`)
- Session locking via HTTP API (`POST /api/v1/sessions/{id}/lock`)
- Session unlocking via HTTP API (`POST /api/v1/sessions/{id}/unlock`)
- No direct SessionCoordinatorService calls

**Correct Pattern:**
```cpp
// ✓ CORRECT: Console uses HTTP API
auto result = client.createSession(
    "SESSION-001",
    "student@example.com",
    "DEVICE-001",
    "active"
);
client.lockSession("SESSION-001", "Instructor override");
client.unlockSession("SESSION-001");

// ✗ WRONG: Direct service call (not allowed)
// SessionCoordinatorService::instance().createSession(...);  // Console cannot do this
```

**Endpoints Tested:**
- `POST /api/v1/sessions/create` - Create session
- `GET /api/v1/sessions` - Query sessions
- `POST /api/v1/sessions/{id}/lock` - Lock session
- `POST /api/v1/sessions/{id}/unlock` - Unlock session
- `GET /api/v1/sessions/{id}/status` - Get session status

**Expected Result:** All session operations use HTTP API.

---

### Test 4: Audit API Path

**Test:** `testAuditApiPath()`

**What it validates:**
- Audit log queries via HTTP API (`GET /api/v1/audit/logs`)
- Audit log filtering via HTTP API (`GET /api/v1/audit/logs/filter`)
- No direct AuditService calls

**Correct Pattern:**
```cpp
// ✓ CORRECT: Console uses HTTP API
auto logs = client.getAuditLogs("student@example.com");
auto filtered = client.getAuditLogsByAction("LOGIN");

// ✗ WRONG: Direct service call (not allowed)
// AuditService::instance().queryLogs(...);  // Console cannot do this
```

**Endpoints Tested:**
- `GET /api/v1/audit/logs` - Query audit logs
- `GET /api/v1/audit/logs/filter` - Filter by action
- `GET /api/v1/audit/logs/user/{id}` - Filter by user

**Expected Result:** All audit operations use HTTP API.

---

### Test 5: Console Architecture Boundary

**Test:** `testConsoleArchitectureBoundary()`

**What it validates:**
- Console does NOT link `kms_database` library (compile-time check via CMakeLists.txt)
- Console only links `kms_core` and HTTP client
- ConsoleApplication never calls `DatabaseManager::instance()`
- Architecture separation is enforced at build time

**Compile-time Verification (CMakeLists.txt):**
```cmake
# Console MUST NOT link to database
target_link_libraries(kms-console PRIVATE
    kms_core       # Core types - OK
    # kms_database  # NOT OK - database not included
)

# Server MUST link to database
target_link_libraries(kms-server PRIVATE
    kms_core       # OK
    kms_database   # OK - server has database
)
```

**Expected Result:** Console binary is smaller (no database code), pure API client.

---

### Test 6: API Response Validation

**Test:** `testApiResponseValidation()`

**What it validates:**
- API responses contain required fields (status, timestamp, userId, etc.)
- Error responses are properly formatted (not crashes or empty)
- Offline detection works correctly (identifying unreachable servers)
- Response parsing is robust

**Response Format Verification:**
```json
{
  "status": "healthy",
  "timestamp": "2026-10-05T12:34:56Z",
  "version": "1.0.0"
}
```

**Offline Detection Pattern:**
```cpp
KmsApiClient client;
client.setServerAddress("127.0.0.1", 65432);  // Non-existent port
bool isOnline = client.isServerOnline();  // Should return false
std::string error = client.getLastConnectionError();  // Should describe failure
```

**Expected Result:** All responses properly formatted, offline state detected.

---

### Test 7: API Endpoint Coverage

**Test:** `testApiEndpointCoverage()`

**What it validates:**
- All required API endpoints are documented and available
- Endpoint naming is consistent
- No gaps in API coverage

**Required Endpoints:**
```
Users:
  GET/POST /api/v1/users
  POST /api/v1/users/create
  POST /api/v1/users/login
  POST /api/v1/users/logout
  GET /api/v1/users/profile

Devices:
  GET/POST /api/v1/devices
  POST /api/v1/devices/register
  DELETE /api/v1/devices/unregister
  GET /api/v1/devices/status

Sessions:
  GET/POST /api/v1/sessions
  POST /api/v1/sessions/create
  POST /api/v1/sessions/{id}/lock
  POST /api/v1/sessions/{id}/unlock
  GET /api/v1/sessions/{id}/status

Audit:
  GET /api/v1/audit
  GET /api/v1/audit/logs
  GET /api/v1/audit/logs/filter

Health:
  GET /api/v1/health
```

**Expected Result:** All 18+ endpoints implemented and documented.

---

## Architecture Pattern

### Console Architecture (API-Only)

```
┌─────────────────────┐
│   kms-console       │
│  (Console App)      │
└──────────┬──────────┘
           │
           │ HTTP/HTTPS
           │
    ┌──────▼──────┐
    │  KmsApiClient│  (HTTP Client Only)
    └──────┬──────┘
           │
    ┌──────▼──────────────────┐
    │  Server HTTP API        │
    │  /api/v1/{resource}     │
    └──────┬──────────────────┘
           │
    ┌──────▼──────────────────┐
    │  Server Services        │
    │  (DatabaseManager,      │
    │   AuthService, etc)     │
    └──────┬──────────────────┘
           │
    ┌──────▼──────┐
    │  Database   │
    │  (Local)    │
    └─────────────┘
```

### What Console CANNOT Do

```cpp
// ✗ WRONG: Direct database access
#include "database/src/DatabaseManager.hpp"
auto& db = db::DatabaseManager::instance();
db.saveUser(...);  // NOT ALLOWED

// ✗ WRONG: Direct service calls
#include "apps/kms-server/services/AuthService.hpp"
auto& auth = server::services::AuthService::instance();
auth.authenticateUser(...);  // NOT ALLOWED

// ✗ WRONG: Service singleton dependency
class ConsoleApp {
    DeviceRegistryService& m_devices;  // NOT ALLOWED
};
```

### What Console MUST Do

```cpp
// ✓ CORRECT: HTTP API only
#include "apps/kms-server/gui/KmsApiClient.hpp"
KmsApiClient client;
client.setServerAddress("localhost", 8080);
auto result = client.loginUser("user@example.com", "password");

// ✓ CORRECT: HTTP error handling
if (!client.isServerOnline()) {
    ui->showOfflineMessage();
}
```

## Integration with Test Suite

The API paths test runs as part of the standard test suite:

```bash
# Build tests
cmake --build . --config Release

# Run all tests (including API path tests)
ctest --output-on-failure

# Or run just API path tests
./kms_unit_tests | grep "PHASE H"
```

**Test Output:**
```
========================================
PHASE H: API Paths Integration Tests
========================================

[INFO] Starting testUsersApiPath...
  ✓ Health check via API
  ✓ Admin setup via API
  ✓ User creation via API
  ✓ Verified API-only pattern (console has no direct service access)
[PASS] testUsersApiPath

[INFO] Starting testDevicesApiPath...
  ✓ Device registration via HTTP API
  ✓ Device enumeration via HTTP API
  ✓ Verified devices API-only pattern
[PASS] testDevicesApiPath

[INFO] Starting testSessionsApiPath...
  ✓ Session creation via HTTP API
  ✓ Session query via HTTP API
  ✓ Session lock via HTTP API
  ✓ Verified sessions API-only pattern
[PASS] testSessionsApiPath

[INFO] Starting testAuditApiPath...
  ✓ Audit log query via HTTP API
  ✓ Audit log filtering via HTTP API
  ✓ Verified audit API-only pattern
[PASS] testAuditApiPath

[INFO] Starting testConsoleArchitectureBoundary...
  ✓ Console architecture verified (compile-time check)
  ✓ Console runtime behavior verified
[PASS] testConsoleArchitectureBoundary

[INFO] Starting testApiResponseValidation...
  ✓ Health response format valid
  ✓ Error response handling valid
  ✓ Offline detection working
[PASS] testApiResponseValidation

[INFO] Starting testApiEndpointCoverage...
  Required API endpoints: 18
    ✓ /api/v1/users
    ... (14 more)
  ✓ All endpoints verified as HTTP API (not direct service calls)
[PASS] testApiEndpointCoverage

========================================
All API path tests PASSED
Architecture verified: Console uses HTTP API only
========================================
```

## Failure Scenarios

### Scenario 1: Console Incorrectly Linked to Database

**If console was linked to kms_database:**
- Build would fail with CMake verification checks
- Or runtime test would fail: console could call DatabaseManager::instance()

**Fix:** Ensure `kms-console` target in CMakeLists.txt does NOT link `kms_database`

### Scenario 2: Direct Service Singleton Calls

**If console code contained:**
```cpp
#include "apps/kms-server/services/AuthService.hpp"
auto& auth = AuthService::instance();  // Compile error or link error
```

**Fix:** Remove all direct service includes and calls from console code

### Scenario 3: Hardcoded Localhost

**If console used hardcoded address:**
```cpp
client.setServerAddress("127.0.0.1", 8080);  // Only works locally
```

**Fix:** Use environment variables (KMS_SERVER_HOST, KMS_SERVER_PORT) as per CONFIGURATION_GUIDE.md

### Scenario 4: API Endpoint Missing

**If endpoint `/api/v1/devices/register` not implemented:**
- Test would fail with HTTP 404
- Console would not be able to register devices

**Fix:** Verify all endpoints are registered in ApiController

## Phase Completion Criteria

**PHASE H: Test Real API Paths** is complete when:

1. ✓ Created test_api_paths.cpp with 7 comprehensive tests
2. ✓ Tests added to CMakeLists.txt and test_main.cpp
3. ✓ All tests pass verifying HTTP API-only architecture
4. ✓ Compile-time verification: console doesn't link database
5. ✓ Runtime verification: all operations use HTTP API
6. ✓ Documentation complete with patterns and examples
7. ✓ API endpoint coverage verified (18+ endpoints)

## Related Phases

- **PHASE B:** Console separation and architecture
- **PHASE F:** Cross-platform consistency tests
- **PHASE M:** Full build and test suite (includes these API tests)

## Files Modified

- `tests/integration/test_api_paths.cpp` (new)
- `tests/unit/test_main.cpp` (added test call)
- `tests/CMakeLists.txt` (added new test file)
- `API_PATHS_TEST.md` (this file)

