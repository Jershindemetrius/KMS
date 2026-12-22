#define _CRT_SECURE_NO_WARNINGS
#include "AgentConnectionManager.hpp"
#include "AgentPolicyWatchdog.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "platform/interface/IPermissions.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include "core/media/QoiCodec.hpp"
#include <chrono>
#include <algorithm>
#include <sstream>
#include <random>
#include <cstdlib>
#include <cstring>
#include <optional>

#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#endif
#if defined(__linux__) && !defined(__APPLE__) && __has_include(<X11/Xlib.h>)
#include <X11/Xlib.h>
#define KMS_AGENT_HAVE_X11 1
#endif

#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#endif

namespace kms::agent::services {

struct HttpAgentResponse {
    int statusCode{0};
    std::string body;
};

// Bounded exponential backoff with jitter: doubling prevents tight reconnect
// loops, jitter (up to +25%) prevents a lab of agents reconnecting in lockstep
// after a server restart (thundering herd).
static int nextBackoffWithJitter(int currentMs) {
    int doubled = (std::min)(currentMs * 2, core::constants::RECONNECT_MAX_DELAY_MS);
    thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> jitter(0, doubled / 4);
    return (std::min)(doubled + jitter(rng), core::constants::RECONNECT_MAX_DELAY_MS);
}

static HttpAgentResponse sendHttpRequest(const std::string& host, uint16_t port, const std::string& path,
                                        const void* data, size_t dataLen, const std::string& contentType,
                                        const std::string& token = "", const std::string& method = "POST",
                                        bool isSecure = false, const std::string& expectedHost = "") {
    HttpAgentResponse resp{};
    if (host.empty()) {
        return resp;
    }
    core::networking::WinsockGuard::ensureInitialized();

    bool useTls = isSecure;
    // Upgrade-only: env flags may enable TLS, never silently downgrade an
    // explicitly secure endpoint back to plaintext.
    bool envTlsVal = false;
    if (const char* envTls = std::getenv("KMS_TLS_ENABLED")) {
        std::string s(envTls);
        envTlsVal = (s == "1" || s == "true" || s == "TRUE" || s == "yes");
    } else if (const char* envServerTls = std::getenv("KMS_SERVER_TLS")) {
        std::string s(envServerTls);
        envTlsVal = (s == "1" || s == "true" || s == "TRUE" || s == "yes");
    }
    if (envTlsVal) useTls = true;
    if (port == 443 || port == 8443) {
        useTls = true;
    }
    if (const char* envProd = std::getenv("KMS_ENV")) {
        bool isProd = (std::strcmp(envProd, "production") == 0 || std::strcmp(envProd, "PRODUCTION") == 0);
        if (isProd && !useTls) {
            KMS_LOG_ERROR("AgentConnectionManager: production mode forbids plaintext HTTP to " + host + ":" + std::to_string(port));
            return resp;
        }
    }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        return resp;
    }

    socket_t s = INVALID_SOCK;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == INVALID_SOCK) continue;

        // Enforce bounded connect timeout using non-blocking connect
#ifdef _WIN32
        u_long nonblock = 1;
        ioctlsocket(s, FIONBIO, &nonblock);
#else
        int origFlags = fcntl(s, F_GETFL, 0);
        if (origFlags >= 0) {
            fcntl(s, F_SETFL, origFlags | O_NONBLOCK);
        }
#endif

        int connRes = connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen));
        bool connected = false;
        if (connRes == 0) {
            connected = true;
        } else {
#ifdef _WIN32
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS)
#else
            int err = errno;
            if (err == EINPROGRESS)
#endif
            {
                fd_set wfds, efds;
                FD_ZERO(&wfds);
                FD_ZERO(&efds);
                FD_SET(s, &wfds);
                FD_SET(s, &efds);
                struct timeval tvConn;
                tvConn.tv_sec = 2; // 2.0s bounded connect timeout
                tvConn.tv_usec = 0;
                int sel = select(static_cast<int>(s + 1), nullptr, &wfds, &efds, &tvConn);
                if (sel > 0 && FD_ISSET(s, &wfds) && !FD_ISSET(s, &efds)) {
                    int sockErr = 0;
#ifdef _WIN32
                    int len = sizeof(sockErr);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&sockErr), &len) == 0 && sockErr == 0) {
                        connected = true;
                    }
#else
                    socklen_t len = sizeof(sockErr);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&sockErr), &len) == 0 && sockErr == 0) {
                        connected = true;
                    }
#endif
                }
            }
        }

#ifdef _WIN32
        nonblock = 0;
        ioctlsocket(s, FIONBIO, &nonblock);
#else
        if (origFlags >= 0) {
            fcntl(s, F_SETFL, origFlags);
        }
#endif

        if (connected) {
#ifdef _WIN32
            DWORD timeout = 2500;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
            struct timeval tv{2, 500000};
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
            break;
        }
        CLOSE_SOCK(s);
        s = INVALID_SOCK;
    }
    freeaddrinfo(res);

    if (s == INVALID_SOCK) return resp;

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
            CLOSE_SOCK(s);
            return resp;
        }

        bool allowInsecureDev = false;
        if (const char* envInsecure = std::getenv("KMS_ALLOW_INSECURE_DEV")) {
            bool devBypass = (std::strcmp(envInsecure, "1") == 0 || std::strcmp(envInsecure, "true") == 0);
            bool isProd = false;
            if (const char* e = std::getenv("KMS_ENV")) {
                isProd = (std::strcmp(e, "production") == 0 || std::strcmp(e, "PRODUCTION") == 0);
            }
            // Development-only bypass: ignored in production (fail closed).
            if (devBypass && !isProd) allowInsecureDev = true;
            if (devBypass && isProd) {
                KMS_LOG_ERROR("AgentConnectionManager: KMS_ALLOW_INSECURE_DEV is forbidden in production; ignoring bypass");
            }
        }

        const char* envCa = std::getenv("KMS_TLS_CA");
        if (envCa && std::strlen(envCa) > 0) {
            if (SSL_CTX_load_verify_locations(sslCtx, envCa, nullptr) > 0) {
                SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER, nullptr);
            } else {
                KMS_LOG_ERROR("AgentConnectionManager: Failed to load TLS CA file from: " + std::string(envCa));
                CLOSE_SOCK(s);
                return resp;
            }
        } else if (allowInsecureDev) {
            KMS_LOG_WARN("AgentConnectionManager: KMS_ALLOW_INSECURE_DEV active, SSL_VERIFY_NONE enabled (DEV ONLY)");
            SSL_CTX_set_verify(sslCtx, SSL_VERIFY_NONE, nullptr);
        } else {
            // Production default: enforce trusted CA verification using system/OpenSSL default paths
            SSL_CTX_set_default_verify_paths(sslCtx);
            SSL_CTX_set_verify(sslCtx, SSL_VERIFY_PEER, nullptr);
        }

        ssl = SSL_new(sslCtx);
        if (!ssl) {
            SSL_CTX_free(sslCtx);
            CLOSE_SOCK(s);
            return resp;
        }

        std::string sniHost = expectedHost.empty() ? host : expectedHost;
        SSL_set_tlsext_host_name(ssl, sniHost.c_str());
        SSL_set_fd(ssl, static_cast<int>(s));

        if (SSL_connect(ssl) <= 0) {
            KMS_LOG_ERROR("AgentConnectionManager: TLS handshake failed connecting to " + host + ":" + std::to_string(port));
            SSL_free(ssl);
            SSL_CTX_free(sslCtx);
            CLOSE_SOCK(s);
            return resp;
        }

        if (!allowInsecureDev) {
            long verifyRes = SSL_get_verify_result(ssl);
            if (verifyRes != X509_V_OK) {
                KMS_LOG_ERROR("AgentConnectionManager: TLS peer certificate verification failed (code=" + std::to_string(verifyRes) + ")");
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(s);
                return resp;
            }
            X509* peerCert = SSL_get_peer_certificate(ssl);
            if (!peerCert) {
                KMS_LOG_ERROR("AgentConnectionManager: TLS peer certificate missing from server");
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(s);
                return resp;
            }
            bool hostMatch = (X509_check_host(peerCert, sniHost.c_str(), sniHost.length(), 0, nullptr) == 1) ||
                             (X509_check_ip_asc(peerCert, sniHost.c_str(), 0) == 1);
            X509_free(peerCert);
            if (!hostMatch) {
                KMS_LOG_ERROR("AgentConnectionManager: TLS certificate hostname mismatch for target: " + sniHost);
                SSL_free(ssl);
                SSL_CTX_free(sslCtx);
                CLOSE_SOCK(s);
                return resp;
            }
        }
    }
