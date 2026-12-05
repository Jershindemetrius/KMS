#include "platform/interface/PlatformFactory.hpp"
#include "core/logging/Logger.hpp"

namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() {
    core::Logger::instance().error("PlatformFactory: createScreenCapture() fallback called - unsupported OS platform or missing display server");
    return nullptr;
}
std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() {
    core::Logger::instance().error("PlatformFactory: createRemoteInput() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() {
    core::Logger::instance().error("PlatformFactory: createClipboardControl() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() {
    core::Logger::instance().error("PlatformFactory: createAppRestriction() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() {
    core::Logger::instance().error("PlatformFactory: createSystemInfo() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() {
    core::Logger::instance().error("PlatformFactory: createProcessManager() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<IPermissions> PlatformFactory::createPermissions() {
    core::Logger::instance().error("PlatformFactory: createPermissions() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() {
    core::Logger::instance().error("PlatformFactory: createSessionManager() fallback called - unsupported OS platform");
    return nullptr;
}
std::unique_ptr<ICredentialStore> PlatformFactory::createCredentialStore() {
    core::Logger::instance().error("PlatformFactory: createCredentialStore() fallback called - unsupported OS platform");
    return nullptr;
}

} // namespace kms::platform

