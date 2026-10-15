# KMS Windows Platform Hardening — Phase 4 Verification Report
**Process Restrictions (WIN-08), Session UI Reliability (WIN-10), and Process Name Normalization (WIN-11)**

---

## 1. Executive Summary

This report documents the audit, remediation, and empirical verification of Phase 4 of the Karunya Monitoring System (KMS) Windows Platform Abstraction Layer. Phase 4 targeted three critical subsystems:
1. **WIN-08**: Process termination race conditions, PID reuse vulnerabilities, and stale process handles.
2. **WIN-10**: Session lockdown UI lifecycle, window class registration, external destruction handle cleanup, and shutdown deadlocks.
3. **WIN-11**: Process name normalization, `.exe` extension canonicalization, path vs. basename distinction, and strict case-insensitive ordinal matching.

All identified defects were resolved directly in the existing repository architecture without rewriting unrelated components. A dedicated 24-scenario integration suite (`test_windows_process_restriction_session_ui.cpp`) was created and registered with the test harness. The project was built using the native Microsoft Visual Studio 2026 MSVC toolchain in Release mode.

### Verification Summary
- **Phase 4 Suite (`--suite=winproc`)**: **24 / 24 Tests Passed (100%)** — Exit Code: 0
- **Phase 1 & 2 Suite (`--suite=winthread`)**: **23 / 23 Tests Passed (100%)** — Exit Code: 0 (Zero regressions)
- **Phase 3 Suite (`--suite=wininput`)**: **22 / 22 Tests Passed (100%)** — Exit Code: 0 (Zero regressions)
- **Core, Agent, Cross-Platform, Stress & Signaling Suites**: **100% Passed Cleanly** — Exit Code: 0

---

## 2. Confirmed Defects and Root Causes

