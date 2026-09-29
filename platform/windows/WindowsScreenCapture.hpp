#pragma once

#include "platform/interface/IScreenCapture.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <vector>

namespace kms::platform::windows {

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

    std::thread m_workerThread;
    mutable std::mutex m_stateMutex;
    mutable std::mutex m_callbackMutex;
    FrameCallback m_callback;
};

} // namespace kms::platform::windows
