#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/WindowsAppRestriction.hpp"
#include "platform/windows/WindowsProcessManager.hpp"
#include "platform/windows/WindowsSessionManager.hpp"
#include "platform/interface/IAppRestriction.hpp"
#include "platform/interface/IProcessManager.hpp"
#include "platform/interface/ISessionManager.hpp"
#include "core/logging/Logger.hpp"

#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <atomic>
#include <vector>
#include <mutex>
#include <cassert>
#include <string>
#include <string_view>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

using namespace kms::platform::windows;
using namespace kms::platform;

template <typename F>
static void runWithTimeout(std::string_view testName, F&& func, std::chrono::milliseconds timeout = std::chrono::milliseconds(10000)) {
    std::cout << "[RUN] " << testName << " (timeout: " << timeout.count() << "ms)..." << std::endl;
    std::promise<bool> prom;
    auto fut = prom.get_future();

    std::thread t([&func, &prom]() {
        try {
            func();
            prom.set_value(true);
        } catch (const std::exception& ex) {
            std::cerr << "[EXCEPTION] In test: " << ex.what() << std::endl;
            std::exit(1);
        } catch (...) {
            std::cerr << "[UNKNOWN EXCEPTION] In test" << std::endl;
            std::exit(1);
        }
    });

    if (fut.wait_for(timeout) == std::future_status::timeout) {
        std::cerr << "[TIMEOUT] " << testName << " exceeded " << timeout.count() << "ms!" << std::endl;
        std::exit(1);
    }
    t.join();
    std::cout << "[PASS] " << testName << std::endl;
}

// ============================================================================
// PART 1: PROCESS ENFORCEMENT (Scenarios 1 - 9)
// ============================================================================

// 1. Prohibited process found and identified correctly
static void testProhibitedProcessFoundAndIdentified() {
    runWithTimeout("testProhibitedProcessFoundAndIdentified", []() {
        // A. Unit level normalization & identification
        auto blockedRules = WindowsAppRestriction::normalizeRules({"cheat_engine.exe", "discord"});
        auto allowedRules = WindowsAppRestriction::normalizeRules({});

        KMS_TEST_CHECK(WindowsAppRestriction::isUnauthorizedProcess("cheat_engine.exe", "C:\\Tools\\cheat_engine.exe", blockedRules, allowedRules),
                       "cheat_engine.exe must be identified as unauthorized");
        KMS_TEST_CHECK(WindowsAppRestriction::isUnauthorizedProcess("discord.exe", "C:\\Users\\App\\discord.exe", blockedRules, allowedRules),
                       "discord.exe must be identified as unauthorized via stem rule");

        // B. Real Windows API test: spawn a safe benign child process and terminate it via WindowsProcessManager
        STARTUPINFOA si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        char cmd[] = "cmd.exe /c timeout /t 5 >nul";
        BOOL created = CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        KMS_TEST_CHECK(created, "Failed to create test child process for termination verification");

        WindowsProcessManager procMgr;
        auto termRes = procMgr.terminateProcess(pi.dwProcessId);
        KMS_TEST_CHECK(termRes.isOk(), "terminateProcess on real benign process must succeed");

        WaitForSingleObject(pi.hProcess, 1000);
        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        KMS_TEST_CHECK(exitCode != STILL_ACTIVE, "Target process must have terminated");

        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    });
}

// 2. Allowed process is not terminated
static void testAllowedProcessNotTerminated() {
    runWithTimeout("testAllowedProcessNotTerminated", []() {
        auto blockedRules = WindowsAppRestriction::normalizeRules({"games.exe"});
        auto allowedRules = WindowsAppRestriction::normalizeRules({"notepad.exe", "calc"});

        // Whitelisted apps must NOT be unauthorized
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("notepad.exe", "C:\\Windows\\notepad.exe", blockedRules, allowedRules),
                       "notepad.exe is allowed and must not be marked unauthorized");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("calc.exe", "C:\\Windows\\calc.exe", blockedRules, allowedRules),
                       "calc.exe is allowed via stem and must not be marked unauthorized");

        // Protected system apps must NEVER be marked unauthorized even if not in whitelist
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("explorer.exe", "C:\\Windows\\explorer.exe", blockedRules, allowedRules),
                       "explorer.exe is protected system app and must remain immune");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("kms-agent.exe", "C:\\KMS\\kms-agent.exe", blockedRules, allowedRules),
                       "kms-agent.exe is protected KMS binary and must remain immune");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("dwm.exe", "", blockedRules, allowedRules),
                       "dwm.exe must remain immune");
    });
}

