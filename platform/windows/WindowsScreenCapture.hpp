#pragma once

#include "platform/interface/IScreenCapture.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <functional>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::platform::windows {

/**
 * Screen capture bounds and constants
 */
constexpr int MIN_CAPTURE_DIMENSION = 16;
constexpr int MAX_CAPTURE_WIDTH = 7680;      // 8K UHD maximum bound
constexpr int MAX_CAPTURE_HEIGHT = 4320;
constexpr int MAX_CAPTURE_FPS = 60;
constexpr int DEFAULT_CAPTURE_WIDTH = 320;
constexpr int DEFAULT_CAPTURE_HEIGHT = 180;
constexpr int DEFAULT_CAPTURE_FPS = 2;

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

#ifdef _WIN32
/**
 * Injectable test hooks for deterministic unit testing of Win32 failure modes.
 * In production, all hook pointers are null and real Win32 APIs are invoked directly.
 */
struct CaptureTestHooks {
    std::function<HDC()> getDcHook{nullptr};
    std::function<HDC(HDC)> createCompatibleDcHook{nullptr};
    std::function<HBITMAP(HDC, int, int)> createCompatibleBitmapHook{nullptr};
    std::function<BOOL(HDC, int, int, int, int, HDC, int, int, int, int, DWORD)> stretchBltHook{nullptr};
    std::function<int(HDC, HBITMAP, UINT, UINT, LPVOID, LPBITMAPINFO, UINT)> getDiBitsHook{nullptr};
};
#endif

class WindowsScreenCapture : public IScreenCapture {
public:
    WindowsScreenCapture();
    ~WindowsScreenCapture() override;

    [[nodiscard]] core::Result<void> initialize() override;
    [[nodiscard]] core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) override;
    void stopCapture() override;
    [[nodiscard]] bool isCapturing() const noexcept override;
    [[nodiscard]] ScreenCaptureState getLifecycleState() const noexcept;
    [[nodiscard]] std::vector<ScreenResolution> getAvailableDisplays() const override;
    void onFrameAvailable(FrameCallback callback) override;

#ifdef _WIN32
    void setTestHooks(CaptureTestHooks hooks);
    void clearTestHooks();
#endif

private:
    void captureWorker();
    bool captureScreenGdi(CapturedFrame& outFrame, int targetWidth, int targetHeight);

    std::atomic<bool> m_isCapturing{false};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<int> m_targetFps{DEFAULT_CAPTURE_FPS};
    std::atomic<int> m_targetWidth{DEFAULT_CAPTURE_WIDTH};
    std::atomic<int> m_targetHeight{DEFAULT_CAPTURE_HEIGHT};
    std::atomic<uint64_t> m_frameSequence{0};  // BUG-014: For frame ordering at high FPS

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

    // Callback protection & in-flight execution synchronization
    mutable std::mutex m_callbackMutex;
    std::condition_variable m_callbackCv;
    FrameCallback m_callback{nullptr};
    bool m_callbackInFlight{false};

#ifdef _WIN32
    std::mutex m_hooksMutex;
    CaptureTestHooks m_testHooks{};
#endif
};

} // namespace kms::platform::windows

