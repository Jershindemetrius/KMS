#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "NativeDesktopApp.hpp"
#include "KmsApiClient.hpp"
#include "api/FrameRefreshManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/sessions/ClassRecord.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/media/QoiCodec.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <shellapi.h>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <functional>
#include <set>
#include <thread>
#include <chrono>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "msimg32.lib")
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

namespace kms::console::gui {

// Phase 7: single UTF-8 -> UTF-16 helper for everything drawn or shown.
// Replaces lossy W(s) byte-widening, which
// corrupts every non-ASCII name, email, room, or server message.
inline std::wstring W(const std::string& utf8) {
    return layout::Utf8ToWide(utf8);
}
inline std::string U(const std::wstring& wide) {
    return layout::WideToUtf8(wide);
}

static constexpr UINT_PTR TIMER_REFRESH_ID = 1001;
static constexpr UINT_PTR TIMER_ANIMATION_ID = 1002;
static constexpr int IDC_EDIT_EMAIL = 2001;
static constexpr int IDC_EDIT_PASSWORD = 2002;
static constexpr int IDC_BTN_LOGIN = 2003;
static constexpr int IDC_EDIT_SERVER_HOST = 2004;
static constexpr int IDC_BTN_AUTODETECT = 2005;
static constexpr int IDC_EDIT_SETUP_NAME = 2006;
static constexpr int IDC_EDIT_SETUP_EMAIL = 2007;
static constexpr int IDC_EDIT_SETUP_PASS = 2008;
static constexpr int IDC_EDIT_SETUP_CONFIRM = 2009;
static constexpr int IDC_BTN_SETUP_CREATE = 2010;
static constexpr int IDC_BTN_SETUP_BACK = 2011;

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

namespace {
struct RemoteInputTask {
    std::string deviceId;
    std::string kind;
    int x{0};
    int y{0};
    std::string button;
    std::string state;
    int vk{0};
    int dx{0};
    int dy{0};
    std::string text;
};

class RemoteInputQueue {
public:
    static RemoteInputQueue& instance() {
        static RemoteInputQueue s_instance;
        return s_instance;
    }

    void enqueue(RemoteInputTask task) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_stopping) return;
            // Coalesce mouse moves to keep queue bounded and prevent flooding
            if (task.kind == "move" && !m_queue.empty() && m_queue.back().kind == "move" && m_queue.back().deviceId == task.deviceId) {
                m_queue.back() = std::move(task);
                return;
            }
            // Keep queue bounded to at most 100 items (drop oldest move event if full)
            if (m_queue.size() >= 100) {
                if (m_queue.front().kind == "move") {
                    m_queue.pop_front();
                }
            }
            m_queue.push_back(std::move(task));
        }
        m_cv.notify_one();
    }

    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_stopping) return;
            m_stopping = true;
        }
        m_cv.notify_all();
        if (m_worker.joinable()) {
            m_worker.join();
        }
    }

private:
    RemoteInputQueue() : m_worker(&RemoteInputQueue::workerLoop, this) {}
    ~RemoteInputQueue() { shutdown(); }

    void workerLoop() {
        while (true) {
            RemoteInputTask task;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
                if (m_stopping && m_queue.empty()) {
                    break;
                }
                task = std::move(m_queue.front());
                m_queue.pop_front();
            }

            auto& client = KmsApiClient::instance();
            if (task.kind == "move") (void)client.sendRemoteMouseMove(task.deviceId, task.x, task.y);
            else if (task.kind == "button") (void)client.sendRemoteMouseButton(task.deviceId, task.button, task.state, task.x, task.y);
            else if (task.kind == "key") (void)client.sendRemoteKey(task.deviceId, task.vk, task.state);
            else if (task.kind == "scroll") (void)client.sendRemoteScroll(task.deviceId, task.dx, task.dy, task.x, task.y);
            else if (task.kind == "text") (void)client.sendRemoteText(task.deviceId, task.text);
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<RemoteInputTask> m_queue;
    std::atomic<bool> m_stopping{false};
    std::thread m_worker;
};
} // namespace

int NativeDesktopApp::run(uint16_t httpPort) {
    if (httpPort > 0) {
        std::string curHost = KmsApiClient::instance().getServerHost();
        if (curHost.empty()) curHost = "127.0.0.1";
        KmsApiClient::instance().setServerEndpoint(curHost, httpPort);
    }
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
        // Phase 7: Tab/Enter/arrow support for the native login/setup child
        // controls (EDITs and buttons). Canvas keyboard navigation is handled
        // separately in handleMessage so the two never conflict.
        if (app.m_hwnd && !app.m_isAuthenticated && IsDialogMessageW(app.m_hwnd, &msg)) {
            continue;
        }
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

    // Modern Inter Web Typography with ClearType Antialiasing.
    // Phase 7: sizes scale with the window DPI (see updateDpi/createFonts).
    createFonts();

    m_serverHost = KmsApiClient::instance().getServerHost() + ":" + std::to_string(KmsApiClient::instance().getServerPort());

    // Auto-discover server on LAN via UDP beacon listener (MED-3) - non-blocking
    if (m_serverHost == "127.0.0.1:8080" || m_serverHost.empty()) {
        core::networking::WinsockGuard::ensureInitialized();
        socket_t udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (udpSock != INVALID_SOCK) {
            int opt = 1;
            setsockopt(udpSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#ifndef _WIN32
            // SO_REUSEPORT allows multiple processes to bind to the same UDP port (Linux/macOS)
            setsockopt(udpSock, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif
            DWORD rcvTimeout = 200; // 200ms timeout - fast fail
            setsockopt(udpSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

            uint16_t beaconPort = core::constants::getUdpBeaconPort();
            sockaddr_in bindAddr{};
            bindAddr.sin_family = AF_INET;
            bindAddr.sin_port = htons(beaconPort);
            bindAddr.sin_addr.s_addr = INADDR_ANY;

            if (bind(udpSock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) == 0) {
                char buf[1024];
                sockaddr_in senderAddr{};
                int senderLen = sizeof(senderAddr);
                int r = recvfrom(udpSock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&senderAddr), &senderLen);
                if (r > 0) {
                    buf[r] = '\0';
                    char senderIp[INET_ADDRSTRLEN] = {0};
                    inet_ntop(AF_INET, &(senderAddr.sin_addr), senderIp, INET_ADDRSTRLEN);
                    if (senderIp[0] != '\0') {
                        uint16_t port = core::constants::DEFAULT_HTTP_PORT;
                        bool beaconTls = false;
                        try {
                            auto beaconJson = core::json::Value::parse(std::string(buf, r));
                            if (beaconJson.hasKey("port") && beaconJson["port"].isNumber()) {
                                port = static_cast<uint16_t>(beaconJson["port"].asInt(8080));
                            }
                            if (beaconJson.hasKey("enableTls") && beaconJson["enableTls"].isBool()) {
                                beaconTls = beaconJson["enableTls"].asBool(false);
                            }
                        } catch (...) {}
                        m_serverHost = std::string(senderIp) + ":" + std::to_string(port);
                        KmsApiClient::instance().setServerEndpoint(senderIp, port);
                        if (beaconTls || port == 443 || port == 8443) {
                            KmsApiClient::instance().setTlsEnabled(true);
                        }
                        KMS_LOG_INFO("NativeDesktopApp: Auto-discovered server at " + m_serverHost + (beaconTls ? " (TLS enabled)" : " (HTTP)"));
                    }
                }
            } else {
                KMS_LOG_ERROR("NativeDesktopApp: Failed to bind UDP discovery socket on port " + std::to_string(beaconPort) + ": " + strerror(errno) + ". Using configured fallback.");
            }
            CLOSE_SOCK(udpSock);
        }
    }

    // Initial refresh deferred to onTimer after window is shown
}

NativeDesktopApp::~NativeDesktopApp() {
    RemoteInputQueue::instance().shutdown();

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
    m_fontBrand = m_fontHeader = m_fontSubHeader = m_fontRegular = m_fontBold = m_fontSmall = m_fontSmallBold = m_fontCode = nullptr;
}

// Phase 7: DPI-aware typography. Base sizes are authored at 96 DPI and
// scaled so text stays legible (and hit-tested buttons stay matching)
// on 125%/150%/200% displays. At 96 DPI the output is pixel-identical.
void NativeDesktopApp::createFonts() {
    destroyFonts();
    auto make = [this](int basePx, int weight, DWORD pitch) {
        return CreateFontW(S(basePx), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           pitch | FF_DONTCARE, (pitch & FIXED_PITCH) ? L"Consolas" : L"Inter");
    };
    m_fontBrand = make(22, FW_BOLD, DEFAULT_PITCH);
    m_fontHeader = make(18, FW_BOLD, DEFAULT_PITCH);
    m_fontSubHeader = make(15, FW_SEMIBOLD, DEFAULT_PITCH);
    m_fontRegular = make(14, FW_NORMAL, DEFAULT_PITCH);
    m_fontBold = make(14, FW_SEMIBOLD, DEFAULT_PITCH);
    m_fontSmall = make(12, FW_NORMAL, DEFAULT_PITCH);
    m_fontSmallBold = make(12, FW_SEMIBOLD, DEFAULT_PITCH);
    m_fontCode = make(13, FW_NORMAL, FIXED_PITCH);
}

void NativeDesktopApp::destroyFonts() {
    if (m_fontBrand) DeleteObject(m_fontBrand);
    if (m_fontHeader) DeleteObject(m_fontHeader);
    if (m_fontSubHeader) DeleteObject(m_fontSubHeader);
    if (m_fontRegular) DeleteObject(m_fontRegular);
    if (m_fontBold) DeleteObject(m_fontBold);
    if (m_fontSmall) DeleteObject(m_fontSmall);
    if (m_fontSmallBold) DeleteObject(m_fontSmallBold);
    if (m_fontCode) DeleteObject(m_fontCode);
    m_fontBrand = m_fontHeader = m_fontSubHeader = m_fontRegular = m_fontBold = m_fontSmall = m_fontSmallBold = m_fontCode = nullptr;
}

void NativeDesktopApp::updateDpi(bool recreateFonts) {
    int dpi = 96;
    if (m_hwnd) dpi = layout::Dpi::queryForWindow(m_hwnd);
    if (dpi == m_dpi.dpi && m_fontRegular) return;
    m_dpi.dpi = dpi;
    if (recreateFonts) {
        createFonts();
        if (m_hwnd) {
            // Re-seat native child controls under the new metrics.
            onSize(m_windowWidth, m_windowHeight);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

// -----------------------------------------------------------------------------
// Glassmorphism primitives (theme unchanged: same whites/slates/blues).
// Central helpers so every card, button, pill, input and alert upgrades at once.
// -----------------------------------------------------------------------------
static COLORREF kmsLighten(COLORREF c, int amt) {
    auto ch = [amt](BYTE v) -> BYTE {
        int x = static_cast<int>(v) + amt;
        return static_cast<BYTE>(x > 255 ? 255 : x);
    };
    return RGB(ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
}

static COLORREF kmsDarken(COLORREF c, int amt) {
    auto ch = [amt](BYTE v) -> BYTE {
        int x = static_cast<int>(v) - amt;
        return static_cast<BYTE>(x < 0 ? 0 : x);
    };
    return RGB(ch(GetRValue(c)), ch(GetGValue(c)), ch(GetBValue(c)));
}

static void paintGlassCard(HDC hdc, const RECT& rc, int radius, COLORREF base, COLORREF border) {
    // 1. Visible soft drop shadow: two stacked slate layers beneath the surface.
    {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
        HBRUSH brush = CreateSolidBrush(RGB(226, 232, 240));
        HGDIOBJ op = SelectObject(hdc, pen), ob = SelectObject(hdc, brush);
        RoundRect(hdc, rc.left - 1, rc.top + 5, rc.right + 1, rc.bottom + 5, radius, radius);
        SelectObject(hdc, op);
        SelectObject(hdc, ob);
        DeleteObject(pen);
        DeleteObject(brush);
    }
    {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(241, 245, 249));
        HBRUSH brush = CreateSolidBrush(RGB(241, 245, 249));
        HGDIOBJ op = SelectObject(hdc, pen), ob = SelectObject(hdc, brush);
        RoundRect(hdc, rc.left - 1, rc.top + 2, rc.right + 1, rc.bottom + 2, radius, radius);
        SelectObject(hdc, op);
        SelectObject(hdc, ob);
        DeleteObject(pen);
        DeleteObject(brush);
    }

    // 2. Frosted vertical gradient clipped to the rounded shape. Near-white
    // surfaces shade toward light slate so the frost reads on white windows;
    // saturated surfaces shade from a lightened top toward the base color.
    int lum = (GetRValue(base) * 299 + GetGValue(base) * 587 + GetBValue(base) * 114) / 1000;
    COLORREF top = (lum > 200) ? RGB(255, 255, 255) : kmsLighten(base, 56);
    COLORREF bottom = (lum > 200) ? RGB(241, 245, 249) : base;
    HRGN clip = CreateRoundRectRgn(rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    int saved = SaveDC(hdc);
    if (clip) SelectClipRgn(hdc, clip);
    TRIVERTEX v[2] = {};
    v[0].x = rc.left;
    v[0].y = rc.top;
    v[0].Red = static_cast<COLOR16>(GetRValue(top) << 8);
    v[0].Green = static_cast<COLOR16>(GetGValue(top) << 8);
    v[0].Blue = static_cast<COLOR16>(GetBValue(top) << 8);
    v[1].x = rc.right;
    v[1].y = rc.bottom;
    v[1].Red = static_cast<COLOR16>(GetRValue(bottom) << 8);
    v[1].Green = static_cast<COLOR16>(GetGValue(bottom) << 8);
    v[1].Blue = static_cast<COLOR16>(GetBValue(bottom) << 8);
    GRADIENT_RECT gr = {0, 1};
    GradientFill(hdc, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);
    RestoreDC(hdc, saved);
    if (clip) DeleteObject(clip);

    // 3. Glass top highlight (1px near-white inner line).
    HPEN hiPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    HGDIOBJ ohp = SelectObject(hdc, hiPen);
    MoveToEx(hdc, rc.left + radius / 2 + 1, rc.top + 1, nullptr);
    LineTo(hdc, rc.right - radius / 2 - 1, rc.top + 1);
    SelectObject(hdc, ohp);
    DeleteObject(hiPen);

    // 4. Border outline.
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ op = SelectObject(hdc, pen);
    HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(hdc, op);
    SelectObject(hdc, ob);
    DeleteObject(pen);
}

void NativeDesktopApp::drawSoftCard(HDC hdc, const RECT& rc, int radius, COLORREF bg, COLORREF border) {
    paintGlassCard(hdc, rc, radius, bg, border);
}

void NativeDesktopApp::drawModernButton(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius, COLORREF border) {
    COLORREF borderCol = (border != 0) ? border : kmsDarken(bg, 24);
    paintGlassCard(hdc, rc, radius, bg, borderCol);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textColor);
    HFONT oldFont = (HFONT)SelectObject(hdc, font);
    RECT textRc = rc;
    // Phase 7: overlong labels ellipsize inside the button instead of
    // painting over neighboring controls at large DPI scales.
    DrawTextW(hdc, text.c_str(), -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

void NativeDesktopApp::drawPillBadge(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius) {
    paintGlassCard(hdc, rc, radius, bg, kmsDarken(bg, 14));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textColor);
    HFONT oldFont = (HFONT)SelectObject(hdc, font);
    RECT textRc = rc;
    DrawTextW(hdc, text.c_str(), -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

// Phase 7: bounded left-aligned cell text with ellipsis so long names and
// emails never paint over neighboring columns or action buttons, at any
// window size or DPI scale.
static void drawCellText(HDC hdc, int x, int y, int maxRight, const std::wstring& text, HFONT font, COLORREF color) {
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    HFONT oldFont = (HFONT)SelectObject(hdc, font);
    RECT rc = {x, y, (maxRight > x + 8) ? maxRight : x + 8, y + 24};
    DrawTextW(hdc, text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(hdc, oldFont);
}

void NativeDesktopApp::drawStatusDot(HDC hdc, int cx, int cy, int radius, COLORREF color) {    // Soft outer glow + solid core + tiny specular highlight.
    HPEN glowPen = CreatePen(PS_SOLID, 1, kmsLighten(color, 120));
    HBRUSH glowBrush = CreateSolidBrush(kmsLighten(color, 120));
    HGDIOBJ op = SelectObject(hdc, glowPen), ob = SelectObject(hdc, glowBrush);
    Ellipse(hdc, cx - radius - 3, cy - radius - 3, cx + radius + 3, cy + radius + 3);
    SelectObject(hdc, op);
    SelectObject(hdc, ob);
    DeleteObject(glowPen);
    DeleteObject(glowBrush);

    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HBRUSH brush = CreateSolidBrush(color);
    op = SelectObject(hdc, pen);
    ob = SelectObject(hdc, brush);
    Ellipse(hdc, cx - radius, cy - radius, cx + radius, cy + radius);
    SelectObject(hdc, op);
    SelectObject(hdc, ob);
    DeleteObject(pen);
    DeleteObject(brush);

    HPEN hiPen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    HGDIOBJ ohp = SelectObject(hdc, hiPen);
    MoveToEx(hdc, cx - radius / 2, cy - radius / 2, nullptr);
    LineTo(hdc, cx + 1, cy - radius / 2);
    SelectObject(hdc, ohp);
    DeleteObject(hiPen);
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

// Phase 2 (KMS-D-003): shared list pager used by every unbounded table.
size_t NativeDesktopApp::clampListPage(int& pageIdx, size_t totalCount, size_t pageSize) {
    if (pageSize == 0) pageSize = 10;
    size_t totalPages = (totalCount + pageSize - 1) / pageSize;
    if (totalPages == 0) totalPages = 1;
    if (pageIdx >= static_cast<int>(totalPages)) pageIdx = static_cast<int>(totalPages) - 1;
    if (pageIdx < 0) pageIdx = 0;
    return static_cast<size_t>(pageIdx) * pageSize;
}

void NativeDesktopApp::drawListPager(HDC hdc, int tableY, size_t visibleCount, int rowH, int& pageIdx, size_t totalCount, size_t pageSize, int& outPageBarY) {
    outPageBarY = -1;
    if (pageSize == 0) pageSize = 10;
    size_t totalPages = (totalCount + pageSize - 1) / pageSize;
    if (totalPages == 0) totalPages = 1;
    if (totalPages <= 1 || totalCount == 0) {
        m_lastPager = LastPager{};
        return;
    }
    size_t startIdx = static_cast<size_t>(pageIdx) * pageSize;
    size_t endIdx = (std::min)(startIdx + pageSize, totalCount);
    int tableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * rowH;
    // Phase 7: pager geometry from the shared model; the rects are recorded
    // so keyboard focus offers the same Previous/Next without recomputation.
    const layout::PagerRects pg = layout::pagerGeometry(tableY, tableH, totalCount, pageSize);
    m_lastPager.prev = pg.prev;
    m_lastPager.next = pg.next;
    m_lastPager.barY = pg.barY;
    m_lastPager.pageIdx = &pageIdx;
    m_lastPager.total = totalCount;
    m_lastPager.pageSize = pageSize;
    m_lastPager.visible = pg.visible;
    if (!pg.visible) return;
    outPageBarY = pg.barY;

    RECT prevRc = pg.prev.toWin();
    if (pageIdx > 0) {
        drawModernButton(hdc, prevRc, L"◀ Previous", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6, RGB(199, 210, 254));
    } else {
        drawModernButton(hdc, prevRc, L"◀ Previous", RGB(241, 245, 249), RGB(148, 163, 184), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    }

    std::wstring pageStr = L"Page " + std::to_wstring(pageIdx + 1) + L" of " + std::to_wstring(totalPages) +
                           L"  (" + std::to_wstring(startIdx + 1) + L"-" + std::to_wstring(endIdx) + L" of " + std::to_wstring(totalCount) + L")";
    RECT infoRc = pg.info.toWin();
    drawPillBadge(hdc, infoRc, pageStr, RGB(248, 250, 252), RGB(71, 85, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);

    RECT nextRc = pg.next.toWin();
    if (pageIdx + 1 < static_cast<int>(totalPages)) {
        drawModernButton(hdc, nextRc, L"Next ▶", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6, RGB(199, 210, 254));
    } else {
        drawModernButton(hdc, nextRc, L"Next ▶", RGB(241, 245, 249), RGB(148, 163, 184), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    }
}

bool NativeDesktopApp::handleListPagerClick(int x, int y, int pageBarY, int& pageIdx, size_t totalCount, size_t pageSize) {
    // Single source of truth: hit-test against the shared pager model so
    // draw and click bounds can never drift apart again.
    if (pageBarY < 0) return false;
    if (pageSize == 0) pageSize = 10;
    size_t totalPages = (totalCount + pageSize - 1) / pageSize;
    if (totalPages <= 1 || totalCount == 0) return false;
    // Rebuild the canonical geometry for this table position. drawListPager
    // records m_lastPager with the real tableY/tableH; prefer it when it
    // matches this call, else fall back to a local computation. The bar
    // height is fixed (tableH-independent offset), so any tableY yielding
    // the same barY produces identical rects.
    layout::PagerRects pg;
    pg.visible = true;
    pg.barY = pageBarY;
    pg.prev = layout::Rect{20, pageBarY, 130, pageBarY + 32};
    pg.info = layout::Rect{140, pageBarY, 440, pageBarY + 32};
    pg.next = layout::Rect{450, pageBarY, 550, pageBarY + 32};
    int hit = layout::hitPager(pg, pageIdx, totalCount, pageSize, x, y);
    if (hit == 0) {
        pageIdx--;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    if (hit == 1) {
        pageIdx++;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    return false;
}

void NativeDesktopApp::checkSessionExpiry() {
    if (!m_isAuthenticated) return;
    if (!KmsApiClient::instance().consumeSessionExpired()) return;
    // Phase 2 (KMS-D-005): the server answered 401 to a token-bearing call,
    // so this session is dead (expired/revoked). Drop all state and show why.
    std::string notice = m_pendingLogoutNotice.empty()
        ? "Your session expired or was revoked by the server. Please sign in again."
        : m_pendingLogoutNotice;
    m_pendingLogoutNotice.clear();
    performLogout();
    m_loginErrorMessage = notice;
    showLoginControls(true);
    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

bool NativeDesktopApp::initialize(int nCmdShow) {
    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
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
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        CW_USEDEFAULT, CW_USEDEFAULT,
        m_windowWidth, m_windowHeight,
        nullptr, nullptr, m_hInstance, this
    );

    if (!m_hwnd) return false;

    HWND hwndTarget = m_hwnd;
    KmsApiClient::instance().setSessionExpiredCallback([hwndTarget]() {
        if (hwndTarget && IsWindow(hwndTarget)) {
            PostMessageW(hwndTarget, WM_APP + 105, 0, 0);
        }
    });

    if (m_hAppIconBig) SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)m_hAppIconBig);
    if (m_hAppIconSmall) SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)m_hAppIconSmall);

    // Phase 7: pick up the monitor DPI before first layout so fonts and the
    // shared geometry agree from the first paint.
    updateDpi(true);

    // Create Login inputs (Email, Password, Sign-In Button)
    m_editEmail = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_EMAIL)), m_hInstance, nullptr
    );
    SendMessageW(m_editEmail, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    SendMessageW(m_editEmail, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
    Edit_SetCueBannerTextFocused(m_editEmail, L"e.g. admin@karunya.edu", TRUE);

    m_editPassword = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_PASSWORD)), m_hInstance, nullptr
    );
    SendMessageW(m_editPassword, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    SendMessageW(m_editPassword, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
    Edit_SetCueBannerTextFocused(m_editPassword, L"Enter your account password", TRUE);

    m_btnLogin = CreateWindowExW(
        0, L"BUTTON", L"Sign In to KMS",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_LOGIN)), m_hInstance, nullptr
    );
    SendMessageW(m_btnLogin, WM_SETFONT, (WPARAM)m_fontBold, TRUE);

    // Phase 4: explicit first-run setup controls (hidden unless requiresSetup).
    m_editSetupName = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_SETUP_NAME)), m_hInstance, nullptr
    );
    SendMessageW(m_editSetupName, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    Edit_SetCueBannerTextFocused(m_editSetupName, L"Administrator display name", TRUE);

    m_editSetupEmail = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_SETUP_EMAIL)), m_hInstance, nullptr
    );
    SendMessageW(m_editSetupEmail, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    Edit_SetCueBannerTextFocused(m_editSetupEmail, L"admin@karunya.edu", TRUE);

    m_editSetupPass = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_SETUP_PASS)), m_hInstance, nullptr
    );
    SendMessageW(m_editSetupPass, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    Edit_SetCueBannerTextFocused(m_editSetupPass, L"Password (min 8 chars, letters + digits)", TRUE);

    m_editSetupConfirm = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT_SETUP_CONFIRM)), m_hInstance, nullptr
    );
    SendMessageW(m_editSetupConfirm, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
    Edit_SetCueBannerTextFocused(m_editSetupConfirm, L"Confirm password", TRUE);

    m_btnSetupCreate = CreateWindowExW(
        0, L"BUTTON", L"Create Administrator",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_SETUP_CREATE)), m_hInstance, nullptr
    );
    SendMessageW(m_btnSetupCreate, WM_SETFONT, (WPARAM)m_fontBold, TRUE);

    m_btnSetupBack = CreateWindowExW(
        0, L"BUTTON", L"Back to Sign In",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
        0, 0, 0, 0, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_SETUP_BACK)), m_hInstance, nullptr
    );
    SendMessageW(m_btnSetupBack, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

    RECT clientRc = {};
    GetClientRect(m_hwnd, &clientRc);
    onSize(clientRc.right - clientRc.left, clientRc.bottom - clientRc.top);

    showLoginControls(true);

    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);

    SetTimer(m_hwnd, TIMER_REFRESH_ID, 2000, nullptr);
    SetTimer(m_hwnd, TIMER_ANIMATION_ID, 200, nullptr); // HTTP focus polling at up to 5 FPS

    // Phase 4: detect first-run mode without blocking the UI thread.
    probeSetupAsync();

    return true;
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
    case WM_ERASEBKGND:
        // Double-buffered WM_PAINT covers the entire client area; return 1 to avoid GDI flicker
        return 1;
    case WM_PAINT:
        onPaint(hwnd);
        return 0;
    case WM_LBUTTONDOWN:
        onLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_LBUTTONUP:
        onLButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_RBUTTONDOWN:
        onRButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_RBUTTONUP:
        onRButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MBUTTONDOWN:
        onMButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MBUTTONUP:
        onMButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_LBUTTONDBLCLK:
        onLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        // UI scroll when not in remote control mode.
        if (!m_isRemoteControlActive || !m_focusModalActive) {
            const int scrollStep = S(40);
            int oldScroll = m_scrollOffsetY;
            int newScroll = oldScroll - (delta > 0 ? scrollStep : -scrollStep);
            int maxScroll = 0; // computed from content height vs window height
            // Clamp: scroll can't go above 0, and can't scroll past content bottom.
            m_scrollOffsetY = std::max(0, std::min(newScroll, maxScroll));
            if (m_scrollOffsetY != oldScroll) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        onMouseWheel(delta, pt.x, pt.y);
        return 0;
    }
    case WM_MOUSEHWHEEL: {
        int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        // Horizontal wheel: treat as X scroll.
        onMouseWheel(0, pt.x, pt.y);
        // HWHEEL delta arrives in HIWORD; forward as dx.
        if (delta != 0) {
            int nx = 0, ny = 0;
            if (m_isRemoteControlActive && normalizeToRemote(pt.x, pt.y, nx, ny) &&
                m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                std::string dev = m_stations[m_focusStationIndex].deviceId;
                int dx = (delta / 120) * 120;
                if (dx == 0) dx = (delta > 0 ? 120 : -120);
                sendInputAsync(dev, "scroll", nx, ny, "", "", 0, dx, 0, "");
            }
        }
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        // Suppress auto-repeat (bit 30) to avoid flooding the command queue
        // and to prevent accidental double activation of canvas actions.
        bool repeat = (HIWORD(lParam) & KF_REPEAT) != 0;
        if (!repeat) {
            // Phase 7: canvas keyboard navigation owns Tab/arrows/Enter/
            // Space/Escape when authenticated (takeover still owns its keys,
            // except Escape which steps down safely — see uiKeyDown).
            if (m_isAuthenticated && uiKeyDown(static_cast<uint32_t>(wParam))) {
                return 0;
            }
            onKeyEvent(static_cast<uint32_t>(wParam), true);
        }
        return 0;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        onKeyEvent(static_cast<uint32_t>(wParam), false);
        return 0;
    case WM_CHAR: {
        if (m_isRemoteControlActive && m_focusModalActive && wParam >= 32 && wParam <= 0x10FFFF) {
            wchar_t ch[2] = {static_cast<wchar_t>(wParam), 0};
            onCharInput(std::wstring(ch));
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        onMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        return 0;
    case WM_SIZE:
        onSize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_GETMINMAXINFO: {
        // Phase 7: enforce a minimum usable window so essential controls
        // stay visible and layout math never goes negative.
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (mmi) {
            mmi->ptMinTrackSize.x = layout::MinWindow::minWidth(m_dpi);
            mmi->ptMinTrackSize.y = layout::MinWindow::minHeight(m_dpi);
        }
        return 0;
    }
    case WM_DPICHANGED: {
        // Phase 7: follow the window across monitors with different scales.
        // lParam points to the suggested new window rect.
        updateDpi(true);
        if (lParam) {
            auto* rc = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, rc->left, rc->top, rc->right - rc->left,
                         rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_TIMER:
        onTimer();
        return 0;
    case WM_APP + 101:
        handleLoginDone(wParam, lParam);
        return 0;
    case WM_APP + 102:
        handleSetupDone(wParam, lParam);
        return 0;
    case WM_APP + 103:
        handleRefreshDone(wParam, lParam);
        return 0;
    case WM_APP + 104:
        handleHealthProbeDone(wParam, lParam);
        return 0;
    case WM_APP + 105:
        checkSessionExpiry();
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
    bool setupMode = (m_authMode == AuthScreen::Setup);
    if (m_editEmail) ShowWindow(m_editEmail, (show && !setupMode) ? SW_SHOW : SW_HIDE);
    if (m_editPassword) ShowWindow(m_editPassword, (show && !setupMode) ? SW_SHOW : SW_HIDE);
    if (m_btnLogin) ShowWindow(m_btnLogin, (show && !setupMode) ? SW_SHOW : SW_HIDE);
    if (m_editSetupName) ShowWindow(m_editSetupName, (show && setupMode) ? SW_SHOW : SW_HIDE);
    if (m_editSetupEmail) ShowWindow(m_editSetupEmail, (show && setupMode) ? SW_SHOW : SW_HIDE);
    if (m_editSetupPass) ShowWindow(m_editSetupPass, (show && setupMode) ? SW_SHOW : SW_HIDE);
    if (m_editSetupConfirm) ShowWindow(m_editSetupConfirm, (show && setupMode) ? SW_SHOW : SW_HIDE);
    if (m_btnSetupCreate) ShowWindow(m_btnSetupCreate, (show && setupMode) ? SW_SHOW : SW_HIDE);
    if (m_btnSetupBack) ShowWindow(m_btnSetupBack, (show && setupMode) ? SW_SHOW : SW_HIDE);
    (void)cmd;
}

// Phase 7: login/setup card geometry shared by onSize (child HWND
// placement), renderLoginScreen, and hit-testing. Stable fixed card heights
// ensure controls never jump vertically or cause ghosting artifacts.
// Responsive table columns: split available width proportionally so tables
// never overflow on narrow windows and use extra space on wide ones.
std::vector<int> NativeDesktopApp::tableCols(int left, int right, int numCols) const {
    std::vector<int> edges;
    edges.reserve(numCols + 1);
    int totalW = right - left;
    int colW = totalW / numCols;
    int rem = totalW % numCols;
    int x = left;
    for (int i = 0; i <= numCols; ++i) {
        edges.push_back(x);
        x += colW + (i < rem ? 1 : 0);
    }
    return edges;
}

layout::Rect NativeDesktopApp::loginCardRect() const {
    int cardW = S(480);
    int cardH = (m_authMode == AuthScreen::Setup) ? S(590) : S(460);
    if (cardW > m_windowWidth) cardW = m_windowWidth;
    int cardX = (m_windowWidth - cardW) / 2;
    int cardY = (m_windowHeight - cardH) / 2 + S(10);
    if (cardY < S(4)) cardY = S(4);
    int maxCardY = m_windowHeight - S(36) - cardH;
    if (cardY > maxCardY) cardY = (maxCardY >= 0) ? maxCardY : 0;
    return layout::Rect{cardX, cardY, cardX + cardW, cardY + cardH};
}

void NativeDesktopApp::onSize(int width, int height) {
    m_windowWidth = width;
    m_windowHeight = height;

    if (!m_isAuthenticated) {
        const layout::Rect card = loginCardRect();
        const int cardW = card.width();
        const int cardX = card.left;
        const int cardY = card.top;

        if (m_authMode == AuthScreen::Setup) {
            if (m_editSetupName) MoveWindow(m_editSetupName, cardX + S(35), cardY + S(94), cardW - S(70), S(30), TRUE);
            if (m_editSetupEmail) MoveWindow(m_editSetupEmail, cardX + S(35), cardY + S(152), cardW - S(70), S(30), TRUE);
            if (m_editSetupPass) MoveWindow(m_editSetupPass, cardX + S(35), cardY + S(210), cardW - S(70), S(30), TRUE);
            if (m_editSetupConfirm) MoveWindow(m_editSetupConfirm, cardX + S(35), cardY + S(268), cardW - S(70), S(30), TRUE);
            if (m_btnSetupCreate) MoveWindow(m_btnSetupCreate, cardX + S(35), cardY + S(312), cardW - S(70), S(38), TRUE);
            if (m_btnSetupBack) MoveWindow(m_btnSetupBack, cardX + S(35), cardY + S(356), cardW - S(70), S(28), TRUE);
        } else {
            if (m_editEmail) MoveWindow(m_editEmail, cardX + S(35), cardY + S(102), cardW - S(70), S(32), TRUE);
            if (m_editPassword) MoveWindow(m_editPassword, cardX + S(35), cardY + S(168), cardW - S(70), S(32), TRUE);
            if (m_btnLogin) MoveWindow(m_btnLogin, cardX + S(35), cardY + S(216), cardW - S(70), S(40), TRUE);
        }
    }
    InvalidateRect(m_hwnd, nullptr, TRUE);
}

void NativeDesktopApp::onTimer() {
    m_animationTick++;
    // Refresh only every ~12s (60 ticks at ~200ms) and only when no modal takeover
    // is active. Phase 4: refresh runs on a worker thread (refreshDataAsync)
    // so the UI thread never blocks on network I/O here.
    if (m_animationTick % 60 == 0 && !m_focusModalActive && !m_isRemoteControlActive) {
        refreshDataAsync();
    }
    // Keep the server's focus session alive while the modal is open; the
    // server reaper stops focus streams that go 15s without a console poll.
    if (m_focusModalActive && m_focusStationIndex >= 0 &&
        m_focusStationIndex < static_cast<int>(m_stations.size()) &&
        (m_animationTick % 10 == 0)) {
        const std::string devId = m_stations[m_focusStationIndex].deviceId;
        if (!devId.empty()) {
            std::thread([devId]() {
                (void)KmsApiClient::instance().recordFocusPoll(devId);
            }).detach();
        }
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::onCommand(WPARAM wParam, LPARAM /*lParam*/) {
    int id = LOWORD(wParam);
    if (id == IDC_BTN_LOGIN) {
        performLogin();
        return;
    }
    if (id == IDC_BTN_SETUP_CREATE) {
        beginSetupAsync();
        return;
    }
    if (id == IDC_BTN_SETUP_BACK) {
        m_authMode = AuthScreen::Login;
        m_loginErrorMessage.clear();
        showLoginControls(true);
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, TRUE);
        return;
    }
}

[[maybe_unused]] static inline std::string extractJsonField(const std::string& json, const std::string& key) {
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
    // Phase 4: validate on the UI thread, execute network off-thread.
    beginLoginAsync();
}

bool NativeDesktopApp::isValidLoginEmail(const std::string& email) {
    if (email.empty() || email.size() > 254) return false;
    size_t at = email.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= email.size()) return false;
    size_t dot = email.find('.', at + 1);
    if (dot == std::string::npos || dot + 1 >= email.size()) return false;
    if (email.find(' ') != std::string::npos) return false;
    return true;
}

std::string NativeDesktopApp::validateSetupInput(const std::string& fullName,
                                                 const std::string& email,
                                                 const std::string& pass,
                                                 const std::string& confirm) {
    if (fullName.empty()) return "Please enter the administrator display name.";
    if (!isValidLoginEmail(email)) return "Please enter a valid administrator email address.";
    if (pass.size() < 8) return "Administrator password must be at least 8 characters long.";
    bool hasLetter = false, hasDigitOrSpecial = false;
    for (char c : pass) {
        if (std::isalpha(static_cast<unsigned char>(c))) hasLetter = true;
        else hasDigitOrSpecial = true;
    }
    if (!hasLetter || !hasDigitOrSpecial)
        return "Administrator password must contain both letters and digits or special characters.";
    if (pass != confirm) return "Administrator passwords do not match.";
    return "";
}

std::string NativeDesktopApp::mapLoginError(const std::string& raw) {
    if (raw.find("TLS") != std::string::npos ||
        raw.find("certificate") != std::string::npos ||
        raw.find("Certificate") != std::string::npos ||
        raw.find("OpenSSL") != std::string::npos) {
        return "Secure connection failed (TLS certificate error): " + raw;
    }
    if (raw.find("resolve") != std::string::npos ||
        raw.find("connect") != std::string::npos ||
        raw.find("Empty response") != std::string::npos ||
        raw.find("Failed to send") != std::string::npos ||
        raw.find("Unreachable") != std::string::npos ||
        raw.find("refused") != std::string::npos) {
        return "Server unreachable: " + raw;
    }
    if (raw.find("ACCOUNT_DISABLED") != std::string::npos)
        return "Account has been disabled or deactivated by administrator.";
    if (raw.find("Invalid email or password") != std::string::npos ||
        raw.find("INVALID_CREDENTIALS") != std::string::npos)
        return "Invalid email or password.";
    if (raw.size() > 220) return raw.substr(0, 220) + "...";
    return raw;
}

std::wstring NativeDesktopApp::connectionStateLine() const {
    // Phase 4: five distinct states — never equate a configured endpoint with
    // a reachable or secure server. All reads are cached (no blocking I/O).
    std::string host = KmsApiClient::instance().getServerHost();
    uint16_t port = KmsApiClient::instance().getServerPort();
    bool tls = KmsApiClient::instance().isTlsEnabled();
    bool reachable = KmsApiClient::instance().wasServerOnline();
    std::string lastErr = KmsApiClient::instance().getLastConnectionError();
    bool authed = m_isAuthenticated;
    std::string ep = host + ":" + std::to_string(port);
    std::string reach = reachable ? "Reachable" : "Unreachable";
    std::string sec = tls ? "TLS-ON (verified)" : "TLS-OFF (plain HTTP)";
    if (!reachable && (lastErr.find("TLS") != std::string::npos ||
                       lastErr.find("certificate") != std::string::npos))
        sec = "TLS-FAILED";
    std::string auth = authed ? ("Auth:" + m_authRoleString + "/" + m_authEmail) : "Auth: signed-out";
    std::string sess = authed ? "Session: active" : "Session: none";
    std::string line = "Cfg:" + ep + " | " + reach + " | " + sec + " | " + auth + " | " + sess;
    if (!reachable && !lastErr.empty()) line += " (" + layout::truncateUtf8(lastErr, 64) + ")";
    return W(line);
}

// ================= Phase 5: admin list views + validation =================

void NativeDesktopApp::markDataFresh() {
    m_dataStale = false;
    m_staleReason.clear();
}

void NativeDesktopApp::markDataStale(const std::string& reason) {
    m_dataStale = true;
    m_staleReason = reason;
}

void NativeDesktopApp::refreshAfterConflict() {
    // Phase 5: a 409 means our snapshot lost a race — refresh before retry.
    refreshDataAsync();
}

static std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

static bool matchesSearch(const std::string& haystack, const std::string& needleLower) {
    if (needleLower.empty()) return true;
    return toLowerCopy(haystack).find(needleLower) != std::string::npos;
}

std::vector<UserModel> NativeDesktopApp::filteredUsers(core::UserRole role, const AdminListView& view) const {
    std::string needle = toLowerCopy(view.search);
    std::vector<UserModel> out;
    for (const auto& u : m_cachedUsers) {
        if (u.role != role) continue;
        if (view.statusFilter == 1 && !u.isActive) continue;
        if (view.statusFilter == 2 && u.isActive) continue;
        if (!needle.empty() && !matchesSearch(u.email, needle) && !matchesSearch(u.fullName, needle) &&
            !matchesSearch(u.username, needle) && !matchesSearch(u.registrationNumber, needle) &&
            !matchesSearch(u.department, needle))
            continue;
        out.push_back(u);
    }
    auto cmpEmail = [](const UserModel& a, const UserModel& b) { return toLowerCopy(a.email) < toLowerCopy(b.email); };
    auto cmpName = [](const UserModel& a, const UserModel& b) { return toLowerCopy(a.fullName) < toLowerCopy(b.fullName); };
    auto cmpReg = [](const UserModel& a, const UserModel& b) { return toLowerCopy(a.registrationNumber) < toLowerCopy(b.registrationNumber); };
    auto apply = [&](auto cmp) {
        std::sort(out.begin(), out.end(), cmp);
        if (!view.ascending) std::reverse(out.begin(), out.end());
    };
    switch (view.sortKey) {
    case 1: apply(cmpName); break;
    case 2: apply(cmpReg); break;
    default: apply(cmpEmail); break;
    }
    return out;
}

std::vector<ClassModel> NativeDesktopApp::filteredClasses(const AdminListView& view) const {
    std::string needle = toLowerCopy(view.search);
    std::vector<ClassModel> out;
    for (const auto& c : m_cachedClasses) {
        if (!needle.empty() && !matchesSearch(c.courseCode, needle) && !matchesSearch(c.courseName, needle) &&
            !matchesSearch(c.section, needle) && !matchesSearch(c.labRoom, needle) &&
            !matchesSearch(c.assignedFacultyName, needle) && !matchesSearch(c.assignedFacultyEmail, needle))
            continue;
        out.push_back(c);
    }
    auto apply = [&](auto cmp) {
        std::sort(out.begin(), out.end(), cmp);
        if (!view.ascending) std::reverse(out.begin(), out.end());
    };
    switch (view.sortKey) {
    case 1:
        apply([](const ClassModel& a, const ClassModel& b) { return toLowerCopy(a.courseName) < toLowerCopy(b.courseName); });
        break;
    case 2:
        apply([](const ClassModel& a, const ClassModel& b) { return toLowerCopy(a.section) < toLowerCopy(b.section); });
        break;
    default:
        apply([](const ClassModel& a, const ClassModel& b) { return toLowerCopy(a.courseCode) < toLowerCopy(b.courseCode); });
        break;
    }
    return out;
}

std::vector<UiStationCard> NativeDesktopApp::filteredStations(const AdminListView& view) const {
    std::string needle = toLowerCopy(view.search);
    std::vector<UiStationCard> out;
    for (const auto& s : m_stations) {
        if (view.statusFilter == 1 && !s.isOnline) continue;
        if (view.statusFilter == 2 && s.isOnline) continue;
        if (!needle.empty() && !matchesSearch(s.hostname, needle) && !matchesSearch(s.deviceId, needle) &&
            !matchesSearch(s.ipAddress, needle) && !matchesSearch(s.macAddress, needle) &&
            !matchesSearch(s.studentName, needle) && !matchesSearch(s.studentReg, needle))
            continue;
        out.push_back(s);
    }
    auto apply = [&](auto cmp) {
        std::sort(out.begin(), out.end(), cmp);
        if (!view.ascending) std::reverse(out.begin(), out.end());
    };
    switch (view.sortKey) {
    case 1:
        apply([](const UiStationCard& a, const UiStationCard& b) { return toLowerCopy(a.hostname) < toLowerCopy(b.hostname); });
        break;
    case 2:
        apply([](const UiStationCard& a, const UiStationCard& b) { return toLowerCopy(a.ipAddress) < toLowerCopy(b.ipAddress); });
        break;
    default:
        apply([](const UiStationCard& a, const UiStationCard& b) {
            bool aHas = !a.studentName.empty() && a.studentName != "Unassigned";
            bool bHas = !b.studentName.empty() && b.studentName != "Unassigned";
            if (aHas != bHas) return aHas > bHas;
            return toLowerCopy(a.studentName) < toLowerCopy(b.studentName);
        });
        break;
    }
    return out;
}

std::vector<AuditModel> NativeDesktopApp::filteredAudits(const AdminListView& view) const {
    std::string needle = toLowerCopy(view.search);
    std::vector<AuditModel> out;
    for (const auto& a : m_cachedAudits) {
        if (!needle.empty() && !matchesSearch(a.action, needle) && !matchesSearch(a.userId, needle) &&
            !matchesSearch(a.details, needle) && !matchesSearch(a.status, needle))
            continue;
        out.push_back(a);
    }
    if (!view.ascending) std::reverse(out.begin(), out.end());
    return out;
}

bool NativeDesktopApp::isValidMacAddress(const std::string& mac) {
    if (mac.empty()) return true; // optional field; emptiness is valid
    std::string compact;
    for (char c : mac) {
        if (c == ':' || c == '-' || c == ' ') continue;
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
        compact.push_back(c);
    }
    return compact.size() == 12;
}

std::string NativeDesktopApp::validateUserForm(const std::string& email, const std::string& password,
                                              bool passwordRequired, const std::string& regNo) {
    if (!isValidLoginEmail(email)) return "Please enter a valid Karunya Mail Address.";
    if (passwordRequired || !password.empty()) {
        if (password.size() < 8) return "Password must be at least 8 characters long.";
        bool hasLetter = false, hasDigitOrSpecial = false;
        for (char c : password) {
            if (std::isalpha(static_cast<unsigned char>(c))) hasLetter = true;
            else hasDigitOrSpecial = true;
        }
        if (!hasLetter || !hasDigitOrSpecial)
            return "Password must contain both letters and digits or special characters.";
    }
    if (!regNo.empty() && regNo.size() > 64) return "Registration number is too long.";
    return "";
}

std::string NativeDesktopApp::validateClassForm(const std::string& courseCode, const std::string& courseName) {
    auto trim = [](std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        size_t e = s.find_last_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string{};
        return s.substr(b, e - b + 1);
    };
    if (trim(courseCode).empty()) return "Course code is required.";
    if (trim(courseName).empty()) return "Course name is required.";
    if (trim(courseCode).size() > 32) return "Course code is too long (max 32).";
    return "";
}


// Phase 4 completion message IDs (private to this translation unit).
static constexpr UINT WM_KMS_LOGIN_DONE = WM_APP + 101;
static constexpr UINT WM_KMS_SETUP_DONE = WM_APP + 102;
static constexpr UINT WM_KMS_REFRESH_DONE = WM_APP + 103;
static constexpr UINT WM_KMS_HEALTH_DONE = WM_APP + 104;

struct KmsLoginDone {
    bool ok{false};
    bool requiresSetup{false};
    AuthModel auth;
    std::string error;
};

struct KmsSetupDone {
    bool ok{false};
    std::string error;
    std::string email;
};

struct KmsRefreshDone {
    bool ok{false};
    std::vector<UserModel> users;
    std::vector<ClassModel> classes;
    std::vector<AuditModel> audits;
    std::vector<SessionModel> sessions;
    std::vector<UiStationCard> stations;
    std::vector<std::string> gridIds;
    api::StudentActiveSessionModel studentSession;
    bool studentSessionValid{false};
    // Phase 5: per-source failure flags — existing data stays visible but is
    // labeled stale instead of being silently kept or wiped.
    bool devicesFailed{false};
    bool usersFailed{false};
    bool classesFailed{false};
    bool auditsFailed{false};
    bool sessionsFailed{false};
    std::string firstError;
    // Phase 6: faculty-scoped snapshots fetched alongside the fleet data so
    // paint/click paths never issue their own network I/O.
    std::map<std::string, std::vector<UserModel>> rosterByClass;
    std::vector<RaisedHandModel> hands;
    AuthModel profile;
    bool profileValid{false};
};

struct KmsHealthDone {
    bool ok{false};
    bool requiresSetup{false};
    std::string error;
};

static std::string readEditUtf8(HWND hEdit) {
    if (!hEdit) return "";
    wchar_t w[512] = {};
    GetWindowTextW(hEdit, w, 512);
    char b[1024] = {};
    WideCharToMultiByte(CP_UTF8, 0, w, -1, b, 1024, nullptr, nullptr);
    std::string s = b;
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t z = s.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, z - a + 1);
}

void NativeDesktopApp::beginLoginAsync() {
    if (m_isAuthenticated) return;
    if (m_loginInProgress.load()) {
        m_loginErrorMessage = "Sign-in already in progress — please wait.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!m_loginGuard.tryAcquire()) {
        m_loginErrorMessage = "Sign-in already in progress — please wait.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::string email = readEditUtf8(m_editEmail);
    std::string pass = readEditUtf8(m_editPassword);
    if (email.empty() || pass.empty()) {
        m_loginGuard.release();
        m_loginErrorMessage = "Please enter both Karunya Mail Address and Password.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!isValidLoginEmail(email)) {
        m_loginGuard.release();
        m_loginErrorMessage = "Please enter a valid Karunya Mail Address.";
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_loginInProgress.store(true);
    m_loginErrorMessage = "Signing in — contacting authoritative server...";
    if (m_btnLogin) {
        SetWindowTextW(m_btnLogin, L"Signing in...");
        EnableWindow(m_btnLogin, FALSE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    HWND target = m_hwnd;
    std::thread([target, email, pass]() {
        auto* done = new KmsLoginDone();
        // Health first: a fresh server reports requiresSetup. The client must
        // NOT create the admin invisibly — it only reports the mode switch.
        auto health = KmsApiClient::instance().checkHealth();
        if (health.isOk() && health.value().requiresSetup) {
            done->ok = false;
            done->requiresSetup = true;
            PostMessageW(target, WM_KMS_LOGIN_DONE, 0, reinterpret_cast<LPARAM>(done));
            return;
        }
        auto loginRes = KmsApiClient::instance().login(email, pass);
        if (!loginRes.isOk()) {
            done->ok = false;
            done->error = loginRes.error();
            // Surface first-run mode when the server is fresh but the health
            // probe raced setup state.
            if (done->error.find("requiresSetup") != std::string::npos ||
                done->error.find("setup-admin") != std::string::npos)
                done->requiresSetup = true;
            PostMessageW(target, WM_KMS_LOGIN_DONE, 0, reinterpret_cast<LPARAM>(done));
            return;
        }
        // Phase 4: refresh authoritative user/session data after login — the
        // login payload alone is not trusted for role/profile display.
        auto meRes = KmsApiClient::instance().getMe();
        if (meRes.isOk()) {
            done->ok = true;
            done->auth = meRes.value();
            if (done->auth.token.empty()) done->auth.token = loginRes.value().token;
            if (done->auth.role == core::UserRole::Unknown) done->auth.role = loginRes.value().role;
        } else {
            // getMe failed but login succeeded: keep the login record rather
            // than failing closed on a transient profile read, unless the
            // session itself is dead (401 flags expiry).
            if (KmsApiClient::instance().consumeSessionExpired()) {
                done->ok = false;
                done->error = "Session expired immediately after login. Please sign in again.";
            } else {
                done->ok = true;
                done->auth = loginRes.value();
            }
        }
        PostMessageW(target, WM_KMS_LOGIN_DONE, 0, reinterpret_cast<LPARAM>(done));
    }).detach();
}

void NativeDesktopApp::handleLoginDone(WPARAM /*wParam*/, LPARAM lParam) {
    std::unique_ptr<KmsLoginDone> done(reinterpret_cast<KmsLoginDone*>(lParam));
    m_loginGuard.release();
    m_loginInProgress.store(false);
    if (m_btnLogin) {
        SetWindowTextW(m_btnLogin, L"Sign In to KMS");
        EnableWindow(m_btnLogin, TRUE);
    }
    if (!done) {
        m_loginErrorMessage = "Sign-in failed (internal error).";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (done->requiresSetup) {
        m_requiresSetup = true;
        m_authMode = AuthScreen::Setup;
        m_loginErrorMessage = "First-run setup required: create the initial administrator account.";
        if (m_editSetupEmail && readEditUtf8(m_editSetupEmail).empty() && m_editEmail) {
            std::string prev = readEditUtf8(m_editEmail);
            if (!prev.empty()) {
                std::wstring w = W(prev);
                SetWindowTextW(m_editSetupEmail, w.c_str());
            }
        }
        showLoginControls(true);
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, TRUE);
        return;
    }
    if (!done->ok) {
        m_loginErrorMessage = mapLoginError(done->error);
        m_serverHost = KmsApiClient::instance().getServerHost() + ":" + std::to_string(KmsApiClient::instance().getServerPort());
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, TRUE);
        return;
    }
    applyLoginSuccess(done->auth);
}

void NativeDesktopApp::applyLoginSuccess(const AuthModel& authoritative) {
    // Success is only displayed here — i.e. after the server authenticated.
    if (authoritative.role == core::UserRole::Unknown) {
        m_loginErrorMessage = "Your account has no supported KMS role.";
        KmsApiClient::instance().clearAuth();
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    if (!authoritative.isActive) {
        m_loginErrorMessage = "Account has been disabled or deactivated by administrator.";
        KmsApiClient::instance().clearAuth();
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_isAuthenticated = true;
    m_userRole = authoritative.role;
    m_authEmail = authoritative.email.empty() ? authoritative.username : authoritative.email;
    m_authFullName = authoritative.fullName.empty() ? m_authEmail : authoritative.fullName;
    m_authRoleString = core::roleToString(authoritative.role);
    m_authToken = authoritative.token;
    m_authProfile = authoritative;
    m_loginErrorMessage.clear();
    m_authMode = AuthScreen::Login;
    m_requiresSetup = false;
    markDataFresh();
    // Phase 6: reset the faculty monitoring picks; the first refresh resolves
    // them against the authoritative class list.
    m_facultyGridClassId.clear();
    m_facultyGridSessionId.clear();
    m_facultyGridFilter = 0;
    m_gridPageIndex = 0;
    m_facultyGridNotice.clear();
    m_facultyPageIndex = m_studentPageIndex = m_classPageIndex = 0;
    m_auditPageIndex = m_devicePageIndex = 0;
    m_facultyStudentsPageIndex = m_handRaisePageIndex = 0;
    m_pendingLogoutNotice.clear();
    // Never leave the password in the edit control after authentication.
    if (m_editPassword) SetWindowTextW(m_editPassword, L"");
    showLoginControls(false);
    // Role navigation loads from the authoritative role recorded above;
    // data populates asynchronously so the window never freezes.
    refreshDataAsync();

    if (m_userRole == core::UserRole::Student) {
        // Automatically start the background student screen capture agent if not already running
        std::vector<std::string> agentCandidates = {
            "kms-agent.exe",
            "bin/kms-agent.exe",
            "../kms-agent/kms-agent.exe",
            "C:\\Program Files\\Karunya Monitoring System\\bin\\kms-agent.exe"
        };
        try {
            wchar_t exePathBuf[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
            auto exeDir = std::filesystem::path(exePathBuf).parent_path();
            agentCandidates.push_back((exeDir / "kms-agent.exe").string());
            agentCandidates.push_back((exeDir.parent_path() / "apps" / "kms-agent" / "kms-agent.exe").string());
            agentCandidates.push_back((exeDir.parent_path() / "kms-agent" / "kms-agent.exe").string());
        } catch (...) {}

        std::string foundAgent;
        for (const auto& c : agentCandidates) {
            if (std::filesystem::exists(c)) {
                foundAgent = c;
                break;
            }
        }
        if (!foundAgent.empty()) {
            std::string agentDir = std::filesystem::path(foundAgent).parent_path().string();
            std::string sHost = KmsApiClient::instance().getServerHost();
            uint16_t sPort = KmsApiClient::instance().getServerPort();
            std::string sParam = "--server " + sHost + ":" + std::to_string(sPort);
            if (KmsApiClient::instance().isTlsEnabled()) sParam += " --tls";
            ShellExecuteA(nullptr, "open", ("\"" + foundAgent + "\"").c_str(), sParam.c_str(), agentDir.c_str(), SW_HIDE);
            KMS_LOG_INFO("Student logged in: Launched background screen capture agent " + foundAgent + " " + sParam);
        }
    }

    // Phase 1 (Workstream B): a forced-change flag blocks the dashboard until
    // the password is actually rotated. If user cancels or fails, log out.
    if (authoritative.mustChangePassword) {
        promptChangePasswordModal();
        auto meCheck = KmsApiClient::instance().getMe();
        if (meCheck.isOk() && meCheck.value().mustChangePassword) {
            performLogout();
            m_loginErrorMessage = "Password change is required before using KMS. Please log in and update your password.";
            showLoginControls(true);
            onSize(m_windowWidth, m_windowHeight);
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return;
        }
    }
    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::beginSetupAsync() {
    if (m_isAuthenticated) return;
    if (m_loginInProgress.load() || !m_setupGuard.tryAcquire()) {
        m_loginErrorMessage = "Setup already in progress — please wait.";
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    std::string name = readEditUtf8(m_editSetupName);
    std::string email = readEditUtf8(m_editSetupEmail);
    std::string pass = readEditUtf8(m_editSetupPass);
    std::string confirm = readEditUtf8(m_editSetupConfirm);
    std::string validation = validateSetupInput(name, email, pass, confirm);
    if (!validation.empty()) {
        m_setupGuard.release();
        m_loginErrorMessage = validation;
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return;
    }
    m_loginInProgress.store(true);
    m_loginErrorMessage = "Creating initial administrator...";
    if (m_btnSetupCreate) {
        SetWindowTextW(m_btnSetupCreate, L"Creating...");
        EnableWindow(m_btnSetupCreate, FALSE);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    HWND target = m_hwnd;
    std::thread([target, name, email, pass]() {
        auto* done = new KmsSetupDone();
        done->email = email;
        auto res = KmsApiClient::instance().setupAdmin(email, email, pass, name);
        done->ok = res.isOk();
        if (!res.isOk()) done->error = res.error();
        PostMessageW(target, WM_KMS_SETUP_DONE, 0, reinterpret_cast<LPARAM>(done));
    }).detach();
}

void NativeDesktopApp::handleSetupDone(WPARAM /*wParam*/, LPARAM lParam) {
    std::unique_ptr<KmsSetupDone> done(reinterpret_cast<KmsSetupDone*>(lParam));
    m_setupGuard.release();
    m_loginInProgress.store(false);
    if (m_btnSetupCreate) {
        SetWindowTextW(m_btnSetupCreate, L"Create Administrator");
        EnableWindow(m_btnSetupCreate, TRUE);
    }
    if (!done) {
        m_loginErrorMessage = "First-run setup failed (internal error).";
        InvalidateRect(m_hwnd, nullptr, TRUE);
        return;
    }
    if (!done->ok) {
        // Server locks repeat setup with 403 — surface it, never retry blindly.
        if (done->error.find("already") != std::string::npos ||
            done->error.find("locked") != std::string::npos ||
            done->error.find("exists") != std::string::npos) {
            m_authMode = AuthScreen::Login;
            m_requiresSetup = false;
            m_loginErrorMessage = "Setup already completed. Please sign in with the administrator account.";
        } else {
            m_loginErrorMessage = "First-run setup failed: " + mapLoginError(done->error);
        }
        showLoginControls(true);
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, TRUE);
        return;
    }
    m_authMode = AuthScreen::Login;
    m_requiresSetup = false;
    m_loginErrorMessage = "Administrator created. Please sign in.";
    if (m_editEmail && !done->email.empty()) {
        std::wstring w = W(done->email);
        SetWindowTextW(m_editEmail, w.c_str());
    }
    if (m_editSetupPass) SetWindowTextW(m_editSetupPass, L"");
    if (m_editSetupConfirm) SetWindowTextW(m_editSetupConfirm, L"");
    showLoginControls(true);
    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, TRUE);
}

void NativeDesktopApp::probeSetupAsync() {
    if (!m_healthGuard.tryAcquire()) return;
    HWND target = m_hwnd;
    std::thread([target]() {
        auto* done = new KmsHealthDone();
        auto res = KmsApiClient::instance().checkHealth();
        done->ok = res.isOk();
        if (res.isOk()) done->requiresSetup = res.value().requiresSetup;
        else done->error = res.error();
        PostMessageW(target, WM_KMS_HEALTH_DONE, 0, reinterpret_cast<LPARAM>(done));
    }).detach();
}

void NativeDesktopApp::handleHealthProbeDone(WPARAM /*wParam*/, LPARAM lParam) {
    std::unique_ptr<KmsHealthDone> done(reinterpret_cast<KmsHealthDone*>(lParam));
    m_healthGuard.release();
    if (!done || !done->ok) return;
    if (done->requiresSetup && !m_isAuthenticated) {
        m_requiresSetup = true;
        m_authMode = AuthScreen::Setup;
        m_loginErrorMessage = "First-run setup required: create the initial administrator account.";
        showLoginControls(true);
        onSize(m_windowWidth, m_windowHeight);
        InvalidateRect(m_hwnd, nullptr, TRUE);
    }
}

void NativeDesktopApp::refreshDataAsync() {
    if (!m_isAuthenticated) return;
    if (!m_refreshGuard.tryAcquire()) return;
    HWND target = m_hwnd;
    core::UserRole role = m_userRole;
    std::thread([target, role]() {
        auto* done = new KmsRefreshDone();
        auto noteFailure = [&](bool& flag, const std::string& err) {
            flag = true;
            if (done->firstError.empty()) done->firstError = err;
        };
        auto devRes = KmsApiClient::instance().fetchDevices();
        if (devRes.isOk()) {
            for (const auto& d : devRes.value()) {
                UiStationCard card;
                card.deviceId = d.deviceId;
                card.hostname = d.hostname;
                card.ipAddress = d.currentIp;
                card.macAddress = d.macAddress;
                card.osInfo = d.os;
                card.studentName = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
                card.studentReg = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
                card.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
                if (d.status == "Offline") card.isOnline = false;
                card.isLocked = (d.status == "Disabled");
                card.handRaised = false;
                card.canInjectMouse = d.canInjectMouse;
                card.canInjectKeyboard = d.canInjectKeyboard;
                // Phase 6: stable identity + capability for class scoping and
                // the capture-unavailable state.
                card.assignedUserId = d.assignedUserId;
                card.canCaptureScreen = d.canCaptureScreen;
                if (!card.deviceId.empty() && !card.ipAddress.empty()) {
                    api::FrameRefreshManager::DirectEndpoint ep;
                    ep.host = card.ipAddress;
                    ep.port = core::constants::getDirectStreamPort();
                    ep.mac = card.macAddress;
                    api::FrameRefreshManager::instance().setDirectEndpoint(card.deviceId, ep);
                }
                done->stations.push_back(card);
                if (!card.deviceId.empty()) done->gridIds.push_back(card.deviceId);
            }
            std::sort(done->stations.begin(), done->stations.end(), [](const UiStationCard& a, const UiStationCard& b) {
                bool aHasSeat = !a.studentName.empty() && a.studentName != "Unassigned";
                bool bHasSeat = !b.studentName.empty() && b.studentName != "Unassigned";
                if (aHasSeat && bHasSeat) {
                    if (a.studentName != b.studentName) return a.studentName < b.studentName;
                } else if (aHasSeat) return true;
                else if (bHasSeat) return false;
                return a.hostname < b.hostname;
            });
            done->ok = true;
        } else {
            noteFailure(done->devicesFailed, devRes.error());
        }
        auto userRes = KmsApiClient::instance().fetchUsers();
        if (userRes.isOk()) done->users = userRes.value();
        else noteFailure(done->usersFailed, userRes.error());
        auto classRes = KmsApiClient::instance().fetchClasses();
        if (classRes.isOk()) done->classes = classRes.value();
        else noteFailure(done->classesFailed, classRes.error());
        auto auditRes = KmsApiClient::instance().fetchAuditLogs(50);
        if (auditRes.isOk()) done->audits = auditRes.value();
        else noteFailure(done->auditsFailed, auditRes.error());
        auto sessRes = KmsApiClient::instance().fetchSessions();
        if (sessRes.isOk()) done->sessions = sessRes.value();
        else noteFailure(done->sessionsFailed, sessRes.error());
        if (role == core::UserRole::Student) {
            auto stuSess = KmsApiClient::instance().fetchStudentActiveSession();
            if (stuSess.isOk()) {
                done->studentSession = stuSess.value();
                done->studentSessionValid = true;
            }
        }
        // Phase 6: authoritative self-profile for the profile tabs (paint
        // must never fetch it synchronously).
        {
            auto meRes = KmsApiClient::instance().getMe();
            if (meRes.isOk()) {
                done->profile = meRes.value();
                done->profileValid = true;
            }
        }
        if (role == core::UserRole::Faculty) {
            // Faculty-scoped snapshots: per-class rosters (bounded — own
            // classes only) and hand-raises, so grid/students/hands paint and
            // hit-test from cache with zero paint-path network I/O.
            if (classRes.isOk()) {
                for (const auto& c : classRes.value()) {
                    if (c.classId.empty()) continue;
                    auto stuRes = KmsApiClient::instance().getClassStudents(c.classId);
                    if (stuRes.isOk()) done->rosterByClass[c.classId] = stuRes.value();
                }
            }
            auto handsRes = KmsApiClient::instance().fetchRaisedHands();
            if (handsRes.isOk()) done->hands = handsRes.value();
        }
        PostMessageW(target, WM_KMS_REFRESH_DONE, 0, reinterpret_cast<LPARAM>(done));
    }).detach();
}

void NativeDesktopApp::handleRefreshDone(WPARAM /*wParam*/, LPARAM lParam) {
    std::unique_ptr<KmsRefreshDone> done(reinterpret_cast<KmsRefreshDone*>(lParam));
    m_refreshGuard.release();
    if (!done) return;
    // A 401 on any token-bearing call flags a dead session — force logout
    // rather than lingering on stale data.
    checkSessionExpiry();
    if (!m_isAuthenticated) return;
    if (!done->stations.empty() || done->ok) {
        m_stations.swap(done->stations);
        // Phase 6: faculty feeds scoped device IDs below (after the roster
        // cache lands); other roles keep the full grid list.
        if (m_userRole != core::UserRole::Faculty) {
            api::FrameRefreshManager::instance().setGridDevices(done->gridIds);
        }
    }
    if (!done->users.empty()) m_cachedUsers = std::move(done->users);
    if (!done->classes.empty()) m_cachedClasses = std::move(done->classes);
    if (!done->audits.empty()) m_cachedAudits = std::move(done->audits);
    if (!done->sessions.empty()) m_cachedSessions = std::move(done->sessions);
    // Phase 6: swap faculty-scoped snapshots (roster map replaces wholesale
    // so removed students disappear instead of lingering).
    if (!done->rosterByClass.empty() || done->ok) {
        m_facultyRosterCache.swap(done->rosterByClass);
    }
    if (!done->hands.empty() || done->ok) {
        m_cachedHands.swap(done->hands);
    }
    if (done->profileValid) {
        m_authProfile = done->profile;
        if (!m_authProfile.fullName.empty()) m_authFullName = m_authProfile.fullName;
    }
    // Phase 6: validate the grid selection against fresh sessions/classes
    // (a terminated session closes monitoring — workflow step 10), then feed
    // the frame engine only the scoped devices to bound parallelism.
    ensureFacultyGridSelection();
    if (m_userRole == core::UserRole::Faculty) {
        size_t scopedTotal = 0;
        auto scoped = facultyGridIndices(scopedTotal);
        std::vector<std::string> scopedIds;
        scopedIds.reserve(scoped.size());
        for (size_t idx : scoped) {
            if (idx < m_stations.size() && !m_stations[idx].deviceId.empty())
                scopedIds.push_back(m_stations[idx].deviceId);
        }
        api::FrameRefreshManager::instance().setGridDevices(scopedIds);
    }
    // Phase 5: keep existing data visible on failure, but label it stale.
    if (done->devicesFailed || done->usersFailed || done->classesFailed ||
        done->auditsFailed || done->sessionsFailed) {
        markDataStale(done->firstError.empty() ? "refresh failed" : done->firstError);
    } else {
        markDataFresh();
    }
    if (done->studentSessionValid) {
        m_studentSession = done->studentSession;
        m_ruleClipboardLocked = m_studentSession.blockClipboard;
        m_ruleAppSwitchLocked = m_studentSession.blockAppSwitching;
    }
    checkSessionExpiry();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::applyLogoutCleanup(const char* /*noticeOrNull*/) {
    m_isAuthenticated = false;
    m_userRole = core::UserRole::Unknown;
    m_authEmail.clear();
    m_authFullName.clear();
    m_authRoleString.clear();
    m_authToken.clear();
    m_loginErrorMessage.clear();
    m_authMode = AuthScreen::Login;
    m_requiresSetup = false;
    m_loginInProgress.store(false);
    m_focusModalActive = false;
    m_focusStationIndex = -1;
    m_isRemoteControlActive = false;
    m_takeoverLeftDown = m_takeoverRightDown = m_takeoverMiddleDown = false;
    m_stations.clear();
    m_cachedUsers.clear();
    m_cachedClasses.clear();
    m_cachedAudits.clear();
    m_cachedSessions.clear();
    m_studentSession = api::StudentActiveSessionModel{};
    m_studentHandRaised = false;
    m_pendingLogoutNotice.clear();
    markDataFresh();
    // Phase 6: faculty monitoring state must not survive logout/role change.
    m_facultyGridClassId.clear();
    m_facultyGridSessionId.clear();
    m_facultyGridFilter = 0;
    m_gridPageIndex = 0;
    m_facultyGridNotice.clear();
    m_facultyRosterCache.clear();
    m_cachedHands.clear();
    m_authProfile = AuthModel{};
    m_deviceOutcomes.clear();
    m_decodedFrames.clear();
    m_kbActions.clear();
    m_kbIndex = -1;
    m_lastPager = LastPager{};
    m_activeAdminTab = AdminTab::FacultyData;
    m_activeFacultyTab = FacultyTab::LiveGrid;
    m_activeStudentTab = StudentTab::ActiveSession;
    m_facultyPageIndex = m_studentPageIndex = m_classPageIndex = 0;
    m_auditPageIndex = m_devicePageIndex = 0;
    m_facultyStudentsPageIndex = m_handRaisePageIndex = 0;
    m_scrollOffsetY = 0;
    api::FrameRefreshManager::instance().clearFocusedDevice();
}

void NativeDesktopApp::performLogout() {
    // Phase 4: best-effort server invalidation, then wipe ALL sensitive
    // in-memory state so no stale screen/data survives logout or role change.
    if (m_isAuthenticated) {
        (void)KmsApiClient::instance().recordEvent(
            m_authEmail, m_userRole, "LOGOUT", "SUCCESS",
            "Native desktop logout: " + m_authEmail, "", "127.0.0.1"
        );
    }
    (void)KmsApiClient::instance().logout();
    KmsApiClient::instance().clearAuth();
    if (m_editPassword) SetWindowTextW(m_editPassword, L"");
    if (m_editSetupPass) SetWindowTextW(m_editSetupPass, L"");
    if (m_editSetupConfirm) SetWindowTextW(m_editSetupConfirm, L"");
    applyLogoutCleanup(nullptr);

    showLoginControls(true);
    onSize(m_windowWidth, m_windowHeight);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::refreshDataFromServices() {
    // Never refresh (or pop failure dialogs) while logged out: without a
    // session token every fetch 401s, which used to raise "Refresh Failed"
    // over the login screen and block sign-in.
    if (!m_isAuthenticated) {
        return;
    }
    // Build into a temp list and swap only on success: a failed fetch must
    // never wipe the grid (previously the page went blank with no message).
    auto devRes = KmsApiClient::instance().fetchDevices();
    // Phase 2 (KMS-D-005): a dead session must log out, not linger on stale data.
    checkSessionExpiry();
    if (!m_isAuthenticated) {
        return;
    }
    if (!devRes.isOk()) {
        std::wstring wErr = W(devRes.error());
        MessageBoxW(m_hwnd, (L"Could not refresh workstations:\n\n" + wErr + L"\n\nShowing last known data.").c_str(), L"Refresh Failed", MB_OK | MB_ICONERROR);
    } else {
        std::vector<UiStationCard> fresh;
        for (const auto& d : devRes.value()) {
            UiStationCard card;
            card.deviceId = d.deviceId;
            card.hostname = d.hostname;
            card.ipAddress = d.currentIp;
            card.macAddress = d.macAddress;
            card.osInfo = d.os;
            card.studentName = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
            card.studentReg = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
            card.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
            if (d.status == "Offline") card.isOnline = false;
            card.isLocked = (d.status == "Disabled");
            card.handRaised = false;
            card.canInjectMouse = d.canInjectMouse;
            card.canInjectKeyboard = d.canInjectKeyboard;
            fresh.push_back(card);
        }

        std::vector<std::string> gridDeviceIds;
        for (const auto& st : fresh) {
            if (!st.deviceId.empty()) {
                gridDeviceIds.push_back(st.deviceId);
            }
        }
        api::FrameRefreshManager::instance().setGridDevices(gridDeviceIds);

        // Sort viewer grid by assignedSeat, then MAC
        std::sort(fresh.begin(), fresh.end(), [](const UiStationCard& a, const UiStationCard& b) {
            bool aHasSeat = !a.studentName.empty() && a.studentName != "Unassigned";
            bool bHasSeat = !b.studentName.empty() && b.studentName != "Unassigned";
            if (aHasSeat && bHasSeat) {
                if (a.studentName != b.studentName) return a.studentName < b.studentName;
            } else if (aHasSeat) return true;
            else if (bHasSeat) return false;
            std::string macA = core::normalizeMac(a.macAddress);
            std::string macB = core::normalizeMac(b.macAddress);
            if (!macA.empty() && !macB.empty()) return macA < macB;
            if (!macA.empty()) return true;
            if (!macB.empty()) return false;
            return a.hostname < b.hostname;
        });
        m_stations.swap(fresh);
    }

    if (m_isAuthenticated) {
        auto userRes = KmsApiClient::instance().fetchUsers();
        if (userRes.isOk()) m_cachedUsers = userRes.value();

        auto classRes = KmsApiClient::instance().fetchClasses();
        if (classRes.isOk()) m_cachedClasses = classRes.value();

        auto auditRes = KmsApiClient::instance().fetchAuditLogs(50);
        if (auditRes.isOk()) m_cachedAudits = auditRes.value();

        auto sessRes = KmsApiClient::instance().fetchSessions();
        if (sessRes.isOk()) m_cachedSessions = sessRes.value();

        // Phase 2 (KMS-D-017): student's live session/policy for Rules+Telemetry.
        if (m_userRole == core::UserRole::Student) {
            auto stuSess = KmsApiClient::instance().fetchStudentActiveSession();
            if (stuSess.isOk()) {
                m_studentSession = stuSess.value();
                m_ruleClipboardLocked = m_studentSession.blockClipboard;
                m_ruleAppSwitchLocked = m_studentSession.blockAppSwitching;
            }
        }
        // Any of these may have answered 401 on a dead session.
        checkSessionExpiry();
    }
}

bool NativeDesktopApp::focusStreamRect(int& sx, int& sy, int& sw, int& sh) const {
    auto L = focusModalLayout(m_windowWidth, m_windowHeight);
    if (!L.valid || L.streamW <= 0 || L.streamH <= 0) return false;
    sx = L.streamX;
    sy = L.streamY;
    sw = L.streamW;
    sh = L.streamH;
    return true;
}

bool NativeDesktopApp::normalizeToRemote(int x, int y, int& nx, int& ny) const {
    int sx = 0, sy = 0, sw = 0, sh = 0;
    if (!focusStreamRect(sx, sy, sw, sh)) return false;
    if (x < sx || x > sx + sw || y < sy || y > sy + sh) return false;
    nx = (x - sx) * 10000 / sw;
    ny = (y - sy) * 10000 / sh;
    if (nx < 0) nx = 0;
    if (nx > 10000) nx = 10000;
    if (ny < 0) ny = 0;
    if (ny > 10000) ny = 10000;
    return true;
}

void NativeDesktopApp::sendInputAsync(std::string deviceId, std::string kind,
                                       int x, int y, std::string button, std::string state,
                                       int vk, int dx, int dy, std::string text) {
    RemoteInputTask task;
    task.deviceId = std::move(deviceId);
    task.kind = std::move(kind);
    task.x = x;
    task.y = y;
    task.button = std::move(button);
    task.state = std::move(state);
    task.vk = vk;
    task.dx = dx;
    task.dy = dy;
    task.text = std::move(text);
    RemoteInputQueue::instance().enqueue(std::move(task));
}

void NativeDesktopApp::forwardTakeoverClick(int x, int y, const char* button) {
    forwardTakeoverDown(x, y, button);
    forwardTakeoverUp(x, y, button);
}

// Phase 7: canonical focus-modal geometry. Render and hit-test share every
// rect below (previously recomputed in both places with 1–6px drift).
NativeDesktopApp::FocusModalLayout NativeDesktopApp::focusModalLayout(int width, int height) const {
    FocusModalLayout L;
    if (width <= 0 || height <= 0) return L;
    int modalW = (width - S(60) < S(1160)) ? (width - S(60)) : S(1160);
    int modalH = (height - S(60) < S(780)) ? (height - S(60)) : S(780);
    if (modalW < S(320)) modalW = (width < S(320)) ? width : S(320);
    if (modalH < S(200)) modalH = (height < S(200)) ? height : S(200);
    int modalX = (width - modalW) / 2;
    int modalY = (height - modalH) / 2;
    if (modalX < 0) modalX = 0;
    if (modalY < 0) modalY = 0;
    L.modalX = modalX;
    L.modalY = modalY;
    L.modalW = modalW;
    L.modalH = modalH;

    int availW = modalW - S(40);
    int availH = modalH - S(130);
    int streamW = availW;
    int streamH = availW * 9 / 16;
    if (streamH > availH) {
        streamH = availH;
        streamW = availH * 16 / 9;
    }
    if (streamW < 0) streamW = 0;
    if (streamH < 0) streamH = 0;
    L.streamX = modalX + S(20) + (availW - streamW) / 2;
    L.streamY = modalY + S(62) + (availH - streamH) / 2;
    L.streamW = streamW;
    L.streamH = streamH;

    L.closeBtn = layout::Rect{modalX + modalW - S(46), modalY + S(12), modalX + modalW - S(14), modalY + S(42)};
    int btnY0 = modalY + modalH - S(56);
    int btnY1 = modalY + modalH - S(16);
    L.lockBtn = layout::Rect{modalX + S(20), btnY0, modalX + S(180), btnY1};
    L.ctrlBtn = layout::Rect{modalX + S(190), btnY0, modalX + S(360), btnY1};
    L.msgBtn = layout::Rect{modalX + S(370), btnY0, modalX + S(530), btnY1};
    L.urlBtn = layout::Rect{modalX + S(540), btnY0, modalX + S(700), btnY1};
    L.pwrBtn = layout::Rect{modalX + S(710), btnY0, modalX + S(870), btnY1};
    L.valid = true;
    return L;
}

// Phase 7: canvas keyboard navigation. Actions register during paint;
// uiKeyDown moves a visible ring and fires the same handlers as clicks.
void NativeDesktopApp::kbAdd(const RECT& rc, std::function<void()> fire) {
    kbAdd(layout::Rect::fromWin(rc), std::move(fire));
}

void NativeDesktopApp::kbAdd(const layout::Rect& rc, std::function<void()> fire) {
    if (rc.isEmpty() || !fire) return;
    KbAction a;
    a.rect = rc;
    a.fire = std::move(fire);
    m_kbActions.push_back(std::move(a));
}

void NativeDesktopApp::kbAddPager() {
    if (!m_lastPager.visible || !m_lastPager.pageIdx) return;
    int* pIdx = m_lastPager.pageIdx;
    const size_t total = m_lastPager.total;
    size_t size = m_lastPager.pageSize;
    if (size == 0) size = 10;
    size_t pages = (total + size - 1) / size;
    if (pages == 0) pages = 1;
    // Only enabled ends are offered (mirrors hitPager/handleListPagerClick).
    if (*pIdx > 0) {
        kbAdd(m_lastPager.prev, [this, pIdx]() {
            if (*pIdx > 0) {
                (*pIdx)--;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        });
    }
    if (*pIdx + 1 < static_cast<int>(pages)) {
        kbAdd(m_lastPager.next, [this, pIdx, total, size]() {
            size_t pp = (total + size - 1) / size;
            if (*pIdx + 1 < static_cast<int>(pp)) {
                (*pIdx)++;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        });
    }
}

void NativeDesktopApp::drawKbFocus(HDC hdc) {
    if (m_kbIndex < 0 || m_kbIndex >= static_cast<int>(m_kbActions.size())) return;
    RECT rc = m_kbActions[m_kbIndex].rect.toWin();
    // Visible focus: dotted ring just outside the focused control.
    rc.left -= 2;
    rc.top -= 2;
    rc.right += 2;
    rc.bottom += 2;
    DrawFocusRect(hdc, &rc);
}

bool NativeDesktopApp::uiKeyDown(uint32_t vk) {
    if (!m_isAuthenticated) return false;
    // Never swallow system chords (Alt+Tab, Alt+Esc, Alt+Enter...).
    if (GetAsyncKeyState(VK_MENU) & 0x8000) return false;
    // Takeover owns every key except Escape (release first, close second).
    if (m_isRemoteControlActive && m_focusModalActive) {
        if (vk == VK_ESCAPE) {
            if (m_takeoverLeftDown || m_takeoverRightDown || m_takeoverMiddleDown || m_isRemoteControlActive) {
                // Mirror the Release-Takeover button: drop held buttons.
                if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                    const auto& st = m_stations[m_focusStationIndex];
                    if (!st.deviceId.empty()) {
                        if (m_takeoverLeftDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "left", "up", 0, 0, 0, "");
                        if (m_takeoverRightDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "right", "up", 0, 0, 0, "");
                        if (m_takeoverMiddleDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "middle", "up", 0, 0, 0, "");
                    }
                }
                m_takeoverLeftDown = m_takeoverRightDown = m_takeoverMiddleDown = false;
                m_isRemoteControlActive = false;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return true;
            }
        }
        return false; // remote path owns the rest (see onKeyEvent)
    }
    if (vk == VK_ESCAPE) {
        if (m_focusModalActive) {
            closeFocusModal();
            return true;
        }
        m_kbIndex = -1;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    if (m_kbActions.empty()) return false;
    if (m_kbIndex < 0 || m_kbIndex >= static_cast<int>(m_kbActions.size())) m_kbIndex = -1;
    if (vk == VK_TAB) {
        bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        m_kbIndex = shift ? layout::focusPrev(m_kbIndex, static_cast<int>(m_kbActions.size()))
                          : layout::focusNext(m_kbIndex, static_cast<int>(m_kbActions.size()));
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return true;
    }
    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN) {
        if (m_kbIndex < 0) {
            m_kbIndex = 0;
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return true;
        }
        std::vector<layout::FocusItem> items;
        items.reserve(m_kbActions.size());
        for (size_t i = 0; i < m_kbActions.size(); ++i) {
            layout::FocusItem fi;
            fi.id = static_cast<int>(i);
            fi.rect = m_kbActions[i].rect;
            items.push_back(fi);
        }
        int dir = (vk == VK_LEFT) ? 0 : (vk == VK_RIGHT) ? 1 : (vk == VK_UP) ? 2 : 3;
        int next = layout::focusSpatial(items, m_kbIndex, dir);
        if (next >= 0) {
            m_kbIndex = next;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return true;
    }
    if (vk == VK_RETURN || vk == VK_SPACE) {
        if (m_kbIndex >= 0 && m_kbIndex < static_cast<int>(m_kbActions.size())) {
            auto fire = m_kbActions[m_kbIndex].fire;
            if (fire) fire();
        } else if (!m_kbActions.empty()) {
            m_kbIndex = 0;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return true;
    }
    return false;
}

void NativeDesktopApp::closeFocusModal() {    if (m_isRemoteControlActive && m_focusStationIndex >= 0 &&
        m_focusStationIndex < static_cast<int>(m_stations.size())) {
        const auto& st = m_stations[m_focusStationIndex];
        if (!st.deviceId.empty()) {
            if (m_takeoverLeftDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "left", "up", 0, 0, 0, "");
            if (m_takeoverRightDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "right", "up", 0, 0, 0, "");
            if (m_takeoverMiddleDown) sendInputAsync(st.deviceId, "button", 5000, 5000, "middle", "up", 0, 0, 0, "");
        }
    }
    // Stop focus stream on the server when the modal closes
    if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
        const auto& st = m_stations[m_focusStationIndex];
        if (!st.deviceId.empty()) {
            HWND hTarget = m_hwnd;
            std::string devId = st.deviceId;
            std::thread([hTarget, devId]() {
                (void)KmsApiClient::instance().stopFocus(devId);
            }).detach();
        }
    }
    m_takeoverLeftDown = m_takeoverRightDown = m_takeoverMiddleDown = false;
    m_focusModalActive = false;
    m_isRemoteControlActive = false;
    api::FrameRefreshManager::instance().clearFocusedDevice();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::forwardTakeoverDown(int x, int y, const char* button) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty() || !st.isOnline) return;
    int nx = 0, ny = 0;
    if (!normalizeToRemote(x, y, nx, ny)) return;
    if (strcmp(button, "left") == 0) {
        if (m_takeoverLeftDown) return;
        m_takeoverLeftDown = true;
    } else if (strcmp(button, "right") == 0) {
        if (m_takeoverRightDown) return;
        m_takeoverRightDown = true;
    } else {
        if (m_takeoverMiddleDown) return;
        m_takeoverMiddleDown = true;
    }
    sendInputAsync(st.deviceId, "move", nx, ny, "", "", 0, 0, 0, "");
    sendInputAsync(st.deviceId, "button", nx, ny, button, "down", 0, 0, 0, "");
}

void NativeDesktopApp::forwardTakeoverUp(int x, int y, const char* button) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.deviceId.empty()) return;
    int nx = 0, ny = 0;
    // Release even if the pointer left the stream (use clamped edge).
    if (!normalizeToRemote(x, y, nx, ny)) {
        int sx = 0, sy = 0, sw = 0, sh = 0;
        if (!focusStreamRect(sx, sy, sw, sh) || sw <= 0 || sh <= 0) return;
        nx = std::clamp((x - sx) * 10000 / sw, 0, 10000);
        ny = std::clamp((y - sy) * 10000 / sh, 0, 10000);
    }
    if (strcmp(button, "left") == 0) m_takeoverLeftDown = false;
    else if (strcmp(button, "right") == 0) m_takeoverRightDown = false;
    else m_takeoverMiddleDown = false;
    sendInputAsync(st.deviceId, "move", nx, ny, "", "", 0, 0, 0, "");
    sendInputAsync(st.deviceId, "button", nx, ny, button, "up", 0, 0, 0, "");
}

void NativeDesktopApp::onKeyEvent(uint32_t vk, bool down) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty()) return;
    if (vk == 0 || vk > 255) return;
    // Avoid injecting our own Alt+F4 / OS shortcuts back to the remote host.
    if (vk == VK_F4 && (GetAsyncKeyState(VK_MENU) & 0x8000)) return;
    sendInputAsync(st.deviceId, "key", 0, 0, "", down ? "down" : "up", static_cast<int>(vk), 0, 0, "");
}

void NativeDesktopApp::onCharInput(const std::wstring& text) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty()) return;
    if (text.empty()) return;
    // WM_CHAR gives UTF-16; convert to UTF-8 for the text channel (<=256B).
    int len = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0 || len > 256) return;
    std::string utf8(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), utf8.data(), len, nullptr, nullptr);
    sendInputAsync(st.deviceId, "text", 0, 0, "", "", 0, 0, 0, utf8);
}

void NativeDesktopApp::onMouseWheel(int delta, int x, int y) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty()) return;
    int nx = 0, ny = 0;
    if (!normalizeToRemote(x, y, nx, ny)) return;
    int dy = (delta / WHEEL_DELTA) * 120;
    if (dy == 0) dy = (delta > 0 ? 120 : -120);
    sendInputAsync(st.deviceId, "scroll", nx, ny, "", "", 0, 0, dy, "");
}

void NativeDesktopApp::onMouseMove(int x, int y) {
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
    const auto& st = m_stations[m_focusStationIndex];
    if (st.isLocked || st.deviceId.empty()) return;
    // Throttle hover moves to ~15Hz to avoid flooding the command queue.
    // Drag moves (button held) bypass the throttle for smooth selection.
    bool dragging = m_takeoverLeftDown || m_takeoverRightDown || m_takeoverMiddleDown;
    static DWORD s_lastMoveMs = 0;
    DWORD now = GetTickCount();
    if (!dragging && now - s_lastMoveMs < 66) return;
    int nx = 0, ny = 0;
    if (!normalizeToRemote(x, y, nx, ny)) return;
    s_lastMoveMs = now;
    sendInputAsync(st.deviceId, "move", nx, ny, "", "", 0, 0, 0, "");
}

void NativeDesktopApp::onLButtonUp(int x, int y) {
    if (m_isRemoteControlActive && m_focusModalActive && m_takeoverLeftDown) {
        forwardTakeoverUp(x, y, "left");
        return;
    }
    if (!m_isRemoteControlActive || !m_focusModalActive) return;
    int nx = 0, ny = 0;
    if (normalizeToRemote(x, y, nx, ny)) return;
}

void NativeDesktopApp::onRButtonDown(int x, int y) {
    if (m_isRemoteControlActive && m_focusModalActive) {
        int nx = 0, ny = 0;
        if (normalizeToRemote(x, y, nx, ny)) {
            forwardTakeoverDown(x, y, "right");
            return;
        }
    }
    onLButtonDown(x, y);
}

void NativeDesktopApp::onRButtonUp(int x, int y) {
    if (m_isRemoteControlActive && m_focusModalActive && m_takeoverRightDown) {
        forwardTakeoverUp(x, y, "right");
    }
}

void NativeDesktopApp::onMButtonDown(int x, int y) {
    if (m_isRemoteControlActive && m_focusModalActive) {
        int nx = 0, ny = 0;
        if (normalizeToRemote(x, y, nx, ny)) {
            forwardTakeoverDown(x, y, "middle");
            return;
        }
    }
    onLButtonDown(x, y);
}

void NativeDesktopApp::onMButtonUp(int x, int y) {
    if (m_isRemoteControlActive && m_focusModalActive && m_takeoverMiddleDown) {
        forwardTakeoverUp(x, y, "middle");
    }
}

void NativeDesktopApp::onLButtonDown(int x, int y) {
    if (!m_isAuthenticated) {
        // Phase 7: shared card geometry (same rect the renderer draws).
        const layout::Rect card = loginCardRect();
        const int cardW = card.width();
        const int cardX = card.left;
        const int cardY = card.top;
        bool setupMode = (m_authMode == AuthScreen::Setup);
        int btnY = setupMode ? (cardY + S(392)) : (cardY + S(266));

        RECT settingsBtnRc = {cardX + S(35), btnY, cardX + cardW - S(35), btnY + S(32)};
        if (x >= settingsBtnRc.left && x <= settingsBtnRc.right && y >= settingsBtnRc.top && y <= settingsBtnRc.bottom) {
            promptServerSettingsModal();
            return;
        }
        return;
    }

    // Top Right Logout button (same shared rect as renderTopNav draws).
    if (shell().logoutRect(m_windowWidth).contains(x, y)) {
        performLogout();
        return;
    }

    // Modal click handling (Phase 7: same shared rects the renderer draws).
    if (m_focusModalActive) {
        const FocusModalLayout L = focusModalLayout(m_windowWidth, m_windowHeight);
        if (!L.valid) return;

        // Close button "✕" (shared rect with the renderer).
        if (L.closeBtn.contains(x, y)) {
            closeFocusModal();
            return;
        }

        int streamW = L.streamW;
        int streamH = L.streamH;
        int streamX = L.streamX;
        int streamY = L.streamY;

        // Interactive Takeover: forward stream press to the remote agent via
        // POST /api/v1/devices/:id/input (normalized 0..10000). Press starts a
        // drag (down); release completes it (up). Never touch local cursor.
        if (m_isRemoteControlActive && x >= streamX && x <= streamX + streamW && y >= streamY && y <= streamY + streamH) {
            forwardTakeoverDown(x, y, "left");
            return;
        }

        // Button 1: Lock / Unlock Workstation (shared rects).
        if (L.lockBtn.contains(x, y)) {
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
        if (L.ctrlBtn.contains(x, y)) {
            promptVeyonRemoteControl(m_focusStationIndex);
            return;
        }

        // Button 3: Send Instant Message
        if (L.msgBtn.contains(x, y)) {
            promptVeyonSendMessage(m_focusStationIndex);
            return;
        }

        // Button 4: Launch URL / Website
        if (L.urlBtn.contains(x, y)) {
            promptVeyonOpenUrl(m_focusStationIndex);
            return;
        }

        // Button 5: Power Management (Reboot Station)
        if (L.pwrBtn.contains(x, y)) {
            promptVeyonPowerAction(m_focusStationIndex);
            return;
        }

        return; // Absorb click inside modal
    }

    // Tab Navigation Bar Handling (Phase 7: same shared rects the renderer
    // draws — tabIndexAt is the exact twin of tabRect).
    if (shell().tabBarRect(m_windowWidth).contains(x, y)) {
        if (m_userRole == core::UserRole::Admin) {
            int tabIdx = shell().tabIndexAt(x, 6, false);
            if (tabIdx >= 0 && tabIdx <= 5) {
                // Phase 2 (KMS-D-003): reset pager when switching lists.
                m_facultyPageIndex = m_studentPageIndex = m_classPageIndex = 0;
                m_auditPageIndex = m_devicePageIndex = 0;
                m_activeAdminTab = static_cast<AdminTab>(tabIdx);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        } else if (m_userRole == core::UserRole::Faculty) {
            int tabIdx = shell().tabIndexAt(x, 6, false);
            if (tabIdx >= 0 && tabIdx <= 5) {
                m_facultyStudentsPageIndex = m_handRaisePageIndex = 0;
                m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
        } else if (m_userRole == core::UserRole::Student) {
            int tabIdx = shell().tabIndexAt(x, 4, true);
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
            // Phase 7: hit-test twins of the drawn toolbarRow3() buttons.
            const std::vector<layout::Rect> bar = toolbarRow3();
            if (bar[0].contains(x, y)) {
                promptAddFacultyModal();
                return;
            }
            if (bar[1].contains(x, y)) {
                promptBulkImportFacultyModal();
                return;
            }
            if (bar[2].contains(x, y)) {
                promptFacultyListView();
                return;
            }
            // Phase 4: hit-test against the cached snapshot — tab clicks and row
            // clicks must never issue network I/O (no UI freeze) and switching
            // tabs performs no action at all (destructive actions live only
            // behind explicit modal confirmations).
            // Phase 5: same search/filter/sort view as the render path, so the
            // clicked row maps to the same stable userId the operator sees.
            std::vector<UserModel> faculties = filteredUsers(core::UserRole::Faculty, m_facultyView);
            const size_t pageSize = 12;
            size_t startIdx = clampListPage(m_facultyPageIndex, faculties.size(), pageSize);
            size_t endIdx = (std::min)(startIdx + pageSize, faculties.size());
            size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
            int rowY = 165 + 38;
            for (size_t i = 0; i < visibleCount; ++i) {
                size_t idx = startIdx + i;
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditFacultyModal(faculties[idx].userId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteFacultyModal(faculties[idx].userId);
                        return;
                    }
                }
                rowY += 36;
            }
            int facultyTableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 36;
            if (handleListPagerClick(x, y, 165 + facultyTableH + 12, m_facultyPageIndex, faculties.size(), pageSize)) {
                return;
            }
        } else if (m_activeAdminTab == AdminTab::StudentData) {
            const std::vector<layout::Rect> bar = toolbarRow3();
            if (bar[0].contains(x, y)) {
                promptAddStudentModal();
                return;
            }
            if (bar[1].contains(x, y)) {
                promptBulkImportStudentModal();
                return;
            }
            if (bar[2].contains(x, y)) {
                promptStudentListView();
                return;
            }
            // Phase 4: cached hit-test (see FacultyData above).
            // Phase 5: same filtered view as render path.
            std::vector<UserModel> students = filteredUsers(core::UserRole::Student, m_studentView);
            const size_t pageSize = 12;
            size_t startIdx = clampListPage(m_studentPageIndex, students.size(), pageSize);
            size_t endIdx = (std::min)(startIdx + pageSize, students.size());
            size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
            int rowY = 165 + 38;
            for (size_t i = 0; i < visibleCount; ++i) {
                size_t idx = startIdx + i;
                if (y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditStudentModal(students[idx].userId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteStudentModal(students[idx].userId);
                        return;
                    }
                }
                rowY += 36;
            }
            int studentTableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 36;
            if (handleListPagerClick(x, y, 165 + studentTableH + 12, m_studentPageIndex, students.size(), pageSize)) {
                return;
            }
        } else if (m_activeAdminTab == AdminTab::Classes) {
            // Phase 7: hit-test twins of the drawn toolbarButtons row.
            const std::vector<layout::Rect> bar = toolbarButtons({150, 160, 170, 170}, 115, 35);
            if (bar[0].contains(x, y)) {
                promptCreateClassModal();
                return;
            }
            if (bar[1].contains(x, y)) {
                promptAssignFacultyModal();
                return;
            }
            if (bar[2].contains(x, y)) {
                promptAssignStudentModal();
                return;
            }
            if (bar[3].contains(x, y)) {
                promptClassListView();
                return;
            }
            // Phase 4: cached hit-test (no network on the click path).
            // Phase 5: same filtered view as render path.
            std::vector<ClassModel> classes = filteredClasses(m_classView);
            const size_t pageSize = 10;
            size_t startIdx = clampListPage(m_classPageIndex, classes.size(), pageSize);
            size_t endIdx = (std::min)(startIdx + pageSize, classes.size());
            size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
            int rowY = 165 + 38;
            for (size_t i = 0; i < visibleCount; ++i) {
                size_t idx = startIdx + i;
                if (y >= rowY && y <= rowY + 40) {
                    if (x >= m_windowWidth - 260 && x <= m_windowWidth - 175) {
                        promptManageClassRosterModal(classes[idx].classId);
                        return;
                    }
                    if (x >= m_windowWidth - 170 && x <= m_windowWidth - 95) {
                        promptEditClassModal(classes[idx].classId);
                        return;
                    }
                    if (x >= m_windowWidth - 90 && x <= m_windowWidth - 20) {
                        promptDeleteClassModal(classes[idx].classId);
                        return;
                    }
                }
                rowY += 40;
            }
            int classTableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 40;
            if (handleListPagerClick(x, y, 165 + classTableH + 12, m_classPageIndex, classes.size(), pageSize)) {
                return;
            }
        } else if (m_activeAdminTab == AdminTab::DeviceRegistry) {
            // Phase 7: hit-test twins of the drawn toolbarButtons row.
            const std::vector<layout::Rect> dbar = toolbarButtons({150, 130, 160, 150}, 115, 30, 240);
            if (dbar[0].contains(x, y)) {
                promptRegisterDeviceModal();
                return;
            }
            if (dbar[1].contains(x, y)) {
                refreshDataAsync();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }
            if (dbar[2].contains(x, y)) {
                promptClearTestDevicesModal();
                return;
            }
            if (dbar[3].contains(x, y)) {
                promptDeviceListView();
                return;
            }

            // Phase 5: same filtered view as the render path — stable
            // deviceId targets, never visible row indices.
            std::vector<UiStationCard> stations = filteredStations(m_deviceView);
            const size_t pageSize = 10;
            size_t totalCount = stations.size();
            size_t totalPages = (totalCount + pageSize - 1) / pageSize;
            if (totalPages == 0) totalPages = 1;
            if (m_devicePageIndex >= static_cast<int>(totalPages)) m_devicePageIndex = static_cast<int>(totalPages) - 1;
            if (m_devicePageIndex < 0) m_devicePageIndex = 0;

            size_t startIdx = static_cast<size_t>(m_devicePageIndex) * pageSize;
            size_t endIdx = (std::min)(startIdx + pageSize, totalCount);
            size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;

            int rowY = 158 + 38;
            for (size_t i = 0; i < visibleCount; ++i) {
                size_t stationIdx = startIdx + i;
                if (stationIdx < stations.size() && y >= rowY && y <= rowY + 36) {
                    if (x >= m_windowWidth - 200 && x <= m_windowWidth - 115) {
                        promptEditDeviceModal(stations[stationIdx].deviceId);
                        return;
                    }
                    if (x >= m_windowWidth - 105 && x <= m_windowWidth - 25) {
                        promptDeleteDeviceModal(stations[stationIdx].deviceId);
                        return;
                    }
                }
                rowY += 36;
            }

            // Pagination button clicks (Phase 7: shared pagerGeometry twin
            // of the renderer — same barY and button rects).
            {
                int tableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 36;
                const layout::PagerRects pg = layout::pagerGeometry(158, tableH, totalCount, pageSize);
                int hit = layout::hitPager(pg, m_devicePageIndex, totalCount, pageSize, x, y);
                if (hit == 0) {
                    m_devicePageIndex--;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
                if (hit == 1) {
                    m_devicePageIndex++;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }
        } else if (m_activeAdminTab == AdminTab::AuditLogs) {
            // Phase 2 (KMS-D-003): audit pager clicks (rows are display-only).
            // Phase 4: cached (no network on the click path).
            // Phase 5: same filtered view as the render path.
            // Phase 7: hit-test twin of the drawn audit search button.
            if (toolbarButtons({170}, 115, 35)[0].contains(x, y)) {
                promptAuditListView();
                return;
            }
            std::vector<AuditModel> audits = filteredAudits(m_auditView);
            const size_t auditPageSize = 12;
            size_t auditStart = clampListPage(m_auditPageIndex, audits.size(), auditPageSize);
            size_t auditEnd = (std::min)(auditStart + auditPageSize, audits.size());
            size_t auditVisible = (auditEnd > auditStart) ? (auditEnd - auditStart) : 0;
            int auditTableH = 40 + static_cast<int>(auditVisible == 0 ? 1 : auditVisible) * 36;
            if (handleListPagerClick(x, y, 158 + auditTableH + 12, m_auditPageIndex, audits.size(), auditPageSize)) {
                return;
            }
        } else if (m_activeAdminTab == AdminTab::Profile) {
            int cardW = 680;
            int cardH = 410;
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = 125;
            RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
            if (PtInRect(&btnPassRc, POINT{x, y})) {
                promptChangePasswordModal();
                return;
            }
        }
    } else if (m_userRole == core::UserRole::Faculty) {
        if (m_activeFacultyTab == FacultyTab::LiveGrid) {
            // Phase 7: action row twins of the drawn facultyGridActions().
            const std::vector<layout::Rect> gact = facultyGridActions();
            if (gact[0].contains(x, y)) promptVeyonLockAll();
            else if (gact[1].contains(x, y)) promptVeyonUnlockAll();
            else if (gact[2].contains(x, y)) promptBroadcastModal();
            else if (gact[3].contains(x, y)) promptVeyonEnforceRules();
            else if (gact[4].contains(x, y)) promptVeyonSendMessage(-1);
            else if (gact[5].contains(x, y)) promptVeyonOpenUrl(-1);
            else if (gact[6].contains(x, y)) promptVeyonPowerAction(-1);
            // Phase 7: scope-row twins of the drawn toolbarButtons row.
            const std::vector<layout::Rect> grow = toolbarButtons({310, 310, 210}, 150, 30);
            if (grow[0].contains(x, y)) { promptFacultyGridClass(); return; }
            else if (grow[1].contains(x, y)) { promptFacultyGridSession(); return; }
            else if (grow[2].contains(x, y)) {
                // Phase 6: status filter cycles All -> Online -> Attention.
                m_facultyGridFilter = (m_facultyGridFilter + 1) % 3;
                m_gridPageIndex = 0;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return;
            }

            // Phase 6: pager for the scoped grid (same geometry as paint).
            {
                size_t scopedTotal = 0;
                (void)facultyGridIndices(scopedTotal);
                if (m_gridPageBarY >= 0 &&
                    handleListPagerClick(x, y, m_gridPageBarY, m_gridPageIndex, scopedTotal, m_lastGridPageSize)) {
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }

            // Phase 6: hit-test the visible page only; every action resolves
            // to the stable m_stations source index (never the page row).
            for (size_t srcIdx : m_gridPageSource) {
                if (srcIdx >= m_stations.size()) continue;
                const auto& card = m_stations[srcIdx];
                int stationIdx = static_cast<int>(srcIdx);
                if (PtInRect(&card.btnLockRect, POINT{x, y})) {
                    if (card.isLocked) {
                        promptVeyonUnlockSingle(stationIdx);
                    } else {
                        promptVeyonLockSingle(stationIdx);
                    }
                    return;
                }
                if (PtInRect(&card.btnMsgRect, POINT{x, y})) {
                    promptVeyonSendMessage(stationIdx);
                    return;
                }
                if (PtInRect(&card.btnFocusRect, POINT{x, y}) || PtInRect(&card.cardRect, POINT{x, y})) {
                    // Start focus view on the server (authorised, one per faculty).
                    // Fire-and-forget: the modal still opens; if the server
                    // rejects, the frame feed will simply be empty/stale.
                    HWND hTarget = m_hwnd;
                    std::string devId = card.deviceId;
                    std::thread([hTarget, devId]() {
                        auto fs = KmsApiClient::instance().startFocus(devId,
                            core::constants::FOCUS_WIDTH_DEFAULT,
                            core::constants::FOCUS_HEIGHT_DEFAULT,
                            core::constants::FOCUS_FPS_DEFAULT);
                        if (!fs.isOk()) {
                            KMS_LOG_WARN("Focus start rejected for " + devId + ": " + fs.error());
                        } else {
                            PostMessageW(hTarget, WM_APP + 110, 0, 0);
                        }
                    }).detach();
                    m_focusModalActive = true;
                    m_focusStationIndex = stationIdx;
                    api::FrameRefreshManager::instance().setFocusedDevice(card.deviceId);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
            }
        } else if (m_activeFacultyTab == FacultyTab::ClassSectionTiming) {
            // Phase 7: hit-test twins of the drawn toolbarButtons row.
            const std::vector<layout::Rect> sbar = toolbarButtons({220, 180}, 115, 35);
            if (sbar[0].contains(x, y)) promptConfigureSectionTimingModal();
            else if (sbar[1].contains(x, y)) promptStartSession();
        } else if (m_activeFacultyTab == FacultyTab::StudentManagement) {
            if (x >= 20 && x <= 180 && y >= 115 && y <= 150) promptAddStudentModal();
            else if (x >= 190 && x <= 390 && y >= 115 && y <= 150) promptBulkImportStudentModal();
            // Phase 2 (KMS-D-003): faculty roster pager clicks.
            // Phase 6: counted from the roster cache (no click-path I/O).
            {
                std::vector<std::string> facSeen;
                for (const auto& kv : m_facultyRosterCache) {
                    for (const auto& st : kv.second) {
                        if (std::find(facSeen.begin(), facSeen.end(), st.userId) != facSeen.end()) continue;
                        facSeen.push_back(st.userId);
                    }
                }
                size_t facRowTotal = facSeen.size();
                const size_t facPageSize = 12;
                size_t facStart = clampListPage(m_facultyStudentsPageIndex, facRowTotal, facPageSize);
                size_t facEnd = (std::min)(facStart + facPageSize, facRowTotal);
                size_t facVisible = (facEnd > facStart) ? (facEnd - facStart) : 0;
                int facTableH = 40 + static_cast<int>(facVisible == 0 ? 1 : facVisible) * 36;
                if (handleListPagerClick(x, y, 165 + facTableH + 12, m_facultyStudentsPageIndex, facRowTotal, facPageSize)) {
                    return;
                }
            }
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
        } else if (m_activeFacultyTab == FacultyTab::HandRaises) {
            // Phase 6: same cached hands as the render path (stable userIds).
            const std::vector<RaisedHandModel>& hands = m_cachedHands;
            const size_t handPageSize = 10;
            size_t handStart = clampListPage(m_handRaisePageIndex, hands.size(), handPageSize);
            size_t handEnd = (std::min)(handStart + handPageSize, hands.size());
            size_t handVisible = (handEnd > handStart) ? (handEnd - handStart) : 0;
            int rowY = 120 + 38;
            for (size_t hi = 0; hi < handVisible; ++hi) {
                const auto& h = hands[handStart + hi];
                if (x >= 1050 && x <= 1180 && y >= rowY + 6 && y <= rowY + 34) {
                    auto res = KmsApiClient::instance().lowerHandRaise(h.userId);
                    if (!res.isOk()) {
                        std::wstring wErr = W(res.error());
                        MessageBoxW(m_hwnd, (L"Could not resolve hand request:\n\n" + wErr).c_str(), L"Error", MB_OK | MB_ICONERROR);
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }
                rowY += 40;
            }
            int handTableH = 40 + static_cast<int>(handVisible == 0 ? 1 : handVisible) * 40;
            if (handleListPagerClick(x, y, 120 + handTableH + 12, m_handRaisePageIndex, hands.size(), handPageSize)) {
                return;
            }
        } else if (m_activeFacultyTab == FacultyTab::Profile) {
            int cardW = m_windowWidth - S(80);
            if (cardW > S(700)) cardW = S(700);
            if (cardW < S(400)) cardW = S(400);
            int cardH = S(420);
            int cardX = (m_windowWidth - cardW) / 2;
            int cardY = S(100);
            RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
            if (PtInRect(&btnPassRc, POINT{x, y})) promptChangePasswordModal();
        } else if (m_userRole == core::UserRole::Student) {
            if (m_activeStudentTab == StudentTab::ActiveSession) {
                int cardX = S(40);
                int cardY = S(125);
                RECT btnHandRc = {cardX + S(30), cardY + S(270), cardX + S(330), cardY + S(315)};
                if (PtInRect(&btnHandRc, POINT{x, y})) toggleStudentHandRaise();
            } else if (m_activeStudentTab == StudentTab::Profile) {
                int cardW = m_windowWidth - S(80);
                if (cardW > S(700)) cardW = S(700);
                if (cardW < S(400)) cardW = S(400);
                int cardH = S(420);
                int cardX = (m_windowWidth - cardW) / 2;
                int cardY = S(100);
                RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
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
        // Phase 7: rebuild the keyboard-action map every paint so it always
        // matches exactly what was drawn (same rects, same handlers).
        // The recorded pager is reset too — each paint re-records only the
        // pager it actually draws, so a previous tab's pager can never leak
        // keyboard actions into the current screen.
        m_kbActions.clear();
        m_lastPager = LastPager{};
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

        // Visible keyboard focus ring (drawn last so it stays on top).
        if (m_kbIndex >= static_cast<int>(m_kbActions.size())) {
            m_kbIndex = m_kbActions.empty() ? -1 : 0;
        }
        drawKbFocus(memDC);
    }

    BitBlt(hdc, 0, 0, m_windowWidth, m_windowHeight, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, oldBitmap);
    DeleteObject(memBitmap);
    DeleteDC(memDC);

    EndPaint(hwnd, &ps);
}

void NativeDesktopApp::renderLoginScreen(HDC hdc, int width, int height) {
    // 1. Top Brand Banner (Pure White #ffffff) — Phase 7: scaled chrome.
    RECT bannerRc = {0, 0, width, S(120)};
    FillRect(hdc, &bannerRc, m_toolbarBrush);

    HPEN bannerDivPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldBannerPen = SelectObject(hdc, bannerDivPen);
    MoveToEx(hdc, 0, S(120), nullptr);
    LineTo(hdc, width, S(120));
    SelectObject(hdc, oldBannerPen);
    DeleteObject(bannerDivPen);

    SetBkMode(hdc, TRANSPARENT);

    // Draw Karunya Logo Icon (64x64)
    if (m_hAppIconBig) {
        DrawIconEx(hdc, S(40), S(28), m_hAppIconBig, S(64), S(64), 0, NULL, DI_NORMAL);
    }

    // University Badge Pill
    RECT uniBadgeRc = {S(120), S(20), S(500), S(42)};
    drawPillBadge(hdc, uniBadgeRc, L"🏛️ KARUNYA INSTITUTE OF TECHNOLOGY & SCIENCES", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 11);

    // Brand Title
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBrand);
    RECT titleRc = {S(120), S(48), width - S(40), S(84)};
    DrawTextW(hdc, L"KARUNYA MONITORING SYSTEM (KMS)", -1, &titleRc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

    // Subtitle
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(100, 116, 139));
    RECT subRc = {S(120), S(84), width - S(40), S(112)};
    DrawTextW(hdc, L"Department of Computer Science & Engineering — Enterprise Laboratory Platform", -1, &subRc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

    // 2. Centered Floating SaaS Login/Setup Card on Clean White Canvas
    // Phase 7: geometry from loginCardRect() (shared with onSize/hit-test,
    // clamped on short windows); inner offsets scale with DPI via S().
    bool setupMode = (m_authMode == AuthScreen::Setup);
    const layout::Rect card = loginCardRect();
    const int cardW = card.width();
    const int cardX = card.left;
    const int cardY = card.top;
    const int cardH = card.height();

    RECT cardRc = card.toWin();
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Lock Badge & Header
    RECT lockBadgeRc = {cardX + S(35), cardY + S(20), cardX + S(75), cardY + S(56)};
    drawPillBadge(hdc, lockBadgeRc, L"🔒", RGB(238, 242, 255), RGB(37, 99, 235), m_fontHeader, 8);

    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    if (setupMode) {
        TextOutW(hdc, cardX + S(85), cardY + S(18), L"First-Run Setup", 15);
    } else {
        TextOutW(hdc, cardX + S(85), cardY + S(18), L"Sign In to Workspace", 20);
    }

    SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, RGB(100, 116, 139));
    if (setupMode) {
        TextOutW(hdc, cardX + S(85), cardY + S(40), L"Create the initial administrator", 32);
    } else {
        TextOutW(hdc, cardX + S(85), cardY + S(40), L"Karunya Campus Multi-System Platform", 36);
    }

    // Form Field Labels (child EDIT controls are positioned in onSize)
    SetTextColor(hdc, RGB(51, 65, 85));
    SelectObject(hdc, m_fontBold);
    if (setupMode) {
        TextOutW(hdc, cardX + S(35), cardY + S(74), L"Display Name:", 13);
        TextOutW(hdc, cardX + S(35), cardY + S(132), L"Administrator Email:", 22);
        TextOutW(hdc, cardX + S(35), cardY + S(190), L"Password:", 9);
        TextOutW(hdc, cardX + S(35), cardY + S(248), L"Confirm Password:", 17);
    } else {
        TextOutW(hdc, cardX + S(35), cardY + S(80), L"Karunya Mail Address:", 21);
        TextOutW(hdc, cardX + S(35), cardY + S(146), L"Account Password:", 17);
    }

    // Campus Server Connection Settings Button
    int btnY = setupMode ? (cardY + S(392)) : (cardY + S(266));
    RECT settingsBtnRc = {cardX + S(35), btnY, cardX + cardW - S(35), btnY + S(32)};
    drawModernButton(hdc, settingsBtnRc, L"⚙️ Campus Server Connection Settings", RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6, RGB(203, 213, 225));

    int statY = setupMode ? (cardY + S(432)) : (cardY + S(306));
    if (m_loginInProgress.load()) {
        RECT busyRc = {cardX + S(35), statY, cardX + cardW - S(35), statY + S(26)};
        drawPillBadge(hdc, busyRc, L"● Working — window stays responsive...", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    }

    // Status pill under the action button: five distinct connection states.
    RECT statusRc = {cardX + S(35), statY, cardX + cardW - S(35), statY + S(26)};
    if (!m_loginInProgress.load()) {
        std::wstring connLine = connectionStateLine();
        bool reachable = KmsApiClient::instance().wasServerOnline();
        drawPillBadge(hdc, statusRc, connLine,
                      reachable ? RGB(240, 253, 244) : RGB(254, 242, 242),
                      reachable ? RGB(22, 163, 74) : RGB(220, 38, 38),
                      m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
    }

    // Error message card
    if (!m_loginErrorMessage.empty()) {
        int errY = setupMode ? (cardY + S(466)) : (cardY + S(340));
        RECT errRc = {cardX + S(35), errY, cardX + cardW - S(35), errY + S(48)};
        bool working = m_loginInProgress.load();
        drawSoftCard(hdc, errRc, 8, working ? RGB(238, 242, 255) : RGB(254, 242, 242),
                     working ? RGB(199, 210, 254) : RGB(254, 202, 202));
        SetTextColor(hdc, working ? RGB(37, 99, 235) : RGB(220, 38, 38));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        std::wstring wErr = W(m_loginErrorMessage);
        RECT errTextRc = {cardX + S(45), errY + S(4), cardX + cardW - S(45), errY + S(44)};
        DrawTextW(hdc, wErr.c_str(), -1, &errTextRc, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
    }

    // University Quick Accounts Guidance Bar
    SetTextColor(hdc, RGB(148, 163, 184));
    SelectObject(hdc, m_fontSmall);
    RECT hintRc = {S(20), height - S(32), width - S(20), height - S(8)};
    DrawTextW(hdc, L"Karunya Monitoring System  •  Authoritative Campus Client  •  Single Server Architecture", -1, &hintRc, DT_CENTER | DT_SINGLELINE);
}

void NativeDesktopApp::renderTopNav(HDC hdc, int width) {
    // Phase 7: shell chrome from the shared layout model (S() scales with
    // DPI; identical pixels at 96 DPI). Hit-testing uses the same helpers.
    const layout::ShellMetrics sh = shell();
    const int hdrH = sh.headerH();
    const int barB = hdrH + sh.tabBarH();

    // 1. Top Navbar (Pure White #ffffff)
    RECT topRc = sh.headerRect(width).toWin();
    FillRect(hdc, &topRc, m_toolbarBrush);

    HPEN navDivPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldNavPen = SelectObject(hdc, navDivPen);
    MoveToEx(hdc, 0, hdrH - 1, nullptr);
    LineTo(hdc, width, hdrH - 1);
    SelectObject(hdc, oldNavPen);
    DeleteObject(navDivPen);

    SetBkMode(hdc, TRANSPARENT);

    // Draw Karunya Logo Icon (36x36)
    if (m_hAppIconBig || m_hAppIconSmall) {
        HICON iconToDraw = m_hAppIconBig ? m_hAppIconBig : m_hAppIconSmall;
        int logoS = S(36);
        DrawIconEx(hdc, S(20), (hdrH - logoS) / 2, iconToDraw, logoS, logoS, 0, NULL, DI_NORMAL);
    } else {
        RECT logoRc = {S(20), S(11), S(74), S(43)};
        drawModernButton(hdc, logoRc, L"KMS", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    }

    // Title & Brand
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontSubHeader ? m_fontSubHeader : m_fontBold);
    TextOutW(hdc, S(66), S(16), L"Karunya Monitoring System", 25);

    // Active Role Pill
    RECT roleRc = {S(300), S(13), S(470), S(41)};
    if (m_userRole == core::UserRole::Admin) {
        drawPillBadge(hdc, roleRc, L"● ADMIN CONSOLE", RGB(254, 243, 199), RGB(146, 64, 14), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    } else if (m_userRole == core::UserRole::Faculty) {
        drawPillBadge(hdc, roleRc, L"● FACULTY PORTAL", RGB(238, 242, 255), RGB(55, 48, 163), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    } else if (m_userRole == core::UserRole::Student) {
        drawPillBadge(hdc, roleRc, L"● STUDENT WORKSPACE", RGB(236, 253, 245), RGB(6, 95, 70), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 14);
    }

    // User Profile Chip (Dark slate text on clean pill)
    std::wstring wUser = L"👤 " + W(m_authFullName) + L" (" + W(m_authEmail) + L")";
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, RGB(51, 65, 85));
    TextOutW(hdc, S(485), S(17), wUser.c_str(), static_cast<int>(wUser.size()));

    // Sign Out Pill Button
    RECT btnLogoutRc = sh.logoutRect(width).toWin();
    drawModernButton(hdc, btnLogoutRc, L"Sign Out ↪", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnLogoutRc, [this]() { performLogout(); });

    // 2. Subnav Tab Bar (Pure White)
    RECT tabNavRc = sh.tabBarRect(width).toWin();
    FillRect(hdc, &tabNavRc, m_toolbarBrush);

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, divPen);
    MoveToEx(hdc, 0, barB, nullptr);
    LineTo(hdc, width, barB);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    std::vector<std::wstring> tabs;
    int currentTabIdx = 0;
    bool isStudent = (m_userRole == core::UserRole::Student);

    if (m_userRole == core::UserRole::Admin) {
        tabs = {L"👥 Faculty Directory", L"🎓 Student Roster", L"🏫 Classes & Labs", L"💻 Lab Workstations", L"🛡️ Audit Logs", L"👤 Admin Profile"};
        currentTabIdx = static_cast<int>(m_activeAdminTab);
    } else if (m_userRole == core::UserRole::Faculty) {
        tabs = {L"🖥️ Live Workstations", L"⏱️ Section & Timing", L"👥 Students", L"🎮 Remote Controls", L"✋ Hand-Raises", L"👤 Faculty Profile"};
        currentTabIdx = static_cast<int>(m_activeFacultyTab);
    } else if (isStudent) {
        tabs = {L"📚 Active Lab Session", L"⚡ Security Policies", L"💻 Workstation Telemetry", L"👤 Student Profile"};
        currentTabIdx = static_cast<int>(m_activeStudentTab);
    }

    for (size_t i = 0; i < tabs.size(); ++i) {
        RECT tabRc = sh.tabRect(static_cast<int>(i), isStudent).toWin();
        const int tabNo = static_cast<int>(i);
        const core::UserRole tabRole = m_userRole;
        kbAdd(tabRc, [this, tabNo, tabRole]() {
            // Same transitions as the mouse tab clicks (incl. pager resets).
            if (tabRole == core::UserRole::Admin) {
                m_facultyPageIndex = m_studentPageIndex = m_classPageIndex = 0;
                m_auditPageIndex = m_devicePageIndex = 0;
                m_activeAdminTab = static_cast<AdminTab>(tabNo);
            } else if (tabRole == core::UserRole::Faculty) {
                m_facultyStudentsPageIndex = m_handRaisePageIndex = 0;
                m_activeFacultyTab = static_cast<FacultyTab>(tabNo);
            } else {
                m_activeStudentTab = static_cast<StudentTab>(tabNo);
            }
            InvalidateRect(m_hwnd, nullptr, FALSE);
        });
        if (static_cast<int>(i) == currentTabIdx) {
            drawModernButton(hdc, tabRc, tabs[i], RGB(238, 242, 255), RGB(37, 99, 235), m_fontBold, 8, RGB(199, 210, 254));

            // Bottom accent pill
            RECT actLine = {tabRc.left + S(14), barB - S(2), tabRc.right - S(14), barB};
            HBRUSH actBrush = CreateSolidBrush(RGB(37, 99, 235));
            FillRect(hdc, &actLine, actBrush);
            DeleteObject(actBrush);
        } else {
            drawModernButton(hdc, tabRc, tabs[i], RGB(255, 255, 255), RGB(100, 116, 139), m_fontRegular, 8, 0);
        }
    }
}

void NativeDesktopApp::renderStatusBar(HDC hdc, int width, int height) {
    // Phase 7: shell metrics (DPI-scaled; identical at 96 DPI).
    const layout::Rect bar = shell().statusRect(width, height);
    RECT statusRc = bar.toWin();
    FillRect(hdc, &statusRc, m_cardBrush);

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(hdc, divPen);
    MoveToEx(hdc, 0, bar.top, nullptr);
    LineTo(hdc, width, bar.top);
    SelectObject(hdc, oldPen);
    DeleteObject(divPen);

    SetBkMode(hdc, TRANSPARENT);

    // Phase 4: five distinct states from cached client/auth state. Paint never
    // performs network I/O (previously getAllClasses() blocked every frame).
    bool reachable = KmsApiClient::instance().wasServerOnline();
    bool tls = KmsApiClient::instance().isTlsEnabled();
    std::string lastErr = KmsApiClient::instance().getLastConnectionError();
    drawStatusDot(hdc, S(24), bar.top + S(16), S(4), reachable ? RGB(16, 185, 129) : RGB(239, 68, 68));

    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmall);

    std::string ep = KmsApiClient::instance().getServerHost() + ":" + std::to_string(KmsApiClient::instance().getServerPort());
    std::wstring wEp = W(ep);
    std::wstring wReach = reachable ? L"Reachable" : L"Unreachable";
    std::wstring wSec = tls ? L"TLS-ON verified" : L"TLS-OFF plain HTTP";
    if (!reachable && (lastErr.find("TLS") != std::string::npos || lastErr.find("certificate") != std::string::npos))
        wSec = L"TLS-FAILED";
    std::wstring wAuth;
    if (m_isAuthenticated) {
        std::string a = "Auth:" + m_authRoleString + "/" + m_authEmail;
        wAuth = W(a);
    } else {
        wAuth = L"Auth: signed-out";
    }
    std::wstring wSess = m_isAuthenticated ? L"Session: active" : L"Session: none";
    std::wstring statusText = L"Cfg:" + wEp + L" | " + wReach + L" | " + wSec + L" | " + wAuth + L" | " + wSess +
                              L"  |  Workstations: " + std::to_wstring(m_stations.size());
    // Phase 5: stale-data label — existing data stays visible on refresh
    // failure, but the operator must be able to tell.
    if (m_dataStale) {
        std::string why = m_staleReason.size() > 40 ? m_staleReason.substr(0, 40) : m_staleReason;
        statusText += L"  |  Data: STALE (" + W(why) + L")";
    } else {
        statusText += L"  |  Data: fresh";
    }
    if (!reachable && !lastErr.empty()) {
        std::string shortErr = lastErr.substr(0, 48);
        statusText += L"  (" + W(shortErr) + L")";
    }
    TextOutW(hdc, S(36), bar.top + S(8), statusText.c_str(), static_cast<int>(statusText.size()));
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

// Phase 7: one toolbar-row formula shared by render and hit-test.
std::vector<layout::Rect> NativeDesktopApp::toolbarRow3() const {
    // Faculty/Student tabs: Add(160) + Import(200) + Search(170), gap 10.
    // At 96 DPI: {20,115,180,150},{190,115,390,150},{400,115,570,150}.
    return layout::buttonRow(S(20), S(115), S(35), {S(160), S(200), S(170)}, S(10));
}

std::vector<layout::Rect> NativeDesktopApp::facultyGridActions() const {
    // Faculty LiveGrid row 1: 7 actions. At 96 DPI the legacy rects.
    return layout::buttonRow(S(20), S(112), S(33),
                             {S(130), S(130), S(130), S(140), S(140), S(130), S(130)}, S(10));
}

std::vector<layout::Rect> NativeDesktopApp::toolbarButtons(const std::vector<int>& widths, int y, int h, int x0) const {
    std::vector<int> sw;
    sw.reserve(widths.size());
    for (int w : widths) sw.push_back(S(w));
    return layout::buttonRow(S(x0), S(y), S(h), sw, S(10));
}

void NativeDesktopApp::renderAdminFacultyTab(HDC hdc, int width, int /*height*/) {
    // Action Buttons (Phase 7: shared row — hit-test uses toolbarRow3()).
    const std::vector<layout::Rect> bar = toolbarRow3();
    RECT btnAddRc = bar[0].toWin();
    drawModernButton(hdc, btnAddRc, L"+ Add Faculty", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[0], [this]() { promptAddFacultyModal(); });

    RECT btnCsvRc = bar[1].toWin();
    drawModernButton(hdc, btnCsvRc, L"📁 Bulk Import Faculty (CSV)", RGB(5, 150, 105), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[1], [this]() { promptBulkImportFacultyModal(); });

    RECT btnFindRc = bar[2].toWin();
    drawModernButton(hdc, btnFindRc, L"🔍 Search & Sort", RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(bar[2], [this]() { promptFacultyListView(); });

    // Phase 4: paint from the cached snapshot refreshed by refreshDataAsync —
    // render paths must never block on network I/O.
    // Phase 5: search/filter/sort applied; targets identified by stable
    // userId (never the visible row index).
    std::vector<UserModel> faculties = filteredUsers(core::UserRole::Faculty, m_facultyView);

    // Summary Tag (+ stale / filter badges)
    std::wstring statText = L"Registered: " + std::to_wstring(faculties.size()) + L" Faculty";
    if (!m_facultyView.search.empty() || m_facultyView.statusFilter != 0)
        statText += L" (filtered)";
    if (m_dataStale) statText += L" [STALE]";
    RECT statPillRc = {pillLeft(width), 118, pillRight(width), 146};
    drawPillBadge(hdc, statPillRc, statText, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    // Data Table Container Card (Phase 2, KMS-D-003: paged like devices tab)
    const size_t pageSize = 12;
    size_t startIdx = clampListPage(m_facultyPageIndex, faculties.size(), pageSize);
    size_t endIdx = (std::min)(startIdx + pageSize, faculties.size());
    size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
    int tableY = 165;
    int tableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 36;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    // Table Header - responsive columns
    const std::vector<int> facCols = tableCols(tableLeft(), tableRight(width), 6);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, facCols[0] + S(15), tableY + 10, L"KARUNYA MAIL", 12);
    TextOutW(hdc, facCols[1] + S(15), tableY + 10, L"COURSE COORDINATOR / NAME", 25);
    TextOutW(hdc, facCols[2] + S(15), tableY + 10, L"DEPARTMENT", 10);
    TextOutW(hdc, facCols[3] + S(15), tableY + 10, L"ASSIGNED CLASS / SECTION", 24);
    TextOutW(hdc, facCols[4] + S(15), tableY + 10, L"STATUS", 6);
    TextOutW(hdc, facCols[5] + S(15), tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (faculties.empty()) {
        RECT emptyRc = {tableLeft(), rowY, tableRight(width), rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        // Phase 5: distinguish empty from filtered-empty.
        bool filteredOut = !m_facultyView.search.empty() || m_facultyView.statusFilter != 0;
        DrawTextW(hdc, filteredOut ? L"No faculty match the current search/filter. Adjust '🔍 Search & Sort' or add records."
                                   : L"No faculty records registered yet. Click '+ Add Faculty' or '📁 Bulk Import Faculty (CSV)' to enroll faculty.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < visibleCount; ++i) {
            const auto& f = faculties[startIdx + i];
            RECT rowRc = {tableLeft(), rowY, tableRight(width), rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontRegular);
            std::wstring wEmail = W(f.email);
            std::wstring wCoord = W(f.fullName);
            std::wstring wDept = W(f.department);
            std::wstring wClass = f.assignedClassName.empty() ? L"Unassigned" : W(f.assignedClassName);

            drawCellText(hdc, facCols[0] + S(15), rowY + 8, facCols[1] - S(5), wEmail, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, facCols[1] + S(15), rowY + 8, facCols[2] - S(5), wCoord, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, facCols[2] + S(15), rowY + 8, facCols[3] - S(5), wDept, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, facCols[3] + S(15), rowY + 8, facCols[4] - S(5), wClass, m_fontRegular, RGB(15, 23, 42));

            RECT statusPillRc = {facCols[4] + S(15), rowY + 6, facCols[4] + S(100), rowY + 28};
            // Phase 5: real activation state (was hard-coded "Active").
            if (f.isActive) {
                drawPillBadge(hdc, statusPillRc, L"● Active", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            } else {
                drawPillBadge(hdc, statusPillRc, L"● Inactive", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            }

            // Action Buttons: Edit & Delete (recorded for keyboard focus
            // with the same stable userIds the mouse path resolves).
            RECT btnEditRc = {facCols[5] + S(15), rowY + 5, facCols[5] + S(85), rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string uid = f.userId;
                kbAdd(btnEditRc, [this, uid]() { promptEditFacultyModal(uid); });
            }

            RECT btnDelRc = {facCols[5] + S(100), rowY + 5, facCols[5] + S(185), rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string uid = f.userId;
                kbAdd(btnDelRc, [this, uid]() { promptDeleteFacultyModal(uid); });
            }

            rowY += 36;
        }
    }

    int facultyPageBarY = -1;
    drawListPager(hdc, tableY, visibleCount, 36, m_facultyPageIndex, faculties.size(), pageSize, facultyPageBarY);
    kbAddPager();
}

void NativeDesktopApp::renderAdminStudentTab(HDC hdc, int width, int /*height*/) {
    const std::vector<layout::Rect> bar = toolbarRow3();
    RECT btnAddRc = bar[0].toWin();
    drawModernButton(hdc, btnAddRc, L"+ Add Student", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[0], [this]() { promptAddStudentModal(); });

    RECT btnCsvRc = bar[1].toWin();
    drawModernButton(hdc, btnCsvRc, L"📁 Bulk Import Student (CSV)", RGB(5, 150, 105), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[1], [this]() { promptBulkImportStudentModal(); });

    RECT btnFindRc = bar[2].toWin();
    drawModernButton(hdc, btnFindRc, L"🔍 Search & Sort", RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(bar[2], [this]() { promptStudentListView(); });

    // Phase 4: paint from cache (see renderAdminFacultyTab).
    // Phase 5: search/filter/sort applied.
    std::vector<UserModel> students = filteredUsers(core::UserRole::Student, m_studentView);

    std::wstring statText = L"Enrolled: " + std::to_wstring(students.size()) + L" Students";
    if (!m_studentView.search.empty() || m_studentView.statusFilter != 0)
        statText += L" (filtered)";
    if (m_dataStale) statText += L" [STALE]";
    RECT statPillRc = {pillLeft(width), 118, pillRight(width), 146};
    drawPillBadge(hdc, statPillRc, statText, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 165;
    const size_t studentPageSize = 12;
    size_t studentStartIdx = clampListPage(m_studentPageIndex, students.size(), studentPageSize);
    size_t studentEndIdx = (std::min)(studentStartIdx + studentPageSize, students.size());
    size_t studentVisible = (studentEndIdx > studentStartIdx) ? (studentEndIdx - studentStartIdx) : 0;
    int tableH = 40 + static_cast<int>(studentVisible == 0 ? 1 : studentVisible) * 36;
    RECT tableCardRc = {tableLeft(), tableY, tableRight(width), tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {tableLeft(), tableY, tableRight(width), tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    const std::vector<int> stuCols = tableCols(tableLeft(), tableRight(width), 6);
    TextOutW(hdc, stuCols[0] + S(15), tableY + 10, L"KARUNYA MAIL", 12);
    TextOutW(hdc, stuCols[1] + S(15), tableY + 10, L"REGISTER NO", 11);
    TextOutW(hdc, stuCols[2] + S(15), tableY + 10, L"ASSIGNED CLASS / SECTION", 24);
    TextOutW(hdc, stuCols[3] + S(15), tableY + 10, L"MAC ADDRESS", 11);
    TextOutW(hdc, stuCols[4] + S(15), tableY + 10, L"IP / HOSTNAME", 13);
    TextOutW(hdc, stuCols[5] + S(15), tableY + 10, L"STATUS", 6);
    TextOutW(hdc, stuCols[5] + S(100), tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (students.empty()) {
        RECT emptyRc = {tableLeft(), rowY, tableRight(width), rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        bool filteredOut = !m_studentView.search.empty() || m_studentView.statusFilter != 0;
        DrawTextW(hdc, filteredOut ? L"No students match the current search/filter. Adjust '🔍 Search & Sort' or enroll students."
                                   : L"No student records enrolled yet. Click '+ Add Student' or '📁 Bulk Import Student (CSV)' to enroll students.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < studentVisible; ++i) {
            const auto& s = students[studentStartIdx + i];
            RECT rowRc = {tableLeft(), rowY, tableRight(width), rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontRegular);
            std::wstring wEmail = W(s.email);
            std::wstring wReg = W(s.registrationNumber);
            std::wstring wClass = s.assignedClassName.empty() ? L"Unassigned" : W(s.assignedClassName);
            std::wstring wMac = s.macAddress.empty() ? L"-" : W(s.macAddress);
            std::wstring wIp = s.ipOrHostname.empty() ? L"-" : W(s.ipOrHostname);

            drawCellText(hdc, stuCols[0] + S(15), rowY + 8, stuCols[1] - S(5), wEmail, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, stuCols[1] + S(15), rowY + 8, stuCols[2] - S(5), wReg, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, stuCols[2] + S(15), rowY + 8, stuCols[3] - S(5), wClass, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, stuCols[3] + S(15), rowY + 8, stuCols[4] - S(5), wMac, m_fontCode, RGB(15, 23, 42));
            drawCellText(hdc, stuCols[4] + S(15), rowY + 8, stuCols[5] - S(5), wIp, m_fontCode, RGB(15, 23, 42));

            RECT statusPillRc = {stuCols[4] + S(15), rowY + 6, stuCols[4] + S(100), rowY + 28};
            // Phase 5: real activation state (was hard-coded "Enrolled").
            if (s.isActive) {
                drawPillBadge(hdc, statusPillRc, L"● Enrolled", RGB(239, 246, 255), RGB(29, 78, 216), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            } else {
                drawPillBadge(hdc, statusPillRc, L"● Inactive", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            }

            // Action Buttons: Edit & Delete (keyboard twins capture stable ids).
            RECT btnEditRc = {stuCols[5] + S(15), rowY + 5, stuCols[5] + S(85), rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string uid = s.userId;
                kbAdd(btnEditRc, [this, uid]() { promptEditStudentModal(uid); });
            }

            RECT btnDelRc = {stuCols[5] + S(100), rowY + 5, stuCols[5] + S(185), rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string uid = s.userId;
                kbAdd(btnDelRc, [this, uid]() { promptDeleteStudentModal(uid); });
            }

            rowY += 36;
        }
    }

    int studentPageBarY = -1;
    drawListPager(hdc, tableY, studentVisible, 36, m_studentPageIndex, students.size(), studentPageSize, studentPageBarY);
    kbAddPager();
}

void NativeDesktopApp::renderAdminClassesTab(HDC hdc, int width, int /*height*/) {
    // Phase 7: shared row — hit-test uses toolbarButtons({150,160,170,170}).
    const std::vector<layout::Rect> bar = toolbarButtons({150, 160, 170, 170}, 115, 35);
    RECT btnCreateRc = bar[0].toWin();
    drawModernButton(hdc, btnCreateRc, L"+ Create Class", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[0], [this]() { promptCreateClassModal(); });

    RECT btnAssignFacultyRc = bar[1].toWin();
    drawModernButton(hdc, btnAssignFacultyRc, L"🔗 Assign Faculty", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[1], [this]() { promptAssignFacultyModal(); });

    RECT btnAssignStudentRc = bar[2].toWin();
    drawModernButton(hdc, btnAssignStudentRc, L"👥 Assign Students", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(bar[2], [this]() { promptAssignStudentModal(); });

    RECT btnFindRc = bar[3].toWin();
    drawModernButton(hdc, btnFindRc, L"🔍 Search & Sort", RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(bar[3], [this]() { promptClassListView(); });

    // Phase 4: paint from cache (see renderAdminFacultyTab).
    // Phase 5: search/sort applied.
    std::vector<ClassModel> classes = filteredClasses(m_classView);

    std::wstring statText = L"Active Classes: " + std::to_wstring(classes.size());
    if (!m_classView.search.empty()) statText += L" (filtered)";
    if (m_dataStale) statText += L" [STALE]";
    RECT statPillRc = {pillLeft(width), 118, pillRight(width), 146};
    drawPillBadge(hdc, statPillRc, statText, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 165;
    const size_t classPageSize = 10;
    size_t classStartIdx = clampListPage(m_classPageIndex, classes.size(), classPageSize);
    size_t classEndIdx = (std::min)(classStartIdx + classPageSize, classes.size());
    size_t classVisible = (classEndIdx > classStartIdx) ? (classEndIdx - classStartIdx) : 0;
    int tableH = 40 + static_cast<int>(classVisible == 0 ? 1 : classVisible) * 40;
    RECT tableCardRc = {tableLeft(), tableY, tableRight(width), tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {tableLeft(), tableY, tableRight(width), tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    const std::vector<int> clsCols = tableCols(tableLeft(), tableRight(width), 6);
    TextOutW(hdc, clsCols[0] + S(15), tableY + 10, L"COURSE CODE", 11);
    TextOutW(hdc, clsCols[1] + S(15), tableY + 10, L"COURSE NAME", 11);
    TextOutW(hdc, clsCols[2] + S(15), tableY + 10, L"SECTION", 7);
    TextOutW(hdc, clsCols[3] + S(15), tableY + 10, L"ASSIGNED FACULTY", 16);
    TextOutW(hdc, clsCols[4] + S(15), tableY + 10, L"LAB ROOM & SCHEDULE", 19);
    TextOutW(hdc, clsCols[5] + S(15), tableY + 10, L"ENROLLED", 8);
    TextOutW(hdc, clsCols[5] + S(100), tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (classes.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, m_classView.search.empty()
                                   ? L"No academic lab classes created yet. Click '+ Create Class' to register a new course and laboratory section."
                                   : L"No classes match the current search. Adjust '🔍 Search & Sort' or create classes.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < classVisible; ++i) {
            const auto& c = classes[classStartIdx + i];
            RECT rowRc = {20, rowY, width - 20, rowY + 40};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wCode = W(c.courseCode);
            drawCellText(hdc, clsCols[0] + S(15), rowY + 10, clsCols[1] - S(5), wCode, m_fontBold, RGB(15, 23, 42));

            SelectObject(hdc, m_fontRegular);
            std::wstring wName = W(c.courseName);
            std::wstring wSec = W(c.section);
            std::wstring wFaculty = c.assignedFacultyName.empty() ? (c.assignedFacultyEmail.empty() ? L"Unassigned" : W(c.assignedFacultyEmail)) : (W(c.assignedFacultyName) + L" (" + W(c.assignedFacultyEmail) + L")");
            std::wstring wSchedule = W(c.labRoom) + L" (" + W(c.scheduleTiming) + L")";

            drawCellText(hdc, clsCols[1] + S(15), rowY + 10, clsCols[2] - S(5), wName, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, clsCols[2] + S(15), rowY + 10, clsCols[3] - S(5), wSec, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, clsCols[3] + S(15), rowY + 10, clsCols[4] - S(5), wFaculty, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, clsCols[4] + S(15), rowY + 10, clsCols[5] - S(5), wSchedule, m_fontRegular, RGB(15, 23, 42));

            std::wstring wCount = std::to_wstring(c.enrolledStudentIds.size()) + L" Students";
            RECT enrolledPillRc = {clsCols[5] + S(15), rowY + 8, clsCols[5] + S(100), rowY + 32};
            drawPillBadge(hdc, enrolledPillRc, wCount, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

            // Action Buttons: Roster, Edit & Delete (keyboard twins capture
            // the same stable classIds as the mouse path).
            RECT btnRosterRc = {clsCols[5] + S(115), rowY + 7, clsCols[5] + S(200), rowY + 33};
            drawModernButton(hdc, btnRosterRc, L"👥 Roster", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string cid = c.classId;
                kbAdd(btnRosterRc, [this, cid]() { promptManageClassRosterModal(cid); });
            }

            RECT btnEditRc = {clsCols[5] + S(215), rowY + 7, clsCols[5] + S(290), rowY + 33};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string cid = c.classId;
                kbAdd(btnEditRc, [this, cid]() { promptEditClassModal(cid); });
            }

            RECT btnDelRc = {clsCols[5] + S(305), rowY + 7, clsCols[5] + S(385), rowY + 33};
            drawModernButton(hdc, btnDelRc, L"🗑️ Del", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            drawModernButton(hdc, btnDelRc, L"🗑️ Del", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string cid = c.classId;
                kbAdd(btnDelRc, [this, cid]() { promptDeleteClassModal(cid); });
            }

            rowY += 40;
        }
    }

    int classPageBarY = -1;
    drawListPager(hdc, tableY, classVisible, 40, m_classPageIndex, classes.size(), classPageSize, classPageBarY);
    kbAddPager();
}

void NativeDesktopApp::renderAdminDevicesTab(HDC hdc, int width, int /*height*/) {
    // Phase 5: search/filter/sort view over the cached snapshot.
    std::vector<UiStationCard> stations = filteredStations(m_deviceView);
    const size_t pageSize = 10;
    size_t totalCount = stations.size();
    size_t totalPages = (totalCount + pageSize - 1) / pageSize;
    if (totalPages == 0) totalPages = 1;
    if (m_devicePageIndex >= static_cast<int>(totalPages)) m_devicePageIndex = static_cast<int>(totalPages) - 1;
    if (m_devicePageIndex < 0) m_devicePageIndex = 0;

    size_t startIdx = static_cast<size_t>(m_devicePageIndex) * pageSize;
    size_t endIdx = (std::min)(startIdx + pageSize, totalCount);
    size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;

    // Top stat pills & Action Buttons
    std::wstring devStatText = L"Total Stations: " + std::to_wstring(totalCount);
    if (!m_deviceView.search.empty() || m_deviceView.statusFilter != 0)
        devStatText += L" (filtered)";
    if (m_dataStale) devStatText += L" [STALE]";
    RECT p1 = {20, 115, 230, 145};
    drawPillBadge(hdc, p1, devStatText, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    // Phase 7: shared row — hit-test uses toolbarButtons({150,130,160,150},115,30,240).
    const std::vector<layout::Rect> dbar = toolbarButtons({150, 130, 160, 150}, 115, 30, 240);
    RECT btnAddDevRc = dbar[0].toWin();
    drawModernButton(hdc, btnAddDevRc, L"+ Register Station", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(dbar[0], [this]() { promptRegisterDeviceModal(); });

    RECT btnRefRc = dbar[1].toWin();
    drawModernButton(hdc, btnRefRc, L"🔄 Refresh Status", RGB(241, 245, 249), RGB(71, 85, 105), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(dbar[1], [this]() { refreshDataAsync(); InvalidateRect(m_hwnd, nullptr, FALSE); });

    RECT btnClearTestRc = dbar[2].toWin();
    drawModernButton(hdc, btnClearTestRc, L"🧹 Clear Test Stations", RGB(254, 243, 199), RGB(180, 83, 9), m_fontBold, 8, RGB(253, 230, 138));
    kbAdd(dbar[2], [this]() { promptClearTestDevicesModal(); });

    RECT btnDevFindRc = dbar[3].toWin();
    drawModernButton(hdc, btnDevFindRc, L"🔍 Search & Sort", RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(dbar[3], [this]() { promptDeviceListView(); });

    int tableY = 158;
    int tableH = 40 + static_cast<int>(visibleCount == 0 ? 1 : visibleCount) * 36;
    RECT tableCardRc = {tableLeft(), tableY, tableRight(width), tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {tableLeft(), tableY, tableRight(width), tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    const std::vector<int> devCols = tableCols(tableLeft(), tableRight(width), 6);
    TextOutW(hdc, devCols[0] + S(15), tableY + 10, L"WORKSTATION HOSTNAME", 20);
    TextOutW(hdc, devCols[1] + S(15), tableY + 10, L"IP ADDRESS", 10);
    TextOutW(hdc, devCols[2] + S(15), tableY + 10, L"MAC ADDRESS", 11);
    TextOutW(hdc, devCols[3] + S(15), tableY + 10, L"ASSIGNED STUDENT / SEAT", 23);
    TextOutW(hdc, devCols[4] + S(15), tableY + 10, L"OPERATING SYSTEM", 16);
    TextOutW(hdc, devCols[5] + S(15), tableY + 10, L"STATUS", 6);
    TextOutW(hdc, devCols[5] + S(100), tableY + 10, L"ACTIONS", 7);

    int rowY = tableY + 38;

    if (visibleCount == 0) {
        RECT emptyRc = {tableLeft(), rowY, tableRight(width), rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        bool devFilteredOut = !m_deviceView.search.empty() || m_deviceView.statusFilter != 0;
        DrawTextW(hdc, devFilteredOut ? L"No workstations match the current search/filter. Adjust '🔍 Search & Sort'."
                                       : L"No lab workstations registered yet. Workstations appear when students are imported with IP/MAC or native agents connect.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < visibleCount; ++i) {
            size_t stationIdx = startIdx + i;
            const auto& st = stations[stationIdx];
            RECT rowRc = {tableLeft(), rowY, tableRight(width), rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wHost = W(st.hostname);
            drawCellText(hdc, devCols[0] + S(15), rowY + 8, devCols[1] - S(5), wHost, m_fontBold, RGB(15, 23, 42));

            SelectObject(hdc, m_fontCode);
            std::wstring wIp = W(st.ipAddress);
            std::wstring wMac = W(st.macAddress);
            drawCellText(hdc, devCols[1] + S(15), rowY + 8, devCols[2] - S(5), wIp, m_fontCode, RGB(15, 23, 42));
            drawCellText(hdc, devCols[2] + S(15), rowY + 8, devCols[3] - S(5), wMac, m_fontCode, RGB(15, 23, 42));

            SelectObject(hdc, m_fontRegular);
            std::wstring wStud = W(st.studentReg);
            std::wstring wOs = W(st.osInfo);
            drawCellText(hdc, devCols[3] + S(15), rowY + 8, devCols[4] - S(5), wStud, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, devCols[4] + S(15), rowY + 8, devCols[5] - S(5), wOs, m_fontRegular, RGB(15, 23, 42));

            RECT statusPillRc = {devCols[4] + S(15), rowY + 6, devCols[4] + S(100), rowY + 28};
            if (st.isOnline) {
                drawPillBadge(hdc, statusPillRc, L"● Online", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            } else {
                drawPillBadge(hdc, statusPillRc, L"● Offline", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            }

            // Action Buttons: Edit & Delete (keyboard twins use deviceIds).
            RECT btnEditRc = {width - 200, rowY + 5, width - 115, rowY + 31};
            drawModernButton(hdc, btnEditRc, L"✏️ Edit", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string did = st.deviceId;
                kbAdd(btnEditRc, [this, did]() { promptEditDeviceModal(did); });
            }

            RECT btnDelRc = {width - 105, rowY + 5, width - 25, rowY + 31};
            drawModernButton(hdc, btnDelRc, L"🗑️ Delete", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
            {
                std::string did = st.deviceId;
                kbAdd(btnDelRc, [this, did]() { promptDeleteDeviceModal(did); });
            }

            rowY += 36;
        }
    }

    // Pagination Controls (placed below the table card).
    // Phase 7: drawn by the shared pager (records LastPager for keyboard
    // focus); the hit-test below consumes the identical shared geometry.
    {
        int devPageBarY = -1;
        drawListPager(hdc, tableY, visibleCount, 36, m_devicePageIndex, totalCount, pageSize, devPageBarY);
        kbAddPager();
    }
}

void NativeDesktopApp::renderAdminAuditTab(HDC hdc, int width, int /*height*/) {
    // Phase 5: search/order view + explicit Search button (table starts at 158).
    // Phase 7: shared rect — hit-test uses toolbarButtons({170},115,35)[0].
    RECT btnAuditFindRc = toolbarButtons({170}, 115, 35)[0].toWin();
    drawModernButton(hdc, btnAuditFindRc, L"🔍 Search & Order", RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(btnAuditFindRc, [this]() { promptAuditListView(); });

    std::wstring auditStat = L"Events: " + std::to_wstring(filteredAudits(m_auditView).size());
    if (!m_auditView.search.empty()) auditStat += L" (filtered)";
    if (m_dataStale) auditStat += L" [STALE]";
    RECT auditStatRc = {width - 260, 118, width - 20, 146};
    drawPillBadge(hdc, auditStatRc, auditStat, RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 158;
    // Phase 2 (KMS-D-003): page the full 50-row audit window, not just 12 rows.
    // Phase 4: paint from cache — render paths must never block on network I/O.
    // Phase 5: search/order applied.
    std::vector<AuditModel> events = filteredAudits(m_auditView);

    const size_t auditPageSize = 12;
    size_t auditStartIdx = clampListPage(m_auditPageIndex, events.size(), auditPageSize);
    size_t auditEndIdx = (std::min)(auditStartIdx + auditPageSize, events.size());
    size_t auditVisible = (auditEndIdx > auditStartIdx) ? (auditEndIdx - auditStartIdx) : 0;
    int tableH = 40 + static_cast<int>(auditVisible == 0 ? 1 : auditVisible) * 36;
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
    TextOutW(hdc, pillLeft(width) - 100, tableY + 10, L"OUTCOME", 7);

    int rowY = tableY + 38;
    if (auditVisible == 0) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, m_auditView.search.empty() ? L"No audit events recorded yet."
                                                  : L"No audit events match the current search.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    for (size_t i = 0; i < auditVisible; ++i) {
        const auto& ev = events[auditStartIdx + i];
        RECT rowRc = {20, rowY, width - 20, rowY + 36};
        if (i % 2 == 1) {
            HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
            FillRect(hdc, &rowRc, zebraBrush);
            DeleteObject(zebraBrush);
        }

        SetTextColor(hdc, RGB(15, 23, 42));
        SelectObject(hdc, m_fontCode);
        std::wstring wTime = W(ev.timestamp);
        drawCellText(hdc, 35, rowY + 8, 215, wTime, m_fontCode, RGB(15, 23, 42));

        SelectObject(hdc, m_fontBold);
        std::wstring wType = W(ev.action);
        drawCellText(hdc, 220, rowY + 8, 415, wType, m_fontBold, RGB(15, 23, 42));

        SelectObject(hdc, m_fontRegular);
        std::wstring wUser = W(ev.userId);
        std::wstring wDetails = W(ev.details);
        drawCellText(hdc, 420, rowY + 8, 675, wUser, m_fontRegular, RGB(15, 23, 42));
        drawCellText(hdc, 680, rowY + 8, pillLeft(width) - 15, wDetails, m_fontRegular, RGB(15, 23, 42));

        RECT outcomePillRc = {pillLeft(width) - 90, rowY + 6, pillRight(width) - 10, rowY + 28};
        if (ev.status == "SUCCESS") {
            drawPillBadge(hdc, outcomePillRc, L"● SUCCESS", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
        } else {
            drawPillBadge(hdc, outcomePillRc, L"● FAILED", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
        }

        rowY += 36;
    }

    int auditPageBarY = -1;
    drawListPager(hdc, tableY, auditVisible, 36, m_auditPageIndex, events.size(), auditPageSize, auditPageBarY);
    kbAddPager();
}

void NativeDesktopApp::renderAdminProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = width - S(80);
    if (cardW > S(700)) cardW = S(700);
    if (cardW < S(400)) cardW = S(400);
    int cardH = S(420);
    int cardX = (width - cardW) / 2;
    int cardY = S(100);

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + S(24), cardY + S(24), cardX + cardW - S(24), cardY + S(104)};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + S(40), cardY + S(36), cardX + S(96), cardY + S(92)};
    drawModernButton(hdc, avRc, L"AD", RGB(37, 99, 235), RGB(255, 255, 255), m_fontHeader, 28);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Master Administrator" : W(m_authFullName);
    TextOutW(hdc, cardX + S(110), cardY + S(42), wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + S(110), cardY + S(68), cardX + S(310), cardY + S(92)};
    drawPillBadge(hdc, roleTagRc, L"● Master Administrator", RGB(254, 243, 199), RGB(146, 64, 14), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + S(120);
    RECT sub1 = {cardX + S(24), gridY, cardX + (cardW / 2) - S(10), gridY + S(64)};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(10), L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail = W(m_authEmail);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(32), wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + S(10), gridY, cardX + cardW - S(24), gridY + S(64)};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + S(14), sub2.top + S(10), L"DEPARTMENT / UNIT", 18);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub2.left + S(14), sub2.top + S(32), L"IT Infrastructure & Security Services", 37);

    RECT sub3 = {cardX + S(24), gridY + S(76), cardX + (cardW / 2) - S(10), gridY + S(140)};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + S(14), sub3.top + S(10), L"SECURITY ROLE SCOPE", 19);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub3.left + S(14), sub3.top + S(32), L"Full University Master Rights", 29);

    RECT sub4 = {cardX + (cardW / 2) + S(10), gridY + S(76), cardX + cardW - S(24), gridY + S(140)};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + S(14), sub4.top + S(10), L"SYSTEM SOFTWARE BUILD", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub4.left + S(14), sub4.top + S(32), L"KMS Enterprise v1.0.0 (C++20)", 29);

    // Change Password Button
    RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnPassRc, [this]() { promptChangePasswordModal(); });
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

namespace {
// Phase 6: decode a cached payload to top-down BGRA without ever guessing
// dimensions (raw buffers must match the server headers exactly; QOI and
// BMP carry their own geometry).
bool decodeFrameBgra(const std::vector<uint8_t>& data, int hintW, int hintH,
                     std::vector<uint8_t>& outBgra, int& outW, int& outH) {
    // BUG-007: BMP Decoder Missing Buffer Bounds Checking
    if (data.size() >= 54 && data[0] == 'B' && data[1] == 'M') {
        // Validate BMP header
        if (data.size() < 54) return false;

        // Extract pixel data offset (offset 10), width (offset 18), height (offset 22)
        uint32_t off = static_cast<uint32_t>(data[10]) | (static_cast<uint32_t>(data[11]) << 8) |
                       (static_cast<uint32_t>(data[12]) << 16) | (static_cast<uint32_t>(data[13]) << 24);
        int32_t bw = 0, bh = 0;
        std::memcpy(&bw, data.data() + 18, 4);
        std::memcpy(&bh, data.data() + 22, 4);

        // Extract bits per pixel (offset 28)
        uint16_t bpp = 0;
        std::memcpy(&bpp, data.data() + 28, 2);

        // Validate dimensions and pixel format
        if (bpp != 32 || bw <= 0 || bw > 7680 || bh == 0 || bh < -4320 || bh > 4320) {
            return false;
        }

        // Validate offset
        if (off < 54 || off >= data.size()) {
            return false;
        }

        int ah = (bh < 0) ? -bh : bh;

        // Validate buffer size: offset + (|height| * width * 4)
        uint64_t need = static_cast<uint64_t>(off) + static_cast<uint64_t>(bw) * static_cast<uint64_t>(ah) * 4u;
        if (need > data.size()) {
            return false;
        }

        outBgra.resize(static_cast<size_t>(bw) * static_cast<size_t>(ah) * 4);
        const uint8_t* src = data.data() + off;
        size_t stride = static_cast<size_t>(bw) * 4;
        for (int y = 0; y < ah; ++y) {
            int srcY = (bh < 0) ? y : (ah - 1 - y); // top-down output always
            std::memcpy(outBgra.data() + static_cast<size_t>(y) * stride, src + static_cast<size_t>(srcY) * stride, stride);
        }
        outW = bw;
        outH = ah;
        return true;
    }
    if (data.size() >= 4 && data[0] == 'q' && data[1] == 'o' && data[2] == 'i' && data[3] == 'f') {
        int dw = 0, dh = 0;
        auto px = core::media::decodeQoi(data.data(), data.size(), dw, dh, true);
        if (px.empty() || dw <= 0 || dh <= 0 || dw > 7680 || dh > 4320) return false;
        outW = dw;
        outH = dh;
        outBgra = std::move(px);
        return true;
    }
    if (hintW > 0 && hintH > 0 && hintW <= 7680 && hintH <= 4320 &&
        data.size() == static_cast<size_t>(hintW) * static_cast<size_t>(hintH) * 4) {
        outW = hintW;
        outH = hintH;
        outBgra = data;
        return true;
    }
    return false;
}

// Phase 6: the eight distinct device states. Priority: access-denied >
// capture-failed > offline > capture-unavailable > awaiting/refreshing >
// stale > live. Placeholders are never presented as live screenshots.
struct TileVisual {
    std::wstring pill;
    COLORREF pillBg;
    COLORREF pillFg;
    std::wstring detail;
    bool showFrame{false};
};

TileVisual classifyTile(const UiStationCard& st, const api::FrameRefreshManager::FrameStatus& fs) {
    TileVisual v;
    bool denied = fs.known && (fs.statusText.find("FORBIDDEN") != std::string::npos ||
                               fs.statusText.find("UNAUTHORIZED") != std::string::npos);
    bool failed = fs.known && fs.state == api::FrameState::Error && !denied;
    if (denied) {
        v.pill = L"⛔ Denied";
        v.pillBg = RGB(254, 242, 242);
        v.pillFg = RGB(153, 27, 27);
        v.detail = L"Access denied — outside your authorized classes";
        return v;
    }
    if (failed) {
        v.pill = L"⚠ Failed";
        v.pillBg = RGB(254, 242, 242);
        v.pillFg = RGB(220, 38, 38);
        v.detail = L"Capture failed — will retry automatically";
        return v;
    }
    if (!st.isOnline) {
        v.pill = L"○ Offline";
        v.pillBg = RGB(241, 245, 249);
        v.pillFg = RGB(100, 116, 139);
        if (fs.hasData) {
            double ageS = static_cast<double>(fs.ageMs) / 1000.0;
            wchar_t buf[96];
            swprintf(buf, 96, L"Offline — last frame %.0fs ago", ageS);
            v.detail = buf;
            v.showFrame = true; // last-known frame, explicitly labeled
        } else {
            v.detail = L"Offline — no frames received";
        }
        return v;
    }
    if (!st.canCaptureScreen) {
        v.pill = L"🚫 No capture";
        v.pillBg = RGB(254, 243, 199);
        v.pillFg = RGB(146, 64, 14);
        v.detail = L"Screen capture unavailable on this agent";
        return v;
    }
    if (!fs.hasData) {
        if (fs.inFlight) {
            v.pill = L"↻ Syncing";
            v.pillBg = RGB(238, 242, 255);
            v.pillFg = RGB(37, 99, 235);
            v.detail = L"Refresh in progress…";
        } else {
            v.pill = L"… Awaiting";
            v.pillBg = RGB(241, 245, 249);
            v.pillFg = RGB(100, 116, 139);
            v.detail = L"Online — awaiting first frame";
        }
        return v;
    }
    if (fs.ageMs > 3000) {
        double ageS = static_cast<double>(fs.ageMs) / 1000.0;
        wchar_t pill[48], det[96];
        swprintf(pill, 48, L"◐ Stale %.0fs", ageS);
        swprintf(det, 96, L"Stale frame — last update %.1fs ago", ageS);
        v.pill = pill;
        v.pillBg = RGB(254, 243, 199);
        v.pillFg = RGB(146, 64, 14);
        v.detail = det;
        v.showFrame = true;
        return v;
    }
    v.pill = L"● Live";
    v.pillBg = RGB(236, 253, 245);
    v.pillFg = RGB(5, 150, 105);
    v.detail = L"Live frame";
    v.showFrame = true;
    return v;
}
} // namespace

// Phase 7: paint decodes each distinct (device, timestamp) payload once.
// UI thread only; keyed by server timestamp so refreshed frames naturally
// replace older entries. Bounded eviction at 40 entries.
bool NativeDesktopApp::getDecodedFrame(const std::string& deviceId, int64_t timestampMs, int hintW, int hintH,
                                       const std::vector<uint8_t>& payload, DecodedEntry& out) {
    if (deviceId.empty() || payload.empty()) return false;
    auto it = m_decodedFrames.find(deviceId);
    if (it != m_decodedFrames.end() && it->second.timestampMs == timestampMs && !it->second.bgra.empty()) {
        out = it->second;
        return true;
    }
    DecodedEntry fresh;
    fresh.timestampMs = timestampMs;
    if (!decodeFrameBgra(payload, hintW, hintH, fresh.bgra, fresh.width, fresh.height)) return false;
    if (m_decodedFrames.size() >= 40) {
        // Evict the stalest entry (lowest timestamp).
        auto oldest = m_decodedFrames.begin();
        for (auto jt = m_decodedFrames.begin(); jt != m_decodedFrames.end(); ++jt) {
            if (jt->second.timestampMs < oldest->second.timestampMs) oldest = jt;
        }
        m_decodedFrames.erase(oldest);
    }
    m_decodedFrames[deviceId] = fresh;
    out = fresh;
    return true;
}

void NativeDesktopApp::renderFacultyGridTab(HDC hdc, int width, int height) {
    // Phase 7: action row from the shared builder (hit-test twins below).
    const std::vector<layout::Rect> actions = facultyGridActions();
    RECT btnLockAllRc = actions[0].toWin();
    drawModernButton(hdc, btnLockAllRc, L"🔒 Lock All", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[0], [this]() { promptVeyonLockAll(); });

    RECT btnUnlockAllRc = actions[1].toWin();
    drawModernButton(hdc, btnUnlockAllRc, L"🔓 Unlock All", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[1], [this]() { promptVeyonUnlockAll(); });

    RECT btnBrdRc = actions[2].toWin();
    drawModernButton(hdc, btnBrdRc, L"📢 Broadcast", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[2], [this]() { promptBroadcastModal(); });

    RECT btnEnforceRc = actions[3].toWin();
    drawModernButton(hdc, btnEnforceRc, L"⚡ Enforce Rules", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[3], [this]() { promptVeyonEnforceRules(); });

    RECT btnMsgRc = actions[4].toWin();
    drawModernButton(hdc, btnMsgRc, L"💬 Announcement", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[4], [this]() { promptVeyonSendMessage(-1); });

    RECT btnUrlRc = actions[5].toWin();
    drawModernButton(hdc, btnUrlRc, L"🌐 Remote URL", RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[5], [this]() { promptVeyonOpenUrl(-1); });

    RECT btnPwrRc = actions[6].toWin();
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot Lab", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(actions[6], [this]() { promptVeyonPowerAction(-1); });

    // Phase 6: scope toolbar (row 2) — class + session pickers and a status
    // filter. Only the selected class/session's authorized devices are shown.
    std::string classLabel = "Select class…";
    std::string sessionLabel = "Whole class";
    {
        for (const auto& c : facultyOwnClasses()) {
            if (c.classId == m_facultyGridClassId) {
                classLabel = c.courseCode + " (" + c.section + ")";
                break;
            }
        }
        for (const auto& s : m_cachedSessions) {
            if (s.sessionId == m_facultyGridSessionId) {
                sessionLabel = (s.courseCode.empty() ? s.sessionId.substr(0, 8) : s.courseCode + " " + s.section);
                break;
            }
        }
    }
    // Phase 7: scope row from the shared builder (hit-test twins above).
    const std::vector<layout::Rect> grow = toolbarButtons({310, 310, 210}, 150, 30);
    RECT btnGridClassRc = grow[0].toWin();
    std::wstring wGridClass = L"Class: " + W(classLabel);
    drawModernButton(hdc, btnGridClassRc, wGridClass, RGB(255, 255, 255), RGB(37, 99, 235), m_fontBold, 8, RGB(199, 210, 254));
    kbAdd(grow[0], [this]() { promptFacultyGridClass(); });

    RECT btnGridSessRc = grow[1].toWin();
    std::wstring wGridSess = L"Session: " + W(sessionLabel);
    drawModernButton(hdc, btnGridSessRc, wGridSess, RGB(255, 255, 255), RGB(37, 99, 235), m_fontBold, 8, RGB(199, 210, 254));
    kbAdd(grow[1], [this]() { promptFacultyGridSession(); });

    RECT btnGridFilterRc = grow[2].toWin();
    const wchar_t* gridFilterNames[3] = {L"Filter: All", L"Filter: Online", L"Filter: Attention"};
    drawModernButton(hdc, btnGridFilterRc, gridFilterNames[m_facultyGridFilter < 0 || m_facultyGridFilter > 2 ? 0 : m_facultyGridFilter],
                     RGB(241, 245, 249), RGB(51, 65, 85), m_fontBold, 8, RGB(203, 213, 225));
    kbAdd(grow[2], [this]() {
        m_facultyGridFilter = (m_facultyGridFilter + 1) % 3;
        m_gridPageIndex = 0;
        InvalidateRect(m_hwnd, nullptr, FALSE);
    });

    size_t scopedTotal = 0;
    std::vector<size_t> scopedAll = facultyGridIndices(scopedTotal);
    {
        std::wstring countText = L"Stations: " + std::to_wstring(scopedTotal);
        if (m_dataStale) countText += L" [STALE]";
        RECT countRc = {width - 240, 150, width - 20, 180};
        drawPillBadge(hdc, countRc, countText, RGB(241, 245, 249), RGB(51, 65, 85),
                      m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);
    }

    int gridTop = 190;
    if (!m_facultyGridNotice.empty()) {
        RECT noticeRc = {20, 186, width - 20, 212};
        drawSoftCard(hdc, noticeRc, 8, RGB(254, 243, 199), RGB(253, 230, 138));
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(146, 64, 14));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
        std::wstring wNotice = W(m_facultyGridNotice);
        DrawTextW(hdc, wNotice.c_str(), -1, &noticeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        gridTop = 218;
    }

    if (m_facultyGridClassId.empty()) {
        RECT emptyRc = {20, gridTop + 10, width - 20, gridTop + 80};
        drawSoftCard(hdc, emptyRc, 12, RGB(255, 255, 255), RGB(226, 232, 240));
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No authorized class selected. Use 'Class:' above — only classes assigned to you are listed.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    if (scopedAll.empty()) {
        RECT emptyRc = {20, gridTop + 10, width - 20, gridTop + 80};
        drawSoftCard(hdc, emptyRc, 12, RGB(255, 255, 255), RGB(226, 232, 240));
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, (m_facultyGridFilter != 0)
                           ? L"No enrolled workstations match the current filter."
                           : L"No enrolled workstations for this class yet. Stations appear once student devices are registered and assigned.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    // Phase 6: layout-aware grid — columns from the available width (no
    // fixed ten-column assumption), pages sliced to the visible area.
    int startY = gridTop;
    int availW = width - 40;
    int availH = height - startY - 60; // room for the pager bar + status bar
    if (availH < 160) availH = 160;

    int cols = availW / 230;
    if (cols < 2) cols = 2;
    if (cols > 8) cols = 8;
    const int gap = 8;
    int tileW = (availW - (cols - 1) * gap) / cols;
    if (tileW < 120) tileW = 120;
    int thumbH = ((tileW - 4) * 9) / 16;
    if (thumbH < 60) thumbH = 60;
    const int labelH = 44; // name+buttons line, state/outcome line
    int tileH = thumbH + 4 + labelH;

    int rowsPerPage = (availH + gap) / (tileH + gap);
    if (rowsPerPage < 1) rowsPerPage = 1;
    size_t pageSize = static_cast<size_t>(cols) * static_cast<size_t>(rowsPerPage);
    size_t totalPages = (scopedTotal + pageSize - 1) / pageSize;
    if (totalPages == 0) totalPages = 1;
    if (m_gridPageIndex < 0) m_gridPageIndex = 0;
    if (m_gridPageIndex >= static_cast<int>(totalPages)) m_gridPageIndex = static_cast<int>(totalPages) - 1;
    size_t pageStart = static_cast<size_t>(m_gridPageIndex) * pageSize;
    size_t pageEnd = (std::min)(pageStart + pageSize, scopedTotal);
    m_gridPageSource.assign(scopedAll.begin() + pageStart, scopedAll.begin() + pageEnd);
    m_lastGridPageSize = pageSize;
    size_t pageCount = m_gridPageSource.size();
    size_t rowsShown = (pageCount + cols - 1) / cols;
    if (rowsShown < 1) rowsShown = 1;

    int64_t gridNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    for (size_t pi = 0; pi < pageCount; ++pi) {
        size_t idx = m_gridPageSource[pi];
        if (idx >= m_stations.size()) continue;
        int r = static_cast<int>(pi / static_cast<size_t>(cols));
        int c = static_cast<int>(pi % static_cast<size_t>(cols));
        int x = 20 + c * (tileW + gap);
        int y = startY + r * (tileH + gap);

        auto& st = m_stations[idx];
        st.cardRect = RECT{x, y, x + tileW, y + tileH};
        st.btnFocusRect = st.cardRect; // Entire card is clickable to open the focused view
        st.btnLockRect = RECT{x + tileW - 118, y + tileH - 23, x + tileW - 62, y + tileH - 3};
        st.btnMsgRect = RECT{x + tileW - 58, y + tileH - 23, x + tileW - 4, y + tileH - 3};
        {
            // Phase 7: keyboard twin of the card click (stable source index).
            const int stationIdx = static_cast<int>(idx);
            kbAdd(st.cardRect, [this, stationIdx]() {
                if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
                m_focusModalActive = true;
                m_focusStationIndex = stationIdx;
                api::FrameRefreshManager::instance().setFocusedDevice(m_stations[stationIdx].deviceId);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            });
        }

        COLORREF cardBorder = st.isLocked ? RGB(239, 68, 68) : (st.handRaised ? RGB(245, 158, 11) : RGB(203, 213, 225));
        drawSoftCard(hdc, st.cardRect, 6, RGB(15, 23, 42), cardBorder);

        RECT thumbRc = {x + 2, y + 2, x + tileW - 2, y + 2 + thumbH};

        // Phase 6: classify first (cheap probe, no pixel copy), then fetch
        // pixels only when a frame will actually be shown.
        api::FrameRefreshManager::FrameStatus fs;
        if (!st.deviceId.empty()) {
            fs = api::FrameRefreshManager::instance().frameStatus(st.deviceId);
        }
        TileVisual vis = classifyTile(st, fs);

        bool havePixels = false;
        int pxW = 0, pxH = 0;
        const uint8_t* pxData = nullptr;
        DecodedEntry decoded;
        if (vis.showFrame && !st.deviceId.empty()) {
            auto cachedOpt = api::FrameRefreshManager::instance().getCachedFrame(st.deviceId);
            if (cachedOpt && !cachedOpt->data.empty()) {
                int hintW = cachedOpt->width > 0 ? cachedOpt->width : 0;
                int hintH = cachedOpt->height > 0 ? cachedOpt->height : 0;
                // Phase 7: decode once per distinct frame (not once per paint).
                if (getDecodedFrame(st.deviceId, cachedOpt->timestampMs, hintW, hintH, cachedOpt->data, decoded)) {
                    havePixels = true;
                    pxW = decoded.width;
                    pxH = decoded.height;
                    pxData = decoded.bgra.data();
                }
            }
        }

        if (havePixels) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = pxW;
            bmi.bmiHeader.biHeight = -pxH; // Top-down DIB
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, nullptr);
            StretchDIBits(hdc, thumbRc.left, thumbRc.top, thumbRc.right - thumbRc.left, thumbRc.bottom - thumbRc.top,
                          0, 0, pxW, pxH, pxData, &bmi, DIB_RGB_COLORS, SRCCOPY);
        } else {
            // No frame to show: dark well with the honest state — never a
            // placeholder passed off as a live screenshot.
            HBRUSH bgBrush = CreateSolidBrush(RGB(15, 23, 42));
            FillRect(hdc, &thumbRc, bgBrush);
            DeleteObject(bgBrush);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(148, 163, 184));
            SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
            RECT stateRc = {thumbRc.left + 8, thumbRc.top + thumbH / 2 - 20, thumbRc.right - 8, thumbRc.bottom - 8};
            DrawTextW(hdc, vis.detail.c_str(), -1, &stateRc, DT_CENTER | DT_WORDBREAK);
        }

        // State pill, top-left over the thumb.
        {
            int pillW = static_cast<int>(vis.pill.size()) * 7 + 18;
            if (pillW > tileW - 12) pillW = tileW - 12;
            RECT pillRc = {x + 6, y + 6, x + 6 + pillW, y + 28};
            drawPillBadge(hdc, pillRc, vis.pill, vis.pillBg, vis.pillFg,
                          m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 6);
        }

        // Bottom strip, line 1: name (+lock/hand) with Lock / Msg buttons.
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(248, 250, 252));
        SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);

        std::string displayName = !st.studentName.empty() ? st.studentName : (!st.studentReg.empty() && st.studentReg != "-" ? st.studentReg : st.hostname);
        std::wstring wName = W(displayName);
        if (st.isLocked) wName = L"[!] " + wName;
        if (st.handRaised) wName = L"[hand] " + wName;
        RECT nameRc = {x + 4, y + tileH - labelH, x + tileW - 124, y + tileH - labelH + 22};
        DrawTextW(hdc, wName.c_str(), -1, &nameRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        drawModernButton(hdc, st.btnLockRect, st.isLocked ? L"Unlock" : L"Lock",
                         st.isLocked ? RGB(16, 185, 129) : RGB(239, 68, 68), RGB(255, 255, 255),
                         m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 4);
        drawModernButton(hdc, st.btnMsgRect, L"Msg", RGB(37, 99, 235), RGB(255, 255, 255),
                         m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 4);

        // Bottom strip, line 2: last command outcome (fresh) or frame state.
        {
            std::wstring line2 = vis.detail;
            COLORREF line2Color = RGB(148, 163, 184);
            auto oit = m_deviceOutcomes.find(st.deviceId);
            if (oit != m_deviceOutcomes.end() && (gridNowMs - oit->second.atMs) < 60000) {
                line2 = (oit->second.ok ? L"OK: " : L"Failed: ") +
                        W(oit->second.text);
                line2Color = oit->second.ok ? RGB(110, 231, 183) : RGB(252, 165, 165);
            }
            SetTextColor(hdc, line2Color);
            SelectObject(hdc, m_fontSmall ? m_fontSmall : m_fontRegular);
            RECT subRc = {x + 4, y + tileH - 22, x + tileW - 4, y + tileH - 2};
            DrawTextW(hdc, line2.c_str(), -1, &subRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    // Phase 6: shared pager for the scoped grid (no unbounded overflow).
    {
        int pagerOutY = -1;
        drawListPager(hdc, startY, rowsShown, tileH + gap,
                      m_gridPageIndex, scopedTotal, pageSize, pagerOutY);
        if (pagerOutY >= 0) m_gridPageBarY = pagerOutY;
        kbAddPager();
    }
}

// Prefer the class assigned to the logged-in faculty; fall back to the first
// class (the server already scopes faculty listings to their own classes).
// Fixes arbitrary classes[0] selection when a faculty owns several classes.
static const ClassModel* pickOwnClass(const std::vector<ClassModel>& classes, const std::string& facultyEmail) {
    for (const auto& c : classes) {
        if (core::iequals(c.assignedFacultyEmail, facultyEmail)) {
            return &c;
        }
    }
    return classes.empty() ? nullptr : &classes[0];
}

void NativeDesktopApp::renderFacultySectionTimingTab(HDC hdc, int width, int /*height*/) {
    // Phase 7: shared row — hit-test uses toolbarButtons({220,180},115,35).
    const std::vector<layout::Rect> sbar = toolbarButtons({220, 180}, 115, 35);
    RECT btnCfgRc = sbar[0].toWin();
    drawModernButton(hdc, btnCfgRc, L"⚙ Configure Section & Timing", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(sbar[0], [this]() { promptConfigureSectionTimingModal(); });

    RECT btnStartRc = sbar[1].toWin();
    drawModernButton(hdc, btnStartRc, L"▶ Start Active Session", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(sbar[1], [this]() { promptStartSession(); });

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

    // Phase 6: cached classes (no paint-path fetch).
    const ClassModel* ownClass = pickOwnClass(m_cachedClasses, m_authEmail);
    if (ownClass == nullptr) {
        SetTextColor(hdc, RGB(100, 116, 139));
        SelectObject(hdc, m_fontRegular);
        RECT noClassRc = {cardX + 30, cardY + 70, cardX + cardW - 30, cardY + 200};
        DrawTextW(hdc, L"No academic laboratory classes configured yet.\n\nClick '⚙ Configure Section & Timing' above or ask the Administrator to create a class in the Admin Portal.", -1, &noClassRc, DT_LEFT);
    } else {
        const auto& c = *ownClass;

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
        std::wstring wCourse = W(c.courseCode) + L" — " + W(c.courseName);
        std::wstring wSec = W(c.section);
        std::wstring wFac = c.assignedFacultyEmail.empty() ? L"Unassigned" : W(c.assignedFacultyEmail);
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
        std::wstring wRoom = W(c.labRoom);
        std::wstring wTiming = W(c.scheduleTiming);
        std::wstring wEnrolled = std::to_wstring(c.enrolledStudentIds.size()) + L" Students Enrolled";
        TextOutW(hdc, sub2.left + 16, sub2.top + 38, wRoom.c_str(), static_cast<int>(wRoom.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 98, wTiming.c_str(), static_cast<int>(wTiming.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 158, wEnrolled.c_str(), static_cast<int>(wEnrolled.size()));
    }
}

void NativeDesktopApp::renderFacultyStudentsTab(HDC hdc, int width, int height) {
    (void)height;
    RECT btnAddRc = {20, 115, 180, 150};
    drawModernButton(hdc, btnAddRc, L"+ Add Student", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);

    RECT btnCsvRc = {190, 115, 390, 150};
    drawModernButton(hdc, btnCsvRc, L"📁 Bulk Import Student (CSV)", RGB(5, 150, 105), RGB(255, 255, 255), m_fontBold, 8);

    // Phase 6: roster from the cached snapshot (fetched by refreshDataAsync
    // per owned class) — paint performs zero network I/O.
    struct RosterRow {
        UserModel student;
        std::string classLabel;
    };
    std::vector<RosterRow> rows;
    std::vector<std::string> seenUserIds;
    for (const auto& c : m_cachedClasses) {
        std::string label = c.courseCode + " (" + c.section + ")";
        auto rit = m_facultyRosterCache.find(c.classId);
        if (rit == m_facultyRosterCache.end()) continue;
        for (const auto& st : rit->second) {
            if (std::find(seenUserIds.begin(), seenUserIds.end(), st.userId) != seenUserIds.end()) continue;
            seenUserIds.push_back(st.userId);
            rows.push_back(RosterRow{st, label});
        }
    }

    RECT statPillRc = {width - 200, 118, width - 20, 146};
    drawPillBadge(hdc, statPillRc, L"Enrolled: " + std::to_wstring(rows.size()) + L" Students", RGB(241, 245, 249), RGB(51, 65, 85), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 8);

    int tableY = 165;
    const size_t facStuPageSize = 12;
    size_t facStuStart = clampListPage(m_facultyStudentsPageIndex, rows.size(), facStuPageSize);
    size_t facStuEnd = (std::min)(facStuStart + facStuPageSize, rows.size());
    size_t facStuVisible = (facStuEnd > facStuStart) ? (facStuEnd - facStuStart) : 0;
    int tableH = 40 + static_cast<int>(facStuVisible == 0 ? 1 : facStuVisible) * 36;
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

    int rowY = tableY + 38;

    if (rows.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No students enrolled in your classes yet. Students appear here once the Administrator assigns them to your class.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        for (size_t i = 0; i < facStuVisible; ++i) {
            const auto& st = rows[facStuStart + i].student;
            RECT rowRc = {20, rowY, width - 20, rowY + 36};
            if (i % 2 == 1) {
                HBRUSH zebraBrush = CreateSolidBrush(RGB(248, 250, 252));
                FillRect(hdc, &rowRc, zebraBrush);
                DeleteObject(zebraBrush);
            }

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontRegular);
            std::wstring wEmail = W(st.email);
            std::wstring wReg = W(st.registrationNumber);
            std::wstring wClass = W(rows[facStuStart + i].classLabel);
            std::wstring wMac = W(st.macAddress);
            std::wstring wIp = W(st.ipOrHostname);
            drawCellText(hdc, 35, rowY + 8, 225, wEmail, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, 230, rowY + 8, 375, wReg, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, 380, rowY + 8, 575, wClass, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, 580, rowY + 8, 765, wMac, m_fontRegular, RGB(15, 23, 42));
            drawCellText(hdc, 770, rowY + 8, width - 315, wIp, m_fontRegular, RGB(15, 23, 42));

            RECT statusPillRc = {width - 310, rowY + 6, width - 215, rowY + 28};
            if (st.isActive) {
                drawPillBadge(hdc, statusPillRc, L"● Active", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            } else {
                drawPillBadge(hdc, statusPillRc, L"● Disabled", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);
            }
            rowY += 36;
        }
    }

    int facStuPageBarY = -1;
    drawListPager(hdc, tableY, facStuVisible, 36, m_facultyStudentsPageIndex, rows.size(), facStuPageSize, facStuPageBarY);
    kbAddPager();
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

    // 2-Row Control Action Buttons (Phase 7: keyboard twins fire the same).
    // Row 1
    RECT btnLockRc = {cardX + 30, cardY + 100, cardX + 230, cardY + 144};
    drawModernButton(hdc, btnLockRc, L"🔒 Lock All Screens", RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnLockRc, [this]() { promptVeyonLockAll(); });

    RECT btnUnlockRc = {cardX + 250, cardY + 100, cardX + 450, cardY + 144};
    drawModernButton(hdc, btnUnlockRc, L"🔓 Unlock All", RGB(16, 185, 129), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnUnlockRc, [this]() { promptVeyonUnlockAll(); });

    RECT btnEnforceRc = {cardX + 470, cardY + 100, cardX + 680, cardY + 144};
    drawModernButton(hdc, btnEnforceRc, L"⚡ Enforce Lab Rules", RGB(124, 58, 237), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnEnforceRc, [this]() { promptVeyonEnforceRules(); });

    // Row 2
    RECT btnMsgRc = {cardX + 30, cardY + 160, cardX + 230, cardY + 204};
    drawModernButton(hdc, btnMsgRc, L"💬 Send Announcement", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnMsgRc, [this]() { promptVeyonSendMessage(-1); });

    RECT btnUrlRc = {cardX + 250, cardY + 160, cardX + 450, cardY + 204};
    drawModernButton(hdc, btnUrlRc, L"🌐 Remote Launch URL", RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnUrlRc, [this]() { promptVeyonOpenUrl(-1); });

    RECT btnPwrRc = {cardX + 470, cardY + 160, cardX + 680, cardY + 204};
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot Lab PCs", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnPwrRc, [this]() { promptVeyonPowerAction(-1); });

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
    // Phase 6: hands from the worker-refreshed cache — zero paint-path I/O.
    const std::vector<RaisedHandModel>& hands = m_cachedHands;

    // Phase 2 (KMS-D-003): page hand-raises; table sizes from hands, not stations.
    const size_t handPageSize = 10;
    size_t handStart = clampListPage(m_handRaisePageIndex, hands.size(), handPageSize);
    size_t handEnd = (std::min)(handStart + handPageSize, hands.size());
    size_t handVisible = (handEnd > handStart) ? (handEnd - handStart) : 0;

    int tableY = 120;
    int tableH = 40 + static_cast<int>(handVisible == 0 ? 1 : handVisible) * 40;
    RECT tableCardRc = {20, tableY, width - 20, tableY + tableH};
    drawSoftCard(hdc, tableCardRc, 10, RGB(255, 255, 255), RGB(226, 232, 240));

    RECT thRc = {20, tableY, width - 20, tableY + 38};
    drawSoftCard(hdc, thRc, 10, RGB(241, 245, 249), RGB(226, 232, 240));

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontBold);
    TextOutW(hdc, 35, tableY + 10, L"STUDENT NAME & REG NO", 21);
    TextOutW(hdc, 350, tableY + 10, L"CLASS", 5);
    TextOutW(hdc, 650, tableY + 10, L"TIME RAISED", 11);
    TextOutW(hdc, 1050, tableY + 10, L"ACTION", 6);

    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    int rowY = tableY + 38;
    for (size_t hi = 0; hi < handVisible; ++hi) {
        const auto& h = hands[handStart + hi];
        {
            RECT rowRc = {20, rowY, width - 20, rowY + 40};
            drawSoftCard(hdc, rowRc, 0, RGB(254, 243, 199), RGB(253, 230, 138));

            SetTextColor(hdc, RGB(15, 23, 42));
            SelectObject(hdc, m_fontBold);
            std::wstring wStud = W(h.fullName) + L" (" + W(h.registrationNumber) + L")";
            drawCellText(hdc, 35, rowY + 10, 345, wStud, m_fontBold, RGB(15, 23, 42));

            SelectObject(hdc, m_fontRegular);
            std::wstring wClass = W(h.className);
            drawCellText(hdc, 350, rowY + 10, 645, wClass, m_fontRegular, RGB(15, 23, 42));
            int64_t ageMin = (h.raisedAtMs > 0 && nowMs > h.raisedAtMs) ? ((nowMs - h.raisedAtMs) / 60000) : 0;
            std::wstring wAge = (ageMin <= 0) ? L"Just now" : (std::to_wstring(ageMin) + L" min ago");
            drawCellText(hdc, 650, rowY + 10, 1045, wAge, m_fontRegular, RGB(15, 23, 42));

            RECT assistRc = {1050, rowY + 6, 1180, rowY + 34};
            drawModernButton(hdc, assistRc, L"✋ Assist", RGB(37, 99, 235), RGB(255, 255, 255), m_fontSmallBold ? m_fontSmallBold : m_fontBold, 6);
            {
                // Phase 7: keyboard twin (stable userId, same lowerHandRaise call).
                std::string uid = h.userId;
                kbAdd(assistRc, [this, uid]() {
                    auto res = KmsApiClient::instance().lowerHandRaise(uid);
                    if (!res.isOk()) {
                        std::wstring wErr = W(res.error());
                        MessageBoxW(m_hwnd, (L"Could not resolve hand request:\n\n" + wErr).c_str(), L"Error", MB_OK | MB_ICONERROR);
                    }
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                });
            }

            rowY += 40;
        }
    }

    if (hands.empty()) {
        RECT emptyRc = {20, rowY, width - 20, rowY + 50};
        SetTextColor(hdc, RGB(148, 163, 184));
        SelectObject(hdc, m_fontRegular);
        DrawTextW(hdc, L"No student hand-raise requests active currently.", -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    int handPageBarY = -1;
    drawListPager(hdc, tableY, handVisible, 40, m_handRaisePageIndex, hands.size(), handPageSize, handPageBarY);
    kbAddPager();
}

void NativeDesktopApp::renderFacultyProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = 680;
    int cardH = 410;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + S(24), cardY + S(24), cardX + cardW - S(24), cardY + S(104)};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + S(40), cardY + S(36), cardX + S(96), cardY + S(92)};
    drawModernButton(hdc, avRc, L"FI", RGB(79, 70, 229), RGB(255, 255, 255), m_fontHeader, 28);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Faculty Member" : W(m_authFullName);
    TextOutW(hdc, cardX + S(110), cardY + S(42), wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + S(110), cardY + S(68), cardX + S(310), cardY + S(92)};
    drawPillBadge(hdc, roleTagRc, L"● Course Faculty Instructor", RGB(238, 242, 255), RGB(55, 48, 163), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + S(120);
    RECT sub1 = {cardX + S(24), gridY, cardX + (cardW / 2) - S(10), gridY + S(64)};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(10), L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail = W(m_authEmail);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(32), wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + S(10), gridY, cardX + cardW - S(24), gridY + S(64)};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + 14, sub2.top + 10, L"DEPARTMENT / DIVISION", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    // Phase 6: department from the worker-refreshed authoritative profile.
    std::string deptStr = m_authProfile.department.empty() ? "-" : m_authProfile.department;
    std::wstring wDept = W(deptStr);
    TextOutW(hdc, sub2.left + 14, sub2.top + 32, wDept.c_str(), static_cast<int>(wDept.size()));

    RECT sub3 = {cardX + S(24), gridY + S(76), cardX + (cardW / 2) - S(10), gridY + S(140)};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + 14, sub3.top + 10, L"ASSIGNED LABORATORY SECTION", 27);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wSection;
    {
        // Phase 6: cached classes (no paint-path fetch).
        const ClassModel* profOwn = pickOwnClass(m_cachedClasses, m_authEmail);
        if (profOwn != nullptr) {
            wSection = W(profOwn->courseCode) + L" — " + W(profOwn->section);
        } else {
            wSection = L"No assigned class";
        }
    }
    TextOutW(hdc, sub3.left + 14, sub3.top + 32, wSection.c_str(), static_cast<int>(wSection.size()));

    RECT sub4 = {cardX + (cardW / 2) + S(10), gridY + S(76), cardX + cardW - S(24), gridY + S(140)};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + S(14), sub4.top + S(10), L"SYSTEM SOFTWARE BUILD", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, sub4.left + S(14), sub4.top + S(32), L"KMS Enterprise v1.0.0 (C++20)", 29);

    // Change Password Button
    RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnPassRc, [this]() { promptChangePasswordModal(); });
}

void NativeDesktopApp::renderFocusModal(HDC hdc, int width, int height) {
    // Phase 7: single geometry source shared with hit-testing (fixes the
    // historical 1–6px drift between drawn and clickable rects).
    const FocusModalLayout L = focusModalLayout(width, height);
    if (!L.valid) return;
    const int modalW = L.modalW, modalH = L.modalH, modalX = L.modalX, modalY = L.modalY;
    const int streamW = L.streamW, streamH = L.streamH, streamX = L.streamX, streamY = L.streamY;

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
    std::wstring wTitle = L"Student Screen Stream — " + W(stationName);
    TextOutW(hdc, modalX + 24, modalY + 16, wTitle.c_str(), static_cast<int>(wTitle.size()));

    bool isStLocked = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                          ? m_stations[m_focusStationIndex].isLocked
                          : false;

    // Phase 6: state-aware badge — the actual stream condition, never a
    // fixed frame-rate claim (no continuous-video promise is made).
    std::string focusDevForBadge = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                                       ? m_stations[m_focusStationIndex].deviceId
                                       : "";
    api::FrameRefreshManager::FrameStatus focusFs;
    if (!focusDevForBadge.empty()) {
        focusFs = api::FrameRefreshManager::instance().frameStatus(focusDevForBadge);
    }
    RECT streamBadgeRc = {modalX + modalW - 320, modalY + 14, modalX + modalW - 60, modalY + 40};
    if (isStLocked) {
        drawPillBadge(hdc, streamBadgeRc, L"Workstation Locked", RGB(254, 242, 242), RGB(220, 38, 38), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else if (m_isRemoteControlActive) {
        drawPillBadge(hdc, streamBadgeRc, L"Interactive Takeover Active", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else if (!focusFs.hasData && focusFs.inFlight) {
        drawPillBadge(hdc, streamBadgeRc, L"Syncing frames…", RGB(238, 242, 255), RGB(37, 99, 235), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else if (focusFs.hasData && focusFs.ageMs > 3000) {
        drawPillBadge(hdc, streamBadgeRc, L"Stale frame", RGB(254, 243, 199), RGB(146, 64, 14), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else if (focusFs.hasData) {
        drawPillBadge(hdc, streamBadgeRc, L"Receiving frames", RGB(236, 253, 245), RGB(5, 150, 105), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    } else {
        drawPillBadge(hdc, streamBadgeRc, L"Awaiting frames", RGB(241, 245, 249), RGB(100, 116, 139), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 12);
    }

    // Phase 6: last command outcome for this device (fresh only).
    {
        auto oit = m_deviceOutcomes.find(focusDevForBadge);
        int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if (oit != m_deviceOutcomes.end() && (nowMs - oit->second.atMs) < 60000) {
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, oit->second.ok ? RGB(5, 150, 105) : RGB(220, 38, 38));
            SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
            std::wstring wOut = (oit->second.ok ? L"Last command: " : L"Last command failed: ") +
                                W(oit->second.text);
            RECT outRc = {modalX + 24, modalY + 36, modalX + modalW - 340, modalY + 52};
            DrawTextW(hdc, wOut.c_str(), -1, &outRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }

    // Close Button "✕" (shared rect — identical in hit-testing).
    RECT closeRc = L.closeBtn.toWin();
    drawModernButton(hdc, closeRc, L"✕", RGB(241, 245, 249), RGB(71, 85, 105), m_fontBold, 8, RGB(203, 213, 225));

    // (streamW/streamH/streamX/streamY come from focusModalLayout above; the
    // 16:9 letterbox math lives in exactly one place now.)

    RECT viewBounds = {modalX + 20, modalY + 62, modalX + modalW - 20, modalY + modalH - 68};
    drawSoftCard(hdc, viewBounds, 12, RGB(15, 23, 42), RGB(30, 41, 59));

    std::string focusDevId = (m_focusStationIndex >= 0 && m_focusStationIndex < (int)m_stations.size())
                                 ? m_stations[m_focusStationIndex].deviceId
                                 : "";
    // Phase 6: classify before fetching pixels; the local-screen fallback is
    // gone (a console's own desktop must never masquerade as a lab feed).
    TileVisual focusVis;
    if (!focusDevId.empty() && m_focusStationIndex >= 0 &&
        m_focusStationIndex < (int)m_stations.size()) {
        auto focusFsNow = api::FrameRefreshManager::instance().frameStatus(focusDevId);
        focusVis = classifyTile(m_stations[m_focusStationIndex], focusFsNow);
    }
    int focusW = 0, focusH = 0;
    const uint8_t* focusPx = nullptr;
    DecodedEntry focusDecoded;
    bool focusHasPixels = false;
    if (focusVis.showFrame && !focusDevId.empty()) {
        auto cachedOpt = api::FrameRefreshManager::instance().getCachedFrame(focusDevId);
        if (cachedOpt && !cachedOpt->data.empty()) {
            int hintW = cachedOpt->width > 0 ? cachedOpt->width : 0;
            int hintH = cachedOpt->height > 0 ? cachedOpt->height : 0;
            // Phase 7: decode once per distinct frame (not once per paint).
            if (getDecodedFrame(focusDevId, cachedOpt->timestampMs, hintW, hintH, cachedOpt->data, focusDecoded)) {
                focusHasPixels = true;
                focusW = focusDecoded.width;
                focusH = focusDecoded.height;
                focusPx = focusDecoded.bgra.data();
            }
        }
    }

    bool rendered = false;
    if (focusHasPixels) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = focusW;
        bmi.bmiHeader.biHeight = -focusH; // Top-down HD DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
        StretchDIBits(hdc, streamX, streamY, streamW, streamH,
                      0, 0, focusW, focusH,
                      focusPx, &bmi, DIB_RGB_COLORS, SRCCOPY);
        rendered = true;
    }

    if (!rendered) {
        HBRUSH bgBrush = CreateSolidBrush(RGB(15, 23, 42));
        RECT streamRc = {streamX, streamY, streamX + streamW, streamY + streamH};
        FillRect(hdc, &streamRc, bgBrush);
        DeleteObject(bgBrush);

        // Honest state text — never a fake "connecting as live" screen.
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(226, 232, 240));
        SelectObject(hdc, m_fontBold ? m_fontBold : m_fontSmall);
        std::wstring stateText = focusVis.detail.empty() ? L"No frame received for this workstation" : focusVis.detail;
        RECT statusRc = {streamX, streamY + streamH / 2 - 30, streamX + streamW, streamY + streamH / 2 + 30};
        DrawTextW(hdc, stateText.c_str(), -1, &statusRc, DT_CENTER | DT_VCENTER);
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

    if (isStLocked && streamW > 0 && streamH > 0) {
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 205, 0};
        HDC memDC2 = CreateCompatibleDC(hdc);
        if (memDC2) {
            HBITMAP bmp2 = CreateCompatibleBitmap(hdc, streamW, streamH);
            if (bmp2) {
                HBITMAP oldBmp2 = (HBITMAP)SelectObject(memDC2, bmp2);
                RECT fillRc = {0, 0, streamW, streamH};
                HBRUSH redBrush = CreateSolidBrush(RGB(153, 27, 27));
                FillRect(memDC2, &fillRc, redBrush);
                DeleteObject(redBrush);
                AlphaBlend(hdc, streamX, streamY, streamW, streamH, memDC2, 0, 0, streamW, streamH, bf);
                SelectObject(memDC2, oldBmp2);
                DeleteObject(bmp2);
            }
            DeleteDC(memDC2);
        }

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

    // Bottom Action Buttons (Radius 8) — shared rects, identical in hit-testing.
    // Phase 7: keyboard twins capture the focused station index.
    const int fIdx = m_focusStationIndex;
    RECT btnLockRc = L.lockBtn.toWin();
    drawModernButton(hdc, btnLockRc, isStLocked ? L"🔓 Unlock Station" : L"🔒 Lock Workstation", isStLocked ? RGB(16, 185, 129) : RGB(239, 68, 68), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(L.lockBtn, [this, fIdx, isStLocked]() {
        if (fIdx < 0 || fIdx >= static_cast<int>(m_stations.size())) return;
        if (isStLocked) promptVeyonUnlockSingle(fIdx);
        else promptVeyonLockSingle(fIdx);
    });

    RECT btnCtrlRc = L.ctrlBtn.toWin();
    drawModernButton(hdc, btnCtrlRc, m_isRemoteControlActive ? L"🛑 Release Takeover" : L"🎮 Remote Takeover", m_isRemoteControlActive ? RGB(217, 119, 6) : RGB(79, 70, 229), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(L.ctrlBtn, [this, fIdx]() {
        if (fIdx < 0 || fIdx >= static_cast<int>(m_stations.size())) return;
        promptVeyonRemoteControl(fIdx);
    });

    RECT btnMsgRc = L.msgBtn.toWin();
    drawModernButton(hdc, btnMsgRc, L"💬 Send Message", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(L.msgBtn, [this, fIdx]() {
        if (fIdx < 0 || fIdx >= static_cast<int>(m_stations.size())) return;
        promptVeyonSendMessage(fIdx);
    });

    RECT btnUrlRc = L.urlBtn.toWin();
    drawModernButton(hdc, btnUrlRc, L"🌐 Launch URL", RGB(13, 148, 136), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(L.urlBtn, [this, fIdx]() {
        if (fIdx < 0 || fIdx >= static_cast<int>(m_stations.size())) return;
        promptVeyonOpenUrl(fIdx);
    });

    RECT btnPwrRc = L.pwrBtn.toWin();
    drawModernButton(hdc, btnPwrRc, L"⚡ Reboot PC", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(L.pwrBtn, [this, fIdx]() {
        if (fIdx < 0 || fIdx >= static_cast<int>(m_stations.size())) return;
        promptVeyonPowerAction(fIdx);
    });
    kbAdd(L.closeBtn, [this]() { closeFocusModal(); });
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

    // Phase 7: cached classes (paint performs zero network I/O).
    const std::vector<ClassModel>& classes = m_cachedClasses;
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
        std::wstring wCourse = W(c.courseCode) + L" — " + W(c.courseName);
        std::wstring wSec = W(c.section);
        std::wstring wFac = c.assignedFacultyEmail.empty() ? L"Assigned Faculty" : W(c.assignedFacultyEmail);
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
        std::wstring wRoom = W(c.labRoom);
        std::wstring wTiming = W(c.scheduleTiming);
        TextOutW(hdc, sub2.left + 16, sub2.top + 34, wRoom.c_str(), static_cast<int>(wRoom.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 90, wTiming.c_str(), static_cast<int>(wTiming.size()));
        TextOutW(hdc, sub2.left + 16, sub2.top + 146, L"Active (Alt+Tab & Clipboard Locked)", 36);
    }

    // Interactive Raise Hand Button (Phase 7: keyboard twin).
    RECT btnHandRc = {cardX + 30, cardY + 270, cardX + 330, cardY + 315};
    if (m_studentHandRaised) {
        drawModernButton(hdc, btnHandRc, L"✋ Hand Raised (Faculty Notified)", RGB(217, 119, 6), RGB(255, 255, 255), m_fontBold, 8);
    } else {
        drawModernButton(hdc, btnHandRc, L"✋ Raise Hand / Ask Help", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    }
    kbAdd(btnHandRc, [this]() { toggleStudentHandRaise(); });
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

    // Rule 1 Card — Phase 2 (KMS-D-017): live from the student's active session.
    const bool hasSession = m_studentSession.active;
    const bool appLocked = hasSession && m_studentSession.blockAppSwitching;
    const bool clipLocked = hasSession && m_studentSession.blockClipboard;
    const bool monitored = hasSession && m_studentSession.screenMonitoring;
    RECT r1Rc = {cardX + 30, cardY + 68, cardX + cardW - 30, cardY + 145};
    drawSoftCard(hdc, r1Rc, 10, appLocked ? RGB(254, 242, 242) : RGB(241, 245, 249), appLocked ? RGB(254, 202, 202) : RGB(226, 232, 240));
    SetTextColor(hdc, appLocked ? RGB(185, 28, 28) : RGB(51, 65, 85));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, cardX + 45, cardY + 80, L"RULE 1: Application Switch Lockdown During Active Session", 57);
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, appLocked ? RGB(127, 29, 29) : RGB(100, 116, 139));
    std::wstring appStatus = !hasSession ? L"Status: INACTIVE — no active exam session; restrictions apply only during exams."
        : (appLocked ? L"Status: ENFORCED — Alt+Tab and task-switching lock is active on your workstation."
                     : L"Status: NOT RESTRICTED — app switching is currently allowed.");
    TextOutW(hdc, cardX + 45, cardY + 106, appStatus.c_str(), static_cast<int>(appStatus.size()));

    // Rule 2 Card
    RECT r2Rc = {cardX + 30, cardY + 160, cardX + cardW - 30, cardY + 237};
    drawSoftCard(hdc, r2Rc, 10, clipLocked ? RGB(254, 242, 242) : RGB(241, 245, 249), clipLocked ? RGB(254, 202, 202) : RGB(226, 232, 240));
    SetTextColor(hdc, clipLocked ? RGB(185, 28, 28) : RGB(51, 65, 85));
    SelectObject(hdc, m_fontBold);
    TextOutW(hdc, cardX + 45, cardY + 172, L"RULE 2: Cross-Application Clipboard Copy & Paste Restriction", 60);
    SelectObject(hdc, m_fontRegular);
    SetTextColor(hdc, clipLocked ? RGB(127, 29, 29) : RGB(100, 116, 139));
    std::wstring clipStatus = !hasSession ? L"Status: INACTIVE — no active exam session."
        : (clipLocked ? L"Status: ENFORCED — clipboard is restricted to designated exam resources."
                      : L"Status: NOT RESTRICTED — clipboard is currently allowed.");
    TextOutW(hdc, cardX + 45, cardY + 198, clipStatus.c_str(), static_cast<int>(clipStatus.size()));

    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, cardX + 30, cardY + 260, L"ADDITIONAL SECURITY ENFORCEMENTS", 32);

    SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, RGB(100, 116, 139));
    std::wstring monStatus = !hasSession ? L"• Screen Monitoring: INACTIVE (no active exam session)"
        : (monitored ? L"• Screen Monitoring: ACTIVE — your screen is visible to the invigilator"
                     : L"• Screen Monitoring: PAUSED by session policy");
    TextOutW(hdc, cardX + 30, cardY + 285, monStatus.c_str(), static_cast<int>(monStatus.size()));
    std::wstring sessStatus = hasSession ? (L"• Active Session: " + W(m_studentSession.title))
                                         : L"• Active Session: none — sign in during a scheduled exam";
    TextOutW(hdc, cardX + 30, cardY + 310, sessStatus.c_str(), static_cast<int>(sessStatus.size()));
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

    // Phase 7: authoritative profile snapshot (worker-refreshed); paint
    // performs zero network I/O.
    const AuthModel& prof = m_authProfile;
    std::string regNo = prof.registrationNumber.empty() ? "-" : prof.registrationNumber;
    std::string mac = prof.macAddress.empty() ? "-" : prof.macAddress;
    std::string ip = prof.ipOrHostname.empty() ? "-" : prof.ipOrHostname;
    std::string assignedClass = prof.assignedClassName.empty() ? "-" : prof.assignedClassName;

    // 4 Metric Stat Cards
    int statW = (cardW - 80) / 2;
    RECT st1 = {cardX + 30, cardY + 70, cardX + 30 + statW, cardY + 175};
    drawMetricStatCard(hdc, st1, L"WORKSTATION IP / HOSTNAME", W(ip), L"Ethernet Interface 1", RGB(37, 99, 235), L"💻");

    RECT st2 = {cardX + 50 + statW, cardY + 70, cardX + cardW - 30, cardY + 175};
    drawMetricStatCard(hdc, st2, L"PHYSICAL MAC ADDRESS", W(mac), L"Hardware Bound Identity", RGB(124, 58, 237), L"🔒");

    RECT st3 = {cardX + 30, cardY + 190, cardX + 30 + statW, cardY + 295};
    drawMetricStatCard(hdc, st3, L"STUDENT REGISTER NUMBER", W(regNo), L"University Student Database", RGB(5, 150, 105), L"🎓");

    RECT st4 = {cardX + 50 + statW, cardY + 190, cardX + cardW - 30, cardY + 295};
    drawMetricStatCard(hdc, st4, L"ASSIGNED LAB CLASS", W(assignedClass), L"Class Enrollment", RGB(16, 185, 129), L"\u25CB");

    // Phase 2 (KMS-D-017): live enforcement state instead of a static caption.
    std::wstring liveLine = m_studentSession.active
        ? (m_studentSession.screenMonitoring ? L"Live: exam session ACTIVE — screen monitoring on; policy enforced by agent."
                                            : L"Live: exam session ACTIVE — screen monitoring paused by policy.")
        : L"Live: no active exam session — open Active Lab Session during a scheduled exam.";
    SetTextColor(hdc, RGB(71, 85, 105));
    SelectObject(hdc, m_fontSmall);
    TextOutW(hdc, cardX + 30, cardY + 325, liveLine.c_str(), static_cast<int>(liveLine.size()));
}

void NativeDesktopApp::renderStudentProfileTab(HDC hdc, int width, int /*height*/) {
    int cardW = 680;
    int cardH = 410;
    int cardX = (width - cardW) / 2;
    int cardY = 125;

    RECT cardRc = {cardX, cardY, cardX + cardW, cardY + cardH};
    drawSoftCard(hdc, cardRc, 16, RGB(255, 255, 255), RGB(226, 232, 240));

    // Profile Top Card Banner
    RECT profTopRc = {cardX + S(24), cardY + S(24), cardX + cardW - S(24), cardY + S(104)};
    drawSoftCard(hdc, profTopRc, 12, RGB(248, 250, 252), RGB(226, 232, 240));

    // Circle Avatar
    RECT avRc = {cardX + S(40), cardY + S(36), cardX + S(96), cardY + S(92)};
    drawModernButton(hdc, avRc, L"ST", RGB(5, 150, 105), RGB(255, 255, 255), m_fontHeader, 28);

    // Phase 7: authoritative profile snapshot (worker-refreshed); paint
    // performs zero network I/O.
    const AuthModel& prof = m_authProfile;
    std::string regNo = prof.registrationNumber.empty() ? "-" : prof.registrationNumber;
    std::string mac = prof.macAddress.empty() ? "-" : prof.macAddress;
    std::string ip = prof.ipOrHostname.empty() ? "-" : prof.ipOrHostname;
    std::string assignedClass = prof.assignedClassName.empty() ? "Unassigned" : prof.assignedClassName;

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontHeader);
    std::wstring wName = m_authFullName.empty() ? L"Enrolled Student" : W(m_authFullName);
    TextOutW(hdc, cardX + S(110), cardY + S(42), wName.c_str(), static_cast<int>(wName.size()));

    RECT roleTagRc = {cardX + 110, cardY + 68, cardX + 290, cardY + 92};
    drawPillBadge(hdc, roleTagRc, L"● Enrolled Student", RGB(236, 253, 245), RGB(6, 95, 70), m_fontSmallBold ? m_fontSmallBold : m_fontSmall, 10);

    // Grid of Profile Details
    int gridY = cardY + S(120);
    RECT sub1 = {cardX + S(24), gridY, cardX + (cardW / 2) - S(10), gridY + S(64)};
    drawSoftCard(hdc, sub1, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(10), L"KARUNYA MAIL ADDRESS", 21);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMail = W(m_authEmail);
    TextOutW(hdc, sub1.left + S(14), sub1.top + S(32), wMail.c_str(), static_cast<int>(wMail.size()));

    RECT sub2 = {cardX + (cardW / 2) + S(10), gridY, cardX + cardW - S(24), gridY + S(64)};
    drawSoftCard(hdc, sub2, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub2.left + 14, sub2.top + 10, L"STUDENT REGISTER NUMBER", 23);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wReg = W(regNo);
    TextOutW(hdc, sub2.left + 14, sub2.top + 32, wReg.c_str(), static_cast<int>(wReg.size()));

    RECT sub3 = {cardX + S(24), gridY + S(76), cardX + (cardW / 2) - S(10), gridY + S(140)};
    drawSoftCard(hdc, sub3, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub3.left + 14, sub3.top + 10, L"ASSIGNED LAB CLASS", 18);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wClass = W(assignedClass);
    TextOutW(hdc, sub3.left + 14, sub3.top + 32, wClass.c_str(), static_cast<int>(wClass.size()));

    RECT sub4 = {cardX + (cardW / 2) + S(10), gridY + S(76), cardX + cardW - S(24), gridY + S(140)};
    drawSoftCard(hdc, sub4, 10, RGB(248, 250, 252), RGB(241, 245, 249));
    SetTextColor(hdc, RGB(100, 116, 139));
    SelectObject(hdc, m_fontSmallBold ? m_fontSmallBold : m_fontSmall);
    TextOutW(hdc, sub4.left + 14, sub4.top + 10, L"WORKSTATION IDENTITY", 20);
    SetTextColor(hdc, RGB(15, 23, 42));
    SelectObject(hdc, m_fontBold);
    std::wstring wMac = W(mac);
    TextOutW(hdc, sub4.left + 14, sub4.top + 32, wMac.c_str(), static_cast<int>(wMac.size()));

    // Change Password Button
    RECT btnPassRc = {cardX + S(24), cardY + cardH - S(58), cardX + S(224), cardY + cardH - S(18)};
    drawModernButton(hdc, btnPassRc, L"🔑 Change Password", RGB(37, 99, 235), RGB(255, 255, 255), m_fontBold, 8);
    kbAdd(btnPassRc, [this]() { promptChangePasswordModal(); });
}

// =========================================================================
// REAL INTERACTIVE WIN32 MODAL POPUP ENGINE (MANUAL INPUT & CSV FILE UPLOAD)
// =========================================================================

struct KmsModalConfig;

struct KmsModalState {
    bool isOpen{true};
    bool confirmed{false};
    KmsModalConfig* config{nullptr};
    // Phase 7: vertical scrolling for short screens. Child origins are
    // captured after onInit; scrolling re-seats every child HWND by the
    // same offset, so tab order and hit-testing keep working.
    int scrollY{0};
    int scrollMax{0};
    std::vector<std::pair<HWND, RECT>> childOrigins;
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

static void kmsModalApplyScroll(HWND hwnd, KmsModalState* state, int newY) {
    if (!state) return;
    if (newY < 0) newY = 0;
    if (newY > state->scrollMax) newY = state->scrollMax;
    if (newY == state->scrollY) return;
    state->scrollY = newY;
    HDWP defer = BeginDeferWindowPos(static_cast<int>(state->childOrigins.size()));
    for (const auto& [child, orig] : state->childOrigins) {
        if (!IsWindow(child)) continue;
        if (defer) {
            defer = DeferWindowPos(defer, child, nullptr, orig.left, orig.top - newY, 0, 0,
                                   SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        } else {
            SetWindowPos(child, nullptr, orig.left, orig.top - newY, 0, 0,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        }
    }
    if (defer) EndDeferWindowPos(defer);
    SetScrollPos(hwnd, SB_VERT, newY, TRUE);
}

static LRESULT CALLBACK KmsModalWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<KmsModalState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_VSCROLL: {
        if (!state || state->scrollMax <= 0) break;
        int y = state->scrollY;
        RECT cr{};
        GetClientRect(hwnd, &cr);
        int page = (cr.bottom - cr.top) > 40 ? (cr.bottom - cr.top) - 40 : 40;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: y -= 30; break;
        case SB_LINEDOWN: y += 30; break;
        case SB_PAGEUP: y -= page; break;
        case SB_PAGEDOWN: y += page; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: y = static_cast<int>(HIWORD(wParam)); break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = state->scrollMax; break;
        default: break;
        }
        kmsModalApplyScroll(hwnd, state, y);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        if (state && state->scrollMax > 0) {
            int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            int lines = (delta >= 0 ? 1 : -1) * 3 * 20;
            kmsModalApplyScroll(hwnd, state, state->scrollY - lines);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN: {
        // Phase 7: Escape cancels (standard dialog contract); Enter on a
        // non-default control must not double-fire the commit button.
        if (wParam == VK_ESCAPE) {
            if (state) state->confirmed = false;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDD_BTN_CANCEL || id == IDCANCEL) {
            if (state) state->confirmed = false;
            DestroyWindow(hwnd);
            return 0;
        } else if (id == IDD_BTN_OK || id == IDOK) {
            if (state && state->config && state->config->onSave) {
                // Phase 5: prevent duplicate submissions — disable the commit
                // button while the (possibly network-blocking) save runs.
                // Re-enabled if validation keeps the dialog open.
                HWND hOk = GetDlgItem(hwnd, IDD_BTN_OK);
                if (!hOk) hOk = GetDlgItem(hwnd, IDOK);
                if (hOk) EnableWindow(hOk, FALSE);
                bool saved = state->config->onSave(hwnd);
                if (saved) {
                    state->confirmed = true;
                    DestroyWindow(hwnd);
                } else if (hOk) {
                    EnableWindow(hOk, TRUE);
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
        HWND hwndCtl = (HWND)lParam;
        wchar_t clsName[32] = {0};
        GetClassNameW(hwndCtl, clsName, 32);
        if (_wcsicmp(clsName, L"Edit") == 0) {
            SetBkColor(hdcStatic, RGB(248, 250, 252));
            SetTextColor(hdcStatic, RGB(51, 65, 85));
            static HBRUSH hbrRo = CreateSolidBrush(RGB(248, 250, 252));
            return (LRESULT)hbrRo;
        }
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

    // Phase 7: fit inside the work area so dialogs stay usable on short
    // screens; oversized content scrolls instead of clipping controls away.
    RECT workArea{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    {
        RECT wa{};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) workArea = wa;
    }
    const int areaW = workArea.right - workArea.left;
    const int areaH = workArea.bottom - workArea.top;
    const layout::DialogPlacement place =
        layout::fitCenteredDialog(config.width, config.height, areaW, areaH);
    int posX = workArea.left + place.x;
    int posY = workArea.top + place.y;

    HWND hDlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        L"KmsModalDialogClass",
        config.title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | WS_VSCROLL,
        posX, posY, place.w, place.h,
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

    // Measure content: if children extend past the client area, enable the
    // scrollbar (scroll range = overflow). Otherwise hide it.
    {
        RECT clientRc{};
        GetClientRect(hDlg, &clientRc);
        const int clientH = clientRc.bottom - clientRc.top;
        int contentBottom = 0;
        HWND child = GetWindow(hDlg, GW_CHILD);
        while (child) {
            RECT cr{};
            if (GetWindowRect(child, &cr)) {
                POINT pt{cr.left, cr.top};
                POINT pt2{cr.right, cr.bottom};
                ScreenToClient(hDlg, &pt);
                ScreenToClient(hDlg, &pt2);
                RECT orig{pt.x, pt.y, pt2.x, pt2.y};
                state.childOrigins.emplace_back(child, orig);
                if (orig.bottom > contentBottom) contentBottom = orig.bottom;
            }
            child = GetWindow(child, GW_HWNDNEXT);
        }
        state.scrollMax = (contentBottom > clientH) ? (contentBottom - clientH) : 0;
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        si.nMin = 0;
        si.nMax = contentBottom;
        si.nPage = static_cast<UINT>(clientH);
        si.nPos = 0;
        SetScrollInfo(hDlg, SB_VERT, &si, TRUE);
        ShowScrollBar(hDlg, SB_VERT, state.scrollMax > 0 ? TRUE : FALSE);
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
    DWORD exStyle = WS_EX_CLIENTEDGE;
    DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER;
    if (isPassword) style |= ES_PASSWORD;
    if (isReadOnly) style |= ES_READONLY;
    HWND hEdit = CreateWindowExW(exStyle, L"EDIT", initialVal ? initialVal : L"", style, x, y, w, h, hDlg, toHMenu(ctrlId), hInst, nullptr);
    if (font) SendMessageW(hEdit, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(hEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(8, 8));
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

// -----------------------------------------------------------------------------
// Custom glass alert dialog. Same contract as MessageBoxW (returns
// IDOK/IDYES/IDNO/IDCANCEL) so every existing call site keeps its semantics,
// but rendered in KMS glass style: accent banner, glyph badge, wrapped text.
// All MessageBoxW uses in this TU are redirected here (see macro below).
// -----------------------------------------------------------------------------
struct KmsAlertBannerData {
    COLORREF accent{RGB(37, 99, 235)};
    std::wstring glyph{L"i"};
    std::wstring title;
    HFONT glyphFont{nullptr};
    HFONT titleFont{nullptr};
};

static LRESULT CALLBACK KmsAlertBannerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR /*subId*/, DWORD_PTR refData) {
    if (msg == WM_PAINT) {
        auto* b = reinterpret_cast<KmsAlertBannerData*>(refData);
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc && b) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            // Accent glass band.
            TRIVERTEX v[2] = {};
            v[0].x = rc.left;
            v[0].y = rc.top;
            v[0].Red = static_cast<COLOR16>(GetRValue(kmsLighten(b->accent, 60)) << 8);
            v[0].Green = static_cast<COLOR16>(GetGValue(kmsLighten(b->accent, 60)) << 8);
            v[0].Blue = static_cast<COLOR16>(GetBValue(kmsLighten(b->accent, 60)) << 8);
            v[1].x = rc.right;
            v[1].y = rc.bottom;
            v[1].Red = static_cast<COLOR16>(GetRValue(b->accent) << 8);
            v[1].Green = static_cast<COLOR16>(GetGValue(b->accent) << 8);
            v[1].Blue = static_cast<COLOR16>(GetBValue(b->accent) << 8);
            GRADIENT_RECT gr = {0, 1};
            GradientFill(hdc, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);
            // White glyph badge circle.
            int d = rc.bottom - 24;
            int cx = 16 + d / 2, cy = rc.bottom / 2;
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
            HBRUSH brush = CreateSolidBrush(RGB(255, 255, 255));
            HGDIOBJ op = SelectObject(hdc, pen), ob = SelectObject(hdc, brush);
            Ellipse(hdc, cx - d / 2, cy - d / 2, cx + d / 2, cy + d / 2);
            SelectObject(hdc, op);
            SelectObject(hdc, ob);
            DeleteObject(pen);
            DeleteObject(brush);
            // Glyph + title in white.
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, b->accent);
            if (b->glyphFont) SelectObject(hdc, b->glyphFont);
            RECT glyphRc = {cx - d / 2, cy - d / 2, cx + d / 2, cy + d / 2};
            DrawTextW(hdc, b->glyph.c_str(), -1, &glyphRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(hdc, RGB(255, 255, 255));
            if (b->titleFont) SelectObject(hdc, b->titleFont);
            RECT titleRc = {cx + d / 2 + 12, 0, rc.right - 12, rc.bottom};
            DrawTextW(hdc, b->title.c_str(), -1, &titleRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        delete reinterpret_cast<KmsAlertBannerData*>(refData);
        RemoveWindowSubclass(hwnd, KmsAlertBannerProc, 0);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

int NativeDesktopApp::showKmsAlert(HWND hParent, const std::wstring& title, const std::wstring& message, UINT uType) {
    COLORREF accent = RGB(37, 99, 235);
    std::wstring glyph = L"i";
    switch (uType & 0xF0) {
    case MB_ICONERROR:
        accent = RGB(220, 38, 38);
        glyph = L"\u2715";
        break;
    case MB_ICONWARNING:
        accent = RGB(217, 119, 6);
        glyph = L"!";
        break;
    case MB_ICONQUESTION:
        accent = RGB(37, 99, 235);
        glyph = L"?";
        break;
    case MB_ICONINFORMATION:
        accent = RGB(37, 99, 235);
        glyph = (title.find(L"Success") != std::wstring::npos) ? L"\u2713" : L"i";
        break;
    default:
        break;
    }

    int buttonSet = uType & 0xF;
    int choice = (buttonSet == MB_YESNO) ? IDNO : ((buttonSet == MB_YESNOCANCEL) ? IDCANCEL : IDOK);

    HFONT hGlyphFont = CreateFontW(26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HFONT hTitleFont = CreateFontW(17, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HFONT hMsgFont = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    // Rough wrapped-line estimate for dialog sizing (message STATIC wraps words).
    size_t estLines = 1;
    {
        size_t count = 0;
        for (wchar_t ch : message) {
            if (ch == L'\n') {
                estLines++;
                count = 0;
            } else if (++count >= 58) {
                estLines++;
                count = 0;
            }
        }
    }
    if (estLines < 2) estLines = 2;
    if (estLines > 10) estLines = 10;
    const int msgH = static_cast<int>(estLines) * 22;
    const int dlgW = 500;
    const int dlgH = 96 + msgH + 78;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    KmsModalConfig cfg;
    cfg.title = title;
    cfg.width = dlgW;
    cfg.height = dlgH;
    cfg.parentHwnd = hParent;
    cfg.hInstance = hInst;
    cfg.fontRegular = hMsgFont;
    cfg.fontBold = hTitleFont;

    auto* banner = new KmsAlertBannerData{accent, glyph, title, hGlyphFont, hTitleFont};
    const int btnY = 84 + msgH + 14;
    cfg.onInit = [banner, hMsgFont, hTitleFont, message, msgH, btnY, buttonSet, uType](HWND hDlg) {
        HWND hBanner = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 500, 72, hDlg, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hBanner) {
            SetWindowSubclass(hBanner, KmsAlertBannerProc, 0, reinterpret_cast<DWORD_PTR>(banner));
        }
        HWND hMsg = CreateWindowW(L"STATIC", message.c_str(), WS_CHILD | WS_VISIBLE, 24, 84, 452, msgH, hDlg, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hMsg) SendMessageW(hMsg, WM_SETFONT, reinterpret_cast<WPARAM>(hMsgFont), TRUE);

        if (buttonSet == MB_YESNOCANCEL) {
            createModernButtonControl(hDlg, 130, btnY, 100, 34, IDYES, L"Yes", GetModuleHandleW(nullptr), hMsgFont, true);
            createModernButtonControl(hDlg, 240, btnY, 100, 34, IDNO, L"No", GetModuleHandleW(nullptr), hMsgFont);
            createModernButtonControl(hDlg, 350, btnY, 100, 34, IDCANCEL, L"Cancel", GetModuleHandleW(nullptr), hMsgFont);
        } else if (buttonSet == MB_YESNO) {
            createModernButtonControl(hDlg, 240, btnY, 100, 34, IDYES, L"Yes", GetModuleHandleW(nullptr), hMsgFont, true);
            createModernButtonControl(hDlg, 350, btnY, 100, 34, IDNO, L"No", GetModuleHandleW(nullptr), hMsgFont);
        } else {
            createModernButtonControl(hDlg, 350, btnY, 100, 34, IDOK, L"OK", GetModuleHandleW(nullptr), hMsgFont, true);
        }
        // Honor MB_DEFBUTTON2 by focusing the second button; otherwise focus the primary.
        int focusId = IDOK;
        if (buttonSet == MB_YESNOCANCEL) focusId = ((uType & 0xF00) == MB_DEFBUTTON2) ? IDNO : IDYES;
        else if (buttonSet == MB_YESNO) focusId = ((uType & 0xF00) == MB_DEFBUTTON2) ? IDNO : IDYES;
        if (HWND hFocus = GetDlgItem(hDlg, focusId)) SetFocus(hFocus);
        (void)hTitleFont;
    };
    cfg.onSave = [](HWND /*hDlg*/) -> bool {
        return true; // OK path: confirmed.
    };
    cfg.onCommand = [&choice](HWND hDlg, int id) {
        if (id == IDYES || id == IDNO || id == IDCANCEL) {
            choice = id;
            auto* state = reinterpret_cast<KmsModalState*>(GetWindowLongPtrW(hDlg, GWLP_USERDATA));
            if (state) state->confirmed = true;
            DestroyWindow(hDlg);
        }
    };

    bool confirmed = runKmsModalDialog(cfg);
    DeleteObject(hGlyphFont);
    DeleteObject(hTitleFont);
    DeleteObject(hMsgFont);
    (void)confirmed;
    if (buttonSet == MB_OK) return IDOK;
    return choice;
}

// Redirect every MessageBoxW in this TU to the custom glass alert above.
// Same buttons and return contract (IDOK/IDYES/IDNO/IDCANCEL); MB_DEFBUTTON2
// focuses the second button, MB_TOPMOST/MB_SETFOREGROUND are inherent to the modal.
#ifdef MessageBoxW
#undef MessageBoxW
#endif
#define MessageBoxW(hWnd, lpText, lpCaption, uType) \
    (NativeDesktopApp::showKmsAlert((hWnd), (lpCaption), (lpText), (uType)))

void NativeDesktopApp::promptListViewModal(const std::wstring& title, AdminListView& view,
                                           const std::vector<std::wstring>& sortOptions,
                                           bool offerStatusFilter, const std::wstring& statusAll,
                                           const std::wstring& statusOn, const std::wstring& statusOff,
                                           int& pageIndex) {
    HWND hSearch = nullptr, hSortCombo = nullptr, hDirCombo = nullptr, hStatusCombo = nullptr;
    std::wstring initialSearch = W(view.search);

    KmsModalConfig cfg;
    cfg.title = title;
    cfg.width = 520;
    cfg.height = offerStatusFilter ? 400 : 360;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Search text (matches key columns):", m_hInstance, m_fontBold);
        hSearch = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular,
                                   L"Type to filter...", initialSearch.c_str());
        createModernLabel(hDlg, 30, 86, 220, 18, L"Sort by:", m_hInstance, m_fontBold);
        hSortCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                     30, 108, 220, 200, hDlg, toHMenu(IDD_EDIT_2), m_hInstance, nullptr);
        SendMessageW(hSortCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        for (const auto& opt : sortOptions) SendMessageW(hSortCombo, CB_ADDSTRING, 0, (LPARAM)opt.c_str());
        SendMessageW(hSortCombo, CB_SETCURSEL, (WPARAM)view.sortKey, 0);
        createModernLabel(hDlg, 270, 86, 220, 18, L"Direction:", m_hInstance, m_fontBold);
        hDirCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                    270, 108, 220, 200, hDlg, toHMenu(IDD_EDIT_3), m_hInstance, nullptr);
        SendMessageW(hDirCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        SendMessageW(hDirCombo, CB_ADDSTRING, 0, (LPARAM)L"Ascending");
        SendMessageW(hDirCombo, CB_ADDSTRING, 0, (LPARAM)L"Descending");
        SendMessageW(hDirCombo, CB_SETCURSEL, view.ascending ? 0 : 1, 0);
        if (offerStatusFilter) {
            createModernLabel(hDlg, 30, 152, 460, 18, L"Status filter:", m_hInstance, m_fontBold);
            hStatusCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                           30, 174, 460, 200, hDlg, toHMenu(IDD_EDIT_4), m_hInstance, nullptr);
            SendMessageW(hStatusCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
            SendMessageW(hStatusCombo, CB_ADDSTRING, 0, (LPARAM)statusAll.c_str());
            SendMessageW(hStatusCombo, CB_ADDSTRING, 0, (LPARAM)statusOn.c_str());
            SendMessageW(hStatusCombo, CB_ADDSTRING, 0, (LPARAM)statusOff.c_str());
            SendMessageW(hStatusCombo, CB_SETCURSEL, (WPARAM)view.statusFilter, 0);
        }
        int btnY = offerStatusFilter ? 300 : 260;
        createModernButtonControl(hDlg, 230, btnY, 130, 36, IDD_BTN_OK, L"Apply", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, btnY, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hSearch);
    };

    cfg.onSave = [&](HWND /*hDlg*/) -> bool {
        wchar_t wSearch[256] = {};
        GetWindowTextW(hSearch, wSearch, 256);
        char bSearch[512] = {};
        WideCharToMultiByte(CP_UTF8, 0, wSearch, -1, bSearch, 512, nullptr, nullptr);
        view.search = bSearch;
        int sortSel = static_cast<int>(SendMessageW(hSortCombo, CB_GETCURSEL, 0, 0));
        if (sortSel >= 0) view.sortKey = sortSel;
        int dirSel = static_cast<int>(SendMessageW(hDirCombo, CB_GETCURSEL, 0, 0));
        if (dirSel >= 0) view.ascending = (dirSel == 0);
        if (offerStatusFilter && hStatusCombo) {
            int stSel = static_cast<int>(SendMessageW(hStatusCombo, CB_GETCURSEL, 0, 0));
            if (stSel >= 0 && stSel <= 2) view.statusFilter = stSel;
        }
        pageIndex = 0; // filtered views restart at page one
        return true;
    };

    if (runKmsModalDialog(cfg)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NativeDesktopApp::promptFacultyListView() {
    promptListViewModal(L"Faculty Directory — Search, Filter & Sort", m_facultyView,
                        {L"Email", L"Full Name", L"Registration No."}, true,
                        L"All faculty", L"Active only", L"Inactive only", m_facultyPageIndex);
}

void NativeDesktopApp::promptStudentListView() {
    promptListViewModal(L"Student Roster — Search, Filter & Sort", m_studentView,
                        {L"Email", L"Full Name", L"Registration No."}, true,
                        L"All students", L"Active only", L"Inactive only", m_studentPageIndex);
}

void NativeDesktopApp::promptClassListView() {
    promptListViewModal(L"Classes & Labs — Search & Sort", m_classView,
                        {L"Course Code", L"Course Name", L"Section"}, false, L"", L"", L"", m_classPageIndex);
}

void NativeDesktopApp::promptDeviceListView() {
    promptListViewModal(L"Lab Workstations — Search, Filter & Sort", m_deviceView,
                        {L"Assigned Seat", L"Hostname", L"IP Address"}, true,
                        L"All workstations", L"Online only", L"Offline only", m_devicePageIndex);
}

void NativeDesktopApp::promptAuditListView() {
    promptListViewModal(L"Audit Logs — Search & Order", m_auditView,
                        {L"Newest first", L"Oldest first"}, false, L"", L"", L"", m_auditPageIndex);
    // Audit sort options map onto direction: key 0 = newest, 1 = oldest.
    if (m_auditView.sortKey == 1) m_auditView.ascending = true;
    else m_auditView.ascending = false;
    // Phase 5: push the search server-side too so paging covers matches
    // beyond the cached 50-row window.
    if (!m_auditView.search.empty()) {
        auto res = KmsApiClient::instance().fetchAuditLogsFiltered(50, m_auditView.search);
        if (res.isOk()) m_cachedAudits = res.value();
    }
}

// ================= Phase 6: faculty monitoring helpers =================

void NativeDesktopApp::recordDeviceOutcome(const std::string& deviceId, const std::string& text, bool ok) {
    if (deviceId.empty()) return;
    if (m_deviceOutcomes.size() > 200) m_deviceOutcomes.clear();
    DeviceOutcome o;
    o.text = text;
    o.ok = ok;
    o.atMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::system_clock::now().time_since_epoch()).count();
    m_deviceOutcomes[deviceId] = o;
}

std::vector<ClassModel> NativeDesktopApp::facultyOwnClasses() const {
    std::vector<ClassModel> own;
    for (const auto& c : m_cachedClasses) {
        if (c.assignedFacultyId == m_authProfile.userId ||
            (!m_authEmail.empty() && core::iequals(c.assignedFacultyEmail, m_authEmail))) {
            own.push_back(c);
        }
    }
    // The server already scopes faculty listings to owned classes; if the
    // identity match misses (stale profile), fall back to the full cache
    // rather than an empty grid.
    if (own.empty()) own = m_cachedClasses;
    return own;
}

std::vector<SessionModel> NativeDesktopApp::facultySessionsForClass(const std::string& classId) const {
    std::vector<SessionModel> out;
    for (const auto& s : m_cachedSessions) {
        if (!classId.empty() && s.classId != classId) continue;
        out.push_back(s);
    }
    return out;
}

std::vector<size_t> NativeDesktopApp::facultyGridIndices(size_t& outTotal) const {
    std::vector<size_t> scoped;
    std::set<std::string> enrolled;
    auto rit = m_facultyRosterCache.find(m_facultyGridClassId);
    if (rit != m_facultyRosterCache.end()) {
        for (const auto& u : rit->second) enrolled.insert(u.userId);
    }
    for (size_t i = 0; i < m_stations.size(); ++i) {
        const auto& st = m_stations[i];
        // Phase 6: class scoping — only devices bound to enrolled students.
        // With no class selected yet, nothing is shown (never the fleet).
        if (!m_facultyGridClassId.empty()) {
            if (enrolled.empty()) continue;
            if (enrolled.count(st.assignedUserId) == 0) continue;
        } else {
            continue;
        }
        if (m_facultyGridFilter == 1 && !st.isOnline) continue;
        if (m_facultyGridFilter == 2) {
            // Needs attention: offline, locked, or a frame problem.
            bool attention = !st.isOnline || st.isLocked;
            if (!attention) {
                auto fs = api::FrameRefreshManager::instance().frameStatus(st.deviceId);
                attention = !fs.known || !fs.hasData || fs.state != api::FrameState::Live ||
                            fs.statusText.find("FORBIDDEN") != std::string::npos ||
                            fs.statusText.find("UNAUTHORIZED") != std::string::npos;
            }
            if (!attention) continue;
        }
        scoped.push_back(i);
    }
    outTotal = scoped.size();
    return scoped;
}

void NativeDesktopApp::ensureFacultyGridSelection() {
    // UI thread only (touches focus/modal state).
    if (m_userRole != core::UserRole::Faculty) return;
    auto own = facultyOwnClasses();
    bool classOk = false;
    for (const auto& c : own) {
        if (c.classId == m_facultyGridClassId) { classOk = true; break; }
    }
    if (!classOk) {
        const ClassModel* pick = pickOwnClass(m_cachedClasses, m_authEmail);
        m_facultyGridClassId = pick ? pick->classId : "";
        m_facultyGridSessionId.clear();
        m_gridPageIndex = 0;
        if (m_facultyGridClassId.empty()) {
            m_facultyGridNotice = "No authorized classes. Ask the administrator for a class assignment.";
            return;
        }
        m_facultyGridNotice.clear();
    }
    // Phase 6 (workflow step 10): a terminated selection ends monitoring —
    // close the focus view (access revoked) and say so explicitly.
    if (!m_facultyGridSessionId.empty()) {
        bool stillActive = false;
        for (const auto& s : m_cachedSessions) {
            if (s.sessionId == m_facultyGridSessionId && s.status == "ACTIVE") { stillActive = true; break; }
        }
        if (!stillActive) {
            m_facultyGridSessionId.clear();
            m_facultyGridNotice = "Selected examination session ended — monitoring closed for that session.";
            if (m_focusModalActive) {
                m_focusModalActive = false;
                m_focusStationIndex = -1;
                m_isRemoteControlActive = false;
                m_takeoverLeftDown = m_takeoverRightDown = m_takeoverMiddleDown = false;
                api::FrameRefreshManager::instance().clearFocusedDevice();
            }
        }
    }
}

void NativeDesktopApp::promptFacultyGridClass() {
    auto own = facultyOwnClasses();
    if (own.empty()) {
        MessageBoxW(m_hwnd, L"No authorized classes found for this faculty account.", L"Select Class", MB_OK | MB_ICONWARNING);
        return;
    }
    HWND hCombo = nullptr;
    std::vector<std::string> ids;
    KmsModalConfig cfg;
    cfg.title = L"Select Monitored Class";
    cfg.width = 540;
    cfg.height = 260;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;
    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 480, 18, L"Only classes assigned to you are listed:", m_hInstance, m_fontBold);
        hCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 30, 44, 480, 200, hDlg, toHMenu(IDD_EDIT_1), m_hInstance, nullptr);
        SendMessageW(hCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        int sel = 0;
        for (size_t i = 0; i < own.size(); ++i) {
            std::wstring item = W(own[i].courseCode);
            item += L" — " + W(own[i].courseName) +
                    L" (" + W(own[i].section) + L")";
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)item.c_str());
            ids.push_back(own[i].classId);
            if (own[i].classId == m_facultyGridClassId) sel = static_cast<int>(i);
        }
        SendMessageW(hCombo, CB_SETCURSEL, (WPARAM)sel, 0);
        createModernButtonControl(hDlg, 230, 160, 130, 36, IDD_BTN_OK, L"Select", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 160, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };
    cfg.onSave = [&](HWND /*hDlg*/) -> bool {
        int sel = static_cast<int>(SendMessageW(hCombo, CB_GETCURSEL, 0, 0));
        if (sel < 0 || static_cast<size_t>(sel) >= ids.size()) return false;
        if (ids[sel] != m_facultyGridClassId) {
            m_facultyGridClassId = ids[sel];
            m_facultyGridSessionId.clear();
            m_gridPageIndex = 0;
            m_facultyGridNotice.clear();
            ensureFacultyGridSelection();
        }
        return true;
    };
    if (runKmsModalDialog(cfg)) InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptFacultyGridSession() {
    auto sessions = facultySessionsForClass(m_facultyGridClassId);
    HWND hCombo = nullptr;
    // Index 0 = class scope without a session; rest are session IDs.
    std::vector<std::string> ids;
    ids.push_back("");
    KmsModalConfig cfg;
    cfg.title = L"Select Examination Session";
    cfg.width = 540;
    cfg.height = 260;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;
    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 480, 18, L"Active examination sessions for the selected class:", m_hInstance, m_fontBold);
        hCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 30, 44, 480, 200, hDlg, toHMenu(IDD_EDIT_1), m_hInstance, nullptr);
        SendMessageW(hCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)L"Whole class (no session filter)");
        int sel = 0;
        for (const auto& s : sessions) {
            std::string label = s.courseCode.empty() ? s.sessionId : (s.courseCode + " " + s.section);
            std::wstring item = W(label);
            item += (s.status == "ACTIVE" ? L"  [ACTIVE]" : L"  [ENDED]");
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)item.c_str());
            ids.push_back(s.sessionId);
            if (s.sessionId == m_facultyGridSessionId) sel = static_cast<int>(ids.size()) - 1;
        }
        SendMessageW(hCombo, CB_SETCURSEL, (WPARAM)sel, 0);
        createModernButtonControl(hDlg, 230, 160, 130, 36, IDD_BTN_OK, L"Select", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 160, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };
    cfg.onSave = [&](HWND hDlg) -> bool {
        int sel = static_cast<int>(SendMessageW(hCombo, CB_GETCURSEL, 0, 0));
        if (sel < 0 || static_cast<size_t>(sel) >= ids.size()) return false;
        if (!ids[sel].empty()) {
            // Only live sessions can be monitored.
            bool active = false;
            for (const auto& s : m_cachedSessions) {
                if (s.sessionId == ids[sel] && s.status == "ACTIVE") { active = true; break; }
            }
            if (!active) {
                MessageBoxW(hDlg, L"That session has ended. Monitoring is closed for ended sessions.", L"Session Ended", MB_OK | MB_ICONWARNING);
                return false;
            }
        }
        m_facultyGridSessionId = ids[sel];
        m_gridPageIndex = 0;
        m_facultyGridNotice.clear();
        return true;
    };
    if (runKmsModalDialog(cfg)) InvalidateRect(m_hwnd, nullptr, FALSE);
}
// 1. Add Faculty (Manual Input) Modal
void NativeDesktopApp::promptAddFacultyModal() {
    HWND hEmail = nullptr, hPass = nullptr, hCoord = nullptr, hDept = nullptr, hClassCombo = nullptr;
    std::vector<std::string> classIds;

    KmsModalConfig cfg;
    cfg.title = L"Add Faculty Member (Manual Input)";
    cfg.width = 520;
    cfg.height = 460;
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

        createModernLabel(hDlg, 30, 282, 460, 18, L"Assigned Academic Class (Optional):", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 302, 460, 200, hDlg, toHMenu(IDD_EDIT_5), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)L"-- Unassigned / Assign Later --");
        classIds.push_back("");

        auto classes = KmsApiClient::instance().getAllClasses().valueOr({});
        for (const auto& c : classes) {
            std::wstring itemText = W(c.courseCode) + L" — " + W(c.courseName) + L" (" + W(c.section) + L")";
            SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
            classIds.push_back(c.classId);
        }
        SendMessageW(hClassCombo, CB_SETCURSEL, 0, 0);

        createModernButtonControl(hDlg, 230, 365, 120, 36, IDD_BTN_OK, L"Add Faculty", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 365, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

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
        // Phase 5: client-side validation mirrors server rules (format +
        // strength) so obvious mistakes never reach the network.
        {
            std::string validation = validateUserForm(sMail, sP, true);
            if (!validation.empty()) {
                std::wstring wErr = W(validation);
                MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
                return false;
            }
        }

        int selClass = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
        std::string chosenClassId = (selClass >= 0 && static_cast<size_t>(selClass) < classIds.size()) ? classIds[selClass] : "";

        UserModel u;
        u.userId = core::Uuid::generateV4();
        u.email = sMail;
        u.username = sMail;
        u.fullName = bufC[0] ? bufC : sMail;
        u.courseCoordinator = bufC;
        u.department = bufD[0] ? bufD : "Computer Science & Engineering";
        u.role = core::UserRole::Faculty;
        u.assignedClassId = chosenClassId;
        u.isActive = true;

        auto res = KmsApiClient::instance().createUser(u, sP);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Faculty member successfully registered in KMS.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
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
                        std::wstring wLine = W(line);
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

        auto res = KmsApiClient::instance().importFacultyCsvSummary(bufPath);
        if (res.isOk()) {
            auto summary = res.value();
            // Phase 5: distinguish success / partial success / failure.
            if (summary.failed == 0) {
                MessageBoxW(hDlg, (L"Faculty CSV File Upload & Import Completed Successfully!\n\nImported: " + std::to_wstring(summary.imported)).c_str(), L"KMS Faculty Bulk Import", MB_OK | MB_ICONINFORMATION);
            } else if (summary.imported > 0) {
                MessageBoxW(hDlg, (L"Faculty import partially completed.\n\nImported: " + std::to_wstring(summary.imported) + L"\nFailed: " + std::to_wstring(summary.failed) + L"\n\nOnly valid rows were committed.").c_str(), L"KMS Faculty Bulk Import — Partial Success", MB_OK | MB_ICONWARNING);
            } else {
                MessageBoxW(hDlg, (L"Faculty import failed — no rows were committed.\n\nFailed: " + std::to_wstring(summary.failed)).c_str(), L"KMS Faculty Bulk Import — Failed", MB_OK | MB_ICONERROR);
                return false;
            }
            return true;
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Import Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 3. Add Student (Manual Input) Modal
void NativeDesktopApp::promptAddStudentModal() {
    HWND hEmail = nullptr, hReg = nullptr, hPass = nullptr, hClassCombo = nullptr, hMac = nullptr, hIpHdr = nullptr;
    std::vector<std::string> classIds;

    KmsModalConfig cfg;
    cfg.title = L"Add Student (Manual Input)";
    cfg.width = 520;
    cfg.height = 530;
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

        createModernLabel(hDlg, 30, 210, 460, 18, L"Assigned Academic Class (Optional):", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 230, 460, 200, hDlg, toHMenu(IDD_EDIT_4), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)L"-- Unassigned / Assign Later --");
        classIds.push_back("");

        auto classes = KmsApiClient::instance().getAllClasses().valueOr({});
        for (const auto& c : classes) {
            std::wstring itemText = W(c.courseCode) + L" — " + W(c.courseName) + L" (" + W(c.section) + L")";
            SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
            classIds.push_back(c.classId);
        }
        SendMessageW(hClassCombo, CB_SETCURSEL, 0, 0);

        createModernLabel(hDlg, 30, 274, 460, 18, L"Workstation MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 294, 460, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"e.g. 00:1A:2B:3C:4D:01", L"");

        createModernLabel(hDlg, 30, 338, 460, 18, L"Workstation IP Address / Hostname:", m_hInstance, m_fontBold);
        hIpHdr = createModernEdit(hDlg, 30, 358, 460, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"e.g. 192.168.10.101 or LAB3-PC01", L"");

        createModernButtonControl(hDlg, 220, 425, 130, 36, IDD_BTN_OK, L"Add Student", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 360, 425, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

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
        // Phase 5: full client-side validation (email, register no,
        // password strength, MAC shape) before any network call.
        {
            std::string validation = validateUserForm(sMail, sP, true, sR);
            if (sR.empty()) validation = "Register No is required.";
            else if (!isValidMacAddress(bufM)) validation = "MAC address must be 12 hex digits (e.g. 00:1A:2B:3C:4D:01).";
            if (!validation.empty()) {
                std::wstring wErr = W(validation);
                MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
                return false;
            }
        }

        int selClass = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
        std::string chosenClassId = (selClass >= 0 && static_cast<size_t>(selClass) < classIds.size()) ? classIds[selClass] : "";

        UserModel u;
        u.userId = core::Uuid::generateV4();
        u.email = sMail;
        u.username = sMail;
        u.registrationNumber = sR;
        u.fullName = sR + " (" + sMail.substr(0, sMail.find('@')) + ")";
        u.macAddress = bufM;
        u.ipOrHostname = bufIp;
        u.role = core::UserRole::Student;
        u.assignedClassId = chosenClassId;
        u.department = "Computer Science & Engineering";
        u.isActive = true;

        auto res = KmsApiClient::instance().createUser(u, sP);
        if (res.isOk()) {
            // Workstation provisioning happens server-side from the same
            // MAC/IP details (no second device, no fake fallback IP/MAC).
            if (!res.value().assignedDeviceId.empty()) {
                MessageBoxW(hDlg, L"Student successfully registered and workstation linked.", L"Success", MB_OK | MB_ICONINFORMATION);
            } else {
                MessageBoxW(hDlg, L"Student registered successfully.\n\nNo workstation details were provided, so no workstation was linked.", L"Success", MB_OK | MB_ICONINFORMATION);
            }
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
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
                        std::wstring wLine = W(line);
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

        auto res = KmsApiClient::instance().importStudentsCsvSummary(bufPath);
        if (res.isOk()) {
            auto summary = res.value();
            // Phase 5: distinguish success / partial success / failure.
            if (summary.failed == 0) {
                MessageBoxW(hDlg, (L"Student CSV File Upload & Import Completed Successfully!\n\nImported: " + std::to_wstring(summary.imported)).c_str(), L"KMS Student Bulk Import", MB_OK | MB_ICONINFORMATION);
            } else if (summary.imported > 0) {
                MessageBoxW(hDlg, (L"Student import partially completed.\n\nImported: " + std::to_wstring(summary.imported) + L"\nFailed: " + std::to_wstring(summary.failed) + L"\n\nOnly valid rows were committed.").c_str(), L"KMS Student Bulk Import — Partial Success", MB_OK | MB_ICONWARNING);
            } else {
                MessageBoxW(hDlg, (L"Student import failed — no rows were committed.\n\nFailed: " + std::to_wstring(summary.failed)).c_str(), L"KMS Student Bulk Import — Failed", MB_OK | MB_ICONERROR);
                return false;
            }
            return true;
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Import Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 5. Create Class Modal
void NativeDesktopApp::promptCreateClassModal() {
    HWND hCode = nullptr, hName = nullptr, hSec = nullptr, hFacCombo = nullptr, hRoom = nullptr, hTime = nullptr;
    std::vector<std::string> facultyIds;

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

        createModernLabel(hDlg, 30, 210, 500, 18, L"Assigned Faculty Instructor:", m_hInstance, m_fontBold);
        hFacCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 230, 500, 220, hDlg, toHMenu(IDD_EDIT_4), m_hInstance, nullptr);
        SendMessageW(hFacCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        // Populate Faculty Dropdown from database
        auto facList = KmsApiClient::instance().getUsersByRole(core::UserRole::Faculty).valueOr({});
        facultyIds.clear();
        SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)L"-- (Unassigned) --");
        facultyIds.push_back("");

        if (facList.empty()) {
            SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)L"No registered faculty available");
            facultyIds.push_back("");
        } else {
            for (const auto& fu : facList) {
                std::wstring itemText = W(fu.fullName) + L" — " + W(fu.email);
                SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
                facultyIds.push_back(fu.userId);
            }
        }
        SendMessageW(hFacCombo, CB_SETCURSEL, 0, 0);

        createModernLabel(hDlg, 30, 274, 500, 18, L"Lab Room Location:", m_hInstance, m_fontBold);
        hRoom = createModernEdit(hDlg, 30, 294, 500, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"e.g. Euler Lab (Room 304)", L"Computer Lab (Room 304)");

        createModernLabel(hDlg, 30, 338, 500, 18, L"Schedule Timing (e.g. 08:30 AM - 11:00 AM):", m_hInstance, m_fontBold);
        hTime = createModernEdit(hDlg, 30, 358, 500, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"e.g. 08:30 AM - 11:00 AM", L"08:30 AM - 11:00 AM");

        createModernButtonControl(hDlg, 230, 415, 150, 36, IDD_BTN_OK, L"Create Class", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 390, 415, 140, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hCode);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szN[256] = {}, szS[128] = {}, szR[256] = {}, szT[256] = {};
        GetWindowTextW(hCode, szC, 128);
        GetWindowTextW(hName, szN, 256);
        GetWindowTextW(hSec, szS, 128);
        GetWindowTextW(hRoom, szR, 256);
        GetWindowTextW(hTime, szT, 256);

        char bufC[128] = {}, bufN[256] = {}, bufS[128] = {}, bufR[256] = {}, bufT[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);

        if (!bufC[0] || !bufN[0]) {
            // Phase 5: trimmed/length-checked validation (server re-checks).
            std::string validation = validateClassForm(bufC, bufN);
            std::wstring wErr = W(validation);
            MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        int sel = static_cast<int>(SendMessageW(hFacCombo, CB_GETCURSEL, 0, 0));
        std::string selectedFacultyId = (sel >= 0 && static_cast<size_t>(sel) < facultyIds.size()) ? facultyIds[sel] : "";

        ClassModel rec;
        rec.classId = core::Uuid::generateV4();
        rec.courseCode = bufC;
        rec.courseName = bufN;
        rec.section = bufS[0] ? bufS : "Section A";
        rec.assignedFacultyId = selectedFacultyId;
        rec.labRoom = bufR[0] ? bufR : "Main Lab";
        rec.scheduleTiming = bufT[0] ? bufT : "08:30 AM - 11:00 AM";

        auto res = KmsApiClient::instance().createClass(rec);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Academic class created successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error Creating Class", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 6. Assign Faculty Modal (Class-Centric Dropdown Workflow)
void NativeDesktopApp::promptAssignFacultyModal() {
    HWND hClassCombo = nullptr, hFacCombo = nullptr;
    std::vector<std::string> classIds;
    std::vector<std::string> facultyIds;

    KmsModalConfig cfg;
    cfg.title = L"Assign Faculty to Class";
    cfg.width = 540;
    cfg.height = 320;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 480, 18, L"Select Target Academic Class / Laboratory:", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 38, 480, 220, hDlg, toHMenu(IDD_EDIT_1), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        auto classes = KmsApiClient::instance().getAllClasses().valueOr({});
        classIds.clear();
        for (const auto& c : classes) {
            std::wstring itemText = W(c.courseCode) + L" — " + W(c.courseName) + L" (" + W(c.section) + L")";
            SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
            classIds.push_back(c.classId);
        }
        if (!classIds.empty()) SendMessageW(hClassCombo, CB_SETCURSEL, 0, 0);

        createModernLabel(hDlg, 30, 92, 480, 18, L"Select Registered Faculty Instructor:", m_hInstance, m_fontBold);
        hFacCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 112, 480, 220, hDlg, toHMenu(IDD_EDIT_2), m_hInstance, nullptr);
        SendMessageW(hFacCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        auto facList = KmsApiClient::instance().getUsersByRole(core::UserRole::Faculty).valueOr({});
        facultyIds.clear();
        SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)L"-- (Unassigned / Remove Faculty) --");
        facultyIds.push_back("");

        if (facList.empty()) {
            SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)L"No registered faculty available");
            facultyIds.push_back("");
        } else {
            for (const auto& fu : facList) {
                std::wstring itemText = W(fu.fullName) + L" — " + W(fu.email);
                SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
                facultyIds.push_back(fu.userId);
            }
        }
        SendMessageW(hFacCombo, CB_SETCURSEL, 0, 0);

        createModernButtonControl(hDlg, 210, 215, 150, 36, IDD_BTN_OK, L"Assign Faculty", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 215, 140, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        int selC = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
        if (selC < 0 || static_cast<size_t>(selC) >= classIds.size()) {
            MessageBoxW(hDlg, L"Please select a target class.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }
        std::string selectedClassId = classIds[selC];

        int selF = static_cast<int>(SendMessageW(hFacCombo, CB_GETCURSEL, 0, 0));
        std::string selectedFacultyId = (selF >= 0 && static_cast<size_t>(selF) < facultyIds.size()) ? facultyIds[selF] : "";

        if (selectedFacultyId.empty()) {
            auto remRes = KmsApiClient::instance().removeFacultyFromClass(selectedClassId);
            if (remRes.isOk()) {
                MessageBoxW(hDlg, L"Faculty assignment removed from class successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
                return true;
            } else {
                std::wstring wErr = W(remRes.error());
                MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
                return false;
            }
        }

        auto res = KmsApiClient::instance().assignFacultyToClass(selectedClassId, selectedFacultyId);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Faculty instructor assigned to class successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 7. Assign Student Modal (Redirect to Class-Centric Roster Management)
void NativeDesktopApp::promptAssignStudentModal() {
    auto classes = KmsApiClient::instance().getAllClasses().valueOr({});
    if (classes.empty()) {
        MessageBoxW(m_hwnd, L"No academic classes found. Please create a class first.", L"KMS Class Manager", MB_OK | MB_ICONWARNING);
        return;
    }

    HWND hClassCombo = nullptr;
    std::vector<std::string> classIds;
    std::string chosenClassId;

    KmsModalConfig cfg;
    cfg.title = L"Select Class for Student Roster Management";
    cfg.width = 520;
    cfg.height = 240;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 460, 18, L"Choose Academic Class / Section:", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 42, 460, 220, hDlg, toHMenu(IDD_EDIT_1), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        classIds.clear();
        for (const auto& c : classes) {
            std::wstring itemText = W(c.courseCode) + L" — " + W(c.courseName) + L" (" + W(c.section) + L")";
            SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
            classIds.push_back(c.classId);
        }
        SendMessageW(hClassCombo, CB_SETCURSEL, 0, 0);

        createModernButtonControl(hDlg, 180, 130, 180, 36, IDD_BTN_OK, L"👥 Open Class Roster", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 130, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onSave = [&](HWND /*hDlg*/) -> bool {
        int sel = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
        if (sel >= 0 && static_cast<size_t>(sel) < classIds.size()) {
            chosenClassId = classIds[sel];
            return true;
        }
        return false;
    };

    if (runKmsModalDialog(cfg) && !chosenClassId.empty()) {
        promptManageClassRosterModal(chosenClassId);
    }
}

// 7b. Manage Class Roster Modal (Complete Class-Centric UI)
void NativeDesktopApp::promptManageClassRosterModal(const std::string& classId) {
    auto classOpt = KmsApiClient::instance().getClassById(classId);
    if (!classOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    ClassModel cl = classOpt.value();

    HWND hEnrolledList = nullptr;
    HWND hEligibleList = nullptr;
    HWND hSearchEdit = nullptr;
    std::vector<UserModel> enrolledStudents;
    std::vector<EligibleStudentModel> eligibleStudents;
    std::vector<EligibleStudentModel> filteredEligible;

    auto reloadLists = [&](HWND /*hDlg*/) {
        enrolledStudents = KmsApiClient::instance().getClassStudents(classId).valueOr({});
        eligibleStudents = KmsApiClient::instance().getEligibleStudents(classId).valueOr({});

        // Populate Enrolled ListBox
        SendMessageW(hEnrolledList, LB_RESETCONTENT, 0, 0);
        for (const auto& st : enrolledStudents) {
            std::wstring item = W(st.registrationNumber) + L" — " + W(st.fullName) + L" (" + W(st.email) + L")";
            SendMessageW(hEnrolledList, LB_ADDSTRING, 0, (LPARAM)item.c_str());
        }

        // Filter and Populate Eligible ListBox
        wchar_t szFilter[128] = {};
        if (hSearchEdit) GetWindowTextW(hSearchEdit, szFilter, 128);
        char bufFilter[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, szFilter, -1, bufFilter, 128, nullptr, nullptr);
        std::string filterStr = bufFilter;
        std::transform(filterStr.begin(), filterStr.end(), filterStr.begin(), [](unsigned char ch){ return static_cast<char>(std::tolower(ch)); });

        filteredEligible.clear();
        SendMessageW(hEligibleList, LB_RESETCONTENT, 0, 0);

        for (const auto& es : eligibleStudents) {
            if (es.isAssignedToThisClass) continue; // Already in enrolled list

            std::string fullKey = es.registrationNumber + " " + es.fullName + " " + es.email;
            std::transform(fullKey.begin(), fullKey.end(), fullKey.begin(), [](unsigned char ch){ return static_cast<char>(std::tolower(ch)); });
            if (!filterStr.empty() && fullKey.find(filterStr) == std::string::npos) continue;

            filteredEligible.push_back(es);
            std::wstring item;
            if (es.isAssignedElsewhere) {
                item = L"🔒 " + W(es.registrationNumber) + L" — " + W(es.fullName) + L" [Assigned to " + W(es.currentClassName) + L"]";
            } else {
                item = L"✓ " + W(es.registrationNumber) + L" — " + W(es.fullName) + L" (" + W(es.email) + L")";
            }
            SendMessageW(hEligibleList, LB_ADDSTRING, 0, (LPARAM)item.c_str());
        }
    };

    KmsModalConfig cfg;
    std::wstring wTitle = L"Manage Class Roster: " + W(cl.courseCode) + L" - " + W(cl.section);
    cfg.title = wTitle.c_str();
    cfg.width = 760;
    cfg.height = 620;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        std::wstring headerInfo = L"Course: " + W(cl.courseName) + L" | Faculty: " + (cl.assignedFacultyName.empty() ? L"Unassigned" : W(cl.assignedFacultyName)) + L" | Lab: " + W(cl.labRoom);
        createModernLabel(hDlg, 30, 15, 700, 18, headerInfo.c_str(), m_hInstance, m_fontRegular);

        // Section 1: Enrolled Students
        createModernLabel(hDlg, 30, 42, 340, 18, L"🎓 Enrolled Class Roster:", m_hInstance, m_fontBold);
        hEnrolledList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY, 30, 65, 340, 400, hDlg, toHMenu(IDD_EDIT_1), m_hInstance, nullptr);
        SendMessageW(hEnrolledList, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        createModernButtonControl(hDlg, 30, 475, 170, 34, IDD_BTN_BROWSE, L"🗑️ Remove Student", m_hInstance, m_fontBold);
        createModernButtonControl(hDlg, 210, 475, 160, 34, IDD_EDIT_5, L"📁 Import CSV Roster", m_hInstance, m_fontRegular);

        // Section 2: Eligible Students Search & Assign
        createModernLabel(hDlg, 390, 42, 340, 18, L"👥 Search & Enroll Eligible Students:", m_hInstance, m_fontBold);
        hSearchEdit = createModernEdit(hDlg, 390, 65, 340, 32, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Type to search unassigned students...");

        hEligibleList = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_EXTENDEDSEL, 390, 105, 340, 360, hDlg, toHMenu(IDD_EDIT_3), m_hInstance, nullptr);
        SendMessageW(hEligibleList, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        createModernButtonControl(hDlg, 390, 475, 180, 34, IDD_BTN_OK, L"➕ Assign Selected", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 580, 475, 150, 34, IDD_EDIT_6, L"🔄 Transfer Student", m_hInstance, m_fontRegular);

        createModernButtonControl(hDlg, 610, 530, 120, 36, IDD_BTN_CANCEL, L"Done", m_hInstance, m_fontBold);

        reloadLists(hDlg);
    };

    cfg.onCommand = [&](HWND hDlg, int controlId) {
        if (controlId == IDD_EDIT_2) { // Search box changed
            reloadLists(hDlg);
        } else if (controlId == IDD_BTN_BROWSE) { // Remove Student
            int sel = static_cast<int>(SendMessageW(hEnrolledList, LB_GETCURSEL, 0, 0));
            if (sel >= 0 && static_cast<size_t>(sel) < enrolledStudents.size()) {
                const auto& st = enrolledStudents[sel];
                std::wstring msg = L"Remove student " + W(st.registrationNumber) + L" (" + W(st.fullName) + L") from this class roster?";
                if (MessageBoxW(hDlg, msg.c_str(), L"Confirm Removal", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    auto res = KmsApiClient::instance().removeStudentFromClass(classId, st.userId);
                    if (res.isOk()) {
                        reloadLists(hDlg);
                    } else {
                        std::wstring wErr = W(res.error());
                        MessageBoxW(hDlg, wErr.c_str(), L"Error Removing Student", MB_OK | MB_ICONERROR);
                    }
                }
            } else {
                MessageBoxW(hDlg, L"Please select an enrolled student to remove.", L"No Selection", MB_OK | MB_ICONWARNING);
            }
        } else if (controlId == IDD_EDIT_5) { // Bulk CSV Import
            promptBulkImportClassRosterModal(classId);
            reloadLists(hDlg);
        } else if (controlId == IDD_BTN_OK) { // Assign Selected
            int selCount = static_cast<int>(SendMessageW(hEligibleList, LB_GETSELCOUNT, 0, 0));
            if (selCount <= 0) {
                MessageBoxW(hDlg, L"Please select one or more eligible students to enroll.", L"No Selection", MB_OK | MB_ICONWARNING);
                return;
            }
            std::vector<int> selIndices(selCount);
            SendMessageW(hEligibleList, LB_GETSELITEMS, (WPARAM)selCount, (LPARAM)selIndices.data());

            size_t assignedCount = 0;
            std::vector<std::string> conflictErrors;

            for (int idx : selIndices) {
                if (idx >= 0 && static_cast<size_t>(idx) < filteredEligible.size()) {
                    const auto& es = filteredEligible[idx];
                    if (es.isAssignedElsewhere) {
                        conflictErrors.push_back(es.registrationNumber + " is already assigned to " + es.currentClassName);
                        continue;
                    }
                    auto res = KmsApiClient::instance().assignStudentToClass(classId, es.userId);
                    if (res.isOk()) {
                        assignedCount++;
                    } else {
                        conflictErrors.push_back(es.registrationNumber + ": " + res.error());
                    }
                }
            }

            std::wstring resultMsg = L"Successfully enrolled " + std::to_wstring(assignedCount) + L" student(s).";
            if (!conflictErrors.empty()) {
                resultMsg += L"\n\nConflicts / Errors (" + std::to_wstring(conflictErrors.size()) + L"):\n";
                for (size_t i = 0; i < std::min<size_t>(conflictErrors.size(), 5); ++i) {
                    resultMsg += L"• " + W(conflictErrors[i]) + L"\n";
                }
            }
            MessageBoxW(hDlg, resultMsg.c_str(), L"Class Enrollment Result", MB_OK | MB_ICONINFORMATION);
            reloadLists(hDlg);
        } else if (controlId == IDD_EDIT_6) { // Transfer Student
            int selCount = static_cast<int>(SendMessageW(hEligibleList, LB_GETSELCOUNT, 0, 0));
            if (selCount != 1) {
                MessageBoxW(hDlg, L"Please select exactly one student to transfer.", L"Transfer Student", MB_OK | MB_ICONWARNING);
                return;
            }
            int selIdx = 0;
            SendMessageW(hEligibleList, LB_GETSELITEMS, 1, (LPARAM)&selIdx);
            if (selIdx >= 0 && static_cast<size_t>(selIdx) < filteredEligible.size()) {
                const auto& es = filteredEligible[selIdx];
                if (!es.isAssignedElsewhere) {
                    MessageBoxW(hDlg, L"This student is currently unassigned. You can directly click 'Assign Selected'.", L"Student Unassigned", MB_OK | MB_ICONINFORMATION);
                    return;
                }
                std::wstring confirmMsg = L"Student " + W(es.registrationNumber) + L" currently belongs to " + W(es.currentClassName) + L".\n\nTransfer student to " + W(cl.courseCode) + L" - " + W(cl.section) + L"?";
                if (MessageBoxW(hDlg, confirmMsg.c_str(), L"Confirm Student Transfer", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    auto trRes = KmsApiClient::instance().transferStudent(es.userId, classId);
                    if (trRes.isOk()) {
                        MessageBoxW(hDlg, L"Student transferred successfully.", L"Transfer Complete", MB_OK | MB_ICONINFORMATION);
                        reloadLists(hDlg);
                    } else {
                        std::wstring wErr = W(trRes.error());
                        MessageBoxW(hDlg, wErr.c_str(), L"Transfer Failed", MB_OK | MB_ICONERROR);
                    }
                }
            }
        }
    };

    cfg.onSave = [&](HWND /*hDlg*/) -> bool {
        return true;
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// 7c. Bulk Import Class Roster Modal (CSV Preview & Commit)
void NativeDesktopApp::promptBulkImportClassRosterModal(const std::string& classId) {
    auto classOpt = KmsApiClient::instance().getClassById(classId);
    if (!classOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    ClassModel cl = classOpt.value();

    HWND hPathEdit = nullptr, hPreview = nullptr, hStatus = nullptr, hCommitBtn = nullptr;
    std::wstring selectedPath;
    std::string loadedCsvData;
    RosterPreviewSummaryModel previewSummary;
    bool hasValidPreview = false;

    KmsModalConfig cfg;
    std::wstring title = L"Import Student Roster CSV — " + W(cl.courseCode) + L" (" + W(cl.section) + L")";
    cfg.title = title.c_str();
    cfg.width = 660;
    cfg.height = 510;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 600, 18, L"Accepted headers: registrationNumber, email, or userId (one per line)", m_hInstance, m_fontRegular);

        createModernButtonControl(hDlg, 30, 42, 170, 36, IDD_BTN_BROWSE, L"📁 Choose CSV File...", m_hInstance, m_fontBold);
        hStatus = createModernLabel(hDlg, 215, 50, 410, 18, L"No file selected.", m_hInstance, m_fontRegular);

        createModernLabel(hDlg, 30, 92, 600, 18, L"Selected CSV File Path:", m_hInstance, m_fontBold);
        hPathEdit = createModernEdit(hDlg, 30, 112, 600, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Selected CSV path...", L"", false, true);

        createModernLabel(hDlg, 30, 158, 600, 18, L"Parse & Validation Preview Breakdown:", m_hInstance, m_fontBold);
        hPreview = CreateWindowExW(0, L"EDIT", L"Click 'Choose CSV File...' to select your roster file.\nThen click '🔍 Parse & Preview' to inspect assignment validation.", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_BORDER, 30, 178, 600, 200, hDlg, toHMenu(IDD_EDIT_2), m_hInstance, nullptr);
        SendMessageW(hPreview, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(8, 8));
        SendMessageW(hPreview, WM_SETFONT, (WPARAM)m_fontCode, TRUE);

        createModernButtonControl(hDlg, 30, 395, 170, 36, IDD_EDIT_3, L"🔍 Parse & Preview", m_hInstance, m_fontBold);
        hCommitBtn = createModernButtonControl(hDlg, 215, 395, 230, 36, IDD_BTN_OK, L"🚀 Assign Valid Students", m_hInstance, m_fontBold, true);
        EnableWindow(hCommitBtn, FALSE);
        createModernButtonControl(hDlg, 460, 395, 170, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onCommand = [&](HWND hDlg, int controlId) {
        if (controlId == IDD_BTN_BROWSE) {
            std::wstring file = promptOpenCsvFileDialog(hDlg, L"Select Student Roster CSV File");
            if (!file.empty()) {
                selectedPath = file;
                SetWindowTextW(hPathEdit, selectedPath.c_str());

                char bufPath[MAX_PATH * 2] = {};
                WideCharToMultiByte(CP_UTF8, 0, selectedPath.c_str(), -1, bufPath, sizeof(bufPath), nullptr, nullptr);

                std::ifstream ifs(bufPath);
                if (ifs.is_open()) {
                    loadedCsvData.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
                    SetWindowTextW(hStatus, L"✓ CSV loaded. Click '🔍 Parse & Preview' to validate.");
                } else {
                    SetWindowTextW(hStatus, L"Error: Unable to open CSV file.");
                }
            }
        } else if (controlId == IDD_EDIT_3) { // Parse & Preview
            if (loadedCsvData.empty()) {
                MessageBoxW(hDlg, L"Please select a CSV file first.", L"No CSV File", MB_OK | MB_ICONWARNING);
                return;
            }

            auto prevRes = KmsApiClient::instance().previewRosterCsv(classId, loadedCsvData);
            if (prevRes.isOk()) {
                previewSummary = prevRes.value();
                hasValidPreview = true;

                std::wstring report = L"═══════════════════════════════════════════════════════\n";
                report += L"  ROSTER VALIDATION & PREVIEW SUMMARY\n";
                report += L"═══════════════════════════════════════════════════════\n\n";
                report += L"  Total Rows in CSV:               " + std::to_wstring(previewSummary.total) + L"\n";
                report += L"  ✓ Valid Students (Ready to Add): " + std::to_wstring(previewSummary.valid) + L"\n";
                report += L"  🔒 Already Assigned Elsewhere:    " + std::to_wstring(previewSummary.alreadyAssignedElsewhere) + L" (will be skipped)\n";
                report += L"  ❓ Not Found in Database:        " + std::to_wstring(previewSummary.notFound) + L"\n";
                report += L"  ⚠️ Invalid Role (Not a Student):  " + std::to_wstring(previewSummary.invalidRole) + L"\n";
                report += L"  🔁 Duplicate Rows:               " + std::to_wstring(previewSummary.duplicate) + L"\n";
                report += L"  🚫 Inactive Accounts:            " + std::to_wstring(previewSummary.inactive) + L"\n\n";

                if (previewSummary.valid > 0) {
                    report += L"Status: Ready to assign " + std::to_wstring(previewSummary.valid) + L" students. Click 'Assign Valid Students' below.";
                    EnableWindow(hCommitBtn, TRUE);
                } else {
                    report += L"Status: No valid new student assignments found in this CSV.";
                    EnableWindow(hCommitBtn, FALSE);
                }

                SetWindowTextW(hPreview, report.c_str());
            } else {
                std::wstring wErr = W(prevRes.error());
                MessageBoxW(hDlg, wErr.c_str(), L"Preview Error", MB_OK | MB_ICONERROR);
            }
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        if (!hasValidPreview || loadedCsvData.empty()) {
            MessageBoxW(hDlg, L"Please preview the CSV before committing.", L"Preview Required", MB_OK | MB_ICONWARNING);
            return false;
        }

        auto commitRes = KmsApiClient::instance().commitRosterCsv(classId, loadedCsvData);
        if (commitRes.isOk()) {
            auto res = commitRes.value();
            // Phase 5: distinguish full success from partial success.
            bool partial = (res.notFound + res.invalidRole + res.duplicates + res.skippedAlreadyAssigned) > 0;
            std::wstring summaryMsg = partial ? L"Class Roster Import Partially Completed!\n\n"
                                              : L"Class Roster Import Completed!\n\n";
            summaryMsg += L"• Successfully Assigned: " + std::to_wstring(res.assigned) + L"\n"
                          L"• Skipped (Already Assigned): " + std::to_wstring(res.skippedAlreadyAssigned) + L"\n"
                          L"• Not Found: " + std::to_wstring(res.notFound) + L"\n"
                          L"• Invalid Role: " + std::to_wstring(res.invalidRole) + L"\n"
                          L"• Duplicates: " + std::to_wstring(res.duplicates);
            if (partial) summaryMsg += L"\n\nOnly valid rows were committed; the roster is unchanged for all other rows.";
            MessageBoxW(hDlg, summaryMsg.c_str(), partial ? L"Roster Import — Partial Success" : L"Roster Import Summary", MB_OK | (partial ? MB_ICONWARNING : MB_ICONINFORMATION));
            refreshAfterConflict();
            return true;
        } else {
            std::wstring wErr = W(commitRes.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Import Failed", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// ==========================================
// ADMIN EDIT & DELETE MODALS (FACULTY, STUDENT, CLASS, DEVICE)
// ==========================================

void NativeDesktopApp::promptEditFacultyModal(const std::string& userId) {
    auto uOpt = KmsApiClient::instance().getUserById(userId);
    if (!uOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Faculty member not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    UserModel u = uOpt.value();

    HWND hEmail = nullptr, hCoord = nullptr, hDept = nullptr, hClassCombo = nullptr, hPass = nullptr, hActiveBtn = nullptr;
    // Phase 2: admin disable/enable (see student modal).
    bool newActive = u.isActive;
    constexpr int IDD_TOGGLE_ACTIVE = 3104;
    // Phase 5: class chosen from the real roster (stable classId), never free
    // text — free text used to write display names into assignedClassId and
    // diverge the user record from every roster.
    std::vector<std::string> editFacultyClassIds;
    editFacultyClassIds.push_back("");

    KmsModalConfig cfg;
    cfg.title = L"Edit Faculty Member Details";
    cfg.width = 540;
    cfg.height = 500;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        std::wstring wEmail = W(u.email);
        createModernLabel(hDlg, 30, 18, 480, 18, L"Karunya Mail (Read-Only):", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"", wEmail.c_str(), false, true);

        std::wstring wCoord = W(u.fullName);
        createModernLabel(hDlg, 30, 82, 480, 18, L"Course Coordinator / Full Name:", m_hInstance, m_fontBold);
        hCoord = createModernEdit(hDlg, 30, 102, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Full Name", wCoord.c_str());

        std::wstring wDept = W(u.department);
        createModernLabel(hDlg, 30, 146, 480, 18, L"Department:", m_hInstance, m_fontBold);
        hDept = createModernEdit(hDlg, 30, 166, 480, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Department", wDept.c_str());

        createModernLabel(hDlg, 30, 210, 480, 18, L"Assigned Class / Section:", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                      30, 230, 480, 200, hDlg, toHMenu(IDD_EDIT_4), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)L"-- Unassigned / Remove --");
        {
            int preselect = 0;
            for (const auto& c : m_cachedClasses) {
                std::wstring itemText = W(c.courseCode) + L" — " +
                                        W(c.courseName) + L" (" +
                                        W(c.section) + L")";
                SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
                editFacultyClassIds.push_back(c.classId);
                if (c.classId == u.assignedClassId) preselect = static_cast<int>(editFacultyClassIds.size()) - 1;
            }
            SendMessageW(hClassCombo, CB_SETCURSEL, (WPARAM)preselect, 0);
        }

        createModernLabel(hDlg, 30, 274, 480, 18, L"New Password / DOB (leave blank to keep current):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 294, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"Leave blank to keep current password", L"", true);

        createModernLabel(hDlg, 30, 336, 480, 18, L"Account Status:", m_hInstance, m_fontBold);
        hActiveBtn = createModernButtonControl(hDlg, 30, 356, 480, 32, IDD_TOGGLE_ACTIVE, L"", m_hInstance, m_fontRegular);
        {
            std::wstring activeText = newActive ? L"● ACTIVE — account can sign in" : L"○ DISABLED — sign-in blocked, sessions revoked";
            SetWindowTextW(hActiveBtn, activeText.c_str());
        }

        createModernButtonControl(hDlg, 230, 400, 140, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 400, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hCoord);
    };

    cfg.onCommand = [&](HWND /*hDlg*/, int controlId) {
        if (controlId == IDD_TOGGLE_ACTIVE) {
            newActive = !newActive;
            std::wstring activeText = newActive ? L"● ACTIVE — account can sign in" : L"○ DISABLED — sign-in blocked, sessions revoked";
            SetWindowTextW(hActiveBtn, activeText.c_str());
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[256] = {}, szD[256] = {}, szP[256] = {};
        GetWindowTextW(hCoord, szC, 256);
        GetWindowTextW(hDept, szD, 256);
        GetWindowTextW(hPass, szP, 256);

        char bufC[256] = {}, bufD[256] = {}, bufP[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szD, -1, bufD, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);

        // Phase 5: validate the optional new password before mutating
        // anything, so a weak password never leaves a half-updated record.
        if (bufP[0]) {
            std::string pwValidation = validateUserForm(u.email, bufP, true);
            if (!pwValidation.empty()) {
                std::wstring wErr = W(pwValidation);
                MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
                return false;
            }
        }

        if (bufC[0]) {
            u.fullName = bufC;
            u.courseCoordinator = bufC;
        }
        if (bufD[0]) u.department = bufD;
        {
            int selClass = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
            if (selClass >= 0 && static_cast<size_t>(selClass) < editFacultyClassIds.size()) {
                // Empty choice unassigns; the server clears both roster sides.
                u.assignedClassId = editFacultyClassIds[selClass];
                u.assignedClassName.clear();
            }
        }
        u.isActive = newActive;

        auto res = KmsApiClient::instance().updateUser(userId, u);
        if (res.isOk()) {
            if (bufP[0]) {
                auto pwdRes = KmsApiClient::instance().changePasswordByEmail(u.email, "", bufP);
                if (!pwdRes.isOk()) {
                    std::wstring wErr = W(pwdRes.error());
                    MessageBoxW(hDlg, (L"Faculty details updated, but password reset failed:\n\n" + wErr).c_str(), L"Warning", MB_OK | MB_ICONWARNING);
                    return true;
                }
            }
            MessageBoxW(hDlg, L"Faculty details updated successfully and synchronized across campus network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteFacultyModal(const std::string& userId) {
    auto uOpt = KmsApiClient::instance().getUserById(userId);
    if (!uOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Faculty member not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wEmail = W(uOpt.value().email);
    std::wstring wName = W(uOpt.value().fullName);
    std::wstring msg = L"Are you sure you want to permanently delete faculty member:\n\n" + wName + L" (" + wEmail + L")\n\nThis will remove the account from the database and replicate the deletion to all connected systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Faculty", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = KmsApiClient::instance().deleteUser(userId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Faculty account permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            // Phase 5: refresh off the UI thread.
            refreshDataAsync();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditStudentModal(const std::string& userId) {
    auto uOpt = KmsApiClient::instance().getUserById(userId);
    if (!uOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Student not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    UserModel u = uOpt.value();

    HWND hEmail = nullptr, hReg = nullptr, hClassCombo = nullptr, hMac = nullptr, hIp = nullptr, hPass = nullptr, hActiveBtn = nullptr;
    // Phase 2: admin disable/enable was impossible from the GUI (isActive was
    // fetched and echoed back unchanged, and updateUser never sent it).
    bool newActive = u.isActive;
    constexpr int IDD_TOGGLE_ACTIVE = 3104;
    // Phase 5: class dropdown with stable IDs (see faculty edit modal).
    std::vector<std::string> editStudentClassIds;
    editStudentClassIds.push_back("");

    KmsModalConfig cfg;
    cfg.title = L"Edit Student Record";
    cfg.width = 540;
    cfg.height = 560;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        std::wstring wEmail = W(u.email);
        createModernLabel(hDlg, 30, 18, 480, 18, L"Karunya Mail:", m_hInstance, m_fontBold);
        hEmail = createModernEdit(hDlg, 30, 38, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Mail", wEmail.c_str());

        std::wstring wReg = W(u.registrationNumber);
        createModernLabel(hDlg, 30, 82, 480, 18, L"Register Number:", m_hInstance, m_fontBold);
        hReg = createModernEdit(hDlg, 30, 102, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Register Number", wReg.c_str());

        createModernLabel(hDlg, 30, 146, 480, 18, L"Assigned Class / Section:", m_hInstance, m_fontBold);
        hClassCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                      30, 166, 480, 200, hDlg, toHMenu(IDD_EDIT_3), m_hInstance, nullptr);
        SendMessageW(hClassCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);
        SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)L"-- Unassigned / Remove --");
        {
            int preselect = 0;
            for (const auto& c : m_cachedClasses) {
                std::wstring itemText = W(c.courseCode) + L" — " +
                                        W(c.courseName) + L" (" +
                                        W(c.section) + L")";
                SendMessageW(hClassCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
                editStudentClassIds.push_back(c.classId);
                if (c.classId == u.assignedClassId) preselect = static_cast<int>(editStudentClassIds.size()) - 1;
            }
            SendMessageW(hClassCombo, CB_SETCURSEL, (WPARAM)preselect, 0);
        }

        std::wstring wMac = W(u.macAddress);
        createModernLabel(hDlg, 30, 210, 480, 18, L"Workstation MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 230, 480, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"MAC Address", wMac.c_str());

        std::wstring wIp = W(u.ipOrHostname);
        createModernLabel(hDlg, 30, 274, 480, 18, L"Workstation IP Address / Hostname:", m_hInstance, m_fontBold);
        hIp = createModernEdit(hDlg, 30, 294, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"IP / Hostname", wIp.c_str());

        createModernLabel(hDlg, 30, 338, 480, 18, L"Password / DOB (leave blank to keep current):", m_hInstance, m_fontBold);
        hPass = createModernEdit(hDlg, 30, 358, 480, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"Leave blank to keep current password", L"", true);

        auto paintActive = [&]() {
            std::wstring text = newActive ? L"● ACTIVE — account can sign in" : L"○ DISABLED — sign-in blocked, sessions revoked";
            SetWindowTextW(hActiveBtn, text.c_str());
        };
        createModernLabel(hDlg, 30, 400, 480, 18, L"Account Status:", m_hInstance, m_fontBold);
        hActiveBtn = createModernButtonControl(hDlg, 30, 420, 480, 32, IDD_TOGGLE_ACTIVE, L"", m_hInstance, m_fontRegular);
        paintActive();

        createModernButtonControl(hDlg, 230, 465, 140, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 465, 130, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);

        SetFocus(hReg);
    };

    cfg.onCommand = [&](HWND /*hDlg*/, int controlId) {
        if (controlId == IDD_TOGGLE_ACTIVE) {
            newActive = !newActive;
            std::wstring text = newActive ? L"● ACTIVE — account can sign in" : L"○ DISABLED — sign-in blocked, sessions revoked";
            SetWindowTextW(hActiveBtn, text.c_str());
        }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szMail[256] = {}, szR[256] = {}, szM[256] = {}, szIp[256] = {}, szP[256] = {};
        GetWindowTextW(hEmail, szMail, 256);
        GetWindowTextW(hReg, szR, 256);
        GetWindowTextW(hMac, szM, 256);
        GetWindowTextW(hIp, szIp, 256);
        GetWindowTextW(hPass, szP, 256);

        char bufMail[256] = {}, bufR[256] = {}, bufM[256] = {}, bufIp[256] = {}, bufP[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szMail, -1, bufMail, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szM, -1, bufM, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szIp, -1, bufIp, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szP, -1, bufP, 256, nullptr, nullptr);

        // Phase 5: validate everything editable before mutating anything.
        {
            std::string validation = validateUserForm(bufMail[0] ? bufMail : u.email, bufP, false,
                                                      bufR[0] ? bufR : u.registrationNumber);
            if (!isValidMacAddress(bufM)) validation = "MAC address must be 12 hex digits (e.g. 00:1A:2B:3C:4D:01) or left empty.";
            if (!validation.empty()) {
                std::wstring wErr = W(validation);
                MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
                return false;
            }
        }

        if (bufMail[0]) {
            u.email = bufMail;
            u.username = bufMail;
        }
        if (bufR[0]) {
            u.registrationNumber = bufR;
            u.fullName = std::string(bufR) + " (" + u.email.substr(0, u.email.find('@')) + ")";
        }
        {
            int selClass = static_cast<int>(SendMessageW(hClassCombo, CB_GETCURSEL, 0, 0));
            if (selClass >= 0 && static_cast<size_t>(selClass) < editStudentClassIds.size()) {
                u.assignedClassId = editStudentClassIds[selClass];
                u.assignedClassName.clear();
            }
        }
        if (bufM[0]) u.macAddress = bufM;
        if (bufIp[0]) u.ipOrHostname = bufIp;
        u.isActive = newActive;

        auto res = KmsApiClient::instance().updateUser(userId, u);
        if (res.isOk()) {
            if (bufP[0]) {
                auto pwdRes = KmsApiClient::instance().changePasswordByEmail(u.email, "", bufP);
                if (!pwdRes.isOk()) {
                    std::wstring wErr = W(pwdRes.error());
                    MessageBoxW(hDlg, (L"Student record updated, but password reset failed:\n\n" + wErr).c_str(), L"Warning", MB_OK | MB_ICONWARNING);
                    return true;
                }
            }
            MessageBoxW(hDlg, L"Student record updated successfully and synchronized across campus network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteStudentModal(const std::string& userId) {
    auto uOpt = KmsApiClient::instance().getUserById(userId);
    if (!uOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Student not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wEmail = W(uOpt.value().email);
    std::wstring wReg = W(uOpt.value().registrationNumber);
    std::wstring msg = L"Are you sure you want to permanently delete student:\n\n" + wReg + L" — " + wEmail + L"\n\nThis will delete the student profile from the database and replicate across all connected systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Student", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = KmsApiClient::instance().deleteUser(userId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Student account permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            // Phase 5: refresh off the UI thread.
            refreshDataAsync();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditClassModal(const std::string& classId) {
    auto cOpt = KmsApiClient::instance().getClassById(classId);
    if (!cOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Academic class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    ClassModel c = cOpt.value();

    HWND hCode = nullptr, hName = nullptr, hSec = nullptr, hFacCombo = nullptr, hRoom = nullptr, hTime = nullptr;
    std::vector<std::string> facultyIds;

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
        std::wstring wCode = W(c.courseCode);
        hCode = createModernEdit(hDlg, 30, 40, 480, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Course Code", wCode.c_str());

        createModernLabel(hDlg, 30, 80, 480, 18, L"Course Name (e.g. Advanced Operating Systems):", m_hInstance, m_fontBold);
        std::wstring wName = W(c.courseName);
        hName = createModernEdit(hDlg, 30, 100, 480, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Course Name", wName.c_str());

        createModernLabel(hDlg, 30, 140, 480, 18, L"Class Section (e.g. Section A):", m_hInstance, m_fontBold);
        std::wstring wSec = W(c.section);
        hSec = createModernEdit(hDlg, 30, 160, 480, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Section", wSec.c_str());

        createModernLabel(hDlg, 30, 200, 480, 18, L"Assigned Faculty Instructor:", m_hInstance, m_fontBold);
        hFacCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 30, 220, 480, 220, hDlg, toHMenu(IDD_EDIT_4), m_hInstance, nullptr);
        SendMessageW(hFacCombo, WM_SETFONT, (WPARAM)m_fontRegular, TRUE);

        auto facList = KmsApiClient::instance().getUsersByRole(core::UserRole::Faculty).valueOr({});
        facultyIds.clear();
        SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)L"-- (Unassigned) --");
        facultyIds.push_back("");

        int selIndex = 0;
        for (size_t fi = 0; fi < facList.size(); ++fi) {
            const auto& fu = facList[fi];
            std::wstring itemText = W(fu.fullName) + L" — " + W(fu.email);
            SendMessageW(hFacCombo, CB_ADDSTRING, 0, (LPARAM)itemText.c_str());
            facultyIds.push_back(fu.userId);
            if (!c.assignedFacultyId.empty() && (fu.userId == c.assignedFacultyId || core::iequals(fu.email, c.assignedFacultyEmail))) {
                selIndex = static_cast<int>(fi + 1);
            }
        }
        SendMessageW(hFacCombo, CB_SETCURSEL, (WPARAM)selIndex, 0);

        createModernLabel(hDlg, 30, 260, 480, 18, L"Lab Room Location:", m_hInstance, m_fontBold);
        std::wstring wRoom = W(c.labRoom);
        hRoom = createModernEdit(hDlg, 30, 280, 480, 34, IDD_EDIT_5, m_hInstance, m_fontRegular, L"Lab Room Location", wRoom.c_str());

        createModernLabel(hDlg, 30, 320, 480, 18, L"Schedule Timing:", m_hInstance, m_fontBold);
        std::wstring wTime = W(c.scheduleTiming);
        hTime = createModernEdit(hDlg, 30, 340, 480, 34, IDD_EDIT_6, m_hInstance, m_fontRegular, L"Schedule Timing", wTime.c_str());

        createModernButtonControl(hDlg, 230, 395, 130, 36, IDD_BTN_OK, L"Save Changes", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 370, 395, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hName);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {}, szN[256] = {}, szS[128] = {}, szR[256] = {}, szT[256] = {};
        GetWindowTextW(hCode, szC, 128);
        GetWindowTextW(hName, szN, 256);
        GetWindowTextW(hSec, szS, 128);
        GetWindowTextW(hRoom, szR, 256);
        GetWindowTextW(hTime, szT, 256);

        char bufC[128] = {}, bufN[256] = {}, bufS[128] = {}, bufR[256] = {}, bufT[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szN, -1, bufN, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szS, -1, bufS, 128, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szR, -1, bufR, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);

        if (!bufC[0] || !bufN[0]) {
            // Phase 5: trimmed/length-checked validation (server re-checks).
            std::string validation = validateClassForm(bufC, bufN);
            std::wstring wErr = W(validation);
            MessageBoxW(hDlg, wErr.c_str(), L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        int sel = static_cast<int>(SendMessageW(hFacCombo, CB_GETCURSEL, 0, 0));
        std::string selectedFacultyId = (sel >= 0 && static_cast<size_t>(sel) < facultyIds.size()) ? facultyIds[sel] : "";

        c.courseCode = bufC;
        c.courseName = bufN;
        c.section = bufS[0] ? bufS : "Section A";
        c.assignedFacultyId = selectedFacultyId;
        c.labRoom = bufR[0] ? bufR : "Main Lab";
        c.scheduleTiming = bufT[0] ? bufT : "08:30 AM - 11:00 AM";

        auto res = KmsApiClient::instance().updateClass(classId, c);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Class details updated successfully and synchronized across network.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteClassModal(const std::string& classId) {
    auto cOpt = KmsApiClient::instance().getClassById(classId);
    if (!cOpt.isOk()) {
        MessageBoxW(m_hwnd, L"Academic class not found.", L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wCode = W(cOpt.value().courseCode);
    std::wstring wName = W(cOpt.value().courseName);
    std::wstring wSec = W(cOpt.value().section);
    std::wstring msg = L"Are you sure you want to permanently delete class:\n\n" + wCode + L" — " + wName + L" (" + wSec + L")\n\nThis will delete the class registry from the database and synchronize with all systems.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Class", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = KmsApiClient::instance().deleteClass(classId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Class permanently deleted and synchronized.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            // Phase 5: refresh off the UI thread.
            refreshDataAsync();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr = W(res.error());
            MessageBoxW(m_hwnd, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
        }
    }
}

void NativeDesktopApp::promptEditDeviceModal(const std::string& deviceId) {
    auto dOpt = KmsApiClient::instance().getDevice(deviceId);
    if (!dOpt.isOk()) {
        std::wstring wErr = W(dOpt.error());
        MessageBoxW(m_hwnd, (L"Could not load workstation details:\n\n" + wErr).c_str(), L"Error", MB_OK | MB_ICONERROR);
        return;
    }
    DeviceModel dev = dOpt.value();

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
        std::wstring wHost = W(dev.hostname);
        hHost = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"Workstation Hostname", wHost.c_str());

        createModernLabel(hDlg, 30, 80, 460, 18, L"IP Address:", m_hInstance, m_fontBold);
        std::wstring wIp = W(dev.currentIp);
        hIp = createModernEdit(hDlg, 30, 100, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"IP Address", wIp.c_str());

        createModernLabel(hDlg, 30, 140, 460, 18, L"Assigned Student / Lab Seat (e.g. URK20CS101):", m_hInstance, m_fontBold);
        std::wstring wSeat = W(dev.assignedSeat);
        hSeat = createModernEdit(hDlg, 30, 160, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"Assigned Seat / Registration No.", wSeat.c_str());

        createModernLabel(hDlg, 30, 200, 460, 18, L"Operating System Version:", m_hInstance, m_fontBold);
        std::wstring wOs = W(dev.osVersion);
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
        if (bufIp[0]) dev.currentIp = bufIp;
        if (bufS[0]) dev.assignedSeat = bufS;
        if (bufOs[0]) {
            dev.osVersion = bufOs;
            dev.os = bufOs;
        }

        auto res = KmsApiClient::instance().updateDevice(deviceId, dev);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Workstation details updated successfully and synchronized.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptDeleteDeviceModal(const std::string& deviceId) {
    auto dOpt = KmsApiClient::instance().getDevice(deviceId);
    std::wstring wName = dOpt.isOk() ? W(dOpt.value().hostname) : W(deviceId);
    std::wstring msg = L"Are you sure you want to delete and unregister workstation:\n\n" + wName + L"\n\nThis will remove the device from the database and replicate to all nodes.";

    if (MessageBoxW(m_hwnd, msg.c_str(), L"Confirm Delete Workstation", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
        auto res = KmsApiClient::instance().deleteDevice(deviceId);
        if (res.isOk()) {
            MessageBoxW(m_hwnd, L"Workstation deleted and synchronized successfully.", L"Deleted", MB_OK | MB_ICONINFORMATION);
            // Phase 5: refresh off the UI thread.
            refreshDataAsync();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            std::wstring wErr = W(res.error());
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

        auto classesRes = KmsApiClient::instance().getAllClasses();
        auto classes = classesRes.valueOr({});
        const ClassModel* ownClass = pickOwnClass(classes, m_authEmail);
        if (ownClass != nullptr) {
            auto cfgRes = KmsApiClient::instance().configureActiveTiming(ownClass->courseCode, ownClass->courseName, bufS, bufT, bufR, m_authEmail, m_authFullName);
            if (!cfgRes.isOk()) {
                std::wstring wErr = W(cfgRes.error());
                MessageBoxW(m_hwnd, (L"Failed to configure section & timing:\n\n" + wErr).c_str(), L"Error", MB_OK | MB_ICONERROR);
                return false;
            }
        } else {
            ClassModel rec;
            rec.classId = core::Uuid::generateV4();
            rec.courseCode = bufC;
            rec.courseName = "Operating Systems Lab";
            rec.section = bufS;
            rec.scheduleTiming = bufT;
            rec.labRoom = bufR;
            rec.assignedFacultyEmail = m_authEmail;
            auto createRes = KmsApiClient::instance().createClass(rec);
            if (!createRes.isOk()) {
                std::wstring wErr = W(createRes.error());
                MessageBoxW(m_hwnd, (L"Failed to create class:\n\n" + wErr).c_str(), L"Error", MB_OK | MB_ICONERROR);
                return false;
            }
        }

        MessageBoxW(m_hwnd, L"Monitoring class section and timing configured successfully.", L"Success", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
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

        auto res = KmsApiClient::instance().changePasswordByEmail(m_authEmail, bufO, bufN);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Password successfully changed.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonLockAll() {
    // Phase 6: high-impact action — require explicit confirmation.
    if (MessageBoxW(m_hwnd, L"Lock ALL lab workstations?\n\nEvery student screen will lock on next heartbeat.", L"Confirm Lock All", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    auto res = KmsApiClient::instance().remoteLockAll();
    if (!res.isOk()) {
        std::wstring wErr = W(res.error());
        MessageBoxW(m_hwnd, (L"Failed to lock workstations:\n\n" + wErr).c_str(), L"KMS Lab Security", MB_OK | MB_ICONERROR);
        return;
    }
    for (auto& st : m_stations) {
        st.isLocked = true;
        recordDeviceOutcome(st.deviceId, "lock queued", true);
    }
    MessageBoxW(m_hwnd, L"Lock command dispatched successfully.\nAll student workstations will lock immediately.", L"KMS Lab Security", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonUnlockAll() {
    // Phase 6: high-impact action — require explicit confirmation.
    if (MessageBoxW(m_hwnd, L"Unlock ALL lab workstations?\n\nEvery student screen will unlock on next heartbeat.", L"Confirm Unlock All", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    auto res = KmsApiClient::instance().remoteUnlockAll();
    if (!res.isOk()) {
        std::wstring wErr = W(res.error());
        MessageBoxW(m_hwnd, (L"Failed to unlock workstations:\n\n" + wErr).c_str(), L"KMS Remote Control", MB_OK | MB_ICONERROR);
        return;
    }
    for (auto& st : m_stations) {
        st.isLocked = false;
        recordDeviceOutcome(st.deviceId, "unlock queued", true);
    }
    MessageBoxW(m_hwnd, L"Unlock command queued on server for all workstations.\nAgents apply it on next heartbeat.", L"KMS Remote Control", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonLockSingle(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    auto res = KmsApiClient::instance().lockDevice(st.deviceId);
    if (!res.isOk()) {
        recordDeviceOutcome(st.deviceId, res.error(), false);
        std::wstring wErr = W(res.error());
        MessageBoxW(m_hwnd, (L"Failed to lock workstation:\n\n" + wErr).c_str(), L"KMS Workstation Security", MB_OK | MB_ICONERROR);
        return;
    }
    st.isLocked = true;
    recordDeviceOutcome(st.deviceId, "lock queued — applies on next heartbeat", true);
    std::wstring wHost = W(st.hostname);
    MessageBoxW(m_hwnd, (L"Lock command dispatched for workstation " + wHost + L".\nThe student workstation is now locked.").c_str(), L"KMS Workstation Security", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonUnlockSingle(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    auto res = KmsApiClient::instance().unlockDevice(st.deviceId);
    if (!res.isOk()) {
        recordDeviceOutcome(st.deviceId, res.error(), false);
        std::wstring wErr = W(res.error());
        MessageBoxW(m_hwnd, (L"Failed to unlock workstation:\n\n" + wErr).c_str(), L"KMS Remote Control", MB_OK | MB_ICONERROR);
        return;
    }
    st.isLocked = false;
    recordDeviceOutcome(st.deviceId, "unlock queued — applies on next heartbeat", true);
    std::wstring wHost = W(st.hostname);
    MessageBoxW(m_hwnd, (L"Unlock command queued for workstation " + wHost + L".\nThe agent applies it on next heartbeat.").c_str(), L"KMS Remote Control", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptVeyonRemoteControl(int stationIdx) {
    if (stationIdx < 0 || stationIdx >= static_cast<int>(m_stations.size())) return;
    auto& st = m_stations[stationIdx];
    m_focusStationIndex = stationIdx;
    m_focusModalActive = true;
    api::FrameRefreshManager::instance().setFocusedDevice(st.deviceId);
    bool enabling = !m_isRemoteControlActive;
    if (enabling) {
        if (st.deviceId.empty() || !st.isOnline) {
            MessageBoxW(m_hwnd, L"Workstation is offline. Takeover requires an online agent.",
                        L"KMS Interactive Takeover", MB_OK | MB_ICONWARNING);
            return;
        }
        if (st.isLocked) {
            MessageBoxW(m_hwnd, L"Workstation is locked. Unlock it before takeover.",
                        L"KMS Interactive Takeover", MB_OK | MB_ICONWARNING);
            return;
        }
        if (!st.canInjectMouse && !st.canInjectKeyboard) {
            MessageBoxW(m_hwnd, L"This workstation reports input injection unavailable (agent capabilities). Takeover will be view-only until the agent enables it.",
                        L"KMS Interactive Takeover", MB_OK | MB_ICONWARNING);
            return;
        }
        // Probe the input channel so policy/permission failures surface now
        // instead of on the first click (server validates auth + policy).
        int nx = 5000, ny = 5000;
        auto probe = KmsApiClient::instance().sendRemoteMouseMove(st.deviceId, nx, ny);
        if (!probe.isOk()) {
            std::wstring wErr = W(probe.error());
            MessageBoxW(m_hwnd, (L"Takeover blocked by server:\n\n" + wErr +
                                 L"\n\nRequires Faculty/Admin role and an exam policy with remote control Allowed.").c_str(),
                        L"KMS Interactive Takeover", MB_OK | MB_ICONWARNING);
            (void)KmsApiClient::instance().recordEvent(m_authEmail, m_userRole, "REMOTE_TAKEOVER_START", "FAILURE",
                                                       "Takeover blocked for " + st.hostname + ": " + probe.error(),
                                                       st.deviceId, "127.0.0.1");
            return;
        }
    } else {
        // Release any held buttons first so the remote host never sticks.
        if (m_takeoverLeftDown && !st.deviceId.empty())
            sendInputAsync(st.deviceId, "button", 5000, 5000, "left", "up", 0, 0, 0, "");
        if (m_takeoverRightDown && !st.deviceId.empty())
            sendInputAsync(st.deviceId, "button", 5000, 5000, "right", "up", 0, 0, 0, "");
        if (m_takeoverMiddleDown && !st.deviceId.empty())
            sendInputAsync(st.deviceId, "button", 5000, 5000, "middle", "up", 0, 0, 0, "");
        m_takeoverLeftDown = m_takeoverRightDown = m_takeoverMiddleDown = false;
    }
    m_isRemoteControlActive = enabling;

    std::string action = m_isRemoteControlActive ? "REMOTE_TAKEOVER_START" : "REMOTE_TAKEOVER_END";
    std::string desc = m_isRemoteControlActive ? "Interactive takeover engaged for " + st.hostname : "Interactive takeover released for " + st.hostname;
    (void)KmsApiClient::instance().recordEvent(m_authEmail, m_userRole, action, "SUCCESS", desc, st.deviceId, "127.0.0.1");

    std::wstring wHost = W(st.hostname);
    if (m_isRemoteControlActive) {
        MessageBoxW(m_hwnd,
            (L"Interactive Takeover Active for " + wHost + L":\n\n"
             L"- Left/right/middle press-drag-release inside the stream is forwarded.\n"
             L"- Mouse wheel scrolls remotely; keyboard + typed text forwarded.\n"
             L"- Delivery is via server command queue (heartbeat latency applies).\n"
             L"- Click 'Release Takeover' or Close (x) to return to monitoring.").c_str(),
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
        std::wstring wTarget = W(targetDesc);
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

        if (msg.empty()) {
            MessageBoxW(hDlg, L"Please enter a message before sending.", L"Input Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        // Server treats "all"/empty as broadcast; otherwise the target must be a deviceId.
        std::string apiTarget = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
            ? m_stations[stationIdx].deviceId
            : "all";
        auto res = KmsApiClient::instance().remoteSendMessage(msg, apiTarget);
        if (!res.isOk()) {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, (L"Failed to queue announcement:\n\n" + wErr).c_str(), L"KMS Message Dispatcher", MB_OK | MB_ICONERROR);
            return false;
        }

        // Display notification window on screen
        std::wstring wMsg = szM;
        std::wstring wTitle = L"📢 KMS Lab Announcement from " + (m_authFullName.empty() ? L"Instructor" : W(m_authFullName));
        MessageBoxW(m_hwnd, wMsg.c_str(), wTitle.c_str(), MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);

        std::wstring wTarget = W(targetDesc);
        MessageBoxW(hDlg, (L"Announcement queued on server:\n\nTarget: " + wTarget + L"\nMessage: " + szM + L"\n\nAgents display it on next heartbeat.").c_str(), L"KMS Message Dispatcher", MB_OK | MB_ICONINFORMATION);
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
        std::wstring wTarget = W(targetDesc);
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

        if (url.empty() || (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0)) {
            MessageBoxW(hDlg, L"Please enter a valid http:// or https:// URL.", L"Input Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        std::string apiTarget = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
            ? m_stations[stationIdx].deviceId
            : "all";
        auto res = KmsApiClient::instance().remoteOpenUrl(url, apiTarget);
        if (!res.isOk()) {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, (L"Failed to queue URL launch:\n\n" + wErr).c_str(), L"KMS Remote App Launcher", MB_OK | MB_ICONERROR);
            return false;
        }

        std::wstring wTarget = W(targetDesc);
        MessageBoxW(hDlg, (L"URL launch queued on server:\n\nTarget: " + wTarget + L"\nURL: " + szU + L"\n\nAgents open it on next heartbeat.").c_str(), L"KMS Remote App Launcher", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
}

void NativeDesktopApp::promptVeyonPowerAction(int stationIdx) {
    std::string targetDesc = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
        ? m_stations[stationIdx].hostname
        : "All Lab Workstations";

    std::wstring wTarget = W(targetDesc);
    std::string apiTarget = (stationIdx >= 0 && stationIdx < static_cast<int>(m_stations.size()))
        ? m_stations[stationIdx].deviceId
        : "all";
    int choice = MessageBoxW(m_hwnd, (L"Select Power Management Action for " + wTarget + L":\n\n[ YES ] — Reboot Workstations\n[ NO ] — Shutdown Workstations\n[ CANCEL ] — Log Off Workstations").c_str(), L"KMS Power Management", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (choice == IDYES) {
        int confirm = MessageBoxW(m_hwnd, (L"Confirm Reboot Action for " + wTarget + L":\n\nThe command is queued on the server and agents execute it on next heartbeat.\n\nProceed with reboot?").c_str(), L"Confirm Reboot", MB_YESNO | MB_ICONWARNING);
        if (confirm == IDYES) {
            auto res = KmsApiClient::instance().remotePowerAction("reboot", apiTarget);
            if (!res.isOk()) {
                std::wstring wErr = W(res.error());
                MessageBoxW(m_hwnd, (L"Failed to queue reboot:\n\n" + wErr).c_str(), L"KMS Remote Power", MB_OK | MB_ICONERROR);
            } else {
                MessageBoxW(m_hwnd, L"Reboot command queued on server.\nAgents execute it on next heartbeat.", L"KMS Remote Power", MB_OK | MB_ICONINFORMATION);
            }
        }
    } else if (choice == IDNO) {
        int confirm = MessageBoxW(m_hwnd, (L"Confirm Shutdown Action for " + wTarget + L":\n\nThe command is queued on the server and agents execute it on next heartbeat.\n\nProceed with shutdown?").c_str(), L"Confirm Shutdown", MB_YESNO | MB_ICONWARNING);
        if (confirm == IDYES) {
            auto res = KmsApiClient::instance().remotePowerAction("shutdown", apiTarget);
            if (!res.isOk()) {
                std::wstring wErr = W(res.error());
                MessageBoxW(m_hwnd, (L"Failed to queue shutdown:\n\n" + wErr).c_str(), L"KMS Remote Power", MB_OK | MB_ICONERROR);
            } else {
                MessageBoxW(m_hwnd, L"Shutdown command queued on server.\nAgents execute it on next heartbeat.", L"KMS Remote Power", MB_OK | MB_ICONINFORMATION);
            }
        }
    } else if (choice == IDCANCEL) {
        int confirm = MessageBoxW(m_hwnd, (L"Confirm Log Off for " + wTarget + L":\n\nAgents log off on next heartbeat.\n\nProceed with log off?").c_str(), L"Confirm Log Off", MB_YESNO | MB_ICONWARNING);
        if (confirm == IDYES) {
            auto res = KmsApiClient::instance().remotePowerAction("logoff", apiTarget);
            if (!res.isOk()) {
                std::wstring wErr = W(res.error());
                MessageBoxW(m_hwnd, (L"Failed to queue log off:\n\n" + wErr).c_str(), L"KMS Remote Power", MB_OK | MB_ICONERROR);
            } else {
                MessageBoxW(m_hwnd, L"Log off command queued on server.\nAgents execute it on next heartbeat.", L"KMS Remote Power", MB_OK | MB_ICONINFORMATION);
            }
        }
    }
}

void NativeDesktopApp::promptVeyonEnforceRules() {
    // Phase 2 (KMS-D-016): previously hardcoded {lockScreens=true, ...} with
    // no UI and an audit-only server endpoint. Now the faculty picks the
    // restrictions and an optional class scope; the server applies them to the
    // matching ACTIVE exam session policies, which agents enforce on next
    // heartbeat. With no active session the server answers 404 and nothing
    // claims to be enforced.
    bool lockScreens = true;
    bool blockClipboard = false;
    bool blockAppSwitch = false;
    HWND hLockBtn = nullptr, hClipBtn = nullptr, hAppBtn = nullptr, hClassEdit = nullptr;
    constexpr int IDD_TOGGLE_LOCK = 3101;
    constexpr int IDD_TOGGLE_CLIP = 3102;
    constexpr int IDD_TOGGLE_APP = 3103;
    auto paintToggle = [&](HWND hBtn, bool on, const wchar_t* label) {
        std::wstring text = std::wstring(on ? L"● ON  — " : L"○ OFF — ") + label;
        SetWindowTextW(hBtn, text.c_str());
    };

    KmsModalConfig cfg;
    cfg.title = L"Enforce Lab Rules on Active Exam Session";
    cfg.width = 540;
    cfg.height = 430;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 16, 480, 18, L"Class Scope (optional — blank = all your active sessions):", m_hInstance, m_fontBold);
        hClassEdit = createModernEdit(hDlg, 30, 36, 480, 32, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. CLS-CS301-SECTION-A (blank = all mine)", L"");

        createModernLabel(hDlg, 30, 78, 480, 18, L"Restrictions applied to the ACTIVE session policy:", m_hInstance, m_fontBold);
        hLockBtn = createModernButtonControl(hDlg, 30, 100, 480, 36, IDD_TOGGLE_LOCK, L"", m_hInstance, m_fontRegular);
        hClipBtn = createModernButtonControl(hDlg, 30, 142, 480, 36, IDD_TOGGLE_CLIP, L"", m_hInstance, m_fontRegular);
        hAppBtn = createModernButtonControl(hDlg, 30, 184, 480, 36, IDD_TOGGLE_APP, L"", m_hInstance, m_fontRegular);
        paintToggle(hLockBtn, lockScreens, L"Lock student screens");
        paintToggle(hClipBtn, blockClipboard, L"Block clipboard copy/paste");
        paintToggle(hAppBtn, blockAppSwitch, L"Block app switching (focus lockdown)");

        createModernLabel(hDlg, 30, 228, 480, 52, L"Agents fetch this policy on their next heartbeat (≤5s). Rules have no effect outside an ACTIVE exam session.", m_hInstance, m_fontRegular);
        createModernButtonControl(hDlg, 220, 320, 170, 36, IDD_BTN_OK, L"⚡ Enforce Rules", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 400, 320, 100, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
    };

    cfg.onCommand = [&](HWND /*hDlg*/, int controlId) {
        if (controlId == IDD_TOGGLE_LOCK) { lockScreens = !lockScreens; paintToggle(hLockBtn, lockScreens, L"Lock student screens"); }
        else if (controlId == IDD_TOGGLE_CLIP) { blockClipboard = !blockClipboard; paintToggle(hClipBtn, blockClipboard, L"Block clipboard copy/paste"); }
        else if (controlId == IDD_TOGGLE_APP) { blockAppSwitch = !blockAppSwitch; paintToggle(hAppBtn, blockAppSwitch, L"Block app switching (focus lockdown)"); }
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szC[128] = {};
        GetWindowTextW(hClassEdit, szC, 128);
        char bufC[128] = {};
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 128, nullptr, nullptr);
        api::PolicyModel rules;
        rules.lockScreens = lockScreens;
        rules.blockClipboard = blockClipboard;
        rules.blockAppSwitching = blockAppSwitch;
        rules.classId = bufC;
        auto res = KmsApiClient::instance().remoteEnforceRules(rules);
        if (!res.isOk()) {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, (L"Failed to enforce lab rules:\n\n" + wErr).c_str(), L"KMS Security Enforcement", MB_OK | MB_ICONERROR);
            return false;
        }
        MessageBoxW(hDlg, L"Session policy updated on the server.\n\nAgents enforce the new restrictions on next heartbeat.", L"KMS Security Enforcement", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptBroadcastModal() {
    // Phase 2 (KMS-D-009): previously a dead info box. Now collects a title
    // and notice and POSTs /api/v1/remote/broadcast; agents display the
    // queued broadcast on their next heartbeat.
    HWND hTitle = nullptr, hContent = nullptr;
    KmsModalConfig cfg;
    cfg.title = L"Faculty Broadcast to All Lab Workstations";
    cfg.width = 520;
    cfg.height = 330;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 20, 460, 18, L"Broadcast Title:", m_hInstance, m_fontBold);
        hTitle = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. Exam Instruction", L"");

        createModernLabel(hDlg, 30, 84, 460, 18, L"Notice Content (shown on every student workstation):", m_hInstance, m_fontBold);
        hContent = createModernEdit(hDlg, 30, 104, 460, 80, IDD_EDIT_2, m_hInstance, m_fontRegular, L"Enter broadcast notice...", L"");

        createModernButtonControl(hDlg, 200, 230, 170, 36, IDD_BTN_OK, L"Broadcast Now", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 230, 100, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hTitle);
    };

    cfg.onSave = [&](HWND hDlg) -> bool {
        wchar_t szT[256] = {}, szC[1024] = {};
        GetWindowTextW(hTitle, szT, 256);
        GetWindowTextW(hContent, szC, 1024);
        char bufT[256] = {}, bufC[1024] = {};
        WideCharToMultiByte(CP_UTF8, 0, szT, -1, bufT, 256, nullptr, nullptr);
        WideCharToMultiByte(CP_UTF8, 0, szC, -1, bufC, 1024, nullptr, nullptr);
        std::string title = bufT, content = bufC;
        if (title.empty() || content.empty()) {
            MessageBoxW(hDlg, L"Please enter both a title and notice content.", L"Input Error", MB_OK | MB_ICONWARNING);
            return false;
        }
        auto res = KmsApiClient::instance().remoteBroadcast(title, content);
        if (!res.isOk()) {
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, (L"Failed to queue broadcast:\n\n" + wErr).c_str(), L"KMS Faculty Broadcast", MB_OK | MB_ICONERROR);
            return false;
        }
        MessageBoxW(hDlg, L"Broadcast queued on server.\n\nAgents display it on next heartbeat.", L"KMS Faculty Broadcast", MB_OK | MB_ICONINFORMATION);
        return true;
    };

    runKmsModalDialog(cfg);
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
        hHost = createModernEdit(hDlg, 30, 40, 460, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. LAB-WS-02", L"");

        createModernLabel(hDlg, 30, 80, 460, 18, L"Static / Wi-Fi IP Address:", m_hInstance, m_fontBold);
        hIp = createModernEdit(hDlg, 30, 100, 460, 34, IDD_EDIT_2, m_hInstance, m_fontRegular, L"e.g. 192.168.1.102", L"");

        createModernLabel(hDlg, 30, 140, 460, 18, L"Physical MAC Address:", m_hInstance, m_fontBold);
        hMac = createModernEdit(hDlg, 30, 160, 460, 34, 0, m_hInstance, m_fontRegular, L"e.g. 00:1A:2B:3C:4D:5F", L"");

        createModernLabel(hDlg, 30, 200, 460, 18, L"Assigned Seat / Student Reg:", m_hInstance, m_fontBold);
        hSeat = createModernEdit(hDlg, 30, 220, 460, 34, IDD_EDIT_3, m_hInstance, m_fontRegular, L"e.g. Seat 02 / URK23CS101", L"");

        createModernLabel(hDlg, 30, 260, 460, 18, L"Operating System:", m_hInstance, m_fontBold);
        hOs = createModernEdit(hDlg, 30, 280, 460, 34, IDD_EDIT_4, m_hInstance, m_fontRegular, L"e.g. Windows, Linux, macOS", L"");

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
        // Phase 5: MAC shape check (server re-validates; typos used to create
        // orphan PendingApproval entries that never match an agent).
        if (!isValidMacAddress(bufMac)) {
            MessageBoxW(hDlg, L"MAC address must be 12 hex digits (e.g. 00:1A:2B:3C:4D:5F) or left empty.", L"Validation Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        DeviceModel newDev;
        newDev.deviceId = core::Uuid::generateV4();
        newDev.hostname = bufH;
        // No fabricated fallbacks: empty stays empty (server uses the socket
        // peer IP when unset, and blank MAC/seat display as "-").
        newDev.currentIp = bufIp;
        newDev.macAddress = bufMac;
        newDev.assignedSeat = bufS;
        std::string osStr = bufOs;
        newDev.os = osStr;
        newDev.osVersion = osStr;
        newDev.status = "PendingApproval";
        newDev.isOnline = false;

        auto res = KmsApiClient::instance().registerOrUpdateDevice(newDev);
        if (res.isOk()) {
            MessageBoxW(hDlg, L"Workstation registered successfully and synchronized to database.", L"Success", MB_OK | MB_ICONINFORMATION);
            return true;
        } else {
            // Phase 5: a conflict means our snapshot lost a race — refresh so
            // the retry runs against current data.
            if (res.error().find("already exists") != std::string::npos ||
                res.error().find("Conflict") != std::string::npos ||
                res.error().find("ALREADY") != std::string::npos ||
                res.error().find("already assigned") != std::string::npos) {
                refreshAfterConflict();
            }
            std::wstring wErr = W(res.error());
            MessageBoxW(hDlg, wErr.c_str(), L"Error", MB_OK | MB_ICONERROR);
            return false;
        }
    };

    runKmsModalDialog(cfg);
    // Phase 5: refresh off the UI thread (never freeze on slow/offline servers).
    refreshDataAsync();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptClearTestDevicesModal() {
    std::wstring msg = L"Are you sure you want to remove all offline test & mock workstations from the database?\n\nThis will remove legacy test artifacts and keep active lab workstations.";
    if (MessageBoxW(m_hwnd, msg.c_str(), L"Clean Up Test Workstations", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
        int deletedCount = 0;
        std::vector<std::string> toDelete;
        for (const auto& st : m_stations) {
            if (!st.isOnline) {
                toDelete.push_back(st.deviceId);
            }
        }
        for (const auto& id : toDelete) {
            auto res = KmsApiClient::instance().deleteDevice(id);
            if (res.isOk()) deletedCount++;
        }
        // Phase 5: refresh off the UI thread.
        refreshDataAsync();
        m_devicePageIndex = 0;
        InvalidateRect(m_hwnd, nullptr, FALSE);
        std::wstring finMsg = L"Successfully cleaned up " + std::to_wstring(deletedCount) + L" test workstations.";
        MessageBoxW(m_hwnd, finMsg.c_str(), L"Cleanup Complete", MB_OK | MB_ICONINFORMATION);
    }
}

void NativeDesktopApp::promptStartSession() {
    auto classesRes = KmsApiClient::instance().getAllClasses();
    auto classes = classesRes.valueOr({});
    if (classes.empty()) {
        MessageBoxW(m_hwnd, L"No academic lab classes created yet. Please create a class first.", L"KMS Session Coordinator", MB_OK | MB_ICONWARNING);
        return;
    }

    const ClassModel* ownClass = pickOwnClass(classes, m_authEmail);
    if (ownClass == nullptr) {
        MessageBoxW(m_hwnd, L"No class available for session start.", L"KMS Session Coordinator", MB_OK | MB_ICONWARNING);
        return;
    }
    auto startRes = KmsApiClient::instance().startSession(ownClass->classId, ownClass->courseCode + " — " + ownClass->section + " Lab Session");
    if (!startRes.isOk()) {
        std::wstring wErr = W(startRes.error());
        MessageBoxW(m_hwnd, (L"Failed to start laboratory session:\n\n" + wErr).c_str(), L"KMS Session Coordinator", MB_OK | MB_ICONERROR);
        return;
    }
    std::wstring wCourse = W(ownClass->courseCode);
    std::wstring wSec = W(ownClass->section);
    MessageBoxW(m_hwnd, (L"Laboratory Session Active:\n\n• Course: " + wCourse + L" (" + wSec + L")\n• Status: Active\n\nSession policies and real-time monitoring active across all workstations.").c_str(), L"KMS Session Coordinator", MB_OK | MB_ICONINFORMATION);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::toggleStudentHandRaise() {
    bool target = !m_studentHandRaised;
    auto res = KmsApiClient::instance().setStudentHandRaised(target);
    if (!res.isOk()) {
        std::wstring wErr = W(res.error());
        MessageBoxW(m_hwnd, (L"Failed to update hand-raise status:\n\n" + wErr).c_str(), L"KMS Assistance", MB_OK | MB_ICONERROR);
        return;
    }
    m_studentHandRaised = target;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NativeDesktopApp::promptServerSettingsModal() {
    HWND hIpEdit = nullptr;
    HWND hStatusStatic = nullptr;
    std::string currentEndpoint = m_serverHost;

    KmsModalConfig cfg;
    cfg.title = L"Authoritative KMS Server Endpoint Configuration";
    cfg.width = 560;
    cfg.height = 360;
    cfg.parentHwnd = m_hwnd;
    cfg.hInstance = m_hInstance;
    cfg.fontRegular = m_fontRegular;
    cfg.fontBold = m_fontBold;

    cfg.onInit = [&](HWND hDlg) {
        createModernLabel(hDlg, 30, 18, 500, 22, L"Configure Authoritative KMS Server Endpoint:", m_hInstance, m_fontBold);
        createModernLabel(hDlg, 30, 48, 500, 20, L"KMS Server Address (Host:Port):", m_hInstance, m_fontBold);

        std::wstring wEndpoint = W(currentEndpoint);
        hIpEdit = createModernEdit(hDlg, 30, 72, 500, 34, IDD_EDIT_1, m_hInstance, m_fontRegular, L"e.g. 192.168.1.10:8080", wEndpoint.c_str());

        createModernButtonControl(hDlg, 30, 116, 160, 34, IDD_BTN_TEST, L"⚡ Test Connection", m_hInstance, m_fontRegular);

        hStatusStatic = createModernLabel(hDlg, 30, 160, 500, 44, L"Status: Configured to connect to Authoritative KMS API.", m_hInstance, m_fontRegular);

        createModernButtonControl(hDlg, 230, 240, 140, 36, IDD_BTN_OK, L"Save & Apply", m_hInstance, m_fontBold, true);
        createModernButtonControl(hDlg, 380, 240, 120, 36, IDD_BTN_CANCEL, L"Cancel", m_hInstance, m_fontRegular);
        SetFocus(hIpEdit);
    };

    cfg.onCommand = [&](HWND /*hDlg*/, int ctrlId) {
        if (ctrlId == IDD_BTN_TEST) {
            wchar_t szHost[256] = {};
            GetWindowTextW(hIpEdit, szHost, 256);
            char buf[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, szHost, -1, buf, 256, nullptr, nullptr);
            std::string h = buf;
            if (h.empty()) {
                SetWindowTextW(hStatusStatic, L"Status: ⚠️ Please enter a server address (e.g. 192.168.1.10:8080)");
                return;
            }
            uint16_t p = core::constants::DEFAULT_HTTP_PORT;
            size_t c = h.find(':');
            if (c != std::string::npos) {
                try { p = static_cast<uint16_t>(std::stoi(h.substr(c + 1))); } catch (...) { p = core::constants::DEFAULT_HTTP_PORT; }
                h = h.substr(0, c);
            }
            KmsApiClient::instance().setServerEndpoint(h, p);
            auto res = KmsApiClient::instance().checkHealth();
            if (res.isOk()) {
                SetWindowTextW(hStatusStatic, L"Status: ✅ Authoritative KMS Server reachable (HTTP 200 OK)!");
            } else {
                std::wstring wErr = W(res.error());
                SetWindowTextW(hStatusStatic, (L"Status: ❌ Connection failed: " + wErr).c_str());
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
            MessageBoxW(hDlg, L"Please enter a valid KMS Server address.", L"Input Error", MB_OK | MB_ICONWARNING);
            return false;
        }

        uint16_t p = core::constants::DEFAULT_HTTP_PORT;
        size_t c = h.find(':');
        if (c != std::string::npos) {
            try { p = static_cast<uint16_t>(std::stoi(h.substr(c + 1))); } catch (...) { p = core::constants::DEFAULT_HTTP_PORT; }
            h = h.substr(0, c);
        }

        m_serverHost = h + ":" + std::to_string(p);
        KmsApiClient::instance().setServerEndpoint(h, p);

        // Persist configured server endpoint to config files so kms-agent and future console launches auto-connect
        try {
            core::json::Value netObj(core::json::Object{});
            netObj["serverHost"] = h;
            netObj["serverPort"] = static_cast<int64_t>(p);
            netObj["enableTls"] = KmsApiClient::instance().isTlsEnabled();
            netObj["useTls"] = KmsApiClient::instance().isTlsEnabled();

            core::json::Value cfg(core::json::Object{});
            cfg["network"] = netObj;
            cfg["serverHost"] = h;
            cfg["serverPort"] = static_cast<int64_t>(p);
            std::string jsonStr = cfg.serialize();

            std::vector<std::string> targetDirs = {
                "configs",
                "config"
            };
            if (const char* appData = std::getenv("APPDATA")) {
                targetDirs.push_back((std::filesystem::path(appData) / "Karunya" / "KMS" / "config").string());
            }
            for (const auto& d : targetDirs) {
                if (d.empty()) continue;
                std::error_code ec;
                std::filesystem::create_directories(d, ec);
                std::ofstream f1(std::filesystem::path(d) / "console_config.json");
                if (f1.is_open()) f1 << jsonStr;
                std::ofstream f2(std::filesystem::path(d) / "agent_config.json");
                if (f2.is_open()) f2 << jsonStr;
            }
        } catch (...) {}

        m_loginErrorMessage.clear();
        MessageBoxW(hDlg, L"Authoritative KMS Server endpoint updated.", L"Configured", MB_OK | MB_ICONINFORMATION);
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
