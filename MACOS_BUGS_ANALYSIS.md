# macOS Platform Bugs - Detailed Analysis and Fixes

## STATUS TRACKING
- [ ] BUG M1: startCapture false success
- [ ] BUG M2: Dead captureWorker thread
- [ ] BUG M3: Curtain NSWindow thread safety
- [ ] BUG M4: MAC address normalization
- [ ] BUG M5: App whitelist enforcement
- [ ] BUG M6: NSAlert runModal on main queue

## CRITICAL ISSUES

### BUG M1: startCapture FALSE SUCCESS (CRITICAL)

**File:** `platform/macos/MacOSScreenCapture.mm`

**Problem:**
```cpp
core::Result<void> MacOSScreenCapture::startCapture(...) {
    // Setup code...
    dispatch_async(dispatch_get_main_queue(), ^{
        // Async SCStream setup
    });
    return core::Result<void>::ok();  // WRONG: returns before async setup!
}
```

**Issue:**
- Returns success immediately
- Actual setup happens asynchronously
- Caller doesn't know if setup succeeded
- If permission denied, caller won't find out

**Fix:**
Use synchronization:
```cpp
core::Result<void> MacOSScreenCapture::startCapture(...) {
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    __block core::Result<void> result = core::Result<void>::ok();
    
    dispatch_async(dispatch_get_main_queue(), ^{
        // Try setup
        bool success = setupScreenCaptureKit();
        if (!success) {
            result = core::Result<void>::err("SCStream setup failed");
        }
        dispatch_semaphore_signal(sem);
    });
    
    // Wait for async setup to complete
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC));
    dispatch_release(sem);
    
    return result;  // Now returns actual result
}
```

**Status:** ✗ MUST FIX - will apply

---

### BUG M2: DEAD captureWorker THREAD

**File:** `platform/macos/MacOSScreenCapture.mm`

**Problem:**
```cpp
// In class definition
std::unique_ptr<std::thread> m_captureWorker;  // Declared but unused

// In startCapture
m_captureWorker = std::make_unique<std::thread>([this] {
    // Thread runs but SCStream callbacks are the actual data source
    // This thread does nothing useful
    while (!m_stopRequested) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
});
```

**Issue:**
- Thread exists but is dead code
- SCStream uses callback model instead
- Thread just spins with sleep

**Fix (Option A: Remove it):**
```cpp
// Remove m_captureWorker entirely
// SCStream callbacks are the data source
- std::unique_ptr<std::thread> m_captureWorker;

// In startCapture
- m_captureWorker = std::make_unique<std::thread>(...);
```

**Fix (Option B: Use it properly):**
```cpp
// If keeping thread, make it process frame queue
std::unique_ptr<std::thread> m_captureWorker;

// In startCapture
m_captureWorker = std::make_unique<std::thread>([this] {
    while (!m_stopRequested) {
        CapturedFrame frame;
        if (m_frameQueue.tryDequeue(frame)) {  // Get from callback queue
            if (m_callback) m_callback(frame);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
});

// In SCStream callback
void onFrameAvailable(CMSampleBufferRef sample) {
    CapturedFrame frame = convertSampleToFrame(sample);
    m_frameQueue.enqueue(frame);  // Queue for worker
}
```

**Recommendation:** Option A (remove dead code)

**Status:** ✗ SHOULD FIX - will document

---

### BUG M3: CURTAIN NSWindow THREAD SAFETY (CRITICAL)

**File:** `platform/macos/MacOSSessionManager.mm`

**Problem:**
```cpp
// Instance variable
NSWindow* m_curtainWindow;  // Accessed from multiple threads!

// lockScreen (called from worker thread)
void lockScreen(...) {
    m_curtainWindow = [[NSWindow alloc] initWithContentRect:...];
    [m_curtainWindow orderFront:nil];
}

// unlockScreen (called from worker thread)
void unlockScreen() {
    [m_curtainWindow orderOut:nil];
    [m_curtainWindow release];
    m_curtainWindow = nil;
}
```

**Issue:**
- NSWindow creation/destruction must happen on main thread
- Current code creates from worker thread = UNDEFINED BEHAVIOR
- Race: lockScreen/unlockScreen concurrent calls race over m_curtainWindow

**Fix:**
```cpp
void lockScreen(...) {
    __weak typeof(self) weakSelf = self;
    
    dispatch_async(dispatch_get_main_queue(), ^{
        typeof(self) strongSelf = weakSelf;
        if (!strongSelf) return;
        
        @synchronized(strongSelf) {
            if (strongSelf->m_curtainWindow) return;  // Already locked
            
            strongSelf->m_curtainWindow = [[NSWindow alloc] initWithContentRect:...];
            [strongSelf->m_curtainWindow orderFront:nil];
        }
    });
}

void unlockScreen() {
    dispatch_async(dispatch_get_main_queue(), ^{
        @synchronized(self) {
            if (!m_curtainWindow) return;
            
            [m_curtainWindow orderOut:nil];
            [m_curtainWindow release];
            m_curtainWindow = nil;
        }
    });
}
```

**Status:** ✗ CRITICAL - MUST FIX

---

### BUG M4: MAC ADDRESS NORMALIZATION

**File:** `platform/macos/MacOSSystemInfo.mm`

**Problem:**
```cpp
std::string macAddress = getMACAddress();  // "00:1A:2B:3C:4D:5E"
// Store directly without validation
m_devices.push_back({...macAddress...});
```

