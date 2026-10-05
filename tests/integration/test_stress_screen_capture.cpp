#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include <iostream>
#include <cstdlib>
#include <vector>
#include <thread>
#include <chrono>
#include <atomic>
#include <mutex>
#include <iomanip>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[STRESS TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

using namespace kms;
using namespace kms::server::services;

// PHASE N: Stress Test 1 - Screen Capture Start/Stop Cycles
// Validates stability through repeated screen capture initialization and cleanup
void testScreenCaptureCycles() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 1 - Screen Capture Start/Stop Cycles\n";
    std::cout << "========================================\n";

    const int CAPTURE_CYCLES = 100;
    const int DEVICES_PER_TEST = 5;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};
    std::mutex resultsMutex;
    std::vector<std::string> errors;

    auto& deviceRegistry = DeviceRegistryService::instance();
    auto& sessionCoord = SessionCoordinatorService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_screen_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }
    
    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_screen_user", "stress_pass_123", "Stress Test User", "stress@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    // Setup: Create test devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < DEVICES_PER_TEST; ++i) {
        std::string devId = Uuid::generate();
        std::string macAddr = "00:11:22:33:44:" + std::string(2, '0' + (i % 10));
        
        core::LabDevice device;
        device.deviceId = devId;
        device.macAddress = macAddr;
        device.hostname = "stress-device-" + std::to_string(i);
        device.userId = userId;
        device.isOnline = true;
        device.lastSeen = std::time(nullptr);

        auto regRes = deviceRegistry.registerDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == DEVICES_PER_TEST, "All test devices must register successfully");

    std::cout << "[INFO] Setup complete. Testing " << CAPTURE_CYCLES << " capture cycles on " << DEVICES_PER_TEST << " devices...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    // Stress test: Perform repeated capture cycles
    for (int cycle = 0; cycle < CAPTURE_CYCLES; ++cycle) {
        if (cycle % 10 == 0) {
            std::cout << "[INFO] Cycle " << cycle << "/" << CAPTURE_CYCLES << "...\n";
        }

        for (const auto& deviceId : deviceIds) {
            try {
                // Simulate capture start
                auto startRes = sessionCoord.createSession(userId, deviceId, "screen_capture_start");
                if (!startRes.isOk()) {
                    {
                        std::lock_guard<std::mutex> lock(resultsMutex);
                        errors.push_back("Cycle " + std::to_string(cycle) + ", Device " + deviceId + ": start failed");
                    }
                    failureCount++;
                    continue;
                }

                auto sessionId = startRes.value();

                // Simulate capture in progress (brief delay)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));

                // Simulate capture stop
                auto stopRes = sessionCoord.endSession(sessionId);
                if (!stopRes.isOk()) {
                    {
                        std::lock_guard<std::mutex> lock(resultsMutex);
                        errors.push_back("Cycle " + std::to_string(cycle) + ", Device " + deviceId + ": stop failed");
                    }
                    failureCount++;
                    continue;
                }

                successCount++;
            } catch (const std::exception& e) {
                {
                    std::lock_guard<std::mutex> lock(resultsMutex);
                    errors.push_back(std::string("Exception: ") + e.what());
                }
                failureCount++;
            }
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    int expectedTotal = CAPTURE_CYCLES * DEVICES_PER_TEST * 2; // start + stop per cycle
    std::cout << "\n[STRESS TEST RESULTS - Screen Capture Cycles]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";
    std::cout << "  Avg per Cycle: " << (double)duration.count() / CAPTURE_CYCLES << " ms\n";

    if (failureCount > 0) {
        std::cout << "\n[STRESS TEST ERROR DETAILS]\n";
        for (int i = 0; i < std::min(10, (int)errors.size()); ++i) {
            std::cout << "  - " << errors[i] << "\n";
        }
        if (errors.size() > 10) {
            std::cout << "  ... and " << (errors.size() - 10) << " more errors\n";
        }
    }

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.unregisterDevice(deviceId);
    }
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All capture cycles must complete without failure");
    KMS_TEST_CHECK(successCount > (expectedTotal * 95 / 100), "At least 95% of operations must succeed");

    std::cout << "[PASS] testScreenCaptureCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 2 - Session Lock/Unlock Cycles
// Validates stability through repeated session state transitions
void testSessionLockUnlockCycles() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 2 - Session Lock/Unlock Cycles\n";
    std::cout << "========================================\n";

    const int LOCK_CYCLES = 100;
    const int CONCURRENT_SESSIONS = 10;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};
    std::mutex resultsMutex;
    std::vector<std::string> errors;

    auto& deviceRegistry = DeviceRegistryService::instance();
    auto& sessionCoord = SessionCoordinatorService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_lock_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_lock_user", "stress_pass_456", "Lock Test User", "lock@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    // Setup: Create test devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < CONCURRENT_SESSIONS; ++i) {
        std::string devId = Uuid::generate();
        std::string macAddr = "01:22:33:44:55:" + std::string(2, '0' + (i % 10));
        
        core::LabDevice device;
        device.deviceId = devId;
        device.macAddress = macAddr;
        device.hostname = "stress-lock-device-" + std::to_string(i);
        device.userId = userId;
        device.isOnline = true;
        device.lastSeen = std::time(nullptr);

        auto regRes = deviceRegistry.registerDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == CONCURRENT_SESSIONS, "All test devices must register successfully");

    std::cout << "[INFO] Setup complete. Testing " << LOCK_CYCLES << " lock/unlock cycles on " << CONCURRENT_SESSIONS << " sessions...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    // Stress test: Perform repeated lock/unlock cycles
    for (int cycle = 0; cycle < LOCK_CYCLES; ++cycle) {
        if (cycle % 10 == 0) {
            std::cout << "[INFO] Cycle " << cycle << "/" << LOCK_CYCLES << "...\n";
        }

        std::vector<std::thread> workers;

        for (const auto& deviceId : deviceIds) {
            workers.emplace_back([&, deviceId]() {
                try {
                    // Create session
                    auto createRes = sessionCoord.createSession(userId, deviceId, "lock_test");
                    if (!createRes.isOk()) {
                        failureCount++;
                        return;
                    }

                    auto sessionId = createRes.value();

                    // Simulate lock state
                    auto lockRes = sessionCoord.lockSession(sessionId);
                    if (!lockRes.isOk()) {
                        failureCount++;
                        return;
                    }
                    successCount++;

                    // Brief hold
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));

                    // Simulate unlock state
                    auto unlockRes = sessionCoord.unlockSession(sessionId);
                    if (!unlockRes.isOk()) {
                        failureCount++;
                        return;
                    }
                    successCount++;

                    // End session
                    auto endRes = sessionCoord.endSession(sessionId);
                    if (!endRes.isOk()) {
                        failureCount++;
                        return;
                    }
                    successCount++;

                } catch (const std::exception& e) {
                    {
                        std::lock_guard<std::mutex> lock(resultsMutex);
                        errors.push_back(std::string("Exception: ") + e.what());
                    }
                    failureCount++;
                }
            });
        }

        // Wait for all concurrent operations to complete
        for (auto& worker : workers) {
            worker.join();
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    int expectedTotal = LOCK_CYCLES * CONCURRENT_SESSIONS * 4; // create + lock + unlock + end per cycle
    std::cout << "\n[STRESS TEST RESULTS - Session Lock/Unlock Cycles]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";
    std::cout << "  Avg per Cycle: " << (double)duration.count() / LOCK_CYCLES << " ms\n";

    if (failureCount > 0) {
        std::cout << "\n[STRESS TEST ERROR DETAILS]\n";
        for (int i = 0; i < std::min(10, (int)errors.size()); ++i) {
            std::cout << "  - " << errors[i] << "\n";
        }
        if (errors.size() > 10) {
            std::cout << "  ... and " << (errors.size() - 10) << " more errors\n";
        }
    }

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.unregisterDevice(deviceId);
    }
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All lock/unlock cycles must complete without failure");
    KMS_TEST_CHECK(successCount > (expectedTotal * 95 / 100), "At least 95% of operations must succeed");

    std::cout << "[PASS] testSessionLockUnlockCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 3 - Concurrent Multi-Device Sessions
