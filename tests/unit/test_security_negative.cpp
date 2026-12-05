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

    // 7. Expired Session Token & Role Authorization Negative Tests
    // 7a. CryptoUtils constant-time compare verification
    KMS_TEST_CHECK(core::security::CryptoUtils::constantTimeCompare("secretPassword123", "secretPassword123"), "Constant time compare identical strings");
    KMS_TEST_CHECK(!core::security::CryptoUtils::constantTimeCompare("secretPassword123", "secretPassword124"), "Constant time compare differing last char");
    KMS_TEST_CHECK(!core::security::CryptoUtils::constantTimeCompare("short", "longerString"), "Constant time compare differing lengths");

    // 7b. Invalid and tampered Bearer token verification
    HttpRequest invalidTokenReq;
    invalidTokenReq.method = HttpMethod::Get;
    invalidTokenReq.path = "/api/v1/auth/me";
    invalidTokenReq.headers["Authorization"] = "Bearer tampered.invalid.hmac.signature";
    auto invalidTokenResp = router.route(invalidTokenReq);
    KMS_TEST_CHECK(invalidTokenResp.statusCode == 401, "Tampered session token must return 401 Unauthorized");

    // 7c. Role Authorization: Student account attempting Admin/Faculty endpoints
    std::string studentEmail = "test_student_role@karunya.edu";
    core::UserRecord studentRecord;
    studentRecord.userId = core::Uuid::generateV4();
    studentRecord.email = studentEmail;
    studentRecord.username = studentEmail;
    studentRecord.fullName = "Test Student Auth";
    studentRecord.role = core::UserRole::Student;
    studentRecord.passwordHash = core::security::CryptoUtils::hashPassword("StudentPass#2026");
    auto createStuRes = AuthService::instance().createUser(studentRecord);
    KMS_TEST_CHECK(createStuRes.isOk(), "Create student user for authorization test");

    auto stuLogin = AuthService::instance().login(studentEmail, "StudentPass#2026");
    KMS_TEST_CHECK(stuLogin.isOk(), "Student login must succeed");
    std::string studentToken = stuLogin.value().token;

    // Student attempting to list all devices (Requires Admin or Faculty) -> 403 Forbidden
    HttpRequest stuDevReq;
    stuDevReq.method = HttpMethod::Get;
    stuDevReq.path = "/api/v1/devices";
    stuDevReq.headers["Authorization"] = "Bearer " + studentToken;
    auto stuDevResp = router.route(stuDevReq);
    KMS_TEST_CHECK(stuDevResp.statusCode == 403, "Student accessing /devices must return 403 Forbidden");

    // Student attempting to export sync snapshot (Admin only) -> 403 Forbidden
    HttpRequest stuSyncReq;
    stuSyncReq.method = HttpMethod::Get;
    stuSyncReq.path = "/api/v1/sync/snapshot";
    stuSyncReq.headers["Authorization"] = "Bearer " + studentToken;
    auto stuSyncResp = router.route(stuSyncReq);
    KMS_TEST_CHECK(stuSyncResp.statusCode == 403, "Student accessing /sync/snapshot must return 403 Forbidden");

    // Student logout and token expiry
    AuthService::instance().logout(studentToken);
    auto postLogoutResp = router.route(stuDevReq);
    KMS_TEST_CHECK(postLogoutResp.statusCode == 401, "Logged out / invalidated token must return 401 Unauthorized");
    (void)AuthService::instance().deleteUser(studentRecord.userId);

    // 8. Robust JSON Fuzzing Tests
    // 8a. Malformed JSON syntax
    HttpRequest fuzzReq1;
    fuzzReq1.method = HttpMethod::Post;
    fuzzReq1.path = "/api/v1/auth/login";
    fuzzReq1.body = "{ \"email\": \"admin@karunya.edu\", broken_json_syntax: ";
    auto fuzzResp1 = router.route(fuzzReq1);
    KMS_TEST_CHECK(fuzzResp1.statusCode == 400, "Malformed JSON syntax must return 400 Bad Request");

    // 8b. JSON Array where Object is expected
    HttpRequest fuzzReq2;
    fuzzReq2.method = HttpMethod::Post;
    fuzzReq2.path = "/api/v1/auth/login";
    fuzzReq2.body = "[ 1, 2, 3, 4, 5 ]";
    auto fuzzResp2 = router.route(fuzzReq2);
    KMS_TEST_CHECK(fuzzResp2.statusCode == 400, "JSON Array body where Object expected must return 400 Bad Request");

    // 8c. Oversized string payload fuzzing (>100KB)
    HttpRequest fuzzReq3;
    fuzzReq3.method = HttpMethod::Post;
    fuzzReq3.path = "/api/v1/auth/login";
    std::string hugePayload = "{ \"email\": \"" + std::string(100000, 'X') + "\", \"password\": \"short\" }";
    fuzzReq3.body = hugePayload;
    auto fuzzResp3 = router.route(fuzzReq3);
    KMS_TEST_CHECK(fuzzResp3.statusCode == 400 || fuzzResp3.statusCode == 401, "Oversized payload handled safely");

    // 8d. Deeply nested JSON
    HttpRequest fuzzReq4;
    fuzzReq4.method = HttpMethod::Post;
    fuzzReq4.path = "/api/v1/auth/login";
    fuzzReq4.body = "{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":123}}}}}";
    auto fuzzResp4 = router.route(fuzzReq4);
    KMS_TEST_CHECK(fuzzResp4.statusCode == 400, "Nested mismatched object handled cleanly without crash");

    // 9. Tombstone Non-Resurrection Conflict-Free Sync Tests
    std::string tombstoneEmail = "tombstone_test@karunya.edu";
    core::UserRecord tombstoneUser;
    tombstoneUser.userId = core::Uuid::generateV4();
    tombstoneUser.email = tombstoneEmail;
    tombstoneUser.username = tombstoneEmail;
    tombstoneUser.fullName = "Tombstone Test User";
    tombstoneUser.role = core::UserRole::Faculty;
    tombstoneUser.passwordHash = core::security::CryptoUtils::hashPassword("Tombstone#2026");
    tombstoneUser.revision = 10;
    (void)db::DatabaseManager::instance().saveUser(tombstoneUser);

    // Delete user -> marks deleted=true, bumps revision to 11
    (void)db::DatabaseManager::instance().deleteUser(tombstoneUser.userId);
    auto deletedOpt = db::DatabaseManager::instance().getUserById(tombstoneUser.userId, true);
    KMS_TEST_CHECK(deletedOpt.has_value() && deletedOpt->deleted, "User is now tombstoned (deleted=true)");
    int64_t tombstoneRevision = deletedOpt->revision;
    KMS_TEST_CHECK(tombstoneRevision >= 11, "Tombstone revision incremented on delete");

    // 9a. Direct DB resurrection attempt with stale revision (<= tombstoneRevision) MUST FAIL
    core::UserRecord staleResurrect = tombstoneUser;
    staleResurrect.deleted = false;
    staleResurrect.revision = tombstoneRevision;
    auto staleRes = db::DatabaseManager::instance().saveUser(staleResurrect);
    KMS_TEST_CHECK(!staleRes.isOk(), "Direct DB saveUser MUST reject resurrection with revision <= tombstone revision");
    auto stillDeleted = db::DatabaseManager::instance().getUserById(tombstoneUser.userId, true);
    KMS_TEST_CHECK(stillDeleted.has_value() && stillDeleted->deleted, "User remains deleted after stale resurrection attempt");

    // 9b. Sync snapshot resurrection attempt with stale revision MUST NOT resurrect
    HttpRequest adminLoginReq;
    adminLoginReq.method = HttpMethod::Post;
    adminLoginReq.path = "/api/v1/auth/login";
    core::json::Value adminLoginBody(core::json::Object{});
    adminLoginBody["email"] = "admin@karunya.edu";
    adminLoginBody["password"] = "AdminPass#2026!";
    adminLoginReq.body = adminLoginBody.serialize();
    auto adminLoginResp = router.route(adminLoginReq);
    std::string adminToken;
    if (adminLoginResp.statusCode == 200) {
        adminToken = core::json::Value::parse(adminLoginResp.body)["token"].asString();
    } else {
        // Fallback login
        auto admLogin = AuthService::instance().login("admin@karunya.edu", "AdminPass#2026!");
        if (admLogin.isOk()) adminToken = admLogin.value().token;
    }

    if (!adminToken.empty()) {
        HttpRequest syncResurrectReq;
        syncResurrectReq.method = HttpMethod::Post;
        syncResurrectReq.path = "/sync/snapshot";
        syncResurrectReq.headers["Authorization"] = "Bearer " + adminToken;
        core::json::Value syncBody(core::json::Object{});
        core::json::Value usersArr(core::json::Array{});
        core::json::Value staleSyncUser(core::json::Object{});
        staleSyncUser["userId"] = tombstoneUser.userId;
        staleSyncUser["email"] = tombstoneEmail;
        staleSyncUser["username"] = tombstoneEmail;
        staleSyncUser["fullName"] = "Stale Reincarnation";
        staleSyncUser["role"] = "Faculty";
        staleSyncUser["revision"] = static_cast<int64_t>(tombstoneRevision);
        staleSyncUser["deleted"] = false;
        usersArr.push_back(staleSyncUser);
        syncBody["users"] = usersArr;
        syncResurrectReq.body = syncBody.serialize();

        auto syncResp = router.route(syncResurrectReq);
        // User must still be deleted in DB!
        auto checkTombstone = db::DatabaseManager::instance().getUserById(tombstoneUser.userId, true);
        KMS_TEST_CHECK(checkTombstone.has_value() && checkTombstone->deleted, "Sync snapshot MUST NOT resurrect tombstone with equal/lower revision");

        // 9c. Sync snapshot resurrection attempt with strictly HIGHER revision MUST succeed
        core::json::Value newUsersArr(core::json::Array{});
        core::json::Value validSyncUser = staleSyncUser;
        validSyncUser["revision"] = static_cast<int64_t>(tombstoneRevision + 5);
        validSyncUser["deleted"] = false;
        newUsersArr.push_back(validSyncUser);
        syncBody["users"] = newUsersArr;
        syncResurrectReq.body = syncBody.serialize();

        auto validSyncResp = router.route(syncResurrectReq);
        KMS_TEST_CHECK(validSyncResp.statusCode == 200, "Higher revision sync must succeed");
        auto checkResurrected = db::DatabaseManager::instance().getUserById(tombstoneUser.userId, true);
        KMS_TEST_CHECK(checkResurrected.has_value() && !checkResurrected->deleted, "User successfully resurrected with strictly higher revision");
        (void)db::DatabaseManager::instance().deleteUser(tombstoneUser.userId);
    }

    // 10. 60-FPS Screen Streaming & Soak Concurrency Tests
    std::string soakDevId = "dev-soak-60fps";
    core::DeviceInfo soakDev;
    soakDev.deviceId = soakDevId;
    soakDev.hostname = "SOAK-PC-60FPS";
    soakDev.status = core::DeviceStatus::Approved;
    soakDev.currentIpAddress = "192.168.1.188";
    soakDev.macAddresses = {"00:1A:2B:3C:4D:EE"};
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(soakDev);

    constexpr int TOTAL_SOAK_FRAMES = 120;
    std::atomic<int> framesPushed{0};
    std::atomic<int> framesPolled{0};
    std::atomic<bool> soakRunning{true};

    // Producer thread: pushes frames at high throughput (60 FPS burst).
    // Buffers are full-size and valid: the service rejects short buffers
    // for the claimed dimensions (heap-safety hardening).
    std::thread frameProducer([&]() {
        for (int frameIdx = 1; frameIdx <= TOTAL_SOAK_FRAMES; ++frameIdx) {
            std::vector<uint8_t> frame(static_cast<size_t>(1280) * 720 * 4, static_cast<uint8_t>(frameIdx & 0xFF));
            auto res = DeviceRegistryService::instance().updateScreenFrame(soakDevId, std::move(frame), 1280, 720);
            if (res.isOk()) {
                framesPushed++;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        soakRunning = false;
    });

    // Consumer thread: concurrently queries latest screen frame and verifies data integrity
    std::thread frameConsumer([&]() {
        while (soakRunning.load() || framesPolled.load() < framesPushed.load()) {
            auto frame = DeviceRegistryService::instance().getLatestScreenFrame(soakDevId);
            if (!frame.data.empty()) {
                framesPolled++;
                KMS_TEST_CHECK(frame.width == 1280, "Soak frame width 1280");
                KMS_TEST_CHECK(frame.height == 720, "Soak frame height 720");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });

    if (frameProducer.joinable()) frameProducer.join();
    if (frameConsumer.joinable()) frameConsumer.join();

    KMS_TEST_CHECK(framesPushed.load() == TOTAL_SOAK_FRAMES, "All 120 soak frames successfully pushed at high frame rate");
    KMS_TEST_CHECK(framesPolled.load() > 0, "Consumer successfully polled frames during 60-FPS soak stream");
    (void)DeviceRegistryService::instance().deleteDevice(soakDevId);

    std::cout << "[PASS] testSecurityNegativeAndConcurrency (Negative Auth, Lockout, Screen Auth, Injection, Fuzzing, Tombstone Sync & 60-FPS Soak)" << std::endl;
}

} // namespace kms::tests
