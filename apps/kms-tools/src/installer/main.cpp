#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <tlhelp32.h>

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <filesystem>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ws2_32.lib")

namespace fs = std::filesystem;

inline HMENU toHMenu(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

static constexpr int IDC_BTN_INSTALL = 1001;
static constexpr int IDC_BTN_CANCEL = 1002;
static constexpr int IDC_BTN_BROWSE = 1003;
static constexpr int IDC_EDIT_DIR = 1004;
static constexpr int IDC_CHK_DESKTOP = 1005;
static constexpr int IDC_CHK_FIREWALL = 1006;
static constexpr int IDC_CHK_LAUNCH = 1007;
static constexpr int IDC_PROGRESS = 1008;
static constexpr int IDC_BTN_UNINSTALL = 1009;

static constexpr int IDC_RADIO_ROLE_FULL = 1010;
static constexpr int IDC_RADIO_ROLE_CONSOLE = 1011;
static constexpr int IDC_RADIO_ROLE_AGENT = 1012;
static constexpr int IDC_RADIO_ROLE_SERVER = 1013;

static HWND g_hwnd = nullptr;
static HWND g_editDir = nullptr;
static HWND g_btnInstall = nullptr;
static HWND g_btnCancel = nullptr;
static HWND g_btnUninstall = nullptr;
static HWND g_btnBrowse = nullptr;

static HWND g_radioRoleFull = nullptr;
static HWND g_radioRoleConsole = nullptr;
static HWND g_radioRoleAgent = nullptr;
static HWND g_radioRoleServer = nullptr;

static HWND g_chkDesktop = nullptr;
static HWND g_chkFirewall = nullptr;
static HWND g_chkLaunch = nullptr;
static HWND g_progressBar = nullptr;

static HFONT g_fontTitle = nullptr;
static HFONT g_fontRegular = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontSmall = nullptr;

static HBRUSH g_brushBg = nullptr;
static HBRUSH g_brushHeader = nullptr;
static HBRUSH g_brushCard = nullptr;
static HPEN g_penBorder = nullptr;

enum class Step {
    Welcome,
    Installing,
    Complete
};

enum class InstallRole {
    Full,     // Complete Suite (Server, Console, Agent)
    Console,  // Faculty Console Only (Pure GUI Client — No Database)
    Agent,    // Student Agent Only (Interactive Desktop Service — No Database)
    Server    // KMS Server Only (Host Master Service & PostgreSQL Access)
};

static Step g_currentStep = Step::Welcome;
static InstallRole g_installRole = InstallRole::Full;
static std::wstring g_installPath = L"C:\\Program Files\\KMS";
static std::wstring g_statusText = L"Ready to install.";
static bool g_createDesktopShortcut = true;
static bool g_configFirewall = true;

// Helper to create Shell Shortcut (.lnk)
static bool createShortcut(const std::wstring& targetPath, const std::wstring& shortcutPath, const std::wstring& description, const std::wstring& workingDir) {
    CoInitialize(nullptr);
    bool success = false;
    IShellLinkW* psl = nullptr;

    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (LPVOID*)&psl))) {
        psl->SetPath(targetPath.c_str());
        psl->SetDescription(description.c_str());
        psl->SetWorkingDirectory(workingDir.c_str());
        psl->SetIconLocation(targetPath.c_str(), 0);

        IPersistFile* ppf = nullptr;
        if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf))) {
            if (SUCCEEDED(ppf->Save(shortcutPath.c_str(), TRUE))) {
                success = true;
            }
            ppf->Release();
        }
        psl->Release();
    }
    CoUninitialize();
    return success;
}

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

static void performDirectUninstallation(HWND hwnd) {
    int ans = MessageBoxW(hwnd, L"Do you want to completely uninstall Karunya Monitoring System (KMS) and remove all components from this computer?", L"Uninstall Karunya Monitoring System", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
    if (ans != IDYES) return;

    // 1. Terminate all running KMS processes
    killProcessByName(L"kms-server.exe");
    killProcessByName(L"kms-agent.exe");
    killProcessByName(L"kms-console.exe");
    killProcessByName(L"kms-certgen.exe");
    Sleep(500);

    // 2. Remove Windows Run auto-start entries
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");

    // 3. Remove Windows Add/Remove Programs registry key
    const wchar_t* subKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KarunyaMonitoringSystem";
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, subKey);
    RegDeleteKeyW(HKEY_CURRENT_USER, subKey);

    // 4. Remove Desktop and Start Menu Shortcuts
    const std::vector<std::wstring> shortcutNames = {
        L"Karunya Monitoring System.lnk",
        L"Karunya Monitoring System Console.lnk",
        L"Karunya Monitoring System Agent.lnk",
        L"Karunya Monitoring System Server.lnk",
        L"Uninstall Karunya Monitoring System.lnk",
        L"Uninstall KMS.lnk"
    };
    wchar_t desktopPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath))) {
        for (const auto& name : shortcutNames) {
            std::error_code ec;
            fs::remove(fs::path(desktopPath) / name, ec);
        }
    }
    wchar_t commonDesktop[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, 0, commonDesktop))) {
        for (const auto& name : shortcutNames) {
            std::error_code ec;
            fs::remove(fs::path(commonDesktop) / name, ec);
        }
    }
    wchar_t progMenu[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, progMenu))) {
        std::error_code ec;
        fs::remove_all(fs::path(progMenu) / "Karunya Monitoring System", ec);
    }

    // 5. Delete installed files
    std::error_code ec;
    if (fs::exists(g_installPath)) {
        fs::remove_all(g_installPath, ec);
    }

    MessageBoxW(hwnd, L"Karunya Monitoring System (KMS) has been completely uninstalled from this computer.", L"Uninstall Successful", MB_OK | MB_ICONINFORMATION);
    PostQuitMessage(0);
}