// Validates thread safety and resource management under concurrent load
void testConcurrentMultiDeviceSessions() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 3 - Concurrent Multi-Device Sessions\n";
    std::cout << "========================================\n";

    const int TOTAL_DEVICES = 50;
    const int CONCURRENT_THREADS = 8;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& deviceRegistry = DeviceRegistryService::instance();
    auto& sessionCoord = SessionCoordinatorService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_concurrent_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_concurrent_user", "stress_pass_789", "Concurrent Test User", "concurrent@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    // Setup: Create many devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < TOTAL_DEVICES; ++i) {
        std::string devId = Uuid::generate();
        std::string macAddr;
        {
            std::ostringstream oss;
            oss << "02:" << std::hex << std::setfill('0') 
                << std::setw(2) << (i / 256) << ":"
                << std::setw(2) << (i % 256) << ":44:55:66";
            macAddr = oss.str();
        }
        
        core::LabDevice device;
        device.deviceId = devId;
        device.macAddress = macAddr;
        device.hostname = "stress-concurrent-device-" + std::to_string(i);
        device.userId = userId;
        device.isOnline = true;
        device.lastSeen = std::time(nullptr);

        auto regRes = deviceRegistry.registerDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == TOTAL_DEVICES, "All devices must register successfully");

    std::cout << "[INFO] Setup complete. Running " << CONCURRENT_THREADS << " concurrent threads on " << TOTAL_DEVICES << " devices...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    // Spawn concurrent worker threads
    std::vector<std::thread> workers;
    for (int t = 0; t < CONCURRENT_THREADS; ++t) {
        workers.emplace_back([&, t]() {
            size_t devIndex = t;
            while (devIndex < deviceIds.size()) {
                try {
                    const auto& deviceId = deviceIds[devIndex];

                    auto createRes = sessionCoord.createSession(userId, deviceId, "concurrent_test_" + std::to_string(t));
                    if (createRes.isOk()) {
                        auto sessionId = createRes.value();
                        auto endRes = sessionCoord.endSession(sessionId);
                        if (endRes.isOk()) {
                            successCount++;
                        } else {
                            failureCount++;
                        }
                    } else {
                        failureCount++;
                    }

                    devIndex += CONCURRENT_THREADS;
                } catch (...) {
                    failureCount++;
                    devIndex += CONCURRENT_THREADS;
                }
            }
        });
    }

    // Wait for all workers to complete
    for (auto& worker : workers) {
        worker.join();
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    std::cout << "\n[STRESS TEST RESULTS - Concurrent Multi-Device]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << TOTAL_DEVICES << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";
    std::cout << "  Throughput: " << (double)(successCount + failureCount) * 1000 / duration.count() << " ops/sec\n";

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.unregisterDevice(deviceId);
    }
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All concurrent operations must complete without failure");
    KMS_TEST_CHECK(successCount == TOTAL_DEVICES, "All devices must process successfully");

    std::cout << "[PASS] testConcurrentMultiDeviceSessions - " << successCount << " operations completed\n\n";
}

int main() {
    try {
        WinsockGuard wsGuard;
        
        std::cout << "\n========================================\n";
        std::cout << "PHASE N: KMS STRESS TEST SUITE\n";
        std::cout << "========================================\n";
        std::cout << "Objective: Validate stability under sustained load\n";
        std::cout << "  - Screen capture start/stop cycles (100)\n";
        std::cout << "  - Session lock/unlock cycles (100)\n";
        std::cout << "  - Concurrent multi-device sessions (50 devices, 8 threads)\n";
        std::cout << "========================================\n";

        auto testStart = std::chrono::high_resolution_clock::now();

        // Run all stress tests
        testScreenCaptureCycles();
        testSessionLockUnlockCycles();
        testConcurrentMultiDeviceSessions();

        auto testEnd = std::chrono::high_resolution_clock::now();
        auto totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(testEnd - testStart);

        std::cout << "\n========================================\n";
        std::cout << "ALL PHASE N STRESS TESTS PASSED\n";
        std::cout << "Total Duration: " << totalDuration.count() << " ms\n";
        std::cout << "========================================\n";

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[CRITICAL ERROR] " << e.what() << std::endl;
        return 1;
    }
}
