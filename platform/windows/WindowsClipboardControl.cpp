#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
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
#include <algorithm>

namespace kms::platform::windows {

namespace {

class ScopedClipboard {
public:
    ScopedClipboard(const ClipboardTestHooks* hooks, HWND hWnd = nullptr, int maxRetries = 10, int initialDelayMs = 5)
        : m_hooks(hooks)
    {
        int delay = initialDelayMs;
        for (int i = 0; i < maxRetries; ++i) {
            BOOL res = FALSE;
            if (m_hooks && m_hooks->openClipboardHook) {
                res = static_cast<BOOL>(m_hooks->openClipboardHook(reinterpret_cast<void*>(hWnd)));
            } else {
                res = OpenClipboard(hWnd);
            }
            if (res) {
                m_opened = true;
                return;
            }
            m_lastError = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
            if (i < maxRetries - 1) {
                std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                delay = (std::min)(delay * 2, 50); // Bounded exponential backoff up to 50ms per step
            }
        }
    }

    ~ScopedClipboard() {
        if (m_opened) {
            if (m_hooks && m_hooks->closeClipboardHook) {
                m_hooks->closeClipboardHook();
            } else {
                CloseClipboard();
            }
        }
    }

    [[nodiscard]] bool isOpened() const noexcept { return m_opened; }
    [[nodiscard]] DWORD lastError() const noexcept { return m_lastError; }

private:
    const ClipboardTestHooks* m_hooks{nullptr};
    bool m_opened{false};
    DWORD m_lastError{0};
};

} // namespace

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
    ScopedClipboard clip(m_hooks, nullptr);
    if (!clip.isOpened()) {
        DWORD err = clip.lastError();
        std::string desc = (err == ERROR_ACCESS_DENIED)
            ? "Access denied or desktop unavailable"
            : "Clipboard locked by another process";
        return core::Result<void>::error("Unable to open clipboard for clearing: " + desc + " (Win32 error: " + std::to_string(err) + ")");
    }

    BOOL emptied = FALSE;
    if (m_hooks && m_hooks->emptyClipboardHook) {
        emptied = static_cast<BOOL>(m_hooks->emptyClipboardHook());
    } else {
        emptied = EmptyClipboard();
    }

    if (!emptied) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        return core::Result<void>::error("EmptyClipboard failed (Win32 error: " + std::to_string(err) + ")");
    }
    return core::Result<void>::ok();
}

core::Result<std::string> WindowsClipboardControl::getText() {
    if (m_isLocked.load(std::memory_order_relaxed)) {
        return core::Result<std::string>::ok("");
    }

    ScopedClipboard clip(m_hooks, nullptr);
    if (!clip.isOpened()) {
        DWORD err = clip.lastError();
        std::string desc = (err == ERROR_ACCESS_DENIED)
            ? "Access denied or desktop unavailable"
            : "Clipboard locked by another process";
        return core::Result<std::string>::error("Unable to open clipboard: " + desc + " (Win32 error: " + std::to_string(err) + ")");
    }

    HANDLE hData = nullptr;
    if (m_hooks && m_hooks->getClipboardDataHook) {
        hData = static_cast<HANDLE>(m_hooks->getClipboardDataHook(CF_UNICODETEXT));
    } else {
        hData = GetClipboardData(CF_UNICODETEXT);
    }

    if (!hData) {
        return core::Result<std::string>::ok("");
    }

    SIZE_T memSize = 0;
    if (m_hooks && m_hooks->globalSizeHook) {
        memSize = m_hooks->globalSizeHook(static_cast<void*>(hData));
    } else {
        memSize = GlobalSize(hData);
    }

    const wchar_t* pWide = nullptr;
    if (m_hooks && m_hooks->globalLockHook) {
        pWide = static_cast<const wchar_t*>(m_hooks->globalLockHook(static_cast<void*>(hData)));
    } else {
        pWide = static_cast<const wchar_t*>(GlobalLock(hData));
    }

    if (!pWide) {
        return core::Result<std::string>::ok("");
    }

    // Determine string length bounded by allocated memory block to prevent reading past buffer
    size_t maxWchars = (memSize > 0) ? (memSize / sizeof(wchar_t)) : 0;
    size_t actualWchars = 0;
    if (maxWchars > 0) {
        actualWchars = wcsnlen(pWide, maxWchars);
    } else {
        actualWchars = wcslen(pWide);
    }

    std::string result;
    if (actualWchars > 0) {
        int utf8Len = WideCharToMultiByte(CP_UTF8, 0, pWide, static_cast<int>(actualWchars), nullptr, 0, nullptr, nullptr);
        if (utf8Len > 0) {
            result.resize(utf8Len);
            WideCharToMultiByte(CP_UTF8, 0, pWide, static_cast<int>(actualWchars), result.data(), utf8Len, nullptr, nullptr);
        }
    }

    if (m_hooks && m_hooks->globalUnlockHook) {
        m_hooks->globalUnlockHook(static_cast<void*>(hData));
    } else {
        GlobalUnlock(hData);
    }

    return core::Result<std::string>::ok(result);
}

