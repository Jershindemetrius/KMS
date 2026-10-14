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

namespace fs = std::filesystem;

inline HMENU toHMenu(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

static constexpr int IDC_BTN_UNINSTALL = 2001;
static constexpr int IDC_BTN_CANCEL = 2002;
static constexpr int IDC_CHK_REMOVE_DATA = 2003;
static constexpr int IDC_PROGRESS = 2004;

static HWND g_hwnd = nullptr;
static HWND g_btnUninstall = nullptr;
static HWND g_btnCancel = nullptr;
static HWND g_chkRemoveData = nullptr;
static HWND g_progressBar = nullptr;

static HFONT g_fontTitle = nullptr;
static HFONT g_fontRegular = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontSmall = nullptr;

static HBRUSH g_brushBg = nullptr;
static HBRUSH g_brushHeader = nullptr;
static HBRUSH g_brushCard = nullptr;
static HPEN g_penBorder = nullptr;

enum class UninstStep {
    Confirm,
    Uninstalling,
    Complete
};

static UninstStep g_currentStep = UninstStep::Confirm;
static std::wstring g_installPath = L"C:\\Program Files\\KMS";
static std::wstring g_statusText = L"Ready to uninstall.";
static bool g_removeUserData = false;

// Terminate running processes by name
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
    
    // Try HKLM (All Users)
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, subKey);
    // Try HKCU (Current User)
    RegDeleteKeyW(HKEY_CURRENT_USER, subKey);

    // Remove Student Agent and Server auto-start Run keys if present
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemAgent");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"KarunyaMonitoringSystemServer");
}

// Remove Desktop and Start Menu Shortcuts
static void removeShortcuts() {
    const std::vector<std::wstring> shortcutNames = {
        L"Karunya Monitoring System.lnk",
        L"Karunya Monitoring System Console.lnk",
        L"Karunya Monitoring System Agent.lnk",
        L"Karunya Monitoring System Server.lnk",
        L"Uninstall Karunya Monitoring System.lnk",
        L"Uninstall KMS.lnk"
    };

    // 1. Desktop Shortcut
    wchar_t desktopPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktopPath))) {
        for (const auto& name : shortcutNames) {
            fs::path deskLnk = fs::path(desktopPath) / name;
            try { if (fs::exists(deskLnk)) fs::remove(deskLnk); } catch (...) {}
        }
    }
    // Public Desktop
    wchar_t commonDesktop[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, 0, commonDesktop))) {
        for (const auto& name : shortcutNames) {
            fs::path deskLnk = fs::path(commonDesktop) / name;
            try { if (fs::exists(deskLnk)) fs::remove(deskLnk); } catch (...) {}
        }
    }

    // 2. Start Menu Shortcuts
    wchar_t progPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, progPath))) {
        fs::path startMenuDir = fs::path(progPath) / "Karunya Monitoring System";
        try { if (fs::exists(startMenuDir)) fs::remove_all(startMenuDir); } catch (...) {}
    }
    wchar_t userProgPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, userProgPath))) {
        fs::path startMenuDir = fs::path(userProgPath) / "Karunya Monitoring System";
        try { if (fs::exists(startMenuDir)) fs::remove_all(startMenuDir); } catch (...) {}
    }
}

// Remove Windows Firewall Rules
static void removeFirewallRules() {
    system("netsh advfirewall firewall delete rule name=\"KMS Server API (TCP)\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery Beacon (UDP)\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Lab Server HTTP/WS\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery UDP In\" >nul 2>&1");
    system("netsh advfirewall firewall delete rule name=\"KMS Discovery UDP Out\" >nul 2>&1");
}

// Delete user data if requested
static void removeUserDataFolders() {
    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        fs::path p = fs::path(localApp) / "Karunya" / "KMS";
        try { if (fs::exists(p)) fs::remove_all(p); } catch (...) {}
    }

    wchar_t roamingApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, roamingApp))) {
        fs::path p = fs::path(roamingApp) / "Karunya" / "KMS";
        try { if (fs::exists(p)) fs::remove_all(p); } catch (...) {}
    }
}

