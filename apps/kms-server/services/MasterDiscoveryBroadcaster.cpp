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
#include <fcntl.h>
using socket_t = int;
#define INVALID_SOCK (-1)
#define SOCK_ERR (-1)
#define CLOSE_SOCK close
#endif

#include <chrono>
#include <sstream>
#include <cstring>
#include <vector>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include "core/common/PathManager.hpp"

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

    ULONG outBufLen = 15000;
    std::vector<BYTE> buffer(outBufLen);
    PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());

    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    DWORD dwRetVal = GetAdaptersAddresses(AF_INET, flags, NULL, pAddresses, &outBufLen);

    if (dwRetVal == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(outBufLen);
        pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        dwRetVal = GetAdaptersAddresses(AF_INET, flags, NULL, pAddresses, &outBufLen);
    }

    std::string bestIp;
    std::string fallbackIp;

    if (dwRetVal == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES pCurr = pAddresses; pCurr != nullptr; pCurr = pCurr->Next) {
            // Ignore non-operational adapters
            if (pCurr->OperStatus != IfOperStatusUp) continue;
            if (pCurr->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

            // Check friendly name / description for virtual adapters
            std::wstring desc = pCurr->Description ? pCurr->Description : L"";
            std::wstring name = pCurr->FriendlyName ? pCurr->FriendlyName : L"";
            
            auto toLowerW = [](std::wstring s) {
                for (auto& c : s) c = towlower(c);
                return s;
            };
            std::wstring lDesc = toLowerW(desc);
            std::wstring lName = toLowerW(name);

            bool isVirtual = (lDesc.find(L"virtualbox") != std::wstring::npos ||
                              lDesc.find(L"vmware") != std::wstring::npos ||
                              lDesc.find(L"vethernet") != std::wstring::npos ||
                              lDesc.find(L"hyper-v") != std::wstring::npos ||
                              lDesc.find(L"wsl") != std::wstring::npos ||
                              lDesc.find(L"loopback") != std::wstring::npos ||
                              lDesc.find(L"npcap") != std::wstring::npos ||
                              lDesc.find(L"bluetooth") != std::wstring::npos ||
                              lDesc.find(L"tap") != std::wstring::npos ||
                              lName.find(L"virtualbox") != std::wstring::npos ||
                              lName.find(L"vmware") != std::wstring::npos ||
                              lName.find(L"wsl") != std::wstring::npos);

            for (PIP_ADAPTER_UNICAST_ADDRESS pUnicast = pCurr->FirstUnicastAddress; pUnicast != nullptr; pUnicast = pUnicast->Next) {
                if (pUnicast->Address.lpSockaddr->sa_family == AF_INET) {
                    sockaddr_in* sa_in = reinterpret_cast<sockaddr_in*>(pUnicast->Address.lpSockaddr);
                    char ipStr[INET_ADDRSTRLEN] = {};
                    inet_ntop(AF_INET, &(sa_in->sin_addr), ipStr, INET_ADDRSTRLEN);
                    std::string sIp(ipStr);

                    // Skip loopback, APIPA, and VirtualBox default 192.168.56.x
                    if (sIp.rfind("127.", 0) == 0 || sIp.rfind("169.254.", 0) == 0 || sIp.rfind("0.", 0) == 0) {
                        continue;
                    }
                    if (sIp.rfind("192.168.56.", 0) == 0) {
                        continue;
                    }

                    // If physical adapter with a default gateway (active internet/LAN connection)
                    if (!isVirtual && pCurr->FirstGatewayAddress != nullptr) {
                        return sIp;
                    }

                    if (!isVirtual && bestIp.empty()) {
                        bestIp = sIp;
                    } else if (fallbackIp.empty()) {
                        fallbackIp = sIp;
                    }
                }
            }
        }
    }

    if (!bestIp.empty()) return bestIp;
    if (!fallbackIp.empty()) return fallbackIp;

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
                    if (sIp.rfind("127.", 0) != 0 && sIp.rfind("169.254.", 0) != 0 && sIp.rfind("192.168.56.", 0) != 0) {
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
                if (sIp.rfind("127.", 0) != 0 && sIp.rfind("169.254.", 0) != 0 && sIp.rfind("192.168.56.", 0) != 0) {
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

bool MasterDiscoveryBroadcaster::probeServerHealth(const std::string& host, uint16_t port, uint32_t timeoutMs) {
#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCK) return false;

#ifdef _WIN32
    u_long nonBlocking = 1;
    ioctlsocket(sock, FIONBIO, &nonBlocking);
#else
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#endif

    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(port);
    inet_pton(AF_INET, host.c_str(), &serverAddr.sin_addr);

    connect(sock, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr));

    fd_set writeSet;
    FD_ZERO(&writeSet);
    FD_SET(sock, &writeSet);

    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    int res = select(static_cast<int>(sock) + 1, nullptr, &writeSet, nullptr, &tv);
    if (res <= 0 || !FD_ISSET(sock, &writeSet)) {
        CLOSE_SOCK(sock);
        return false;
    }

#ifdef _WIN32
    nonBlocking = 0;
    ioctlsocket(sock, FIONBIO, &nonBlocking);
    DWORD rcvTimeout = timeoutMs;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));
