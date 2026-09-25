#include "AgentConnectionManager.hpp"
#include "AgentPolicyWatchdog.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <chrono>
#include <algorithm>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
using socket_t = SOCKET;
#define INVALID_SOCK INVALID_SOCKET
#define CLOSE_SOCK closesocket
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
using socket_t = int;
#define INVALID_SOCK (-1)
#define CLOSE_SOCK close
#endif

namespace kms::agent::services {

static bool sendHttpRequest(const std::string& host, uint16_t port, const std::string& path, const void* data, size_t dataLen, const std::string& contentType) {
#ifdef _WIN32
    WSADATA wsaData;
    (void)WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif
    std::string ip = host.empty() || host == "localhost" ? "127.0.0.1" : host;
    socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCK) return false;

#ifdef _WIN32
    DWORD timeout = 1500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
    struct timeval tv{1, 500000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);

    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CLOSE_SOCK(s);
        return false;
    }

    std::ostringstream oss;
    oss << "POST " << path << " HTTP/1.1\r\n"
        << "Host: " << ip << ":" << port << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << dataLen << "\r\n"
        << "Connection: close\r\n\r\n";
    std::string headers = oss.str();

    send(s, headers.data(), static_cast<int>(headers.size()), 0);
    if (data && dataLen > 0) {
        send(s, static_cast<const char*>(data), static_cast<int>(dataLen), 0);
    }

    char buf[512];
    (void)recv(s, buf, sizeof(buf), 0);
    CLOSE_SOCK(s);
    return true;
}

AgentConnectionManager::AgentConnectionManager() {
    auto& info = const_cast<core::DeviceInfo&>(m_registrationService.getDeviceInfo());
    m_heartbeatService = std::make_unique<AgentHeartbeatService>(info);

    m_heartbeatService->setSender([this](const core::json::Value& pingData) {
        if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
            return false;
        }
        std::string jsonStr = pingData.serialize();
        bool ok = sendHttpRequest(m_activeServer.ipAddress, m_activeServer.port, "/api/v1/devices/heartbeat", jsonStr.data(), jsonStr.size(), "application/json");
        if (ok) {
            KMS_LOG_DEBUG("Heartbeat ping sent over HTTP to KMS Master at " + m_activeServer.ipAddress + ":" + std::to_string(m_activeServer.port));
        }
        return ok;
    });

    // Wire frame transmission from watchdog capture pipeline to KMS Server
    AgentPolicyWatchdog::instance().setFrameHandler([this](const platform::CapturedFrame& frame) {
        if (m_state != AgentConnectionState::Online && m_state != AgentConnectionState::Registered) {
            return;
        }
        std::string path = "/api/v1/devices/" + m_registrationService.getDeviceInfo().deviceId + "/screen";
        sendHttpRequest(m_activeServer.ipAddress, m_activeServer.port, path, frame.buffer.data(), frame.buffer.size(), "application/octet-stream");
    });
}

AgentConnectionManager::~AgentConnectionManager() {
    stop();
}

void AgentConnectionManager::start() {
    if (m_running) return;

    m_running = true;
    setState(AgentConnectionState::Discovering);
    m_loopThread = std::make_unique<std::thread>(&AgentConnectionManager::stateMachineLoop, this);
    KMS_LOG_INFO("Agent Connection Lifecycle Manager started.");
}

void AgentConnectionManager::stop() {
    if (!m_running) return;

    m_running = false;
    if (m_heartbeatService) {
        m_heartbeatService->stop();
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
                    m_activeServer = servers.front();
                    KMS_LOG_INFO("Discovered KMS Server at " + m_activeServer.ipAddress + ":" + std::to_string(m_activeServer.port));
                    setState(AgentConnectionState::Connecting);
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(m_backoffMs));
                    m_backoffMs = std::min(m_backoffMs * 2, core::constants::RECONNECT_MAX_DELAY_MS);
                }
                break;
            }

            case AgentConnectionState::Connecting: {
                setState(AgentConnectionState::Authenticating);
                break;
            }

            case AgentConnectionState::Authenticating: {
                auto regPayload = m_registrationService.createRegistrationPayload();
                std::string body = regPayload.serialize();
                bool ok = sendHttpRequest(m_activeServer.ipAddress, m_activeServer.port, "/api/v1/devices/register", body.data(), body.size(), "application/json");

                if (!m_running) break;

                if (ok) {
                    KMS_LOG_INFO("Device registered successfully with KMS Server: " + regPayload["hostname"].asString());
                    setState(AgentConnectionState::Online);
                    m_backoffMs = 1000;
                    m_heartbeatService->start(core::constants::HEARTBEAT_INTERVAL_SECONDS);

                    // Automatically start HD screen capture pipeline on agent connection
                    core::LabSessionPolicy activePolicy{};
                    activePolicy.screenMonitoringEnabled = true;
                    AgentPolicyWatchdog::instance().applyPolicy(activePolicy);
                } else {
                    KMS_LOG_WARN("Could not reach KMS Server at " + m_activeServer.ipAddress + ":" + std::to_string(m_activeServer.port) + ", retrying in " + std::to_string(m_backoffMs) + "ms");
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
                m_backoffMs = std::min(m_backoffMs * 2, core::constants::RECONNECT_MAX_DELAY_MS);
                setState(AgentConnectionState::Discovering);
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
