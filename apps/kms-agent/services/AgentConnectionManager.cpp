#include "AgentConnectionManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <chrono>
#include <algorithm>

namespace kms::agent::services {

AgentConnectionManager::AgentConnectionManager() {
    auto& info = const_cast<core::DeviceInfo&>(m_registrationService.getDeviceInfo());
    m_heartbeatService = std::make_unique<AgentHeartbeatService>(info);

    m_heartbeatService->setSender([this](const core::json::Value& pingData) {
        if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
            return false;
        }
        KMS_LOG_DEBUG("Heartbeat ping generated (simulated transport loop): " + pingData.serialize());
        return true;
    });
}

AgentConnectionManager::~AgentConnectionManager() {
    stop();
}

void AgentConnectionManager::start() {
    if (m_running) return;

    m_running = true;
    setState(AgentConnectionState::Discovering);
    m_loopThread = std::make_unique<std::thread>(&AgentConnectionManager::stateMachineLoop, this);
    KMS_LOG_INFO("Agent Connection Lifecycle Manager started.");
}

void AgentConnectionManager::stop() {
    if (!m_running) return;

    m_running = false;
    setState(AgentConnectionState::Disconnected);
    if (m_heartbeatService) {
        m_heartbeatService->stop();
    }
    if (m_loopThread && m_loopThread->joinable()) {
        m_loopThread->join();
    }
    m_loopThread.reset();
    KMS_LOG_INFO("Agent Connection Lifecycle Manager stopped.");
}

void AgentConnectionManager::triggerReconnect() {
    KMS_LOG_WARN("Network interface changed or connection dropped - triggering auto-reconnect.");
    setState(AgentConnectionState::Reconnecting);
}

void AgentConnectionManager::setState(AgentConnectionState newState) {
    if (m_state != newState) {
        m_state = newState;
        std::string stateStr(agentStateToString(newState));
        if (newState == AgentConnectionState::Online) {
            stateStr += " (simulation; network transport unattached)";
        }
        KMS_LOG_INFO("Agent state -> [" + stateStr + "]");
    }
}

void AgentConnectionManager::stateMachineLoop() {
    while (m_running) {
        switch (m_state.load()) {
            case AgentConnectionState::Discovering: {
                m_discoveryService.startDiscovery();
                auto servers = m_discoveryService.getDiscoveredServers();
                if (!servers.empty()) {
                    m_activeServer = servers.front();
                    KMS_LOG_INFO("Discovered KMS Server at " + m_activeServer.ipAddress + ":" + std::to_string(m_activeServer.port));
                    setState(AgentConnectionState::Connecting);
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(m_backoffMs));
                    m_backoffMs = std::min(m_backoffMs * 2, core::constants::RECONNECT_MAX_DELAY_MS);
                }
                break;
            }

            case AgentConnectionState::Connecting: {
                // Connect to KMS Server
                setState(AgentConnectionState::Authenticating);
                break;
            }

            case AgentConnectionState::Authenticating: {
                // Transmit registration / device credentials
                auto regPayload = m_registrationService.createRegistrationPayload();
                KMS_LOG_INFO("Prepared device registration payload for " + regPayload["hostname"].asString() + " (network transport unattached; Phase 1 target)");
                setState(AgentConnectionState::Online);
                m_backoffMs = 1000;
                m_heartbeatService->start(core::constants::HEARTBEAT_INTERVAL_SECONDS);
                break;
            }

            case AgentConnectionState::Online:
            case AgentConnectionState::Registered: {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                break;
            }

            case AgentConnectionState::Reconnecting: {
                if (m_heartbeatService) {
                    m_heartbeatService->stop();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(m_backoffMs));
                m_backoffMs = std::min(m_backoffMs * 2, core::constants::RECONNECT_MAX_DELAY_MS);
                setState(AgentConnectionState::Discovering);
                break;
            }

            case AgentConnectionState::Disconnected:
            case AgentConnectionState::Error:
            default: {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                break;
            }
        }
    }
}

} // namespace kms::agent::services
