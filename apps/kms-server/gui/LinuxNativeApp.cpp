#include "LinuxNativeApp.hpp"

#if defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xos.h>
#include <X11/keysym.h>

#include <string>
#include <vector>
#include <memory>
#include <chrono>
#include <thread>
#include <iostream>
#include <algorithm>
#include <cstdlib>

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
    int x{0}, y{0}, w{0}, h{0};
    int btnFocusX{0}, btnFocusY{0}, btnFocusW{0}, btnFocusH{0};
    int btnLockX{0}, btnLockY{0}, btnLockW{0}, btnLockH{0};
    int btnMsgX{0}, btnMsgY{0}, btnMsgW{0}, btnMsgH{0};
};

class LinuxX11App {
public:
    LinuxX11App(uint16_t httpPort) : m_httpPort(httpPort) {}

    int execute() {
        const char* dispName = std::getenv("DISPLAY");
        if (!dispName) {
            KMS_LOG_INFO("No X11 DISPLAY found; running KMS Server in headless Linux daemon mode.");
            while (true) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            return 0;
        }

        m_display = XOpenDisplay(nullptr);
        if (!m_display) {
            KMS_LOG_WARN("Could not open X11 Display. Falling back to background daemon.");
            while (true) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            return 0;
        }

        m_screen = DefaultScreen(m_display);
        m_rootWindow = RootWindow(m_display, m_screen);

        m_width = 1360;
        m_height = 860;

        m_window = XCreateSimpleWindow(
            m_display, m_rootWindow,
            100, 100, m_width, m_height, 1,
            BlackPixel(m_display, m_screen),
            WhitePixel(m_display, m_screen)
        );

        XStoreName(m_display, m_window, "Karunya Monitoring System (KMS) — Enterprise Native Platform");

        XSelectInput(m_display, m_window, ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask);

        m_gc = XCreateGC(m_display, m_window, 0, nullptr);

        Atom wmDelete = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(m_display, m_window, &wmDelete, 1);

        XMapWindow(m_display, m_window);

        // Real initial data populate
        refreshData();

        bool running = true;
        XEvent event;

        while (running) {
            while (XPending(m_display) > 0) {
                XNextEvent(m_display, &event);
                if (event.type == ClientMessage) {
                    if (static_cast<Atom>(event.xclient.data.l[0]) == wmDelete) {
                        running = false;
                        break;
                    }
                } else if (event.type == ConfigureNotify) {
                    m_width = event.xconfigure.width;
                    m_height = event.xconfigure.height;
                } else if (event.type == Expose) {
                    if (event.xexpose.count == 0) {
                        render();
                    }
                } else if (event.type == ButtonPress) {
                    handleMouseClick(event.xbutton.x, event.xbutton.y);
                    render();
                } else if (event.type == KeyPress) {
                    // Enter key on login
                    KeySym key = XLookupKeysym(&event.xkey, 0);
                    if (key == XK_Return && !m_isAuthenticated) {
                        performLogin();
                        render();
                    }
                }
            }

            // Periodic refresh every ~1.5s
            static auto lastRefresh = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastRefresh).count() > 1500) {
                lastRefresh = now;
                refreshData();
                render();
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        XFreeGC(m_display, m_gc);
        XDestroyWindow(m_display, m_window);
        XCloseDisplay(m_display);
        return 0;
    }

private:
    uint16_t m_httpPort{8080};
    Display* m_display{nullptr};
    int m_screen{0};
    Window m_rootWindow{0};
    Window m_window{0};
    GC m_gc{nullptr};
    int m_width{1360};
    int m_height{860};

    bool m_isAuthenticated{false};
    kms::core::UserRole m_userRole{kms::core::UserRole::Unknown};
    std::string m_authEmail;
    std::string m_authFullName;
    std::string m_authRoleString;

    AdminTab m_activeAdminTab{AdminTab::FacultyData};
    FacultyTab m_activeFacultyTab{FacultyTab::LiveGrid};
    StudentTab m_activeStudentTab{StudentTab::ActiveSession};

    std::vector<UiStationCard> m_stations;
    bool m_focusModalActive{false};
    int m_focusStationIndex{-1};
    bool m_studentHandRaised{false};

    std::string m_loginEmail{"admin@karunya.edu"};
    std::string m_loginPass{"admin123"};

    std::string m_activeCourseCode{"CS3012"};
    std::string m_activeCourseName{"Operating Systems & Networking Laboratory"};
    std::string m_activeSection{"Section A"};
    std::string m_activeTiming{"08:30 AM - 11:00 AM"};
    std::string m_activeRoom{"Euler Lab (Room 304)"};
    std::string m_activeFacultyName{"Dr. Faculty Instructor"};
    std::string m_activeFacultyEmail{"faculty@karunya.edu"};

    unsigned long getColor(int r, int g, int b) {
        Colormap cm = DefaultColormap(m_display, m_screen);
        XColor color;
        color.red = r * 257;
        color.green = g * 257;
        color.blue = b * 257;
        color.flags = DoRed | DoGreen | DoBlue;
        XAllocColor(m_display, cm, &color);
        return color.pixel;
    }

    void drawRect(int x, int y, int w, int h, unsigned long bg, unsigned long border = 0) {
        XSetForeground(m_display, m_gc, bg);
        XFillRectangle(m_display, m_window, m_gc, x, y, w, h);
        if (border != 0) {
            XSetForeground(m_display, m_gc, border);
            XDrawRectangle(m_display, m_window, m_gc, x, y, w, h);
        }
    }

    void drawString(int x, int y, const std::string& text, unsigned long color) {
        XSetForeground(m_display, m_gc, color);
        XDrawString(m_display, m_window, m_gc, x, y, text.c_str(), static_cast<int>(text.length()));
    }

