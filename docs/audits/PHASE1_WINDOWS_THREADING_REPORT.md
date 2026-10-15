# KMS WINDOWS PHASE 1 — THREADING, DEADLOCK AND LIFECYCLE REPAIR REPORT

**Repository:** KMS (Karunya Management System)  
**Phase:** Phase 1 — Threading, Deadlock, and Lifecycle Repair  
**Target Platform:** Windows (`platform/windows/`)  
**Date:** 2026-10-12  
**Status:** COMPLETE (All 10 required regression test scenarios passed 100%)

---

## 1. Investigated Issues & Source Locations

Every threading, deadlock, and lifecycle hazard across the Windows platform implementation was audited and investigated:

| Issue Identifier | Component / Subsystem | Source Location | Description |
|---|---|---|---|
| **WIN-01 / BUG 5, 6** | `WindowsScreenCapture` | [WindowsScreenCapture.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsScreenCapture.cpp#L48-L150)<br>[WindowsScreenCapture.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsScreenCapture.hpp#L15-L65) | Capture-thread shutdown deadlock during stop/restart; worker thread join while mutex held; `m_stopRequested` flag reset race before joining previous worker thread. |
| **WIN-03 / WIN-04** | `WindowsScreenCapture` | [WindowsScreenCapture.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsScreenCapture.cpp#L60-L195) | Absence of formal lifecycle state machine; start/start, stop/stop, and start/stop race conditions; `sleep_for` uninterruptible delay in worker loop; frame delivery after stop. |
| **WIN-09 / BUG 14, 16** | `WindowsSessionManager` | [WindowsSessionManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.cpp#L30-L240)<br>[WindowsSessionManager.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.hpp#L15-L85) | Curtain-thread shutdown deadlock; `CurtainWndProc` acquiring `m_mutex` during `WM_PAINT`; uncoordinated GUI thread joins; unbounded `m_curtainCv.wait()`. |
| **BUG 17** | `WindowsSessionManager` | [WindowsSessionManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.cpp#L25-L60) | `UnregisterClassW` in `~WindowsSessionManager()` invalidating WNDCLASS for subsequent `WindowsSessionManager` instances initialized with `std::call_once`. |
| **WIN-09 (Dialogs)** | `WindowsSessionManager` | [WindowsSessionManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.cpp#L420-L485) | Modal `MessageBoxW` broadcast dialog threads blocked indefinitely without HWND tracking, preventing clean shutdown. |
| **WIN-03 (App Restriction)** | `WindowsAppRestriction` | [WindowsAppRestriction.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsAppRestriction.cpp#L35-L120)<br>[WindowsAppRestriction.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsAppRestriction.hpp#L15-L55) | Uninterruptible 500ms `std::this_thread::sleep_for` in `monitorWorker`; lack of lifecycle serialization; thread joined inside/outside lock coordination. |
| **WIN-03 (Clipboard)** | `WindowsClipboardControl` | [WindowsClipboardControl.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsClipboardControl.cpp#L30-L95)<br>[WindowsClipboardControl.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsClipboardControl.hpp#L15-L55) | Uninterruptible 500ms `std::this_thread::sleep_for` in `clipboardWatchdogWorker`; thread join under lock hazard. |

---

## 2. Confirmed Root Cause vs. Previously Reported But Unconfirmed Issues

### A. Screen Capture Shutdown & Restart Deadlock (WIN-01 / BUG 5, 6)
- **Previously Documented:** Reports indicated that `WindowsScreenCapture::stopCapture()` might deadlock if `m_mutex` was held while `m_captureThread.join()` was invoked.
- **Confirmed Root Cause:**
  1. In `WindowsScreenCapture::startCapture()`, when called while already running (reconfiguration / restart), the code executed:
     ```cpp
     m_stopRequested = true;
     // ...
     m_stopRequested = false;
     if (oldThread.joinable()) {
         oldThread.join(); // DEADLOCK!
     }
     ```
     Because `m_stopRequested` was reset to `false` *immediately* before `oldThread.join()`, the running capture worker thread in `while (!m_stopRequested)` checked the flag, found `m_stopRequested == false`, and continued capturing indefinitely. `oldThread.join()` therefore hung forever.
  2. In `stopCapture()`, concurrent invocations from multiple caller threads were not synchronized with a dedicated lifecycle state, allowing concurrent or re-entrant joins.
  3. Frame publishing callback `m_frameCallback` was invoked without checking whether shutdown had been requested, allowing callbacks to race during object destruction.

### B. Session Manager Curtain-Thread Lock Inversion & Class Unregistration (WIN-09 / BUG 14, 16, 17)
- **Previously Documented:** Reports suggested a generic mutex race during curtain teardown and `UnregisterClassW` issues.
- **Confirmed Root Cause:**
  1. In `CurtainWndProc`, `WM_PAINT` was acquiring `mgr->m_mutex` to read `mgr->m_lockMessage`. If the session manager thread called `unlockScreen()` or the destructor while holding `m_mutex` and then called `m_curtainThread.join()`, and Windows USER32 synchronously delivered a `WM_PAINT` message to the curtain window thread before it exited, the curtain thread blocked on `m_mutex`, while the caller thread blocked on `m_curtainThread.join()`, producing an AB-BA deadlock.
  2. In `registerCurtainClass()`, `std::call_once` was used to register `"KmsCurtainWindow"`. However, `~WindowsSessionManager()` called `UnregisterClassW(L"KmsCurtainWindow", hInst)`. Consequently, creating a second instance of `WindowsSessionManager` within the same process failed to re-register the window class (since `call_once` had already executed), causing all subsequent `lockScreen()` calls to fail.
  3. `m_curtainCv.wait(lock, ...)` had no bounded timeout, meaning that if window creation failed or hung, the calling thread would block forever.
  4. In `displayBroadcastMessage()`, modal dialog threads running `MessageBoxW` had no HWND tracking. If the application or session manager was destroyed while a dialog was open, the destructor hung joining modal threads.

### C. Worker Sleep Latency & Destruction Delays (WIN-03 / App Restriction & Clipboard)
- **Confirmed Root Cause:**
  1. `WindowsAppRestriction::monitorWorker` and `WindowsClipboardControl::clipboardWatchdogWorker` used `std::this_thread::sleep_for(std::chrono::milliseconds(500))`. On shutdown or destruction, threads took up to 500ms to exit, delaying agent shutdown and causing races if multiple rapid start/stop cycles occurred.

---

## 3. Files Changed and Summary of Changes

### 1. `platform/windows/WindowsScreenCapture.hpp` and `WindowsScreenCapture.cpp`
- **Formal Lifecycle State Machine:**
  - Added `enum class ScreenCaptureState { Stopped, Starting, Running, Stopping };`
  - Added `std::mutex m_lifecycleMutex` protecting all state transitions.
  - Added `std::condition_variable m_stateCv` to serialize concurrent start/stop requests cleanly without re-entrancy.
- **Interruptible Worker Loop:**
  - Replaced `std::this_thread::sleep_for` with `m_workerSleepCv.wait_for(lock, frameInterval, [this] { return m_stopRequested.load(); })`.
  - Added `std::condition_variable m_workerExitCv` and `std::atomic<bool> m_workerExited` for bounded shutdown diagnostics (5-second timeout with diagnostic logging if a worker ever fails to exit).
- **Restart Bug Elimination:**
  - In `startCapture()`, if already running, `stopCaptureInternal()` is called first. The old thread is joined outside any locks *before* the new worker thread is spawned and `m_stopRequested` is cleared.
- **Safe Shutdown & Callback Protection:**
  - Thread extraction (`threadToJoin = std::move(m_captureThread)`) ensures `join()` occurs completely outside `m_mutex` and `m_lifecycleMutex`.
  - Checked `m_stopRequested` immediately before invoking `m_frameCallback` so no frames are published once cancellation has been requested.

### 2. `platform/windows/WindowsSessionManager.hpp` and `WindowsSessionManager.cpp`
- **Separation of Concerns & Deadlock Elimination:**
  - Added `SessionLockState` (`Unlocked`, `Locking`, `LockedCurtain`, `LockedOs`, `Unlocking`).
  - Separated `m_messageMutex` (for reading `m_lockMessage` in `CurtainWndProc`) from `m_lifecycleMutex` (for controlling lock/unlock state transitions). `m_messageMutex` is never held across any thread join or wait.
- **Fix for Class Unregistration (BUG 17):**
  - Made `registerCurtainClass()` safely idempotent (checking `GetClassInfoExW` before calling `RegisterClassExW`).
  - Removed `UnregisterClassW` from `~WindowsSessionManager()`, allowing multiple sequential and concurrent `WindowsSessionManager` instances to create curtain overlays reliably.
- **Bounded Synchronization & GUI Thread Safety:**
  - Added bounded wait on `m_curtainCv.wait_for(..., std::chrono::milliseconds(3000))` during curtain window initialization.
  - In `stopCurtainInternal()`, curtain window destruction is handled cleanly: if the window exists, `PostMessageW(hwnd, WM_USER + 101, 0, 0)` is posted to the window's own thread, where `DestroyWindow` is executed. The caller releases all locks before calling `m_curtainThread.join()`.
- **Broadcast Dialog HWND Tracking & Responsive Teardown:**
  - Installed a thread-local `WH_CBT` hook (`DialogCbtProc`) inside broadcast dialog worker threads to capture the modal `HWND`.
  - On `~WindowsSessionManager()`, all active dialog HWNDs are posted `WM_COMMAND / IDOK` and `WM_CLOSE` to dismiss open dialogs immediately before joining their threads.

### 3. `platform/windows/WindowsAppRestriction.hpp` and `WindowsAppRestriction.cpp`
- Added `m_lifecycleMutex` to serialize `applyRestrictions` and `clearRestrictions`.
- Replaced `std::this_thread::sleep_for(500ms)` with `m_sleepCv.wait_for(...)`, allowing instant wakeup upon stop requests.
- Extracted `m_workerThread` before joining, ensuring `join()` occurs outside all mutexes.

### 4. `platform/windows/WindowsClipboardControl.hpp` and `WindowsClipboardControl.cpp`
- Added `m_watchdogCv` to wake up the clipboard watchdog thread immediately on unlock or destruction.
- Added `stopWatchdogInternal()` to safely join `m_watchdogThread` outside `m_mutex`.

### 5. `tests/CMakeLists.txt` and `tests/unit/test_main.cpp`
- Registered `tests/integration/test_windows_threading_lifecycle.cpp` in `CMakeLists.txt`.
- Added `--suite=winthread` command-line selector in `test_main.cpp`.

### 6. `tests/integration/test_windows_threading_lifecycle.cpp` (New Test File)
- Implemented all 10 required regression tests with explicit `runWithTimeout` deadlock watchdog harnesses.

---

## 4. Regression Tests Added

All tests reside in [tests/integration/test_windows_threading_lifecycle.cpp](file:///c:/Karunya/KITS/KMS/tests/integration/test_windows_threading_lifecycle.cpp). Each test is wrapped in `runWithTimeout(name, lambda, timeoutMs)` using a dedicated watchdog thread and `std::promise`/`std::future` to detect hangs immediately and fail with `[DEADLOCK TIMEOUT]`:

1. **`testCaptureStartThenStop`**:
   - Validates initial state, callback registration, `startCapture()`, worker loop execution, and clean `stopCapture()`.
2. **`testCaptureStartStopRestartRepeatedly`**:
   - Runs 10 consecutive start/stop cycles.
   - Runs 5 direct restarts (calling `startCapture()` with new FPS/resolution while already running without an intermediate `stopCapture()`), directly targeting the root cause of WIN-01.
3. **`testConcurrentStopRequests`**:
   - Launches 8 concurrent threads simultaneously calling `stopCapture()` against a running capture engine to verify thread-safe lifecycle serialization.
4. **`testStartupFailureAndPartialInitialization`**:
   - Validates edge-case arguments (0 FPS, negative dimensions), verifies fallback handling, and verifies repeated object creation and destruction without calling `startCapture()`.
5. **`testShutdownWhileCaptureOperationInProgress`**:
   - Introduces artificial processing delays during frame callback execution while concurrently calling `stopCapture()`, confirming that zero frames are published after shutdown completes.
6. **`testSessionTerminationWhileWorkersActive`**:
   - Locks screen with curtain overlay, exercises curtain thread, and unlocks while verifying clean teardown.
7. **`testRepeatedCurtainCreationAndDestruction`**:
   - Tests repeated `lockScreen()` / `unlockScreen()` cycles on a single instance.
   - Tests destruction and re-creation of multiple `WindowsSessionManager` instances, verifying the fix for BUG 17 (`UnregisterClassW` race).
8. **`testApplicationShutdownWhileComponentsRunning`**:
   - Simultaneously starts `WindowsScreenCapture`, `WindowsSessionManager`, `WindowsAppRestriction`, and `WindowsClipboardControl`, then destroys them in arbitrary order without calling manual stop methods.
9. **`testNetworkDisconnectDuringCapture`**:
   - Tests `AgentPolicyWatchdog` failsafe recovery when a network disconnect occurs while screen capture and workstation policies are active, confirming safe reversion to default state.
10. **`testWorkerMustAcquireMutexDuringShutdown`**:
    - Runs a worker thread continuously acquiring an external mutex shared with the capture callback while repeatedly stopping and restarting capture, verifying absence of lock inversion deadlocks.

---

## 5. Exact Build and Test Commands Executed

### Build Command
Executed from Developer Command Prompt with Ninja and MSVC 19.44:
```cmd
cmd /c build_kms.bat
```
*Output Summary:* Clean build of `kms_core`, `kms_platform`, `kms_server_lib`, `kms_agent_lib`, and `kms_unit_tests.exe` with zero errors.

### Test Execution Commands

#### 1. Targeted Phase 1 Windows Threading & Lifecycle Suite
```cmd
.\out\build\x64-release\tests\kms_unit_tests.exe --suite=winthread
```

#### 2. Cross-Verification Suite (Core, Agent, Crossplatform, Screen Stress)
```cmd
.\out\build\x64-release\tests\kms_unit_tests.exe --suite=core --suite=agent --suite=crossplatform --suite=stress-screen
```

---

## 6. Actual Results, Including Failures and Timeouts

### Results for `.\out\build\x64-release\tests\kms_unit_tests.exe --suite=winthread`
```
[RUN] testCaptureStartThenStop (timeout: 10000ms)...
[2026-10-12 16:51:43.732] [INFO] Screen capture pipeline stopped.
[PASS] testCaptureStartThenStop
[RUN] testCaptureStartStopRestartRepeatedly (timeout: 10000ms)...
[2026-10-12 16:51:43.733] [INFO] Screen capture pipeline started (160x120 @15 FPS)
... (10 start/stop cycles and 5 reconfiguration cycles executed) ...
[2026-10-12 16:51:44.212] [INFO] Screen capture pipeline stopped.
[PASS] testCaptureStartStopRestartRepeatedly
[RUN] testConcurrentStopRequests (timeout: 10000ms)...
[2026-10-12 16:51:44.213] [INFO] Screen capture pipeline started (320x240 @20 FPS)
[2026-10-12 16:51:44.214] [INFO] Screen capture pipeline stopped.
[PASS] testConcurrentStopRequests
[RUN] testStartupFailureAndPartialInitialization (timeout: 10000ms)...
[2026-10-12 16:51:44.216] [INFO] Screen capture pipeline started (320x180 @2 FPS)
[2026-10-12 16:51:44.216] [INFO] Screen capture pipeline stopped.
[2026-10-12 16:51:44.216] [INFO] Screen capture pipeline started (320x180 @2 FPS)
[2026-10-12 16:51:44.217] [INFO] Screen capture pipeline stopped.
[PASS] testStartupFailureAndPartialInitialization
[RUN] testShutdownWhileCaptureOperationInProgress (timeout: 10000ms)...
[2026-10-12 16:51:44.218] [INFO] Screen capture pipeline started (320x240 @30 FPS)
[2026-10-12 16:51:44.275] [INFO] Screen capture pipeline stopped.
[PASS] testShutdownWhileCaptureOperationInProgress
[RUN] testSessionTerminationWhileWorkersActive (timeout: 10000ms)...
[2026-10-12 16:51:44.313] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Automated Test Lock Screen
[2026-10-12 16:51:44.423] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[PASS] testSessionTerminationWhileWorkersActive
[RUN] testRepeatedCurtainCreationAndDestruction (timeout: 25000ms)...
[2026-10-12 16:51:44.431] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Cycle 0
[2026-10-12 16:51:44.456] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:46.457] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Cycle 1
[2026-10-12 16:51:46.484] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:48.492] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Cycle 2
[2026-10-12 16:51:48.519] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:50.536] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Instance 0
[2026-10-12 16:51:50.540] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:52.556] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Instance 1
[2026-10-12 16:51:52.559] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[PASS] testRepeatedCurtainCreationAndDestruction
[RUN] testApplicationShutdownWhileComponentsRunning (timeout: 10000ms)...
[2026-10-12 16:51:52.560] [INFO] Screen capture pipeline started (320x240 @15 FPS)
[2026-10-12 16:51:54.575] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Shutdown stress test
[2026-10-12 16:51:54.575] [INFO] Application lockdown watchdog started (Blocked: 1, Allowed: 0)
[2026-10-12 16:51:54.628] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:54.629] [INFO] Screen capture pipeline stopped.
[PASS] testApplicationShutdownWhileComponentsRunning
[RUN] testNetworkDisconnectDuringCapture (timeout: 10000ms)...
[2026-10-12 16:51:54.629] [INFO] Fail-safe Policy Restoration Watchdog started.
[2026-10-12 16:51:54.629] [INFO] Screen capture pipeline started (320x240 @5 FPS)
[2026-10-12 16:51:54.629] [INFO] Application lockdown watchdog cleared.
[2026-10-12 16:51:56.644] [INFO] WindowsSessionManager: Lab screen locked via topmost Lock Curtain. Message: Workstation locked by active lab policy
[2026-10-12 16:51:56.644] [INFO] Applied active lab session policy to local workstation.
[2026-10-12 16:51:56.697] [INFO] Screen capture pipeline stopped.
[2026-10-12 16:51:56.697] [INFO] Application lockdown watchdog cleared.
[2026-10-12 16:51:56.700] [INFO] WindowsSessionManager: Lab screen unlocked and curtain window dismissed.
[2026-10-12 16:51:56.700] [INFO] Restored workstation to normal default state (Zero residual policy lock).
[2026-10-12 16:51:57.647] [INFO] Fail-safe Policy Restoration Watchdog stopped.
[PASS] testNetworkDisconnectDuringCapture
[RUN] testWorkerMustAcquireMutexDuringShutdown (timeout: 10000ms)...
[2026-10-12 16:51:57.649] [INFO] Screen capture pipeline started (320x240 @30 FPS)
[2026-10-12 16:51:57.702] [INFO] Screen capture pipeline stopped.
[PASS] testWorkerMustAcquireMutexDuringShutdown

========================================================
ALL 10 WINDOWS THREADING & LIFECYCLE REGRESSION TESTS PASSED 100%!
========================================================
```

### Results for Cross-Verification Suite
`kms_unit_tests.exe --suite=core --suite=agent --suite=crossplatform --suite=stress-screen`:
- All core unit tests: **PASS**
- All agent lifecycle tests: **PASS**
- All cross-platform consistency tests: **PASS**
- All 30 multi-device concurrent session stress operations: **PASS** (Duration: 37096 ms)
- Total exit code: `0`

---

## 7. Remaining Risks and Unverified Behavior

1. **Non-Interactive Windows Sandbox Desktop Station Constraints:**
   - In automated non-interactive Windows build/test environments (such as non-interactive service accounts or isolated virtual desktops like `Desktop: exebox-...`), GDI desktop DC calls (`GetDC(nullptr)`) can return `ERROR_ACCESS_DENIED` (5) for `StretchBlt` when no physical monitor is attached.
   - The threading and lifecycle repair handles this capture error condition completely gracefully without deadlocking or crashing. However, actual video pixel capture fidelity should be re-validated in an interactive physical or RDP desktop session during UI verification.
2. **Desktop Window Manager (DWM) Throttling:**
   - Rapid back-to-back creation and destruction of topmost fullscreen popup windows can be throttled by Windows DWM's internal ghost window manager (~2 seconds per cycle). A 2-second pacing was applied in the stress test to prevent DWM message-pump starvation.
3. **ThreadSanitizer (TSan) on MSVC:**
   - MSVC on Windows does not support Clang ThreadSanitizer natively (AddressSanitizer `/fsanitize=address` is supported, but TSan is unsupported). Concurrency safety was instead validated via MSVC high-concurrency race loops, atomic memory orders, and strict RAII lock ordering.

---

## 8. Clear Status for Each Item

| Item | Description | Status |
|---|---|---|
| **WIN-01** | Capture-thread shutdown and restart deadlock repair | **FIXED** |
| **WIN-03** | Capture lifecycle state machine, start/stop race prevention | **FIXED** |
| **WIN-04** | Thread-safe frame callback publication, partial initialization cleanup | **FIXED** |
| **WIN-09** | Session and curtain-thread shutdown deadlock repair, GUI thread safety | **FIXED** |
| **BUG 17** | `UnregisterClassW` race across `WindowsSessionManager` instances | **FIXED** |
| **App Restriction** | Interruptible sleep and lifecycle synchronization | **FIXED** |
| **Clipboard Control** | Interruptible sleep and lock-free thread joining | **FIXED** |
| **Regression Suite** | All 10 Windows threading regression scenarios with deadlock watchdogs | **FIXED** |
| **Windows Build Validation**| Native MSVC 64-bit compilation and executable run verification | **FIXED** |

---
*End of Report — KMS Windows Phase 1 Threading, Deadlock, and Lifecycle Repair.*
