#define _CRT_SECURE_NO_WARNINGS
#include "HttpServer.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/common/Constants.hpp"
#include <cstring>
#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#endif
#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

namespace kms::server::http {

HttpServer::HttpServer(std::string bindAddress, uint16_t port, bool enableTls, std::string certPath, std::string keyPath, std::string caPath)
    : m_bindAddress(std::move(bindAddress)),
      m_port(port),
      m_enableTls(enableTls),
      m_tlsCertPath(std::move(certPath)),
      m_tlsKeyPath(std::move(keyPath)),
      m_tlsCaPath(std::move(caPath)) {}

HttpServer::~HttpServer() {
    stop();
}

core::Result<void> HttpServer::start() {
    if (m_running) {
        return core::Result<void>::err("HttpServer already running");
    }

#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif

    core::networking::WinsockGuard::ensureInitialized();

    if (m_enableTls) {
#ifdef OPENSSL_FOUND
        SSL_library_init();
        OpenSSL_add_all_algorithms();
        SSL_load_error_strings();

        const SSL_METHOD* method = TLS_server_method();
        SSL_CTX* ctx = SSL_CTX_new(method);
        if (!ctx) {
            return core::Result<void>::err("Failed to create OpenSSL SSL_CTX");
        }

        // Mutual TLS (Client Certificate Verification) when CA path is provided or via environment
        const char* envCa = std::getenv("KMS_TLS_CA");
        std::string caPath = (!m_tlsCaPath.empty()) ? m_tlsCaPath : (envCa ? std::string(envCa) : "");
        if (!caPath.empty()) {
            if (SSL_CTX_load_verify_locations(ctx, caPath.c_str(), nullptr) > 0) {
                SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
                KMS_LOG_INFO("HttpServer: Mutual TLS (mTLS) enabled with CA cert: " + caPath);
            } else {
                // Fail closed: an explicitly configured CA that cannot be loaded must
                // abort startup rather than silently drop mutual-TLS verification.
                SSL_CTX_free(ctx);
                return core::Result<void>::err("Failed to load TLS CA file: " + caPath);
            }
        }

        SSL_CTX_set_options(ctx, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1);

        if (SSL_CTX_use_certificate_file(ctx, m_tlsCertPath.c_str(), SSL_FILETYPE_PEM) <= 0) {
            SSL_CTX_free(ctx);
            return core::Result<void>::err("Failed to load TLS certificate from: " + m_tlsCertPath);
        }

        if (SSL_CTX_use_PrivateKey_file(ctx, m_tlsKeyPath.c_str(), SSL_FILETYPE_PEM) <= 0) {
            SSL_CTX_free(ctx);
            return core::Result<void>::err("Failed to load TLS private key from: " + m_tlsKeyPath);
        }

        if (!SSL_CTX_check_private_key(ctx)) {
            SSL_CTX_free(ctx);
            return core::Result<void>::err("TLS Private key does not match public certificate");
        }

        m_sslCtx = ctx;
#else
        return core::Result<void>::err("OpenSSL not available - TLS cannot be enabled");
#endif
    }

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

    if (m_port == 0) {
        sockaddr_in boundAddr{};
        socklen_t len = sizeof(boundAddr);
        if (getsockname(listenSock, reinterpret_cast<sockaddr*>(&boundAddr), &len) == 0) {
            m_port = ntohs(boundAddr.sin_port);
        }
    }

    if (listen(listenSock, SOMAXCONN) == SOCK_ERR) {
        CLOSE_SOCK(listenSock);
        return core::Result<void>::err("Failed to listen on socket");
    }

#ifdef _WIN32
    u_long nonblockMode = 1;
    ioctlsocket(listenSock, FIONBIO, &nonblockMode);
#else
    int flags = fcntl(listenSock, F_GETFL, 0);
    fcntl(listenSock, F_SETFL, flags | O_NONBLOCK);
#endif

    m_listenSocket = static_cast<uintptr_t>(listenSock);
    m_running = true;
    m_serverThread = std::make_unique<std::thread>(&HttpServer::serverLoop, this);

    if (m_enableTls) {
        KMS_LOG_INFO("HTTPS/REST API server listening on " + m_bindAddress + ":" + std::to_string(m_port) + " (TLS Enabled, Cert: " + m_tlsCertPath + ")");
    } else {
        KMS_LOG_INFO("HTTP/REST API server listening on " + m_bindAddress + ":" + std::to_string(m_port) + " (Plaintext HTTP)");
        KMS_LOG_WARN("SECURITY NOTICE: TLS is disabled. Passwords, session tokens, and screen telemetry will traverse the LAN in plaintext. Deploy on an isolated VLAN or reverse-proxy with TLS termination.");
    }
    return core::Result<void>::ok();
}

void HttpServer::stop() {
    if (!m_running) return;

    m_running = false;

    // Close/shutdown listen socket BEFORE joining loop to unblock select/accept.
    if (m_listenSocket != 0) {
        socket_t listenSock = static_cast<socket_t>(m_listenSocket);
        shutdown(listenSock, SHUTDOWN_BOTH);
        CLOSE_SOCK(listenSock);
        m_listenSocket = 0;
    }

    // Shut down and close all active client sockets so pending recv/send aborts immediately
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        for (uintptr_t s : m_activeSockets) {
            socket_t sock = static_cast<socket_t>(s);
            shutdown(sock, SHUTDOWN_BOTH);
            CLOSE_SOCK(sock);
        }
        m_activeSockets.clear();
    }

