#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsSessionManager.hpp"
#include "core/logging/Logger.hpp"
#include <thread>
#include <chrono>

namespace kms::platform::windows {

WindowsSessionManager::WindowsSessionManager() = default;

WindowsSessionManager::~WindowsSessionManager() {
    (void)unlockScreen();
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& task : m_dialogTasks) {
        if (task.thread.joinable()) {
            if (*task.done) {
                task.thread.join();
            } else {
                task.thread.detach();
            }
        }
    }
    m_dialogTasks.clear();
}

core::Result<void> WindowsSessionManager::lockScreen(std::string_view lockMessage) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lockMessage = lockMessage.empty() ? "Station locked by instructor" : std::string(lockMessage);
    }
    
    // Invoke OS-level workstation lock
    BOOL locked = ::LockWorkStation();
    if (!locked) {
        DWORD err = GetLastError();
        core::Logger::instance().warn("WindowsSessionManager: LockWorkStation returned false (error code: " + std::to_string(err) + ")");
        return core::Result<void>::err("Failed to lock Windows workstation (Error " + std::to_string(err) + ")");
    }
    m_isLocked = true;
    core::Logger::instance().info("WindowsSessionManager: Lab screen locked via LockWorkStation. Message: " + m_lockMessage);
    return core::Result<void>::ok();
}

core::Result<void> WindowsSessionManager::unlockScreen() {
    m_isLocked = false;
    core::Logger::instance().info("WindowsSessionManager: Lab screen unlocked.");
    return core::Result<void>::ok();
}

bool WindowsSessionManager::isScreenLocked() const noexcept {
    return m_isLocked.load();
}

core::Result<void> WindowsSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    std::string sTitle = std::string(title);
    std::string sBody = std::string(body);

    std::lock_guard<std::mutex> lock(m_mutex);
    // Clean up finished dialog tasks
    for (auto it = m_dialogTasks.begin(); it != m_dialogTasks.end(); ) {
        if (*(it->done) && it->thread.joinable()) {
            it->thread.join();
            it = m_dialogTasks.erase(it);
        } else {
            ++it;
        }
    }

    // Limit maximum concurrent dialogs (max 5) to prevent spam DoS
    if (m_dialogTasks.size() >= 5) {
        return core::Result<void>::err("Too many active alert dialogs displayed");
    }

    auto doneFlag = std::make_shared<std::atomic<bool>>(false);
    DialogTask task;
    task.done = doneFlag;
    task.thread = std::thread([sTitle, sBody, doneFlag]() {
        int wideTitleLen = MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), nullptr, 0);
        std::wstring wTitle(wideTitleLen, 0);
        MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), wTitle.data(), wideTitleLen);

        int wideBodyLen = MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), nullptr, 0);
        std::wstring wBody(wideBodyLen, 0);
        MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), wBody.data(), wideBodyLen);

        MessageBoxW(nullptr, wBody.c_str(), wTitle.c_str(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
        *doneFlag = true;
    });

    m_dialogTasks.push_back(std::move(task));
    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
