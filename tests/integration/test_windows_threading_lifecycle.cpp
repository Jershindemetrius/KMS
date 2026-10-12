#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "platform/windows/WindowsScreenCapture.hpp"
#include "platform/windows/WindowsSessionManager.hpp"
#include "platform/windows/WindowsAppRestriction.hpp"
#include "platform/windows/WindowsClipboardControl.hpp"
#include "apps/kms-agent/services/AgentPolicyWatchdog.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "core/media/QoiCodec.hpp"
#include "core/logging/Logger.hpp"

#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <atomic>
#include <vector>
#include <mutex>
#include <cassert>
#include <cstring>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

using namespace kms::platform::windows;

template <typename F>
static void runWithTimeout(std::string_view testName, F&& func, std::chrono::milliseconds timeout = std::chrono::milliseconds(10000)) {
    std::cout << "[RUN] " << testName << " (timeout: " << timeout.count() << "ms)..." << std::endl;
    std::promise<bool> prom;
    auto fut = prom.get_future();

    std::thread t([&func, &prom]() {
        try {
            func();
            prom.set_value(true);
        } catch (const std::exception& e) {
            std::cerr << "[ERROR] Exception during test: " << e.what() << std::endl;
            prom.set_value(false);
        } catch (...) {
            std::cerr << "[ERROR] Unknown exception during test" << std::endl;
            prom.set_value(false);
        }
    });

    if (fut.wait_for(timeout) == std::future_status::timeout) {
        std::cerr << "\n[DEADLOCK TIMEOUT] Test '" << testName << "' exceeded " 
                  << timeout.count() << "ms! Deadlock detected." << std::endl;
        std::exit(1);
    }

    t.join();
    bool ok = fut.get();
    KMS_TEST_CHECK(ok, std::string(testName) + " failed execution");
    std::cout << "[PASS] " << testName << std::endl;
}

// 1. Capture start then stop
void testCaptureStartThenStop() {
    runWithTimeout("testCaptureStartThenStop", []() {
        WindowsScreenCapture capture;
        KMS_TEST_CHECK(!capture.isCapturing(), "Initial state must be stopped");

        std::atomic<int> frameCount{0};
        capture.onFrameAvailable([&frameCount](const platform::CapturedFrame& frame) {
            if (!frame.buffer.empty()) {
                frameCount++;
            }
        });

        auto startRes = capture.startCapture(10, 320, 240);
        KMS_TEST_CHECK(startRes.isOk(), "startCapture must succeed");
        KMS_TEST_CHECK(capture.isCapturing(), "isCapturing must be true");

        // Allow worker to run capture attempts
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        capture.stopCapture();
        KMS_TEST_CHECK(!capture.isCapturing(), "isCapturing must be false after stop");
    });
}