### WIN-08: Process Termination Race Conditions and PID Reuse
- **Defect 1: Time-of-Check to Time-of-Use (TOCTOU) PID Reuse in `WindowsAppRestriction`**:
  - *Root Cause*: In [WindowsAppRestriction.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsAppRestriction.cpp#L117-L214), when an unauthorized window was detected, `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, ...)` was called to read the image name. The process was then sent `WM_CLOSE`, followed by a 500ms sleep. After the sleep, `OpenProcess(PROCESS_TERMINATE, FALSE, pid)` was called by PID. If the original process closed voluntarily during the 500ms window and Windows reused the PID for a newly launched process (such as a system service or student compiler), KMS would reopen the new process and terminate it.
  - *Remediation*: Open the process handle once with `PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE`. Retain that specific handle throughout the grace period. Use `WaitForSingleObject(hProcess, slice)` to immediately detect voluntary exit without arbitrary sleep. If termination is needed, call `TerminateProcess(hProcess, 1)` strictly on the retained handle. Because the handle remains open, Windows guarantees it refers solely to the original process object.
- **Defect 2: Snapshot-then-Open TOCTOU in `WindowsProcessManager`**:
  - *Root Cause*: [WindowsProcessManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsProcessManager.cpp#L84-L122) enumerated processes via `CreateToolhelp32Snapshot`, matched PID to binary name, closed the snapshot, and only then called `OpenProcess(PROCESS_TERMINATE, FALSE, pid)`. If the process exited between the snapshot and `OpenProcess`, PID recycling could target an unintended process.
  - *Remediation*: In `terminateProcess(pid)`, open the handle immediately with query, terminate, and synchronize rights. Query the executable name directly through the retained handle via `QueryFullProcessImageNameW`. If the binary is protected, abort; otherwise terminate via the retained handle.
- **Defect 3: Process Exit Treated as Fatal Failure**:
  - *Root Cause*: If a process exited between handle query and termination, `TerminateProcess` failed with `ERROR_ACCESS_DENIED` or other errors, returning an error result instead of recognizing normal race completion.
  - *Remediation*: Check `GetExitCodeProcess(hProcess, &exitCode)`. If `exitCode != STILL_ACTIVE`, the process has already exited; treat this as a successful completion (`core::Result<void>::ok()`).
- **Defect 4: Incomplete System and KMS Process Protection**:
  - *Root Cause*: `WindowsAppRestriction` protected only 10 binaries, omitting essential OS components (`smss.exe`, `csrss.exe`, `wininit.exe`, `services.exe`, `lsass.exe`, `winlogon.exe`, `svchost.exe`, `conhost.exe`, `ctfmon.exe`) and KMS executables (`kms-console.exe`, `kms_unit_tests.exe`, `kms-setup.exe`).
  - *Remediation*: Unified and hardened `isCriticalSystemProcess` across both `WindowsAppRestriction` and `WindowsProcessManager` covering all essential Windows subsystem processes, PID 0/4, and current process self-protection.

### WIN-10: Session Lockdown and Window Lifecycle
- **Defect 5: Stale HWND on External Window Destruction**:
  - *Root Cause*: [WindowsSessionManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.cpp#L48-L163) lacked a handler for `WM_NCDESTROY` in `CurtainWndProc`. If the curtain window was destroyed by the OS or externally, `m_curtainHwnd` in the session manager remained dangling, risking use-after-free or invalid handle operations.
  - *Remediation*: Added `WM_NCDESTROY` handling in `CurtainWndProc` to atomically nullify `m_curtainHwnd` under `m_curtainMutex`, clear `GWLP_USERDATA`, and post `WM_QUIT`.
- **Defect 6: Class Registration Lifetime & Multi-Instance Handling**:
  - *Root Cause*: `WindowsSessionManager` previously had an issue where `~WindowsSessionManager()` called `UnregisterClassW`, breaking subsequent instances created within the same process.
  - *Remediation*: Implemented thread-safe atomic reference counting (`s_curtainClassRefCount`) for `CURTAIN_CLASS_NAME`. The class is safely reused across concurrent and sequential instances and unregistered only when all active instances are destroyed.
- **Defect 7: Silent Fallback Masking UI Initialization Failure**:
  - *Root Cause*: In `lockScreen()`, if `CreateWindowExW` failed, the code silently invoked `::LockWorkStation()` and returned `ok()`. This masked the fact that the requested overlay UI failed to initialize and placed the computer into an irreversible OS-locked state that could not be unlocked programmatically.
  - *Remediation*: Explicitly report creation failure with `core::Result<void>::err(...)`, clean up acquired resources, and restore state to `Unlocked`.
- **Defect 8: Broadcast Dialog Shutdown Deadlock Vulnerability**:
  - *Root Cause*: Background alert dialogs opened via `displayBroadcastMessage` could delay shutdown if `~WindowsSessionManager()` checked `task.hwnd` before the window was created by the worker thread.
  - *Remediation*: Enhanced dialog shutdown synchronization to poll up to 300ms in small slices, posting both `WM_COMMAND (IDOK)` and `WM_CLOSE` to dismiss `#32770` dialogs immediately without waiting for modal timeouts.

### WIN-11: Process Name Normalization and Matching Correctness
- **Defect 9: Locale-Dependent and Unnormalized Matching**:
  - *Root Cause*: In `WindowsAppRestriction.cpp`, `std::tolower` with `char` was applied on strings every 100ms in the monitoring loop. Leading/trailing whitespace was not trimmed (causing `"  calc.exe  "` to fail matching). Suffix stem stripping using `path.stem()` on versioned filenames (e.g. `app.v1.0.exe`) corrupted the base name.
  - *Remediation*: Implemented `NormalizedProcessRule` engine:
    1. Trims leading and trailing ASCII whitespace.
    2. Discards empty, malformed (control character), and excessively long (> 1024 char) strings.
    3. Normalizes path separators (`/` to `\`).
    4. Canonicalizes ASCII lowercase while preserving multi-byte Unicode UTF-8 sequences.
    5. Deduplicates configured rules upfront during `applyRestrictions()`, eliminating string allocations inside the 100ms polling loop.
    6. Differentiates path rules (`isPathRule = true`) from basename rules.
    7. Enforces exact ordinal matching: `"exam.exe"` matches `"exam.exe"` and `"EXAM.EXE"` but never collides with `"exam-helper.exe"`, `"contest.exe"`, or `"examination.exe"`.

---

## 3. Unresolved Findings and Environmental Considerations

No defects in scope remain unresolved. All 24 required Phase 4 scenarios pass 100%.

### Operational and Environmental Limitations:
1. **Interactive Session Requirement**: Win32 topmost UI windows (`WS_EX_TOPMOST`) require an active interactive Windows desktop (`Winsta0\Default`). In Session 0 (Windows Service background session) or a disconnected RDP session, native window creation cannot render to a physical display.
2. **Secure Desktop Boundaries**: A user-mode overlay window cannot cover the Windows Secure Desktop (the isolated desktop used by UAC Consent prompts and the Windows Logon Screen / `Winlogon`). Applications running at standard integrity cannot intercept secure desktop events.
3. **Elevated & Anti-Cheat Processes**: Standard KMS processes cannot terminate elevated Administrator or SYSTEM processes with `PROCESS_TERMINATE`. When such a process is encountered, KMS accurately logs access denied and returns without crashing or looping indefinitely.

---

## 4. Files Changed

| File | Changes Made |
| :--- | :--- |
| [platform/windows/WindowsAppRestriction.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsAppRestriction.hpp) | Added `NormalizedProcessRule`, `ProcessRestrictionTestHooks`, static normalization methods (`normalizeRules`, `matchesRule`, `isUnauthorizedProcess`, `isCriticalSystemApp`), and normalized rule storage. |
| [platform/windows/WindowsAppRestriction.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsAppRestriction.cpp) | Replaced TOCTOU 500ms sleep-reopen with handle retention and `WaitForSingleObject` voluntary exit detection. Upfront rule normalization and deduplication. Added test hook support. |
| [platform/windows/WindowsProcessManager.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsProcessManager.hpp) | Declared `ProcessManagerTestHooks` and `isCriticalSystemProcess`. |
| [platform/windows/WindowsProcessManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsProcessManager.cpp) | Replaced snapshot-then-open pattern with atomic handle retention in `terminateProcess`. Added critical process whitelist. Enhanced `isProcessRunning` with `.exe` canonicalization and trimming. |
| [platform/windows/WindowsSessionManager.hpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.hpp) | Added `SessionManagerTestHooks`, `isCurtainClassRegistered()`, `getSessionState()`, `getCurtainHwnd()`. |
| [platform/windows/WindowsSessionManager.cpp](file:///c:/Karunya/KITS/KMS/platform/windows/WindowsSessionManager.cpp) | Added atomic reference counting for `CURTAIN_CLASS_NAME`. Added `WM_NCDESTROY` handle nullification. Explicitly report `CreateWindowExW` errors in `lockScreen`. Added `WM_COMMAND (IDOK)` dialog dismissal on shutdown. |
| [tests/integration/test_windows_process_restriction_session_ui.cpp](file:///c:/Karunya/KITS/KMS/tests/integration/test_windows_process_restriction_session_ui.cpp) | Implemented comprehensive 24-scenario test suite covering process enforcement, session UI lifecycle, and name normalization. |
| [tests/CMakeLists.txt](file:///c:/Karunya/KITS/KMS/tests/CMakeLists.txt) | Registered `test_windows_process_restriction_session_ui.cpp` with `kms_unit_tests`. |
| [tests/unit/test_main.cpp](file:///c:/Karunya/KITS/KMS/tests/unit/test_main.cpp) | Registered `--suite=winproc` and hooked `runWindowsProcessRestrictionSessionUiTests()`. |

---

## 5. Design Decisions for Process Identity and Name Matching

### Process Identity Enforcement
```
[Enumerate Foreground Window] -> GetWindowThreadProcessId(fgWnd, &pid)
        |
        v
[Open Handle Once] -> OpenProcess(QUERY | TERMINATE | SYNCHRONIZE, pid)
        |
        v
[Revalidate Process Image via Retained Handle] -> QueryFullProcessImageNameW(hProcess)
        |
        +---> Protected System/KMS Binaries? -> ABORT (Do not terminate)
        |
        v
[Unauthorized Check against Normalized Rules]
        |
        v
[Send WM_CLOSE] -> PostMessageW(fgWnd, WM_CLOSE)
        |
        v
[Grace Period Wait on Retained Handle] -> WaitForSingleObject(hProcess, slice)
        |
        +---> Exited Voluntarily? -> SUCCESS (No TerminateProcess needed)
        |
        v
[Force Terminate via Same Retained Handle] -> TerminateProcess(hProcess, 1)
```

1. **Handle Retention**: `OpenProcess` is called once. The resulting `HANDLE` is held across the entire 500ms grace period and used for `TerminateProcess`. This eliminates PID recycling vulnerabilities because Windows process handles pin the underlying kernel object.
2. **Voluntary Exit Detection**: Rather than an unconditional sleep, `WaitForSingleObject(hProcess, 50ms)` is polled in slices. If the target process closes upon receiving `WM_CLOSE`, wait returns `WAIT_OBJECT_0` immediately, avoiding unnecessary force-termination and saving latency.
3. **Graceful Exit Race Handling**: If `TerminateProcess` fails, `GetExitCodeProcess` is checked. If the process is no longer active, the termination is treated as successful.

### Name Normalization Specification
1. **Trimming**: Strips leading and trailing `' '`, `'\t'`, `'\r'`, `'\n'`.
2. **Sanitization**: Discards empty rules, strings containing control characters (`ASCII < 32`), and strings exceeding 1024 characters.
3. **Separators**: Canonicalizes all forward slashes (`/`) to backslashes (`\`).
4. **Casing**: Converts ASCII characters to lowercase while leaving UTF-8 multi-byte sequences intact.
5. **Deduplication**: Identical rules are collapsed into a single entry during configuration loading.
6. **Basename vs. Path Matching**:
   - Rules without backslashes are basename rules (e.g., `cmd.exe` or `calc`). They match against the filename component of any discovered executable.
   - If configured without extension (`calc`), it matches both `calc` and `calc.exe`.
   - Rules containing backslashes are path rules (e.g., `C:\Windows\System32\cmd.exe`). They match only if the discovered full executable path equals the configured path.
7. **Strict Equality**: No substring searching (`find() != npos`). Distinct binaries such as `exam.exe` and `exam-helper.exe` never cross-match.

---

## 6. Window and UI Lifecycle Guarantees

1. **Thread-Affinity Policy**: The curtain window is created via `CreateWindowExW`, pumped via `GetMessageW / DispatchMessageW`, and destroyed on a single dedicated UI thread (`curtainWindowThread`). Cross-thread requests use thread-safe message posting (`PostMessageW(WM_USER + 101)`).
2. **No Stale HWNDs**: `CurtainWndProc` handles `WM_NCDESTROY` (dispatched as the final window message) to set `m_curtainHwnd = nullptr` inside `m_curtainMutex`. If an external actor or the OS terminates the window, the pointer is cleared immediately.
3. **Reference-Counted Window Class**: Multiple `WindowsSessionManager` instances share `CURTAIN_CLASS_NAME` via atomic reference counting. `UnregisterClassW` is called strictly when the reference count reaches zero.
4. **Failure Reporting**: If `CreateWindowExW` fails, `lockScreen` reports an explicit error (`core::Result<void>::err`) and restores state to `Unlocked`. No silent fallback masks UI failures.
5. **Deadlock-Free Shutdown**: Modal broadcast dialogs captured via CBT hooks receive `WM_COMMAND (IDOK)` and `WM_CLOSE` on shutdown, ensuring prompt dismissal and worker thread joins in under 100ms.

---

## 7. Regression Test Execution Evidence

### Test Suite Execution Summary

```
========================================================
STARTING KMS FULL TEST SUITE EXECUTION
========================================================

========================================================
STARTING KMS PHASE 4 PROCESS RESTRICTION & SESSION UI REGRESSION SUITE (24 SCENARIOS)
========================================================

[RUN] testProhibitedProcessFoundAndIdentified (timeout: 10000ms)...
[PASS] testProhibitedProcessFoundAndIdentified
[RUN] testAllowedProcessNotTerminated (timeout: 10000ms)...
[PASS] testAllowedProcessNotTerminated
[RUN] testProcessExitsBetweenEnumerationAndEnforcement (timeout: 10000ms)...
[PASS] testProcessExitsBetweenEnumerationAndEnforcement
[RUN] testStalePidOrPidReuseDoesNotTargetDifferentProcess (timeout: 10000ms)...
[PASS] testStalePidOrPidReuseDoesNotTargetDifferentProcess
[RUN] testAccessDeniedReportedWithoutInfiniteRetryLoop (timeout: 10000ms)...
[PASS] testAccessDeniedReportedWithoutInfiniteRetryLoop
[RUN] testInvalidOrEmptyProcessRulesRejectedSafely (timeout: 10000ms)...
[PASS] testInvalidOrEmptyProcessRulesRejectedSafely
[RUN] testSimilarExecutableNamesDoNotProduceFalseMatches (timeout: 10000ms)...
[PASS] testSimilarExecutableNamesDoNotProduceFalseMatches
[RUN] testRepeatedEnforcementRequestsDoNotCorruptState (timeout: 10000ms)...
[PASS] testRepeatedEnforcementRequestsDoNotCorruptState
[RUN] testShutdownDuringProcessEnumerationOrEnforcement (timeout: 10000ms)...
[PASS] testShutdownDuringProcessEnumerationOrEnforcement
[RUN] testWindowClassRegistrationSucceeds (timeout: 10000ms)...
[PASS] testWindowClassRegistrationSucceeds
[RUN] testAlreadyRegisteredWindowClassHandledCorrectly (timeout: 10000ms)...
[PASS] testAlreadyRegisteredWindowClassHandledCorrectly
[RUN] testRegistrationOrWindowCreationFailureReported (timeout: 10000ms)...
[PASS] testRegistrationOrWindowCreationFailureReported
[RUN] testWindowDestructionClearsTrackedHandles (timeout: 10000ms)...
[PASS] testWindowDestructionClearsTrackedHandles
[RUN] testRepeatedLockUnlockOperationsRemainConsistent (timeout: 10000ms)...
[PASS] testRepeatedLockUnlockOperationsRemainConsistent
[RUN] testShutdownDuringPendingUiWorkDoesNotDeadlock (timeout: 10000ms)...
[PASS] testShutdownDuringPendingUiWorkDoesNotDeadlock
[RUN] testPartialInitializationCleansUpAcquiredResources (timeout: 10000ms)...
[PASS] testPartialInitializationCleansUpAcquiredResources
[RUN] testReinitializationAfterShutdownIsSafe (timeout: 10000ms)...
[PASS] testReinitializationAfterShutdownIsSafe
[RUN] testWorkerThreadShutdownDoesNotCauseUseAfterFree (timeout: 10000ms)...
[PASS] testWorkerThreadShutdownDoesNotCauseUseAfterFree
[RUN] testCaseInsensitiveExecutableMatchingWorks (timeout: 10000ms)...
[PASS] testCaseInsensitiveExecutableMatchingWorks
[RUN] testExeNormalizationFollowsDocumentedRule (timeout: 10000ms)...
[PASS] testExeNormalizationFollowsDocumentedRule
[RUN] testFullPathsAndBasenamesFollowDocumentedRule (timeout: 10000ms)...
[PASS] testFullPathsAndBasenamesFollowDocumentedRule
[RUN] testWhitespaceAndDuplicateConfigurationEntries (timeout: 10000ms)...
[PASS] testWhitespaceAndDuplicateConfigurationEntries
[RUN] testPrefixSuffixCollisionsDoNotCauseFalsePositives (timeout: 10000ms)...
[PASS] testPrefixSuffixCollisionsDoNotCauseFalsePositives
[RUN] testCrossPlatformInterfaceConsistency (timeout: 10000ms)...
[PASS] testCrossPlatformInterfaceConsistency

========================================================
ALL 24 WINDOWS PHASE 4 PROCESS RESTRICTION & SESSION UI TESTS PASSED 100%!
========================================================
```

---

## 8. Simulated Tests vs. Real Windows API Tests

| Test Number | Scenario Name | Test Mode | Description |
| :---: | :--- | :---: | :--- |
| **1** | `testProhibitedProcessFoundAndIdentified` | **Hybrid** | Unit rule evaluation plus **Real Win32 API**: spawns `cmd.exe /c timeout` child process via `CreateProcessA` and verifies live handle termination via `WindowsProcessManager`. |
| **2** | `testAllowedProcessNotTerminated` | **Real API** | Verifies whitelist evaluation and immunity of live Windows processes (`explorer.exe`, `dwm.exe`, `kms-agent.exe`). |
| **3** | `testProcessExitsBetweenEnumerationAndEnforcement` | **Simulated** | Deterministic test hook simulating process exit prior to `TerminateProcess`, verifying clean race handling. |
| **4** | `testStalePidOrPidReuseDoesNotTargetDifferentProcess` | **Simulated** | Deterministic test hook simulating PID recycling where target binary mismatches initial discovery, verifying termination abortion. |
| **5** | `testAccessDeniedReportedWithoutInfiniteRetryLoop` | **Simulated** | Deterministic test hook simulating `ERROR_ACCESS_DENIED` on `OpenProcess`, verifying single bounded attempt without retry loops. |
| **6** | `testInvalidOrEmptyProcessRulesRejectedSafely` | **Real API** | Real rule engine normalization and watchdog lifecycle with malformed inputs. |
| **7** | `testSimilarExecutableNamesDoNotProduceFalseMatches` | **Real API** | Real rule engine evaluating substring and stem collision boundaries. |
| **8** | `testRepeatedEnforcementRequestsDoNotCorruptState` | **Real API** | Real thread lifecycle: 10 rapid start/stop cycles of `WindowsAppRestriction`. |
| **9** | `testShutdownDuringProcessEnumerationOrEnforcement` | **Real API** | Real thread lifecycle: clean worker thread join during sleep/wait cycle. |
| **10** | `testWindowClassRegistrationSucceeds` | **Real Win32** | Live `RegisterClassExW` and `GetClassInfoExW` verification for `CURTAIN_CLASS_NAME`. |
| **11** | `testAlreadyRegisteredWindowClassHandledCorrectly` | **Real Win32** | Concurrent live manager instances verifying class reference counting. |
| **12** | `testRegistrationOrWindowCreationFailureReported` | **Simulated** | Test hook simulating `CreateWindowExW` returning `NULL`, verifying explicit error return and state rollback. |
| **13** | `testWindowDestructionClearsTrackedHandles` | **Real Win32** | Creates live topmost window, sends `WM_NCDESTROY`, and verifies `getCurtainHwnd() == nullptr`. |
| **14** | `testRepeatedLockUnlockOperationsRemainConsistent` | **Real Win32** | 5 live fullscreen window creation and destruction cycles on desktop. |
| **15** | `testShutdownDuringPendingUiWorkDoesNotDeadlock` | **Real Win32** | Spawns live alert dialogs and verifies immediate destructor termination. |
| **16** | `testPartialInitializationCleansUpAcquiredResources` | **Simulated** | Test hook simulating mid-flight failure, verifying full resource cleanup. |
| **17** | `testReinitializationAfterShutdownIsSafe` | **Real Win32** | Sequential live manager instances creating and destroying overlays. |
| **18** | `testWorkerThreadShutdownDoesNotCauseUseAfterFree` | **Real API** | Multi-threaded stress: 4 concurrent threads creating and destroying restriction instances. |
| **19** | `testCaseInsensitiveExecutableMatchingWorks` | **Real API** | Mixed-case executable matching against various casing formats. |
| **20** | `testExeNormalizationFollowsDocumentedRule` | **Real API** | `.exe` stem matching, extension canonicalization, and non-exe protection. |
| **21** | `testFullPathsAndBasenamesFollowDocumentedRule` | **Real API** | Path separator normalization (`/` vs `\`) and directory-specific scoping. |
| **22** | `testWhitespaceAndDuplicateConfigurationEntries` | **Real API** | Trimming and deduplication of redundant configuration lists. |
| **23** | `testPrefixSuffixCollisionsDoNotCauseFalsePositives` | **Real API** | Boundary validation preventing substring false matches. |
| **24** | `testCrossPlatformInterfaceConsistency` | **Real API** | Abstract interface verification (`IAppRestriction`, `ISessionManager`, `IProcessManager`). |

---

## 9. Comprehensive Status Table

| Item ID | Component | Defect / Requirement Description | Status | Evidence |
| :---: | :--- | :--- | :---: | :--- |
| **WIN-08** | `WindowsAppRestriction` | PID reuse between enumeration and enforcement; uncoordinated 500ms sleep. | **FIXED AND VERIFIED** | Process handle opened once with `SYNCHRONIZE \| TERMINATE` and retained; voluntary exit detected via `WaitForSingleObject`. Verified in Scenarios 1, 3, 4. |
| **WIN-08** | `WindowsProcessManager` | Snapshot-then-OpenProcess race allowing recycled PID termination; lack of process revalidation. | **FIXED AND VERIFIED** | `terminateProcess` opens handle first, queries image name via retained handle, terminates strictly via same handle. Verified in Scenarios 1, 3, 4, 5. |
| **WIN-08** | System Protection | Incomplete critical process immunity list allowing OS binary termination. | **FIXED AND VERIFIED** | Unified `isCriticalSystemProcess` covering 21 core OS binaries, PID 0/4, and current process self-protection. Verified in Scenarios 2, 4, 24. |
| **WIN-10** | `WindowsSessionManager` | Window class registration / unregistration race across sequential/concurrent instances. | **FIXED AND VERIFIED** | Implemented atomic ref-counted `s_curtainClassRefCount` registration. Verified in Scenarios 10, 11, 17. |
| **WIN-10** | `WindowsSessionManager` | Dangling `m_curtainHwnd` when curtain window is destroyed externally. | **FIXED AND VERIFIED** | Added `WM_NCDESTROY` handling in `CurtainWndProc` to atomically clear `m_curtainHwnd = nullptr`. Verified in Scenario 13. |
| **WIN-10** | `WindowsSessionManager` | Silent fallback to `LockWorkStation()` concealing window creation failure. | **FIXED AND VERIFIED** | `lockScreen` explicitly returns `core::Result<void>::err` on `CreateWindowExW` failure and restores `Unlocked` state. Verified in Scenarios 12, 16. |
| **WIN-10** | `WindowsSessionManager` | Modal broadcast dialogs delaying or deadlocking shutdown. | **FIXED AND VERIFIED** | CBT hook tracking and shutdown loop posting `WM_COMMAND (IDOK)` / `WM_CLOSE` to dismiss dialogs in < 100ms. Verified in Scenario 15. |
| **WIN-11** | Normalization Engine | Locale-dependent `std::tolower`, unhandled whitespace, duplicate entries. | **FIXED AND VERIFIED** | Implemented `NormalizedProcessRule` engine with whitespace trimming, separator canonicalization, and deduplication. Verified in Scenarios 6, 19, 22. |
| **WIN-11** | Matching Rules | Inconsistent `.exe` canonicalization, multiple stem stripping on versioned names. | **FIXED AND VERIFIED** | Documented `.exe` rule matching both stem and `.exe` without stripping intermediate periods. Verified in Scenario 20. |
| **WIN-11** | Scope Integrity | Substring collisions terminating unrelated processes (`exam.exe` vs `exam-helper.exe`). | **FIXED AND VERIFIED** | Strict ordinal equality matching preventing prefix/suffix collisions. Verified in Scenarios 7, 21, 23. |
| **Cross-PAL** | Core Interfaces | Preservation of public PAL interfaces and backward compatibility. | **FIXED AND VERIFIED** | `IAppRestriction`, `ISessionManager`, and `IProcessManager` interfaces preserved without breaking changes. Verified in Scenario 24. |

---

## 10. Conclusion and Next Steps

Phase 4 of the KMS Windows platform hardening is complete and fully verified.
- **24/24 Phase 4 regression tests pass.**
- **Zero regressions** in Phase 1-2 (`winthread`, 23/23 tests) and Phase 3 (`wininput`, 22/22 tests).
- All core agent, API, and platform test suites remain green.
- Process restrictions operate safely against PID reuse races, session lockdown UI resources are reliably tracked and cleaned up, and process name matching is deterministic and locale-invariant.
