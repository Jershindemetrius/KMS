// KmsApiClient implementation for KMS Console
// Pure API client - no local database access, no server services
// Connects to remote KMS Server via HTTP

#define _CRT_SECURE_NO_WARNINGS
#include "KmsApiClient.hpp"
#include "core/common/Constants.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/logging/Logger.hpp"
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <cctype>
#include <fstream>
#ifndef _WIN32
#include <fcntl.h>
#include <cerrno>
#include <sys/select.h>
#endif
#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#endif

namespace kms::console::api {

KmsApiClient& KmsApiClient::instance() {
    static KmsApiClient s_instance;
    return s_instance;
}

KmsApiClient::KmsApiClient() {
    // Check environment overrides for initial endpoint
    if (const char* envHost = std::getenv("KMS_SERVER_HOST")) {
        if (envHost && std::strlen(envHost) > 0) {
            m_serverHost = envHost;
        }
    }
    if (const char* envPort = std::getenv("KMS_SERVER_PORT")) {
        if (envPort && std::strlen(envPort) > 0) {
            try {
                m_serverPort = static_cast<uint16_t>(std::stoi(envPort));
            } catch (...) {}
        }
    }
    if (const char* envTls = std::getenv("KMS_TLS_ENABLED")) {
        if (envTls && std::strlen(envTls) > 0) {
            std::string tlsStr(envTls);
            m_useTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    } else if (const char* envServerTls = std::getenv("KMS_SERVER_TLS")) {
        if (envServerTls && std::strlen(envServerTls) > 0) {
            std::string tlsStr(envServerTls);
            m_useTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    }
    if (const char* envCa = std::getenv("KMS_TLS_CA")) {
        if (envCa && std::strlen(envCa) > 0) {
            m_tlsCaPath = envCa;
        }
    }
}

KmsApiClient::KmsApiClient(std::string host, uint16_t port) {
    setServerEndpoint(std::move(host), port);
}

KmsApiClient::KmsApiClient(const std::string& baseUrl) {
    setServerEndpoint(baseUrl, core::constants::DEFAULT_HTTP_PORT);
}

void KmsApiClient::setServerEndpoint(std::string host, uint16_t port) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Trim whitespace.
    auto trim = [](std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        size_t e = s.find_last_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string{};
        return s.substr(b, e - b + 1);
    };
    host = trim(host);
    if (host.rfind("https://", 0) == 0) {
        m_useTls = true;
        host = host.substr(8);
    } else if (host.rfind("http://", 0) == 0) {
        m_useTls = false;
        host = host.substr(7);
    }
    // Strip any path/query suffix (e.g. "host:8080/api/v1" -> "host:8080").
    size_t slash = host.find_first_of("/?#");
    if (slash != std::string::npos) host = host.substr(0, slash);
    host = trim(host);
    // IPv6 bracket form: [::1] or [::1]:8080.
    if (!host.empty() && host.front() == '[') {
        size_t close = host.find(']');
        if (close != std::string::npos) {
            std::string inner = host.substr(1, close - 1);
            std::string rest = host.substr(close + 1);
            if (!rest.empty() && rest.front() == ':') {
                try { port = static_cast<uint16_t>(std::stoi(rest.substr(1))); } catch (...) {}
            }
            host = inner;
        }
    } else {
        // Only split host:port on a single colon (avoid bare IPv6 without brackets).
        size_t firstColon = host.find(':');
        if (firstColon != std::string::npos && host.find(':', firstColon + 1) == std::string::npos) {
            try {
                port = static_cast<uint16_t>(std::stoi(host.substr(firstColon + 1)));
            } catch (...) {}
            host = trim(host.substr(0, firstColon));
        }
    }
    // Strip stray brackets if any remain.
    if (!host.empty() && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
    }
    m_serverHost = host;
    m_serverPort = (port == 0) ? core::constants::DEFAULT_HTTP_PORT : port;
    if (m_serverPort == 443 || m_serverPort == 8443) {
        m_useTls = true;
    }
}

void KmsApiClient::setTlsEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_useTls = enabled;
}

bool KmsApiClient::isTlsEnabled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_useTls;
}

void KmsApiClient::setTlsCaPath(std::string caPath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_tlsCaPath = std::move(caPath);
}

void KmsApiClient::setAllowSelfSigned(bool allow) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_allowSelfSigned = allow;
}

std::string KmsApiClient::getServerHost() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverHost;
}

uint16_t KmsApiClient::getServerPort() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverPort;
}

std::string KmsApiClient::getBaseUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return (m_useTls ? "https://" : "http://") + m_serverHost + ":" + std::to_string(m_serverPort);
}

std::string KmsApiClient::getAuthToken() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_authToken;
}

void KmsApiClient::setAuthToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_authToken = token;
}

bool KmsApiClient::isAuthenticated() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_authToken.empty();
}

AuthModel KmsApiClient::getCurrentUser() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_currentUser;
}

void KmsApiClient::clearAuth() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_authToken.clear();
    m_currentUser = AuthModel{};
    m_sessionExpired = false;
}

bool KmsApiClient::consumeSessionExpired() {
    std::lock_guard<std::mutex> lock(m_mutex);
    bool expired = m_sessionExpired;
    m_sessionExpired = false;
    return expired;
}

void KmsApiClient::setSessionExpiredCallback(SessionExpiredCallback cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionExpiredCallback = std::move(cb);
}

static std::string extractErrorMessage(const KmsApiClient::HttpResponseRaw& r) {
    auto errJson = core::json::Value::parse(r.body);
    if (errJson.isObject()) {
        if (errJson.hasKey("message") && errJson["message"].isString()) {
            return errJson["message"].asString();
        }
        if (errJson.hasKey("error") && errJson["error"].isString()) {
            return errJson["error"].asString();
        }
    }
    if (!r.body.empty() && r.body.size() < 256) {
        return r.body;
    }
    return "HTTP " + std::to_string(r.statusCode);
}

static std::string urlEncodePathSegment(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

static std::string dechunkBody(const std::string& raw) {
    std::string out;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t eol = raw.find("\r\n", pos);
        size_t eolLen = 2;
        if (eol == std::string::npos) {
            eol = raw.find('\n', pos);
            eolLen = 1;
        }
        if (eol == std::string::npos) break;
        std::string sizeLine = raw.substr(pos, eol - pos);
        size_t semi = sizeLine.find(';');
        if (semi != std::string::npos) sizeLine = sizeLine.substr(0, semi);
        // Trim whitespace.
        size_t b = sizeLine.find_first_not_of(" \t");
        size_t e = sizeLine.find_last_not_of(" \t");
        if (b == std::string::npos) break;
        sizeLine = sizeLine.substr(b, e - b + 1);
        unsigned long chunkSize = 0;
        try { chunkSize = std::stoul(sizeLine, nullptr, 16); } catch (...) { break; }
        pos = eol + eolLen;
        if (chunkSize == 0) break;
        if (pos + chunkSize > raw.size()) {
            // Truncated final chunk: take what's available.
            out.append(raw.substr(pos));
            break;
        }
        out.append(raw.substr(pos, chunkSize));
        pos += chunkSize;
        // Skip trailing CRLF after chunk data.
        if (raw.compare(pos, 2, "\r\n") == 0) pos += 2;
        else if (pos < raw.size() && raw[pos] == '\n') pos += 1;
    }
    return out;
}

KmsApiClient::HttpResponseRaw KmsApiClient::request(const std::string& method, const std::string& path,
                                                     const std::string& jsonBody,
                                                     const std::vector<std::pair<std::string, std::string>>& extraHeaders) const {
    HttpResponseRaw res;
    core::networking::WinsockGuard::ensureInitialized();

    std::string host;
    uint16_t port = core::constants::DEFAULT_HTTP_PORT;
    std::string token;
    bool useTls = false;
    std::string caPath;
    bool allowSelfSigned = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        host = m_serverHost;
        port = m_serverPort;
        token = m_authToken;
        useTls = m_useTls;
        caPath = m_tlsCaPath;
        allowSelfSigned = m_allowSelfSigned;
    }
    // Upgrade-only: an operator TLS flag can enable TLS, never silently downgrade it.
    if (!useTls) {
        if (const char* e1 = std::getenv("KMS_SERVER_TLS")) {
            std::string s(e1);
            if (s == "1" || s == "true" || s == "TRUE" || s == "yes") useTls = true;
        } else if (const char* e2 = std::getenv("KMS_TLS_ENABLED")) {
            std::string s(e2);
            if (s == "1" || s == "true" || s == "TRUE" || s == "yes") useTls = true;
        }
    }
    if (caPath.empty()) {
        if (const char* eca = std::getenv("KMS_TLS_CA")) {
            if (eca && std::strlen(eca) > 0) caPath = eca;
        }
    }
    if (!allowSelfSigned) {
        if (const char* envInsecure = std::getenv("KMS_ALLOW_INSECURE_DEV")) {
            bool devBypass = (std::strcmp(envInsecure, "1") == 0 || std::strcmp(envInsecure, "true") == 0);
            if (devBypass) {
                // Development-only bypass: never honored in production.
                bool isProd = false;
                if (const char* e = std::getenv("KMS_ENV")) {
                    isProd = (std::strcmp(e, "production") == 0 || std::strcmp(e, "PRODUCTION") == 0);
                }
                if (!isProd) {
                    allowSelfSigned = true;
                }
            }
        }
    }
    // Production fail-closed: plaintext transport is never sent.
    {
        bool isProd = false;
        if (const char* e = std::getenv("KMS_ENV")) {
            isProd = (std::strcmp(e, "production") == 0 || std::strcmp(e, "PRODUCTION") == 0);
        }
        if (isProd && !useTls) {
            res.statusCode = 0;
            res.body = "Production mode requires TLS (plaintext HTTP forbidden). Set KMS_SERVER_TLS=1 / KMS_TLS_ENABLED=1 with a trusted CA.";
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_serverOnline = false;
                m_lastConnectionError = res.body;
            }
            return res;
        }
        // Production ignores the dev bypass even if it slipped through.
        if (isProd) allowSelfSigned = false;
    }

    if (host.empty()) {
        res.statusCode = 0;
        res.body = "KMS Console server endpoint is unconfigured. Localhost fallback is disabled.";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    std::string resolveHost = host;
    std::string portStr = std::to_string(port);

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* addrResult = nullptr;
    int gaiRes = getaddrinfo(resolveHost.c_str(), portStr.c_str(), &hints, &addrResult);
    if (gaiRes != 0 || !addrResult) {
        res.statusCode = 0;
        res.body = "Unable to resolve server host: " + resolveHost;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    socket_t sock = INVALID_SOCK;
    for (addrinfo* ptr = addrResult; ptr != nullptr; ptr = ptr->ai_next) {
        sock = socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol);
        if (sock == INVALID_SOCK) continue;

        // Enforce bounded non-blocking connect (3s)
        bool connected = false;
#ifdef _WIN32
        u_long nonblock = 1;
        if (ioctlsocket(sock, FIONBIO, &nonblock) == 0) {
            int rc = connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen));
            if (rc == 0) {
                connected = true;
            } else if (WSAGetLastError() == WSAEWOULDBLOCK || WSAGetLastError() == WSAEINPROGRESS) {
                fd_set wfds, efds;
                FD_ZERO(&wfds);
                FD_SET(sock, &wfds);
                FD_ZERO(&efds);
                FD_SET(sock, &efds);
                struct timeval tvConn;
                tvConn.tv_sec = 3;
                tvConn.tv_usec = 0;
                if (select(0, nullptr, &wfds, &efds, &tvConn) > 0) {
                    if (FD_ISSET(sock, &wfds) && !FD_ISSET(sock, &efds)) {
                        int sockErr = 0;
                        int len = sizeof(sockErr);
                        getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&sockErr), &len);
                        connected = (sockErr == 0);
                    }
                }
            }
            nonblock = 0;
            ioctlsocket(sock, FIONBIO, &nonblock);
        } else if (connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) != SOCK_ERR) {
            connected = true;
        }
