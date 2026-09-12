#pragma once

#include "IScreenCapture.hpp"
#include "IRemoteInput.hpp"
#include "IClipboardControl.hpp"
#include "IAppRestriction.hpp"
#include "ISystemInfo.hpp"
#include "IProcessManager.hpp"
#include "IPermissions.hpp"
#include "ISessionManager.hpp"
#include <memory>

namespace kms::platform {

class PlatformFactory {
public:
    [[nodiscard]] static std::unique_ptr<IScreenCapture> createScreenCapture();
    [[nodiscard]] static std::unique_ptr<IRemoteInput> createRemoteInput();
    [[nodiscard]] static std::unique_ptr<IClipboardControl> createClipboardControl();
    [[nodiscard]] static std::unique_ptr<IAppRestriction> createAppRestriction();
    [[nodiscard]] static std::unique_ptr<ISystemInfo> createSystemInfo();
    [[nodiscard]] static std::unique_ptr<IProcessManager> createProcessManager();
    [[nodiscard]] static std::unique_ptr<IPermissions> createPermissions();
    [[nodiscard]] static std::unique_ptr<ISessionManager> createSessionManager();
};

} // namespace kms::platform
