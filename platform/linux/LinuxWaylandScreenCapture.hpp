#pragma once

#include "platform/interface/IScreenCapture.hpp"
#include "core/common/Result.hpp"
#include <mutex>
#include <thread>
#include <atomic>
#include <string>
#include <vector>

namespace kms::platform::linux_pal {

enum class WaylandCaptureLifecycleState {
    Stopped = 0,
    Initializing,
    PortalRequesting,
    PortalPermissionGranted,
    PortalPermissionDenied,
    PortalUserCancelled,
    PipeWireConnecting,
    ActiveStreaming,
    StreamError,
    StoppedUnexpectedly
};

const char* waylandCaptureStateToString(WaylandCaptureLifecycleState state);

/**
 * @brief Wayland Screen Capture backend using org.freedesktop.portal.ScreenCast and PipeWire.
 *
 * Implements IScreenCapture for modern Linux Wayland desktop environments (GNOME, KDE, Sway).
 * Adheres strictly to the server-authoritative upload contract, enforces portal permissions,
 * safely handles cancellation/denial, and prohibits silent fallback to unauthorized or synthetic capture.
 */
class LinuxWaylandScreenCapture : public IScreenCapture {
public:
    LinuxWaylandScreenCapture();
    ~LinuxWaylandScreenCapture() override;

    [[nodiscard]] core::Result<void> initialize() override;
    [[nodiscard]] core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) override;
    void stopCapture() override;
    [[nodiscard]] bool isCapturing() const noexcept override;
    [[nodiscard]] std::vector<ScreenResolution> getAvailableDisplays() const override;
    void onFrameAvailable(FrameCallback callback) override;

    // Diagnostics & Lifecycle state inspection
    [[nodiscard]] WaylandCaptureLifecycleState getLifecycleState() const noexcept;
    [[nodiscard]] std::string getLastError() const;
    [[nodiscard]] uint64_t getFrameCount() const noexcept;
    [[nodiscard]] bool hasPortalPermission() const noexcept;

private:
    void captureWorker();
    core::Result<void> requestPortalSession();
    void closePortalSession();

    std::atomic<bool> m_isCapturing{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<int> m_targetFps{2};
    std::atomic<int> m_targetWidth{1280};
    std::atomic<int> m_targetHeight{720};
    std::atomic<uint64_t> m_frameCount{0};

    mutable std::mutex m_stateMutex;
    std::atomic<WaylandCaptureLifecycleState> m_state{WaylandCaptureLifecycleState::Stopped};
    std::string m_lastError;
    std::string m_sessionHandle;
    std::string m_streamPath;
    uint32_t m_pipewireNodeId{0};
    int m_pipewireFd{-1};

    std::thread m_workerThread;
    std::mutex m_callbackMutex;
    FrameCallback m_callback;
};

} // namespace kms::platform::linux_pal
