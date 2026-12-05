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

#include "WindowsRemoteInput.hpp"
#include <algorithm>
#include <cmath>
#include <string>

namespace kms::platform::windows {

namespace {

UINT callSendInput(const RemoteInputTestHooks* hooks, UINT count, LPINPUT pInputs) {
    if (hooks && hooks->sendInputHook) {
        return hooks->sendInputHook(count, static_cast<void*>(pInputs), sizeof(INPUT));
    }
    return SendInput(count, pInputs, sizeof(INPUT));
}

int callGetSystemMetrics(const RemoteInputTestHooks* hooks, int nIndex) {
    if (hooks && hooks->getSystemMetricsHook) {
        return hooks->getSystemMetricsHook(nIndex);
    }
    return GetSystemMetrics(nIndex);
}

} // namespace

WindowsRemoteInput::WindowsRemoteInput() = default;

WindowsRemoteInput::~WindowsRemoteInput() {
    m_stopRequested = true;
    (void)resetInputState();
}

void WindowsRemoteInput::cancel() {
    m_stopRequested = true;
    (void)resetInputState();
}

core::Result<void> WindowsRemoteInput::resetInputState() {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    for (uint32_t vk : m_heldKeys) {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = static_cast<WORD>(vk);
        input.ki.dwFlags = KEYEVENTF_KEYUP;
        (void)callSendInput(m_hooks, 1, &input);
    }
    m_heldKeys.clear();

    // Release all physical/virtual modifier keys to avoid stuck keys on session disconnect
    const WORD modifiers[] = { VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
                               VK_SHIFT,   VK_LSHIFT,   VK_RSHIFT,
                               VK_MENU,    VK_LMENU,    VK_RMENU,
                               VK_LWIN,    VK_RWIN };
    for (WORD vk : modifiers) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            INPUT input{};
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = vk;
            input.ki.dwFlags = KEYEVENTF_KEYUP;
            (void)callSendInput(m_hooks, 1, &input);
        }
    }

    for (MouseButton btn : m_heldButtons) {
        INPUT input{};
        input.type = INPUT_MOUSE;
        if (btn == MouseButton::Left) input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
        else if (btn == MouseButton::Right) input.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
        else if (btn == MouseButton::Middle) input.mi.dwFlags = MOUSEEVENTF_MIDDLEUP;
        (void)callSendInput(m_hooks, 1, &input);
    }
    m_heldButtons.clear();
    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::verifyDesktopAccessible() {
    HDESK hDesk = nullptr;
    if (m_hooks && m_hooks->openInputDesktopHook) {
        hDesk = static_cast<HDESK>(m_hooks->openInputDesktopHook(0, FALSE, DESKTOP_READOBJECTS));
    } else {
        hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    }

    if (!hDesk) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        return core::Result<void>::error("Target desktop unavailable or locked (Win32 error: " + std::to_string(err) + ")");
    }

    if (m_hooks && m_hooks->closeDesktopHook) {
        m_hooks->closeDesktopHook(static_cast<void*>(hDesk));
    } else {
        CloseDesktop(hDesk);
    }
    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectMouseMove(int x, int y) {
    if (m_stopRequested.load()) {
        return core::Result<void>::error("Remote input operation cancelled");
    }

    auto deskRes = verifyDesktopAccessible();
    if (!deskRes.isOk()) {
        return deskRes;
    }

    int vLeft = callGetSystemMetrics(m_hooks, SM_XVIRTUALSCREEN);
    int vTop = callGetSystemMetrics(m_hooks, SM_YVIRTUALSCREEN);
    int vWidth = callGetSystemMetrics(m_hooks, SM_CXVIRTUALSCREEN);
    int vHeight = callGetSystemMetrics(m_hooks, SM_CYVIRTUALSCREEN);

    if (vWidth <= 0 || vHeight <= 0) {
        vLeft = 0;
        vTop = 0;
        vWidth = callGetSystemMetrics(m_hooks, SM_CXSCREEN);
        vHeight = callGetSystemMetrics(m_hooks, SM_CYSCREEN);
    }

    if (vWidth <= 0 || vHeight <= 0) {
        return core::Result<void>::error("Invalid virtual screen dimensions");
    }

    // Clamp coordinates to virtual screen bounds and use 64-bit arithmetic to prevent integer overflow
    int64_t clampedX = std::clamp(static_cast<int64_t>(x), static_cast<int64_t>(vLeft), static_cast<int64_t>(vLeft + vWidth - 1));
    int64_t clampedY = std::clamp(static_cast<int64_t>(y), static_cast<int64_t>(vTop), static_cast<int64_t>(vTop + vHeight - 1));
    int64_t denomX = vWidth > 1 ? (vWidth - 1) : 1;
    int64_t denomY = vHeight > 1 ? (vHeight - 1) : 1;

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = static_cast<LONG>(((clampedX - vLeft) * 65535LL) / denomX);
    input.mi.dy = static_cast<LONG>(((clampedY - vTop) * 65535LL) / denomY);
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;

    UINT sent = callSendInput(m_hooks, 1, &input);
    if (sent == 0) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return core::Result<void>::error("SendInput blocked: Access denied by Windows UIPI or secure desktop (Win32 error: 5)");
        }
        return core::Result<void>::error("SendInput mouse move failed (Win32 error: " + std::to_string(err) + ")");
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectMouseButton(MouseButton button, KeyState state, int x, int y) {
    if (m_stopRequested.load()) {
        return core::Result<void>::error("Remote input operation cancelled");
    }

    auto deskRes = verifyDesktopAccessible();
    if (!deskRes.isOk()) {
        return deskRes;
    }

    INPUT input{};
    input.type = INPUT_MOUSE;

    DWORD flags = 0;

    // Move mouse if coordinates are valid
    if (x >= 0 && y >= 0) {
        int vLeft = callGetSystemMetrics(m_hooks, SM_XVIRTUALSCREEN);
        int vTop = callGetSystemMetrics(m_hooks, SM_YVIRTUALSCREEN);
        int vWidth = callGetSystemMetrics(m_hooks, SM_CXVIRTUALSCREEN);
        int vHeight = callGetSystemMetrics(m_hooks, SM_CYVIRTUALSCREEN);

        if (vWidth <= 0 || vHeight <= 0) {
            vLeft = 0;
            vTop = 0;
            vWidth = callGetSystemMetrics(m_hooks, SM_CXSCREEN);
            vHeight = callGetSystemMetrics(m_hooks, SM_CYSCREEN);
        }

        if (vWidth > 0 && vHeight > 0) {
            int64_t clampedX = std::clamp(static_cast<int64_t>(x), static_cast<int64_t>(vLeft), static_cast<int64_t>(vLeft + vWidth - 1));
            int64_t clampedY = std::clamp(static_cast<int64_t>(y), static_cast<int64_t>(vTop), static_cast<int64_t>(vTop + vHeight - 1));
            int64_t denomX = vWidth > 1 ? (vWidth - 1) : 1;
            int64_t denomY = vHeight > 1 ? (vHeight - 1) : 1;

            input.mi.dx = static_cast<LONG>(((clampedX - vLeft) * 65535LL) / denomX);
            input.mi.dy = static_cast<LONG>(((clampedY - vTop) * 65535LL) / denomY);
            flags |= MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        }
    }

    if (button == MouseButton::Left) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    } else if (button == MouseButton::Right) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    } else if (button == MouseButton::Middle) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    } else {
        return core::Result<void>::error("Invalid mouse button specified");
    }

    input.mi.dwFlags = flags;

    UINT sent = callSendInput(m_hooks, 1, &input);
    if (sent == 0) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return core::Result<void>::error("SendInput blocked: Access denied by Windows UIPI or secure desktop (Win32 error: 5)");
        }
        return core::Result<void>::error("SendInput mouse button failed (Win32 error: " + std::to_string(err) + ")");
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (state == KeyState::Down) {
            m_heldButtons.insert(button);
        } else {
            m_heldButtons.erase(button);
        }
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectKey(uint32_t virtualKey, KeyState state) {
    if (m_stopRequested.load()) {
        return core::Result<void>::error("Remote input operation cancelled");
    }

    auto deskRes = verifyDesktopAccessible();
    if (!deskRes.isOk()) {
        return deskRes;
    }

    if (virtualKey < 1 || virtualKey > 255) {
        return core::Result<void>::error("Invalid virtual key code: must be between 1 and 255");
    }

    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(virtualKey);
    input.ki.dwFlags = (state == KeyState::Up) ? KEYEVENTF_KEYUP : 0;

    UINT sent = callSendInput(m_hooks, 1, &input);
    if (sent == 0) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return core::Result<void>::error("SendInput blocked: Access denied by Windows UIPI or secure desktop (Win32 error: 5)");
        }
        return core::Result<void>::error("SendInput key event failed (Win32 error: " + std::to_string(err) + ")");
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (state == KeyState::Down) {
            m_heldKeys.insert(virtualKey);
        } else {
            m_heldKeys.erase(virtualKey);
        }
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectText(std::string_view text) {
    if (m_stopRequested.load()) {
        return core::Result<void>::error("Remote input operation cancelled");
    }

    if (text.empty()) {
        return core::Result<void>::ok();
    }

    if (text.size() > MAX_TEXT_INJECTION_BYTES) {
        return core::Result<void>::error("Text payload exceeds maximum limit of 4096 bytes");
    }

    auto deskRes = verifyDesktopAccessible();
    if (!deskRes.isOk()) {
        return deskRes;
    }

    int wideLen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wideLen <= 0) {
        DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
        return core::Result<void>::error("Invalid UTF-8 encoding in text injection request (Win32 error: " + std::to_string(err) + ")");
    }

    std::wstring wideStr(wideLen, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wideStr.data(), wideLen);

    // Validate UTF-16 surrogate pairs integrity
    for (size_t i = 0; i < wideStr.size(); ++i) {
        wchar_t ch = wideStr[i];
        if (ch >= 0xD800 && ch <= 0xDBFF) { // High surrogate
            if (i + 1 >= wideStr.size() || wideStr[i + 1] < 0xDC00 || wideStr[i + 1] > 0xDFFF) {
                return core::Result<void>::error("Malformed UTF-16: Unpaired high surrogate");
            }
            ++i; // Skip low surrogate
        } else if (ch >= 0xDC00 && ch <= 0xDFFF) {
            return core::Result<void>::error("Malformed UTF-16: Unpaired low surrogate");
        }
    }

    size_t charsInjected = 0;
    size_t i = 0;
    while (i < wideStr.size()) {
        if (m_stopRequested.load()) {
            return core::Result<void>::error("Text injection cancelled during operation: injected " +
                std::to_string(charsInjected) + " of " + std::to_string(wideStr.size()) + " characters");
        }

        wchar_t ch = wideStr[i];

        // Handle newlines: map \r\n and \n to VK_RETURN for standard application compatibility
        if (ch == L'\r') {
            if (i + 1 < wideStr.size() && wideStr[i + 1] == L'\n') {
                i += 2;
                charsInjected += 2;
            } else {
                i += 1;
                charsInjected += 1;
            }
            auto keyRes = injectKey(VK_RETURN, KeyState::Down);
            if (!keyRes.isOk()) {
                return core::Result<void>::error("Partial text injection: failed on newline: " + keyRes.error());
            }
            (void)injectKey(VK_RETURN, KeyState::Up);
            continue;
        } else if (ch == L'\n') {
            i += 1;
            charsInjected += 1;
            auto keyRes = injectKey(VK_RETURN, KeyState::Down);
            if (!keyRes.isOk()) {
                return core::Result<void>::error("Partial text injection: failed on newline: " + keyRes.error());
            }
            (void)injectKey(VK_RETURN, KeyState::Up);
            continue;
        }

        // Handle supplementary Unicode characters (surrogate pairs)
        if (ch >= 0xD800 && ch <= 0xDBFF) {
            wchar_t high = ch;
            wchar_t low = wideStr[i + 1];

            INPUT inputs[4]{};
            inputs[0].type = INPUT_KEYBOARD;
            inputs[0].ki.wScan = high;
            inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;

            inputs[1].type = INPUT_KEYBOARD;
            inputs[1].ki.wScan = high;
            inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

            inputs[2].type = INPUT_KEYBOARD;
            inputs[2].ki.wScan = low;
            inputs[2].ki.dwFlags = KEYEVENTF_UNICODE;

            inputs[3].type = INPUT_KEYBOARD;
            inputs[3].ki.wScan = low;
            inputs[3].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

            UINT sent = callSendInput(m_hooks, 4, inputs);
            if (sent != 4) {
                return core::Result<void>::error("Partial text injection: successfully injected " +
                    std::to_string(charsInjected) + " of " + std::to_string(wideStr.size()) + " characters before SendInput failure");
            }
            charsInjected += 2;
            i += 2;
            continue;
        }

        // Standard Unicode BMP character
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wScan = ch;
        inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;

        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wScan = ch;
        inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

        UINT sent = callSendInput(m_hooks, 2, inputs);
        if (sent != 2) {
            return core::Result<void>::error("Partial text injection: successfully injected " +
                std::to_string(charsInjected) + " of " + std::to_string(wideStr.size()) + " characters before SendInput failure");
        }
        charsInjected += 1;
        i += 1;
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectScroll(int deltaX, int deltaY, int x, int y) {
    if (m_stopRequested.load()) {
        return core::Result<void>::error("Remote input operation cancelled");
    }

    auto deskRes = verifyDesktopAccessible();
    if (!deskRes.isOk()) {
        return deskRes;
    }

    if (std::abs(deltaX) > 12000 || std::abs(deltaY) > 12000) {
        return core::Result<void>::error("Scroll delta exceeds supported range");
    }

    if (x >= 0 && y >= 0) {
        (void)injectMouseMove(x, y);
    }

    if (deltaX == 0 && deltaY == 0) {
        return core::Result<void>::ok();
    }

    auto sendWheel = [this](DWORD flags, LONG data) -> core::Result<void> {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.mouseData = static_cast<DWORD>(data);
        input.mi.dwFlags = flags;
        UINT sent = callSendInput(m_hooks, 1, &input);
        if (sent == 0) {
            DWORD err = (m_hooks && m_hooks->getLastErrorHook) ? m_hooks->getLastErrorHook() : GetLastError();
            if (err == ERROR_ACCESS_DENIED) {
                return core::Result<void>::error("SendInput blocked: Access denied by Windows UIPI or secure desktop (Win32 error: 5)");
            }
            return core::Result<void>::error("SendInput scroll failed (Win32 error: " + std::to_string(err) + ")");
        }
        return core::Result<void>::ok();
    };

    if (deltaY != 0) {
        auto r = sendWheel(MOUSEEVENTF_WHEEL, static_cast<LONG>(deltaY));
        if (!r.isOk()) return r;
    }

    if (deltaX != 0) {
        auto r = sendWheel(MOUSEEVENTF_HWHEEL, static_cast<LONG>(deltaX));
        if (!r.isOk()) return r;
    }

    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
