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

    // Fast parallel TCP subnet probe across local /24 network
    static std::string scanSubnetForMasterServer(uint16_t port = 8080);

    // Health probe for a specific host/port
    static bool probeServerHealth(const std::string& host, uint16_t port = 8080, uint32_t timeoutMs = 600);

    // Persist / retrieve manually or automatically discovered Master Server IP
    static std::string getSavedMasterServer();
    static void saveMasterServer(const std::string& hostPort);

    // Get current machine's primary LAN/Wi-Fi IP
    static std::string getLocalIpAddress();

    // Get all local network IP addresses on this machine (to prevent self-discovery loops)
    static std::vector<std::string> getAllLocalIpAddresses();
    static bool isLocalIpAddress(const std::string& ipOrHost);

private:
    void serverLoop();

    std::atomic<bool> m_running{false};
    uint16_t m_httpPort{8080};
    uint16_t m_udpPort{8081};
    std::unique_ptr<std::thread> m_workerThread;
};

} // namespace kms::server::services
