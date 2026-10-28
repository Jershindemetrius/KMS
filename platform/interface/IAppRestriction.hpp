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

    // Administrator override: immediately releases all restrictions regardless of policy state.
    // Returns true if override was applied (was active), false if no restrictions were active.
    [[nodiscard]] virtual bool administratorOverrideRelease() = 0;
};

} // namespace kms::platform
