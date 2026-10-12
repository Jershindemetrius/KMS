#include "LinuxPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <cstring>

#include "core/common/Types.hpp"

#if defined(__linux__) && !defined(__APPLE__)
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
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
#ifdef HAVE_X11_XTEST
#include <X11/extensions/XTest.h>
#endif
// CRITICAL: X11 defines dangerous macros that pollute global namespace
// Undefine them immediately to prevent conflicts with C++ standard library
#undef index  // Prevents: std::string::iterator index = ...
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

    m_targetFps.store((targetFps > 0) ? targetFps : 2);
    m_targetWidth.store((targetWidth > 0) ? targetWidth : 1280);
    m_targetHeight.store((targetHeight > 0) ? targetHeight : 720);
    m_stopRequested = false;
    m_isCapturing = true;

    m_workerThread = std::thread(&LinuxScreenCapture::captureWorker, this);
    core::Logger::instance().info("Linux Screen capture pipeline active (" + std::to_string(m_targetWidth.load()) + "x" +
                                 std::to_string(m_targetHeight.load()) + " @" + std::to_string(m_targetFps.load()) + " FPS)");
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
#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        int screen = DefaultScreen(dpy);
        int w = DisplayWidth(dpy, screen);
        int h = DisplayHeight(dpy, screen);
        XCloseDisplay(dpy);
        if (w > 0 && h > 0) {
            return { ScreenResolution{ .width = w, .height = h, .refreshRate = 60 } };
        }
    }
#endif
    return {};
}

void LinuxScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void LinuxScreenCapture::captureWorker() {
    using namespace std::chrono;

#if defined(__linux__) && defined(HAVE_X11)
    Display* dpy = XOpenDisplay(nullptr);
#endif

    while (!m_stopRequested) {
        auto startTime = steady_clock::now();

        int fps = m_targetFps.load();
        if (fps <= 0) fps = 2;
        auto frameInterval = milliseconds(1000 / fps);
        int curWidth = m_targetWidth.load();
        int curHeight = m_targetHeight.load();

#if defined(__linux__) && defined(HAVE_X11)
        if (dpy) {
            Window root = DefaultRootWindow(dpy);
            XWindowAttributes gwa;
            XGetWindowAttributes(dpy, root, &gwa);
            int rootW = gwa.width;
            int rootH = gwa.height;

            XImage* image = XGetImage(dpy, root, 0, 0, rootW, rootH, AllPlanes, ZPixmap);
            if (image) {
                CapturedFrame frame;
                frame.width = curWidth;
                frame.height = curHeight;
                frame.stride = curWidth * 4;
                frame.buffer.resize(frame.stride * frame.height);
                frame.timestampMs = static_cast<uint64_t>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
                frame.isKeyFrame = true;

                // High-performance direct buffer row-sampling (replaces 921k XGetPixel calls/frame)
                int bytesPerPixel = (image->bits_per_pixel > 0) ? (image->bits_per_pixel / 8) : 4;
                for (int y = 0; y < curHeight; ++y) {
                    int srcY = (rootH > 0) ? (y * rootH / curHeight) : y;
                    const uint8_t* srcRow = reinterpret_cast<const uint8_t*>(image->data) + (srcY * image->bytes_per_line);
                    uint8_t* dstRow = frame.buffer.data() + (y * frame.stride);
                    for (int x = 0; x < curWidth; ++x) {
                        int srcX = (rootW > 0) ? (x * rootW / curWidth) : x;
                        const uint8_t* p = srcRow + (srcX * bytesPerPixel);
                        dstRow[x * 4 + 0] = p[0];        // B
                        dstRow[x * 4 + 1] = p[1];        // G
                        dstRow[x * 4 + 2] = p[2];        // R
                        dstRow[x * 4 + 3] = 0xFF;        // A
                    }
                }
                XDestroyImage(image);

                std::lock_guard<std::mutex> lock(m_callbackMutex);
                if (m_callback) {
                    m_callback(frame);
                }
            }
        }
#endif

        auto elapsed = duration_cast<milliseconds>(steady_clock::now() - startTime);
        if (elapsed < frameInterval) {
            std::this_thread::sleep_for(frameInterval - elapsed);
        }
    }

#if defined(__linux__) && defined(HAVE_X11)
    if (dpy) {
        XCloseDisplay(dpy);
    }
#endif
}

