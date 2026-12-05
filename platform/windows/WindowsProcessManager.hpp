#pragma once

#include "platform/interface/IProcessManager.hpp"
#include <functional>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace kms::platform::windows {

#ifdef _WIN32
struct ProcessManagerTestHooks {
    std::function<HANDLE(DWORD, BOOL, DWORD)> openProcess;
    std::function<BOOL(HANDLE, UINT)> terminateProcess;
    std::function<BOOL(HANDLE, DWORD, LPWSTR, PDWORD)> queryFullProcessImageName;
    std::function<BOOL(HANDLE, LPDWORD)> getExitCodeProcess;
};
#endif

class WindowsProcessManager : public IProcessManager {
public:
    WindowsProcessManager() = default;
    ~WindowsProcessManager() override = default;

    [[nodiscard]] std::vector<ProcessItem> getRunningProcesses() override;
    [[nodiscard]] core::Result<void> terminateProcess(uint32_t pid) override;
    [[nodiscard]] bool isProcessRunning(std::string_view processName) override;

    static bool isCriticalSystemProcess(std::string_view name);

#ifdef _WIN32
    static void setTestHooks(const ProcessManagerTestHooks* hooks);
#endif
};

} // namespace kms::platform::windows

