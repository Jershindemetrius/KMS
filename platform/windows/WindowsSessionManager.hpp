#pragma once

#include "platform/interface/ISessionManager.hpp"
#include <atomic>
#include <string>
#include <mutex>
#include <vector>
#include <thread>
#include <condition_variable>
#include <memory>
#include <functional>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::platform::windows {

/**
 * Session management lifecycle states:
 * - Unlocked: Workstation is in normal active state; curtain window not active.
 * - Locking: Lock transition in progress (creating overlay window or engaging OS lock).
 * - LockedCurtain: Workstation covered by topmost overlay window.
 * - LockedOs: Fallback state: Windows LockWorkStation() engaged (cannot be undone programmatically).
 * - Unlocking: Dismissing overlay window and joining curtain thread.
 */
enum class SessionLockState {
    Unlocked,
    Locking,
    LockedCurtain,
    LockedOs,
    Unlocking
};

#ifdef _WIN32
struct SessionManagerTestHooks {
    std::function<HWND(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID)> createWindowExW;
    std::function<ATOM(const WNDCLASSEXW*)> registerClassExW;
};
#endif

class WindowsSessionManager : public ISessionManager {
public:
    WindowsSessionManager();
    ~WindowsSessionManager() override;

    [[nodiscard]] core::Result<void> lockScreen(std::string_view lockMessage) override;
    [[nodiscard]] core::Result<void> unlockScreen() override;
    [[nodiscard]] bool isScreenLocked() const noexcept override;
    [[nodiscard]] core::Result<void> displayBroadcastMessage(std::string_view title, std::string_view body) override;

#ifdef _WIN32
    static LRESULT CALLBACK CurtainWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static bool isCurtainClassRegistered();
    static void setTestHooks(const SessionManagerTestHooks* hooks);
#endif

    SessionLockState getSessionState() const noexcept;
    HWND getCurtainHwnd() const noexcept;

private:
#ifdef _WIN32
    void curtainWindowThread(std::string message);
    void stopCurtainInternal();

    HWND m_curtainHwnd{nullptr};
    std::thread m_curtainThread;
    mutable std::mutex m_curtainMutex;
    std::condition_variable m_curtainCv;
    std::atomic<bool> m_curtainStopRequested{false};
    bool m_curtainReady{false};

    struct DialogTask {
        std::thread thread;
        std::shared_ptr<std::atomic<HWND>> hwnd;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex m_dialogMutex;
    std::vector<DialogTask> m_dialogTasks;
#endif

    // Lock Ordering Hierarchy:
    // Level 1: m_lifecycleMutex (coarse session state transitions: lockScreen, unlockScreen)
    // Level 2: m_curtainMutex   (curtain thread coordination and HWND lifecycle)
    // Level 3: m_dialogMutex    (dialog task collection and thread extraction)
    // Level 4: m_messageMutex   (leaf lock: string read/write only; NEVER held across joins, waits, or other locks)

    // Level 1: Lifecycle state management
    mutable std::mutex m_lifecycleMutex;
    SessionLockState m_sessionState{SessionLockState::Unlocked};

    std::atomic<bool> m_isLocked{false};
    std::atomic<bool> m_osLockEngaged{false};

    // Level 4: Leaf message lock
    mutable std::mutex m_messageMutex;
    std::string m_lockMessage;
};

} // namespace kms::platform::windows
