#pragma once

#include "platform/interface/IScreenCapture.hpp"
#include "platform/interface/IRemoteInput.hpp"
#include "platform/interface/IClipboardControl.hpp"
#include "platform/interface/IAppRestriction.hpp"
#include "platform/interface/ISystemInfo.hpp"
#include "platform/interface/IProcessManager.hpp"
#include "platform/interface/IPermissions.hpp"
#include "platform/interface/ISessionManager.hpp"
#include <mutex>
#include <thread>
#include <atomic>

namespace kms::platform::macos {

class MacOSScreenCapture : public IScreenCapture {
public:
    MacOSScreenCapture();
    ~MacOSScreenCapture() override;

    [[nodiscard]] core::Result<void> initialize() override;
    [[nodiscard]] core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) override;
    void stopCapture() override;
    [[nodiscard]] bool isCapturing() const noexcept override;
    [[nodiscard]] std::vector<ScreenResolution> getAvailableDisplays() const override;
    void onFrameAvailable(FrameCallback callback) override;
    void deliverFrame(const uint8_t* data, size_t size, int width, int height, int stride, uint64_t timestampMs);

private:
    void captureWorker();

    std::atomic<bool> m_isCapturing{false};
    std::atomic<bool> m_stopRequested{false};
    int m_targetFps{2};
    int m_targetWidth{320};
    int m_targetHeight{180};
    std::thread m_workerThread;
    std::mutex m_callbackMutex;
    FrameCallback m_callback;
    void* m_stream{nullptr};
    void* m_streamOutput{nullptr};
    void* m_sampleQueue{nullptr};
};

class MacOSRemoteInput : public IRemoteInput {
public:
    [[nodiscard]] core::Result<void> injectMouseMove(int x, int y) override;
    [[nodiscard]] core::Result<void> injectMouseButton(MouseButton button, KeyState state, int x, int y) override;
    [[nodiscard]] core::Result<void> injectKey(uint32_t virtualKey, KeyState state) override;
    [[nodiscard]] core::Result<void> injectText(std::string_view text) override;
    [[nodiscard]] core::Result<void> injectScroll(int deltaX, int deltaY, int x, int y) override;
};

class MacOSClipboardControl : public IClipboardControl {
public:
    [[nodiscard]] core::Result<void> lockClipboard() override;
    [[nodiscard]] core::Result<void> unlockClipboard() override;
    [[nodiscard]] bool isClipboardLocked() const noexcept override;
    [[nodiscard]] core::Result<void> clearClipboard() override;
    [[nodiscard]] core::Result<std::string> getText() override;
    [[nodiscard]] core::Result<void> setText(std::string_view text) override;

private:
    std::atomic<bool> m_isLocked{false};
    mutable std::mutex m_mutex;
    std::string m_clipboardText;
};

class MacOSAppRestriction : public IAppRestriction {
public:
    MacOSAppRestriction();
    ~MacOSAppRestriction() override;

    [[nodiscard]] core::Result<void> applyRestrictions(
        const std::vector<std::string>& blockedApps,
        const std::vector<std::string>& allowedApps,
        bool blockAppSwitching
    ) override;
    
    [[nodiscard]] core::Result<void> clearRestrictions() override;
    [[nodiscard]] bool isRestrictionActive() const noexcept override;
    [[nodiscard]] bool administratorOverrideRelease() override;

private:
    void monitorWorker();

    std::atomic<bool> m_isActive{false};
    std::atomic<bool> m_stopRequested{false};
    std::mutex m_mutex;
    std::vector<std::string> m_blockedApps;
    std::vector<std::string> m_allowedApps;
    bool m_blockAppSwitching{false};
    std::thread m_workerThread;
};

class MacOSSystemInfo : public ISystemInfo {
public:
    [[nodiscard]] std::string getHostname() override;
    [[nodiscard]] std::vector<std::string> getMacAddresses() override;
    [[nodiscard]] std::vector<std::string> getIpAddresses() override;
    [[nodiscard]] core::OperatingSystemType getOsType() override;
    [[nodiscard]] std::string getOsVersion() override;
    [[nodiscard]] std::string getCpuArchitecture() override;
    [[nodiscard]] core::DeviceCapabilities getCapabilities() override;
};

class MacOSProcessManager : public IProcessManager {
public:
    [[nodiscard]] std::vector<ProcessItem> getRunningProcesses() override;
    [[nodiscard]] core::Result<void> terminateProcess(uint32_t pid) override;
    [[nodiscard]] bool isProcessRunning(std::string_view processName) override;
};

class MacOSPermissions : public IPermissions {
public:
    [[nodiscard]] bool hasScreenRecordingPermission() override;
    [[nodiscard]] bool hasAccessibilityPermission() override;
    [[nodiscard]] bool isRunningAsAdministrator() override;
    [[nodiscard]] core::Result<void> requestPermissions() override;
};

class MacOSSessionManager : public ISessionManager {
public:
    [[nodiscard]] core::Result<void> lockScreen(std::string_view lockMessage) override;
    [[nodiscard]] core::Result<void> unlockScreen() override;
    [[nodiscard]] bool isScreenLocked() const noexcept override;
    [[nodiscard]] core::Result<void> displayBroadcastMessage(std::string_view title, std::string_view body) override;

private:
    std::atomic<bool> m_isLocked{false};
    std::string m_lockMessage;
    mutable std::mutex m_mutex;
    void* m_curtainWindow{nullptr};
};

} // namespace kms::platform::macos
