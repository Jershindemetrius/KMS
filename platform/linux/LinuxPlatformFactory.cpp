#include "platform/interface/PlatformFactory.hpp"
#include "LinuxPlatformImplementations.hpp"
#include "LinuxWaylandScreenCapture.hpp"
#include "LinuxCredentialStore.hpp"
#include <cstdlib>
#include <cstring>

#if defined(__linux__) && !defined(__APPLE__)

namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() {
    const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
    const char* sessionType = std::getenv("XDG_SESSION_TYPE");
    bool isWayland = (waylandDisplay != nullptr && waylandDisplay[0] != '\0') ||
                     (sessionType != nullptr && std::strcmp(sessionType, "wayland") == 0);

    if (isWayland) {
        return std::make_unique<linux_pal::LinuxWaylandScreenCapture>();
    }
    return std::make_unique<linux_pal::LinuxScreenCapture>();
}

std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() {
    return std::make_unique<linux_pal::LinuxRemoteInput>();
}

std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() {
    return std::make_unique<linux_pal::LinuxClipboardControl>();
}

std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() {
    return std::make_unique<linux_pal::LinuxAppRestriction>();
}

std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() {
    return std::make_unique<linux_pal::LinuxSystemInfo>();
}

std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() {
    return std::make_unique<linux_pal::LinuxProcessManager>();
}

std::unique_ptr<IPermissions> PlatformFactory::createPermissions() {
    return std::make_unique<linux_pal::LinuxPermissions>();
}

std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() {
    return std::make_unique<linux_pal::LinuxSessionManager>();
}

std::unique_ptr<ICredentialStore> PlatformFactory::createCredentialStore() {
    return std::make_unique<linux_pal::LinuxCredentialStore>();
}

} // namespace kms::platform
#else
namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() { return nullptr; }
std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() { return nullptr; }
std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() { return nullptr; }
std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() { return nullptr; }
std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() { return nullptr; }
std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() { return nullptr; }
std::unique_ptr<IPermissions> PlatformFactory::createPermissions() { return nullptr; }
std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() { return nullptr; }
std::unique_ptr<ICredentialStore> PlatformFactory::createCredentialStore() { return nullptr; }

} // namespace kms::platform
#endif
