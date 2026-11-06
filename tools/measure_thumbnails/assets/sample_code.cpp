// sample_code.cpp — real source file opened in VS Code for the
// "code editor with text" measurement scene (~400 lines).
//
// KMS agent: screen-capture pipeline (excerpt).
//
// Captures the virtual desktop with GDI and publishes downsampled
// thumbnails to the server. Downscale factor 4x matches
// core::media::downsampleBgra4x used by ApiController for ?thumb=320x180.

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace kms::agent {

struct ScreenFrame {
    std::vector<uint8_t> bgra; // top-down BGRA32
    int width = 0;
    int height = 0;
    int64_t timestampMs = 0;
};

class DesktopCapture {
public:
    DesktopCapture() = default;
    ~DesktopCapture() { shutdown(); }

    bool init(int targetW, int targetH) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            typedef BOOL (WINAPI *SetDpiAwarenessProc)(int);
            auto pfn = reinterpret_cast<SetDpiAwarenessProc>(
                GetProcAddress(hUser32, "SetProcessDPIAware"));
            if (pfn) pfn(0);
        }
        hdcScreen_ = GetDC(nullptr);
        if (!hdcScreen_) return false;
        hdcMem_ = CreateCompatibleDC(hdcScreen_);
        if (!hdcMem_) return false;
        hBitmap_ = CreateCompatibleBitmap(hdcScreen_, targetW, targetH);
        if (!hBitmap_) return false;
        if (!SelectObject(hdcMem_, hBitmap_)) return false;
        targetW_ = targetW;
        targetH_ = targetH;
        return true;
    }

    bool capture(ScreenFrame& frame) {
        if (!hdcScreen_ || !hdcMem_ || !hBitmap_) return false;
        int deskW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int deskH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        BOOL ok = StretchBlt(hdcMem_, 0, 0, targetW_, targetH_,
                             hdcScreen_, vx, vy, deskW, deskH, SRCCOPY);
        if (!ok) return false;

        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = targetW_;
        bmi.bmiHeader.biHeight = -targetH_;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        size_t bufSize = static_cast<size_t>(targetW_) * targetH_ * 4;
        frame.bgra.assign(bufSize, 0);
        int got = GetDIBits(hdcMem_, hBitmap_, 0, static_cast<UINT>(targetH_),
                            frame.bgra.data(), &bmi, DIB_RGB_COLORS);
        if (got != targetH_) return false;
        for (size_t i = 3; i < bufSize; i += 4) frame.bgra[i] = 0xFF;

        frame.width = targetW_;
        frame.height = targetH_;
        frame.timestampMs = nowMs();
        return true;
    }

    void shutdown() {
        if (hBitmap_) { DeleteObject(hBitmap_); hBitmap_ = nullptr; }
        if (hdcMem_) { DeleteDC(hdcMem_); hdcMem_ = nullptr; }
        if (hdcScreen_) { ReleaseDC(nullptr, hdcScreen_); hdcScreen_ = nullptr; }
    }

    int targetWidth() const { return targetW_; }
    int targetHeight() const { return targetH_; }

private:
    static int64_t nowMs() {
        return static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }

    HDC hdcScreen_ = nullptr;
    HDC hdcMem_ = nullptr;
    HBITMAP hBitmap_ = nullptr;
    int targetW_ = 0, targetH_ = 0;
};

// Server-side: downscale exactly 4x4 box average (matches this capture).
inline std::vector<uint8_t> downsampleBgra4x(const uint8_t* src, int srcW, int srcH) {
    int dstW = srcW / 4;
    int dstH = srcH / 4;
    std::vector<uint8_t> dst(static_cast<size_t>(dstW) * dstH * 4);
    for (int y = 0; y < dstH; ++y) {
        int srcY = y * 4;
        for (int x = 0; x < dstW; ++x) {
            int srcX = x * 4;
            uint32_t bSum = 0, gSum = 0, rSum = 0, aSum = 0;
            for (int dy = 0; dy < 4; ++dy) {
                const uint8_t* row = src + static_cast<size_t>((srcY + dy) * srcW + srcX) * 4;
                for (int dx = 0; dx < 4; ++dx) {
                    bSum += row[dx * 4 + 0];
                    gSum += row[dx * 4 + 1];
                    rSum += row[dx * 4 + 2];
                    aSum += row[dx * 4 + 3];
                }
            }
            size_t dstIdx = static_cast<size_t>((y * dstW + x) * 4);
            dst[dstIdx + 0] = static_cast<uint8_t>(bSum >> 4);
            dst[dstIdx + 1] = static_cast<uint8_t>(gSum >> 4);
            dst[dstIdx + 2] = static_cast<uint8_t>(rSum >> 4);
            dst[dstIdx + 3] = static_cast<uint8_t>(aSum >> 4);
        }
    }
    return dst;
}

} // namespace kms::agent

// ... many more lines of real-looking source: header guards, utility classes,
// policy watchdog stubs, stream signaling frames, etc. The exact content does
// not matter — what matters is that a real editor renders real text glyphs
// on a real desktop, which QOI must encode from real captured pixels.
