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
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_isActive) {
            m_stopRequested = true;
            m_isActive = false;
            threadToJoin = std::move(m_workerThread);
        }
    }
    if (threadToJoin.joinable()) {
        threadToJoin.join();
    }
}

core::Result<void> WindowsAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    (void)WindowsAppRestriction::clearRestrictions();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps = blockedApps;
        m_allowedApps = allowedApps;
        m_blockAppSwitching = blockAppSwitching;
        m_stopRequested = false;
        m_isActive = true;
    }

    std::thread newThread = std::thread(&WindowsAppRestriction::monitorWorker, this);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_workerThread = std::move(newThread);
    }

    core::Logger::instance().info("Application lockdown watchdog started (Blocked: " +
                                 std::to_string(blockedApps.size()) + ", Allowed: " +
                                 std::to_string(allowedApps.size()) + ")");

    return core::Result<void>::ok();
}

core::Result<void> WindowsAppRestriction::clearRestrictions() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isActive) return core::Result<void>::ok();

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

    core::Logger::instance().info("Application lockdown watchdog cleared.");
    return core::Result<void>::ok();
}

bool WindowsAppRestriction::isRestrictionActive() const noexcept {
    return m_isActive;
}

void WindowsAppRestriction::monitorWorker() {
    while (!m_stopRequested) {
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
                                // Give process grace period to close gracefully (500ms)
                                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                                
                                // Force terminate if still running
                                HANDLE killHandle = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                                if (killHandle) {
                                    TerminateProcess(killHandle, 1);
                                    CloseHandle(killHandle);
                                }
                            }
                        }
                    }
                    CloseHandle(hProcess);
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

} // namespace kms::platform::windows
#endif