#else
    if (useTls) {
        CLOSE_SOCK(s);
        return resp;
    }
#endif

    std::ostringstream oss;
    oss << method << " " << path << " HTTP/1.1\r\n"
        << "Host: " << host << ":" << port << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << dataLen << "\r\n";
    if (!token.empty()) {
        oss << "X-Device-Token: " << token << "\r\n"
            << "Authorization: Bearer " << token << "\r\n";
    }
    oss << "Connection: close\r\n\r\n";
    std::string headers = oss.str();

#ifdef OPENSSL_FOUND
    auto doSendAll = [s, ssl](const char* buffer, size_t length) -> bool {
        size_t totalSent = 0;
        while (totalSent < length) {
            int sent = ssl ? SSL_write(ssl, buffer + totalSent, static_cast<int>(length - totalSent))
                           : send(s, buffer + totalSent, static_cast<int>(length - totalSent), 0);
            if (sent <= 0) return false;
            totalSent += sent;
        }
        return true;
    };
#else
    auto doSendAll = [s](const char* buffer, size_t length) -> bool {
        size_t totalSent = 0;
        while (totalSent < length) {
            int sent = send(s, buffer + totalSent, static_cast<int>(length - totalSent), 0);
            if (sent <= 0) return false;
            totalSent += sent;
        }
        return true;
    };
#endif

    if (!doSendAll(headers.data(), headers.size())) {
#ifdef OPENSSL_FOUND
        if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); }
        if (sslCtx) SSL_CTX_free(sslCtx);
#endif
        CLOSE_SOCK(s);
        return resp;
    }
    if (data && dataLen > 0) {
        if (!doSendAll(static_cast<const char*>(data), dataLen)) {
#ifdef OPENSSL_FOUND
            if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); }
            if (sslCtx) SSL_CTX_free(sslCtx);
#endif
            CLOSE_SOCK(s);
            return resp;
        }
    }

    std::string rawResp;
    char buf[2048];
    while (true) {
#ifdef OPENSSL_FOUND
        int r = ssl ? SSL_read(ssl, buf, sizeof(buf)) : recv(s, buf, sizeof(buf), 0);
#else
        int r = recv(s, buf, sizeof(buf), 0);
#endif
        if (r <= 0) break;
        rawResp.append(buf, r);
        if (rawResp.size() > core::constants::MAX_AGENT_RESPONSE_BYTES) break;
    }

#ifdef OPENSSL_FOUND
    if (ssl) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
    }
    if (sslCtx) SSL_CTX_free(sslCtx);
#endif
    CLOSE_SOCK(s);

    size_t space1 = rawResp.find(' ');
    if (space1 != std::string::npos && space1 + 3 < rawResp.size()) {
        try {
            resp.statusCode = std::stoi(rawResp.substr(space1 + 1, 3));
        } catch (...) {}
    }

    size_t headerEnd = rawResp.find("\r\n\r\n");
    if (headerEnd != std::string::npos) {
        resp.body = rawResp.substr(headerEnd + 4);
    }

    return resp;
}

