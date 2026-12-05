#pragma once

#include "core/common/Result.hpp"
#include <cstdint>
#include <string_view>

namespace kms::platform {

enum class MouseButton {
    Left,
    Right,
    Middle
};

enum class KeyState {
    Down,
    Up
};

class IRemoteInput {
public:
    virtual ~IRemoteInput() = default;

    [[nodiscard]] virtual core::Result<void> injectMouseMove(int x, int y) = 0;
    [[nodiscard]] virtual core::Result<void> injectMouseButton(MouseButton button, KeyState state, int x, int y) = 0;
    [[nodiscard]] virtual core::Result<void> injectKey(uint32_t virtualKey, KeyState state) = 0;
    [[nodiscard]] virtual core::Result<void> injectText(std::string_view text) = 0;
    [[nodiscard]] virtual core::Result<void> injectScroll(int deltaX, int deltaY, int x, int y) = 0;
    [[nodiscard]] virtual core::Result<void> resetInputState() { return core::Result<void>::ok(); }
    virtual void cancel() {}
};

} // namespace kms::platform
