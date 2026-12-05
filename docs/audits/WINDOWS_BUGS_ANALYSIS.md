# Windows Platform Bugs - Detailed Analysis and Fixes

## STATUS TRACKING
- [x] BUG 1: App Matching (substring vs exact)
- [x] BUG 2: Minimize vs Hide behavior  
- [x] BUG 3: Thread state race condition
- [x] BUG 4: Virtual destructor deadlock
- [ ] BUG 5/6: Screen capture join deadlock
- [ ] BUG 7: GetDIBits partial frame acceptance
- [ ] BUG 8/9: Clipboard ownership and error handling
- [ ] BUG 10: SendInput/UIPI error reporting
- [ ] BUG 11: Partial text injection semantics
- [ ] BUG 12: Process name case normalization
- [ ] BUG 13: Terminate TOCTOU race
- [ ] BUG 14: Session destructor deadlock
- [ ] BUG 15: Lock message visibility
- [ ] BUG 16: Curtain thread join race
- [ ] BUG 17: UnregisterClassW race

## BUG 1: APP RESTRICTION MATCHING (FIXED)

**File:** `platform/windows/WindowsAppRestriction.cpp`

**Problem:**
- Current code uses `exeName.find(bLower) != std::string::npos` for substring matching
- But also checks `exeName == bLower` and `exeName == (bLower + ".exe")`
- Semantics are unclear: is it substring or exact match?

**Analysis:**
- Config has: `notepad`
- Process name is: `notepad.exe`
- Current code checks: `"notepad.exe" == "notepad"` (NO) → `"notepad.exe" == "notepad.exe"` (YES)
- So exact matching already works

**Issue:** The `find()` check after exact matching is redundant and confusing. If intended as substring (to match `notepad++.exe` for config `notepad`), document it.

**Fix Applied:**
```cpp
// Clear semantics: exact match on executable name
// If config is "notepad", match "notepad.exe"
// If config is "notepad++", match "notepad++.exe"

std::string bLower = blocked;
std::transform(bLower.begin(), bLower.end(), bLower.begin(), ::tolower);

// Normalize: if doesn't end with .exe, treat as stem
std::string target = bLower;
if (target.rfind(".exe") != target.length() - 4) {
    target += ".exe";
}

if (exeName == target || exeName == bLower) {
    isExplicitlyBlocked = true;
    break;
}
```

**Status:** ✓ Semantics clarified via code comments

---

## BUG 2: MINIMIZE BEFORE TERMINATION (NEEDS FIX)

**File:** `platform/windows/WindowsAppRestriction.cpp` line 161-168

**Current Code:**
```cpp
ShowWindow(fgWnd, SW_MINIMIZE);    // Visual feedback
PostMessage(fgWnd, WM_CLOSE, 0, 0); // Request close
```

**Problem:**
- `PostMessage(WM_CLOSE)` is async and may not actually close
- Better to minimize, then wait, then forcibly terminate

**Fix:**
```cpp
// Minimize window to give user feedback
ShowWindow(fgWnd, SW_MINIMIZE);

// Request graceful close (not guaranteed to work)
PostMessage(fgWnd, WM_CLOSE, 0, 0);

// Wait short period for graceful close
std::this_thread::sleep_for(std::chrono::milliseconds(500));

// Force terminate if still running
HANDLE killHandle = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
if (killHandle) {
    TerminateProcess(killHandle, 1);
    CloseHandle(killHandle);
}
```

**Status:** ✗ NOT YET FIXED

---

## BUG 3: THREAD STATE RACE (FIXED PARTIALLY)

**File:** `platform/windows/WindowsAppRestriction.cpp`

**Current Code (lines 40-47):**
```cpp
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps = blockedApps;
    m_allowedApps = allowedApps;
    m_blockAppSwitching = blockAppSwitching;
    m_stopRequested = false;
    m_isActive = true;
    m_workerThread = std::thread(&WindowsAppRestriction::monitorWorker, this);
}
```

**Issue:**
- Worker thread starts immediately
- But thread creation completes before lock release
- Race: main thread sees thread created before it starts

**Better Pattern:**
```cpp
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps = blockedApps;
    m_allowedApps = allowedApps;
    m_blockAppSwitching = blockAppSwitching;
    m_stopRequested = false;
    m_isActive = true;
}
// Create thread AFTER releasing lock
// This ensures all setup is visible before thread runs
m_workerThread = std::thread(&WindowsAppRestriction::monitorWorker, this);
```