AgentConnectionManager::AgentConnectionManager() {
    auto& info = const_cast<core::DeviceInfo&>(m_registrationService.getDeviceInfo());
    m_heartbeatService = std::make_unique<AgentHeartbeatService>(info);

    m_heartbeatService->setSender([this](const core::json::Value& pingData) {
        if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
            return false;
        }
        std::string token;
        {
            std::lock_guard<std::mutex> lock(m_authMutex);
            token = m_deviceAuthToken;
        }
        core::DiscoveredServer activeServer;
        {
            std::lock_guard<std::mutex> lock(m_serverMutex);
            activeServer = m_activeServer;
        }
        if (activeServer.ipAddress.empty()) {
            return false;
        }

        std::string jsonStr = pingData.serialize();
        auto resp = sendHttpRequest(activeServer.ipAddress, activeServer.port, "/api/v1/devices/heartbeat", jsonStr.data(), jsonStr.size(), "application/json", token, "POST", activeServer.isSecure, activeServer.hostname);
        if (resp.statusCode == 401) {
            KMS_LOG_WARN("Server rejected heartbeat with 401 Unauthorized - renewing registration");
            m_heartbeatFailures = 0;
            triggerReconnect();
            return false;
        }
        bool ok = (resp.statusCode >= 200 && resp.statusCode < 300);
        if (!ok) {
            // Repeated transport/server failures (non-401) mean the session
            // is dead even though the socket may still open; reconnect after
            // a short streak instead of flapping on every single blip.
            int fails = ++m_heartbeatFailures;
            if (fails >= 3) {
                KMS_LOG_WARN("Heartbeat failed " + std::to_string(fails) + " consecutive times - triggering reconnect");
                m_heartbeatFailures = 0;
                triggerReconnect();
            }
            return false;
        }
        m_heartbeatFailures = 0;
        {
            AgentPolicyWatchdog::instance().recordServerHeartbeat();
            try {
                auto respVal = core::json::Value::parse(resp.body);
                if (respVal.hasKey("policy") && respVal["policy"].isObject()) {
                    // Start from the currently active policy so fields the
                    // server omits (fps/dimensions/screenLock) are preserved
                    // instead of being reset to defaults on every heartbeat.
                    core::LabSessionPolicy policy = AgentPolicyWatchdog::instance().getCurrentPolicy();
                    const auto& pObj = respVal["policy"];
                    if (pObj.hasKey("screenMonitoringEnabled")) policy.screenMonitoringEnabled = pObj["screenMonitoringEnabled"].asBool(policy.screenMonitoringEnabled);
                    // Phase 9: bound fps/dimensions (unbounded values exhaust CPU/RAM).
                    if (pObj.hasKey("screenMonitoringFps")) {
                        int fps = pObj["screenMonitoringFps"].asInt(policy.screenMonitoringFps);
                        if (fps < 1) fps = 1;
                        if (fps > 30) fps = 30;
                        policy.screenMonitoringFps = fps;
                    }
                    if (pObj.hasKey("screenMonitoringWidth")) {
                        int w = pObj["screenMonitoringWidth"].asInt(policy.screenMonitoringWidth);
                        if (w < 160) w = 160;
                        if (w > 3840) w = 3840;
                        policy.screenMonitoringWidth = w;
                    }
                    if (pObj.hasKey("screenMonitoringHeight")) {
                        int h = pObj["screenMonitoringHeight"].asInt(policy.screenMonitoringHeight);
                        if (h < 144) h = 144;
                        if (h > 2160) h = 2160;
                        policy.screenMonitoringHeight = h;
                    }
                    // Focus view settings (drive per-student HD capture)
                    if (pObj.hasKey("focusModeEnabled")) policy.focusModeEnabled = pObj["focusModeEnabled"].asBool(policy.focusModeEnabled);
                    if (pObj.hasKey("focusWidth")) {
                        int w = pObj["focusWidth"].asInt(policy.focusWidth);
                        if (w < 160) w = 160;
                        if (w > core::constants::FOCUS_WIDTH_MAX) w = core::constants::FOCUS_WIDTH_MAX;
                        policy.focusWidth = w;
                    }
                    if (pObj.hasKey("focusHeight")) {
                        int h = pObj["focusHeight"].asInt(policy.focusHeight);
                        if (h < 144) h = 144;
                        if (h > core::constants::FOCUS_HEIGHT_MAX) h = core::constants::FOCUS_HEIGHT_MAX;
                        policy.focusHeight = h;
                    }
                    if (pObj.hasKey("focusFps")) {
                        int f = pObj["focusFps"].asInt(policy.focusFps);
                        if (f < core::constants::FOCUS_FPS_MIN) f = core::constants::FOCUS_FPS_MIN;
                        if (f > core::constants::FOCUS_FPS_MAX) f = core::constants::FOCUS_FPS_MAX;
                        policy.focusFps = f;
                    }
                    if (pObj.hasKey("clipboardAccess")) policy.clipboardAccess = (pObj["clipboardAccess"].asString() == "Deny") ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
                    if (pObj.hasKey("remoteControl")) policy.remoteControl = (pObj["remoteControl"].asString() == "Allow") ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
                    if (pObj.hasKey("screenLock")) policy.screenLock = (pObj["screenLock"].asString() == "Allow") ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
                    if (pObj.hasKey("appSwitching")) policy.appSwitching = (pObj["appSwitching"].asString() == "Deny") ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
                    // Phase 9: replace (not append) process lists — appending
                    // every heartbeat grew them without bound and duplicates.
                    if (pObj.hasKey("blockedProcessNames") && pObj["blockedProcessNames"].isArray()) {
                        policy.blockedProcessNames.clear();
                        for (const auto& item : pObj["blockedProcessNames"].asArray()) {
                            std::string name = item.asString();
                            if (!name.empty() && name.size() <= 128 && policy.blockedProcessNames.size() < 256) {
                                policy.blockedProcessNames.push_back(name);
                            }
                        }
                    }
                    if (pObj.hasKey("allowedProcessNames") && pObj["allowedProcessNames"].isArray()) {
                        policy.allowedProcessNames.clear();
                        for (const auto& item : pObj["allowedProcessNames"].asArray()) {
                            std::string name = item.asString();
                            if (!name.empty() && name.size() <= 128 && policy.allowedProcessNames.size() < 256) {
                                policy.allowedProcessNames.push_back(name);
                            }
                        }
                    }
                    AgentPolicyWatchdog::instance().applyPolicy(policy);
                } else {
                    // No active lab session policy attached to this device: restore normal default workstation state
                    AgentPolicyWatchdog::instance().resetToDefaultState();
                }

                // Execute real commands received from server.
                // Phase 9: per-command isolation (one malformed payload must not
                // drop the rest of the batch), commandId dedup (no double
                // execution after retries), strict validation, outcome reports.
                if (respVal.hasKey("commands") && respVal["commands"].isArray()) {
                    std::string hbDeviceId;
                    try {
                        hbDeviceId = m_registrationService.getDeviceInfo().deviceId;
                    } catch (...) {}
                    for (const auto& cmdObj : respVal["commands"].asArray()) {
                      try {
                        std::string action = cmdObj["action"].isString() ? cmdObj["action"].asString() : "";
                        std::string payload = cmdObj["payload"].isString() ? cmdObj["payload"].asString() : "";
                        std::string commandId = cmdObj["commandId"].isString() ? cmdObj["commandId"].asString() : "";
                        if (action.empty()) {
                            if (!commandId.empty()) reportCommandOutcome(hbDeviceId, token, activeServer, commandId, "REJECTED", "missing action");
                            continue;
                        }
                        // Idempotency: skip already-executed commandIds.
                        if (!commandId.empty()) {
                            if (haveSeenCommand(commandId)) {
                                reportCommandOutcome(hbDeviceId, token, activeServer, commandId, "DELIVERED", "duplicate suppressed");
                                continue;
                            }
                            markCommandSeen(commandId);
                        }
                        KMS_LOG_INFO("Agent executing command from master: " + action);

                        auto mgr = platform::PlatformFactory::createSessionManager();
                        auto input = platform::PlatformFactory::createRemoteInput();

                        // Check accessibility/input permission once per process (static cache)
                        static std::optional<bool> s_accessibilityChecked;
                        static bool s_accessibilityOk = false;
                        if (!s_accessibilityChecked.has_value()) {
                            auto perms = platform::PlatformFactory::createPermissions();
                            if (perms) {
                                s_accessibilityOk = perms->hasAccessibilityPermission();
                                if (!s_accessibilityOk) {
                                    KMS_LOG_ERROR("Input injection (accessibility) permission not granted. On Windows: run as Administrator with desktop access. On macOS: grant Accessibility in System Settings > Privacy & Security. On Linux: ensure XTEST extension is available (Wayland requires uinput or portal). Remote input commands will fail.");
                                }
                            }
                            s_accessibilityChecked = true;
                        }

                        auto finish = [&](const std::string& status, const std::string& detail) {
                            if (!commandId.empty()) reportCommandOutcome(hbDeviceId, token, activeServer, commandId, status, detail);
                        };
                        if (action == "lock") {
                            if (mgr) {
                                auto r = mgr->lockScreen("Workstation locked by faculty");
                                finish(r.isOk() ? "EXECUTED" : "FAILED", r.isOk() ? "locked" : r.error().substr(0, 200));
                            } else { finish("FAILED", "no session manager"); }
                        } else if (action == "unlock" || action == "restore_normal") {
                            // restore_normal (queued on session end): full
                            // zero-residual restore, not just curtain dismiss.
                            if (action == "restore_normal") {
                                AgentPolicyWatchdog::instance().resetToDefaultState();
                                if (mgr) { (void)mgr->unlockScreen(); }
                                finish("EXECUTED", "restored normal state");
                            } else if (mgr) {
                                auto r = mgr->unlockScreen();
                                finish(r.isOk() ? "EXECUTED" : "FAILED", r.isOk() ? "unlocked" : r.error().substr(0, 200));
                            } else { finish("FAILED", "no session manager"); }
                        } else if (action == "input") {
                            // Defense in depth: the server gates takeover input
                            // on session policy, but a stale/queued command must
                            // not inject input into a restricted exam if the
                            // active policy denies remote control. Outside an
                            // active policy (ad-hoc support) input stays allowed.
                            {
                                auto activePolicy = AgentPolicyWatchdog::instance().getCurrentPolicy();
                                if (AgentPolicyWatchdog::instance().isPolicyActive() &&
                                    activePolicy.remoteControl == core::PolicyPermission::Deny) {
                                    finish("REJECTED", "remote control denied by active lab policy");
                                    continue;
                                }
                            }
                            // Faculty takeover input: coordinates arrive normalized
                            // 0..10000 relative to the displayed frame.
                            // Phase 9: strict validation — unknown button/state
                            // values are REJECTED (never defaulted to down/left,
                            // which pinned keys down on typos).
                            std::string outcome = "EXECUTED", outcomeDetail = "input applied";
                            try {
                            auto p = core::json::Value::parse(payload);
                            std::string kind = p.hasKey("kind") ? p["kind"].asString() : "";
                            int x = p.hasKey("x") ? p["x"].asInt(0) : 0;
                            int y = p.hasKey("y") ? p["y"].asInt(0) : 0;
                            if (x < 0) x = 0;
                            if (x > 10000) x = 10000;
                            if (y < 0) y = 0;
                            if (y > 10000) y = 10000;
                            // Map onto this workstation's virtual desktop.
                            int px = x, py = y;
#ifdef _WIN32
                            {
                                int vLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
                                int vTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
                                int vWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
                                int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                                if (vWidth > 0 && vHeight > 0) {
                                    px = vLeft + (x * vWidth) / 10000;
                                    py = vTop + (y * vHeight) / 10000;
                                }
                            }
#elif defined(__linux__) && !defined(__APPLE__)
                            {
                                // X11 fallback: scale normalized coords onto the
                                // root screen. Wayland sessions cannot inject.
#ifdef KMS_AGENT_HAVE_X11
                                const char* disp = std::getenv("DISPLAY");
                                if (disp && disp[0]) {
                                    Display* dpy = XOpenDisplay(nullptr);
                                    if (dpy) {
                                        int scr = DefaultScreen(dpy);
                                        int w = DisplayWidth(dpy, scr);
                                        int h = DisplayHeight(dpy, scr);
                                        if (w > 0 && h > 0) {
                                            px = (x * w) / 10000;
                                            py = (y * h) / 10000;
                                        }
                                        XCloseDisplay(dpy);
                                    }
                                }
#endif
                            }
#endif
                            std::string state = p.hasKey("state") ? p["state"].asString() : "";
                            bool stateOk = (state == "up" || state == "down");
                            platform::KeyState ks = (state == "up") ? platform::KeyState::Up : platform::KeyState::Down;
                            // Gate all input injection on accessibility permission
                            if (!s_accessibilityOk) {
                                outcome = "REJECTED";
                                outcomeDetail = "Input injection (accessibility) permission not granted. See startup logs for platform-specific instructions.";
                            } else if (kind == "mouse_move") {
                                if (!input) { outcome = "FAILED"; outcomeDetail = "no input backend"; }
                                else {
                                    auto r = input->injectMouseMove(px, py);
                                    if (!r.isOk()) { outcome = "FAILED"; outcomeDetail = r.error().substr(0, 200); }
                                }
                            } else if (kind == "mouse_button") {
                                std::string button = p.hasKey("button") ? p["button"].asString() : "";
                                platform::MouseButton btn = platform::MouseButton::Left;
                                bool btnOk = true;
                                if (button == "left") btn = platform::MouseButton::Left;
                                else if (button == "right") btn = platform::MouseButton::Right;
                                else if (button == "middle") btn = platform::MouseButton::Middle;
                                else btnOk = false;
                                if (!btnOk || !stateOk) { outcome = "REJECTED"; outcomeDetail = "button must be left/right/middle and state down/up"; }
                                else if (!input) { outcome = "FAILED"; outcomeDetail = "no input backend"; }
                                else {
                                    auto r = input->injectMouseButton(btn, ks, px, py);
                                    if (!r.isOk()) { outcome = "FAILED"; outcomeDetail = r.error().substr(0, 200); }
                                }
                            } else if (kind == "key") {
                                int vk = p.hasKey("vk") ? p["vk"].asInt(0) : 0;
                                if (vk <= 0 || vk > 255 || !stateOk) { outcome = "REJECTED"; outcomeDetail = "vk must be 1..255 and state down/up"; }
                                else if (!input) { outcome = "FAILED"; outcomeDetail = "no input backend"; }
                                else {
                                    auto r = input->injectKey(static_cast<uint32_t>(vk), ks);
                                    if (!r.isOk()) { outcome = "FAILED"; outcomeDetail = r.error().substr(0, 200); }
                                }
                            } else if (kind == "scroll") {
                                int dx = p.hasKey("dx") ? p["dx"].asInt(0) : 0;
                                int dy = p.hasKey("dy") ? p["dy"].asInt(0) : 0;
                                if ((dx == 0 && dy == 0) || dx < -1200 || dx > 1200 || dy < -1200 || dy > 1200) {
                                    outcome = "REJECTED"; outcomeDetail = "scroll needs non-zero dx/dy in -1200..1200";
                                } else if (!input) { outcome = "FAILED"; outcomeDetail = "no input backend"; }
                                else {
                                    auto r = input->injectScroll(dx, dy, px, py);
                                    if (!r.isOk()) { outcome = "FAILED"; outcomeDetail = r.error().substr(0, 200); }
                                }
                            } else if (kind == "text") {
                                std::string text = p.hasKey("text") ? p["text"].asString() : "";
                                if (text.empty() || text.size() > 256) { outcome = "REJECTED"; outcomeDetail = "text must be 1..256 bytes"; }
                                else if (!input) { outcome = "FAILED"; outcomeDetail = "no input backend"; }
                                else {
                                    auto r = input->injectText(text);
                                    // Partial input failure: report detail, and
                                    // release any held keys so a failed stroke
                                    // cannot pin a key down.
                                    if (!r.isOk()) {
                                        outcome = "FAILED"; outcomeDetail = r.error().substr(0, 200);
                                        (void)input->resetInputState();
                                    }
                                }
                            } else {
                                outcome = "REJECTED"; outcomeDetail = "unknown input kind: " + kind.substr(0, 64);
                                KMS_LOG_WARN("Unknown remote input kind rejected");
                            }
                            } catch (...) {
                                outcome = "REJECTED"; outcomeDetail = "malformed input payload";
                            }
                            finish(outcome, outcomeDetail);
                        } else if (action == "set_clipboard" || action == "clipboard") {
                            try {
                            auto p = core::json::Value::parse(payload);
                            std::string text = p.hasKey("text") ? p["text"].asString() : payload;
                            if (text.size() > 65536) { finish("REJECTED", "clipboard text exceeds 65536 bytes"); }
                            else {
                                auto cb = platform::PlatformFactory::createClipboardControl();
                                if (cb && !cb->isClipboardLocked()) {
                                    auto r = cb->setText(text);
                                    finish(r.isOk() ? "EXECUTED" : "FAILED", r.isOk() ? ("clipboard set (" + std::to_string(text.size()) + " bytes)") : r.error().substr(0, 200));
                                } else { finish("REJECTED", "clipboard locked by policy or unavailable"); }
                            }
                            } catch (...) { finish("REJECTED", "malformed clipboard payload"); }
                        } else if (action == "focus_start") {
                            try {
                            auto p = core::json::Value::parse(payload);
                            int fw = p.hasKey("width") ? p["width"].asInt(core::constants::FOCUS_WIDTH_DEFAULT) : core::constants::FOCUS_WIDTH_DEFAULT;
                            int fh = p.hasKey("height") ? p["height"].asInt(core::constants::FOCUS_HEIGHT_DEFAULT) : core::constants::FOCUS_HEIGHT_DEFAULT;
                            int ff = p.hasKey("fps") ? p["fps"].asInt(core::constants::FOCUS_FPS_DEFAULT) : core::constants::FOCUS_FPS_DEFAULT;
                            if (fw < 160) fw = 160;
                            if (fw > core::constants::FOCUS_WIDTH_MAX) fw = core::constants::FOCUS_WIDTH_MAX;
                            if (fh < 144) fh = 144;
                            if (fh > core::constants::FOCUS_HEIGHT_MAX) fh = core::constants::FOCUS_HEIGHT_MAX;
                            if (ff < core::constants::FOCUS_FPS_MIN) ff = core::constants::FOCUS_FPS_MIN;
                            if (ff > core::constants::FOCUS_FPS_MAX) ff = core::constants::FOCUS_FPS_MAX;
                            auto pol = AgentPolicyWatchdog::instance().getCurrentPolicy();
                            pol.screenMonitoringEnabled = true;
                            pol.focusModeEnabled = true;
                            pol.focusWidth = fw;
                            pol.focusHeight = fh;
                            pol.focusFps = ff;
                            AgentPolicyWatchdog::instance().applyPolicy(pol);
                            finish("EXECUTED", "focus capture " + std::to_string(fw) + "x" + std::to_string(fh) + "@" + std::to_string(ff));
                            } catch (...) { finish("REJECTED", "malformed focus_start payload"); }
                        } else if (action == "focus_stop") {
                            try {
                            auto pol = AgentPolicyWatchdog::instance().getCurrentPolicy();
                            pol.focusModeEnabled = false;
                            AgentPolicyWatchdog::instance().applyPolicy(pol);
                            finish("EXECUTED", "focus capture stopped");
                            } catch (...) { finish("REJECTED", "focus_stop failed"); }
                        } else if (action == "message" || action == "broadcast") {
                            try {
                            auto p = core::json::Value::parse(payload);
                            std::string title = p.hasKey("title") ? p["title"].asString() : "Laboratory Announcement";
                            std::string msg = p.hasKey("message") ? p["message"].asString() : (p.hasKey("content") ? p["content"].asString() : payload);
                            // Phase 9: bound announcement payloads (server caps
                            // at 2048; truncate defensively here too).
                            if (title.size() > 128) title = title.substr(0, 128);
                            if (msg.size() > 2048) msg = msg.substr(0, 2048);
                            if (msg.empty()) { finish("REJECTED", "empty announcement"); }
                            else if (mgr) {
                                auto r = mgr->displayBroadcastMessage(title, msg);
                                finish(r.isOk() ? "EXECUTED" : "FAILED", r.isOk() ? "announcement shown" : r.error().substr(0, 200));
                            } else { finish("FAILED", "no session manager"); }
                            } catch (...) { finish("REJECTED", "malformed announcement payload"); }
                        } else if (action == "open_url") {
                            try {
                            auto p = core::json::Value::parse(payload);
                            std::string url = p.hasKey("url") ? p["url"].asString() : payload;
                            // Sanitize and validate URL: strictly http or https schemes only
                            bool isValidScheme = (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0);
                            bool hasInvalidChars = (url.find_first_of(" \"'`$;|&<>\r\n") != std::string::npos);
                            if (url.empty() || url.size() > 2048 || !isValidScheme || hasInvalidChars) {
                                KMS_LOG_WARN("Blocked invalid or malicious URL in open_url command");
                                finish("REJECTED", "URL must be http(s), <=2048 chars, no shell chars");
                            } else {
                            bool launched = false;
                            std::string launchErr;
#ifdef _WIN32
                                {
                                    HINSTANCE rc = ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                                    launched = (rc > (HINSTANCE)32);
                                    if (!launched) launchErr = "ShellExecute failed";
                                }
#elif defined(__APPLE__)
                                pid_t pid = fork();
                                if (pid == 0) {
                                    int devNull = open("/dev/null", O_RDWR);
                                    if (devNull >= 0) {
                                        dup2(devNull, STDOUT_FILENO);
                                        dup2(devNull, STDERR_FILENO);
                                        close(devNull);
                                    }
                                    execlp("open", "open", url.c_str(), (char*)nullptr);
                                    _exit(1);
                                } else if (pid > 0) {
                                    waitpid(pid, nullptr, 0);
                                    launched = true;
                                } else { launchErr = "fork failed"; }
#else
                                pid_t pid = fork();
                                if (pid == 0) {
                                    int devNull = open("/dev/null", O_RDWR);
                                    if (devNull >= 0) {
                                        dup2(devNull, STDOUT_FILENO);
                                        dup2(devNull, STDERR_FILENO);
                                        close(devNull);
                                    }
                                    execlp("xdg-open", "xdg-open", url.c_str(), (char*)nullptr);
                                    _exit(1);
                                } else if (pid > 0) {
                                    waitpid(pid, nullptr, 0);
                                    launched = true;
                                } else { launchErr = "fork failed"; }
#endif
                                finish(launched ? "EXECUTED" : "FAILED", launched ? "URL launched" : launchErr);
                            }
                            } catch (...) { finish("REJECTED", "malformed open_url payload"); }
                        } else if (action == "power") {
                            try {
                            auto p = core::json::Value::parse(payload);
                            std::string subAction = p.hasKey("action") ? p["action"].asString() : payload;
                            // Phase 9: allowlisted power actions only. The server
                            // requires confirm:true; a power command arriving here
                            // was already confirmed in the console.
                            if (subAction != "reboot" && subAction != "shutdown" && subAction != "logoff") {
                                KMS_LOG_WARN("Unknown power sub-action rejected");
                                finish("REJECTED", "action must be reboot/shutdown/logoff");
                            } else {
#ifdef _WIN32
                            if (subAction == "reboot") {
                                std::system("shutdown /r /t 5");
                                finish("EXECUTED", "reboot scheduled in 5s");
                            } else if (subAction == "shutdown") {
                                std::system("shutdown /s /t 5");
                                finish("EXECUTED", "shutdown scheduled in 5s");
                            } else if (subAction == "logoff") {
                                std::system("shutdown /l");
                                finish("EXECUTED", "logoff initiated");
                            }
#else
                            // No shell: fixed argument invocation only.
                            auto runShutdown = [](const char* arg1, const char* arg2) {
                                pid_t pid = fork();
                                if (pid == 0) {
                                    int devNull = open("/dev/null", O_RDWR);
                                    if (devNull >= 0) {
                                        dup2(devNull, STDOUT_FILENO);
                                        dup2(devNull, STDERR_FILENO);
                                        close(devNull);
                                    }
                                    execlp("shutdown", "shutdown", arg1, arg2, (char*)nullptr);
                                    _exit(1);
                                } else if (pid > 0) {
                                    waitpid(pid, nullptr, 0);
                                }
                            };
                            if (subAction == "reboot") {
                                runShutdown("-r", "now");
                                finish("EXECUTED", "reboot scheduled");
                            } else if (subAction == "shutdown") {
                                runShutdown("-h", "now");
                                finish("EXECUTED", "shutdown scheduled");
                            } else {  // logoff has no POSIX shutdown equivalent
                                finish("REJECTED", "logoff is Windows-only on this agent");
                            }
#endif
                            }
                            } catch (...) { finish("REJECTED", "malformed power payload"); }
                        } else {
                            finish("REJECTED", "unknown action: " + action.substr(0, 64));
                            KMS_LOG_WARN("Unknown remote command action rejected: " + action);
                        }
                      } catch (...) {
                          KMS_LOG_WARN("Exception processing remote command");
                      }
                    }
                }
            } catch (...) {}
            KMS_LOG_DEBUG("Heartbeat ping sent over HTTP to KMS Master at " + activeServer.ipAddress + ":" + std::to_string(activeServer.port));
        }
        return true;
    });

    // Capture callback must never block: only enqueue (drop-oldest when >2
    // pending); the background upload thread performs the blocking POST.
    m_uploadRunning = true;
    m_uploadThread = std::thread(&AgentConnectionManager::frameUploadLoop, this);
    AgentPolicyWatchdog::instance().setFrameHandler([this](const platform::CapturedFrame& frame) {
        enqueueFrameForUpload(frame);
    });
}