#else
    fcntl(sock, F_SETFL, flags);
    struct timeval rcvTv{};
    rcvTv.tv_sec = timeoutMs / 1000;
    rcvTv.tv_usec = (timeoutMs % 1000) * 1000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rcvTv, sizeof(rcvTv));
#endif

    std::string req = "GET /api/v1/health HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
    send(sock, req.c_str(), static_cast<int>(req.length()), 0);

    char buf[512] = {};
    int bytes = recv(sock, buf, sizeof(buf) - 1, 0);
    CLOSE_SOCK(sock);

    if (bytes > 0) {
        buf[bytes] = '\0';
        std::string resp(buf);
        if (resp.find("200 OK") != std::string::npos && resp.find("KMS") != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::vector<std::string> MasterDiscoveryBroadcaster::getAllLocalIpAddresses() {
    std::vector<std::string> ips;
    ips.push_back("127.0.0.1");
    ips.push_back("0.0.0.0");
    ips.push_back("localhost");

#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);

    ULONG outBufLen = 15000;
    std::vector<BYTE> buffer(outBufLen);
    PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());

    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    DWORD dwRetVal = GetAdaptersAddresses(AF_INET, flags, NULL, pAddresses, &outBufLen);

    if (dwRetVal == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(outBufLen);
        pAddresses = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        dwRetVal = GetAdaptersAddresses(AF_INET, flags, NULL, pAddresses, &outBufLen);
    }

    if (dwRetVal == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES pCurr = pAddresses; pCurr != nullptr; pCurr = pCurr->Next) {
            for (PIP_ADAPTER_UNICAST_ADDRESS pUnicast = pCurr->FirstUnicastAddress; pUnicast != nullptr; pUnicast = pUnicast->Next) {
                if (pUnicast->Address.lpSockaddr->sa_family == AF_INET) {
                    sockaddr_in* sa_in = reinterpret_cast<sockaddr_in*>(pUnicast->Address.lpSockaddr);
                    char ipStr[INET_ADDRSTRLEN] = {};
                    inet_ntop(AF_INET, &(sa_in->sin_addr), ipStr, INET_ADDRSTRLEN);
                    std::string sIp(ipStr);
                    if (!sIp.empty() && std::find(ips.begin(), ips.end(), sIp) == ips.end()) {
                        ips.push_back(sIp);
                    }
                }
            }
        }
    }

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
                    if (!sIp.empty() && std::find(ips.begin(), ips.end(), sIp) == ips.end()) {
                        ips.push_back(sIp);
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
                if (!sIp.empty() && std::find(ips.begin(), ips.end(), sIp) == ips.end()) {
                    ips.push_back(sIp);
                }
            }
        }
        if (ifAddrStruct) freeifaddrs(ifAddrStruct);
    }
#endif
    return ips;
}

bool MasterDiscoveryBroadcaster::isLocalIpAddress(const std::string& ipOrHost) {
    std::string host = ipOrHost;
    if (host.rfind("http://", 0) == 0) host = host.substr(7);
    if (host.rfind("https://", 0) == 0) host = host.substr(8);
    size_t colon = host.find(':');
    if (colon != std::string::npos) {
        host = host.substr(0, colon);
    }

    if (host.empty() || host == "localhost" || host == "127.0.0.1" || host == "0.0.0.0") {
        return true;
    }
    if (host.rfind("127.", 0) == 0) {
        return true;
    }

    auto localIps = getAllLocalIpAddresses();
    for (const auto& local : localIps) {
        if (local == host) return true;
    }
    return false;
}

std::string MasterDiscoveryBroadcaster::getSavedMasterServer() {
    try {
        std::string path = core::PathManager::instance().getConfigDirectory() + "/master_server.txt";
        std::ifstream f(path);
        if (f.is_open()) {
            std::string line;
            std::getline(f, line);
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                line.pop_back();
            }
            if (!line.empty() && !isLocalIpAddress(line)) {
                return line;
            }
        }
    } catch (...) {}
    return "";
}

void MasterDiscoveryBroadcaster::saveMasterServer(const std::string& hostPort) {
    if (hostPort.empty() || isLocalIpAddress(hostPort)) return;
    try {
        std::string dir = core::PathManager::instance().getConfigDirectory();
        std::filesystem::create_directories(dir);
        std::ofstream f(dir + "/master_server.txt");
        if (f.is_open()) {
            f << hostPort << "\n";
        }
    } catch (...) {}
}

