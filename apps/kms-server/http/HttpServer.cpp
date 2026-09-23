#include "HttpServer.hpp"
#include "core/logging/Logger.hpp"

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
#define SHUTDOWN_WRITE SD_SEND
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
using socket_t = int;
#define INVALID_SOCK (-1)
#define SOCK_ERR (-1)
#define CLOSE_SOCK close
#define SHUTDOWN_WRITE SHUT_WR
#endif

namespace kms::server::http {

HttpServer::HttpServer(std::string bindAddress, uint16_t port, std::string staticAssetsPath)
    : m_bindAddress(std::move(bindAddress)),
      m_port(port),
      m_staticHandler(std::move(staticAssetsPath)) {}

HttpServer::~HttpServer() {
    stop();
}

core::Result<void> HttpServer::start() {
    if (m_running) {
        return core::Result<void>::ok();
    }

#ifdef _WIN32
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        return core::Result<void>::err("Failed to initialize Windows Sockets (WSAStartup)");
    }
#endif

    socket_t listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCK) {
        return core::Result<void>::err("Failed to create listening socket");
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(m_port);
    if (m_bindAddress == "0.0.0.0" || m_bindAddress.empty()) {
        serverAddr.sin_addr.s_addr = INADDR_ANY;
    } else {
        inet_pton(AF_INET, m_bindAddress.c_str(), &serverAddr.sin_addr);
    }

    if (bind(listenSock, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr)) == SOCK_ERR) {
        CLOSE_SOCK(listenSock);
        return core::Result<void>::err("Failed to bind socket to " + m_bindAddress + ":" + std::to_string(m_port));
    }

    if (listen(listenSock, SOMAXCONN) == SOCK_ERR) {
        CLOSE_SOCK(listenSock);
        return core::Result<void>::err("Failed to listen on socket");
    }

    m_listenSocket = static_cast<uintptr_t>(listenSock);
    m_running = true;
    m_serverThread = std::make_unique<std::thread>(&HttpServer::serverLoop, this);

    KMS_LOG_INFO("HTTP/REST API server listening on " + m_bindAddress + ":" + std::to_string(m_port));
    return core::Result<void>::ok();
}

void HttpServer::stop() {
    if (!m_running) return;

    m_running = false;
    if (m_listenSocket != 0) {
        socket_t sock = static_cast<socket_t>(m_listenSocket);
        CLOSE_SOCK(sock);
        m_listenSocket = 0;
    }

    if (m_serverThread && m_serverThread->joinable()) {
        m_serverThread->join();
    }
    m_serverThread.reset();

    // Gracefully drain active in-flight client connections with timeout
    auto startTime = std::chrono::steady_clock::now();
    while (m_activeClients > 0 && std::chrono::steady_clock::now() - startTime < std::chrono::seconds(2)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

#ifdef _WIN32
    WSACleanup();
#endif

    KMS_LOG_INFO("HTTP server stopped.");
}

bool HttpServer::isRunning() const noexcept {
    return m_running;
}

void HttpServer::serverLoop() {
    socket_t listenSock = static_cast<socket_t>(m_listenSocket);

    while (m_running) {
        sockaddr_in clientAddr{};
#ifdef _WIN32
        int clientLen = sizeof(clientAddr);
#else
        socklen_t clientLen = sizeof(clientAddr);
#endif
        socket_t clientSock = accept(listenSock, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
        if (clientSock == INVALID_SOCK) {
            if (!m_running) break;
            continue;
        }

        char clientIp[INET_ADDRSTRLEN] = {0};
        inet_ntop(AF_INET, &(clientAddr.sin_addr), clientIp, INET_ADDRSTRLEN);

        m_activeClients++;
        std::thread([this, clientSock, ipStr = std::string(clientIp)]() {
            handleClient(static_cast<uintptr_t>(clientSock), ipStr);
            m_activeClients--;
        }).detach();
    }
}

static std::string urlDecode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            int h1 = in[i + 1];
            int h2 = in[i + 2];
            int v1 = (h1 >= '0' && h1 <= '9') ? (h1 - '0') : ((h1 >= 'a' && h1 <= 'f') ? (h1 - 'a' + 10) : ((h1 >= 'A' && h1 <= 'F') ? (h1 - 'A' + 10) : -1));
            int v2 = (h2 >= '0' && h2 <= '9') ? (h2 - '0') : ((h2 >= 'a' && h2 <= 'f') ? (h2 - 'a' + 10) : ((h2 >= 'A' && h2 <= 'F') ? (h2 - 'A' + 10) : -1));
            if (v1 != -1 && v2 != -1) {
                out += static_cast<char>((v1 << 4) | v2);
                i += 2;
                continue;
            }
        } else if (in[i] == '+') {
            out += ' ';
            continue;
        }
        out += in[i];
    }
    return out;
}

