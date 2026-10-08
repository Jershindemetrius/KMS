#pragma once

#include "platform/interface/ISessionManager.hpp"
#include <atomic>
#include <string>
#include <mutex>
#include <vector>
#include <thread>
#include <condition_variable>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::platform::windows {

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
#endif

private:
#ifdef _WIN32
    void curtainWindowThread(std::string message);

    HWND m_curtainHwnd{nullptr};
    std::thread m_curtainThread;
    std::mutex m_curtainMutex;
    std::condition_variable m_curtainCv;
    bool m_curtainReady{false};

    struct DialogTask {
        std::thread thread;
        HWND hwnd{nullptr};
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::vector<DialogTask> m_dialogTasks;
#endif

    std::atomic<bool> m_isLocked{false};
    std::atomic<bool> m_osLockEngaged{false};
    std::string m_lockMessage;
    mutable std::mutex m_mutex;
};

} // namespace kms::platform::windows
