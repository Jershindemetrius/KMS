#pragma once

#include "core/common/Result.hpp"

namespace kms::platform {

class IPermissions {
public:
    virtual ~IPermissions() = default;

    [[nodiscard]] virtual bool hasScreenRecordingPermission() = 0;
    [[nodiscard]] virtual bool hasAccessibilityPermission() = 0;
    [[nodiscard]] virtual bool isRunningAsAdministrator() = 0;
    [[nodiscard]] virtual core::Result<void> requestPermissions() = 0;
};

} // namespace kms::platform