#else
        int origFlags = fcntl(sock, F_GETFL, 0);
        bool nbOk = (origFlags >= 0) && (fcntl(sock, F_SETFL, origFlags | O_NONBLOCK) == 0);
        if (nbOk) {
            int rc = connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen));
            if (rc == 0) {
                connected = true;
            } else if (errno == EINPROGRESS) {
                fd_set wfds, efds;
                FD_ZERO(&wfds);
                FD_SET(sock, &wfds);
                FD_ZERO(&efds);
                FD_SET(sock, &efds);
                struct timeval tvConn;
                tvConn.tv_sec = 3;
                tvConn.tv_usec = 0;
                if (select(sock + 1, nullptr, &wfds, &efds, &tvConn) > 0) {
                    if (FD_ISSET(sock, &wfds) && !FD_ISSET(sock, &efds)) {
                        int sockErr = 0;
                        socklen_t len = sizeof(sockErr);
                        getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&sockErr), &len);
                        connected = (sockErr == 0);
                    }
                }
            }
            fcntl(sock, F_SETFL, origFlags);
        } else if (connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) != SOCK_ERR) {
            connected = true;
        }
#endif

        if (connected) {
#ifdef _WIN32
            DWORD timeout = 4000;
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
            struct timeval tv;
            tv.tv_sec = 4;
            tv.tv_usec = 0;
            setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
            break;
        }

        CLOSE_SOCK(sock);
        sock = INVALID_SOCK;
    }
    freeaddrinfo(addrResult);

    if (sock == INVALID_SOCK) {
        res.statusCode = 0;
        res.body = "Failed to connect to server at " + host + ":" + std::to_string(port);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

#ifdef OPENSSL_FOUND
    SSL* ssl = nullptr;
    SSL_CTX* sslCtx = nullptr;
    if (useTls) {
        static std::once_flag s_sslInitOnce;
        std::call_once(s_sslInitOnce, []() {
            SSL_library_init();
            OpenSSL_add_all_algorithms();
            SSL_load_error_strings();
        });

        sslCtx = SSL_CTX_new(TLS_client_method());
        if (!sslCtx) {
            CLOSE_SOCK(sock);
            res.statusCode = 0;
            res.body = "Failed to create OpenSSL client context";
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_serverOnline = false;
                m_lastConnectionError = res.body;
            }
            return res;
        }

        if (!caPath.empty()) {
            if (SSL_CTX_load_verify_locations(sslCtx, caPath.c_str(), nullptr) <= 0) {
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(sock);
                res.statusCode = 0;
                res.body = "Failed to load CA file: " + caPath;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_serverOnline = false;
                    m_lastConnectionError = res.body;
                }
                return res;
            }
            SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER, nullptr);
        } else if (allowSelfSigned) {
            // NOTE: SSL_VERIFY_NONE used when allowSelfSigned=true (development/self-signed cert environments only).
            // TODO: In production, provision a proper CA and call setTlsCaPath() or setAllowSelfSigned(false) to enforce SSL_VERIFY_PEER.
            SSL_CTX_set_verify(sslCtx, SSL_VERIFY_NONE, nullptr);
        } else {
            SSL_CTX_set_default_verify_paths(sslCtx);
            SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER, nullptr);
        }

        ssl = SSL_new(sslCtx);
        if (!ssl) {
            SSL_CTX_free(sslCtx);
            CLOSE_SOCK(sock);
            res.statusCode = 0;
            res.body = "Failed to create SSL structure";
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_serverOnline = false;
                m_lastConnectionError = res.body;
            }
            return res;
        }

        SSL_set_tlsext_host_name(ssl, resolveHost.c_str());
        SSL_set_fd(ssl, static_cast<int>(sock));

        if (SSL_connect(ssl) <= 0) {
            SSL_free(ssl);
            SSL_CTX_free(sslCtx);
            CLOSE_SOCK(sock);
            res.statusCode = 0;
            res.body = "TLS handshake / certificate verification failed";
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_serverOnline = false;
                m_lastConnectionError = res.body;
            }
            return res;
        }

        if (!allowSelfSigned) {
            long verifyRes = SSL_get_verify_result(ssl);
            if (verifyRes != X509_V_OK) {
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(sock);
                res.statusCode = 0;
                res.body = "TLS certificate validation failed (verify result=" + std::to_string(verifyRes) + ")";
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_serverOnline = false;
                    m_lastConnectionError = res.body;
                }
                return res;
            }

            X509* peerCert = SSL_get_peer_certificate(ssl);
            if (!peerCert) {
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(sock);
                res.statusCode = 0;
                res.body = "TLS peer certificate missing";
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_serverOnline = false;
                    m_lastConnectionError = res.body;
                }
                return res;
            }

            bool hostMatch = (X509_check_host(peerCert, resolveHost.c_str(), resolveHost.length(), 0, nullptr) == 1) ||
                             (X509_check_ip_asc(peerCert, resolveHost.c_str(), 0) == 1);
            X509_free(peerCert);

            if (!hostMatch) {
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(sock);
                res.statusCode = 0;
                res.body = "TLS certificate hostname mismatch for " + resolveHost;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_serverOnline = false;
                    m_lastConnectionError = res.body;
                }
                return res;
            }
        }
    }

    auto doSend = [sock, ssl](const char* buf, int len) -> int {
        if (ssl) return SSL_write(ssl, buf, len);
        return send(sock, buf, len, 0);
    };

    auto doRecv = [sock, ssl](char* buf, int len) -> int {
        if (ssl) return SSL_read(ssl, buf, len);
        return recv(sock, buf, len, 0);
    };
#else
    if (useTls) {
        CLOSE_SOCK(sock);
        res.statusCode = 0;
        res.body = "OpenSSL not available - TLS cannot be used";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    auto doSend = [sock](const char* buf, int len) -> int {
        return send(sock, buf, len, 0);
    };

    auto doRecv = [sock](char* buf, int len) -> int {
        return recv(sock, buf, len, 0);
    };
#endif

    std::stringstream reqStream;
    reqStream << method << " " << path << " HTTP/1.1\r\n";
    reqStream << "Host: " << host << ":" << port << "\r\n";
    reqStream << "User-Agent: KMS-NativeClient/1.0\r\n";
    bool acceptSet = false;
    for (const auto& h : extraHeaders) {
        if (h.first == "accept" || h.first == "Accept") {
            reqStream << "Accept: " << h.second << "\r\n";
            acceptSet = true;
        }
    }
    if (!acceptSet) reqStream << "Accept: application/json\r\n";
    reqStream << "Connection: close\r\n";
    for (const auto& h : extraHeaders) {
        if (h.first != "accept" && h.first != "Accept") {
            reqStream << h.first << ": " << h.second << "\r\n";
        }
    }
    if (!token.empty()) {
        reqStream << "Authorization: Bearer " << token << "\r\n";
    }
    if (!jsonBody.empty()) {
        reqStream << "Content-Type: application/json\r\n";
        reqStream << "Content-Length: " << jsonBody.size() << "\r\n";
    }
    reqStream << "\r\n";
    if (!jsonBody.empty()) {
        reqStream << jsonBody;
    }

    std::string reqStr = reqStream.str();
    const char* sendPtr = reqStr.c_str();
    size_t remaining = reqStr.size();
    bool sendOk = true;
    while (remaining > 0) {
        int sent = doSend(sendPtr, static_cast<int>(remaining));
        if (sent <= 0) {
            sendOk = false;
            break;
        }
        sendPtr += sent;
        remaining -= static_cast<size_t>(sent);
    }

    if (!sendOk) {
#ifdef OPENSSL_FOUND
        if (ssl) {
            SSL_shutdown(ssl);
            SSL_free(ssl);
        }
        if (sslCtx) SSL_CTX_free(sslCtx);
#endif
        CLOSE_SOCK(sock);
        res.statusCode = 0;
        res.body = "Failed to send request";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    std::string rawResponse;
    char buffer[4096];
    while (true) {
        int r = doRecv(buffer, sizeof(buffer));
        if (r <= 0) break;
        rawResponse.append(buffer, r);
    }

#ifdef OPENSSL_FOUND
    if (ssl) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
    }
    if (sslCtx) SSL_CTX_free(sslCtx);
#endif
    CLOSE_SOCK(sock);

    if (rawResponse.empty()) {
        res.statusCode = 0;
        res.body = "Empty response received from server";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    size_t headerEnd = rawResponse.find("\r\n\r\n");
    size_t delimLen = 4;
    if (headerEnd == std::string::npos) {
        headerEnd = rawResponse.find("\n\n");
        delimLen = 2;
    }

    std::string headers = (headerEnd != std::string::npos) ? rawResponse.substr(0, headerEnd) : rawResponse;
    if (headerEnd != std::string::npos) {
        res.body = rawResponse.substr(headerEnd + delimLen);
    }

    std::stringstream hs(headers);
    std::string statusLine;
    if (std::getline(hs, statusLine)) {
        std::stringstream ss(statusLine);
        std::string httpVer;
        int code = 0;
        ss >> httpVer >> code;
        res.statusCode = code;
    }

    std::string hLine;
    while (std::getline(hs, hLine)) {
        if (!hLine.empty() && hLine.back() == '\r') hLine.pop_back();
        size_t colon = hLine.find(':');
        if (colon != std::string::npos) {
            std::string k = hLine.substr(0, colon);
            std::string v = hLine.substr(colon + 1);
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            res.headers[k] = v;
        }
    }

    // Honor Content-Length and chunked Transfer-Encoding (de-chunk).
    {
        auto teIt = res.headers.find("transfer-encoding");
        bool isChunked = (teIt != res.headers.end()) &&
            (teIt->second.find("chunked") != std::string::npos ||
             teIt->second.find("Chunked") != std::string::npos ||
             teIt->second.find("CHUNKED") != std::string::npos);
        if (isChunked) {
            res.body = dechunkBody(res.body);
        } else {
            auto clIt = res.headers.find("content-length");
            if (clIt != res.headers.end()) {
                try {
                    size_t want = static_cast<size_t>(std::stoul(clIt->second));
                    if (res.body.size() > want) res.body.resize(want);
                } catch (...) {}
            }
        }
    }

    // Mark server as online on successful response
    if (res.statusCode > 0) {
        SessionExpiredCallback onExpired;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = true;
            m_lastConnectionError.clear();
            // Phase 2 (KMS-D-005): a 401 answered to a token-bearing request means
            // the session died server-side (expiry/revocation). Login failures
            // without a token must never trigger session expiration.
            if (res.statusCode == 401 && !token.empty()) {
                m_sessionExpired = true;
                onExpired = m_sessionExpiredCallback;
            }
        }
        if (onExpired) {
            onExpired();
        }
    }

    return res;
}

