#pragma once

#include "IScreenCapture.hpp"
#include "IRemoteInput.hpp"
#include "IClipboardControl.hpp"
#include "IAppRestriction.hpp"
#include "ISystemInfo.hpp"
#include "IProcessManager.hpp"
#include "IPermissions.hpp"
#include "ISessionManager.hpp"
#include "ICredentialStore.hpp"
#include <memory>

namespace kms::platform {

/**
 * @brief Platform Abstraction Layer (PAL) Factory.
 *
 * Provides factory methods for OS-specific subsystem implementations.
 *
 * @note CONTRACT: Any factory method may return `nullptr` if the underlying subsystem
 * is unsupported on the current host operating system, if required display servers
 * or hardware interfaces are unavailable (e.g. headless Linux without X11 or Wayland),
 * or if running in an unmapped platform environment.
 * All callers MUST perform null-checks before dereferencing returned pointers.
 */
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
    [[nodiscard]] static std::unique_ptr<ICredentialStore> createCredentialStore();
};


} // namespace kms::platform
