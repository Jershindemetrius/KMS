#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>
#include <psapi.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsAppRestriction.hpp"
#include "core/common/Types.hpp"
#include "core/logging/Logger.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <future>

namespace kms::platform::windows {

static const ProcessRestrictionTestHooks* s_testHooks = nullptr;

void WindowsAppRestriction::setTestHooks(const ProcessRestrictionTestHooks* hooks) {
    s_testHooks = hooks;
}

static std::string trimString(std::string_view str) {
    size_t first = 0;
    while (first < str.size() && (str[first] == ' ' || str[first] == '\t' || str[first] == '\r' || str[first] == '\n')) {
        ++first;
    }
    if (first == str.size()) return "";
    size_t last = str.size() - 1;
    while (last > first && (str[last] == ' ' || str[last] == '\t' || str[last] == '\r' || str[last] == '\n')) {
        --last;
    }
    return std::string(str.substr(first, last - first + 1));
}

static std::string toLowerAscii(std::string_view str) {
    std::string result;
    result.reserve(str.size());
    for (char c : str) {
        if (c >= 'A' && c <= 'Z') {
            result.push_back(static_cast<char>(c + ('a' - 'A')));
        } else {
            result.push_back(c);
        }
    }
    return result;
}

static std::string normalizeSeparators(std::string_view str) {
    std::string result(str);
    for (char& c : result) {
        if (c == '/') c = '\\';
    }
    return result;
}

std::vector<NormalizedProcessRule> WindowsAppRestriction::normalizeRules(const std::vector<std::string>& inputs) {
    std::vector<NormalizedProcessRule> rules;
    for (const auto& rawInput : inputs) {
        std::string trimmed = trimString(rawInput);
        if (trimmed.empty() || trimmed.size() > 1024) {
            continue;
        }

        bool hasControl = false;
        for (char c : trimmed) {
            if (static_cast<unsigned char>(c) < 32) {
                hasControl = true;
                break;
            }
        }
        if (hasControl) continue;

        std::string lowerWithSeps = toLowerAscii(normalizeSeparators(trimmed));
        NormalizedProcessRule rule;
        rule.raw = rawInput;

        size_t lastSep = lowerWithSeps.rfind('\\');
        if (lastSep != std::string::npos) {
            rule.isPathRule = true;
            rule.normalizedPath = lowerWithSeps;
            rule.normalizedName = lowerWithSeps.substr(lastSep + 1);
            if (rule.normalizedName.empty()) {
                continue;
            }
            if (rule.normalizedName.rfind('.') == std::string::npos) {
                rule.matchStemAlso = true;
            }
        } else {
            rule.isPathRule = false;
            rule.normalizedName = lowerWithSeps;
            rule.normalizedPath = "";
            if (rule.normalizedName.rfind('.') == std::string::npos) {
                rule.matchStemAlso = true;
            }
        }

        bool isDuplicate = false;
        for (const auto& existing : rules) {
            if (existing.isPathRule == rule.isPathRule &&
                existing.normalizedName == rule.normalizedName &&
                existing.normalizedPath == rule.normalizedPath &&
                existing.matchStemAlso == rule.matchStemAlso) {
                isDuplicate = true;
                break;
            }
        }
        if (!isDuplicate) {
            rules.push_back(std::move(rule));
        }
    }
    return rules;
}

bool WindowsAppRestriction::matchesRule(const NormalizedProcessRule& rule,
                                        std::string_view exeName,
                                        std::string_view fullPath) {
    std::string lowerExe = toLowerAscii(exeName);
    std::string lowerPath = toLowerAscii(normalizeSeparators(fullPath));

    if (rule.isPathRule) {
        if (!lowerPath.empty()) {
            if (lowerPath == rule.normalizedPath) {
                return true;
            }
            if (rule.matchStemAlso && lowerPath == (rule.normalizedPath + ".exe")) {
                return true;
            }
        }
        return false;
    }

    if (lowerExe == rule.normalizedName) {
        return true;
    }
    if (rule.matchStemAlso && lowerExe == (rule.normalizedName + ".exe")) {
        return true;
    }
    if (rule.normalizedName.size() > 4 &&
        rule.normalizedName.rfind(".exe") == (rule.normalizedName.size() - 4)) {
        std::string_view ruleStem(rule.normalizedName.data(), rule.normalizedName.size() - 4);
        if (lowerExe == ruleStem) {
            return true;
        }
    }
    return false;
}

bool WindowsAppRestriction::isCriticalSystemApp(std::string_view exeName) {
    static const char* const criticalSystemApps[] = {
        "smss.exe", "csrss.exe", "wininit.exe", "services.exe",
        "lsass.exe", "svchost.exe", "winlogon.exe", "explorer.exe",
        "dwm.exe", "fontdrvhost.exe", "sihost.exe", "taskhostw.exe",
        "shellexperiencehost.exe", "searchhost.exe", "ctfmon.exe",
        "conhost.exe", "kms-agent.exe", "kms-server.exe",
        "kms-console.exe", "kms_unit_tests.exe", "kms-setup.exe",
        "system"
    };
    for (const auto* sys : criticalSystemApps) {
        if (core::iequals(exeName, sys)) return true;
        std::string_view sysView(sys);
        if (sysView.ends_with(".exe") && core::iequals(exeName, sysView.substr(0, sysView.size() - 4))) {
            return true;
        }
    }
    return false;
}

bool WindowsAppRestriction::isUnauthorizedProcess(
    std::string_view exeName,
    std::string_view fullPath,
    const std::vector<NormalizedProcessRule>& blocked,
    const std::vector<NormalizedProcessRule>& allowed
) {
    if (exeName.empty()) return false;
    if (isCriticalSystemApp(exeName)) return false;

    for (const auto& bRule : blocked) {
        if (matchesRule(bRule, exeName, fullPath)) {
            return true;
        }
    }

    if (!allowed.empty()) {
        bool isAllowed = false;
        for (const auto& aRule : allowed) {
            if (matchesRule(aRule, exeName, fullPath)) {
                isAllowed = true;
                break;
            }
        }
        if (!isAllowed) {
            return true;
        }
    }

    return false;
}

WindowsAppRestriction::WindowsAppRestriction() = default;

WindowsAppRestriction::~WindowsAppRestriction() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);
    stopWorkerInternal();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps.clear();
    m_allowedApps.clear();
    m_normalizedBlocked.clear();
    m_normalizedAllowed.clear();
    m_blockAppSwitching = false;
}

