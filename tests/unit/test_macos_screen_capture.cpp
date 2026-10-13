#ifdef __APPLE__
#include "platform/macos/MacOSPlatformImplementations.hpp"
#include "core/logging/Logger.hpp"
#include <iostream>
#include <cassert>
#include <chrono>
#include <thread>
#include <atomic>
#include <vector>
#include <memory>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace core = kms::core;
using namespace kms::core;
using namespace kms::platform;
using namespace kms::platform::macos;

// =================================================================================================
// Mock Screen Capture Backend for Unit Testing All 18 Lifecycle Conditions
// =================================================================================================
class MockScreenCaptureBackend : public IScreenCaptureBackend {
public:
    std::atomic<bool> permissionGranted{true};
    std::atomic<bool> failStart{false};
    std::atomic<bool> delayStart{false};
    std::atomic<bool> hangStart{false};
    std::chrono::milliseconds startDelayMs{0};
    std::string failureErrorMessage{"Simulated backend startup error"};

    std::atomic<int> startStreamCallCount{0};
    std::atomic<int> stopStreamCallCount{0};

    std::weak_ptr<CaptureSession> lastSession;
    std::function<void(core::Result<void>)> lastCompletionHandler;

    bool hasScreenRecordingPermission() override {
        return permissionGranted.load();
    }

    void requestScreenRecordingPermission() override {
        permissionGranted.store(true);
    }

    void startStream(
        int, int, int,
        std::shared_ptr<CaptureSession> session,
        std::function<void(core::Result<void>)> completionHandler
    ) override {
        startStreamCallCount.fetch_add(1);
        lastSession = session;
        lastCompletionHandler = completionHandler;

        if (hangStart.load()) {
            return; // Intentionally hang to test timeout
        }

        auto trigger = [this, session, completionHandler]() {
            if (failStart.load()) {
                session->failureState = CaptureLifecycleState::FailedStart;
                session->failureMessage = failureErrorMessage;
                completionHandler(core::Result<void>::err(failureErrorMessage));
            } else {
                completionHandler(core::Result<void>::ok());
            }
        };

        if (delayStart.load() && startDelayMs.count() > 0) {
            std::thread([trigger, delay = startDelayMs]() {
                std::this_thread::sleep_for(delay);
                trigger();
            }).detach();
        } else {
            trigger();
        }
    }

    void stopStream(std::shared_ptr<CaptureSession> session) override {
        stopStreamCallCount.fetch_add(1);
        if (session) {
            session->stop();
        }
    }

    std::vector<ScreenResolution> getAvailableDisplays() override {
        return { ScreenResolution{ .width = 1920, .height = 1080, .refreshRate = 60 } };
    }

    void simulateFrameDelivery(const std::vector<uint8_t>& data, int width, int height, int stride) {
        auto sess = lastSession.lock();
        if (sess) {
            sess->deliverFrame(data.data(), data.size(), width, height, stride, 123456789);
        }
    }

    void simulateUnexpectedStreamStop(const std::string& err) {
        auto sess = lastSession.lock();
        if (sess) {
            sess->handleUnexpectedStop(err);
        }
    }
};

// =================================================================================================
// Test 1: Invalid capture parameters
// =================================================================================================
static void test1_InvalidParameters() {
    std::cout << "[TEST] 1. Invalid Capture Parameters...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    MacOSScreenCapture cap(std::move(mock));

    KMS_TEST_CHECK(!cap.startCapture(0, 1280, 720).isOk(), "FPS=0 must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(-5, 1280, 720).isOk(), "Negative FPS must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(200, 1280, 720).isOk(), "FPS > 120 must be rejected");

    KMS_TEST_CHECK(!cap.startCapture(30, 0, 720).isOk(), "Width=0 must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(30, -100, 720).isOk(), "Negative width must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(30, 100000, 720).isOk(), "Excessive width must be rejected");

    KMS_TEST_CHECK(!cap.startCapture(30, 1280, 0).isOk(), "Height=0 must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(30, 1280, -50).isOk(), "Negative height must be rejected");
    KMS_TEST_CHECK(!cap.startCapture(30, 1280, 100000).isOk(), "Excessive height must be rejected");

    KMS_TEST_CHECK(!cap.isCapturing(), "Capture must not be active after parameter rejection");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must remain Stopped");
}

// =================================================================================================
// Test 2: Permission denied
// =================================================================================================
static void test2_PermissionDenied() {
    std::cout << "[TEST] 2. Permission Denied...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->permissionGranted = false;
    auto* mockPtr = mock.get();

    MacOSScreenCapture cap(std::move(mock));
    auto initRes = cap.initialize();
    KMS_TEST_CHECK(!initRes.isOk(), "initialize() must fail when permission denied");

    auto startRes = cap.startCapture(30, 1280, 720);
    KMS_TEST_CHECK(!startRes.isOk(), "startCapture() must fail when permission denied");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::FailedPermission, "State must be FailedPermission");
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false");
    KMS_TEST_CHECK(mockPtr->startStreamCallCount == 0, "Backend startStream must not be called when permission denied");
}

