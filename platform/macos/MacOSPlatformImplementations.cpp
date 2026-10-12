#include "MacOSPlatformImplementations.hpp"

#ifndef __APPLE__

namespace kms::platform::macos {

MacOSScreenCapture::MacOSScreenCapture() = default;
MacOSScreenCapture::~MacOSScreenCapture() { stopCapture(); }
core::Result<void> MacOSScreenCapture::initialize() { return core::Result<void>::ok(); }
core::Result<void> MacOSScreenCapture::startCapture(int, int, int) { return core::Result<void>::err("macOS ScreenCapture requires macOS host"); }
void MacOSScreenCapture::stopCapture() {}
bool MacOSScreenCapture::isCapturing() const noexcept { return false; }
std::vector<ScreenResolution> MacOSScreenCapture::getAvailableDisplays() const { return {}; }
void MacOSScreenCapture::onFrameAvailable(FrameCallback) {}
void MacOSScreenCapture::deliverFrame(const uint8_t*, size_t, int, int, int, uint64_t) {}
void MacOSScreenCapture::captureWorker() {}

core::Result<void> MacOSRemoteInput::injectMouseMove(int, int) { return core::Result<void>::err("Unsupported on non-macOS"); }
core::Result<void> MacOSRemoteInput::injectMouseButton(MouseButton, KeyState, int, int) { return core::Result<void>::err("Unsupported on non-macOS"); }
core::Result<void> MacOSRemoteInput::injectKey(uint32_t, KeyState) { return core::Result<void>::err("Unsupported on non-macOS"); }
core::Result<void> MacOSRemoteInput::injectText(std::string_view) { return core::Result<void>::err("Unsupported on non-macOS"); }
core::Result<void> MacOSRemoteInput::injectScroll(int, int, int, int) { return core::Result<void>::err("Unsupported on non-macOS"); }

core::Result<void> MacOSClipboardControl::lockClipboard() { m_isLocked = true; return core::Result<void>::ok(); }
core::Result<void> MacOSClipboardControl::unlockClipboard() { m_isLocked = false; return core::Result<void>::ok(); }
bool MacOSClipboardControl::isClipboardLocked() const noexcept { return m_isLocked.load(); }
core::Result<void> MacOSClipboardControl::clearClipboard() { std::lock_guard<std::mutex> lock(m_mutex); m_clipboardText.clear(); return core::Result<void>::ok(); }
core::Result<std::string> MacOSClipboardControl::getText() { std::lock_guard<std::mutex> lock(m_mutex); return core::Result<std::string>::ok(m_clipboardText); }
core::Result<void> MacOSClipboardControl::setText(std::string_view text) { if (m_isLocked.load()) return core::Result<void>::err("Clipboard is locked by policy"); std::lock_guard<std::mutex> lock(m_mutex); m_clipboardText = std::string(text); return core::Result<void>::ok(); }

MacOSAppRestriction::MacOSAppRestriction() = default;
MacOSAppRestriction::~MacOSAppRestriction() { (void)clearRestrictions(); }
core::Result<void> MacOSAppRestriction::applyRestrictions(const std::vector<std::string>&, const std::vector<std::string>&, bool) { m_isActive = true; return core::Result<void>::ok(); }
core::Result<void> MacOSAppRestriction::clearRestrictions() { m_isActive = false; return core::Result<void>::ok(); }
bool MacOSAppRestriction::isRestrictionActive() const noexcept { return m_isActive.load(); }
void MacOSAppRestriction::monitorWorker() {}

std::string MacOSSystemInfo::getHostname() { return "macOS-workstation"; }
std::vector<std::string> MacOSSystemInfo::getMacAddresses() { return {}; }
std::vector<std::string> MacOSSystemInfo::getIpAddresses() { return {}; }
core::OperatingSystemType MacOSSystemInfo::getOsType() { return core::OperatingSystemType::MacOS; }
std::string MacOSSystemInfo::getOsVersion() { return "macOS 15.0"; }
std::string MacOSSystemInfo::getCpuArchitecture() { return "ARM64"; }
core::DeviceCapabilities MacOSSystemInfo::getCapabilities() {
    core::DeviceCapabilities caps{};
    caps.canCaptureScreen = false;
    caps.canInjectKeyboard = false;
    caps.canInjectMouse = false;
    caps.canRestrictAppSwitching = false;
    caps.canBlockClipboard = false;
    caps.canLockScreen = false;
    caps.canEnumerateProcesses = false;
    caps.canTerminateProcess = false;
    caps.hasAdminPrivileges = false;
    return caps;
}

std::vector<ProcessItem> MacOSProcessManager::getRunningProcesses() { return {}; }
core::Result<void> MacOSProcessManager::terminateProcess(uint32_t) { return core::Result<void>::err("Unsupported on non-macOS"); }
bool MacOSProcessManager::isProcessRunning(std::string_view) { return false; }

bool MacOSPermissions::hasScreenRecordingPermission() { return false; }
bool MacOSPermissions::hasAccessibilityPermission() { return false; }
bool MacOSPermissions::isRunningAsAdministrator() { return false; }
core::Result<void> MacOSPermissions::requestPermissions() { return core::Result<void>::err("Unsupported on non-macOS"); }

core::Result<void> MacOSSessionManager::lockScreen(std::string_view lockMessage) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_isLocked = true;
    m_lockMessage = std::string(lockMessage);
    return core::Result<void>::ok();
}
core::Result<void> MacOSSessionManager::unlockScreen() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_isLocked = false;
    return core::Result<void>::ok();
}
bool MacOSSessionManager::isScreenLocked() const noexcept { return m_isLocked.load(); }
core::Result<void> MacOSSessionManager::displayBroadcastMessage(std::string_view, std::string_view) { return core::Result<void>::err("Unsupported on non-macOS"); }

} // namespace kms::platform::macos

#endif
