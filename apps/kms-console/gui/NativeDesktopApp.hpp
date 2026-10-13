#pragma once

// ========================================================================
// KMS Native Console Application GUI
// 
// Production desktop management interface for the Karunya Monitoring System.
// Implemented natively on Win32 GDI / macOS / Linux.
// Connects purely over HTTP/HTTPS REST and WebSocket to kms-server via KmsApiClient.
// Owns zero database state and performs zero peer synchronization.
// ========================================================================

#include <string>
#include <vector>
#include <memory>
#include <cstdint>
#include "core/common/Types.hpp"
#include "KmsApiClient.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__) && defined(__OBJC__)
#import <Foundation/NSGeometry.h>
#endif

namespace kms::console::gui {

using namespace kms::console::api;

enum class AdminTab {
    FacultyData,
    StudentData,
    Classes,
    DeviceRegistry,
    AuditLogs,
    Profile
};

enum class FacultyTab {
    LiveGrid,
    ClassSectionTiming,
    StudentManagement,
    RemoteControls,
    HandRaises,
    Profile
};

enum class StudentTab {
    ActiveSession,
    EnforcedRules,
    Telemetry,
    Profile
};

struct UiStationCard {
    std::string deviceId;
    std::string hostname;
    std::string ipAddress;
    std::string macAddress;
    std::string studentName;
    std::string studentReg;
    std::string osInfo;
    bool isOnline{false};
    bool isLocked{false};
    bool handRaised{false};
    bool canInjectMouse{false};
    bool canInjectKeyboard{false};
#ifdef _WIN32
    RECT cardRect{};
    RECT btnFocusRect{};
    RECT btnLockRect{};
    RECT btnMsgRect{};
#elif defined(__APPLE__) && defined(__OBJC__)
    NSRect cardRect{};
#endif
};

class NativeDesktopApp {
public:
    // Unified cross-platform entry point for both Windows & macOS
    static int run(uint16_t httpPort = core::constants::DEFAULT_HTTP_PORT);

#ifdef _WIN32
    // Windows WinMain native entry point
    static int run(HINSTANCE hInstance, int nCmdShow);

private:
    NativeDesktopApp(HINSTANCE hInstance);
    ~NativeDesktopApp();

    bool initialize(int nCmdShow);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void onPaint(HWND hwnd);
    void onLButtonDown(int x, int y);
    void onLButtonUp(int x, int y);
    void onRButtonDown(int x, int y);
    void onRButtonUp(int x, int y);
    void onMButtonDown(int x, int y);
    void onMButtonUp(int x, int y);
    void onMouseMove(int x, int y);
    void onMouseWheel(int delta, int x, int y);
    void onKeyEvent(uint32_t vk, bool down);
    void onCharInput(const std::wstring& text);
    // Remote-takeover helpers: shared focus-stream geometry + normalized forwarding.
    bool focusStreamRect(int& sx, int& sy, int& sw, int& sh) const;
    bool normalizeToRemote(int x, int y, int& nx, int& ny) const;
    void forwardTakeoverClick(int x, int y, const char* button);
    void forwardTakeoverDown(int x, int y, const char* button);
    void forwardTakeoverUp(int x, int y, const char* button);
    static void sendInputAsync(std::string deviceId, std::string kind,
                               int x, int y, std::string button, std::string state,
                               int vk, int dx, int dy, std::string text);
    void onSize(int width, int height);
    void onTimer();
    void onCommand(WPARAM wParam, LPARAM lParam);

    // Authentication
    void performLogin();
    void performLogout();
    void showLoginControls(bool show);

    // Top Header & Status Bar
    void renderLoginScreen(HDC hdc, int width, int height);
    void renderTopNav(HDC hdc, int width);
    void renderStatusBar(HDC hdc, int width, int height);

    // 1. Admin Dashboard Rendering (Exclusively for Admin)
    void renderAdminDashboard(HDC hdc, int width, int height);
    void renderAdminFacultyTab(HDC hdc, int width, int height);
    void renderAdminStudentTab(HDC hdc, int width, int height);
    void renderAdminClassesTab(HDC hdc, int width, int height);
    void renderAdminDevicesTab(HDC hdc, int width, int height);
    void renderAdminAuditTab(HDC hdc, int width, int height);
    void renderAdminProfileTab(HDC hdc, int width, int height);

