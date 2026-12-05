#include "AgentHeartbeatService.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/DateTime.hpp"
#include <chrono>

namespace kms::agent::services {

AgentHeartbeatService::AgentHeartbeatService(const core::DeviceInfo& deviceInfo)
    : m_deviceInfo(deviceInfo) {}

AgentHeartbeatService::~AgentHeartbeatService() {
    stop();
}

void AgentHeartbeatService::setSender(HeartbeatSender sender) {
    m_sender = std::move(sender);
}

void AgentHeartbeatService::start(int intervalSeconds) {
    if (m_running) return;

    m_intervalSeconds = intervalSeconds;
    m_running = true;
    m_alive = true;
    m_thread = std::make_unique<std::thread>(&AgentHeartbeatService::heartbeatLoop, this);
    KMS_LOG_INFO("Agent heartbeat telemetry service started (Interval: " + std::to_string(m_intervalSeconds) + "s)");
}

void AgentHeartbeatService::stop() {
    if (!m_running) return;

    m_running = false;
    m_cv.notify_all();
    if (m_thread && m_thread->joinable()) {
        m_thread->join();
    }
    m_thread.reset();
    KMS_LOG_INFO("Agent heartbeat telemetry service stopped.");
}

void AgentHeartbeatService::recordHeartbeatResponse() {
    m_alive = true;
}

bool AgentHeartbeatService::isAlive() const noexcept {
    return m_alive;
}

void AgentHeartbeatService::heartbeatLoop() {
    while (m_running) {
        {
            std::unique_lock<std::mutex> lock(m_cvMutex);
            if (m_cv.wait_for(lock, std::chrono::seconds(m_intervalSeconds), [this] { return !m_running; })) {
                break;
            }
        }
        if (!m_running) break;

        core::json::Value ping(core::json::Object{});
        ping["type"] = "HEARTBEAT_PING";
        ping["deviceId"] = m_deviceInfo.deviceId;
        ping["hostname"] = m_deviceInfo.hostname;
        ping["currentIp"] = m_deviceInfo.currentIpAddress;
        core::json::Value macs(core::json::Array{});
        for (const auto& mac : m_deviceInfo.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) macs.push_back(norm);
        }
        ping["macAddresses"] = macs;
        ping["status"] = std::string(core::deviceStatusToString(m_deviceInfo.status));
        ping["timestamp"] = core::DateTime::nowIso8601();

        if (m_sender) {
            bool ok = m_sender(ping);
            if (ok) {
                recordHeartbeatResponse();
            } else {
                m_alive = false;
            }
        }
    }
}

} // namespace kms::agent::services
