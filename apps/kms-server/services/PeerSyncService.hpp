#pragma once

#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <vector>

namespace kms::server::services {

class PeerSyncService {
public:
    static PeerSyncService& instance();

    PeerSyncService();
    ~PeerSyncService();

    // Start background UDP peer sync broadcaster and receiver
    void start(uint16_t httpPort = 8080, uint16_t udpPort = 8081);
    void stop();
    bool isRunning() const noexcept;

    // Notify peers immediately that local database has updated
    void notifyDatabaseChanged();

    // Trigger explicit sync query across Wi-Fi / LAN
    void triggerSync();

    // Fetch and merge database from a specific peer host:port
    bool syncWithPeer(const std::string& peerHostAndPort);

private:
    void syncWorkerLoop();
    static std::string httpGet(const std::string& host, uint16_t port, const std::string& path, uint32_t timeoutMs = 2500);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_notifyPending{false};
    uint16_t m_httpPort{8080};
    uint16_t m_udpPort{8081};
    std::unique_ptr<std::thread> m_workerThread;
    std::mutex m_syncMutex;
    std::string m_lastSyncedPeer;
};

} // namespace kms::server::services
