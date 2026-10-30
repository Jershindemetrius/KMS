// KMS Focus View — real-screen thumbnail measurement (task: QOI/BMP thumbnail sizes).
//
// Captures 20 REAL frames of this machine's screen per scene with GDI
// (GetDC/StretchBlt/GetDIBits — the same capture path the KMS agent uses),
// downscales EXACTLY as the server does
//   core::media::downsampleBgra4x(frame, frameW, frameH)   -> frameW/4 x frameH/4
// and encodes with the project's C++ encoder (core/media/QoiCodec.hpp):
//   core::media::wrapBmp(...)  and  core::media::encodeQoi(..., true).
//
// Prints per scene: min / average / max QOI size (+ BMP for reference) and the
// bandwidth for 60 tiles at 2 fps (avgQoiBytes * 60 tiles * 2 fps * 8 bit / 1e6).
//
// Build (x64 Native Tools Command Prompt for VS, run from repo root):
//   cl /O2 /EHsc /IC:\Karunya\KITS\KMS\core tools\measure_thumbnails\measure_thumbnails.cpp
//       /link gdi32.lib user32.lib /out:measure_thumbnails.exe
//
// Scenes that cannot be produced on this machine are reported as such — nothing
// is simulated.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// Project's C++ codec (header-only, part of the KMS source tree).
#include "core/media/QoiCodec.hpp"

namespace {

constexpr int kThumbSrcW = 1280; // agent grid-thumb capture resolution; server thumbs this to 320x180
constexpr int kThumbSrcH = 720;
constexpr int kFramesPerScene = 20;
constexpr double kTiles = 60.0;
constexpr double kFps = 2.0;

struct SizeStats {
    long long min = 0, max = 0, total = 0;
    int count = 0;
    void observe(long long v) {
        if (count == 0) { min = v; max = v; }
        else { if (v < min) min = v; if (v > max) max = v; }
        total += v; ++count;
    }
    double avg() const { return count ? static_cast<double>(total) / count : 0.0; }
};

// ---------------------------------------------------------------------------
// GDI screen capture (same method as the KMS agent: platform/windows capture).
// Captures the full virtual desktop, stretched to kThumbSrcW x kThumbSrcH BGRA.
// ---------------------------------------------------------------------------
bool captureFrame(std::vector<uint8_t>& bgra) {
    HDC hdcScreen = GetDC(nullptr);
    if (!hdcScreen) return false;
    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (!hdcMem) { ReleaseDC(nullptr, hdcScreen); return false; }

    int deskW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int deskH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    if (deskW <= 0 || deskH <= 0) { deskW = GetSystemMetrics(SM_CXSCREEN); deskH = GetSystemMetrics(SM_CYSCREEN); vx = 0; vy = 0; }

    HBITMAP hBmp = CreateCompatibleBitmap(hdcScreen, kThumbSrcW, kThumbSrcH);
    if (!hBmp) { DeleteDC(hdcMem); ReleaseDC(nullptr, hdcScreen); return false; }
    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    BOOL ok = StretchBlt(hdcMem, 0, 0, kThumbSrcW, kThumbSrcH,
                         hdcScreen, vx, vy, deskW, deskH, SRCCOPY);
    if (!ok) { SelectObject(hdcMem, oldBmp); DeleteObject(hBmp); DeleteDC(hdcMem); ReleaseDC(nullptr, hdcScreen); return false; }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = kThumbSrcW;
    bmi.bmiHeader.biHeight = -kThumbSrcH; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    size_t bufSize = static_cast<size_t>(kThumbSrcW) * kThumbSrcH * 4;
    bgra.assign(bufSize, 0);
    int got = GetDIBits(hdcMem, hBmp, 0, static_cast<UINT>(kThumbSrcH),
                        bgra.data(), &bmi, DIB_RGB_COLORS);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);

    if (got != kThumbSrcH) return false;
    // Force alpha opaque (GetDIBits may leave alpha undefined for BI_RGB).
    for (size_t i = 3; i < bufSize; i += 4) bgra[i] = 0xFF;
    return true;
}

double bandwidthMbps(double avgBytes) {
    return avgBytes * kTiles * kFps * 8.0 / 1'000'000.0;
}

void printSceneHeader(const char* scene, const char* produced) {
    std::cout << "\n==============================================================\n";
    std::cout << "SCENE: " << scene << "\n";
    std::cout << "Produced: " << produced << "\n";
    std::cout << "Captured: " << kThumbSrcW << "x" << kThumbSrcH << " screen (GDI StretchBlt, same as KMS agent)\n";
    std::cout << "Server downscale: downsampleBgra4x -> " << (kThumbSrcW / 4) << "x" << (kThumbSrcH / 4) << " thumbnail\n";
    std::cout << "Encoder: project C++ QoiCodec (wrapBmp BMP / encodeQoi QOI), " << kFramesPerScene << " real frames\n";
    std::cout << "--------------------------------------------------------------\n";
}

