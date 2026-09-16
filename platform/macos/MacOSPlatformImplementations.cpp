#include "MacOSPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>

namespace kms::platform::macos {

// 1. Screen Capture
MacOSScreenCapture::MacOSScreenCapture() = default;
MacOSScreenCapture::~MacOSScreenCapture() { stopCapture(); }

core::Result<void> MacOSScreenCapture::initialize() { return core::Result<void>::ok(); }

core::Result<void> MacOSScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
    if (m_isCapturing) stopCapture();

    m_targetFps = (targetFps > 0) ? targetFps : 2;
    m_targetWidth = (targetWidth > 0) ? targetWidth : 320;
    m_targetHeight = (targetHeight > 0) ? targetHeight : 180;
    m_stopRequested = false;
    m_isCapturing = true;

    m_workerThread = std::thread(&MacOSScreenCapture::captureWorker, this);
    core::Logger::instance().info("macOS Screen capture pipeline active (" + std::to_string(m_targetWidth) + "x" +
                                 std::to_string(m_targetHeight) + " @" + std::to_string(m_targetFps) + " FPS)");
    return core::Result<void>::ok();
}

void MacOSScreenCapture::stopCapture() {
    if (!m_isCapturing) return;
    m_stopRequested = true;
    m_isCapturing = false;
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

bool MacOSScreenCapture::isCapturing() const noexcept { return m_isCapturing; }

std::vector<ScreenResolution> MacOSScreenCapture::getAvailableDisplays() const {
    return { ScreenResolution{ .width = 1920, .height = 1080, .refreshRate = 60 } };
}

void MacOSScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void MacOSScreenCapture::captureWorker() {
    using namespace std::chrono;
    auto frameInterval = milliseconds(1000 / m_targetFps);

    while (!m_stopRequested) {
        auto startTime = steady_clock::now();

        CapturedFrame frame;
        frame.width = m_targetWidth;
        frame.height = m_targetHeight;
        frame.stride = m_targetWidth * 4;
        frame.buffer.resize(frame.stride * frame.height, 0);
        frame.timestampMs = static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
        frame.isKeyFrame = true;

        {
            std::lock_guard<std::mutex> lock(m_callbackMutex);
            if (m_callback) {
                m_callback(frame);
            }
        }

        auto elapsed = duration_cast<milliseconds>(steady_clock::now() - startTime);
        if (elapsed < frameInterval) {
            std::this_thread::sleep_for(frameInterval - elapsed);
        }
    }
}

// 2. Remote Input
core::Result<void> MacOSRemoteInput::injectMouseMove(int /*x*/, int /*y*/) {
    return core::Result<void>::ok();
}
core::Result<void> MacOSRemoteInput::injectMouseButton(MouseButton /*button*/, KeyState /*state*/, int /*x*/, int /*y*/) {
    return core::Result<void>::ok();
}
core::Result<void> MacOSRemoteInput::injectKey(uint32_t /*virtualKey*/, KeyState /*state*/) {
    return core::Result<void>::ok();
}
core::Result<void> MacOSRemoteInput::injectText(std::string_view /*text*/) {
    return core::Result<void>::ok();
}

// 3. Clipboard Control
core::Result<void> MacOSClipboardControl::lockClipboard() {
    m_isLocked = true;
    return clearClipboard();
}
core::Result<void> MacOSClipboardControl::unlockClipboard() {
    m_isLocked = false;
    return core::Result<void>::ok();
}
bool MacOSClipboardControl::isClipboardLocked() const noexcept { return m_isLocked; }
core::Result<void> MacOSClipboardControl::clearClipboard() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText.clear();
    return core::Result<void>::ok();
}
core::Result<std::string> MacOSClipboardControl::getText() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return core::Result<std::string>::ok(m_clipboardText);
}
core::Result<void> MacOSClipboardControl::setText(std::string_view text) {
    if (m_isLocked) return core::Result<void>::err("Clipboard is locked by policy");
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText = std::string(text);
    return core::Result<void>::ok();
}

// 4. App Restriction
MacOSAppRestriction::MacOSAppRestriction() = default;
MacOSAppRestriction::~MacOSAppRestriction() { (void)clearRestrictions(); }

core::Result<void> MacOSAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    (void)clearRestrictions();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps = blockedApps;
    m_allowedApps = allowedApps;
    m_blockAppSwitching = blockAppSwitching;
    m_stopRequested = false;
    m_isActive = true;
    return core::Result<void>::ok();
}

core::Result<void> MacOSAppRestriction::clearRestrictions() {
    if (!m_isActive) return core::Result<void>::ok();
    m_stopRequested = true;
    m_isActive = false;
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps.clear();
    m_allowedApps.clear();
    m_blockAppSwitching = false;
    return core::Result<void>::ok();
}

bool MacOSAppRestriction::isRestrictionActive() const noexcept { return m_isActive; }

// 5. System Info
std::string MacOSSystemInfo::getHostname() { return "macOS-LabStation"; }
std::vector<std::string> MacOSSystemInfo::getMacAddresses() { return {"AC:DE:48:00:11:22"}; }
std::vector<std::string> MacOSSystemInfo::getIpAddresses() { return {"127.0.0.1"}; }
core::OperatingSystemType MacOSSystemInfo::getOsType() { return core::OperatingSystemType::MacOS; }
std::string MacOSSystemInfo::getOsVersion() { return "macOS Sonoma 14.x"; }
std::string MacOSSystemInfo::getCpuArchitecture() { return "ARM64"; }
core::DeviceCapabilities MacOSSystemInfo::getCapabilities() {
    return core::DeviceCapabilities{
        .canCaptureScreen = true,
        .canInjectKeyboard = true,
        .canInjectMouse = true,
        .canLockScreen = true,
        .canRestrictAppSwitching = true,
        .canBlockClipboard = true
    };
}

// 6. Process Manager
std::vector<ProcessItem> MacOSProcessManager::getRunningProcesses() {
    return {
        ProcessItem{ .pid = 1, .processName = "launchd", .executablePath = "/sbin/launchd" },
        ProcessItem{ .pid = 501, .processName = "Finder", .executablePath = "/System/Library/CoreServices/Finder.app" }
    };
}
core::Result<void> MacOSProcessManager::terminateProcess(uint32_t /*pid*/) { return core::Result<void>::ok(); }
bool MacOSProcessManager::isProcessRunning(std::string_view /*processName*/) { return false; }

// 7. Permissions
bool MacOSPermissions::hasScreenRecordingPermission() { return true; }
bool MacOSPermissions::hasAccessibilityPermission() { return true; }
bool MacOSPermissions::isRunningAsAdministrator() { return true; }
core::Result<void> MacOSPermissions::requestPermissions() { return core::Result<void>::ok(); }

// 8. Session Manager
core::Result<void> MacOSSessionManager::lockScreen(std::string_view lockMessage) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lockMessage = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
    m_isLocked = true;
    core::Logger::instance().info("macOS Session locked. Message: " + m_lockMessage);
    return core::Result<void>::ok();
}
core::Result<void> MacOSSessionManager::unlockScreen() {
    m_isLocked = false;
    core::Logger::instance().info("macOS Session unlocked.");
    return core::Result<void>::ok();
}
bool MacOSSessionManager::isScreenLocked() const noexcept { return m_isLocked; }
core::Result<void> MacOSSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    core::Logger::instance().info("[macOS Broadcast Alert] " + std::string(title) + ": " + std::string(body));
    return core::Result<void>::ok();
}

} // namespace kms::platform::macos