// -------------------------------------------------------------------------------------------------
// 2. Remote Input
// -------------------------------------------------------------------------------------------------
core::Result<void> LinuxRemoteInput::injectMouseMove(int x, int y) {
#if defined(__linux__) && defined(HAVE_X11) && defined(HAVE_X11_XTEST)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)x; (void)y;
    return core::Result<void>::err("Remote input injection not supported: X11/XTest unavailable");
#endif
}

core::Result<void> LinuxRemoteInput::injectMouseButton(MouseButton button, KeyState state, int x, int y) {
#if defined(__linux__) && defined(HAVE_X11) && defined(HAVE_X11_XTEST)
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
    return core::Result<void>::err("Remote input injection not supported: X11/XTest unavailable");
#endif
}

core::Result<void> LinuxRemoteInput::injectKey(uint32_t virtualKey, KeyState state) {
#if defined(__linux__) && defined(HAVE_X11) && defined(HAVE_X11_XTEST)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    XTestFakeKeyEvent(dpy, static_cast<KeyCode>(virtualKey), state == KeyState::Down, CurrentTime);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)virtualKey; (void)state;
    return core::Result<void>::err("Remote input injection not supported: X11/XTest unavailable");
#endif
}

core::Result<void> LinuxRemoteInput::injectText(std::string_view text) {
#if defined(__linux__) && defined(HAVE_X11) && defined(HAVE_X11_XTEST)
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
    return core::Result<void>::err("Remote input injection not supported: X11/XTest unavailable");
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
    pid_t pidToWait = -1;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_clipboardText.clear();
    }

#if defined(__linux__) && !defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execlp("xclip", "xclip", "-selection", "clipboard", "/dev/null", (char*)nullptr);
        _exit(1);
    } else if (pid > 0) {
        pidToWait = pid;
    }
    
    if (pidToWait > 0) {
        waitpid(pidToWait, nullptr, 0);
    }
#endif
    return core::Result<void>::ok();
}

core::Result<std::string> LinuxClipboardControl::getText() {
    if (m_isLocked) {
        return core::Result<std::string>::err("Clipboard is locked by policy");
    }
#if defined(__linux__) && !defined(__APPLE__)
    int pipefd[2];
    if (pipe(pipefd) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDERR_FILENO);
                close(devNull);
            }
            execlp("xclip", "xclip", "-selection", "clipboard", "-o", (char*)nullptr);
            _exit(1);
        }
        close(pipefd[1]);
        std::string result;
        char buf[256];
        ssize_t bytes;
        while ((bytes = read(pipefd[0], buf, sizeof(buf))) > 0) {
            result.append(buf, static_cast<size_t>(bytes));
        }
        close(pipefd[0]);
        waitpid(pid, nullptr, 0);
        if (!result.empty()) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_clipboardText = result;
            return core::Result<std::string>::ok(result);
        }
    }
#endif
    std::lock_guard<std::mutex> lock(m_mutex);
    return core::Result<std::string>::ok(m_clipboardText);
}

core::Result<void> LinuxClipboardControl::setText(std::string_view text) {
    if (m_isLocked) return core::Result<void>::err("Clipboard is locked by policy");
    
    std::string textCopy;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_clipboardText = std::string(text);
        textCopy = m_clipboardText;
    }

#if defined(__linux__) && !defined(__APPLE__)
    int pipefd[2];
    if (pipe(pipefd) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pipefd[1]);
            dup2(pipefd[0], STDIN_FILENO);
            close(pipefd[0]);
            int devNull = open("/dev/null", O_WRONLY);
            if (devNull >= 0) {
                dup2(devNull, STDOUT_FILENO);
                dup2(devNull, STDERR_FILENO);
                close(devNull);
            }
            execlp("xclip", "xclip", "-selection", "clipboard", (char*)nullptr);
            _exit(1);
        }
        close(pipefd[0]);
        write(pipefd[1], textCopy.data(), textCopy.size());
        close(pipefd[1]);
        
        // CRITICAL: Join OUTSIDE the lock to prevent deadlock
        waitpid(pid, nullptr, 0);
    }