// Find source file relative to installer executable or working directory
static std::wstring findSourceFile(const std::wstring& relPath) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    fs::path p(exePath);
    fs::path baseDir = p.parent_path();

    // Check same directory
    if (fs::exists(baseDir / relPath)) return (baseDir / relPath).wstring();
    // Check ../
    if (fs::exists(baseDir.parent_path() / relPath)) return (baseDir.parent_path() / relPath).wstring();
    // Check build tree
    if (fs::exists(baseDir.parent_path() / "apps" / "kms-server" / relPath)) return (baseDir.parent_path() / "apps" / "kms-server" / relPath).wstring();
    if (fs::exists(baseDir.parent_path() / "apps" / "kms-console" / relPath)) return (baseDir.parent_path() / "apps" / "kms-console" / relPath).wstring();
    if (fs::exists(baseDir.parent_path() / "apps" / "kms-agent" / relPath)) return (baseDir.parent_path() / "apps" / "kms-agent" / relPath).wstring();
    if (fs::exists(baseDir.parent_path() / "apps" / "kms-tools" / relPath)) return (baseDir.parent_path() / "apps" / "kms-tools" / relPath).wstring();

    // Check workspace relative
    if (fs::exists(fs::current_path() / relPath)) return (fs::current_path() / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-server" / relPath)) return (fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-server" / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-console" / relPath)) return (fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-console" / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-agent" / relPath)) return (fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-agent" / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-tools" / relPath)) return (fs::current_path() / "out" / "build" / "x64-release" / "apps" / "kms-tools" / relPath).wstring();

    return L"";
}

#define IDR_PAYLOAD_SERVER     101
#define IDR_PAYLOAD_AGENT      102
#define IDR_PAYLOAD_CERTGEN    103
#define IDR_PAYLOAD_UNINSTALL  104
#define IDR_PAYLOAD_CONSOLE    105

// Check whether PostgreSQL is accessible on localhost:5432 or installed on disk
static bool isPostgreSqlAvailable() {
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) == 0) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s != INVALID_SOCKET) {
            u_long mode = 1;
            ioctlsocket(s, FIONBIO, &mode);
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(5432);
            addr.sin_addr.s_addr = inet_addr("127.0.0.1");
            connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
            fd_set writeSet;
            FD_ZERO(&writeSet);
            FD_SET(s, &writeSet);
            timeval tv{0, 500000}; // 500ms timeout
            int res = select(0, nullptr, &writeSet, nullptr, &tv);
            closesocket(s);
            WSACleanup();
            if (res > 0) return true;
        } else {
            WSACleanup();
        }
    }
    // Fallback: check file existence of postgres.exe in common Windows directories
    if (fs::exists("C:\\Program Files\\PostgreSQL\\16\\bin\\postgres.exe") ||
        fs::exists("C:\\Program Files\\PostgreSQL\\15\\bin\\postgres.exe") ||
        fs::exists("C:\\Program Files\\PostgreSQL\\17\\bin\\postgres.exe")) {
        return true;
    }
    return false;
}

