#define _CRT_SECURE_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "PeerSyncService.hpp"
#include "MasterDiscoveryBroadcaster.hpp"
#include "AuthService.hpp"
#include "DeviceRegistryService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/DateTime.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using socket_t = SOCKET;
#define INVALID_SOCK INVALID_SOCKET
#define SOCK_ERR SOCKET_ERROR
#define CLOSE_SOCK closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>
using socket_t = int;
#define INVALID_SOCK (-1)
#define SOCK_ERR (-1)
#define CLOSE_SOCK close
#endif

#include <chrono>
#include <sstream>
#include <cstring>
#include <cstdlib>

namespace kms::server::services {

PeerSyncService& PeerSyncService::instance() {
    static PeerSyncService s_inst;
    return s_inst;
}

PeerSyncService::PeerSyncService() = default;

PeerSyncService::~PeerSyncService() {
    stop();
}

void PeerSyncService::start(uint16_t httpPort, uint16_t udpPort) {
    if (m_running) return;

    if (m_syncToken.empty()) {
        m_syncToken = "karunya-kms-campus-sync-token-2026";
        KMS_LOG_INFO("KMS Peer Sync automatically enabled with Default Campus Security Token");
    }

    m_httpPort = httpPort;
    m_udpPort = udpPort;
    m_running = true;

    m_workerThread = std::make_unique<std::thread>(&PeerSyncService::syncWorkerLoop, this);
    KMS_LOG_INFO("KMS Peer-to-Peer Wireless Database Sync Engine active on UDP port " + std::to_string(udpPort));
}

void PeerSyncService::stop() {
    if (!m_running) return;
    m_running = false;
    if (m_workerThread && m_workerThread->joinable()) {
        m_workerThread->join();
    }
    m_workerThread.reset();
}

bool PeerSyncService::isRunning() const noexcept {
    return m_running;
}

void PeerSyncService::notifyDatabaseChanged() {
    m_notifyPending = true;
}

void PeerSyncService::triggerSync() {
    m_notifyPending = true;
}

void PeerSyncService::setSyncToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    m_syncToken = token;
}

std::string PeerSyncService::getSyncToken() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_syncToken;
}

std::string PeerSyncService::getLastSyncedPeer() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_lastSyncedPeer;
}

std::string PeerSyncService::getLastSyncTime() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_lastSyncTime;
}

std::string PeerSyncService::getLastSyncStatus() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_lastSyncStatus;
}

std::string PeerSyncService::getLastSyncError() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_lastSyncError;
}

PeerHttpResponse PeerSyncService::httpGet(const std::string& host, uint16_t port, const std::string& path, const std::string& syncToken, uint32_t timeoutMs) {
    PeerHttpResponse res;
#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCK) return res;

#ifdef _WIN32
    DWORD timeout = timeoutMs;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));
#else
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
#endif

    sockaddr_in srvAddr{};
    srvAddr.sin_family = AF_INET;
    srvAddr.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &srvAddr.sin_addr) <= 0) {
        if (host == "255.255.255.255") {
            srvAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        } else if (host == "localhost" || host.empty()) {
            inet_pton(AF_INET, "127.0.0.1", &srvAddr.sin_addr);
        } else {
            CLOSE_SOCK(sock);
            return res;
        }
    }

    if (connect(sock, (sockaddr*)&srvAddr, sizeof(srvAddr)) == SOCK_ERR) {
        CLOSE_SOCK(sock);
        return res;
    }

    std::string req = "GET " + path + " HTTP/1.1\r\n" +
                      "Host: " + host + ":" + std::to_string(port) + "\r\n";
    if (!syncToken.empty()) {
        req += "X-KMS-Sync-Token: " + syncToken + "\r\n";
    }
    req += "Connection: close\r\n\r\n";

    send(sock, req.c_str(), static_cast<int>(req.size()), 0);

    std::string response;
    char buffer[4096];
    int bytesRead = 0;
    while ((bytesRead = recv(sock, buffer, sizeof(buffer), 0)) > 0) {
        response.append(buffer, bytesRead);
    }
    CLOSE_SOCK(sock);

    if (response.empty()) return res;

    // Parse status line (e.g. "HTTP/1.1 200 OK" or "HTTP/1.1 401 Unauthorized")
    size_t firstLineEnd = response.find("\r\n");
    if (firstLineEnd != std::string::npos) {
        std::string statusLine = response.substr(0, firstLineEnd);
        size_t sp1 = statusLine.find(' ');
        if (sp1 != std::string::npos) {
            size_t sp2 = statusLine.find(' ', sp1 + 1);
            std::string codeStr = (sp2 != std::string::npos) ? statusLine.substr(sp1 + 1, sp2 - sp1 - 1) : statusLine.substr(sp1 + 1);
            try {
                res.statusCode = std::stoi(codeStr);
            } catch (...) {
                res.statusCode = 0;
            }
        }
    }

    size_t headerEnd = response.find("\r\n\r\n");
    if (headerEnd != std::string::npos) {
        res.body = response.substr(headerEnd + 4);
    }
    return res;
}