#endif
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
            std::vector<std::string> allowed;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                blocked = m_blockedApps;
                allowed = m_allowedApps;
            }

            pid_t myPid = getpid();
            struct dirent* entry = nullptr;
            while ((entry = readdir(procDir)) != nullptr) {
                bool isDir = (entry->d_type == DT_DIR);
                if (entry->d_type == DT_UNKNOWN) {
                    std::string p = std::string("/proc/") + entry->d_name;
                    struct stat st{};
                    if (stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                        isDir = true;
                    }
                }
                if (isDir) {
                    char* endptr = nullptr;
                    long pid = std::strtol(entry->d_name, &endptr, 10);
                    if (*endptr == '\0' && pid > 1 && pid != myPid) {
                        std::string commPath = std::string("/proc/") + entry->d_name + "/comm";
                        std::ifstream commFile(commPath);
                        if (commFile.is_open()) {
                            std::string procName;
                            std::getline(commFile, procName);
                            while (!procName.empty() && (procName.back() == '\r' || procName.back() == '\n')) {
                                procName.pop_back();
                            }

                            bool shouldKill = false;
                            // Exact case-insensitive match for blocked apps
                            for (const auto& b : blocked) {
                                if (!b.empty() && (core::iequals(procName, b) || procName == b)) {
                                    shouldKill = true;
                                    break;
                                }
                            }

                            // If whitelist (allowedApps) is configured, enforce it
                            if (!shouldKill && !allowed.empty()) {
                                static const std::vector<std::string> sysWhitelist = {
                                    "systemd", "init", "bash", "sh", "kms-agent", "sshd",
                                    "Xorg", "wayland", "gnome-shell", "dbus-daemon", "systemd-journal",
                                    "login", "getty", "udevd"
                                };
                                bool isSys = false;
                                for (const auto& sys : sysWhitelist) {
                                    if (core::iequals(procName, sys)) { isSys = true; break; }
                                }
                                if (!isSys) {
                                    bool isAllowed = false;
                                    for (const auto& a : allowed) {
                                        if (core::iequals(procName, a) || procName == a) {
                                            isAllowed = true;
                                            break;
                                        }
                                    }
                                    if (!isAllowed) {
                                        shouldKill = true;
                                    }
                                }
                            }

                            if (shouldKill) {
                                kill(static_cast<pid_t>(pid), SIGTERM);
                                // Follow up with SIGKILL if still running
                                if (kill(static_cast<pid_t>(pid), 0) == 0) {
                                    kill(static_cast<pid_t>(pid), SIGKILL);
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
                    std::string norm = core::normalizeMac(mac);
                    if (!norm.empty() && norm != "00:00:00:00:00:00" && std::find(macs.begin(), macs.end(), norm) == macs.end()) {
                        macs.push_back(norm);
                    }
                }
            }
        }
        freeifaddrs(ifap);
    }
    if (macs.empty()) {
        std::ifstream midFile("/etc/machine-id");
        if (!midFile.is_open()) midFile.open("/var/lib/dbus/machine-id");
        if (midFile.is_open()) {
            std::string mid;
            std::getline(midFile, mid);
            if (mid.length() >= 10) {
                char genMac[32];
                std::snprintf(genMac, sizeof(genMac), "02:%c%c:%c%c:%c%c:%c%c:%c%c",
                              mid[0], mid[1], mid[2], mid[3], mid[4], mid[5], mid[6], mid[7], mid[8], mid[9]);
                std::string normGen = core::normalizeMac(genMac);
                if (!normGen.empty() && normGen != "00:00:00:00:00:00" && normGen != "ff:ff:ff:ff:ff:ff") {
                    macs.push_back(normGen);
                }
            }
        }
    }
#endif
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
    core::DeviceCapabilities caps{};
#if defined(__linux__) && !defined(__APPLE__)
    caps.hasAdminPrivileges = (geteuid() == 0);
#ifdef HAVE_X11
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        caps.canCaptureScreen = true;
        caps.canBlockClipboard = true;
#ifdef HAVE_X11_XTEST
        int eventBase, errorBase, majorVersion, minorVersion;
        if (XTestQueryExtension(dpy, &eventBase, &errorBase, &majorVersion, &minorVersion)) {
            caps.canInjectKeyboard = true;
            caps.canInjectMouse = true;
        }
#endif
        XCloseDisplay(dpy);
    }
#endif
    if (!caps.canInjectKeyboard && access("/dev/uinput", W_OK) == 0) {
        caps.canInjectKeyboard = true;
        caps.canInjectMouse = true;
    }
    caps.canEnumerateProcesses = (access("/proc", R_OK | X_OK) == 0);
    caps.canTerminateProcess = caps.hasAdminPrivileges;
    caps.canRestrictAppSwitching = caps.canEnumerateProcesses;
    caps.canLockScreen = (access("/bin/loginctl", X_OK) == 0 || access("/usr/bin/loginctl", X_OK) == 0);
#endif
    return caps;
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
            bool isDir = (entry->d_type == DT_DIR);
            if (entry->d_type == DT_UNKNOWN) {
                std::string p = std::string("/proc/") + entry->d_name;
                struct stat st{};
                if (stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                    isDir = true;
                }
            }
            if (isDir) {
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
    if (pid <= 1 || pid == static_cast<uint32_t>(getpid())) {
        return core::Result<void>::err("Cannot terminate protected system or self process (PID: " + std::to_string(pid) + ")");
    }
    if (kill(static_cast<pid_t>(pid), SIGTERM) == 0) {
        return core::Result<void>::ok();
    }
    int err = errno;
    if (err == EPERM) {
        return core::Result<void>::err("Permission denied (EPERM) to terminate process PID: " + std::to_string(pid) + " - root privileges required");
    } else if (err == ESRCH) {
        return core::Result<void>::err("Process PID: " + std::to_string(pid) + " does not exist (ESRCH)");
    }
    return core::Result<void>::err("Failed to terminate process PID: " + std::to_string(pid) + " (errno: " + std::to_string(err) + ")");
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
#ifdef HAVE_X11
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        XCloseDisplay(dpy);
        return true;
    }
#endif
    return false;
#else
    return false;
#endif
}

