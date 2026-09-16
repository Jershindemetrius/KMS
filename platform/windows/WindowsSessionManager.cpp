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

namespace kms::platform::windows {

WindowsSessionManager::WindowsSessionManager() = default;

WindowsSessionManager::~WindowsSessionManager() {
    (void)unlockScreen();
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& t : m_dialogThreads) {
        if (t.joinable()) {
            t.detach(); // Allow clean non-blocking shutdown for any open modal alerts
        }
    }
    m_dialogThreads.clear();
}

core::Result<void> WindowsSessionManager::lockScreen(std::string_view lockMessage) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lockMessage = lockMessage.empty() ? "Station locked by instructor" : std::string(lockMessage);
    }
    m_isLocked = true;
    
    // Invoke OS-level workstation lock
    BOOL locked = ::LockWorkStation();
    if (!locked) {
        core::Logger::instance().warn("WindowsSessionManager: LockWorkStation returned false (error code: " + std::to_string(GetLastError()) + ")");
    }
    core::Logger::instance().info("WindowsSessionManager: Lab screen locked via LockWorkStation. Message: " + m_lockMessage);
    return core::Result<void>::ok();
}

core::Result<void> WindowsSessionManager::unlockScreen() {
    m_isLocked = false;
    core::Logger::instance().info("WindowsSessionManager: Lab screen unlocked.");
    return core::Result<void>::ok();
}

bool WindowsSessionManager::isScreenLocked() const noexcept {
    return m_isLocked;
}

core::Result<void> WindowsSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    std::string sTitle = std::string(title);
    std::string sBody = std::string(body);

    std::lock_guard<std::mutex> lock(m_mutex);
    m_dialogThreads.emplace_back([sTitle, sBody]() {
        int wideTitleLen = MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), nullptr, 0);
        std::wstring wTitle(wideTitleLen, 0);
        MultiByteToWideChar(CP_UTF8, 0, sTitle.data(), static_cast<int>(sTitle.size()), wTitle.data(), wideTitleLen);

        int wideBodyLen = MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), nullptr, 0);
        std::wstring wBody(wideBodyLen, 0);
        MultiByteToWideChar(CP_UTF8, 0, sBody.data(), static_cast<int>(sBody.size()), wBody.data(), wideBodyLen);

        MessageBoxW(nullptr, wBody.c_str(), wTitle.c_str(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    });

    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
