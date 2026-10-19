#include "AgentPolicyWatchdog.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"

namespace kms::agent::services {

AgentPolicyWatchdog& AgentPolicyWatchdog::instance() {
    static AgentPolicyWatchdog inst;
    return inst;
}

AgentPolicyWatchdog::AgentPolicyWatchdog()
    : m_lastServerContact(std::chrono::steady_clock::now())
{
    m_screenCapture = platform::PlatformFactory::createScreenCapture();
    m_remoteInput = platform::PlatformFactory::createRemoteInput();
    m_clipboardControl = platform::PlatformFactory::createClipboardControl();
    m_appRestriction = platform::PlatformFactory::createAppRestriction();
    m_sessionManager = platform::PlatformFactory::createSessionManager();
    m_processManager = platform::PlatformFactory::createProcessManager();
    if (!m_processManager) {
        // Process termination stays with the AppRestriction worker; the
        // manager handle is kept only for future direct enforcement.
        KMS_LOG_WARN("AgentPolicyWatchdog: PlatformFactory::createProcessManager() returned null - blocked-app termination relies on AppRestriction worker");
    }

    if (m_screenCapture) {
        m_screenCapture->onFrameAvailable([this](const platform::CapturedFrame& frame) {
            FrameHandler handlerCopy;
            {
                std::lock_guard<std::mutex> lock(m_frameMutex);
                handlerCopy = m_frameHandler;
            }
            if (handlerCopy) {
                handlerCopy(frame);
            }
        });
    }
}

void AgentPolicyWatchdog::setFrameHandler(FrameHandler handler) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    m_frameHandler = std::move(handler);
}

AgentPolicyWatchdog::~AgentPolicyWatchdog() {
    stop();
    resetToDefaultState();
}

void AgentPolicyWatchdog::start() {
    if (m_running) return;

    m_running = true;
    m_lastServerContact = std::chrono::steady_clock::now();
    m_watchdogThread = std::thread(&AgentPolicyWatchdog::watchdogLoop, this);
    core::Logger::instance().info("Fail-safe Policy Restoration Watchdog started.");
}

void AgentPolicyWatchdog::stop() {
    if (!m_running) return;

    m_running = false;
    // Detach the capture callback first so no new frames can reference this
    // object while workers shut down (prevents callback-after-destruction).
    if (m_screenCapture) m_screenCapture->onFrameAvailable(nullptr);
    if (m_watchdogThread.joinable()) {
        m_watchdogThread.join();
    }

    resetToDefaultState();
    core::Logger::instance().info("Fail-safe Policy Restoration Watchdog stopped.");
}

void AgentPolicyWatchdog::recordServerHeartbeat() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastServerContact = std::chrono::steady_clock::now();
    m_failSecureLogged = false;
}

void AgentPolicyWatchdog::applyPolicy(const core::LabSessionPolicy& policy) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_policyActive = true;
    m_currentPolicy = policy;

    // 1. Screen Monitoring Pipeline
    if (m_screenCapture) {
        if (policy.screenMonitoringEnabled) {
            // Phase 9: clamp fps/dimensions (server may send legacy values).
            int fps = policy.screenMonitoringFps > 0 ? policy.screenMonitoringFps : core::constants::GRID_FPS_DEFAULT;
            if (fps < 1) fps = 1;
            if (fps > 30) fps = 30;
            int width = policy.screenMonitoringWidth > 0 ? policy.screenMonitoringWidth : core::constants::GRID_THUMBNAIL_WIDTH;
            if (width < 160) width = 160;
            if (width > 1920) width = 1920;
            int height = policy.screenMonitoringHeight > 0 ? policy.screenMonitoringHeight : core::constants::GRID_THUMBNAIL_HEIGHT;
            if (height < 144) height = 144;
            if (height > 1080) height = 1080;
            auto capRes = m_screenCapture->startCapture(fps, width, height);
            if (!capRes.isOk()) {
                KMS_LOG_WARN("Failed to start screen capture: " + capRes.error());
            }
        } else {
            m_screenCapture->stopCapture();
        }
    }

    // 2. Clipboard Policy
    if (m_clipboardControl) {
        if (policy.clipboardAccess == core::PolicyPermission::Deny) {
            (void)m_clipboardControl->lockClipboard();
        } else {
            (void)m_clipboardControl->unlockClipboard();
        }
    }

    // 3. Application Lockdown Policy
    if (m_appRestriction) {
        if (policy.appSwitching == core::PolicyPermission::Deny || !policy.blockedProcessNames.empty() || !policy.allowedProcessNames.empty()) {
            (void)m_appRestriction->applyRestrictions(
                policy.blockedProcessNames,
                policy.allowedProcessNames,
                policy.appSwitching == core::PolicyPermission::Deny
            );
        } else {
            (void)m_appRestriction->clearRestrictions();
        }
    }

    // 4. Screen Lock Policy: lock workstation only when faculty/policy explicitly enables it (Allow).
    // Default / normal state is Deny (unlocked).
    if (m_sessionManager) {
        if (policy.screenLock == core::PolicyPermission::Allow) {
            auto lockRes = m_sessionManager->lockScreen("Workstation locked by active lab policy");
            if (!lockRes.isOk()) {
                KMS_LOG_WARN("Failed to enforce screenLock policy: " + lockRes.error());
            }
        } else {
            (void)m_sessionManager->unlockScreen();
        }
    }

    core::Logger::instance().info("Applied active lab session policy to local workstation.");
}

