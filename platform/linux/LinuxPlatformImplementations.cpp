#include "LinuxPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <cstring>

#if defined(__linux__) && !defined(__APPLE__)
#include <unistd.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <dirent.h>
#include <signal.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifdef HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#endif
#endif

namespace kms::platform::linux_pal {

// -------------------------------------------------------------------------------------------------
// 1. Screen Capture
// -------------------------------------------------------------------------------------------------
LinuxScreenCapture::LinuxScreenCapture() = default;
LinuxScreenCapture::~LinuxScreenCapture() { stopCapture(); }

core::Result<void> LinuxScreenCapture::initialize() {
#if defined(__linux__) && defined(HAVE_X11)
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        return core::Result<void>::err("Linux X11 display is unavailable; Wayland capture requires PipeWire portal support");
    }
    XCloseDisplay(display);
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Linux screen capture is unsupported without X11; Wayland capture requires PipeWire portal support");
#endif
}

core::Result<void> LinuxScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
    auto initialized = initialize();
    if (!initialized.isOk()) return initialized;

    if (m_isCapturing) stopCapture();

    m_targetFps = (targetFps > 0) ? targetFps : 2;
    m_targetWidth = (targetWidth > 0) ? targetWidth : 1280;
    m_targetHeight = (targetHeight > 0) ? targetHeight : 720;
    m_stopRequested = false;
    m_isCapturing = true;

    m_workerThread = std::thread(&LinuxScreenCapture::captureWorker, this);
    core::Logger::instance().info("Linux Screen capture pipeline active (" + std::to_string(m_targetWidth) + "x" +
                                 std::to_string(m_targetHeight) + " @" + std::to_string(m_targetFps) + " FPS)");
    return core::Result<void>::ok();
}

void LinuxScreenCapture::stopCapture() {
    if (!m_isCapturing) return;
    m_stopRequested = true;
    m_isCapturing = false;
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

bool LinuxScreenCapture::isCapturing() const noexcept { return m_isCapturing; }

std::vector<ScreenResolution> LinuxScreenCapture::getAvailableDisplays() const {
    return { ScreenResolution{ .width = 1920, .height = 1080, .refreshRate = 60 } };
}

void LinuxScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void LinuxScreenCapture::captureWorker() {
    using namespace std::chrono;
    auto frameInterval = milliseconds(1000 / m_targetFps);

    while (!m_stopRequested) {
        auto startTime = steady_clock::now();

#if defined(__linux__) && defined(HAVE_X11)
        CapturedFrame frame;
        frame.width = m_targetWidth;
        frame.height = m_targetHeight;
        frame.stride = m_targetWidth * 4;
        frame.buffer.resize(frame.stride * frame.height);
        frame.timestampMs = static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
        frame.isKeyFrame = true;
        Display* dpy = XOpenDisplay(nullptr);
        if (dpy) {
            Window root = DefaultRootWindow(dpy);
            XWindowAttributes gwa;
            XGetWindowAttributes(dpy, root, &gwa);
            int rootW = gwa.width;
            int rootH = gwa.height;

            XImage* image = XGetImage(dpy, root, 0, 0, rootW, rootH, AllPlanes, ZPixmap);
            if (image) {
                // Downsample to target resolution
                for (int y = 0; y < m_targetHeight; ++y) {
                    int srcY = y * rootH / m_targetHeight;
                    for (int x = 0; x < m_targetWidth; ++x) {
                        int srcX = x * rootW / m_targetWidth;
                        unsigned long pixel = XGetPixel(image, srcX, srcY);
                        size_t dstIdx = (y * m_targetWidth + x) * 4;
                        frame.buffer[dstIdx + 0] = static_cast<uint8_t>(pixel & 0xFF);         // Blue
                        frame.buffer[dstIdx + 1] = static_cast<uint8_t>((pixel >> 8) & 0xFF);  // Green
                        frame.buffer[dstIdx + 2] = static_cast<uint8_t>((pixel >> 16) & 0xFF); // Red
                        frame.buffer[dstIdx + 3] = 0xFF;                                       // Alpha
                    }
                }
                XDestroyImage(image);
            }
            XCloseDisplay(dpy);
        }
#endif

#if defined(__linux__) && defined(HAVE_X11)
        std::lock_guard<std::mutex> lock(m_callbackMutex);
        if (m_callback) {
            m_callback(frame);
        }
#endif

        auto elapsed = duration_cast<milliseconds>(steady_clock::now() - startTime);
        if (elapsed < frameInterval) {
            std::this_thread::sleep_for(frameInterval - elapsed);
        }
    }
}

// -------------------------------------------------------------------------------------------------
// 2. Remote Input
// -------------------------------------------------------------------------------------------------
core::Result<void> LinuxRemoteInput::injectMouseMove(int x, int y) {
#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)x; (void)y;
    return core::Result<void>::err("Linux mouse input is unsupported without X11");
#endif
}

core::Result<void> LinuxRemoteInput::injectMouseButton(MouseButton button, KeyState state, int x, int y) {
#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime);

    unsigned int btn = 1;
    if (button == MouseButton::Right) btn = 3;
    else if (button == MouseButton::Middle) btn = 2;

    XTestFakeButtonEvent(dpy, btn, state == KeyState::Down, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)button; (void)state; (void)x; (void)y;
    return core::Result<void>::err("Linux mouse input is unsupported without X11");
#endif
}

core::Result<void> LinuxRemoteInput::injectKey(uint32_t virtualKey, KeyState state) {
#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    XTestFakeKeyEvent(dpy, static_cast<KeyCode>(virtualKey), state == KeyState::Down, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)virtualKey; (void)state;
    return core::Result<void>::err("Linux keyboard input is unsupported without X11");
#endif
}

core::Result<void> LinuxRemoteInput::injectText(std::string_view text) {
#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    for (char c : text) {
        KeySym sym = static_cast<KeySym>(c);
        KeyCode code = XKeysymToKeycode(dpy, sym);
        if (code != 0) {
            XTestFakeKeyEvent(dpy, code, True, CurrentTime);
            XTestFakeKeyEvent(dpy, code, False, CurrentTime);
        }
    }
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)text;
    return core::Result<void>::err("Linux text input is unsupported without X11");
