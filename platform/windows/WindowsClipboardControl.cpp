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

namespace kms::platform::windows {

core::Result<void> WindowsClipboardControl::lockClipboard() {
    auto clearRes = clearClipboard();
    if (!clearRes.isOk()) {
        return clearRes;
    }
    m_isLocked = true;
    return core::Result<void>::ok();
}

core::Result<void> WindowsClipboardControl::unlockClipboard() {
    m_isLocked = false;
    return core::Result<void>::ok();
}

bool WindowsClipboardControl::isClipboardLocked() const noexcept {
    return m_isLocked;
}

core::Result<void> WindowsClipboardControl::clearClipboard() {
    if (!OpenClipboard(nullptr)) {
        return core::Result<void>::error("Unable to open clipboard for clearing");
    }

    BOOL emptied = EmptyClipboard();
    CloseClipboard();
    if (!emptied) {
        return core::Result<void>::error("EmptyClipboard failed");
    }
    return core::Result<void>::ok();
}

core::Result<std::string> WindowsClipboardControl::getText() {
    if (m_isLocked) {
        return core::Result<std::string>::ok("");
    }

    if (!OpenClipboard(nullptr)) {
        return core::Result<std::string>::error("Unable to open clipboard");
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
    if (m_isLocked) {
        return core::Result<void>::error("Clipboard is locked by active lab policy");
    }

    int wideLen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wideLen <= 0) {
        return clearClipboard();
    }

    if (!OpenClipboard(nullptr)) {
        return core::Result<void>::error("Unable to open clipboard");
    }

    EmptyClipboard();

    HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, (wideLen + 1) * sizeof(wchar_t));
    if (!hGlob) {
        CloseClipboard();
        return core::Result<void>::error("Failed to allocate global memory for clipboard");
    }

    auto* pDest = static_cast<wchar_t*>(GlobalLock(hGlob));
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), pDest, wideLen);
    pDest[wideLen] = L'\0';
    GlobalUnlock(hGlob);

    SetClipboardData(CF_UNICODETEXT, hGlob);
    CloseClipboard();

    return core::Result<void>::ok();
}

} // namespace kms::platform::windows
#endif