    // 2. Faculty Dashboard Rendering (Exclusively for Faculty)
    void renderFacultyDashboard(HDC hdc, int width, int height);
    void renderFacultyGridTab(HDC hdc, int width, int height);
    void renderFacultySectionTimingTab(HDC hdc, int width, int height);
    void renderFacultyStudentsTab(HDC hdc, int width, int height);
    void renderFacultyControlsTab(HDC hdc, int width, int height);
    void renderFacultyHandRaisesTab(HDC hdc, int width, int height);
    void renderFacultyProfileTab(HDC hdc, int width, int height);
    void renderFocusModal(HDC hdc, int width, int height);

    // 3. Student Dashboard Rendering (Exclusively for Student)
    void renderStudentDashboard(HDC hdc, int width, int height);
    void renderStudentSessionTab(HDC hdc, int width, int height);
    void renderStudentRulesTab(HDC hdc, int width, int height);
    void renderStudentTelemetryTab(HDC hdc, int width, int height);
    void renderStudentProfileTab(HDC hdc, int width, int height);

    // Real Data refresh
    void refreshDataFromServices();

    // Dialog & Action Modals
    void promptAddFacultyModal();
    void promptBulkImportFacultyModal();
    void promptEditFacultyModal(const std::string& userId);
    void promptDeleteFacultyModal(const std::string& userId);
    void promptAddStudentModal();
    void promptBulkImportStudentModal();
    void promptEditStudentModal(const std::string& userId);
    void promptDeleteStudentModal(const std::string& userId);
    void promptCreateClassModal();
    void promptEditClassModal(const std::string& classId);
    void promptDeleteClassModal(const std::string& classId);
    void promptManageClassRosterModal(const std::string& classId);
    void promptBulkImportClassRosterModal(const std::string& classId);
    void promptAssignFacultyModal();
    void promptAssignStudentModal();
    void promptRegisterDeviceModal();
    void promptEditDeviceModal(const std::string& deviceId);
    void promptDeleteDeviceModal(const std::string& deviceId);
    void promptConfigureSectionTimingModal();
    void promptChangePasswordModal();
    void promptVeyonLockAll();
    void promptVeyonUnlockAll();
    void promptVeyonLockSingle(int stationIdx);
    void promptVeyonUnlockSingle(int stationIdx);
    void promptVeyonRemoteControl(int stationIdx);
    void promptVeyonSendMessage(int stationIdx = -1);
    void promptVeyonOpenUrl(int stationIdx = -1);
    void promptVeyonPowerAction(int stationIdx = -1);
    void promptVeyonEnforceRules();
    void promptBroadcastModal();
    void promptStartSession();
    void toggleStudentHandRaise();
    void promptServerSettingsModal();
    void promptClearTestDevicesModal();

    // Modern Drawing Helpers (SaaS / Web Style)
    void drawSoftCard(HDC hdc, const RECT& rc, int radius = 10, COLORREF bg = RGB(255, 255, 255), COLORREF border = RGB(226, 232, 240));
    void drawModernButton(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius = 8, COLORREF border = 0);
    void drawPillBadge(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius = 12);
    // Custom glass alert dialog (replaces MessageBoxW; same IDOK/IDYES/IDNO/IDCANCEL contract).
    static int showKmsAlert(HWND parent, const std::wstring& title, const std::wstring& message, UINT uType);
    void drawStatusDot(HDC hdc, int cx, int cy, int radius, COLORREF color);
    void drawMetricStatCard(HDC hdc, const RECT& rc, const std::wstring& label, const std::wstring& value, const std::wstring& subtext, COLORREF accentColor, const std::wstring& icon = L"");
    // Phase 2 (KMS-D-003): shared list pager. Returns the clamped start index;
    // draws the Previous/Page/Next bar at tableY+tableH+12 and reports its Y
    // via outPageBarY (-1 when a single page). Consumed by every list tab so
    // paint and hit-test slice identically.
    size_t clampListPage(int& pageIdx, size_t totalCount, size_t pageSize);
    void drawListPager(HDC hdc, int tableY, size_t visibleCount, int rowH, int& pageIdx, size_t totalCount, size_t pageSize, int& outPageBarY);
    bool handleListPagerClick(int x, int y, int pageBarY, int& pageIdx, size_t totalCount, size_t pageSize);
    // Phase 2 (KMS-D-005): force logout when the client flags a dead session.
    void checkSessionExpiry();

