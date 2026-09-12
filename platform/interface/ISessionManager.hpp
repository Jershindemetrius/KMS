#pragma once

#include "core/common/Result.hpp"
#include <string_view>

namespace kms::platform {

class ISessionManager {
public:
    virtual ~ISessionManager() = default;

    [[nodiscard]] virtual core::Result<void> lockScreen(std::string_view lockMessage) = 0;
    [[nodiscard]] virtual core::Result<void> unlockScreen() = 0;
    [[nodiscard]] virtual bool isScreenLocked() const noexcept = 0;
    [[nodiscard]] virtual core::Result<void> displayBroadcastMessage(std::string_view title, std::string_view body) = 0;
};

} // namespace kms::platform