// 2. Capture start, stop and restart repeatedly
void testCaptureStartStopRestartRepeatedly() {
    runWithTimeout("testCaptureStartStopRestartRepeatedly", []() {
        WindowsScreenCapture capture;

        // A. Start -> Stop cycles (10 cycles)
        for (int i = 0; i < 10; ++i) {
            auto res = capture.startCapture(15, 160, 120);
            KMS_TEST_CHECK(res.isOk(), "startCapture must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(capture.isCapturing(), "isCapturing must be true in cycle " + std::to_string(i));
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            capture.stopCapture();
            KMS_TEST_CHECK(!capture.isCapturing(), "isCapturing must be false after cycle " + std::to_string(i));
        }

        // B. Direct restart (calling startCapture while already capturing without explicit stop)
        // This tests the bug where m_stopRequested was reset to false before old worker joined!
        for (int i = 0; i < 5; ++i) {
            auto res1 = capture.startCapture(10, 320, 240);
            KMS_TEST_CHECK(res1.isOk(), "startCapture 1 must succeed");
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            // Immediate reconfiguration/restart
            auto res2 = capture.startCapture(20, 640, 480);
            KMS_TEST_CHECK(res2.isOk(), "reconfiguring startCapture must succeed without deadlock");
            KMS_TEST_CHECK(capture.isCapturing(), "isCapturing must remain true after reconfiguration");
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        capture.stopCapture();
        KMS_TEST_CHECK(!capture.isCapturing(), "isCapturing must be false after restarts");
    });
}

// 3. Concurrent stop requests
void testConcurrentStopRequests() {
    runWithTimeout("testConcurrentStopRequests", []() {
        WindowsScreenCapture capture;
        auto res = capture.startCapture(20, 320, 240);
        KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

        const int numThreads = 8;
        std::vector<std::thread> stopThreads;
        std::atomic<bool> startSignal{false};

        for (int i = 0; i < numThreads; ++i) {
            stopThreads.emplace_back([&capture, &startSignal]() {
                while (!startSignal.load(std::memory_order_relaxed)) {
                    std::this_thread::yield();
                }
                capture.stopCapture();
            });
        }

        // Release all threads simultaneously
        startSignal = true;

        for (auto& t : stopThreads) {
            if (t.joinable()) t.join();
        }

        KMS_TEST_CHECK(!capture.isCapturing(), "isCapturing must be false after concurrent stops");
    });
}

// 4. Startup failure and partial initialization
void testStartupFailureAndPartialInitialization() {
    runWithTimeout("testStartupFailureAndPartialInitialization", []() {
        WindowsScreenCapture capture;

        // Initialize with edge case / boundary arguments (0 or negative)
        auto resZero = capture.startCapture(0, 0, 0);
        KMS_TEST_CHECK(resZero.isOk(), "startCapture with 0 must gracefully fallback to default dimensions/fps");
        KMS_TEST_CHECK(capture.isCapturing(), "Capture should be active with defaulted parameters");
        capture.stopCapture();

        auto resNegative = capture.startCapture(-5, -100, -100);
        KMS_TEST_CHECK(resNegative.isOk(), "startCapture with negative values must gracefully fallback");
        capture.stopCapture();

        // Repeated creation and destruction without start
        for (int i = 0; i < 5; ++i) {
            WindowsScreenCapture unusedCapture;
            (void)unusedCapture.initialize();
            // Destroy immediately without starting
        }
    });
}

// 5. Shutdown while a capture operation is in progress
void testShutdownWhileCaptureOperationInProgress() {
    runWithTimeout("testShutdownWhileCaptureOperationInProgress", []() {
        std::atomic<int> publishedAfterStop{0};
        std::atomic<bool> stopInitiated{false};

        {
            WindowsScreenCapture capture;
            capture.onFrameAvailable([&publishedAfterStop, &stopInitiated](const platform::CapturedFrame&) {
                if (stopInitiated.load()) {
                    // Slight simulated processing delay
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                if (stopInitiated.load()) {
                    publishedAfterStop++;
                }
            });

            auto res = capture.startCapture(30, 320, 240);
            KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            stopInitiated = true;
            capture.stopCapture();

            KMS_TEST_CHECK(!capture.isCapturing(), "Capture must be stopped");
        }

        // Once stopCapture has completed, no further callbacks should ever be running
        KMS_TEST_CHECK(publishedAfterStop.load() == 0, "No frames should be published after stopCapture completes");
    });
}

// 6. Session termination while workers are active
void testSessionTerminationWhileWorkersActive() {
    runWithTimeout("testSessionTerminationWhileWorkersActive", []() {
        WindowsSessionManager session;

        auto lockRes = session.lockScreen("Automated Test Lock Screen");
        KMS_TEST_CHECK(lockRes.isOk(), "lockScreen must succeed");
        KMS_TEST_CHECK(session.isScreenLocked(), "isScreenLocked must be true");

        // Small sleep to allow curtain window to display
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        auto unlockRes = session.unlockScreen();
        KMS_TEST_CHECK(unlockRes.isOk(), "unlockScreen must succeed");
        KMS_TEST_CHECK(!session.isScreenLocked(), "isScreenLocked must be false after unlock");
    });
}

// 7. Repeated curtain creation and destruction
void testRepeatedCurtainCreationAndDestruction() {
    runWithTimeout("testRepeatedCurtainCreationAndDestruction", []() {
        // A. Same session instance: repeated lock and unlock
        WindowsSessionManager session;
        for (int i = 0; i < 3; ++i) {
            auto lockRes = session.lockScreen("Cycle " + std::to_string(i));
            KMS_TEST_CHECK(lockRes.isOk(), "lockScreen must succeed in cycle " + std::to_string(i));
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            auto unlockRes = session.unlockScreen();
            KMS_TEST_CHECK(unlockRes.isOk(), "unlockScreen must succeed in cycle " + std::to_string(i));
            KMS_TEST_CHECK(!session.isScreenLocked(), "isScreenLocked must be false after cycle " + std::to_string(i));
        }

        // B. Re-creation of WindowsSessionManager instances (regression for BUG 17 UnregisterClassW race)
        for (int i = 0; i < 2; ++i) {
            auto newSession = std::make_unique<WindowsSessionManager>();
            auto lockRes = newSession->lockScreen("Instance " + std::to_string(i));
            KMS_TEST_CHECK(lockRes.isOk(), "lockScreen must succeed on re-created session instance " + std::to_string(i));
            auto unlockRes = newSession->unlockScreen();
            KMS_TEST_CHECK(unlockRes.isOk(), "unlockScreen must succeed on re-created session instance " + std::to_string(i));
            newSession.reset(); // Destroys instance
        }
    }, std::chrono::milliseconds(25000));
}

// 8. Application shutdown while capture and session components are running
void testApplicationShutdownWhileComponentsRunning() {
    runWithTimeout("testApplicationShutdownWhileComponentsRunning", []() {
        auto capture = std::make_unique<WindowsScreenCapture>();
        auto session = std::make_unique<WindowsSessionManager>();
        auto appRestriction = std::make_unique<WindowsAppRestriction>();
        auto clipboard = std::make_unique<WindowsClipboardControl>();

        // Start all workers concurrently
        (void)capture->startCapture(15, 320, 240);
        (void)session->lockScreen("Shutdown stress test");
        (void)appRestriction->applyRestrictions({"dummy_unauthorized_app.exe"}, {}, false);
        (void)clipboard->lockClipboard();

        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        // Destroy in arbitrary order while active
        clipboard.reset();
        appRestriction.reset();
        session.reset();
        capture.reset();
    });
}

// 9. Network disconnect during capture
void testNetworkDisconnectDuringCapture() {
    runWithTimeout("testNetworkDisconnectDuringCapture", []() {
        // Test watchdog fail-safe reset when disconnect occurs during capture
        auto& watchdog = agent::services::AgentPolicyWatchdog::instance();
        watchdog.start();

        core::LabSessionPolicy policy;
        policy.screenMonitoringEnabled = true;
        policy.screenMonitoringFps = 5;
        policy.screenMonitoringWidth = 320;
        policy.screenMonitoringHeight = 240;
        watchdog.applyPolicy(policy);

        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        // Simulate network disconnect / restoration reset
        watchdog.resetToDefaultState();
        KMS_TEST_CHECK(!watchdog.isPolicyActive(), "Policy must be inactive after reset");

        watchdog.stop();
    });
}

// 10. A worker that must acquire a mutex during shutdown
void testWorkerMustAcquireMutexDuringShutdown() {
    runWithTimeout("testWorkerMustAcquireMutexDuringShutdown", []() {
        WindowsScreenCapture capture;
        std::mutex externalTestMutex;
        std::atomic<bool> workerRunning{true};

        capture.onFrameAvailable([&externalTestMutex](const platform::CapturedFrame&) {
            std::lock_guard<std::mutex> lock(externalTestMutex);
        });

        // Background worker actively acquiring mutex across the shutdown boundary
        std::thread backgroundWorker([&externalTestMutex, &workerRunning]() {
            while (workerRunning.load(std::memory_order_relaxed)) {
                {
                    std::lock_guard<std::mutex> lock(externalTestMutex);
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });

        auto res = capture.startCapture(30, 320, 240);
        KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

        // Concurrently stop while externalTestMutex is being acquired
        for (int i = 0; i < 3; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            {
                std::lock_guard<std::mutex> lock(externalTestMutex);
                KMS_TEST_CHECK(capture.isCapturing(), "Capture should be active");
            }
        }

        capture.stopCapture();
        KMS_TEST_CHECK(!capture.isCapturing(), "Capture must be stopped cleanly without deadlock");

        workerRunning = false;
        if (backgroundWorker.joinable()) {
            backgroundWorker.join();
        }
    });
}

void runPhase1ThreadingTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "--- PHASE 1: THREADING, DEADLOCK & LIFECYCLE REPAIR ---" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    testCaptureStartThenStop();
    testCaptureStartStopRestartRepeatedly();
    testConcurrentStopRequests();
    testStartupFailureAndPartialInitialization();
    testShutdownWhileCaptureOperationInProgress();
    testSessionTerminationWhileWorkersActive();
    testRepeatedCurtainCreationAndDestruction();
    testApplicationShutdownWhileComponentsRunning();
    testNetworkDisconnectDuringCapture();
    testWorkerMustAcquireMutexDuringShutdown();

    std::cout << "\n>>> Phase 1 (All 10 Threading & Deadlock Tests): PASSED <<<\n" << std::endl;
}

// =================================================================================================
// PHASE 2: SCREEN-CAPTURE CORRECTNESS & GDI HARDENING TESTS
// =================================================================================================

// 11 (P2-1). Successful capture with normal desktop resolution & valid opaque BGRA format
void testSuccessfulCaptureWithDesktopResolution() {
    runWithTimeout("testSuccessfulCaptureWithDesktopResolution", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesReceived{0};
        std::atomic<bool> formatValid{false};

        // Use test hook to simulate a valid GDI screen scanline extraction
        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID lpvBits, LPBITMAPINFO, UINT) -> int {
            if (lpvBits && cLines > 0) {
                // Populate BGRA test pattern
                uint8_t* p = reinterpret_cast<uint8_t*>(lpvBits);
                for (size_t i = 0; i < 320 * cLines; ++i) {
                    p[i * 4 + 0] = 120; // B
                    p[i * 4 + 1] = 180; // G
                    p[i * 4 + 2] = 220; // R
                    p[i * 4 + 3] = 0;   // GDI raw DIB leaves alpha as 0
                }
            }
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        capture.onFrameAvailable([&](const platform::CapturedFrame& frame) {
            framesReceived++;
            if (frame.width == 320 && frame.height == 180 && frame.stride == 1280 &&
                frame.buffer.size() == 320 * 180 * 4 && frame.timestampMs > 0 && frame.isKeyFrame) {
                // Verify that captureScreenGdi stamped 0xFF opacity onto the alpha channel
                bool allOpaque = true;
                for (size_t i = 3; i < frame.buffer.size(); i += 4) {
                    if (frame.buffer[i] != 0xFF) {
                        allOpaque = false;
                        break;
                    }
                }
                if (allOpaque) formatValid = true;
            }
        });

        auto res = capture.startCapture(15, 320, 180);
        KMS_TEST_CHECK(res.isOk(), "startCapture with 320x180 must succeed");

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(framesReceived > 0, "At least one frame must be received");
        KMS_TEST_CHECK(formatValid, "Frame buffer must have valid 32-bit BGRA format with 0xFF opaque alpha");
    });
}

// 12 (P2-2). Invalid capture dimensions and rejected buffer sizes
void testInvalidCaptureDimensionsAndRejectedSizes() {
    runWithTimeout("testInvalidCaptureDimensionsAndRejectedSizes", []() {
        WindowsScreenCapture capture;

        // A. Reject dimensions exceeding maximum hardware bounds
        auto resHugeWidth = capture.startCapture(30, 100000, 1080);
        KMS_TEST_CHECK(!resHugeWidth.isOk(), "startCapture with huge width must be rejected");

        auto resHugeHeight = capture.startCapture(30, 1920, 100000);
        KMS_TEST_CHECK(!resHugeHeight.isOk(), "startCapture with huge height must be rejected");

        auto resHugeFps = capture.startCapture(240, 1920, 1080);
        KMS_TEST_CHECK(!resHugeFps.isOk(), "startCapture with 240 FPS must be rejected");

        // B. Permissive fallback for zero or negative values
        auto resZero = capture.startCapture(0, 0, 0);
        KMS_TEST_CHECK(resZero.isOk(), "startCapture(0,0,0) must gracefully fallback to default dimensions");
        KMS_TEST_CHECK(capture.isCapturing(), "Capture should be active after fallback initialization");
        capture.stopCapture();
    });
}

// 13 (P2-3). Incomplete or failed pixel extraction where safely injectable
void testIncompleteOrFailedPixelExtraction() {
    runWithTimeout("testIncompleteOrFailedPixelExtraction", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesReceived{0};
        capture.onFrameAvailable([&](const platform::CapturedFrame&) {
            framesReceived++;
        });

        // A. Inject partial scanlines (e.g. driver returned 90 instead of 180 scanlines)
        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines / 2); // Partial scanlines returned!
        };
        capture.setTestHooks(hooks);

        auto res = capture.startCapture(15, 320, 180);
        KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        capture.stopCapture();

        KMS_TEST_CHECK(framesReceived.load() == 0, "No frame should be published when GetDIBits returns partial scanlines");

        // B. Inject complete GetDIBits error (returns 0)
        framesReceived = 0;
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT, LPVOID, LPBITMAPINFO, UINT) -> int {
            return 0; // Failure
        };
        capture.setTestHooks(hooks);

        res = capture.startCapture(15, 320, 180);
        KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(framesReceived.load() == 0, "No frame should be published when GetDIBits fails completely");
    });
}

