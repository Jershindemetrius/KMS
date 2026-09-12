#include "platform/interface/PlatformFactory.hpp"

#if defined(__linux__) && !defined(__APPLE__)

namespace kms::platform {

std::unique_ptr<IScreenCapture> PlatformFactory::createScreenCapture() { return nullptr; }
std::unique_ptr<IRemoteInput> PlatformFactory::createRemoteInput() { return nullptr; }
std::unique_ptr<IClipboardControl> PlatformFactory::createClipboardControl() { return nullptr; }
std::unique_ptr<IAppRestriction> PlatformFactory::createAppRestriction() { return nullptr; }
std::unique_ptr<ISystemInfo> PlatformFactory::createSystemInfo() { return nullptr; }
std::unique_ptr<IProcessManager> PlatformFactory::createProcessManager() { return nullptr; }
std::unique_ptr<IPermissions> PlatformFactory::createPermissions() { return nullptr; }
std::unique_ptr<ISessionManager> PlatformFactory::createSessionManager() { return nullptr; }

} // namespace kms::platform
#endif
