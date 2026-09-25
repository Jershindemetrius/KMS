#include "platform/interface/PlatformFactory.hpp"
#include "WindowsSystemInfo.hpp"
#include "WindowsScreenCapture.hpp"
#include "WindowsRemoteInput.hpp"
#include "WindowsClipboardControl.hpp"
#include "WindowsAppRestriction.hpp"
#include "WindowsProcessManager.hpp"
#include "WindowsSessionManager.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace kms::platform::windows {

class WindowsPermissions : public IPermissions {
public:
    bool hasScreenRecordingPermission() override {
        HDC hdc = ::GetDC(nullptr);
        if (!hdc) return false;
        int bpp = ::GetDeviceCaps(hdc, BITSPIXEL);
        ::ReleaseDC(nullptr, hdc);
        return bpp > 0;
    }

    bool hasAccessibilityPermission() override {
        HANDLE hToken = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
            return false;
        }
        TOKEN_ELEVATION elevation;
        DWORD cbSize = sizeof(TOKEN_ELEVATION);
        BOOL isElevated = FALSE;
        if (::GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &cbSize)) {
            isElevated = elevation.TokenIsElevated != 0;
        }
        ::CloseHandle(hToken);
        return isElevated != FALSE;
    }

    bool isRunningAsAdministrator() override {
        BOOL isAdmin = FALSE;
        PSID adminGroup = nullptr;
        SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
        if (AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                    DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &adminGroup)) {
            CheckTokenMembership(nullptr, adminGroup, &isAdmin);
            FreeSid(adminGroup);
        }
        return isAdmin != FALSE;
    }

    core::Result<void> requestPermissions() override { return core::Result<void>::ok(); }
};

} // namespace kms::platform::windows

namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() {
    return std::make_unique<windows::WindowsScreenCapture>();
}

std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() {
    return std::make_unique<windows::WindowsRemoteInput>();
}

std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() {
    return std::make_unique<windows::WindowsClipboardControl>();
}

std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() {
    return std::make_unique<windows::WindowsAppRestriction>();
}

std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() {
    return std::make_unique<windows::WindowsSystemInfo>();
}

std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() {
    return std::make_unique<windows::WindowsProcessManager>();
}

std::unique_ptr<IPermissions> PlatformFactory::createPermissions() {
    return std::make_unique<windows::WindowsPermissions>();
}

std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() {
    return std::make_unique<windows::WindowsSessionManager>();
}

} // namespace kms::platform
#endif