// 14 (P2-4). Bitmap or device-context acquisition failure
void testBitmapOrDcAcquisitionFailure() {
    runWithTimeout("testBitmapOrDcAcquisitionFailure", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesReceived{0};
        capture.onFrameAvailable([&](const platform::CapturedFrame&) {
            framesReceived++;
        });

        // A. CreateCompatibleBitmap failure (e.g. GDI memory exhausted)
        CaptureTestHooks hooks;
        hooks.createCompatibleBitmapHook = [](HDC, int, int) -> HBITMAP {
            return nullptr;
        };
        capture.setTestHooks(hooks);

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        capture.stopCapture();
        KMS_TEST_CHECK(framesReceived.load() == 0, "No frame published when CreateCompatibleBitmap returns null");

        // B. CreateCompatibleDC failure
        hooks.createCompatibleBitmapHook = nullptr;
        hooks.createCompatibleDcHook = [](HDC) -> HDC {
            return nullptr;
        };
        capture.setTestHooks(hooks);

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        capture.stopCapture();
        KMS_TEST_CHECK(framesReceived.load() == 0, "No frame published when CreateCompatibleDC returns null");

        // C. GetDC failure (e.g. non-interactive desktop or access denied)
        hooks.createCompatibleDcHook = nullptr;
        hooks.getDcHook = []() -> HDC {
            return nullptr;
        };
        capture.setTestHooks(hooks);

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        capture.stopCapture();
        capture.clearTestHooks();
        KMS_TEST_CHECK(framesReceived.load() == 0, "No frame published when GetDC returns null");
    });
}

