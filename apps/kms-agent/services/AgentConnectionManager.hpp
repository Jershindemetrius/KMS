#pragma once

#include "AgentDiscoveryService.hpp"
#include "AgentRegistrationService.hpp"
#include "AgentHeartbeatService.hpp"
#include "core/common/Result.hpp"
#include "core/networking/DirectScreenStream.hpp"
#include "platform/interface/IScreenCapture.hpp"
#include <string>
#include <atomic>
#include <memory>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <set>

namespace kms::agent::services {

enum class AgentConnectionState {
    Disconnected,
    Discovering,
    Connecting,
    Authenticating,
    Registered,
    Online,
    Reconnecting,
    Error
};

[[nodiscard]] constexpr std::string_view agentStateToString(AgentConnectionState s) noexcept {
    switch (s) {
        case AgentConnectionState::Disconnected: return "DISCONNECTED";
        case AgentConnectionState::Discovering: return "DISCOVERING";
        case AgentConnectionState::Connecting: return "CONNECTING";
        case AgentConnectionState::Authenticating: return "AUTHENTICATING";
        case AgentConnectionState::Registered: return "REGISTERED";
        case AgentConnectionState::Online: return "ONLINE";
        case AgentConnectionState::Reconnecting: return "RECONNECTING";
        case AgentConnectionState::Error: return "ERROR";
        default: return "UNKNOWN";
    }
}

class AgentConnectionManager {
public:
    AgentConnectionManager();
    ~AgentConnectionManager();

    void setServerEndpoint(const std::string& host, uint16_t port, bool isSecure = false);
    void setCustomStation(const std::string& station) { m_registrationService.setCustomHostname(station); }
    void start();
    void stop();
    void triggerReconnect();

    [[nodiscard]] AgentConnectionState getState() const noexcept { return m_state; }
    [[nodiscard]] bool isConnected() const noexcept { return m_state == AgentConnectionState::Online || m_state == AgentConnectionState::Registered; }
    [[nodiscard]] const core::DeviceInfo& getDeviceInfo() const noexcept { return m_registrationService.getDeviceInfo(); }

private:
    void stateMachineLoop();
    void setState(AgentConnectionState newState);
    void frameUploadLoop();
    void enqueueFrameForUpload(const platform::CapturedFrame& frame);

    std::atomic<bool> m_running{false};
    std::atomic<AgentConnectionState> m_state{AgentConnectionState::Disconnected};
    AgentDiscoveryService m_discoveryService;
    AgentRegistrationService m_registrationService;
    std::unique_ptr<AgentHeartbeatService> m_heartbeatService;
    std::unique_ptr<std::thread> m_loopThread;

    std::mutex m_authMutex;
    std::string m_deviceAuthToken;

    // Consecutive non-401 heartbeat failures; reconnect after threshold.
    std::atomic<int> m_heartbeatFailures{0};

    // Serializes deviceId adoption (Authenticating) vs frame-upload reads.
    // RegistrationService itself holds the string; this mutex makes the two
    // AgentConnectionManager call sites mutually exclusive.
    mutable std::mutex m_deviceIdMutex;

    // Screen-upload offload: capture callback only enqueues (drop-oldest
    // when >2 pending); a background thread performs the blocking POST.
    std::mutex m_frameQueueMutex;
    std::condition_variable m_frameQueueCv;
    std::deque<platform::CapturedFrame> m_frameQueue;
    std::thread m_uploadThread;
    std::atomic<bool> m_uploadRunning{false};

    int m_backoffMs{1000};
    mutable std::mutex m_serverMutex;
    core::DiscoveredServer m_activeServer;

    // Direct peer-to-peer LAN screen stream (console connects straight to the
    // agent; frames never traverse the central server).
    core::networking::DirectScreenStreamServer m_directStream;
    std::atomic<bool> m_directStreamStarted{false};
    void ensureDirectStreamRunning();

    // Phase 9: idempotency — ignore duplicate commandId deliveries after
    // retries/reconnects. Bounded LRU-ish set (cap 1000, clear-oldest-half).
    mutable std::mutex m_seenCmdMutex;
    std::set<std::string> m_seenCommandIds;
    std::deque<std::string> m_seenCommandOrder;
    bool haveSeenCommand(const std::string& id) const;
    void markCommandSeen(const std::string& id);
    void reportCommandOutcome(const std::string& deviceId, const std::string& token,
                              const core::DiscoveredServer& server,
                              const std::string& commandId, const std::string& status,
                              const std::string& detail);
};

} // namespace kms::agent::services