std::string MasterDiscoveryBroadcaster::scanSubnetForMasterServer(uint16_t port) {
    std::string myIp = getLocalIpAddress();
    if (myIp.empty() || myIp == "127.0.0.1" || myIp.rfind("192.168.56.", 0) == 0) {
        return "";
    }

    size_t lastDot = myIp.rfind('.');
    if (lastDot == std::string::npos) return "";
    std::string subnetPrefix = myIp.substr(0, lastDot + 1);

    std::atomic<bool> found{false};
    std::string foundHost;
    std::mutex foundMutex;

    auto worker = [&](int startHost, int endHost) {
        for (int h = startHost; h <= endHost && !found.load(); ++h) {
            std::string candidateIp = subnetPrefix + std::to_string(h);
            if (isLocalIpAddress(candidateIp)) continue;

            if (probeServerHealth(candidateIp, port, 350)) {
                std::lock_guard<std::mutex> lock(foundMutex);
                if (!found.load()) {
                    found.store(true);
                    foundHost = candidateIp + ":" + std::to_string(port);
                }
                return;
            }
        }
    };

    std::vector<std::thread> threads;
    int chunk = 8;
    for (int i = 1; i <= 254; i += chunk) {
        int endH = (std::min)(i + chunk - 1, 254);
        threads.emplace_back(worker, i, endH);
    }

    for (auto& t : threads) {
        if (t.joinable()) t.join();
    }

    return foundHost;
}

static std::string discoverViaUdpInternal(uint16_t timeoutMs, uint16_t udpPort) {
#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCK) return "";

    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&opt), sizeof(opt));
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in bcastAddr{};
    bcastAddr.sin_family = AF_INET;
    bcastAddr.sin_port = htons(udpPort);
    bcastAddr.sin_addr.s_addr = inet_addr("255.255.255.255");

    std::string msg = "KMS_DISCOVER_SERVER";
    sendto(sock, msg.c_str(), static_cast<int>(msg.length()), 0, reinterpret_cast<sockaddr*>(&bcastAddr), sizeof(bcastAddr));

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(sock, &readSet);

    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;

    int sel = select(static_cast<int>(sock) + 1, &readSet, nullptr, nullptr, &tv);
    if (sel > 0 && FD_ISSET(sock, &readSet)) {
        char buf[512] = {};
        sockaddr_in fromAddr{};
        int fromLen = sizeof(fromAddr);
        int bytes = recvfrom(sock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&fromAddr), reinterpret_cast<socklen_t*>(&fromLen));
        CLOSE_SOCK(sock);
        if (bytes > 0) {
            buf[bytes] = '\0';
            std::string resp(buf);

            char senderIp[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &(fromAddr.sin_addr), senderIp, INET_ADDRSTRLEN);
            std::string realSenderIp(senderIp);

            if (resp.rfind("KMS_SERVER_BEACON|", 0) == 0) {
                size_t p1 = resp.find('|', 0);
                if (p1 != std::string::npos) {
                    size_t p2 = resp.find('|', p1 + 1);
                    std::string addrPayload = (p2 != std::string::npos) ? resp.substr(p1 + 1, p2 - (p1 + 1)) : resp.substr(p1 + 1);
                    
                    std::string portStr = "8080";
                    size_t colon = addrPayload.find(':');
                    if (colon != std::string::npos) {
                        portStr = addrPayload.substr(colon + 1);
                    }

                    std::string candidateHost = realSenderIp.empty() ? addrPayload : (realSenderIp + ":" + portStr);
                    if (!MasterDiscoveryBroadcaster::isLocalIpAddress(candidateHost)) {
                        return candidateHost;
                    }
                }
            }
        }
    } else {
        CLOSE_SOCK(sock);
    }
    return "";
}

std::string MasterDiscoveryBroadcaster::discoverMasterServer(uint16_t timeoutMs, uint16_t udpPort) {
    // Vector 1: Check cached saved Master Server IP first
    std::string saved = getSavedMasterServer();
    if (!saved.empty() && !isLocalIpAddress(saved)) {
        std::string host = saved;
        uint16_t p = 8080;
        size_t c = host.find(':');
        if (c != std::string::npos) {
            try { p = static_cast<uint16_t>(std::stoi(host.substr(c + 1))); } catch (...) { p = 8080; }
            host = host.substr(0, c);
        }
        if (probeServerHealth(host, p, 400)) {
            return saved;
        }
    }

    // Vector 2: UDP Broadcast discovery
    std::string udpResult = discoverViaUdpInternal(timeoutMs, udpPort);
    if (!udpResult.empty() && !isLocalIpAddress(udpResult)) {
        saveMasterServer(udpResult);
        return udpResult;
    }

    // Vector 3: Fast parallel subnet TCP probe (bypasses university Wi-Fi AP isolation)
    std::string subnetResult = scanSubnetForMasterServer(8080);
    if (!subnetResult.empty() && !isLocalIpAddress(subnetResult)) {
        saveMasterServer(subnetResult);
        return subnetResult;
    }

    return "";
}

} // namespace kms::server::services