void WindowsAppRestriction::stopWorkerInternal() {
    std::thread threadToJoin;
    std::thread hookThreadToJoin;
    HHOOK hookToUnhook = nullptr;
    DWORD hookThreadId = 0;
    
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isActive && !m_workerThread.joinable() && !m_keyboardHookThread.joinable()) {
            return;
        }
        m_stopRequested = true;
        m_isActive = false;

        // Unhook the keyboard hook if installed - this will cause GetMessage to return
        if (m_keyboardHook) {
            hookToUnhook = m_keyboardHook;
            m_keyboardHook = nullptr;
        }
        hookThreadId = m_keyboardHookThreadId;

        {
            std::lock_guard<std::mutex> sLock(m_sleepMutex);
            m_sleepCv.notify_all();
        }

        if (m_workerThread.joinable()) {
            threadToJoin = std::move(m_workerThread);
        }
        if (m_keyboardHookThread.joinable()) {
            hookThreadToJoin = std::move(m_keyboardHookThread);
        }
    }

    // Unhook outside the lock to avoid deadlock
    if (hookToUnhook) {
        UnhookWindowsHookEx(hookToUnhook);
    }

    // Post quit message to hook thread to wake up GetMessage
    if (hookThreadId != 0) {
        PostThreadMessage(hookThreadId, WM_QUIT, 0, 0);
    }

    // Join with timeout to avoid hanging
    if (threadToJoin.joinable()) {
        if (std::this_thread::get_id() != threadToJoin.get_id()) {
            auto future = std::async(std::launch::async, [&]() { threadToJoin.join(); });
            if (future.wait_for(std::chrono::seconds(3)) == std::future_status::timeout) {
                core::Logger::instance().warn("Monitor worker thread did not join within 3 seconds, detaching.");
                threadToJoin.detach();
            }
        } else {
            threadToJoin.detach();
        }
    }
    if (hookThreadToJoin.joinable()) {
        if (std::this_thread::get_id() != hookThreadToJoin.get_id()) {
            auto future = std::async(std::launch::async, [&]() { hookThreadToJoin.join(); });
            if (future.wait_for(std::chrono::seconds(3)) == std::future_status::timeout) {
                core::Logger::instance().warn("Keyboard hook thread did not join within 3 seconds, detaching.");
                hookThreadToJoin.detach();
            }
        } else {
            hookThreadToJoin.detach();
        }
    }
    
    // Reset ready flag
    m_keyboardHookReady = false;
}