static void registerUninstallInRegistry(const std::wstring& installDir, const std::wstring& uninstExe, const std::wstring& mainExe, const std::wstring& roleName) {
    HKEY hKey = nullptr;
    const wchar_t* subKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KarunyaMonitoringSystem";

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr);
    }

    if (hKey) {
        std::wstring displayName = L"Karunya Monitoring System (KMS) - " + roleName;
        const wchar_t* displayVersion = L"1.0.0";
        const wchar_t* publisher = L"Karunya Institute of Technology and Sciences";
        const wchar_t* urlInfo = L"https://www.karunya.edu";
        std::wstring displayIcon = mainExe + L",0";
        std::wstring uninstStr = L"\"" + uninstExe + L"\"";
        std::wstring quietUninstStr = L"\"" + uninstExe + L"\" /S";
        DWORD sizeKB = 16384;
        DWORD noModify = 1;
        DWORD noRepair = 1;

        RegSetValueExW(hKey, L"DisplayName", 0, REG_SZ, reinterpret_cast<const BYTE*>(displayName.c_str()), static_cast<DWORD>((displayName.length() + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"DisplayVersion", 0, REG_SZ, reinterpret_cast<const BYTE*>(displayVersion), static_cast<DWORD>((wcslen(displayVersion) + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"Publisher", 0, REG_SZ, reinterpret_cast<const BYTE*>(publisher), static_cast<DWORD>((wcslen(publisher) + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"UninstallString", 0, REG_SZ, reinterpret_cast<const BYTE*>(uninstStr.c_str()), static_cast<DWORD>((uninstStr.length() + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"QuietUninstallString", 0, REG_SZ, reinterpret_cast<const BYTE*>(quietUninstStr.c_str()), static_cast<DWORD>((quietUninstStr.length() + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"InstallLocation", 0, REG_SZ, reinterpret_cast<const BYTE*>(installDir.c_str()), static_cast<DWORD>((installDir.length() + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"DisplayIcon", 0, REG_SZ, reinterpret_cast<const BYTE*>(displayIcon.c_str()), static_cast<DWORD>((displayIcon.length() + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"URLInfoAbout", 0, REG_SZ, reinterpret_cast<const BYTE*>(urlInfo), static_cast<DWORD>((wcslen(urlInfo) + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"HelpLink", 0, REG_SZ, reinterpret_cast<const BYTE*>(urlInfo), static_cast<DWORD>((wcslen(urlInfo) + 1) * sizeof(wchar_t)));
        RegSetValueExW(hKey, L"EstimatedSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&sizeKB), sizeof(DWORD));
        RegSetValueExW(hKey, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&noModify), sizeof(DWORD));
        RegSetValueExW(hKey, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&noRepair), sizeof(DWORD));

        RegCloseKey(hKey);
    }
}

static bool extractResourceToFile(int resId, const std::wstring& outputPath) {
    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(resId), MAKEINTRESOURCEW(10));
    if (!hRes) {
        return false;
    }
    HGLOBAL hData = LoadResource(hMod, hRes);
    if (!hData) return false;
    DWORD size = SizeofResource(hMod, hRes);
    void* pData = LockResource(hData);
    if (!pData || size == 0) return false;

    try {
        fs::path p(outputPath);
        if (p.has_parent_path()) {
            fs::create_directories(p.parent_path());
        }
        std::ofstream out(outputPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(reinterpret_cast<const char*>(pData), size);
        out.close();
        return fs::exists(outputPath) && fs::file_size(outputPath) > 0;
    } catch (...) {
        return false;
    }
}

static void copyFileSafe(const std::wstring& src, const std::wstring& dst) {
    try {
        fs::path pDst(dst);
        if (pDst.has_parent_path()) {
            fs::create_directories(pDst.parent_path());
        }
        if (!src.empty() && fs::exists(src)) {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing);
        }
    } catch (...) {}
}

static void writeDefaultServerConfigIfMissing(const std::wstring& cfgPath) {
    if (!fs::exists(cfgPath)) {
        try {
            fs::path p(cfgPath);
            if (p.has_parent_path()) {
                fs::create_directories(p.parent_path());
            }
            std::ofstream f(cfgPath);
            // Secure default: password is left empty; must be supplied via KMS_DB_PASSWORD env or DPAPI vault
            f << "{\n"
              << "  \"server\": {\n"
              << "    \"name\": \"Karunya Monitoring System Server\",\n"
              << "    \"environment\": \"Campus-Production\",\n"
              << "    \"version\": \"1.0.0\"\n"
              << "  },\n"
              << "  \"network\": {\n"
              << "    \"bindAddress\": \"0.0.0.0\",\n"
              << "    \"httpPort\": 8080,\n"
              << "    \"httpsPort\": 8443,\n"
              << "    \"wssPort\": 8444,\n"
              << "    \"enableTls\": false\n"
              << "  },\n"
              << "  \"database\": {\n"
              << "    \"storageBackend\": \"postgres\",\n"
              << "    \"host\": \"127.0.0.1\",\n"
              << "    \"port\": 5432,\n"
              << "    \"dbName\": \"kms_db\",\n"
              << "    \"user\": \"postgres\",\n"
              << "    \"password\": \"\",\n"
              << "    \"sslMode\": \"prefer\"\n"
              << "  },\n"
              << "  \"monitoring\": {\n"
              << "    \"maxGridFps\": 10,\n"
              << "    \"maxFocusFps\": 30,\n"
              << "    \"heartbeatTimeoutSeconds\": 15,\n"
              << "    \"maxConcurrentDevices\": 120\n"
              << "  }\n"
              << "}\n";
        } catch (...) {}
    }
}

static bool runNetshHidden(const std::wstring& args) {
    std::wstring cmd = L"netsh.exe " + args;
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static void writeLabTestReadme(const fs::path& target) {
    try {
        std::ofstream f(target / "README-DEPLOYMENT.txt", std::ios::trunc);
        if (!f.is_open()) return;
        f << "Karunya Monitoring System (KMS) — Deployment Architecture & Role Guide\n"
          << "====================================================================\n\n"
          << "Architecture Topology:\n"
          << "1. KMS Server (Host Only):\n"
          << "   - The ONLY component permitted to connect to PostgreSQL 16.\n"
          << "   - Listens on TCP 8080 (HTTP) or 8443 (HTTPS) and UDP 5353 (Discovery Beacon).\n"
          << "   - Authoritative database must be running before startup.\n\n"
          << "2. KMS Faculty Console (Faculty Workstations):\n"
          << "   - Pure API client communicating with KMS Server over HTTPS/HTTP.\n"
          << "   - NEVER installs, configures, or requires PostgreSQL.\n"
          << "   - Point to Server via Connection Settings dialog or KMS_SERVER_HOST env.\n\n"
          << "3. KMS Student Agent (Student Lab Workstations):\n"
          << "   - Interactive desktop agent running in the logged-in student user session.\n"
          << "   - NEVER installs, configures, or requires PostgreSQL.\n"
          << "   - Automatically discovers KMS Server via UDP beacon or KMS_SERVER_HOST env.\n\n"
          << "Security Notes:\n"
          << "  - Database password must be supplied via KMS_DB_PASSWORD env or DPAPI vault.\n"
          << "  - No credentials are stored in plaintext configuration files or source code.\n";
    } catch (...) {}
}

static DWORD WINAPI performInstallationThread(LPVOID /*param*/) {
    g_currentStep = Step::Installing;
    if (g_hwnd) PostMessageW(g_hwnd, WM_USER + 1, 0, 0);

    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 10, 0);
    g_statusText = L"Creating installation directories...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    Sleep(100);

    fs::path target(g_installPath);
    fs::path binDir = target / "bin";
    try {
        fs::create_directories(binDir);
    } catch (...) {}

    // Runtime OpenSSL DLLs needed by all roles
    std::vector<std::wstring> cryptoDlls = { L"libssl-3-x64.dll", L"libcrypto-3-x64.dll" };
    // PostgreSQL client DLLs needed ONLY by server role
    std::vector<std::wstring> pgClientDlls = { L"libpq.dll", L"libintl-9.dll" };

    std::wstring mainExeName;
    std::wstring roleTitle;

    if (g_installRole == InstallRole::Console) {
        // FACULTY CONSOLE: Interactive Monitoring Console + background Server
        roleTitle = L"Faculty Workstation";
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 30, 0);
        g_statusText = L"Extracting KMS Faculty Console & Background Server...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

        std::wstring consoleDst = (binDir / "kms-console.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_CONSOLE, consoleDst)) {
            std::wstring consoleSrc = findSourceFile(L"kms-console.exe");
            copyFileSafe(consoleSrc, consoleDst);
        }
        mainExeName = consoleDst;

        // Also extract Server so it runs in background
        std::wstring srvDst = (binDir / "kms-server.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_SERVER, srvDst)) {
            std::wstring srvSrc = findSourceFile(L"kms-server.exe");
            copyFileSafe(srvSrc, srvDst);
        }
        Sleep(100);

        // Copy OpenSSL DLLs
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 60, 0);
        g_statusText = L"Installing secure TLS runtime libraries...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        for (const auto& dll : cryptoDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
        Sleep(100);

        // Shortcuts
        if (g_createDesktopShortcut) {
            wchar_t desktopPath[MAX_PATH] = {};
            SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
            std::wstring desktopLnk = (fs::path(desktopPath) / "Karunya Monitoring System (Faculty Console).lnk").wstring();
            createShortcut(consoleDst, desktopLnk, L"Karunya Monitoring System — Faculty Console", binDir.wstring());
        }

    } else if (g_installRole == InstallRole::Agent) {
        // STUDENT AGENT: Background Screen Streaming Agent + Server
        roleTitle = L"Student Workstation";
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 30, 0);
        g_statusText = L"Extracting KMS Student Agent & Background Server...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

        std::wstring agentDst = (binDir / "kms-agent.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_AGENT, agentDst)) {
            std::wstring agentSrc = findSourceFile(L"kms-agent.exe");
            copyFileSafe(agentSrc, agentDst);
        }
        mainExeName = agentDst;

        // Also extract Server so it runs in background
        std::wstring srvDst = (binDir / "kms-server.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_SERVER, srvDst)) {
            std::wstring srvSrc = findSourceFile(L"kms-server.exe");
            copyFileSafe(srvSrc, srvDst);
        }
        Sleep(100);

        // Copy OpenSSL DLLs
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 60, 0);
        g_statusText = L"Installing secure TLS runtime libraries...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        for (const auto& dll : cryptoDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
        Sleep(100);

        // Shortcuts
        if (g_createDesktopShortcut) {
            wchar_t desktopPath[MAX_PATH] = {};
            SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
            std::wstring desktopLnk = (fs::path(desktopPath) / "Karunya Monitoring System (Student Agent).lnk").wstring();
            createShortcut(agentDst, desktopLnk, L"Karunya Monitoring System — Student Agent", binDir.wstring());
        }

    } else if (g_installRole == InstallRole::Server) {
        // ADMIN WORKSTATION: Master Server + Admin Console
        roleTitle = L"Admin Workstation";
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 20, 0);
        g_statusText = L"Checking PostgreSQL 16 database host availability...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        bool pgOk = isPostgreSqlAvailable();
        if (!pgOk) {
            g_statusText = L"Notice: PostgreSQL 16 not detected on localhost:5432. Please install PostgreSQL 16 or configure KMS_DB_HOST.";
            if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
            Sleep(1500);
        }

        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 40, 0);
        g_statusText = L"Extracting KMS Server Core Engine...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        std::wstring serverDst = (binDir / "kms-server.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_SERVER, serverDst)) {
            std::wstring serverSrc = findSourceFile(L"kms-server.exe");
            copyFileSafe(serverSrc, serverDst);
        }
        mainExeName = serverDst;
        Sleep(100);

        // Extract CertGen
        std::wstring certDst = (binDir / "kms-certgen.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_CERTGEN, certDst)) {
            std::wstring certSrc = findSourceFile(L"kms-certgen.exe");
            copyFileSafe(certSrc, certDst);
        }

        // Copy OpenSSL DLLs and PostgreSQL Client DLLs
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 60, 0);
        g_statusText = L"Installing Server runtime and database libraries...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        for (const auto& dll : cryptoDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
        for (const auto& dll : pgClientDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (dllSrc.empty()) {
                fs::path pgBin = "C:\\Program Files\\PostgreSQL\\16\\bin";
                if (fs::exists(pgBin / dll)) dllSrc = (pgBin / dll).wstring();
            }
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
        Sleep(100);

        // Write default server config without hardcoded password
        writeDefaultServerConfigIfMissing((target / "config" / "server_config.json").wstring());

        // Extract Admin Management Console
        std::wstring consoleDst = (binDir / "kms-console.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_CONSOLE, consoleDst)) {
            std::wstring consoleSrc = findSourceFile(L"kms-console.exe");
            copyFileSafe(consoleSrc, consoleDst);
        }
        mainExeName = consoleDst;

        // Shortcuts
        if (g_createDesktopShortcut) {
            wchar_t desktopPath[MAX_PATH] = {};
            SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
            std::wstring desktopLnk = (fs::path(desktopPath) / "Karunya Monitoring System (Admin Console).lnk").wstring();
            createShortcut(consoleDst, desktopLnk, L"Karunya Monitoring System — Admin Console", binDir.wstring());
        }

        // Firewall configuration for Server ports
        if (g_configFirewall) {
            if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 85, 0);
            g_statusText = L"Configuring Windows Defender Firewall for Server LAN API...";
            if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
            runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Server API (TCP)\"");
            runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Discovery Beacon (UDP)\"");
            runNetshHidden(L"advfirewall firewall add rule name=\"KMS Server API (TCP)\" dir=in action=allow protocol=TCP localport=8080,8443,8444");
            runNetshHidden(L"advfirewall firewall add rule name=\"KMS Discovery Beacon (UDP)\" dir=in action=allow protocol=UDP localport=5353");
        }

    } else {
        // FULL ROLE: Complete Suite
        roleTitle = L"Complete Platform";
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 20, 0);
        g_statusText = L"Checking PostgreSQL database availability...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        isPostgreSqlAvailable();

        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 35, 0);
        g_statusText = L"Extracting KMS Server, Console, and Agent...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

        std::wstring serverDst = (binDir / "kms-server.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_SERVER, serverDst)) {
            std::wstring serverSrc = findSourceFile(L"kms-server.exe");
            copyFileSafe(serverSrc, serverDst);
        }

        std::wstring consoleDst = (binDir / "kms-console.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_CONSOLE, consoleDst)) {
            std::wstring consoleSrc = findSourceFile(L"kms-console.exe");
            copyFileSafe(consoleSrc, consoleDst);
        }
        mainExeName = consoleDst;

        std::wstring agentDst = (binDir / "kms-agent.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_AGENT, agentDst)) {
            std::wstring agentSrc = findSourceFile(L"kms-agent.exe");
            copyFileSafe(agentSrc, agentDst);
        }

        std::wstring certDst = (binDir / "kms-certgen.exe").wstring();
        if (!extractResourceToFile(IDR_PAYLOAD_CERTGEN, certDst)) {
            std::wstring certSrc = findSourceFile(L"kms-certgen.exe");
            copyFileSafe(certSrc, certDst);
        }
        Sleep(100);

        // Copy all DLLs
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 60, 0);
        g_statusText = L"Installing runtime dependencies...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        for (const auto& dll : cryptoDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
        for (const auto& dll : pgClientDlls) {
            std::wstring dllSrc = findSourceFile(dll);
            if (dllSrc.empty()) {
                fs::path pgBin = "C:\\Program Files\\PostgreSQL\\16\\bin";
                if (fs::exists(pgBin / dll)) dllSrc = (pgBin / dll).wstring();
            }
            if (!dllSrc.empty()) copyFileSafe(dllSrc, (binDir / dll).wstring());
        }

        writeDefaultServerConfigIfMissing((target / "config" / "server_config.json").wstring());

        if (g_createDesktopShortcut) {
            wchar_t desktopPath[MAX_PATH] = {};
            SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
            std::wstring consoleLnk = (fs::path(desktopPath) / "Karunya Monitoring System.lnk").wstring();
            createShortcut(consoleDst, consoleLnk, L"Karunya Monitoring System", binDir.wstring());
        }

        if (g_configFirewall) {
            if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 85, 0);
            g_statusText = L"Configuring Windows Defender Firewall...";
            if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
            runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Server API (TCP)\"");
            runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Discovery Beacon (UDP)\"");
            runNetshHidden(L"advfirewall firewall add rule name=\"KMS Server API (TCP)\" dir=in action=allow protocol=TCP localport=8080,8443,8444");
            runNetshHidden(L"advfirewall firewall add rule name=\"KMS Discovery Beacon (UDP)\" dir=in action=allow protocol=UDP localport=5353");
        }
    }

    // Extract Uninstaller
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 90, 0);
    g_statusText = L"Installing KMS Maintenance & Uninstaller Engine...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring uninstDst = (target / "uninstall.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_UNINSTALL, uninstDst)) {
        std::wstring uninstSrc = findSourceFile(L"kms-uninstall.exe");
        copyFileSafe(uninstSrc, uninstDst);
    }
    Sleep(100);

    // Register with Windows Installed Apps
    registerUninstallInRegistry(target.wstring(), uninstDst, mainExeName, roleTitle);

    // Register background auto-start Run keys & launch background services
    // kms-server always runs 24/7 in background without prompts if present
    std::wstring srvExe = (binDir / "kms-server.exe").wstring();
    if (fs::exists(srvExe)) {
        HKEY hRun = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hRun) == ERROR_SUCCESS ||
            RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hRun) == ERROR_SUCCESS) {
            std::wstring qSrv = L"\"" + srvExe + L"\"";
            RegSetValueExW(hRun, L"KarunyaMonitoringSystemServer", 0, REG_SZ, reinterpret_cast<const BYTE*>(qSrv.c_str()), static_cast<DWORD>((qSrv.length() + 1) * sizeof(wchar_t)));
            RegCloseKey(hRun);
        }
        ShellExecuteW(nullptr, L"open", srvExe.c_str(), nullptr, binDir.wstring().c_str(), SW_HIDE);
    }

    // kms-agent runs in background for Student workstations or Complete Platform
    std::wstring agtExe = (binDir / "kms-agent.exe").wstring();
    if (fs::exists(agtExe) && (g_installRole == InstallRole::Agent || g_installRole == InstallRole::Full)) {
        HKEY hRun = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hRun) == ERROR_SUCCESS ||
            RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hRun) == ERROR_SUCCESS) {
            std::wstring qAgt = L"\"" + agtExe + L"\"";
            RegSetValueExW(hRun, L"KarunyaMonitoringSystemAgent", 0, REG_SZ, reinterpret_cast<const BYTE*>(qAgt.c_str()), static_cast<DWORD>((qAgt.length() + 1) * sizeof(wchar_t)));
            RegCloseKey(hRun);
        }
        ShellExecuteW(nullptr, L"open", agtExe.c_str(), nullptr, binDir.wstring().c_str(), SW_HIDE);
    }

    // Uninstaller Shortcuts
    if (g_createDesktopShortcut) {
        wchar_t desktopPath[MAX_PATH] = {};
        SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
        std::wstring uninstLnk = (fs::path(desktopPath) / "Uninstall Karunya Monitoring System.lnk").wstring();
        createShortcut(uninstDst, uninstLnk, L"Uninstall Karunya Monitoring System", target.wstring());

        wchar_t progMenu[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, progMenu))) {
            fs::path kmsMenu = fs::path(progMenu) / "Karunya Monitoring System";
            std::error_code ec;
            fs::create_directories(kmsMenu, ec);
            createShortcut(uninstDst, (kmsMenu / "Uninstall Karunya Monitoring System.lnk").wstring(), L"Uninstall Karunya Monitoring System", target.wstring());
        }
    }

    // Deployment documentation
    writeLabTestReadme(target);

    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 100, 0);
    g_statusText = L"Installation successfully completed!";
    g_currentStep = Step::Complete;
    if (g_hwnd) PostMessageW(g_hwnd, WM_USER + 2, 0, 0);
    return 0;
}

