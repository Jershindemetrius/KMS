#pragma once

#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstdint>

namespace kms::server::services {

struct DiscoveredServerInfo {
    std::string ipAddress;
    uint16_t httpPort{8080};
    std::string serverName;
    std::string fullAddress() const {
        return ipAddress + ":" + std::to_string(httpPort);
    }
};

class MasterDiscoveryBroadcaster {
public:
    static MasterDiscoveryBroadcaster& instance();

    MasterDiscoveryBroadcaster();
    ~MasterDiscoveryBroadcaster();

    // Start background UDP discovery listener & periodic broadcaster
    void start(uint16_t httpPort = 8080, uint16_t udpPort = 8081);
    void stop();
    bool isRunning() const noexcept;

    // Active client helper: Broadcast query and discover Master Server on LAN/Wi-Fi
    static std::string discoverMasterServer(uint16_t timeoutMs = 1200, uint16_t udpPort = 8081);

    // Get current machine's primary LAN/Wi-Fi IP
    static std::string getLocalIpAddress();

private:
    void serverLoop();

    std::atomic<bool> m_running{false};
    uint16_t m_httpPort{8080};
    uint16_t m_udpPort{8081};
    std::unique_ptr<std::thread> m_workerThread;
};

} // namespace kms::server::services