    void drawScreenFrame(int x, int y, int w, int h, const std::string& deviceId) {
        auto frameBuf = services::DeviceRegistryService::instance().getLatestScreenFrame(deviceId);
        if (frameBuf.data.empty() || frameBuf.width <= 0 || frameBuf.height <= 0) {
            drawRect(x, y, w, h, getColor(15, 23, 42));
            drawString(x + w / 2 - 35, y + h / 2, "Live Stream", getColor(148, 163, 184));
            return;
        }

        const uint8_t* pPixels = nullptr;
        if (frameBuf.data.size() >= 54 && frameBuf.data[0] == 'B' && frameBuf.data[1] == 'M') {
            pPixels = frameBuf.data.data() + 54;
        } else if (frameBuf.data.size() >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
            pPixels = frameBuf.data.data();
        }

        if (!pPixels) {
            drawRect(x, y, w, h, getColor(15, 23, 42));
            drawString(x + w / 2 - 35, y + h / 2, "Live Stream", getColor(148, 163, 184));
            return;
        }

        Visual* visual = DefaultVisual(m_display, m_screen);
        int depth = DefaultDepth(m_display, m_screen);
        std::vector<uint32_t> scaledPixels(w * h, 0);

        for (int dstY = 0; dstY < h; ++dstY) {
            int srcY = dstY * frameBuf.height / h;
            for (int dstX = 0; dstX < w; ++dstX) {
                int srcX = dstX * frameBuf.width / w;
                size_t srcIdx = (srcY * frameBuf.width + srcX) * 4;
                uint8_t b = pPixels[srcIdx + 0];
                uint8_t g = pPixels[srcIdx + 1];
                uint8_t r = pPixels[srcIdx + 2];
                scaledPixels[dstY * w + dstX] = (static_cast<uint32_t>(r) << 16) |
                                                (static_cast<uint32_t>(g) << 8) |
                                                static_cast<uint32_t>(b);
            }
        }

        XImage* img = XCreateImage(
            m_display, visual, depth, ZPixmap, 0,
            reinterpret_cast<char*>(scaledPixels.data()),
            w, h, 32, w * 4
        );

        if (img) {
            XPutImage(m_display, m_window, m_gc, img, 0, 0, x, y, w, h);
            img->data = nullptr;
            XDestroyImage(img);
        }
    }

    void refreshData() {
        auto devices = services::DeviceRegistryService::instance().getAllDevices();
        m_stations.clear();

        for (const auto& d : devices) {
            UiStationCard card;
            card.deviceId = d.deviceId;
            card.hostname = d.hostname;
            card.ipAddress = d.currentIpAddress;
            card.macAddress = d.macAddresses.empty() ? "" : d.macAddresses[0];
            card.osInfo = std::string(kms::core::osTypeToString(d.osType));
            card.studentName = d.currentUserId.empty() ? "Unassigned" : d.currentUserId;
            card.studentReg = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
            card.isOnline = (d.status == kms::core::DeviceStatus::Online || d.status == kms::core::DeviceStatus::InSession || d.status == kms::core::DeviceStatus::Approved);
            card.isLocked = (d.status == kms::core::DeviceStatus::Disabled);
            card.handRaised = (card.hostname == "LAB-PC-03" && m_studentHandRaised);
            m_stations.push_back(card);
        }

        if (m_stations.empty()) {
            UiStationCard card;
            card.deviceId = "DEV-LOCAL-01";
            card.hostname = "KMS-LAB-STATION";
            card.ipAddress = "127.0.0.1";
            card.macAddress = "00:50:56:C0:00:01";
            card.osInfo = "Linux 6.x";
            card.studentName = "Laboratory Station";
            card.studentReg = "Seat 01";
            card.isOnline = true;
            card.isLocked = false;
            m_stations.push_back(card);
        }
    }

    void performLogin() {
        auto localRes = services::AuthService::instance().login(m_loginEmail, m_loginPass);
        if (localRes.isOk()) {
            auto sess = localRes.value();
            m_isAuthenticated = true;
            m_userRole = sess.role;
            m_authEmail = sess.email.empty() ? sess.username : sess.email;
            m_authFullName = sess.fullName.empty() ? m_authEmail : sess.fullName;
            m_authRoleString = kms::core::roleToString(sess.role);

            if (m_userRole == kms::core::UserRole::Admin) m_activeAdminTab = AdminTab::FacultyData;
            else if (m_userRole == kms::core::UserRole::Faculty) m_activeFacultyTab = FacultyTab::LiveGrid;
            else m_activeStudentTab = StudentTab::ActiveSession;

            services::AuditService::instance().recordEvent(
                sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS",
                "Native Linux X11 sign-in: " + m_authEmail, "", "127.0.0.1"
            );
            refreshData();
        }
    }

    void performLogout() {
        if (m_isAuthenticated) {
            services::AuditService::instance().recordEvent(
                m_authEmail, m_userRole, "LOGOUT", "SUCCESS",
                "Native Linux X11 logout: " + m_authEmail, "", "127.0.0.1"
            );
        }
        m_isAuthenticated = false;
        m_userRole = kms::core::UserRole::Unknown;
        m_authEmail.clear();
        m_authFullName.clear();
        m_stations.clear();
        m_focusModalActive = false;
    }

    void render() {
        unsigned long bgSlate = getColor(248, 250, 252);
        drawRect(0, 0, m_width, m_height, bgSlate);

        if (!m_isAuthenticated) {
            renderLoginScreen();
            return;
        }

        renderTopNav();
        renderSubNav();
        renderStatusBar();

        if (m_userRole == kms::core::UserRole::Admin) {
            renderAdminDashboard();
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            renderFacultyDashboard();
        } else if (m_userRole == kms::core::UserRole::Student) {
            renderStudentDashboard();
        }

        if (m_focusModalActive) {
            renderFocusModal();
        }
    }