static DWORD WINAPI performUninstallationThread(LPVOID /*param*/) {
    g_currentStep = UninstStep::Uninstalling;
    PostMessageW(g_hwnd, WM_USER + 1, 0, 0);

    // 1. Terminate running processes
    SendMessageW(g_progressBar, PBM_SETPOS, 20, 0);
    g_statusText = L"Closing running KMS services and background processes...";
    InvalidateRect(g_hwnd, nullptr, FALSE);
    killProcessByName(L"kms-server.exe");
    killProcessByName(L"kms-agent.exe");
    killProcessByName(L"kms-console.exe");
    killProcessByName(L"kms-certgen.exe");
    Sleep(500);

    // 2. Remove Shortcuts
    SendMessageW(g_progressBar, PBM_SETPOS, 40, 0);
    g_statusText = L"Removing Desktop and Start Menu Shortcuts...";
    InvalidateRect(g_hwnd, nullptr, FALSE);
    removeShortcuts();
    Sleep(300);

    // 3. Remove Firewall Rules
    SendMessageW(g_progressBar, PBM_SETPOS, 60, 0);
    g_statusText = L"Cleaning up Windows Defender Firewall rules...";
    InvalidateRect(g_hwnd, nullptr, FALSE);
    removeFirewallRules();
    Sleep(300);

    // 4. Remove Registry entries
    SendMessageW(g_progressBar, PBM_SETPOS, 80, 0);
    g_statusText = L"Unregistering application from Windows Installed Apps...";
    InvalidateRect(g_hwnd, nullptr, FALSE);
    removeRegistryEntries();
    Sleep(300);

    // 5. Remove User data if checked
    if (g_removeUserData) {
        g_statusText = L"Removing user databases, configurations, and logs...";
        InvalidateRect(g_hwnd, nullptr, FALSE);
        removeUserDataFolders();
    }

    // 6. Delete installation directory binaries
    SendMessageW(g_progressBar, PBM_SETPOS, 95, 0);
    g_statusText = L"Removing installation files and components...";
    InvalidateRect(g_hwnd, nullptr, FALSE);

    try {
        fs::path target(g_installPath);
        if (fs::exists(target / "bin")) {
            fs::remove_all(target / "bin");
        }
        if (fs::exists(target / "data")) {
            fs::remove_all(target / "data");
        }
        if (fs::exists(target / "share")) {
            fs::remove_all(target / "share");
        }
    } catch (...) {}

    // Schedule self-delete of uninstaller and install dir via background cmd
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring selfExe = exePath;

    std::wstring cmd = L"cmd.exe /c timeout /t 2 >nul & del /f /q \"" + selfExe + L"\" & rmdir /s /q \"" + g_installPath + L"\"";
    STARTUPINFOW si = { sizeof(si) };
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (pi.hProcess) CloseHandle(pi.hProcess);
    if (pi.hThread) CloseHandle(pi.hThread);

    SendMessageW(g_progressBar, PBM_SETPOS, 100, 0);
    g_statusText = L"Uninstallation successfully completed!";
    g_currentStep = UninstStep::Complete;
    PostMessageW(g_hwnd, WM_USER + 2, 0, 0);
    return 0;
}

static void updateControlVisibility() {
    if (g_currentStep == UninstStep::Confirm) {
        ShowWindow(g_chkRemoveData, SW_SHOW);
        ShowWindow(g_progressBar, SW_HIDE);
        SetWindowTextW(g_btnUninstall, L"Uninstall");
        SetWindowTextW(g_btnCancel, L"Cancel");
        EnableWindow(g_btnUninstall, TRUE);
    } else if (g_currentStep == UninstStep::Uninstalling) {
        ShowWindow(g_chkRemoveData, SW_HIDE);
        ShowWindow(g_progressBar, SW_SHOW);
        EnableWindow(g_btnUninstall, FALSE);
        EnableWindow(g_btnCancel, FALSE);
    } else if (g_currentStep == UninstStep::Complete) {
        ShowWindow(g_chkRemoveData, SW_HIDE);
        ShowWindow(g_progressBar, SW_HIDE);
        SetWindowTextW(g_btnUninstall, L"Finish");
        ShowWindow(g_btnCancel, SW_HIDE);
        EnableWindow(g_btnUninstall, TRUE);
    }
}