core::Result<HealthModel> KmsApiClient::checkHealth() {
    auto r = request("GET", "/api/v1/health");
    if (r.statusCode != 200) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = false;
        m_lastConnectionError = r.body.empty() ? ("HTTP " + std::to_string(r.statusCode)) : r.body;
        return core::Result<HealthModel>::err(m_lastConnectionError);
    }
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = false;
        m_lastConnectionError = "Invalid JSON response from health endpoint";
        return core::Result<HealthModel>::err(m_lastConnectionError);
    }
    HealthModel h;
    h.status = json["status"].asStringOr("healthy");
    h.app = json["app"].asStringOr("");
    h.version = json["version"].asStringOr("");
    h.onlineDevices = json["onlineDevices"].asInt(0);
    h.activeSessions = json["activeSessions"].asInt(0);
    h.requiresSetup = json["requiresSetup"].asBool(false);
    
    // Mark server as online on successful health check
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = true;
        m_lastConnectionError.clear();
    }
    return core::Result<HealthModel>::ok(h);
}

bool KmsApiClient::isServerOnline() const {
    auto res = const_cast<KmsApiClient*>(this)->checkHealth();
    return res.isOk();
}

bool KmsApiClient::wasServerOnline() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverOnline;
}

std::string KmsApiClient::getLastConnectionError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastConnectionError;
}

core::Result<void> KmsApiClient::setupAdmin(const std::string& email, const std::string& username, const std::string& password, const std::string& fullName) {
    core::json::Value body(core::json::Object{});
    body["email"] = email;
    body["username"] = username;
    body["password"] = password;
    body["fullName"] = fullName;

    auto r = request("POST", "/api/v1/auth/setup-admin", body.serialize());
    if (r.statusCode == 200) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<AuthModel> KmsApiClient::login(const std::string& emailOrUser, const std::string& password) {
    return login(emailOrUser, password, "", "");
}

core::Result<AuthModel> KmsApiClient::login(const std::string& emailOrUser, const std::string& password, const std::string& deviceId, const std::string& deviceToken) {
    core::json::Value body(core::json::Object{});
    body["email"] = emailOrUser;
    body["password"] = password;
    if (!deviceId.empty()) body["deviceId"] = deviceId;
    if (!deviceToken.empty()) body["deviceToken"] = deviceToken;

    auto r = request("POST", "/api/v1/auth/login", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<AuthModel>::err(extractErrorMessage(r));
    }

    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        return core::Result<AuthModel>::err("Malformed server login response");
    }

    AuthModel auth;
    auth.token = json["token"].asStringOr("");
    if (auth.token.empty()) {
        return core::Result<AuthModel>::err("Authentication response missing access token.");
    }
    auth.userId = json["userId"].asStringOr("");
    auth.username = json["username"].asStringOr("");
    auth.fullName = json["fullName"].asStringOr("");
    auth.role = core::stringToRole(json["role"].asStringOr("Student"));
    auth.mustChangePassword = json["mustChangePassword"].asBool(false);
    auth.email = emailOrUser;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_authToken = auth.token;
        m_currentUser = auth;
        m_sessionExpired = false;
    }

    return core::Result<AuthModel>::ok(auth);
}

core::Result<AuthModel> KmsApiClient::getMe() {
    auto r = request("GET", "/api/v1/auth/me");
    if (r.statusCode != 200) {
        return core::Result<AuthModel>::err("Failed to retrieve current user info (HTTP " + std::to_string(r.statusCode) + ")");
    }
    auto json = core::json::Value::parse(r.body);
    AuthModel auth;
    auth.userId = json["userId"].asStringOr("");
    auth.username = json["username"].asStringOr("");
    auth.email = json["email"].asStringOr("");
    auth.fullName = json["fullName"].asStringOr("");
    auth.role = core::stringToRole(json["role"].asStringOr("Student"));
    auth.mustChangePassword = json["mustChangePassword"].asBool(false);
    auth.department = json["department"].asStringOr("");
    auth.registrationNumber = json["registrationNumber"].asStringOr("");
    auth.employeeId = json["employeeId"].asStringOr("");
    auth.macAddress = json["macAddress"].asStringOr("");
    auth.ipOrHostname = json["ipOrHostname"].asStringOr("");
    auth.assignedClassId = json["assignedClassId"].asStringOr("");
    auth.assignedClassName = json["assignedClassName"].asStringOr("");
    auth.assignedDeviceId = json["assignedDeviceId"].asStringOr("");
    auth.isActive = json["isActive"].asBool(true);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auth.token = m_authToken;
        m_currentUser = auth;
    }
    return core::Result<AuthModel>::ok(auth);
}

core::Result<void> KmsApiClient::logout() {
    if (isAuthenticated()) {
        (void)request("POST", "/api/v1/auth/logout");
    }
    clearAuth();
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::changePassword(const std::string& oldPass, const std::string& newPass) {
    core::json::Value body(core::json::Object{});
    body["oldPassword"] = oldPass;
    body["newPassword"] = newPass;

    auto r = request("POST", "/api/v1/auth/change-password", body.serialize());
    if (r.statusCode == 200) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<std::vector<DeviceModel>> KmsApiClient::fetchDevices() {
    auto r = request("GET", "/api/v1/devices");
    if (r.statusCode != 200) {
        return core::Result<std::vector<DeviceModel>>::err("Failed to fetch devices: " + extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("devices") && json["devices"].isArray()) {
        items = json["devices"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<DeviceModel>>::err("Expected array of devices");
    }
    std::vector<DeviceModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        DeviceModel d;
        d.deviceId = item["deviceId"].asStringOr("");
        d.hostname = item["hostname"].asStringOr("");
        d.currentIp = item["currentIp"].asStringOr("");
        d.macAddress = item["macAddress"].asStringOr("");
        d.assignedSeat = item["assignedSeat"].asStringOr("");
        d.assignedUserId = item["assignedUserId"].asStringOr(item["currentUserId"].asStringOr(""));
        d.assignedUserRole = item["assignedUserRole"].asStringOr("");
        d.os = item["os"].asStringOr("");
        d.osVersion = item["osVersion"].asStringOr("");
        d.cpuArch = item["cpuArch"].asStringOr("");
        d.agentVersion = item["agentVersion"].asStringOr("");
        d.status = item["status"].asStringOr("PendingApproval");
        d.lastSeen = item["lastSeen"].asStringOr("");
        d.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
        d.isLocked = (d.status == "Disabled");

        if (item.hasKey("capabilities") && item["capabilities"].isObject()) {
            const auto& caps = item["capabilities"];
            d.canCaptureScreen = caps["canCaptureScreen"].asBool(false);
            d.canInjectKeyboard = caps["canInjectKeyboard"].asBool(false);
            d.canInjectMouse = caps["canInjectMouse"].asBool(false);
            d.canLockScreen = caps["canLockScreen"].asBool(false);
        }
        list.push_back(d);
    }
    return core::Result<std::vector<DeviceModel>>::ok(list);
}

core::Result<std::vector<DeviceModel>> KmsApiClient::getAllDevices() {
    return fetchDevices();
}

core::Result<DeviceModel> KmsApiClient::getDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<DeviceModel>::err("No target device selected");
    auto r = request("GET", "/api/v1/devices/" + urlEncodePathSegment(deviceId));
    if (r.statusCode != 200) {
        return core::Result<DeviceModel>::err("Failed to fetch device: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        return core::Result<DeviceModel>::err("Malformed server response");
    }
    DeviceModel d;
    d.deviceId = json["deviceId"].asStringOr("");
    d.hostname = json["hostname"].asStringOr("");
    d.currentIp = json["currentIp"].asStringOr("");
    d.macAddress = json["macAddress"].asStringOr("");
    d.assignedSeat = json["assignedSeat"].asStringOr("");
    d.assignedUserId = json["assignedUserId"].asStringOr(json["currentUserId"].asStringOr(""));
    d.assignedUserRole = json["assignedUserRole"].asStringOr("");
    d.os = json["os"].asStringOr("");
    d.osVersion = json["osVersion"].asStringOr("");
    d.cpuArch = json["cpuArch"].asStringOr("");
    d.agentVersion = json["agentVersion"].asStringOr("");
    d.status = json["status"].asStringOr("PendingApproval");
    d.lastSeen = json["lastSeen"].asStringOr("");
    d.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
    d.isLocked = (d.status == "Disabled");

    if (json.hasKey("capabilities") && json["capabilities"].isObject()) {
        const auto& caps = json["capabilities"];
        d.canCaptureScreen = caps["canCaptureScreen"].asBool(false);
        d.canInjectKeyboard = caps["canInjectKeyboard"].asBool(false);
        d.canInjectMouse = caps["canInjectMouse"].asBool(false);
        d.canLockScreen = caps["canLockScreen"].asBool(false);
    }
    return core::Result<DeviceModel>::ok(d);
}

core::Result<void> KmsApiClient::lockDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/lock");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::unlockDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/unlock");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::deleteDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    auto r = request("DELETE", "/api/v1/devices/" + urlEncodePathSegment(deviceId));
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to delete device");
}

core::Result<void> KmsApiClient::registerOrUpdateDevice(const DeviceModel& device) {
    core::json::Value body(core::json::Object{});
    body["hostname"] = device.hostname;
    body["currentIp"] = device.currentIp;
    body["macAddress"] = device.macAddress;
    body["os"] = device.os;
    body["osVersion"] = device.osVersion;
    body["cpuArch"] = device.cpuArch;
    body["agentVersion"] = device.agentVersion;
    auto r = request("POST", "/api/v1/devices/register", body.serialize());
    return (r.statusCode == 200 || r.statusCode == 201) ? core::Result<void>::ok() : core::Result<void>::err("Failed to register device");
}

core::Result<void> KmsApiClient::updateDevice(const std::string& deviceId, const DeviceModel& device) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    core::json::Value body(core::json::Object{});
    body["hostname"] = device.hostname;
    body["assignedSeat"] = device.assignedSeat;
    body["currentIp"] = device.currentIp;
    body["macAddress"] = device.macAddress;
    body["os"] = device.os;
    body["osVersion"] = device.osVersion;
    body["cpuArch"] = device.cpuArch;
    auto r = request("PUT", "/api/v1/devices/" + urlEncodePathSegment(deviceId), body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::setDeviceStatus(const std::string& deviceId, core::DeviceStatus status) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    core::json::Value body(core::json::Object{});
    // Convert status enum to string representation
    std::string statusStr;
    switch (status) {
        case core::DeviceStatus::Online: statusStr = "Online"; break;
        case core::DeviceStatus::Offline: statusStr = "Offline"; break;
        case core::DeviceStatus::InSession: statusStr = "InSession"; break;
        case core::DeviceStatus::Approved: statusStr = "Approved"; break;
        case core::DeviceStatus::Disabled: statusStr = "Disabled"; break;
        case core::DeviceStatus::PendingApproval: statusStr = "PendingApproval"; break;
        default: statusStr = "Unknown"; break;
    }
    body["status"] = statusStr;
    auto r = request("PUT", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/status", body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to update device status");
}

core::Result<void> KmsApiClient::assignDevice(const std::string& deviceId, const std::string& userId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/assign", body.serialize());
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::unassignDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/unassign");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::unassignUser(const std::string& userId) {
    auto r = request("POST", "/api/v1/users/" + userId + "/device/unassign");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::transferDevice(const std::string& userId, const std::string& fromDeviceId, const std::string& toDeviceId) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    body["toDeviceId"] = toDeviceId;
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(fromDeviceId) + "/transfer", body.serialize());
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::approveDevice(const std::string& deviceId) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/approve");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::rejectDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/reject");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::disableDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/disable");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::enableDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/enable");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::revokeDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/revoke");
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

