#include "MacOSPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <algorithm>

#ifdef __APPLE__
#include <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <ApplicationServices/ApplicationServices.h>
#import <AppKit/AppKit.h>
#include <sys/sysctl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_types.h>
#include <net/if_dl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <libproc.h>
#include <signal.h>
#endif

#ifdef __APPLE__
@interface KMSScreenStreamOutput : NSObject <SCStreamOutput>
@property(nonatomic, assign) kms::platform::macos::MacOSScreenCapture* owner;
@end

@implementation KMSScreenStreamOutput
- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || !self.owner || !CMSampleBufferIsValid(sampleBuffer)) return;

    CVPixelBufferRef pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!pixelBuffer || CVPixelBufferGetPixelFormatType(pixelBuffer) != kCVPixelFormatType_32BGRA) return;

    CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
    const auto* base = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));
    size_t size = CVPixelBufferGetDataSize(pixelBuffer);
    int width = static_cast<int>(CVPixelBufferGetWidth(pixelBuffer));
    int height = static_cast<int>(CVPixelBufferGetHeight(pixelBuffer));
    int stride = static_cast<int>(CVPixelBufferGetBytesPerRow(pixelBuffer));
    if (size == 0 && width > 0 && height > 0) {
        size = static_cast<size_t>(stride * height);
    }
    CMTime presentationTime = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
    uint64_t timestampMs = presentationTime.timescale > 0
        ? static_cast<uint64_t>((presentationTime.value * 1000) / presentationTime.timescale)
        : 0;
    if (base && size > 0) {
        self.owner->deliverFrame(base, size, width, height, stride, timestampMs);
    }
    CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
}
@end
#endif

namespace kms::platform::macos {

// -------------------------------------------------------------------------------------------------
// 1. Screen Capture
// -------------------------------------------------------------------------------------------------
MacOSScreenCapture::MacOSScreenCapture() = default;
MacOSScreenCapture::~MacOSScreenCapture() { stopCapture(); }

core::Result<void> MacOSScreenCapture::initialize() {
#ifdef __APPLE__
    if (!CGPreflightScreenCaptureAccess()) {
        return core::Result<void>::err("Screen Recording permission is required for ScreenCaptureKit");
    }
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("ScreenCaptureKit is only available on macOS");
#endif
}

core::Result<void> MacOSScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
#ifdef __APPLE__
    auto initialized = initialize();
    if (!initialized.isOk()) return initialized;
    if (m_isCapturing) stopCapture();

    m_targetFps = (targetFps > 0) ? targetFps : 2;
    m_targetWidth = (targetWidth > 0) ? targetWidth : 1280;
    m_targetHeight = (targetHeight > 0) ? targetHeight : 720;
    m_stopRequested = false;

    // Use semaphore to synchronize async SCStream setup
    dispatch_semaphore_t setupSem = dispatch_semaphore_create(0);
    __block MacOSScreenCapture* owner = this;
    __block core::Result<void> setupResult = core::Result<void>::ok();
    
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES completionHandler:^(SCShareableContent* content, NSError* error) {
        if (owner->m_stopRequested) {
            dispatch_semaphore_signal(setupSem);
            return;
        }
        if (error || content.displays.count == 0) {
            setupResult = core::Result<void>::err("ScreenCaptureKit could not enumerate displays: " + (error ? std::string(error.localizedDescription.UTF8String) : "no display available"));
            core::Logger::instance().error(setupResult.error());
            dispatch_semaphore_signal(setupSem);
            return;
        }

        SCDisplay* display = content.displays.firstObject;
        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
        SCStreamConfiguration* configuration = [[SCStreamConfiguration alloc] init];
        configuration.width = owner->m_targetWidth;
        configuration.height = owner->m_targetHeight;
        configuration.minimumFrameInterval = CMTimeMake(1, owner->m_targetFps);
        configuration.pixelFormat = kCVPixelFormatType_32BGRA;
        configuration.queueDepth = 3;

        KMSScreenStreamOutput* output = [[KMSScreenStreamOutput alloc] init];
        output.owner = owner;
        dispatch_queue_t queue = dispatch_queue_create("org.kms.screencapture", DISPATCH_QUEUE_SERIAL);
        SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:configuration delegate:nil];
        NSError* outputError = nil;
        if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&outputError]) {
            setupResult = core::Result<void>::err("ScreenCaptureKit output setup failed: " + (outputError ? std::string(outputError.localizedDescription.UTF8String) : "unknown error"));
            core::Logger::instance().error(setupResult.error());
            dispatch_semaphore_signal(setupSem);
            return;
        }

        owner->m_stream = (void*)CFBridgingRetain(stream);
        owner->m_streamOutput = (void*)CFBridgingRetain(output);
        owner->m_sampleQueue = (void*)CFBridgingRetain(queue);
        owner->m_isCapturing = true;
        [stream startCaptureWithCompletionHandler:^(NSError* startError) {
            if (startError) {
                owner->m_isCapturing = false;
                core::Logger::instance().error("ScreenCaptureKit start failed: " + std::string(startError.localizedDescription.UTF8String));
            }
            dispatch_semaphore_signal(setupSem);
        }];
    }];
    
    // Wait for async setup to complete (5 second timeout)
    dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, 5LL * NSEC_PER_SEC);
    long waitResult = dispatch_semaphore_wait(setupSem, deadline);
    
    // Return actual setup result, not optimistic "ok"
    if (waitResult != 0) {
        // Timeout occurred
        owner->m_isCapturing = false;
        return core::Result<void>::err("ScreenCaptureKit setup timed out");
    }
    
    return setupResult;
