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

namespace {
// RAII guards for Win32 GDI objects
struct ScopedDC {
    HDC hdc{nullptr};
    HWND hwnd{nullptr};
    ~ScopedDC() {
        if (hdc) {
            ::ReleaseDC(hwnd, hdc);
        }
    }
};

struct ScopedMemDC {
    HDC hdc{nullptr};
    ~ScopedMemDC() {
        if (hdc) {
            ::DeleteDC(hdc);
        }
    }
};

struct ScopedBitmap {
    HBITMAP hbm{nullptr};
    ~ScopedBitmap() {
        if (hbm) {
            ::DeleteObject(hbm);
        }
    }
};

struct ScopedSelect {
    HDC hdc{nullptr};
    HGDIOBJ hOld{nullptr};
    ~ScopedSelect() {
        if (hdc && hOld) {
            ::SelectObject(hdc, hOld);
        }
    }
};
} // namespace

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

    // Bounds check: reject configurations that exceed maximum supported hardware boundaries
    if (targetWidth > MAX_CAPTURE_WIDTH || targetHeight > MAX_CAPTURE_HEIGHT || targetFps > MAX_CAPTURE_FPS) {
        return core::Result<void>::err("Requested capture parameters exceed maximum supported limits (Max: " +
                                     std::to_string(MAX_CAPTURE_WIDTH) + "x" + std::to_string(MAX_CAPTURE_HEIGHT) +
                                     " @" + std::to_string(MAX_CAPTURE_FPS) + " FPS)");
    }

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
        m_targetFps = (targetFps > 0) ? targetFps : DEFAULT_CAPTURE_FPS;
        m_targetWidth = (targetWidth > 0) ? targetWidth : DEFAULT_CAPTURE_WIDTH;
        m_targetHeight = (targetHeight > 0) ? targetHeight : DEFAULT_CAPTURE_HEIGHT;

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
        } else {
            // Re-entrant call from worker itself: thread cannot join itself
            threadToJoin.detach();
        }
    }

    // Synchronously wait for any in-flight callback execution to finish
    {
        std::unique_lock<std::mutex> cbLock(m_callbackMutex);
        m_callbackCv.wait(cbLock, [this] { return !m_callbackInFlight; });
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

ScreenCaptureState WindowsScreenCapture::getLifecycleState() const noexcept {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_state;
}

std::vector<ScreenResolution> WindowsScreenCapture::getAvailableDisplays() const {
    std::vector<ScreenResolution> displays;
    
    // BUG-005 FIX: Use virtual screen bounds (all monitors together) as the source of truth
    int vLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    
    // Fallback to primary screen if virtual bounds are invalid
    if (vWidth <= 0 || vHeight <= 0) {
        vWidth = GetSystemMetrics(SM_CXSCREEN);
        vHeight = GetSystemMetrics(SM_CYSCREEN);
    }
    
    int refreshRate = 60;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
        refreshRate = dm.dmDisplayFrequency;
    }
    
    displays.push_back(ScreenResolution{
        .width = vWidth,
        .height = vHeight,
        .refreshRate = refreshRate
    });

    return displays;
}

void WindowsScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::unique_lock<std::mutex> lock(m_callbackMutex);
    // If updating or clearing callback, wait for any in-flight invocation to finish
    m_callbackCv.wait(lock, [this] { return !m_callbackInFlight; });
    m_callback = std::move(callback);
}

void WindowsScreenCapture::setTestHooks(CaptureTestHooks hooks) {
    std::lock_guard<std::mutex> lock(m_hooksMutex);
    m_testHooks = std::move(hooks);
}

void WindowsScreenCapture::clearTestHooks() {
    std::lock_guard<std::mutex> lock(m_hooksMutex);
    m_testHooks = {};
}

