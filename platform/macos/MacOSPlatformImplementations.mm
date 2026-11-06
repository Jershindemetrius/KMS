#include "MacOSPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <algorithm>
#include <set>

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
static bool ensureAccessibilityPermission() {
#ifdef __APPLE__
    return AXIsProcessTrusted();
#else
    return true;
#endif
}

core::Result<void> MacOSRemoteInput::injectMouseMove(int x, int y) {
#ifdef __APPLE__
    if (!ensureAccessibilityPermission()) {
        return core::Result<void>::err("Accessibility permission not granted for remote input. Please allow KMS in System Settings -> Privacy & Security -> Accessibility.");
    }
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
    if (!ensureAccessibilityPermission()) {
        return core::Result<void>::err("Accessibility permission not granted for remote input. Please allow KMS in System Settings -> Privacy & Security -> Accessibility.");
    }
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
    if (!ensureAccessibilityPermission()) {
        return core::Result<void>::err("Accessibility permission not granted for remote input. Please allow KMS in System Settings -> Privacy & Security -> Accessibility.");
    }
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
    if (!ensureAccessibilityPermission()) {
        return core::Result<void>::err("Accessibility permission not granted for remote input. Please allow KMS in System Settings -> Privacy & Security -> Accessibility.");
    }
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
    if (!ensureAccessibilityPermission()) {
        return core::Result<void>::err("Accessibility permission not granted for remote input. Please allow KMS in System Settings -> Privacy & Security -> Accessibility.");
    }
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

std::vector<std::string> MacOSAppRestriction::getBlockedApps() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_blockedApps;
}

std::vector<std::string> MacOSAppRestriction::getAllowedApps() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_allowedApps;
}

bool MacOSAppRestriction::isAppSwitchingBlocked() const noexcept {
    return m_blockAppSwitching;
}

static bool matchesRule(std::string_view rule, std::string_view bundleId, std::string_view appName) {
    if (rule.empty()) return false;

    // 1. Check bundle identifier (preferred match)
    if (!bundleId.empty()) {
        if (core::iequals(rule, bundleId)) return true;
        // Check wildcard prefix e.g. "com.apple.*"
        if (rule.back() == '*') {
            std::string_view prefix = rule.substr(0, rule.size() - 1);
            if (bundleId.size() >= prefix.size() && core::iequals(prefix, bundleId.substr(0, prefix.size()))) {
                return true;
            }
        }
    }

    // 2. Application Name exact match (case-insensitive, no unsafe arbitrary substring)
    if (!appName.empty()) {
        if (core::iequals(rule, appName)) return true;
        // Strip ".app" extension if present on either rule or appName
        std::string_view ruleNoApp = rule;
        if (ruleNoApp.size() > 4 && ruleNoApp.substr(ruleNoApp.size() - 4) == ".app") {
            ruleNoApp = ruleNoApp.substr(0, ruleNoApp.size() - 4);
        }
        std::string_view appNoApp = appName;
        if (appNoApp.size() > 4 && appNoApp.substr(appNoApp.size() - 4) == ".app") {
            appNoApp = appNoApp.substr(0, appNoApp.size() - 4);
        }
        if (core::iequals(ruleNoApp, appNoApp)) return true;
    }

    return false;
}

bool MacOSAppRestriction::shouldTerminateApp(
    std::string_view bundleId,
    std::string_view appName,
    uint32_t pid,
    const std::vector<std::string>& blockedList,
    const std::vector<std::string>& allowedList
) {
    // 1. Protected system processes and KMS agent self-protection
    if (pid <= 1 || pid == static_cast<uint32_t>(getpid())) {
        return false;
    }

    static const char* const kProtectedBundles[] = {
        "com.apple.finder",
        "com.apple.dock",
        "com.apple.loginwindow",
        "com.apple.WindowManager",
        "com.apple.systemuiserver",
        "com.apple.controlcenter",
        "com.apple.notificationcenterui",
        "com.apple.screencapture",
        "com.apple.Spotlight"
    };
    for (const char* b : kProtectedBundles) {
        if (core::iequals(bundleId, b)) return false;
    }

    static const char* const kProtectedNames[] = {
        "Finder", "Dock", "loginwindow", "WindowServer", "SystemUIServer",
        "ControlCenter", "kms-agent", "kms-console", "launchd"
    };
    for (const char* n : kProtectedNames) {
        if (core::iequals(appName, n)) return false;
    }

    // 2. Block-list enforcement (highest priority)
    for (const auto& b : blockedList) {
        if (matchesRule(b, bundleId, appName)) {
            return true;
        }
    }

    // 3. Allow-list enforcement (if configured)
    if (!allowedList.empty()) {
        bool isAllowed = false;
        for (const auto& a : allowedList) {
            if (matchesRule(a, bundleId, appName)) {
                isAllowed = true;
                break;
            }
        }
        if (!isAllowed) {
            return true; // Not in allowed list -> terminate
        }
    }

    return false;
}

