#pragma once

#include "core/common/Result.hpp"
#include <string>
#include <string_view>

namespace kms::platform {

class IClipboardControl {
public:
    virtual ~IClipboardControl() = default;

    [[nodiscard]] virtual core::Result<void> lockClipboard() = 0;
    [[nodiscard]] virtual core::Result<void> unlockClipboard() = 0;
    [[nodiscard]] virtual bool isClipboardLocked() const noexcept = 0;
    [[nodiscard]] virtual core::Result<void> clearClipboard() = 0;
    [[nodiscard]] virtual core::Result<std::string> getText() = 0;
    [[nodiscard]] virtual core::Result<void> setText(std::string_view text) = 0;
};

} // namespace kms::platform
