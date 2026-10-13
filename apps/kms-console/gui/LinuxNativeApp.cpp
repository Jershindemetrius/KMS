#include "LinuxNativeApp.hpp"

#if defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#pragma push_macro("index")
#pragma push_macro("Status")
#pragma push_macro("None")
#undef index
#undef Status
#undef None
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xos.h>
#include <X11/keysym.h>
#undef index
#undef Status
#undef None
#pragma pop_macro("Status")
#pragma pop_macro("None")
#pragma pop_macro("index")

#include <string>
#include <vector>
#include <memory>
#include <chrono>
#include <thread>
#include <iostream>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <atomic>
#include <csignal>

#include "KmsApiClient.hpp"
#include "FrameRefreshManager.hpp"
#include "core/media/QoiCodec.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"

namespace kms::console::gui {
using kms::console::api::KmsApiClient;

static std::atomic<bool> s_appStopRequested{false};

static void linuxSignalHandler(int /*sig*/) {
    s_appStopRequested.store(true);
}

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
    explicit LinuxX11App(uint16_t httpPort) : m_httpPort(httpPort) {}

    static void requestStop() {
        s_appStopRequested.store(true);
    }

    int execute() {
        s_appStopRequested.store(false);
        std::signal(SIGINT, linuxSignalHandler);
        std::signal(SIGTERM, linuxSignalHandler);

        const char* dispName = std::getenv("DISPLAY");
        if (!dispName) {
            const char* wayland = std::getenv("WAYLAND_DISPLAY");
            if (wayland) {
                KMS_LOG_INFO("Wayland detected: XWayland required (XTEST/X11 only).");
            }
            KMS_LOG_INFO("No X11 DISPLAY found; running KMS Server in headless Linux daemon mode.");
            while (!s_appStopRequested.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            return 0;
        }

        m_display = XOpenDisplay(nullptr);
        if (!m_display) {
            KMS_LOG_WARN("Could not open X11 Display. Falling back to background daemon.");
            while (!s_appStopRequested.load()) {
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

        XStoreName(m_display, m_window, "Karunya Monitoring System (KMS) - Enterprise Native Platform");

        XSelectInput(m_display, m_window, ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | StructureNotifyMask);

        m_gc = XCreateGC(m_display, m_window, 0, nullptr);

        // Load standard readable core font
        const char* fontNames[] = {
            "-*-helvetica-medium-r-normal--14-*-*-*-*-*-*-*",
            "-*-dejavu sans-medium-r-normal--14-*-*-*-*-*-*-*",
            "-*-liberation sans-medium-r-normal--14-*-*-*-*-*-*-*",
            "9x15",
            "fixed"
        };
        for (const char* fn : fontNames) {
            m_font = XLoadQueryFont(m_display, fn);
            if (m_font) {
                XSetFont(m_display, m_gc, m_font->fid);
                break;
            }
        }

        // Initialize double-buffering Pixmap
        if (m_width > 0 && m_height > 0) {
            m_backBuffer = XCreatePixmap(m_display, m_window, static_cast<unsigned int>(m_width),
                                         static_cast<unsigned int>(m_height),
                                         static_cast<unsigned int>(DefaultDepth(m_display, m_screen)));
        }
        m_drawTarget = m_backBuffer ? m_backBuffer : m_window;

        Atom wmDelete = XInternAtom(m_display, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(m_display, m_window, &wmDelete, 1);

        XMapWindow(m_display, m_window);

        // Real initial data populate
        kms::console::api::FrameRefreshManager::instance().start();
        refreshData();

        bool running = true;
        XEvent event;

        while (running && !s_appStopRequested.load()) {
            while (XPending(m_display) > 0) {
                XNextEvent(m_display, &event);
                if (event.type == ClientMessage) {
                    if (static_cast<Atom>(event.xclient.data.l[0]) == wmDelete) {
                        running = false;
                        break;
                    }
                } else if (event.type == ConfigureNotify) {
                    if (event.xconfigure.width != m_width || event.xconfigure.height != m_height) {
                        m_width = event.xconfigure.width;
                        m_height = event.xconfigure.height;
                        if (m_backBuffer) {
                            XFreePixmap(m_display, m_backBuffer);
                            m_backBuffer = 0;
                        }
                        if (m_width > 0 && m_height > 0) {
                            m_backBuffer = XCreatePixmap(m_display, m_window, static_cast<unsigned int>(m_width),
                                                         static_cast<unsigned int>(m_height),
                                                         static_cast<unsigned int>(DefaultDepth(m_display, m_screen)));
                        }
                        m_drawTarget = m_backBuffer ? m_backBuffer : m_window;
                    }
                } else if (event.type == Expose) {
                    if (event.xexpose.count == 0) {
                        render();
                    }
                } else if (event.type == ButtonPress) {
                    handleMouseClick(event.xbutton.x, event.xbutton.y, event.xbutton.button);
                    render();
                } else if (event.type == ButtonRelease) {
                    handleMouseRelease(event.xbutton.x, event.xbutton.y, event.xbutton.button);
                    render();
                } else if (event.type == MotionNotify) {
                    handleMouseMove(event.xmotion.x, event.xmotion.y);
                    render();
                } else if (event.type == KeyPress) {
                    if (handleTakeoverKey(event.xkey)) {
                        render();
                        continue;
                    }
                    char buf[32];
                    KeySym key = 0;
                    int count = XLookupString(&event.xkey, buf, sizeof(buf) - 1, &key, nullptr);
                    buf[std::max(0, count)] = '\0';

                    if (key == XK_Return) {
                        if (!m_isAuthenticated) {
                            performLogin();
                            render();
                        }
                    } else if (key == XK_Tab) {
                        if (!m_isAuthenticated) {
                            m_loginFocusField = (m_loginFocusField == 1) ? 2 : 1;
                            render();
                        }
                    } else if (key == XK_BackSpace) {
                        if (!m_isAuthenticated) {
                            if (m_loginFocusField == 1 && !m_loginEmail.empty()) {
                                m_loginEmail.pop_back();
                                render();
                            } else if (m_loginFocusField == 2 && !m_loginPass.empty()) {
                                m_loginPass.pop_back();
                                render();
                            }
                        }
                    } else if (count > 0 && !m_isAuthenticated) {
                        char ch = buf[0];
                        if (ch >= 32 && ch <= 126) {
                            if (m_loginFocusField == 1) {
                                m_loginEmail.push_back(ch);
                                render();
                            } else if (m_loginFocusField == 2) {
                                m_loginPass.push_back(ch);
                                render();
                            }
                        }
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

        kms::console::api::FrameRefreshManager::instance().stop();
        if (m_backBuffer) {
            XFreePixmap(m_display, m_backBuffer);
            m_backBuffer = 0;
        }
        if (m_font) {
            XFreeFont(m_display, m_font);
            m_font = nullptr;
        }
        XFreeGC(m_display, m_gc);
        XDestroyWindow(m_display, m_window);
        XCloseDisplay(m_display);
        m_display = nullptr;
        return 0;
    }

private:
    uint16_t m_httpPort{8080};
    Display* m_display{nullptr};
    int m_screen{0};
    Window m_rootWindow{0};
    Window m_window{0};
    Pixmap m_backBuffer{0};
    Drawable m_drawTarget{0};
    GC m_gc{nullptr};
    XFontStruct* m_font{nullptr};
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
    bool m_isRemoteControlActive{false};
    bool m_leftDown{false};
    bool m_rightDown{false};
    bool m_middleDown{false};
    std::chrono::steady_clock::time_point m_lastTakeoverMove{};
    bool m_studentHandRaised{false};
    // Phase 2 (KMS-D-003/D-010): Linux devices pager index.
    int m_devicePageIndex{0};

    int m_loginFocusField{1}; // 1 = email, 2 = password
    std::string m_loginEmail{""};
    std::string m_loginPass{""};
    std::string m_loginErrorMessage;

    std::string m_activeCourseCode{"CS3012"};
    std::string m_activeCourseName{"Operating Systems & Networking Laboratory"};
    std::string m_activeSection{"Section A"};
    std::string m_activeTiming{"08:30 AM - 11:00 AM"};
    std::string m_activeRoom{"Euler Lab (Room 304)"};
    std::string m_activeFacultyName{"Dr. Faculty Instructor"};
    std::string m_activeFacultyEmail{"faculty@karunya.edu"};

    std::unordered_map<uint32_t, unsigned long> m_colorCache;

    unsigned long getColor(int r, int g, int b) {
        r = std::clamp(r, 0, 255);
        g = std::clamp(g, 0, 255);
        b = std::clamp(b, 0, 255);
        uint32_t key = (static_cast<uint32_t>(r) << 16) |
                       (static_cast<uint32_t>(g) << 8) |
                       static_cast<uint32_t>(b);
        auto it = m_colorCache.find(key);
        if (it != m_colorCache.end()) {
            return it->second;
        }

        if (!m_display) {
            return (static_cast<unsigned long>(r) << 16) |
                   (static_cast<unsigned long>(g) << 8) |
                   static_cast<unsigned long>(b);
        }

        Colormap cm = DefaultColormap(m_display, m_screen);
        XColor color;
        color.red = static_cast<unsigned short>(r * 257);
        color.green = static_cast<unsigned short>(g * 257);
        color.blue = static_cast<unsigned short>(b * 257);
        color.flags = DoRed | DoGreen | DoBlue;
        if (XAllocColor(m_display, cm, &color)) {
            m_colorCache[key] = color.pixel;
            return color.pixel;
        }

        // Direct TrueColor visual fallback
        unsigned long fallbackPixel = (static_cast<unsigned long>(r) << 16) |
                                      (static_cast<unsigned long>(g) << 8) |
                                      static_cast<unsigned long>(b);
        m_colorCache[key] = fallbackPixel;
        return fallbackPixel;
    }

    void drawRect(int x, int y, int w, int h, unsigned long bg) {
        if (w <= 0 || h <= 0 || !m_display || !m_gc) return;
        XSetForeground(m_display, m_gc, bg);
        XFillRectangle(m_display, m_drawTarget, m_gc, x, y, static_cast<unsigned int>(w), static_cast<unsigned int>(h));
    }

    void drawRect(int x, int y, int w, int h, unsigned long bg, unsigned long border) {
        if (w <= 0 || h <= 0 || !m_display || !m_gc) return;
        XSetForeground(m_display, m_gc, bg);
        XFillRectangle(m_display, m_drawTarget, m_gc, x, y, static_cast<unsigned int>(w), static_cast<unsigned int>(h));
        if (border != 0) {
            XSetForeground(m_display, m_gc, border);
            XDrawRectangle(m_display, m_drawTarget, m_gc, x, y,
                           static_cast<unsigned int>(w > 1 ? w - 1 : 0),
                           static_cast<unsigned int>(h > 1 ? h - 1 : 0));
        }
    }

    void drawString(int x, int y, const std::string& text, unsigned long color) {
        if (text.empty() || !m_display || !m_gc) return;
        XSetForeground(m_display, m_gc, color);
        XDrawString(m_display, m_drawTarget, m_gc, x, y, text.c_str(), static_cast<int>(text.length()));
    }

    void drawScreenFrame(int x, int y, int w, int h, const std::string& deviceId) {
        if (w <= 0 || h <= 0) return;
        struct FrameData {
            std::vector<uint8_t> data;
            int width{0};
            int height{0};
        } frameBuf;

        if (!deviceId.empty()) {
            auto frameOpt = kms::console::api::FrameRefreshManager::instance().getCachedFrame(deviceId);
            if (frameOpt.has_value() && !frameOpt->data.empty()) {
                frameBuf.data = frameOpt->data;
                frameBuf.width = frameOpt->width > 0 ? frameOpt->width : (w <= 400 ? 320 : 1280);
                frameBuf.height = frameOpt->height > 0 ? frameOpt->height : (h <= 250 ? 180 : 720);
            }
        }
        if (frameBuf.data.empty() || frameBuf.width <= 0 || frameBuf.height <= 0) {
            drawRect(x, y, w, h, getColor(15, 23, 42));
            drawString(x + w / 2 - 35, y + h / 2, "Live Monitor", getColor(148, 163, 184));
            return;
        }

        const uint8_t* pPixels = nullptr;
        bool isBmp = false;
        std::vector<uint8_t> decodedQoi;
        if (frameBuf.data.size() >= 14 && frameBuf.data[0] == 'B' && frameBuf.data[1] == 'M') {
            uint32_t offset = 0;
            std::memcpy(&offset, frameBuf.data.data() + 10, 4);
            if (offset < frameBuf.data.size()) {
                pPixels = frameBuf.data.data() + offset;
                isBmp = true;
            }
        } else if (frameBuf.data.size() >= 4 && frameBuf.data[0] == 'q' && frameBuf.data[1] == 'o' &&
                   frameBuf.data[2] == 'i' && frameBuf.data[3] == 'f') {
            // Agent uploads image/qoi: decode to BGRA before scaling.
            int dw = 0, dh = 0;
            decodedQoi = kms::core::media::decodeQoi(frameBuf.data.data(), frameBuf.data.size(), dw, dh, true);
            if (!decodedQoi.empty() && dw > 0 && dh > 0) {
                frameBuf.width = dw;
                frameBuf.height = dh;
                pPixels = decodedQoi.data();
            }
        } else if (frameBuf.data.size() >= static_cast<size_t>(frameBuf.width * frameBuf.height * 4)) {
            pPixels = frameBuf.data.data();
        }

        if (!pPixels) {
            drawRect(x, y, w, h, getColor(15, 23, 42));
            drawString(x + w / 2 - 35, y + h / 2, "Live Monitor", getColor(148, 163, 184));
            return;
        }

        Visual* visual = DefaultVisual(m_display, m_screen);
        int depth = DefaultDepth(m_display, m_screen);
        std::vector<uint32_t> scaledPixels(static_cast<size_t>(w * h), 0);
        size_t totalDataBytes = frameBuf.data.size() - static_cast<size_t>(pPixels - frameBuf.data.data());

        for (int dstY = 0; dstY < h; ++dstY) {
            int srcY = dstY * frameBuf.height / h;
            if (isBmp) {
                srcY = frameBuf.height - 1 - srcY;
            }
            if (srcY < 0) srcY = 0;
            if (srcY >= frameBuf.height) srcY = frameBuf.height - 1;

            for (int dstX = 0; dstX < w; ++dstX) {
                int srcX = dstX * frameBuf.width / w;
                if (srcX >= frameBuf.width) srcX = frameBuf.width - 1;

                size_t srcIdx = static_cast<size_t>(srcY * frameBuf.width + srcX) * 4;
                if (srcIdx + 2 < totalDataBytes) {
                    uint8_t b = pPixels[srcIdx + 0];
                    uint8_t g = pPixels[srcIdx + 1];
                    uint8_t r = pPixels[srcIdx + 2];
                    scaledPixels[static_cast<size_t>(dstY * w + dstX)] =
                        (static_cast<uint32_t>(r) << 16) |
                        (static_cast<uint32_t>(g) << 8) |
                        static_cast<uint32_t>(b);
                }
            }
        }

        XImage* img = XCreateImage(
            m_display, visual, depth, ZPixmap, 0,
            reinterpret_cast<char*>(scaledPixels.data()),
            w, h, 32, w * 4
        );

        if (img) {
            XPutImage(m_display, m_drawTarget, m_gc, img, 0, 0, x, y, static_cast<unsigned int>(w), static_cast<unsigned int>(h));
            img->data = nullptr;
            XDestroyImage(img);
        }
    }

    void checkSessionExpiry() {
        // Phase 2 (KMS-D-005): mirror of the Win32 behavior — a 401 on a
        // token-bearing call means the session died server-side.
        if (!m_isAuthenticated) return;
        if (!KmsApiClient::instance().consumeSessionExpired()) return;
        performLogout();
        m_loginErrorMessage = "Session expired — please sign in again.";
    }

    void refreshData() {
        if (!m_isAuthenticated) return;
        auto devRes = KmsApiClient::instance().getAllDevices();
        checkSessionExpiry();
        if (!m_isAuthenticated) return;
        std::vector<kms::console::api::DeviceModel> devices;
        if (devRes.isOk()) devices = devRes.value();
        m_stations.clear();
        std::vector<std::string> gridDeviceIds;

        for (const auto& d : devices) {
            UiStationCard card;
            card.deviceId = d.deviceId;
            card.hostname = d.hostname;
            card.ipAddress = d.currentIp;
            card.macAddress = core::normalizeMac(d.macAddress);
            card.osInfo = d.os.empty() ? "Linux" : d.os;
            card.studentName = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;
            card.studentReg = d.assignedSeat.empty() ? "Unassigned" : d.assignedSeat;

            card.isOnline = d.isOnline;
            card.isLocked = d.isLocked;
            card.handRaised = m_studentHandRaised;
            m_stations.push_back(card);
            gridDeviceIds.push_back(d.deviceId);
        }

        kms::console::api::FrameRefreshManager::instance().setGridDevices(gridDeviceIds);

        std::sort(m_stations.begin(), m_stations.end(), [](const UiStationCard& a, const UiStationCard& b) {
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
    }

    void performLogin() {
        // Phase 2 (KMS-D-010): first-run bootstrap, mirroring Win32. Without
        // this a Linux console could never initialize a fresh server.
        auto healthRes = KmsApiClient::instance().checkHealth();
        if (healthRes.isOk() && healthRes.value().requiresSetup) {
            auto setupRes = KmsApiClient::instance().setupAdmin(m_loginEmail, m_loginEmail, m_loginPass, "System Administrator");
            if (!setupRes.isOk()) {
                m_loginErrorMessage = "First-run setup failed: " + setupRes.error();
                render();
                return;
            }
        }
        auto localRes = KmsApiClient::instance().login(m_loginEmail, m_loginPass);
        if (localRes.isOk()) {
            auto sess = localRes.value();
            m_isAuthenticated = true;
            m_userRole = sess.role;
            m_authEmail = sess.email.empty() ? sess.username : sess.email;
            m_authFullName = sess.fullName.empty() ? m_authEmail : sess.fullName;
            m_authRoleString = kms::core::roleToString(sess.role);
            m_loginErrorMessage.clear();
            m_devicePageIndex = 0;

            if (m_userRole == kms::core::UserRole::Admin) m_activeAdminTab = AdminTab::FacultyData;
            else if (m_userRole == kms::core::UserRole::Faculty) m_activeFacultyTab = FacultyTab::LiveGrid;
            else m_activeStudentTab = StudentTab::ActiveSession;

            KmsApiClient::instance().recordEvent(
                sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS",
                "Native Linux X11 sign-in: " + m_authEmail, "", ""
            );
            refreshData();
            checkSessionExpiry();
        } else {
            m_loginErrorMessage = localRes.error();
        }
    }

    void performLogout() {
        if (m_isAuthenticated) {
            KmsApiClient::instance().recordEvent(
                m_authEmail, m_userRole, "LOGOUT", "SUCCESS",
                "Native Linux X11 logout: " + m_authEmail, "", ""
            );
        }
        m_isAuthenticated = false;
        m_userRole = kms::core::UserRole::Unknown;
        m_authEmail.clear();
        m_authFullName.clear();
        m_authRoleString.clear();
        m_stations.clear();
        m_focusModalActive = false;
        m_isRemoteControlActive = false;
        m_leftDown = false; m_rightDown = false; m_middleDown = false;
        m_devicePageIndex = 0;
        kms::console::api::FrameRefreshManager::instance().clearFocusedDevice();
        // Phase 2 (KMS-D-010): invalidate server-side (previously the token
        // leaked server-side after Linux logout).
        (void)KmsApiClient::instance().logout();
        KmsApiClient::instance().clearAuth();
    }

    void render() {
        unsigned long bgSlate = getColor(248, 250, 252);
        drawRect(0, 0, m_width, m_height, bgSlate);

        if (!m_isAuthenticated) {
            renderLoginScreen();
        } else {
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

        // Present double buffer
        if (m_backBuffer && m_drawTarget == m_backBuffer && m_display && m_window && m_gc) {
            XCopyArea(m_display, m_backBuffer, m_window, m_gc, 0, 0,
                      static_cast<unsigned int>(m_width), static_cast<unsigned int>(m_height), 0, 0);
            XFlush(m_display);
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
        drawString(120, 68, "KARUNYA MONITORING SYSTEM (KMS) - NATIVE DESKTOP", cDark);
        drawString(120, 90, "Department of Computer Science & Engineering - Linux Native Client", cGray);

        // Centered Login Card
        int cardW = 460;
        int cardH = 340;
        int cardX = (m_width - cardW) / 2;
        int cardY = (m_height - cardH) / 2 + 10;

        drawRect(cardX, cardY, cardW, cardH, cWhite, cBorder);
        drawString(cardX + 35, cardY + 40, "Sign In to KMS Workspace", cDark);
        drawString(cardX + 35, cardY + 65, "Multi-Machine Campus Platform", cGray);

        // Email Input
        unsigned long emailBorder = (m_loginFocusField == 1) ? cBlue : cBorder;
        drawString(cardX + 35, cardY + 100, "Karunya Mail", cDark);
        drawRect(cardX + 35, cardY + 110, cardW - 70, 32, getColor(241, 245, 249), emailBorder);
        drawString(cardX + 45, cardY + 131, m_loginEmail + (m_loginFocusField == 1 ? "|" : ""), cDark);

        // Password Input
        unsigned long passBorder = (m_loginFocusField == 2) ? cBlue : cBorder;
        drawString(cardX + 35, cardY + 165, "Password", cDark);
        drawRect(cardX + 35, cardY + 175, cardW - 70, 32, getColor(241, 245, 249), passBorder);
        drawString(cardX + 45, cardY + 196, std::string(m_loginPass.length(), '*') + (m_loginFocusField == 2 ? "|" : ""), cDark);

        // Sign In Button [ cardX + 35, cardY + 225, cardW - 70, 38 ]
        drawRect(cardX + 35, cardY + 225, cardW - 70, 38, cBlue);
        drawString(cardX + 180, cardY + 248, "Sign In to KMS", cWhite);

        // Login / setup error line (Phase 2, KMS-D-010).
        if (!m_loginErrorMessage.empty()) {
            drawString(cardX + 35, cardY + 272, m_loginErrorMessage.substr(0, 62), getColor(220, 38, 38));
        }

        // Settings Button
        drawRect(cardX + 35, cardY + 292, cardW - 70, 32, getColor(241, 245, 249), cBorder);
        drawString(cardX + 110, cardY + 312, "Campus Server Connection Settings", cGray);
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
            drawString(295, 31, "[ADMIN CONSOLE]", getColor(146, 64, 14));
        } else if (m_userRole == kms::core::UserRole::Faculty) {
            drawRect(280, 14, 165, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(295, 31, "[FACULTY PORTAL]", getColor(55, 48, 163));
        } else if (m_userRole == kms::core::UserRole::Student) {
            drawRect(280, 14, 175, 26, getColor(236, 253, 245), getColor(167, 243, 208));
            drawString(295, 31, "[STUDENT WORKSPACE]", getColor(6, 95, 70));
        }

        std::string userStr = "User: " + (m_authFullName.empty() ? m_authEmail : m_authFullName) + " (" + m_authEmail + ")";
        drawString(470, 32, userStr, getColor(51, 65, 85));

        // Sign Out Button: [ m_width - 120, 10, 100, 34 ]
        drawRect(m_width - 120, 10, 100, 34, cRed);
        drawString(m_width - 110, 31, "Sign Out ->", cWhite);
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
            int x = 20 + static_cast<int>(i) * tabW;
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
                               : (m_activeCourseCode + " - " + m_activeSection);

        std::string statusText = "KMS Core Online | Transport: TCP/IP (Native C++20) | Registered Workstations: " +
                                 std::to_string(m_stations.size()) + " | Active Session: " + sessInfo + " | UI: Modern Inter Native Theme";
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

        auto facultiesRes = KmsApiClient::instance().getUsersByRole(kms::core::UserRole::Faculty);
        std::vector<kms::console::api::UserModel> faculties;
        if (facultiesRes.isOk()) faculties = facultiesRes.value();
        std::string statStr = "Registered: " + std::to_string(faculties.size()) + " Faculty";
        drawString(m_width - 180, 137, statStr, getColor(51, 65, 85));

        // Table
        int tableY = 165;
        int tableH = 40 + (faculties.empty() ? 1 : static_cast<int>(faculties.size())) * 38;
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

        auto studentsRes = KmsApiClient::instance().getUsersByRole(kms::core::UserRole::Student);
        std::vector<kms::console::api::UserModel> students;
        if (studentsRes.isOk()) students = studentsRes.value();
        std::string statStr = "Registered: " + std::to_string(students.size()) + " Students";
        drawString(m_width - 180, 137, statStr, getColor(51, 65, 85));

        int tableY = 165;
        int tableH = 40 + (students.empty() ? 1 : static_cast<int>(students.size())) * 38;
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

        auto classesRes = KmsApiClient::instance().getAllClasses();
        std::vector<kms::console::api::ClassModel> classes;
        if (classesRes.isOk()) classes = classesRes.value();
        int tableY = 165;
        int tableH = 40 + (classes.empty() ? 1 : static_cast<int>(classes.size())) * 42;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "COURSE CODE", getColor(71, 85, 105));
        drawString(185, tableY + 24, "MODULE / NAME", getColor(71, 85, 105));
        drawString(435, tableY + 24, "SECTION & ROOM", getColor(71, 85, 105));
        drawString(625, tableY + 24, "TIMING", getColor(71, 85, 105));
        drawString(775, tableY + 24, "ASSIGNED FACULTY", getColor(71, 85, 105));
        drawString(m_width - 340, tableY + 24, "ENROLLED", getColor(71, 85, 105));
        drawString(m_width - 240, tableY + 24, "ACTIONS", getColor(71, 85, 105));

        int rowY = tableY + 38;
        for (size_t i = 0; i < classes.size(); ++i) {
            const auto& c = classes[i];
            drawString(35, rowY + 26, c.courseCode, cDark);
            drawString(185, rowY + 26, c.courseName, cDark);
            drawString(435, rowY + 26, c.section + " - " + c.labRoom, getColor(100, 116, 139));
            drawString(625, rowY + 26, c.scheduleTiming, getColor(51, 65, 85));
            std::string facDisplay = c.assignedFacultyName.empty() ? (c.assignedFacultyEmail.empty() ? "Unassigned" : c.assignedFacultyEmail) : (c.assignedFacultyName + " (" + c.assignedFacultyEmail + ")");
            drawString(775, rowY + 26, facDisplay, getColor(100, 116, 139));
            drawString(m_width - 340, rowY + 26, std::to_string(c.enrolledStudentIds.size()) + " Enrolled", getColor(5, 150, 105));

            drawRect(m_width - 255, rowY + 8, 65, 26, getColor(236, 253, 245), getColor(167, 243, 208));
            drawString(m_width - 243, rowY + 25, "Roster", getColor(5, 150, 105));

            drawRect(m_width - 180, rowY + 8, 65, 26, getColor(238, 242, 255), getColor(199, 210, 254));
            drawString(m_width - 162, rowY + 25, "Edit", cBlue);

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
        // Phase 2 (KMS-D-003/D-010): page the registry like the Win32 client.
        const size_t pageSize = 10;
        size_t totalCount = m_stations.size();
        size_t totalPages = (totalCount + pageSize - 1) / pageSize;
        if (totalPages == 0) totalPages = 1;
        if (m_devicePageIndex >= static_cast<int>(totalPages)) m_devicePageIndex = static_cast<int>(totalPages) - 1;
        if (m_devicePageIndex < 0) m_devicePageIndex = 0;
        size_t startIdx = static_cast<size_t>(m_devicePageIndex) * pageSize;
        size_t endIdx = (std::min)(startIdx + pageSize, totalCount);
        size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
        int tableH = 40 + (visibleCount == 0 ? 1 : static_cast<int>(visibleCount)) * 38;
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
        for (size_t i = 0; i < visibleCount; ++i) {
            const auto& d = m_stations[startIdx + i];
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

        if (totalPages > 1) {
            int pageBarY = tableY + tableH + 12;
            if (m_devicePageIndex > 0) {
                drawRect(20, pageBarY, 110, 32, getColor(238, 242, 255), getColor(199, 210, 254));
                drawString(35, pageBarY + 21, "< Prev", cBlue);
            }
            std::string pageStr = "Page " + std::to_string(m_devicePageIndex + 1) + " of " + std::to_string(totalPages);
            drawString(145, pageBarY + 21, pageStr, getColor(71, 85, 105));
            if (m_devicePageIndex + 1 < static_cast<int>(totalPages)) {
                drawRect(330, pageBarY, 110, 32, getColor(238, 242, 255), getColor(199, 210, 254));
                drawString(350, pageBarY + 21, "Next >", cBlue);
            }
        }
    }

    void renderAdminAuditTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);

        auto eventsRes = KmsApiClient::instance().getRecentEvents(15);
        std::vector<kms::console::api::AuditModel> events;
        if (eventsRes.isOk()) events = eventsRes.value();
        int tableY = 160;
        int tableH = 40 + (events.empty() ? 1 : static_cast<int>(events.size())) * 36;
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
            std::string timeStr = ev.timestamp;
            if (timeStr.length() > 19) timeStr = timeStr.substr(0, 19);

            drawString(35, rowY + 23, timeStr, getColor(100, 116, 139));
            drawString(205, rowY + 23, ev.userId, cDark);
            drawString(435, rowY + 23, ev.action, getColor(37, 99, 235));
            drawString(625, rowY + 23, ev.status, getColor(5, 150, 105));
            drawString(735, rowY + 23, ev.details, getColor(51, 65, 85));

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

    void renderFacultyStudentsTab() {
        unsigned long cWhite = getColor(255, 255, 255);
        unsigned long cGreen = getColor(5, 150, 105);
        unsigned long cBorder = getColor(226, 232, 240);
        unsigned long cDark = getColor(15, 23, 42);
        unsigned long cMuted = getColor(100, 116, 139);

        // Faculty-scoped roster: own classes only, students per class.
        // (getUsersByRole is Admin-only server-side and always comes back
        // empty for faculty — that was the blank roster.)
        struct RosterRow {
            kms::console::api::UserModel student;
            std::string classLabel;
        };
        std::vector<RosterRow> rows;
        std::vector<std::string> seen;
        auto classesRes = KmsApiClient::instance().fetchClasses();
        if (classesRes.isOk()) {
            for (const auto& c : classesRes.value()) {
                std::string label = c.courseCode + " (" + c.section + ")";
                auto stuRes = KmsApiClient::instance().getClassStudents(c.classId);
                if (!stuRes.isOk()) continue;
                for (const auto& st : stuRes.value()) {
                    if (std::find(seen.begin(), seen.end(), st.userId) != seen.end()) continue;
                    seen.push_back(st.userId);
                    rows.push_back(RosterRow{st, label});
                }
            }
        }
        std::string statStr = "Enrolled: " + std::to_string(rows.size()) + " Students";
        drawString(m_width - 220, 137, statStr, getColor(51, 65, 85));

        int tableY = 165;
        int tableH = 40 + (rows.empty() ? 1 : static_cast<int>(rows.size())) * 38;
        drawRect(20, tableY, m_width - 40, tableH, cWhite, cBorder);

        drawRect(20, tableY, m_width - 40, 38, getColor(241, 245, 249), cBorder);
        drawString(35, tableY + 24, "REGISTER / SEAT", getColor(71, 85, 105));
        drawString(225, tableY + 24, "STUDENT NAME", getColor(71, 85, 105));
        drawString(455, tableY + 24, "KARUNYA MAIL", getColor(71, 85, 105));
        drawString(700, tableY + 24, "CLASS / SECTION", getColor(71, 85, 105));

        int rowY = tableY + 38;
        if (rows.empty()) {
            drawString(35, rowY + 24, "No students enrolled in your classes yet.", cMuted);
        } else {
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto& st = rows[i].student;
                drawString(35, rowY + 24, st.registrationNumber.empty() ? "-" : st.registrationNumber, cDark);
                drawString(225, rowY + 24, st.fullName, cDark);
                drawString(455, rowY + 24, st.email, cMuted);
                drawString(700, rowY + 24, rows[i].classLabel, cMuted);
                drawString(m_width - 180, rowY + 24, st.isActive ? "Active" : "Disabled", st.isActive ? cGreen : getColor(220, 38, 38));
                rowY += 38;
            }
        }
    }

    void renderFacultyDashboard() {
        switch (m_activeFacultyTab) {
        case FacultyTab::LiveGrid: renderFacultyGridTab(); break;
        case FacultyTab::ClassSectionTiming: renderFacultySectionTimingTab(); break;
        case FacultyTab::StudentManagement: renderFacultyStudentsTab(); break;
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
        // Populate from the faculty's own class (server-scoped listing);
        // never show hardcoded defaults when real data is available.
        auto ownRes = KmsApiClient::instance().fetchClasses();
        if (ownRes.isOk() && !ownRes.value().empty()) {
            const auto& list = ownRes.value();
            size_t pick = 0;
            for (size_t i = 0; i < list.size(); ++i) {
                const std::string& e = list[i].assignedFacultyEmail;
                if (e.size() == m_authEmail.size()) {
                    bool same = true;
                    for (size_t k = 0; k < e.size(); ++k) {
                        char a = e[k], b = m_authEmail[k];
                        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
                        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
                        if (a != b) { same = false; break; }
                    }
                    if (same) { pick = i; break; }
                }
            }
            const auto& c = list[pick];
            m_activeCourseCode = c.courseCode;
            m_activeCourseName = c.courseName;
            m_activeSection = c.section;
            m_activeTiming = c.scheduleTiming;
            m_activeRoom = c.labRoom;
            m_activeFacultyName = c.assignedFacultyName;
            m_activeFacultyEmail = c.assignedFacultyEmail;
        }

        int cardW = m_width - 40;
        int cardH = 320;
        int cardX = 20;
        int cardY = 215;

        drawRect(cardX, cardY, cardW, cardH, getColor(255, 255, 255), getColor(226, 232, 240));
        drawString(cardX + 24, cardY + 40, "Active Course & Laboratory Session Configuration", getColor(15, 23, 42));
        drawString(cardX + 24, cardY + 80, "COURSE: " + m_activeCourseCode + " - " + m_activeCourseName, getColor(15, 23, 42));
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
            drawString(40, 200, "Assistance Request: Student Hand Raised in Session", getColor(15, 23, 42));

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
        drawString(cardX + 30, cardY + 80, "ACTIVE MODULE: " + m_activeCourseCode + " - " + m_activeCourseName, getColor(15, 23, 42));
        drawString(cardX + 30, cardY + 110, "FACULTY: " + m_activeFacultyName + " | ROOM: " + m_activeRoom, getColor(100, 116, 139));
        drawString(cardX + 30, cardY + 140, "SECURITY: App-Switch Blocked | Clipboard Protected | Network Enforced", getColor(220, 38, 38));

        // Hand Raise Button
        unsigned long btnC = m_studentHandRaised ? getColor(245, 158, 11) : getColor(37, 99, 235);
        drawRect(cardX + 30, cardY + 200, 300, 48, btnC);
        drawString(cardX + 45, cardY + 230, m_studentHandRaised ? "[!] Hand Raised (Instructor Notified)" : "Raise Hand for Assistance", getColor(255, 255, 255));
    }

    void renderFocusModal() {
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        const auto& st = m_stations[m_focusStationIndex];

        int modalW = 900;
        int modalH = 620;
        int modalX = (m_width - modalW) / 2;
        int modalY = (m_height - modalH) / 2;

        drawRect(modalX, modalY, modalW, modalH, getColor(255, 255, 255), getColor(37, 99, 235));
        drawString(modalX + 30, modalY + 35, "Interactive Workstation Inspection - " + st.hostname + " (" + st.ipAddress + ")", getColor(15, 23, 42));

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

        drawRect(modalX + 204, btnY, 160, 38, m_isRemoteControlActive ? getColor(217, 119, 6) : getColor(37, 99, 235));
        drawString(modalX + 230, btnY + 24, m_isRemoteControlActive ? "Release Takeover" : "Remote Takeover", getColor(255, 255, 255));

        drawRect(modalX + 374, btnY, 150, 38, getColor(13, 148, 136));
        drawString(modalX + 400, btnY + 24, "Send Message", getColor(255, 255, 255));

        drawRect(modalX + 534, btnY, 150, 38, getColor(79, 70, 229));
        drawString(modalX + 560, btnY + 24, "Launch URL", getColor(255, 255, 255));

        drawRect(modalX + 694, btnY, 150, 38, getColor(217, 119, 6));
        drawString(modalX + 720, btnY + 24, "Reboot Station", getColor(255, 255, 255));
    }

    static int keysymToVk(unsigned long ks) {
        // Map X11 KeySym to Win32 VK (server contract is 1..255 Win32 codes).
        if (ks >= XK_A && ks <= XK_Z) return 0x41 + static_cast<int>(ks - XK_A);
        if (ks >= XK_a && ks <= XK_z) return 0x41 + static_cast<int>(ks - XK_a);
        if (ks >= XK_0 && ks <= XK_9) return 0x30 + static_cast<int>(ks - XK_0);
        switch (ks) {
            case XK_Return: return 0x0D;
            case XK_Escape: return 0x1B;
            case XK_BackSpace: return 0x08;
            case XK_Tab: return 0x09;
            case XK_space: return 0x20;
            case XK_Shift_L: case XK_Shift_R: return 0x10;
            case XK_Control_L: case XK_Control_R: return 0x11;
            case XK_Alt_L: case XK_Alt_R: return 0x12;
            case XK_Caps_Lock: return 0x14;
            case XK_Delete: return 0x2E;
            case XK_Insert: return 0x2D;
            case XK_Home: return 0x24;
            case XK_End: return 0x23;
            case XK_Page_Up: return 0x21;
            case XK_Page_Down: return 0x22;
            case XK_Left: return 0x25;
            case XK_Up: return 0x26;
            case XK_Right: return 0x27;
            case XK_Down: return 0x28;
            case XK_F1: return 0x70; case XK_F2: return 0x71;
            case XK_F3: return 0x72; case XK_F4: return 0x73;
            case XK_F5: return 0x74; case XK_F6: return 0x75;
            case XK_F7: return 0x76; case XK_F8: return 0x77;
            case XK_F9: return 0x78; case XK_F10: return 0x79;
            case XK_F11: return 0x7A; case XK_F12: return 0x7B;
            default: break;
        }
        if (ks >= 32 && ks <= 126) {
            // Punctuation: upper-case to VK best effort.
            unsigned long up = ks;
            if (up >= 'a' && up <= 'z') up -= 32;
            return static_cast<int>(up);
        }
        return 0;
    }

    bool focusStreamRect(int& sx, int& sy, int& sw, int& sh) const {
        int modalW = 900;
        int modalH = 620;
        int modalX = (m_width - modalW) / 2;
        int modalY = (m_height - modalH) / 2;
        (void)modalX; (void)modalY;
        sx = modalX + 24;
        sy = modalY + 55;
        sw = modalW - 48;
        sh = modalH - 130;
        return sw > 0 && sh > 0;
    }

    bool normalizeToRemote(int x, int y, int& nx, int& ny) const {
        int sx = 0, sy = 0, sw = 0, sh = 0;
        if (!focusStreamRect(sx, sy, sw, sh)) return false;
        if (x < sx || x > sx + sw || y < sy || y > sy + sh) return false;
        nx = (x - sx) * 10000 / sw;
        ny = (y - sy) * 10000 / sh;
        nx = std::clamp(nx, 0, 10000);
        ny = std::clamp(ny, 0, 10000);
        return true;
    }

    void forwardTakeoverDown(int x, int y, const char* button) {
        if (!m_isRemoteControlActive || !m_focusModalActive) return;
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        auto& st = m_stations[m_focusStationIndex];
        if (st.isLocked || st.deviceId.empty() || !st.isOnline) return;
        int nx = 0, ny = 0;
        if (!normalizeToRemote(x, y, nx, ny)) return;
        auto& client = KmsApiClient::instance();
        (void)client.sendRemoteMouseMove(st.deviceId, nx, ny);
        if (client.sendRemoteMouseButton(st.deviceId, button, "down", nx, ny).isOk()) {
            std::string b(button ? button : "");
            if (b == "left") m_leftDown = true;
            else if (b == "right") m_rightDown = true;
            else if (b == "middle") m_middleDown = true;
        } else {
            m_isRemoteControlActive = false;
        }
    }

    void forwardTakeoverUp(int x, int y, const char* button) {
        if (!m_focusModalActive) return;
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        auto& st = m_stations[m_focusStationIndex];
        if (st.isLocked || st.deviceId.empty() || !st.isOnline) return;
        int nx = 0, ny = 0;
        if (!normalizeToRemote(x, y, nx, ny)) return;
        auto& client = KmsApiClient::instance();
        (void)client.sendRemoteMouseMove(st.deviceId, nx, ny);
        (void)client.sendRemoteMouseButton(st.deviceId, button, "up", nx, ny);
        std::string b(button ? button : "");
        if (b == "left") m_leftDown = false;
        else if (b == "right") m_rightDown = false;
        else if (b == "middle") m_middleDown = false;
    }

    void forwardTakeoverClick(int x, int y, const char* button) {
        forwardTakeoverDown(x, y, button);
        forwardTakeoverUp(x, y, button);
    }

    static const char* xButtonToName(unsigned int button) {
        if (button == 3) return "right";
        if (button == 2) return "middle";
        return "left";
    }

    void forwardTakeoverScroll(int x, int y, unsigned int button) {
        if (!m_isRemoteControlActive || !m_focusModalActive) return;
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        auto& st = m_stations[m_focusStationIndex];
        if (st.isLocked || st.deviceId.empty() || !st.isOnline) return;
        int nx = 0, ny = 0;
        if (!normalizeToRemote(x, y, nx, ny)) return;
        int dy = (button == 4) ? -120 : 120;
        if (button != 4 && button != 5) return;
        (void)KmsApiClient::instance().sendRemoteScroll(st.deviceId, 0, dy, nx, ny);
    }

    void handleMouseMove(int x, int y) {
        if (!m_isRemoteControlActive || !m_focusModalActive) return;
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        auto& st = m_stations[m_focusStationIndex];
        if (st.isLocked || st.deviceId.empty() || !st.isOnline) return;
        int nx = 0, ny = 0;
        if (!normalizeToRemote(x, y, nx, ny)) return;
        (void)KmsApiClient::instance().sendRemoteMouseMove(st.deviceId, nx, ny);
    }

    void handleMouseRelease(int x, int y, unsigned int button) {
        if (!m_isAuthenticated) return;
        if (m_focusModalActive && m_isRemoteControlActive) {
            int sx = 0, sy = 0, sw = 0, sh = 0;
            if (focusStreamRect(sx, sy, sw, sh)) {
                if (x >= sx && x <= sx + sw && y >= sy && y <= sy + sh) {
                    if (button == 4 || button == 5) return;
                    forwardTakeoverUp(x, y, xButtonToName(button));
                    return;
                }
            }
        }
    }

    void toggleTakeover() {
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return;
        auto& st = m_stations[m_focusStationIndex];
        bool enabling = !m_isRemoteControlActive;
        if (enabling) {
            if (st.deviceId.empty() || !st.isOnline) return;
            if (st.isLocked) return;
            auto probe = KmsApiClient::instance().sendRemoteMouseMove(st.deviceId, 5000, 5000);
            if (!probe.isOk()) {
                KmsApiClient::instance().recordEvent(
                    m_authEmail, m_userRole, "REMOTE_TAKEOVER_START", "FAILURE",
                    "Takeover blocked for " + st.hostname + ": " + probe.error(),
                    st.deviceId, st.ipAddress);
                return;
            }
        }
        m_isRemoteControlActive = enabling;
        if (!enabling) { m_leftDown = false; m_rightDown = false; m_middleDown = false; }
        KmsApiClient::instance().recordEvent(
            m_authEmail, m_userRole,
            m_isRemoteControlActive ? "REMOTE_TAKEOVER_START" : "REMOTE_TAKEOVER_END", "SUCCESS",
            (m_isRemoteControlActive ? "Remote control session initiated for " : "Remote control released for ") + st.hostname,
            st.deviceId, st.ipAddress);
    }

    // Returns true when the key was consumed by takeover forwarding.
    bool handleTakeoverKey(XKeyEvent& xkey) {
        if (!m_isAuthenticated || !m_isRemoteControlActive || !m_focusModalActive) return false;
        if (m_focusStationIndex < 0 || m_focusStationIndex >= static_cast<int>(m_stations.size())) return false;
        auto& st = m_stations[m_focusStationIndex];
        if (st.isLocked || st.deviceId.empty()) return false;
        KeySym ks = 0;
        char buf[8] = {};
        XLookupString(&xkey, buf, sizeof(buf) - 1, &ks, nullptr);
        int vk = keysymToVk(static_cast<unsigned long>(ks));
        if (vk <= 0 || vk > 255) return true; // Swallow unmapped keys during takeover.
        (void)KmsApiClient::instance().sendRemoteKey(st.deviceId, vk, "down");
        (void)KmsApiClient::instance().sendRemoteKey(st.deviceId, vk, "up");
        return true;
    }

    void handleMouseClick(int x, int y, unsigned int button = 1) {
        if (!m_isAuthenticated) {
            int cardW = 460;
            int cardH = 340;
            int cardX = (m_width - cardW) / 2;
            int cardY = (m_height - cardH) / 2 + 10;

            // Email focus
            if (x >= cardX + 35 && x <= cardX + cardW - 35 && y >= cardY + 110 && y <= cardY + 142) {
                m_loginFocusField = 1;
                render();
                return;
            }
            // Password focus
            if (x >= cardX + 35 && x <= cardX + cardW - 35 && y >= cardY + 175 && y <= cardY + 207) {
                m_loginFocusField = 2;
                render();
                return;
            }
            // Sign In Button
            if (x >= cardX + 35 && x <= cardX + cardW - 35 && y >= cardY + 225 && y <= cardY + 263) {
                performLogin();
                render();
                return;
            }
            return;
        }

        // Logout
        if (x >= m_width - 120 && x <= m_width - 20 && y >= 10 && y <= 44) {
            performLogout();
            render();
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
                m_isRemoteControlActive = false;
                m_leftDown = false; m_rightDown = false; m_middleDown = false;
                kms::console::api::FrameRefreshManager::instance().clearFocusedDevice();
                render();
                return;
            }

            int btnY = modalY + modalH - 58;
            // Interactive Takeover: clicks inside the screen stream are forwarded
            // to the agent (normalized 0..10000), never applied locally.
            if (m_isRemoteControlActive) {
                int nsx = modalX + 24, nsy = modalY + 55, nsw = modalW - 48, nsh = modalH - 130;
                if (x >= nsx && x <= nsx + nsw && y >= nsy && y <= nsy + nsh) {
                    if (button == 4 || button == 5) {
                        int nx = 0, ny = 0;
                        if (normalizeToRemote(x, y, nx, ny) &&
                            m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                            auto& fwd = m_stations[m_focusStationIndex];
                            if (!fwd.isLocked && !fwd.deviceId.empty() && fwd.isOnline) {
                                int dy = (button == 4) ? -120 : 120;
                                (void)KmsApiClient::instance().sendRemoteScroll(fwd.deviceId, 0, dy, nx, ny);
                            }
                        }
                        render();
                        return;
                    }
                    forwardTakeoverDown(x, y, xButtonToName(button));
                    render();
                    return;
                }
            }
            if (m_focusStationIndex >= 0 && m_focusStationIndex < static_cast<int>(m_stations.size())) {
                auto& st = m_stations[m_focusStationIndex];

                // Lock/Unlock button
                if (x >= modalX + 24 && x <= modalX + 194 && y >= btnY && y <= btnY + 38) {
                    auto res = st.isLocked ? KmsApiClient::instance().unlockDevice(st.deviceId)
                                           : KmsApiClient::instance().lockDevice(st.deviceId);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, st.isLocked ? "UNLOCK_STATION" : "LOCK_STATION", statusStr,
                        res.isOk() ? ("Station state toggled from modal: " + st.hostname) : ("Lock toggle failed: " + res.error()),
                        st.deviceId, st.ipAddress
                    );
                    refreshData();
                    render();
                    return;
                }
                // Remote Takeover button
                if (x >= modalX + 204 && x <= modalX + 364 && y >= btnY && y <= btnY + 38) {
                    toggleTakeover();
                    render();
                    return;
                }
                // Send Message button
                if (x >= modalX + 374 && x <= modalX + 524 && y >= btnY && y <= btnY + 38) {
                    auto res = KmsApiClient::instance().remoteSendMessage("Classroom announcement", st.deviceId);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "MESSAGE_SENT", statusStr,
                        res.isOk() ? ("Direct message sent to workstation " + st.hostname) : ("Message send failed: " + res.error()),
                        st.deviceId, st.ipAddress
                    );
                    render();
                    return;
                }
                // Launch URL button
                if (x >= modalX + 534 && x <= modalX + 684 && y >= btnY && y <= btnY + 38) {
                    auto res = KmsApiClient::instance().remoteOpenUrl("https://kms.edu", st.deviceId);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "URL_PUSHED", statusStr,
                        res.isOk() ? ("URL pushed to workstation " + st.hostname) : ("URL push failed: " + res.error()),
                        st.deviceId, st.ipAddress
                    );
                    render();
                    return;
                }
                // Reboot button
                if (x >= modalX + 694 && x <= modalX + 844 && y >= btnY && y <= btnY + 38) {
                    auto res = KmsApiClient::instance().remotePowerAction("reboot", st.deviceId);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "REBOOT_COMMAND", statusStr,
                        res.isOk() ? ("Reboot signal transmitted to " + st.hostname) : ("Reboot failed: " + res.error()),
                        st.deviceId, st.ipAddress
                    );
                    render();
                    return;
                }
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
                    render();
                    return;
                }
            } else if (m_userRole == kms::core::UserRole::Faculty) {
                int tabW = 175;
                int tabIdx = (x - 20) / tabW;
                if (tabIdx >= 0 && tabIdx <= 5) {
                    m_activeFacultyTab = static_cast<FacultyTab>(tabIdx);
                    render();
                    return;
                }
            } else {
                int tabW = 195;
                int tabIdx = (x - 20) / tabW;
                if (tabIdx >= 0 && tabIdx <= 3) {
                    m_activeStudentTab = static_cast<StudentTab>(tabIdx);
                    render();
                    return;
                }
            }
        }

        // Faculty Tab Handlers
        if (m_userRole == kms::core::UserRole::Faculty) {
            if (m_activeFacultyTab == FacultyTab::LiveGrid) {
                // Toolbar Lock All
                if (x >= 20 && x <= 150 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remoteLockAll();
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    std::string detailsStr = res.isOk() ? "All lab workstations locked by instructor" : ("Lock All failed: " + res.error());
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "LOCK_ALL", statusStr, detailsStr, "", ""
                    );
                    refreshData();
                    render();
                    return;
                }
                // Toolbar Unlock All
                if (x >= 160 && x <= 290 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remoteUnlockAll();
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    std::string detailsStr = res.isOk() ? "All lab workstations unlocked by instructor" : ("Unlock All failed: " + res.error());
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "UNLOCK_ALL", statusStr, detailsStr, "", ""
                    );
                    refreshData();
                    render();
                    return;
                }
                // Broadcast
                if (x >= 300 && x <= 430 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remoteSendMessage("Classroom announcement broadcasted", "all");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "BROADCAST_START", statusStr,
                        res.isOk() ? "Instructor screen broadcast initiated" : ("Broadcast failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                // Enforce Rules
                if (x >= 440 && x <= 580 && y >= 112 && y <= 146) {
                    kms::console::api::PolicyModel policy;
                    policy.lockScreens = true;
                    policy.blockUsb = true;
                    policy.restrictInternet = true;
                    auto res = KmsApiClient::instance().remoteEnforceRules(policy);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "POLICY_ENFORCE", statusStr, res.isOk() ? "Lab security rules pushed to all workstations" : ("Enforce rules failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                // Announcement
                if (x >= 590 && x <= 730 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remoteSendMessage("Classroom announcement broadcasted");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "ANNOUNCEMENT_PUSHED", statusStr, res.isOk() ? "Classroom announcement broadcasted" : ("Announcement failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                // Remote URL
                if (x >= 740 && x <= 870 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remoteOpenUrl("https://kms.edu");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "URL_PUSHED", statusStr, res.isOk() ? "Course URL sent to all workstations" : ("URL push failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                // Reboot Lab
                if (x >= 880 && x <= 1010 && y >= 112 && y <= 146) {
                    auto res = KmsApiClient::instance().remotePowerAction("reboot");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "REBOOT_ALL", statusStr, res.isOk() ? "Lab reboot signal sent to all workstations" : ("Reboot lab failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }

                // Station Cards
                for (size_t i = 0; i < m_stations.size(); ++i) {
                    auto& card = m_stations[i];
                    if (x >= card.btnFocusX && x <= card.btnFocusX + card.btnFocusW && y >= card.btnFocusY && y <= card.btnFocusY + card.btnFocusH) {
                        m_focusStationIndex = static_cast<int>(i);
                        m_focusModalActive = true;
                        kms::console::api::FrameRefreshManager::instance().setFocusedDevice(card.deviceId);
                        render();
                        return;
                    }
                    if (x >= card.btnLockX && x <= card.btnLockX + card.btnLockW && y >= card.btnLockY && y <= card.btnLockY + card.btnLockH) {
                        auto res = card.isLocked ? KmsApiClient::instance().unlockDevice(card.deviceId) : KmsApiClient::instance().lockDevice(card.deviceId);
                        std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                        std::string detailsStr = res.isOk() ? ("Toggled lock state for " + card.hostname) : ("Lock toggle failed: " + res.error());
                        (void)KmsApiClient::instance().recordEvent(
                            m_authEmail, m_userRole, card.isLocked ? "UNLOCK_STATION" : "LOCK_STATION", statusStr,
                            detailsStr, card.deviceId, card.ipAddress
                        );
                        refreshData();
                        render();
                        return;
                    }

                    if (x >= card.btnMsgX && x <= card.btnMsgX + card.btnMsgW && y >= card.btnMsgY && y <= card.btnMsgY + card.btnMsgH) {
                        m_focusStationIndex = static_cast<int>(i);
                        m_focusModalActive = true;
                        kms::console::api::FrameRefreshManager::instance().setFocusedDevice(card.deviceId);
                        render();
                        return;
                    }
                    if (x >= card.x && x <= card.x + card.w && y >= card.y && y <= card.y + card.h) {
                        m_focusStationIndex = static_cast<int>(i);
                        m_focusModalActive = true;
                        kms::console::api::FrameRefreshManager::instance().setFocusedDevice(card.deviceId);
                        render();
                        return;
                    }
                }
            } else if (m_activeFacultyTab == FacultyTab::ClassSectionTiming) {
                int cardX = 20;
                int cardY = 215;
                // Launch Live Lab Session
                if (x >= cardX + 260 && x <= cardX + 500 && y >= cardY + 220 && y <= cardY + 258) {
                    auto clsRes = KmsApiClient::instance().fetchClasses();
                    std::string launchStatus = "FAILURE";
                    std::string launchDetails = "No class available for session start";
                    if (clsRes.isOk() && !clsRes.value().empty()) {
                        const auto& list = clsRes.value();
                        size_t pick = 0;
                        for (size_t i = 0; i < list.size(); ++i) {
                            const std::string& e = list[i].assignedFacultyEmail;
                            if (e.size() == m_authEmail.size()) {
                                bool same = true;
                                for (size_t k = 0; k < e.size(); ++k) {
                                    char a = e[k], b = m_authEmail[k];
                                    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
                                    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
                                    if (a != b) { same = false; break; }
                                }
                                if (same) { pick = i; break; }
                            }
                        }
                        const auto& c = list[pick];
                        auto startRes = KmsApiClient::instance().startSession(c.classId, c.courseCode + " - " + c.section + " Lab Session");
                        if (startRes.isOk()) {
                            launchStatus = "SUCCESS";
                            launchDetails = "Live lab session launched: " + c.courseCode;
                        } else {
                            launchDetails = "Session start failed: " + startRes.error();
                        }
                    }
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "SESSION_LAUNCHED", launchStatus, launchDetails, "", ""
                    );
                    render();
                    return;
                }
            } else if (m_activeFacultyTab == FacultyTab::RemoteControls) {
                if (x >= 20 && x <= 200 && y >= 170 && y <= 218) { // Lock All
                    auto res = KmsApiClient::instance().remoteLockAll();
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "LOCK_ALL", statusStr, res.isOk() ? "All lab workstations locked" : ("Lock All failed: " + res.error()), "", ""
                    );
                    refreshData();
                    render();
                    return;
                }
                if (x >= 215 && x <= 395 && y >= 170 && y <= 218) { // Unlock All
                    auto res = KmsApiClient::instance().remoteUnlockAll();
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "UNLOCK_ALL", statusStr, res.isOk() ? "All lab workstations unlocked" : ("Unlock All failed: " + res.error()), "", ""
                    );
                    refreshData();
                    render();
                    return;
                }
                if (x >= 410 && x <= 610 && y >= 170 && y <= 218) { // Enforce Rules
                    kms::console::api::PolicyModel policy;
                    policy.lockScreens = true;
                    policy.blockUsb = true;
                    policy.restrictInternet = true;
                    auto res = KmsApiClient::instance().remoteEnforceRules(policy);
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "POLICY_ENFORCE", statusStr, res.isOk() ? "Lab security rules pushed to all workstations" : ("Enforce rules failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                if (x >= 20 && x <= 200 && y >= 235 && y <= 283) { // Push Announcement
                    auto res = KmsApiClient::instance().remoteSendMessage("Classroom announcement broadcasted");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "ANNOUNCEMENT_PUSHED", statusStr, res.isOk() ? "Classroom announcement broadcasted" : ("Announcement failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                if (x >= 215 && x <= 395 && y >= 235 && y <= 283) { // Remote URL
                    auto res = KmsApiClient::instance().remoteOpenUrl("https://kms.edu");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "URL_PUSHED", statusStr, res.isOk() ? "Course URL sent to all workstations" : ("URL push failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
                if (x >= 410 && x <= 610 && y >= 235 && y <= 283) { // Reboot Entire Lab
                    auto res = KmsApiClient::instance().remotePowerAction("reboot");
                    std::string statusStr = res.isOk() ? "SUCCESS" : "FAILURE";
                    (void)KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "REBOOT_ALL", statusStr, res.isOk() ? "Lab reboot signal sent to all workstations" : ("Reboot lab failed: " + res.error()), "", ""
                    );
                    render();
                    return;
                }
            } else if (m_activeFacultyTab == FacultyTab::HandRaises) {
                // Resolve Hand
                if (m_studentHandRaised && x >= m_width - 180 && x <= m_width - 40 && y >= 178 && y <= 214) {
                    m_studentHandRaised = false;
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, "HAND_RESOLVED", "SUCCESS", "Student assistance request resolved", "", ""
                    );
                    refreshData();
                    render();
                    return;
                }
            }
        }

        // Student Active Session
        if (m_userRole == kms::core::UserRole::Student && m_activeStudentTab == StudentTab::ActiveSession) {
            int cardW = 700;
            int cardX = (m_width - cardW) / 2;
            int cardY = 130;
            if (x >= cardX + 30 && x <= cardX + 330 && y >= cardY + 200 && y <= cardY + 248) {
                bool target = !m_studentHandRaised;
                auto res = KmsApiClient::instance().setStudentHandRaised(target);
                if (!res.isOk()) {
                    KMS_LOG_WARN("Hand-raise update failed: " + res.error());
                } else {
                    m_studentHandRaised = target;
                    KmsApiClient::instance().recordEvent(
                        m_authEmail, m_userRole, target ? "HAND_RAISED" : "HAND_LOWERED", "SUCCESS",
                        target ? "Assistance requested by student" : "Assistance request withdrawn by student", "", ""
                    );
                }
                refreshData();
                render();
                return;
            }
        }

        // Admin Tab Actions
        if (m_userRole == kms::core::UserRole::Admin) {
            if (m_activeAdminTab == AdminTab::FacultyData) {
                auto facultiesRes = KmsApiClient::instance().getUsersByRole(kms::core::UserRole::Faculty);
                if (facultiesRes.isOk()) {
                    const auto& faculties = facultiesRes.value();
                    int tableY = 165;
                    int rowY = tableY + 38;
                    for (size_t i = 0; i < faculties.size(); ++i) {
                        // Delete button
                        if (x >= m_width - 105 && x <= m_width - 25 && y >= rowY + 6 && y <= rowY + 32) {
                            (void)KmsApiClient::instance().deleteUser(faculties[i].userId);
                            refreshData();
                            render();
                            return;
                        }
                        rowY += 38;
                    }
                }
            } else if (m_activeAdminTab == AdminTab::StudentData) {
                auto studentsRes = KmsApiClient::instance().getUsersByRole(kms::core::UserRole::Student);
                if (studentsRes.isOk()) {
                    const auto& students = studentsRes.value();
                    int tableY = 165;
                    int rowY = tableY + 38;
                    for (size_t i = 0; i < students.size(); ++i) {
                        if (x >= m_width - 105 && x <= m_width - 25 && y >= rowY + 6 && y <= rowY + 32) {
                            (void)KmsApiClient::instance().deleteUser(students[i].userId);
                            refreshData();
                            render();
                            return;
                        }
                        rowY += 38;
                    }
                }
            } else if (m_activeAdminTab == AdminTab::Classes) {
                auto classesRes = KmsApiClient::instance().getAllClasses();
                if (classesRes.isOk()) {
                    const auto& classes = classesRes.value();
                    int tableY = 165;
                    int rowY = tableY + 38;
                    for (size_t i = 0; i < classes.size(); ++i) {
                        if (y >= rowY + 8 && y <= rowY + 34) {
                            if (x >= m_width - 255 && x <= m_width - 190) { // Roster
                                auto rosterRes = KmsApiClient::instance().getClassStudents(classes[i].classId);
                                KMS_LOG_INFO("Class " + classes[i].courseCode + " enrolled count: " + std::to_string(rosterRes.valueOr({}).size()));
                                refreshData();
                                render();
                                return;
                            }
                            if (x >= m_width - 105 && x <= m_width - 25) { // Delete
                                (void)KmsApiClient::instance().deleteClass(classes[i].classId);
                                refreshData();
                                render();
                                return;
                            }
                        }
                        rowY += 42;
                    }
                }
            } else if (m_activeAdminTab == AdminTab::DeviceRegistry) {
                // Refresh Status button
                if (x >= 190 && x <= 340 && y >= 205 && y <= 239) {
                    refreshData();
                    render();
                    return;
                }
                const size_t pageSize = 10;
                size_t totalCount = m_stations.size();
                size_t totalPages = (totalCount + pageSize - 1) / pageSize;
                if (totalPages == 0) totalPages = 1;
                if (m_devicePageIndex >= static_cast<int>(totalPages)) m_devicePageIndex = static_cast<int>(totalPages) - 1;
                if (m_devicePageIndex < 0) m_devicePageIndex = 0;
                size_t startIdx = static_cast<size_t>(m_devicePageIndex) * pageSize;
                size_t endIdx = (std::min)(startIdx + pageSize, totalCount);
                size_t visibleCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0;
                int tableY = 250;
                int rowY = tableY + 38;
                for (size_t i = 0; i < visibleCount; ++i) {
                    size_t idx = startIdx + i;
                    if (x >= m_width - 105 && x <= m_width - 25 && y >= rowY + 6 && y <= rowY + 32) {
                        (void)KmsApiClient::instance().deleteDevice(m_stations[idx].deviceId);
                        refreshData();
                        render();
                        return;
                    }
                    rowY += 38;
                }
                if (totalPages > 1) {
                    int tableH = 40 + (visibleCount == 0 ? 1 : static_cast<int>(visibleCount)) * 38;
                    int pageBarY = tableY + tableH + 12;
                    if (y >= pageBarY && y <= pageBarY + 32) {
                        if (x >= 20 && x <= 130 && m_devicePageIndex > 0) {
                            m_devicePageIndex--;
                            render();
                            return;
                        }
                        if (x >= 330 && x <= 440 && m_devicePageIndex + 1 < static_cast<int>(totalPages)) {
                            m_devicePageIndex++;
                            render();
                            return;
                        }
                    }
                }
            }
        }
    }
};

int LinuxNativeApp::run(uint16_t httpPort) {
    LinuxX11App app(httpPort);
    return app.execute();
}

void LinuxNativeApp::stop() {
    LinuxX11App::requestStop();
}

} // namespace kms::server::gui

#else

namespace kms::console::gui {

int LinuxNativeApp::run(uint16_t /*httpPort*/) {
    return 0;
}

void LinuxNativeApp::stop() {}

} // namespace kms::server::gui

#endif