core::Result<void> MacOSAppRestriction::applyRestrictions(
    const std::vector<std::string>& blockedApps,
    const std::vector<std::string>& allowedApps,
    bool blockAppSwitching
) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_blockedApps = blockedApps;
    m_allowedApps = allowedApps;
    m_blockAppSwitching = blockAppSwitching;
    m_stopRequested = false;
    m_isActive = true;

    if (!m_workerThread.joinable()) {
        m_workerThread = std::thread(&MacOSAppRestriction::monitorWorker, this);
    } else {
        m_cv.notify_all();
    }
    return core::Result<void>::ok();
}

core::Result<void> MacOSAppRestriction::clearRestrictions() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_isActive && !m_workerThread.joinable()) {
            return core::Result<void>::ok();
        }
        m_stopRequested = true;
        m_isActive = false;
        m_blockedApps.clear();
        m_allowedApps.clear();
        m_blockAppSwitching = false;
    }
    m_cv.notify_all();
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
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
    while (!m_stopRequested.load()) {
#ifdef __APPLE__
        @autoreleasepool {
            std::vector<std::string> blocked;
            std::vector<std::string> allowed;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                blocked = m_blockedApps;
                allowed = m_allowedApps;
            }

            if (!blocked.empty() || !allowed.empty()) {
                NSArray<NSRunningApplication*> *apps = [[NSWorkspace sharedWorkspace] runningApplications];
                for (NSRunningApplication *app in apps) {
                    if (app.terminated) continue;

                    // Allow-list enforcement targets regular user applications.
                    // Background daemons with prohibited activation are exempted from allow-list
                    // unless explicitly blocked.
                    if (app.activationPolicy == NSApplicationActivationPolicyProhibited && !allowed.empty()) {
                        bool explicitlyBlocked = false;
                        NSString *bid = app.bundleIdentifier;
                        NSString *name = app.localizedName;
                        std::string bStr = bid ? [bid UTF8String] : "";
                        std::string nStr = name ? [name UTF8String] : "";
                        for (const auto& b : blocked) {
                            if (matchesRule(b, bStr, nStr)) {
                                explicitlyBlocked = true;
                                break;
                            }
                        }
                        if (!explicitlyBlocked) continue;
                    }

                    NSString *name = app.localizedName;
                    NSString *bundleId = app.bundleIdentifier;
                    std::string appNameStr = name ? [name UTF8String] : "";
                    std::string bundleStr = bundleId ? [bundleId UTF8String] : "";
                    uint32_t pid = static_cast<uint32_t>(app.processIdentifier);

                    if (shouldTerminateApp(bundleStr, appNameStr, pid, blocked, allowed)) {
                        core::Logger::instance().warn(
                            "[MacOSAppRestriction] Enforcing policy: terminating unauthorized application "" +
                            appNameStr + "" (" + bundleStr + ", PID: " + std::to_string(pid) + ")"
                        );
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
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait_for(lock, std::chrono::milliseconds(500), [this] {
            return m_stopRequested.load();
        });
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
        std::set<std::string> seen;
        for (struct ifaddrs *cur = ifap; cur != nullptr; cur = cur->ifa_next) {
            if (cur->ifa_addr == nullptr) continue;
            // Skip loopback interfaces
            if ((cur->ifa_flags & IFF_LOOPBACK) != 0) continue;
            // Only examine AF_LINK interfaces
            if (cur->ifa_addr->sa_family == AF_LINK) {
                auto *sdl = reinterpret_cast<struct sockaddr_dl*>(cur->ifa_addr);
                if (sdl->sdl_type == IFT_ETHER && sdl->sdl_alen == 6) {
                    unsigned char *cp = reinterpret_cast<unsigned char*>(LLADDR(sdl));
                    // Skip multicast/broadcast addresses (least significant bit of first octet is 1)
                    if ((cp[0] & 0x01) != 0) continue;

                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
                                  cp[0], cp[1], cp[2], cp[3], cp[4], cp[5]);
                    std::string norm = core::normalizeMac(buf);
                    // Filter out invalid/zero/broadcast and remove duplicates
                    if (!norm.empty() && seen.insert(norm).second) {
                        macs.push_back(norm);
                    }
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
    bool screenOk = hasScreenRecordingPermission();
    if (!screenOk) {
        CGRequestScreenCaptureAccess();
    }

    bool a11yOk = hasAccessibilityPermission();
    if (!a11yOk) {
        NSDictionary *options = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
        AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    }

    // Recheck current state
    screenOk = hasScreenRecordingPermission();
    a11yOk = hasAccessibilityPermission();

    if (screenOk && a11yOk) {
        return core::Result<void>::ok();
    }

    std::string missing;
    if (!screenOk) missing += "[Screen Recording] ";
    if (!a11yOk) missing += "[Accessibility] ";

    return core::Result<void>::err(
        "Missing required macOS permissions: " + missing +
        "- Please grant permissions in System Settings -> Privacy & Security and restart the agent."
    );
#else
    return core::Result<void>::ok();
#endif
}

// -------------------------------------------------------------------------------------------------
// 8. Session Manager
// -------------------------------------------------------------------------------------------------
struct SessionContext {
    std::atomic<uint64_t> actionSeq{0};
    std::atomic<bool> isLocked{false};
    std::atomic<bool> isDestroyed{false};
    std::mutex stateMutex;
    std::string lockMessage;
    std::vector<void*> curtainWindows;
};

MacOSSessionManager::MacOSSessionManager()
    : m_context(std::make_shared<SessionContext>()) {}

MacOSSessionManager::~MacOSSessionManager() {
    if (m_context) {
        m_context->isDestroyed.store(true);
        std::weak_ptr<SessionContext> weakCtx = m_context;
        auto cleanupBlock = ^{
            auto ctx = weakCtx.lock();
            if (!ctx) return;
            std::lock_guard<std::mutex> lock(ctx->stateMutex);
            for (void* winPtr : ctx->curtainWindows) {
                if (winPtr) {
#if __has_feature(objc_arc)
                    NSWindow *win = (__bridge_transfer NSWindow*)winPtr;
#else
                    NSWindow *win = (NSWindow*)winPtr;
#endif
                    [win orderOut:nil];
                    [win close];
#if !__has_feature(objc_arc)
                    CFRelease((CFTypeRef)win);
#endif
                }
            }
            ctx->curtainWindows.clear();
        };

        if ([NSThread isMainThread]) {
            cleanupBlock();
        } else {
            dispatch_async(dispatch_get_main_queue(), cleanupBlock);
        }
    }
}

core::Result<void> MacOSSessionManager::lockScreen(std::string_view lockMessage) {
    if (!m_context) return core::Result<void>::err("Session context uninitialized");

    std::string lockMsg = lockMessage.empty() ? "Workstation locked by instructor" : std::string(lockMessage);
    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(m_context->stateMutex);
        m_context->isLocked.store(true);
        m_context->lockMessage = lockMsg;
        seq = ++m_context->actionSeq;
    }

    core::Logger::instance().info("macOS Session locked: " + lockMsg);
#ifdef __APPLE__
    std::weak_ptr<SessionContext> weakCtx = m_context;

    auto lockBlock = ^{
        auto ctx = weakCtx.lock();
        if (!ctx || ctx->isDestroyed.load()) return;

        std::lock_guard<std::mutex> lock(ctx->stateMutex);
        // Deterministic ordering: Discard if a newer unlock or lock arrived
        if (ctx->actionSeq.load() != seq || !ctx->isLocked.load()) {
            return;
        }

        // Close any existing curtain windows to prevent duplicates
        for (void* winPtr : ctx->curtainWindows) {
            if (winPtr) {
#if __has_feature(objc_arc)
                NSWindow *oldCurtain = (__bridge_transfer NSWindow*)winPtr;
#else
                NSWindow *oldCurtain = (NSWindow*)winPtr;
#endif
                [oldCurtain orderOut:nil];
                [oldCurtain close];
#if !__has_feature(objc_arc)
                CFRelease((CFTypeRef)oldCurtain);
#endif
            }
        }
        ctx->curtainWindows.clear();

        // Enumerate all active displays
        NSArray<NSScreen*> *screens = [NSScreen screens];
        if (!screens || screens.count == 0) {
            screens = [NSArray arrayWithObject:[NSScreen mainScreen]];
        }

        for (NSScreen *screen in screens) {
            NSRect screenRect = [screen frame];
            NSWindow *curtain = [[NSWindow alloc] initWithContentRect:screenRect
                                                            styleMask:NSWindowStyleMaskBorderless
                                                              backing:NSBackingStoreBuffered
                                                                defer:NO];
            [curtain setLevel:NSScreenSaverWindowLevel];
            [curtain setBackgroundColor:[NSColor colorWithRed:15.0/255.0 green:23.0/255.0 blue:42.0/255.0 alpha:1.0]]; // #0F172A
            [curtain setOpaque:YES];
            [curtain setHidesOnDeactivate:NO];
            [curtain setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary];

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
            [msgField setStringValue:[NSString stringWithUTF8String:ctx->lockMessage.c_str()]];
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
            ctx->curtainWindows.push_back((void*)CFBridgingRetain(curtain));
        }
    };

    if ([NSThread isMainThread]) {
        lockBlock();
    } else {
        dispatch_async(dispatch_get_main_queue(), lockBlock);
    }
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Unsupported on non-macOS");
#endif
}

core::Result<void> MacOSSessionManager::unlockScreen() {
    if (!m_context) return core::Result<void>::err("Session context uninitialized");

    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(m_context->stateMutex);
        m_context->isLocked.store(false);
        seq = ++m_context->actionSeq;
    }

    core::Logger::instance().info("macOS Session unlocked.");
#ifdef __APPLE__
    std::weak_ptr<SessionContext> weakCtx = m_context;

    auto unlockBlock = ^{
        auto ctx = weakCtx.lock();
        if (!ctx) return;

        std::lock_guard<std::mutex> lock(ctx->stateMutex);
        // Deterministic ordering: Discard if a newer action occurred
        if (ctx->actionSeq.load() != seq || ctx->isLocked.load()) {
            return;
        }

        for (void* winPtr : ctx->curtainWindows) {
            if (winPtr) {
#if __has_feature(objc_arc)
                NSWindow *curtain = (__bridge_transfer NSWindow*)winPtr;
#else
                NSWindow *curtain = (NSWindow*)winPtr;
#endif
                [curtain orderOut:nil];
                [curtain close];
#if !__has_feature(objc_arc)
                CFRelease((CFTypeRef)curtain);
#endif
            }
        }
        ctx->curtainWindows.clear();
    };

    if ([NSThread isMainThread]) {
        unlockBlock();
    } else {
        dispatch_async(dispatch_get_main_queue(), unlockBlock);
    }
    return core::Result<void>::ok();
#else
    return core::Result<void>::err("Unsupported on non-macOS");
#endif
}

bool MacOSSessionManager::isScreenLocked() const noexcept {
    return m_context ? m_context->isLocked.load() : false;
}

core::Result<void> MacOSSessionManager::displayBroadcastMessage(std::string_view title, std::string_view body) {
    core::Logger::instance().info("[macOS Broadcast Alert] " + std::string(title) + ": " + std::string(body));
#ifdef __APPLE__
    std::string titleStr = std::string(title);
    std::string bodyStr = std::string(body);

    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            NSAlert *alert = [[NSAlert alloc] init];
            [alert setMessageText:[NSString stringWithUTF8String:titleStr.c_str()]];
            [alert setInformativeText:[NSString stringWithUTF8String:bodyStr.c_str()]];
            [alert addButtonWithTitle:@"Dismiss"];

            NSWindow *targetWindow = [NSApp keyWindow] ? [NSApp keyWindow] : [NSApp mainWindow];
            if (targetWindow) {
                [alert beginSheetModalForWindow:targetWindow completionHandler:^(NSModalResponse) {
#if !__has_feature(objc_arc)
                    [alert release];
#endif
                }];
            } else {
                // Non-blocking presentation: do NOT call [alert runModal] which blocks the main runloop!
                NSWindow *alertWin = [alert window];
                [alertWin setLevel:NSFloatingWindowLevel];
                [alertWin center];
                [alertWin makeKeyAndOrderFront:nil];
                [NSApp activateIgnoringOtherApps:YES];
            }
        }
    });
    return core::Result<void>::ok();
#else
    (void)title; (void)body;
    return core::Result<void>::err("Unsupported on non-macOS");
#endif
}

size_t MacOSSessionManager::getCurtainWindowCount() const {
    if (!m_context) return 0;
    std::lock_guard<std::mutex> lock(m_context->stateMutex);
    return m_context->curtainWindows.size();
}

std::string MacOSSessionManager::getLockMessage() const {
    if (!m_context) return "";
    std::lock_guard<std::mutex> lock(m_context->stateMutex);
    return m_context->lockMessage;
}

} // namespace kms::platform::macos