#else
    (void)targetFps; (void)targetWidth; (void)targetHeight;
    return core::Result<void>::err("ScreenCaptureKit is only available on macOS");
#endif
}

void MacOSScreenCapture::stopCapture() {
#ifdef __APPLE__
    m_stopRequested = true;
    // Invalidate the stream output owner first so late sample-buffer callbacks
    // are dropped by the owner guard instead of touching a torn-down object.
    if (m_streamOutput) {
        KMSScreenStreamOutput* output = (__bridge KMSScreenStreamOutput*)m_streamOutput;
        output.owner = nil;
    }
    if (m_stream) {
        SCStream* stream = (__bridge SCStream*)m_stream;
        [stream stopCaptureWithCompletionHandler:^(__unused NSError* error) {}];
        CFRelease(m_stream);
        m_stream = nullptr;
    }
    if (m_streamOutput) {
        CFRelease(m_streamOutput);
        m_streamOutput = nullptr;
    }
    if (m_sampleQueue) {
        CFRelease(m_sampleQueue);
        m_sampleQueue = nullptr;
    }
    m_isCapturing = false;
#else
    m_stopRequested = true;
    m_isCapturing = false;
#endif
}

bool MacOSScreenCapture::isCapturing() const noexcept { return m_isCapturing; }

std::vector<ScreenResolution> MacOSScreenCapture::getAvailableDisplays() const {
#ifdef __APPLE__
    CGDirectDisplayID mainDisplay = CGMainDisplayID();
    size_t w = CGDisplayPixelsWide(mainDisplay);
    size_t h = CGDisplayPixelsHigh(mainDisplay);
    return { ScreenResolution{ .width = static_cast<int>(w), .height = static_cast<int>(h), .refreshRate = 60 } };
#else
    return { ScreenResolution{ .width = 1920, .height = 1080, .refreshRate = 60 } };
#endif
}

void MacOSScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
}

void MacOSScreenCapture::deliverFrame(const uint8_t* data, size_t size, int width, int height, int stride, uint64_t timestampMs) {
    CapturedFrame frame;
    frame.buffer.assign(data, data + size);
    frame.width = width;
    frame.height = height;
    frame.stride = stride;
    frame.timestampMs = timestampMs;
    frame.isKeyFrame = true;
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    if (m_callback) m_callback(frame);
}

void MacOSScreenCapture::captureWorker() {
    using namespace std::chrono;
    auto frameInterval = milliseconds(1000 / m_targetFps);

    while (!m_stopRequested) {
        auto startTime = steady_clock::now();

        auto elapsed = duration_cast<milliseconds>(steady_clock::now() - startTime);
        if (elapsed < frameInterval) {
            std::this_thread::sleep_for(frameInterval - elapsed);
        }
    }
}