void WindowsScreenCapture::captureWorker() {
    using namespace std::chrono;

    while (!m_stopRequested.load(std::memory_order_relaxed)) {
        auto startTime = steady_clock::now();

        int fps = m_targetFps.load(std::memory_order_relaxed);
        if (fps <= 0) fps = DEFAULT_CAPTURE_FPS;
        auto frameInterval = milliseconds(1000 / fps);

        int curWidth = m_targetWidth.load(std::memory_order_relaxed);
        int curHeight = m_targetHeight.load(std::memory_order_relaxed);

        CapturedFrame frame;
        if (captureScreenGdi(frame, curWidth, curHeight)) {
            if (!m_stopRequested.load(std::memory_order_relaxed)) {
                FrameCallback cb;
                {
                    std::unique_lock<std::mutex> lock(m_callbackMutex);
                    if (!m_stopRequested.load(std::memory_order_relaxed) && m_callback) {
                        cb = m_callback;
                        m_callbackInFlight = true;
                    }
                }
                // Invoke callback outside m_callbackMutex and verify stop has not been requested
                if (cb && !m_stopRequested.load(std::memory_order_relaxed)) {
                    cb(frame);
                }
                if (cb) {
                    std::lock_guard<std::mutex> lock(m_callbackMutex);
                    m_callbackInFlight = false;
                    m_callbackCv.notify_all();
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
    if (targetWidth <= 0 || targetHeight <= 0 || targetWidth > MAX_CAPTURE_WIDTH || targetHeight > MAX_CAPTURE_HEIGHT) {
        return false;
    }

    // Check safe arithmetic for buffer allocation (avoid integer overflow)
    uint64_t totalBytes = static_cast<uint64_t>(targetWidth) * static_cast<uint64_t>(targetHeight) * 4ULL;
    if (totalBytes > 128ULL * 1024ULL * 1024ULL) {
        core::Logger::instance().warn("Screen capture rejected: buffer size " + std::to_string(totalBytes) + " exceeds limit");
        return false;
    }

    CaptureTestHooks hooks;
    {
        std::lock_guard<std::mutex> hLock(m_hooksMutex);
        hooks = m_testHooks;
    }

    HDC rawScreenDc = hooks.getDcHook ? hooks.getDcHook() : ::GetDC(nullptr);
    if (!rawScreenDc) {
        return false;
    }
    ScopedDC hdcScreen{rawScreenDc, nullptr};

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
        return false;
    }

    HDC rawMemDc = hooks.createCompatibleDcHook ? hooks.createCompatibleDcHook(hdcScreen.hdc) : ::CreateCompatibleDC(hdcScreen.hdc);
    if (!rawMemDc) {
        return false;
    }
    ScopedMemDC hdcMem{rawMemDc};

    HBITMAP rawBitmap = hooks.createCompatibleBitmapHook ? hooks.createCompatibleBitmapHook(hdcScreen.hdc, targetWidth, targetHeight)
                                                         : ::CreateCompatibleBitmap(hdcScreen.hdc, targetWidth, targetHeight);
    if (!rawBitmap) {
        return false;
    }
    ScopedBitmap hBitmap{rawBitmap};

    HGDIOBJ rawOldBitmap = ::SelectObject(hdcMem.hdc, hBitmap.hbm);
    if (!rawOldBitmap || rawOldBitmap == HGDI_ERROR) {
        return false;
    }
    ScopedSelect selectGuard{hdcMem.hdc, rawOldBitmap};

    ::SetStretchBltMode(hdcMem.hdc, HALFTONE);
    ::SetBrushOrgEx(hdcMem.hdc, 0, 0, nullptr);

    // Blit and downscale in single operation from virtual desktop coordinates
    BOOL bltOk = hooks.stretchBltHook ? hooks.stretchBltHook(hdcMem.hdc, 0, 0, targetWidth, targetHeight,
                                                            hdcScreen.hdc, vLeft, vTop, vWidth, vHeight, SRCCOPY)
                                      : ::StretchBlt(hdcMem.hdc, 0, 0, targetWidth, targetHeight,
                                                     hdcScreen.hdc, vLeft, vTop, vWidth, vHeight, SRCCOPY);

    if (!bltOk) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = targetWidth;
    bmi.bmiHeader.biHeight = -targetHeight; // Top-down uncompressed DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;          // 32-bit BGRA
    bmi.bmiHeader.biCompression = BI_RGB;

    try {
        outFrame.buffer.resize(static_cast<size_t>(totalBytes));
    } catch (const std::bad_alloc&) {
        core::Logger::instance().warn("Screen capture failed: buffer memory allocation failure");
        return false;
    }

    int dibRes = hooks.getDiBitsHook ? hooks.getDiBitsHook(hdcMem.hdc, hBitmap.hbm, 0, targetHeight,
                                                           outFrame.buffer.data(), &bmi, DIB_RGB_COLORS)
                                     : ::GetDIBits(hdcMem.hdc, hBitmap.hbm, 0, targetHeight,
                                                   outFrame.buffer.data(), &bmi, DIB_RGB_COLORS);

    // Reject frame if GetDIBits failed or didn't read full expected height
    if (dibRes != targetHeight || dibRes <= 0) {
        outFrame.buffer.clear();
        core::Logger::instance().warn("GetDIBits incomplete: got " + std::to_string(dibRes) + 
                                     " scanlines, expected " + std::to_string(targetHeight));
        return false;
    }

    // Enforce full alpha opacity (0xFF) on 32-bit BGRA buffer so pixels are not rendered transparent
    uint8_t* p = outFrame.buffer.data();
    size_t numPixels = static_cast<size_t>(targetWidth) * static_cast<size_t>(targetHeight);
    for (size_t i = 0; i < numPixels; ++i) {
        p[i * 4 + 3] = 0xFF;
    }

    outFrame.width = targetWidth;
    outFrame.height = targetHeight;
    outFrame.stride = targetWidth * 4;
    outFrame.timestampMs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count()
    );
    // BUG-014 FIX: Add sequence number for frame ordering at high FPS
    outFrame.sequenceNumber = ++m_frameSequence;
    outFrame.isKeyFrame = true;

    return true;
}

} // namespace kms::platform::windows
#endif

