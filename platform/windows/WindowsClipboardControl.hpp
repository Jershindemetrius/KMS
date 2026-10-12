#pragma once

#include "platform/interface/IClipboardControl.hpp"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>

#include <functional>

namespace kms::platform::windows {

struct ClipboardTestHooks {
    std::function<int(void* hwnd)> openClipboardHook;
    std::function<int()> closeClipboardHook;
    std::function<int()> emptyClipboardHook;
    std::function<void*(uint32_t format, void* hMem)> setClipboardDataHook;
    std::function<void*(uint32_t format)> getClipboardDataHook;
    std::function<void*(uint32_t flags, size_t bytes)> globalAllocHook;
    std::function<void*(void* hMem)> globalLockHook;
    std::function<int(void* hMem)> globalUnlockHook;
    std::function<void*(void* hMem)> globalFreeHook;
    std::function<size_t(void* hMem)> globalSizeHook;
    std::function<uint32_t()> getLastErrorHook;
};

class WindowsClipboardControl : public IClipboardControl {
public:
    static constexpr size_t MAX_CLIPBOARD_TEXT_BYTES = 4 * 1024 * 1024; // 4 MB limit

    WindowsClipboardControl();
    ~WindowsClipboardControl() override;

    [[nodiscard]] core::Result<void> lockClipboard() override;
    [[nodiscard]] core::Result<void> unlockClipboard() override;
    [[nodiscard]] bool isClipboardLocked() const noexcept override;
    [[nodiscard]] core::Result<void> clearClipboard() override;
    [[nodiscard]] core::Result<std::string> getText() override;
    [[nodiscard]] core::Result<void> setText(std::string_view text) override;

    void setTestHooks(const ClipboardTestHooks* hooks) noexcept { m_hooks = hooks; }

private:
    void watchdogLoop();
    void stopWatchdogInternal();

    const ClipboardTestHooks* m_hooks{nullptr};
    std::atomic<bool> m_isLocked{false};
    std::mutex m_watchdogMutex;
    std::condition_variable m_watchdogCv;
    std::thread m_watchdogThread;
    std::atomic<bool> m_watchdogStop{false};
};

} // namespace kms::platform::windows
