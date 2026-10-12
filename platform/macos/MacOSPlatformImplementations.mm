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
@property(nonatomic, assign) std::weak_ptr<kms::platform::macos::CaptureSession>* weakSession;
@end

@implementation KMSScreenStreamOutput
- (void)dealloc {
    if (_weakSession) {
        delete _weakSession;
        _weakSession = nullptr;
    }
#if !__has_feature(objc_arc)
    [super dealloc];
#endif
}

- (void)stream:(SCStream*)stream didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen) return;
    if (!sampleBuffer || !CMSampleBufferIsValid(sampleBuffer)) return;
    if (!self.weakSession) return;

    auto session = self.weakSession->lock();
    if (!session || session->isStopped.load()) return;

    CVImageBufferRef imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!imageBuffer) return;

    CVPixelBufferRef pixelBuffer = (CVPixelBufferRef)imageBuffer;
    if (CVPixelBufferGetPixelFormatType(pixelBuffer) != kCVPixelFormatType_32BGRA) return;

    if (CVPixelBufferLockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return;

    const auto* base = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(pixelBuffer));
    int width = static_cast<int>(CVPixelBufferGetWidth(pixelBuffer));
    int height = static_cast<int>(CVPixelBufferGetHeight(pixelBuffer));
    int stride = static_cast<int>(CVPixelBufferGetBytesPerRow(pixelBuffer));
    size_t size = static_cast<size_t>(stride * height);

    CMTime presentationTime = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
    uint64_t timestampMs = 0;
    if (CMTIME_IS_VALID(presentationTime) && presentationTime.timescale > 0) {
        timestampMs = static_cast<uint64_t>((presentationTime.value * 1000) / presentationTime.timescale);
    } else {
        timestampMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    }

    if (base && width > 0 && height > 0 && stride > 0 && size > 0) {
        session->deliverFrame(base, size, width, height, stride, timestampMs);
    }

    CVPixelBufferUnlockBaseAddress(pixelBuffer, kCVPixelBufferLock_ReadOnly);
}
@end

@interface KMSScreenStreamDelegate : NSObject <SCStreamDelegate>
@property(nonatomic, assign) std::weak_ptr<kms::platform::macos::CaptureSession>* weakSession;
@end

@implementation KMSScreenStreamDelegate
- (void)dealloc {
    if (_weakSession) {
        delete _weakSession;
        _weakSession = nullptr;
    }
#if !__has_feature(objc_arc)
    [super dealloc];
#endif
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    if (!self.weakSession) return;
    auto session = self.weakSession->lock();
    if (!session || session->isStopped.load()) return;

    std::string errDesc = error ? std::string(error.localizedDescription.UTF8String) : "Screen capture stream stopped unexpectedly";
    session->handleUnexpectedStop(errDesc);
}
@end
#endif