// =================================================================================================
// Test 3: Successful startup
// =================================================================================================
static void test3_SuccessfulStartup() {
    std::cout << "[TEST] 3. Successful Startup...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();

    MacOSScreenCapture cap(std::move(mock));
    auto res = cap.startCapture(30, 1280, 720);
    KMS_TEST_CHECK(res.isOk(), "startCapture() must succeed");
    KMS_TEST_CHECK(cap.isCapturing(), "isCapturing() must be true");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::ActiveWaitingFrame, "State must be ActiveWaitingFrame");
    KMS_TEST_CHECK(mockPtr->startStreamCallCount == 1, "startStream must be called exactly once");

    cap.stopCapture();
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false after stop");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must be Stopped");
}

// =================================================================================================
// Test 4: Startup failure
// =================================================================================================
static void test4_StartupFailure() {
    std::cout << "[TEST] 4. Startup Failure...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->failStart = true;
    mock->failureErrorMessage = "SCStream start failed: window server connection lost";

    MacOSScreenCapture cap(std::move(mock));
    auto res = cap.startCapture(30, 1280, 720);
    KMS_TEST_CHECK(!res.isOk(), "startCapture() must return error on startup failure");
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::FailedStart, "State must be FailedStart");
    KMS_TEST_CHECK(cap.getLastError().find("window server connection lost") != std::string::npos, "Error description must be preserved");
}

