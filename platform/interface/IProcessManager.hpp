#pragma once

#include "core/common/Result.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <string_view>

namespace kms::platform {

struct ProcessItem {
    uint32_t pid{0};
    std::string processName;
    std::string executablePath;
    double cpuUsagePercent{0.0};
    uint64_t memoryUsageBytes{0};
};

class IProcessManager {
public:
    virtual ~IProcessManager() = default;

    [[nodiscard]] virtual std::vector<ProcessItem> getRunningProcesses() = 0;
    [[nodiscard]] virtual core::Result<void> terminateProcess(uint32_t pid) = 0;
    [[nodiscard]] virtual bool isProcessRunning(std::string_view processName) = 0;
};

} // namespace kms::platform