static void updateControlVisibility() {
    if (!g_hwnd) return;
    RECT cr = {};
    GetClientRect(g_hwnd, &cr);
    int width = (cr.right > 0) ? cr.right : 680;
    int height = (cr.bottom > 0) ? cr.bottom : 580;
    int btnY = height - 44;

    if (g_currentStep == Step::Welcome) {
        ShowWindow(g_radioRoleServer, SW_SHOW);
        ShowWindow(g_radioRoleConsole, SW_SHOW);
        ShowWindow(g_radioRoleAgent, SW_SHOW);
        ShowWindow(g_radioRoleFull, SW_SHOW);
        ShowWindow(g_editDir, SW_SHOW);
        ShowWindow(g_btnBrowse, SW_SHOW);
        ShowWindow(g_chkDesktop, SW_SHOW);
        ShowWindow(g_chkFirewall, SW_HIDE);
        ShowWindow(g_progressBar, SW_HIDE);
        ShowWindow(g_chkLaunch, SW_HIDE);
        ShowWindow(g_btnUninstall, SW_SHOW);
        ShowWindow(g_btnInstall, SW_SHOW);
        ShowWindow(g_btnCancel, SW_SHOW);
        SetWindowPos(g_btnUninstall, nullptr, 24, btnY, 140, 32, SWP_NOZORDER);
        SetWindowPos(g_btnInstall, nullptr, width - 264, btnY, 150, 32, SWP_NOZORDER);
        SetWindowPos(g_btnCancel, nullptr, width - 104, btnY, 80, 32, SWP_NOZORDER);
        SetWindowTextW(g_btnInstall, L"Install Selected Role");
        SetWindowTextW(g_btnCancel, L"Exit");
        EnableWindow(g_btnInstall, TRUE);
        EnableWindow(g_btnCancel, TRUE);
    } else if (g_currentStep == Step::Installing) {
        ShowWindow(g_radioRoleServer, SW_HIDE);
        ShowWindow(g_radioRoleConsole, SW_HIDE);
        ShowWindow(g_radioRoleAgent, SW_HIDE);
        ShowWindow(g_radioRoleFull, SW_HIDE);
        ShowWindow(g_editDir, SW_HIDE);
        ShowWindow(g_btnBrowse, SW_HIDE);
        ShowWindow(g_chkDesktop, SW_HIDE);
        ShowWindow(g_chkFirewall, SW_HIDE);
        ShowWindow(g_progressBar, SW_SHOW);
        ShowWindow(g_chkLaunch, SW_HIDE);
        ShowWindow(g_btnUninstall, SW_HIDE);
        ShowWindow(g_btnCancel, SW_HIDE);
        SetWindowPos(g_btnInstall, nullptr, width - 134, btnY, 110, 32, SWP_NOZORDER);
        EnableWindow(g_btnInstall, FALSE);
    } else if (g_currentStep == Step::Complete) {
        ShowWindow(g_radioRoleServer, SW_HIDE);
        ShowWindow(g_radioRoleConsole, SW_HIDE);
        ShowWindow(g_radioRoleAgent, SW_HIDE);
        ShowWindow(g_radioRoleFull, SW_HIDE);
        ShowWindow(g_editDir, SW_HIDE);
        ShowWindow(g_btnBrowse, SW_HIDE);
        ShowWindow(g_chkDesktop, SW_HIDE);
        ShowWindow(g_chkFirewall, SW_HIDE);
        ShowWindow(g_progressBar, SW_HIDE);
        ShowWindow(g_chkLaunch, SW_SHOW);
        ShowWindow(g_btnUninstall, SW_HIDE);
        ShowWindow(g_btnCancel, SW_HIDE);
        SetWindowTextW(g_btnInstall, L"Finish");
        SetWindowPos(g_btnInstall, nullptr, width - 144, btnY, 120, 32, SWP_NOZORDER);
        EnableWindow(g_btnInstall, TRUE);
    }
}

