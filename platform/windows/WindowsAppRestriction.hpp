#pragma once

#include "platform/interface/IAppRestriction.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <string>
#include <string_view>
#include <functional>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::platform::windows {

struct NormalizedProcessRule {
    std::string raw;
    std::string normalizedName; // lowercase basename, e.g. "exam.exe"
    std::string normalizedPath; // lowercase path if path rule, empty if basename rule
    bool isPathRule{false};
    bool matchStemAlso{false};   // true if configured without extension e.g. "calc"
};

#ifdef _WIN32
struct ProcessRestrictionTestHooks {
    std::function<HWND()> getForegroundWindow;
    std::function<DWORD(HWND, DWORD*)> getWindowThreadProcessId;
    std::function<HANDLE(DWORD, BOOL, DWORD)> openProcess;
    std::function<BOOL(HANDLE, UINT)> terminateProcess;
    std::function<BOOL(HANDLE, DWORD, LPWSTR, PDWORD)> queryFullProcessImageName;
    std::function<BOOL(HANDLE, LPFILETIME, LPFILETIME, LPFILETIME, LPFILETIME)> getProcessTimes;
    std::function<DWORD(HANDLE, DWORD)> waitForSingleObject;
    std::function<BOOL(HANDLE, LPDWORD)> getExitCodeProcess;
};
#endif

class WindowsAppRestriction : public IAppRestriction {
public:
    WindowsAppRestriction();
    ~WindowsAppRestriction() override;

    [[nodiscard]] core::Result<void> applyRestrictions(
        const std::vector<std::string>& blockedApps,
        const std::vector<std::string>& allowedApps,
        bool blockAppSwitching
    ) override;

    [[nodiscard]] core::Result<void> clearRestrictions() override;
    [[nodiscard]] bool isRestrictionActive() const noexcept override;
    [[nodiscard]] bool administratorOverrideRelease() override;

    // Normalization & matching engine (WIN-11)
    static std::vector<NormalizedProcessRule> normalizeRules(const std::vector<std::string>& inputs);
    static bool matchesRule(const NormalizedProcessRule& rule, std::string_view exeName, std::string_view fullPath);
    static bool isUnauthorizedProcess(
        std::string_view exeName,
        std::string_view fullPath,
        const std::vector<NormalizedProcessRule>& blocked,
        const std::vector<NormalizedProcessRule>& allowed
    );
    static bool isCriticalSystemApp(std::string_view exeName);

#ifdef _WIN32
    static void setTestHooks(const ProcessRestrictionTestHooks* hooks);
#endif

private:
    void monitorWorker();
    void stopWorkerInternal();
    void keyboardHookWorker();
    static LRESULT CALLBACK lowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);

    std::atomic<bool> m_isActive{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_blockAppSwitching{false};
    std::atomic<DWORD> m_keyboardHookThreadId{0};
    std::atomic<bool> m_keyboardHookReady{false};
    std::mutex m_hookReadyMutex;
    std::condition_variable m_hookReadyCv;

    mutable std::mutex m_lifecycleMutex;
    mutable std::mutex m_mutex;
    std::vector<std::string> m_blockedApps;
    std::vector<std::string> m_allowedApps;
    std::vector<NormalizedProcessRule> m_normalizedBlocked;
    std::vector<NormalizedProcessRule> m_normalizedAllowed;

    std::thread m_workerThread;
    std::thread m_keyboardHookThread;
    HHOOK m_keyboardHook{nullptr};
    std::mutex m_sleepMutex;
    std::condition_variable m_sleepCv;
};

} // namespace kms::platform::windows

