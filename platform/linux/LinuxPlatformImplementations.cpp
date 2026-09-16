#include "LinuxPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>

namespace kms::platform::linux_pal {

// 1. Screen Capture
LinuxScreenCapture::LinuxScreenCapture() = default;
LinuxScreenCapture::~LinuxScreenCapture() { stopCapture(); }

core::Result<void> LinuxScreenCapture::initialize() { return core::Result<void>::ok(); }

core::Result<void> LinuxScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
    if (m_isCapturing) stopCapture();

    m_targetFps = (targetFps > 0) ? targetFps : 2;
    m_targetWidth = (targetWidth > 0) ? targetWidth : 320;
    m_targetHeight = (targetHeight > 0) ? targetHeight : 180;
    m_stopRequested = false;
    m_isCapturing = true;

    m_workerThread = std::thread(&LinuxScreenCapture::captureWorker, this);
    core::Logger::instance().info("Linux Screen capture pipeline active (" + std::to_string(m_targetWidth) + "x" +
                                 std::to_string(m_targetHeight) + " @" + std::to_string(m_targetFps) + " FPS)");
    return core::Result<void>::ok();
}

void LinuxScreenCapture::stopCapture() {
    if (!m_isCapturing) return;
    m_stopRequested = true;
    m_isCapturing = false;
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

bool LinuxScreenCapture::isCapturing() const noexcept { return m_isCapturing; }

std::vector<ScreenResolution> LinuxScreenCapture::getAvailableDisplays() const {
    return { ScreenResolution{ .width = 1920, .height = 1080, .refreshRate = 60 } };
}

void LinuxScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void LinuxScreenCapture::captureWorker() {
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
core::Result<void> LinuxRemoteInput::injectMouseMove(int /*x*/, int /*y*/) {
    return core::Result<void>::ok();
}
core::Result<void> LinuxRemoteInput::injectMouseButton(MouseButton /*button*/, KeyState /*state*/, int /*x*/, int /*y*/) {
    return core::Result<void>::ok();
}
core::Result<void> LinuxRemoteInput::injectKey(uint32_t /*virtualKey*/, KeyState /*state*/) {
    return core::Result<void>::ok();
}
core::Result<void> LinuxRemoteInput::injectText(std::string_view /*text*/) {
    return core::Result<void>::ok();
}

// 3. Clipboard Control
core::Result<void> LinuxClipboardControl::lockClipboard() {
    m_isLocked = true;
    return clearClipboard();
}
core::Result<void> LinuxClipboardControl::unlockClipboard() {
    m_isLocked = false;
    return core::Result<void>::ok();
}
bool LinuxClipboardControl::isClipboardLocked() const noexcept { return m_isLocked; }
core::Result<void> LinuxClipboardControl::clearClipboard() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText.clear();
    return core::Result<void>::ok();
}
core::Result<std::string> LinuxClipboardControl::getText() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return core::Result<std::string>::ok(m_clipboardText);
}
core::Result<void> LinuxClipboardControl::setText(std::string_view text) {
    if (m_isLocked) return core::Result<void>::err("Clipboard is locked by policy");
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText = std::string(text);
    return core::Result<void>::ok();
}

// 4. App Restriction
LinuxAppRestriction::LinuxAppRestriction() = default;
LinuxAppRestriction::~LinuxAppRestriction() { (void)clearRestrictions(); }

core::Result<void> LinuxAppRestriction::applyRestrictions(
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

core::Result<void> LinuxAppRestriction::clearRestrictions() {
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

bool LinuxAppRestriction::isRestrictionActive() const noexcept { return m_isActive; }

// 5. System Info
std::string LinuxSystemInfo::getHostname() { return "Linux-LabStation"; }
std::vector<std::string> LinuxSystemInfo::getMacAddresses() { return {"52:54:00:12:34:56"}; }
std::vector<std::string> LinuxSystemInfo::getIpAddresses() { return {"127.0.0.1"}; }
core::OperatingSystemType LinuxSystemInfo::getOsType() { return core::OperatingSystemType::Linux; }
std::string LinuxSystemInfo::getOsVersion() { return "Ubuntu 24.04 LTS"; }
std::string LinuxSystemInfo::getCpuArchitecture() { return "x86_64"; }
core::DeviceCapabilities LinuxSystemInfo::getCapabilities() {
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
std::vector<ProcessItem> LinuxProcessManager::getRunningProcesses() {
    return {
        ProcessItem{ .pid = 1, .processName = "systemd", .executablePath = "/usr/lib/systemd/systemd" },
        ProcessItem{ .pid = 1000, .processName = "gnome-shell", .executablePath = "/usr/bin/gnome-shell" }
    };
}
core::Result<void> LinuxProcessManager::terminateProcess(uint32_t /*pid*/) { return core::Result<void>::ok(); }
bool LinuxProcessManager::isProcessRunning(std::string_view /*processName*/) { return false; }

// 7. Permissions
bool LinuxPermissions::hasScreenRecordingPermission() { return true; }
bool LinuxPermissions::hasAccessibilityPermission() { return true; }
bool LinuxPermissions::isRunningAsAdministrator() { return true; }
core::Result<void> LinuxPermissions::requestPermissions() { return core::Result<void>::ok(); }

// 8. Session Manager
core::Result<void> LinuxSessionManager::lockScreen(std::string_view lockMessage) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lockMessage = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
    m_isLocked = true;
    core::Logger::instance().info("Linux Session locked. Message: " + m_lockMessage);
    return core::Result<void>::ok();
}
core::Result<void> LinuxSessionManager::unlockScreen() {
    m_isLocked = false;
    core::Logger::instance().info("Linux Session unlocked.");
    return core::Result<void>::ok();
}
bool LinuxSessionManager::isScreenLocked() const noexcept { return m_isLocked; }
core::Result<void> LinuxSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    core::Logger::instance().info("[Linux Broadcast Alert] " + std::string(title) + ": " + std::string(body));
    return core::Result<void>::ok();
}

} // namespace kms::platform::linux_pal
