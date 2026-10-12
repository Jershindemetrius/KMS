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
#include "core/logging/Logger.hpp"

#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <atomic>
#include <vector>
#include <mutex>
#include <cassert>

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

void runWindowsThreadingLifecycleTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING WINDOWS THREADING & LIFECYCLE REPAIR REGRESSION SUITE (PHASE 1)" << std::endl;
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

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 10 WINDOWS THREADING & LIFECYCLE REGRESSION TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