// -------------------------------------------------------------------------------------------------
// 2. Remote Input
// -------------------------------------------------------------------------------------------------
core::Result<void> MacOSRemoteInput::injectMouseMove(int x, int y) {
#ifdef __APPLE__
    CGPoint pt = CGPointMake(x, y);
    CGEventRef event = CGEventCreateMouseEvent(NULL, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
    if (event) {
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Failed to inject mouse move event on macOS");
#else
    (void)x; (void)y;
    return core::Result<void>::ok();
#endif
}

core::Result<void> MacOSRemoteInput::injectMouseButton(MouseButton button, KeyState state, int x, int y) {
#ifdef __APPLE__
    CGPoint pt = CGPointMake(x, y);
    CGEventType type = kCGEventNull;
    CGMouseButton cgBtn = kCGMouseButtonLeft;

    if (button == MouseButton::Left) {
        cgBtn = kCGMouseButtonLeft;
        type = (state == KeyState::Down) ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
    } else if (button == MouseButton::Right) {
        cgBtn = kCGMouseButtonRight;
        type = (state == KeyState::Down) ? kCGEventRightMouseDown : kCGEventRightMouseUp;
    } else {
        cgBtn = kCGMouseButtonCenter;
        type = (state == KeyState::Down) ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
    }

    CGEventRef event = CGEventCreateMouseEvent(NULL, type, pt, cgBtn);
    if (event) {
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Failed to inject mouse button event on macOS");
#else
    (void)button; (void)state; (void)x; (void)y;
    return core::Result<void>::ok();
#endif
}

core::Result<void> MacOSRemoteInput::injectKey(uint32_t virtualKey, KeyState state) {
#ifdef __APPLE__
    CGEventRef event = CGEventCreateKeyboardEvent(NULL, static_cast<CGKeyCode>(virtualKey), state == KeyState::Down);
    if (event) {
        CGEventPost(kCGHIDEventTap, event);
        CFRelease(event);
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Failed to inject keyboard event on macOS");
#else
    (void)virtualKey; (void)state;
    return core::Result<void>::ok();
#endif
}

core::Result<void> MacOSRemoteInput::injectText(std::string_view text) {
#ifdef __APPLE__
    for (char c : text) {
        UniChar uc = static_cast<UniChar>(c);
        CGEventRef down = CGEventCreateKeyboardEvent(NULL, 0, true);
        if (down) {
            CGEventKeyboardSetUnicodeString(down, 1, &uc);
            CGEventPost(kCGHIDEventTap, down);
            CFRelease(down);
        }
        CGEventRef up = CGEventCreateKeyboardEvent(NULL, 0, false);
        if (up) {
            CGEventKeyboardSetUnicodeString(up, 1, &uc);
            CGEventPost(kCGHIDEventTap, up);
            CFRelease(up);
        }
    }
    return core::Result<void>::ok();
#else
    (void)text;
    return core::Result<void>::ok();
#endif
}

core::Result<void> MacOSRemoteInput::injectScroll(int deltaX, int deltaY, int x, int y) {
#ifdef __APPLE__
    (void)x; (void)y;
    // CG scroll units: positive = up/right. Console sends WHEEL_DELTA (120/notch).
    int32_t v = static_cast<int32_t>(deltaY / 120);
    int32_t h = static_cast<int32_t>(deltaX / 120);
    if (v == 0 && h == 0) return core::Result<void>::ok();
    CGEventRef ev = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 2, v, h);
    if (ev) {
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
        return core::Result<void>::ok();
    }
    return core::Result<void>::err("Failed to inject scroll event on macOS");
#else
    (void)deltaX; (void)deltaY; (void)x; (void)y;
    return core::Result<void>::ok();
#endif
}

// -------------------------------------------------------------------------------------------------
// 3. Clipboard Control
// -------------------------------------------------------------------------------------------------
core::Result<void> MacOSClipboardControl::lockClipboard() {
    m_isLocked = true;
    return clearClipboard();
}

core::Result<void> MacOSClipboardControl::unlockClipboard() {
    m_isLocked = false;
    return core::Result<void>::ok();
}

bool MacOSClipboardControl::isClipboardLocked() const noexcept { return m_isLocked; }

core::Result<void> MacOSClipboardControl::clearClipboard() {
#ifdef __APPLE__
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
    }
#endif
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText.clear();
    return core::Result<void>::ok();
}

core::Result<std::string> MacOSClipboardControl::getText() {
#ifdef __APPLE__
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        NSString *str = [pb stringForType:NSPasteboardTypeString];
        if (str) {
            return core::Result<std::string>::ok(std::string([str UTF8String]));
        }
    }
#endif
    std::lock_guard<std::mutex> lock(m_mutex);
    return core::Result<std::string>::ok(m_clipboardText);
}

core::Result<void> MacOSClipboardControl::setText(std::string_view text) {
    if (m_isLocked) return core::Result<void>::err("Clipboard is locked by policy");
#ifdef __APPLE__
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        NSString *str = [NSString stringWithUTF8String:std::string(text).c_str()];
        [pb setString:str forType:NSPasteboardTypeString];
    }
#endif
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clipboardText = std::string(text);
    return core::Result<void>::ok();
}