void HttpServer::handleClient(uintptr_t clientSocket, std::string clientIp) {
    socket_t sock = static_cast<socket_t>(clientSocket);
    std::vector<char> buffer(8192);
    int bytesRead = recv(sock, buffer.data(), static_cast<int>(buffer.size()) - 1, 0);

    if (bytesRead > 0) {
        std::string rawHttp(buffer.data(), bytesRead);

        // Check for Content-Length header to determine if more data needs to be read
        size_t headerEnd = rawHttp.find("\r\n\r\n");
        size_t headerDelimiterLen = 4;
        if (headerEnd == std::string::npos) {
            headerEnd = rawHttp.find("\n\n");
            headerDelimiterLen = 2;
        }

        if (headerEnd != std::string::npos) {
            std::string headersPart = rawHttp.substr(0, headerEnd);
            size_t bodyStart = headerEnd + headerDelimiterLen;
            size_t initialBodyBytes = rawHttp.size() - bodyStart;

            size_t clPos = std::string::npos;
            for (std::string_view target : {"content-length:", "Content-Length:", "CONTENT-LENGTH:"}) {
                clPos = headersPart.find(target);
                if (clPos != std::string::npos) break;
            }

            if (clPos != std::string::npos) {
                size_t valStart = headersPart.find_first_not_of(" \t", clPos + 15);
                size_t valEnd = headersPart.find_first_of("\r\n", valStart);
                if (valStart != std::string::npos) {
                    std::string clStr = headersPart.substr(valStart, (valEnd != std::string::npos ? valEnd - valStart : std::string::npos));
                    try {
                        size_t contentLength = std::stoull(clStr);
                        while (initialBodyBytes < contentLength) {
                            int r = recv(sock, buffer.data(), static_cast<int>(buffer.size()), 0);
                            if (r <= 0) break;
                            rawHttp.append(buffer.data(), r);
                            initialBodyBytes += r;
                        }
                    } catch (...) {}
                }
            }
        }

        HttpRequest req = parseRawRequest(rawHttp, std::move(clientIp));

        HttpResponse resp;
        if (req.method == HttpMethod::Options) {
            resp.statusCode = 204;
            resp.statusText = "No Content";
        } else {
            // First check dynamic router (which includes embedded Web Portals for /student, /faculty, /admin, etc.)
            resp = m_router.route(req);
            if (resp.statusCode == 404) {
                // Fallback to offline static disk assets if any
                resp = m_staticHandler.serveFile(req);
            }
        }

        std::string responseStr = resp.serializeToString();
        size_t totalSent = 0;
        while (totalSent < responseStr.size()) {
            int sent = send(sock, responseStr.data() + totalSent, static_cast<int>(responseStr.size() - totalSent), 0);
            if (sent <= 0) break;
            totalSent += sent;
        }

        shutdown(sock, SHUTDOWN_WRITE);
    }

    CLOSE_SOCK(sock);
}

HttpRequest HttpServer::parseRawRequest(std::string_view rawHttp, std::string clientIp) {
    HttpRequest req;
    req.clientIp = std::move(clientIp);

    std::string rawStr(rawHttp);
    std::stringstream ss(rawStr);
    std::string requestLine;
    if (!std::getline(ss, requestLine)) return req;

    if (!requestLine.empty() && requestLine.back() == '\r') requestLine.pop_back();

    std::stringstream ssLine(requestLine);
    std::string methodStr, fullPath, httpVersion;
    ssLine >> methodStr >> fullPath >> httpVersion;

    req.method = stringToHttpMethod(methodStr);

    // Split path and query string
    size_t qPos = fullPath.find('?');
    if (qPos != std::string::npos) {
        req.path = urlDecode(fullPath.substr(0, qPos));
        req.queryString = fullPath.substr(qPos + 1);

        std::string qStr(req.queryString);
        std::stringstream ssQuery(qStr);
        std::string pair;
        while (std::getline(ssQuery, pair, '&')) {
            size_t eqPos = pair.find('=');
            if (eqPos != std::string::npos) {
                req.queryParams[urlDecode(pair.substr(0, eqPos))] = urlDecode(pair.substr(eqPos + 1));
            } else if (!pair.empty()) {
                req.queryParams[urlDecode(pair)] = "";
            }
        }
    } else {
        req.path = urlDecode(fullPath);
    }

    // Parse headers
    std::string headerLine;
    while (std::getline(ss, headerLine) && headerLine != "\r" && !headerLine.empty()) {
        if (!headerLine.empty() && headerLine.back() == '\r') headerLine.pop_back();
        size_t colonPos = headerLine.find(':');
        if (colonPos != std::string::npos) {
            std::string key = headerLine.substr(0, colonPos);
            std::string val = headerLine.substr(colonPos + 1);
            size_t valStart = val.find_first_not_of(" \t");
            if (valStart != std::string::npos) val = val.substr(valStart);
            req.headers[std::move(key)] = std::move(val);
        }
    }

    // Remaining is body
    std::stringstream bodyStream;
    bodyStream << ss.rdbuf();
    req.body = bodyStream.str();

    return req;
}

} // namespace kms::server::http
