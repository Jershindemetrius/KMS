#pragma once

#include "core/networking/IHeartbeatService.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>
#include <atomic>
#include <thread>
#include <memory>
#include <functional>
#include <condition_variable>
#include <mutex>

namespace kms::agent::services {

using HeartbeatSender = std::function<bool(const core::json::Value&)>;

class AgentHeartbeatService : public core::IHeartbeatService {
public:
    explicit AgentHeartbeatService(const core::DeviceInfo& deviceInfo);
    ~AgentHeartbeatService() override;

    void setSender(HeartbeatSender sender);
    void start(int intervalSeconds = 5) override;
    void stop() override;
    void recordHeartbeatResponse() override;
    [[nodiscard]] bool isAlive() const noexcept override;

private:
    void heartbeatLoop();

    const core::DeviceInfo& m_deviceInfo;
    HeartbeatSender m_sender;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_alive{true};
    int m_intervalSeconds{5};
    std::unique_ptr<std::thread> m_thread;
    std::condition_variable m_cv;
    std::mutex m_cvMutex;
};

} // namespace kms::agent::services
