#include "AgentPolicyWatchdog.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include "platform/interface/IPermissions.hpp"

namespace kms::agent::services {

AgentPolicyWatchdog& AgentPolicyWatchdog::instance() {
    static AgentPolicyWatchdog inst;
    return inst;
}

AgentPolicyWatchdog::AgentPolicyWatchdog()
    : m_lastServerContact(std::chrono::steady_clock::now())
    , m_failSecureLogged(false)
    , m_restrictionReleasedLogged(false)
    , m_restrictionsWereReleased(false)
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
            // Check screen recording permission before attempting to start capture
            auto perms = platform::PlatformFactory::createPermissions();
            if (perms && !perms->hasScreenRecordingPermission()) {
                KMS_LOG_ERROR("Screen recording permission not granted. On Windows: run as Administrator with desktop access. On macOS: grant Screen Recording in System Settings > Privacy & Security. On Linux: ensure X11 display is available (Wayland requires PipeWire portal). Screen capture disabled.");
            } else {
                // Focus mode: use focus dimensions/fps if enabled; otherwise use grid settings
                int fps = 0, width = 0, height = 0;
                if (policy.focusModeEnabled) {
                    fps = policy.focusFps > 0 ? policy.focusFps : core::constants::FOCUS_FPS_DEFAULT;
                    width = policy.focusWidth > 0 ? policy.focusWidth : core::constants::FOCUS_WIDTH_DEFAULT;
                    height = policy.focusHeight > 0 ? policy.focusHeight : core::constants::FOCUS_HEIGHT_DEFAULT;
                    KMS_LOG_INFO("Focus mode enabled: capturing at " + std::to_string(width) + "x" + std::to_string(height) + " @" + std::to_string(fps) + " fps");
                } else {
                    fps = policy.screenMonitoringFps > 0 ? policy.screenMonitoringFps : core::constants::GRID_FPS_DEFAULT;
                    width = policy.screenMonitoringWidth > 0 ? policy.screenMonitoringWidth : core::constants::GRID_THUMBNAIL_WIDTH;
                    height = policy.screenMonitoringHeight > 0 ? policy.screenMonitoringHeight : core::constants::GRID_THUMBNAIL_HEIGHT;
                }
                if (fps < 1) fps = 1;
                if (fps > core::constants::FOCUS_FPS_MAX) fps = core::constants::FOCUS_FPS_MAX;
                if (width < 160) width = 160;
                if (width > core::constants::FOCUS_WIDTH_MAX) width = core::constants::FOCUS_WIDTH_MAX;
                if (height < 144) height = 144;
                if (height > core::constants::FOCUS_HEIGHT_MAX) height = core::constants::FOCUS_HEIGHT_MAX;
                auto capRes = m_screenCapture->startCapture(fps, width, height);
                if (!capRes.isOk()) {
                    KMS_LOG_WARN("Failed to start screen capture: " + capRes.error());
                }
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
    m_failSecureLogged = false;
    m_restrictionReleasedLogged = false;
    m_restrictionsWereReleased = false;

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
            
            // Get configurable restriction release timeout (default 60s)
            int releaseTimeoutSec = core::constants::getRestrictionReleaseTimeoutSec();
            auto releaseTimeout = std::chrono::seconds(releaseTimeoutSec);
            
            if (elapsed > releaseTimeout) {
                // Server unreachable for longer than timeout: release ALL restrictions
                if (!m_restrictionReleasedLogged) {
                    core::Logger::instance().warn(
                        "Server unreachable for " + std::to_string(releaseTimeoutSec) + "s (" +
                        std::to_string(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count()) + "s elapsed) - " +
                        "releasing ALL restrictions (process blocking, keyboard hooks, key grabs). " +
                        "Restrictions will be re-applied automatically when server returns."
                    );
                    m_restrictionReleasedLogged = true;
                }
                
                // Mark that restrictions were released (for re-application when server returns)
                m_restrictionsWereReleased = true;
                
                // Release all restrictions
                if (m_appRestriction) {
                    (void)m_appRestriction->clearRestrictions();
                }
                if (m_clipboardControl) {
                    (void)m_clipboardControl->unlockClipboard();
                }
                if (m_sessionManager) {
                    (void)m_sessionManager->unlockScreen();
                }
                if (m_remoteInput) {
                    (void)m_remoteInput->resetInputState();
                }
                if (m_screenCapture) {
                    m_screenCapture->stopCapture();
                }
            } else if (elapsed > 15s) {
                // Server unreachable for > 15 seconds but less than release timeout:
                // Fall back focus mode to thumbnail settings so the agent does
                // not keep streaming at focus resolution/fps without a server
                // policy. If the focus policy simply disappeared (focusModeEnabled
                // false), applyPolicy already switched to grid settings; this
                // branch handles the silent server-loss case.
                if (m_currentPolicy.focusModeEnabled && m_screenCapture) {
                    m_screenCapture->stopCapture();
                    int fps = core::constants::GRID_FPS_DEFAULT;
                    int width = core::constants::GRID_THUMBNAIL_WIDTH;
                    int height = core::constants::GRID_THUMBNAIL_HEIGHT;
                    auto capRes = m_screenCapture->startCapture(fps, width, height);
                    if (!capRes.isOk()) {
                        KMS_LOG_WARN("Failed to restart screen capture at thumbnail settings: " + capRes.error());
                    }
                    m_currentPolicy.focusModeEnabled = false;
                    m_currentPolicy.screenMonitoringFps = fps;
                    m_currentPolicy.screenMonitoringWidth = width;
                    m_currentPolicy.screenMonitoringHeight = height;
                    KMS_LOG_WARN("Focus mode fell back to thumbnail settings due to server heartbeat timeout (>15s).");
                }
                if (!m_failSecureLogged) {
                    core::Logger::instance().warn(
                        std::string("Server heartbeat timeout (>15s) - maintaining active restriction state. ") +
                        "Will release all restrictions if server unreachable for " + std::to_string(releaseTimeoutSec) + "s total."
                    );
                    m_failSecureLogged = true;
                }
            } else {
                // Server is reachable (or recently was)
                m_failSecureLogged = false;
                m_restrictionReleasedLogged = false;
                
                // Re-apply restrictions if they were released and server is back
                if (m_restrictionsWereReleased) {
                    core::Logger::instance().info(
                        "Server connection restored - re-applying active session restrictions."
                    );
                    m_restrictionsWereReleased = false;
                    
                    core::LabSessionPolicy policyCopy = m_currentPolicy;
                    lock.unlock();
                    
                    if (policyCopy.screenLock == core::PolicyPermission::Allow && m_sessionManager) {
                        (void)m_sessionManager->lockScreen("Exam in progress - workstation locked");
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
                }
            }
        }
    }
}

} // namespace kms::agent::services
