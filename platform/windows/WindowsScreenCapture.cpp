#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>
#include <wingdi.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsScreenCapture.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <iostream>

namespace kms::platform::windows {

WindowsScreenCapture::WindowsScreenCapture() = default;

WindowsScreenCapture::~WindowsScreenCapture() {
    stopCapture();
}

core::Result<void> WindowsScreenCapture::initialize() {
    // Ensure process is Per-Monitor DPI aware so GetSystemMetrics and GDI blit physical pixels
    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        typedef BOOL (WINAPI *SetProcessDpiAwarenessContextProc)(DPI_AWARENESS_CONTEXT);
        auto pfnSetDpiAwareness = reinterpret_cast<SetProcessDpiAwarenessContextProc>(
            GetProcAddress(hUser32, "SetProcessDpiAwarenessContext"));
        if (pfnSetDpiAwareness) {
            pfnSetDpiAwareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        } else {
            SetProcessDPIAware();
        }
    }
    return core::Result<void>::ok();
}

core::Result<void> WindowsScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
    (void)initialize();

    {
        std::unique_lock<std::mutex> lock(m_stateMutex);

        // Wait if a previous transition is in-flight
        while (m_state == ScreenCaptureState::Stopping || m_state == ScreenCaptureState::Starting) {
            m_stateCv.wait(lock, [this] {
                return m_state != ScreenCaptureState::Stopping && m_state != ScreenCaptureState::Starting;
            });
        }

        // If currently running, cleanly stop the active pipeline before reconfiguring
        if (m_state == ScreenCaptureState::Running) {
            lock.unlock();
            stopCapture();
            lock.lock();
        }

        m_state = ScreenCaptureState::Starting;
        m_targetFps = (targetFps > 0) ? targetFps : 2;
        m_targetWidth = (targetWidth > 0) ? targetWidth : 320;
        m_targetHeight = (targetHeight > 0) ? targetHeight : 180;

        m_stopRequested = false;
        m_workerExited = false;
        m_isCapturing = true;

        try {
            m_workerThread = std::thread(&WindowsScreenCapture::captureWorker, this);
            m_state = ScreenCaptureState::Running;
        } catch (const std::exception& e) {
            m_state = ScreenCaptureState::Stopped;
            m_isCapturing = false;
            m_stopRequested = true;
            m_stateCv.notify_all();
            return core::Result<void>::err("Failed to spawn screen capture worker thread: " + std::string(e.what()));
        }
    }
    m_stateCv.notify_all();

    core::Logger::instance().info("Screen capture pipeline started (" + std::to_string(m_targetWidth.load()) + "x" +
                                 std::to_string(m_targetHeight.load()) + " @" + std::to_string(m_targetFps.load()) + " FPS)");

    return core::Result<void>::ok();
}

void WindowsScreenCapture::stopCapture() {
    std::thread threadToJoin;
    {
        std::unique_lock<std::mutex> lock(m_stateMutex);
        if (m_state == ScreenCaptureState::Stopped) {
            return;
        }
        if (m_state == ScreenCaptureState::Stopping) {
            // Another thread is already stopping this capture. Wait for it to complete.
            m_stateCv.wait(lock, [this] { return m_state == ScreenCaptureState::Stopped; });
            return;
        }

        m_state = ScreenCaptureState::Stopping;
        m_stopRequested = true;
        m_isCapturing = false;

        // Immediately signal worker sleep CV so it exits frame interval wait without delay
        {
            std::lock_guard<std::mutex> sleepLock(m_workerSleepMutex);
            m_workerSleepCv.notify_all();
        }

        threadToJoin = std::move(m_workerThread);
    }

    // Join thread OUTSIDE the lock to prevent deadlock
    if (threadToJoin.joinable()) {
        if (std::this_thread::get_id() != threadToJoin.get_id()) {
            // Bounded wait on worker exit signal for deadlock diagnosis
            {
                std::unique_lock<std::mutex> exitLock(m_workerExitMutex);
                bool exited = m_workerExitCv.wait_for(exitLock, std::chrono::seconds(5), [this] {
                    return m_workerExited;
                });
                if (!exited) {
                    core::Logger::instance().error("WindowsScreenCapture: Worker thread failed to signal exit within 5s");
                }
            }
            threadToJoin.join();
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_state = ScreenCaptureState::Stopped;
        m_stopRequested = false;
        m_workerExited = false;
    }
    m_stateCv.notify_all();

    core::Logger::instance().info("Screen capture pipeline stopped.");
}

bool WindowsScreenCapture::isCapturing() const noexcept {
    return m_isCapturing.load(std::memory_order_relaxed);
}

std::vector<ScreenResolution> WindowsScreenCapture::getAvailableDisplays() const {
    std::vector<ScreenResolution> displays;
    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    int refreshRate = 60;
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
        refreshRate = dm.dmDisplayFrequency;
    }

    displays.push_back(ScreenResolution{
        .width = screenWidth,
        .height = screenHeight,
        .refreshRate = refreshRate
    });

    return displays;
}

void WindowsScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void WindowsScreenCapture::captureWorker() {
    using namespace std::chrono;

    while (!m_stopRequested.load(std::memory_order_relaxed)) {
        auto startTime = steady_clock::now();

        int fps = m_targetFps.load(std::memory_order_relaxed);
        if (fps <= 0) fps = 2;
        auto frameInterval = milliseconds(1000 / fps);

        int curWidth = m_targetWidth.load(std::memory_order_relaxed);
        int curHeight = m_targetHeight.load(std::memory_order_relaxed);

        CapturedFrame frame;
        if (captureScreenGdi(frame, curWidth, curHeight)) {
            if (!m_stopRequested.load(std::memory_order_relaxed)) {
                FrameCallback cb;
                {
                    std::lock_guard<std::mutex> lock(m_callbackMutex);
                    cb = m_callback;
                }
                // Invoke callback outside m_callbackMutex and verify stop has not been requested
                if (cb && !m_stopRequested.load(std::memory_order_relaxed)) {
                    cb(frame);
                }
            }
        }

        if (m_stopRequested.load(std::memory_order_relaxed)) {
            break;
        }

        auto elapsed = duration_cast<milliseconds>(steady_clock::now() - startTime);
        if (elapsed < frameInterval) {
            std::unique_lock<std::mutex> sleepLock(m_workerSleepMutex);
            m_workerSleepCv.wait_for(sleepLock, frameInterval - elapsed, [this] {
                return m_stopRequested.load(std::memory_order_relaxed);
            });
        }
    }

    {
        std::lock_guard<std::mutex> exitLock(m_workerExitMutex);
        m_workerExited = true;
    }
    m_workerExitCv.notify_all();
}

bool WindowsScreenCapture::captureScreenGdi(CapturedFrame& outFrame, int targetWidth, int targetHeight) {
    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return false;

    int vLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    if (vWidth <= 0 || vHeight <= 0) {
        vLeft = 0;
        vTop = 0;
        vWidth = GetSystemMetrics(SM_CXSCREEN);
        vHeight = GetSystemMetrics(SM_CYSCREEN);
    }

    if (vWidth <= 0 || vHeight <= 0) {
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) {
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    HBITMAP hBitmap = CreateCompatibleBitmap(hdcScreen, targetWidth, targetHeight);
    if (!hBitmap) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    HGDIOBJ hOldBitmap = SelectObject(hdcMem, hBitmap);
    SetStretchBltMode(hdcMem, HALFTONE);
    SetBrushOrgEx(hdcMem, 0, 0, nullptr);

    // Blit and downscale in single operation from virtual desktop coordinates
    BOOL bltOk = StretchBlt(hdcMem, 0, 0, targetWidth, targetHeight,
                            hdcScreen, vLeft, vTop, vWidth, vHeight,
                            SRCCOPY);

    if (!bltOk) {
        SelectObject(hdcMem, hOldBitmap);
        DeleteObject(hBitmap);
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = targetWidth;
    bmi.bmiHeader.biHeight = -targetHeight; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32; // 32-bit BGRA
    bmi.bmiHeader.biCompression = BI_RGB;

    size_t dataSize = targetWidth * targetHeight * 4;
    outFrame.buffer.resize(dataSize);

    int dibRes = GetDIBits(hdcMem, hBitmap, 0, targetHeight, outFrame.buffer.data(), &bmi, DIB_RGB_COLORS);

    // Cleanup GDI handles
    SelectObject(hdcMem, hOldBitmap);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);

    // Reject frame if GetDIBits didn't read full height
    if (dibRes != targetHeight) {
        core::Logger::instance().warn("GetDIBits incomplete: got " + std::to_string(dibRes) + 
                                     " scanlines, expected " + std::to_string(targetHeight));
        return false;
    }

    outFrame.width = targetWidth;
    outFrame.height = targetHeight;
    outFrame.stride = targetWidth * 4;
    outFrame.timestampMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count()
    );
    outFrame.isKeyFrame = true;

    return true;
}

} // namespace kms::platform::windows
#endif