core::LabSessionPolicy AgentPolicyWatchdog::currentPolicy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_currentPolicy;
}

core::LabSessionPolicy AgentPolicyWatchdog::getCurrentPolicy() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_currentPolicy;
}

void AgentPolicyWatchdog::resetToDefaultState() {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Phase 9: always restore (idempotent). The old early-return skipped
    // cleanup when direct heartbeat commands (lock/clipboard) bypassed
    // applyPolicy, leaving residual curtains/locks after session end.
    m_policyActive = false;

    // Safe zero-residual restoration
    if (m_screenCapture) m_screenCapture->stopCapture();
    if (m_clipboardControl) (void)m_clipboardControl->unlockClipboard();
    if (m_appRestriction) (void)m_appRestriction->clearRestrictions();
    if (m_sessionManager) (void)m_sessionManager->unlockScreen();
    // Phase 9: release held remote-input keys/buttons so a failed or
    // interrupted takeover cannot pin input down.
    if (m_remoteInput) (void)m_remoteInput->resetInputState();

    core::Logger::instance().info("Restored workstation to normal default state (Zero residual policy lock).");
}

bool AgentPolicyWatchdog::isPolicyActive() const noexcept {
    return m_policyActive;
}

void AgentPolicyWatchdog::watchdogLoop() {
    using namespace std::chrono_literals;

    while (m_running) {
        std::this_thread::sleep_for(1s);

        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_policyActive) {
            auto elapsed = std::chrono::steady_clock::now() - m_lastServerContact;
            // If disconnected for > 15 seconds, enter fail-secure state: maintain restrictions
            if (elapsed > 15s) {
                if (!m_failSecureLogged) {
                    core::Logger::instance().warn("Server heartbeat timeout (>15s) - maintaining fail-secure active restriction state.");
                    m_failSecureLogged = true;
                }
                // Snapshot under lock, re-affirm outside it: lockScreen can
                // block on the OS, and holding m_mutex across it starves
                // recordServerHeartbeat/applyPolicy into false timeouts.
                core::LabSessionPolicy policyCopy = m_currentPolicy;
                lock.unlock();
                // Re-affirm the full restriction set, not just the screen
                // lock, so clipboard/app rules cannot decay while offline.
                if (policyCopy.screenLock == core::PolicyPermission::Allow && m_sessionManager) {
                    (void)m_sessionManager->lockScreen("Exam in progress - workstation locked in fail-secure mode");
                }
                if (policyCopy.clipboardAccess == core::PolicyPermission::Deny && m_clipboardControl) {
                    (void)m_clipboardControl->lockClipboard();
                }
                if ((policyCopy.appSwitching == core::PolicyPermission::Deny ||
                     !policyCopy.blockedProcessNames.empty() ||
                     !policyCopy.allowedProcessNames.empty()) && m_appRestriction) {
                    (void)m_appRestriction->applyRestrictions(
                        policyCopy.blockedProcessNames,
                        policyCopy.allowedProcessNames,
                        policyCopy.appSwitching == core::PolicyPermission::Deny);
                }
                lock.lock();
            } else {
                m_failSecureLogged = false;
            }
        }
    }
}

} // namespace kms::agent::services
