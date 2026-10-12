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
#include "core/common/Types.hpp"
#include <algorithm>
#include <vector>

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

            // Open with PROCESS_QUERY_LIMITED_INFORMATION (avoids failing on elevated processes unlike PROCESS_VM_READ)
            HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe32.th32ProcessID);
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
        return core::Result<void>::error("Cannot terminate system critical process (PID 0/4)");
    }

    if (pid == GetCurrentProcessId()) {
        return core::Result<void>::error("Cannot terminate the KMS agent process itself");
    }

    // Protect critical Windows system processes and KMS agent from being terminated
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe32{};
        pe32.dwSize = sizeof(pe32);
        if (Process32FirstW(hSnap, &pe32)) {
            do {
                if (pe32.th32ProcessID == pid) {
                    std::wstring name = pe32.szExeFile;
                    std::transform(name.begin(), name.end(), name.begin(), ::towlower);
                    static const std::vector<std::wstring> criticalNames = {
                        L"smss.exe", L"csrss.exe", L"wininit.exe", L"services.exe",
                        L"lsass.exe", L"svchost.exe", L"winlogon.exe", L"explorer.exe",
                        L"dwm.exe", L"fontdrvhost.exe", L"sihost.exe", L"taskhostw.exe",
                        L"kms-agent.exe", L"kms-server.exe", L"system"
                    };
                    for (const auto& crit : criticalNames) {
                        if (name == crit) {
                            CloseHandle(hSnap);
                            char nameBuf[MAX_PATH]{};
                            WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, nameBuf, sizeof(nameBuf), nullptr, nullptr);
                            return core::Result<void>::error("Cannot terminate protected system process: " +
                                std::string(nameBuf));
                        }
                    }
                    break;
                }
            } while (Process32NextW(hSnap, &pe32));
        }
        CloseHandle(hSnap);
    }

    HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!hProcess) {
        return core::Result<void>::error("Unable to open process for termination (Access Denied or Process Exited)");
    }

    BOOL res = TerminateProcess(hProcess, 1);
    CloseHandle(hProcess);

    if (!res) {
        return core::Result<void>::error("TerminateProcess failed");
    }

    return core::Result<void>::ok();
}

bool WindowsProcessManager::isProcessRunning(std::string_view processName) {
    auto procs = getRunningProcesses();
    for (const auto& p : procs) {
        // Case-insensitive: "Chrome.exe" must match policy entry "chrome.exe".
        if (core::iequals(p.processName, processName)) return true;
    }
    return false;
}

} // namespace kms::platform::windows
#endif
