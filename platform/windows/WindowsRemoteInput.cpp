#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsRemoteInput.hpp"

namespace kms::platform::windows {

core::Result<void> WindowsRemoteInput::injectMouseMove(int x, int y) {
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
        return core::Result<void>::error("Invalid virtual screen dimensions");
    }

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = static_cast<LONG>(((x - vLeft) * 65535) / (vWidth > 1 ? (vWidth - 1) : 1));
    input.mi.dy = static_cast<LONG>(((y - vTop) * 65535) / (vHeight > 1 ? (vHeight - 1) : 1));
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;

    UINT sent = SendInput(1, &input, sizeof(INPUT));
    if (sent == 0) {
        return core::Result<void>::error("SendInput mouse move failed");
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectMouseButton(MouseButton button, KeyState state, int x, int y) {
    INPUT input{};
    input.type = INPUT_MOUSE;

    DWORD flags = 0;

    // Only move mouse if explicit valid coordinates (>= 0) are provided
    if (x >= 0 && y >= 0) {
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

        if (vWidth > 0 && vHeight > 0) {
            input.mi.dx = static_cast<LONG>(((x - vLeft) * 65535) / (vWidth > 1 ? (vWidth - 1) : 1));
            input.mi.dy = static_cast<LONG>(((y - vTop) * 65535) / (vHeight > 1 ? (vHeight - 1) : 1));
            flags |= MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        }
    }

    // Determine button event flag
    if (button == MouseButton::Left) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    } else if (button == MouseButton::Right) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    } else if (button == MouseButton::Middle) {
        flags |= (state == KeyState::Down) ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    }

    input.mi.dwFlags = flags;

    UINT sent = SendInput(1, &input, sizeof(INPUT));
    if (sent == 0) {
        return core::Result<void>::error("SendInput mouse button failed");
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectKey(uint32_t virtualKey, KeyState state) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(virtualKey);
    input.ki.dwFlags = (state == KeyState::Up) ? KEYEVENTF_KEYUP : 0;

    UINT sent = SendInput(1, &input, sizeof(INPUT));
    if (sent == 0) {
        return core::Result<void>::error("SendInput key event failed");
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectText(std::string_view text) {    if (text.empty()) {
        return core::Result<void>::ok();
    }

    int wideLen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wideLen <= 0) {
        return core::Result<void>::error("UTF-8 text conversion failed");
    }

    std::wstring wideStr(wideLen, 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wideStr.data(), wideLen);

    for (wchar_t ch : wideStr) {
        INPUT inputs[2]{};
        // Key down
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wScan = ch;
        inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;

        // Key up
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wScan = ch;
        inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;

        UINT sent = SendInput(2, inputs, sizeof(INPUT));
        if (sent != 2) {
            return core::Result<void>::error("SendInput unicode text failed (incomplete input dispatch)");
        }
    }

    return core::Result<void>::ok();
}

core::Result<void> WindowsRemoteInput::injectScroll(int deltaX, int deltaY, int x, int y) {
    // Position first so the wheel event lands on the right window.
    if (x >= 0 && y >= 0) {
        (void)injectMouseMove(x, y);
    }
    if (deltaX == 0 && deltaY == 0) {
        return core::Result<void>::ok();
    }
    // Windows wheel units: WHEEL_DELTA (120) per notch.
    auto sendWheel = [](DWORD flags, LONG data) -> core::Result<void> {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.mouseData = static_cast<DWORD>(data);
        input.mi.dwFlags = flags;
        if (SendInput(1, &input, sizeof(INPUT)) == 0) {
            return core::Result<void>::error("SendInput scroll failed");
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
