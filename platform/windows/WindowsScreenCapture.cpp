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

    std::thread oldThread;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_isCapturing) {
            m_stopRequested = true;
            m_isCapturing = false;
            oldThread = std::move(m_workerThread);
        }

        m_targetFps = (targetFps > 0) ? targetFps : 2;
        m_targetWidth = (targetWidth > 0) ? targetWidth : 320;
        m_targetHeight = (targetHeight > 0) ? targetHeight : 180;

        m_stopRequested = false;
        m_isCapturing = true;

        m_workerThread = std::thread(&WindowsScreenCapture::captureWorker, this);
    }

    // Join old thread OUTSIDE the lock to prevent deadlock
    if (oldThread.joinable()) {
        oldThread.join();
    }

    core::Logger::instance().info("Screen capture pipeline started (" + std::to_string(m_targetWidth.load()) + "x" +
                                 std::to_string(m_targetHeight.load()) + " @" + std::to_string(m_targetFps.load()) + " FPS)");

    return core::Result<void>::ok();
}

void WindowsScreenCapture::stopCapture() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (!m_isCapturing) return;

        m_stopRequested = true;
        m_isCapturing = false;
        threadToJoin = std::move(m_workerThread);
    }

    // Join thread OUTSIDE the lock to prevent deadlock
    if (threadToJoin.joinable()) {
        threadToJoin.join();
    }

    core::Logger::instance().info("Screen capture pipeline stopped.");
}

bool WindowsScreenCapture::isCapturing() const noexcept {
    return m_isCapturing.load();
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

    while (!m_stopRequested) {
        auto startTime = steady_clock::now();

        int fps = m_targetFps.load();
        if (fps <= 0) fps = 2;
        auto frameInterval = milliseconds(1000 / fps);

        int curWidth = m_targetWidth.load();
        int curHeight = m_targetHeight.load();

        CapturedFrame frame;
        if (captureScreenGdi(frame, curWidth, curHeight)) {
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

    // CRITICAL: Reject frame if GetDIBits didn't read full height
    // dibRes returns number of scanlines successfully copied
    // We MUST have all scanlines or frame is corrupted/incomplete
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
