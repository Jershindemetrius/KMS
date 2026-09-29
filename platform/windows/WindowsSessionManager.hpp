#pragma once

#include "platform/interface/ISessionManager.hpp"
#include <atomic>
#include <string>
#include <mutex>
#include <vector>
#include <thread>

namespace kms::platform::windows {

class WindowsSessionManager : public ISessionManager {
public:
    WindowsSessionManager();
    ~WindowsSessionManager() override;

    [[nodiscard]] core::Result<void> lockScreen(std::string_view lockMessage) override;
    [[nodiscard]] core::Result<void> unlockScreen() override;
    [[nodiscard]] bool isScreenLocked() const noexcept override;
    [[nodiscard]] core::Result<void> displayBroadcastMessage(std::string_view title, std::string_view body) override;

private:
    struct DialogTask {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::atomic<bool> m_isLocked{false};
    std::string m_lockMessage;
    mutable std::mutex m_mutex;
    std::vector<DialogTask> m_dialogTasks;
};

} // namespace kms::platform::windows