static std::vector<DeviceModel> parseDeviceListJson(const std::string& jsonStr) {
    auto json = core::json::Value::parse(jsonStr);
    core::json::Array items;
    if (json.isObject() && json.hasKey("devices") && json["devices"].isArray()) {
        items = json["devices"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    }
    std::vector<DeviceModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        DeviceModel d;
        d.deviceId = item["deviceId"].asStringOr("");
        d.hostname = item["hostname"].asStringOr("");
        d.currentIp = item["currentIp"].asStringOr("");
        d.macAddress = item["macAddress"].asStringOr("");
        d.assignedSeat = item["assignedSeat"].asStringOr("");
        d.assignedUserId = item["assignedUserId"].asStringOr(item["currentUserId"].asStringOr(""));
        d.assignedUserRole = item["assignedUserRole"].asStringOr("");
        d.os = item["os"].asStringOr("");
        d.osVersion = item["osVersion"].asStringOr("");
        d.cpuArch = item["cpuArch"].asStringOr("");
        d.agentVersion = item["agentVersion"].asStringOr("");
        d.status = item["status"].asStringOr("PendingApproval");
        d.lastSeen = item["lastSeen"].asStringOr("");
        d.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
        d.isLocked = (d.status == "Disabled");

        if (item.hasKey("capabilities") && item["capabilities"].isObject()) {
            const auto& caps = item["capabilities"];
            d.canCaptureScreen = caps["canCaptureScreen"].asBool(false);
            d.canInjectKeyboard = caps["canInjectKeyboard"].asBool(false);
            d.canInjectMouse = caps["canInjectMouse"].asBool(false);
            d.canLockScreen = caps["canLockScreen"].asBool(false);
        }
        list.push_back(d);
    }
    return list;
}

core::Result<std::vector<DeviceModel>> KmsApiClient::fetchAvailableDevices() {
    auto r = request("GET", "/api/v1/devices/available");
    if (r.statusCode != 200) {
        return core::Result<std::vector<DeviceModel>>::err("Failed to fetch available devices: HTTP " + std::to_string(r.statusCode));
    }
    return core::Result<std::vector<DeviceModel>>::ok(parseDeviceListJson(r.body));
}

core::Result<std::vector<DeviceModel>> KmsApiClient::fetchAssignedDevices() {
    auto r = request("GET", "/api/v1/devices/assigned");
    if (r.statusCode != 200) {
        return core::Result<std::vector<DeviceModel>>::err("Failed to fetch assigned devices: HTTP " + std::to_string(r.statusCode));
    }
    return core::Result<std::vector<DeviceModel>>::ok(parseDeviceListJson(r.body));
}

core::Result<DeviceModel> KmsApiClient::fetchUserDevice(const std::string& userId) {
    auto r = request("GET", "/api/v1/users/" + userId + "/device");
    if (r.statusCode != 200) {
        return core::Result<DeviceModel>::err("User has no assigned device or not found (HTTP " + std::to_string(r.statusCode) + ")");
    }
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        return core::Result<DeviceModel>::err("Malformed server response");
    }
    DeviceModel d;
    d.deviceId = json["deviceId"].asStringOr("");
    d.hostname = json["hostname"].asStringOr("");
    d.currentIp = json["currentIp"].asStringOr("");
    d.macAddress = json["macAddress"].asStringOr("");
    d.assignedUserId = json["assignedUserId"].asStringOr(json["currentUserId"].asStringOr(""));
    d.assignedUserRole = json["assignedUserRole"].asStringOr("");
    d.os = json["os"].asStringOr("");
    d.status = json["status"].asStringOr("Approved");
    d.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
    return core::Result<DeviceModel>::ok(d);
}