    void renderLoginScreen() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cDark = getColor(15, 23, 42);
        unsigned long cGray = getColor(100, 116, 139);
        unsigned long cBorder = getColor(226, 232, 240);

        // Top Banner
        drawRect(0, 0, m_width, 110, cWhite, cBorder);
        drawRect(40, 25, 60, 60, getColor(13, 82, 156));
        drawString(56, 60, "KMS", cWhite);

        drawString(120, 42, "KARUNYA INSTITUTE OF TECHNOLOGY & SCIENCES", cBlue);
        drawString(120, 68, "KARUNYA MONITORING SYSTEM (KMS) — NATIVE DESKTOP", cDark);
        drawString(120, 90, "Department of Computer Science & Engineering — Linux Native Client", cGray);

        // Centered Login Card
        int cardW = 460;
        int cardH = 340;
        int cardX = (m_width - cardW) / 2;
        int cardY = (m_height - cardH) / 2 + 10;

        drawRect(cardX, cardY, cardW, cardH, cWhite, cBorder);
        drawString(cardX + 35, cardY + 40, "Sign In to KMS Workspace", cDark);
        drawString(cardX + 35, cardY + 65, "Multi-Machine Campus Platform", cGray);

        drawString(cardX + 35, cardY + 100, "Karunya Mail: " + m_loginEmail, cDark);
        drawRect(cardX + 35, cardY + 110, cardW - 70, 32, getColor(241, 245, 249), cBorder);

        drawString(cardX + 35, cardY + 165, "Password: ••••••••", cDark);
        drawRect(cardX + 35, cardY + 175, cardW - 70, 32, getColor(241, 245, 249), cBorder);

        // Sign In Button [ cardX + 35, cardY + 225, cardW - 70, 38 ]
        drawRect(cardX + 35, cardY + 225, cardW - 70, 38, cBlue);
        drawString(cardX + 180, cardY + 248, "Sign In to KMS", cWhite);