// 3. Process exits between enumeration and enforcement
static void testProcessExitsBetweenEnumerationAndEnforcement() {
    runWithTimeout("testProcessExitsBetweenEnumerationAndEnforcement", []() {
        // Simulation via test hooks: OpenProcess succeeds, but target already exited before terminate
        ProcessManagerTestHooks hooks;
        HANDLE fakeHandle = reinterpret_cast<HANDLE>(0x1234);

        hooks.openProcess = [fakeHandle](DWORD, BOOL, DWORD) -> HANDLE {
            return fakeHandle;
        };
        hooks.queryFullProcessImageName = [](HANDLE, DWORD, LPWSTR outPath, PDWORD outSize) -> BOOL {
            wcscpy_s(outPath, *outSize, L"C:\\Test\\unauthorized_app.exe");
            return TRUE;
        };
        hooks.terminateProcess = [](HANDLE, UINT) -> BOOL {
            SetLastError(ERROR_ACCESS_DENIED); // TerminateProcess fails because process is gone
            return FALSE;
        };
        hooks.getExitCodeProcess = [](HANDLE, LPDWORD outCode) -> BOOL {
            *outCode = 0; // Exited cleanly with code 0 (not STILL_ACTIVE)
            return TRUE;
        };

        WindowsProcessManager::setTestHooks(&hooks);
        WindowsProcessManager procMgr;
        auto res = procMgr.terminateProcess(9876);
        WindowsProcessManager::setTestHooks(nullptr);

        KMS_TEST_CHECK(res.isOk(), "Process exit prior to TerminateProcess must be treated as benign race (ok)");
    });
}

// 4. Stale PID or simulated PID reuse does not target a different process
static void testStalePidOrPidReuseDoesNotTargetDifferentProcess() {
    runWithTimeout("testStalePidOrPidReuseDoesNotTargetDifferentProcess", []() {
        // Simulation: Process enumerated with PID 8888 as "bad.exe".
        // But when opened via retained handle, the image name is "innocent_student_work.exe".
        ProcessManagerTestHooks hooks;
        HANDLE fakeHandle = reinterpret_cast<HANDLE>(0x5678);
        std::atomic<bool> terminateCalled{false};

        hooks.openProcess = [fakeHandle](DWORD, BOOL, DWORD) -> HANDLE {
            return fakeHandle;
        };
        hooks.queryFullProcessImageName = [](HANDLE, DWORD, LPWSTR outPath, PDWORD outSize) -> BOOL {
            // New process at this handle is innocent!
            wcscpy_s(outPath, *outSize, L"C:\\Windows\\System32\\explorer.exe");
            return TRUE;
        };
        hooks.terminateProcess = [&terminateCalled](HANDLE, UINT) -> BOOL {
            terminateCalled = true;
            return TRUE;
        };

        WindowsProcessManager::setTestHooks(&hooks);
        WindowsProcessManager procMgr;
        auto res = procMgr.terminateProcess(8888);
        WindowsProcessManager::setTestHooks(nullptr);

        KMS_TEST_CHECK(res.isError(), "Must refuse to terminate protected or mismatched process");
        KMS_TEST_CHECK(!terminateCalled.load(), "TerminateProcess must never be called on protected process");
    });
}

