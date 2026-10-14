#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <string>
#include <vector>
#include <filesystem>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")

namespace fs = std::filesystem;

// Terminate running processes by executable name
static void killProcessByName(const std::wstring& processName) {
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) return;

    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(PROCESSENTRY32W);

    if (Process32FirstW(hSnap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, processName.c_str()) == 0) {
                HANDLE hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (hProc) {
                    TerminateProcess(hProc, 0);
                    CloseHandle(hProc);
                }
            }
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
}

// Unregister from Windows Add/Remove Programs (Registry)
static void removeRegistryEntries() {
    const wchar_t* subKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KarunyaMonitoringSystem";
    
    // Remove Add/Remove Programs registration
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, subKey);
    RegDeleteKeyW(HKEY_CURRENT_USER, subKey);

    // Remove Student Agent and Server auto-start Run keys
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");
}

// Remove Desktop and Start Menu Shortcuts
static void removeShortcuts() {
    const std::vector<std::wstring> shortcutNames = {
        L"Karunya Monitoring System.lnk",
        L"Karunya Monitoring System (Faculty Console).lnk",
        L"Karunya Monitoring System (Student Agent).lnk",
        L"Karunya Monitoring System (Admin Console).lnk",
        L"Karunya Monitoring System Console.lnk",
        L"Karunya Monitoring System Agent.lnk",
        L"Karunya Monitoring System Server.lnk",
        L"Uninstall Karunya Monitoring System.lnk",
        L"Uninstall KMS.lnk"
    };

    // User Desktop
    wchar_t desktopPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath))) {
        for (const auto& name : shortcutNames) {
            std::error_code ec;
            fs::remove(fs::path(desktopPath) / name, ec);
        }
    }

    // Public / Common Desktop
    wchar_t commonDesktop[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, 0, commonDesktop))) {
        for (const auto& name : shortcutNames) {
            std::error_code ec;
            fs::remove(fs::path(commonDesktop) / name, ec);
        }
    }

    // Start Menu Shortcuts
    wchar_t progPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, progPath))) {
        std::error_code ec;
        fs::remove_all(fs::path(progPath) / "Karunya Monitoring System", ec);
    }
    wchar_t userProgPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, userProgPath))) {
        std::error_code ec;
        fs::remove_all(fs::path(userProgPath) / "Karunya Monitoring System", ec);
    }
}

// Remove Windows Defender Firewall Rules
static void removeFirewallRules() {
    system("netsh advfirewall firewall delete rule name=\"KMS Server API (TCP)\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery Beacon (UDP)\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Lab Server HTTP/WS\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery UDP In\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery UDP Out\" >nul 2>&1");
}

int WINAPI WinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, LPSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    // 1. Check for silent mode (/S, -s, /silent, /quiet)
    bool isSilent = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (_wcsicmp(arg.c_str(), L"/S") == 0 ||
                _wcsicmp(arg.c_str(), L"-s") == 0 ||
                _wcsicmp(arg.c_str(), L"/silent") == 0 ||
                _wcsicmp(arg.c_str(), L"--silent") == 0 ||
                _wcsicmp(arg.c_str(), L"/quiet") == 0 ||
                _wcsicmp(arg.c_str(), L"-q") == 0) {
                isSilent = true;
            }
        }
        LocalFree(argv);
    }

    // 2. Standard Windows Confirmation Dialog (same standard UX as other platforms)
    if (!isSilent) {
        int ans = MessageBoxW(
            nullptr,
            L"Are you sure you want to completely remove Karunya Monitoring System and all of its components from your computer?",
            L"Karunya Monitoring System Uninstall",
            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2
        );
        if (ans != IDYES) {
            return 0; // User clicked No or Cancelled
        }
    }

    // 3. Determine installation directory dynamically from this executable's location
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    fs::path selfExe(exePath);
    fs::path installPath = selfExe.parent_path();
    if (installPath.empty()) {
        installPath = L"C:\\Program Files\\KMS";
    }

    // 4. Terminate any running KMS services and background processes
    killProcessByName(L"kms-server.exe");
    killProcessByName(L"kms-agent.exe");
    killProcessByName(L"kms-console.exe");
    killProcessByName(L"kms-certgen.exe");
    Sleep(600);

    // 5. Remove autostart Run keys and registry uninstallation registration
    removeRegistryEntries();

    // 6. Remove Desktop and Start Menu shortcuts
    removeShortcuts();

    // 7. Clean up Windows Defender firewall rules
    removeFirewallRules();

    // 8. Delete installed component directories and files
    std::error_code ec;
    try {
        if (fs::exists(installPath / "bin")) fs::remove_all(installPath / "bin", ec);
        if (fs::exists(installPath / "config")) fs::remove_all(installPath / "config", ec);
        if (fs::exists(installPath / "data")) fs::remove_all(installPath / "data", ec);
        if (fs::exists(installPath / "share")) fs::remove_all(installPath / "share", ec);
        if (fs::exists(installPath / "README-DEPLOYMENT.txt")) fs::remove(installPath / "README-DEPLOYMENT.txt", ec);
    } catch (...) {}

    // 9. Schedule self-deletion of uninstall.exe and removal of the installation folder
    std::wstring cmd = L"cmd.exe /c timeout /t 2 >nul & del /f /q \"" + selfExe.wstring() + L"\" & rmdir /s /q \"" + installPath.wstring() + L"\"";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (pi.hThread) CloseHandle(pi.hThread);

    // 10. Standard Windows Completion Notice (like standard platforms)
    if (!isSilent) {
        MessageBoxW(
            nullptr,
            L"Karunya Monitoring System was successfully removed from your computer.",
            L"Karunya Monitoring System Uninstall",
            MB_OK | MB_ICONINFORMATION
        );
    }

    return 0;
}
#else
int main() {
    return 0;
}
#endif