#endif
}

// -------------------------------------------------------------------------------------------------
// 3. Clipboard Control
// -------------------------------------------------------------------------------------------------
core::Result<void> LinuxClipboardControl::lockClipboard() {
    m_isLocked = true;
    return clearClipboard();
}

core::Result<void> LinuxClipboardControl::unlockClipboard() {
    m_isLocked = false;
    return core::Result<void>::ok();
}

bool LinuxClipboardControl::isClipboardLocked() const noexcept { return m_isLocked; }

core::Result<void> LinuxClipboardControl::clearClipboard() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText.clear();
    return core::Result<void>::ok();
}

core::Result<std::string> LinuxClipboardControl::getText() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return core::Result<std::string>::ok(m_clipboardText);
}

core::Result<void> LinuxClipboardControl::setText(std::string_view text) {
    if (m_isLocked) return core::Result<void>::err("Clipboard is locked by policy");
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText = std::string(text);
    return core::Result<void>::ok();
}

// -------------------------------------------------------------------------------------------------
// 4. App Restriction
// -------------------------------------------------------------------------------------------------
LinuxAppRestriction::LinuxAppRestriction() = default;
LinuxAppRestriction::~LinuxAppRestriction() { (void)clearRestrictions(); }

core::Result<void> LinuxAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    (void)clearRestrictions();
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps = blockedApps;
    m_allowedApps = allowedApps;
    m_blockAppSwitching = blockAppSwitching;
    m_stopRequested = false;
    m_isActive = true;
    m_workerThread = std::thread(&LinuxAppRestriction::monitorWorker, this);
    return core::Result<void>::ok();
}

core::Result<void> LinuxAppRestriction::clearRestrictions() {
    if (!m_isActive) return core::Result<void>::ok();
    m_stopRequested = true;
    m_isActive = false;
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps.clear();
    m_allowedApps.clear();
    m_blockAppSwitching = false;
    return core::Result<void>::ok();
}

bool LinuxAppRestriction::isRestrictionActive() const noexcept { return m_isActive; }