namespace kms::platform::macos {

const char* captureLifecycleStateToString(CaptureLifecycleState state) {
    switch (state) {
        case CaptureLifecycleState::Stopped: return "Stopped";
        case CaptureLifecycleState::Starting: return "Starting";
        case CaptureLifecycleState::ActiveWaitingFrame: return "ActiveWaitingFrame";
        case CaptureLifecycleState::ActiveReceiving: return "ActiveReceiving";
        case CaptureLifecycleState::FailedPermission: return "FailedPermission";
        case CaptureLifecycleState::FailedSetup: return "FailedSetup";
        case CaptureLifecycleState::FailedStart: return "FailedStart";
        case CaptureLifecycleState::StoppedUnexpectedly: return "StoppedUnexpectedly";
    }
    return "Unknown";
}

void CaptureSession::notifyStartupResult(CaptureLifecycleState st, core::Result<void> res) {
    {
        std::lock_guard<std::mutex> lock(completionMutex);
        failureState = st;
        if (!res.isOk()) {
            failureMessage = res.error();
        }
        startResult = std::move(res);
        startCompleted.store(true);
    }
    completionCv.notify_all();
}

void CaptureSession::deliverFrame(const uint8_t* data, size_t size, int width, int height, int stride, uint64_t timestampMs) {
    if (isStopped.load()) return;
    if (!data || size == 0 || width <= 0 || height <= 0 || stride <= 0) return;

    if (owner) {
        owner->onFirstFrameReceived();
    }

    CapturedFrame frame;
    frame.buffer.assign(data, data + size);
    frame.width = width;
    frame.height = height;
    frame.stride = stride;
    frame.timestampMs = timestampMs;
    frame.isKeyFrame = true;

    FrameCallback cb;
    {
        std::lock_guard<std::mutex> lock(callbackMutex);
        cb = callback;
    }
    if (cb) {
        cb(frame);
    }
}

void CaptureSession::handleUnexpectedStop(const std::string& errorDescription) {
    if (isStopped.exchange(true)) return;

    bool permissionRevoked = false;
    if (owner && !owner->hasPermission()) {
        permissionRevoked = true;
    }

    CaptureLifecycleState st = permissionRevoked ? CaptureLifecycleState::FailedPermission : CaptureLifecycleState::StoppedUnexpectedly;
    std::string msg = permissionRevoked ? "Screen Recording permission was revoked in System Settings" : errorDescription;

    if (owner) {
        owner->onUnexpectedStop(st, msg);
    }
}

void CaptureSession::stop() {
    isStopped.store(true);
    isCancelled.store(true);
    completionCv.notify_all();

#ifdef __APPLE__
    SCStream* streamToStop = nullptr;
    KMSScreenStreamOutput* outputToClean = nullptr;
    KMSScreenStreamDelegate* delegateToClean = nullptr;
    void* queueToClean = nullptr;
    {
        std::lock_guard<std::mutex> lk(sessionMutex);
        if (stream) {
#if __has_feature(objc_arc)
            streamToStop = (__bridge_transfer SCStream*)stream;
#else
            streamToStop = (SCStream*)stream;
#endif
            stream = nullptr;
        }
        if (output) {
#if __has_feature(objc_arc)
            outputToClean = (__bridge_transfer KMSScreenStreamOutput*)output;
#else
            outputToClean = (KMSScreenStreamOutput*)output;
#endif
            output = nullptr;
        }
        if (delegate) {
#if __has_feature(objc_arc)
            delegateToClean = (__bridge_transfer KMSScreenStreamDelegate*)delegate;
#else
            delegateToClean = (KMSScreenStreamDelegate*)delegate;
#endif
            delegate = nullptr;
        }
        if (sampleQueue) {
            queueToClean = sampleQueue;
            sampleQueue = nullptr;
        }
    }

    if (outputToClean) {
        if (outputToClean.weakSession) {
            delete outputToClean.weakSession;
            outputToClean.weakSession = nullptr;
        }
#if !__has_feature(objc_arc)
        CFRelease((CFTypeRef)outputToClean);
#endif
    }
    if (delegateToClean) {
        if (delegateToClean.weakSession) {
            delete delegateToClean.weakSession;
            delegateToClean.weakSession = nullptr;
        }
#if !__has_feature(objc_arc)
        CFRelease((CFTypeRef)delegateToClean);
#endif
    }

    if (streamToStop) {
        [streamToStop stopCaptureWithCompletionHandler:^(__unused NSError* err) {}];
#if !__has_feature(objc_arc)
        CFRelease((CFTypeRef)streamToStop);
#endif
    }
    if (queueToClean) {
#if !__has_feature(objc_arc)
        CFRelease((CFTypeRef)queueToClean);
#endif
    }
#endif
}

#ifdef __APPLE__
class NativeScreenCaptureKitBackend : public IScreenCaptureBackend {
public:
    bool hasScreenRecordingPermission() override {
        return CGPreflightScreenCaptureAccess();
    }

    void requestScreenRecordingPermission() override {
        CGRequestScreenCaptureAccess();
    }