    if (m_serverThread && m_serverThread->joinable()) {
        m_serverThread->join();
    }
    m_serverThread.reset();

    if (m_listenSocket != 0) {
        socket_t sock = static_cast<socket_t>(m_listenSocket);
        CLOSE_SOCK(sock);
        m_listenSocket = 0;
    }

    // Join all in-flight client threads deterministically before Winsock cleanup
    // NOTE: Must collect threads OUTSIDE lock, then join OUTSIDE lock
    // to avoid deadlock: lock -> join (thread holds mutex inside) = deadlock
    std::vector<std::thread> threads_to_join;
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        for (auto& task : m_clientWorkers) {
            if (task.thread.joinable()) {
                threads_to_join.push_back(std::move(task.thread));
            }
        }
        m_clientWorkers.clear();
    }
    // Now join OUTSIDE the lock
    for (auto& t : threads_to_join) {
        if (t.joinable()) {
            t.join();
        }
    }

    if (m_sslCtx) {
#ifdef OPENSSL_FOUND
        SSL_CTX_free(static_cast<SSL_CTX*>(m_sslCtx));
#endif
        m_sslCtx = nullptr;
    }
    KMS_LOG_INFO("HTTP server stopped.");
}

bool HttpServer::isRunning() const noexcept {
    return m_running;
}