    HINSTANCE m_hInstance{nullptr};
    HWND m_hwnd{nullptr};

    // Role-specific Active Tabs
    AdminTab m_activeAdminTab{AdminTab::FacultyData};
    FacultyTab m_activeFacultyTab{FacultyTab::LiveGrid};
    StudentTab m_activeStudentTab{StudentTab::ActiveSession};

    // Authentication State
    bool m_isAuthenticated{false};
    core::UserRole m_userRole{core::UserRole::Unknown};
    std::string m_authEmail;
    std::string m_authFullName;
    std::string m_authRoleString;
    std::string m_loginErrorMessage;

    // Student specific state
    bool m_studentHandRaised{false};
    bool m_ruleAppSwitchLocked{true};
    bool m_ruleClipboardLocked{true};

    // Active Lab Section & Timing State
    std::string m_activeCourseCode{"No active laboratory session."};
    std::string m_activeCourseName{""};
    std::string m_activeSection{""};
    std::string m_activeTiming{""};
    std::string m_activeRoom{""};
    std::string m_activeFacultyName{""};
    std::string m_activeFacultyEmail{""};

    // Login Win32 Child Controls (Email, Password, Sign-In Button)
    HWND m_editEmail{nullptr};
    HWND m_editPassword{nullptr};
    HWND m_btnLogin{nullptr};

    std::string m_serverHost{"127.0.0.1:8080"};
    std::string m_authToken;

    int m_windowWidth{1360};
    int m_windowHeight{860};
    int m_scrollOffsetY{0};
    int m_animationTick{0};
    int m_devicePageIndex{0};
    // Phase 2 (KMS-D-003): every unbounded list gets the same pager the
    // devices tab already had. Indices reset on refresh/tab switch.
    int m_facultyPageIndex{0};
    int m_studentPageIndex{0};
    int m_classPageIndex{0};
    int m_auditPageIndex{0};
    int m_facultyStudentsPageIndex{0};
    int m_handRaisePageIndex{0};

    // Phase 2 (KMS-D-005/D-017): forced-logout notice + student's live session.
    std::string m_pendingLogoutNotice;
    api::StudentActiveSessionModel m_studentSession;

    bool m_focusModalActive{false};
    int m_focusStationIndex{-1};
    bool m_isRemoteControlActive{false};
    bool m_takeoverLeftDown{false};
    bool m_takeoverRightDown{false};
    bool m_takeoverMiddleDown{false};

    std::vector<UiStationCard> m_stations;
    std::vector<UserModel> m_cachedUsers;
    std::vector<ClassModel> m_cachedClasses;
    std::vector<AuditModel> m_cachedAudits;
    std::vector<SessionModel> m_cachedSessions;

    // Light Theme GDI Brushes & Pens
    HBRUSH m_bgBrush{nullptr};        // #f8fafc (Light slate)
    HBRUSH m_cardBrush{nullptr};      // #ffffff (Pure white)
    HBRUSH m_headerBrush{nullptr};    // #0d529c (Karunya Blue)
    HBRUSH m_toolbarBrush{nullptr};   // #ffffff
    HPEN m_borderPen{nullptr};        // #e2e8f0

    // Application Icons
    HICON m_hAppIconBig{nullptr};
    HICON m_hAppIconSmall{nullptr};

    // GDI Fonts
    HFONT m_fontBrand{nullptr};
    HFONT m_fontHeader{nullptr};
    HFONT m_fontSubHeader{nullptr};
    HFONT m_fontRegular{nullptr};
    HFONT m_fontBold{nullptr};
    HFONT m_fontSmall{nullptr};
    HFONT m_fontSmallBold{nullptr};
    HFONT m_fontCode{nullptr};

#elif defined(__APPLE__)
private:
    static int runMacOS(uint16_t httpPort);
    static int runMacOS(const std::string &host, uint16_t httpPort);
#endif
};

} // namespace kms::console::gui