// =================================================================================================
// Test 5: Startup timeout (using stop/cancellation simulation)
// =================================================================================================
static void test5_StartupTimeoutAndCancellation() {
    std::cout << "[TEST] 5. Startup Timeout and Cancellation...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->hangStart = true; // Simulates backend hang

    MacOSScreenCapture cap(std::move(mock));
    // Start on worker thread; cancel after 100ms
    std::atomic<bool> threadFinished{false};
    core::Result<void> startResult = core::Result<void>::ok();

    std::thread worker([&]() {
        startResult = cap.startCapture(30, 1280, 720);
        threadFinished.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    // Stop capture while startup is hanging
    cap.stopCapture();

    worker.join();
    KMS_TEST_CHECK(threadFinished.load(), "Worker thread must exit after stopCapture");
    KMS_TEST_CHECK(!startResult.isOk(), "startCapture() must report error on cancellation/timeout");
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must be Stopped");
}

// =================================================================================================
// Test 6: Startup called from the main thread
// =================================================================================================
static void test6_StartupFromMainThread() {
    std::cout << "[TEST] 6. Startup Called from Main Thread...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->delayStart = true;
    mock->startDelayMs = std::chrono::milliseconds(50);

    MacOSScreenCapture cap(std::move(mock));
    // Directly run on current (main) thread
    auto start = std::chrono::steady_clock::now();
    auto res = cap.startCapture(30, 1280, 720);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);

    KMS_TEST_CHECK(res.isOk(), "startCapture() from main thread must succeed");
    KMS_TEST_CHECK(cap.isCapturing(), "isCapturing() must be true");
    KMS_TEST_CHECK(elapsed < std::chrono::seconds(2), "Main thread startup must not hang or deadlock");

    cap.stopCapture();
}

// =================================================================================================
// Test 7: Startup called from a background thread
// =================================================================================================
static void test7_StartupFromBackgroundThread() {
    std::cout << "[TEST] 7. Startup Called from Background Thread...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->delayStart = true;
    mock->startDelayMs = std::chrono::milliseconds(50);

    MacOSScreenCapture cap(std::move(mock));
    core::Result<void> threadRes = core::Result<void>::ok();

    std::thread bg([&]() {
        threadRes = cap.startCapture(30, 1280, 720);
    });
    bg.join();

    KMS_TEST_CHECK(threadRes.isOk(), "startCapture() from background thread must succeed");
    KMS_TEST_CHECK(cap.isCapturing(), "isCapturing() must be true");

    cap.stopCapture();
}

// =================================================================================================
// Test 8: Stop before start
// =================================================================================================
static void test8_StopBeforeStart() {
    std::cout << "[TEST] 8. Stop Before Start...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    MacOSScreenCapture cap(std::move(mock));

    cap.stopCapture(); // Must be completely safe
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must be Stopped");
}

// =================================================================================================
// Test 9: Repeated stop
// =================================================================================================
static void test9_RepeatedStop() {
    std::cout << "[TEST] 9. Repeated Stop...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    MacOSScreenCapture cap(std::move(mock));

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Start must succeed");

    // Sequential repeated stop
    cap.stopCapture();
    cap.stopCapture();
    cap.stopCapture();
    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false after repeated stops");

    // Concurrent repeated stops
    std::vector<std::thread> stopThreads;
    for (int i = 0; i < 8; ++i) {
        stopThreads.emplace_back([&]() {
            cap.stopCapture();
        });
    }
    for (auto& t : stopThreads) {
        t.join();
    }
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must remain Stopped");
}

// =================================================================================================
// Test 10: Repeated start
// =================================================================================================
static void test10_RepeatedStart() {
    std::cout << "[TEST] 10. Repeated Start...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    KMS_TEST_CHECK(cap.startCapture(10, 640, 360).isOk(), "First start must succeed");
    KMS_TEST_CHECK(mockPtr->startStreamCallCount == 1, "Call count should be 1");

    // Second start without stopping first (restart)
    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Restart must succeed");
    KMS_TEST_CHECK(mockPtr->stopStreamCallCount == 1, "Old stream must be stopped before restart");
    KMS_TEST_CHECK(mockPtr->startStreamCallCount == 2, "New stream must be started");
    KMS_TEST_CHECK(cap.isCapturing(), "isCapturing() must remain true");

    // Third start that fails
    mockPtr->failStart = true;
    auto failRes = cap.startCapture(60, 1920, 1080);
    KMS_TEST_CHECK(!failRes.isOk(), "Failed restart must report error");
    KMS_TEST_CHECK(!cap.isCapturing(), "Failed restart must NOT leave object claiming to be active");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::FailedStart, "State must reflect failure");
}