void HttpServer::serverLoop() {
    socket_t listenSock = static_cast<socket_t>(m_listenSocket);

    auto cleanupFinishedWorkers = [this]() {
        // Collect finished threads outside lock, join outside lock
        std::vector<std::thread> threads_to_join;
        {
            std::lock_guard<std::mutex> lock(m_clientMutex);
            for (auto it = m_clientWorkers.begin(); it != m_clientWorkers.end(); ) {
                if (*(it->done) && it->thread.joinable()) {
                    threads_to_join.push_back(std::move(it->thread));
                    it = m_clientWorkers.erase(it);
                } else {
                    ++it;
                }
            }
        }
        // Join OUTSIDE the lock
        for (auto& t : threads_to_join) {
            if (t.joinable()) {
                t.join();
            }
        }
    };

    while (m_running) {
        // Use select with a 200ms timeout so stop() is non-blocking on all OS platforms
        fd_set readFds;
        FD_ZERO(&readFds);
        FD_SET(listenSock, &readFds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 200000; // 200ms

        int sel = select(static_cast<int>(listenSock + 1), &readFds, nullptr, nullptr, &tv);
        cleanupFinishedWorkers();

        if (sel <= 0) {
            if (!m_running) break;
            continue;
        }

        while (m_running) {
            sockaddr_in clientAddr{};
#ifdef _WIN32
            int clientLen = sizeof(clientAddr);
#else
            socklen_t clientLen = sizeof(clientAddr);
#endif
            socket_t clientSock = accept(listenSock, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
            if (clientSock == INVALID_SOCK) {
                break;
            }

            // In Winsock, accepted sockets inherit non-blocking mode from listening socket.
            // Reset client socket to blocking mode so recv/send honors SO_RCVTIMEO/SO_SNDTIMEO.
#ifdef _WIN32
            u_long blockMode = 0;
            ioctlsocket(clientSock, FIONBIO, &blockMode);
#else
            int clientFlags = fcntl(clientSock, F_GETFL, 0);
            fcntl(clientSock, F_SETFL, clientFlags & ~O_NONBLOCK);
#endif

            char clientIp[INET_ADDRSTRLEN] = {0};
            inet_ntop(AF_INET, &(clientAddr.sin_addr), clientIp, INET_ADDRSTRLEN);

            // Socket timeout (10 seconds) so dropped/laggy clients don't wedge server threads
#ifdef _WIN32
            DWORD timeoutMs = 10000;
            setsockopt(clientSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            setsockopt(clientSock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            struct linger sl;
            sl.l_onoff = 1;
            sl.l_linger = 5;
            setsockopt(clientSock, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&sl), sizeof(sl));
#else
            struct timeval ctv;
            ctv.tv_sec = 10;
            ctv.tv_usec = 0;
            setsockopt(clientSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ctv), sizeof(ctv));
            setsockopt(clientSock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ctv), sizeof(ctv));
            struct linger sl;
            sl.l_onoff = 1;
            sl.l_linger = 5;
            setsockopt(clientSock, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&sl), sizeof(sl));
#endif

            // Bound concurrent client workers without TOCTOU race condition
            size_t current = m_activeClients.load();
            bool capacityAcquired = false;
            while (current < core::constants::MAX_CONCURRENT_HTTP_CLIENTS) {
                if (m_activeClients.compare_exchange_weak(current, current + 1)) {
                    capacityAcquired = true;
                    break;
                }
            }

            if (!capacityAcquired) {
                if (m_enableTls) {
                    // Never emit plaintext bytes on a TLS listener (not even a 503):
                    // clients would see raw HTTP on an encrypted port.
                    KMS_LOG_WARN("TLS listener at capacity: closing connection without sending plaintext");
                    CLOSE_SOCK(clientSock);
                    continue;
                }
                const char* busyResp = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\nContent-Length: 28\r\n\r\nServer Busy: Max Load Exceeded";
                send(clientSock, busyResp, static_cast<int>(strlen(busyResp)), 0);
                CLOSE_SOCK(clientSock);
                continue;
            }

            auto finishedFlag = std::make_shared<std::atomic<bool>>(false);
            uintptr_t sockHandle = static_cast<uintptr_t>(clientSock);

            // BUG-008: Check worker thread queue backpressure and perform periodic cleanup
            {
                std::lock_guard<std::mutex> lock(m_clientMutex);
                
                // Periodic cleanup of finished workers (every 10 connections)
                static std::atomic<int> connectionCount(0);
                if (++connectionCount % 10 == 0) {
                    // Remove finished workers from the queue
                    for (auto it = m_clientWorkers.begin(); it != m_clientWorkers.end(); ) {
                        if (it->thread.joinable() && it->done && *it->done) {
                            it->thread.join();
                            it = m_clientWorkers.erase(it);
                        } else {
                            ++it;
                        }
                    }
                }
                
                // Watermark check: reject if worker queue is backing up beyond capacity
                size_t workerCount = m_clientWorkers.size();
                if (workerCount > static_cast<size_t>(core::constants::MAX_CONCURRENT_HTTP_CLIENTS) * 1.5) {
                    if (m_enableTls) {
                        KMS_LOG_WARN("Worker queue oversubscribed (" + std::to_string(workerCount) + "); closing without response");
                        m_activeClients--;
                        CLOSE_SOCK(clientSock);
                        continue;
                    }
                    const char* overloadResp = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n\r\n";
                    send(clientSock, overloadResp, static_cast<int>(strlen(overloadResp)), 0);
                    m_activeClients--;
                    CLOSE_SOCK(clientSock);
                    continue;
                }
                
                m_activeSockets.push_back(sockHandle);
                m_clientWorkers.push_back(ClientWorker{
                    std::thread([this, sockHandle, ipStr = std::string(clientIp), finishedFlag]() {
                        handleClient(sockHandle, std::move(ipStr));
                        {
                            std::lock_guard<std::mutex> lock(m_clientMutex);
                            auto it = std::find(m_activeSockets.begin(), m_activeSockets.end(), sockHandle);
                            if (it != m_activeSockets.end()) {
                                m_activeSockets.erase(it);
                            }
                        }
                        m_activeClients--;
                        *finishedFlag = true;
                    }),
                    finishedFlag
                });
            }
        }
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

    // Fail closed (defense in depth): a TLS listener must never fall back to
    // plaintext recv/send when the SSL context is missing. start() guarantees
    // a context, so this branch indicates a serious internal error.
    if (m_enableTls && m_sslCtx == nullptr) {
        KMS_LOG_ERROR("TLS is enabled but no SSL context exists for peer " + clientIp + " (socket " + std::to_string(clientSocket) + "); closing without reading or writing");
        CLOSE_SOCK(sock);
        return;
    }

#ifdef OPENSSL_FOUND
    SSL* ssl = nullptr;
    if (m_enableTls && m_sslCtx != nullptr) {
        ssl = SSL_new(static_cast<SSL_CTX*>(m_sslCtx));
        if (!ssl) {
            KMS_LOG_WARN("TLS handshake failed for peer " + clientIp + " (socket " + std::to_string(clientSocket) + "): SSL_new failed");
            CLOSE_SOCK(sock);
            return;
        }
        SSL_set_fd(ssl, static_cast<int>(sock));
        if (SSL_accept(ssl) <= 0) {
            unsigned long errQueue = ERR_get_error();
            char errBuf[256] = {0};
            if (errQueue != 0) {
                ERR_error_string_n(errQueue, errBuf, sizeof(errBuf));
            }
            KMS_LOG_WARN("TLS handshake failed for peer " + clientIp + " (socket " + std::to_string(clientSocket) + "): " +
                         (errQueue != 0 ? std::string(errBuf) : std::string("no OpenSSL error queued")));
            SSL_free(ssl);
            CLOSE_SOCK(sock);
            return;
        }
    }

    auto doRecv = [sock, ssl](char* buf, int len) -> int {
        if (ssl) {
            return SSL_read(ssl, buf, len);
        }
        return recv(sock, buf, len, 0);
    };

    auto doSend = [sock, ssl](const char* buf, int len) -> int {
        if (ssl) {
            return SSL_write(ssl, buf, len);
        }
        return send(sock, buf, len, 0);
    };
#else
    auto doRecv = [sock](char* buf, int len) -> int {
        return recv(sock, buf, len, 0);
    };

    auto doSend = [sock](const char* buf, int len) -> int {
        return send(sock, buf, len, 0);
    };
#endif

    std::string rawHttp;
    rawHttp.reserve(16384);
    std::vector<char> buffer(8192);

    size_t headerEnd = std::string::npos;
    size_t headerDelimiterLen = 4;

    // Multi-pass header accumulation loop until complete headers or max limit (BUG-08)
    constexpr size_t MAX_HEADER_BYTES = 32768; // 32KB max headers
    while (rawHttp.size() < MAX_HEADER_BYTES) {
        int bytesRead = doRecv(buffer.data(), static_cast<int>(buffer.size()));
        if (bytesRead <= 0) break;
        rawHttp.append(buffer.data(), bytesRead);

        headerEnd = rawHttp.find("\r\n\r\n");
        if (headerEnd != std::string::npos) {
            headerDelimiterLen = 4;
            break;
        }
        headerEnd = rawHttp.find("\n\n");
        if (headerEnd != std::string::npos) {
            headerDelimiterLen = 2;
            break;
        }
    }

    if (!rawHttp.empty() && headerEnd != std::string::npos) {
        std::string headersPart = rawHttp.substr(0, headerEnd);
        size_t bodyStart = headerEnd + headerDelimiterLen;
        size_t initialBodyBytes = rawHttp.size() - bodyStart;

        std::string headersLower = headersPart;
        for (char& c : headersLower) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        size_t clPos = headersLower.find("content-length:");
        size_t targetLen = (clPos != std::string::npos) ? 15 : 0;

        if (clPos != std::string::npos) {
            size_t valStart = headersPart.find_first_not_of(" \t", clPos + targetLen);
            size_t valEnd = headersPart.find_first_of("\r\n", valStart);
            if (valStart != std::string::npos) {
                std::string clStr = headersPart.substr(valStart, (valEnd != std::string::npos ? valEnd - valStart : std::string::npos));
                try {
                    size_t contentLength = std::stoull(clStr);
                    if (contentLength > core::constants::MAX_REQUEST_BODY_BYTES) {
                        HttpResponse tooLarge = HttpResponse::error(413, "Payload Too Large: Exceeds 16MB limit");
                        std::string s = tooLarge.serializeToString();
                        doSend(s.data(), static_cast<int>(s.size()));
#ifdef OPENSSL_FOUND
                        if (ssl) {
                            SSL_shutdown(ssl);
                            SSL_free(ssl);
                        }
#endif
                        CLOSE_SOCK(sock);
                        return;
                    }
                    while (initialBodyBytes < contentLength) {
                        int r = doRecv(buffer.data(), static_cast<int>(buffer.size()));
                        if (r <= 0) break;
                        rawHttp.append(buffer.data(), r);
                        initialBodyBytes += r;
                    }
                } catch (...) {}
            }
        }
    }

    if (!rawHttp.empty()) {
        HttpRequest req = parseRawRequest(rawHttp, std::move(clientIp));

        HttpResponse resp = m_router.route(req);

        std::string responseStr = resp.serializeToString();
        size_t totalSent = 0;
        while (totalSent < responseStr.size()) {
            int sent = doSend(responseStr.data() + totalSent, static_cast<int>(responseStr.size() - totalSent));
            if (sent <= 0) break;
            totalSent += sent;
        }

#ifdef OPENSSL_FOUND
        if (ssl) {
            SSL_shutdown(ssl);
        } else {
            shutdown(sock, SHUTDOWN_WRITE);
        }
#else
        shutdown(sock, SHUTDOWN_WRITE);
#endif
    }

#ifdef OPENSSL_FOUND
    if (ssl) {
        SSL_free(ssl);
    }
#endif
    CLOSE_SOCK(sock);
}

HttpRequest HttpServer::parseRawRequest(std::string_view rawHttp, std::string clientIp) {
    HttpRequest req;
    req.clientIp = std::move(clientIp);

    size_t headerEnd = rawHttp.find("\r\n\r\n");
    size_t headerDelimiterLen = 4;
    if (headerEnd == std::string::npos) {
        headerEnd = rawHttp.find("\n\n");
        if (headerEnd != std::string::npos) {
            headerDelimiterLen = 2;
        }
    }

    std::string_view headersPart = (headerEnd != std::string::npos) ? rawHttp.substr(0, headerEnd) : rawHttp;
    if (headerEnd != std::string::npos) {
        req.body = std::string(rawHttp.substr(headerEnd + headerDelimiterLen));
    }

    std::string headersStr(headersPart);
    std::stringstream ss(headersStr);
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

            std::string lowerKey = key;
            std::transform(lowerKey.begin(), lowerKey.end(), lowerKey.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            req.headers[lowerKey] = val;
            req.headers[std::move(key)] = std::move(val);
        }
    }

    // Truncate req.body to exact Content-Length if specified (fixing body framing / over-read bug)
    std::string clStr = req.getHeader("content-length");
    if (!clStr.empty()) {
        try {
            size_t cl = std::stoull(clStr);
            if (req.body.size() > cl) {
                req.body.resize(cl);
            }
        } catch (...) {}
    } else {
        std::string teStr = req.getHeader("transfer-encoding");
        if (teStr.find("chunked") != std::string::npos) {
            std::string dechunked;
            size_t pos = 0;
            while (pos < req.body.size()) {
                size_t lineEnd = req.body.find("\r\n", pos);
                if (lineEnd == std::string::npos) break;
                std::string chunkSizeHex = req.body.substr(pos, lineEnd - pos);
                size_t chunkSize = 0;
                try {
                    chunkSize = std::stoul(chunkSizeHex, nullptr, 16);
                } catch (...) { break; }
                if (chunkSize == 0) break;
                pos = lineEnd + 2;
                if (pos + chunkSize > req.body.size()) break;
                dechunked.append(req.body.substr(pos, chunkSize));
                pos += chunkSize + 2;
            }
            req.body = std::move(dechunked);
        }
    }

    return req;
}

} // namespace kms::server::http
