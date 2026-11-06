#pragma once

#include "platform/interface/IRemoteInput.hpp"
#include <atomic>
#include <functional>
#include <mutex>
#include <set>

namespace kms::platform::windows {

struct RemoteInputTestHooks {
    std::function<uint32_t(uint32_t count, void* pInputs, int cbSize)> sendInputHook;
    std::function<void*(uint32_t flags, int inherit, uint32_t access)> openInputDesktopHook;
    std::function<int(void* hDesk)> closeDesktopHook;
    std::function<int(int nIndex)> getSystemMetricsHook;
    std::function<uint32_t()> getLastErrorHook;
};

class WindowsRemoteInput : public IRemoteInput {
public:
    static constexpr size_t MAX_TEXT_INJECTION_BYTES = 4096; // 4 KB limit for text injection payloads

    WindowsRemoteInput();
    ~WindowsRemoteInput() override;

    [[nodiscard]] core::Result<void> injectMouseMove(int x, int y) override;
    [[nodiscard]] core::Result<void> injectMouseButton(MouseButton button, KeyState state, int x, int y) override;
    [[nodiscard]] core::Result<void> injectKey(uint32_t virtualKey, KeyState state) override;
    [[nodiscard]] core::Result<void> injectText(std::string_view text) override;
    [[nodiscard]] core::Result<void> injectScroll(int deltaX, int deltaY, int x, int y) override;

    [[nodiscard]] core::Result<void> resetInputState() override;
    void cancel() override;

    void setTestHooks(const RemoteInputTestHooks* hooks) noexcept { m_hooks = hooks; }

private:
    [[nodiscard]] core::Result<void> verifyDesktopAccessible();

    const RemoteInputTestHooks* m_hooks{nullptr};
    std::atomic<bool> m_stopRequested{false};
    std::mutex m_stateMutex;
    std::set<uint32_t> m_heldKeys;
    std::set<MouseButton> m_heldButtons;
};

} // namespace kms::platform::windows