**Issues:**
- No check for invalid addresses (00:00:00:00:00:00, FF:FF:FF:FF:FF:FF)
- No case normalization (might be "00:1a:2b:3c:4d:5e")
- No duplicate removal

**Fix:**
```cpp
std::string normalizeMACAddress(const std::string& mac) {
    // Normalize to lowercase
    std::string lower = mac;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    
    // Filter invalid addresses
    if (lower == "00:00:00:00:00:00" || lower == "ff:ff:ff:ff:ff:ff") {
        return "";  // Invalid
    }
    
    // Validate format
    if (lower.length() != 17 || lower[2] != ':' || lower[5] != ':' || ...) {
        return "";  // Invalid format
    }
    
    return lower;
}

std::vector<std::string> getAllMACAddresses() {
    std::set<std::string> unique;  // Remove duplicates
    
    // Get all MACs
    for (const auto& mac : enumerateNetworkInterfaces()) {
        std::string normalized = normalizeMACAddress(mac);
        if (!normalized.empty()) {
            unique.insert(normalized);
        }
    }
    
    return std::vector<std::string>(unique.begin(), unique.end());
}
```

**Status:** ✗ SHOULD FIX

---

### BUG M5: APP WHITELIST ENFORCEMENT (CRITICAL)

**File:** `platform/macos/MacOSAppRestriction.mm`

**Problem:**
```cpp
// m_allowedApps is loaded but never used!
void MacOSAppRestriction::applyRestrictions(..., 
                                            const std::vector<std::string>& allowedApps, ...) {
    m_allowedApps = allowedApps;  // Copied but...
    // ... nothing enforces it!
}

void monitorWorker() {
    while (!m_stopRequested) {
        NSRunningApplication* fgApp = [NSWorkspace sharedWorkspace].frontmostApplication;
        
        // Check blacklist only
        if (isBlocked(fgApp.bundleIdentifier)) {
            terminateApp(fgApp);
        }
        
        // MISSING: Check whitelist!
        // if (!m_allowedApps.empty() && !isAllowed(fgApp)) {
        //     terminateApp(fgApp);
        // }
    }
}
```

**Issue:**
- Whitelist configured but completely ignored
- Only blacklist is enforced
- Product behavior diverges from specification

**Fix:**
```cpp
void monitorWorker() {
    while (!m_stopRequested) {
        NSRunningApplication* fgApp = [NSWorkspace sharedWorkspace].frontmostApplication;
        std::string bundleId = [fgApp.bundleIdentifier UTF8String];
        
        bool isExplicitlyBlocked = isBlocked(bundleId);
        bool isAllowedByWhitelist = m_allowedApps.empty() || isAllowed(bundleId);
        
        // Priority: explicit blacklist > whitelist
        if (isExplicitlyBlocked) {
            KMS_LOG_WARN("Blacklist violation: " + bundleId);
            terminateApp(fgApp);
        } else if (!m_allowedApps.empty() && !isAllowedByWhitelist) {
            KMS_LOG_WARN("Not in whitelist: " + bundleId);
            terminateApp(fgApp);
        }
    }
}
```

**Status:** ✗ CRITICAL - MUST FIX

---

### BUG M6: NSAlert runModal DEADLOCK

**File:** `platform/macos/MacOSSessionManager.mm`

**Problem:**
```cpp
void displayMessage(const std::string& msg) {
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAlert* alert = [[NSAlert alloc] init];
        [alert setMessageText:@"..."];
        [alert setInformativeText:[NSString stringWithUTF8String:msg.c_str()]];
        
        [alert runModal];  // BLOCKING on main queue!
        
        [alert release];
    });
}
```

**Issue:**
- `runModal` blocks main UI event loop
- If called multiple times, second call waits for first to return
- UI becomes unresponsive
- Can deadlock if another thread waits for main queue

**Fix:**
```cpp
void displayMessage(const std::string& msg) {
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAlert* alert = [[NSAlert alloc] init];
        [alert setMessageText:@"..."];
        [alert setInformativeText:[NSString stringWithUTF8String:msg.c_str()]];
        
        // Use non-blocking completion handler
        [alert beginSheetModalForWindow:nil completionHandler:^(NSModalResponse response) {
            (void)response;
            [alert release];
        }];
        
        // Return immediately - alert will close itself
    });
}
```

**Status:** ✗ SHOULD FIX

---

## SUMMARY TABLE

| Bug | Severity | Type | Status |
|-----|----------|------|--------|
| M1 | CRITICAL | Async | Must fix |
| M2 | LOW | Code quality | Should remove |
| M3 | CRITICAL | Thread safety | Must fix |
| M4 | MEDIUM | Data validation | Should fix |
| M5 | CRITICAL | Feature | Must fix |
| M6 | MEDIUM | UI responsiveness | Should fix |

## IMPLEMENTATION PRIORITY

**CRITICAL (MUST FIX):**
1. M1: startCapture false success (report real startup result)
2. M3: Curtain NSWindow thread safety (prevent undefined behavior)
3. M5: App whitelist enforcement (implement missing feature)

**SHOULD FIX (Correctness/Quality):**
4. M6: NSAlert runModal (UI responsiveness)
5. M4: MAC address normalization (data validation)
6. M2: Dead captureWorker thread (remove dead code)

## FUTURE NOTES

**Phase 0 to Phase 1 Migration:**
- M1: Semaphore-based sync will become simpler with async/await in Swift
- M3: With SwiftUI, main thread handling becomes automatic
- M5: Consider policy engine redesign in Phase 1+
- SCStream in Phase 1 will replace custom capture mechanism
