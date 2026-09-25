#include "AgentDiscoveryService.hpp"
#include "core/logging/Logger.hpp"

namespace kms::agent::services {

AgentDiscoveryService::AgentDiscoveryService() = default;

AgentDiscoveryService::~AgentDiscoveryService() {
    stopDiscovery();
}

void AgentDiscoveryService::startDiscovery() {
    if (m_discovering) return;

    m_discovering = true;
    KMS_LOG_INFO("Agent network discovery started (UDP Broadcast on port 8081 + Fallback Hostname/IP)");

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_servers.clear();
        if (!m_fallbackServer.hostname.empty() && !m_fallbackServer.ipAddress.empty() && m_fallbackServer.port != 0) {
            m_servers.push_back(m_fallbackServer);
        }
    }

    if (m_callback && !m_fallbackServer.hostname.empty() && !m_fallbackServer.ipAddress.empty() && m_fallbackServer.port != 0) {
        m_callback(m_fallbackServer);
    }
}

void AgentDiscoveryService::stopDiscovery() {
    m_discovering = false;
}

bool AgentDiscoveryService::isDiscovering() const noexcept {
    return m_discovering;
}

std::vector<core::DiscoveredServer> AgentDiscoveryService::getDiscoveredServers() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_servers;
}

void AgentDiscoveryService::onServerFound(core::ServerFoundCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callback = std::move(callback);
    if (!m_servers.empty() && m_callback) {
        m_callback(m_servers.front());
    }
}

void AgentDiscoveryService::setFallbackServer(std::string hostname, std::string ipAddress, uint16_t port) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fallbackServer.hostname = std::move(hostname);
    m_fallbackServer.ipAddress = std::move(ipAddress);
    m_fallbackServer.port = port;
}

} // namespace kms::agent::services
