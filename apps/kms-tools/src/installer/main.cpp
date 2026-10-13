#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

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

static HWND g_hwnd = nullptr;
static HWND g_editDir = nullptr;
static HWND g_btnInstall = nullptr;
static HWND g_btnCancel = nullptr;
static HWND g_btnBrowse = nullptr;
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

static Step g_currentStep = Step::Welcome;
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
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-server" / relPath)) return (fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-server" / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-agent" / relPath)) return (fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-agent" / relPath).wstring();
    if (fs::exists(fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-tools" / relPath)) return (fs::current_path() / "out" / "build" / "x64-debug" / "apps" / "kms-tools" / relPath).wstring();

    return L"";
}

#define IDR_PAYLOAD_SERVER     101
#define IDR_PAYLOAD_AGENT      102
#define IDR_PAYLOAD_CERTGEN    103
#define IDR_PAYLOAD_UNINSTALL  104
#define IDR_PAYLOAD_CONSOLE    105

static void registerUninstallInRegistry(const std::wstring& installDir, const std::wstring& uninstExe, const std::wstring& mainExe) {
    HKEY hKey = nullptr;
    const wchar_t* subKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KarunyaMonitoringSystem";

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr);
    }

    if (hKey) {
        const wchar_t* displayName = L"Karunya Monitoring System (KMS)";
        const wchar_t* displayVersion = L"1.0.0";
        const wchar_t* publisher = L"Karunya Institute of Technology and Sciences";
        const wchar_t* urlInfo = L"https://www.karunya.edu";
        std::wstring displayIcon = mainExe + L",0";
        std::wstring uninstStr = L"\"" + uninstExe + L"\"";
        std::wstring quietUninstStr = L"\"" + uninstExe + L"\" /S";
        DWORD sizeKB = 15360;
        DWORD noModify = 1;
        DWORD noRepair = 1;

        RegSetValueExW(hKey, L"DisplayName", 0, REG_SZ, reinterpret_cast<const BYTE*>(displayName), static_cast<DWORD>((wcslen(displayName) + 1) * sizeof(wchar_t)));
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

static void writeCleanDatabaseIfMissing(const std::wstring& dbPath) {
    if (!fs::exists(dbPath)) {
        try {
            fs::path p(dbPath);
            if (p.has_parent_path()) {
                fs::create_directories(p.parent_path());
            }
            // Fresh install starts EMPTY: no users, so first-run admin setup
            // activates (requiresSetup). Never seed hardcoded credentials —
            // the previous embedded Argon2id admin hash could not be verified
            // by the current password verifier and locked fresh installs out.
            std::ofstream f(dbPath);
            f << "{\n"
              << "  \"metadata\": {\n"
              << "    \"format\": \"kms-database\",\n"
              << "    \"lastUpdated\": \"2026-10-12T00:00:00.000Z\",\n"
              << "    \"version\": \"1.0.0\",\n"
              << "    \"dbVersion\": 1\n"
              << "  },\n"
              << "  \"users\": [],\n"
              << "  \"classes\": [],\n"
              << "  \"devices\": [],\n"
              << "  \"auditEvents\": [],\n"
              << "  \"sessions\": []\n"
              << "}\n";
        } catch (...) {}
    }
}

static void writeDefaultServerConfigIfMissing(const std::wstring& cfgPath) {
    if (!fs::exists(cfgPath)) {
        try {
            fs::path p(cfgPath);
            if (p.has_parent_path()) {
                fs::create_directories(p.parent_path());
            }
            std::ofstream f(cfgPath);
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
              << "    \"password\": \"Zanvis@2026\",\n"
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
        std::ofstream f(target / "README-LAB-TEST.txt", std::ios::trunc);
        if (!f.is_open()) return;
        f << "KMS Two-PC Lab Network Test (Windows)\n"
          << "=====================================\n"
          << "One shared database lives on PC1 (the primary server). PC2 runs\n"
          << "only the agent (+ console pointed at PC1). Never start a second\n"
          << "server on PC2: two primaries never share data.\n\n"
          << "PC1 (primary):\n"
          << "  1. Install, launch via the Desktop shortcut (starts server,\n"
          << "     auto-opens kms-console.exe from bin\\).\n"
          << "  2. First-run admin setup in the console; note PC1's LAN IP\n"
          << "     (run ipconfig, e.g. 192.168.10.10).\n"
          << "  3. Verify: curl http://192.168.10.10:8080/api/v1/health\n\n"
          << "PC2 (workstation):\n"
          << "  1. Install. Do NOT start kms-server.exe there.\n"
          << "  2. In a console window (PC2):\n"
          << "       set KMS_SERVER_HOST=192.168.10.10\n"
          << "       set KMS_SERVER_PORT=8080\n"
          << "       \"C:\\Program Files\\KMS\\bin\\kms-agent.exe\"\n"
          << "     (Agent also auto-discovers via UDP beacon on port 5353.)\n"
          << "  3. On PC2, open bin\\kms-console.exe and set the server\n"
          << "     endpoint to 192.168.10.10:8080 in Connection Settings.\n\n"
          << "Verify sharing:\n"
          << "  - Approve PC2's device on PC1 (Lab Workstations -> Pending).\n"
          << "  - Create a student on PC1; it appears on PC2's console too.\n"
          << "  - Heartbeats every ~5s keep PC2 Online; screen frames stream\n"
          << "    to the faculty Live Grid on either console.\n\n"
          << "Firewall (auto-added by installer when the checkbox is set):\n"
          << "  netsh advfirewall firewall add rule name=\"KMS Server API (TCP)\"\n"
          << "    dir=in action=allow protocol=TCP localport=8080,8443,8444\n"
          << "  netsh advfirewall firewall add rule name=\"KMS Discovery Beacon (UDP)\"\n"
          << "    dir=in action=allow protocol=UDP localport=5353\n\n"
          << "Notes: university Wi-Fi often isolates clients; use a wired lab\n"
          << "LAN or hotspot on one subnet if PCs cannot reach each other.\n";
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
    fs::path dataDir = target / "data";
    try {
        fs::create_directories(binDir);
        fs::create_directories(dataDir);
    } catch (...) {}

    // Extract or Copy Server Binary
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 30, 0);
    g_statusText = L"Extracting KMS Server & Native Desktop Platform...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring serverDst = (binDir / "kms-server.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_SERVER, serverDst)) {
        std::wstring serverSrc = findSourceFile(L"kms-server.exe");
        copyFileSafe(serverSrc, serverDst);
    }
    Sleep(100);

    // Extract or Copy Agent Binary
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 50, 0);
    g_statusText = L"Extracting KMS Workstation Agent Service...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring agentDst = (binDir / "kms-agent.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_AGENT, agentDst)) {
        std::wstring agentSrc = findSourceFile(L"kms-agent.exe");
        copyFileSafe(agentSrc, agentDst);
    }
    Sleep(100);

    // Extract or Copy Console (Native Desktop GUI) Binary
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 58, 0);
    g_statusText = L"Extracting KMS Native Desktop Console...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring consoleDst = (binDir / "kms-console.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_CONSOLE, consoleDst)) {
        std::wstring consoleSrc = findSourceFile(L"kms-console.exe");
        copyFileSafe(consoleSrc, consoleDst);
    }
    Sleep(100);

    // Extract or Copy CertGen Binary
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 65, 0);
    g_statusText = L"Extracting KMS Security & Certificate Utilities...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring certDst = (binDir / "kms-certgen.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_CERTGEN, certDst)) {
        std::wstring certSrc = findSourceFile(L"kms-certgen.exe");
        copyFileSafe(certSrc, certDst);
    }
    Sleep(100);

    // Extract or Copy Uninstaller
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 75, 0);
    g_statusText = L"Installing KMS Maintenance & Uninstaller Engine...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    std::wstring uninstDst = (target / "uninstall.exe").wstring();
    if (!extractResourceToFile(IDR_PAYLOAD_UNINSTALL, uninstDst)) {
        std::wstring uninstSrc = findSourceFile(L"kms-uninstall.exe");
        copyFileSafe(uninstSrc, uninstDst);
    }
    Sleep(100);

    // Copy Runtime Dependencies (PostgreSQL Client & OpenSSL DLLs)
    std::vector<std::wstring> runtimeDlls = {
        L"libssl-3-x64.dll", L"libcrypto-3-x64.dll", L"libpq.dll", L"libintl-9.dll"
    };
    for (const auto& dll : runtimeDlls) {
        std::wstring dllSrc = findSourceFile(dll);
        if (dllSrc.empty()) {
            fs::path pgBin = "C:\\Program Files\\PostgreSQL\\16\\bin";
            if (fs::exists(pgBin / dll)) {
                dllSrc = (pgBin / dll).wstring();
            }
        }
        if (!dllSrc.empty()) {
            copyFileSafe(dllSrc, (binDir / dll).wstring());
        }
    }
    Sleep(100);

    // Write default database and server configuration
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 80, 0);
    g_statusText = L"Initializing Database & Master Configuration...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    writeCleanDatabaseIfMissing((dataDir / "kms_database.json").wstring());
    writeDefaultServerConfigIfMissing((target / "config" / "server_config.json").wstring());

    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        fs::path appDataDb = fs::path(localApp) / "Karunya" / "KMS" / "data" / "kms_database.json";
        writeCleanDatabaseIfMissing(appDataDb.wstring());
    }
    wchar_t roamingApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, roamingApp))) {
        fs::path appDataCfg = fs::path(roamingApp) / "Karunya" / "KMS" / "config" / "server_config.json";
        writeDefaultServerConfigIfMissing(appDataCfg.wstring());
    }
    writeDefaultServerConfigIfMissing(L"C:\\ProgramData\\Karunya\\KMS\\config\\server_config.json");
    Sleep(100);

    // Create Shortcuts
    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 90, 0);
    g_statusText = L"Creating Desktop and Start Menu Shortcuts...";
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

    std::wstring exeTarget = (binDir / "kms-server.exe").wstring();
    std::wstring workingDir = binDir.wstring();

    if (g_createDesktopShortcut) {
        wchar_t desktopPath[MAX_PATH] = {};
        SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath);
        std::wstring desktopLnk = (fs::path(desktopPath) / "Karunya Monitoring System.lnk").wstring();
        createShortcut(exeTarget, desktopLnk, L"Karunya Monitoring System (KMS) - Native Platform", workingDir);
    }

    // Start Menu Shortcuts
    wchar_t progPath[MAX_PATH] = {};
    SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, progPath);
    if (progPath[0] == L'\0') {
        SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, progPath);
    }
    fs::path startMenuDir = fs::path(progPath) / "Karunya Monitoring System";
    try { fs::create_directories(startMenuDir); } catch (...) {}
    createShortcut(exeTarget, (startMenuDir / "Karunya Monitoring System.lnk").wstring(), L"Karunya Monitoring System", workingDir);
    createShortcut(uninstDst, (startMenuDir / "Uninstall Karunya Monitoring System.lnk").wstring(), L"Uninstall Karunya Monitoring System", target.wstring());

    // Register with Windows Installed Apps (Settings / Control Panel)
    registerUninstallInRegistry(target.wstring(), uninstDst, exeTarget);

    // Lab network test guide (two-PC shared-database verification steps)
    writeLabTestReadme(target);

    // Configure Firewall Rules (required for LAN operation: HTTP API + UDP discovery)
    if (g_configFirewall) {
        if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 95, 0);
        g_statusText = L"Configuring Windows Defender Firewall for Lab LAN...";
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

        // Remove stale rules first so reinstalls stay idempotent.
        runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Server API (TCP)\"");
        runNetshHidden(L"advfirewall firewall delete rule name=\"KMS Discovery Beacon (UDP)\"");
        bool tcpOk = runNetshHidden(L"advfirewall firewall add rule name=\"KMS Server API (TCP)\" dir=in action=allow protocol=TCP localport=8080,8443,8444");
        bool udpOk = runNetshHidden(L"advfirewall firewall add rule name=\"KMS Discovery Beacon (UDP)\" dir=in action=allow protocol=UDP localport=5353");
        if (!tcpOk || !udpOk) {
            g_statusText = L"Warning: automatic firewall configuration may have failed. See README-LAB-TEST.txt for manual netsh rules.";
            if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
            Sleep(800);
        }
    }

    if (g_progressBar) SendMessageW(g_progressBar, PBM_SETPOS, 100, 0);
    g_statusText = L"Installation successfully completed!";
    g_currentStep = Step::Complete;
    if (g_hwnd) PostMessageW(g_hwnd, WM_USER + 2, 0, 0);
    return 0;
}

