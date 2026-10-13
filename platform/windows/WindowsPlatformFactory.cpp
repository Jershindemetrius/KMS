#include "platform/interface/PlatformFactory.hpp"
#include "WindowsSystemInfo.hpp"
#include "WindowsScreenCapture.hpp"
#include "WindowsRemoteInput.hpp"
#include "WindowsClipboardControl.hpp"
#include "WindowsAppRestriction.hpp"
#include "WindowsProcessManager.hpp"
#include "WindowsSessionManager.hpp"
#include "WindowsCredentialStore.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace kms::platform::windows {

class WindowsPermissions : public IPermissions {
public:
    bool hasScreenRecordingPermission() override {
        // Probe whether the interactive desktop is accessible for reading
        HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (hDesk) {
            CloseDesktop(hDesk);
            return true;
        }
        return false;
    }

    bool hasAccessibilityPermission() override {
        // Accessibility requires interaction with the active input desktop
        HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_CREATEWINDOW | DESKTOP_WRITEOBJECTS);
        if (hDesk) {
            CloseDesktop(hDesk);
            return true;
        }
        return false;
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

    core::Result<void> requestPermissions() override {
        if (!isRunningAsAdministrator()) {
            return core::Result<void>::err("Administrator elevation (UAC) required to enforce full lab security policies");
        }
        if (!hasScreenRecordingPermission() || !hasAccessibilityPermission()) {
            return core::Result<void>::err("Active input desktop is inaccessible (process running in non-interactive session or service without desktop access)");
        }
        return core::Result<void>::ok();
    }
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

std::unique_ptr<ICredentialStore> PlatformFactory::createCredentialStore() {
    return std::make_unique<windows::WindowsCredentialStore>();
}

} // namespace kms::platform
#endif