    void startStream(
        int targetFps, int targetWidth, int targetHeight,
        std::shared_ptr<CaptureSession> session,
        std::function<void(core::Result<void>)> completionHandler
    ) override {
        std::weak_ptr<CaptureSession> weakSession = session;
        [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES completionHandler:^(SCShareableContent* content, NSError* error) {
            auto sess = weakSession.lock();
            if (!sess || sess->isStopped.load()) {
                completionHandler(core::Result<void>::err("Screen capture cancelled"));
                return;
            }

            if (error || !content || content.displays.count == 0) {
                std::string errMsg = "ScreenCaptureKit could not enumerate displays: " + (error ? std::string(error.localizedDescription.UTF8String) : "no display available");
                core::Logger::instance().error(errMsg);
                sess->failureState = CaptureLifecycleState::FailedSetup;
                sess->failureMessage = errMsg;
                completionHandler(core::Result<void>::err(errMsg));
                return;
            }

            SCDisplay* display = content.displays.firstObject;
            SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
            SCStreamConfiguration* configuration = [[SCStreamConfiguration alloc] init];
            configuration.width = targetWidth;
            configuration.height = targetHeight;
            configuration.minimumFrameInterval = CMTimeMake(1, targetFps);
            configuration.pixelFormat = kCVPixelFormatType_32BGRA;
            configuration.queueDepth = 3;
            configuration.showsCursor = YES;

            KMSScreenStreamOutput* output = [[KMSScreenStreamOutput alloc] init];
            output.weakSession = new std::weak_ptr<CaptureSession>(sess);

            KMSScreenStreamDelegate* delegate = [[KMSScreenStreamDelegate alloc] init];
            delegate.weakSession = new std::weak_ptr<CaptureSession>(sess);

            dispatch_queue_t queue = dispatch_queue_create("org.kms.screencapture.samplequeue", DISPATCH_QUEUE_SERIAL);
            SCStream* stream = [[SCStream alloc] initWithFilter:filter configuration:configuration delegate:delegate];

            NSError* outputError = nil;
            if (![stream addStreamOutput:output type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&outputError]) {
                std::string errMsg = "ScreenCaptureKit output setup failed: " + (outputError ? std::string(outputError.localizedDescription.UTF8String) : "unknown error");
                core::Logger::instance().error(errMsg);
                sess->failureState = CaptureLifecycleState::FailedSetup;
                sess->failureMessage = errMsg;
                if (output.weakSession) {
                    delete output.weakSession;
                    output.weakSession = nullptr;
                }
                if (delegate.weakSession) {
                    delete delegate.weakSession;
                    delegate.weakSession = nullptr;
                }
                completionHandler(core::Result<void>::err(errMsg));
                return;
            }

            {
                std::lock_guard<std::mutex> lk(sess->sessionMutex);
                sess->stream = (void*)CFBridgingRetain(stream);
                sess->output = (void*)CFBridgingRetain(output);
                sess->delegate = (void*)CFBridgingRetain(delegate);
                sess->sampleQueue = (void*)CFBridgingRetain(queue);
            }

            [stream startCaptureWithCompletionHandler:^(NSError* startError) {
                auto s = weakSession.lock();
                if (!s || s->isStopped.load()) {
                    completionHandler(core::Result<void>::err("Screen capture stopped during startup"));
                    return;
                }
                if (startError) {
                    std::string startErrMsg = "ScreenCaptureKit start failed: " + std::string(startError.localizedDescription.UTF8String);
                    core::Logger::instance().error(startErrMsg);
                    s->failureState = CaptureLifecycleState::FailedStart;
                    s->failureMessage = startErrMsg;
                    completionHandler(core::Result<void>::err(startErrMsg));
                    return;
                }

                completionHandler(core::Result<void>::ok());
            }];
        }];
    }

    void stopStream(std::shared_ptr<CaptureSession> session) override {
        if (session) {
            session->stop();
        }
    }

    std::vector<ScreenResolution> getAvailableDisplays() override {
        CGDirectDisplayID mainDisplay = CGMainDisplayID();
        size_t w = CGDisplayPixelsWide(mainDisplay);
        size_t h = CGDisplayPixelsHigh(mainDisplay);
        return { ScreenResolution{ .width = static_cast<int>(w), .height = static_cast<int>(h), .refreshRate = 60 } };
    }
};
#endif

// -------------------------------------------------------------------------------------------------
// 1. Screen Capture
// -------------------------------------------------------------------------------------------------
MacOSScreenCapture::MacOSScreenCapture(std::unique_ptr<IScreenCaptureBackend> backend)
    : m_backend(std::move(backend))
{
#ifdef __APPLE__
    if (!m_backend) {
        m_backend = std::make_unique<NativeScreenCaptureKitBackend>();
    }
#endif
}

MacOSScreenCapture::~MacOSScreenCapture() {
    stopCapture();
    onFrameAvailable(nullptr);
}

core::Result<void> MacOSScreenCapture::initialize() {
    if (!m_backend) {
        m_state.store(CaptureLifecycleState::FailedSetup);
        m_lastError = "Screen capture backend is unavailable";
        return core::Result<void>::err(m_lastError);
    }
    if (!m_backend->hasScreenRecordingPermission()) {
        m_state.store(CaptureLifecycleState::FailedPermission);
        m_lastError = "Screen Recording permission not granted (enable in System Settings > Privacy & Security > Screen Recording)";
        return core::Result<void>::err(m_lastError);
    }
    return core::Result<void>::ok();
}

core::Result<void> MacOSScreenCapture::startCapture(int targetFps, int targetWidth, int targetHeight) {
    // 1. Parameter validation
    if (targetFps < 1 || targetFps > 120) {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_state.store(CaptureLifecycleState::Stopped);
        m_lastError = "Invalid capture parameter: targetFps must be between 1 and 120 (received " + std::to_string(targetFps) + ")";
        return core::Result<void>::err(m_lastError);
    }
    if (targetWidth < 16 || targetWidth > 7680 || targetHeight < 16 || targetHeight > 4320) {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_state.store(CaptureLifecycleState::Stopped);
        m_lastError = "Invalid capture parameter: width and height must be positive and within valid display bounds (received "
                      + std::to_string(targetWidth) + "x" + std::to_string(targetHeight) + ")";
        return core::Result<void>::err(m_lastError);
    }

    if (!m_backend) {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_state.store(CaptureLifecycleState::FailedSetup);
        m_lastError = "Screen capture backend is unavailable";
        return core::Result<void>::err(m_lastError);
    }

    // 2. Permission check
    if (!m_backend->hasScreenRecordingPermission()) {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        m_state.store(CaptureLifecycleState::FailedPermission);
        m_lastError = "Screen Recording permission not granted (enable in System Settings > Privacy & Security > Screen Recording)";
        return core::Result<void>::err(m_lastError);
    }

    // 3. Serialize lifecycle & stop existing session if active
    std::shared_ptr<CaptureSession> session;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        std::shared_ptr<CaptureSession> oldSession;
        if (m_currentSession) {
            oldSession = std::move(m_currentSession);
        }
        if (oldSession) {
            if (m_backend) {
                m_backend->stopStream(oldSession);
            } else {
                oldSession->stop();
            }
        }

        m_state.store(CaptureLifecycleState::Starting);
        m_lastError.clear();
        m_targetFps = targetFps;
        m_targetWidth = targetWidth;
        m_targetHeight = targetHeight;

        session = std::make_shared<CaptureSession>();
        session->owner = this;
        session->targetFps = targetFps;
        session->targetWidth = targetWidth;
        session->targetHeight = targetHeight;
        {
            std::lock_guard<std::mutex> cbLock(m_callbackMutex);
            session->callback = m_callback;
        }

        m_currentSession = session;
    }