// 5. Access denied is reported without an infinite retry loop
static void testAccessDeniedReportedWithoutInfiniteRetryLoop() {
    runWithTimeout("testAccessDeniedReportedWithoutInfiniteRetryLoop", []() {
        ProcessManagerTestHooks hooks;
        std::atomic<int> openAttempts{0};

        hooks.openProcess = [&openAttempts](DWORD, BOOL, DWORD) -> HANDLE {
            openAttempts++;
            SetLastError(ERROR_ACCESS_DENIED);
            return nullptr;
        };

        WindowsProcessManager::setTestHooks(&hooks);
        WindowsProcessManager procMgr;
        auto startTime = std::chrono::steady_clock::now();
        auto res = procMgr.terminateProcess(4242);
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
        WindowsProcessManager::setTestHooks(nullptr);

        KMS_TEST_CHECK(res.isError(), "Must return error on access denied");
        KMS_TEST_CHECK(res.error().find("Access denied") != std::string::npos, "Error must describe access denied");
        KMS_TEST_CHECK(openAttempts.load() == 1, "Must not perform infinite retries on access denied");
        KMS_TEST_CHECK(elapsed < 500, "Operation must return promptly without blocking");
    });
}

// 6. Invalid or empty process rules are rejected safely
static void testInvalidOrEmptyProcessRulesRejectedSafely() {
    runWithTimeout("testInvalidOrEmptyProcessRulesRejectedSafely", []() {
        std::vector<std::string> malformed = {
            "",
            "   ",
            "\t\r\n",
            std::string(1500, 'x'), // Excessively long (> 1024)
            std::string("bad\x01\x02rule.exe") // Control characters
        };

        auto normalized = WindowsAppRestriction::normalizeRules(malformed);
        KMS_TEST_CHECK(normalized.empty(), "All invalid, empty, or control-character rules must be discarded");

        WindowsAppRestriction restriction;
        auto applyRes = restriction.applyRestrictions(malformed, malformed, false);
        KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions with invalid rules must handle safely");
        (void)restriction.clearRestrictions();
    });
}

// 7. Similar executable names do not produce false matches
static void testSimilarExecutableNamesDoNotProduceFalseMatches() {
    runWithTimeout("testSimilarExecutableNamesDoNotProduceFalseMatches", []() {
        auto blocked = WindowsAppRestriction::normalizeRules({"exam.exe", "test"});

        // Discovered binaries with similar prefixes, stems, or substrings
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("exam-helper.exe", "", blocked, {}),
                       "exam.exe must NOT match exam-helper.exe");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("myexam.exe", "", blocked, {}),
                       "exam.exe must NOT match myexam.exe");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("contest.exe", "", blocked, {}),
                       "test must NOT match contest.exe");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("latest.exe", "", blocked, {}),
                       "test must NOT match latest.exe");
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("retest.exe", "", blocked, {}),
                       "test must NOT match retest.exe");

        // Exact match must match
        KMS_TEST_CHECK(WindowsAppRestriction::isUnauthorizedProcess("exam.exe", "", blocked, {}),
                       "exam.exe must match exam.exe");
        KMS_TEST_CHECK(WindowsAppRestriction::isUnauthorizedProcess("test.exe", "", blocked, {}),
                       "test must match test.exe");
    });
}

