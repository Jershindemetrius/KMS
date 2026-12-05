#pragma once

#include "platform/interface/PlatformFactory.hpp"
#include "core/sessions/SessionState.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <memory>

namespace kms::agent::services {

class AgentPolicyWatchdog {
public:
    static AgentPolicyWatchdog& instance();

    void start();
    void stop();

    // Policy lifecycle
    void applyPolicy(const core::LabSessionPolicy& policy);
    void resetToDefaultState();

    // Heartbeat notification from network layer
    void recordServerHeartbeat();

    using FrameHandler = std::function<void(const platform::CapturedFrame&)>;
    void setFrameHandler(FrameHandler handler);

    [[nodiscard]] bool isPolicyActive() const noexcept;
    // Returns a snapshot copy: the reference form would dangle past the
    // mutex release, racing with applyPolicy on the heartbeat thread.
    [[nodiscard]] core::LabSessionPolicy getCurrentPolicy() const;

private:
    AgentPolicyWatchdog();
    ~AgentPolicyWatchdog();

    void watchdogLoop();

    // Snapshot of the last applied policy (for field-preserving merges).
    [[nodiscard]] core::LabSessionPolicy currentPolicy() const;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_policyActive{false};
    bool m_failSecureLogged{false};
    bool m_restrictionReleasedLogged{false};
    bool m_restrictionsWereReleased{false};
    std::chrono::steady_clock::time_point m_lastServerContact;
    core::LabSessionPolicy m_currentPolicy;
    mutable std::mutex m_mutex;

    std::thread m_watchdogThread;

    std::unique_ptr<platform::IScreenCapture> m_screenCapture;
    std::unique_ptr<platform::IRemoteInput> m_remoteInput;
    std::unique_ptr<platform::IClipboardControl> m_clipboardControl;
    std::unique_ptr<platform::IAppRestriction> m_appRestriction;
    std::unique_ptr<platform::ISessionManager> m_sessionManager;
    std::unique_ptr<platform::IProcessManager> m_processManager;
    mutable std::mutex m_frameMutex;
    FrameHandler m_frameHandler;
};

} // namespace kms::agent::services