    // 4. Kick off backend asynchronous start (WITHOUT holding m_lifecycleMutex)
    std::weak_ptr<CaptureSession> weakSession = session;
    m_backend->startStream(targetFps, targetWidth, targetHeight, session, [weakSession](core::Result<void> res) {
        auto s = weakSession.lock();
        if (!s) return;
        if (s->isStopped.load()) return;
        if (res.isOk()) {
            s->notifyStartupResult(CaptureLifecycleState::ActiveWaitingFrame, res);
        } else {
            CaptureLifecycleState failureState = s->failureState != CaptureLifecycleState::Stopped ? s->failureState : CaptureLifecycleState::FailedStart;
            s->notifyStartupResult(failureState, res);
        }
    });

    // 5. Wait for startup completion safely (Deadlock-free!)
    constexpr auto kTimeout = std::chrono::seconds(5);
#ifdef __APPLE__
    if ([NSThread isMainThread]) {
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        while (!session->startCompleted.load() && std::chrono::steady_clock::now() < deadline) {
            if (session->isStopped.load() || session->isCancelled.load()) {
                break;
            }
            @autoreleasepool {
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
            }
        }
    } else {
        std::unique_lock<std::mutex> waitLock(session->completionMutex);
        session->completionCv.wait_for(waitLock, kTimeout, [&] {
            return session->startCompleted.load() || session->isStopped.load() || session->isCancelled.load();
        });
    }
#else
    {
        std::unique_lock<std::mutex> waitLock(session->completionMutex);
        session->completionCv.wait_for(waitLock, kTimeout, [&] {
            return session->startCompleted.load() || session->isStopped.load() || session->isCancelled.load();
        });
    }
#endif

    // 6. Inspect startup result
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);
    if (session->isStopped.load() || session->isCancelled.load()) {
        m_state.store(CaptureLifecycleState::Stopped);
        m_lastError = "Screen capture startup cancelled or stopped";
        return core::Result<void>::err(m_lastError);
    }

    if (!session->startCompleted.load()) {
        // Startup timed out!
        session->stop();
        m_state.store(CaptureLifecycleState::FailedStart);
        m_lastError = "ScreenCaptureKit setup timed out after 5 seconds";
        return core::Result<void>::err(m_lastError);
    }

    if (!session->startResult.isOk()) {
        m_state.store(session->failureState != CaptureLifecycleState::Stopped ? session->failureState : CaptureLifecycleState::FailedStart);
        m_lastError = session->failureMessage.empty() ? session->startResult.error() : session->failureMessage;
        session->stop();
        return core::Result<void>::err(m_lastError);
    }

    // Startup succeeded! Transition to ActiveWaitingFrame only if first frame hasn't already arrived
    CaptureLifecycleState expectedStarting = CaptureLifecycleState::Starting;
    m_state.compare_exchange_strong(expectedStarting, CaptureLifecycleState::ActiveWaitingFrame);
    return core::Result<void>::ok();
}