static void updateControlVisibility() {
    if (g_currentStep == Step::Welcome) {
        ShowWindow(g_editDir, SW_SHOW);
        ShowWindow(g_btnBrowse, SW_SHOW);
        ShowWindow(g_chkDesktop, SW_SHOW);
        ShowWindow(g_chkFirewall, SW_SHOW);
        ShowWindow(g_progressBar, SW_HIDE);
        ShowWindow(g_chkLaunch, SW_HIDE);
        SetWindowTextW(g_btnInstall, L"Install");
        SetWindowTextW(g_btnCancel, L"Cancel");
        EnableWindow(g_btnInstall, TRUE);
    } else if (g_currentStep == Step::Installing) {
        ShowWindow(g_editDir, SW_HIDE);
        ShowWindow(g_btnBrowse, SW_HIDE);
        ShowWindow(g_chkDesktop, SW_HIDE);
        ShowWindow(g_chkFirewall, SW_HIDE);
        ShowWindow(g_progressBar, SW_SHOW);
        ShowWindow(g_chkLaunch, SW_HIDE);
        EnableWindow(g_btnInstall, FALSE);
        EnableWindow(g_btnCancel, FALSE);
    } else if (g_currentStep == Step::Complete) {
        ShowWindow(g_editDir, SW_HIDE);
        ShowWindow(g_btnBrowse, SW_HIDE);
        ShowWindow(g_chkDesktop, SW_HIDE);
        ShowWindow(g_chkFirewall, SW_HIDE);
        ShowWindow(g_progressBar, SW_HIDE);
        ShowWindow(g_chkLaunch, SW_SHOW);
        SetWindowTextW(g_btnInstall, L"Finish");
        ShowWindow(g_btnCancel, SW_HIDE);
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
    RECT headerRect = {0, 0, width, 80};
    FillRect(memDC, &headerRect, g_brushHeader);

    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));
    SelectObject(memDC, g_fontTitle);
    TextOutW(memDC, 24, 16, L"Karunya Monitoring System (KMS)", 31);

    SelectObject(memDC, g_fontSmall);
    SetTextColor(memDC, RGB(224, 231, 255));
    TextOutW(memDC, 24, 48, L"Enterprise University Laboratory Management & Academic Session Platform v1.0.0", 78);

    // Body Card
    RECT cardRect = {24, 100, width - 24, height - 70};
    FillRect(memDC, &cardRect, g_brushCard);
    FrameRect(memDC, &cardRect, g_brushHeader);

    SetTextColor(memDC, RGB(15, 23, 42));

    if (g_currentStep == Step::Welcome) {
        SelectObject(memDC, g_fontBold);
        TextOutW(memDC, 44, 120, L"Ready to install Karunya Monitoring System", 42);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 44, 150, L"Select the destination folder where KMS will be installed:", 58);
        TextOutW(memDC, 44, 235, L"Additional Setup Options:", 25);
    } else if (g_currentStep == Step::Installing) {
        SelectObject(memDC, g_fontBold);
        TextOutW(memDC, 44, 130, L"Installing KMS Components...", 28);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 44, 165, g_statusText.c_str(), static_cast<int>(g_statusText.length()));
    } else if (g_currentStep == Step::Complete) {
        SelectObject(memDC, g_fontBold);
        SetTextColor(memDC, RGB(13, 82, 156));
        TextOutW(memDC, 44, 130, L"Installation Successfully Completed!", 36);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 44, 165, L"KMS Server, Native Desktop App, and Workstation Agent are ready for use.", 72);
        TextOutW(memDC, 44, 195, L"Administrator Account: admin@karunya.edu", 39);
    }

    // Bottom Divider
    HPEN oldPen = (HPEN)SelectObject(memDC, g_penBorder);
    MoveToEx(memDC, 0, height - 60, nullptr);
    LineTo(memDC, width, height - 60);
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
    case WM_USER + 1:
    case WM_USER + 2:
        updateControlVisibility();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BTN_INSTALL) {
            if (g_currentStep == Step::Welcome) {
                wchar_t buf[MAX_PATH] = {};
                GetWindowTextW(g_editDir, buf, MAX_PATH);
                if (wcslen(buf) > 0) g_installPath = buf;

                g_createDesktopShortcut = (SendMessageW(g_chkDesktop, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_configFirewall = (SendMessageW(g_chkFirewall, BM_GETCHECK, 0, 0) == BST_CHECKED);

                CreateThread(nullptr, 0, performInstallationThread, nullptr, 0, nullptr);
            } else if (g_currentStep == Step::Complete) {
                bool shouldLaunch = (SendMessageW(g_chkLaunch, BM_GETCHECK, 0, 0) == BST_CHECKED);
                if (shouldLaunch) {
                    std::wstring exe = (fs::path(g_installPath) / "bin" / "kms-server.exe").wstring();
                    std::wstring binDir = (fs::path(g_installPath) / "bin").wstring();
                    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, binDir.c_str(), SW_SHOWNORMAL);
                }
                PostQuitMessage(0);
            }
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

    g_fontTitle = CreateFontW(20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontBold = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontRegular = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontSmall = CreateFontW(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    // Default to standard Program Files location
    wchar_t progFiles[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, progFiles))) {
        g_installPath = (fs::path(progFiles) / "KMS").wstring();
    } else {
        g_installPath = L"C:\\Program Files\\KMS";
    }

    // Command line arguments parsing (Silent mode, custom directory)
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

    int winW = 620;
    int winH = 460;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int winX = (screenW - winW) / 2;
    int winY = (screenH - winH) / 2;

    g_hwnd = CreateWindowExW(
        0, L"KMS_Setup_Wizard_Class",
        L"Karunya Monitoring System (KMS) — Setup Wizard",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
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

    // Controls
    g_editDir = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", g_installPath.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        44, 180, 420, 28, g_hwnd, toHMenu(IDC_EDIT_DIR), hInstance, nullptr
    );
    SendMessageW(g_editDir, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    g_btnBrowse = CreateWindowExW(
        0, L"BUTTON", L"Browse...",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        475, 180, 95, 28, g_hwnd, toHMenu(IDC_BTN_BROWSE), hInstance, nullptr
    );
    SendMessageW(g_btnBrowse, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    g_chkDesktop = CreateWindowExW(
        0, L"BUTTON", L"Create a Desktop Shortcut for KMS Native Console",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        44, 265, 500, 24, g_hwnd, toHMenu(IDC_CHK_DESKTOP), hInstance, nullptr
    );
    SendMessageW(g_chkDesktop, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkDesktop, BM_SETCHECK, BST_CHECKED, 0);

    g_chkFirewall = CreateWindowExW(
        0, L"BUTTON", L"Automatically configure Windows Defender Firewall for Lab LAN",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        44, 295, 500, 24, g_hwnd, toHMenu(IDC_CHK_FIREWALL), hInstance, nullptr
    );
    SendMessageW(g_chkFirewall, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkFirewall, BM_SETCHECK, BST_CHECKED, 0);

    g_progressBar = CreateWindowExW(
        0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | PBS_SMOOTH,
        44, 210, 526, 26, g_hwnd, toHMenu(IDC_PROGRESS), hInstance, nullptr
    );

    g_chkLaunch = CreateWindowExW(
        0, L"BUTTON", L"Launch Karunya Monitoring System now",
        WS_CHILD | BS_AUTOCHECKBOX,
        44, 240, 500, 24, g_hwnd, toHMenu(IDC_CHK_LAUNCH), hInstance, nullptr
    );
    SendMessageW(g_chkLaunch, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);
    SendMessageW(g_chkLaunch, BM_SETCHECK, BST_CHECKED, 0);

    // Bottom Action Buttons
    g_btnInstall = CreateWindowExW(
        0, L"BUTTON", L"Install",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        375, winH - 95, 105, 34, g_hwnd, toHMenu(IDC_BTN_INSTALL), hInstance, nullptr
    );
    SendMessageW(g_btnInstall, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_btnCancel = CreateWindowExW(
        0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        490, winH - 95, 95, 34, g_hwnd, toHMenu(IDC_BTN_CANCEL), hInstance, nullptr
    );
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
