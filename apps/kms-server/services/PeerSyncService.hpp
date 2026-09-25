#pragma once

#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstdint>
#include <vector>

namespace kms::server::services {

struct PeerHttpResponse {
    int statusCode{0};
    std::string body;
};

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

    // Push local database changes directly to a specific peer or all known network peers over HTTP
    bool pushDatabaseToPeer(const std::string& peerHostAndPort);
    void pushLocalDatabaseToAllPeers();

    // Register active network peer address for two-way sync
    void addKnownPeer(const std::string& peerHostAndPort);
    std::vector<std::string> getKnownPeers() const;

    void setSyncToken(const std::string& token);
    std::string getSyncToken() const;
    void ensureSyncTokenInitialized();

    std::string getLastSyncedPeer() const;
    std::string getLastSyncTime() const;
    std::string getLastSyncStatus() const;
    std::string getLastSyncError() const;

private:
    void syncWorkerLoop();
    static PeerHttpResponse httpGet(const std::string& host, uint16_t port, const std::string& path, const std::string& syncToken = "", uint32_t timeoutMs = 2500);
    static PeerHttpResponse httpPost(const std::string& host, uint16_t port, const std::string& path, const std::string& body, const std::string& syncToken = "", uint32_t timeoutMs = 3000);

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_notifyPending{false};
    std::atomic<bool> m_syncInProgress{false};
    uint16_t m_httpPort{8080};
    uint16_t m_udpPort{8081};
    std::unique_ptr<std::thread> m_workerThread;
    mutable std::mutex m_syncMutex;
    std::string m_syncToken{""};
    std::string m_lastSyncedPeer;
    std::string m_lastSyncTime;
    std::string m_lastSyncStatus{"IDLE"};
    std::string m_lastSyncError;
    std::vector<std::string> m_knownPeers;
};

} // namespace kms::server::services