core::Result<void> WindowsAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    stopWorkerInternal();

    auto normBlocked = normalizeRules(blockedApps);
    auto normAllowed = normalizeRules(allowedApps);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps = blockedApps;
        m_allowedApps = allowedApps;
        m_normalizedBlocked = std::move(normBlocked);
        m_normalizedAllowed = std::move(normAllowed);
        m_blockAppSwitching = blockAppSwitching;
        m_stopRequested = false;
        m_isActive = true;
        m_keyboardHookReady = false;
        m_workerThread = std::thread(&WindowsAppRestriction::monitorWorker, this);
        if (blockAppSwitching) {
            m_keyboardHookThread = std::thread(&WindowsAppRestriction::keyboardHookWorker, this);
            // Wait for hook thread to be ready
            std::unique_lock<std::mutex> readyLock(m_hookReadyMutex);
            m_hookReadyCv.wait_for(readyLock, std::chrono::seconds(5), [this] { return m_keyboardHookReady.load(); });
        }
    }

    core::Logger::instance().info("Application lockdown watchdog started (Blocked rules: " +
                                  std::to_string(m_normalizedBlocked.size()) + ", Allowed rules: " +
                                  std::to_string(m_normalizedAllowed.size()) + 
                                  (blockAppSwitching ? ", App switching: BLOCKED" : "") + ")");

    return core::Result<void>::ok();
}

core::Result<void> WindowsAppRestriction::clearRestrictions() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    stopWorkerInternal();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_normalizedBlocked.clear();
        m_normalizedAllowed.clear();
        m_blockAppSwitching = false;
    }

    core::Logger::instance().info("Application lockdown watchdog cleared.");
    return core::Result<void>::ok();
}

bool WindowsAppRestriction::administratorOverrideRelease() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    bool wasActive = m_isActive.load(std::memory_order_relaxed);
    if (wasActive) {
        stopWorkerInternal();

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_blockedApps.clear();
            m_allowedApps.clear();
            m_normalizedBlocked.clear();
            m_normalizedAllowed.clear();
            m_blockAppSwitching = false;
        }

        core::Logger::instance().warn("Administrator override: all application restrictions forcefully released.");
    }
    return wasActive;
}

bool WindowsAppRestriction::isRestrictionActive() const noexcept {
    return m_isActive.load(std::memory_order_relaxed);
}