void AgentConnectionManager::ensureDirectStreamRunning() {
    if (m_directStreamStarted.load()) return;
    std::string mac;
    try {
        const auto& info = m_registrationService.getDeviceInfo();
        mac = info.macAddress;
        if (mac.empty() && !info.macAddresses.empty()) mac = info.macAddresses.front();
    } catch (...) {}
    if (m_directStream.start(mac)) {
        m_directStreamStarted.store(true);
    }
}

void AgentConnectionManager::enqueueFrameForUpload(const platform::CapturedFrame& frame) {
    if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
        return;
    }
    if (frame.buffer.empty() || frame.width <= 0 || frame.height <= 0) {
        return;
    }

    // Primary path: push the frame directly to every connected faculty
    // console over the LAN (Veyon-style peer-to-peer, no server relay).
    ensureDirectStreamRunning();
    if (m_directStreamStarted.load()) {
        m_directStream.submitFrame(frame.buffer.data(), frame.width, frame.height,
                                   frame.stride, frame.timestampMs, frame.sequenceNumber);
    }

    {
        std::lock_guard<std::mutex> lock(m_frameQueueMutex);
        while (m_frameQueue.size() >= 2) {
            m_frameQueue.pop_front();  // drop oldest; keep latency bounded
        }
        m_frameQueue.push_back(frame);
    }
    m_frameQueueCv.notify_one();
}

