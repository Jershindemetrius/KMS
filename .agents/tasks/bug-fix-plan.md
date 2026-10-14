# KMS Platform Bug Fix Implementation Plan

## Overview
This plan addresses 12 bugs across the KMS platform, focusing on critical integer overflow, screen sharing vulnerabilities, and memory/resource management issues. All bugs are in screen sharing and device management subsystems.

**Build Status**: CMake build directory exists at `c:\Karunya\KITS\KMS\out\build\x64-release`. Configuration is complete.

---

## CRITICAL BUGS

### BUG-001: Integer Overflow in Frame Buffer Size Calculation
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (lines 914-924)

**Current Issue**: Frame size multiplication `width * height * 4` lacks overflow protection. Input validation at line 925 rejects dimensions independently but does not protect the multiply itself.

**Fix Required**: 
1. After validating width and height independently (lines 925-927), add safe int64_t multiplication before storing the frame
2. In `updateScreenFrame()`, after BMP check at line 937, add: 
   - `int64_t safe_w = static_cast<int64_t>(width);`
   - `int64_t safe_h = static_cast<int64_t>(height);`
   - `if (safe_w * safe_h > 256 * 1024 * 1024 / 4) return core::Result<void>::err("Frame size exceeds 256MB");`

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (updateScreenFrame method, lines 914-940)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-002: Missing QOI Dimension Re-validation After Decode
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (lines 3216-3235)

**Current Issue**: After `decodeQoi()` returns at line 3231, `qoiW` and `qoiH` are assigned to `w` and `h` without re-validation. A malicious QOI file could decode to dimensions that exceed server limits (7680×4320).

**Fix Required**:
1. After line 3231 (`frameData = std::move(decoded);`), add validation:
   ```cpp
   if (qoiW <= 0 || qoiW > 7680 || qoiH <= 0 || qoiH > 4320) {
       return HttpResponse::error(400, "Invalid QOI dimensions after decode");
   }
   ```
2. Insert this check before `w = qoiW; h = qoiH;` (lines 3234-3235)

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (ingestScreenHandler lambda, lines 3216-3240)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-003: Frame Alias Eviction O(n) Race Condition with Reverse Index
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` and header

**Current Issue**: Lines 957-978 evict alias mappings by scanning `m_frameAliasMap` for each evicted frame, creating O(n²) behavior and a TOCTOU race: an alias can be added concurrently while eviction scans.

**Fix Required**:
1. **Header Change** (`DeviceRegistryService.hpp`): Add new member in private section after line 99 (`m_frameAliasTimestamp`):
   ```cpp
   std::map<core::DeviceId, std::set<std::string>> m_deviceIdToAliases;  // deviceId -> set of aliases
   ```

2. **Populate reverse index** in `updateScreenFrame()`:
   - When setting `m_screenFrames[canonicalId]` at line 945, register all known aliases for this device
   - Find device record from `m_devices` and extract all aliases (hostname, currentIpAddress, MAC)
   - Add each to `m_deviceIdToAliases[canonicalId]`

3. **Use reverse index during eviction** (lines 957-978):
   - Replace the nested loop that scans `m_frameAliasMap` with: `auto it_dev_aliases = m_deviceIdToAliases.find(evictedId);`
   - If found, iterate only the aliases in that set and erase them from both maps: O(log n)

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.hpp` (add member)
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (updateScreenFrame method, lines 930-980)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-004: Missing Cross-Class Screen Access Enforcement
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (lines 3273-3295 in serveScreenFrame lambda)

**Current Issue**: After `authorizeStreamAccess()` passes at line 3282, there is no per-role scope check. A Faculty from one class can access any device; a Student can access any online device.