core::Result<void> WindowsClipboardControl::setText(std::string_view text) {
    if (m_isLocked.load(std::memory_order_relaxed)) {
        return core::Result<void>::error("Clipboard is locked by active lab policy");
    }

    if (text.size() > MAX_CLIPBOARD_TEXT_BYTES) {
        return core::Result<void>::error("Clipboard payload exceeds maximum permitted size of 4 MB");
    }

    int wideLen = 0;
    if (!text.empty()) {
        wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wideLen <= 0) {
            DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
            return core::Result<void>::error("Invalid UTF-8 encoding in clipboard text (Win32 error: " + std::to_string(err) + ")");
        }
    }

    // Allocate global moveable memory block including null terminator
    size_t allocBytes = (static_cast<size_t>(wideLen) + 1) * sizeof(wchar_t);
    HGLOBAL hGlob = nullptr;
    if (m_hooks && m_hooks->globalAllocHook) {
        hGlob = static_cast<HGLOBAL>(m_hooks->globalAllocHook(GMEM_MOVEABLE, allocBytes));
    } else {
        hGlob = GlobalAlloc(GMEM_MOVEABLE, allocBytes);
    }

    if (!hGlob) {
        return core::Result<void>::error("Failed to allocate global memory for clipboard (allocation failure)");
    }

    wchar_t* pDest = nullptr;
    if (m_hooks && m_hooks->globalLockHook) {
        pDest = static_cast<wchar_t*>(m_hooks->globalLockHook(static_cast<void*>(hGlob)));
    } else {
        pDest = static_cast<wchar_t*>(GlobalLock(hGlob));
    }

    if (!pDest) {
        if (m_hooks && m_hooks->globalFreeHook) {
            m_hooks->globalFreeHook(static_cast<void*>(hGlob));
        } else {
            GlobalFree(hGlob);
        }
        return core::Result<void>::error("Failed to lock global memory for clipboard");
    }

    if (wideLen > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), pDest, wideLen);
    }
    pDest[wideLen] = L'\0';

    if (m_hooks && m_hooks->globalUnlockHook) {
        m_hooks->globalUnlockHook(static_cast<void*>(hGlob));
    } else {
        GlobalUnlock(hGlob);
    }

    ScopedClipboard clip(m_hooks, nullptr);
    if (!clip.isOpened()) {
        if (m_hooks && m_hooks->globalFreeHook) {
            m_hooks->globalFreeHook(static_cast<void*>(hGlob));
        } else {
            GlobalFree(hGlob);
        }
        DWORD err = clip.lastError();
        std::string desc = (err == ERROR_ACCESS_DENIED)
            ? "Access denied or desktop unavailable"
            : "Clipboard locked by another process";
        return core::Result<void>::error("Unable to open clipboard: " + desc + " (Win32 error: " + std::to_string(err) + ")");
    }

    BOOL emptied = FALSE;
    if (m_hooks && m_hooks->emptyClipboardHook) {
        emptied = static_cast<BOOL>(m_hooks->emptyClipboardHook());
    } else {
        emptied = EmptyClipboard();
    }

    if (!emptied) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        if (m_hooks && m_hooks->globalFreeHook) {
            m_hooks->globalFreeHook(static_cast<void*>(hGlob));
        } else {
            GlobalFree(hGlob);
        }
        return core::Result<void>::error("EmptyClipboard failed (Win32 error: " + std::to_string(err) + ")");
    }

    HANDLE hResult = nullptr;
    if (m_hooks && m_hooks->setClipboardDataHook) {
        hResult = static_cast<HANDLE>(m_hooks->setClipboardDataHook(CF_UNICODETEXT, static_cast<void*>(hGlob)));
    } else {
        hResult = SetClipboardData(CF_UNICODETEXT, hGlob);
    }

    if (!hResult) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        // If SetClipboardData fails, the system does NOT take ownership. We must free hGlob.
        if (m_hooks && m_hooks->globalFreeHook) {
            m_hooks->globalFreeHook(static_cast<void*>(hGlob));
        } else {
            GlobalFree(hGlob);
        }
        return core::Result<void>::error("SetClipboardData failed (Win32 error: " + std::to_string(err) + ")");
    }

    // Success: Windows system owns hGlob. Do NOT call GlobalFree(hGlob).
    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
