# KMS Architecture Audit Report - GUI Service Coupling

## Executive Summary

The current KMS GUI implementations (Windows and Linux) in `apps/kms-server/gui/` directly call server service singletons:
- `DeviceRegistryService::instance()`
- `AuthService::instance()`
- `SessionCoordinatorService::instance()`
- `AuditService::instance()`
- `BulkImportService::instance()`

This violates the architectural requirement that **the console must be a pure API client with no direct server service access**.

## Current State (VIOLATION)

**GUI files affected:**
- `/apps/kms-server/gui/NativeDesktopApp.cpp` (Windows) - 50+ direct service calls
- `/apps/kms-server/gui/LinuxNativeApp.cpp` (Linux) - 70+ direct service calls
- `/apps/kms-server/gui/NativeDesktopApp_mac.mm` (macOS) - Partial implementation

**Problem:** These GUIs are compiled into `kms-server` executable and can only run on the server machine where the database exists. They cannot be used as a remote console.

## Target State (REQUIRED)

**Architecture:**
```
kms-server (headless)
  -> HTTP API (port 8080)
  -> services -> database

kms-console (client)
  -> KmsApiClient (HTTP client)
  -> HTTP API <- kms-server
```

**Requirement:** All GUI data fetching and operations must go through `KmsApiClient`:
- `fetchUsers()` instead of `AuthService::instance().getUsers()`
- `fetchDevices()` instead of `DeviceRegistryService::instance().getAllDevices()`
- `fetchSessions()` instead of `SessionCoordinatorService::instance().getAllClasses()`
- `fetchAuditEvents()` instead of `AuditService::instance().getRecentEvents()`

## Detailed Service Call Analysis

### Windows GUI (NativeDesktopApp.cpp)

**Auth Service Calls (7 locations):**
- Line 705: `AuthService::instance().getUsersByRole(Faculty)`
- Line 729: `AuthService::instance().getUsersByRole(Student)`
- Line 1176: `AuthService::instance().getUsersByRole(Faculty)`
- Line 1253: `AuthService::instance().getUsersByRole(Student)`
- Line 2467: `AuthService::instance().getUserByEmail()`
- Line 2508: `AuthService::instance().getUserByEmail()`
- Line 2814: `AuthService::instance().createUser()`
- Line 2996: `AuthService::instance().createUser()`
- Line 3327: `AuthService::instance().getUserById()`
- Line 3394: `AuthService::instance().updateUser()`
- Line 3411: `AuthService::instance().getUserById()`
- Line 3421: `AuthService::instance().deleteUser()`
- Line 3434: `AuthService::instance().getUserById()`
- Line 3514: `AuthService::instance().updateUser()`
- Line 3531: `AuthService::instance().getUserById()`
- Line 3541: `AuthService::instance().deleteUser()`
- Line 3312: `AuthService::instance().assignStudentToClass()`

**Device Registry Service Calls (4 locations):**
- Line 1771: `DeviceRegistryService::instance().getLatestScreenFrame()`
- Line 2177: `DeviceRegistryService::instance().getLatestScreenFrame()`
- Line 3007: `DeviceRegistryService::instance().registerOrUpdateDevice()`

**Session Coordinator Service Calls (5 locations):**
- Line 757: `SessionCoordinatorService::instance().getAllClasses()`
- Line 1133: `SessionCoordinatorService::instance().getAllClasses()`
- Line 1335: `SessionCoordinatorService::instance().getAllClasses()`
- Line 1878: `SessionCoordinatorService::instance().getAllClasses()`
- Line 2351: `SessionCoordinatorService::instance().getAllClasses()`
- Line 3190: `SessionCoordinatorService::instance().createClass()`
- Line 3238: `SessionCoordinatorService::instance().getAllClasses()`
- Line 3252: `SessionCoordinatorService::instance().assignFacultyToClass()`
- Line 3295: `SessionCoordinatorService::instance().getAllClasses()`
- Line 3311: `SessionCoordinatorService::instance().assignStudentToClass()`

**Audit Service Calls (1 location):**
- Line 492: `AuditService::instance().recordEvent()` (in performLogout)
- Line 1493: `AuditService::instance().getRecentEvents()`

**Bulk Import Service Calls (2 locations):**
- Line 2907: `BulkImportService::instance().importFacultyCsvFile()`
- Line 3100: `BulkImportService::instance().importStudentCsvFile()`

### Linux GUI (LinuxNativeApp.cpp)

**DeviceRegistryService calls:**
- Line 370: `getLatestScreenFrame()`
- Line 454: `getAllDevices()`
- Line 1232: `setDeviceStatus()`
- Line 1316: `setDeviceStatus()` (loop)
- Line 1328: `setDeviceStatus()` (loop)
- Line 1389: `setDeviceStatus()`
- Line 1425: `setDeviceStatus()` (loop)
- Line 1433: `setDeviceStatus()` (loop)

**AuthService calls:**
- Line 494: `login()`
- Line 718: `getUsersByRole()`
- Line 766: `getUsersByRole()`

**SessionCoordinatorService calls:**
- Line 814: `getAllClasses()`

**AuditService calls:**
- Line 507: `recordEvent()`
- Line 509: `recordEvent()`
- Line 517: `recordEvent()`
- Line 519: `recordEvent()`
- Line 909: `getRecentEvents()`
- Line 1233: `recordEvent()`
- Line 1243: `recordEvent()`
- Line 1252: `recordEvent()`
- Line 1261: `recordEvent()`
- Line 1270: `recordEvent()`
- Line 1318: `recordEvent()`
- Line 1330: `recordEvent()`
- Line 1339: `recordEvent()`
- Line 1347: `recordEvent()`
- Line 1355: `recordEvent()`
- Line 1363: `recordEvent()`
- Line 1371: `recordEvent()`
- Line 1390: `recordEvent()`
- Line 1416: `recordEvent()`
- Line 1440: `recordEvent()`

## Remediation Path

### Phase 1: Documentation (CURRENT)
✓ Identify all violations
✓ Document required API endpoints in KmsApiClient

### Phase 2: API Client Enhancement
- [ ] Expand `KmsApiClient` with methods for all missing endpoints
- [ ] Add real network calls instead of stubs

### Phase 3: GUI Refactoring
- [ ] Move GUI code from `kms-server/gui/` to `kms-console/gui/`
- [ ] Replace all `AuthService::instance()` calls with `KmsApiClient::instance().fetch*()`
- [ ] Replace all `DeviceRegistryService::instance()` calls with `KmsApiClient::instance().fetch*()`
- [ ] Replace all `SessionCoordinatorService::instance()` calls with `KmsApiClient::instance().fetch*()`
- [ ] Replace all `AuditService::instance()` calls with `KmsApiClient::instance().fetch*()`
- [ ] Replace all `BulkImportService::instance()` calls with `KmsApiClient::instance().uploadFile()`

### Phase 4: Testing
- [ ] Console connects to remote server
- [ ] All operations go through HTTP API
- [ ] No direct service access from GUI
- [ ] Multiple consoles can connect to one server

## Next Steps

For stabilization phase:
1. Ensure new features use KmsApiClient only
2. Lock GUI code in kms-console away from server database
3. Document this as a mandatory architecture rule

For Phase 1+:
1. Systematically migrate GUI to API client model
2. Remove embedded GUI from kms-server entirely
3. Make kms-console the only GUI entry point
