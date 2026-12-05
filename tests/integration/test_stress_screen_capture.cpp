#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Types.hpp"
#include "core/common/Constants.hpp"
#include "core/security/CryptoUtils.hpp"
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

static core::Result<void> createTestUser(AuthService& auth, const std::string& userId, const std::string& username, const std::string& password, const std::string& fullName, const std::string& email, const std::string& roleStr) {
    UserRecord u;
    u.userId = userId;
    u.username = username;
    u.passwordHash = core::security::CryptoUtils::hashPassword(password);
    u.fullName = fullName;
    u.email = email;
    u.role = core::stringToRole(roleStr);
    u.isActive = true;
    return auth.createUser(u);
}

// PHASE N: Stress Test 1 - Screen Capture Start/Stop Cycles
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
    
    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_screen_user", "stress_pass_123", "Stress Test User", "stress@test.local", "Faculty");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    ClassRecord cl;
    cl.classId = "class_screen_stress";
    cl.courseCode = "CS901";
    cl.courseName = "Stress Testing";
    cl.section = "A";
    (void)sessionCoord.createClass(cl);

    // Setup: Create test devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < DEVICES_PER_TEST; ++i) {
        std::string devId = core::Uuid::generateV4();
        std::string macAddr = "00:11:22:33:44:" + std::string(2, '0' + (i % 10));
        
        core::DeviceInfo device;
        device.deviceId = devId;
        device.macAddresses = {macAddr};
        device.hostname = "stress-device-" + std::to_string(i);
        device.currentIpAddress = "127.0.0.1";
        device.status = core::DeviceStatus::Online;

        auto regRes = deviceRegistry.registerOrUpdateDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == DEVICES_PER_TEST, "All test devices must register successfully");

    std::cout << "[INFO] Setup complete. Testing " << CAPTURE_CYCLES << " capture cycles on " << DEVICES_PER_TEST << " devices...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    // Stress test: Perform repeated capture cycles
    for (int cycle = 0; cycle < CAPTURE_CYCLES; ++cycle) {
        if (cycle % 20 == 0) {
            std::cout << "[INFO] Cycle " << cycle << "/" << CAPTURE_CYCLES << "...\n";
        }

        for (const auto& deviceId : deviceIds) {
            try {
                // Update frame in registry (valid full-size buffer: the
                // service rejects short buffers for the claimed dimensions).
                std::vector<uint8_t> frameData(static_cast<size_t>(640) * 480 * 4, static_cast<uint8_t>(cycle & 0xFF));
                frameData[0] = 1; frameData[1] = 2; frameData[2] = 3; frameData[3] = 4; frameData[4] = 5;
                auto frameRes = deviceRegistry.updateScreenFrame(deviceId, frameData, 640, 480);
                if (!frameRes.isOk()) {
                    failureCount++;
                    continue;
                }

                auto latest = deviceRegistry.getLatestScreenFrame(deviceId);
                if (latest.data.size() == frameData.size() && latest.width == 640) {
                    successCount++;
                } else {
                    failureCount++;
                }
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

    int expectedTotal = CAPTURE_CYCLES * DEVICES_PER_TEST;
    std::cout << "\n[STRESS TEST RESULTS - Screen Capture Cycles]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.deleteDevice(deviceId);
    }
    (void)sessionCoord.deleteClass("class_screen_stress");
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All capture cycles must complete without failure");
    KMS_TEST_CHECK(successCount == expectedTotal, "All operations must succeed");

    std::cout << "[PASS] testScreenCaptureCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 2 - Session Lock/Unlock Cycles
void testSessionLockUnlockCycles() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 2 - Session Lock/Unlock Cycles\n";
    std::cout << "========================================\n";

    const int LOCK_CYCLES = 50;
    const int CONCURRENT_SESSIONS = 5;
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

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_lock_user", "stress_pass_456", "Lock Test User", "lock@test.local", "Faculty");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    ClassRecord cl;
    cl.classId = "class_lock_stress";
    cl.courseCode = "CS902";
    cl.courseName = "Session Locking Stress";
    cl.section = "B";
    (void)sessionCoord.createClass(cl);
    // Session start requires class ownership: assign the stress faculty first.
    KMS_TEST_CHECK(sessionCoord.assignFacultyToClass("class_lock_stress", userId).isOk(), "Stress faculty assignment must succeed");

    // Setup: Create test devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < CONCURRENT_SESSIONS; ++i) {
        std::string devId = core::Uuid::generateV4();
        std::string macAddr = "01:22:33:44:55:" + std::string(2, '0' + (i % 10));
        
        core::DeviceInfo device;
        device.deviceId = devId;
        device.macAddresses = {macAddr};
        device.hostname = "stress-lock-device-" + std::to_string(i);
        device.currentIpAddress = "127.0.0.1";
        device.status = core::DeviceStatus::Online;

        auto regRes = deviceRegistry.registerOrUpdateDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == CONCURRENT_SESSIONS, "All test devices must register successfully");

    std::cout << "[INFO] Setup complete. Testing " << LOCK_CYCLES << " lock/unlock cycles on " << CONCURRENT_SESSIONS << " sessions...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    for (int cycle = 0; cycle < LOCK_CYCLES; ++cycle) {
        std::vector<std::thread> workers;

        for (const auto& deviceId : deviceIds) {
            workers.emplace_back([&, deviceId]() {
                try {
                    // 1. Start Session
                    core::LabSessionPolicy policy;
                    policy.screenLock = core::PolicyPermission::Deny;
                    auto createRes = sessionCoord.startSession("class_lock_stress", userId, "Lock Test Session", policy);
                    if (!createRes.isOk()) {
                        failureCount++;
                        return;
                    }
                    auto sessionId = createRes.value();
                    successCount++;

                    // 2. Lock policy
                    policy.screenLock = core::PolicyPermission::Allow;
                    auto updateRes = sessionCoord.updateSessionPolicy(sessionId, policy, userId);
                    if (updateRes.isOk()) successCount++;
                    else failureCount++;

                    // 3. Unlock policy
                    policy.screenLock = core::PolicyPermission::Deny;
                    auto unlockRes = sessionCoord.updateSessionPolicy(sessionId, policy, userId);
                    if (unlockRes.isOk()) successCount++;
                    else failureCount++;

                    // 4. End session
                    auto endRes = sessionCoord.endSession(sessionId, userId);
                    if (endRes.isOk()) successCount++;
                    else failureCount++;

                } catch (const std::exception& e) {
                    {
                        std::lock_guard<std::mutex> lock(resultsMutex);
                        errors.push_back(std::string("Exception: ") + e.what());
                    }
                    failureCount++;
                }
            });
        }

        for (auto& worker : workers) {
            worker.join();
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    int expectedTotal = LOCK_CYCLES * CONCURRENT_SESSIONS * 4;
    std::cout << "\n[STRESS TEST RESULTS - Session Lock/Unlock Cycles]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.deleteDevice(deviceId);
    }
    (void)sessionCoord.deleteClass("class_lock_stress");
    (void)authService.deleteUser(userId);

    KMS_TEST_CHECK(failureCount == 0, "All lock/unlock cycles must complete without failure");
    KMS_TEST_CHECK(successCount == expectedTotal, "All operations must succeed");

    std::cout << "[PASS] testSessionLockUnlockCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 3 - Concurrent Multi-Device Sessions
void testConcurrentMultiDeviceSessions() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 3 - Concurrent Multi-Device Sessions\n";
    std::cout << "========================================\n";

    const int TOTAL_DEVICES = 30;
    const int CONCURRENT_THREADS = 6;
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

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_concurrent_user", "stress_pass_789", "Concurrent Test User", "concurrent@test.local", "Faculty");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    ClassRecord cl;
    cl.classId = "class_concurrent_stress";
    cl.courseCode = "CS903";
    cl.courseName = "Concurrent Scale Stress";
    cl.section = "C";
    (void)sessionCoord.createClass(cl);
    // Session start requires class ownership: assign the stress faculty first.
    KMS_TEST_CHECK(sessionCoord.assignFacultyToClass("class_concurrent_stress", userId).isOk(), "Stress faculty assignment must succeed");

    // Setup: Create many devices
    std::vector<std::string> deviceIds;
    for (int i = 0; i < TOTAL_DEVICES; ++i) {
        std::string devId = core::Uuid::generateV4();
        std::string macAddr;
        {
            std::ostringstream oss;
            oss << "02:" << std::hex << std::setfill('0') 
                << std::setw(2) << (i / 256) << ":"
                << std::setw(2) << (i % 256) << ":44:55:66";
            macAddr = oss.str();
        }
        
        core::DeviceInfo device;
        device.deviceId = devId;
        device.macAddresses = {macAddr};
        device.hostname = "stress-concurrent-device-" + std::to_string(i);
        device.currentIpAddress = "127.0.0.1";
        device.status = core::DeviceStatus::Online;

        auto regRes = deviceRegistry.registerOrUpdateDevice(device);
        if (regRes.isOk()) {
            deviceIds.push_back(devId);
        }
    }
    KMS_TEST_CHECK(deviceIds.size() == TOTAL_DEVICES, "All devices must register successfully");

    std::cout << "[INFO] Setup complete. Running " << CONCURRENT_THREADS << " concurrent threads on " << TOTAL_DEVICES << " devices...\n";

    auto startTime = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> workers;
    for (int t = 0; t < CONCURRENT_THREADS; ++t) {
        workers.emplace_back([&, t]() {
            size_t devIndex = t;
            while (devIndex < deviceIds.size()) {
                try {
                    const auto& deviceId = deviceIds[devIndex];

                    core::LabSessionPolicy policy;
                    auto createRes = sessionCoord.startSession("class_concurrent_stress", userId, "Session " + deviceId, policy);
                    if (createRes.isOk()) {
                        auto sessionId = createRes.value();
                        auto endRes = sessionCoord.endSession(sessionId, userId);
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

    // Cleanup
    for (const auto& deviceId : deviceIds) {
        (void)deviceRegistry.deleteDevice(deviceId);
    }
    (void)sessionCoord.deleteClass("class_concurrent_stress");
    (void)authService.deleteUser(userId);

    KMS_TEST_CHECK(failureCount == 0, "All concurrent operations must complete without failure");
    KMS_TEST_CHECK(successCount == TOTAL_DEVICES, "All devices must process successfully");

    std::cout << "[PASS] testConcurrentMultiDeviceSessions - " << successCount << " operations completed\n\n";
}

extern "C" void runStressScreenCaptureTests() {
    try {
        core::networking::WinsockGuard::ensureInitialized();
        
        std::cout << "\n========================================\n";
        std::cout << "PHASE N: KMS SCREEN CAPTURE & SESSION STRESS TEST SUITE\n";
        std::cout << "========================================\n";

        auto testStart = std::chrono::high_resolution_clock::now();

        testScreenCaptureCycles();
        testSessionLockUnlockCycles();
        testConcurrentMultiDeviceSessions();

        auto testEnd = std::chrono::high_resolution_clock::now();
        auto totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(testEnd - testStart);

        std::cout << "\n========================================\n";
        std::cout << "ALL PHASE N SCREEN CAPTURE STRESS TESTS PASSED\n";
        std::cout << "Total Duration: " << totalDuration.count() << " ms\n";
        std::cout << "========================================\n";
    } catch (const std::exception& e) {
        std::cerr << "[CRITICAL ERROR] " << e.what() << std::endl;
        std::exit(1);
    }
}
