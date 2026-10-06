#pragma once

#include "AgentDiscoveryService.hpp"
#include "AgentRegistrationService.hpp"
#include "AgentHeartbeatService.hpp"
#include "core/common/Result.hpp"
#include <string>
#include <atomic>
#include <memory>
#include <thread>

namespace kms::agent::services {

enum class AgentConnectionState {
    Disconnected,
    Discovering,
    Connecting,
    Authenticating,
    Registered,
    Online,
    Reconnecting,
    Error
};

[[nodiscard]] constexpr std::string_view agentStateToString(AgentConnectionState s) noexcept {
    switch (s) {
        case AgentConnectionState::Disconnected: return "DISCONNECTED";
        case AgentConnectionState::Discovering: return "DISCOVERING";
        case AgentConnectionState::Connecting: return "CONNECTING";
        case AgentConnectionState::Authenticating: return "AUTHENTICATING";
        case AgentConnectionState::Registered: return "REGISTERED";
        case AgentConnectionState::Online: return "ONLINE";
        case AgentConnectionState::Reconnecting: return "RECONNECTING";
        case AgentConnectionState::Error: return "ERROR";
        default: return "UNKNOWN";
    }
}

class AgentConnectionManager {
public:
    AgentConnectionManager();
    ~AgentConnectionManager();

    void setServerEndpoint(const std::string& host, uint16_t port);
    void start();
    void stop();
    void triggerReconnect();

    [[nodiscard]] AgentConnectionState getState() const noexcept { return m_state; }
    [[nodiscard]] bool isConnected() const noexcept { return m_state == AgentConnectionState::Online || m_state == AgentConnectionState::Registered; }
    [[nodiscard]] const core::DeviceInfo& getDeviceInfo() const noexcept { return m_registrationService.getDeviceInfo(); }

private:
    void stateMachineLoop();
    void setState(AgentConnectionState newState);

    std::atomic<bool> m_running{false};
    std::atomic<AgentConnectionState> m_state{AgentConnectionState::Disconnected};
    AgentDiscoveryService m_discoveryService;
    AgentRegistrationService m_registrationService;
    std::unique_ptr<AgentHeartbeatService> m_heartbeatService;
    std::unique_ptr<std::thread> m_loopThread;

    std::mutex m_authMutex;
    std::string m_deviceAuthToken;

    int m_backoffMs{1000};
    mutable std::mutex m_serverMutex;
    core::DiscoveredServer m_activeServer;
};

} // namespace kms::agent::services