void AgentConnectionManager::frameUploadLoop() {
    while (m_uploadRunning) {
        platform::CapturedFrame frame;
        {
            std::unique_lock<std::mutex> lock(m_frameQueueMutex);
            m_frameQueueCv.wait(lock, [this] { return !m_uploadRunning || !m_frameQueue.empty(); });
            if (!m_uploadRunning) break;
            if (m_frameQueue.empty()) continue;
            frame = std::move(m_frameQueue.front());
            m_frameQueue.pop_front();
        }
        if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
            continue;
        }
        core::DiscoveredServer activeServer;
        {
            std::lock_guard<std::mutex> lock(m_serverMutex);
            activeServer = m_activeServer;
        }
        if (activeServer.ipAddress.empty()) {
            continue;
        }
        std::string token;
        {
            std::lock_guard<std::mutex> lock(m_authMutex);
            token = m_deviceAuthToken;
        }
        std::string devId;
        {
            std::lock_guard<std::mutex> lock(m_deviceIdMutex);
            devId = m_registrationService.getDeviceInfo().deviceId;
        }
        size_t pctPos = devId.find('%');
        if (pctPos != std::string::npos) devId = devId.substr(0, pctPos);

        std::string path = "/api/v1/devices/" + devId + "/screen";
        // Compress BGRA frame to QOI format before POST screen
        int w = frame.width > 0 ? frame.width : 1280;
        int h = frame.height > 0 ? frame.height : 720;
        std::vector<uint8_t> compressed = core::media::encodeQoi(frame.buffer.data(), w, h, true);
        
        // BUG-006: Missing OOM error handling after QOI encoding
        if (compressed.empty()) {
            if (frame.buffer.size() > 100 * 1024 * 1024) {
                KMS_LOG_ERROR("QOI encoding failed (likely OOM): frame size " + std::to_string(frame.buffer.size()) + " bytes; dropping frame");
                continue; // Skip this frame
            } else {
                KMS_LOG_ERROR("QOI encoding failed: corrupt frame, skipping");
                continue;
            }
        }
        
        if (!compressed.empty()) {
            sendHttpRequest(activeServer.ipAddress, activeServer.port, path, compressed.data(), compressed.size(), "image/qoi", token, "POST", activeServer.isSecure, activeServer.hostname);
        } else {
            sendHttpRequest(activeServer.ipAddress, activeServer.port, path, frame.buffer.data(), frame.buffer.size(), "application/octet-stream", token, "POST", activeServer.isSecure, activeServer.hostname);
        }
    }
}