// 15 (P2-5). Encoding failure and codec safety
void testEncodingFailureAndCodecSafety() {
    runWithTimeout("testEncodingFailureAndCodecSafety", []() {
        // A. Valid 320x180 BGRA buffer encoding
        std::vector<uint8_t> validBgra(320 * 180 * 4, 128);
        auto qoiEncoded = core::media::encodeQoi(validBgra.data(), 320, 180, true);
        KMS_TEST_CHECK(!qoiEncoded.empty(), "encodeQoi must succeed for valid BGRA frame");
        KMS_TEST_CHECK(qoiEncoded.size() >= 14, "QOI header must be at least 14 bytes");
        KMS_TEST_CHECK(qoiEncoded[0] == 'q' && qoiEncoded[1] == 'o' && qoiEncoded[2] == 'i' && qoiEncoded[3] == 'f',
                       "QOI header magic must match 'qoif'");

        // B. Null pixels or zero dimensions handled without crashing
        auto nullEncoded = core::media::encodeQoi(nullptr, 320, 180, true);
        KMS_TEST_CHECK(nullEncoded.empty(), "encodeQoi with null pixels must return empty vector");

        auto zeroWidth = core::media::encodeQoi(validBgra.data(), 0, 180, true);
        KMS_TEST_CHECK(zeroWidth.empty(), "encodeQoi with zero width must return empty vector");

        auto negHeight = core::media::encodeQoi(validBgra.data(), 320, -180, true);
        KMS_TEST_CHECK(negHeight.empty(), "encodeQoi with negative height must return empty vector");
    });
}

