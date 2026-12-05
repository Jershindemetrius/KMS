#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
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
#include <cstring>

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

// Helper: Get current process memory usage (approximate)
struct MemoryStats {
    long rssKb = 0;
    long vmsKb = 0;
};

static MemoryStats getMemoryStats() {
    MemoryStats stats;
    return stats;
}

// PHASE N: Stress Test 4 - High-Volume Audit Log Generation
void testAuditLogVolumeStress() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 4 - High-Volume Audit Log Generation\n";
    std::cout << "========================================\n";

    const int AUDIT_EVENTS = 2000;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& auditService = AuditService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_audit_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_audit_user", "audit_pass", "Audit Test User", "audit@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Generating " << AUDIT_EVENTS << " audit events...\n";
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < AUDIT_EVENTS; ++i) {
        try {
            std::string action = "stress_action_" + std::to_string(i % 10);
            std::string outcome = (i % 5 == 0) ? "Failure" : "Success";
            std::string details = "{\"eventIndex\":" + std::to_string(i) + "}";
            std::string targetDev = "dev-" + std::to_string(i % 20);

            auditService.recordEvent(userId, core::UserRole::Admin, action, outcome, details, targetDev, "127.0.0.1");
            successCount++;
        } catch (const std::exception& e) {
            failureCount++;
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    std::cout << "\n[STRESS TEST RESULTS - Audit Log Volume]\n";
    std::cout << "  Total Events: " << (successCount + failureCount) << " / " << AUDIT_EVENTS << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";
    if (duration.count() > 0) {
        std::cout << "  Throughput: " << (double)(successCount + failureCount) * 1000 / duration.count() << " events/sec\n";
    }

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All audit events must log successfully");
    KMS_TEST_CHECK(successCount == AUDIT_EVENTS, "All events must be recorded");

    std::cout << "[PASS] testAuditLogVolumeStress - " << successCount << " events logged\n\n";
}

// PHASE N: Stress Test 5 - Device Registration/Unregistration Cycles
void testDeviceRegistrationCycles() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 5 - Device Registration/Unregistration Cycles\n";
    std::cout << "========================================\n";

    const int REGISTRATION_CYCLES = 200;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& deviceRegistry = DeviceRegistryService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_device_reg_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_device_reg_user", "device_pass", "Device Reg User", "devreg@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Performing " << REGISTRATION_CYCLES << " register/unregister cycles...\n";
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int cycle = 0; cycle < REGISTRATION_CYCLES; ++cycle) {
        try {
            std::string devId = core::Uuid::generateV4();
            std::string macAddr = "03:" + std::to_string((cycle / 10000) % 256) + ":" 
                                + std::to_string((cycle / 100) % 256) + ":" 
                                + std::to_string((cycle / 1) % 256) + ":00:00";

            core::DeviceInfo device;
            device.deviceId = devId;
            device.macAddresses = {macAddr};
            device.hostname = "stress-reg-device-" + std::to_string(cycle);
            device.status = (cycle % 2 == 0) ? core::DeviceStatus::Online : core::DeviceStatus::Offline;
            device.currentIpAddress = "127.0.0.1";

            // Register
            auto regRes = deviceRegistry.registerOrUpdateDevice(device);
            if (!regRes.isOk()) {
                failureCount++;
                continue;
            }
            successCount++;

            // Unregister / Delete
            auto unregRes = deviceRegistry.deleteDevice(devId);
            if (!unregRes.isOk()) {
                failureCount++;
                continue;
            }
            successCount++;

        } catch (const std::exception& e) {
            failureCount++;
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    int expectedTotal = REGISTRATION_CYCLES * 2;
    std::cout << "\n[STRESS TEST RESULTS - Device Registration Cycles]\n";
    std::cout << "  Total Operations: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All registration operations must succeed");
    KMS_TEST_CHECK(successCount == expectedTotal, "All operations must complete");

    std::cout << "[PASS] testDeviceRegistrationCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 6 - Rapid User Authentication Attempts
void testAuthenticationStress() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 6 - Rapid Authentication Attempts\n";
    std::cout << "========================================\n";

    const int AUTH_ATTEMPTS = 500;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_auth_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "stress_auth_user", "auth_password_123", "Auth Test User", "auth@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Performing " << AUTH_ATTEMPTS << " authentication attempts...\n";
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int attempt = 0; attempt < AUTH_ATTEMPTS; ++attempt) {
        try {
            // Successful login
            auto loginRes = authService.login("stress_auth_user", "auth_password_123");
            if (loginRes.isOk()) {
                successCount++;
            } else {
                failureCount++;
            }

            // Failed login (wrong password)
            auto failRes = authService.login("stress_auth_user", "wrong_password");
            if (!failRes.isOk()) {
                successCount++;
            } else {
                failureCount++;
            }

        } catch (const std::exception& e) {
            failureCount++;
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    int expectedTotal = AUTH_ATTEMPTS * 2;
    std::cout << "\n[STRESS TEST RESULTS - Authentication Attempts]\n";
    std::cout << "  Total Attempts: " << (successCount + failureCount) << " / " << expectedTotal << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All authentication operations must handle correctly");
    KMS_TEST_CHECK(successCount == expectedTotal, "All auth ops must complete");

    std::cout << "[PASS] testAuthenticationStress - " << successCount << " auth operations handled\n\n";
}

extern "C" void runStressResourcesTests() {
    try {
        core::networking::WinsockGuard::ensureInitialized();

        std::cout << "\n========================================\n";
        std::cout << "PHASE N: KMS RESOURCE STRESS TEST SUITE\n";
        std::cout << "========================================\n";

        auto testStart = std::chrono::high_resolution_clock::now();

        testAuditLogVolumeStress();
        testDeviceRegistrationCycles();
        testAuthenticationStress();

        auto testEnd = std::chrono::high_resolution_clock::now();
        auto totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(testEnd - testStart);

        std::cout << "\n========================================\n";
        std::cout << "ALL PHASE N RESOURCE STRESS TESTS PASSED\n";
        std::cout << "Total Duration: " << totalDuration.count() << " ms\n";
        std::cout << "========================================\n";
    } catch (const std::exception& e) {
        std::cerr << "[CRITICAL ERROR] " << e.what() << std::endl;
        std::exit(1);
    }
}