core::Result<std::vector<UserModel>> KmsApiClient::fetchUsers() {
    auto r = request("GET", "/api/v1/users");
    if (r.statusCode != 200) {
        return core::Result<std::vector<UserModel>>::err("Failed to fetch users: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("users") && json["users"].isArray()) {
        items = json["users"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<UserModel>>::err("Expected array of users");
    }

    std::vector<UserModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        UserModel u;
        u.userId = item["userId"].asStringOr("");
        u.username = item["username"].asStringOr("");
        u.email = item["email"].asStringOr("");
        u.fullName = item["fullName"].asStringOr("");
        u.role = core::stringToRole(item["role"].asStringOr("Student"));
        u.department = item["department"].asStringOr("");
        u.courseCoordinator = item["courseCoordinator"].asStringOr("");
        u.registrationNumber = item["registrationNumber"].asStringOr("");
        u.assignedClassName = item["assignedClassName"].asStringOr("");
        u.assignedClassId = item["assignedClassId"].asStringOr("");
        u.assignedDeviceId = item["assignedDeviceId"].asStringOr("");
        u.macAddress = item["macAddress"].asStringOr("");
        u.ipOrHostname = item["ipOrHostname"].asStringOr("");
        u.isActive = item["isActive"].asBool(true);
        list.push_back(u);
    }
    return core::Result<std::vector<UserModel>>::ok(list);
}

core::Result<std::vector<UserModel>> KmsApiClient::getUsersByRole(core::UserRole role) {
    std::string roleStr = std::string(core::roleToString(role));
    auto r = request("GET", "/api/v1/users?role=" + roleStr);
    if (r.statusCode != 200) {
        return core::Result<std::vector<UserModel>>::err("Failed to fetch users by role: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("users") && json["users"].isArray()) {
        items = json["users"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<UserModel>>::err("Expected array of users");
    }

    std::vector<UserModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        UserModel u;
        u.userId = item["userId"].asStringOr("");
        u.username = item["username"].asStringOr("");
        u.email = item["email"].asStringOr("");
        u.fullName = item["fullName"].asStringOr("");
        u.role = core::stringToRole(item["role"].asStringOr("Student"));
        u.department = item["department"].asStringOr("");
        u.courseCoordinator = item["courseCoordinator"].asStringOr("");
        u.registrationNumber = item["registrationNumber"].asStringOr("");
        u.assignedClassName = item["assignedClassName"].asStringOr("");
        u.assignedClassId = item["assignedClassId"].asStringOr("");
        u.assignedDeviceId = item["assignedDeviceId"].asStringOr("");
        u.macAddress = item["macAddress"].asStringOr("");
        u.ipOrHostname = item["ipOrHostname"].asStringOr("");
        u.isActive = item["isActive"].asBool(true);
        if (role == core::UserRole::Unknown || u.role == role) {
            list.push_back(u);
        }
    }
    return core::Result<std::vector<UserModel>>::ok(list);
}

core::Result<UserModel> KmsApiClient::getUserById(const std::string& userId) {
    auto r = request("GET", "/api/v1/users/" + userId);
    if (r.statusCode != 200) {
        return core::Result<UserModel>::err("Failed to fetch user: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    UserModel u;
    u.userId = json["userId"].asStringOr("");
    u.username = json["username"].asStringOr("");
    u.email = json["email"].asStringOr("");
    u.fullName = json["fullName"].asStringOr("");
    u.role = core::stringToRole(json["role"].asStringOr("Student"));
    u.department = json["department"].asStringOr("");
    u.registrationNumber = json["registrationNumber"].asStringOr("");
    u.assignedClassName = json["assignedClassName"].asStringOr("");
    u.assignedClassId = json["assignedClassId"].asStringOr("");
    u.assignedDeviceId = json["assignedDeviceId"].asStringOr("");
    // Phase 5: isActive was dropped here, so deactivation was invisible to
    // the console (and every status pill read active).
    u.isActive = json["isActive"].asBool(true);
    return core::Result<UserModel>::ok(u);
}

core::Result<UserModel> KmsApiClient::getUserByEmail(const std::string& email) {
    auto r = request("GET", "/api/v1/users/email/" + email);
    if (r.statusCode != 200) {
        return core::Result<UserModel>::err("Failed to fetch user by email: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    UserModel u;
    u.userId = json["userId"].asStringOr("");
    u.username = json["username"].asStringOr("");
    u.email = json["email"].asStringOr("");
    u.fullName = json["fullName"].asStringOr("");
    u.role = core::stringToRole(json["role"].asStringOr("Student"));
    u.department = json["department"].asStringOr("");
    u.registrationNumber = json["registrationNumber"].asStringOr("");
    u.assignedClassName = json["assignedClassName"].asStringOr("");
    u.assignedClassId = json["assignedClassId"].asStringOr("");
    u.assignedDeviceId = json["assignedDeviceId"].asStringOr("");
    // Phase 5: see getUserById — isActive must round-trip.
    u.isActive = json["isActive"].asBool(true);
    return core::Result<UserModel>::ok(u);
}

core::Result<UserModel> KmsApiClient::createUser(const UserModel& user, const std::string& password) {
    core::json::Value body(core::json::Object{});
    body["username"] = user.username.empty() ? user.email : user.username;
    body["email"] = user.email;
    body["fullName"] = user.fullName;
    body["password"] = password;
    body["role"] = std::string(core::roleToString(user.role));
    body["department"] = user.department;
    body["courseCoordinator"] = user.courseCoordinator;
    body["registrationNumber"] = user.registrationNumber;
    body["assignedClassName"] = user.assignedClassName;
    body["assignedClassId"] = user.assignedClassId;
    body["assignedDeviceId"] = user.assignedDeviceId;
    body["macAddress"] = user.macAddress;
    body["ipOrHostname"] = user.ipOrHostname;

    auto r = request("POST", "/api/v1/users", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<UserModel>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    UserModel res = user;
    if (json.isObject()) {
        if (json.hasKey("userId")) res.userId = json["userId"].asString();
        if (json.hasKey("assignedDeviceId")) res.assignedDeviceId = json["assignedDeviceId"].asString();
        if (json.hasKey("assignedClassId")) res.assignedClassId = json["assignedClassId"].asString();
        if (json.hasKey("assignedClassName")) res.assignedClassName = json["assignedClassName"].asString();
    }
    return core::Result<UserModel>::ok(res);
}

core::Result<void> KmsApiClient::updateUser(const std::string& userId, const UserModel& user) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    body["fullName"] = user.fullName;
    body["department"] = user.department;
    body["courseCoordinator"] = user.courseCoordinator;
    body["registrationNumber"] = user.registrationNumber;
    body["assignedClassName"] = user.assignedClassName;
    body["assignedClassId"] = user.assignedClassId;
    body["assignedDeviceId"] = user.assignedDeviceId;
    body["macAddress"] = user.macAddress;
    body["ipOrHostname"] = user.ipOrHostname;
    // Phase 2: the admin console's disable/enable flows depend on this. It
    // was silently dropped, so "disabled" students stayed active server-side.
    body["isActive"] = user.isActive;

    auto r = request("PUT", "/api/v1/users/" + userId, body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to update user");
}

core::Result<void> KmsApiClient::deleteUser(const std::string& userId) {
    auto r = request("DELETE", "/api/v1/users/" + userId);
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to delete user");
}

core::Result<void> KmsApiClient::changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword) {
    core::json::Value body(core::json::Object{});
    body["email"] = email;
    body["oldPassword"] = oldPassword;
    body["newPassword"] = newPassword;
    
    auto r = request("POST", "/api/v1/users/change-password-by-email", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<void>::err("Failed to change password: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::importUsersCsv(const std::string& csvContent) {
    auto r = importUsersCsvSummary(csvContent);
    return r.isOk() ? core::Result<void>::ok() : core::Result<void>::err(r.error());
}

core::Result<CsvImportSummaryModel> KmsApiClient::importUsersCsvSummary(const std::string& csvContent) {
    core::json::Value body(core::json::Object{});
    body["csv"] = csvContent;
    auto r = request("POST", "/api/v1/users/import", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<CsvImportSummaryModel>::err(extractErrorMessage(r));
    }
    CsvImportSummaryModel summary;
    auto json = core::json::Value::parse(r.body);
    if (json.isObject()) {
        // Phase 5: accept both the GUI schema (imported/failed) and the
        // legacy bulk keys (importedCount/failedCount).
        summary.imported = json["imported"].asInt(json["importedCount"].asInt(0));
        summary.failed = json["failed"].asInt(json["failedCount"].asInt(0));
    }
    return core::Result<CsvImportSummaryModel>::ok(summary);
}

core::Result<void> KmsApiClient::importFacultyCsv(const std::string& filePath) {
    auto r = importFacultyCsvSummary(filePath);
    return r.isOk() ? core::Result<void>::ok() : core::Result<void>::err(r.error());
}

core::Result<CsvImportSummaryModel> KmsApiClient::importFacultyCsvSummary(const std::string& filePath) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<CsvImportSummaryModel>::err("Cannot open faculty CSV file");
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    return importUsersCsvSummary(content);
}

core::Result<void> KmsApiClient::importStudentsCsv(const std::string& filePath) {
    auto r = importStudentsCsvSummary(filePath);
    return r.isOk() ? core::Result<void>::ok() : core::Result<void>::err(r.error());
}

core::Result<CsvImportSummaryModel> KmsApiClient::importStudentsCsvSummary(const std::string& filePath) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<CsvImportSummaryModel>::err("Cannot open student CSV file");
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    return importUsersCsvSummary(content);
}

core::Result<std::vector<ClassModel>> KmsApiClient::fetchClasses() {
    auto r = request("GET", "/api/v1/classes");
    if (r.statusCode != 200) {
        return core::Result<std::vector<ClassModel>>::err("Failed to fetch classes: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("classes") && json["classes"].isArray()) {
        items = json["classes"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<ClassModel>>::err("Expected array of classes");
    }

    std::vector<ClassModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        ClassModel c;
        c.classId = item["classId"].asStringOr("");
        c.courseCode = item["courseCode"].asStringOr("");
        c.courseName = item["courseName"].asStringOr("");
        c.section = item["section"].asStringOr("");
        c.academicYear = item["academicYear"].asStringOr("");
        c.semester = item["semester"].asStringOr("");
        c.assignedFacultyId = item["assignedFacultyId"].asStringOr("");
        c.assignedFacultyEmail = item["assignedFacultyEmail"].asStringOr("");
        c.assignedFacultyName = item["assignedFacultyName"].asStringOr("");
        c.labRoom = item["labRoom"].asStringOr("");
        c.scheduleTiming = item["scheduleTiming"].asStringOr("");
        if (item.hasKey("enrolledStudentIds") && item["enrolledStudentIds"].isArray()) {
            for (const auto& s : item["enrolledStudentIds"].asArray()) {
                if (s.isString()) c.enrolledStudentIds.push_back(s.asString());
            }
        }
        list.push_back(c);
    }
    return core::Result<std::vector<ClassModel>>::ok(list);
}

core::Result<std::vector<ClassModel>> KmsApiClient::getAllClasses() {
    return fetchClasses();
}

core::Result<ClassModel> KmsApiClient::getClassById(const std::string& classId) {
    auto r = request("GET", "/api/v1/classes/" + classId);
    if (r.statusCode == 200) {
        auto json = core::json::Value::parse(r.body);
        if (json.isObject() && json.hasKey("class") && json["class"].isObject()) {
            const auto& item = json["class"];
            ClassModel c;
            c.classId = item["classId"].asStringOr("");
            c.courseCode = item["courseCode"].asStringOr("");
            c.courseName = item["courseName"].asStringOr("");
            c.section = item["section"].asStringOr("");
            c.academicYear = item["academicYear"].asStringOr("");
            c.semester = item["semester"].asStringOr("");
            c.assignedFacultyId = item["assignedFacultyId"].asStringOr("");
            c.assignedFacultyEmail = item["assignedFacultyEmail"].asStringOr("");
            c.assignedFacultyName = item["assignedFacultyName"].asStringOr("");
            c.labRoom = item["labRoom"].asStringOr("");
            c.scheduleTiming = item["scheduleTiming"].asStringOr("");
            if (item.hasKey("enrolledStudentIds") && item["enrolledStudentIds"].isArray()) {
                for (const auto& s : item["enrolledStudentIds"].asArray()) {
                    if (s.isString()) c.enrolledStudentIds.push_back(s.asString());
                }
            }
            return core::Result<ClassModel>::ok(c);
        }
    }

    auto allClasses = getAllClasses();
    if (!allClasses.isOk()) {
        return core::Result<ClassModel>::err(allClasses.error());
    }
    for (const auto& cl : allClasses.value()) {
        if (cl.classId == classId) {
            return core::Result<ClassModel>::ok(cl);
        }
    }
    return core::Result<ClassModel>::err("Class not found: " + classId);
}

core::Result<ClassModel> KmsApiClient::createClass(const ClassModel& cl) {
    core::json::Value body(core::json::Object{});
    body["courseCode"] = cl.courseCode;
    body["courseName"] = cl.courseName;
    body["section"] = cl.section;
    body["academicYear"] = cl.academicYear;
    body["semester"] = cl.semester;
    body["assignedFacultyId"] = cl.assignedFacultyId;
    body["assignedFacultyEmail"] = cl.assignedFacultyEmail;
    body["assignedFacultyName"] = cl.assignedFacultyName;
    body["labRoom"] = cl.labRoom;
    body["scheduleTiming"] = cl.scheduleTiming;

    auto r = request("POST", "/api/v1/classes", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<ClassModel>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    ClassModel res = cl;
    if (json.isObject() && json.hasKey("classId")) res.classId = json["classId"].asString();
    return core::Result<ClassModel>::ok(res);
}

core::Result<void> KmsApiClient::updateClass(const std::string& classId, const ClassModel& cl) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["courseCode"] = cl.courseCode;
    body["courseName"] = cl.courseName;
    body["section"] = cl.section;
    body["academicYear"] = cl.academicYear;
    body["semester"] = cl.semester;
    body["assignedFacultyId"] = cl.assignedFacultyId;
    body["assignedFacultyEmail"] = cl.assignedFacultyEmail;
    body["assignedFacultyName"] = cl.assignedFacultyName;
    body["labRoom"] = cl.labRoom;
    body["scheduleTiming"] = cl.scheduleTiming;

    auto r = request("PUT", "/api/v1/classes/" + classId, body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::deleteClass(const std::string& classId) {
    auto r = request("DELETE", "/api/v1/classes/" + classId);
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::assignFacultyToClass(const std::string& classId, const std::string& facultyId, const std::string& facultyEmail, const std::string& facultyName) {
    core::json::Value body(core::json::Object{});
    body["facultyId"] = facultyId;
    if (!facultyEmail.empty()) body["facultyEmail"] = facultyEmail;
    if (!facultyName.empty()) body["facultyName"] = facultyName;

    auto r = request("POST", "/api/v1/classes/" + classId + "/faculty", body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::removeFacultyFromClass(const std::string& classId) {
    auto r = request("DELETE", "/api/v1/classes/" + classId + "/faculty");
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<std::vector<UserModel>> KmsApiClient::getClassStudents(const std::string& classId) {
    auto r = request("GET", "/api/v1/classes/" + classId + "/students");
    if (r.statusCode != 200) {
        return core::Result<std::vector<UserModel>>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("students") && json["students"].isArray()) {
        items = json["students"].asArray();
    }
    std::vector<UserModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        UserModel u;
        u.userId = item["userId"].asStringOr("");
        u.registrationNumber = item["registrationNumber"].asStringOr("");
        u.fullName = item["fullName"].asStringOr("");
        u.email = item["email"].asStringOr("");
        u.department = item["department"].asStringOr("");
        u.macAddress = item["macAddress"].asStringOr("");
        u.ipOrHostname = item["ipOrHostname"].asStringOr("");
        u.isActive = item["isActive"].asBool(true);
        u.role = core::UserRole::Student;
        list.push_back(u);
    }
    return core::Result<std::vector<UserModel>>::ok(list);
}

core::Result<std::vector<EligibleStudentModel>> KmsApiClient::getEligibleStudents(const std::string& classId) {
    auto r = request("GET", "/api/v1/classes/" + classId + "/eligible-students");
    if (r.statusCode != 200) {
        return core::Result<std::vector<EligibleStudentModel>>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("eligibleStudents") && json["eligibleStudents"].isArray()) {
        items = json["eligibleStudents"].asArray();
    }
    std::vector<EligibleStudentModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        EligibleStudentModel s;
        s.userId = item["userId"].asStringOr("");
        s.registrationNumber = item["registrationNumber"].asStringOr("");
        s.fullName = item["fullName"].asStringOr("");
        s.email = item["email"].asStringOr("");
        s.isAssignedToThisClass = item["isAssignedToThisClass"].asBool(false);
        s.isAssignedElsewhere = item["isAssignedElsewhere"].asBool(false);
        s.currentClassId = item["currentClassId"].asStringOr("");
        s.currentClassName = item["currentClassName"].asStringOr("");
        list.push_back(s);
    }
    return core::Result<std::vector<EligibleStudentModel>>::ok(list);
}

core::Result<void> KmsApiClient::assignStudentToClass(const std::string& classId, const std::string& studentId) {
    core::json::Value body(core::json::Object{});
    body["studentId"] = studentId;
    auto r = request("POST", "/api/v1/classes/" + classId + "/students", body.serialize());
    if (r.statusCode == 200 || r.statusCode == 201 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::removeStudentFromClass(const std::string& classId, const std::string& studentId) {
    auto r = request("DELETE", "/api/v1/classes/" + classId + "/students/" + studentId);
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<RosterPreviewSummaryModel> KmsApiClient::previewRosterCsv(const std::string& classId, const std::string& csvContent) {
    core::json::Value body(core::json::Object{});
    body["csv"] = csvContent;
    auto r = request("POST", "/api/v1/classes/" + classId + "/roster/preview", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<RosterPreviewSummaryModel>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    RosterPreviewSummaryModel summary;
    summary.total = static_cast<size_t>(json["total"].asInt(0));
    summary.valid = static_cast<size_t>(json["valid"].asInt(0));
    summary.alreadyAssignedElsewhere = static_cast<size_t>(json["alreadyAssignedElsewhere"].asInt(0));
    summary.notFound = static_cast<size_t>(json["notFound"].asInt(0));
    summary.invalidRole = static_cast<size_t>(json["invalidRole"].asInt(0));
    summary.duplicate = static_cast<size_t>(json["duplicate"].asInt(0));
    summary.inactive = static_cast<size_t>(json["inactive"].asInt(0));

    if (json.hasKey("items") && json["items"].isArray()) {
        for (const auto& item : json["items"].asArray()) {
            if (!item.isObject()) continue;
            RosterPreviewItemModel itm;
            itm.identifier = item["identifier"].asStringOr("");
            itm.status = item["status"].asStringOr("");
            itm.studentId = item["studentId"].asStringOr("");
            itm.registrationNumber = item["registrationNumber"].asStringOr("");
            itm.fullName = item["fullName"].asStringOr("");
            itm.email = item["email"].asStringOr("");
            itm.currentClassId = item["currentClassId"].asStringOr("");
            itm.currentClassName = item["currentClassName"].asStringOr("");
            itm.message = item["message"].asStringOr("");
            summary.items.push_back(itm);
        }
    }
    return core::Result<RosterPreviewSummaryModel>::ok(summary);
}

core::Result<RosterImportResultModel> KmsApiClient::commitRosterCsv(const std::string& classId, const std::string& csvContent) {
    core::json::Value body(core::json::Object{});
    body["csv"] = csvContent;
    auto r = request("POST", "/api/v1/classes/" + classId + "/roster/import", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<RosterImportResultModel>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    RosterImportResultModel result;
    result.assigned = static_cast<size_t>(json["assigned"].asInt(0));
    result.skippedAlreadyAssigned = static_cast<size_t>(json["skippedAlreadyAssigned"].asInt(0));
    result.notFound = static_cast<size_t>(json["notFound"].asInt(0));
    result.invalidRole = static_cast<size_t>(json["invalidRole"].asInt(0));
    result.duplicates = static_cast<size_t>(json["duplicates"].asInt(0));
    result.inactive = static_cast<size_t>(json["inactive"].asInt(0));

    if (json.hasKey("assignedStudentIds") && json["assignedStudentIds"].isArray()) {
        for (const auto& idVal : json["assignedStudentIds"].asArray()) {
            if (idVal.isString()) result.assignedStudentIds.push_back(idVal.asString());
        }
    }
    return core::Result<RosterImportResultModel>::ok(result);
}

core::Result<void> KmsApiClient::bulkAssignStudents(const std::string& classId, const std::vector<std::string>& studentIds) {
    core::json::Value body(core::json::Object{});
    core::json::Value arr(core::json::Array{});
    for (const auto& id : studentIds) {
        arr.push_back(core::json::Value(id));
    }
    body["studentIds"] = arr;
    auto r = request("POST", "/api/v1/classes/" + classId + "/students/bulk", body.serialize());
    if (r.statusCode == 200 || r.statusCode == 201 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::transferStudent(const std::string& studentId, const std::string& targetClassId) {
    core::json::Value body(core::json::Object{});
    body["targetClassId"] = targetClassId;
    auto r = request("POST", "/api/v1/students/" + studentId + "/transfer", body.serialize());
    if (r.statusCode == 200 || r.statusCode == 204) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<std::vector<SessionModel>> KmsApiClient::fetchSessions() {
    auto r = request("GET", "/api/v1/sessions");
    if (r.statusCode != 200) {
        return core::Result<std::vector<SessionModel>>::err("Failed to fetch sessions");
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("sessions") && json["sessions"].isArray()) {
        items = json["sessions"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    }
    std::vector<SessionModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        SessionModel s;
        s.sessionId = item["sessionId"].asStringOr("");
        s.classId = item["classId"].asStringOr("");
        s.courseCode = item["courseCode"].asStringOr("");
        s.courseName = item["courseName"].asStringOr("");
        s.section = item["section"].asStringOr("");
        s.facultyEmail = item["facultyEmail"].asStringOr("");
        s.status = item["status"].asStringOr("");
        s.startTime = item["startTime"].asStringOr("");
        list.push_back(s);
    }
    return core::Result<std::vector<SessionModel>>::ok(list);
}

core::Result<SessionModel> KmsApiClient::startSession(const std::string& classId, const std::string& title) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["title"] = title;
    auto r = request("POST", "/api/v1/sessions/start", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<SessionModel>::err("Failed to start session");
    }
    auto json = core::json::Value::parse(r.body);
    SessionModel s;
    s.sessionId = json["sessionId"].asStringOr("");
    s.classId = classId;
    return core::Result<SessionModel>::ok(s);
}

core::Result<void> KmsApiClient::endSession(const std::string& sessionId) {
    auto r = request("POST", "/api/v1/sessions/" + sessionId + "/end");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to end session");
}

core::Result<void> KmsApiClient::configureActiveTiming(const std::string& courseCode, const std::string& courseName, const std::string& section, const std::string& timing, const std::string& room, const std::string& facultyEmail, const std::string& facultyName) {
    core::json::Value body(core::json::Object{});
    body["courseCode"] = courseCode;
    body["courseName"] = courseName;
    body["section"] = section;
    body["timing"] = timing;
    body["room"] = room;
    body["facultyEmail"] = facultyEmail;
    body["facultyName"] = facultyName;
    auto r = request("POST", "/api/v1/sessions/configure-timing", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to configure timing");
}

core::Result<std::vector<AuditModel>> KmsApiClient::fetchAuditLogs(size_t limit) {
    return fetchAuditLogsFiltered(limit, "");
}

core::Result<std::vector<AuditModel>> KmsApiClient::fetchAuditLogsFiltered(size_t limit, const std::string& search) {
    std::string path = "/api/v1/audit?limit=" + std::to_string(limit);
    if (!search.empty()) {
        std::string encoded;
        for (unsigned char c : search) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~') {
                encoded.push_back(static_cast<char>(c));
            } else if (c == ' ') {
                encoded += "%20";
            } else {
                char buf[4];
                std::snprintf(buf, sizeof(buf), "%%%02X", c);
                encoded += buf;
            }
        }
        path += "&search=" + encoded;
    }
    auto r = request("GET", path);
    if (r.statusCode != 200) {
        return core::Result<std::vector<AuditModel>>::err("Failed to fetch audit logs");
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    // Phase 5: server sends "auditLogs" (legacy "logs" accepted too).
    if (json.isObject() && json.hasKey("auditLogs") && json["auditLogs"].isArray()) {
        items = json["auditLogs"].asArray();
    } else if (json.isObject() && json.hasKey("logs") && json["logs"].isArray()) {
        items = json["logs"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    }
    std::vector<AuditModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        AuditModel a;
        a.eventId = item["eventId"].asStringOr("");
        a.timestamp = item["timestamp"].asStringOr("");
        // Phase 5: server stamps actorId/actorRole/outcome (legacy
        // userId/role/status accepted too).
        a.userId = item["actorId"].asStringOr(item["userId"].asStringOr(""));
        a.role = item["actorRole"].asStringOr(item["role"].asStringOr(""));
        a.action = item["action"].asStringOr("");
        a.status = item["outcome"].asStringOr(item["status"].asStringOr(""));
        a.details = item["details"].asStringOr(item["targetDeviceId"].asStringOr(""));
        a.clientIp = item["ipAddress"].asStringOr(item["clientIp"].asStringOr(""));
        list.push_back(a);
    }
    return core::Result<std::vector<AuditModel>>::ok(list);
}

core::Result<std::vector<AuditModel>> KmsApiClient::getRecentEvents(size_t count) {
    return fetchAuditLogs(count);
}

core::Result<void> KmsApiClient::recordEvent(const std::string& userId, core::UserRole role, const std::string& action, const std::string& status, const std::string& details, const std::string& resourceId, const std::string& clientIp) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    body["role"] = std::string(core::roleToString(role));
    body["action"] = action;
    body["outcome"] = status;
    body["details"] = details;
    body["resourceId"] = resourceId;
    body["clientIp"] = clientIp;
    auto r = request("POST", "/api/v1/audit/events", body.serialize());
    return (r.statusCode == 200 || r.statusCode == 201) ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteLockAll() {
    auto r = request("POST", "/api/v1/remote/lock-all");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteUnlockAll() {
    auto r = request("POST", "/api/v1/remote/unlock-all");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteSendMessage(const std::string& message, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["message"] = message;
    if (!target.empty()) body["target"] = target;
    auto r = request("POST", "/api/v1/remote/message", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteOpenUrl(const std::string& url, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["url"] = url;
    if (!target.empty()) body["target"] = target;
    auto r = request("POST", "/api/v1/remote/open-url", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remotePowerAction(const std::string& action, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["action"] = action;
    if (!target.empty()) body["target"] = target;
    // Phase 9: the server rejects high-impact power commands without explicit
    // confirmation. The console only calls this after its modal YES dialog.
    body["confirm"] = true;
    auto r = request("POST", "/api/v1/remote/power", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteEnforceRules(const PolicyModel& rules) {
    core::json::Value body(core::json::Object{});
    body["lockScreens"] = rules.lockScreens;
    body["blockUsb"] = rules.blockUsb;
    body["restrictInternet"] = rules.restrictInternet;
    // Phase 2 (KMS-D-016): fields the server actually applies to session policy.
    body["blockClipboard"] = rules.blockClipboard;
    body["blockAppSwitching"] = rules.blockAppSwitching;
    body["screenMonitoring"] = rules.screenMonitoring;
    if (!rules.classId.empty()) body["classId"] = rules.classId;
    core::json::Value allowArr(core::json::Array{});
    for (const auto& d : rules.allowedDomains) allowArr.push_back(core::json::Value(d));
    core::json::Value blockArr(core::json::Array{});
    for (const auto& a : rules.blockedApps) blockArr.push_back(core::json::Value(a));
    body["allowedDomains"] = allowArr;
    body["blockedApps"] = blockArr;
    auto r = request("POST", "/api/v1/remote/enforce-rules", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteBroadcast(const std::string& title, const std::string& content) {
    core::json::Value body(core::json::Object{});
    body["title"] = title;
    body["content"] = content;
    auto r = request("POST", "/api/v1/remote/broadcast", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<StudentActiveSessionModel> KmsApiClient::fetchStudentActiveSession() {
    auto r = request("GET", "/api/v1/student/active-session");
    if (r.statusCode != 200) {
        return core::Result<StudentActiveSessionModel>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    StudentActiveSessionModel info;
    info.active = json["active"].asBool(false);
    if (!info.active) return core::Result<StudentActiveSessionModel>::ok(info);
    info.sessionId = json["sessionId"].asStringOr("");
    info.title = json["title"].asStringOr("");
    info.classId = json["classId"].asStringOr("");
    info.facultyName = json["facultyName"].asStringOr("");
    info.startTime = json["startTime"].asStringOr("");
    if (json.hasKey("policy") && json["policy"].isObject()) {
        const auto& p = json["policy"];
        info.screenMonitoring = p["screenMonitoring"].asBool(true);
        info.remoteControl = p["remoteControl"].asBool(false);
        info.blockClipboard = p["blockClipboard"].asBool(false);
        info.blockAppSwitching = p["blockAppSwitching"].asBool(false);
    }
    return core::Result<StudentActiveSessionModel>::ok(info);
}

static int clampNorm(int v) {
    if (v < 0) return 0;
    if (v > 10000) return 10000;
    return v;
}

core::Result<void> KmsApiClient::sendRemoteMouseMove(const std::string& deviceId, int x, int y) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    core::json::Value body(core::json::Object{});
    body["kind"] = "mouse_move";
    body["x"] = clampNorm(x);
    body["y"] = clampNorm(y);
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/input", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::sendRemoteMouseButton(const std::string& deviceId, const std::string& button, const std::string& state, int x, int y) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    if (button != "left" && button != "right" && button != "middle") {
        return core::Result<void>::err("button must be left, right or middle");
    }
    if (state != "down" && state != "up") {
        return core::Result<void>::err("state must be down or up");
    }
    core::json::Value body(core::json::Object{});
    body["kind"] = "mouse_button";
    body["button"] = button;
    body["state"] = state;
    body["x"] = clampNorm(x);
    body["y"] = clampNorm(y);
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/input", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::sendRemoteKey(const std::string& deviceId, int vk, const std::string& state) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    if (vk < 1 || vk > 255 || (state != "down" && state != "up")) {
        return core::Result<void>::err("vk must be 1..255 and state down or up");
    }
    core::json::Value body(core::json::Object{});
    body["kind"] = "key";
    body["vk"] = vk;
    body["state"] = state;
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/input", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::sendRemoteScroll(const std::string& deviceId, int dx, int dy, int x, int y) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    if ((dx == 0 && dy == 0) || dx < -1200 || dx > 1200 || dy < -1200 || dy > 1200) {
        return core::Result<void>::err("scroll delta must be non-zero WHEEL_DELTA units");
    }
    core::json::Value body(core::json::Object{});
    body["kind"] = "scroll";
    body["dx"] = dx;
    body["dy"] = dy;
    body["x"] = clampNorm(x);
    body["y"] = clampNorm(y);
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/input", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::sendRemoteText(const std::string& deviceId, const std::string& text) {
    if (deviceId.empty()) return core::Result<void>::err("No target device selected");
    if (text.empty() || text.size() > 256) {
        return core::Result<void>::err("text must be 1..256 chars");
    }
    core::json::Value body(core::json::Object{});
    body["kind"] = "text";
    body["text"] = text;
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/input", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

core::Result<void> KmsApiClient::setStudentHandRaised(bool raised) {
    core::json::Value body(core::json::Object{});
    body["raised"] = raised;
    auto r = request("POST", "/api/v1/student/hand-raise", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to set hand raise");
}

core::Result<std::vector<RaisedHandModel>> KmsApiClient::fetchRaisedHands() {
    auto r = request("GET", "/api/v1/hand-raises");
    if (r.statusCode != 200) {
        return core::Result<std::vector<RaisedHandModel>>::err(extractErrorMessage(r));
    }
    auto json = core::json::Value::parse(r.body);
    std::vector<RaisedHandModel> list;
    if (json.isObject() && json.hasKey("raisedHands") && json["raisedHands"].isArray()) {
        for (const auto& item : json["raisedHands"].asArray()) {
            if (!item.isObject()) continue;
            RaisedHandModel h;
            h.userId = item["userId"].asStringOr("");
            h.email = item["email"].asStringOr("");
            h.fullName = item["fullName"].asStringOr("");
            h.registrationNumber = item["registrationNumber"].asStringOr("");
            h.classId = item["classId"].asStringOr("");
            h.className = item["className"].asStringOr("");
            h.raisedAtMs = item["raisedAtMs"].asInt64(0);
            list.push_back(h);
        }
    }
    return core::Result<std::vector<RaisedHandModel>>::ok(list);
}

core::Result<void> KmsApiClient::lowerHandRaise(const std::string& userId) {
    auto r = request("POST", "/api/v1/hand-raises/" + userId + "/lower");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err(extractErrorMessage(r));
}

KmsApiClient::ScreenFrameResult KmsApiClient::fetchScreenFrame(const std::string& macOrId, bool thumb,
                                                                 int64_t sinceMs, bool wantQoi) {
    ScreenFrameResult result;
    const auto hexDigits = std::count_if(macOrId.begin(), macOrId.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
    const bool isMac = hexDigits == 12 &&
                       (macOrId.find(':') != std::string::npos ||
                        macOrId.find('-') != std::string::npos ||
                        macOrId.size() == 12);
    std::string path = isMac
        ? "/api/v1/devices/by-mac/" + macOrId + "/screen"
        : "/api/v1/devices/" + macOrId + "/screen";
    if (thumb) path += "?thumb=true";
    if (sinceMs > 0) path += (thumb ? "&" : "?") + std::string("sinceMs=") + std::to_string(sinceMs);

    std::vector<std::pair<std::string, std::string>> extraHeaders;
    if (wantQoi) {
        extraHeaders.emplace_back("Accept", "image/qoi");
    }
    auto r = request("GET", path, "", extraHeaders);
    result.statusCode = r.statusCode;
    
    if (r.statusCode == 200 || r.statusCode == 304) {
        try {
            if (r.headers.count("x-frame-width")) {
                result.width = std::stoi(r.headers["x-frame-width"]);
            }
            if (r.headers.count("x-frame-height")) {
                result.height = std::stoi(r.headers["x-frame-height"]);
            }
            if (r.headers.count("x-frame-timestamp")) {
                result.timestampMs = std::stoll(r.headers["x-frame-timestamp"]);
            } else if (r.headers.count("x-timestamp-ms")) {
                result.timestampMs = std::stoll(r.headers["x-timestamp-ms"]);
            }
        } catch (const std::exception&) {
            result.statusCode = 502;
            return result;
        }

        if (r.statusCode == 200) {
            result.data.assign(r.body.begin(), r.body.end());
            // BMP header dimension extraction fallback if headers missing/zero
            if ((result.width <= 0 || result.height <= 0) && result.data.size() >= 26 && result.data[0] == 'B' && result.data[1] == 'M') {
                int32_t w = 0, h = 0;
                std::memcpy(&w, &result.data[18], 4);
                std::memcpy(&h, &result.data[22], 4);
                if (w > 0) result.width = w;
                if (h > 0) result.height = std::abs(h);
            }
            // QOI header dimension extraction fallback if headers missing/zero
            else if ((result.width <= 0 || result.height <= 0) && result.data.size() >= 14 &&
                     result.data[0] == 'q' && result.data[1] == 'o' && result.data[2] == 'i' && result.data[3] == 'f') {
                int32_t w = (static_cast<int32_t>(result.data[4]) << 24) |
                            (static_cast<int32_t>(result.data[5]) << 16) |
                            (static_cast<int32_t>(result.data[6]) << 8)  |
                             static_cast<int32_t>(result.data[7]);
                int32_t h = (static_cast<int32_t>(result.data[8]) << 24) |
                            (static_cast<int32_t>(result.data[9]) << 16) |
                            (static_cast<int32_t>(result.data[10]) << 8) |
                             static_cast<int32_t>(result.data[11]);
                if (w > 0 && h > 0) {
                    result.width = w;
                    result.height = h;
                }
            }
        }
    }

    
    return result;
}

core::Result<void> KmsApiClient::postWebRtcOffer(const std::string& deviceId, const std::string& sdp, const std::string& type) {
    core::json::Value body(core::json::Object{});
    body["type"] = type;
    body["sdp"] = sdp;
    auto r = request("POST", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/offer", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to post WebRTC offer: " + r.body);
}

core::Result<core::media::SdpSessionDescription> KmsApiClient::getWebRtcOffer(const std::string& deviceId) {
    auto r = request("GET", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/offer");
    if (r.statusCode != 200) return core::Result<core::media::SdpSessionDescription>::err("Failed to get WebRTC offer: " + r.body);
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) return core::Result<core::media::SdpSessionDescription>::err("Invalid offer JSON");
    core::media::SdpSessionDescription desc;
    desc.type = json["type"].asStringOr("offer");
    desc.sdp = json["sdp"].asString();
    desc.targetDeviceId = deviceId;
    desc.timestampMs = json["timestampMs"].asInt64(0);
    return desc;
}

core::Result<void> KmsApiClient::postWebRtcAnswer(const std::string& deviceId, const std::string& sdp, const std::string& type) {
    core::json::Value body(core::json::Object{});
    body["type"] = type;
    body["sdp"] = sdp;
    auto r = request("POST", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/answer", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to post WebRTC answer: " + r.body);
}

core::Result<core::media::SdpSessionDescription> KmsApiClient::getWebRtcAnswer(const std::string& deviceId) {
    auto r = request("GET", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/answer");
    if (r.statusCode != 200) return core::Result<core::media::SdpSessionDescription>::err("Failed to get WebRTC answer: " + r.body);
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) return core::Result<core::media::SdpSessionDescription>::err("Invalid answer JSON");
    core::media::SdpSessionDescription desc;
    desc.type = json["type"].asStringOr("answer");
    desc.sdp = json["sdp"].asString();
    desc.targetDeviceId = deviceId;
    desc.timestampMs = json["timestampMs"].asInt64(0);
    return desc;
}

core::Result<void> KmsApiClient::sendIceCandidate(const std::string& deviceId, const std::string& candidate, const std::string& sdpMid, int sdpMLineIndex) {
    core::json::Value body(core::json::Object{});
    body["candidate"] = candidate;
    body["sdpMid"] = sdpMid;
    body["sdpMLineIndex"] = sdpMLineIndex;
    auto r = request("POST", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/ice-candidate", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to send ICE candidate: " + r.body);
}

core::Result<std::vector<core::media::IceCandidate>> KmsApiClient::fetchIceCandidates(const std::string& deviceId) {
    auto r = request("GET", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/ice-candidates");
    if (r.statusCode != 200) return core::Result<std::vector<core::media::IceCandidate>>::err("Failed to fetch ICE candidates: " + r.body);
    auto json = core::json::Value::parse(r.body);
    std::vector<core::media::IceCandidate> list;
    if (json.isObject() && json.hasKey("candidates") && json["candidates"].isArray()) {
        for (const auto& cVal : json["candidates"].asArray()) {
            if (!cVal.isObject()) continue;
            core::media::IceCandidate c;
            c.candidate = cVal["candidate"].asString();
            c.sdpMid = cVal["sdpMid"].asString();
            c.sdpMLineIndex = cVal["sdpMLineIndex"].asInt(0);
            c.usernameFragment = cVal["usernameFragment"].asString();
            c.targetDeviceId = deviceId;
            list.push_back(c);
        }
    }
    return list;
}

core::Result<void> KmsApiClient::startRealtimeStream(const std::string& deviceId, const std::string& transport) {
    core::json::Value body(core::json::Object{});
    body["transport"] = transport;
    auto r = request("POST", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/start", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to start stream: " + r.body);
}

core::Result<void> KmsApiClient::stopRealtimeStream(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/stop");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to stop stream: " + r.body);
}

core::Result<core::media::StreamSessionMetrics> KmsApiClient::fetchStreamStatus(const std::string& deviceId) {
    auto r = request("GET", "/api/v1/streams/" + urlEncodePathSegment(deviceId) + "/status");
    if (r.statusCode != 200) return core::Result<core::media::StreamSessionMetrics>::err("Failed to fetch stream status: " + r.body);
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) return core::Result<core::media::StreamSessionMetrics>::err("Invalid stream status JSON");
    core::media::StreamSessionMetrics m;
    m.deviceId = deviceId;
    std::string stateStr = json["status"].asStringOr("INACTIVE");
    if (stateStr == "LIVE") m.state = core::media::StreamState::Live;
    else if (stateStr == "PAUSED") m.state = core::media::StreamState::Paused;
    else if (stateStr == "OFFERING") m.state = core::media::StreamState::Offering;
    else if (stateStr == "ANSWERED") m.state = core::media::StreamState::Answered;
    else if (stateStr == "CONNECTING") m.state = core::media::StreamState::Connecting;
    else m.state = core::media::StreamState::Inactive;

    std::string transStr = json["transport"].asStringOr("WEBRTC_H264");
    if (transStr == "WEBRTC_VP8") m.transportType = core::media::StreamTransportType::WebRtc_VP8;
    else if (transStr == "QOI_FALLBACK") m.transportType = core::media::StreamTransportType::Qoi_Fallback;
    else m.transportType = core::media::StreamTransportType::WebRtc_H264;

    m.currentFps = json["fps"].asInt(15);
    m.resolutionWidth = json["width"].asInt(1280);
    m.resolutionHeight = json["height"].asInt(720);
    m.bitrateKbps = json["bitrateKbps"].asInt(1500);
    m.latencyMs = json["latencyMs"].asInt(45);
    m.lastFrameTimestampMs = json["lastFrameTimestampMs"].asInt64(0);
    return m;
}

core::Result<KmsApiClient::FocusState> KmsApiClient::startFocus(
    const std::string& deviceId, int width, int height, int fps) {
    core::json::Value body(core::json::Object{});
    body["width"] = width;
    body["height"] = height;
    body["fps"] = fps;
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/focus/start", body.serialize());
    if (r.statusCode != 200) return core::Result<FocusState>::err("Failed to start focus: " + r.body);
    auto json = core::json::Value::parse(r.body);
    FocusState fs;
    fs.active = true;
    fs.focusSessionId = json["focusSessionId"].asStringOr("");
    fs.width = json["width"].asInt(width);
    fs.height = json["height"].asInt(height);
    fs.fps = json["fps"].asInt(fps);
    return fs;
}

core::Result<void> KmsApiClient::stopFocus(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/focus/stop");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to stop focus: " + r.body);
}

core::Result<KmsApiClient::FocusState> KmsApiClient::getFocusState(const std::string& deviceId) {
    auto r = request("GET", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/focus/state");
    if (r.statusCode != 200) return core::Result<FocusState>::err("Failed to get focus state: " + r.body);
    auto json = core::json::Value::parse(r.body);
    FocusState fs;
    fs.active = json["active"].asBool(false);
    fs.focusSessionId = json["focusSessionId"].asStringOr("");
    fs.width = json["width"].asInt(core::constants::FOCUS_WIDTH_DEFAULT);
    fs.height = json["height"].asInt(core::constants::FOCUS_HEIGHT_DEFAULT);
    fs.fps = json["fps"].asInt(core::constants::FOCUS_FPS_DEFAULT);
    return fs;
}

core::Result<void> KmsApiClient::recordFocusPoll(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + urlEncodePathSegment(deviceId) + "/focus/poll");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to record focus poll: " + r.body);
}

} // namespace kms::console::api
