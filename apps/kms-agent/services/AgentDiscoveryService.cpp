#include "AgentDiscoveryService.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/common/Constants.hpp"

namespace kms::agent::services {

AgentDiscoveryService::AgentDiscoveryService() = default;

AgentDiscoveryService::~AgentDiscoveryService() {
    stopDiscovery();
}

void AgentDiscoveryService::startDiscovery() {
    if (m_discovering) return;

    m_discovering = true;
    KMS_LOG_INFO("Agent network discovery started (UDP Broadcast probe on port 8081 + Fallback Hostname/IP)");

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_servers.clear();
    }

    // Attempt UDP broadcast probe
    core::networking::WinsockGuard::ensureInitialized();
    socket_t udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udpSock != INVALID_SOCK) {
        int opt = 1;
#ifdef _WIN32
        setsockopt(udpSock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&opt), sizeof(opt));
        DWORD timeoutMs = 300; // 300ms probe timeout
        setsockopt(udpSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
#else
        setsockopt(udpSock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
        struct timeval tv{0, 300000};
        setsockopt(udpSock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
        sockaddr_in broadcastAddr{};
        broadcastAddr.sin_family = AF_INET;
        broadcastAddr.sin_port = htons(8081);
        broadcastAddr.sin_addr.s_addr = INADDR_BROADCAST;

        std::string req = "{\"type\":\"DISCOVERY_REQUEST\",\"version\":\"1.0.0\"}";
        sendto(udpSock, req.data(), static_cast<int>(req.size()), 0, reinterpret_cast<sockaddr*>(&broadcastAddr), sizeof(broadcastAddr));

        char buf[2048];
        sockaddr_in senderAddr{};
#ifdef _WIN32
        int senderLen = sizeof(senderAddr);
#else
        socklen_t senderLen = sizeof(senderAddr);
#endif
        int r = recvfrom(udpSock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&senderAddr), &senderLen);
        if (r > 0) {
            buf[r] = '\0';
            try {
                auto parsed = core::json::Value::parse(buf);
                if (parsed.isObject() && parsed.hasKey("port")) {
                    char senderIp[INET_ADDRSTRLEN] = {0};
                    inet_ntop(AF_INET, &(senderAddr.sin_addr), senderIp, INET_ADDRSTRLEN);
                    core::DiscoveredServer ds;
                    ds.ipAddress = senderIp;
                    ds.port = static_cast<uint16_t>(parsed["port"].asInt(8443));
                    ds.hostname = parsed["hostname"].isString() ? parsed["hostname"].asString() : senderIp;
                    ds.serverVersion = parsed["version"].isString() ? parsed["version"].asString() : "1.0.0";
                    ds.isSecure = parsed["enableTls"].asBool(false);

                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_servers.push_back(ds);
                    if (m_callback) m_callback(ds);
                }
            } catch (...) {}
        }
        CLOSE_SOCK(udpSock);
    }

    // Fall back to configured fallback server if UDP broadcast yielded no server
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_servers.empty()) {
            if (!m_fallbackServer.hostname.empty() && !m_fallbackServer.ipAddress.empty() && m_fallbackServer.port != 0) {
                m_servers.push_back(m_fallbackServer);
            } else {
                // Default local fallback (HTTP Port 8080)
                uint16_t fallbackPort = core::constants::DEFAULT_HTTP_PORT;
                const char* envPort = std::getenv("KMS_SERVER_PORT");
                if (envPort && std::strlen(envPort) > 0) {
                    try { fallbackPort = static_cast<uint16_t>(std::stoi(envPort)); } catch (...) {}
                }
                std::string fallbackHost = "127.0.0.1";
                const char* envHost = std::getenv("KMS_SERVER_HOST");
                if (envHost && std::strlen(envHost) > 0) {
                    fallbackHost = envHost;
                }
                const char* envIp = std::getenv("KMS_SERVER_IP");
                if (envIp && std::strlen(envIp) > 0) {
                    fallbackHost = envIp;
                }

                core::DiscoveredServer localFallback;
                localFallback.hostname = fallbackHost;
                localFallback.ipAddress = fallbackHost;
                localFallback.port = fallbackPort;
                localFallback.serverVersion = "1.0.0";
                localFallback.isSecure = false;
                m_servers.push_back(localFallback);
            }
        }
        if (m_callback && !m_servers.empty()) {
            m_callback(m_servers.front());
        }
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