static void onPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT clientRect;
    GetClientRect(hwnd, &clientRect);
    int width = clientRect.right;
    int height = clientRect.bottom;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBitmap = CreateCompatibleBitmap(hdc, width, height);
    HGDIOBJ oldBitmap = SelectObject(memDC, memBitmap);

    FillRect(memDC, &clientRect, g_brushBg);

    // Header Banner
    RECT headerRect = {0, 0, width, 80};
    FillRect(memDC, &headerRect, g_brushHeader);

    SetBkMode(memDC, TRANSPARENT);
    SetTextColor(memDC, RGB(255, 255, 255));
    SelectObject(memDC, g_fontTitle);
    TextOutW(memDC, 24, 16, L"Uninstall Karunya Monitoring System (KMS)", 41);

    SelectObject(memDC, g_fontSmall);
    SetTextColor(memDC, RGB(224, 231, 255));
    TextOutW(memDC, 24, 48, L"Remove KMS Server, Workstation Agent, and University Security Components", 71);

    // Body Card
    RECT cardRect = {24, 100, width - 24, height - 70};
    FillRect(memDC, &cardRect, g_brushCard);
    FrameRect(memDC, &cardRect, g_brushHeader);

    SetTextColor(memDC, RGB(15, 23, 42));

    if (g_currentStep == UninstStep::Confirm) {
        SelectObject(memDC, g_fontBold);
        TextOutW(memDC, 44, 120, L"Are you sure you want to completely remove KMS?", 47);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        std::wstring msg = L"This will remove Karunya Monitoring System from: " + g_installPath;
        TextOutW(memDC, 44, 150, msg.c_str(), static_cast<int>(msg.length()));
        TextOutW(memDC, 44, 175, L"All shortcuts, firewall rules, and application binaries will be removed.", 73);
    } else if (g_currentStep == UninstStep::Uninstalling) {
        SelectObject(memDC, g_fontBold);
        TextOutW(memDC, 44, 130, L"Uninstalling KMS Components...", 30);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 44, 165, g_statusText.c_str(), static_cast<int>(g_statusText.length()));
    } else if (g_currentStep == UninstStep::Complete) {
        SelectObject(memDC, g_fontBold);
        SetTextColor(memDC, RGB(13, 82, 156));
        TextOutW(memDC, 44, 130, L"KMS Uninstallation Successfully Completed!", 42);

        SelectObject(memDC, g_fontRegular);
        SetTextColor(memDC, RGB(71, 85, 105));
        TextOutW(memDC, 44, 165, L"Karunya Monitoring System has been completely removed from your computer.", 73);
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

static LRESULT CALLBACK UninstWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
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
        if (id == IDC_BTN_UNINSTALL) {
            if (g_currentStep == UninstStep::Confirm) {
                g_removeUserData = (SendMessageW(g_chkRemoveData, BM_GETCHECK, 0, 0) == BST_CHECKED);
                CreateThread(nullptr, 0, performUninstallationThread, nullptr, 0, nullptr);
            } else if (g_currentStep == UninstStep::Complete) {
                PostQuitMessage(0);
            }
        } else if (id == IDC_BTN_CANCEL) {
            PostQuitMessage(0);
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

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPSTR lpCmdLine, int /*nCmdShow*/) {
    FreeConsole();
    HWND consoleHwnd = GetConsoleWindow();
    if (consoleHwnd) ShowWindow(consoleHwnd, SW_HIDE);

    // Get current installation directory from uninstaller executable location
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    fs::path p(exePath);
    g_installPath = p.parent_path().wstring();

    // Support silent uninstall flag /S
    if (lpCmdLine && (strstr(lpCmdLine, "/S") || strstr(lpCmdLine, "/silent") || strstr(lpCmdLine, "-s"))) {
        performUninstallationThread(nullptr);
        return 0;
    }

    INITCOMMONCONTROLSEX icex = {};
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icex);

    g_brushBg = CreateSolidBrush(RGB(248, 250, 252));
    g_brushHeader = CreateSolidBrush(RGB(185, 28, 28)); // Cardinal Red for Uninstaller
    g_brushCard = CreateSolidBrush(RGB(255, 255, 255));
    g_penBorder = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));

    g_fontTitle = CreateFontW(20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontBold = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontRegular = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_fontSmall = CreateFontW(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.lpfnWndProc = UninstWndProc;
    wcex.hInstance = hInstance;
    wcex.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wcex.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = g_brushBg;
    wcex.lpszClassName = L"KMS_Uninstaller_Wizard_Class";
    RegisterClassExW(&wcex);

    int winW = 620;
    int winH = 430;
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int winX = (screenW - winW) / 2;
    int winY = (screenH - winH) / 2;

    g_hwnd = CreateWindowExW(
        0, L"KMS_Uninstaller_Wizard_Class",
        L"Karunya Monitoring System (KMS) — Uninstall Wizard",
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
    g_chkRemoveData = CreateWindowExW(
        0, L"BUTTON", L"Also delete user database, local settings, and logs (%LOCALAPPDATA%\\Karunya\\KMS)",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        44, 215, 520, 24, g_hwnd, toHMenu(IDC_CHK_REMOVE_DATA), hInstance, nullptr
    );
    SendMessageW(g_chkRemoveData, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    g_progressBar = CreateWindowExW(
        0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | PBS_SMOOTH,
        44, 205, 526, 26, g_hwnd, toHMenu(IDC_PROGRESS), hInstance, nullptr
    );

    g_btnUninstall = CreateWindowExW(
        0, L"BUTTON", L"Uninstall",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        375, winH - 95, 105, 34, g_hwnd, toHMenu(IDC_BTN_UNINSTALL), hInstance, nullptr
    );
    SendMessageW(g_btnUninstall, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

    g_btnCancel = CreateWindowExW(
        0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        490, winH - 95, 95, 34, g_hwnd, toHMenu(IDC_BTN_CANCEL), hInstance, nullptr
    );
    SendMessageW(g_btnCancel, WM_SETFONT, (WPARAM)g_fontRegular, TRUE);

    ShowWindow(g_hwnd, SW_SHOWNORMAL);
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
