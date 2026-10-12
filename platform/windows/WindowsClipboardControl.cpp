#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsClipboardControl.hpp"
#include <vector>
#include <thread>
#include <chrono>

namespace kms::platform::windows {

// Helper to open clipboard with retry loop to handle transient locks by other apps
static bool openClipboardWithRetry(HWND hWnd, int retries = 10, int delayMs = 5) {
    for (int i = 0; i < retries; ++i) {
        if (OpenClipboard(hWnd)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
    }
    return false;
}

WindowsClipboardControl::WindowsClipboardControl() = default;

WindowsClipboardControl::~WindowsClipboardControl() {
    m_isLocked = false;
    stopWatchdogInternal();
}

void WindowsClipboardControl::stopWatchdogInternal() {
    std::thread threadToJoin;
    {
        std::lock_guard<std::mutex> lock(m_watchdogMutex);
        if (!m_watchdogThread.joinable()) {
            return;
        }
        m_watchdogStop = true;
        m_watchdogCv.notify_all();
        threadToJoin = std::move(m_watchdogThread);
    }

    if (threadToJoin.joinable()) {
        if (std::this_thread::get_id() != threadToJoin.get_id()) {
            threadToJoin.join();
        } else {
            threadToJoin.detach();
        }
    }
}

core::Result<void> WindowsClipboardControl::lockClipboard() {
    auto clearRes = clearClipboard();
    if (!clearRes.isOk()) {
        return clearRes;
    }
    m_isLocked = true;
    {
        std::lock_guard<std::mutex> lock(m_watchdogMutex);
        if (!m_watchdogThread.joinable()) {
            m_watchdogStop = false;
            m_watchdogThread = std::thread(&WindowsClipboardControl::watchdogLoop, this);
        }
    }
    return core::Result<void>::ok();
}

void WindowsClipboardControl::watchdogLoop() {
    while (!m_watchdogStop.load(std::memory_order_relaxed)) {
        {
            std::unique_lock<std::mutex> lock(m_watchdogMutex);
            if (m_watchdogCv.wait_for(lock, std::chrono::seconds(1), [this] {
                return m_watchdogStop.load(std::memory_order_relaxed) || !m_isLocked.load(std::memory_order_relaxed);
            })) {
                break;
            }
        }
        if (m_isLocked.load(std::memory_order_relaxed) && !m_watchdogStop.load(std::memory_order_relaxed)) {
            (void)clearClipboard();
        }
    }
}

core::Result<void> WindowsClipboardControl::unlockClipboard() {
    m_isLocked = false;
    stopWatchdogInternal();
    return core::Result<void>::ok();
}

bool WindowsClipboardControl::isClipboardLocked() const noexcept {
    return m_isLocked.load(std::memory_order_relaxed);
}

core::Result<void> WindowsClipboardControl::clearClipboard() {
    if (!openClipboardWithRetry(nullptr)) {
        return core::Result<void>::error("Unable to open clipboard for clearing (clipboard locked by another process)");
    }

    BOOL emptied = EmptyClipboard();
    CloseClipboard();

    if (!emptied) {
        return core::Result<void>::error("EmptyClipboard failed");
    }
    return core::Result<void>::ok();
}

core::Result<std::string> WindowsClipboardControl::getText() {
    if (m_isLocked.load(std::memory_order_relaxed)) {
        return core::Result<std::string>::ok("");
    }

    if (!openClipboardWithRetry(nullptr)) {
        return core::Result<std::string>::error("Unable to open clipboard (clipboard locked by another process)");
    }

    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (!hData) {
        CloseClipboard();
        return core::Result<std::string>::ok("");
    }

    auto* pWide = static_cast<const wchar_t*>(GlobalLock(hData));
    if (!pWide) {
        CloseClipboard();
        return core::Result<std::string>::ok("");
    }

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, pWide, -1, nullptr, 0, nullptr, nullptr);
    std::string result;
    if (utf8Len > 1) {
        result.resize(utf8Len - 1);
        WideCharToMultiByte(CP_UTF8, 0, pWide, -1, result.data(), utf8Len, nullptr, nullptr);
    }

    GlobalUnlock(hData);
    CloseClipboard();

    return core::Result<std::string>::ok(result);
}

core::Result<void> WindowsClipboardControl::setText(std::string_view text) {
    if (m_isLocked.load(std::memory_order_relaxed)) {
        return core::Result<void>::error("Clipboard is locked by active lab policy");
    }

    int wideLen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wideLen <= 0) {
        return clearClipboard();
    }

    HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, (wideLen + 1) * sizeof(wchar_t));
    if (!hGlob) {
        return core::Result<void>::error("Failed to allocate global memory for clipboard");
    }

    auto* pDest = static_cast<wchar_t*>(GlobalLock(hGlob));
    if (!pDest) {
        GlobalFree(hGlob);
        return core::Result<void>::error("Failed to lock global memory for clipboard");
    }
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), pDest, wideLen);
    pDest[wideLen] = L'\0';
    GlobalUnlock(hGlob);

    if (!openClipboardWithRetry(nullptr)) {
        GlobalFree(hGlob);
        return core::Result<void>::error("Unable to open clipboard (clipboard locked by another process)");
    }

    EmptyClipboard();
    HANDLE hResult = SetClipboardData(CF_UNICODETEXT, hGlob);
    CloseClipboard();

    if (!hResult) {
        GlobalFree(hGlob);
        return core::Result<void>::error("SetClipboardData failed");
    }

    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
