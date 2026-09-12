#pragma once

#include "core/common/Result.hpp"
#include <vector>
#include <string>

namespace kms::platform {

class IAppRestriction {
public:
    virtual ~IAppRestriction() = default;

    [[nodiscard]] virtual core::Result<void> applyRestrictions(
        const std::vector<std::string>& blockedApps,
        const std::vector<std::string>& allowedApps,
        bool blockAppSwitching
    ) = 0;
    
    [[nodiscard]] virtual core::Result<void> clearRestrictions() = 0;
    [[nodiscard]] virtual bool isRestrictionActive() const noexcept = 0;
};

} // namespace kms::platform
