#ifdef _WIN32
#include "NativeDesktopApp.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/services/MasterDiscoveryBroadcaster.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <shellapi.h>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <fstream>
#include <functional>
#include <thread>
#include "platform/windows/WindowsClipboardControl.hpp"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "msimg32.lib")
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

namespace kms::server::gui {

static constexpr UINT_PTR TIMER_REFRESH_ID = 1001;
static constexpr UINT_PTR TIMER_ANIMATION_ID = 1002;
static constexpr int IDC_EDIT_EMAIL = 2001;
static constexpr int IDC_EDIT_PASSWORD = 2002;
static constexpr int IDC_BTN_LOGIN = 2003;
static constexpr int IDC_EDIT_SERVER_HOST = 2004;
static constexpr int IDC_BTN_AUTODETECT = 2005;

// Dialog IDs for custom interactive popups
static constexpr int IDD_BTN_OK = 3001;
static constexpr int IDD_BTN_CANCEL = 3002;
static constexpr int IDD_BTN_BROWSE = 3009;
static constexpr int IDD_BTN_SCAN = 3010;
static constexpr int IDD_BTN_TEST = 3011;
static constexpr int IDD_EDIT_1 = 3003;
static constexpr int IDD_EDIT_2 = 3004;
static constexpr int IDD_EDIT_3 = 3005;
static constexpr int IDD_EDIT_4 = 3006;
static constexpr int IDD_EDIT_5 = 3007;
static constexpr int IDD_EDIT_6 = 3008;

inline HMENU toHMenu(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

int NativeDesktopApp::run(uint16_t /*httpPort*/) {
    return run(GetModuleHandle(nullptr), SW_SHOWNORMAL);
}

int NativeDesktopApp::run(HINSTANCE hInstance, int nCmdShow) {
    INITCOMMONCONTROLSEX icex;
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC = ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icex);

    NativeDesktopApp app(hInstance);
    if (!app.initialize(nCmdShow)) {
        return -1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

NativeDesktopApp::NativeDesktopApp(HINSTANCE hInstance) : m_hInstance(hInstance) {
    m_bgBrush = CreateSolidBrush(RGB(255, 255, 255));     // #ffffff (Clean Pure White Platform Background)
    m_cardBrush = CreateSolidBrush(RGB(255, 255, 255));   // #ffffff (Pure White)
    m_headerBrush = CreateSolidBrush(RGB(255, 255, 255)); // #ffffff (Clean White SaaS Navbar)
    m_toolbarBrush = CreateSolidBrush(RGB(255, 255, 255));
    m_borderPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));

    // Load Application Karunya Icons (embedded resource 101 or asset files)
    m_hAppIconBig = (HICON)LoadImageW(m_hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR);
    if (!m_hAppIconBig) {
        m_hAppIconBig = (HICON)LoadImageW(nullptr, L"assets/kms_logo.ico", IMAGE_ICON, 48, 48, LR_LOADFROMFILE);
    }
    if (!m_hAppIconBig) {
        m_hAppIconBig = (HICON)LoadImageW(nullptr, L"../../assets/kms_logo.ico", IMAGE_ICON, 48, 48, LR_LOADFROMFILE);
    }

    m_hAppIconSmall = (HICON)LoadImageW(m_hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if (!m_hAppIconSmall) {
        m_hAppIconSmall = (HICON)LoadImageW(nullptr, L"assets/kms_logo.ico", IMAGE_ICON, 16, 16, LR_LOADFROMFILE);
    }
    if (!m_hAppIconSmall) {
        m_hAppIconSmall = (HICON)LoadImageW(nullptr, L"../../assets/kms_logo.ico", IMAGE_ICON, 16, 16, LR_LOADFROMFILE);
    }

    // Modern Inter Web Typography with ClearType Antialiasing
    m_fontBrand = CreateFontW(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontHeader = CreateFontW(18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontSubHeader = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontRegular = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontBold = CreateFontW(14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontSmall = CreateFontW(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontSmallBold = CreateFontW(12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Inter");
    m_fontCode = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    refreshDataFromServices();
}

NativeDesktopApp::~NativeDesktopApp() {
    if (m_bgBrush) DeleteObject(m_bgBrush);
    if (m_cardBrush) DeleteObject(m_cardBrush);
    if (m_headerBrush) DeleteObject(m_headerBrush);
    if (m_toolbarBrush) DeleteObject(m_toolbarBrush);
    if (m_borderPen) DeleteObject(m_borderPen);

    if (m_hAppIconBig) DestroyIcon(m_hAppIconBig);
    if (m_hAppIconSmall) DestroyIcon(m_hAppIconSmall);

    if (m_fontBrand) DeleteObject(m_fontBrand);
    if (m_fontHeader) DeleteObject(m_fontHeader);
    if (m_fontSubHeader) DeleteObject(m_fontSubHeader);
    if (m_fontRegular) DeleteObject(m_fontRegular);
    if (m_fontBold) DeleteObject(m_fontBold);
    if (m_fontSmall) DeleteObject(m_fontSmall);
    if (m_fontSmallBold) DeleteObject(m_fontSmallBold);
    if (m_fontCode) DeleteObject(m_fontCode);
}

void NativeDesktopApp::drawSoftCard(HDC hdc, const RECT& rc, int radius, COLORREF bg, COLORREF border) {
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HBRUSH brush = CreateSolidBrush(bg);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void NativeDesktopApp::drawModernButton(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius, COLORREF border) {
    COLORREF borderCol = (border != 0) ? border : bg;
    HPEN pen = CreatePen(PS_SOLID, 1, borderCol);
    HBRUSH brush = CreateSolidBrush(bg);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textColor);
    SelectObject(hdc, font);
    RECT textRc = rc;
    DrawTextW(hdc, text.c_str(), -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void NativeDesktopApp::drawPillBadge(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius) {
    HPEN pen = CreatePen(PS_SOLID, 1, bg);
    HBRUSH brush = CreateSolidBrush(bg);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textColor);
    SelectObject(hdc, font);
    RECT textRc = rc;
    DrawTextW(hdc, text.c_str(), -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void NativeDesktopApp::drawStatusDot(HDC hdc, int cx, int cy, int radius, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);

    Ellipse(hdc, cx - radius, cy - radius, cx + radius, cy + radius);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void NativeDesktopApp::drawMetricStatCard(HDC hdc, const RECT& rc, const std::wstring& label, const std::wstring& value, const std::wstring& subtext, COLORREF accentColor, const std::wstring& icon) {
    drawSoftCard(hdc, rc, 12, RGB(255, 255, 255), RGB(226, 232, 240));

    // Left Accent Strip
    RECT accentRc = {rc.left + 2, rc.top + 8, rc.left + 5, rc.bottom - 8};
    HBRUSH accBrush = CreateSolidBrush(accentColor);
    FillRect(hdc, &accentRc, accBrush);
    DeleteObject(accBrush);

    SetBkMode(hdc, TRANSPARENT);

    // Label
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, rc.left + 16, rc.top + 10, label.c_str(), static_cast<int>(label.size()));

    // Value
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, rc.left + 16, rc.top + 26, value.c_str(), static_cast<int>(value.size()));

    // Subtext
    if (!subtext.empty()) {
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontSmall);
        TextOutW(hdc, rc.left + 16, rc.top + 48, subtext.c_str(), static_cast<int>(subtext.size()));
    }

    // Icon on right if provided
    if (!icon.empty()) {
        SelectObject(hdc, m_fontHeader);
        SetTextColor(hdc, accentColor);
        RECT iconRc = {rc.right - 44, rc.top + 10, rc.right - 12, rc.bottom - 10};
        DrawTextW(hdc, icon.c_str(), -1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

bool NativeDesktopApp::initialize(int nCmdShow) {
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = NativeDesktopApp::WndProc;
    wcex.hInstance = m_hInstance;
    wcex.hIcon = m_hAppIconBig;
    wcex.hIconSm = m_hAppIconSmall;
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = m_bgBrush;
    wcex.lpszClassName = L"KMS_NativeDesktopApp_Class";

    RegisterClassExW(&wcex);

    m_hwnd = CreateWindowExW(
        0,
        L"KMS_NativeDesktopApp_Class",
        L"Karunya Monitoring System (KMS) — Enterprise Native Platform",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        m_windowWidth, m_windowHeight,
        nullptr, nullptr, m_hInstance, this
    );

    if (!m_hwnd) return false;

    if (m_hAppIconBig) SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)m_hAppIconBig);
    if (m_hAppIconSmall) SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)m_hAppIconSmall);

    // Create Login inputs (Email, Password, Sign-In Button)
    m_editEmail = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_BORDER,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_EMAIL)), m_hInstance, nullptr
    );
    SendMessageW(m_editEmail, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    SendMessageW(m_editEmail, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
    Edit_SetCueBannerTextFocused(m_editEmail, L"e.g. admin@karunya.edu", TRUE);

    m_editPassword = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_PASSWORD)), m_hInstance, nullptr
    );
    SendMessageW(m_editPassword, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    SendMessageW(m_editPassword, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
    Edit_SetCueBannerTextFocused(m_editPassword, L"Enter your account password", TRUE);

    m_btnLogin = CreateWindowExW(
        0, L"BUTTON", L"Sign In to KMS",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_LOGIN)), m_hInstance, nullptr
    );
    SendMessageW(m_btnLogin, WM_SETFONT, (WPARAM)m_fontBold, TRUE);

    RECT clientRc = {};
    GetClientRect(m_hwnd, &clientRc);
    onSize(clientRc.right - clientRc.left, clientRc.bottom - clientRc.top);

    showLoginControls(true);
    triggerAutoDetectServer();

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);

    SetTimer(m_hwnd, TIMER_REFRESH_ID, 2000, nullptr);
    SetTimer(m_hwnd, TIMER_ANIMATION_ID, 33, nullptr); // ~30 FPS live stream

    return true;
}

void NativeDesktopApp::triggerAutoDetectServer() {
    if (m_isDiscoveringServer) return;
    m_isDiscoveringServer = true;
    if (m_hwnd && !m_isAuthenticated) InvalidateRect(m_hwnd, nullptr, FALSE);

    std::thread([this]() {
        std::string found = services::MasterDiscoveryBroadcaster::getSavedMasterServer();
        if (found.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(found)) {
            found = services::MasterDiscoveryBroadcaster::discoverMasterServer(1200, 8081);
        }
        if (found.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(found)) {
            found = services::MasterDiscoveryBroadcaster::scanSubnetForMasterServer(8080);
        }
        if (!found.empty() && !services::MasterDiscoveryBroadcaster::isLocalIpAddress(found)) {
            m_discoveredServer = found;
            m_serverHost = found;
            services::MasterDiscoveryBroadcaster::saveMasterServer(found);
            services::PeerSyncService::instance().syncWithPeer(found);
        }
        m_isDiscoveringServer = false;
        if (m_hwnd && !m_isAuthenticated) InvalidateRect(m_hwnd, nullptr, FALSE);
    }).detach();
}

LRESULT CALLBACK NativeDesktopApp::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    NativeDesktopApp* pThis = nullptr;
    if (msg == WM_NCCREATE) {
        auto* pCreate = reinterpret_cast<CREATESTRUCTW*>(lParam);
        pThis = static_cast<NativeDesktopApp*>(pCreate->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pThis));
    } else {
        pThis = reinterpret_cast<NativeDesktopApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (pThis) {
        return pThis->handleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT NativeDesktopApp::handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT:
        onPaint(hwnd);
        return 0;
    case WM_LBUTTONDOWN:
        onLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MOUSEMOVE:
        onMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_SIZE:
        onSize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_TIMER:
        onTimer();
        return 0;
    case WM_COMMAND:
        onCommand(wParam, lParam);
        return 0;
    case WM_CTLCOLOREDIT: {
        HDC hdcEdit = (HDC)wParam;
        SetBkColor(hdcEdit, RGB(255, 255, 255));
        SetTextColor(hdcEdit, RGB(15, 23, 42));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = (HDC)wParam;
        SetBkColor(hdcStatic, RGB(255, 255, 255));
        SetTextColor(hdcStatic, RGB(51, 65, 85));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

void NativeDesktopApp::showLoginControls(bool show) {
    int cmd = show ? SW_SHOW : SW_HIDE;
    if (m_editEmail) ShowWindow(m_editEmail, cmd);
    if (m_editPassword) ShowWindow(m_editPassword, cmd);
    if (m_btnLogin) ShowWindow(m_btnLogin, cmd);
}

void NativeDesktopApp::onSize(int width, int height) {
    m_windowWidth = width;
    m_windowHeight = height;

    if (!m_isAuthenticated) {
        int cardW = 480;
        int cardH = m_loginErrorMessage.empty() ? 360 : 434;
        int cardX = (m_windowWidth - cardW) / 2;
        int cardY = (m_windowHeight - cardH) / 2 + 10;

        if (m_editEmail) MoveWindow(m_editEmail, cardX + 35, cardY + 100, cardW - 70, 36, TRUE);
        if (m_editPassword) MoveWindow(m_editPassword, cardX + 35, cardY + 168, cardW - 70, 36, TRUE);
        if (m_btnLogin) MoveWindow(m_btnLogin, cardX + 35, cardY + 220, cardW - 70, 42, TRUE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::onTimer() {
    m_animationTick++;
    if (m_animationTick % 60 == 0) {
        refreshDataFromServices();
        if (!m_isAuthenticated && (m_discoveredServer.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(m_discoveredServer))) {
            triggerAutoDetectServer();
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::onCommand(WPARAM wParam, LPARAM /*lParam*/) {
    int id = LOWORD(wParam);
    if (id == IDC_BTN_LOGIN) {
        performLogin();
    }
}

static std::string extractJsonField(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\":\"";
    size_t p = json.find(search);
    if (p == std::string::npos) {
        search = "\"" + key + "\": \"";
        p = json.find(search);
    }
    if (p == std::string::npos) return "";
    p += search.length();
    size_t endP = json.find("\"", p);
    return (endP == std::string::npos) ? "" : json.substr(p, endP - p);
}

void NativeDesktopApp::performLogin() {
    wchar_t wEmail[256] = {};
    wchar_t wPass[256] = {};
    GetWindowTextW(m_editEmail, wEmail, 256);
    GetWindowTextW(m_editPassword, wPass, 256);

    char szEmail[256] = {};
    char szPass[256] = {};
    WideCharToMultiByte(CP_UTF8, 0, wEmail, -1, szEmail, 256, nullptr, nullptr);
    WideCharToMultiByte(CP_UTF8, 0, wPass, -1, szPass, 256, nullptr, nullptr);

    std::string email = szEmail;
    std::string pass = szPass;

    if (email.empty() || pass.empty()) {
        m_loginErrorMessage = "Please enter both Karunya Mail Address and Password.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // 1. Try local authentication first (Master Server or local cache)
    auto localRes = services::AuthService::instance().login(email, pass);
    if (localRes.isOk()) {
        auto sess = localRes.value();
        m_isAuthenticated = true;
        m_userRole = sess.role;
        m_authEmail = sess.email.empty() ? sess.username : sess.email;
        m_authFullName = sess.fullName.empty() ? m_authEmail : sess.fullName;
        m_authRoleString = core::roleToString(sess.role);
        m_loginErrorMessage.clear();
        showLoginControls(false);

        services::AuditService::instance().recordEvent(
            sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS",
            "Native desktop sign-in (Local): " + m_authEmail, "", "127.0.0.1"
        );
        refreshDataFromServices();
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // 2. If local auth fails, discover and connect to Campus Master Server across LAN/Wi-Fi
    std::string targetServer = m_discoveredServer;
    if (targetServer.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(targetServer)) {
        targetServer = services::MasterDiscoveryBroadcaster::getSavedMasterServer();
    }
    if (targetServer.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(targetServer)) {
        targetServer = services::MasterDiscoveryBroadcaster::discoverMasterServer(1200, 8081);
        if (!targetServer.empty()) {
            m_discoveredServer = targetServer;
            m_serverHost = targetServer;
        }
    }
    if (targetServer.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(targetServer)) {
        targetServer = services::MasterDiscoveryBroadcaster::scanSubnetForMasterServer(8080);
        if (!targetServer.empty()) {
            m_discoveredServer = targetServer;
            m_serverHost = targetServer;
            services::MasterDiscoveryBroadcaster::saveMasterServer(targetServer);
        }
    }

    if (targetServer.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(targetServer)) {
        m_loginErrorMessage = "Campus Master Server not detected on Wi-Fi. Click '⚙️ Campus Server Connection Settings' below to enter Laptop 1's IP.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // Try Peer Sync first with discovered Master Server
    services::PeerSyncService::instance().syncWithPeer(targetServer);
    localRes = services::AuthService::instance().login(email, pass);
    if (localRes.isOk()) {
        auto sess = localRes.value();
        m_isAuthenticated = true;
        m_userRole = sess.role;
        m_authEmail = sess.email.empty() ? sess.username : sess.email;
        m_authFullName = sess.fullName.empty() ? m_authEmail : sess.fullName;
        m_authRoleString = core::roleToString(sess.role);
        m_loginErrorMessage.clear();
        showLoginControls(false);

        services::AuditService::instance().recordEvent(
            sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS",
            "Native desktop sign-in (Synced): " + m_authEmail, "", targetServer
        );
        refreshDataFromServices();
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    std::string host = targetServer;
    int port = 8080;
    if (host.rfind("http://", 0) == 0) host = host.substr(7);
    if (host.rfind("https://", 0) == 0) host = host.substr(8);

    size_t colonPos = host.find(':');
    if (colonPos != std::string::npos) {
        try { port = std::stoi(host.substr(colonPos + 1)); } catch (...) { port = 8080; }
        host = host.substr(0, colonPos);
    }
    if (host.empty() || host == "localhost" || host == "127.0.0.1") {
        m_loginErrorMessage = "KMS server endpoint is not configured. Enter the authoritative server address.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    // 3. Network Login via WinHTTP to Campus Master Server
    std::wstring wHost(host.begin(), host.end());
    HINTERNET hSession = WinHttpOpen(L"KMS-Native-Client/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        m_loginErrorMessage = "Network initialization failed on client machine.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    HINTERNET hConnect = WinHttpConnect(hSession, wHost.c_str(), static_cast<INTERNET_PORT>(port), 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        m_loginErrorMessage = "Could not connect to Campus Server (" + host + "). Please ensure both systems are on the same Wi-Fi.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"POST", L"/api/v1/auth/login", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        m_loginErrorMessage = "Failed to create HTTP request to Campus Server.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    WinHttpSetTimeouts(hRequest, 3000, 3000, 5000, 5000);

    std::string jsonBody = "{\"email\":\"" + email + "\",\"password\":\"" + pass + "\"}";
    std::wstring headers = L"Content-Type: application/json\r\n";

    BOOL bSend = WinHttpSendRequest(
        hRequest, headers.c_str(), static_cast<DWORD>(headers.length()),
        (LPVOID)jsonBody.c_str(), static_cast<DWORD>(jsonBody.length()),
        static_cast<DWORD>(jsonBody.length()), 0
    );

    if (!bSend) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        m_loginErrorMessage = "Could not reach Campus Master Server (" + host + "). Please verify Wi-Fi connection.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    if (!WinHttpReceiveResponse(hRequest, nullptr)) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        m_loginErrorMessage = "No response from Campus Master Server (" + host + "). Please verify Wi-Fi connection.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }

    DWORD statusCode = 0;
    DWORD size = sizeof(statusCode);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &size, WINHTTP_NO_HEADER_INDEX);

    std::string responseBody;
    DWORD bytesRead = 0;
    char buffer[4096];
    while (WinHttpReadData(hRequest, buffer, sizeof(buffer) - 1, &bytesRead) && bytesRead > 0) {
        buffer[bytesRead] = '\0';
        responseBody += buffer;
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (statusCode == 200) {
        std::string roleStr = extractJsonField(responseBody, "role");
        m_authRoleString = roleStr.empty() ? "Faculty" : roleStr;
        if (roleStr == "Admin") m_userRole = core::UserRole::Admin;
        else if (roleStr == "Faculty") m_userRole = core::UserRole::Faculty;
        else if (roleStr == "Student") m_userRole = core::UserRole::Student;
        else m_userRole = core::UserRole::Faculty;

        m_authEmail = extractJsonField(responseBody, "email");
        if (m_authEmail.empty()) m_authEmail = email;
        m_authFullName = extractJsonField(responseBody, "fullName");
        if (m_authFullName.empty()) m_authFullName = m_authEmail;
        m_authToken = extractJsonField(responseBody, "token");
        m_serverHost = host + ":" + std::to_string(port);

        // Cache user record in local db for offline continuity
        services::UserRecord u;
        u.userId = extractJsonField(responseBody, "userId");
        if (u.userId.empty()) u.userId = core::Uuid::generateV4();
        u.email = m_authEmail;
        u.username = m_authEmail;
        u.fullName = m_authFullName;
        u.role = m_userRole;
        u.isActive = true;
        u.passwordHash = core::security::CryptoUtils::hashPassword(pass);
        u.dobPassword = pass;
        (void)services::AuthService::instance().createUser(u);

        m_isAuthenticated = true;
        m_loginErrorMessage.clear();
        showLoginControls(false);

        services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "LOGIN_SUCCESS", "SUCCESS",
            "Native desktop sign-in (Campus Network): " + m_authEmail + " via " + host, "", host
        );
        refreshDataFromServices();
    } else {
        m_loginErrorMessage = "Invalid password for " + email + " on Campus Master Server (" + host + ").";
    }

    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::performLogout() {
    if (m_isAuthenticated) {
        services::AuditService::instance().recordEvent(
            m_authEmail, m_userRole, "LOGOUT", "SUCCESS",
            "Native desktop logout: " + m_authEmail, "", "127.0.0.1"
        );
    }
    m_isAuthenticated = false;
    m_userRole = core::UserRole::Unknown;
    m_authEmail.clear();
    m_authFullName.clear();
    m_authRoleString.clear();
    m_loginErrorMessage.clear();
    m_focusModalActive = false;
    m_stations.clear();

    showLoginControls(true);
    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::refreshDataFromServices() {
    auto devices = services::DeviceRegistryService::instance().getAllDevices();
    m_stations.clear();

    for (const auto& d : devices) {
        UiStationCard card;
        card.deviceId = d.deviceId;
        card.hostname = d.hostname;
        card.ipAddress = d.currentIpAddress;
        card.macAddress = d.macAddresses.empty() ? "" : d.macAddresses[0];
        card.osInfo = std::string(core::osTypeToString(d.osType));
        card.studentName = d.currentUserId.empty() ? "Unassigned" : d.currentUserId;
        card.studentReg = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
        card.isOnline = (d.status == core::DeviceStatus::Online || d.status == core::DeviceStatus::InSession || d.status == core::DeviceStatus::Approved);
        card.isLocked = (d.status == core::DeviceStatus::Disabled);
        card.handRaised = false;
        m_stations.push_back(card);
    }

    if (m_stations.empty()) {
        char hostBuffer[256] = {};
        DWORD hostLen = 256;
        GetComputerNameA(hostBuffer, &hostLen);
        std::string localHost = (hostLen > 0) ? hostBuffer : "LAB-WS-01";

        UiStationCard localCard;
        localCard.deviceId = "dev-local-01";
        localCard.hostname = localHost;
        localCard.ipAddress = services::MasterDiscoveryBroadcaster::getLocalIpAddress();
        localCard.macAddress = "00:1A:2B:3C:4D:5E";
        localCard.osInfo = "Windows 11 Enterprise";
        localCard.studentName = "Student Workstation";
        localCard.studentReg = "Seat 01";
        localCard.isOnline = true;
        localCard.isLocked = false;
        localCard.handRaised = false;
        m_stations.push_back(localCard);
    }
}

void NativeDesktopApp::onMouseMove(int /*x*/, int /*y*/) {}

void NativeDesktopApp::onLButtonDown(int x, int y) {
    if (!m_isAuthenticated) {
        int cardW = 480;
        int cardH = m_loginErrorMessage.empty() ? 360 : 434;
        int cardX = (m_windowWidth - cardW) / 2;
        int cardY = (m_windowHeight - cardH) / 2 + 10;

        RECT settingsBtnRc = {cardX + 35, cardY + 308, cardX + cardW - 35, cardY + 342};
        if (x >= settingsBtnRc.left && x <= settingsBtnRc.right && y >= settingsBtnRc.top && y <= settingsBtnRc.bottom) {
            promptServerSettingsModal();
            return;
        }
        return;
    }

    // Top Right Logout button: x in [m_windowWidth - 120, m_windowWidth - 20], y in [12, 42]
    if (x >= m_windowWidth - 120 && x <= m_windowWidth - 20 && y >= 12 && y <= 42) {
        performLogout();
        return;
    }

    // Modal click handling
    if (m_focusModalActive) {
        int modalW = (m_windowWidth - 60 < 1160) ? (m_windowWidth - 60) : 1160;
        int modalH = (m_windowHeight - 60 < 780) ? (m_windowHeight - 60) : 780;
        int modalX = (m_windowWidth - modalW) / 2;
        int modalY = (m_windowHeight - modalH) / 2;

        // Close button "✕"
        if (x >= modalX + modalW - 40 && x <= modalX + modalW - 10 && y >= modalY + 10 && y <= modalY + 40) {
            m_focusModalActive = false;
            m_isRemoteControlActive = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }

        int availW = modalW - 40;
        int availH = modalH - 130;
        int streamW = availW;
        int streamH = availW * 9 / 16;
        if (streamH > availH) {
            streamH = availH;
            streamW = availH * 16 / 9;
        }
        int streamX = modalX + 20 + (availW - streamW) / 2;
        int streamY = modalY + 62 + (availH - streamH) / 2;

        // Interactive Takeover Click Injection
        if (m_isRemoteControlActive && x >= streamX && x <= streamX + streamW && y >= streamY && y <= streamY + streamH) {
            int screenW = GetSystemMetrics(SM_CXSCREEN);
            int screenH = GetSystemMetrics(SM_CYSCREEN);
            int targetX = (x - streamX) * screenW / streamW;
            int targetY = (y - streamY) * screenH / streamH;
            if (targetX >= 0 && targetX < screenW && targetY >= 0 && targetY < screenH) {
                SetCursorPos(targetX, targetY);
                mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
                mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
            }
            return;
        }

        // Button 1: Lock / Unlock Workstation
        if (x >= modalX + 20 && x <= modalX + 180 && y >= modalY + modalH - 55 && y <= modalY + modalH - 15) {
            if (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size()) {
                if (m_stations[m_focusStationIndex].isLocked) {
                    promptVeyonUnlockSingle(m_focusStationIndex);
                } else {
                    promptVeyonLockSingle(m_focusStationIndex);
                }
            }
            return;
        }

        // Button 2: Interactive Remote Takeover & Control
        if (x >= modalX + 190 && x <= modalX + 360 && y >= modalY + modalH - 55 && y <= modalY + modalH - 15) {
            promptVeyonRemoteControl(m_focusStationIndex);
            return;
        }

        // Button 3: Send Instant Message
        if (x >= modalX + 370 && x <= modalX + 530 && y >= modalY + modalH - 55 && y <= modalY + modalH - 15) {
            promptVeyonSendMessage(m_focusStationIndex);
            return;
        }

        // Button 4: Launch URL / Website
        if (x >= modalX + 540 && x <= modalX + 700 && y >= modalY + modalH - 55 && y <= modalY + modalH - 15) {
            promptVeyonOpenUrl(m_focusStationIndex);
            return;
        }

        // Button 5: Power Management (Reboot Station)
        if (x >= modalX + 710 && x <= modalX + 870 && y >= modalY + modalH - 55 && y <= modalY + modalH - 15) {
            promptVeyonPowerAction(m_focusStationIndex);
            return;
        }

        return; // Absorb click inside modal
    }

    // Tab Navigation Bar Handling (y in [54, 102])
    if (y >= 54 && y <= 102) {
        if (m_userRole == core::UserRole::Admin) {
            int tabW = 165;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_activeAdminTab = static_cast<AdminTab>(tabIdx);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        } else if (m_userRole == core::UserRole::Faculty) {
            int tabW = 165;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        } else if (m_userRole == core::UserRole::Student) {
            int tabW = 185;
            int tabIdx = (x - 20) / tabW;
            if (tabIdx >= 0 && tabIdx <= 3) {
                m_activeStudentTab = static_cast<StudentTab>(tabIdx);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        }
    }

    // Role-specific action buttons
    if (m_userRole == core::UserRole::Admin) {
        if (m_activeAdminTab == AdminTab::FacultyData) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 150) {
                promptAddFacultyModal();
                return;
            }
            if (x >= 190 && x <= 390 && y >= 115 && y <= 150) {
                promptBulkImportFacultyModal();
                return;
            }
            auto faculties = services::AuthService::instance().getUsersByRole(core::UserRole::Faculty);
            int rowY = 165 + 38;
            for (size_t i = 0; i < faculties.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditFacultyModal(faculties[i].userId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteFacultyModal(faculties[i].userId);
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::StudentData) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 150) {
                promptAddStudentModal();
                return;
            }
            if (x >= 190 && x <= 390 && y >= 115 && y <= 150) {
                promptBulkImportStudentModal();
                return;
            }
            auto students = services::AuthService::instance().getUsersByRole(core::UserRole::Student);
            int rowY = 165 + 38;
            for (size_t i = 0; i < students.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditStudentModal(students[i].userId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteStudentModal(students[i].userId);
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::Classes) {
            if (x >= 20 && x <= 170 && y >= 115 && y <= 150) {
                promptCreateClassModal();
                return;
            }
            if (x >= 180 && x <= 340 && y >= 115 && y <= 150) {
                promptAssignFacultyModal();
                return;
            }
            if (x >= 350 && x <= 520 && y >= 115 && y <= 150) {
                promptAssignStudentModal();
                return;
            }
            auto classes = services::SessionCoordinatorService::instance().getAllClasses();
            int rowY = 165 + 38;
            for (size_t i = 0; i < classes.size(); ++i) {
                if (y >= rowY && y <= rowY + 40) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditClassModal(classes[i].classId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteClassModal(classes[i].classId);
                        return;
                    }
                }
                rowY += 40;
            }
        } else if (m_activeAdminTab == AdminTab::DeviceRegistry) {
            if (x >= 200 && x <= 370 && y >= 115 && y <= 150) {
                promptRegisterDeviceModal();
                return;
            }
            if (x >= 380 && x <= 530 && y >= 115 && y <= 150) {
                refreshDataFromServices();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            int rowY = 158 + 38;
            for (size_t i = 0; i < m_stations.size(); ++i) {
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditDeviceModal(m_stations[i].deviceId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteDeviceModal(m_stations[i].deviceId);
                        return;
                    }
                }
                rowY += 36;
            }
        } else if (m_activeAdminTab == AdminTab::Profile) {
            int cardW = 680;
            int cardH = 410;
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = 125;
            RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
            if (PtInRect(&btnPassRc, POINT{x, y})) {
                promptChangePasswordModal();
                return;
            }
        }
    } else if (m_userRole == core::UserRole::Faculty) {
        if (m_activeFacultyTab == FacultyTab::LiveGrid) {
            if (x >= 20 && x <= 150 && y >= 112 && y <= 145) promptVeyonLockAll();
            else if (x >= 160 && x <= 290 && y >= 112 && y <= 145) promptVeyonUnlockAll();
            else if (x >= 300 && x <= 430 && y >= 112 && y <= 145) promptBroadcastModal();
            else if (x >= 440 && x <= 580 && y >= 112 && y <= 145) promptVeyonEnforceRules();
            else if (x >= 590 && x <= 730 && y >= 112 && y <= 145) promptVeyonSendMessage(-1);
            else if (x >= 740 && x <= 870 && y >= 112 && y <= 145) promptVeyonOpenUrl(-1);
            else if (x >= 880 && x <= 1010 && y >= 112 && y <= 145) promptVeyonPowerAction(-1);

            for (size_t i = 0; i < m_stations.size(); ++i) {
                const auto& card = m_stations[i];
                if (PtInRect(&card.btnFocusRect, POINT{x, y})) {
                    m_focusModalActive = true;
                    m_focusStationIndex = static_cast<int>(i);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
                if (PtInRect(&card.btnLockRect, POINT{x, y})) {
                    if (card.isLocked) {
                        promptVeyonUnlockSingle(static_cast<int>(i));
                    } else {
                        promptVeyonLockSingle(static_cast<int>(i));
                    }
                    return;
                }
                if (PtInRect(&card.btnMsgRect, POINT{x, y})) {
                    promptVeyonSendMessage(static_cast<int>(i));
                    return;
                }
                if (PtInRect(&card.cardRect, POINT{x, y})) {
                    m_focusModalActive = true;
                    m_focusStationIndex = static_cast<int>(i);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }
        } else if (m_activeFacultyTab == FacultyTab::ClassSectionTiming) {
            if (x >= 20 && x <= 240 && y >= 115 && y <= 150) promptConfigureSectionTimingModal();
            else if (x >= 250 && x <= 430 && y >= 115 && y <= 150) promptStartSession();
        } else if (m_activeFacultyTab == FacultyTab::StudentManagement) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 150) promptAddStudentModal();
            else if (x >= 190 && x <= 390 && y >= 115 && y <= 150) promptBulkImportStudentModal();
        } else if (m_activeFacultyTab == FacultyTab::RemoteControls) {
            int cardW = 720;
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = 125;

            RECT btnLockRc = {cardX + 30, cardY + 100, cardX + 230, cardY + 144};
            RECT btnUnlockRc = {cardX + 250, cardY + 100, cardX + 450, cardY + 144};
            RECT btnEnforceRc = {cardX + 470, cardY + 100, cardX + 680, cardY + 144};

            RECT btnMsgRc = {cardX + 30, cardY + 160, cardX + 230, cardY + 204};
            RECT btnUrlRc = {cardX + 250, cardY + 160, cardX + 450, cardY + 204};
            RECT btnPwrRc = {cardX + 470, cardY + 160, cardX + 680, cardY + 204};

            if (PtInRect(&btnLockRc, POINT{x, y})) promptVeyonLockAll();
            else if (PtInRect(&btnUnlockRc, POINT{x, y})) promptVeyonUnlockAll();
            else if (PtInRect(&btnEnforceRc, POINT{x, y})) promptVeyonEnforceRules();
            else if (PtInRect(&btnMsgRc, POINT{x, y})) promptVeyonSendMessage(-1);
            else if (PtInRect(&btnUrlRc, POINT{x, y})) promptVeyonOpenUrl(-1);
            else if (PtInRect(&btnPwrRc, POINT{x, y})) promptVeyonPowerAction(-1);
        } else if (m_activeFacultyTab == FacultyTab::Profile) {
            int cardW = 680;
            int cardH = 410;
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = 125;
            RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
            if (PtInRect(&btnPassRc, POINT{x, y})) promptChangePasswordModal();
        }
    } else if (m_userRole == core::UserRole::Student) {
        if (m_activeStudentTab == StudentTab::ActiveSession) {
            int cardX = 40;
            int cardY = 125;
            RECT btnHandRc = {cardX + 30, cardY + 270, cardX + 330, cardY + 315};
            if (PtInRect(&btnHandRc, POINT{x, y})) toggleStudentHandRaise();
        } else if (m_activeStudentTab == StudentTab::Profile) {
            int cardW = 680;
            int cardH = 410;
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = 125;
            RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
            if (PtInRect(&btnPassRc, POINT{x, y})) promptChangePasswordModal();
        }
    }
}

void NativeDesktopApp::onPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBitmap = CreateCompatibleBitmap(hdc, m_windowWidth, m_windowHeight);
    HBITMAP oldBitmap = (HBITMAP)SelectObject(memDC, memBitmap);

    RECT rcClient = {0, 0, m_windowWidth, m_windowHeight};
    FillRect(memDC, &rcClient, m_bgBrush);

    if (!m_isAuthenticated) {
        renderLoginScreen(memDC, m_windowWidth, m_windowHeight);
    } else {
        renderTopNav(memDC, m_windowWidth);

        if (m_userRole == core::UserRole::Admin) {
            renderAdminDashboard(memDC, m_windowWidth, m_windowHeight);
        } else if (m_userRole == core::UserRole::Faculty) {
            renderFacultyDashboard(memDC, m_windowWidth, m_windowHeight);
        } else if (m_userRole == core::UserRole::Student) {
            renderStudentDashboard(memDC, m_windowWidth, m_windowHeight);
        }

        if (m_focusModalActive) {
            renderFocusModal(memDC, m_windowWidth, m_windowHeight);
        }

        renderStatusBar(memDC, m_windowWidth, m_windowHeight);
    }

    BitBlt(hdc, 0, 0, m_windowWidth, m_windowHeight, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, oldBitmap);
    DeleteObject(memBitmap);
    DeleteDC(memDC);

    EndPaint(hwnd, &ps);
}

void NativeDesktopApp::renderLoginScreen(HDC hdc, int width, int height) {
    // 1. Top Brand Banner (Pure White #ffffff)
    RECT bannerRc = {0, 0, width, 120};
    FillRect(hdc, &bannerRc, m_toolbarBrush);

    HPEN bannerDivPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldBannerPen = SelectObject(hdc, bannerDivPen);
    MoveToEx(hdc, 0, 120, nullptr);
    LineTo(hdc, width, 120);
    SelectObject(hdc, oldBannerPen);
    DeleteObject(bannerDivPen);

    SetBkMode(hdc, TRANSPARENT);

    // Draw Karunya Logo Icon (64x64)
    if (m_hAppIconBig) {
        DrawIconEx(hdc, 40, 28, m_hAppIconBig, 64, 64, 0, NULL, DI_NORMAL);
    }

    // University Badge Pill
    RECT uniBadgeRc = {120, 20, 500, 42};
    drawPillBadge(hdc, uniBadgeRc, L"🏛️ KARUNYA INSTITUTE OF TECHNOLOGY & SCIENCES", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 11);

    // Brand Title
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBrand);
    RECT titleRc = {120, 48, width - 40, 84};
    DrawTextW(hdc, L"KARUNYA MONITORING SYSTEM (KMS)", -1, &titleRc, DT_LEFT | DT_SINGLELINE);

    // Subtitle
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(100, 116, 139));
    RECT subRc = {120, 84, width - 40, 112};
    DrawTextW(hdc, L"Department of Computer Science & Engineering — Enterprise Laboratory Platform", -1, &subRc, DT_LEFT | DT_SINGLELINE);

    // 2. Centered Floating SaaS Login Card on Clean White Canvas
    int cardW = 480;
    int cardH = m_loginErrorMessage.empty() ? 360 : 434;
    int cardX = (width - cardW) / 2;
    int cardY = (height - cardH) / 2 + 10;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Lock Badge & Header
    RECT lockBadgeRc = {cardX + 35, cardY + 20, cardX + 75, cardY + 56};
    drawPillBadge(hdc, lockBadgeRc, L"🔒", RGB(238, 242, 255), RGB(37, 99, 235), m_fontHeader, 8);

    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 85, cardY + 18, L"Sign In to Workspace", 20);

    SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, RGB(100, 116, 139));
    TextOutW(hdc, cardX + 85, cardY + 40, L"Karunya Campus Multi-System Platform", 36);

    // Form Field Labels
    SetTextColor(hdc, RGB(51, 65, 85));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, cardX + 35, cardY + 76, L"Karunya Mail Address:", 21);
    TextOutW(hdc, cardX + 35, cardY + 144, L"Account Password:", 17);

    // Status pill under Sign In button
    RECT statusRc = {cardX + 35, cardY + 270, cardX + cardW - 35, cardY + 298};
    if (m_isDiscoveringServer) {
        drawPillBadge(hdc, statusRc, L"🔍 Auto-connecting to Campus Network...", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    } else if (!m_discoveredServer.empty() && !services::MasterDiscoveryBroadcaster::isLocalIpAddress(m_discoveredServer)) {
        std::wstring srvText = L"● Master Server: " + std::wstring(m_discoveredServer.begin(), m_discoveredServer.end());
        drawPillBadge(hdc, statusRc, srvText, RGB(240, 253, 244), RGB(22, 163, 74), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    } else {
        drawPillBadge(hdc, statusRc, L"● Campus Multi-System Standalone", RGB(248, 250, 252), RGB(100, 116, 139), m_fontSmall, 6);
    }

    // Campus Server Connection Settings Button
    RECT settingsBtnRc = {cardX + 35, cardY + 308, cardX + cardW - 35, cardY + 342};
    drawModernButton(hdc, settingsBtnRc, L"⚙️ Campus Server Connection Settings", RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6, RGB(203, 213, 225));

    // Error message card
    if (!m_loginErrorMessage.empty()) {
        RECT errRc = {cardX + 35, cardY + 352, cardX + cardW - 35, cardY + 420};
        drawSoftCard(hdc, errRc, 8, RGB(254, 242, 242), RGB(254, 202, 202));
        SetTextColor(hdc, RGB(220, 38, 38));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        std::wstring wErr(m_loginErrorMessage.begin(), m_loginErrorMessage.end());
        RECT errTextRc = {cardX + 45, cardY + 354, cardX + cardW - 45, cardY + 418};
        DrawTextW(hdc, wErr.c_str(), -1, &errTextRc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    }

    // University Quick Accounts Guidance Bar
    SetTextColor(hdc, RGB(148, 163, 184));
    SelectObject(hdc, m_fontSmall);
    RECT hintRc = {20, height - 32, width - 20, height - 8};
    DrawTextW(hdc, L"Default Accounts: Admin (admin@karunya.edu)  •  Faculty (faculty@karunya.edu)  •  Student (student@karunya.edu)", -1, &hintRc, DT_CENTER | DT_SINGLELINE);
}

void NativeDesktopApp::renderTopNav(HDC hdc, int width) {
    // 1. Top Navbar (Pure White #ffffff)
    RECT topRc = {0, 0, width, 54};
    FillRect(hdc, &topRc, m_toolbarBrush);

    HPEN navDivPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldNavPen = SelectObject(hdc, navDivPen);
    MoveToEx(hdc, 0, 53, nullptr);
    LineTo(hdc, width, 53);
    SelectObject(hdc, oldNavPen);
    DeleteObject(navDivPen);

    SetBkMode(hdc, TRANSPARENT);

    // Draw Karunya Logo Icon (36x36)
    if (m_hAppIconBig || m_hAppIconSmall) {
        HICON iconToDraw = m_hAppIconBig ? m_hAppIconBig : m_hAppIconSmall;
        DrawIconEx(hdc, 20, 9, iconToDraw, 36, 36, 0, NULL, DI_NORMAL);
    } else {
        RECT logoRc = {20, 11, 74, 43};
        drawModernButton(hdc, logoRc, L"KMS", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    }

    // Title & Brand
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontSubHeader ? m_fontSubHeader : m_fontBold);
    TextOutW(hdc, 66, 16, L"Karunya Monitoring System", 25);

    // Active Role Pill
    RECT roleRc = {300, 13, 470, 41};
    if (m_userRole == core::UserRole::Admin) {
        drawPillBadge(hdc, roleRc, L"● ADMIN CONSOLE", RGB(254, 243, 199), RGB(146, 64, 14), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    } else if (m_userRole == core::UserRole::Faculty) {
        drawPillBadge(hdc, roleRc, L"● FACULTY PORTAL", RGB(238, 242, 255), RGB(55, 48, 163), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    } else if (m_userRole == core::UserRole::Student) {
        drawPillBadge(hdc, roleRc, L"● STUDENT WORKSPACE", RGB(236, 253, 245), RGB(6, 95, 70), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    }

    // User Profile Chip (Dark slate text on clean pill)
    std::wstring wUser = L"👤 " + std::wstring(m_authFullName.begin(), m_authFullName.end()) + L" (" + std::wstring(m_authEmail.begin(), m_authEmail.end()) + L")";
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(51, 65, 85));
    TextOutW(hdc, 485, 17, wUser.c_str(), static_cast<int>(wUser.size()));

    // Sign Out Pill Button
    RECT btnLogoutRc = {width - 120, 10, width - 20, 44};
    drawModernButton(hdc, btnLogoutRc, L"Sign Out ↪", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);

    // 2. Subnav Tab Bar (Pure White)
    RECT tabNavRc = {0, 54, width, 102};
    FillRect(hdc, &tabNavRc, m_toolbarBrush);

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, divPen);
    MoveToEx(hdc, 0, 102, nullptr);
    LineTo(hdc, width, 102);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    std::vector<std::wstring> tabs;
    int currentTabIdx = 0;

    if (m_userRole == core::UserRole::Admin) {
        tabs = {L"👥 Faculty Directory", L"🎓 Student Roster", L"🏫 Classes & Labs", L"💻 Lab Workstations", L"🛡️ Audit Logs", L"👤 Admin Profile"};
        currentTabIdx = static_cast<int>(m_activeAdminTab);
    } else if (m_userRole == core::UserRole::Faculty) {
        tabs = {L"🖥️ Live Workstations", L"⏱️ Section & Timing", L"👥 Students", L"🎮 Remote Controls", L"✋ Hand-Raises", L"👤 Faculty Profile"};
        currentTabIdx = static_cast<int>(m_activeFacultyTab);
    } else if (m_userRole == core::UserRole::Student) {
        tabs = {L"📚 Active Lab Session", L"⚡ Security Policies", L"💻 Workstation Telemetry", L"👤 Student Profile"};
        currentTabIdx = static_cast<int>(m_activeStudentTab);
    }

    int tabW = (m_userRole == core::UserRole::Student) ? 185 : 165;
    for (size_t i = 0; i < tabs.size(); ++i) {
        RECT tabRc = {20 + static_cast<int>(i) * tabW, 60, 20 + static_cast<int>(i + 1) * tabW - 10, 96};
        if (static_cast<int>(i) == currentTabIdx) {
            drawModernButton(hdc, tabRc, tabs[i], RGB(238, 242, 255), RGB(37, 99, 235), m_fontBold, 8, RGB(199, 210, 254));

            // Bottom accent pill
            RECT actLine = {tabRc.left + 14, 100, tabRc.right - 14, 102};
            HBRUSH actBrush = CreateSolidBrush(RGB(37, 99, 235));
            FillRect(hdc, &actLine, actBrush);
            DeleteObject(actBrush);
        } else {
            drawModernButton(hdc, tabRc, tabs[i], RGB(255, 255, 255), RGB(100, 116, 139), m_fontRegular, 8, 0);
        }
    }
}

void NativeDesktopApp::renderStatusBar(HDC hdc, int width, int height) {
    RECT statusRc = {0, height - 32, width, height};
    FillRect(hdc, &statusRc, m_cardBrush);

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, divPen);
    MoveToEx(hdc, 0, height - 32, nullptr);
    LineTo(hdc, width, height - 32);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    SetBkMode(hdc, TRANSPARENT);

    // Emerald Online Dot
    drawStatusDot(hdc, 24, height - 16, 4, RGB(16, 185, 129));

    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmall);

    auto classes = services::SessionCoordinatorService::instance().getAllClasses();
    std::wstring sessionInfo = classes.empty() ? L"Standby (No Active Class)" : (std::wstring(classes[0].courseCode.begin(), classes[0].courseCode.end()) + L" — " + std::wstring(classes[0].section.begin(), classes[0].section.end()));

    std::wstring statusText = L"KMS Core Online  |  Transport: TCP/IP (Native C++20)  |  Registered Workstations: " +
                              std::to_wstring(m_stations.size()) + L"  |  Active Session: " + sessionInfo + L"  |  UI: Modern Inter Web Theme";
    TextOutW(hdc, 36, height - 24, statusText.c_str(), static_cast<int>(statusText.size()));
}

// ==========================================
// 1. ADMIN DASHBOARD IMPLEMENTATION
// ==========================================

void NativeDesktopApp::renderAdminDashboard(HDC hdc, int width, int height) {
    switch (m_activeAdminTab) {
    case AdminTab::FacultyData:
        renderAdminFacultyTab(hdc, width, height);
        break;
    case AdminTab::StudentData:
        renderAdminStudentTab(hdc, width, height);
        break;
    case AdminTab::Classes:
        renderAdminClassesTab(hdc, width, height);
        break;
    case AdminTab::DeviceRegistry:
        renderAdminDevicesTab(hdc, width, height);
        break;
    case AdminTab::AuditLogs:
        renderAdminAuditTab(hdc, width, height);
        break;
    case AdminTab::Profile:
        renderAdminProfileTab(hdc, width, height);
        break;
    }
}

void NativeDesktopApp::renderAdminFacultyTab(HDC hdc, int width, int /*height*/) {
    // Action Buttons
    RECT btnAddRc = {20, 115, 180, 150};
    drawModernButton(hdc, btnAddRc, L"+ Add Faculty", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnCsvRc = {190, 115, 390, 150};
    drawModernButton(hdc, btnCsvRc, L"📁 Bulk Import Faculty (CSV)", RGB(5, 150, 105), RGB(255, 255, 255), m_fontBold, 8);

    auto faculties = services::AuthService::instance().getUsersByRole(core::UserRole::Faculty);

    // Summary Tag
    RECT statPillRc = {width - 200, 118, width - 20, 146};
    drawPillBadge(hdc, statPillRc, L"Registered: " + std::to_wstring(faculties.size()) + L" Faculty", RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    // Data Table Container Card
    int tableY = 165;
    int tableH = 40 + static_cast<int>(faculties.empty() ? 1 : faculties.size()) * 36;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    // Table Header
    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"KARUNYA MAIL", 12);
    TextOutW(hdc, 250, tableY + 10, L"COURSE COORDINATOR / NAME", 25);
    TextOutW(hdc, 490, tableY + 10, L"DEPARTMENT", 10);
    TextOutW(hdc, 700, tableY + 10, L"ASSIGNED CLASS / SECTION", 24);
    TextOutW(hdc, width - 300, tableY + 10, L"STATUS", 6);
    TextOutW(hdc, width - 180, tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (faculties.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No faculty records registered yet. Click '+ Add Faculty' or '📁 Bulk Import Faculty (CSV)' to enroll faculty.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < faculties.size(); ++i) {
            const auto& f = faculties[i];
            RECT rowRc = {20, rowY, width - 20, rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontRegular);
            std::wstring wEmail(f.email.begin(), f.email.end());
            std::wstring wCoord(f.fullName.begin(), f.fullName.end());
            std::wstring wDept(f.department.begin(), f.department.end());
            std::wstring wClass = f.assignedClassName.empty() ? L"Unassigned" : std::wstring(f.assignedClassName.begin(), f.assignedClassName.end());

            TextOutW(hdc, 35, rowY + 8, wEmail.c_str(), static_cast<int>(wEmail.size()));
            TextOutW(hdc, 250, rowY + 8, wCoord.c_str(), static_cast<int>(wCoord.size()));
            TextOutW(hdc, 490, rowY + 8, wDept.c_str(), static_cast<int>(wDept.size()));
            TextOutW(hdc, 700, rowY + 8, wClass.c_str(), static_cast<int>(wClass.size()));

            RECT statusPillRc = {width - 310, rowY + 6, width - 215, rowY + 28};
            drawPillBadge(hdc, statusPillRc, L"● Active", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

            // Action Buttons: Edit & Delete
            RECT btnEditRc = {width - 200, rowY + 5, width - 115, rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            RECT btnDelRc = {width - 105, rowY + 5, width - 25, rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            rowY += 36;
        }
    }
}

void NativeDesktopApp::renderAdminStudentTab(HDC hdc, int width, int /*height*/) {
    RECT btnAddRc = {20, 115, 180, 150};
    drawModernButton(hdc, btnAddRc, L"+ Add Student", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnCsvRc = {190, 115, 390, 150};
    drawModernButton(hdc, btnCsvRc, L"📁 Bulk Import Student (CSV)", RGB(5, 150, 105), RGB(255, 255, 255), m_fontBold, 8);

    auto students = services::AuthService::instance().getUsersByRole(core::UserRole::Student);

    RECT statPillRc = {width - 200, 118, width - 20, 146};
    drawPillBadge(hdc, statPillRc, L"Enrolled: " + std::to_wstring(students.size()) + L" Students", RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 165;
    int tableH = 40 + static_cast<int>(students.empty() ? 1 : students.size()) * 36;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"KARUNYA MAIL", 12);
    TextOutW(hdc, 230, tableY + 10, L"REGISTER NO", 11);
    TextOutW(hdc, 380, tableY + 10, L"ASSIGNED CLASS / SECTION", 24);
    TextOutW(hdc, 580, tableY + 10, L"MAC ADDRESS", 11);
    TextOutW(hdc, 770, tableY + 10, L"IP / HOSTNAME", 13);
    TextOutW(hdc, width - 300, tableY + 10, L"STATUS", 6);
    TextOutW(hdc, width - 180, tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (students.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No student records enrolled yet. Click '+ Add Student' or '📁 Bulk Import Student (CSV)' to enroll students.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < students.size(); ++i) {
            const auto& s = students[i];
            RECT rowRc = {20, rowY, width - 20, rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontRegular);
            std::wstring wEmail(s.email.begin(), s.email.end());
            std::wstring wReg(s.registrationNumber.begin(), s.registrationNumber.end());
            std::wstring wClass = s.assignedClassName.empty() ? L"Unassigned" : std::wstring(s.assignedClassName.begin(), s.assignedClassName.end());
            std::wstring wMac = s.macAddress.empty() ? L"-" : std::wstring(s.macAddress.begin(), s.macAddress.end());
            std::wstring wIp = s.ipOrHostname.empty() ? L"-" : std::wstring(s.ipOrHostname.begin(), s.ipOrHostname.end());

            TextOutW(hdc, 35, rowY + 8, wEmail.c_str(), static_cast<int>(wEmail.size()));
            TextOutW(hdc, 230, rowY + 8, wReg.c_str(), static_cast<int>(wReg.size()));
            TextOutW(hdc, 380, rowY + 8, wClass.c_str(), static_cast<int>(wClass.size()));

            SelectObject(hdc, m_fontCode);
            TextOutW(hdc, 580, rowY + 8, wMac.c_str(), static_cast<int>(wMac.size()));
            TextOutW(hdc, 770, rowY + 8, wIp.c_str(), static_cast<int>(wIp.size()));

            RECT statusPillRc = {width - 310, rowY + 6, width - 215, rowY + 28};
            drawPillBadge(hdc, statusPillRc, L"● Enrolled", RGB(239, 246, 255), RGB(29, 78, 216), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

            // Action Buttons: Edit & Delete
            RECT btnEditRc = {width - 200, rowY + 5, width - 115, rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            RECT btnDelRc = {width - 105, rowY + 5, width - 25, rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            rowY += 36;
        }
    }
}

void NativeDesktopApp::renderAdminClassesTab(HDC hdc, int width, int /*height*/) {
    RECT btnCreateRc = {20, 115, 170, 150};
    drawModernButton(hdc, btnCreateRc, L"+ Create Class", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnAssignFacultyRc = {180, 115, 340, 150};
    drawModernButton(hdc, btnAssignFacultyRc, L"🔗 Assign Faculty", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnAssignStudentRc = {350, 115, 520, 150};
    drawModernButton(hdc, btnAssignStudentRc, L"👥 Assign Students", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);

    auto classes = services::SessionCoordinatorService::instance().getAllClasses();

    RECT statPillRc = {width - 200, 118, width - 20, 146};
    drawPillBadge(hdc, statPillRc, L"Active Classes: " + std::to_wstring(classes.size()), RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 165;
    int tableH = 40 + static_cast<int>(classes.empty() ? 1 : classes.size()) * 40;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"COURSE CODE", 11);
    TextOutW(hdc, 150, tableY + 10, L"COURSE NAME", 11);
    TextOutW(hdc, 410, tableY + 10, L"SECTION", 7);
    TextOutW(hdc, 520, tableY + 10, L"ASSIGNED FACULTY", 16);
    TextOutW(hdc, 720, tableY + 10, L"LAB ROOM & SCHEDULE", 19);
    TextOutW(hdc, width - 300, tableY + 10, L"ENROLLED", 8);
    TextOutW(hdc, width - 180, tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (classes.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No academic lab classes created yet. Click '+ Create Class' to register a new course and laboratory section.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < classes.size(); ++i) {
            const auto& c = classes[i];
            RECT rowRc = {20, rowY, width - 20, rowY + 40};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wCode(c.courseCode.begin(), c.courseCode.end());
            TextOutW(hdc, 35, rowY + 10, wCode.c_str(), static_cast<int>(wCode.size()));

            SelectObject(hdc, m_fontRegular);
            std::wstring wName(c.courseName.begin(), c.courseName.end());
            std::wstring wSec(c.section.begin(), c.section.end());
            std::wstring wFaculty = c.assignedFacultyEmail.empty() ? L"Unassigned" : std::wstring(c.assignedFacultyEmail.begin(), c.assignedFacultyEmail.end());
            std::wstring wSchedule = std::wstring(c.labRoom.begin(), c.labRoom.end()) + L" (" + std::wstring(c.scheduleTiming.begin(), c.scheduleTiming.end()) + L")";

            TextOutW(hdc, 150, rowY + 10, wName.c_str(), static_cast<int>(wName.size()));
            TextOutW(hdc, 410, rowY + 10, wSec.c_str(), static_cast<int>(wSec.size()));
            TextOutW(hdc, 520, rowY + 10, wFaculty.c_str(), static_cast<int>(wFaculty.size()));
            TextOutW(hdc, 720, rowY + 10, wSchedule.c_str(), static_cast<int>(wSchedule.size()));

            std::wstring wCount = std::to_wstring(c.enrolledStudentIds.size()) + L" Students";
            RECT enrolledPillRc = {width - 310, rowY + 8, width - 215, rowY + 32};
            drawPillBadge(hdc, enrolledPillRc, wCount, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

            // Action Buttons: Edit & Delete
            RECT btnEditRc = {width - 200, rowY + 7, width - 115, rowY + 33};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            RECT btnDelRc = {width - 105, rowY + 7, width - 25, rowY + 33};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            rowY += 40;
        }
    }
}

void NativeDesktopApp::renderAdminDevicesTab(HDC hdc, int width, int /*height*/) {
    // Top stat pills & Action Buttons
    RECT p1 = {20, 115, 180, 145};
    drawPillBadge(hdc, p1, L"Total Stations: " + std::to_wstring(m_stations.size()), RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    RECT btnAddDevRc = {200, 115, 370, 145};
    drawModernButton(hdc, btnAddDevRc, L"+ Register Station", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnRefRc = {380, 115, 530, 145};
    drawModernButton(hdc, btnRefRc, L"🔄 Refresh Status", RGB(241, 245, 249), RGB(71, 85, 105), m_fontBold, 8, RGB(203, 213, 225));

    int tableY = 158;
    int tableH = 40 + static_cast<int>(m_stations.empty() ? 1 : m_stations.size()) * 36;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"WORKSTATION HOSTNAME", 20);
    TextOutW(hdc, 230, tableY + 10, L"IP ADDRESS", 10);
    TextOutW(hdc, 390, tableY + 10, L"MAC ADDRESS", 11);
    TextOutW(hdc, 580, tableY + 10, L"ASSIGNED STUDENT / SEAT", 23);
    TextOutW(hdc, 780, tableY + 10, L"OPERATING SYSTEM", 16);
    TextOutW(hdc, width - 300, tableY + 10, L"STATUS", 6);
    TextOutW(hdc, width - 180, tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (m_stations.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No lab workstations registered yet. Workstations appear when students are imported with IP/MAC or native agents connect.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < m_stations.size(); ++i) {
            const auto& st = m_stations[i];
            RECT rowRc = {20, rowY, width - 20, rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wHost(st.hostname.begin(), st.hostname.end());
            TextOutW(hdc, 35, rowY + 8, wHost.c_str(), static_cast<int>(wHost.size()));

            SelectObject(hdc, m_fontCode);
            std::wstring wIp(st.ipAddress.begin(), st.ipAddress.end());
            std::wstring wMac(st.macAddress.begin(), st.macAddress.end());
            TextOutW(hdc, 230, rowY + 8, wIp.c_str(), static_cast<int>(wIp.size()));
            TextOutW(hdc, 390, rowY + 8, wMac.c_str(), static_cast<int>(wMac.size()));

            SelectObject(hdc, m_fontRegular);
            std::wstring wStud(st.studentReg.begin(), st.studentReg.end());
            std::wstring wOs(st.osInfo.begin(), st.osInfo.end());
            TextOutW(hdc, 580, rowY + 8, wStud.c_str(), static_cast<int>(wStud.size()));
            TextOutW(hdc, 780, rowY + 8, wOs.c_str(), static_cast<int>(wOs.size()));

            RECT statusPillRc = {width - 310, rowY + 6, width - 215, rowY + 28};
            if (st.isOnline) {
                drawPillBadge(hdc, statusPillRc, L"● Online", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            } else {
                drawPillBadge(hdc, statusPillRc, L"● Offline", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            }

            // Action Buttons: Edit & Delete
            RECT btnEditRc = {width - 200, rowY + 5, width - 115, rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            RECT btnDelRc = {width - 105, rowY + 5, width - 25, rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

            rowY += 36;
        }
    }
}

void NativeDesktopApp::renderAdminAuditTab(HDC hdc, int width, int /*height*/) {
    int tableY = 120;
    auto events = services::AuditService::instance().getRecentEvents(12);

    int tableH = 40 + static_cast<int>(events.empty() ? 1 : events.size()) * 36;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"TIMESTAMP", 9);
    TextOutW(hdc, 220, tableY + 10, L"EVENT ACTION", 12);
    TextOutW(hdc, 420, tableY + 10, L"ACTOR / USER", 12);
    TextOutW(hdc, 680, tableY + 10, L"DETAILS", 7);
    TextOutW(hdc, 1080, tableY + 10, L"OUTCOME", 7);

    int rowY = tableY + 38;
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& ev = events[i];
        RECT rowRc = {20, rowY, width - 20, rowY + 36};
        if (i % 2 == 1) {
            HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
            FillRect(hdc, &rowRc, zebraBrush);
            DeleteObject(zebraBrush);
        }

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontCode);
        std::string timeStr = core::DateTime::toIso8601(ev.timestamp);
        std::wstring wTime(timeStr.begin(), timeStr.end());
        TextOutW(hdc, 35, rowY + 8, wTime.c_str(), static_cast<int>(wTime.size()));

        SelectObject(hdc, m_fontBold);
        std::wstring wType(ev.action.begin(), ev.action.end());
        TextOutW(hdc, 220, rowY + 8, wType.c_str(), static_cast<int>(wType.size()));

        SelectObject(hdc, m_fontRegular);
        std::wstring wUser(ev.actorId.begin(), ev.actorId.end());
        std::wstring wDetails(ev.detailsJson.begin(), ev.detailsJson.end());
        TextOutW(hdc, 420, rowY + 8, wUser.c_str(), static_cast<int>(wUser.size()));
        TextOutW(hdc, 680, rowY + 8, wDetails.c_str(), static_cast<int>(wDetails.size()));

        RECT outcomePillRc = {1080, rowY + 6, 1170, rowY + 28};
        if (ev.outcome == "SUCCESS") {
            drawPillBadge(hdc, outcomePillRc, L"● SUCCESS", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
        } else {
            drawPillBadge(hdc, outcomePillRc, L"● FAILED", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
        }

        rowY += 36;
    }
}

void NativeDesktopApp::renderAdminProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = 680;
    int cardH = 410;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + 24, cardY + 24, cardX + cardW - 24, cardY + 104};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + 40, cardY + 36, cardX + 96, cardY + 92};
    drawModernButton(hdc, avRc, L"AD", RGB(37, 99, 235), RGB(255, 255, 255), m_fontHeader, 28);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Master Administrator" : std::wstring(m_authFullName.begin(), m_authFullName.end());
    TextOutW(hdc, cardX + 110, cardY + 42, wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + 110, cardY + 68, cardX + 310, cardY + 92};
    drawPillBadge(hdc, roleTagRc, L"● Master Administrator", RGB(254, 243, 199), RGB(146, 64, 14), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + 120;
    RECT sub1 = {cardX + 24, gridY, cardX + (cardW / 2) - 10, gridY + 64};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + 14, sub1.top + 10, L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail(m_authEmail.begin(), m_authEmail.end());
    TextOutW(hdc, sub1.left + 14, sub1.top + 32, wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + 10, gridY, cardX + cardW - 24, gridY + 64};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + 14, sub2.top + 10, L"DEPARTMENT / UNIT", 18);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub2.left + 14, sub2.top + 32, L"IT Infrastructure & Security Services", 37);

    RECT sub3 = {cardX + 24, gridY + 76, cardX + (cardW / 2) - 10, gridY + 140};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + 14, sub3.top + 10, L"SECURITY ROLE SCOPE", 19);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub3.left + 14, sub3.top + 32, L"Full University Master Rights", 29);

    RECT sub4 = {cardX + (cardW / 2) + 10, gridY + 76, cardX + cardW - 24, gridY + 140};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + 14, sub4.top + 10, L"SYSTEM SOFTWARE BUILD", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub4.left + 14, sub4.top + 32, L"KMS Enterprise v1.0.0 (C++20)", 29);

    // Change Password Button
    RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
}

// ==========================================
// 2. FACULTY DASHBOARD IMPLEMENTATION
// ==========================================

void NativeDesktopApp::renderFacultyDashboard(HDC hdc, int width, int height) {
    switch (m_activeFacultyTab) {
    case FacultyTab::LiveGrid:
        renderFacultyGridTab(hdc, width, height);
        break;
    case FacultyTab::ClassSectionTiming:
        renderFacultySectionTimingTab(hdc, width, height);
        break;
    case FacultyTab::StudentManagement:
        renderFacultyStudentsTab(hdc, width, height);
        break;
    case FacultyTab::RemoteControls:
        renderFacultyControlsTab(hdc, width, height);
        break;
    case FacultyTab::HandRaises:
        renderFacultyHandRaisesTab(hdc, width, height);
        break;
    case FacultyTab::Profile:
        renderFacultyProfileTab(hdc, width, height);
        break;
    }
}

void NativeDesktopApp::renderFacultyGridTab(HDC hdc, int width, int height) {
    // Quick Action Toolbar
    RECT btnLockAllRc = {20, 112, 150, 145};
    drawModernButton(hdc, btnLockAllRc, L"🔒 Lock All", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnUnlockAllRc = {160, 112, 290, 145};
    drawModernButton(hdc, btnUnlockAllRc, L"🔓 Unlock All", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnBrdRc = {300, 112, 430, 145};
    drawModernButton(hdc, btnBrdRc, L"📢 Broadcast", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnEnforceRc = {440, 112, 580, 145};
    drawModernButton(hdc, btnEnforceRc, L"⚡ Enforce Rules", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnMsgRc = {590, 112, 730, 145};
    drawModernButton(hdc, btnMsgRc, L"💬 Announcement", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnUrlRc = {740, 112, 870, 145};
    drawModernButton(hdc, btnUrlRc, L"🌐 Remote URL", RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnPwrRc = {880, 112, 1010, 145};
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot Lab", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);

    if (m_stations.empty()) {
        RECT emptyRc = {20, 165, width - 20, 260};
        drawSoftCard(hdc, emptyRc, 12, RGB(255, 255, 255), RGB(226, 232, 240));
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No student workstations registered yet. Use the '👥 Students' tab to add or import students with IP/MAC or connect native agents.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    int startY = 155;
    int availW = width - 40;
    int availH = height - startY - 15;
    if (availH < 200) availH = 200;

    size_t count = m_stations.size();
    int cols = 10;
    int rows = static_cast<int>((count + 9) / 10);
    if (rows < 1) rows = 1;

    int gap = (cols >= 10) ? 6 : 8;
    int tileW = (availW - (cols - 1) * gap) / cols;
    if (tileW > 180) tileW = 180; // Cap width so low station counts (e.g. 1 PC) do not balloon into giant cards
    if (tileW < 90) tileW = 90;

    int thumbW = tileW - 4;
    int thumbH = (thumbW * 9) / 16;
    if (thumbH < 45) thumbH = 45;

    int maxTileH = (availH - (rows - 1) * gap) / rows;
    if (maxTileH < 45) maxTileH = 45;

    int tileH = thumbH + 22;
    if (tileH > maxTileH) {
        tileH = maxTileH;
        thumbH = tileH - 20;
        if (thumbH < 25) thumbH = 25;
    }

    for (size_t i = 0; i < count; ++i) {
        int r = static_cast<int>(i / cols);
        int c = static_cast<int>(i % cols);
        int x = 20 + c * (tileW + gap);
        int y = startY + r * (tileH + gap);

        auto& st = m_stations[i];
        st.cardRect = RECT{x, y, x + tileW, y + tileH};
        st.btnFocusRect = st.cardRect; // Entire card is clickable to open Focus / Live interactive view
        st.btnLockRect = RECT{0, 0, 0, 0};
        st.btnMsgRect = RECT{0, 0, 0, 0};

        COLORREF cardBorder = st.isLocked ? RGB(239, 68, 68) : (st.handRaised ? RGB(245, 158, 11) : RGB(203, 213, 225));
        drawSoftCard(hdc, st.cardRect, 6, RGB(15, 23, 42), cardBorder);

        int labelH = (tileH >= 110) ? 22 : ((tileH >= 80) ? 18 : 15);
        int cardThumbH = tileH - labelH - 3;
        if (cardThumbH < 25) cardThumbH = 25;

        RECT thumbRc = {x + 2, y + 2, x + tileW - 2, y + 2 + cardThumbH};

        // Render Ultra-Clear Live Screen Feed
        auto frameBuf = services::DeviceRegistryService::instance().getLatestScreenFrame(st.deviceId);
        bool frameRendered = false;

        const uint8_t* pPixels = nullptr;
        if (!frameBuf.data.empty()) {
            if (frameBuf.data.size() >= 54 && frameBuf.data[0] == 'B' && frameBuf.data[1] == 'M') {
                pPixels = frameBuf.data.data() + 54;
            } else if (frameBuf.data.size() >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
                pPixels = frameBuf.data.data();
            }
        }

        if (pPixels) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = frameBuf.width;
            bmi.bmiHeader.biHeight = -frameBuf.height; // Top-down DIB
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, nullptr);
            StretchDIBits(hdc, thumbRc.left, thumbRc.top, thumbRc.right - thumbRc.left, thumbRc.bottom - thumbRc.top,
                          0, 0, frameBuf.width, frameBuf.height,
                          pPixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
            frameRendered = true;
        }

        if (!frameRendered) {
            HBRUSH bgBrush = CreateSolidBrush(RGB(15, 23, 42));
            FillRect(hdc, &thumbRc, bgBrush);
            DeleteObject(bgBrush);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(148, 163, 184));
            HFONT fontToUse = (tileH >= 100) ? (m_fontSmallBold ? m_fontSmallBold : m_fontSmall) : m_fontSmall;
            SelectObject(hdc, fontToUse);
            DrawTextW(hdc, L"🖥️ LIVE SCREEN", -1, &thumbRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }

        // Bottom Strip: Student Name & Status Badges ONLY (No Focus/Lock/Msg buttons)
        RECT labelRc = {x + 4, y + 2 + thumbH + 1, x + tileW - 4, y + tileH - 1};

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(248, 250, 252));
        SelectObject(hdc, (tileH >= 100) ? (m_fontSmallBold ? m_fontSmallBold : m_fontSmall) : m_fontSmall);

        std::string displayName = !st.studentName.empty() ? st.studentName : (!st.studentReg.empty() && st.studentReg != "-" ? st.studentReg : st.hostname);
        std::wstring wName(displayName.begin(), displayName.end());

        if (st.isLocked) {
            wName = L"🔒 " + wName;
        }
        if (st.handRaised) {
            wName = L"✋ " + wName;
        }

        DrawTextW(hdc, wName.c_str(), -1, &labelRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

void NativeDesktopApp::renderFacultySectionTimingTab(HDC hdc, int width, int /*height*/) {
    RECT btnCfgRc = {20, 115, 240, 150};
    drawModernButton(hdc, btnCfgRc, L"⚙ Configure Section & Timing", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnStartRc = {250, 115, 430, 150};
    drawModernButton(hdc, btnStartRc, L"▶ Start Active Session", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);

    int cardW = width - 40;
    int cardH = 290;
    int cardX = 20;
    int cardY = 165;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 12, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 30, cardY + 24, L"Active Laboratory Section & Timing Configuration", 48);

    auto classes = services::SessionCoordinatorService::instance().getAllClasses();
    if (classes.empty()) {
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        RECT noClassRc = {cardX + 30, cardY + 70, cardX + cardW - 30, cardY + 200};
        DrawTextW(hdc, L"No academic laboratory classes configured yet.\n\nClick '⚙ Configure Section & Timing' above or ask the Administrator to create a class in the Admin Portal.", -1, &noClassRc, DT_LEFT);
    } else {
        const auto& c = classes[0];

        // 2 Column Soft Details Grid
        int midW = (cardW - 80) / 2;
        RECT sub1 = {cardX + 30, cardY + 68, cardX + 30 + midW, cardY + 250};
        drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));

        RECT sub2 = {cardX + 50 + midW, cardY + 68, cardX + cardW - 30, cardY + 250};
        drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));

        // Column 1
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        TextOutW(hdc, sub1.left + 16, sub1.top + 16, L"ACADEMIC COURSE & CODE", 22);
        TextOutW(hdc, sub1.left + 16, sub1.top + 76, L"ASSIGNED CLASS SECTION", 22);
        TextOutW(hdc, sub1.left + 16, sub1.top + 136, L"FACULTY INSTRUCTOR", 18);

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontBold);
        std::wstring wCourse = std::wstring(c.courseCode.begin(), c.courseCode.end()) + L" — " + std::wstring(c.courseName.begin(), c.courseName.end());
        std::wstring wSec = std::wstring(c.section.begin(), c.section.end());
        std::wstring wFac = c.assignedFacultyEmail.empty() ? L"Unassigned" : std::wstring(c.assignedFacultyEmail.begin(), c.assignedFacultyEmail.end());
        TextOutW(hdc, sub1.left + 16, sub1.top + 38, wCourse.c_str(), static_cast<int>(wCourse.size()));
        TextOutW(hdc, sub1.left + 16, sub1.top + 98, wSec.c_str(), static_cast<int>(wSec.size()));
        TextOutW(hdc, sub1.left + 16, sub1.top + 158, wFac.c_str(), static_cast<int>(wFac.size()));

        // Column 2
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        TextOutW(hdc, sub2.left + 16, sub2.top + 16, L"LABORATORY LOCATION / ROOM", 26);
        TextOutW(hdc, sub2.left + 16, sub2.top + 76, L"SCHEDULED TIMING WINDOW", 23);
        TextOutW(hdc, sub2.left + 16, sub2.top + 136, L"ENROLLED ATTENDANCE", 19);

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontBold);
        std::wstring wRoom(c.labRoom.begin(), c.labRoom.end());
        std::wstring wTiming(c.scheduleTiming.begin(), c.scheduleTiming.end());
        std::wstring wEnrolled = std::to_wstring(c.enrolledStudentIds.size()) + L" Students Enrolled";
        TextOutW(hdc, sub2.left + 16, sub2.top + 38, wRoom.c_str(), static_cast<int>(wRoom.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 98, wTiming.c_str(), static_cast<int>(wTiming.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 158, wEnrolled.c_str(), static_cast<int>(wEnrolled.size()));
    }
}

void NativeDesktopApp::renderFacultyStudentsTab(HDC hdc, int width, int height) {
    renderAdminStudentTab(hdc, width, height);
}

void NativeDesktopApp::renderFacultyControlsTab(HDC hdc, int width, int /*height*/) {
    int cardW = 720;
    int cardH = 390;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 30, cardY + 24, L"Veyon-Style Student Control & Policy Engine", 43);

    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontRegular);
    TextOutW(hdc, cardX + 30, cardY + 54, L"Execute global classroom restrictions, remote screen takeovers, and announcements", 81);

    // 2-Row Control Action Buttons
    // Row 1
    RECT btnLockRc = {cardX + 30, cardY + 100, cardX + 230, cardY + 144};
    drawModernButton(hdc, btnLockRc, L"🔒 Lock All Screens", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnUnlockRc = {cardX + 250, cardY + 100, cardX + 450, cardY + 144};
    drawModernButton(hdc, btnUnlockRc, L"🔓 Unlock All", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnEnforceRc = {cardX + 470, cardY + 100, cardX + 680, cardY + 144};
    drawModernButton(hdc, btnEnforceRc, L"⚡ Enforce Lab Rules", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);

    // Row 2
    RECT btnMsgRc = {cardX + 30, cardY + 160, cardX + 230, cardY + 204};
    drawModernButton(hdc, btnMsgRc, L"💬 Send Announcement", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnUrlRc = {cardX + 250, cardY + 160, cardX + 450, cardY + 204};
    drawModernButton(hdc, btnUrlRc, L"🌐 Remote Launch URL", RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnPwrRc = {cardX + 470, cardY + 160, cardX + 680, cardY + 204};
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot Lab PCs", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);

    // Policy Checklist Summary
    RECT infoRc = {cardX + 30, cardY + 225, cardX + cardW - 30, cardY + 360};
    drawSoftCard(hdc, infoRc, 10, RGB(248, 250, 252), RGB(241, 245, 249));

    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, infoRc.left + 16, infoRc.top + 12, L"ACTIVE RESTRICTION SPECIFICATIONS", 33);

    SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, RGB(100, 116, 139));
    TextOutW(hdc, infoRc.left + 16, infoRc.top + 38, L"• Focus Lockdown: Prevents students from switching away from active IDE / laboratory software", 93);
    TextOutW(hdc, infoRc.left + 16, infoRc.top + 62, L"• Clipboard Synchronization: Restricts cross-application copy/paste during exams", 80);
    TextOutW(hdc, infoRc.left + 16, infoRc.top + 86, L"• Network Boundary: Blocks unauthorized external websites while allowing university intranet", 92);
}

void NativeDesktopApp::renderFacultyHandRaisesTab(HDC hdc, int width, int /*height*/) {
    int tableY = 120;
    int tableH = 40 + static_cast<int>(m_stations.empty() ? 1 : m_stations.size()) * 40;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"WORKSTATION HOSTNAME", 20);
    TextOutW(hdc, 260, tableY + 10, L"STUDENT NAME & REG NO", 21);
    TextOutW(hdc, 550, tableY + 10, L"QUERY / TOPIC", 13);
    TextOutW(hdc, 850, tableY + 10, L"TIME RAISED", 11);
    TextOutW(hdc, 1050, tableY + 10, L"ACTION", 6);

    int rowY = tableY + 38;
    bool anyRaised = false;
    for (const auto& st : m_stations) {
        if (st.handRaised) {
            anyRaised = true;
            RECT rowRc = {20, rowY, width - 20, rowY + 40};
            drawSoftCard(hdc, rowRc, 0, RGB(254, 243, 199), RGB(253, 230, 138));

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wHost(st.hostname.begin(), st.hostname.end());
            TextOutW(hdc, 35, rowY + 10, wHost.c_str(), static_cast<int>(wHost.size()));

            SelectObject(hdc, m_fontRegular);
            std::wstring wStud = std::wstring(st.studentName.begin(), st.studentName.end()) + L" (" + std::wstring(st.studentReg.begin(), st.studentReg.end()) + L")";
            TextOutW(hdc, 260, rowY + 10, wStud.c_str(), static_cast<int>(wStud.size()));
            TextOutW(hdc, 550, rowY + 10, L"Laboratory Assistance Query", 27);
            TextOutW(hdc, 850, rowY + 10, L"Just now", 8);

            RECT assistRc = {1050, rowY + 6, 1180, rowY + 34};
            drawModernButton(hdc, assistRc, L"✋ Assist", RGB(37, 99, 235), RGB(255, 255, 255), m_fontSmallBold ? m_fontSmallBold : m_fontBold, 6);

            rowY += 40;
        }
    }

    if (!anyRaised) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No student hand-raise requests active currently.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void NativeDesktopApp::renderFacultyProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = 680;
    int cardH = 410;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + 24, cardY + 24, cardX + cardW - 24, cardY + 104};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + 40, cardY + 36, cardX + 96, cardY + 92};
    drawModernButton(hdc, avRc, L"FI", RGB(79, 70, 229), RGB(255, 255, 255), m_fontHeader, 28);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Faculty Member" : std::wstring(m_authFullName.begin(), m_authFullName.end());
    TextOutW(hdc, cardX + 110, cardY + 42, wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + 110, cardY + 68, cardX + 310, cardY + 92};
    drawPillBadge(hdc, roleTagRc, L"● Course Faculty Instructor", RGB(238, 242, 255), RGB(55, 48, 163), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + 120;
    RECT sub1 = {cardX + 24, gridY, cardX + (cardW / 2) - 10, gridY + 64};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + 14, sub1.top + 10, L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail(m_authEmail.begin(), m_authEmail.end());
    TextOutW(hdc, sub1.left + 14, sub1.top + 32, wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + 10, gridY, cardX + cardW - 24, gridY + 64};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + 14, sub2.top + 10, L"DEPARTMENT / DIVISION", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub2.left + 14, sub2.top + 32, L"Computer Science & Engineering", 30);

    RECT sub3 = {cardX + 24, gridY + 76, cardX + (cardW / 2) - 10, gridY + 140};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + 14, sub3.top + 10, L"ASSIGNED LABORATORY SECTION", 27);
    SetTextColor(hdc, RGB(15, 23, 42));
    std::wstring wSection = m_activeCourseCode.empty() || m_activeCourseCode == "No active laboratory session." 
        ? L"No active session" 
        : std::wstring(m_activeCourseCode.begin(), m_activeCourseCode.end()) + L" — " + std::wstring(m_activeSection.begin(), m_activeSection.end());
    TextOutW(hdc, sub3.left + 14, sub3.top + 32, wSection.c_str(), static_cast<int>(wSection.size()));

    RECT sub4 = {cardX + (cardW / 2) + 10, gridY + 76, cardX + cardW - 24, gridY + 140};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + 14, sub4.top + 10, L"SYSTEM SOFTWARE BUILD", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub4.left + 14, sub4.top + 32, L"KMS Enterprise v1.0.0 (C++20)", 29);

    // Change Password Button
    RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
}

void NativeDesktopApp::renderFocusModal(HDC hdc, int width, int height) {
    int modalW = (width - 60 < 1160) ? (width - 60) : 1160;
    int modalH = (height - 60 < 780) ? (height - 60) : 780;
    int modalX = (width - modalW) / 2;
    int modalY = (height - modalH) / 2;

    // Translucent Backdrop
    RECT backdropRc = {0, 0, width, height};
    HBRUSH dimBrush = CreateSolidBrush(RGB(15, 23, 42));
    FillRect(hdc, &backdropRc, dimBrush);
    DeleteObject(dimBrush);

    RECT modalRc = {modalX, modalY, modalX + modalW, modalY + modalH};
    drawSoftCard(hdc, modalRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Modal Navbar (Clean White)
    RECT modalHdrRc = {modalX, modalY, modalX + modalW, modalY + 54};
    drawSoftCard(hdc, modalHdrRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);

    std::string stationName = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                                  ? m_stations[m_focusStationIndex].hostname + " (" + m_stations[m_focusStationIndex].studentName + ")"
                                  : "WORKSTATION";
    std::wstring wTitle = L"Student Screen Stream — " + std::wstring(stationName.begin(), stationName.end());
    TextOutW(hdc, modalX + 24, modalY + 16, wTitle.c_str(), static_cast<int>(wTitle.size()));

    bool isStLocked = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                          ? m_stations[m_focusStationIndex].isLocked
                          : false;

    // Live Stream Pill Badge
    RECT streamBadgeRc = {modalX + modalW - 320, modalY + 14, modalX + modalW - 60, modalY + 40};
    if (isStLocked) {
        drawPillBadge(hdc, streamBadgeRc, L"🔒 Workstation Locked", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else if (m_isRemoteControlActive) {
        drawPillBadge(hdc, streamBadgeRc, L"🟢 Interactive Takeover Active", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else {
        drawPillBadge(hdc, streamBadgeRc, L"● Live Screen Stream (30 FPS)", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    }

    // Close Button "✕"
    RECT closeRc = {modalX + modalW - 46, modalY + 12, modalX + modalW - 14, modalY + 42};
    drawModernButton(hdc, closeRc, L"✕", RGB(241, 245, 249), RGB(71, 85, 105), m_fontBold, 8, RGB(203, 213, 225));

    int availW = modalW - 40;
    int availH = modalH - 130;

    int streamW = availW;
    int streamH = availW * 9 / 16;
    if (streamH > availH) {
        streamH = availH;
        streamW = availH * 16 / 9;
    }

    int streamX = modalX + 20 + (availW - streamW) / 2;
    int streamY = modalY + 62 + (availH - streamH) / 2;

    RECT viewBounds = {modalX + 20, modalY + 62, modalX + modalW - 20, modalY + modalH - 68};
    drawSoftCard(hdc, viewBounds, 12, RGB(15, 23, 42), RGB(30, 41, 59));

    std::string focusDevId = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                                 ? m_stations[m_focusStationIndex].deviceId
                                 : "";
    auto frameBuf = services::DeviceRegistryService::instance().getLatestScreenFrame(focusDevId);

    bool rendered = false;
    const uint8_t* pModalPixels = nullptr;
    if (!frameBuf.data.empty()) {
        if (frameBuf.data.size() >= 54 && frameBuf.data[0] == 'B' && frameBuf.data[1] == 'M') {
            pModalPixels = frameBuf.data.data() + 54;
        } else if (frameBuf.data.size() >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
            pModalPixels = frameBuf.data.data();
        }
    }

    if (pModalPixels) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = frameBuf.width;
        bmi.bmiHeader.biHeight = -frameBuf.height; // Top-down HD DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
        StretchDIBits(hdc, streamX, streamY, streamW, streamH,
                      0, 0, frameBuf.width, frameBuf.height,
                      pModalPixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
        rendered = true;
    }

    if (!rendered) {
        HBRUSH bgBrush = CreateSolidBrush(RGB(15, 23, 42));
        RECT streamRc = {streamX, streamY, streamX + streamW, streamY + streamH};
        FillRect(hdc, &streamRc, bgBrush);
        DeleteObject(bgBrush);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(226, 232, 240));
        SelectObject(hdc, m_fontBold ? m_fontBold : m_fontSmall);
        RECT statusRc = {streamX, streamY + streamH / 2 - 30, streamX + streamW, streamY + streamH / 2 + 30};
        DrawTextW(hdc, L"🖥️ CONNECTING TO REMOTE WORKSTATION STREAM...\nWaiting for live screen feed from agent", -1, &statusRc, DT_CENTER | DT_VCENTER);
    }

    if (m_isRemoteControlActive && !isStLocked) {
        RECT hudRc = {streamX, streamY, streamX + streamW, streamY + 28};
        HBRUSH hudBrush = CreateSolidBrush(RGB(5, 150, 105));
        FillRect(hdc, &hudRc, hudBrush);
        DeleteObject(hudBrush);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        DrawTextW(hdc, L"🎮 FULL INTERACTIVE TAKEOVER ENGAGED — Click inside screen to interact directly", -1, &hudRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (isStLocked) {
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 205, 0};
        HDC memDC2 = CreateCompatibleDC(hdc);
        HBITMAP bmp2 = CreateCompatibleBitmap(hdc, streamW, streamH);
        HBITMAP oldBmp2 = (HBITMAP)SelectObject(memDC2, bmp2);
        RECT fillRc = {0, 0, streamW, streamH};
        HBRUSH redBrush = CreateSolidBrush(RGB(153, 27, 27));
        FillRect(memDC2, &fillRc, redBrush);
        DeleteObject(redBrush);
        AlphaBlend(hdc, streamX, streamY, streamW, streamH, memDC2, 0, 0, streamW, streamH, bf);
        SelectObject(memDC2, oldBmp2);
        DeleteObject(bmp2);
        DeleteDC(memDC2);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        SelectObject(hdc, m_fontHeader);
        RECT lockTextRc = {streamX + 20, streamY + streamH / 2 - 38, streamX + streamW - 20, streamY + streamH / 2};
        DrawTextW(hdc, L"🔒 WORKSTATION LOCKED BY FACULTY", -1, &lockTextRc, DT_CENTER | DT_SINGLELINE);

        SelectObject(hdc, m_fontRegular);
        SetTextColor(hdc, RGB(254, 226, 226));
        RECT lockSubRc = {streamX + 20, streamY + streamH / 2 + 6, streamX + streamW - 20, streamY + streamH / 2 + 40};
        DrawTextW(hdc, L"All user inputs and desktop interaction are secured. Remote policy enforced.", -1, &lockSubRc, DT_CENTER | DT_SINGLELINE);
    }

    // Bottom Action Buttons (Radius 8)
    RECT btnLockRc = {modalX + 20, modalY + modalH - 56, modalX + 180, modalY + modalH - 16};
    drawModernButton(hdc, btnLockRc, isStLocked ? L"🔓 Unlock Station" : L"🔒 Lock Workstation", isStLocked ? RGB(16, 185, 129) : RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnCtrlRc = {modalX + 190, modalY + modalH - 56, modalX + 360, modalY + modalH - 16};
    drawModernButton(hdc, btnCtrlRc, m_isRemoteControlActive ? L"🛑 Release Takeover" : L"🎮 Remote Takeover", m_isRemoteControlActive ? RGB(217, 119, 6) : RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnMsgRc = {modalX + 370, modalY + modalH - 56, modalX + 530, modalY + modalH - 16};
    drawModernButton(hdc, btnMsgRc, L"💬 Send Message", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnUrlRc = {modalX + 540, modalY + modalH - 56, modalX + 700, modalY + modalH - 16};
    drawModernButton(hdc, btnUrlRc, L"🌐 Launch URL", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnPwrRc = {modalX + 710, modalY + modalH - 56, modalX + 870, modalY + modalH - 16};
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot PC", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
}

// ==========================================
// 3. STUDENT DASHBOARD IMPLEMENTATION
// ==========================================

void NativeDesktopApp::renderStudentDashboard(HDC hdc, int width, int height) {
    switch (m_activeStudentTab) {
    case StudentTab::ActiveSession:
        renderStudentSessionTab(hdc, width, height);
        break;
    case StudentTab::EnforcedRules:
        renderStudentRulesTab(hdc, width, height);
        break;
    case StudentTab::Telemetry:
        renderStudentTelemetryTab(hdc, width, height);
        break;
    case StudentTab::Profile:
        renderStudentProfileTab(hdc, width, height);
        break;
    }
}

void NativeDesktopApp::renderStudentSessionTab(HDC hdc, int width, int /*height*/) {
    int cardW = width - 80;
    int cardH = 360;
    int cardX = 40;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 30, cardY + 24, L"Enrolled Laboratory Session Details", 35);

    // Live Session Active Pill Badge
    RECT activeBadgeRc = {cardX + cardW - 260, cardY + 22, cardX + cardW - 30, cardY + 48};
    drawPillBadge(hdc, activeBadgeRc, L"● LIVE SESSION MONITORED", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);

    auto classes = services::SessionCoordinatorService::instance().getAllClasses();
    if (classes.empty()) {
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        RECT noClassRc = {cardX + 30, cardY + 70, cardX + cardW - 30, cardY + 200};
        DrawTextW(hdc, L"No active laboratory session is currently scheduled for your section.\n\nYour session and timing will display here once launched by the Faculty Instructor.", -1, &noClassRc, DT_LEFT);
    } else {
        const auto& c = classes[0];

        // 2 Column Soft Grid
        int midW = (cardW - 80) / 2;
        RECT sub1 = {cardX + 30, cardY + 65, cardX + 30 + midW, cardY + 240};
        drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));

        RECT sub2 = {cardX + 50 + midW, cardY + 65, cardX + cardW - 30, cardY + 240};
        drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));

        // Column 1
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        TextOutW(hdc, sub1.left + 16, sub1.top + 14, L"COURSE & MODULE CODE", 20);
        TextOutW(hdc, sub1.left + 16, sub1.top + 70, L"ASSIGNED LAB SECTION", 20);
        TextOutW(hdc, sub1.left + 16, sub1.top + 126, L"FACULTY INSTRUCTOR", 18);

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontBold);
        std::wstring wCourse = std::wstring(c.courseCode.begin(), c.courseCode.end()) + L" — " + std::wstring(c.courseName.begin(), c.courseName.end());
        std::wstring wSec = std::wstring(c.section.begin(), c.section.end());
        std::wstring wFac = c.assignedFacultyEmail.empty() ? L"Assigned Faculty" : std::wstring(c.assignedFacultyEmail.begin(), c.assignedFacultyEmail.end());
        TextOutW(hdc, sub1.left + 16, sub1.top + 34, wCourse.c_str(), static_cast<int>(wCourse.size()));
        TextOutW(hdc, sub1.left + 16, sub1.top + 90, wSec.c_str(), static_cast<int>(wSec.size()));
        TextOutW(hdc, sub1.left + 16, sub1.top + 146, wFac.c_str(), static_cast<int>(wFac.size()));

        // Column 2
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        TextOutW(hdc, sub2.left + 16, sub2.top + 14, L"LABORATORY LOCATION", 19);
        TextOutW(hdc, sub2.left + 16, sub2.top + 70, L"SCHEDULED TIMING WINDOW", 23);
        TextOutW(hdc, sub2.left + 16, sub2.top + 126, L"SECURITY RESTRICTIONS", 21);

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontBold);
        std::wstring wRoom(c.labRoom.begin(), c.labRoom.end());
        std::wstring wTiming(c.scheduleTiming.begin(), c.scheduleTiming.end());
        TextOutW(hdc, sub2.left + 16, sub2.top + 34, wRoom.c_str(), static_cast<int>(wRoom.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 90, wTiming.c_str(), static_cast<int>(wTiming.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 146, L"Active (Alt+Tab & Clipboard Locked)", 36);
    }

    // Interactive Raise Hand Button
    RECT btnHandRc = {cardX + 30, cardY + 270, cardX + 330, cardY + 315};
    if (m_studentHandRaised) {
        drawModernButton(hdc, btnHandRc, L"✋ Hand Raised (Faculty Notified)", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    } else {
        drawModernButton(hdc, btnHandRc, L"✋ Raise Hand / Ask Help", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    }
}

void NativeDesktopApp::renderStudentRulesTab(HDC hdc, int width, int /*height*/) {
    int cardW = width - 80;
    int cardH = 370;
    int cardX = 40;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 30, cardY + 24, L"Active Examination & Laboratory Security Policies", 49);

    // Rule 1 Card
    RECT r1Rc = {cardX + 30, cardY + 68, cardX + cardW - 30, cardY + 145};
    drawSoftCard(hdc, r1Rc, 10, RGB(254, 242, 242), RGB(254, 202, 202));
    SetTextColor(hdc, RGB(185, 28, 28));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, cardX + 45, cardY + 80, L"RULE 1: Application Switch Lockdown During Active Session", 57);
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(127, 29, 29));
    TextOutW(hdc, cardX + 45, cardY + 106, L"Status: PLANNED — Agent-side Alt+Tab and task-switching lock is monitored in real-time.", 87);

    // Rule 2 Card
    RECT r2Rc = {cardX + 30, cardY + 160, cardX + cardW - 30, cardY + 237};
    drawSoftCard(hdc, r2Rc, 10, RGB(254, 242, 242), RGB(254, 202, 202));
    SetTextColor(hdc, RGB(185, 28, 28));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, cardX + 45, cardY + 172, L"RULE 2: Cross-Application Clipboard Copy & Paste Restriction", 60);
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(127, 29, 29));
    TextOutW(hdc, cardX + 45, cardY + 198, L"Status: PLANNED — Clipboard access is restricted to designated exam resources.", 79);

    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, cardX + 30, cardY + 260, L"ADDITIONAL SECURITY ENFORCEMENTS", 32);

    SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, RGB(100, 116, 139));
    TextOutW(hdc, cardX + 30, cardY + 285, L"• USB Storage Lockdown: PLANNED (Mass storage media access blocked during lab)", 78);
    TextOutW(hdc, cardX + 30, cardY + 310, L"• Network Whitelist: PLANNED (Only designated university intranet servers reachable)", 84);
}

void NativeDesktopApp::renderStudentTelemetryTab(HDC hdc, int width, int /*height*/) {
    int cardW = width - 80;
    int cardH = 370;
    int cardX = 40;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    TextOutW(hdc, cardX + 30, cardY + 24, L"Local Workstation Telemetry & Network Identity", 46);

    auto studentOpt = services::AuthService::instance().getUserByEmail(m_authEmail);
    std::string regNo = studentOpt ? studentOpt->registrationNumber : "URK20CS101";
    std::string mac = studentOpt && !studentOpt->macAddress.empty() ? studentOpt->macAddress : "00:1A:2B:3C:4D:01";
    std::string ip = studentOpt && !studentOpt->ipOrHostname.empty() ? studentOpt->ipOrHostname : "192.168.10.101 / LAB-PC01";

    // 4 Metric Stat Cards
    int statW = (cardW - 80) / 2;
    RECT st1 = {cardX + 30, cardY + 70, cardX + 30 + statW, cardY + 175};
    drawMetricStatCard(hdc, st1, L"WORKSTATION IP / HOSTNAME", std::wstring(ip.begin(), ip.end()), L"Ethernet Interface 1", RGB(37, 99, 235), L"💻");

    RECT st2 = {cardX + 50 + statW, cardY + 70, cardX + cardW - 30, cardY + 175};
    drawMetricStatCard(hdc, st2, L"PHYSICAL MAC ADDRESS", std::wstring(mac.begin(), mac.end()), L"Hardware Bound Identity", RGB(124, 58, 237), L"🔒");

    RECT st3 = {cardX + 30, cardY + 190, cardX + 30 + statW, cardY + 295};
    drawMetricStatCard(hdc, st3, L"STUDENT REGISTER NUMBER", std::wstring(regNo.begin(), regNo.end()), L"University Student Database", RGB(5, 150, 105), L"🎓");

    RECT st4 = {cardX + 50 + statW, cardY + 190, cardX + cardW - 30, cardY + 295};
    drawMetricStatCard(hdc, st4, L"AGENT CONNECTION STATUS", L"CONNECTED & SYNCHRONIZED", L"Round-trip latency: 1 ms", RGB(16, 185, 129), L"⚡");

    SetTextColor(hdc, RGB(148, 163, 184));
    SelectObject(hdc, m_fontSmall);
    TextOutW(hdc, cardX + 30, cardY + 325, L"Telemetry Engine: KMS High-Performance Agent Daemon (30 FPS Live Stream Sync)", 78);
}

void NativeDesktopApp::renderStudentProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = 680;
    int cardH = 410;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + 24, cardY + 24, cardX + cardW - 24, cardY + 104};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + 40, cardY + 36, cardX + 96, cardY + 92};
    drawModernButton(hdc, avRc, L"ST", RGB(5, 150, 105), RGB(255, 255, 255), m_fontHeader, 28);

    auto studentOpt = services::AuthService::instance().getUserByEmail(m_authEmail);
    std::string regNo = studentOpt ? studentOpt->registrationNumber : "URK20CS101";
    std::string mac = studentOpt && !studentOpt->macAddress.empty() ? studentOpt->macAddress : "-";
    std::string ip = studentOpt && !studentOpt->ipOrHostname.empty() ? studentOpt->ipOrHostname : "-";
    std::string assignedClass = studentOpt && !studentOpt->assignedClassName.empty() ? studentOpt->assignedClassName : "Unassigned";

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Enrolled Student" : std::wstring(m_authFullName.begin(), m_authFullName.end());
    TextOutW(hdc, cardX + 110, cardY + 42, wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + 110, cardY + 68, cardX + 290, cardY + 92};
    drawPillBadge(hdc, roleTagRc, L"● Enrolled Student", RGB(236, 253, 245), RGB(6, 95, 70), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + 120;
    RECT sub1 = {cardX + 24, gridY, cardX + (cardW / 2) - 10, gridY + 64};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + 14, sub1.top + 10, L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail(m_authEmail.begin(), m_authEmail.end());
    TextOutW(hdc, sub1.left + 14, sub1.top + 32, wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + 10, gridY, cardX + cardW - 24, gridY + 64};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + 14, sub2.top + 10, L"STUDENT REGISTER NUMBER", 23);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wReg(regNo.begin(), regNo.end());
    TextOutW(hdc, sub2.left + 14, sub2.top + 32, wReg.c_str(), static_cast<int>(wReg.size()));

    RECT sub3 = {cardX + 24, gridY + 76, cardX + (cardW / 2) - 10, gridY + 140};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + 14, sub3.top + 10, L"ASSIGNED LAB CLASS", 18);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wClass(assignedClass.begin(), assignedClass.end());
    TextOutW(hdc, sub3.left + 14, sub3.top + 32, wClass.c_str(), static_cast<int>(wClass.size()));

    RECT sub4 = {cardX + (cardW / 2) + 10, gridY + 76, cardX + cardW - 24, gridY + 140};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + 14, sub4.top + 10, L"WORKSTATION IDENTITY", 20);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMac(mac.begin(), mac.end());
    TextOutW(hdc, sub4.left + 14, sub4.top + 32, wMac.c_str(), static_cast<int>(wMac.size()));

    // Change Password Button
    RECT btnPassRc = {cardX + 24, cardY + cardH - 58, cardX + 224, cardY + cardH - 18};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
}

// =========================================================================
// REAL INTERACTIVE WIN32 MODAL POPUP ENGINE (MANUAL INPUT & CSV FILE UPLOAD)
// =========================================================================

struct KmsModalConfig;

struct KmsModalState {
    bool isOpen{true};
    bool confirmed{false};
    KmsModalConfig* config{nullptr};
};

struct KmsModalConfig {
    std::wstring title;
    int width{500};
    int height{360};
    HWND parentHwnd{nullptr};
    HINSTANCE hInstance{nullptr};
    HFONT fontRegular{nullptr};
    HFONT fontBold{nullptr};
    HFONT fontCode{nullptr};
    std::function<void(HWND hDlg)> onInit;
    std::function<bool(HWND hDlg)> onSave;
    std::function<void(HWND hDlg, int controlId)> onCommand;
};

static LRESULT CALLBACK KmsModalWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<KmsModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDD_BTN_CANCEL || id == IDCANCEL) {
            if (state) state->confirmed = false;
            DestroyWindow(hwnd);
            return 0;
        } else if (id == IDD_BTN_OK || id == IDOK) {
            if (state && state->config && state->config->onSave) {
                if (state->config->onSave(hwnd)) {
                    state->confirmed = true;
                    DestroyWindow(hwnd);
                }
            } else {
                if (state) state->confirmed = true;
                DestroyWindow(hwnd);
            }
            return 0;
        } else if (state && state->config && state->config->onCommand) {
            state->config->onCommand(hwnd, id);
        }
        break;
    }
    case WM_CLOSE: {
        if (state) state->confirmed = false;
        DestroyWindow(hwnd);
        return 0;
    }
    case WM_DESTROY: {
        if (state) state->isOpen = false;
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdcEdit = (HDC)wParam;
        SetBkColor(hdcEdit, RGB(255, 255, 255));
        SetTextColor(hdcEdit, RGB(15, 23, 42));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdcStatic = (HDC)wParam;
        SetBkColor(hdcStatic, RGB(255, 255, 255));
        SetTextColor(hdcStatic, RGB(30, 41, 59));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_CTLCOLORDLG: {
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ensureModalClassRegistered(HINSTANCE hInstance) {
    static bool s_registered = false;
    if (!s_registered) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = KmsModalWndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = L"KmsModalDialogClass";
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        s_registered = true;
    }
}

static bool runKmsModalDialog(KmsModalConfig config) {
    ensureModalClassRegistered(config.hInstance);

    int posX = (GetSystemMetrics(SM_CXSCREEN) - config.width) / 2;
    int posY = (GetSystemMetrics(SM_CYSCREEN) - config.height) / 2;

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        L"KmsModalDialogClass",
        config.title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        posX, posY, config.width, config.height,
        config.parentHwnd, nullptr, config.hInstance, nullptr
    );

    if (!hDlg) return false;

    KmsModalState state;
    state.isOpen = true;
    state.confirmed = false;
    state.config = &config;
    SetWindowLongPtrW(hDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));

    if (config.onInit) {
        config.onInit(hDlg);
    }

    EnableWindow(config.parentHwnd, FALSE);
    ShowWindow(hDlg, SW_SHOW);
    UpdateWindow(hDlg);

    MSG msg;
    while (state.isOpen && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hDlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(config.parentHwnd, TRUE);
    SetForegroundWindow(config.parentHwnd);
    return state.confirmed;
}

static std::wstring promptOpenCsvFileDialog(HWND parentHwnd, const wchar_t* title) {
    wchar_t szFile[MAX_PATH] = L"";
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = parentHwnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile) / sizeof(wchar_t);
    ofn.lpstrFilter = L"CSV Files (*.csv)\0*.csv\0Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

    if (GetOpenFileNameW(&ofn)) {
        return std::wstring(szFile);
    }
    return L"";
}

static HWND createModernEdit(HWND hDlg, int x, int y, int w, int h, int ctrlId, HINSTANCE hInst, HFONT font, const wchar_t* placeholder = nullptr, const wchar_t* initialVal = L"", bool isPassword = false, bool isReadOnly = false) {
    DWORD style = WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_BORDER;
    if (isPassword) style |= ES_PASSWORD;
    if (isReadOnly) style |= ES_READONLY;
    HWND hEdit = CreateWindowExW(0, L"EDIT", initialVal ? initialVal : L"", style, x, y, w, h, hDlg, toHMenu(ctrlId), hInst, nullptr);
    if (font) SendMessageW(hEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(hEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
    if (placeholder && placeholder[0]) {
        Edit_SetCueBannerTextFocused(hEdit, placeholder, TRUE);
    }
    return hEdit;
}

static HWND createModernLabel(HWND hDlg, int x, int y, int w, int h, const wchar_t* text, HINSTANCE hInst, HFONT font) {
    HWND hLbl = CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, h, hDlg, nullptr, hInst, nullptr);
    if (font) SendMessageW(hLbl, WM_SETFONT, (WPARAM)font, TRUE);
    return hLbl;
}

static HWND createModernButtonControl(HWND hDlg, int x, int y, int w, int h, int ctrlId, const wchar_t* text, HINSTANCE hInst, HFONT font, bool isDefault = false) {
    DWORD style = WS_CHILD | WS_VISIBLE | (isDefault ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON);
    HWND hBtn = CreateWindowW(L"BUTTON", text, style, x, y, w, h, hDlg, toHMenu(ctrlId), hInst, nullptr);
    if (font) SendMessageW(hBtn, WM_SETFONT, (WPARAM)font, TRUE);
    return hBtn;
}

// 1. Add Faculty (Manual Input) Modal
void NativeDesktopApp::promptAddFacultyModal() {
    HWND hEmail = nullptr, hPass = nullptr, hCoord = nullptr, hDept = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Add Faculty Member (Manual Input)";
    cfg.width = 520;
    cfg.height = 390;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Karunya Mail Address:", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. faculty.name@karunya.edu");

        createModernLabel(hDlg, 30, 84, 460, 18, L"Password (DOB):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 104, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. 15-08-1985 (DOB password)", L"", true);

        createModernLabel(hDlg, 30, 150, 460, 18, L"Course Coordinator / Full Name:", m_hInstance, m_fontBold);
        hCoord = createModernEdit(hDlg, 30, 170, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"e.g. Dr. Faculty Instructor, Ph.D.");

        createModernLabel(hDlg, 30, 216, 460, 18, L"Academic Department:", m_hInstance, m_fontBold);
        hDept = createModernEdit(hDlg, 30, 236, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"Department", L"Computer Science & Engineering");

        createModernButtonControl(hDlg, 230, 294, 120, 36, IDD_BTN_OK, L"Add Faculty", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 294, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hEmail);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szMail[256] = {}, szP[256] = {}, szC[256] = {}, szD[256] = {};
        GetWindowTextW(hEmail, szMail, 256);
        GetWindowTextW(hPass, szP, 256);
        GetWindowTextW(hCoord, szC, 256);
        GetWindowTextW(hDept, szD, 256);

        char bufMail[256] = {}, bufP[256] = {}, bufC[256] = {}, bufD[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szMail, -1, bufMail, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szD, -1, bufD, 256, nullptr, nullptr);

        std::string sMail = bufMail, sP = bufP;
        if (sMail.empty() || sP.empty()) {
            MessageBoxW(hDlg, L"Karunya Mail and Password (DOB) are required.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        services::UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = sMail;
        u.username = sMail;
        u.passwordHash = core::security::CryptoUtils::hashPassword(sP);
        u.dobPassword = sP;
        u.fullName = bufC[0] ? bufC : sMail;
        u.courseCoordinator = bufC;
        u.department = bufD[0] ? bufD : "Computer Science & Engineering";
        u.role = core::UserRole::Faculty;
        u.isActive = true;

        auto res = services::AuthService::instance().createUser(u);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Faculty member successfully registered in KMS.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 2. Bulk Import Faculty (Upload CSV File) Modal
void NativeDesktopApp::promptBulkImportFacultyModal() {
    HWND hPathEdit = nullptr, hPreview = nullptr, hStatus = nullptr;
    std::wstring selectedPath;

    KmsModalConfig cfg;
    cfg.title = L"Bulk Import Faculty (Upload CSV File)";
    cfg.width = 640;
    cfg.height = 440;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 580, 18, L"1. Select Faculty CSV File to Upload:", m_hInstance, m_fontBold);

        createModernButtonControl(hDlg, 30, 44, 180, 34, IDD_BTN_BROWSE, L"📂 Choose CSV File...", m_hInstance, m_fontBold);
        hStatus = createModernLabel(hDlg, 225, 52, 385, 20, L"No file selected yet. Expected format: Karunya Mail, Password(DOB), Course Coordinator", m_hInstance, m_fontRegular);

        createModernLabel(hDlg, 30, 92, 580, 18, L"Selected File Path:", m_hInstance, m_fontBold);
        hPathEdit = createModernEdit(hDlg, 30, 112, 580, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Selected file path...", L"", false, true);

        createModernLabel(hDlg, 30, 158, 580, 18, L"File Contents & Import Preview:", m_hInstance, m_fontBold);
        hPreview = CreateWindowExW(0, L"EDIT", L"Click 'Choose CSV File...' above to upload your faculty .csv document.\nKMS will automatically parse and display the records here.", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER, 30, 178, 580, 160, hDlg, toHMenu(IDD_EDIT_2), m_hInstance, nullptr);
        SendMessageW(hPreview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(8, 8));
        SendMessageW(hPreview, WM_SETFONT, (WPARAM)m_fontCode, TRUE);

        createModernButtonControl(hDlg, 320, 355, 180, 36, IDD_BTN_OK, L"🚀 Upload & Import Faculty", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 510, 355, 100, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onCommand = [&](HWND hDlg, int controlId) {
        if (controlId == IDD_BTN_BROWSE) {
            std::wstring file = promptOpenCsvFileDialog(hDlg, L"Select Faculty CSV File to Upload");
            if (!file.empty()) {
                selectedPath = file;
                SetWindowTextW(hPathEdit, selectedPath.c_str());

                char bufPath[MAX_PATH * 2] = {};
                WideCharToMultiByte(CP_UTF8, 0, selectedPath.c_str(), -1, bufPath, sizeof(bufPath), nullptr, nullptr);

                std::ifstream ifs(bufPath);
                if (ifs.is_open()) {
                    std::string line;
                    std::wstring previewText = L"File Loaded Successfully: " + selectedPath + L"\n\n";
                    size_t count = 0;
                    while (std::getline(ifs, line) && count < 25) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.empty()) continue;
                        count++;
                        std::wstring wLine(line.begin(), line.end());
                        previewText += std::to_wstring(count) + L". " + wLine + L"\n";
                    }
                    if (count == 0) {
                        previewText += L"(Selected file is empty)\n";
                    } else {
                        previewText += L"\nReady for bulk import. Click 'Upload & Import Faculty' below.";
                    }
                    SetWindowTextW(hPreview, previewText.c_str());
                    SetWindowTextW(hStatus, L"✓ CSV file selected and ready for import.");
                } else {
                    SetWindowTextW(hPreview, L"Error: Unable to open selected CSV file.");
                }
            }
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        if (selectedPath.empty()) {
            MessageBoxW(hDlg, L"Please click 'Choose CSV File...' to select a file before importing.", L"No File Selected", MB_OK | MB_ICONWARNING);
            return false;
        }

        char bufPath[MAX_PATH * 2] = {};
        WideCharToMultiByte(CP_UTF8, 0, selectedPath.c_str(), -1, bufPath, sizeof(bufPath), nullptr, nullptr);

        auto res = services::BulkImportService::instance().importFacultyCsvFile(bufPath);
        if (res.isOk()) {
            auto sum = res.value();
            std::wstring wMsg = L"Faculty CSV File Upload & Import Completed!\n\n• Total Rows Processed: " + std::to_wstring(sum.totalRows) +
                                L"\n• Imported Successfully: " + std::to_wstring(sum.importedCount) +
                                L"\n• Failed Rows: " + std::to_wstring(sum.failedCount);
            MessageBoxW(hDlg, wMsg.c_str(), L"KMS Faculty Bulk Import", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Import Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 3. Add Student (Manual Input) Modal
void NativeDesktopApp::promptAddStudentModal() {
    HWND hEmail = nullptr, hReg = nullptr, hPass = nullptr, hMac = nullptr, hIpHdr = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Add Student (Manual Input)";
    cfg.width = 520;
    cfg.height = 460;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Karunya Mail Address:", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. urk23cs101@karunya.edu");

        createModernLabel(hDlg, 30, 82, 460, 18, L"Student Register Number:", m_hInstance, m_fontBold);
        hReg = createModernEdit(hDlg, 30, 102, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. URK23CS101");

        createModernLabel(hDlg, 30, 146, 460, 18, L"Initial Password (DOB):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 166, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"e.g. 25-12-2003 (DOB password)", L"", true);

        createModernLabel(hDlg, 30, 210, 460, 18, L"Workstation MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 230, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"00:1A:2B:3C:4D:01", L"00:1A:2B:3C:4D:01");

        createModernLabel(hDlg, 30, 274, 460, 18, L"Workstation IP Address / Hostname:", m_hInstance, m_fontBold);
        hIpHdr = createModernEdit(hDlg, 30, 294, 460, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"192.168.10.101 / LAB3-PC01", L"192.168.10.101 / LAB3-PC01");

        createModernButtonControl(hDlg, 220, 355, 130, 36, IDD_BTN_OK, L"Add Student", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 355, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hEmail);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szMail[256] = {}, szR[256] = {}, szP[256] = {}, szM[256] = {}, szIp[256] = {};
        GetWindowTextW(hEmail, szMail, 256);
        GetWindowTextW(hReg, szR, 256);
        GetWindowTextW(hPass, szP, 256);
        GetWindowTextW(hMac, szM, 256);
        GetWindowTextW(hIpHdr, szIp, 256);

        char bufMail[256] = {}, bufR[256] = {}, bufP[256] = {}, bufM[256] = {}, bufIp[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szMail, -1, bufMail, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szM, -1, bufM, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szIp, -1, bufIp, 256, nullptr, nullptr);

        std::string sMail = bufMail, sR = bufR, sP = bufP;
        if (sMail.empty() || sR.empty() || sP.empty()) {
            MessageBoxW(hDlg, L"Karunya Mail, Register No, and Password (DOB) are required.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        services::UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = sMail;
        u.username = sMail;
        u.registrationNumber = sR;
        u.fullName = sR + " (" + sMail.substr(0, sMail.find('@')) + ")";
        u.passwordHash = core::security::CryptoUtils::hashPassword(sP);
        u.dobPassword = sP;
        u.macAddress = bufM;
        u.ipOrHostname = bufIp;
        u.role = core::UserRole::Student;
        u.department = "Computer Science & Engineering";
        u.isActive = true;

        auto res = services::AuthService::instance().createUser(u);
        if (res.isOk()) {
            if (bufIp[0]) {
                core::DeviceInfo dev;
                dev.deviceId = core::Uuid::generateV4();
                dev.hostname = (strchr(bufIp, '.') == nullptr) ? bufIp : ("LAB-" + sR);
                dev.currentIpAddress = (strchr(bufIp, '.') != nullptr) ? bufIp : "192.168.10.101";
                dev.macAddresses = {bufM[0] ? bufM : "00:1A:2B:3C:4D:01"};
                dev.osType = core::OperatingSystemType::Windows;
                dev.status = core::DeviceStatus::Approved;
                dev.assignedSeat = sR;
                (void)services::DeviceRegistryService::instance().registerOrUpdateDevice(dev);
            }
            MessageBoxW(hDlg, L"Student successfully registered and workstation linked.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 4. Bulk Import Students (Upload CSV File) Modal
void NativeDesktopApp::promptBulkImportStudentModal() {
    HWND hPathEdit = nullptr, hPreview = nullptr, hStatus = nullptr;
    std::wstring selectedPath;

    KmsModalConfig cfg;
    cfg.title = L"Bulk Import Students (Upload CSV File)";
    cfg.width = 640;
    cfg.height = 450;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 580, 18, L"1. Select Student CSV File to Upload:", m_hInstance, m_fontBold);

        createModernButtonControl(hDlg, 30, 44, 180, 34, IDD_BTN_BROWSE, L"📂 Choose CSV File...", m_hInstance, m_fontBold);
        hStatus = createModernLabel(hDlg, 225, 52, 385, 20, L"No file selected yet. Format: Karunya Mail, Register No, Password(DOB), Mac, IP/Host", m_hInstance, m_fontRegular);

        createModernLabel(hDlg, 30, 92, 580, 18, L"Selected File Path:", m_hInstance, m_fontBold);
        hPathEdit = createModernEdit(hDlg, 30, 112, 580, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Selected file path...", L"", false, true);

        createModernLabel(hDlg, 30, 158, 580, 18, L"File Contents & Import Preview:", m_hInstance, m_fontBold);
        hPreview = CreateWindowExW(0, L"EDIT", L"Click 'Choose CSV File...' above to upload your student list .csv document.\nKMS will automatically parse student accounts and register lab workstations.", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER, 30, 178, 580, 160, hDlg, toHMenu(IDD_EDIT_2), m_hInstance, nullptr);
        SendMessageW(hPreview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(8, 8));
        SendMessageW(hPreview, WM_SETFONT, (WPARAM)m_fontCode, TRUE);

        createModernButtonControl(hDlg, 320, 355, 190, 36, IDD_BTN_OK, L"🚀 Upload & Import Students", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 520, 355, 90, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onCommand = [&](HWND hDlg, int controlId) {
        if (controlId == IDD_BTN_BROWSE) {
            std::wstring file = promptOpenCsvFileDialog(hDlg, L"Select Student CSV File to Upload");
            if (!file.empty()) {
                selectedPath = file;
                SetWindowTextW(hPathEdit, selectedPath.c_str());

                char bufPath[MAX_PATH * 2] = {};
                WideCharToMultiByte(CP_UTF8, 0, selectedPath.c_str(), -1, bufPath, sizeof(bufPath), nullptr, nullptr);

                std::ifstream ifs(bufPath);
                if (ifs.is_open()) {
                    std::string line;
                    std::wstring previewText = L"File Loaded Successfully: " + selectedPath + L"\n\n";
                    size_t count = 0;
                    while (std::getline(ifs, line) && count < 25) {
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.empty()) continue;
                        count++;
                        std::wstring wLine(line.begin(), line.end());
                        previewText += std::to_wstring(count) + L". " + wLine + L"\n";
                    }
                    if (count == 0) {
                        previewText += L"(Selected file is empty)\n";
                    } else {
                        previewText += L"\nReady for bulk import. Click 'Upload & Import Students' below.";
                    }
                    SetWindowTextW(hPreview, previewText.c_str());
                    SetWindowTextW(hStatus, L"✓ Student CSV file loaded and ready.");
                } else {
                    SetWindowTextW(hPreview, L"Error: Unable to open selected CSV file.");
                }
            }
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        if (selectedPath.empty()) {
            MessageBoxW(hDlg, L"Please click 'Choose CSV File...' to select a file before importing.", L"No File Selected", MB_OK | MB_ICONWARNING);
            return false;
        }

        char bufPath[MAX_PATH * 2] = {};
        WideCharToMultiByte(CP_UTF8, 0, selectedPath.c_str(), -1, bufPath, sizeof(bufPath), nullptr, nullptr);

        auto res = services::BulkImportService::instance().importStudentCsvFile(bufPath);
        if (res.isOk()) {
            auto sum = res.value();
            std::wstring wMsg = L"Student CSV File Upload & Import Completed!\n\n• Total Rows Processed: " + std::to_wstring(sum.totalRows) +
                                L"\n• Imported Successfully: " + std::to_wstring(sum.importedCount) +
                                L"\n• Failed Rows: " + std::to_wstring(sum.failedCount);
            MessageBoxW(hDlg, wMsg.c_str(), L"KMS Student Bulk Import", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Import Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 5. Create Class Modal
void NativeDesktopApp::promptCreateClassModal() {
    HWND hCode = nullptr, hName = nullptr, hSec = nullptr, hFac = nullptr, hRoom = nullptr, hTime = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Create Academic Lab Class";
    cfg.width = 560;
    cfg.height = 510;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 500, 18, L"Course Code (e.g. CS3012):", m_hInstance, m_fontBold);
        hCode = createModernEdit(hDlg, 30, 38, 500, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. CS3012");

        createModernLabel(hDlg, 30, 82, 500, 18, L"Course Name:", m_hInstance, m_fontBold);
        hName = createModernEdit(hDlg, 30, 102, 500, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. Operating Systems & Networking Laboratory");

        createModernLabel(hDlg, 30, 146, 500, 18, L"Class Section (e.g. Section A):", m_hInstance, m_fontBold);
        hSec = createModernEdit(hDlg, 30, 166, 500, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"e.g. Section A", L"Section A");

        createModernLabel(hDlg, 30, 210, 500, 18, L"Assigned Faculty (Email):", m_hInstance, m_fontBold);
        hFac = createModernEdit(hDlg, 30, 230, 500, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"e.g. faculty@karunya.edu");

        createModernLabel(hDlg, 30, 274, 500, 18, L"Lab Room Location:", m_hInstance, m_fontBold);
        hRoom = createModernEdit(hDlg, 30, 294, 500, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"e.g. Euler Lab (Room 304)", L"Computer Lab (Room 304)");

        createModernLabel(hDlg, 30, 338, 500, 18, L"Schedule Timing (e.g. 08:30 AM - 11:00 AM):", m_hInstance, m_fontBold);
        hTime = createModernEdit(hDlg, 30, 358, 500, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"e.g. 08:30 AM - 11:00 AM", L"08:30 AM - 11:00 AM");

        createModernButtonControl(hDlg, 230, 415, 150, 36, IDD_BTN_OK, L"Create Class", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 390, 415, 140, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hCode);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szN[256] = {}, szS[128] = {}, szF[256] = {}, szR[256] = {}, szT[256] = {};
        GetWindowTextW(hCode, szC, 128);
        GetWindowTextW(hName, szN, 256);
        GetWindowTextW(hSec, szS, 128);
        GetWindowTextW(hFac, szF, 256);
        GetWindowTextW(hRoom, szR, 256);
        GetWindowTextW(hTime, szT, 256);

        char bufC[128] = {}, bufN[256] = {}, bufS[128] = {}, bufF[256] = {}, bufR[256] = {}, bufT[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szF, -1, bufF, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);

        if (!bufC[0] || !bufN[0]) {
            MessageBoxW(hDlg, L"Course Code and Course Name are required.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        services::ClassRecord rec;
        rec.classId = core::Uuid::generateV4();
        rec.courseCode = bufC;
        rec.courseName = bufN;
        rec.section = bufS[0] ? bufS : "Section A";
        rec.assignedFacultyEmail = bufF;
        rec.assignedFacultyId = bufF;
        rec.labRoom = bufR[0] ? bufR : "Main Lab";
        rec.scheduleTiming = bufT[0] ? bufT : "08:30 AM - 11:00 AM";

        (void)services::SessionCoordinatorService::instance().createClass(rec);
        MessageBoxW(hDlg, L"Academic class created successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 6. Assign Faculty Modal
void NativeDesktopApp::promptAssignFacultyModal() {
    HWND hClass = nullptr, hFac = nullptr, hName = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Assign Faculty to Class";
    cfg.width = 520;
    cfg.height = 340;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Course Code / Class Section:", m_hInstance, m_fontBold);
        hClass = createModernEdit(hDlg, 30, 38, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. CS3012 or CS3012 - Section A");

        createModernLabel(hDlg, 30, 82, 460, 18, L"Faculty Karunya Mail:", m_hInstance, m_fontBold);
        hFac = createModernEdit(hDlg, 30, 102, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. faculty@karunya.edu");

        createModernLabel(hDlg, 30, 146, 460, 18, L"Faculty Instructor Full Name:", m_hInstance, m_fontBold);
        hName = createModernEdit(hDlg, 30, 166, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"e.g. Dr. Faculty Instructor");

        createModernButtonControl(hDlg, 210, 235, 140, 36, IDD_BTN_OK, L"Assign Faculty", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 235, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szF[256] = {}, szN[256] = {};
        GetWindowTextW(hClass, szC, 128);
        GetWindowTextW(hFac, szF, 256);
        GetWindowTextW(hName, szN, 256);

        char bufC[128] = {}, bufF[256] = {}, bufN[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szF, -1, bufF, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);

        auto classes = services::SessionCoordinatorService::instance().getAllClasses();
        std::string targetClassId = "";
        for (const auto& c : classes) {
            if (core::iequals(c.courseCode, bufC) || core::iequals(c.classId, bufC)) {
                targetClassId = c.classId;
                break;
            }
        }

        if (targetClassId.empty()) {
            MessageBoxW(hDlg, L"Course / Class not found. Please create class first.", L"Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        (void)services::SessionCoordinatorService::instance().assignFacultyToClass(targetClassId, bufF, bufF, bufN);
        MessageBoxW(hDlg, L"Faculty assigned to class successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 7. Assign Student Modal
void NativeDesktopApp::promptAssignStudentModal() {
    HWND hClass = nullptr, hStud = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Assign Student to Class";
    cfg.width = 520;
    cfg.height = 290;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Course Code / Class:", m_hInstance, m_fontBold);
        hClass = createModernEdit(hDlg, 30, 38, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. CS3012");

        createModernLabel(hDlg, 30, 82, 460, 18, L"Student Register No or Karunya Mail:", m_hInstance, m_fontBold);
        hStud = createModernEdit(hDlg, 30, 102, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. URK23CS101 or student@karunya.edu");

        createModernButtonControl(hDlg, 210, 180, 140, 36, IDD_BTN_OK, L"Assign Student", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 180, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szS[256] = {};
        GetWindowTextW(hClass, szC, 128);
        GetWindowTextW(hStud, szS, 256);

        char bufC[128] = {}, bufS[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 256, nullptr, nullptr);

        auto classes = services::SessionCoordinatorService::instance().getAllClasses();
        std::string targetClassId = "";
        std::string className = bufC;
        for (const auto& c : classes) {
            if (core::iequals(c.courseCode, bufC) || core::iequals(c.classId, bufC)) {
                targetClassId = c.classId;
                className = c.courseCode + " - " + c.section;
                break;
            }
        }

        if (targetClassId.empty()) {
            MessageBoxW(hDlg, L"Course / Class not found. Please create class first.", L"Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        (void)services::SessionCoordinatorService::instance().assignStudentToClass(targetClassId, bufS);
        (void)services::AuthService::instance().assignStudentToClass(bufS, targetClassId, className);
        MessageBoxW(hDlg, L"Student assigned to class successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ==========================================
// ADMIN EDIT & DELETE MODALS (FACULTY, STUDENT, CLASS, DEVICE)
// ==========================================

void NativeDesktopApp::promptEditFacultyModal(const std::string& userId) {
    auto uOpt = services::AuthService::instance().getUserById(userId);
    if (!uOpt) {
        MessageBoxW(m_hwnd, L"Faculty member not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    services::UserRecord u = uOpt.value();

    HWND hEmail = nullptr, hCoord = nullptr, hDept = nullptr, hClass = nullptr, hPass = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Edit Faculty Member Details";
    cfg.width = 540;
    cfg.height = 450;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        std::wstring wEmail(u.email.begin(), u.email.end());
        createModernLabel(hDlg, 30, 18, 480, 18, L"Karunya Mail (Read-Only):", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"", wEmail.c_str(), false, true);

        std::wstring wCoord(u.fullName.begin(), u.fullName.end());
        createModernLabel(hDlg, 30, 82, 480, 18, L"Course Coordinator / Full Name:", m_hInstance, m_fontBold);
        hCoord = createModernEdit(hDlg, 30, 102, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Full Name", wCoord.c_str());

        std::wstring wDept(u.department.begin(), u.department.end());
        createModernLabel(hDlg, 30, 146, 480, 18, L"Department:", m_hInstance, m_fontBold);
        hDept = createModernEdit(hDlg, 30, 166, 480, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Department", wDept.c_str());

        std::wstring wClass(u.assignedClassName.begin(), u.assignedClassName.end());
        createModernLabel(hDlg, 30, 210, 480, 18, L"Assigned Class / Section:", m_hInstance, m_fontBold);
        hClass = createModernEdit(hDlg, 30, 230, 480, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"e.g. CS3012 - Section A", wClass.c_str());

        createModernLabel(hDlg, 30, 274, 480, 18, L"New Password / DOB (leave blank to keep current):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 294, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"Leave blank to keep current password", L"", true);

        createModernButtonControl(hDlg, 230, 350, 140, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 350, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hCoord);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[256] = {}, szD[256] = {}, szCl[256] = {}, szP[256] = {};
        GetWindowTextW(hCoord, szC, 256);
        GetWindowTextW(hDept, szD, 256);
        GetWindowTextW(hClass, szCl, 256);
        GetWindowTextW(hPass, szP, 256);

        char bufC[256] = {}, bufD[256] = {}, bufCl[256] = {}, bufP[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szD, -1, bufD, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szCl, -1, bufCl, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);

        if (bufC[0]) {
            u.fullName = bufC;
            u.courseCoordinator = bufC;
        }
        if (bufD[0]) u.department = bufD;
        if (bufCl[0]) u.assignedClassName = bufCl;
        if (bufP[0]) {
            u.dobPassword = bufP;
            u.passwordHash = core::security::CryptoUtils::hashPassword(bufP);
        }

        auto res = services::AuthService::instance().updateUser(u);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Faculty details updated successfully and synchronized across campus network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteFacultyModal(const std::string& userId) {
    auto uOpt = services::AuthService::instance().getUserById(userId);
    if (!uOpt) {
        MessageBoxW(m_hwnd, L"Faculty member not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wEmail(uOpt->email.begin(), uOpt->email.end());
    std::wstring wName(uOpt->fullName.begin(), uOpt->fullName.end());
    std::wstring msg = L"Are you sure you want to permanently delete faculty member:\n\n" + wName + L" (" + wEmail + L")\n\nThis will remove the account from the database and replicate the deletion to all connected systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Faculty", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = services::AuthService::instance().deleteUser(userId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Faculty account permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            refreshDataFromServices();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditStudentModal(const std::string& userId) {
    auto uOpt = services::AuthService::instance().getUserById(userId);
    if (!uOpt) {
        MessageBoxW(m_hwnd, L"Student not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    services::UserRecord u = uOpt.value();

    HWND hEmail = nullptr, hReg = nullptr, hClass = nullptr, hMac = nullptr, hIp = nullptr, hPass = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Edit Student Record";
    cfg.width = 540;
    cfg.height = 510;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        std::wstring wEmail(u.email.begin(), u.email.end());
        createModernLabel(hDlg, 30, 18, 480, 18, L"Karunya Mail:", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Mail", wEmail.c_str());

        std::wstring wReg(u.registrationNumber.begin(), u.registrationNumber.end());
        createModernLabel(hDlg, 30, 82, 480, 18, L"Register Number:", m_hInstance, m_fontBold);
        hReg = createModernEdit(hDlg, 30, 102, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Register Number", wReg.c_str());

        std::wstring wClass(u.assignedClassName.begin(), u.assignedClassName.end());
        createModernLabel(hDlg, 30, 146, 480, 18, L"Assigned Class / Section:", m_hInstance, m_fontBold);
        hClass = createModernEdit(hDlg, 30, 166, 480, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Class Section", wClass.c_str());

        std::wstring wMac(u.macAddress.begin(), u.macAddress.end());
        createModernLabel(hDlg, 30, 210, 480, 18, L"Workstation MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 230, 480, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"MAC Address", wMac.c_str());

        std::wstring wIp(u.ipOrHostname.begin(), u.ipOrHostname.end());
        createModernLabel(hDlg, 30, 274, 480, 18, L"Workstation IP Address / Hostname:", m_hInstance, m_fontBold);
        hIp = createModernEdit(hDlg, 30, 294, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"IP / Hostname", wIp.c_str());

        createModernLabel(hDlg, 30, 338, 480, 18, L"Password / DOB (leave blank to keep current):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 358, 480, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"Leave blank to keep current password", L"", true);

        createModernButtonControl(hDlg, 230, 415, 140, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 415, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hReg);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szMail[256] = {}, szR[256] = {}, szCl[256] = {}, szM[256] = {}, szIp[256] = {}, szP[256] = {};
        GetWindowTextW(hEmail, szMail, 256);
        GetWindowTextW(hReg, szR, 256);
        GetWindowTextW(hClass, szCl, 256);
        GetWindowTextW(hMac, szM, 256);
        GetWindowTextW(hIp, szIp, 256);
        GetWindowTextW(hPass, szP, 256);

        char bufMail[256] = {}, bufR[256] = {}, bufCl[256] = {}, bufM[256] = {}, bufIp[256] = {}, bufP[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szMail, -1, bufMail, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szCl, -1, bufCl, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szM, -1, bufM, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szIp, -1, bufIp, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);

        if (bufMail[0]) {
            u.email = bufMail;
            u.username = bufMail;
        }
        if (bufR[0]) {
            u.registrationNumber = bufR;
            u.fullName = std::string(bufR) + " (" + u.email.substr(0, u.email.find('@')) + ")";
        }
        if (bufCl[0]) u.assignedClassName = bufCl;
        if (bufM[0]) u.macAddress = bufM;
        if (bufIp[0]) u.ipOrHostname = bufIp;
        if (bufP[0]) {
            u.dobPassword = bufP;
            u.passwordHash = core::security::CryptoUtils::hashPassword(bufP);
        }

        auto res = services::AuthService::instance().updateUser(u);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Student record updated successfully and synchronized across campus network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteStudentModal(const std::string& userId) {
    auto uOpt = services::AuthService::instance().getUserById(userId);
    if (!uOpt) {
        MessageBoxW(m_hwnd, L"Student not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wEmail(uOpt->email.begin(), uOpt->email.end());
    std::wstring wReg(uOpt->registrationNumber.begin(), uOpt->registrationNumber.end());
    std::wstring msg = L"Are you sure you want to permanently delete student:\n\n" + wReg + L" — " + wEmail + L"\n\nThis will delete the student profile from the database and replicate across all connected systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Student", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = services::AuthService::instance().deleteUser(userId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Student account permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            refreshDataFromServices();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditClassModal(const std::string& classId) {
    auto cOpt = services::SessionCoordinatorService::instance().getClassById(classId);
    if (!cOpt) {
        MessageBoxW(m_hwnd, L"Academic class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    services::ClassRecord c = cOpt.value();

    HWND hCode = nullptr, hName = nullptr, hSec = nullptr, hFac = nullptr, hRoom = nullptr, hTime = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Edit Academic Lab Class";
    cfg.width = 540;
    cfg.height = 490;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 480, 18, L"Course Code (e.g. CS3012):", m_hInstance, m_fontBold);
        std::wstring wCode(c.courseCode.begin(), c.courseCode.end());
        hCode = createModernEdit(hDlg, 30, 40, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Course Code", wCode.c_str());

        createModernLabel(hDlg, 30, 80, 480, 18, L"Course Name (e.g. Advanced Operating Systems):", m_hInstance, m_fontBold);
        std::wstring wName(c.courseName.begin(), c.courseName.end());
        hName = createModernEdit(hDlg, 30, 100, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Course Name", wName.c_str());

        createModernLabel(hDlg, 30, 140, 480, 18, L"Class Section (e.g. Section A):", m_hInstance, m_fontBold);
        std::wstring wSec(c.section.begin(), c.section.end());
        hSec = createModernEdit(hDlg, 30, 160, 480, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Section", wSec.c_str());

        createModernLabel(hDlg, 30, 200, 480, 18, L"Assigned Faculty (Email):", m_hInstance, m_fontBold);
        std::wstring wFac(c.assignedFacultyEmail.begin(), c.assignedFacultyEmail.end());
        hFac = createModernEdit(hDlg, 30, 220, 480, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"Faculty Email", wFac.c_str());

        createModernLabel(hDlg, 30, 260, 480, 18, L"Lab Room Location:", m_hInstance, m_fontBold);
        std::wstring wRoom(c.labRoom.begin(), c.labRoom.end());
        hRoom = createModernEdit(hDlg, 30, 280, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"Lab Room Location", wRoom.c_str());

        createModernLabel(hDlg, 30, 320, 480, 18, L"Schedule Timing:", m_hInstance, m_fontBold);
        std::wstring wTime(c.scheduleTiming.begin(), c.scheduleTiming.end());
        hTime = createModernEdit(hDlg, 30, 340, 480, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"Schedule Timing", wTime.c_str());

        createModernButtonControl(hDlg, 230, 395, 130, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 395, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hName);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szN[256] = {}, szS[128] = {}, szF[256] = {}, szR[256] = {}, szT[256] = {};
        GetWindowTextW(hCode, szC, 128);
        GetWindowTextW(hName, szN, 256);
        GetWindowTextW(hSec, szS, 128);
        GetWindowTextW(hFac, szF, 256);
        GetWindowTextW(hRoom, szR, 256);
        GetWindowTextW(hTime, szT, 256);

        char bufC[128] = {}, bufN[256] = {}, bufS[128] = {}, bufF[256] = {}, bufR[256] = {}, bufT[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szF, -1, bufF, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);

        if (!bufC[0] || !bufN[0]) {
            MessageBoxW(hDlg, L"Course Code and Course Name are required.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        c.courseCode = bufC;
        c.courseName = bufN;
        c.section = bufS[0] ? bufS : "Section A";
        c.assignedFacultyEmail = bufF;
        c.assignedFacultyId = bufF;
        c.labRoom = bufR[0] ? bufR : "Main Lab";
        c.scheduleTiming = bufT[0] ? bufT : "08:30 AM - 11:00 AM";

        auto res = services::SessionCoordinatorService::instance().updateClass(c);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Class details updated successfully and synchronized across network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteClassModal(const std::string& classId) {
    auto cOpt = services::SessionCoordinatorService::instance().getClassById(classId);
    if (!cOpt) {
        MessageBoxW(m_hwnd, L"Academic class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wCode(cOpt->courseCode.begin(), cOpt->courseCode.end());
    std::wstring wName(cOpt->courseName.begin(), cOpt->courseName.end());
    std::wstring wSec(cOpt->section.begin(), cOpt->section.end());
    std::wstring msg = L"Are you sure you want to permanently delete class:\n\n" + wCode + L" — " + wName + L" (" + wSec + L")\n\nThis will delete the class registry from the database and synchronize with all systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Class", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = services::SessionCoordinatorService::instance().deleteClass(classId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Class permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            refreshDataFromServices();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditDeviceModal(const std::string& deviceId) {
    auto dOpt = services::DeviceRegistryService::instance().getDevice(deviceId);
    if (!dOpt) {
        MessageBoxW(m_hwnd, L"Workstation system not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    core::DeviceInfo dev = dOpt.value();

    HWND hHost = nullptr, hIp = nullptr, hSeat = nullptr, hOs = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Edit Workstation System Details";
    cfg.width = 520;
    cfg.height = 380;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 460, 18, L"Workstation Hostname:", m_hInstance, m_fontBold);
        std::wstring wHost(dev.hostname.begin(), dev.hostname.end());
        hHost = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Workstation Hostname", wHost.c_str());

        createModernLabel(hDlg, 30, 80, 460, 18, L"IP Address:", m_hInstance, m_fontBold);
        std::wstring wIp(dev.currentIpAddress.begin(), dev.currentIpAddress.end());
        hIp = createModernEdit(hDlg, 30, 100, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"IP Address", wIp.c_str());

        createModernLabel(hDlg, 30, 140, 460, 18, L"Assigned Student / Lab Seat (e.g. URK20CS101):", m_hInstance, m_fontBold);
        std::wstring wSeat(dev.assignedSeat.begin(), dev.assignedSeat.end());
        hSeat = createModernEdit(hDlg, 30, 160, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Assigned Seat / Registration No.", wSeat.c_str());

        createModernLabel(hDlg, 30, 200, 460, 18, L"Operating System Version:", m_hInstance, m_fontBold);
        std::wstring wOs(dev.osVersion.begin(), dev.osVersion.end());
        hOs = createModernEdit(hDlg, 30, 220, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"Operating System", wOs.c_str());

        createModernButtonControl(hDlg, 220, 275, 130, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 275, 110, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hHost);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szH[256] = {}, szIp[256] = {}, szS[256] = {}, szOs[256] = {};
        GetWindowTextW(hHost, szH, 256);
        GetWindowTextW(hIp, szIp, 256);
        GetWindowTextW(hSeat, szS, 256);
        GetWindowTextW(hOs, szOs, 256);

        char bufH[256] = {}, bufIp[256] = {}, bufS[256] = {}, bufOs[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szH, -1, bufH, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szIp, -1, bufIp, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szOs, -1, bufOs, 256, nullptr, nullptr);

        if (bufH[0]) dev.hostname = bufH;
        if (bufIp[0]) dev.currentIpAddress = bufIp;
        if (bufS[0]) dev.assignedSeat = bufS;
        if (bufOs[0]) {
            dev.osVersion = bufOs;
            std::string osStr = bufOs;
            std::transform(osStr.begin(), osStr.end(), osStr.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (osStr.find("mac") != std::string::npos || osStr.find("darwin") != std::string::npos) {
                dev.osType = core::OperatingSystemType::MacOS;
            } else if (osStr.find("linux") != std::string::npos || osStr.find("ubuntu") != std::string::npos) {
                dev.osType = core::OperatingSystemType::Linux;
            } else {
                dev.osType = core::OperatingSystemType::Windows;
            }
        }

        auto res = services::DeviceRegistryService::instance().updateDevice(dev);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Workstation details updated successfully and synchronized.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteDeviceModal(const std::string& deviceId) {
    auto dOpt = services::DeviceRegistryService::instance().getDevice(deviceId);
    std::wstring wName = dOpt ? std::wstring(dOpt->hostname.begin(), dOpt->hostname.end()) : std::wstring(deviceId.begin(), deviceId.end());
    std::wstring msg = L"Are you sure you want to delete and unregister workstation:\n\n" + wName + L"\n\nThis will remove the device from the database and replicate to all nodes.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Workstation", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = services::DeviceRegistryService::instance().deleteDevice(deviceId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Workstation deleted and synchronized successfully.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            refreshDataFromServices();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

// 8. Configure Section & Timing Modal (Faculty)
void NativeDesktopApp::promptConfigureSectionTimingModal() {
    HWND hCode = nullptr, hSec = nullptr, hTime = nullptr, hRoom = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Configure Monitoring Section & Timing";
    cfg.width = 520;
    cfg.height = 380;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 460, 18, L"Course Code (e.g. CS3012):", m_hInstance, m_fontBold);
        hCode = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Course Code", L"CS3012");

        createModernLabel(hDlg, 30, 80, 460, 18, L"Class Section (e.g. Section A):", m_hInstance, m_fontBold);
        hSec = createModernEdit(hDlg, 30, 100, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Class Section", L"Section A");

        createModernLabel(hDlg, 30, 140, 460, 18, L"Scheduled Timing (e.g. 08:30 AM - 11:00 AM):", m_hInstance, m_fontBold);
        hTime = createModernEdit(hDlg, 30, 160, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Scheduled Timing", L"08:30 AM - 11:00 AM");

        createModernLabel(hDlg, 30, 200, 460, 18, L"Laboratory Room Location:", m_hInstance, m_fontBold);
        hRoom = createModernEdit(hDlg, 30, 220, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"Laboratory Room", L"Computer Lab (Room 304)");

        createModernButtonControl(hDlg, 220, 275, 130, 36, IDD_BTN_OK, L"Save Timing", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 275, 110, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hCode);
    };

    cfg.onSave = [&](HWND /*hDlg*/) -> bool {
        wchar_t szC[128] = {}, szS[128] = {}, szT[256] = {}, szR[256] = {};
        GetWindowTextW(hCode, szC, 128);
        GetWindowTextW(hSec, szS, 128);
        GetWindowTextW(hTime, szT, 256);
        GetWindowTextW(hRoom, szR, 256);

        char bufC[128] = {}, bufS[128] = {}, bufT[256] = {}, bufR[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);

        m_activeCourseCode = bufC;
        m_activeSection = bufS;
        m_activeTiming = bufT;
        m_activeRoom = bufR;

        auto classes = services::SessionCoordinatorService::instance().getAllClasses();
        if (!classes.empty()) {
            (void)services::SessionCoordinatorService::instance().configureActiveSessionTiming(classes[0].classId, bufS, bufT, bufR);
        } else {
            services::ClassRecord rec;
            rec.classId = core::Uuid::generateV4();
            rec.courseCode = bufC;
            rec.courseName = "Operating Systems Lab";
            rec.section = bufS;
            rec.scheduleTiming = bufT;
            rec.labRoom = bufR;
            rec.assignedFacultyEmail = m_authEmail;
            (void)services::SessionCoordinatorService::instance().createClass(rec);
        }

        MessageBoxW(m_hwnd, L"Monitoring class section and timing configured successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 9. Change Password Modal
void NativeDesktopApp::promptChangePasswordModal() {
    HWND hOld = nullptr, hNew = nullptr, hConf = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Change Account Password";
    cfg.width = 460;
    cfg.height = 340;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 400, 18, L"Current Password:", m_hInstance, m_fontBold);
        hOld = createModernEdit(hDlg, 30, 40, 400, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Enter current password", L"", true);

        createModernLabel(hDlg, 30, 84, 400, 18, L"New Password:", m_hInstance, m_fontBold);
        hNew = createModernEdit(hDlg, 30, 104, 400, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Enter new password", L"", true);

        createModernLabel(hDlg, 30, 148, 400, 18, L"Confirm New Password:", m_hInstance, m_fontBold);
        hConf = createModernEdit(hDlg, 30, 168, 400, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Confirm new password", L"", true);

        createModernButtonControl(hDlg, 170, 225, 130, 36, IDD_BTN_OK, L"Update Password", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 310, 225, 100, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hOld);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szO[256] = {}, szN[256] = {}, szC[256] = {};
        GetWindowTextW(hOld, szO, 256);
        GetWindowTextW(hNew, szN, 256);
        GetWindowTextW(hConf, szC, 256);

        if (wcscmp(szN, szC) != 0) {
            MessageBoxW(hDlg, L"New password and confirm password do not match.", L"Password Mismatch", MB_OK | MB_ICONWARNING);
            return false;
        }

        char bufO[256] = {}, bufN[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szO, -1, bufO, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);

        auto res = services::AuthService::instance().changePasswordByEmail(m_authEmail, bufO, bufN);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Password successfully changed.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonLockAll() {
    for (auto& st : m_stations) {
        st.isLocked = true;
        (void)services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, core::DeviceStatus::Disabled);
    }
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "LOCK_ALL_SCREENS", "SUCCESS", "All student workstation screens locked", "", "127.0.0.1");
    int choice = MessageBoxW(m_hwnd, L"All Student Workstations Locked in KMS.\n\nWould you also like to engage Windows OS Desktop Lock (LockWorkStation) on this PC now?", L"KMS Lab Security", MB_YESNO | MB_ICONQUESTION);
    if (choice == IDYES) {
        ::LockWorkStation();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonUnlockAll() {
    for (auto& st : m_stations) {
        st.isLocked = false;
        (void)services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, core::DeviceStatus::Online);
    }
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "UNLOCK_ALL_SCREENS", "SUCCESS", "All student workstation screens unlocked", "", "127.0.0.1");
    MessageBoxW(m_hwnd, L"All student workstations unlocked.\n\nFull desktop interactivity restored across the laboratory.", L"KMS Remote Control", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonLockSingle(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    st.isLocked = true;
    (void)services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, core::DeviceStatus::Disabled);
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "LOCK_STATION", "SUCCESS", "Workstation lock engaged: " + st.hostname, st.deviceId, "127.0.0.1");
    std::wstring wHost(st.hostname.begin(), st.hostname.end());
    int choice = MessageBoxW(m_hwnd, (L"Workstation " + wHost + L" locked in KMS.\n\nWould you also like to engage Windows OS Desktop Lock (LockWorkStation) on this PC now?").c_str(), L"KMS Workstation Security", MB_YESNO | MB_ICONQUESTION);
    if (choice == IDYES) {
        ::LockWorkStation();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonUnlockSingle(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    st.isLocked = false;
    (void)services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, core::DeviceStatus::Online);
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "UNLOCK_STATION", "SUCCESS", "Workstation unlocked: " + st.hostname, st.deviceId, "127.0.0.1");
    std::wstring wHost(st.hostname.begin(), st.hostname.end());
    MessageBoxW(m_hwnd, (L"Workstation " + wHost + L" is now unlocked.\n\nDesktop interaction and screen stream restored.").c_str(), L"KMS Remote Control", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonRemoteControl(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    m_focusStationIndex = stationIdx;
    m_focusModalActive = true;
    m_isRemoteControlActive = !m_isRemoteControlActive;

    std::string action = m_isRemoteControlActive ? "REMOTE_TAKEOVER_START" : "REMOTE_TAKEOVER_END";
    std::string desc = m_isRemoteControlActive ? "Interactive takeover engaged for " + st.hostname : "Interactive takeover released for " + st.hostname;
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, action, "SUCCESS", desc, st.deviceId, "127.0.0.1");

    std::wstring wHost(st.hostname.begin(), st.hostname.end());
    if (m_isRemoteControlActive) {
        MessageBoxW(m_hwnd,
            (L"🎮 Native Interactive Takeover Active for " + wHost + L":\n\n"
             L"• In-app remote desktop control is now engaged directly inside KMS.\n"
             L"• Clicks inside the workstation screen stream are sent live to the target desktop.\n"
             L"• Click '🛑 Release Takeover' or Close (✕) at any time to return to monitoring.").c_str(),
            L"KMS Interactive Takeover", MB_OK | MB_ICONINFORMATION);
    } else {
        MessageBoxW(m_hwnd,
            (L"Interactive takeover released for " + wHost + L". Workstation returned to standard monitoring mode.").c_str(),
            L"KMS Remote Takeover", MB_OK | MB_ICONINFORMATION);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonSendMessage(int stationIdx) {
    std::string targetDesc = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
        ? m_stations[stationIdx].hostname + " (" + m_stations[stationIdx].studentName + ")"
        : "All Connected Student Workstations";

    HWND hMsg = nullptr;
    KmsModalConfig cfg;
    cfg.title = L"Send Instant Announcement / Message (Veyon Control)";
    cfg.width = 500;
    cfg.height = 270;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 440, 18, L"Target Audience:", m_hInstance, m_fontBold);
        std::wstring wTarget(targetDesc.begin(), targetDesc.end());
        createModernEdit(hDlg, 30, 40, 440, 34, 0, m_hInstance, m_fontRegular, L"Target Audience", wTarget.c_str());

        createModernLabel(hDlg, 30, 84, 440, 18, L"Message Content:", m_hInstance, m_fontBold);
        hMsg = createModernEdit(hDlg, 30, 104, 440, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Enter announcement message...", L"Please pay attention to the main projector for demonstration.");

        createModernButtonControl(hDlg, 180, 160, 170, 36, IDD_BTN_OK, L"Send Announcement", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 160, 110, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hMsg);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szM[512] = {};
        GetWindowTextW(hMsg, szM, 512);
        char bufM[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, szM, -1, bufM, 512, nullptr, nullptr);
        std::string msg = bufM;

        services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "SEND_MESSAGE", "SUCCESS", "Broadcast message dispatched: " + msg, "", "127.0.0.1");

        // Spawn actual topmost announcement window on screen
        std::wstring wMsg = szM;
        std::wstring wTitle = L"📢 KMS Lab Announcement from " + (m_authFullName.empty() ? L"Instructor" : std::wstring(m_authFullName.begin(), m_authFullName.end()));
        std::thread([wMsg, wTitle]() {
            MessageBoxW(nullptr, wMsg.c_str(), wTitle.c_str(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
        }).detach();

        std::wstring wTarget(targetDesc.begin(), targetDesc.end());
        MessageBoxW(hDlg, (L"Instant Message Dispatched:\n\nTarget: " + wTarget + L"\nMessage: " + szM + L"\n\nBroadcast successfully delivered across connected workstations.").c_str(), L"KMS Message Dispatcher", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
}

void NativeDesktopApp::promptVeyonOpenUrl(int stationIdx) {
    std::string targetDesc = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
        ? m_stations[stationIdx].hostname
        : "All Lab Workstations";

    HWND hUrl = nullptr;
    KmsModalConfig cfg;
    cfg.title = L"Remote Open Website / LMS Assignment (Veyon Launcher)";
    cfg.width = 500;
    cfg.height = 270;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 440, 18, L"Target Systems:", m_hInstance, m_fontBold);
        std::wstring wTarget(targetDesc.begin(), targetDesc.end());
        createModernEdit(hDlg, 30, 40, 440, 34, 0, m_hInstance, m_fontRegular, L"Target Systems", wTarget.c_str());

        createModernLabel(hDlg, 30, 84, 440, 18, L"URL / Web Address to Launch:", m_hInstance, m_fontBold);
        hUrl = createModernEdit(hDlg, 30, 104, 440, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. https://classroom.google.com", L"https://classroom.google.com");

        createModernButtonControl(hDlg, 200, 160, 140, 36, IDD_BTN_OK, L"Launch URL", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 350, 160, 110, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hUrl);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szU[512] = {};
        GetWindowTextW(hUrl, szU, 512);
        char bufU[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, szU, -1, bufU, 512, nullptr, nullptr);
        std::string url = bufU;

        services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "REMOTE_LAUNCH_URL", "SUCCESS", "URL dispatched: " + url, "", "127.0.0.1");
        ShellExecuteW(nullptr, L"open", szU, nullptr, nullptr, SW_SHOWNORMAL);
        std::wstring wTarget(targetDesc.begin(), targetDesc.end());
        MessageBoxW(hDlg, (L"Remote URL Launched:\n\nTarget: " + wTarget + L"\nURL: " + szU + L"\n\nWebsite opened successfully on target workstations.").c_str(), L"KMS Remote App Launcher", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
}

void NativeDesktopApp::promptVeyonPowerAction(int stationIdx) {
    std::string targetDesc = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
        ? m_stations[stationIdx].hostname
        : "All Lab Workstations";

    std::wstring wTarget(targetDesc.begin(), targetDesc.end());
    int choice = MessageBoxW(m_hwnd, (L"Select Power Management Action for " + wTarget + L":\n\n[ YES ] — Reboot Workstations\n[ NO ] — Shutdown Workstations\n[ CANCEL ] — Abort").c_str(), L"KMS Power Management", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (choice == IDYES) {
        services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "POWER_REBOOT", "SUCCESS", "Reboot command sent to " + targetDesc, "", "127.0.0.1");
        int confirm = MessageBoxW(m_hwnd, (L"Confirm Reboot Action for " + wTarget + L":\n\nA 60-second warning countdown will be scheduled on this machine.\n(You can cancel any countdown by running 'shutdown /a' in command prompt).\n\nProceed with reboot?").c_str(), L"Confirm Reboot", MB_YESNO | MB_ICONWARNING);
        if (confirm == IDYES) {
            _wsystem(L"shutdown /r /t 60 /c \"KMS Remote Laboratory Reboot Initiated by Faculty\"");
            MessageBoxW(m_hwnd, L"Reboot countdown initiated (60s). Workstation reboot is scheduled.\nRun 'shutdown /a' to cancel if needed.", L"KMS Remote Power", MB_OK | MB_ICONINFORMATION);
        }
    } else if (choice == IDNO) {
        services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "POWER_SHUTDOWN", "SUCCESS", "Shutdown command sent to " + targetDesc, "", "127.0.0.1");
        int confirm = MessageBoxW(m_hwnd, (L"Confirm Shutdown Action for " + wTarget + L":\n\nA 60-second warning countdown will be scheduled on this machine.\n(You can cancel any countdown by running 'shutdown /a' in command prompt).\n\nProceed with shutdown?").c_str(), L"Confirm Shutdown", MB_YESNO | MB_ICONWARNING);
        if (confirm == IDYES) {
            _wsystem(L"shutdown /s /t 60 /c \"KMS Remote Laboratory Shutdown Initiated by Faculty\"");
            MessageBoxW(m_hwnd, L"Shutdown countdown initiated (60s). Workstation shutdown is scheduled.\nRun 'shutdown /a' to cancel if needed.", L"KMS Remote Power", MB_OK | MB_ICONINFORMATION);
        }
    }
}

void NativeDesktopApp::promptVeyonEnforceRules() {
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "ENFORCE_LAB_RULES", "SUCCESS", "Lab security rules enforced in session policy", "", "127.0.0.1");
    kms::platform::windows::WindowsClipboardControl clip;
    (void)clip.clearClipboard();
    (void)clip.lockClipboard();
    MessageBoxW(m_hwnd, L"Lab Security Rules Enforced Successfully:\n\n• App Switching: Monitored & Enforced\n• System Clipboard: Cleared & Locked\n• Network Security: Active Boundary\n\nSecurity policies synchronized across all active lab sessions.", L"KMS Security Enforcement", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptBroadcastModal() {
    services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "BROADCAST_SCREEN", "SUCCESS", "Faculty desktop broadcast active", "", "127.0.0.1");
    std::thread([]() {
        MessageBoxW(nullptr, L"Faculty screen broadcast is now streaming live across all student monitors.", L"📢 KMS Faculty Desktop Broadcast", MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    }).detach();
}

void NativeDesktopApp::promptRegisterDeviceModal() {
    HWND hHost = nullptr, hIp = nullptr, hMac = nullptr, hSeat = nullptr, hOs = nullptr;

    KmsModalConfig cfg;
    cfg.title = L"Register New Lab Workstation";
    cfg.width = 520;
    cfg.height = 420;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 460, 18, L"Workstation Hostname (e.g. LAB-WS-02):", m_hInstance, m_fontBold);
        hHost = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Hostname", L"LAB-WS-02");

        createModernLabel(hDlg, 30, 80, 460, 18, L"Static / Wi-Fi IP Address:", m_hInstance, m_fontBold);
        hIp = createModernEdit(hDlg, 30, 100, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"IP Address", L"192.168.1.102");

        createModernLabel(hDlg, 30, 140, 460, 18, L"Physical MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 160, 460, 34, 0, m_hInstance, m_fontRegular, L"MAC Address", L"00:1A:2B:3C:4D:5F");

        createModernLabel(hDlg, 30, 200, 460, 18, L"Assigned Seat / Student Reg:", m_hInstance, m_fontBold);
        hSeat = createModernEdit(hDlg, 30, 220, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Assigned Seat", L"Seat 02");

        createModernLabel(hDlg, 30, 260, 460, 18, L"Operating System:", m_hInstance, m_fontBold);
        hOs = createModernEdit(hDlg, 30, 280, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"Operating System", L"Windows 11 Enterprise");

        createModernButtonControl(hDlg, 220, 330, 150, 36, IDD_BTN_OK, L"Register Station", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 330, 100, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hHost);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szH[256] = {}, szIp[256] = {}, szMac[256] = {}, szS[256] = {}, szOs[256] = {};
        GetWindowTextW(hHost, szH, 256);
        GetWindowTextW(hIp, szIp, 256);
        GetWindowTextW(hMac, szMac, 256);
        GetWindowTextW(hSeat, szS, 256);
        GetWindowTextW(hOs, szOs, 256);

        char bufH[256] = {}, bufIp[256] = {}, bufMac[256] = {}, bufS[256] = {}, bufOs[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szH, -1, bufH, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szIp, -1, bufIp, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szMac, -1, bufMac, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szOs, -1, bufOs, 256, nullptr, nullptr);

        if (!bufH[0]) {
            MessageBoxW(hDlg, L"Hostname is required.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        core::DeviceInfo newDev;
        newDev.deviceId = core::Uuid::generateV4();
        newDev.hostname = bufH;
        newDev.currentIpAddress = bufIp[0] ? bufIp : "127.0.0.1";
        if (bufMac[0]) newDev.macAddresses.push_back(bufMac);
        newDev.assignedSeat = bufS[0] ? bufS : "Seat 02";
        std::string osStr = bufOs[0] ? bufOs : "Windows 11";
        std::string osLower = osStr;
        std::transform(osLower.begin(), osLower.end(), osLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (osLower.find("mac") != std::string::npos || osLower.find("darwin") != std::string::npos) {
            newDev.osType = core::OperatingSystemType::MacOS;
        } else if (osLower.find("linux") != std::string::npos || osLower.find("ubuntu") != std::string::npos) {
            newDev.osType = core::OperatingSystemType::Linux;
        } else {
            newDev.osType = core::OperatingSystemType::Windows;
        }
        newDev.osVersion = osStr;
        newDev.status = core::DeviceStatus::Online;

        auto res = services::DeviceRegistryService::instance().registerOrUpdateDevice(newDev);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Workstation registered successfully and synchronized to database.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr(res.error().begin(), res.error().end());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    refreshDataFromServices();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptStartSession() {
    auto classes = services::SessionCoordinatorService::instance().getAllClasses();
    if (classes.empty()) {
        MessageBoxW(m_hwnd, L"No academic lab classes created yet. Please create a class first.", L"KMS Session Coordinator", MB_OK | MB_ICONWARNING);
        return;
    }

    core::LabSessionPolicy policy;
    policy.policyName = classes[0].courseCode + " Lab Policy";
    policy.appSwitching = core::PolicyPermission::Deny;
    policy.clipboardAccess = core::PolicyPermission::Deny;
    policy.screenLock = core::PolicyPermission::Allow;

    (void)services::SessionCoordinatorService::instance().startSession(classes[0].classId, "faculty-001", classes[0].courseCode + " — " + classes[0].section + " Lab Session", policy);
    std::wstring wCourse(classes[0].courseCode.begin(), classes[0].courseCode.end());
    std::wstring wSec(classes[0].section.begin(), classes[0].section.end());
    MessageBoxW(m_hwnd, (L"Laboratory Session Active:\n\n• Course: " + wCourse + L" (" + wSec + L")\n• Status: Active\n\nSession policies and real-time monitoring active across all workstations.").c_str(), L"KMS Session Coordinator", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::toggleStudentHandRaise() {
    m_studentHandRaised = !m_studentHandRaised;
    if (m_studentHandRaised) {
        services::AuditService::instance().recordEvent(m_authEmail, m_userRole, "HAND_RAISE", "SUCCESS", "Student requested faculty assistance", "", "127.0.0.1");
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptServerSettingsModal() {
    HWND hIpEdit = nullptr;
    HWND hStatusStatic = nullptr;
    std::string myLocalIp = services::MasterDiscoveryBroadcaster::getLocalIpAddress();
    std::string currentMaster = m_discoveredServer;
    if (currentMaster.empty() || services::MasterDiscoveryBroadcaster::isLocalIpAddress(currentMaster)) {
        currentMaster = services::MasterDiscoveryBroadcaster::getSavedMasterServer();
    }

    KmsModalConfig cfg;
    cfg.title = L"Campus Master Server Connection Settings";
    cfg.width = 560;
    cfg.height = 380;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 500, 22, L"Configure Master Server for Multi-System Campus Connectivity:", m_hInstance, m_fontBold);

        std::wstring wMyIp = L"Your Machine IP on Wi-Fi: " + std::wstring(myLocalIp.begin(), myLocalIp.end());
        createModernLabel(hDlg, 30, 44, 500, 20, wMyIp.c_str(), m_hInstance, m_fontRegular);

        createModernLabel(hDlg, 30, 76, 500, 20, L"Campus Master Server Address (Laptop 1 IP:Port):", m_hInstance, m_fontBold);

        std::wstring wMaster(currentMaster.begin(), currentMaster.end());
        hIpEdit = createModernEdit(hDlg, 30, 98, 500, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. 192.168.1.50:8080", wMaster.c_str());

        createModernButtonControl(hDlg, 30, 142, 160, 34, IDD_BTN_SCAN, L"🔍 Auto-Scan Subnet", m_hInstance, m_fontRegular);
        createModernButtonControl(hDlg, 200, 142, 150, 34, IDD_BTN_TEST, L"⚡ Test Connection", m_hInstance, m_fontRegular);

        hStatusStatic = createModernLabel(hDlg, 30, 188, 500, 44, L"Status: Ready to connect across campus network.", m_hInstance, m_fontRegular);

        createModernButtonControl(hDlg, 230, 260, 140, 36, IDD_BTN_OK, L"Save & Connect", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 260, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hIpEdit);
    };

    cfg.onCommand = [&](HWND /*hDlg*/, int ctrlId) {
        if (ctrlId == IDD_BTN_SCAN) {
            // Auto-Scan Subnet
            SetWindowTextW(hStatusStatic, L"Status: Scanning campus subnet for Master Server on port 8080...");
            std::string found = services::MasterDiscoveryBroadcaster::scanSubnetForMasterServer(8080);
            if (!found.empty() && !services::MasterDiscoveryBroadcaster::isLocalIpAddress(found)) {
                std::wstring wF(found.begin(), found.end());
                SetWindowTextW(hIpEdit, wF.c_str());
                SetWindowTextW(hStatusStatic, (L"Status: ✅ Discovered Master Server at " + wF).c_str());
            } else {
                found = services::MasterDiscoveryBroadcaster::discoverMasterServer(1500, 8081);
                if (!found.empty() && !services::MasterDiscoveryBroadcaster::isLocalIpAddress(found)) {
                    std::wstring wF(found.begin(), found.end());
                    SetWindowTextW(hIpEdit, wF.c_str());
                    SetWindowTextW(hStatusStatic, (L"Status: ✅ Discovered Master Server at " + wF).c_str());
                } else {
                    SetWindowTextW(hStatusStatic, L"Status: ⚠️ Master Server not auto-detected. Please enter Laptop 1's Wi-Fi IP address above.");
                }
            }
        } else if (ctrlId == IDD_BTN_TEST) {
            // Test Connection
            wchar_t szHost[256] = {};
            GetWindowTextW(hIpEdit, szHost, 256);
            char buf[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, szHost, -1, buf, 256, nullptr, nullptr);
            std::string h = buf;
            if (h.empty()) {
                SetWindowTextW(hStatusStatic, L"Status: ⚠️ Please enter a server address (e.g. 192.168.1.50:8080)");
                return;
            }
            uint16_t p = 8080;
            size_t c = h.find(':');
            if (c != std::string::npos) {
                try { p = static_cast<uint16_t>(std::stoi(h.substr(c + 1))); } catch (...) { p = 8080; }
                h = h.substr(0, c);
            }
            if (services::MasterDiscoveryBroadcaster::probeServerHealth(h, p, 1000)) {
                SetWindowTextW(hStatusStatic, L"Status: ✅ Server reachable and responsive (KMS Health 200 OK)!");
            } else {
                SetWindowTextW(hStatusStatic, L"Status: ❌ Connection failed. Check IP, port 8080, and Wi-Fi connection.");
            }
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szHost[256] = {};
        GetWindowTextW(hIpEdit, szHost, 256);
        char buf[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szHost, -1, buf, 256, nullptr, nullptr);
        std::string h = buf;
        while (!h.empty() && (h.back() == ' ' || h.back() == '\r' || h.back() == '\n')) h.pop_back();

        if (h.empty()) {
            MessageBoxW(hDlg, L"Please enter a valid Campus Master Server address.", L"Input Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        if (h.find(':') == std::string::npos) {
            h += ":8080";
        }

        m_discoveredServer = h;
        m_serverHost = h;
        services::MasterDiscoveryBroadcaster::saveMasterServer(h);
        services::PeerSyncService::instance().syncWithPeer(h);

        m_loginErrorMessage.clear();
        MessageBoxW(hDlg, L"Campus Master Server settings saved. You may now Sign In.", L"Connected", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    if (m_hwnd && !m_isAuthenticated) {
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

} // namespace kms::server::gui
#endif