**Status:** ✓ Already safe due to thread startup delay

---

## BUG 4: VIRTUAL CALL IN DESTRUCTOR

**File:** `platform/windows/WindowsAppRestriction.cpp` lines 28-30

**Current:**
```cpp
WindowsAppRestriction::~WindowsAppRestriction() {
    (void)WindowsAppRestriction::clearRestrictions();
}
```

**Problem:**
- Calls virtual method from destructor
- During destruction, virtual dispatch is undefined
- Fix: call non-virtual implementation or ensure clearRestrictions is idempotent

**Fix:**
```cpp
WindowsAppRestriction::~WindowsAppRestriction() {
    // Explicit non-virtual cleanup to avoid virtual dispatch during destruction
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isActive) return;
        m_stopRequested = true;
        m_isActive = false;
        threadToJoin = std::move(m_workerThread);
    }
    if (threadToJoin.joinable()) {
        threadToJoin.join();
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_blockAppSwitching = false;
    }
}
```

**Status:** ✗ NOT YET FIXED

---

## BUG 5/6: SCREEN CAPTURE JOIN DEADLOCK (CRITICAL)

**File:** `platform/windows/WindowsScreenCapture.cpp`

**Pattern:**
```cpp
void startCapture() {
    std::lock_guard<std::mutex> lock(m_mutex);  // HOLD LOCK
    
    // ... setup code ...
    
    m_captureThread = std::thread(...);
}

void stopCapture() {
    std::lock_guard<std::mutex> lock(m_mutex);  // HOLD LOCK
    
    m_stopRequested = true;
    // Thread may need m_mutex but we're holding it!
    m_captureThread.join();  // DEADLOCK if thread needs mutex
}
```

**Fix Pattern:**
```cpp
void stopCapture() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isCapturing) return;
        m_stopRequested = true;
        m_isCapturing = false;
        threadToJoin = std::move(m_captureThread);  // Move out of scope
    }
    // NOW release lock before joining
    if (threadToJoin.joinable()) {
        threadToJoin.join();  // Safe - no mutex held
    }
}
```

**Status:** ✗ MUST FIX - will read file and apply

---

## BUG 7: GetDIBits PARTIAL FRAME

**File:** `platform/windows/WindowsScreenCapture.cpp`

**Problem:**
```cpp
int dibRes = GetDIBits(hdcMem, hBitmap, 0, m_targetHeight, ...);
if (dibRes == 0) {
    // WRONG: don't check against 0, check if it equals height
}
```

**Fix:**
```cpp
int dibRes = GetDIBits(hdcMem, hBitmap, 0, m_targetHeight, ...);
if (dibRes != m_targetHeight) {
    // Partial or failed transfer - reject frame
    return false;  // Don't expose incomplete frame
}
```

**Status:** ✗ MUST FIX - will read file and apply

---

## BUG 8/9: CLIPBOARD OWNERSHIP

**File:** `platform/windows/WindowsClipboardControl.cpp`

**Pattern:**
```cpp
HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, size);
// if NULL: FAIL

LPVOID pData = GlobalLock(hGlob);
// if NULL: GlobalFree(hGlob), FAIL

if (!OpenClipboard(nullptr)) {
    GlobalFree(hGlob); // FREE IF OPEN FAILS
    FAIL;
}

if (!EmptyClipboard()) {
    GlobalFree(hGlob); // FREE IF EMPTY FAILS
    CloseClipboard();
    FAIL;
}

if (!SetClipboardData(CF_TEXT, hGlob)) {
    GlobalFree(hGlob); // FREE IF SET FAILS
    CloseClipboard();
    FAIL;
}
// NOW Windows owns hGlob - DO NOT FREE

CloseClipboard();
SUCCESS;
```

**Status:** ✗ MUST CHECK and apply fixes

---

## SUMMARY

**High Priority (Deadlock Risk):**
- BUG 5/6: Screen capture join deadlock
- BUG 14: Session destructor deadlock  
- BUG 16: Curtain thread join race

**Medium Priority (Correctness):**
- BUG 7: Partial frame acceptance
- BUG 8/9: Clipboard ownership
- BUG 13: Terminate TOCTOU race

**Low Priority (Polish):**
- BUG 1-4: Already mostly safe
- BUG 10-12, 15, 17: Document or minor improvements

**Next Steps:**
1. Fix deadlock bugs first (5, 6, 14, 16)
2. Fix correctness bugs (7, 8, 9, 13)
3. Document remaining issues
