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
#include <condition_variable>
#include <memory>
#include <string>

namespace kms::platform::macos {

enum class CaptureLifecycleState {
    Stopped = 0,            // Capture stopped intentionally or not started
    Starting,               // Startup in progress
    ActiveWaitingFrame,     // Stream startup succeeded, waiting for first frame
    ActiveReceiving,        // Capture active and frames arriving
    FailedPermission,       // Permission not granted or revoked
    FailedSetup,            // Display filter or stream configuration failed
    FailedStart,            // SCStream startCapture failed
    StoppedUnexpectedly     // Stream stopped unexpectedly (SCStreamDelegate callback)
};

const char* captureLifecycleStateToString(CaptureLifecycleState state);

struct CaptureSession;
class IScreenCaptureBackend;

class MacOSScreenCapture : public IScreenCapture {
public:
    explicit MacOSScreenCapture(std::unique_ptr<IScreenCaptureBackend> backend = nullptr);
    ~MacOSScreenCapture() override;

    [[nodiscard]] core::Result<void> initialize() override;
    [[nodiscard]] core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) override;
    void stopCapture() override;
    [[nodiscard]] bool isCapturing() const noexcept override;
    [[nodiscard]] std::vector<ScreenResolution> getAvailableDisplays() const override;
    void onFrameAvailable(FrameCallback callback) override;

    // Diagnostics & Lifecycle state inspection
    [[nodiscard]] CaptureLifecycleState getLifecycleState() const noexcept;
    [[nodiscard]] std::string getLastError() const;
    [[nodiscard]] uint64_t getFrameCount() const noexcept;
    [[nodiscard]] bool hasPermission() const noexcept;

    // Internal notification hooks for session/delegate
    void onFirstFrameReceived();
    void onUnexpectedStop(CaptureLifecycleState failureState, const std::string& errorMsg);

private:
    mutable std::mutex m_lifecycleMutex;
    std::atomic<CaptureLifecycleState> m_state{CaptureLifecycleState::Stopped};
    std::string m_lastError;
    int m_targetFps{2};
    int m_targetWidth{1280};
    int m_targetHeight{720};
    std::atomic<uint64_t> m_frameCount{0};

    std::mutex m_callbackMutex;
    FrameCallback m_callback;

    std::shared_ptr<CaptureSession> m_currentSession;
    std::unique_ptr<IScreenCaptureBackend> m_backend;
};

class IScreenCaptureBackend {
public:
    virtual ~IScreenCaptureBackend() = default;
    [[nodiscard]] virtual bool hasScreenRecordingPermission() = 0;
    virtual void requestScreenRecordingPermission() = 0;
    virtual void startStream(
        int targetFps, int targetWidth, int targetHeight,
        std::shared_ptr<CaptureSession> session,
        std::function<void(core::Result<void>)> completionHandler
    ) = 0;
    virtual void stopStream(std::shared_ptr<CaptureSession> session) = 0;
    [[nodiscard]] virtual std::vector<ScreenResolution> getAvailableDisplays() = 0;
};

struct CaptureSession : public std::enable_shared_from_this<CaptureSession> {
    MacOSScreenCapture* owner{nullptr};
    std::mutex sessionMutex;
    std::atomic<bool> isStopped{false};
    std::atomic<bool> isCancelled{false};
    std::atomic<bool> startCompleted{false};
    std::mutex completionMutex;
    std::condition_variable completionCv;
    core::Result<void> startResult{core::Result<void>::ok()};
    CaptureLifecycleState failureState{CaptureLifecycleState::Stopped};
    std::string failureMessage;

    int targetFps{2};
    int targetWidth{1280};
    int targetHeight{720};

    std::mutex callbackMutex;
    FrameCallback callback;

    void* stream{nullptr};
    void* output{nullptr};
    void* delegate{nullptr};
    void* sampleQueue{nullptr};

    void notifyStartupResult(CaptureLifecycleState st, core::Result<void> res);
    void deliverFrame(const uint8_t* data, size_t size, int width, int height, int stride, uint64_t timestampMs);
    void handleUnexpectedStop(const std::string& errorDescription);
    void stop();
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

    [[nodiscard]] std::vector<std::string> getBlockedApps() const;
    [[nodiscard]] std::vector<std::string> getAllowedApps() const;
    [[nodiscard]] bool isAppSwitchingBlocked() const noexcept;

    // Pure matcher helper for deterministic policy verification
    static bool shouldTerminateApp(
        std::string_view bundleId,
        std::string_view appName,
        uint32_t pid,
        const std::vector<std::string>& blockedList,
        const std::vector<std::string>& allowedList
    );

private:
    void monitorWorker();

    std::atomic<bool> m_isActive{false};
    std::atomic<bool> m_stopRequested{false};
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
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

struct SessionContext;

class MacOSSessionManager : public ISessionManager {
public:
    MacOSSessionManager();
    ~MacOSSessionManager() override;

    [[nodiscard]] core::Result<void> lockScreen(std::string_view lockMessage) override;
    [[nodiscard]] core::Result<void> unlockScreen() override;
    [[nodiscard]] bool isScreenLocked() const noexcept override;
    [[nodiscard]] core::Result<void> displayBroadcastMessage(std::string_view title, std::string_view body) override;

    // Diagnostics / Test inspection
    [[nodiscard]] size_t getCurtainWindowCount() const;
    [[nodiscard]] std::string getLockMessage() const;

private:
    std::shared_ptr<SessionContext> m_context;
};

} // namespace kms::platform::macos