// =================================================================================================
// Test 11: Stop during startup
// =================================================================================================
static void test11_StopDuringStartup() {
    std::cout << "[TEST] 11. Stop During Startup...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    mock->delayStart = true;
    mock->startDelayMs = std::chrono::milliseconds(200);

    MacOSScreenCapture cap(std::move(mock));
    std::atomic<bool> startReturned{false};
    core::Result<void> res = core::Result<void>::ok();

    std::thread startThread([&]() {
        res = cap.startCapture(30, 1280, 720);
        startReturned.store(true);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    cap.stopCapture();

    startThread.join();
    KMS_TEST_CHECK(startReturned.load(), "startCapture thread must return");
    KMS_TEST_CHECK(!res.isOk(), "startCapture must report error when stopped during startup");
    KMS_TEST_CHECK(!cap.isCapturing(), "Capture must not be active");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must be Stopped");
}

// =================================================================================================
// Test 12: Destruction during or after startup
// =================================================================================================
static void test12_DestructionDuringAndAfterStartup() {
    std::cout << "[TEST] 12. Destruction During/After Startup...\n";
    // Subcase A: Destruction while asynchronous backend startup is in flight
    {
        auto mock = std::make_unique<MockScreenCaptureBackend>();
        mock->delayStart = true;
        mock->startDelayMs = std::chrono::milliseconds(80);
        auto* mockPtr = mock.get();

        auto cap = std::make_unique<MacOSScreenCapture>(std::move(mock));
        std::thread startThread([capPtr = cap.get()]() {
            (void)capPtr->startCapture(30, 1280, 720);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        cap->stopCapture();
        startThread.join(); // startCapture has safely returned with cancellation
        cap.reset();        // MacOSScreenCapture destroyed before delayed backend callback fires!

        // Delayed mock completion callback fires NOW, after cap is destroyed
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        // Also simulate late stream failure after destruction
        mockPtr->simulateUnexpectedStreamStop("Late stream stop after destruction");
        // Safe: weak_ptr protects against use-after-free
    }

    // Subcase B: Destruction after startup while receiving frames
    {
        auto mock = std::make_unique<MockScreenCaptureBackend>();
        auto* mockPtr = mock.get();
        auto cap = std::make_unique<MacOSScreenCapture>(std::move(mock));

        (void)cap->startCapture(30, 1280, 720);
        cap->onFrameAvailable([](const CapturedFrame&) {});

        std::vector<uint8_t> dummyFrame(640 * 360 * 4, 128);
        mockPtr->simulateFrameDelivery(dummyFrame, 640, 360, 640 * 4);

        cap.reset(); // Destroy while active

        // Simulate frame delivery AFTER destruction
        mockPtr->simulateFrameDelivery(dummyFrame, 640, 360, 640 * 4);
        // Weak_ptr logic safely drops frames without crash or memory violation
    }
}

// =================================================================================================
// Test 13: Stream failure callback
// =================================================================================================
static void test13_StreamFailureCallback() {
    std::cout << "[TEST] 13. Stream Failure Callback...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Start must succeed");
    KMS_TEST_CHECK(cap.isCapturing(), "Must be capturing");

    // Simulate unexpected stream stop from delegate
    mockPtr->simulateUnexpectedStreamStop("SCStream error: display detached");

    KMS_TEST_CHECK(!cap.isCapturing(), "isCapturing() must be false after unexpected stop");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::StoppedUnexpectedly, "State must be StoppedUnexpectedly");
    KMS_TEST_CHECK(cap.getLastError().find("display detached") != std::string::npos, "Error description must be captured");
}

// =================================================================================================
// Test 14: Empty or invalid frame
// =================================================================================================
static void test14_EmptyOrInvalidFrame() {
    std::cout << "[TEST] 14. Empty or Invalid Frame Handling...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    std::atomic<int> framesReceived{0};
    cap.onFrameAvailable([&](const CapturedFrame&) {
        framesReceived.fetch_add(1);
    });

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Start must succeed");

    // Deliver empty buffer
    std::vector<uint8_t> empty;
    mockPtr->simulateFrameDelivery(empty, 0, 0, 0);

    KMS_TEST_CHECK(cap.getFrameCount() == 0, "Empty frame must not increment frame count");
    KMS_TEST_CHECK(framesReceived.load() == 0, "Empty frame must not be delivered to callback");

    cap.stopCapture();
}

// =================================================================================================
// Test 15: Successful frame delivery
// =================================================================================================
static void test15_SuccessfulFrameDelivery() {
    std::cout << "[TEST] 15. Successful Frame Delivery...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    CapturedFrame lastReceivedFrame;
    std::atomic<int> framesReceived{0};
    cap.onFrameAvailable([&](const CapturedFrame& f) {
        lastReceivedFrame = f;
        framesReceived.fetch_add(1);
    });

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Start must succeed");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::ActiveWaitingFrame, "Must wait for first frame");

    std::vector<uint8_t> frameData(320 * 180 * 4, 255);
    frameData[0] = 0xAA;
    frameData[1] = 0xBB;
    mockPtr->simulateFrameDelivery(frameData, 320, 180, 320 * 4);

    KMS_TEST_CHECK(framesReceived.load() == 1, "Exactly one frame must be received");
    KMS_TEST_CHECK(cap.getFrameCount() == 1, "Frame count must be 1");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::ActiveReceiving, "State must transition to ActiveReceiving");
    KMS_TEST_CHECK(lastReceivedFrame.width == 320, "Width must match");
    KMS_TEST_CHECK(lastReceivedFrame.height == 180, "Height must match");
    KMS_TEST_CHECK(lastReceivedFrame.stride == 320 * 4, "Stride must match");
    KMS_TEST_CHECK(lastReceivedFrame.buffer.size() == frameData.size(), "Buffer size must match");
    KMS_TEST_CHECK(lastReceivedFrame.buffer[0] == 0xAA, "Buffer content must match");
    KMS_TEST_CHECK(lastReceivedFrame.isKeyFrame, "isKeyFrame must be true");

    cap.stopCapture();
}

// =================================================================================================
// Test 16: Permission revocation and regrant behavior
// =================================================================================================
static void test16_PermissionRevocationAndRegrant() {
    std::cout << "[TEST] 16. Permission Revocation and Regrant Behavior...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Initial start must succeed");

    // Simulate system revoking permission
    mockPtr->permissionGranted = false;
    mockPtr->simulateUnexpectedStreamStop("System permission revoked");

    KMS_TEST_CHECK(!cap.isCapturing(), "Capture must stop when permission revoked");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::FailedPermission, "State must be FailedPermission");

    // Attempting startCapture while revoked must fail immediately
    auto restartRes = cap.startCapture(30, 1280, 720);
    KMS_TEST_CHECK(!restartRes.isOk(), "startCapture must fail while permission revoked");

    // Regrant permission
    mockPtr->permissionGranted = true;
    auto regrantRes = cap.startCapture(30, 1280, 720);
    KMS_TEST_CHECK(regrantRes.isOk(), "startCapture must succeed after permission is regranted (recoverable path)");
    KMS_TEST_CHECK(cap.isCapturing(), "isCapturing() must be true after regrant");

    cap.stopCapture();
}