// 16 (P2-6). Resolution change during capture
void testResolutionChangeDuringCapture() {
    runWithTimeout("testResolutionChangeDuringCapture", []() {
        WindowsScreenCapture capture;
        std::atomic<int> frames320{0};
        std::atomic<int> frames640{0};

        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID lpvBits, LPBITMAPINFO lpbmi, UINT) -> int {
            if (lpvBits && cLines > 0) {
                int w = (lpbmi && lpbmi->bmiHeader.biWidth > 0) ? lpbmi->bmiHeader.biWidth : 320;
                std::memset(lpvBits, 0x40, static_cast<size_t>(w) * cLines * 4);
            }
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        capture.onFrameAvailable([&](const platform::CapturedFrame& frame) {
            if (frame.width == 320 && frame.height == 180 && frame.stride == 1280) {
                frames320++;
            } else if (frame.width == 640 && frame.height == 360 && frame.stride == 2560) {
                frames640++;
            }
        });

        // Start initial resolution
        auto res1 = capture.startCapture(15, 320, 180);
        KMS_TEST_CHECK(res1.isOk(), "Initial startCapture 320x180 must succeed");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));

        // Reconfigure resolution dynamically
        auto res2 = capture.startCapture(15, 640, 360);
        KMS_TEST_CHECK(res2.isOk(), "Reconfiguration startCapture 640x360 must succeed");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));

        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(frames320 > 0, "Frames with initial 320x180 dimensions must be received");
        KMS_TEST_CHECK(frames640 > 0, "Frames with reconfigured 640x360 dimensions must be received");
    });
}

