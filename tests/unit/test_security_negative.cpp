#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "database/src/DatabaseManager.hpp"

#include <iostream>
#include <thread>
#include <vector>
#include <atomic>
#include <cstdlib>
#include <filesystem>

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

void testSecurityNegativeAndConcurrency() {
    using namespace server::http;
    using namespace server::services;

    std::cout << "[INFO] Starting testSecurityNegativeAndConcurrency..." << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // 1. Password Strength Validation Negative Tests
    KMS_TEST_CHECK(!AuthService::validatePasswordStrength("").isOk(), "Empty password must be rejected");
    KMS_TEST_CHECK(!AuthService::validatePasswordStrength("short").isOk(), "Short password (<8 chars) must be rejected");
    KMS_TEST_CHECK(!AuthService::validatePasswordStrength("alllettersonly").isOk(), "Password without digits/specials must be rejected");
    KMS_TEST_CHECK(!AuthService::validatePasswordStrength("1234567890").isOk(), "Password without letters must be rejected");
    KMS_TEST_CHECK(AuthService::validatePasswordStrength("SecureP@ss2026").isOk(), "Valid complex password must be accepted");

    // 2. Setup initial admin for tests if needed
    if (!AuthService::instance().hasAnyAdmin()) {
        auto adminRes = AuthService::instance().setupInitialAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
        KMS_TEST_CHECK(adminRes.isOk(), "Initial admin setup must succeed");
    }

    // 3. Brute-Force Rate Limiting & Account Lockout
    std::string testVictimEmail = "brute_target@karunya.edu";
    core::UserRecord targetUser;
    targetUser.userId = core::Uuid::generateV4();
    targetUser.email = testVictimEmail;
    targetUser.username = testVictimEmail;
    targetUser.fullName = "Brute Force Victim";
    targetUser.role = core::UserRole::Faculty;
    targetUser.passwordHash = core::security::CryptoUtils::hashPassword("CorrectPass#2026");
    auto createRes = AuthService::instance().createUser(targetUser);
    KMS_TEST_CHECK(createRes.isOk(), "Create target user for brute force test");

    // Perform 4 failed logins - must be rejected with invalid credentials
    for (int i = 0; i < 4; ++i) {
        auto failLogin = AuthService::instance().login(testVictimEmail, "WrongPassword#123");
        KMS_TEST_CHECK(!failLogin.isOk(), "Wrong password must fail");
    }

    // 5th failed login must trigger account lockout
    auto lockoutLogin = AuthService::instance().login(testVictimEmail, "WrongPassword#123");
    KMS_TEST_CHECK(!lockoutLogin.isOk(), "5th attempt must fail");
    KMS_TEST_CHECK(lockoutLogin.error().find("locked") != std::string::npos, "Lockout message must contain 'locked'");

    // Even with CORRECT password, locked account must be rejected during lockout period
    auto lockedWithCorrect = AuthService::instance().login(testVictimEmail, "CorrectPass#2026");
    KMS_TEST_CHECK(!lockedWithCorrect.isOk(), "Locked account must reject even correct password");
    KMS_TEST_CHECK(lockedWithCorrect.error().find("locked") != std::string::npos, "Must report account is locked");

    // 4. Negative Device Screen Feed Authorization Tests
    std::string dummyDevId = "dev-unauth-test-01";
    core::DeviceInfo testDev;
    testDev.deviceId = dummyDevId;
    testDev.hostname = "SEC-TEST-PC";
    testDev.status = core::DeviceStatus::Approved;
    testDev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(testDev);

    HttpRequest screenReq;
    screenReq.method = HttpMethod::Get;
    screenReq.path = "/api/v1/devices/" + dummyDevId + "/screen";
    screenReq.queryParams["id"] = dummyDevId;

    // Missing token -> 401
    auto noTokenResp = router.route(screenReq);
    KMS_TEST_CHECK(noTokenResp.statusCode == 401, "Screen feed without token must return 401");

    // Forged/invalid token -> 401
    screenReq.headers["X-Device-Token"] = "forged-fake-token-12345";
    auto fakeTokenResp = router.route(screenReq);
    KMS_TEST_CHECK(fakeTokenResp.statusCode == 401, "Screen feed with invalid token must return 401");

    // 5. Device Registration Input Sanitization & Takeover Prevention
    HttpRequest badDevReq;
    badDevReq.method = HttpMethod::Post;
    badDevReq.path = "/api/v1/devices/register";
    core::json::Value badBody(core::json::Object{});
    badBody["deviceId"] = "../../../etc/shadow"; // Path traversal attempt
    badBody["hostname"] = "TEST-PC";
    badDevReq.body = badBody.serialize();
    auto badDevResp = router.route(badDevReq);
    KMS_TEST_CHECK(badDevResp.statusCode == 400, "Device ID with path traversal characters must return 400");

    // Overly long deviceId (>64 chars)
    badBody["deviceId"] = std::string(100, 'A');
    badDevReq.body = badBody.serialize();
    auto longDevResp = router.route(badDevReq);
    KMS_TEST_CHECK(longDevResp.statusCode == 400, "Device ID longer than 64 characters must return 400");

    // Attempt to hijack Online device without existing token
    testDev.status = core::DeviceStatus::Online;
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(testDev);

    HttpRequest hijackReq;
    hijackReq.method = HttpMethod::Post;
    hijackReq.path = "/api/v1/devices/register";
    core::json::Value hijackBody(core::json::Object{});
    hijackBody["deviceId"] = dummyDevId;
    hijackBody["hostname"] = "HIJACKER";
    hijackReq.body = hijackBody.serialize();
    auto hijackResp = router.route(hijackReq);
    KMS_TEST_CHECK(hijackResp.statusCode == 403, "Unauthenticated takeover of Online device must return 403 Forbidden");

    // 6. Multi-Threaded Concurrency Test (20 concurrent threads)
    std::atomic<int> successCount{0};
    std::atomic<int> errorCount{0};
    constexpr int NUM_THREADS = 20;
    std::vector<std::thread> workers;
    workers.reserve(NUM_THREADS);

    for (int i = 0; i < NUM_THREADS; ++i) {
        workers.emplace_back([&, i]() {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/health";
            auto resp = router.route(req);
            if (resp.statusCode == 200) {
                successCount++;
            } else {
                errorCount++;
            }
        });
    }

    for (auto& t : workers) {
        if (t.joinable()) t.join();
    }

    KMS_TEST_CHECK(successCount.load() == NUM_THREADS, "All concurrent requests must succeed");
    KMS_TEST_CHECK(errorCount.load() == 0, "No concurrent requests should fail");

    // Clean up test data
    (void)AuthService::instance().deleteUser(targetUser.userId);
    (void)DeviceRegistryService::instance().deleteDevice(dummyDevId);

    std::cout << "[PASS] testSecurityNegativeAndConcurrency (Negative Auth, Lockout, Screen Auth, Injection & Concurrency)" << std::endl;
}

} // namespace kms::tests