void WindowsAppRestriction::monitorWorker() {
    while (!m_stopRequested.load(std::memory_order_relaxed)) {
        HWND fgWnd = nullptr;
        if (s_testHooks && s_testHooks->getForegroundWindow) {
            fgWnd = s_testHooks->getForegroundWindow();
        } else {
            fgWnd = GetForegroundWindow();
        }

        if (fgWnd && fgWnd != GetDesktopWindow() && fgWnd != GetShellWindow()) {
            DWORD pid = 0;
            if (s_testHooks && s_testHooks->getWindowThreadProcessId) {
                s_testHooks->getWindowThreadProcessId(fgWnd, &pid);
            } else {
                GetWindowThreadProcessId(fgWnd, &pid);
            }

            if (pid != 0 && pid != 4 && pid != GetCurrentProcessId()) {
                HANDLE hProcess = nullptr;
                bool canTerminate = true;
                if (s_testHooks && s_testHooks->openProcess) {
                    hProcess = s_testHooks->openProcess(
                        PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
                } else {
                    hProcess = OpenProcess(
                        PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
                    if (!hProcess) {
                        DWORD openErr = GetLastError();
                        if (openErr == ERROR_ACCESS_DENIED) {
                            hProcess = OpenProcess(
                                PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
                            canTerminate = false;
                            if (!hProcess) {
                                hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                            }
                        }
                    }
                }

                if (hProcess) {
                    struct HandleGuard {
                        HANDLE h;
                        ~HandleGuard() {
                            if (h && (!s_testHooks || !s_testHooks->openProcess)) {
                                CloseHandle(h);
                            }
                        }
                    } guard{hProcess};

                    FILETIME creationTime{}, exitTime{}, kernelTime{}, userTime{};
                    if (s_testHooks && s_testHooks->getProcessTimes) {
                        s_testHooks->getProcessTimes(hProcess, &creationTime, &exitTime, &kernelTime, &userTime);
                    } else {
                        GetProcessTimes(hProcess, &creationTime, &exitTime, &kernelTime, &userTime);
                    }

                    wchar_t fullPath[MAX_PATH]{};
                    DWORD size = MAX_PATH;
                    BOOL queryOk = FALSE;
                    if (s_testHooks && s_testHooks->queryFullProcessImageName) {
                        queryOk = s_testHooks->queryFullProcessImageName(hProcess, 0, fullPath, &size);
                    } else {
                        queryOk = QueryFullProcessImageNameW(hProcess, 0, fullPath, &size);
                    }

                    if (queryOk) {
                        std::filesystem::path exePath(fullPath);
                        std::string exeName = exePath.filename().string();
                        char fullPathUtf8[MAX_PATH * 3]{};
                        WideCharToMultiByte(CP_UTF8, 0, fullPath, -1, fullPathUtf8, sizeof(fullPathUtf8), nullptr, nullptr);
                        std::string fullPathStr = fullPathUtf8;

                        bool isUnauthorized = false;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            isUnauthorized = isUnauthorizedProcess(
                                exeName, fullPathStr, m_normalizedBlocked, m_normalizedAllowed);
                        }

                        if (isUnauthorized) {
                            core::Logger::instance().warn("Restricted application window detected: " + exeName +
                                                         " (PID " + std::to_string(pid) + ") - enforcing boundary.");
                            ShowWindow(fgWnd, SW_MINIMIZE);
                            PostMessageW(fgWnd, WM_CLOSE, 0, 0);

                            bool exitedGracefully = false;
                            auto startTime = std::chrono::steady_clock::now();
                            while (!m_stopRequested.load(std::memory_order_relaxed)) {
                                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - startTime).count();
                                if (elapsed >= 500) {
                                    break;
                                }
                                DWORD slice = static_cast<DWORD>(std::min<int64_t>(50, 500 - elapsed));
                                DWORD waitRes = WAIT_TIMEOUT;
                                if (s_testHooks && s_testHooks->waitForSingleObject) {
                                    waitRes = s_testHooks->waitForSingleObject(hProcess, slice);
                                } else {
                                    waitRes = WaitForSingleObject(hProcess, slice);
                                }
                                if (waitRes == WAIT_OBJECT_0) {
                                    exitedGracefully = true;
                                    break;
                                }
                            }

                            if (!exitedGracefully && !m_stopRequested.load(std::memory_order_relaxed) && canTerminate) {
                                BOOL termOk = FALSE;
                                if (s_testHooks && s_testHooks->terminateProcess) {
                                    termOk = s_testHooks->terminateProcess(hProcess, 1);
                                } else {
                                    termOk = TerminateProcess(hProcess, 1);
                                }

                                if (!termOk) {
                                    DWORD termErr = GetLastError();
                                    DWORD exitCode = 0;
                                    BOOL exitOk = FALSE;
                                    if (s_testHooks && s_testHooks->getExitCodeProcess) {
                                        exitOk = s_testHooks->getExitCodeProcess(hProcess, &exitCode);
                                    } else {
                                        exitOk = GetExitCodeProcess(hProcess, &exitCode);
                                    }

                                    if (exitOk && exitCode != STILL_ACTIVE) {
                                    } else if (termErr == ERROR_ACCESS_DENIED) {
                                        core::Logger::instance().warn("Access denied terminating restricted process: " + exeName);
                                    } else {
                                        core::Logger::instance().warn("Failed to terminate restricted process: " + exeName +
                                                                     " (Win32 Error " + std::to_string(termErr) + ")");
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if (m_stopRequested.load(std::memory_order_relaxed)) {
            break;
        }

        {
            std::unique_lock<std::mutex> sLock(m_sleepMutex);
            m_sleepCv.wait_for(sLock, std::chrono::milliseconds(100), [this] {
                return m_stopRequested.load(std::memory_order_relaxed);
            });
        }
    }
}

void WindowsAppRestriction::keyboardHookWorker() {
    // Store our thread ID for potential PostThreadMessage
    m_keyboardHookThreadId = GetCurrentThreadId();

    // Low-level keyboard hook to block Alt+Tab, Win keys, Ctrl+Esc when app switching is blocked
    m_keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, &WindowsAppRestriction::lowLevelKeyboardProc, GetModuleHandle(nullptr), 0);

    if (!m_keyboardHook) {
        DWORD err = GetLastError();
        core::Logger::instance().error("Failed to install low-level keyboard hook (Win32 Error " + std::to_string(err) + "). App switching keys cannot be blocked.");
        // Signal ready even on failure so applyRestrictions doesn't hang
        m_keyboardHookReady = true;
        m_hookReadyCv.notify_one();
        return;
    }

    core::Logger::instance().info("Low-level keyboard hook installed for app switching restriction.");

    // Signal that hook is ready
    m_keyboardHookReady = true;
    m_hookReadyCv.notify_one();

    MSG msg;
    BOOL result;
    while ((result = GetMessage(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    // Clean up hook when message loop exits
    if (m_keyboardHook) {
        UnhookWindowsHookEx(m_keyboardHook);
        m_keyboardHook = nullptr;
    }
    core::Logger::instance().info("Low-level keyboard hook removed.");
}

LRESULT CALLBACK WindowsAppRestriction::lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode >= 0 && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        KBDLLHOOKSTRUCT* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (!kb) return CallNextHookEx(nullptr, nCode, wParam, lParam);

        DWORD vk = kb->vkCode;

        // Check if this is a key combination we should block:
        // Alt+Tab (VK_TAB with Alt), Alt+Esc (VK_ESCAPE with Alt),
        // Left/Right Win keys (VK_LWIN, VK_RWIN), Ctrl+Esc (VK_ESCAPE with Ctrl)
        bool altPressed = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        bool ctrlPressed = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;

        bool shouldBlock = false;
        if (altPressed) {
            if (vk == VK_TAB || vk == VK_ESCAPE) {
                shouldBlock = true; // Alt+Tab, Alt+Esc
            }
        }
        if (vk == VK_LWIN || vk == VK_RWIN) {
            shouldBlock = true; // Windows keys
        }
        if (ctrlPressed && vk == VK_ESCAPE) {
            shouldBlock = true; // Ctrl+Esc
        }

        if (shouldBlock) {
            return 1; // Block the key
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace kms::platform::windows
#endif