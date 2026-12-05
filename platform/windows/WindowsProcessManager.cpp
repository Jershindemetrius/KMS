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
#include <filesystem>

namespace kms::platform::windows {

static const ProcessManagerTestHooks* s_procMgrHooks = nullptr;

void WindowsProcessManager::setTestHooks(const ProcessManagerTestHooks* hooks) {
    s_procMgrHooks = hooks;
}

bool WindowsProcessManager::isCriticalSystemProcess(std::string_view name) {
    static const char* const criticalNames[] = {
        "smss.exe", "csrss.exe", "wininit.exe", "services.exe",
        "lsass.exe", "svchost.exe", "winlogon.exe", "explorer.exe",
        "dwm.exe", "fontdrvhost.exe", "sihost.exe", "taskhostw.exe",
        "shellexperiencehost.exe", "searchhost.exe", "ctfmon.exe",
        "conhost.exe", "kms-agent.exe", "kms-server.exe",
        "kms-console.exe", "kms_unit_tests.exe", "kms-setup.exe",
        "system"
    };
    for (const auto* crit : criticalNames) {
        if (core::iequals(name, crit)) return true;
        std::string_view critView(crit);
        if (critView.ends_with(".exe") && core::iequals(name, critView.substr(0, critView.size() - 4))) {
            return true;
        }
    }
    return false;
}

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

    // Retain process handle immediately to eliminate PID reuse races
    HANDLE hProcess = nullptr;
    if (s_procMgrHooks && s_procMgrHooks->openProcess) {
        hProcess = s_procMgrHooks->openProcess(
            PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    } else {
        hProcess = OpenProcess(
            PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    }

    if (!hProcess) {
        DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return core::Result<void>::error("Access denied opening process " + std::to_string(pid) + " for termination");
        }
        if (err == ERROR_INVALID_PARAMETER) {
            return core::Result<void>::error("Process " + std::to_string(pid) + " not found or already exited");
        }
        return core::Result<void>::error("Unable to open process " + std::to_string(pid) + " (Win32 Error " + std::to_string(err) + ")");
    }

    struct HandleGuard {
        HANDLE h;
        ~HandleGuard() {
            if (h && (!s_procMgrHooks || !s_procMgrHooks->openProcess)) {
                CloseHandle(h);
            }
        }
    } guard{hProcess};

    // Query full image name directly via retained handle
    wchar_t fullPath[MAX_PATH]{};
    DWORD size = MAX_PATH;
    std::string exeName;
    BOOL queryOk = FALSE;
    if (s_procMgrHooks && s_procMgrHooks->queryFullProcessImageName) {
        queryOk = s_procMgrHooks->queryFullProcessImageName(hProcess, 0, fullPath, &size);
    } else {
        queryOk = QueryFullProcessImageNameW(hProcess, 0, fullPath, &size);
    }

    if (queryOk) {
        std::filesystem::path p(fullPath);
        exeName = p.filename().string();
    }

    if (!exeName.empty() && isCriticalSystemProcess(exeName)) {
        return core::Result<void>::error("Cannot terminate protected system process: " + exeName);
    }

    // Terminate via retained handle
    BOOL termOk = FALSE;
    if (s_procMgrHooks && s_procMgrHooks->terminateProcess) {
        termOk = s_procMgrHooks->terminateProcess(hProcess, 1);
    } else {
        termOk = TerminateProcess(hProcess, 1);
    }

    if (!termOk) {
        DWORD err = GetLastError();
        DWORD exitCode = 0;
        BOOL exitOk = FALSE;
        if (s_procMgrHooks && s_procMgrHooks->getExitCodeProcess) {
            exitOk = s_procMgrHooks->getExitCodeProcess(hProcess, &exitCode);
        } else {
            exitOk = GetExitCodeProcess(hProcess, &exitCode);
        }

        // Process exit between open and terminate is a normal race condition
        if (exitOk && exitCode != STILL_ACTIVE) {
            return core::Result<void>::ok();
        }
        if (err == ERROR_ACCESS_DENIED) {
            return core::Result<void>::error("Access denied terminating process " + std::to_string(pid));
        }
        return core::Result<void>::error("TerminateProcess failed for PID " + std::to_string(pid) + " (Win32 Error " + std::to_string(err) + ")");
    }

    return core::Result<void>::ok();
}

bool WindowsProcessManager::isProcessRunning(std::string_view processName) {
    if (processName.empty()) return false;
    std::string target(processName);
    size_t start = target.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return false;
    size_t end = target.find_last_not_of(" \t\r\n");
    target = target.substr(start, end - start + 1);

    bool hasExe = target.size() > 4 && target.rfind(".exe") == (target.size() - 4);
    std::string targetWithExe = hasExe ? target : (target + ".exe");
    std::string targetStem = hasExe ? target.substr(0, target.size() - 4) : target;

    auto procs = getRunningProcesses();
    for (const auto& p : procs) {
        if (core::iequals(p.processName, target) ||
            core::iequals(p.processName, targetWithExe) ||
            core::iequals(p.processName, targetStem)) {
            return true;
        }
    }
    return false;
}

} // namespace kms::platform::windows
#endif

