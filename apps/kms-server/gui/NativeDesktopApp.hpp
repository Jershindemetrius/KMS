#pragma once

#include <string>
#include <vector>
#include <memory>
#include <cstdint>
#include "core/common/Types.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__) && defined(__OBJC__)
#import <Foundation/NSGeometry.h>
#endif

namespace kms::server::gui {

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
    static int run(uint16_t httpPort = 8080);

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
    void onMouseMove(int x, int y);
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
    void promptAssignFacultyModal();
    void promptAssignStudentModal();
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

    // Modern Drawing Helpers (SaaS / Web Style)
    void drawSoftCard(HDC hdc, const RECT& rc, int radius = 10, COLORREF bg = RGB(255, 255, 255), COLORREF border = RGB(226, 232, 240));
    void drawModernButton(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius = 8, COLORREF border = 0);
    void drawPillBadge(HDC hdc, const RECT& rc, const std::wstring& text, COLORREF bg, COLORREF textColor, HFONT font, int radius = 12);
    void drawStatusDot(HDC hdc, int cx, int cy, int radius, COLORREF color);
    void drawMetricStatCard(HDC hdc, const RECT& rc, const std::wstring& label, const std::wstring& value, const std::wstring& subtext, COLORREF accentColor, const std::wstring& icon = L"");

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
    std::string m_activeCourseCode{"CS3012"};
    std::string m_activeCourseName{"Operating Systems & Networking Laboratory"};
    std::string m_activeSection{"Section A"};
    std::string m_activeTiming{"08:30 AM - 11:00 AM"};
    std::string m_activeRoom{"Euler Lab (Room 304)"};
    std::string m_activeFacultyName{"Dr. Faculty Instructor"};
    std::string m_activeFacultyEmail{"faculty@karunya.edu"};

    // Login Win32 Child Controls (Email, Password, Sign-In Button)
    HWND m_editEmail{nullptr};
    HWND m_editPassword{nullptr};
    HWND m_btnLogin{nullptr};

    std::string m_serverHost{"127.0.0.1:8080"};
    std::string m_discoveredServer;
    bool m_isDiscoveringServer{false};
    std::string m_authToken;

    void triggerAutoDetectServer();

    int m_windowWidth{1360};
    int m_windowHeight{860};
    int m_scrollOffsetY{0};
    int m_animationTick{0};

    bool m_focusModalActive{false};
    int m_focusStationIndex{-1};
    bool m_isRemoteControlActive{false};

    std::vector<UiStationCard> m_stations;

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
#endif
};

} // namespace kms::server::gui