bool LinuxPermissions::hasAccessibilityPermission() {
#if defined(__linux__) && !defined(__APPLE__)
#ifdef HAVE_X11_XTEST
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        int eventBase, errorBase, majorVersion, minorVersion;
        Bool hasXTest = XTestQueryExtension(dpy, &eventBase, &errorBase, &majorVersion, &minorVersion);
        XCloseDisplay(dpy);
        if (hasXTest) return true;
    }
#endif
    return (access("/dev/uinput", W_OK) == 0);
#else
    return false;
#endif
}

bool LinuxPermissions::isRunningAsAdministrator() {
#if defined(__linux__) && !defined(__APPLE__)
    return (geteuid() == 0);
#else
    return false;
#endif
}

core::Result<void> LinuxPermissions::requestPermissions() {
    if (isRunningAsAdministrator()) {
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Root privileges required to manage workstation policies and input devices");
}

// -------------------------------------------------------------------------------------------------
// 8. Session Manager
// -------------------------------------------------------------------------------------------------
core::Result<void> LinuxSessionManager::lockScreen(std::string_view lockMessage) {
    std::string sMessage;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lockMessage = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
        m_isLocked = true;
        sMessage = m_lockMessage;
    }
    
#if defined(__linux__) && !defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execlp("loginctl", "loginctl", "lock-session", (char*)nullptr);
        _exit(1);
    } else if (pid > 0) {
        // CRITICAL: Join OUTSIDE the lock to prevent deadlock
        waitpid(pid, nullptr, 0);
    }
#endif
    core::Logger::instance().info("Linux Session locked: " + sMessage);
    return core::Result<void>::ok();
}

core::Result<void> LinuxSessionManager::unlockScreen() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_isLocked = false;
    }
    
#if defined(__linux__) && !defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execlp("loginctl", "loginctl", "unlock-session", (char*)nullptr);
        _exit(1);
    } else if (pid > 0) {
        // CRITICAL: Join OUTSIDE the lock to prevent deadlock
        waitpid(pid, nullptr, 0);
    }
#endif
    core::Logger::instance().info("Linux Session unlocked.");
    return core::Result<void>::ok();
}

bool LinuxSessionManager::isScreenLocked() const noexcept { return m_isLocked; }

core::Result<void> LinuxSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    std::string sTitle = std::string(title);
    std::string sBody = std::string(body);
    core::Logger::instance().info("[Linux Broadcast Alert] " + sTitle + ": " + sBody);
#if defined(__linux__) && !defined(__APPLE__)
    // Double-fork so the notify child is reaped by init (no zombie),
    // parent reaps the intermediate synchronously.
    pid_t pid = fork();
    if (pid == 0) {
        pid_t grandchild = fork();
        if (grandchild == 0) {
            int devNull = open("/dev/null", O_RDWR);
            if (devNull >= 0) {
                dup2(devNull, STDOUT_FILENO);
                dup2(devNull, STDERR_FILENO);
                if (devNull != STDOUT_FILENO && devNull != STDERR_FILENO) close(devNull);
            }
            // Direct argument invocation - NO shell expansion - eliminates RCE
            execlp("notify-send", "notify-send", sTitle.c_str(), sBody.c_str(), (char*)nullptr);
            _exit(1);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
#endif
    return core::Result<void>::ok();
}

} // namespace kms::platform::linux_pal
