#define _CRT_SECURE_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include "MasterDiscoveryBroadcaster.hpp"
#include "core/logging/Logger.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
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
#include <ifaddrs.h>
using socket_t = int;
#define INVALID_SOCK (-1)
#define SOCK_ERR (-1)
#define CLOSE_SOCK close
#endif

#include <chrono>
#include <sstream>
#include <cstring>
#include <vector>

namespace kms::server::services {

MasterDiscoveryBroadcaster& MasterDiscoveryBroadcaster::instance() {
    static MasterDiscoveryBroadcaster s_inst;
    return s_inst;
}

MasterDiscoveryBroadcaster::MasterDiscoveryBroadcaster() = default;

MasterDiscoveryBroadcaster::~MasterDiscoveryBroadcaster() {
    stop();
}

std::string MasterDiscoveryBroadcaster::getLocalIpAddress() {
#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);

    char hostname[256] = {};
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        struct hostent* host = gethostbyname(hostname);
        if (host && host->h_addr_list[0]) {
            for (int i = 0; host->h_addr_list[i] != nullptr; ++i) {
                struct in_addr addr;
                memcpy(&addr, host->h_addr_list[i], sizeof(struct in_addr));
                char* ipStr = inet_ntoa(addr);
                if (ipStr) {
                    std::string sIp(ipStr);
                    // Filter out 127.0.0.1 if possible to find actual LAN/Wi-Fi IP
                    if (sIp.rfind("127.", 0) != 0 && sIp.rfind("169.254.", 0) != 0) {
                        return sIp;
                    }
                }
            }
        }
    }
#else
    struct ifaddrs* ifAddrStruct = nullptr;
    if (getifaddrs(&ifAddrStruct) == 0) {
        for (struct ifaddrs* ifa = ifAddrStruct; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr) continue;
            if (ifa->ifa_addr->sa_family == AF_INET) {
                void* tmpAddrPtr = &((struct sockaddr_in*)ifa->ifa_addr)->sin_addr;
                char addressBuffer[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, tmpAddrPtr, addressBuffer, INET_ADDRSTRLEN);
                std::string sIp(addressBuffer);
                if (sIp.rfind("127.", 0) != 0 && sIp.rfind("169.254.", 0) != 0) {
                    freeifaddrs(ifAddrStruct);
                    return sIp;
                }
            }
        }
        if (ifAddrStruct) freeifaddrs(ifAddrStruct);
    }
#endif
    return "127.0.0.1";
}

void MasterDiscoveryBroadcaster::start(uint16_t httpPort, uint16_t udpPort) {
    if (m_running) return;

    m_httpPort = httpPort;
    m_udpPort = udpPort;
    m_running = true;

    m_workerThread = std::make_unique<std::thread>(&MasterDiscoveryBroadcaster::serverLoop, this);
    KMS_LOG_INFO("KMS Master UDP Discovery Broadcaster active on UDP port " + std::to_string(udpPort) + " (HTTP: " + std::to_string(httpPort) + ")");
}

void MasterDiscoveryBroadcaster::stop() {
    if (!m_running) return;
    m_running = false;
    if (m_workerThread && m_workerThread->joinable()) {
        m_workerThread->join();
    }
    m_workerThread.reset();
}

bool MasterDiscoveryBroadcaster::isRunning() const noexcept {
    return m_running;
}

void MasterDiscoveryBroadcaster::serverLoop() {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCK) {
        KMS_LOG_WARN("Could not create UDP discovery socket");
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
        KMS_LOG_WARN("Could not bind UDP discovery socket to port " + std::to_string(m_udpPort));
        CLOSE_SOCK(sock);
        return;
    }

    sockaddr_in bcastAddr{};
    bcastAddr.sin_family = AF_INET;
    bcastAddr.sin_port = htons(m_udpPort);
    bcastAddr.sin_addr.s_addr = inet_addr("255.255.255.255");

    auto lastBroadcast = std::chrono::steady_clock::now() - std::chrono::seconds(10);

    while (m_running) {
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now - lastBroadcast).count() >= 2) {
            lastBroadcast = now;
            std::string localIp = getLocalIpAddress();
            std::string beacon = "KMS_SERVER_BEACON|" + localIp + ":" + std::to_string(m_httpPort) + "|Karunya KMS Master";
            sendto(sock, beacon.c_str(), (int)beacon.length(), 0, (sockaddr*)&bcastAddr, sizeof(bcastAddr));
        }

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(sock, &readSet);

        struct timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200000; // 200ms

        int res = select((int)sock + 1, &readSet, nullptr, nullptr, &tv);
        if (res > 0 && FD_ISSET(sock, &readSet)) {
            char buf[512] = {};
            sockaddr_in clientAddr{};
            int clientLen = sizeof(clientAddr);
            int bytes = recvfrom(sock, buf, sizeof(buf) - 1, 0, (sockaddr*)&clientAddr, (socklen_t*)&clientLen);
            if (bytes > 0) {
                buf[bytes] = '\0';
                std::string msg(buf);
                if (msg.find("KMS_DISCOVER_SERVER") != std::string::npos) {
                    std::string localIp = getLocalIpAddress();
                    std::string reply = "KMS_SERVER_BEACON|" + localIp + ":" + std::to_string(m_httpPort) + "|Karunya KMS Master";
                    sendto(sock, reply.c_str(), (int)reply.length(), 0, (sockaddr*)&clientAddr, clientLen);
                }
            }
        }
    }

    CLOSE_SOCK(sock);
}

std::string MasterDiscoveryBroadcaster::discoverMasterServer(uint16_t timeoutMs, uint16_t udpPort) {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCK) return "";

    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, (const char*)&opt, sizeof(opt));
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));

    sockaddr_in bcastAddr{};
    bcastAddr.sin_family = AF_INET;
    bcastAddr.sin_port = htons(udpPort);
    bcastAddr.sin_addr.s_addr = inet_addr("255.255.255.255");

    std::string msg = "KMS_DISCOVER_SERVER";
    sendto(sock, msg.c_str(), (int)msg.length(), 0, (sockaddr*)&bcastAddr, sizeof(bcastAddr));

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(sock, &readSet);

    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    int sel = select((int)sock + 1, &readSet, nullptr, nullptr, &tv);
    if (sel > 0 && FD_ISSET(sock, &readSet)) {
        char buf[512] = {};
        sockaddr_in fromAddr{};
        int fromLen = sizeof(fromAddr);
        int bytes = recvfrom(sock, buf, sizeof(buf) - 1, 0, (sockaddr*)&fromAddr, (socklen_t*)&fromLen);
        CLOSE_SOCK(sock);
        if (bytes > 0) {
            buf[bytes] = '\0';
            std::string resp(buf);
            if (resp.rfind("KMS_SERVER_BEACON|", 0) == 0) {
                size_t p1 = resp.find('|', 0);
                if (p1 != std::string::npos) {
                    size_t p2 = resp.find('|', p1 + 1);
                    if (p2 != std::string::npos) {
                        return resp.substr(p1 + 1, p2 - (p1 + 1));
                    } else {
                        return resp.substr(p1 + 1);
                    }
                }
            }
        }
    } else {
        CLOSE_SOCK(sock);
    }
    return "";
}

} // namespace kms::server::services