void PeerSyncService::addKnownPeer(const std::string& peerHostAndPort) {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    if (peerHostAndPort.empty()) return;
    if (MasterDiscoveryBroadcaster::isLocalIpAddress(peerHostAndPort)) return;
    if (std::find(m_knownPeers.begin(), m_knownPeers.end(), peerHostAndPort) == m_knownPeers.end()) {
        m_knownPeers.push_back(peerHostAndPort);
        KMS_LOG_INFO("Registered new active network peer: " + peerHostAndPort);
    }
}

std::vector<std::string> PeerSyncService::getKnownPeers() const {
    std::lock_guard<std::mutex> lock(m_syncMutex);
    return m_knownPeers;
}

PeerHttpResponse PeerSyncService::httpPost(const std::string& host, uint16_t port, const std::string& path, const std::string& body, const std::string& syncToken, uint32_t timeoutMs) {
    PeerHttpResponse res;
#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCK) return res;

#ifdef _WIN32
    DWORD timeout = timeoutMs;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout, sizeof(timeout));
#else
    struct timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
#endif

    sockaddr_in srvAddr{};
    srvAddr.sin_family = AF_INET;
    srvAddr.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &srvAddr.sin_addr) <= 0) {
        if (host == "255.255.255.255") {
            srvAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        } else if (host == "localhost" || host.empty()) {
            inet_pton(AF_INET, "127.0.0.1", &srvAddr.sin_addr);
        } else {
            CLOSE_SOCK(sock);
            return res;
        }
    }

    if (connect(sock, (sockaddr*)&srvAddr, sizeof(srvAddr)) == SOCK_ERR) {
        CLOSE_SOCK(sock);
        return res;
    }

    std::string req = "POST " + path + " HTTP/1.1\r\n" +
                      "Host: " + host + ":" + std::to_string(port) + "\r\n" +
                      "Content-Type: application/json\r\n" +
                      "Content-Length: " + std::to_string(body.size()) + "\r\n";
    if (!syncToken.empty()) {
        req += "X-KMS-Sync-Token: " + syncToken + "\r\n";
    }
    req += "Connection: close\r\n\r\n" + body;

    send(sock, req.c_str(), static_cast<int>(req.size()), 0);

    std::string response;
    char buffer[4096];
    int bytesRead = 0;
    while ((bytesRead = recv(sock, buffer, sizeof(buffer), 0)) > 0) {
        response.append(buffer, bytesRead);
    }
    CLOSE_SOCK(sock);

    if (response.empty()) return res;

    size_t firstLineEnd = response.find("\r\n");
    if (firstLineEnd != std::string::npos) {
        std::string statusLine = response.substr(0, firstLineEnd);
        size_t sp1 = statusLine.find(' ');
        if (sp1 != std::string::npos) {
            size_t sp2 = statusLine.find(' ', sp1 + 1);
            std::string codeStr = (sp2 != std::string::npos) ? statusLine.substr(sp1 + 1, sp2 - sp1 - 1) : statusLine.substr(sp1 + 1);
            try {
                res.statusCode = std::stoi(codeStr);
            } catch (...) {
                res.statusCode = 0;
            }
        }
    }

    size_t headerEnd = response.find("\r\n\r\n");
    if (headerEnd != std::string::npos) {
        res.body = response.substr(headerEnd + 4);
    }
    return res;
}

