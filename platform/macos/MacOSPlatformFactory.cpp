#include "platform/interface/PlatformFactory.hpp"
#include "MacOSPlatformImplementations.hpp"
#include "MacOSCredentialStore.hpp"

namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() {
    return std::make_unique<macos::MacOSScreenCapture>();
}

std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() {
    return std::make_unique<macos::MacOSRemoteInput>();
}

std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() {
    return std::make_unique<macos::MacOSClipboardControl>();
}

std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() {
    return std::make_unique<macos::MacOSAppRestriction>();
}

std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() {
    return std::make_unique<macos::MacOSSystemInfo>();
}

std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() {
    return std::make_unique<macos::MacOSProcessManager>();
}

std::unique_ptr<IPermissions> PlatformFactory::createPermissions() {
    return std::make_unique<macos::MacOSPermissions>();
}

std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() {
    return std::make_unique<macos::MacOSSessionManager>();
}

std::unique_ptr<ICredentialStore> PlatformFactory::createCredentialStore() {
    return std::make_unique<macos::MacOSCredentialStore>();
}

} // namespace kms::platform