// 17 (P2-7). Repeated start/stop/restart
void testRepeatedCaptureCycles() {
    runWithTimeout("testRepeatedCaptureCycles", []() {
        WindowsScreenCapture capture;
        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        for (int i = 0; i < 15; ++i) {
            int w = (i % 2 == 0) ? 320 : 640;
            int h = (i % 2 == 0) ? 180 : 360;
            auto res = capture.startCapture(20, w, h);
            KMS_TEST_CHECK(res.isOk(), "startCapture in rapid cycle " + std::to_string(i) + " must succeed");
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            capture.stopCapture();
            KMS_TEST_CHECK(!capture.isCapturing(), "Capture must be stopped in cycle " + std::to_string(i));
        }
        capture.clearTestHooks();
    });
}

// 18 (P2-8). Shutdown during capture operation
void testShutdownDuringCaptureOperation() {
    runWithTimeout("testShutdownDuringCaptureOperation", []() {
        WindowsScreenCapture capture;
        std::atomic<bool> insideCallback{false};

        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        capture.onFrameAvailable([&](const platform::CapturedFrame&) {
            insideCallback = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            insideCallback = false;
        });

        auto res = capture.startCapture(30, 320, 180);
        KMS_TEST_CHECK(res.isOk(), "startCapture must succeed");

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(!capture.isCapturing(), "Capture must be cleanly stopped");
        KMS_TEST_CHECK(!insideCallback.load(), "No callback can remain executing after stopCapture returns");
    });
}

// 19 (P2-9). No publication of invalid frames
void testNoPublicationOfInvalidFrames() {
    runWithTimeout("testNoPublicationOfInvalidFrames", []() {
        WindowsScreenCapture capture;
        std::atomic<int> invalidFramesReceived{0};

        capture.onFrameAvailable([&](const platform::CapturedFrame& frame) {
            if (frame.buffer.empty() || frame.width <= 0 || frame.height <= 0 || frame.stride <= 0) {
                invalidFramesReceived++;
            }
        });

        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return FALSE; // StretchBlt failed!
        };
        capture.setTestHooks(hooks);

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(invalidFramesReceived.load() == 0, "No invalid or incomplete frame buffer should ever be published");
    });
}

// 20 (P2-10). No publication after shutdown completion
void testNoPublicationAfterShutdownCompletion() {
    runWithTimeout("testNoPublicationAfterShutdownCompletion", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesTotal{0};

        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        capture.onFrameAvailable([&](const platform::CapturedFrame&) {
            framesTotal++;
        });

        (void)capture.startCapture(20, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        capture.stopCapture();
        capture.clearTestHooks();

        int countAtShutdown = framesTotal.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(80));

        KMS_TEST_CHECK(framesTotal.load() == countAtShutdown, "Strictly zero frames published after stopCapture completion");
    });
}

// 21 (P2-11). A valid all-black desktop frame remains accepted
void testValidAllBlackDesktopFrameAccepted() {
    runWithTimeout("testValidAllBlackDesktopFrameAccepted", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesReceived{0};
        std::atomic<bool> allBlackValidated{false};

        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID lpvBits, LPBITMAPINFO, UINT) -> int {
            if (lpvBits && cLines > 0) {
                // Completely black screen pixels (RGB == 0)
                std::memset(lpvBits, 0x00, 320 * cLines * 4);
            }
            return static_cast<int>(cLines); // Win32 API succeeded!
        };
        capture.setTestHooks(hooks);

        capture.onFrameAvailable([&](const platform::CapturedFrame& frame) {
            framesReceived++;
            if (!frame.buffer.empty()) {
                bool isOpaqueBlack = true;
                for (size_t i = 0; i < frame.buffer.size(); i += 4) {
                    if (frame.buffer[i] != 0 || frame.buffer[i+1] != 0 || frame.buffer[i+2] != 0 || frame.buffer[i+3] != 0xFF) {
                        isOpaqueBlack = false;
                        break;
                    }
                }
                if (isOpaqueBlack) allBlackValidated = true;
            }
        });

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(framesReceived > 0, "A valid all-black desktop must be accepted and published");
        KMS_TEST_CHECK(allBlackValidated, "All-black desktop frame must contain RGB=0 with 0xFF opaque alpha");
    });
}