static void onPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT clientRect;
    GetClientRect(hwnd, &clientRect);
    int width = clientRect.right;
    int height = clientRect.bottom;

    // Double buffer
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBitmap = CreateCompatibleBitmap(hdc, width, height);
    HGDIOBJ oldBitmap = SelectObject(memDC, memBitmap);

    // Background
    FillRect(memDC, &clientRect, g_brushBg);

    // Header Banner
    RECT headerRect = {0, 0, width, 75};
    FillRect(memDC, &headerRect, g_brushHeader);

    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));
    SelectObject(memDC, g_fontTitle);
    const wchar_t* headTitle = L"Karunya Monitoring System (KMS)";
    TextOutW(memDC, 24, 14, headTitle, static_cast<int>(wcslen(headTitle)));

    SelectObject(memDC, g_fontSmall);
    SetTextColor(memDC, RGB(224, 231, 255));
    const wchar_t* headSub = L"Universal Laboratory Setup & Maintenance Platform v1.0.0";
    TextOutW(memDC, 24, 44, headSub, static_cast<int>(wcslen(headSub)));

    // Body Card (bounded cleanly above bottom divider)
    RECT cardRect = {20, 85, width - 20, height - 58};
    FillRect(memDC, &cardRect, g_brushCard);
    FrameRect(memDC, &cardRect, g_brushHeader);

    SetTextColor(memDC, RGB(15, 23, 42));

    if (g_currentStep == Step::Welcome) {
        SelectObject(memDC, g_fontBold);
        const wchar_t* readyTitle = L"Select System Role for This Workstation:";
        TextOutW(memDC, 36, 96, readyTitle, static_cast<int>(wcslen(readyTitle)));

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        const wchar_t* readySub = L"Choose whether this computer is for Admin, Faculty, or Student:";
        TextOutW(memDC, 36, 118, readySub, static_cast<int>(wcslen(readySub)));

        // Subtext descriptions under each radio button
        SelectObject(memDC, g_fontSmall);
        SetTextColor(memDC, RGB(100, 116, 139));
        const wchar_t* s1 = L"Central Server (runs 24/7 in background) + Full Admin Management Console.";
        TextOutW(memDC, 58, 166, s1, static_cast<int>(wcslen(s1)));

        const wchar_t* s2 = L"Faculty Console to view student screens, lock workstation, and send broadcasts.";
        TextOutW(memDC, 58, 214, s2, static_cast<int>(wcslen(s2)));

        const wchar_t* s3 = L"Student Agent (runs 24/7 in background) to stream desktop screen to Faculty.";
        TextOutW(memDC, 58, 262, s3, static_cast<int>(wcslen(s3)));

        const wchar_t* s4 = L"All-In-One Platform (Installs Server, Console, and Student Agent together).";
        TextOutW(memDC, 58, 310, s4, static_cast<int>(wcslen(s4)));

        SetTextColor(memDC, RGB(15, 23, 42));
        SelectObject(memDC, g_fontBold);
        const wchar_t* dirLbl = L"Installation Directory:";
        TextOutW(memDC, 36, 332, dirLbl, static_cast<int>(wcslen(dirLbl)));
    } else if (g_currentStep == Step::Installing) {
        SelectObject(memDC, g_fontBold);
        const wchar_t* instTitle = L"Installing KMS Components...";
        TextOutW(memDC, 36, 115, instTitle, static_cast<int>(wcslen(instTitle)));

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 36, 150, g_statusText.c_str(), static_cast<int>(g_statusText.length()));
    } else if (g_currentStep == Step::Complete) {
        SelectObject(memDC, g_fontBold);
        SetTextColor(memDC, RGB(13, 82, 156));
        const wchar_t* compTitle = L"Installation Successfully Completed!";
        TextOutW(memDC, 36, 115, compTitle, static_cast<int>(wcslen(compTitle)));

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        const wchar_t* compMsg1 = L"KMS Server and Workstation Agent are now running continuously in the background.";
        TextOutW(memDC, 36, 150, compMsg1, static_cast<int>(wcslen(compMsg1)));
        const wchar_t* compMsg2 = L"Shortcuts have been created on your Desktop to open the Console or Uninstall.";
        TextOutW(memDC, 36, 175, compMsg2, static_cast<int>(wcslen(compMsg2)));
    }

    // Bottom Divider
    HPEN oldPen = (HPEN)SelectObject(memDC, g_penBorder);
    MoveToEx(memDC, 0, height - 52, nullptr);
    LineTo(memDC, width, height - 52);
    SelectObject(memDC, oldPen);

    BitBlt(hdc, 0, 0, width, height, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBitmap);
    DeleteObject(memBitmap);
    DeleteDC(memDC);

    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT:
        onPaint(hwnd);
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = (HDC)wParam;
        SetBkMode(hdcStatic, TRANSPARENT);
        SetTextColor(hdcStatic, RGB(15, 23, 42));
        return (INT_PTR)g_brushCard;
    }
    case WM_SIZE:
        updateControlVisibility();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_USER + 1:
    case WM_USER + 2:
        updateControlVisibility();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_RADIO_ROLE_FULL) {
            g_installRole = InstallRole::Full;
            EnableWindow(g_chkFirewall, TRUE);
        } else if (id == IDC_RADIO_ROLE_CONSOLE) {
            g_installRole = InstallRole::Console;
            EnableWindow(g_chkFirewall, FALSE);
        } else if (id == IDC_RADIO_ROLE_AGENT) {
            g_installRole = InstallRole::Agent;
            EnableWindow(g_chkFirewall, FALSE);
        } else if (id == IDC_RADIO_ROLE_SERVER) {
            g_installRole = InstallRole::Server;
            EnableWindow(g_chkFirewall, TRUE);
        } else if (id == IDC_BTN_INSTALL) {
            if (g_currentStep == Step::Welcome) {
                wchar_t buf[MAX_PATH] = {};
                GetWindowTextW(g_editDir, buf, MAX_PATH);
                if (wcslen(buf) > 0) g_installPath = buf;

                g_createDesktopShortcut = (SendMessageW(g_chkDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_configFirewall = true;

                CreateThread(nullptr, 0, performInstallationThread, nullptr, 0, nullptr);
            } else if (g_currentStep == Step::Complete) {
                bool shouldLaunch = (SendMessageW(g_chkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED);
                if (shouldLaunch) {
                    std::wstring exe = (fs::path(g_installPath) / "bin" / "kms-console.exe").wstring();
                    std::wstring binDir = (fs::path(g_installPath) / "bin").wstring();
                    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, binDir.c_str(), SW_SHOWNORMAL);
                }
                PostQuitMessage(0);
            }
        } else if (id == IDC_BTN_UNINSTALL) {
            performDirectUninstallation(hwnd);
        } else if (id == IDC_BTN_CANCEL) {
            PostQuitMessage(0);
        } else if (id == IDC_BTN_BROWSE) {
            BROWSEINFOW bi = {};
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"Select KMS Installation Folder:";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
            if (pidl) {
                wchar_t path[MAX_PATH] = {};
                if (SHGetPathFromIDListW(pidl, path)) {
                    std::wstring chosen = path;
                    if (chosen.find(L"KMS") == std::wstring::npos) {
                        chosen = (fs::path(chosen) / "KMS").wstring();
                    }
                    SetWindowTextW(g_editDir, chosen.c_str());
                }
                CoTaskMemFree(pidl);
            }
        }
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPSTR /*lpCmdLine*/, int nCmdShow) {
    INITCOMMONCONTROLSEX icex = {};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icex);

    g_brushBg = CreateSolidBrush(RGB(248, 250, 252));
    g_brushHeader = CreateSolidBrush(RGB(13, 82, 156));
    g_brushCard = CreateSolidBrush(RGB(255, 255, 255));
    g_penBorder = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));

    g_fontTitle = CreateFontW(19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontBold = CreateFontW(14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontRegular = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontSmall = CreateFontW(11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    // Default to standard Program Files location
    wchar_t progFiles[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, progFiles))) {
        g_installPath = (fs::path(progFiles) / "KMS").wstring();
    } else {
        g_installPath = L"C:\\Program Files\\KMS";
    }

    // Command line arguments parsing
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool isSilent = false;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (_wcsicmp(arg.c_str(), L"/S") == 0 || _wcsicmp(arg.c_str(), L"/SILENT") == 0 ||
                _wcsicmp(arg.c_str(), L"/VERYSILENT") == 0 || _wcsicmp(arg.c_str(), L"/quiet") == 0 ||
                _wcsicmp(arg.c_str(), L"-s") == 0 || _wcsicmp(arg.c_str(), L"/q") == 0) {
                isSilent = true;
            } else if (arg.rfind(L"/DIR=", 0) == 0) {
                g_installPath = arg.substr(5);
            } else if (arg.rfind(L"-d=", 0) == 0) {
                g_installPath = arg.substr(3);
            } else if (arg.rfind(L"/ROLE=", 0) == 0 || arg.rfind(L"-role=", 0) == 0) {
                std::wstring roleVal = arg.substr(arg.find(L'=') + 1);
                if (_wcsicmp(roleVal.c_str(), L"console") == 0 || _wcsicmp(roleVal.c_str(), L"faculty") == 0) {
                    g_installRole = InstallRole::Console;
                } else if (_wcsicmp(roleVal.c_str(), L"agent") == 0 || _wcsicmp(roleVal.c_str(), L"student") == 0) {
                    g_installRole = InstallRole::Agent;
                } else if (_wcsicmp(roleVal.c_str(), L"server") == 0) {
                    g_installRole = InstallRole::Server;
                } else if (_wcsicmp(roleVal.c_str(), L"full") == 0 || _wcsicmp(roleVal.c_str(), L"complete") == 0) {
                    g_installRole = InstallRole::Full;
                }
            }
        }
        LocalFree(argv);
    }

    if (isSilent) {
        performInstallationThread(nullptr);
        return 0;
    }

    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.lpfnWndProc = SetupWndProc;
    wcex.hInstance = hInstance;
    wcex.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wcex.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = g_brushBg;
    wcex.lpszClassName = L"KMS_Setup_Wizard_Class";
    RegisterClassExW(&wcex);

    int clientW = 680;
    int clientH = 580;
    RECT rcWin = {0, 0, clientW, clientH};
    DWORD dwStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&rcWin, dwStyle, FALSE, 0);

    int winW = rcWin.right - rcWin.left;
    int winH = rcWin.bottom - rcWin.top;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int winX = (screenW - winW) / 2;
    int winY = (screenH - winH) / 2;

    g_hwnd = CreateWindowExW(
        0, L"KMS_Setup_Wizard_Class",
        L"Karunya Monitoring System (KMS) — Setup Wizard",
        dwStyle,
        winX, winY, winW, winH,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!g_hwnd) return 1;

    if (wcex.hIcon) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, (LPARAM)wcex.hIcon);
    }
    if (wcex.hIconSm) {
        SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)wcex.hIconSm);
    }

    // Role Radio Buttons with explicit labels for Admin, Faculty, Student, and Complete Suite
    g_radioRoleServer = CreateWindowExW(
        0, L"BUTTON", L"Admin Workstation (Central Server & Master Console)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
        36, 142, 600, 22, g_hwnd, toHMenu(IDC_RADIO_ROLE_SERVER), hInstance, nullptr
    );
    SendMessageW(g_radioRoleServer, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_radioRoleConsole = CreateWindowExW(
        0, L"BUTTON", L"Faculty Workstation (Live Monitoring & Classroom Control)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
        36, 190, 600, 22, g_hwnd, toHMenu(IDC_RADIO_ROLE_CONSOLE), hInstance, nullptr
    );
    SendMessageW(g_radioRoleConsole, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_radioRoleAgent = CreateWindowExW(
        0, L"BUTTON", L"Student Workstation (Background Workstation Agent & Screen Sharing)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
        36, 238, 600, 22, g_hwnd, toHMenu(IDC_RADIO_ROLE_AGENT), hInstance, nullptr
    );
    SendMessageW(g_radioRoleAgent, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_radioRoleFull = CreateWindowExW(
        0, L"BUTTON", L"Complete Platform (All Roles: Server + Console + Agent)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
        36, 286, 600, 22, g_hwnd, toHMenu(IDC_RADIO_ROLE_FULL), hInstance, nullptr
    );
    SendMessageW(g_radioRoleFull, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    if (g_installRole == InstallRole::Server) {
        SendMessageW(g_radioRoleServer, BM_SETCHECK, BST_CHECKED, 0);
    } else if (g_installRole == InstallRole::Console) {
        SendMessageW(g_radioRoleConsole, BM_SETCHECK, BST_CHECKED, 0);
    } else if (g_installRole == InstallRole::Agent) {
        SendMessageW(g_radioRoleAgent, BM_SETCHECK, BST_CHECKED, 0);
    } else {
        SendMessageW(g_radioRoleFull, BM_SETCHECK, BST_CHECKED, 0);
    }

    // Destination Directory Controls
    g_editDir = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", g_installPath.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        36, 354, 480, 28, g_hwnd, toHMenu(IDC_EDIT_DIR), hInstance, nullptr
    );
    SendMessageW(g_editDir, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    g_btnBrowse = CreateWindowExW(
        0, L"BUTTON", L"Browse...",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        526, 354, 96, 28, g_hwnd, toHMenu(IDC_BTN_BROWSE), hInstance, nullptr
    );
    SendMessageW(g_btnBrowse, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    // Options Checkboxes
    g_chkDesktop = CreateWindowExW(
        0, L"BUTTON", L"Create Desktop and Start Menu Shortcuts (Console && Uninstaller)",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        36, 394, 586, 22, g_hwnd, toHMenu(IDC_CHK_DESKTOP), hInstance, nullptr
    );
    SendMessageW(g_chkDesktop, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkDesktop, BM_SETCHECK, BST_CHECKED, 0);

    g_chkFirewall = CreateWindowExW(
        0, L"BUTTON", L"Configure Windows Defender Firewall for Server API ports (8080/8443)",
        WS_CHILD | BS_AUTOCHECKBOX,
        36, 420, 520, 22, g_hwnd, toHMenu(IDC_CHK_FIREWALL), hInstance, nullptr
    );
    SendMessageW(g_chkFirewall, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkFirewall, BM_SETCHECK, BST_CHECKED, 0);

    // Progress Bar
    g_progressBar = CreateWindowExW(
        0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | PBS_SMOOTH,
        36, 200, 586, 26, g_hwnd, toHMenu(IDC_PROGRESS), hInstance, nullptr
    );

    // Launch Checkbox on Complete
    g_chkLaunch = CreateWindowExW(
        0, L"BUTTON", L"Launch Karunya Monitoring System application now",
        WS_CHILD | BS_AUTOCHECKBOX,
        36, 220, 586, 24, g_hwnd, toHMenu(IDC_CHK_LAUNCH), hInstance, nullptr
    );
    SendMessageW(g_chkLaunch, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkLaunch, BM_SETCHECK, BST_CHECKED, 0);

    // Bottom Action Buttons
    int initBtnY = clientH - 44;
    g_btnUninstall = CreateWindowExW(
        0, L"BUTTON", L"Uninstall KMS",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        24, initBtnY, 140, 32, g_hwnd, toHMenu(IDC_BTN_UNINSTALL), hInstance, nullptr
    );
    SendMessageW(g_btnUninstall, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    g_btnInstall = CreateWindowExW(
        0, L"BUTTON", L"Install Selected Role",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        clientW - 264, initBtnY, 150, 32, g_hwnd, toHMenu(IDC_BTN_INSTALL), hInstance, nullptr
    );
    SendMessageW(g_btnInstall, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_btnCancel = CreateWindowExW(
        0, L"BUTTON", L"Exit",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        clientW - 104, initBtnY, 80, 32, g_hwnd, toHMenu(IDC_BTN_CANCEL), hInstance, nullptr
    );
    SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    updateControlVisibility();

    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_brushBg) DeleteObject(g_brushBg);
    if (g_brushHeader) DeleteObject(g_brushHeader);
    if (g_brushCard) DeleteObject(g_brushCard);
    if (g_penBorder) DeleteObject(g_penBorder);
    if (g_fontTitle) DeleteObject(g_fontTitle);
    if (g_fontBold) DeleteObject(g_fontBold);
    if (g_fontRegular) DeleteObject(g_fontRegular);
    if (g_fontSmall) DeleteObject(g_fontSmall);

    return static_cast<int>(msg.wParam);
}

#else
int main() {
    return 0;
}
#endif
