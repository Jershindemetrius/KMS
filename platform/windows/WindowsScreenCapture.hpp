#pragma once

#include "platform/interface/IScreenCapture.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>

namespace kms::platform::windows {

/**
 * Screen capture lifecycle states:
 * - Stopped: Worker thread is not running; initial or post-shutdown state.
 * - Starting: Initializing pipeline and launching worker thread.
 * - Running: Worker thread actively capturing frames and dispatching callbacks.
 * - Stopping: Shutdown requested; signaling worker, waiting for thread exit.
 *
 * Valid transitions:
 * Stopped -> Starting -> Running
 * Starting -> Stopped (startup error rollback)
 * Running -> Stopping -> Stopped
 * Stopping -> Stopped (all concurrent stop requests block until Stopped)
 */
enum class ScreenCaptureState {
    Stopped,
    Starting,
    Running,
    Stopping
};

class WindowsScreenCapture : public IScreenCapture {
public:
    WindowsScreenCapture();
    ~WindowsScreenCapture() override;

    [[nodiscard]] core::Result<void> initialize() override;
    [[nodiscard]] core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) override;
    void stopCapture() override;
    [[nodiscard]] bool isCapturing() const noexcept override;
    [[nodiscard]] std::vector<ScreenResolution> getAvailableDisplays() const override;
    void onFrameAvailable(FrameCallback callback) override;

private:
    void captureWorker();
    bool captureScreenGdi(CapturedFrame& outFrame, int targetWidth, int targetHeight);

    std::atomic<bool> m_isCapturing{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<int> m_targetFps{2};
    std::atomic<int> m_targetWidth{320};
    std::atomic<int> m_targetHeight{180};

    // Lifecycle state management
    mutable std::mutex m_stateMutex;
    std::condition_variable m_stateCv;
    ScreenCaptureState m_state{ScreenCaptureState::Stopped};
    std::thread m_workerThread;

    // Worker interruptible sleep coordination
    std::mutex m_workerSleepMutex;
    std::condition_variable m_workerSleepCv;

    // Worker exit signal for bounded shutdown diagnostics
    std::mutex m_workerExitMutex;
    std::condition_variable m_workerExitCv;
    bool m_workerExited{false};

    // Callback protection
    mutable std::mutex m_callbackMutex;
    FrameCallback m_callback;
};

} // namespace kms::platform::windows
