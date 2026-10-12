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
#include "core/logging/Logger.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>

namespace kms::platform::windows {

WindowsAppRestriction::WindowsAppRestriction() = default;

WindowsAppRestriction::~WindowsAppRestriction() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);
    stopWorkerInternal();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps.clear();
    m_allowedApps.clear();
    m_blockAppSwitching = false;
}

void WindowsAppRestriction::stopWorkerInternal() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isActive && !m_workerThread.joinable()) {
            return;
        }
        m_stopRequested = true;
        m_isActive = false;

        {
            std::lock_guard<std::mutex> sLock(m_sleepMutex);
            m_sleepCv.notify_all();
        }

        if (m_workerThread.joinable()) {
            threadToJoin = std::move(m_workerThread);
        }
    }

    if (threadToJoin.joinable()) {
        if (std::this_thread::get_id() != threadToJoin.get_id()) {
            threadToJoin.join();
        } else {
            threadToJoin.detach();
        }
    }
}

core::Result<void> WindowsAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    stopWorkerInternal();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps = blockedApps;
        m_allowedApps = allowedApps;
        m_blockAppSwitching = blockAppSwitching;
        m_stopRequested = false;
        m_isActive = true;
        m_workerThread = std::thread(&WindowsAppRestriction::monitorWorker, this);
    }

    core::Logger::instance().info("Application lockdown watchdog started (Blocked: " +
                                 std::to_string(blockedApps.size()) + ", Allowed: " +
                                 std::to_string(allowedApps.size()) + ")");

    return core::Result<void>::ok();
}

core::Result<void> WindowsAppRestriction::clearRestrictions() {
    std::unique_lock<std::mutex> lifeLock(m_lifecycleMutex);

    stopWorkerInternal();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_blockAppSwitching = false;
    }

    core::Logger::instance().info("Application lockdown watchdog cleared.");
    return core::Result<void>::ok();
}

bool WindowsAppRestriction::isRestrictionActive() const noexcept {
    return m_isActive.load(std::memory_order_relaxed);
}

void WindowsAppRestriction::monitorWorker() {
    while (!m_stopRequested.load(std::memory_order_relaxed)) {
        HWND fgWnd = GetForegroundWindow();
        if (fgWnd && fgWnd != GetDesktopWindow() && fgWnd != GetShellWindow()) {
            DWORD pid = 0;
            GetWindowThreadProcessId(fgWnd, &pid);

            if (pid != 0 && pid != GetCurrentProcessId()) {
                HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (hProcess) {
                    wchar_t fullPath[MAX_PATH]{};
                    DWORD size = MAX_PATH;
                    if (QueryFullProcessImageNameW(hProcess, 0, fullPath, &size)) {
                        std::filesystem::path exePath(fullPath);
                        std::string exeName = exePath.filename().string();
                        std::transform(exeName.begin(), exeName.end(), exeName.begin(), [](unsigned char c) {
                            return static_cast<char>(std::tolower(c));
                        });

                        bool isUnauthorized = false;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);

                            // 1. Blacklist check: exact exe-name match only
                            // (plus "<name>.exe" / stem boundaries). Substring
                            // find() is banned here: blocking "test" must not
                            // match "contest.exe" or "latest.exe".
                            bool isExplicitlyBlocked = false;
                            for (const auto& blocked : m_blockedApps) {
                                std::string bLower = blocked;
                                std::transform(bLower.begin(), bLower.end(), bLower.begin(), [](unsigned char c) {
                                    return static_cast<char>(std::tolower(c));
                                });
                                if (bLower.empty()) continue;

                                std::string bStem = std::filesystem::path(bLower).stem().string();
                                std::string bStemExe = bStem.empty() ? "" : (bStem + ".exe");

                                if (exeName == bLower || exeName == (bLower + ".exe") ||
                                    (!bStem.empty() && (exeName == bStem || exeName == bStemExe))) {
                                    isExplicitlyBlocked = true;
                                    break;
                                }
                            }

                            // 2. Whitelist check (if whitelist is defined)
                            isUnauthorized = isExplicitlyBlocked;
                            if (!isUnauthorized && !m_allowedApps.empty()) {
                                bool isAllowed = false;
                                for (const auto& allowed : m_allowedApps) {
                                    std::string aLower = allowed;
                                    std::transform(aLower.begin(), aLower.end(), aLower.begin(), [](unsigned char c) {
                                        return static_cast<char>(std::tolower(c));
                                    });
                                    std::string aStem = std::filesystem::path(aLower).stem().string();
                                    std::string aStemExe = aStem.empty() ? "" : (aStem + ".exe");

                                    if (exeName == aLower || exeName == (aLower + ".exe") ||
                                        (!aStem.empty() && (exeName == aStem || exeName == aStemExe))) {
                                        isAllowed = true;
                                        break;
                                    }
                                }
                                if (!isAllowed) {
                                    isUnauthorized = true;
                                }
                            }
                        }

                        if (isUnauthorized) {
                            static const std::vector<std::string> criticalSystemApps = {
                                "explorer.exe", "dwm.exe", "sihost.exe", "taskhostw.exe",
                                "shellexperiencehost.exe", "searchhost.exe", "fontdrvhost.exe",
                                "kms-agent.exe", "kms-server.exe", "system"
                            };
                            bool isCriticalSystem = false;
                            for (const auto& sys : criticalSystemApps) {
                                if (exeName == sys) {
                                    isCriticalSystem = true;
                                    break;
                                }
                            }

                            core::Logger::instance().warn("Restricted application window detected: " + exeName + " (PID " + std::to_string(pid) + ") - enforcing lab boundary.");
                            ShowWindow(fgWnd, SW_MINIMIZE);
                            PostMessage(fgWnd, WM_CLOSE, 0, 0);

                            // Terminate process to eliminate Alt-Tab bypass (protect critical system processes)
                            if (!isCriticalSystem) {
                                // Give process grace period to close gracefully (500ms) with interruptible sleep
                                {
                                    std::unique_lock<std::mutex> sLock(m_sleepMutex);
                                    m_sleepCv.wait_for(sLock, std::chrono::milliseconds(500), [this] {
                                        return m_stopRequested.load(std::memory_order_relaxed);
                                    });
                                }

                                if (!m_stopRequested.load(std::memory_order_relaxed)) {
                                    // Force terminate if still running
                                    HANDLE killHandle = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                                    if (killHandle) {
                                        TerminateProcess(killHandle, 1);
                                        CloseHandle(killHandle);
                                    }
                                }
                            }
                        }
                    }
                    CloseHandle(hProcess);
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

} // namespace kms::platform::windows
#endif
