#pragma once

#include "platform/interface/IClipboardControl.hpp"
#include <atomic>

namespace kms::platform::windows {

class WindowsClipboardControl : public IClipboardControl {
public:
    WindowsClipboardControl() = default;
    ~WindowsClipboardControl() override = default;

    [[nodiscard]] core::Result<void> lockClipboard() override;
    [[nodiscard]] core::Result<void> unlockClipboard() override;
    [[nodiscard]] bool isClipboardLocked() const noexcept override;
    [[nodiscard]] core::Result<void> clearClipboard() override;
    [[nodiscard]] core::Result<std::string> getText() override;
    [[nodiscard]] core::Result<void> setText(std::string_view text) override;

private:
    std::atomic<bool> m_isLocked{false};
};

} // namespace kms::platform::windows
