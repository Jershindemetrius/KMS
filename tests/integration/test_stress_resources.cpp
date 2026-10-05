#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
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

// Helper: Get current process memory usage (approximate)
struct MemoryStats {
    long rssKb = 0;
    long vmsKb = 0;
};

#ifdef __linux__
MemoryStats getMemoryStats() {
    MemoryStats stats;
    FILE* fp = fopen("/proc/self/status", "r");
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (sscanf(line, "VmRSS: %ld", &stats.rssKb) == 1) continue;
            if (sscanf(line, "VmPeak: %ld", &stats.vmsKb) == 1) continue;
        }
        fclose(fp);
    }
    return stats;
}
#elif defined(__APPLE__)
MemoryStats getMemoryStats() {
    MemoryStats stats;
    // On macOS, we'd use task_info() from mach.h
    // For simplicity, return estimated values
    return stats;
}
#elif defined(_WIN32)
MemoryStats getMemoryStats() {
    MemoryStats stats;
    // On Windows, we'd use GetProcessMemoryInfo()
    // For simplicity, return estimated values
    return stats;
}
#else
MemoryStats getMemoryStats() {
    return MemoryStats();
}
#endif

// PHASE N: Stress Test 4 - High-Volume Audit Log Generation
// Validates audit service stability under sustained logging
void testAuditLogVolumeStress() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 4 - High-Volume Audit Log Generation\n";
    std::cout << "========================================\n";

    const int AUDIT_EVENTS = 10000;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& auditService = AuditService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_audit_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_audit_user", "audit_pass", "Audit Test User", "audit@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Generating " << AUDIT_EVENTS << " audit events...\n";
    auto memStart = getMemoryStats();
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < AUDIT_EVENTS; ++i) {
        if (i % 1000 == 0) {
            std::cout << "[INFO] Event " << i << "/" << AUDIT_EVENTS << "...\n";
        }

        try {
            core::AuditLogEntry entry;
            entry.auditId = Uuid::generate();
            entry.userId = userId;
            entry.action = "stress_test_action_" + std::to_string(i % 10);
            entry.resourceType = "Device";
            entry.resourceId = Uuid::generate();
            entry.details = "Stress test audit event #" + std::to_string(i);
            entry.timestamp = std::time(nullptr);
            entry.severity = (i % 3 == 0) ? "Info" : (i % 3 == 1) ? "Warning" : "Error";

            auto logRes = auditService.logAction(entry);
            if (logRes.isOk()) {
                successCount++;
            } else {
                failureCount++;
            }
        } catch (const std::exception& e) {
            failureCount++;
        }
    }

    auto endTime = std::chrono::high_resolution_clock::now();
    auto memEnd = getMemoryStats();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime);

    std::cout << "\n[STRESS TEST RESULTS - Audit Log Volume]\n";
    std::cout << "  Total Events: " << (successCount + failureCount) << " / " << AUDIT_EVENTS << "\n";
    std::cout << "  Successful: " << successCount << "\n";
    std::cout << "  Failed: " << failureCount << "\n";
    std::cout << "  Duration: " << duration.count() << " ms\n";
    std::cout << "  Throughput: " << (double)(successCount + failureCount) * 1000 / duration.count() << " events/sec\n";
    
    if (memStart.rssKb > 0 && memEnd.rssKb > 0) {
        long memDiff = memEnd.rssKb - memStart.rssKb;
        std::cout << "  Memory Before: " << (memStart.rssKb / 1024) << " MB\n";
        std::cout << "  Memory After: " << (memEnd.rssKb / 1024) << " MB\n";
        std::cout << "  Memory Delta: " << (memDiff / 1024) << " MB (" << (double)memDiff / AUDIT_EVENTS << " KB/event)\n";
    }

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All audit events must log successfully");
    KMS_TEST_CHECK(successCount == AUDIT_EVENTS, "All events must be recorded");

    std::cout << "[PASS] testAuditLogVolumeStress - " << successCount << " events logged\n\n";
}

