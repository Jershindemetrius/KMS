#pragma once

#include "core/networking/IServerDiscovery.hpp"
#include "core/discovery/DiscoveryPacket.hpp"
#include <string>
#include <vector>
#include <mutex>
#include <atomic>

namespace kms::agent::services {

class AgentDiscoveryService : public core::IServerDiscovery {
public:
    AgentDiscoveryService();
    ~AgentDiscoveryService() override;

    void startDiscovery() override;
    void stopDiscovery() override;
    [[nodiscard]] bool isDiscovering() const noexcept override;
    [[nodiscard]] std::vector<core::DiscoveredServer> getDiscoveredServers() const override;
    void onServerFound(core::ServerFoundCallback callback) override;

    // Manual fallback configuration
    void setFallbackServer(std::string hostname, std::string ipAddress, uint16_t port);

private:
    void discoveryLoop();

    std::atomic<bool> m_discovering{false};
    mutable std::mutex m_mutex;
    std::vector<core::DiscoveredServer> m_servers;
    core::ServerFoundCallback m_callback;
    core::DiscoveredServer m_fallbackServer{"kms-server.local", "127.0.0.1", core::constants::DEFAULT_HTTP_PORT, "1.0.0", false};
};

} // namespace kms::agent::services