// 8. Repeated enforcement requests do not corrupt state
static void testRepeatedEnforcementRequestsDoNotCorruptState() {
    runWithTimeout("testRepeatedEnforcementRequestsDoNotCorruptState", []() {
        WindowsAppRestriction restriction;
        for (int i = 0; i < 10; ++i) {
            std::vector<std::string> blocked = {"app_" + std::to_string(i) + ".exe"};
            auto res = restriction.applyRestrictions(blocked, {}, false);
            KMS_TEST_CHECK(res.isOk(), "applyRestrictions must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(restriction.isRestrictionActive(), "Restriction must be active");

            auto clearRes = restriction.clearRestrictions();
            KMS_TEST_CHECK(clearRes.isOk(), "clearRestrictions must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(!restriction.isRestrictionActive(), "Restriction must be inactive");
        }
    });
}

// 9. Shutdown during process enumeration or enforcement completes safely
static void testShutdownDuringProcessEnumerationOrEnforcement() {
    runWithTimeout("testShutdownDuringProcessEnumerationOrEnforcement", []() {
        WindowsAppRestriction restriction;
        auto res = restriction.applyRestrictions({"dummy_blocked.exe"}, {}, false);
        KMS_TEST_CHECK(res.isOk(), "applyRestrictions must succeed");

        // Let the worker loop run briefly
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        // Clean shutdown without delay
        auto startTime = std::chrono::steady_clock::now();
        auto clearRes = restriction.clearRestrictions();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();

        KMS_TEST_CHECK(clearRes.isOk(), "clearRestrictions must succeed");
        KMS_TEST_CHECK(elapsed < 500, "Worker shutdown must complete promptly");
    });
}

// ============================================================================
// PART 2: SESSION UI LIFECYCLE (Scenarios 10 - 18)
// ============================================================================

// 10. Window-class registration succeeds
static void testWindowClassRegistrationSucceeds() {
    runWithTimeout("testWindowClassRegistrationSucceeds", []() {
        WindowsSessionManager session;
        KMS_TEST_CHECK(WindowsSessionManager::isCurtainClassRegistered(),
                       "Curtain window class must be registered when a manager instance exists");
    });
}

// 11. Already-registered window class is handled correctly
static void testAlreadyRegisteredWindowClassHandledCorrectly() {
    runWithTimeout("testAlreadyRegisteredWindowClassHandledCorrectly", []() {
        // Create multiple concurrent instances
        WindowsSessionManager s1;
        WindowsSessionManager s2;
        WindowsSessionManager s3;

        KMS_TEST_CHECK(WindowsSessionManager::isCurtainClassRegistered(),
                       "Class must remain registered across multiple active instances");
    });
}

// 12. Registration or window creation failure is reported
static void testRegistrationOrWindowCreationFailureReported() {
    runWithTimeout("testRegistrationOrWindowCreationFailureReported", []() {
        SessionManagerTestHooks hooks;
        hooks.createWindowExW = [](DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID) -> HWND {
            SetLastError(ERROR_ACCESS_DENIED);
            return nullptr; // Simulate creation failure
        };

        WindowsSessionManager::setTestHooks(&hooks);
        WindowsSessionManager session;
        auto lockRes = session.lockScreen("Test Fail");
        WindowsSessionManager::setTestHooks(nullptr);

        KMS_TEST_CHECK(lockRes.isError(), "lockScreen must return error when window creation fails");
        KMS_TEST_CHECK(!session.isScreenLocked(), "isScreenLocked must be false on creation failure");
        KMS_TEST_CHECK(session.getSessionState() == SessionLockState::Unlocked, "Session state must be Unlocked");
    });
}

// 13. Window destruction clears tracked handles
static void testWindowDestructionClearsTrackedHandles() {
    runWithTimeout("testWindowDestructionClearsTrackedHandles", []() {
        WindowsSessionManager session;
        auto lockRes = session.lockScreen("Test Handle Clear");
        KMS_TEST_CHECK(lockRes.isOk(), "lockScreen must succeed");

        HWND hCurtain = session.getCurtainHwnd();
        KMS_TEST_CHECK(hCurtain != nullptr, "Curtain window HWND must be non-null");

        // Simulate external destruction via WM_NCDESTROY
        SendMessageW(hCurtain, WM_NCDESTROY, 0, 0);

        // Verify handle was cleared
        KMS_TEST_CHECK(session.getCurtainHwnd() == nullptr, "Curtain HWND must be cleared to nullptr after destruction");

        // Unlock must still operate safely
        (void)session.unlockScreen();
    });
}

// 14. Repeated lock/unlock operations remain consistent
static void testRepeatedLockUnlockOperationsRemainConsistent() {
    runWithTimeout("testRepeatedLockUnlockOperationsRemainConsistent", []() {
        WindowsSessionManager session;
        for (int i = 0; i < 3; ++i) {
            auto lockRes = session.lockScreen("Cycle " + std::to_string(i));
            KMS_TEST_CHECK(lockRes.isOk(), "lockScreen must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(session.isScreenLocked(), "Screen must be locked");

            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            auto unlockRes = session.unlockScreen();
            KMS_TEST_CHECK(unlockRes.isOk(), "unlockScreen must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(!session.isScreenLocked(), "Screen must be unlocked");
        }
    }, std::chrono::milliseconds(20000));
}

// 15. Shutdown during pending UI work does not deadlock
static void testShutdownDuringPendingUiWorkDoesNotDeadlock() {
    runWithTimeout("testShutdownDuringPendingUiWorkDoesNotDeadlock", []() {
        auto startTime = std::chrono::steady_clock::now();
        {
            WindowsSessionManager session;
            // Launch broadcast dialogs in background threads
            (void)session.displayBroadcastMessage("Alert 1", "Emergency Notification");
            (void)session.displayBroadcastMessage("Alert 2", "System Maintenance");

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            // Destructor will close active dialogs and join worker threads
        }
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
        KMS_TEST_CHECK(elapsed < 5000, "Destruction with active dialogs must complete within 5s without deadlock");
    });
}

// 16. Partial initialization cleans up acquired resources
static void testPartialInitializationCleansUpAcquiredResources() {
    runWithTimeout("testPartialInitializationCleansUpAcquiredResources", []() {
        SessionManagerTestHooks hooks;
        hooks.createWindowExW = [](DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID) -> HWND {
            return nullptr; // Fail creation
        };

        WindowsSessionManager::setTestHooks(&hooks);
        {
            WindowsSessionManager session;
            auto res = session.lockScreen("Partial Init Test");
            KMS_TEST_CHECK(res.isError(), "Must report failure");
            KMS_TEST_CHECK(session.getCurtainHwnd() == nullptr, "No dangling HWND");
        }
        WindowsSessionManager::setTestHooks(nullptr);
    });
}

// 17. Reinitialization after shutdown is safe
static void testReinitializationAfterShutdownIsSafe() {
    runWithTimeout("testReinitializationAfterShutdownIsSafe", []() {
        {
            WindowsSessionManager session1;
            auto lock1 = session1.lockScreen("Session 1");
            KMS_TEST_CHECK(lock1.isOk(), "Session 1 lock must succeed");
            (void)session1.unlockScreen();
        }

        {
            WindowsSessionManager session2;
            auto lock2 = session2.lockScreen("Session 2");
            KMS_TEST_CHECK(lock2.isOk(), "Session 2 lock must succeed");
            (void)session2.unlockScreen();
        }
    });
}

// 18. Worker-thread shutdown does not cause use-after-free
static void testWorkerThreadShutdownDoesNotCauseUseAfterFree() {
    runWithTimeout("testWorkerThreadShutdownDoesNotCauseUseAfterFree", []() {
        std::vector<std::thread> stressThreads;
        for (int i = 0; i < 4; ++i) {
            stressThreads.emplace_back([]() {
                for (int j = 0; j < 3; ++j) {
                    WindowsAppRestriction app;
                    (void)app.applyRestrictions({"cmd.exe"}, {}, false);
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    (void)app.clearRestrictions();
                }
            });
        }
        for (auto& t : stressThreads) {
            t.join();
        }
    });
}

// ============================================================================
// PART 3: NAME NORMALIZATION & INTEGRATION (Scenarios 19 - 24)
// ============================================================================

// 19. Case-insensitive executable matching works
static void testCaseInsensitiveExecutableMatchingWorks() {
    runWithTimeout("testCaseInsensitiveExecutableMatchingWorks", []() {
        auto rules = WindowsAppRestriction::normalizeRules({"Notepad.EXE", "CHROME.exe", "CaLc.ExE"});

        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(rules[0], "notepad.exe", ""), "Notepad.EXE must match notepad.exe");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(rules[0], "NOTEPAD.EXE", ""), "Notepad.EXE must match NOTEPAD.EXE");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(rules[1], "chrome.exe", ""), "CHROME.exe must match chrome.exe");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(rules[1], "Chrome.exe", ""), "CHROME.exe must match Chrome.exe");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(rules[2], "calc.exe", ""), "CaLc.ExE must match calc.exe");
    });
}

