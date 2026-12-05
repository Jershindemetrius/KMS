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
#include <map>
#include <memory>
#include <atomic>
#include <cstdint>
#include <functional>
#include <set>
#include "core/common/Types.hpp"
#include "KmsApiClient.hpp"
#include "GuiLayout.hpp"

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
    // Phase 6: stable identity + capability for class scoping and the
    // capture-unavailable state (populated by refreshDataAsync).
    std::string assignedUserId;
    bool canCaptureScreen{true};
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
    // Phase 4: async auth workflow (background network, UI-thread completion).
    // performLogin()/performSetupAdmin() only validate + dispatch; workers run
    // on a detached thread and report back via WM_KMS_* messages handled on
    // the UI thread. Success is never shown until the server authenticates.
    enum class AuthScreen { Login, Setup };
    void beginLoginAsync();
    void beginSetupAsync();
    void probeSetupAsync();
    void refreshDataAsync();
    void handleLoginDone(WPARAM wParam, LPARAM lParam);
    void handleSetupDone(WPARAM wParam, LPARAM lParam);
    void handleRefreshDone(WPARAM wParam, LPARAM lParam);
    void handleHealthProbeDone(WPARAM wParam, LPARAM lParam);
    void applyLoginSuccess(const AuthModel& authoritative);
    void applyLogoutCleanup(const char* noticeOrNull);
    static bool isValidLoginEmail(const std::string& email);
    static std::string validateSetupInput(const std::string& fullName,
                                          const std::string& email,
                                          const std::string& pass,
                                          const std::string& confirm);
    static std::string mapLoginError(const std::string& raw);
    std::wstring connectionStateLine() const;

    // Phase 5: administrator list views (search/filter/sort) + stale-data
    // tracking. Views hold UI-only state; filtering helpers below always
    // return stable identifiers (never row indices) for mutation targets.
    struct AdminListView {
        std::string search;   // case-insensitive substring over key fields
        int sortKey{0};       // 0 = default (name/email), 1..n per-tab columns
        bool ascending{true};
        int statusFilter{0};  // 0 = all, 1 = active/online only, 2 = inactive/offline only
    };
    AdminListView m_facultyView;
    AdminListView m_studentView;
    AdminListView m_classView;
    AdminListView m_deviceView;
    AdminListView m_auditView;
    bool m_dataStale{false};
    std::string m_staleReason;
    void markDataFresh();
    void markDataStale(const std::string& reason);
    std::vector<UserModel> filteredUsers(core::UserRole role, const AdminListView& view) const;
    std::vector<ClassModel> filteredClasses(const AdminListView& view) const;
    std::vector<UiStationCard> filteredStations(const AdminListView& view) const;
    std::vector<AuditModel> filteredAudits(const AdminListView& view) const;
    void promptListViewModal(const std::wstring& title, AdminListView& view,
                             const std::vector<std::wstring>& sortOptions,
                             bool offerStatusFilter, const std::wstring& statusAll,
                             const std::wstring& statusOn, const std::wstring& statusOff,
                             int& pageIndex);
    void promptFacultyListView();
    void promptStudentListView();
    void promptClassListView();
    void promptDeviceListView();
    void promptAuditListView();
    // Phase 5: shared form validation (mirrors server-side rules).
    static bool isValidMacAddress(const std::string& mac);
    static std::string validateUserForm(const std::string& email, const std::string& password,
                                        bool passwordRequired, const std::string& regNo = "");
    static std::string validateClassForm(const std::string& courseCode, const std::string& courseName);
    // Phase 5: after a 409/conflict, refresh the affected snapshot so the
    // operator retries against current data instead of a stale view.
    void refreshAfterConflict();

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

    // Phase 7: one toolbar-row formula shared by render and hit-test.
    // Same inputs in both places => identical rects at any DPI or width.
    std::vector<layout::Rect> toolbarRow3() const;
    std::vector<layout::Rect> facultyGridActions() const;
    // Phase 7: login/setup card geometry shared by onSize (child HWND
    // placement), renderLoginScreen, and hit-testing.
    layout::Rect loginCardRect() const;
    std::vector<layout::Rect> toolbarButtons(const std::vector<int>& widths, int y, int h, int x0 = 20) const;
    int S(int baseUnits) const { return m_dpi.px(baseUnits); } // scale helper
    layout::ShellMetrics shell() const { return layout::ShellMetrics{m_dpi}; }

    // Responsive layout helpers: compute safe X positions that never
    // overflow the client width. All render methods should use these
    // instead of hardcoded X constants.
    int contentLeft() const { return S(20); }             // left margin
    int contentRight(int width) const { return width - S(20); } // right edge
    int tableLeft() const { return S(35); }               // table content left
    int tableRight(int width) const { return width - S(20); } // table content right
    // Status/action pill on the far right, never overlapping toolbar.
    int pillLeft(int width) const { return width - S(250); }
    int pillRight(int width) const { return width - S(20); }
    // Actions row: right-aligned, pill-width buttons.
    int actionRight(int width) const { return width - S(20); }
    int actionWidth() const { return S(85); }
    int actionGap() const { return S(10); }

    // Responsive table columns: split available width proportionally.
    // Returns column right-edges (absolute X) given left start and number of cols.
    std::vector<int> tableCols(int left, int right, int numCols) const;
    // Focus-modal geometry shared by renderFocusModal and its hit-testing.
    // Canonical rects (close/stream/footer buttons); both sides consume them
    // so a drawn button is always the clickable button.
    struct FocusModalLayout {
        int modalX{0}, modalY{0}, modalW{0}, modalH{0};
        int streamX{0}, streamY{0}, streamW{0}, streamH{0};
        layout::Rect closeBtn;
        layout::Rect lockBtn, ctrlBtn, msgBtn, urlBtn, pwrBtn;
        bool valid{false};
    };
    FocusModalLayout focusModalLayout(int width, int height) const;
    // Keyboard focus (canvas): every drawn interactive element registers a
    // {rect, fire} pair during paint; Tab/arrows move a visible focus ring,
    // Enter/Space fires the same handler a mouse click would. No mouse-only
    // actions on the covered surfaces. Key repeat never double-fires
    // (suppressed in handleMessage, matching the remote-input path).
    struct KbAction {
        layout::Rect rect;
        std::function<void()> fire;
    };
    std::vector<KbAction> m_kbActions;
    int m_kbIndex{-1};
    void kbAdd(const RECT& rc, std::function<void()> fire);
    void kbAdd(const layout::Rect& rc, std::function<void()> fire);
    // Offers the most recently drawn pager (recorded by drawListPager during
    // this same paint). Only enabled ends are offered.
    void kbAddPager();
    void drawKbFocus(HDC hdc);
    // Returns true when the key was consumed by canvas navigation.
    bool uiKeyDown(uint32_t vk);
    void closeFocusModal();
    // Last pager drawn (recorded by drawListPager): lets keyboard focus
    // offer Previous/Next without recomputing geometry.
    struct LastPager {
        layout::Rect prev;
        layout::Rect next;
        int barY{-1};
        int* pageIdx{nullptr};
        size_t total{0};
        size_t pageSize{10};
        bool visible{false};
    };
    LastPager m_lastPager;
    // Decoded-frame cache: paint decodes each distinct (device,timestamp)
    // once (UI thread only).
    struct DecodedEntry {
        int64_t timestampMs{0};
        int width{0};
        int height{0};
        std::vector<uint8_t> bgra;
    };
    std::map<std::string, DecodedEntry> m_decodedFrames;
    bool getDecodedFrame(const std::string& deviceId, int64_t timestampMs, int hintW, int hintH,
                         const std::vector<uint8_t>& payload, DecodedEntry& out);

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
    // Phase 4: explicit first-run setup controls (hidden unless the server
    // reports requiresSetup). Setup is never an invisible login side effect.
    HWND m_editSetupName{nullptr};
    HWND m_editSetupEmail{nullptr};
    HWND m_editSetupPass{nullptr};
    HWND m_editSetupConfirm{nullptr};
    HWND m_btnSetupCreate{nullptr};
    HWND m_btnSetupBack{nullptr};
    AuthScreen m_authMode{AuthScreen::Login};
    bool m_requiresSetup{false};
    std::atomic<bool> m_loginInProgress{false};
    SingleFlightGuard m_loginGuard;
    SingleFlightGuard m_setupGuard;
    SingleFlightGuard m_refreshGuard;
    SingleFlightGuard m_healthGuard;

    // Phase 7: DPI + keyboard focus state. m_dpi drives every shared-layout
    // calculation; fonts are recreated whenever it changes.
    layout::Dpi m_dpi{96};
    void updateDpi(bool recreateFonts);
    void createFonts();
    void destroyFonts();
    // (m_kbActions/m_kbIndex declared above with the focus API.)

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

    // Phase 6: faculty monitoring state. The grid shows only the selected
    // class/session's authorized devices (never the whole fleet); picks are
    // stable class/session IDs, never row indices.
    std::string m_facultyGridClassId;
    std::string m_facultyGridSessionId;
    int m_facultyGridFilter{0}; // 0 = all, 1 = online only, 2 = needs attention
    int m_gridPageIndex{0};
    std::string m_facultyGridNotice;
    std::map<std::string, std::vector<UserModel>> m_facultyRosterCache; // classId -> enrolled students
    std::vector<RaisedHandModel> m_cachedHands;
    AuthModel m_authProfile; // last authoritative getMe (profile tabs render this)
    struct DeviceOutcome {
        std::string text;
        bool ok{true};
        int64_t atMs{0};
    };
    std::map<std::string, DeviceOutcome> m_deviceOutcomes;
    void recordDeviceOutcome(const std::string& deviceId, const std::string& text, bool ok);
    std::vector<ClassModel> facultyOwnClasses() const;
    // Indices into m_stations for the current grid page (class/session
    // scoped, filtered, paged) — render and hit-test share this so clicks
    // always resolve to the device the operator sees.
    std::vector<size_t> facultyGridIndices(size_t& outTotal) const;
    std::vector<size_t> m_gridPageSource; // source indices into m_stations for the visible grid page
    size_t m_lastGridPageSize{24};
    int m_gridPageBarY{-1};
    std::vector<SessionModel> facultySessionsForClass(const std::string& classId) const;
    void ensureFacultyGridSelection();
    void promptFacultyGridClass();
    void promptFacultyGridSession();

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
