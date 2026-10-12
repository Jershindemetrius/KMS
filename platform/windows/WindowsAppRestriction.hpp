#pragma once

#include "platform/interface/IAppRestriction.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <string>

namespace kms::platform::windows {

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

private:
    void monitorWorker();
    void stopWorkerInternal();

    std::atomic<bool> m_isActive{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_blockAppSwitching{false};

    mutable std::mutex m_lifecycleMutex;
    mutable std::mutex m_mutex;
    std::vector<std::string> m_blockedApps;
    std::vector<std::string> m_allowedApps;

    std::thread m_workerThread;
    std::mutex m_sleepMutex;
    std::condition_variable m_sleepCv;
};

} // namespace kms::platform::windows