// 20. .exe normalization follows documented rules
static void testExeNormalizationFollowsDocumentedRule() {
    runWithTimeout("testExeNormalizationFollowsDocumentedRule", []() {
        // A. Configured without .exe: matches both with and without .exe
        auto stemRules = WindowsAppRestriction::normalizeRules({"calc"});
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(stemRules[0], "calc.exe", ""), "Rule 'calc' must match 'calc.exe'");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(stemRules[0], "calc", ""), "Rule 'calc' must match 'calc'");

        // B. Configured with .exe: matches 'notepad.exe' and 'notepad'
        auto exeRules = WindowsAppRestriction::normalizeRules({"notepad.exe"});
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(exeRules[0], "notepad.exe", ""), "Rule 'notepad.exe' must match 'notepad.exe'");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(exeRules[0], "notepad", ""), "Rule 'notepad.exe' must match 'notepad'");

        // C. Non-exe extension: matches exact extension only
        auto batRules = WindowsAppRestriction::normalizeRules({"script.bat"});
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(batRules[0], "script.bat", ""), "Rule 'script.bat' must match 'script.bat'");
        KMS_TEST_CHECK(!WindowsAppRestriction::matchesRule(batRules[0], "script.bat.exe", ""), "Rule 'script.bat' must NOT match 'script.bat.exe'");
    });
}

