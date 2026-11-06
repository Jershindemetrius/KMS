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
    uint16_t beaconPort = core::constants::getUdpBeaconPort();
    KMS_LOG_INFO("Agent network discovery started (UDP Broadcast probe on port " + std::to_string(beaconPort) + " + Fallback Hostname/IP)");

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_servers.clear();
    }

    // 1. Listen for UDP broadcast beacon on port (Constants::getUdpBeaconPort())
    core::networking::WinsockGuard::ensureInitialized();
    socket_t udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udpSock != INVALID_SOCK) {
        int opt = 1;
#ifdef _WIN32
        setsockopt(udpSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
        setsockopt(udpSock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&opt), sizeof(opt));
        DWORD timeoutMs = 300; // 300ms probe/listen timeout
        setsockopt(udpSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
#else
        setsockopt(udpSock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        // SO_REUSEPORT allows multiple processes to bind to the same UDP port (Linux/macOS)
        setsockopt(udpSock, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
        setsockopt(udpSock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
        struct timeval tv{0, 300000};
        setsockopt(udpSock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
        sockaddr_in bindAddr{};
        bindAddr.sin_family = AF_INET;
        bindAddr.sin_port = htons(beaconPort);
        bindAddr.sin_addr.s_addr = INADDR_ANY;
        int bindResult = bind(udpSock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr));
        if (bindResult != 0) {
            KMS_LOG_ERROR("Failed to bind UDP discovery socket on port " + std::to_string(beaconPort) + ": " + strerror(errno) + ". Falling back to KMS_SERVER_HOST/KMS_SERVER_PORT.");
            CLOSE_SOCK(udpSock);
            udpSock = INVALID_SOCK;
        }

        // Listen for server beacon on the beacon port
        if (udpSock != INVALID_SOCK) {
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
                    if (parsed.isObject() && (parsed.hasKey("httpPort") || parsed.hasKey("port") || parsed.hasKey("service"))) {
                        char senderIp[INET_ADDRSTRLEN] = {0};
                        inet_ntop(AF_INET, &(senderAddr.sin_addr), senderIp, INET_ADDRSTRLEN);
                        std::string ip = senderIp;
                        std::string payloadIp = parsed.hasKey("ip") ? parsed["ip"].asString() : "";
                        if (!payloadIp.empty() && payloadIp != "0.0.0.0" && payloadIp != "127.0.0.1") {
                            ip = payloadIp;
                        } else if (ip.empty() || ip == "0.0.0.0" || ip == "127.0.0.1") {
                            if (!payloadIp.empty()) ip = payloadIp;
                        }
                        bool isSecure = parsed["enableTls"].asBool(false);
                        uint16_t port = isSecure ? core::constants::DEFAULT_HTTPS_PORT : core::constants::DEFAULT_HTTP_PORT;
                        if (parsed.hasKey("port")) {
                            port = static_cast<uint16_t>(parsed["port"].asInt(port));
                        } else if (isSecure && parsed.hasKey("httpsPort")) {
                            port = static_cast<uint16_t>(parsed["httpsPort"].asInt(core::constants::DEFAULT_HTTPS_PORT));
                        } else if (!isSecure && parsed.hasKey("httpPort")) {
                            port = static_cast<uint16_t>(parsed["httpPort"].asInt(core::constants::DEFAULT_HTTP_PORT));
                        }

                        core::DiscoveredServer ds;
                        ds.ipAddress = ip;
                        ds.port = port;
                        ds.hostname = parsed["hostname"].isString() ? parsed["hostname"].asString() : ip;
                        ds.serverVersion = parsed["version"].isString() ? parsed["version"].asString() : "1.0.0";
                        ds.isSecure = isSecure;

                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_servers.push_back(ds);
                        if (m_callback) m_callback(ds);
                    }
                } catch (...) {}
            }
            CLOSE_SOCK(udpSock);
        }
    }

    // Include configured fallback server if explicitly provided
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_fallbackServer.hostname.empty() && !m_fallbackServer.ipAddress.empty() && m_fallbackServer.port != 0) {
            bool exists = false;
            for (const auto& s : m_servers) {
                if (s.ipAddress == m_fallbackServer.ipAddress && s.port == m_fallbackServer.port) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                m_servers.push_back(m_fallbackServer);
            }
        } else if (m_servers.empty()) {
                // Default local fallback (HTTP Port 8080)
                uint16_t fallbackPort = core::constants::DEFAULT_HTTP_PORT;
                std::string fallbackHost = "127.0.0.1";

                auto readEnv = [](const char* name) -> std::string {
#ifdef _WIN32
                    char* buf = nullptr;
                    size_t sz = 0;
                    if (_dupenv_s(&buf, &sz, name) == 0 && buf != nullptr) {
                        std::string val(buf);
                        free(buf);
                        return val;
                    }
                    return "";
#else
                    const char* val = std::getenv(name);
                    return val ? std::string(val) : "";
#endif
                };

                std::string envPort = readEnv("KMS_SERVER_PORT");
                if (!envPort.empty()) {
                    try { fallbackPort = static_cast<uint16_t>(std::stoi(envPort)); } catch (...) {}
                }
                std::string envHost = readEnv("KMS_SERVER_HOST");
                if (!envHost.empty()) {
                    fallbackHost = envHost;
                }
                std::string envIp = readEnv("KMS_SERVER_IP");
                if (!envIp.empty()) {
                    fallbackHost = envIp;
                }

                // Resolve hostname to IP using getaddrinfo
                std::string resolvedIp = fallbackHost;
                addrinfo hints{};
                hints.ai_family = AF_INET;
                hints.ai_socktype = SOCK_STREAM;
                addrinfo* res = nullptr;
                if (getaddrinfo(fallbackHost.c_str(), nullptr, &hints, &res) == 0 && res != nullptr) {
                    char ipBuf[INET_ADDRSTRLEN] = {0};
                    auto* sin = reinterpret_cast<sockaddr_in*>(res->ai_addr);
                    if (inet_ntop(AF_INET, &sin->sin_addr, ipBuf, sizeof(ipBuf))) {
                        resolvedIp = ipBuf;
                    }
                    freeaddrinfo(res);
                }

                core::DiscoveredServer localFallback;
                localFallback.hostname = fallbackHost;
                localFallback.ipAddress = resolvedIp;
                localFallback.port = fallbackPort;
                localFallback.serverVersion = "1.0.0";
                localFallback.isSecure = false;
                m_servers.push_back(localFallback);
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