// =================================================================================================
// Test 17: Repeated lifecycle cycles
// =================================================================================================
static void test17_RepeatedLifecycleCycles() {
    std::cout << "[TEST] 17. Repeated Lifecycle Cycles (25 cycles)...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    std::vector<uint8_t> dummyFrame(64 * 64 * 4, 100);

    for (int cycle = 0; cycle < 25; ++cycle) {
        auto res = cap.startCapture(30, 64, 64);
        KMS_TEST_CHECK(res.isOk(), "Cycle start must succeed");
        KMS_TEST_CHECK(cap.isCapturing(), "Cycle must be capturing");

        mockPtr->simulateFrameDelivery(dummyFrame, 64, 64, 64 * 4);
        KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::ActiveReceiving, "Cycle must receive frame");

        cap.stopCapture();
        KMS_TEST_CHECK(!cap.isCapturing(), "Cycle must stop");
        KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "Cycle state must be Stopped");
    }
}

// =================================================================================================
// Test 18: Agent shutdown while capture is active
// =================================================================================================
static void test18_AgentShutdownWhileCaptureActive() {
    std::cout << "[TEST] 18. Agent Shutdown While Capture is Active...\n";
    auto mock = std::make_unique<MockScreenCaptureBackend>();
    auto* mockPtr = mock.get();
    MacOSScreenCapture cap(std::move(mock));

    std::atomic<bool> producerRunning{true};
    std::atomic<int> framesHandled{0};

    cap.onFrameAvailable([&](const CapturedFrame&) {
        framesHandled.fetch_add(1);
    });

    KMS_TEST_CHECK(cap.startCapture(30, 1280, 720).isOk(), "Start must succeed");

    std::vector<uint8_t> frameData(64 * 64 * 4, 200);
    // Background frame generator
    std::thread frameProducer([&]() {
        while (producerRunning.load()) {
            mockPtr->simulateFrameDelivery(frameData, 64, 64, 64 * 4);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // Agent shutdown protocol: detach callback first, then stop
    cap.onFrameAvailable(nullptr);
    cap.stopCapture();
    producerRunning.store(false);

    frameProducer.join();
    KMS_TEST_CHECK(!cap.isCapturing(), "Capture must be stopped");
    KMS_TEST_CHECK(cap.getLifecycleState() == CaptureLifecycleState::Stopped, "State must be Stopped");
}

// =================================================================================================
// Test 19: Native ScreenCaptureKit Runtime Verification (Real macOS Hardware/OS)
// =================================================================================================
static void test19_NativeScreenCaptureKitRuntime() {
    std::cout << "\n[TEST] 19. Native ScreenCaptureKit Runtime Verification...\n";
#ifdef __APPLE__
    MacOSScreenCapture nativeCap; // Uses real NativeScreenCaptureKitBackend

    auto initRes = nativeCap.initialize();
    std::cout << "[INFO] Native initialize() result: " << (initRes.isOk() ? "OK (Permission granted)" : initRes.error()) << "\n";

    if (!initRes.isOk()) {
        std::cout << "[INFO] Screen Recording permission not granted to this test process. Verifying clean rejection.\n";
        auto startRes = nativeCap.startCapture(2, 640, 360);
        KMS_TEST_CHECK(!startRes.isOk(), "startCapture() must fail cleanly when permission is not granted");
        KMS_TEST_CHECK(nativeCap.getLifecycleState() == CaptureLifecycleState::FailedPermission, "State must be FailedPermission");
        KMS_TEST_CHECK(!nativeCap.isCapturing(), "isCapturing() must be false");
        std::cout << "[PASS] Native permission check verified cleanly.\n";
        return;
    }

    // Permission is granted on this system! Test real native ScreenCaptureKit!
    auto displays = nativeCap.getAvailableDisplays();
    std::cout << "[INFO] Native displays detected: " << displays.size() << "\n";
    KMS_TEST_CHECK(!displays.empty(), "At least one display must be detected on native macOS");
    std::cout << "[INFO] Main display: " << displays[0].width << "x" << displays[0].height << " @" << displays[0].refreshRate << "Hz\n";

    std::atomic<int> nativeFramesReceived{0};
    CapturedFrame firstNativeFrame;
    nativeCap.onFrameAvailable([&](const CapturedFrame& f) {
        if (nativeFramesReceived.fetch_add(1) == 0) {
            firstNativeFrame = f;
        }
    });

    std::cout << "[INFO] Starting native ScreenCaptureKit capture (2 FPS, 640x360)...\n";
    core::Result<void> startRes = core::Result<void>::err("Initial");
    for (int attempt = 0; attempt < 3; ++attempt) {
        startRes = nativeCap.startCapture(2, 640, 360);
        if (startRes.isOk()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    KMS_TEST_CHECK(startRes.isOk(), "Native startCapture() must succeed");
    KMS_TEST_CHECK(nativeCap.isCapturing(), "Native isCapturing() must be true");

    // Wait up to 3 seconds for real frames to be delivered by Apple's replayd
    std::cout << "[INFO] Awaiting real ScreenCaptureKit sample buffers from macOS window server...\n";
    for (int i = 0; i < 30; ++i) {
        if (nativeFramesReceived.load() > 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "[INFO] Real native frames received: " << nativeFramesReceived.load() << "\n";
    if (nativeFramesReceived.load() > 0) {
        std::cout << "[INFO] First frame dimensions: " << firstNativeFrame.width << "x" << firstNativeFrame.height
                  << ", stride: " << firstNativeFrame.stride
                  << ", buffer bytes: " << firstNativeFrame.buffer.size()
                  << ", timestamp: " << firstNativeFrame.timestampMs << " ms\n";
        KMS_TEST_CHECK(firstNativeFrame.width > 0 && firstNativeFrame.height > 0, "Native frame must have positive dimensions");
        KMS_TEST_CHECK(firstNativeFrame.buffer.size() > 0, "Native frame must contain pixel data");
        KMS_TEST_CHECK(nativeCap.getLifecycleState() == CaptureLifecycleState::ActiveReceiving, "State must be ActiveReceiving");
    }

    std::cout << "[INFO] Stopping native screen capture...\n";
    nativeCap.stopCapture();
    KMS_TEST_CHECK(!nativeCap.isCapturing(), "Native isCapturing() must be false after stop");
    KMS_TEST_CHECK(nativeCap.getLifecycleState() == CaptureLifecycleState::Stopped, "Native state must be Stopped");
    std::cout << "[PASS] Native ScreenCaptureKit capture cycle verified successfully.\n";
#else
    std::cout << "[INFO] Skipped native ScreenCaptureKit test on non-macOS platform.\n";
#endif
}

// =================================================================================================
// Test Runner Entry Point
// =================================================================================================
void runMacOSScreenCaptureTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING MACOS SCREEN CAPTURE LIFECYCLE REPAIR TEST SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test1_InvalidParameters();
    test2_PermissionDenied();
    test3_SuccessfulStartup();
    test4_StartupFailure();
    test5_StartupTimeoutAndCancellation();
    test6_StartupFromMainThread();
    test7_StartupFromBackgroundThread();
    test8_StopBeforeStart();
    test9_RepeatedStop();
    test10_RepeatedStart();
    test11_StopDuringStartup();
    test12_DestructionDuringAndAfterStartup();
    test13_StreamFailureCallback();
    test14_EmptyOrInvalidFrame();
    test15_SuccessfulFrameDelivery();
    test16_PermissionRevocationAndRegrant();
    test17_RepeatedLifecycleCycles();
    test18_AgentShutdownWhileCaptureActive();
    test19_NativeScreenCaptureKitRuntime();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 19 MACOS SCREEN CAPTURE TESTS PASSED CLEANLY!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}
#else
#include <iostream>
void runMacOSScreenCaptureTests() {
    std::cout << "\n[INFO] Skipping macOS Screen Capture Tests on non-Apple platform." << std::endl;
}
#endif