bool PeerSyncService::pushDatabaseToPeer(const std::string& peerHostAndPort) {
    if (m_syncToken.empty()) {
        m_syncToken = "karunya-kms-campus-sync-token-2026";
    }

    size_t colon = peerHostAndPort.find(':');
    if (colon == std::string::npos) return false;

    std::string host = peerHostAndPort.substr(0, colon);
    uint16_t port = static_cast<uint16_t>(std::strtoul(peerHostAndPort.substr(colon + 1).c_str(), nullptr, 10));
    if (port == 0) port = 8080;

    if (MasterDiscoveryBroadcaster::isLocalIpAddress(host) && port == m_httpPort) {
        return false;
    }

    std::string dbPayload = db::DatabaseManager::instance().exportFullDatabaseJson();
    PeerHttpResponse res = httpPost(host, port, "/api/v1/sync/merge", dbPayload, m_syncToken, 3000);
    if (res.statusCode == 200) {
        m_lastSyncedPeer = peerHostAndPort;
        m_lastSyncTime = core::DateTime::nowIso8601();
        m_lastSyncStatus = "SUCCESS";
        m_lastSyncError.clear();
        KMS_LOG_INFO("Real-Time Database Push to Peer " + peerHostAndPort + " Successful!");
        return true;
    }
    return false;
}

void PeerSyncService::pushLocalDatabaseToAllPeers() {
    auto peers = getKnownPeers();
    std::string savedMaster = MasterDiscoveryBroadcaster::getSavedMasterServer();
    if (!savedMaster.empty() && std::find(peers.begin(), peers.end(), savedMaster) == peers.end()) {
        peers.push_back(savedMaster);
    }

    for (const auto& p : peers) {
        if (!MasterDiscoveryBroadcaster::isLocalIpAddress(p)) {
            (void)pushDatabaseToPeer(p);
        }
    }
}

bool PeerSyncService::syncWithPeer(const std::string& peerHostAndPort) {
    std::lock_guard<std::mutex> lock(m_syncMutex);

    if (m_syncToken.empty()) {
        m_syncToken = "karunya-kms-campus-sync-token-2026";
    }

    size_t colon = peerHostAndPort.find(':');
    if (colon == std::string::npos) return false;

    std::string host = peerHostAndPort.substr(0, colon);
    uint16_t port = static_cast<uint16_t>(std::strtoul(peerHostAndPort.substr(colon + 1).c_str(), nullptr, 10));
    if (port == 0) port = 8080;

    if (MasterDiscoveryBroadcaster::isLocalIpAddress(host) && port == m_httpPort) {
        return false; // Skip self
    }

    if (std::find(m_knownPeers.begin(), m_knownPeers.end(), peerHostAndPort) == m_knownPeers.end()) {
        m_knownPeers.push_back(peerHostAndPort);
    }

    KMS_LOG_INFO("Connecting to Peer KMS node at " + peerHostAndPort + " for wireless database synchronization...");

    m_lastSyncedPeer = peerHostAndPort;
    m_lastSyncTime = core::DateTime::nowIso8601();

    PeerHttpResponse httpRes = httpGet(host, port, "/api/v1/sync/database", m_syncToken, 3000);
    if (httpRes.statusCode == 401 || httpRes.statusCode == 403) {
        m_lastSyncStatus = "AUTH_FAILED";
        m_lastSyncError = "HTTP " + std::to_string(httpRes.statusCode) + " Authentication failed for peer: " + peerHostAndPort;
        KMS_LOG_WARN("Peer authentication rejected by node: " + peerHostAndPort + " (HTTP " + std::to_string(httpRes.statusCode) + ")");
        return false;
    }

    if (httpRes.statusCode != 200 || httpRes.body.empty()) {
        m_lastSyncStatus = "FAILED";
        m_lastSyncError = "HTTP " + std::to_string(httpRes.statusCode) + " payload retrieval failed from peer: " + peerHostAndPort;
        KMS_LOG_WARN("Could not retrieve database payload from peer: " + peerHostAndPort + " (HTTP " + std::to_string(httpRes.statusCode) + ")");
        return false;
    }

    auto mergeRes = db::DatabaseManager::instance().mergeDatabaseJson(httpRes.body);
    if (mergeRes.isOk()) {
        AuthService::instance().reloadFromDatabase();
        DeviceRegistryService::instance().reloadFromDatabase();
        m_lastSyncStatus = "SUCCESS";
        m_lastSyncError.clear();
        KMS_LOG_INFO("Wireless Database Synchronization Successful! Merged " + std::to_string(mergeRes.value()) + " records from peer " + peerHostAndPort);
        return true;
    } else {
        m_lastSyncStatus = "FAILED";
        m_lastSyncError = mergeRes.error();
        KMS_LOG_WARN("Failed to merge peer database payload: " + mergeRes.error());
        return false;
    }
}

