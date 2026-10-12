#pragma once

#include "platform/interface/IRemoteInput.hpp"

namespace kms::platform::windows {

class WindowsRemoteInput : public IRemoteInput {
public:
    WindowsRemoteInput() = default;
    ~WindowsRemoteInput() override = default;

    [[nodiscard]] core::Result<void> injectMouseMove(int x, int y) override;
    [[nodiscard]] core::Result<void> injectMouseButton(MouseButton button, KeyState state, int x, int y) override;
    [[nodiscard]] core::Result<void> injectKey(uint32_t virtualKey, KeyState state) override;
    [[nodiscard]] core::Result<void> injectText(std::string_view text) override;
    [[nodiscard]] core::Result<void> injectScroll(int deltaX, int deltaY, int x, int y) override;
};

} // namespace kms::platform::windows