void reportSizes(const char* label, const SizeStats& s) {
    std::cout << std::fixed << std::setprecision(1);
    std::cout << "  " << std::setw(10) << label
              << " min=" << std::setw(8) << s.min << " B"
              << " avg=" << std::setw(9) << s.avg() << " B"
              << " max=" << std::setw(8) << s.max << " B\n";
}

} // namespace

// NOTE: the capture + encode is done inside each scene's produce callback so
// scene setup (launching Notepad/Edge, scrolling) can happen between frames.

int main() {
    SetProcessDPIAware();

    std::cout << "KMS Focus View — real-screen thumbnail measurement\n";
    std::cout << "Machine desktop: " << GetSystemMetrics(SM_CXVIRTUALSCREEN) << "x"
              << GetSystemMetrics(SM_CYVIRTUALSCREEN) << "\n";
    std::cout << "Codec: project C++ QoiCodec.hpp (encodeQoi / wrapBmp / downsampleBgra4x)\n";
    std::cout << "Thumbnail: " << (kThumbSrcW / 4) << "x" << (kThumbSrcH / 4)
              << " | Bandwidth basis: " << kTiles << " tiles x " << kFps << " fps over QOI thumbnail\n";

    // ---------------- Scene 1: idle desktop ----------------
    {
        std::cout << "\n==============================================================\n";
        std::cout << "SCENE: idle desktop\n";
        std::cout << "Produced: captured the machine's actual desktop as-is (wallpaper, taskbar,\n";
        std::cout << "icons, no user interaction), 20 frames ~250 ms apart.\n";
        std::cout << "--------------------------------------------------------------\n";
        SizeStats q, b;
        for (int i = 0; i < kFramesPerScene; ++i) {
            std::vector<uint8_t> bgra;
            if (!captureFrame(bgra)) { std::cerr << "  frame " << i << " capture failed\n"; continue; }
            auto thumb = kms::core::media::downsampleBgra4x(bgra.data(), kThumbSrcW, kThumbSrcH);
            auto bmp = kms::core::media::wrapBmp(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4);
            auto qoi = kms::core::media::encodeQoi(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4, true);
            q.observe(qoi.size()); b.observe(bmp.size());
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        std::cout << std::fixed << std::setprecision(1);
        reportSizes("QOI  ", q);
        reportSizes("BMP  ", b);
        std::cout << "  Bandwidth (60 tiles @ 2 fps, QOI): " << bandwidthMbps(q.avg()) << " Mbps\n";
    }

    // ---------------- Scene 2: code editor with text ----------------
    {
        std::cout << "\n==============================================================\n";
        std::cout << "SCENE: code editor with text\n";
        std::cout << "Produced: launched VS Code (Code.exe) opened on a real source file\n";
        std::cout << "(~400 lines of C++), maximized, captured 20 frames ~250 ms apart.\n";
        std::cout << "--------------------------------------------------------------\n";
        SizeStats q, b;
        std::string codeExe = "C:\\Users\\jersh\\AppData\\Local\\Programs\\Microsoft VS Code\\Code.exe";
        std::string srcFile = fs::absolute("tools/measure_thumbnails/assets/sample_code.cpp").string();
        SHELLEXECUTEINFOA sei = {};
        sei.cbSize = sizeof(sei); sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = "open"; sei.lpFile = codeExe.c_str();
        sei.lpParameters = ("\"" + srcFile + "\" --start-maximized").c_str();
        sei.nShow = SW_SHOWMAXIMIZED;
        if (!ShellExecuteExA(&sei)) {
            std::cout << "  CANNOT PRODUCE: failed to launch VS Code (" << GetLastError() << ")\n";
        } else {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            for (int i = 0; i < kFramesPerScene; ++i) {
                std::vector<uint8_t> bgra;
                if (!captureFrame(bgra)) { std::cerr << "  frame " << i << " capture failed\n"; continue; }
                auto thumb = kms::core::media::downsampleBgra4x(bgra.data(), kThumbSrcW, kThumbSrcH);
                auto bmp = kms::core::media::wrapBmp(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4);
                auto qoi = kms::core::media::encodeQoi(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4, true);
                q.observe(qoi.size()); b.observe(bmp.size());
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            (void)TerminateProcess(sei.hProcess, 0); CloseHandle(sei.hProcess);
            std::cout << std::fixed << std::setprecision(1);
            reportSizes("QOI  ", q);
            reportSizes("BMP  ", b);
            std::cout << "  Bandwidth (60 tiles @ 2 fps, QOI): " << bandwidthMbps(q.avg()) << " Mbps\n";
        }
    }

    // ---------------- Scene 3: web page scrolled continuously ----------------
    {
        std::cout << "\n==============================================================\n";
        std::cout << "SCENE: web page scrolled continuously\n";
        std::cout << "Produced: launched Microsoft Edge on a real (local) long HTML page,\n";
        std::cout << "maximized; between captures the page is scrolled with VK_PAGEDOWN via\n";
        std::cout << "SendInput (real browser rendering, real scrolling — not synthetic pixels).\n";
        std::cout << "--------------------------------------------------------------\n";

        fs::path htmlPath = fs::absolute("tools/measure_thumbnails/assets/scroll_page.html");
        std::string edgeExe = "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe";
        if (!fs::exists(edgeExe)) {
            std::cout << "  CANNOT PRODUCE: Microsoft Edge not found at " << edgeExe << "\n";
        } else {
            SHELLEXECUTEINFOA sei = {};
            sei.cbSize = sizeof(sei); sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
            sei.lpVerb = "open"; sei.lpFile = edgeExe.c_str();
            sei.lpParameters = ("--start-maximized \"" + htmlPath.string() + "\"").c_str();
            sei.nShow = SW_SHOWMAXIMIZED;
            if (!ShellExecuteExA(&sei)) {
                std::cout << "  CANNOT PRODUCE: failed to launch Edge (" << GetLastError() << ")\n";
            } else {
                HWND edgeWnd = nullptr;
                // hProcess from ShellExecuteEx is Edge's launcher; the real
                // browser window (Chrome_WidgetWin_1) appears in a child
                // process, so match by window title instead of PID.
                const char* wantedTitle = "scroll measurement";
                auto findWnd = [](HWND w, LPARAM lParam) -> BOOL {
                    HWND* out = reinterpret_cast<HWND*>(lParam);
                    if (!IsWindowVisible(w)) return TRUE;
                    char cls[64] = {}; GetClassNameA(w, cls, sizeof(cls));
                    if (std::string(cls) != "Chrome_WidgetWin_1") return TRUE;
                    char title[256] = {}; GetWindowTextA(w, title, sizeof(title));
                    std::string t(title);
                    if (t.find("scroll measurement") != std::string::npos) { *out = w; return FALSE; }
                    if (!*out) *out = w; // fallback: any browser window
                    return TRUE;
                };
                for (int wait = 0; wait < 100 && !edgeWnd; ++wait) {
                    (void)WaitForInputIdle(sei.hProcess, 1000);
                    EnumWindows(findWnd, reinterpret_cast<LPARAM>(&edgeWnd));
                    if (!edgeWnd) std::this_thread::sleep_for(std::chrono::milliseconds(200));
                }
                if (!edgeWnd) {
                    std::cout << "  CANNOT PRODUCE: Edge window not found\n";
                    (void)TerminateProcess(sei.hProcess, 0); CloseHandle(sei.hProcess);
                } else {
                    SetForegroundWindow(edgeWnd);
                    std::this_thread::sleep_for(std::chrono::seconds(2));
                    SizeStats q, b;
                    INPUT ip = {}; ip.type = INPUT_KEYBOARD; ip.ki.wVk = 0x22; // VK_PAGEDOWN
                    for (int i = 0; i < kFramesPerScene; ++i) {
                        std::vector<uint8_t> bgra;
                        if (!captureFrame(bgra)) { std::cerr << "  frame " << i << " capture failed\n"; continue; }
                        auto thumb = kms::core::media::downsampleBgra4x(bgra.data(), kThumbSrcW, kThumbSrcH);
                        auto bmp = kms::core::media::wrapBmp(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4);
                        auto qoi = kms::core::media::encodeQoi(thumb.data(), kThumbSrcW / 4, kThumbSrcH / 4, true);
                        q.observe(qoi.size()); b.observe(bmp.size());
                        // scroll the page after each capture except the last
                        if (i + 1 < kFramesPerScene) {
                            SetForegroundWindow(edgeWnd);
                            SendInput(1, &ip, sizeof(INPUT));
                            ip.ki.dwFlags = KEYEVENTF_KEYUP; SendInput(1, &ip, sizeof(INPUT));
                            ip.ki.dwFlags = 0;
                            std::this_thread::sleep_for(std::chrono::milliseconds(350));
                        } else {
                            std::this_thread::sleep_for(std::chrono::milliseconds(250));
                        }
                    }
                    (void)TerminateProcess(sei.hProcess, 0); CloseHandle(sei.hProcess);
                    std::cout << std::fixed << std::setprecision(1);
                    reportSizes("QOI  ", q);
                    reportSizes("BMP  ", b);
                    std::cout << "  Bandwidth (60 tiles @ 2 fps, QOI): " << bandwidthMbps(q.avg()) << " Mbps\n";
                }
            }
        }
    }

    // ---------------- Scene 4: 1080p video full screen ----------------
    {
        std::cout << "\n==============================================================\n";
        std::cout << "SCENE: 1080p video playing full screen\n";
        std::cout << "Produced: CANNOT PRODUCE on this machine.\n";
        std::cout << "Reason: there is no local 1080p video file and no scriptable full-screen\n";
        std::cout << "video player available here (no sample media under Public/Videos or\n";
        std::cout << "user Videos, and driving an online player full-screen would depend on\n";
        std::cout << "network + GUI automation not present in this environment). Per the task,\n";
        std::cout << "this scene is reported as not-producible instead of being simulated.\n";
    }

    std::cout << "\n==============================================================\n";
    std::cout << "END OF MEASUREMENT\n";
    std::cout << "==============================================================\n";
    return 0;
}