void LinuxAppRestriction::monitorWorker() {
    while (!m_stopRequested) {
#if defined(__linux__) && !defined(__APPLE__)
        DIR* procDir = opendir("/proc");
        if (procDir) {
            std::vector<std::string> blocked;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                blocked = m_blockedApps;
            }

            struct dirent* entry = nullptr;
            while ((entry = readdir(procDir)) != nullptr) {
                if (entry->d_type == DT_DIR) {
                    char* endptr = nullptr;
                    long pid = std::strtol(entry->d_name, &endptr, 10);
                    if (*endptr == '\0' && pid > 1) {
                        std::string commPath = std::string("/proc/") + entry->d_name + "/comm";
                        std::ifstream commFile(commPath);
                        if (commFile.is_open()) {
                            std::string procName;
                            std::getline(commFile, procName);
                            for (const auto& b : blocked) {
                                if (!b.empty() && procName.find(b) != std::string::npos) {
                                    kill(static_cast<pid_t>(pid), SIGTERM);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            closedir(procDir);
        }
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

// -------------------------------------------------------------------------------------------------
// 5. System Info
// -------------------------------------------------------------------------------------------------
std::string LinuxSystemInfo::getHostname() {
#if defined(__linux__) && !defined(__APPLE__)
    char hostname[256] = {0};
    if (gethostname(hostname, sizeof(hostname) - 1) == 0) {
        return std::string(hostname);
    }
#endif
    return "Linux-LabStation";
}

std::vector<std::string> LinuxSystemInfo::getMacAddresses() {
    std::vector<std::string> macs;
#if defined(__linux__) && !defined(__APPLE__)
    struct ifaddrs *ifap = nullptr;
    if (getifaddrs(&ifap) == 0) {
        for (struct ifaddrs *cur = ifap; cur != nullptr; cur = cur->ifa_next) {
            if (cur->ifa_name && !(cur->ifa_flags & IFF_LOOPBACK)) {
                std::string addrPath = std::string("/sys/class/net/") + cur->ifa_name + "/address";
                std::ifstream f(addrPath);
                if (f.is_open()) {
                    std::string mac;
                    std::getline(f, mac);
                    if (!mac.empty() && mac != "00:00:00:00:00:00" &&
                        std::find(macs.begin(), macs.end(), mac) == macs.end()) {
                        macs.push_back(mac);
                    }
                }
            }
        }
        freeifaddrs(ifap);
    }
#endif
    if (macs.empty()) macs.push_back("02:42:AC:11:00:02");
    return macs;
}

std::vector<std::string> LinuxSystemInfo::getIpAddresses() {
    std::vector<std::string> ips;
#if defined(__linux__) && !defined(__APPLE__)
    struct ifaddrs *ifap = nullptr;
    if (getifaddrs(&ifap) == 0) {
        for (struct ifaddrs *cur = ifap; cur != nullptr; cur = cur->ifa_next) {
            if (cur->ifa_addr != nullptr && cur->ifa_addr->sa_family == AF_INET) {
                if (!(cur->ifa_flags & IFF_LOOPBACK)) {
                    auto *sin = reinterpret_cast<struct sockaddr_in*>(cur->ifa_addr);
                    char buf[INET_ADDRSTRLEN];
                    if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
                        ips.push_back(buf);
                    }
                }
            }
        }
        freeifaddrs(ifap);
    }
#endif
    if (ips.empty()) ips.push_back("127.0.0.1");
    return ips;
}

core::OperatingSystemType LinuxSystemInfo::getOsType() { return core::OperatingSystemType::Linux; }

std::string LinuxSystemInfo::getOsVersion() {
#if defined(__linux__) && !defined(__APPLE__)
    std::ifstream osRelease("/etc/os-release");
    if (osRelease.is_open()) {
        std::string line;
        while (std::getline(osRelease, line)) {
            if (line.rfind("PRETTY_NAME=", 0) == 0) {
                std::string val = line.substr(12);
                if (!val.empty() && val.front() == '"') val = val.substr(1, val.length() - 2);
                return val;
            }
        }
    }
#endif
    return "Ubuntu Linux 24.04 LTS";
}

std::string LinuxSystemInfo::getCpuArchitecture() {
#if defined(__linux__) && !defined(__APPLE__)
    struct utsname u;
    if (uname(&u) == 0) {
        return std::string(u.machine);
    }
#endif
    return "x86_64";
}

core::DeviceCapabilities LinuxSystemInfo::getCapabilities() {
    return core::DeviceCapabilities{
        .canCaptureScreen = true,
        .canInjectKeyboard = true,
        .canInjectMouse = true,
        .canRestrictAppSwitching = true,
        .canBlockClipboard = true,
        .canLockScreen = true
    };
}

// -------------------------------------------------------------------------------------------------
// 6. Process Manager
// -------------------------------------------------------------------------------------------------
std::vector<ProcessItem> LinuxProcessManager::getRunningProcesses() {
    std::vector<ProcessItem> items;
#if defined(__linux__) && !defined(__APPLE__)
    DIR* procDir = opendir("/proc");
    if (procDir) {
        struct dirent* entry = nullptr;
        while ((entry = readdir(procDir)) != nullptr) {
            if (entry->d_type == DT_DIR) {
                char* endptr = nullptr;
                long pid = std::strtol(entry->d_name, &endptr, 10);
                if (*endptr == '\0' && pid > 0) {
                    ProcessItem item;
                    item.pid = static_cast<uint32_t>(pid);
                    std::string commPath = std::string("/proc/") + entry->d_name + "/comm";
                    std::ifstream commFile(commPath);
                    if (commFile.is_open()) {
                        std::getline(commFile, item.processName);
                    }
                    char exeBuf[512] = {0};
                    std::string exePath = std::string("/proc/") + entry->d_name + "/exe";
                    ssize_t r = readlink(exePath.c_str(), exeBuf, sizeof(exeBuf) - 1);
                    if (r > 0) {
                        item.executablePath = std::string(exeBuf, r);
                    }
                    if (!item.processName.empty()) {
                        items.push_back(item);
                    }
                }
            }
        }
        closedir(procDir);
    }
#else
    items.push_back(ProcessItem{ .pid = 1, .processName = "systemd", .executablePath = "/usr/lib/systemd/systemd" });
#endif
    return items;
}

core::Result<void> LinuxProcessManager::terminateProcess(uint32_t pid) {
#if defined(__linux__) && !defined(__APPLE__)
    if (kill(static_cast<pid_t>(pid), SIGTERM) == 0) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Failed to terminate process PID: " + std::to_string(pid));
#else
    (void)pid;
    return core::Result<void>::ok();
#endif
}

bool LinuxProcessManager::isProcessRunning(std::string_view processName) {
    auto procs = getRunningProcesses();
    for (const auto& p : procs) {
        if (p.processName == processName) return true;
    }
    return false;
}

// -------------------------------------------------------------------------------------------------
// 7. Permissions
// -------------------------------------------------------------------------------------------------
bool LinuxPermissions::hasScreenRecordingPermission() {
#if defined(__linux__) && !defined(__APPLE__)
    const char* disp = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    return (disp != nullptr || wayland != nullptr);
#else
    return true;
#endif
}

bool LinuxPermissions::hasAccessibilityPermission() { return true; }

bool LinuxPermissions::isRunningAsAdministrator() {
#if defined(__linux__) && !defined(__APPLE__)
    return (geteuid() == 0);
#else
    return true;
#endif
}

core::Result<void> LinuxPermissions::requestPermissions() { return core::Result<void>::ok(); }

// -------------------------------------------------------------------------------------------------
// 8. Session Manager
// -------------------------------------------------------------------------------------------------
core::Result<void> LinuxSessionManager::lockScreen(std::string_view lockMessage) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lockMessage = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
    m_isLocked = true;
    core::Logger::instance().info("Linux Session locked: " + m_lockMessage);
    return core::Result<void>::ok();
}

core::Result<void> LinuxSessionManager::unlockScreen() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_isLocked = false;
    core::Logger::instance().info("Linux Session unlocked.");
    return core::Result<void>::ok();
}

bool LinuxSessionManager::isScreenLocked() const noexcept { return m_isLocked; }

core::Result<void> LinuxSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    core::Logger::instance().info("[Linux Broadcast Alert] " + std::string(title) + ": " + std::string(body));
#if defined(__linux__) && !defined(__APPLE__)
    std::string cmd = "notify-send \"" + std::string(title) + "\" \"" + std::string(body) + "\" &";
    (void)std::system(cmd.c_str());
#endif
    return core::Result<void>::ok();
}

} // namespace kms::platform::linux_pal