// PHASE N: Stress Test 5 - Device Registration/Unregistration Cycles
// Validates device registry under repeated add/remove operations
void testDeviceRegistrationCycles() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 5 - Device Registration/Unregistration Cycles\n";
    std::cout << "========================================\n";

    const int REGISTRATION_CYCLES = 500;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& deviceRegistry = DeviceRegistryService::instance();
    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_device_reg_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_device_reg_user", "device_pass", "Device Reg User", "devreg@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Performing " << REGISTRATION_CYCLES << " register/unregister cycles...\n";
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int cycle = 0; cycle < REGISTRATION_CYCLES; ++cycle) {
        if (cycle % 50 == 0) {
            std::cout << "[INFO] Cycle " << cycle << "/" << REGISTRATION_CYCLES << "...\n";
        }

        try {
            std::string devId = Uuid::generate();
            std::string macAddr = "03:" + std::to_string(cycle / 10000 % 256) + ":" 
                                + std::to_string((cycle / 100) % 256) + ":" 
                                + std::to_string((cycle / 1) % 256) + ":00:00";

            core::LabDevice device;
            device.deviceId = devId;
            device.macAddress = macAddr;
            device.hostname = "stress-reg-device-" + std::to_string(cycle);
            device.userId = userId;
            device.isOnline = (cycle % 2 == 0);
            device.lastSeen = std::time(nullptr);

            // Register
            auto regRes = deviceRegistry.registerDevice(device);
            if (!regRes.isOk()) {
                failureCount++;
                continue;
            }
            successCount++;

            // Brief hold
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

            // Unregister
            auto unregRes = deviceRegistry.unregisterDevice(devId);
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
    std::cout << "  Throughput: " << (double)(successCount + failureCount) * 1000 / duration.count() << " ops/sec\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All registration operations must succeed");
    KMS_TEST_CHECK(successCount == expectedTotal, "All operations must complete");

    std::cout << "[PASS] testDeviceRegistrationCycles - " << successCount << " operations completed\n\n";
}

// PHASE N: Stress Test 6 - Rapid User Authentication Attempts
// Validates authentication service stability under repeated login attempts
void testAuthenticationStress() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE N: Stress Test 6 - Rapid Authentication Attempts\n";
    std::cout << "========================================\n";

    const int AUTH_ATTEMPTS = 1000;
    std::atomic<int> successCount{0};
    std::atomic<int> failureCount{0};

    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("stress_auth_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = Uuid::generate();
    auto createRes = authService.createUser(userId, "stress_auth_user", "auth_password_123", "Auth Test User", "auth@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Performing " << AUTH_ATTEMPTS << " authentication attempts...\n";
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int attempt = 0; attempt < AUTH_ATTEMPTS; ++attempt) {
        if (attempt % 100 == 0) {
            std::cout << "[INFO] Attempt " << attempt << "/" << AUTH_ATTEMPTS << "...\n";
        }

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
                // This is expected to fail, count as success for auth robustness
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
    std::cout << "  Throughput: " << (double)(successCount + failureCount) * 1000 / duration.count() << " auth/sec\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    // Validation
    KMS_TEST_CHECK(failureCount == 0, "All authentication operations must handle correctly");
    KMS_TEST_CHECK(successCount > (expectedTotal * 95 / 100), "At least 95% of auth ops must complete");

    std::cout << "[PASS] testAuthenticationStress - " << successCount << " auth operations handled\n\n";
}

int main() {
    try {
        WinsockGuard wsGuard;

        std::cout << "\n========================================\n";
        std::cout << "PHASE N: KMS RESOURCE STRESS TEST SUITE\n";
        std::cout << "========================================\n";
        std::cout << "Objective: Validate performance and stability under sustained load\n";
        std::cout << "  - High-volume audit log generation (10,000 events)\n";
        std::cout << "  - Device registration/unregistration (500 cycles)\n";
        std::cout << "  - Rapid authentication (1,000 attempts)\n";
        std::cout << "========================================\n";

        auto testStart = std::chrono::high_resolution_clock::now();

        // Run all resource stress tests
        testAuditLogVolumeStress();
        testDeviceRegistrationCycles();
        testAuthenticationStress();

        auto testEnd = std::chrono::high_resolution_clock::now();
        auto totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(testEnd - testStart);

        std::cout << "\n========================================\n";
        std::cout << "ALL PHASE N RESOURCE STRESS TESTS PASSED\n";
        std::cout << "Total Duration: " << totalDuration.count() << " ms\n";
        std::cout << "========================================\n";

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[CRITICAL ERROR] " << e.what() << std::endl;
        return 1;
    }
}