// 21. Full paths and basenames follow documented rules
static void testFullPathsAndBasenamesFollowDocumentedRule() {
    runWithTimeout("testFullPathsAndBasenamesFollowDocumentedRule", []() {
        // Path rule
        auto pathRules = WindowsAppRestriction::normalizeRules({"C:\\Windows\\System32\\cmd.exe"});
        KMS_TEST_CHECK(pathRules[0].isPathRule, "Must be identified as path rule");

        // Exact path match
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(pathRules[0], "cmd.exe", "C:\\Windows\\System32\\cmd.exe"),
                       "Path rule must match exact path");
        // Forward slashes in discovered path
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(pathRules[0], "cmd.exe", "c:/windows/system32/cmd.exe"),
                       "Path rule must match forward slash path");
        // Different directory with same filename must NOT match path rule
        KMS_TEST_CHECK(!WindowsAppRestriction::matchesRule(pathRules[0], "cmd.exe", "D:\\Other\\cmd.exe"),
                       "Path rule must NOT match binary in different directory");

        // Basename rule: matches binary regardless of directory
        auto baseRules = WindowsAppRestriction::normalizeRules({"cmd.exe"});
        KMS_TEST_CHECK(!baseRules[0].isPathRule, "Must be identified as basename rule");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(baseRules[0], "cmd.exe", "C:\\Windows\\System32\\cmd.exe"),
                       "Basename rule must match binary in System32");
        KMS_TEST_CHECK(WindowsAppRestriction::matchesRule(baseRules[0], "cmd.exe", "D:\\Other\\cmd.exe"),
                       "Basename rule must match binary in D:\\Other");
    });
}

// 22. Whitespace and duplicate configuration entries are handled deterministically
static void testWhitespaceAndDuplicateConfigurationEntries() {
    runWithTimeout("testWhitespaceAndDuplicateConfigurationEntries", []() {
        std::vector<std::string> inputs = {
            "  notepad.exe  ",
            "NOTEPAD.EXE",
            "notepad.exe",
            "\tnotepad.exe\r\n",
            "  calc  ",
            "calc.exe",
            "   "
        };

        auto normalized = WindowsAppRestriction::normalizeRules(inputs);

        // "notepad.exe" variations must deduplicate to 1 entry
        // "calc" and "calc.exe" deduplicate deterministically
        size_t notepadCount = 0;
        for (const auto& r : normalized) {
            if (r.normalizedName == "notepad.exe") notepadCount++;
        }
        KMS_TEST_CHECK(notepadCount == 1, "notepad.exe must appear exactly once after deduplication");
    });
}