AgentConnectionManager::~AgentConnectionManager() {
    AgentPolicyWatchdog::instance().setFrameHandler(nullptr);
    m_uploadRunning = false;
    m_frameQueueCv.notify_all();
    if (m_uploadThread.joinable()) {
        m_uploadThread.join();
    }
    stop();
}

bool AgentConnectionManager::haveSeenCommand(const std::string& id) const {
    std::lock_guard<std::mutex> lock(m_seenCmdMutex);
    return m_seenCommandIds.count(id) != 0;
}

void AgentConnectionManager::markCommandSeen(const std::string& id) {
    std::lock_guard<std::mutex> lock(m_seenCmdMutex);
    if (m_seenCommandIds.count(id) != 0) return;
    m_seenCommandIds.insert(id);
    m_seenCommandOrder.push_back(id);
    // Bound memory: drop oldest half past 1000 entries.
    constexpr size_t kMaxSeen = 1000;
    while (m_seenCommandOrder.size() > kMaxSeen) {
        size_t drop = m_seenCommandOrder.size() - kMaxSeen + kMaxSeen / 2;
        for (size_t i = 0; i < drop && !m_seenCommandOrder.empty(); ++i) {
            m_seenCommandIds.erase(m_seenCommandOrder.front());
            m_seenCommandOrder.pop_front();
        }
    }
}