// -------------------------------------------------------------------------------------------------
// 4. App Restriction
// -------------------------------------------------------------------------------------------------
MacOSAppRestriction::MacOSAppRestriction() = default;
MacOSAppRestriction::~MacOSAppRestriction() { (void)clearRestrictions(); }

core::Result<void> MacOSAppRestriction::applyRestrictions(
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
    m_workerThread = std::thread(&MacOSAppRestriction::monitorWorker, this);
    return core::Result<void>::ok();
}

core::Result<void> MacOSAppRestriction::clearRestrictions() {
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

bool MacOSAppRestriction::administratorOverrideRelease() {
    bool wasActive = m_isActive.load();
    if (wasActive) {
        m_stopRequested = true;
        m_isActive = false;
        if (m_workerThread.joinable()) {
            m_workerThread.join();
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_blockAppSwitching = false;
        core::Logger::instance().warn("Administrator override: all application restrictions forcefully released.");
    }
    return wasActive;
}

bool MacOSAppRestriction::isRestrictionActive() const noexcept { return m_isActive; }

void MacOSAppRestriction::monitorWorker() {
    while (!m_stopRequested) {
#ifdef __APPLE__
        @autoreleasepool {
            NSArray<NSRunningApplication*> *apps = [[NSWorkspace sharedWorkspace] runningApplications];
            std::vector<std::string> blocked;
            std::vector<std::string> allowed;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                blocked = m_blockedApps;
                allowed = m_allowedApps;
            }

            // Protected system apps that should never be terminated
            static const std::vector<std::string> protectedApps = {
                "Finder", "Dock", "WindowServer", "loginwindow",
                "kernel_task", "launchd", "syslogd", "UserEventAgent",
                "cfprefsd", "distnoted", "nsurlsessiond", "cloudd",
                "kms-agent", "kms-server", "kms-console"
            };

            for (NSRunningApplication *app in apps) {
                if (app.terminated) continue;
                NSString *name = app.localizedName;
                NSString *bundleId = app.bundleIdentifier;
                std::string appNameStr = name ? [name UTF8String] : "";
                std::string bundleStr = bundleId ? [bundleId UTF8String] : "";

                // Skip protected apps
                bool isProtected = false;
                for (const auto& p : protectedApps) {
                    if (appNameStr.find(p) != std::string::npos) {
                        isProtected = true;
                        break;
                    }
                }
                if (isProtected) continue;

                bool terminate = false;
                
                // Check explicit blacklist first (highest priority)
                for (const auto& b : blocked) {
                    if (appNameStr.find(b) != std::string::npos || (!bundleStr.empty() && bundleStr.find(b) != std::string::npos)) {
                        terminate = true;
                        break;
                    }
                }

                // Check whitelist if not blocked and whitelist is configured
                if (!terminate && !allowed.empty()) {
                    bool isAllowed = false;
                    for (const auto& a : allowed) {
                        if (appNameStr.find(a) != std::string::npos || (!bundleStr.empty() && bundleStr.find(a) != std::string::npos)) {
                            isAllowed = true;
                            break;
                        }
                    }
                    if (!isAllowed) {
                        terminate = true;
                    }
                }

                if (terminate) {
                    // Try hiding first, then terminate if it comes back
                    [app hide];
                    // Give a brief moment to see if it hides gracefully
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if (!app.isHidden) {
                        [app terminate];
                    }
                }
            }
            
            // If app switching blocking is requested, we would use NSApplicationPresentationOptions
            // but this requires the agent to be running as a GUI application in the user session.
            // A root daemon cannot manipulate the user's NSApplication. If the agent runs as a
            // LaunchAgent in the user session, it could call:
            // [[NSApplication sharedApplication] setPresentationOptions:
            //     NSApplicationPresentationDisableProcessSwitching | NSApplicationPresentationAutoHideDock];
            // For now, we rely on the process monitoring above.
        }
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

// -------------------------------------------------------------------------------------------------
// 5. System Info
// -------------------------------------------------------------------------------------------------
std::string MacOSSystemInfo::getHostname() {
#ifdef __APPLE__
    char hostname[256] = {0};
    if (gethostname(hostname, sizeof(hostname) - 1) == 0) {
        return std::string(hostname);
    }
#endif
    return "macOS-LabStation";
}

std::vector<std::string> MacOSSystemInfo::getMacAddresses() {
    std::vector<std::string> macs;
#ifdef __APPLE__
    struct ifaddrs *ifap = nullptr;
    if (getifaddrs(&ifap) == 0) {
        for (struct ifaddrs *cur = ifap; cur != nullptr; cur = cur->ifa_next) {
            if (cur->ifa_addr != nullptr && cur->ifa_addr->sa_family == AF_LINK) {
                auto *sdl = reinterpret_cast<struct sockaddr_dl*>(cur->ifa_addr);
                if (sdl->sdl_type == IFT_ETHER && sdl->sdl_alen == 6) {
                    unsigned char *cp = reinterpret_cast<unsigned char*>(LLADDR(sdl));
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                                  cp[0], cp[1], cp[2], cp[3], cp[4], cp[5]);
                    macs.push_back(buf);
                }
            }
        }
        freeifaddrs(ifap);
    }
#endif
    return macs;
}

std::vector<std::string> MacOSSystemInfo::getIpAddresses() {
    std::vector<std::string> ips;
#ifdef __APPLE__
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

core::OperatingSystemType MacOSSystemInfo::getOsType() { return core::OperatingSystemType::MacOS; }

std::string MacOSSystemInfo::getOsVersion() {
#ifdef __APPLE__
    @autoreleasepool {
        NSOperatingSystemVersion v = [[NSProcessInfo processInfo] operatingSystemVersion];
        return "macOS " + std::to_string(v.majorVersion) + "." + std::to_string(v.minorVersion) + "." + std::to_string(v.patchVersion);
    }
#else
    return "macOS Sonoma 14.x";
#endif
}

std::string MacOSSystemInfo::getCpuArchitecture() {
#ifdef __APPLE__
    char arch[64] = {0};
    size_t len = sizeof(arch);
    if (sysctlbyname("hw.machine", arch, &len, nullptr, 0) == 0) {
        return std::string(arch);
    }
#endif
    return "ARM64";
}

core::DeviceCapabilities MacOSSystemInfo::getCapabilities() {
    core::DeviceCapabilities caps{};
#ifdef __APPLE__
    caps.canCaptureScreen = CGPreflightScreenCaptureAccess();
    caps.canInjectKeyboard = AXIsProcessTrusted();
    caps.canInjectMouse = caps.canInjectKeyboard;
    caps.canRestrictAppSwitching = true;
    caps.canBlockClipboard = true;
    caps.canLockScreen = true;
    caps.canEnumerateProcesses = true;
    caps.canTerminateProcess = (geteuid() == 0);
    caps.hasAdminPrivileges = (geteuid() == 0);
#endif
    return caps;
}

// -------------------------------------------------------------------------------------------------
// 6. Process Manager
// -------------------------------------------------------------------------------------------------
std::vector<ProcessItem> MacOSProcessManager::getRunningProcesses() {
    std::vector<ProcessItem> items;
#ifdef __APPLE__
    @autoreleasepool {
        NSArray<NSRunningApplication*> *apps = [[NSWorkspace sharedWorkspace] runningApplications];
        for (NSRunningApplication *app in apps) {
            ProcessItem item;
            item.pid = static_cast<uint32_t>(app.processIdentifier);
            NSString *name = app.localizedName;
            item.processName = name ? [name UTF8String] : "Unknown";
            NSURL *url = app.executableURL;
            item.executablePath = url ? [[url path] UTF8String] : "";
            items.push_back(item);
        }
    }
#else
    items.push_back(ProcessItem{ .pid = 1, .processName = "launchd", .executablePath = "/sbin/launchd" });
    items.push_back(ProcessItem{ .pid = 501, .processName = "Finder", .executablePath = "/System/Library/CoreServices/Finder.app" });
#endif
    return items;
}

core::Result<void> MacOSProcessManager::terminateProcess(uint32_t pid) {
#ifdef __APPLE__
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

bool MacOSProcessManager::isProcessRunning(std::string_view processName) {
    auto procs = getRunningProcesses();
    for (const auto& p : procs) {
        if (p.processName == processName) return true;
    }
    return false;
}

// -------------------------------------------------------------------------------------------------
// 7. Permissions
// -------------------------------------------------------------------------------------------------
bool MacOSPermissions::hasScreenRecordingPermission() {
#ifdef __APPLE__
    return CGPreflightScreenCaptureAccess();
#else
    return true;
#endif
}

bool MacOSPermissions::hasAccessibilityPermission() {
#ifdef __APPLE__
    return AXIsProcessTrusted();
#else
    return true;
#endif
}

bool MacOSPermissions::isRunningAsAdministrator() {
#ifdef __APPLE__
    return (geteuid() == 0);
#else
    return true;
#endif
}

core::Result<void> MacOSPermissions::requestPermissions() {
#ifdef __APPLE__
    // Do NOT call CGRequestScreenCaptureAccess() or AXIsProcessTrustedWithOptions() here,
    // as they trigger OS permission dialogs which must not be shown from a background service.
    // Instead, report the missing permissions so the agent can log actionable guidance.
    std::vector<std::string> missing;
    if (!CGPreflightScreenCaptureAccess()) {
        missing.push_back("Screen Recording (System Settings > Privacy & Security > Screen Recording)");
    }
    if (!AXIsProcessTrusted()) {
        missing.push_back("Accessibility (System Settings > Privacy & Security > Accessibility)");
    }
    if (geteuid() != 0) {
        missing.push_back("Administrator (root) privileges");
    }
    if (!missing.empty()) {
        std::string msg = "Missing permissions: ";
        for (size_t i = 0; i < missing.size(); ++i) {
            if (i > 0) msg += ", ";
            msg += missing[i];
        }
        msg += ". Grant them in System Settings and restart the agent.";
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
core::Result<void> MacOSSessionManager::lockScreen(std::string_view lockMessage) {
    std::string lockMsg;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        lockMsg = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
        m_lockMessage = lockMsg;
        m_isLocked = true;
    }
    
    core::Logger::instance().info("macOS Session locked: " + lockMsg);
#ifdef __APPLE__
    // 1. Display AppKit topmost fullscreen Lock Curtain (on main thread)
    // Capture lockMsg by value to avoid lambda capture issues
    std::string capturedMsg = lockMsg;
    MacOSSessionManager* selfPtr = this;
    
    dispatch_async(dispatch_get_main_queue(), ^{
        // Synchronize access to m_curtainWindow
        {
            std::lock_guard<std::mutex> lock(selfPtr->m_mutex);
            if (selfPtr->m_curtainWindow) {
                NSWindow *oldCurtain = (__bridge_transfer NSWindow*)selfPtr->m_curtainWindow;
                [oldCurtain orderOut:nil];
                [oldCurtain close];
                selfPtr->m_curtainWindow = nullptr;
            }
        }

        NSRect screenRect = [[NSScreen mainScreen] frame];
        NSWindow *curtain = [[NSWindow alloc] initWithContentRect:screenRect
                                                        styleMask:NSWindowStyleMaskBorderless
                                                          backing:NSBackingStoreBuffered
                                                            defer:NO];
        [curtain setLevel:NSScreenSaverWindowLevel];
        [curtain setBackgroundColor:[NSColor colorWithRed:15.0/255.0 green:23.0/255.0 blue:42.0/255.0 alpha:1.0]]; // #0F172A
        [curtain setOpaque:YES];
        [curtain setHidesOnDeactivate:NO];

        NSTextField *titleField = [[NSTextField alloc] initWithFrame:NSMakeRect(50, screenRect.size.height / 2 + 60, screenRect.size.width - 100, 50)];
        [titleField setStringValue:@"KARUNYA MONITORING SYSTEM"];
        [titleField setFont:[NSFont boldSystemFontOfSize:32]];
        [titleField setTextColor:[NSColor whiteColor]];
        [titleField setAlignment:NSTextAlignmentCenter];
        [titleField setBezeled:NO];
        [titleField setDrawsBackground:NO];
        [titleField setEditable:NO];
        [titleField setSelectable:NO];

        NSTextField *subField = [[NSTextField alloc] initWithFrame:NSMakeRect(50, screenRect.size.height / 2, screenRect.size.width - 100, 40)];
        [subField setStringValue:@"[ WORKSTATION LOCKED BY INSTRUCTOR ]"];
        [subField setFont:[NSFont boldSystemFontOfSize:22]];
        [subField setTextColor:[NSColor colorWithRed:239.0/255.0 green:68.0/255.0 blue:68.0/255.0 alpha:1.0]]; // Red
        [subField setAlignment:NSTextAlignmentCenter];
        [subField setBezeled:NO];
        [subField setDrawsBackground:NO];
        [subField setEditable:NO];
        [subField setSelectable:NO];

        NSTextField *msgField = [[NSTextField alloc] initWithFrame:NSMakeRect(80, screenRect.size.height / 2 - 80, screenRect.size.width - 160, 60)];
        [msgField setStringValue:[NSString stringWithUTF8String:capturedMsg.c_str()]];
        [msgField setFont:[NSFont systemFontOfSize:18]];
        [msgField setTextColor:[NSColor colorWithRed:203.0/255.0 green:213.0/255.0 blue:225.0/255.0 alpha:1.0]]; // Slate 300
        [msgField setAlignment:NSTextAlignmentCenter];
        [msgField setBezeled:NO];
        [msgField setDrawsBackground:NO];
        [msgField setEditable:NO];
        [msgField setSelectable:NO];

        [[curtain contentView] addSubview:titleField];
        [[curtain contentView] addSubview:subField];
        [[curtain contentView] addSubview:msgField];

        [curtain makeKeyAndOrderFront:nil];
        
        {
            std::lock_guard<std::mutex> lock(selfPtr->m_mutex);
            selfPtr->m_curtainWindow = (void*)CFBridgingRetain(curtain);
        }
    });

    // 2. Invoke macOS display sleep (fork outside lock to prevent deadlock)
    pid_t pid = fork();
    if (pid == 0) {
        int devNull = open("/dev/null", O_RDWR);
        if (devNull >= 0) {
            dup2(devNull, STDOUT_FILENO);
            dup2(devNull, STDERR_FILENO);
            close(devNull);
        }
        execlp("/usr/bin/pmset", "pmset", "displaysleepnow", (char*)nullptr);
        _exit(1);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Unsupported on non-macOS");
#endif
}

core::Result<void> MacOSSessionManager::unlockScreen() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_isLocked = false;
    }
    
#ifdef __APPLE__
    // Move curtainWindow on main thread to prevent races
    dispatch_async(dispatch_get_main_queue(), ^{
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_curtainWindow) {
            NSWindow *curtain = (__bridge_transfer NSWindow*)m_curtainWindow;
            m_curtainWindow = nullptr;
            [curtain orderOut:nil];
            [curtain close];
        }
    });
#endif
    core::Logger::instance().info("macOS Session unlocked.");
    return core::Result<void>::ok();
}

bool MacOSSessionManager::isScreenLocked() const noexcept { return m_isLocked; }

core::Result<void> MacOSSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    core::Logger::instance().info("[macOS Broadcast Alert] " + std::string(title) + ": " + std::string(body));
#ifdef __APPLE__
    @autoreleasepool {
        NSString *titleStr = [NSString stringWithUTF8String:std::string(title).c_str()];
        NSString *bodyStr = [NSString stringWithUTF8String:std::string(body).c_str()];
        
        dispatch_async(dispatch_get_main_queue(), ^{
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:titleStr];
            [alert setInformativeText:bodyStr];
            [alert addButtonWithTitle:@"Dismiss"];
            
            // Use non-blocking completion handler instead of runModal to prevent main queue blockage
            [alert beginSheetModalForWindow:nil completionHandler:^(NSModalResponse response) {
                (void)response;
                [alert release];
            }];
        });
    }
#endif
    return core::Result<void>::ok();
}

} // namespace kms::platform::macos
