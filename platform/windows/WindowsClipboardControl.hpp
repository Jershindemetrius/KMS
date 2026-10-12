#pragma once

#include "platform/interface/IClipboardControl.hpp"
#include <atomic>
#include <thread>
#include <mutex>

namespace kms::platform::windows {

class WindowsClipboardControl : public IClipboardControl {
public:
    WindowsClipboardControl();
    ~WindowsClipboardControl() override;

    [[nodiscard]] core::Result<void> lockClipboard() override;
    [[nodiscard]] core::Result<void> unlockClipboard() override;
    [[nodiscard]] bool isClipboardLocked() const noexcept override;
    [[nodiscard]] core::Result<void> clearClipboard() override;
    [[nodiscard]] core::Result<std::string> getText() override;
    [[nodiscard]] core::Result<void> setText(std::string_view text) override;

private:
    void watchdogLoop();

    std::atomic<bool> m_isLocked{false};
    std::mutex m_watchdogMutex;
    std::thread m_watchdogThread;
    std::atomic<bool> m_watchdogStop{false};
};

} // namespace kms::platform::windows