void AgentConnectionManager::reportCommandOutcome(const std::string& deviceId, const std::string& token,
                                                 const core::DiscoveredServer& server,
                                                 const std::string& commandId,
                                                 const std::string& status,
                                                 const std::string& detail) {
    if (commandId.empty() || deviceId.empty() || server.ipAddress.empty() || token.empty()) return;
    try {
        core::json::Value body(core::json::Object{});
        body["commandId"] = commandId;
        body["status"] = status;
        body["detail"] = detail.substr(0, 512);
        std::string jsonStr = body.serialize();
        std::string path = "/api/v1/devices/" + deviceId + "/command-results";
        // Best-effort: never let outcome reporting break the heartbeat loop.
        (void)sendHttpRequest(server.ipAddress, server.port, path, jsonStr.data(), jsonStr.size(),
                              "application/json", token, "POST", server.isSecure, server.hostname);
    } catch (...) {}
}

void AgentConnectionManager::setServerEndpoint(const std::string& host, uint16_t port, bool isSecure) {
    std::lock_guard<std::mutex> lock(m_serverMutex);
    m_activeServer.ipAddress = host;
    m_activeServer.hostname = host;
    m_activeServer.port = port;
    if (port == 443 || port == 8443) {
        isSecure = true;
    }
    m_activeServer.isSecure = isSecure;
    if (isSecure) {
        KMS_LOG_INFO("Agent transport configured: TLS/HTTPS enabled on " + host + ":" + std::to_string(port));
    } else {
        KMS_LOG_WARN("Agent transport configured: Plaintext HTTP on " + host + ":" + std::to_string(port) + " (development mode)");
    }
    KMS_LOG_INFO("Agent server endpoint configured: " + host + ":" + std::to_string(port));
}

void AgentConnectionManager::start() {
    if (m_running) return;

    m_running = true;
    
    // PHASE 5 FIX: Check if server was explicitly configured. If not, FAIL loudly.
    {
        std::lock_guard<std::mutex> lock(m_serverMutex);
        if (m_activeServer.ipAddress.empty()) {
            KMS_LOG_ERROR("FATAL: Agent not configured with explicit server endpoint. Call setServerEndpoint() before start().");
            m_running = false;
            return;
        }
    }
    
    // Start with Connecting (NOT Discovering - discovery is DISABLED in production)
    setState(AgentConnectionState::Connecting);
    // One-time platform permission probe; enforcement objects are created
    // lazily by the watchdog, but surface misconfiguration early here.
    {
        auto credStore = platform::PlatformFactory::createCredentialStore();
        if (credStore) {
            auto tokenRes = credStore->retrieveSecret("agent_auth_token");
            if (tokenRes.isOk() && !tokenRes.value().empty()) {
                std::lock_guard<std::mutex> lock(m_authMutex);
                m_deviceAuthToken = tokenRes.value();
                KMS_LOG_INFO("Loaded protected device authentication token from secure credential store.");
            }
        }
    }
    {
        auto perms = platform::PlatformFactory::createPermissions();
        if (!perms) {
            KMS_LOG_WARN("PlatformFactory::createPermissions() returned null - policy enforcement may be unavailable on this host");
        } else {
            auto permRes = perms->requestPermissions();
            if (!permRes.isOk()) {
                KMS_LOG_WARN("Platform permission probe: " + permRes.error());
            }
        }
    }
    m_loopThread = std::make_unique<std::thread>(&AgentConnectionManager::stateMachineLoop, this);
    KMS_LOG_INFO("Agent Connection Lifecycle Manager started.");
    // Phase 9: run the fail-secure watchdog while connected so a dropped
    // server (>15s) re-affirms exam locks instead of silently unlocking.
    AgentPolicyWatchdog::instance().start();
}


void AgentConnectionManager::stop() {
    if (!m_running) return;

    m_running = false;
    // Phase 9: release any held remote-input keys/buttons FIRST so a
    // shutdown mid-takeover cannot leave a key pinned down.
    try {
        auto input = platform::PlatformFactory::createRemoteInput();
        if (input) { (void)input->resetInputState(); }
    } catch (...) {}
    // Restore normal workstation state (clears curtain/clipboard/app rules).
    try {
        AgentPolicyWatchdog::instance().stop();
    } catch (...) {}
    if (m_heartbeatService) {
        m_heartbeatService->stop();
    }
    m_uploadRunning = false;
    m_frameQueueCv.notify_all();
    if (m_uploadThread.joinable()) {
        m_uploadThread.join();
    }
    if (m_directStreamStarted.exchange(false)) {
        m_directStream.stop();
    }
    {
        std::lock_guard<std::mutex> lock(m_frameQueueMutex);
        m_frameQueue.clear();
    }
    if (m_loopThread && m_loopThread->joinable()) {
        m_loopThread->join();
    }
    m_loopThread.reset();
    setState(AgentConnectionState::Disconnected);
    KMS_LOG_INFO("Agent Connection Lifecycle Manager stopped.");
}