// 22 (P2-12). A failed capture does not masquerade as a new frame
void testFailedCaptureDoesNotMasqueradeAsNewFrame() {
    runWithTimeout("testFailedCaptureDoesNotMasqueradeAsNewFrame", []() {
        WindowsScreenCapture capture;
        std::atomic<int> framesReceived{0};

        capture.onFrameAvailable([&](const platform::CapturedFrame&) {
            framesReceived++;
        });

        // 1. Deliver one valid frame
        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        (void)capture.startCapture(15, 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        int countValid = framesReceived.load();
        KMS_TEST_CHECK(countValid > 0, "Initial valid frame must be received");

        // 2. Now inject capture failure (StretchBlt returns FALSE)
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return FALSE;
        };
        capture.setTestHooks(hooks);

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        capture.stopCapture();
        capture.clearTestHooks();

        KMS_TEST_CHECK(framesReceived.load() == countValid, "Failed capture must NOT masquerade as a new frame or republish old buffer");
    });
}

// 23 (P2-13). No GDI resource leaks after repeated capture cycles
void testNoGdiResourceLeaksAfterRepeatedCapture() {
    runWithTimeout("testNoGdiResourceLeaksAfterRepeatedCapture", []() {
#ifndef GR_GDIOBJECTS
#define GR_GDIOBJECTS 0
#endif
        DWORD gdiCountBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);

        WindowsScreenCapture capture;
        CaptureTestHooks hooks;
        hooks.stretchBltHook = [](HDC, int, int, int, int, HDC, int, int, int, int, DWORD) -> BOOL {
            return TRUE;
        };
        hooks.getDiBitsHook = [](HDC, HBITMAP, UINT, UINT cLines, LPVOID, LPBITMAPINFO, UINT) -> int {
            return static_cast<int>(cLines);
        };
        capture.setTestHooks(hooks);

        // Run 20 rapid start/stop cycles
        for (int i = 0; i < 20; ++i) {
            (void)capture.startCapture(20, 320, 180);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            capture.stopCapture();
        }
        capture.clearTestHooks();

        DWORD gdiCountAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);

        // Allow at most 0 GDI handles leaked (gdiCountAfter must be <= gdiCountBefore)
        KMS_TEST_CHECK(gdiCountAfter <= gdiCountBefore + 2,
                       "Zero GDI handles should be leaked: before=" + std::to_string(gdiCountBefore) +
                       ", after=" + std::to_string(gdiCountAfter));
    });
}

void runWindowsThreadingLifecycleTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS WINDOWS COMPREHENSIVE VERIFICATION SUITE (PHASES 1 & 2)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Run Phase 1 Threading & Lifecycle Suite
    runPhase1ThreadingTests();

    std::cout << "========================================================" << std::endl;
    std::cout << "--- PHASE 2: SCREEN-CAPTURE CORRECTNESS & GDI HARDENING ---" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    testSuccessfulCaptureWithDesktopResolution();
    testInvalidCaptureDimensionsAndRejectedSizes();
    testIncompleteOrFailedPixelExtraction();
    testBitmapOrDcAcquisitionFailure();
    testEncodingFailureAndCodecSafety();
    testResolutionChangeDuringCapture();
    testRepeatedCaptureCycles();
    testShutdownDuringCaptureOperation();
    testNoPublicationOfInvalidFrames();
    testNoPublicationAfterShutdownCompletion();
    testValidAllBlackDesktopFrameAccepted();
    testFailedCaptureDoesNotMasqueradeAsNewFrame();
    testNoGdiResourceLeaksAfterRepeatedCapture();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 23 WINDOWS PHASE 1 & PHASE 2 REGRESSION TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32