void MacOSScreenCapture::stopCapture() {
    std::shared_ptr<CaptureSession> sessionToStop;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        if (m_state.load() == CaptureLifecycleState::Stopped && !m_currentSession) {
            return;
        }
        sessionToStop = std::move(m_currentSession);
        m_state.store(CaptureLifecycleState::Stopped);
    }
    if (sessionToStop) {
        if (m_backend) {
            m_backend->stopStream(sessionToStop);
        } else {
            sessionToStop->stop();
        }
    }
}

bool MacOSScreenCapture::isCapturing() const noexcept {
    auto st = m_state.load();
    return st == CaptureLifecycleState::ActiveWaitingFrame || st == CaptureLifecycleState::ActiveReceiving;
}

std::vector<ScreenResolution> MacOSScreenCapture::getAvailableDisplays() const {
    if (m_backend) {
        return m_backend->getAvailableDisplays();
    }
    return {};
}

void MacOSScreenCapture::onFrameAvailable(FrameCallback callback) {
    std::lock_guard<std::mutex> lock(m_callbackMutex);
    m_callback = std::move(callback);
    std::lock_guard<std::mutex> lifecycleLock(m_lifecycleMutex);
    if (m_currentSession) {
        std::lock_guard<std::mutex> cbLock(m_currentSession->callbackMutex);
        m_currentSession->callback = m_callback;
    }
}

CaptureLifecycleState MacOSScreenCapture::getLifecycleState() const noexcept {
    return m_state.load();
}

std::string MacOSScreenCapture::getLastError() const {
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);
    return m_lastError;
}

uint64_t MacOSScreenCapture::getFrameCount() const noexcept {
    return m_frameCount.load();
}

bool MacOSScreenCapture::hasPermission() const noexcept {
    return m_backend ? m_backend->hasScreenRecordingPermission() : false;
}

void MacOSScreenCapture::onFirstFrameReceived() {
    auto current = m_state.load();
    while (current == CaptureLifecycleState::ActiveWaitingFrame || current == CaptureLifecycleState::Starting) {
        if (m_state.compare_exchange_weak(current, CaptureLifecycleState::ActiveReceiving)) {
            core::Logger::instance().info("[MacOSScreenCapture] First frame received, transition to ActiveReceiving");
            break;
        }
    }
    m_frameCount.fetch_add(1, std::memory_order_relaxed);
}

void MacOSScreenCapture::onUnexpectedStop(CaptureLifecycleState failureState, const std::string& errorMsg) {
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);
    m_state.store(failureState);
    m_lastError = errorMsg;
    core::Logger::instance().error("[MacOSScreenCapture] Stream stopped unexpectedly: " + errorMsg);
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

            for (NSRunningApplication *app in apps) {
                if (app.terminated) continue;
                NSString *name = app.localizedName;
                NSString *bundleId = app.bundleIdentifier;
                std::string appNameStr = name ? [name UTF8String] : "";
                std::string bundleStr = bundleId ? [bundleId UTF8String] : "";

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
                    [app terminate];
                }
            }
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
    CGRequestScreenCaptureAccess();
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
#if __has_feature(objc_arc)
                NSWindow *oldCurtain = (__bridge_transfer NSWindow*)selfPtr->m_curtainWindow;
#else
                NSWindow *oldCurtain = (NSWindow*)selfPtr->m_curtainWindow;
#endif
                [oldCurtain orderOut:nil];
                [oldCurtain close];
#if !__has_feature(objc_arc)
                CFRelease((CFTypeRef)oldCurtain);
#endif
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
#if __has_feature(objc_arc)
            NSWindow *curtain = (__bridge_transfer NSWindow*)m_curtainWindow;
#else
            NSWindow *curtain = (NSWindow*)m_curtainWindow;
#endif
            m_curtainWindow = nullptr;
            [curtain orderOut:nil];
            [curtain close];
#if !__has_feature(objc_arc)
            CFRelease((CFTypeRef)curtain);
#endif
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
            
            NSWindow *targetWindow = [NSApp keyWindow] ? [NSApp keyWindow] : [NSApp mainWindow];
            if (targetWindow) {
                [alert beginSheetModalForWindow:targetWindow completionHandler:^(NSModalResponse response) {
                    (void)response;
#if !__has_feature(objc_arc)
                    [alert release];
#endif
                }];
            } else {
                [alert runModal];
#if !__has_feature(objc_arc)
                [alert release];
#endif
            }
        });
    }
#endif
    return core::Result<void>::ok();
}

} // namespace kms::platform::macos