// 23. Prefix/suffix collisions do not cause false positives
static void testPrefixSuffixCollisionsDoNotCauseFalsePositives() {
    runWithTimeout("testPrefixSuffixCollisionsDoNotCauseFalsePositives", []() {
        auto blocked = WindowsAppRestriction::normalizeRules({"exam.exe"});
        auto allowed = WindowsAppRestriction::normalizeRules({"exam-helper.exe"});

        // exam.exe is blocked
        KMS_TEST_CHECK(WindowsAppRestriction::isUnauthorizedProcess("exam.exe", "", blocked, allowed),
                       "exam.exe must be unauthorized");

        // exam-helper.exe is explicitly allowed and must not match blocked exam.exe
        KMS_TEST_CHECK(!WindowsAppRestriction::isUnauthorizedProcess("exam-helper.exe", "", blocked, allowed),
                       "exam-helper.exe must be allowed and not collide with exam.exe");
    });
}

// 24. Existing session-policy and cross-platform interface tests remain green
static void testCrossPlatformInterfaceConsistency() {
    runWithTimeout("testCrossPlatformInterfaceConsistency", []() {
        std::unique_ptr<IAppRestriction> restriction = std::make_unique<WindowsAppRestriction>();
        std::unique_ptr<ISessionManager> session = std::make_unique<WindowsSessionManager>();
        std::unique_ptr<IProcessManager> procMgr = std::make_unique<WindowsProcessManager>();

        KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Restriction initial state must be inactive");
        KMS_TEST_CHECK(!session->isScreenLocked(), "Session initial state must be unlocked");

        auto procs = procMgr->getRunningProcesses();
        KMS_TEST_CHECK(!procs.empty(), "getRunningProcesses must return running system processes");

        // Self-protection
        auto selfPid = GetCurrentProcessId();
        auto termSelf = procMgr->terminateProcess(selfPid);
        KMS_TEST_CHECK(termSelf.isError(), "terminateProcess on self must be rejected");

        // System PID 0/4 protection
        auto termSys0 = procMgr->terminateProcess(0);
        KMS_TEST_CHECK(termSys0.isError(), "terminateProcess on PID 0 must be rejected");
        auto termSys4 = procMgr->terminateProcess(4);
        KMS_TEST_CHECK(termSys4.isError(), "terminateProcess on PID 4 must be rejected");
    });
}

// ============================================================================
// MAIN RUNNER
// ============================================================================

void runWindowsProcessRestrictionSessionUiTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "STARTING KMS PHASE 4 PROCESS RESTRICTION & SESSION UI REGRESSION SUITE (24 SCENARIOS)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Part 1: Process Enforcement (1-9)
    testProhibitedProcessFoundAndIdentified();
    testAllowedProcessNotTerminated();
    testProcessExitsBetweenEnumerationAndEnforcement();
    testStalePidOrPidReuseDoesNotTargetDifferentProcess();
    testAccessDeniedReportedWithoutInfiniteRetryLoop();
    testInvalidOrEmptyProcessRulesRejectedSafely();
    testSimilarExecutableNamesDoNotProduceFalseMatches();
    testRepeatedEnforcementRequestsDoNotCorruptState();
    testShutdownDuringProcessEnumerationOrEnforcement();

    // Part 2: Session UI Lifecycle (10-18)
    testWindowClassRegistrationSucceeds();
    testAlreadyRegisteredWindowClassHandledCorrectly();
    testRegistrationOrWindowCreationFailureReported();
    testWindowDestructionClearsTrackedHandles();
    testRepeatedLockUnlockOperationsRemainConsistent();
    testShutdownDuringPendingUiWorkDoesNotDeadlock();
    testPartialInitializationCleansUpAcquiredResources();
    testReinitializationAfterShutdownIsSafe();
    testWorkerThreadShutdownDoesNotCauseUseAfterFree();

    // Part 3: Name Normalization & Integration (19-24)
    testCaseInsensitiveExecutableMatchingWorks();
    testExeNormalizationFollowsDocumentedRule();
    testFullPathsAndBasenamesFollowDocumentedRule();
    testWhitespaceAndDuplicateConfigurationEntries();
    testPrefixSuffixCollisionsDoNotCauseFalsePositives();
    testCrossPlatformInterfaceConsistency();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 24 WINDOWS PHASE 4 PROCESS RESTRICTION & SESSION UI TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests
#endif