**Fix Required**:
1. After line 3283 (`if (!authRes.isOk()) { ... }`), add enforcement before serving the frame:
   ```cpp
   // Role-based scope enforcement
   if (authUser->role == core::UserRole::Faculty) {
       // Faculty: verify device is in their class roster
       auto classOpt = db::DatabaseManager::instance().getClassByTeacher(authUser->userId);
       if (classOpt && !classOpt->deviceRoster.empty()) {
           bool inRoster = false;
           for (const auto& classDevId : classOpt->deviceRoster) {
               if (classDevId == devOpt->deviceId) {
                   inRoster = true;
                   break;
               }
           }
           if (!inRoster) {
               return HttpResponse::error(403, "Faculty device access denied: device not in class roster");
           }
       }
   } else if (authUser->role == core::UserRole::Student) {
       // Student: verify they own or are assigned this device
       if (devOpt->currentUserId != authUser->userId && devOpt->assignedUserId != authUser->userId) {
           return HttpResponse::error(403, "Student device access denied: device not assigned to you");
       }
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (serveScreenFrame lambda, lines 3270-3290)

**CMake Target**: `kms-server`

**Note**: Assumes `getClassByTeacher()` exists in DatabaseManager. If not, substitute with the appropriate roster lookup.

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

## HIGH PRIORITY BUGS

### BUG-005: Alias Timestamp TTL Race Condition - Two Separate Loops
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (lines 972-1005)

**Current Issue**: Lines 976-984 prune expired aliases; lines 1000-1015 cap alias count. These are separate loops holding the lock, creating a window where both constraints can be violated concurrently.

**Fix Required**:
1. Combine TTL pruning and cap enforcement into a single atomic loop
2. Replace lines 976-1015 with:
   ```cpp
   // Prune expired aliases AND enforce cap in single atomic pass
   for (auto it = m_frameAliasTimestamp.begin(); it != m_frameAliasTimestamp.end(); ) {
       if (nowMs - it->second > 60000) {
           // Expired by TTL
           m_frameAliasMap.erase(it->first);
           it = m_frameAliasTimestamp.erase(it);
       } else {
           ++it;
       }
   }
   
   // Now enforce cap (aliases already pruned)
   while (m_frameAliasMap.size() > 100) {
       auto oldest = m_frameAliasTimestamp.begin();
       for (auto it = m_frameAliasTimestamp.begin(); it != m_frameAliasTimestamp.end(); ++it) {
           if (it->second < oldest->second) {
               oldest = it;
           }
       }
       if (oldest != m_frameAliasTimestamp.end()) {
           m_frameAliasMap.erase(oldest->first);
           m_frameAliasTimestamp.erase(oldest);
       } else {
           break;
       }
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (updateScreenFrame method, lines 972-1015)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-006: Missing OOM Error Handling After QOI Encoding
**File**: `c:\Karunya\KITS\KMS\apps\kms-agent\services\AgentConnectionManager.cpp` (frameUploadLoop area)

**Current Issue**: When `encodeQoi()` returns an empty vector, it is unclear whether this is OOM or a corrupt frame. Large frames (100MB+) may fail to encode and are retried indefinitely, exhausting memory.

**Fix Required**:
1. Locate `frameUploadLoop()` method (search for QOI encoding call)
2. After `auto encoded = encodeQoi(...);`, add:
   ```cpp
   if (encoded.empty()) {
       if (frame.data.size() > 100 * 1024 * 1024) {
           KMS_LOG_ERROR("QOI encoding failed (likely OOM): frame size " + std::to_string(frame.data.size()) + " bytes");
           if (++frameRetries > 3) {
               KMS_LOG_ERROR("Frame dropped after 3 OOM retries");
               frameRetries = 0;
               continue; // Skip this frame
           }
           std::this_thread::sleep_for(std::chrono::milliseconds(500));
           continue; // Retry with backoff
       } else {
           KMS_LOG_ERROR("QOI encoding failed: corrupt frame, skipping");
           continue;
       }
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-agent\services\AgentConnectionManager.cpp` (frameUploadLoop method)

**CMake Target**: `kms-agent`

**Note**: Requires search of file to locate exact frameUploadLoop implementation and QOI encoding call.

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-agent` and confirm compilation succeeds.

---

### BUG-007: BMP Decoder Missing Buffer Bounds Checking
**File**: `c:\Karunya\KITS\KMS\apps\kms-console\gui\NativeDesktopApp.cpp` (decodeFrameBgra function, lines 3947-3967)

**Current Issue**: BMP validation at lines 3947-3960 does not check:
- Payload minimum size (54 bytes minimum for BMP header)
- Signature bytes 'B' and 'M' explicitly
- Width/height from header match expected limits (7680×4320)
- Buffer size vs. dimensions match

**Fix Required**:
1. Replace BMP validation block (lines 3947-3960) with:
   ```cpp
   if (data.size() >= 54 && data[0] == 'B' && data[1] == 'M') {
       // Validate BMP signature
       if (data[0] != 'B' || data[1] != 'M') {
           return false; // Not BMP
       }
       
       // Extract width (offset 18) and height (offset 22) as little-endian int32
       int32_t bw = 0, bh = 0;
       std::memcpy(&bw, data.data() + 18, 4);
       std::memcpy(&bh, data.data() + 22, 4);
       
       // Validate dimensions
       if (bw <= 0 || bw > 7680 || bh == 0 || abs(bh) > 4320) {
           return false; // Out of bounds
       }
       
       // Extract bits per pixel (offset 28)
       uint16_t bpp = 0;
       std::memcpy(&bpp, data.data() + 28, 2);
       if (bpp != 32) {
           return false; // Only 32-bit BGRA supported
       }
       
       // Extract pixel data offset (offset 10)
       uint32_t off = 0;
       std::memcpy(&off, data.data() + 10, 4);
       if (off < 54 || off >= data.size()) {
           return false; // Invalid offset
       }
       
       // Validate buffer size: offset + (|height| * width * 4)
       int ah = (bh < 0) ? -bh : bh;
       uint64_t need = static_cast<uint64_t>(off) + static_cast<uint64_t>(bw) * static_cast<uint64_t>(ah) * 4u;
       if (need > data.size()) {
           return false; // Buffer too small
       }
       
       // Decode passes all checks
       outBgra.resize(static_cast<size_t>(bw) * static_cast<size_t>(ah) * 4);
       const uint8_t* src = data.data() + off;
       size_t stride = static_cast<size_t>(bw) * 4;
       for (int y = 0; y < ah; ++y) {
           int srcY = (bh < 0) ? y : (ah - 1 - y);
           std::memcpy(outBgra.data() + static_cast<size_t>(y) * stride, 
                       src + static_cast<size_t>(srcY) * stride, stride);
       }
       outW = bw;
       outH = ah;
       return true;
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-console\gui\NativeDesktopApp.cpp` (decodeFrameBgra function, lines 3947-3970)

**CMake Target**: `kms-console`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-console` and confirm compilation succeeds.

---

## MEDIUM PRIORITY BUGS

### BUG-008: Unbounded HTTP Worker Thread Accumulation
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\http\HttpServer.cpp` (worker spawn, lines 320-350)

**Current Issue**: Lines 322-340 spawn a new worker thread without checking `m_clientWorkers.size()`. Only `m_activeClients` atomic counter is capped, but cleanup is asynchronous, allowing unbounded `m_clientWorkers` vector growth.

**Fix Required**:
1. After capacity check at line 309 (after `capacityAcquired` is confirmed true), add:
   ```cpp
   // Periodic cleanup of finished workers (every 10 connections)
   static std::atomic<int> connectionCount(0);
   if (++connectionCount % 10 == 0) {
       cleanupFinishedWorkers(); // Call existing cleanup lambda
   }
   
   // Watermark check: reject if worker queue is backing up beyond capacity
   size_t workerCount = 0;
   {
       std::lock_guard<std::mutex> lock(m_clientMutex);
       workerCount = m_clientWorkers.size();
   }
   if (workerCount > static_cast<size_t>(core::constants::MAX_CONCURRENT_HTTP_CLIENTS) * 1.5) {
       if (m_enableTls) {
           KMS_LOG_WARN("Worker queue oversubscribed (" + std::to_string(workerCount) + "); closing");
           m_activeClients--;
           CLOSE_SOCK(clientSock);
           continue;
       }
       const char* overloadResp = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n\r\n";
       send(clientSock, overloadResp, static_cast<int>(strlen(overloadResp)), 0);
       m_activeClients--;
       CLOSE_SOCK(clientSock);
       continue;
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\http\HttpServer.cpp` (serverLoop method, lines 300-345)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-009: Session Token Expiry Uses system_clock (Vulnerable to Clock Skew)
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\AuthService.cpp` (lines 377, 414-429)

**Current Issue**: Session tokens use `std::chrono::system_clock` for expiry calculation (lines 377, 414-429). System clock can be adjusted backward, allowing expired tokens to become valid.

**Fix Required**:
1. Replace `system_clock` with `steady_clock` for expiry tracking (internal only; timestamps can still use system_clock for display):
   - Line 377: Change `nowTime + std::chrono::minutes(expiryMin)` to use `steady_clock::now() + chrono::minutes(expiryMin)` stored as offset
   - Line 414-415: Change expiry check to use `steady_clock`
   - Line 424: Change max expiry calculation to use `steady_clock`
   - Line 425: Change candidate calculation to use `steady_clock`
   
2. Update `ActiveSession` struct (in header) to store expiry as `steady_clock::time_point` instead of the current representation:
   ```cpp
   std::chrono::steady_clock::time_point expiresAt;  // Use steady_clock, immune to clock skew
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\AuthService.cpp` (login and refreshToken methods, lines 254-432)
- `c:\Karunya\KITS\KMS\apps\kms-server\services\AuthService.hpp` (ActiveSession struct, update expiresAt member)
- May need changes in other files that reference `expiresAt` (search for all uses)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-010: Missing Content-Type Validation in ingestScreenHandler
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (lines 3210-3230)

**Current Issue**: `ingestScreenHandler` does not validate the `Content-Type` header. Arbitrary payloads are accepted and guessed as QOI/BMP/raw, risking format confusion.

**Fix Required**:
1. At the start of `ingestScreenHandler` (before line 3220), add:
   ```cpp
   // Validate Content-Type header
   std::string contentType = req.getHeader("content-type");
   if (!contentType.empty()) {
       // Extract media type (before semicolon/charset)
       size_t semiPos = contentType.find(';');
       if (semiPos != std::string::npos) {
           contentType = contentType.substr(0, semiPos);
       }
       // Trim whitespace
       contentType.erase(0, contentType.find_first_not_of(" \t"));
       contentType.erase(contentType.find_last_not_of(" \t") + 1);
       
       // Allow only specific types
       static const std::set<std::string> kAllowedTypes = {
           "application/octet-stream", "image/bmp", "image/qoi"
       };
       if (kAllowedTypes.find(contentType) == kAllowedTypes.end()) {
           return HttpResponse::error(415, "Unsupported Content-Type: " + contentType);
       }
   }
   // If missing, treat as application/octet-stream (legacy compatibility)
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\api\ApiController.cpp` (ingestScreenHandler lambda, lines 3205-3215)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

## LOW PRIORITY BUGS

### BUG-011: Frame Alias Cap Bypass via Heartbeat Race
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (updateHeartbeat area and other alias-add paths)

**Current Issue**: The 100-alias cap (enforced in `updateScreenFrame` at lines 1000-1015) is only checked in one update path. `updateHeartbeat()` can add aliases without enforcing the cap, bypassing the limit.

**Fix Required**:
1. Extract the alias cap enforcement into a private helper method:
   ```cpp
   void DeviceRegistryService::enforceAliasCap() {
       while (m_frameAliasMap.size() > 100) {
           auto oldest = m_frameAliasTimestamp.begin();
           for (auto it = m_frameAliasTimestamp.begin(); it != m_frameAliasTimestamp.end(); ++it) {
               if (it->second < oldest->second) {
                   oldest = it;
               }
           }
           if (oldest != m_frameAliasTimestamp.end()) {
               m_frameAliasMap.erase(oldest->first);
               m_frameAliasTimestamp.erase(oldest);
           } else {
               break;
           }
       }
   }
   ```

2. Call `enforceAliasCap()` after every place aliases are added (currently only in `updateScreenFrame`). Search for all places where `m_frameAliasMap` or `m_frameAliasTimestamp` are modified and add the call.

3. Specifically in `updateHeartbeat()` (around line 610), after updating IP/hostname, call `enforceAliasCap()`.

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (add helper, call in all alias-add locations)
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.hpp` (add private method declaration)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

### BUG-012: Command Outcome Log Unbounded Per-Device Growth
**File**: `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (queueCommand area, lines 1100-1135)

**Current Issue**: `m_commandOutcomes` map has a global 2000-entry cap (line 1129-1132), but per-device command queues can grow unbounded, causing memory exhaustion if one device generates many commands.

**Fix Required**:
1. **Header change** (`DeviceRegistryService.hpp`): Add tracking map after line 99:
   ```cpp
   std::map<core::DeviceId, std::deque<std::string>> m_deviceCommandIds;  // deviceId -> deque of commandIds (cap 100 per device)
   ```

2. **In queueCommand()** (lines 1100-1135), replace the global-only cap with per-device + global:
   ```cpp
   void DeviceRegistryService::queueCommand(const core::DeviceId& deviceId, const DeviceCommand& cmd) {
       std::lock_guard<std::mutex> lock(m_mutex);
       auto& q = m_pendingCommands[deviceId];
       for (const auto& existing : q) {
           if (existing.commandId == cmd.commandId) return;
       }
       q.push_back(cmd);
       constexpr size_t kMaxPendingPerDevice = 200;
       if (q.size() > kMaxPendingPerDevice) {
           q.erase(q.begin(), q.begin() + (q.size() - kMaxPendingPerDevice));
       }
       
       CommandOutcome oc;
       oc.commandId = cmd.commandId;
       oc.action = cmd.action;
       oc.targetDeviceId = deviceId;
       oc.status = "QUEUED";
       oc.updatedMs = cmd.timestampMs;
       m_commandOutcomes[cmd.commandId] = oc;
       
       // Track per-device outcome IDs for targeted eviction
       auto& deviceCmdIds = m_deviceCommandIds[deviceId];
       deviceCmdIds.push_back(cmd.commandId);
       
       // Per-device cap: keep only 100 most recent outcomes for this device
       constexpr size_t kMaxOutcomesPerDevice = 100;
       while (deviceCmdIds.size() > kMaxOutcomesPerDevice) {
           std::string oldId = deviceCmdIds.front();
           deviceCmdIds.pop_front();
           m_commandOutcomes.erase(oldId);
       }
       
       // Global cap: keep only 1000 total outcomes across all devices
       constexpr size_t kMaxGlobalOutcomes = 1000;
       while (m_commandOutcomes.size() > kMaxGlobalOutcomes) {
           m_commandOutcomes.erase(m_commandOutcomes.begin());
       }
   }
   ```

**Files to Modify**: 
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.hpp` (add member)
- `c:\Karunya\KITS\KMS\apps\kms-server\services\DeviceRegistryService.cpp` (queueCommand method, lines 1100-1135)

**CMake Target**: `kms-server`

**Verify**: `cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --target kms-server` and confirm compilation succeeds.

---

## Verification Procedure (Full Build)

After all fixes are applied, run the following command to ensure the entire platform rebuilds successfully:

```powershell
cmake --build c:\Karunya\KITS\KMS\out\build\x64-release --config Release
```

If the build exists, you may also run tests (if configured):

```powershell
ctest --test-dir c:\Karunya\KITS\KMS\out\build\x64-release --output-on-failure
```

---

## Implementation Dependencies

- **BUG-001** → No dependencies
- **BUG-002** → No dependencies
- **BUG-003** → Adds new header member (must compile before use in same file)
- **BUG-004** → Requires DatabaseManager::getClassByTeacher() or equivalent; if missing, adjust to use available roster lookup
- **BUG-005** → No dependencies (depends on BUG-003 changes being in place first, but can be done in sequence)
- **BUG-006** → Requires locating frameUploadLoop in AgentConnectionManager (search needed)
- **BUG-007** → No dependencies
- **BUG-008** → No dependencies
- **BUG-009** → Updates ActiveSession struct; may cascade to multiple files using expiresAt
- **BUG-010** → No dependencies
- **BUG-011** → Depends on enforceAliasCap helper being portable
- **BUG-012** → Adds new header member (must compile before use)

---

## Summary

All 12 bugs are localized to 5 source files and 2 header files:
- **kms-server**: 9 bugs (BUG-001 through BUG-005, BUG-008 through BUG-010, BUG-011 through BUG-012)
- **kms-agent**: 1 bug (BUG-006)
- **kms-console**: 1 bug (BUG-007)
- **Unaffected**: kms-database, kms-core, utilities

**Total estimated effort**: 4–6 hours for implementation and verification (assuming AgentConnectionManager frameUploadLoop location is found quickly).

