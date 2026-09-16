#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

#include "WindowsProcessManager.hpp"
#include <algorithm>

namespace kms::platform::windows {

std::vector<ProcessItem> WindowsProcessManager::getRunningProcesses() {
    std::vector<ProcessItem> processes;

    HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnapshot == INVALID_HANDLE_VALUE) {
        return processes;
    }

    PROCESSENTRY32W pe32{};
    pe32.dwSize = sizeof(PROCESSENTRY32W);

    if (Process32FirstW(hSnapshot, &pe32)) {
        do {
            ProcessItem item;
            item.pid = pe32.th32ProcessID;

            // Process Name UTF-8 conversion
            int nameLen = WideCharToMultiByte(CP_UTF8, 0, pe32.szExeFile, -1, nullptr, 0, nullptr, nullptr);
            if (nameLen > 1) {
                item.processName.resize(nameLen - 1);
                WideCharToMultiByte(CP_UTF8, 0, pe32.szExeFile, -1, item.processName.data(), nameLen, nullptr, nullptr);
            }

            // Memory Usage via PROCESS_QUERY_LIMITED_INFORMATION
            HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pe32.th32ProcessID);
            if (hProcess) {
                PROCESS_MEMORY_COUNTERS pmc{};
                if (GetProcessMemoryInfo(hProcess, &pmc, sizeof(pmc))) {
                    item.memoryUsageBytes = pmc.WorkingSetSize;
                }

                wchar_t fullPath[MAX_PATH]{};
                DWORD size = MAX_PATH;
                if (QueryFullProcessImageNameW(hProcess, 0, fullPath, &size)) {
                    int pathLen = WideCharToMultiByte(CP_UTF8, 0, fullPath, -1, nullptr, 0, nullptr, nullptr);
                    if (pathLen > 1) {
                        item.executablePath.resize(pathLen - 1);
                        WideCharToMultiByte(CP_UTF8, 0, fullPath, -1, item.executablePath.data(), pathLen, nullptr, nullptr);
                    }
                }
                CloseHandle(hProcess);
            }

            processes.push_back(std::move(item));
        } while (Process32NextW(hSnapshot, &pe32));
    }

    CloseHandle(hSnapshot);
    return processes;
}

core::Result<void> WindowsProcessManager::terminateProcess(uint32_t pid) {
    if (pid == 0 || pid == 4) {
        return core::Result<void>::error("Cannot terminate system critical process");
    }

    HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!hProcess) {
        return core::Result<void>::error("Unable to open process for termination (Access Denied or Process Exited)");
    }

    BOOL res = TerminateProcess(hProcess, 1);
    CloseHandle(hProcess);

    if (!res) {
        return core::Result<void>::error("TerminateProcess call failed");
    }

    return core::Result<void>::ok();
}

bool WindowsProcessManager::isProcessRunning(std::string_view processName) {
    auto procs = getRunningProcesses();
    std::string search = std::string(processName);
    std::transform(search.begin(), search.end(), search.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    for (const auto& p : procs) {
        std::string pName = p.processName;
        std::transform(pName.begin(), pName.end(), pName.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (pName == search) {
            return true;
        }
    }
    return false;
}

} // namespace kms::platform::windows
#endif
