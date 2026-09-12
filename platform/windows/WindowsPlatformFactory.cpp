#include "platform/interface/PlatformFactory.hpp"
#include "WindowsSystemInfo.hpp"
#include "WindowsScreenCapture.hpp"
#include "WindowsRemoteInput.hpp"
#include "WindowsClipboardControl.hpp"
#include "WindowsAppRestriction.hpp"
#include "WindowsProcessManager.hpp"
#include "WindowsSessionManager.hpp"

#ifdef _WIN32

namespace kms::platform::windows {

class WindowsPermissions : public IPermissions {
public:
    bool hasScreenRecordingPermission() override { return true; }
    bool hasAccessibilityPermission() override { return true; }
    bool isRunningAsAdministrator() override { return true; }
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
