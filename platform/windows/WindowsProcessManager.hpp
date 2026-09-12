#pragma once

#include "platform/interface/IProcessManager.hpp"

namespace kms::platform::windows {

class WindowsProcessManager : public IProcessManager {
public:
    WindowsProcessManager() = default;
    ~WindowsProcessManager() override = default;

    [[nodiscard]] std::vector<ProcessItem> getRunningProcesses() override;
    [[nodiscard]] core::Result<void> terminateProcess(uint32_t pid) override;
    [[nodiscard]] bool isProcessRunning(std::string_view processName) override;
};

} // namespace kms::platform::windows
