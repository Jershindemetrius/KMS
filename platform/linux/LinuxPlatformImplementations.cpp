#include "LinuxPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <future>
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
#include <X11/keysym.h>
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

    m_targetFps.store((targetFps < 1) ? 1 : ((targetFps > 30) ? 30 : targetFps));
    m_targetWidth.store((targetWidth < 160) ? 160 : ((targetWidth > 1920) ? 1920 : targetWidth));
    m_targetHeight.store((targetHeight < 144) ? 144 : ((targetHeight > 1080) ? 1080 : targetHeight));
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
        // Bounded join: the worker sleeps in short interruptible slices (see
        // captureWorker), so it exits promptly. Never hang teardown forever
        // on a wedged X server round-trip.
        auto joinFuture = std::async(std::launch::async, [this]() { m_workerThread.join(); });
        if (joinFuture.wait_for(std::chrono::seconds(5)) == std::future_status::timeout) {
            m_workerThread.detach();
            core::Logger::instance().warn("LinuxScreenCapture worker did not exit within 5s; detached to avoid hanging shutdown");
        }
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
            // Interruptible sleep: wake every 50ms so stopCapture() takes
            // effect promptly even at 1 FPS (1000ms frame interval).
            auto remaining = frameInterval - elapsed;
            while (remaining > milliseconds(0) && !m_stopRequested) {
                auto slice = (remaining > milliseconds(50)) ? milliseconds(50) : remaining;
                std::this_thread::sleep_for(slice);
                remaining -= slice;
            }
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
    // Win32 VK (server contract) -> X11 KeySym -> KeyCode. Direct cast is
    // wrong: VK 0x41 ('A') is not X keycode 0x41.
    KeySym sym = NoSymbol;
    uint32_t vk = virtualKey;
    if (vk >= 0x41 && vk <= 0x5A) sym = static_cast<KeySym>(vk);            // A-Z
    else if (vk >= 0x30 && vk <= 0x39) sym = static_cast<KeySym>(vk);       // 0-9
    else if (vk >= 0x70 && vk <= 0x7B) sym = static_cast<KeySym>(XK_F1 + (vk - 0x70));
    else {
        switch (vk) {
            case 0x0D: sym = XK_Return; break;
            case 0x1B: sym = XK_Escape; break;
            case 0x08: sym = XK_BackSpace; break;
            case 0x09: sym = XK_Tab; break;
            case 0x20: sym = XK_space; break;
            case 0x10: sym = XK_Shift_L; break;
            case 0x11: sym = XK_Control_L; break;
            case 0x12: sym = XK_Alt_L; break;
            case 0x14: sym = XK_Caps_Lock; break;
            case 0x2E: sym = XK_Delete; break;
            case 0x2D: sym = XK_Insert; break;
            case 0x24: sym = XK_Home; break;
            case 0x23: sym = XK_End; break;
            case 0x21: sym = XK_Page_Up; break;
            case 0x22: sym = XK_Page_Down; break;
            case 0x25: sym = XK_Left; break;
            case 0x26: sym = XK_Up; break;
            case 0x27: sym = XK_Right; break;
            case 0x28: sym = XK_Down; break;
            case 0xBA: sym = XK_semicolon; break;
            case 0xBB: sym = XK_equal; break;
            case 0xBC: sym = XK_comma; break;
            case 0xBD: sym = XK_minus; break;
            case 0xBE: sym = XK_period; break;
            case 0xBF: sym = XK_slash; break;
            case 0xC0: sym = XK_grave; break;
            case 0xDB: sym = XK_bracketleft; break;
            case 0xDC: sym = XK_backslash; break;
            case 0xDD: sym = XK_bracketright; break;
            case 0xDE: sym = XK_apostrophe; break;
            default: break;
        }
    }
    if (sym == NoSymbol) { XCloseDisplay(dpy); return core::Result<void>::err("Unmapped virtual key"); }
    KeyCode code = XKeysymToKeycode(dpy, sym);
    if (code == 0) { XCloseDisplay(dpy); return core::Result<void>::err("No keycode for keysym"); }
    XTestFakeKeyEvent(dpy, code, state == KeyState::Down, CurrentTime);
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
    for (unsigned char c : text) {
        // Map through keysym name so Shift-modified glyphs resolve; press
        // Shift explicitly when the keysym needs it.
        char ch = static_cast<char>(c);
        char name[2] = {ch, '\0'};
        KeySym sym = XStringToKeysym(name);
        if (sym == NoSymbol) sym = static_cast<KeySym>(c);
        KeyCode code = XKeysymToKeycode(dpy, sym);
        if (code == 0) {
            // Try upper/lower variant before giving up.
            if (c >= 'a' && c <= 'z') code = XKeysymToKeycode(dpy, static_cast<KeySym>(c - 32));
            else if (c >= 'A' && c <= 'Z') code = XKeysymToKeycode(dpy, static_cast<KeySym>(c + 32));
        }
        if (code != 0) {
            // Uppercase ASCII letters need Shift held on most layouts.
            bool needShift = (c >= 'A' && c <= 'Z');
            KeyCode shiftCode = needShift ? XKeysymToKeycode(dpy, XK_Shift_L) : 0;
            if (needShift && shiftCode != 0) XTestFakeKeyEvent(dpy, shiftCode, True, CurrentTime);
            XTestFakeKeyEvent(dpy, code, True, CurrentTime);
            XTestFakeKeyEvent(dpy, code, False, CurrentTime);
            if (needShift && shiftCode != 0) XTestFakeKeyEvent(dpy, shiftCode, False, CurrentTime);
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

core::Result<void> LinuxRemoteInput::injectScroll(int deltaX, int deltaY, int x, int y) {
#if defined(__linux__) && defined(HAVE_X11) && defined(HAVE_X11_XTEST)
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return core::Result<void>::err("Failed to open X display");
    if (x >= 0 && y >= 0) XTestFakeMotionEvent(dpy, -1, x, y, CurrentTime);
    auto clickBtn = [dpy](unsigned int btn, int steps) {
        steps = std::abs(steps);
        if (steps > 10) steps = 10;
        for (int i = 0; i < steps; ++i) {
            XTestFakeButtonEvent(dpy, btn, True, CurrentTime);
            XTestFakeButtonEvent(dpy, btn, False, CurrentTime);
        }
    };
    // X11 convention: button 4 = up, 5 = down, 6 = left, 7 = right.
    if (deltaY > 0) clickBtn(4, (deltaY + 59) / 120);
    else if (deltaY < 0) clickBtn(5, (-deltaY + 59) / 120);
    if (deltaX > 0) clickBtn(7, (deltaX + 59) / 120);
    else if (deltaX < 0) clickBtn(6, (-deltaX + 59) / 120);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return core::Result<void>::ok();
#else
    (void)deltaX; (void)deltaY; (void)x; (void)y;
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
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_isLocked) {
            return core::Result<std::string>::err("Clipboard is locked by policy");
        }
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
    // RAII guard to ensure pipe file descriptors are closed
    struct PipeFDGuard {
        int fd;
        explicit PipeFDGuard(int f) : fd(f) {}
        ~PipeFDGuard() { if (fd >= 0) close(fd); }
    };
    int pipefd[2];
    if (pipe(pipefd) == 0) {
        // Guard will close both ends at scope exit
        PipeFDGuard read_guard(pipefd[0]);
        PipeFDGuard write_guard(pipefd[1]);

        pid_t pid = fork();
        if (pid == 0) {
            // Child: close the read end (handled by guard) and the write end
            read_guard.~PipeFDGuard(); // suppress close for child
            write_guard.~PipeFDGuard();
            close(pipefd[0]); // explicitly close read end
            dup2(pipefd[1], STDIN_FILENO);
            close(pipefd[1]);
            int devNull = open("/dev/null", O_WRONLY);
            if (devNull >= 0) {
                dup2(devNull, STDOUT_FILENO);
                dup2(devNull, STDERR_FILENO);
                close(devNull);
            }
            execlp("xclip", "xclip", "-selection", "clipboard", (char*)nullptr);
            _exit(1);
        }
        // Parent: close child's write end; read guard will close read end on destruction
        write_guard.~PipeFDGuard(); // release write end so we can close it
        // Write the text to the pipe (the child will read from stdin) before closing our write descriptor
        write(pipefd[1], textCopy.data(), textCopy.size());
        close(pipefd[1]); // close parent's write descriptor
        // Now wait for the child outside the mutex
        waitpid(pid, nullptr, 0);
    }
#endif
    return core::Result<void>::ok();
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
#ifdef HAVE_X11
    x11UngrabKeys(m_x11Display);
#endif
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps.clear();
    m_allowedApps.clear();
    m_blockAppSwitching = false;
    return core::Result<void>::ok();
}

bool LinuxAppRestriction::administratorOverrideRelease() {
    bool wasActive = m_isActive.load();
    if (wasActive) {
        m_stopRequested = true;
        m_isActive = false;
        if (m_workerThread.joinable()) {
            m_workerThread.join();
        }
#ifdef HAVE_X11
        x11UngrabKeys(m_x11Display);
#endif
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_blockAppSwitching = false;
        core::Logger::instance().warn("Administrator override: all application restrictions forcefully released.");
    }
    return wasActive;
}

bool LinuxAppRestriction::isRestrictionActive() const noexcept { return m_isActive; }

void LinuxAppRestriction::x11GrabKeys(Display* dpy) {
#ifdef HAVE_X11
    if (!dpy || m_x11KeysGrabbed) return;
    
    // Grab Alt+Tab (Mod1+Tab), Super/Win key, Alt+Esc, Ctrl+Esc
    Window root = DefaultRootWindow(dpy);
    
    // Grab Alt+Tab (Mod1Mask + XK_Tab)
    XGrabKey(dpy, XKeysymToKeycode(dpy, XK_Tab), Mod1Mask, root, True, GrabModeAsync, GrabModeAsync);
    // Grab Alt+Esc (Mod1Mask + XK_Escape)
    XGrabKey(dpy, XKeysymToKeycode(dpy, XK_Escape), Mod1Mask, root, True, GrabModeAsync, GrabModeAsync);
    // Grab Ctrl+Esc (ControlMask + XK_Escape)
    XGrabKey(dpy, XKeysymToKeycode(dpy, XK_Escape), ControlMask, root, True, GrabModeAsync, GrabModeAsync);
    // Grab Super/Win key (Mod4Mask) - both left and right
    XGrabKey(dpy, XKeysymToKeycode(dpy, XK_Super_L), Mod4Mask, root, True, GrabModeAsync, GrabModeAsync);
    XGrabKey(dpy, XKeysymToKeycode(dpy, XK_Super_R), Mod4Mask, root, True, GrabModeAsync, GrabModeAsync);
    
    XSync(dpy, False);
    m_x11KeysGrabbed = true;
    core::Logger::instance().info("X11 keys grabbed for app switching restriction (Alt+Tab, Super, Alt+Esc, Ctrl+Esc).");
#endif
}

void LinuxAppRestriction::x11UngrabKeys(Display* dpy) {
#ifdef HAVE_X11
    if (!dpy || !m_x11KeysGrabbed) return;
    
    Window root = DefaultRootWindow(dpy);
    XUngrabKey(dpy, XKeysymToKeycode(dpy, XK_Tab), Mod1Mask, root);
    XUngrabKey(dpy, XKeysymToKeycode(dpy, XK_Escape), Mod1Mask, root);
    XUngrabKey(dpy, XKeysymToKeycode(dpy, XK_Escape), ControlMask, root);
    XUngrabKey(dpy, XKeysymToKeycode(dpy, XK_Super_L), Mod4Mask, root);
    XUngrabKey(dpy, XKeysymToKeycode(dpy, XK_Super_R), Mod4Mask, root);
    
    XSync(dpy, False);
    m_x11KeysGrabbed = false;
    core::Logger::instance().info("X11 keys ungrabbed for app switching restriction.");
#endif
}

void LinuxAppRestriction::monitorWorker() {
    // Check for Wayland at startup
    bool isWayland = false;
    const char* xdgSessionType = std::getenv("XDG_SESSION_TYPE");
    if (xdgSessionType && std::string(xdgSessionType) == "wayland") isWayland = true;
    const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
    if (waylandDisplay && waylandDisplay[0] != '\0') isWayland = true;
    
    if (isWayland && m_blockAppSwitching) {
        core::Logger::instance().warn("App switching restriction requested but running on Wayland - X11 key grabs not available. Process monitoring still active.");
    }

    // Initialize X11 connection if needed for key grabbing
    if (m_blockAppSwitching && !isWayland) {
#ifdef HAVE_X11
        m_x11Display = XOpenDisplay(nullptr);
        if (m_x11Display) {
            x11GrabKeys(m_x11Display);
        } else {
            core::Logger::instance().warn("Could not open X11 display for key grabbing - app switching keys not blocked.");
        }
#endif
    }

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

                            // Protected system processes - never kill
                            static const std::vector<std::string> protectedProcs = {
                                "systemd", "init", "bash", "sh", "kms-agent", "sshd",
                                "Xorg", "wayland", "gnome-shell", "dbus-daemon", "systemd-journal",
                                "login", "getty", "udevd", "systemd-logind", "polkitd",
                                "NetworkManager", "ModemManager", "chronyd", "rsyslogd"
                            };
                            bool isProtected = false;
                            for (const auto& p : protectedProcs) {
                                if (core::iequals(procName, p)) {
                                    isProtected = true;
                                    break;
                                }
                            }
                            if (isProtected) continue;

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
                                
                                // Grace period: wait up to 1 second for graceful termination
                                for (int i = 0; i < 10; ++i) {
                                    int status;
                                    pid_t result = waitpid(static_cast<pid_t>(pid), &status, WNOHANG);
                                    if (result > 0) break;  // Process exited
                                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                                }
                                
                                // Final check - if still running, force kill
                                if (kill(static_cast<pid_t>(pid), 0) == 0) {
                                    kill(static_cast<pid_t>(pid), SIGKILL);
                                    waitpid(static_cast<pid_t>(pid), nullptr, 0);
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
    
    // Cleanup X11 on exit
#ifdef HAVE_X11
    x11UngrabKeys(m_x11Display);
    if (m_x11Display) {
        XCloseDisplay(m_x11Display);
        m_x11Display = nullptr;
    }
#endif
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

namespace {
bool isWaylandSession() {
    // Check common Wayland environment variables
    const char* xdgSessionType = std::getenv("XDG_SESSION_TYPE");
    if (xdgSessionType && std::string(xdgSessionType) == "wayland") return true;
    const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
    if (waylandDisplay && waylandDisplay[0] != '\0') return true;
    return false;
}
} // anonymous namespace

bool LinuxPermissions::hasScreenRecordingPermission() {
#if defined(__linux__) && !defined(__APPLE__)
#ifdef HAVE_X11
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        XCloseDisplay(dpy);
        return true;
    }
#endif
    // On Wayland, screen recording requires PipeWire portal (xdg-desktop-portal)
    // which cannot be probed without user interaction. Report false with context.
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
    // /dev/uinput works for input injection if accessible (typically requires root or udev rules)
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
#if defined(__linux__) && !defined(__APPLE__)
    std::vector<std::string> missing;
    bool isAdmin = isRunningAsAdministrator();

    // Check screen recording
    bool hasScreen = false;
#ifdef HAVE_X11
    Display* dpy = XOpenDisplay(nullptr);
    if (dpy) {
        hasScreen = true;
        XCloseDisplay(dpy);
    }
#endif
    if (!hasScreen) {
        if (isWaylandSession()) {
            missing.push_back("Screen Recording: Wayland session detected - requires PipeWire/xdg-desktop-portal (cannot auto-probe)");
        } else {
            missing.push_back("Screen Recording: X11 display unavailable");
        }
    }

    // Check accessibility (input injection)
    bool hasInput = false;
#ifdef HAVE_X11_XTEST
    dpy = XOpenDisplay(nullptr);
    if (dpy) {
        int eventBase, errorBase, majorVersion, minorVersion;
        Bool hasXTest = XTestQueryExtension(dpy, &eventBase, &errorBase, &majorVersion, &minorVersion);
        XCloseDisplay(dpy);
        if (hasXTest) hasInput = true;
    }
#endif
    if (!hasInput && access("/dev/uinput", W_OK) == 0) {
        hasInput = true;
    }
    if (!hasInput) {
        if (isWaylandSession()) {
            missing.push_back("Input Injection: Wayland session - XTEST unavailable, requires uinput or portal");
        } else {
            missing.push_back("Input Injection: XTEST extension unavailable and /dev/uinput not writable");
        }
    }

    // Check admin
    if (!isAdmin) {
        missing.push_back("Administrator: root privileges required for policy enforcement");
    }

    if (!missing.empty()) {
        std::string msg = "Missing permissions: ";
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i > 0) msg += "; ";
            msg += missing[i];
        }
        msg += ". Configure accordingly and restart the agent.";
        return core::Result<void>::err(msg);
    }
    return core::Result<void>::ok();
#else
    return core::Result<void>::ok();
#endif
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
        int status = 0;
        // CRITICAL: Join OUTSIDE the lock to prevent deadlock
        waitpid(pid, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_isLocked = false;
            core::Logger::instance().warn("loginctl lock-session failed with exit code " + std::to_string(WEXITSTATUS(status)));
            return core::Result<void>::err("Failed to lock session via loginctl (exit code " + std::to_string(WEXITSTATUS(status)) + ")");
        }
    } else if (pid < 0) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_isLocked = false;
        core::Logger::instance().warn("fork() failed for lock-session");
        return core::Result<void>::err("fork() failed for lock-session");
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
        int status = 0;
        // CRITICAL: Join OUTSIDE the lock to prevent deadlock
        waitpid(pid, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
            core::Logger::instance().warn("loginctl unlock-session failed with exit code " + std::to_string(WEXITSTATUS(status)));
            // Don't revert m_isLocked - local state may differ from reality
        }
    } else if (pid < 0) {
        core::Logger::instance().warn("fork() failed for unlock-session");
        return core::Result<void>::err("fork() failed for unlock-session");
    }
#endif
    core::Logger::instance().info("Linux Session unlocked");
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