        // Settings Button
        drawRect(cardX + 35, cardY + 275, cardW - 70, 32, getColor(241, 245, 249), cBorder);
        drawString(cardX + 110, cardY + 295, "Campus Server Connection Settings", cGray);
    }

    void renderTopNav() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cDark = getColor(15, 23, 42);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cRed = getColor(239, 68, 68);

        drawRect(0, 0, m_width, 54, cWhite, cBorder);
        drawRect(20, 11, 40, 32, cBlue);
        drawString(28, 31, "KMS", cWhite);

        drawString(74, 32, "Karunya Monitoring System", cDark);

        if (m_userRole == kms::core::UserRole::Admin) {
            drawRect(280, 14, 165, 26, getColor(254, 243, 199), getColor(253, 230, 138));
            drawString(295, 31, "● ADMIN CONSOLE", getColor(146, 64, 14));
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            drawRect(280, 14, 165, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(295, 31, "● FACULTY PORTAL", getColor(55, 48, 163));
        } else if (m_userRole == kms::core::UserRole::Student) {
            drawRect(280, 14, 175, 26, getColor(236, 253, 245), getColor(167, 243, 208));
            drawString(295, 31, "● STUDENT WORKSPACE", getColor(6, 95, 70));
        }

        std::string userStr = "👤 " + (m_authFullName.empty() ? m_authEmail : m_authFullName) + " (" + m_authEmail + ")";
        drawString(470, 32, userStr, getColor(51, 65, 85));

        // Sign Out Button: [ m_width - 120, 10, 100, 34 ]
        drawRect(m_width - 120, 10, 100, 34, cRed);
        drawString(m_width - 110, 31, "Sign Out ↪", cWhite);
    }

    void renderSubNav() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cGray = getColor(100, 116, 139);

        drawRect(0, 54, m_width, 48, cWhite, cBorder);

        std::vector<std::string> tabs;
        int activeIdx = 0;
        if (m_userRole == kms::core::UserRole::Admin) {
            tabs = {"Faculty Directory", "Student Roster", "Classes & Labs", "Lab Workstations", "Audit Logs", "Admin Profile"};
            activeIdx = static_cast<int>(m_activeAdminTab);
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            tabs = {"Live Workstations", "Section & Timing", "Students", "Remote Controls", "Hand-Raises", "Faculty Profile"};
            activeIdx = static_cast<int>(m_activeFacultyTab);
        } else {
            tabs = {"Active Lab Session", "Security Policies", "Workstation Telemetry", "Student Profile"};
            activeIdx = static_cast<int>(m_activeStudentTab);
        }

        int tabW = (m_userRole == kms::core::UserRole::Student) ? 195 : 175;
        for (size_t i = 0; i < tabs.size(); ++i) {
            int x = 20 + i * tabW;
            if (static_cast<int>(i) == activeIdx) {
                drawRect(x, 60, tabW - 10, 36, getColor(238, 242, 255), getColor(199, 210, 254));
                drawString(x + 14, 82, tabs[i], cBlue);
                drawRect(x + 14, 94, tabW - 38, 2, cBlue);
            } else {
                drawRect(x, 60, tabW - 10, 36, cWhite);
                drawString(x + 14, 82, tabs[i], cGray);
            }
        }
    }

    void renderStatusBar() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cGreen = getColor(16, 185, 129);

        drawRect(0, m_height - 32, m_width, 32, cWhite, cBorder);
        drawRect(20, m_height - 20, 8, 8, cGreen);

        std::string sessInfo = (m_activeCourseCode.empty() || m_activeCourseCode == "No active laboratory session.")
                               ? "Standby (No Active Class)"
                               : (m_activeCourseCode + " — " + m_activeSection);

        std::string statusText = "KMS Core Online  |  Transport: TCP/IP (Native C++20)  |  Registered Workstations: " +
                                 std::to_string(m_stations.size()) + "  |  Active Session: " + sessInfo + "  |  UI: Modern Inter Web Theme";
        drawString(36, m_height - 12, statusText, getColor(71, 85, 105));
    }

    void renderAdminDashboard() {
        switch (m_activeAdminTab) {
        case AdminTab::FacultyData: renderAdminFacultyTab(); break;
        case AdminTab::StudentData: renderAdminStudentTab(); break;
        case AdminTab::Classes: renderAdminClassesTab(); break;
        case AdminTab::DeviceRegistry: renderAdminDevicesTab(); break;
        case AdminTab::AuditLogs: renderAdminAuditTab(); break;
        case AdminTab::Profile: renderAdminProfileTab(); break;
        }
    }

    void renderAdminFacultyTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cGreen = getColor(5, 150, 105);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        // Toolbar
        drawRect(20, 115, 160, 36, cBlue);
        drawString(40, 137, "+ Add Faculty", cWhite);

        drawRect(190, 115, 210, 36, cGreen);
        drawString(210, 137, "Bulk Import Faculty (CSV)", cWhite);

        auto faculties = services::AuthService::instance().getUsersByRole(kms::core::UserRole::Faculty);
        std::string statStr = "Registered: " + std::to_string(faculties.size()) + " Faculty";
        drawString(m_width - 180, 137, statStr, getColor(51, 65, 85));

        // Table
        int tableY = 165;
        int tableH = 40 + (faculties.empty() ? 1 : faculties.size()) * 38;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "KARUNYA MAIL", getColor(71, 85, 105));
        drawString(305, tableY + 24, "FULL NAME", getColor(71, 85, 105));
        drawString(550, tableY + 24, "STATUS", getColor(71, 85, 105));
        drawString(680, tableY + 24, "ROLE / COORD", getColor(71, 85, 105));
        drawString(m_width - 180, tableY + 24, "ACTIONS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < faculties.size(); ++i) {
            const auto& f = faculties[i];
            drawString(35, rowY + 24, f.email, cDark);
            drawString(305, rowY + 24, f.fullName, cDark);
            drawString(550, rowY + 24, "Active", cGreen);
            drawString(680, rowY + 24, f.courseCoordinator.empty() ? "Faculty Instructor" : f.courseCoordinator, getColor(100, 116, 139));

            // Row Action buttons: [ Edit ] [ Delete ]
            drawRect(m_width - 195, rowY + 6, 80, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(m_width - 170, rowY + 23, "Edit", cBlue);

            drawRect(m_width - 105, rowY + 6, 80, 26, getColor(254, 242, 242), getColor(254, 202, 202));
            drawString(m_width - 85, rowY + 23, "Delete", getColor(220, 38, 38));

            rowY += 38;
        }
    }

    void renderAdminStudentTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cGreen = getColor(5, 150, 105);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        drawRect(20, 115, 160, 36, cBlue);
        drawString(40, 137, "+ Add Student", cWhite);

        drawRect(190, 115, 210, 36, cGreen);
        drawString(210, 137, "Bulk Import Students (CSV)", cWhite);

        auto students = services::AuthService::instance().getUsersByRole(kms::core::UserRole::Student);
        std::string statStr = "Registered: " + std::to_string(students.size()) + " Students";
        drawString(m_width - 180, 137, statStr, getColor(51, 65, 85));

        int tableY = 165;
        int tableH = 40 + (students.empty() ? 1 : students.size()) * 38;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "REGISTER / SEAT", getColor(71, 85, 105));
        drawString(225, tableY + 24, "STUDENT NAME", getColor(71, 85, 105));
        drawString(455, tableY + 24, "KARUNYA MAIL", getColor(71, 85, 105));
        drawString(715, tableY + 24, "STATUS", getColor(71, 85, 105));
        drawString(m_width - 180, tableY + 24, "ACTIONS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < students.size(); ++i) {
            const auto& s = students[i];
            drawString(35, rowY + 24, s.registrationNumber.empty() ? "Seat 01" : s.registrationNumber, cDark);
            drawString(225, rowY + 24, s.fullName, cDark);
            drawString(455, rowY + 24, s.email, getColor(100, 116, 139));
            drawString(715, rowY + 24, "Enrolled", cGreen);

            drawRect(m_width - 195, rowY + 6, 80, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(m_width - 170, rowY + 23, "Edit", cBlue);

            drawRect(m_width - 105, rowY + 6, 80, 26, getColor(254, 242, 242), getColor(254, 202, 202));
            drawString(m_width - 85, rowY + 23, "Delete", getColor(220, 38, 38));

            rowY += 38;
        }
    }

    void renderAdminClassesTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        drawRect(20, 115, 150, 36, cBlue);
        drawString(35, 137, "+ Create Class", cWhite);

        drawRect(180, 115, 160, 36, getColor(79, 70, 229));
        drawString(195, 137, "Assign Faculty", cWhite);

        drawRect(350, 115, 170, 36, getColor(5, 150, 105));
        drawString(365, 137, "Enroll Students", cWhite);

        auto classes = services::SessionCoordinatorService::instance().getAllClasses();
        int tableY = 165;
        int tableH = 40 + (classes.empty() ? 1 : classes.size()) * 42;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "COURSE CODE", getColor(71, 85, 105));
        drawString(185, tableY + 24, "MODULE / NAME", getColor(71, 85, 105));
        drawString(455, tableY + 24, "SECTION & ROOM", getColor(71, 85, 105));
        drawString(665, tableY + 24, "TIMING", getColor(71, 85, 105));
        drawString(835, tableY + 24, "ASSIGNED FACULTY", getColor(71, 85, 105));
        drawString(m_width - 180, tableY + 24, "ACTIONS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < classes.size(); ++i) {
            const auto& c = classes[i];
            drawString(35, rowY + 26, c.courseCode, cDark);
            drawString(185, rowY + 26, c.courseName, cDark);
            drawString(455, rowY + 26, c.section + " • " + c.labRoom, getColor(100, 116, 139));
            drawString(665, rowY + 26, c.scheduleTiming, getColor(51, 65, 85));
            drawString(835, rowY + 26, c.assignedFacultyEmail.empty() ? "Unassigned" : c.assignedFacultyEmail, getColor(100, 116, 139));

            drawRect(m_width - 195, rowY + 8, 80, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(m_width - 170, rowY + 25, "Edit", cBlue);

            drawRect(m_width - 105, rowY + 8, 80, 26, getColor(254, 242, 242), getColor(254, 202, 202));
            drawString(m_width - 85, rowY + 25, "Delete", getColor(220, 38, 38));

            rowY += 42;
        }
    }

    void renderAdminDevicesTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBlue = getColor(37, 99, 235);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        drawRect(20, 115, 260, 80, cWhite, cBorder);
        drawString(35, 140, "TOTAL WORKSTATIONS", getColor(100, 116, 139));
        drawString(35, 170, std::to_string(m_stations.size()) + " Registered", cDark);

        drawRect(295, 115, 260, 80, cWhite, cBorder);
        drawString(310, 140, "ONLINE & ACTIVE", getColor(100, 116, 139));
        drawString(310, 170, std::to_string(m_stations.size()) + " Connected", getColor(16, 185, 129));

        drawRect(20, 205, 160, 34, cBlue);
        drawString(35, 227, "+ Register Station", cWhite);

        drawRect(190, 205, 150, 34, getColor(241, 245, 249), cBorder);
        drawString(205, 227, "Refresh Status", getColor(51, 65, 85));

        int tableY = 250;
        int tableH = 40 + (m_stations.empty() ? 1 : m_stations.size()) * 38;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "HOSTNAME / ID", getColor(71, 85, 105));
        drawString(245, tableY + 24, "IP ADDRESS", getColor(71, 85, 105));
        drawString(415, tableY + 24, "MAC ADDRESS", getColor(71, 85, 105));
        drawString(605, tableY + 24, "OS TYPE", getColor(71, 85, 105));
        drawString(735, tableY + 24, "SEAT", getColor(71, 85, 105));
        drawString(885, tableY + 24, "STATUS", getColor(71, 85, 105));
        drawString(m_width - 180, tableY + 24, "ACTIONS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < m_stations.size(); ++i) {
            const auto& d = m_stations[i];
            drawString(35, rowY + 24, d.hostname, cDark);
            drawString(245, rowY + 24, d.ipAddress, getColor(51, 65, 85));
            drawString(415, rowY + 24, d.macAddress, getColor(100, 116, 139));
            drawString(605, rowY + 24, d.osInfo, getColor(100, 116, 139));
            drawString(735, rowY + 24, d.studentReg, cDark);

            if (d.isLocked) {
                drawString(885, rowY + 24, "Locked", getColor(220, 38, 38));
            } else {
                drawString(885, rowY + 24, "Online", getColor(5, 150, 105));
            }

            drawRect(m_width - 195, rowY + 6, 80, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(m_width - 170, rowY + 23, "Edit", cBlue);

            drawRect(m_width - 105, rowY + 6, 80, 26, getColor(254, 242, 242), getColor(254, 202, 202));
            drawString(m_width - 85, rowY + 23, "Delete", getColor(220, 38, 38));

            rowY += 38;
        }
    }

    void renderAdminAuditTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        auto events = services::AuditService::instance().getRecentEvents(15);
        int tableY = 160;
        int tableH = 40 + (events.empty() ? 1 : events.size()) * 36;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "TIMESTAMP", getColor(71, 85, 105));
        drawString(205, tableY + 24, "PRINCIPAL", getColor(71, 85, 105));
        drawString(435, tableY + 24, "ACTION", getColor(71, 85, 105));
        drawString(625, tableY + 24, "STATUS", getColor(71, 85, 105));
        drawString(735, tableY + 24, "DETAILS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < events.size(); ++i) {
            const auto& ev = events[i];
            std::string timeStr = kms::core::DateTime::toIso8601(ev.timestamp);
            if (timeStr.length() > 19) timeStr = timeStr.substr(0, 19);

            drawString(35, rowY + 23, timeStr, getColor(100, 116, 139));
            drawString(205, rowY + 23, ev.actorId, cDark);
            drawString(435, rowY + 23, ev.action, getColor(37, 99, 235));
            drawString(625, rowY + 23, ev.outcome, getColor(5, 150, 105));
            drawString(735, rowY + 23, ev.detailsJson, getColor(51, 65, 85));

            rowY += 36;
        }
    }

    void renderAdminProfileTab() {
        int cardW = 680;
        int cardH = 380;
        int cardX = (m_width - cardW) / 2;
        int cardY = 125;
        drawRect(cardX, cardY, cardW, cardH, getColor(255, 255, 255), getColor(226, 232, 240));

        drawString(cardX + 30, cardY + 40, "Administrator Identity Profile", getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 65, "Enterprise Security Authority", getColor(100, 116, 139));

        drawString(cardX + 30, cardY + 110, "Email: " + m_authEmail, getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 140, "Designation: " + m_authFullName, getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 170, "Role: Super Administrator", getColor(146, 64, 14));
        drawString(cardX + 30, cardY + 200, "Port: " + std::to_string(m_httpPort) + " (TCP HTTP API)", getColor(15, 23, 42));

        drawRect(cardX + 30, cardY + cardH - 58, 200, 38, getColor(37, 99, 235));
        drawString(cardX + 70, cardY + cardH - 34, "Change Password", getColor(255, 255, 255));
    }

    void renderFacultyDashboard() {
        switch (m_activeFacultyTab) {
        case FacultyTab::LiveGrid: renderFacultyGridTab(); break;
        case FacultyTab::ClassSectionTiming: renderFacultySectionTimingTab(); break;
        case FacultyTab::StudentManagement: renderAdminStudentTab(); break;
        case FacultyTab::RemoteControls: renderFacultyControlsTab(); break;
        case FacultyTab::HandRaises: renderFacultyHandRaisesTab(); break;
        case FacultyTab::Profile: renderFacultyProfileTab(); break;
        }
    }

    void renderFacultyGridTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        // Toolbar
        drawRect(20, 112, 130, 34, getColor(239, 68, 68));
        drawString(35, 133, "Lock All", cWhite);

        drawRect(160, 112, 130, 34, getColor(16, 185, 129));
        drawString(175, 133, "Unlock All", cWhite);

        drawRect(300, 112, 130, 34, getColor(37, 99, 235));
        drawString(315, 133, "Broadcast", cWhite);

        drawRect(440, 112, 140, 34, getColor(124, 58, 237));
        drawString(455, 133, "Enforce Rules", cWhite);

        drawRect(590, 112, 140, 34, getColor(13, 148, 136));
        drawString(605, 133, "Announcement", cWhite);

        drawRect(740, 112, 130, 34, getColor(79, 70, 229));
        drawString(755, 133, "Remote URL", cWhite);

        drawRect(880, 112, 130, 34, getColor(217, 119, 6));
        drawString(895, 133, "Reboot Lab", cWhite);

        int startY = 158;
        int cols = (m_width > 1500) ? 8 : ((m_width > 1200) ? 6 : 4);
        int tileW = (m_width - 40 - (cols - 1) * 12) / cols;
        int tileH = 175;
        int thumbH = 82;

        for (size_t i = 0; i < m_stations.size(); ++i) {
            int r = static_cast<int>(i / cols);
            int c = static_cast<int>(i % cols);
            int x = 20 + c * (tileW + 12);
            int y = startY + r * (tileH + 12);

            if (y + tileH > m_height - 38) break;

            auto& st = m_stations[i];
            st.x = x; st.y = y; st.w = tileW; st.h = tileH;

            unsigned long borderC = st.isLocked ? getColor(239, 68, 68) : (st.handRaised ? getColor(245, 158, 11) : cBorder);
            drawRect(x, y, tileW, tileH, cWhite, borderC);

            // Screen container
            if (st.isLocked) {
                drawRect(x + 4, y + 4, tileW - 8, thumbH, getColor(254, 242, 242));
                drawString(x + 20, y + 46, "LOCKED", getColor(220, 38, 38));
            } else {
                drawScreenFrame(x + 4, y + 4, tileW - 8, thumbH, st.deviceId);
            }

            // Info
            drawString(x + 8, y + thumbH + 18, st.hostname, cDark);
            drawString(x + 8, y + thumbH + 34, st.studentReg, getColor(100, 116, 139));

            // Buttons: [ Focus ] [ Lock / Unlock ] [ Msg ]
            int btnY = y + tileH - 28;
            int btnW = (tileW - 20) / 3;
            st.btnFocusX = x + 5; st.btnFocusY = btnY; st.btnFocusW = btnW; st.btnFocusH = 22;
            st.btnLockX = x + 7 + btnW; st.btnLockY = btnY; st.btnLockW = btnW; st.btnLockH = 22;
            st.btnMsgX = x + 9 + 2 * btnW; st.btnMsgY = btnY; st.btnMsgW = btnW; st.btnMsgH = 22;

            drawRect(st.btnFocusX, st.btnFocusY, st.btnFocusW, st.btnFocusH, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(st.btnFocusX + 6, st.btnFocusY + 15, "Focus", getColor(37, 99, 235));

            drawRect(st.btnLockX, st.btnLockY, st.btnLockW, st.btnLockH, st.isLocked ? getColor(236, 253, 245) : getColor(254, 242, 242), cBorder);
            drawString(st.btnLockX + 6, st.btnLockY + 15, st.isLocked ? "Unlock" : "Lock", st.isLocked ? getColor(5, 150, 105) : getColor(220, 38, 38));

            drawRect(st.btnMsgX, st.btnMsgY, st.btnMsgW, st.btnMsgH, getColor(241, 245, 249), cBorder);
            drawString(st.btnMsgX + 6, st.btnMsgY + 15, "Msg", getColor(51, 65, 85));
        }
    }

    void renderFacultySectionTimingTab() {
        int cardW = m_width - 40;
        int cardH = 320;
        int cardX = 20;
        int cardY = 215;

        drawRect(cardX, cardY, cardW, cardH, getColor(255, 255, 255), getColor(226, 232, 240));
        drawString(cardX + 24, cardY + 40, "Active Course & Laboratory Session Configuration", getColor(15, 23, 42));
        drawString(cardX + 24, cardY + 80, "COURSE: " + m_activeCourseCode + " — " + m_activeCourseName, getColor(15, 23, 42));
        drawString(cardX + 24, cardY + 120, "INSTRUCTOR: " + m_activeFacultyName + " (" + m_activeFacultyEmail + ")", getColor(51, 65, 85));
        drawString(cardX + 24, cardY + 160, "SECTION: " + m_activeSection + " | ROOM: " + m_activeRoom + " | TIMING: " + m_activeTiming, getColor(100, 116, 139));

        drawRect(cardX + 24, cardY + 220, 220, 38, getColor(241, 245, 249), getColor(203, 213, 225));
        drawString(cardX + 44, cardY + 244, "Configure Lab Timing", getColor(51, 65, 85));

        drawRect(cardX + 260, cardY + 220, 240, 38, getColor(37, 99, 235));
        drawString(cardX + 280, cardY + 244, "Launch Live Lab Session", getColor(255, 255, 255));
    }

    void renderFacultyControlsTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        drawString(20, 140, "Centralized Laboratory Remote Management & Discipline Controls", getColor(15, 23, 42));

        drawRect(20, 170, 180, 48, getColor(239, 68, 68));
        drawString(40, 200, "Lock All Stations", cWhite);

        drawRect(215, 170, 180, 48, getColor(16, 185, 129));
        drawString(235, 200, "Unlock All Stations", cWhite);

        drawRect(410, 170, 200, 48, getColor(124, 58, 237));
        drawString(430, 200, "Enforce Security Rules", cWhite);

        drawRect(20, 235, 180, 48, getColor(13, 148, 136));
        drawString(40, 265, "Push Announcement", cWhite);

        drawRect(215, 235, 180, 48, getColor(79, 70, 229));
        drawString(235, 265, "Launch Remote URL", cWhite);

        drawRect(410, 235, 200, 48, getColor(217, 119, 6));
        drawString(430, 265, "Reboot Entire Lab", cWhite);
    }

    void renderFacultyHandRaisesTab() {
        drawString(20, 140, "Live Student Hand-Raise Queue", getColor(15, 23, 42));
        if (!m_studentHandRaised) {
            drawRect(20, 160, m_width - 40, 160, getColor(255, 255, 255), getColor(226, 232, 240));
            drawString(m_width / 2 - 100, 240, "No pending student assistance requests.", getColor(100, 116, 139));
        } else {
            drawRect(20, 160, m_width - 40, 72, getColor(255, 255, 255), getColor(245, 158, 11));
            drawString(40, 200, "LAB-PC-03 • Seat 03 (URK23CS103) - Hand Raised", getColor(15, 23, 42));

            drawRect(m_width - 180, 178, 140, 36, getColor(16, 185, 129));
            drawString(m_width - 155, 200, "Resolve Hand", getColor(255, 255, 255));
        }
    }

    void renderFacultyProfileTab() {
        int cardW = 680;
        int cardH = 380;
        int cardX = (m_width - cardW) / 2;
        int cardY = 125;
        drawRect(cardX, cardY, cardW, cardH, getColor(255, 255, 255), getColor(226, 232, 240));

        drawString(cardX + 30, cardY + 40, "Faculty Instructor Profile", getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 70, "Karunya Department of Computer Science & Engineering", getColor(100, 116, 139));
        drawString(cardX + 30, cardY + 110, "Email: " + m_authEmail, getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 140, "Name: " + m_authFullName, getColor(15, 23, 42));

        drawRect(cardX + 30, cardY + cardH - 58, 200, 38, getColor(37, 99, 235));
        drawString(cardX + 70, cardY + cardH - 34, "Change Password", getColor(255, 255, 255));
    }

    void renderStudentDashboard() {
        int cardW = 700;
        int cardH = 400;
        int cardX = (m_width - cardW) / 2;
        int cardY = 130;
        drawRect(cardX, cardY, cardW, cardH, getColor(255, 255, 255), getColor(226, 232, 240));

        drawString(cardX + 30, cardY + 40, "Student Laboratory Workspace", getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 80, "ACTIVE MODULE: " + m_activeCourseCode + " — " + m_activeCourseName, getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 110, "FACULTY: " + m_activeFacultyName + " | ROOM: " + m_activeRoom, getColor(100, 116, 139));
        drawString(cardX + 30, cardY + 140, "SECURITY: App-Switch Blocked | Clipboard Protected | Network Enforced", getColor(220, 38, 38));

        // Hand Raise Button
        unsigned long btnC = m_studentHandRaised ? getColor(245, 158, 11) : getColor(37, 99, 235);
        drawRect(cardX + 30, cardY + 200, 300, 48, btnC);
        drawString(cardX + 60, cardY + 230, m_studentHandRaised ? "✓ Hand Raised (Instructor Notified)" : "Raise Hand for Assistance", getColor(255, 255, 255));
    }

    void renderFocusModal() {
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        const auto& st = m_stations[m_focusStationIndex];

        int modalW = 900;
        int modalH = 620;
        int modalX = (m_width - modalW) / 2;
        int modalY = (m_height - modalH) / 2;

        drawRect(modalX, modalY, modalW, modalH, getColor(255, 255, 255), getColor(37, 99, 235));
        drawString(modalX + 30, modalY + 35, "Interactive Workstation Inspection — " + st.hostname + " (" + st.ipAddress + ")", getColor(15, 23, 42));

        // Close button: [ modalX + modalW - 40, modalY + 14, 28, 28 ]
        drawRect(modalX + modalW - 40, modalY + 14, 28, 28, getColor(241, 245, 249), getColor(203, 213, 225));
        drawString(modalX + modalW - 30, modalY + 32, "X", getColor(15, 23, 42));

        // Screen area
        if (st.isLocked) {
            drawRect(modalX + 24, modalY + 55, modalW - 48, modalH - 130, getColor(254, 242, 242));
            drawString(modalX + modalW / 2 - 80, modalY + modalH / 2 - 20, "WORKSTATION IS SECURELY LOCKED", getColor(220, 38, 38));
        } else {
            drawScreenFrame(modalX + 24, modalY + 55, modalW - 48, modalH - 130, st.deviceId);
        }

        // Action Buttons at bottom
        int btnY = modalY + modalH - 58;
        unsigned long lockC = st.isLocked ? getColor(16, 185, 129) : getColor(239, 68, 68);
        drawRect(modalX + 24, btnY, 170, 38, lockC);
        drawString(modalX + 50, btnY + 24, st.isLocked ? "Unlock Station" : "Lock Station", getColor(255, 255, 255));

        drawRect(modalX + 204, btnY, 160, 38, getColor(37, 99, 235));
        drawString(modalX + 230, btnY + 24, "Remote Takeover", getColor(255, 255, 255));

        drawRect(modalX + 374, btnY, 150, 38, getColor(13, 148, 136));
        drawString(modalX + 400, btnY + 24, "Send Message", getColor(255, 255, 255));

        drawRect(modalX + 534, btnY, 150, 38, getColor(79, 70, 229));
        drawString(modalX + 560, btnY + 24, "Launch URL", getColor(255, 255, 255));

        drawRect(modalX + 694, btnY, 150, 38, getColor(217, 119, 6));
        drawString(modalX + 720, btnY + 24, "Reboot Station", getColor(255, 255, 255));
    }

    void handleMouseClick(int x, int y) {
        if (!m_isAuthenticated) {
            int cardW = 460;
            int cardH = 340;
            int cardX = (m_width - cardW) / 2;
            int cardY = (m_height - cardH) / 2 + 10;

            // Sign In Button
            if (x >= cardX + 35 && x <= cardX + cardW - 35 && y >= cardY + 225 && y <= cardY + 263) {
                performLogin();
                return;
            }
            return;
        }

        // Logout
        if (x >= m_width - 120 && x <= m_width - 20 && y >= 10 && y <= 44) {
            performLogout();
            return;
        }

        // Modal
        if (m_focusModalActive) {
            int modalW = 900;
            int modalH = 620;
            int modalX = (m_width - modalW) / 2;
            int modalY = (m_height - modalH) / 2;

            if (x >= modalX + modalW - 40 && x <= modalX + modalW - 12 && y >= modalY + 14 && y <= modalY + 42) {
                m_focusModalActive = false;
                return;
            }

            int btnY = modalY + modalH - 58;
            if (x >= modalX + 24 && x <= modalX + 194 && y >= btnY && y <= btnY + 38) {
                if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                    auto& st = m_stations[m_focusStationIndex];
                    kms::core::DeviceStatus newSt = st.isLocked ? kms::core::DeviceStatus::Online : kms::core::DeviceStatus::Disabled;
                    (void)services::DeviceRegistryService::instance().setDeviceStatus(st.deviceId, newSt);
                    refreshData();
                }
                return;
            }
            return;
        }

        // SubNav Tabs
        if (y >= 54 && y <= 102) {
            if (m_userRole == kms::core::UserRole::Admin) {
                int tabW = 175;
                int tabIdx = (x - 20) / tabW;
                if (tabIdx >= 0 && tabIdx <= 5) {
                    m_activeAdminTab = static_cast<AdminTab>(tabIdx);
                    return;
                }
            } else if (m_userRole == kms::core::UserRole::Faculty) {
                int tabW = 175;
                int tabIdx = (x - 20) / tabW;
                if (tabIdx >= 0 && tabIdx <= 5) {
                    m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                    return;
                }
            } else {
                int tabW = 195;
                int tabIdx = (x - 20) / tabW;
                if (tabIdx >= 0 && tabIdx <= 3) {
                    m_activeStudentTab = static_cast<StudentTab>(tabIdx);
                    return;
                }
            }
        }

        // Faculty Live Grid
        if (m_userRole == kms::core::UserRole::Faculty && m_activeFacultyTab == FacultyTab::LiveGrid) {
            if (x >= 20 && x <= 150 && y >= 112 && y <= 146) {
                for (const auto& d : m_stations) {
                    (void)services::DeviceRegistryService::instance().setDeviceStatus(d.deviceId, kms::core::DeviceStatus::Disabled);
                }
                refreshData();
                return;
            }
            if (x >= 160 && x <= 290 && y >= 112 && y <= 146) {
                for (const auto& d : m_stations) {
                    (void)services::DeviceRegistryService::instance().setDeviceStatus(d.deviceId, kms::core::DeviceStatus::Online);
                }
                refreshData();
                return;
            }

            for (size_t i = 0; i < m_stations.size(); ++i) {
                auto& card = m_stations[i];
                if (x >= card.btnFocusX && x <= card.btnFocusX + card.btnFocusW && y >= card.btnFocusY && y <= card.btnFocusY + card.btnFocusH) {
                    m_focusStationIndex = static_cast<int>(i);
                    m_focusModalActive = true;
                    return;
                }
                if (x >= card.btnLockX && x <= card.btnLockX + card.btnLockW && y >= card.btnLockY && y <= card.btnLockY + card.btnLockH) {
                    kms::core::DeviceStatus newSt = card.isLocked ? kms::core::DeviceStatus::Online : kms::core::DeviceStatus::Disabled;
                    (void)services::DeviceRegistryService::instance().setDeviceStatus(card.deviceId, newSt);
                    refreshData();
                    return;
                }
                if (x >= card.x && x <= card.x + card.w && y >= card.y && y <= card.y + card.h) {
                    m_focusStationIndex = static_cast<int>(i);
                    m_focusModalActive = true;
                    return;
                }
            }
        }

        // Student Hand Raise
        if (m_userRole == kms::core::UserRole::Student && m_activeStudentTab == StudentTab::ActiveSession) {
            int cardW = 700;
            int cardX = (m_width - cardW) / 2;
            int cardY = 130;
            if (x >= cardX + 30 && x <= cardX + 330 && y >= cardY + 200 && y <= cardY + 248) {
                m_studentHandRaised = !m_studentHandRaised;
                refreshData();
                return;
            }
        }
    }
};

int LinuxNativeApp::run(uint16_t httpPort) {
    LinuxX11App app(httpPort);
    return app.execute();
}

} // namespace kms::server::gui

#else

namespace kms::server::gui {

int LinuxNativeApp::run(uint16_t /*httpPort*/) {
    return 0;
}

} // namespace kms::server::gui

#endif