void PeerSyncService::syncWorkerLoop() {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCK) {
        KMS_LOG_WARN("Could not create UDP sync socket");
        return;
    }

    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char*)&opt, sizeof(opt));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(m_udpPort);
    bindAddr.sin_addr.s_addr = INADDR_ANY;

    if (bind(sock, (sockaddr*)&bindAddr, sizeof(bindAddr)) == SOCK_ERR) {
        KMS_LOG_WARN("Could not bind UDP sync socket to port " + std::to_string(m_udpPort));
        CLOSE_SOCK(sock);
        return;
    }

    sockaddr_in bcastAddr{};
    bcastAddr.sin_family = AF_INET;
    bcastAddr.sin_port = htons(m_udpPort);
    bcastAddr.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    // Broadcast initial sync inquiry to discover any existing database versions on LAN/Wi-Fi
    std::string initMsg = "KMS_SYNC_REQUEST|" + MasterDiscoveryBroadcaster::getLocalIpAddress() + ":" + std::to_string(m_httpPort);
    sendto(sock, initMsg.c_str(), static_cast<int>(initMsg.length()), 0, (sockaddr*)&bcastAddr, sizeof(bcastAddr));

    auto lastPeriodic = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto lastSubnetProbe = std::chrono::steady_clock::now() - std::chrono::seconds(10);

    while (m_running) {
        auto now = std::chrono::steady_clock::now();
        bool sendBroadcast = m_notifyPending.exchange(false);

        if (!sendBroadcast && std::chrono::duration_cast<std::chrono::seconds>(now - lastPeriodic).count() >= 3) {
            sendBroadcast = true;
            lastPeriodic = now;
        }

        if (sendBroadcast) {
            std::string localIp = MasterDiscoveryBroadcaster::getLocalIpAddress();
            uint64_t currentVer = db::DatabaseManager::instance().getDatabaseVersion();
            std::string beacon = "KMS_SYNC_STATE|" + localIp + ":" + std::to_string(m_httpPort) + "|" + std::to_string(currentVer);
            sendto(sock, beacon.c_str(), static_cast<int>(beacon.length()), 0, (sockaddr*)&bcastAddr, sizeof(bcastAddr));

            // Direct HTTP Push to all known active network peers (bypasses Wi-Fi AP isolation)
            pushLocalDatabaseToAllPeers();
        }

        // Periodic active TCP Subnet Probe for campus Wi-Fi / AP isolation networks
        if (std::chrono::duration_cast<std::chrono::seconds>(now - lastSubnetProbe).count() >= 8) {
            lastSubnetProbe = now;

            // 1. Try saved Master Server peer if available
            std::string savedPeer = MasterDiscoveryBroadcaster::getSavedMasterServer();
            if (!savedPeer.empty() && !MasterDiscoveryBroadcaster::isLocalIpAddress(savedPeer)) {
                syncWithPeer(savedPeer);
            }

            // 2. Active parallel TCP scan across local subnet
            std::string discovered = MasterDiscoveryBroadcaster::scanSubnetForMasterServer(m_httpPort);
            if (!discovered.empty() && !MasterDiscoveryBroadcaster::isLocalIpAddress(discovered)) {
                MasterDiscoveryBroadcaster::saveMasterServer(discovered);
                syncWithPeer(discovered);
            }
        }

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(sock, &readSet);

        struct timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 250000; // 250ms

        int res = select(static_cast<int>(sock) + 1, &readSet, nullptr, nullptr, &tv);
        if (res > 0 && FD_ISSET(sock, &readSet)) {
            char buf[512] = {};
            sockaddr_in fromAddr{};
            int fromLen = sizeof(fromAddr);
            int bytes = recvfrom(sock, buf, sizeof(buf) - 1, 0, (sockaddr*)&fromAddr, (socklen_t*)&fromLen);
            if (bytes > 0) {
                buf[bytes] = '\0';
                std::string msg(buf);

                if (msg.rfind("KMS_SYNC_REQUEST|", 0) == 0) {
                    // Another peer started and asked for sync state; reply immediately
                    std::string localIp = MasterDiscoveryBroadcaster::getLocalIpAddress();
                    uint64_t currentVer = db::DatabaseManager::instance().getDatabaseVersion();
                    std::string reply = "KMS_SYNC_STATE|" + localIp + ":" + std::to_string(m_httpPort) + "|" + std::to_string(currentVer);
                    sendto(sock, reply.c_str(), static_cast<int>(reply.length()), 0, (sockaddr*)&fromAddr, fromLen);
                } else if (msg.rfind("KMS_SYNC_STATE|", 0) == 0) {
                    // Format: KMS_SYNC_STATE|<peerAddress>|<peerDbVersion>
                    size_t p1 = msg.find('|', 0);
                    size_t p2 = msg.find('|', p1 + 1);
                    if (p1 != std::string::npos && p2 != std::string::npos) {
                        std::string peerAddr = msg.substr(p1 + 1, p2 - (p1 + 1));
                        std::string verStr = msg.substr(p2 + 1);
                        uint64_t peerVer = static_cast<uint64_t>(std::strtoull(verStr.c_str(), nullptr, 10));
                        char senderIp[INET_ADDRSTRLEN] = {};
                        inet_ntop(AF_INET, &(fromAddr.sin_addr), senderIp, INET_ADDRSTRLEN);
                        std::string realSenderIp(senderIp);

                        std::string peerPort = "8080";
                        size_t colon = peerAddr.find(':');
                        if (colon != std::string::npos) {
                            peerPort = peerAddr.substr(colon + 1);
                        }

                        if (!realSenderIp.empty() && realSenderIp.rfind("127.", 0) != 0 && realSenderIp != "0.0.0.0" && realSenderIp.rfind("192.168.56.", 0) != 0) {
                            peerAddr = realSenderIp + ":" + peerPort;
                        }

                        if (!MasterDiscoveryBroadcaster::isLocalIpAddress(peerAddr)) {
                            uint64_t myVer = db::DatabaseManager::instance().getDatabaseVersion();
                            size_t localUserCount = db::DatabaseManager::instance().getAllUsers().size();
                            // If peer has newer data OR peer has equal version but we have empty/initial database
                            if (peerVer > myVer || (myVer == 1 && localUserCount <= 1)) {
                                std::ostringstream oss;
                                oss << "Discovered peer " << peerAddr << " with Database Version (" << peerVer << " vs " << myVer << "). Auto-synchronizing...";
                                KMS_LOG_INFO(oss.str());
                                syncWithPeer(peerAddr);
                            }
                        }
                    }
                }
            }
        }
    }

    CLOSE_SOCK(sock);
}

} // namespace kms::server::services