void AgentConnectionManager::triggerReconnect() {
    KMS_LOG_WARN("Network interface changed or connection dropped - triggering auto-reconnect.");
    setState(AgentConnectionState::Reconnecting);
}

void AgentConnectionManager::setState(AgentConnectionState newState) {
    if (m_state != newState) {
        m_state = newState;
        std::string stateStr(agentStateToString(newState));
        KMS_LOG_INFO("Agent state -> [" + stateStr + "]");
    }
}

void AgentConnectionManager::stateMachineLoop() {
    while (m_running) {
        switch (m_state.load()) {
            case AgentConnectionState::Discovering: {
                m_discoveryService.startDiscovery();
                auto servers = m_discoveryService.getDiscoveredServers();
                if (!m_running) break;
                if (!servers.empty()) {
                    {
                        std::lock_guard<std::mutex> lock(m_serverMutex);
                        m_activeServer = servers.front();
                    }
                    KMS_LOG_INFO("Discovered KMS Server at " + servers.front().ipAddress + ":" + std::to_string(servers.front().port));
                    m_discoveryService.stopDiscovery();
                    setState(AgentConnectionState::Connecting);
                } else {
                    m_discoveryService.stopDiscovery();
                    std::this_thread::sleep_for(std::chrono::milliseconds(m_backoffMs));
                    m_backoffMs = nextBackoffWithJitter(m_backoffMs);
                }
                break;
            }

            case AgentConnectionState::Connecting: {
                core::DiscoveredServer activeServer;
                {
                    std::lock_guard<std::mutex> lock(m_serverMutex);
                    activeServer = m_activeServer;
                }
                if (activeServer.ipAddress.empty()) {
                    setState(AgentConnectionState::Discovering);
                    break;
                }
                // Verify socket connection to server
                auto testResp = sendHttpRequest(activeServer.ipAddress, activeServer.port, "/api/v1/health", nullptr, 0, "application/json", "", "GET", activeServer.isSecure, activeServer.hostname);
                // Any valid HTTP response confirms socket connectivity to server
                if (testResp.statusCode > 0) {
                    setState(AgentConnectionState::Authenticating);
                } else {
                    KMS_LOG_WARN("Could not connect to KMS Server at " + activeServer.ipAddress + ":" + std::to_string(activeServer.port) + ", retrying...");
                    setState(AgentConnectionState::Reconnecting);
                }
                break;
            }

            case AgentConnectionState::Authenticating: {
                core::DiscoveredServer activeServer;
                {
                    std::lock_guard<std::mutex> lock(m_serverMutex);
                    activeServer = m_activeServer;
                }
                // Fail registration early when no system-info backend exists
                // instead of registering an empty/anonymous identity.
                {
                    auto sysProbe = platform::PlatformFactory::createSystemInfo();
                    if (!sysProbe) {
                        KMS_LOG_ERROR("Registration aborted: PlatformFactory::createSystemInfo() returned null - cannot build device identity");
                        setState(AgentConnectionState::Reconnecting);
                        break;
                    }
                }
                auto regPayload = m_registrationService.createRegistrationPayload();
                std::string body = regPayload.serialize();
                std::string existingToken;
                {
                    std::lock_guard<std::mutex> lock(m_authMutex);
                    existingToken = m_deviceAuthToken;
                }
                auto resp = sendHttpRequest(activeServer.ipAddress, activeServer.port, "/api/v1/devices/register", body.data(), body.size(), "application/json", existingToken, "POST", activeServer.isSecure, activeServer.hostname);

                if (!m_running) break;

                if (resp.statusCode >= 200 && resp.statusCode < 300) {
                    try {
                        auto respVal = core::json::Value::parse(resp.body);
                        if (respVal.hasKey("authToken") && respVal["authToken"].isString()) {
                            std::lock_guard<std::mutex> lock(m_authMutex);
                            m_deviceAuthToken = respVal["authToken"].asString();
                            auto credStore = platform::PlatformFactory::createCredentialStore();
                            if (credStore) {
                                (void)credStore->storeSecret("agent_auth_token", m_deviceAuthToken);
                            }
                        }

                        // Adopt the server's canonical device ID when the record
                        // was merged (pre-provisioned/MAC-matched with another UUID).
                        // Guarded by m_deviceIdMutex: the frame-upload thread
                        // copies the ID under the same lock.
                        if (respVal.hasKey("deviceId") && respVal["deviceId"].isString()) {
                            std::lock_guard<std::mutex> lock(m_deviceIdMutex);
                            m_registrationService.updateDeviceId(respVal["deviceId"].asString());
                        }
                    } catch (...) {}

                    KMS_LOG_INFO("Device registered successfully with KMS Server: " + regPayload["hostname"].asString());
                    setState(AgentConnectionState::Online);
                    m_backoffMs = 1000;
                    m_heartbeatService->start(core::constants::HEARTBEAT_INTERVAL_SECONDS);

                    // Direct LAN stream server: consoles connect straight to this agent.
                    ensureDirectStreamRunning();

                    // Automatically start HD screen capture pipeline on agent connection
                    core::LabSessionPolicy activePolicy{};
                    activePolicy.screenMonitoringEnabled = true;
                    AgentPolicyWatchdog::instance().applyPolicy(activePolicy);
                } else {
                    KMS_LOG_WARN("KMS Server registration failed [HTTP " + std::to_string(resp.statusCode) + "]: " + (resp.body.empty() ? "(empty response)" : resp.body) + ", retrying in " + std::to_string(m_backoffMs) + "ms");
                    setState(AgentConnectionState::Reconnecting);
                }
                break;
            }

            case AgentConnectionState::Online:
            case AgentConnectionState::Registered: {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                break;
            }

            case AgentConnectionState::Reconnecting: {
                if (m_heartbeatService) {
                    m_heartbeatService->stop();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(m_backoffMs));
                m_backoffMs = nextBackoffWithJitter(m_backoffMs);
                {
                    std::lock_guard<std::mutex> lock(m_serverMutex);
                    if (!m_activeServer.ipAddress.empty()) {
                        setState(AgentConnectionState::Connecting);
                    } else {
                        setState(AgentConnectionState::Discovering);
                    }
                }
                break;
            }

            case AgentConnectionState::Disconnected:
            case AgentConnectionState::Error:
            default: {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                break;
            }
        }
    }
}

} // namespace kms::agent::services
