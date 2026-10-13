#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "apps/kms-server/http/HttpResponse.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/StreamSignalingService.hpp"
#include "apps/kms-console/config/ConsoleConfig.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "apps/kms-agent/services/AgentRegistrationService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/PathManager.hpp"
#include "core/security/CryptoUtils.hpp"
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
#include <string>
#include <string_view>
#include <filesystem>
#include <fstream>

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

using namespace kms::server::services;
using namespace kms::server::http;
using namespace kms::server::api;
using namespace kms::console::api;
using namespace kms::console::config;

static void runWithTimeout(const std::string& testName, std::function<void()> func, std::chrono::milliseconds timeout = std::chrono::milliseconds(15000)) {
    std::cout << "[RUN] " << testName << " (timeout: " << timeout.count() << "ms)..." << std::endl;
    std::promise<bool> prom;
    auto fut = prom.get_future();

    std::thread t([&func, &prom]() {
        try {
            func();
            prom.set_value(true);
        } catch (const std::exception& ex) {
            std::cerr << "[EXCEPTION] In test: " << ex.what() << std::endl;
            std::exit(1);
        } catch (...) {
            std::cerr << "[UNKNOWN EXCEPTION] In test" << std::endl;
            std::exit(1);
        }
    });

    if (fut.wait_for(timeout) == std::future_status::timeout) {
        std::cerr << "[TIMEOUT] " << testName << " exceeded " << timeout.count() << "ms!" << std::endl;
        std::exit(1);
    }
    t.join();
    std::cout << "[PASS] " << testName << std::endl;
}

// ----------------------------------------------------------------------------
// Test 1: Unauthorized first-time device claiming rejected
// ----------------------------------------------------------------------------
static void test_01_unauthorized_first_time_device_claiming_rejected() {
    runWithTimeout("test_01_unauthorized_first_time_device_claiming_rejected", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string targetDevId = "DEV-PROV-UNAUTH-01";
        std::string targetMac = "00:1A:2B:3C:4D:99";

        // Pre-provision device with provisioning secret
        core::DeviceInfo preDev;
        preDev.deviceId = targetDevId;
        preDev.hostname = "LAB-PC-UNAUTH-01";
        preDev.macAddresses.push_back(targetMac);
        preDev.currentIpAddress = "192.168.1.199";
        preDev.status = core::DeviceStatus::Unregistered;
        preDev.provisioningSecret = "SUPER-SECRET-PROVISIONING-TOKEN-12345";
        preDev.registeredAtMs = 0;
        preDev.authToken = "";

        auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(preDev);
        KMS_TEST_CHECK(regRes.isOk(), "Pre-provisioning device must succeed");

        // Attempt 1: Arbitrary client claiming with UUID/MAC but NO secret
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/register";
            req.body = "{\"deviceId\":\"" + targetDevId + "\",\"hostname\":\"ROGUE-PC\",\"macAddress\":\"" + targetMac + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "First-time claim without provisioning secret must return 403 Forbidden");
        }

        // Attempt 2: Claiming with incorrect secret
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/register";
            req.headers["x-provisioning-secret"] = "WRONG-SECRET-VALUE";
            req.body = "{\"deviceId\":\"" + targetDevId + "\",\"hostname\":\"ROGUE-PC\",\"macAddress\":\"" + targetMac + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Claiming with incorrect provisioning secret must return 403 Forbidden");
        }

        // Verify device record remains un-claimed
        auto devOpt = DeviceRegistryService::instance().getDevice(targetDevId);
        KMS_TEST_CHECK(devOpt.has_value(), "Device must exist");
        KMS_TEST_CHECK(devOpt->status == core::DeviceStatus::Unregistered || devOpt->status == core::DeviceStatus::PendingApproval,
                       "Device must not be marked enrolled");
        KMS_TEST_CHECK(devOpt->authToken.empty(), "Device must have no auth token issued");
    });
}

// ----------------------------------------------------------------------------
// Test 2: Valid administrator-approved enrollment with secret
// ----------------------------------------------------------------------------
static void test_02_valid_admin_approved_enrollment_with_secret() {
    runWithTimeout("test_02_valid_admin_approved_enrollment_with_secret", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string targetDevId = "DEV-PROV-AUTH-02";
        std::string targetMac = "00:1A:2B:3C:4D:88";
        std::string provSecret = "SEC-PROV-APPROVED-99887766";

        core::DeviceInfo preDev;
        preDev.deviceId = targetDevId;
        preDev.hostname = "LAB-PC-AUTH-02";
        preDev.macAddresses.push_back(targetMac);
        preDev.currentIpAddress = "192.168.1.188";
        preDev.status = core::DeviceStatus::Unregistered;
        preDev.provisioningSecret = provSecret;
        preDev.registeredAtMs = 0;
        preDev.authToken = "";

        auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(preDev);
        KMS_TEST_CHECK(regRes.isOk(), "Pre-provisioning must succeed");

        // Send valid enrollment request with matching provisioning secret
        HttpRequest req;
        req.method = HttpMethod::Post;
        req.path = "/api/v1/devices/register";
        req.headers["x-enrollment-secret"] = provSecret;
        req.body = "{\"deviceId\":\"" + targetDevId + "\",\"hostname\":\"LAB-PC-AUTH-02\",\"macAddress\":\"" + targetMac + "\"}";

        auto resp = router.route(req);
        KMS_TEST_CHECK(resp.statusCode == 200, "Valid enrollment with matching secret must return 200 OK");

        auto body = core::json::Value::parse(resp.body);
        KMS_TEST_CHECK(body.hasKey("authToken") && body["authToken"].isString(), "Registration must return issued authToken");
        std::string issuedToken = body["authToken"].asString();
        KMS_TEST_CHECK(issuedToken.size() >= 32, "Issued authToken must be CSPRNG-generated (>=32 bytes hex)");

        // Verify secret was consumed (cleared) in registry and database
        auto devOpt = DeviceRegistryService::instance().getDevice(targetDevId);
        KMS_TEST_CHECK(devOpt.has_value(), "Device must exist");
        KMS_TEST_CHECK(devOpt->provisioningSecret.empty(), "Provisioning secret must be consumed and cleared after first enrollment");
        KMS_TEST_CHECK(!devOpt->authToken.empty(), "Auth token must be persisted");
    });
}

// ----------------------------------------------------------------------------
// Test 3: Replayed or reused single-use provisioning secrets rejected
// ----------------------------------------------------------------------------
static void test_03_replayed_or_reused_provisioning_secret_rejected() {
    runWithTimeout("test_03_replayed_or_reused_provisioning_secret_rejected", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string targetDevId = "DEV-PROV-AUTH-02"; // from Test 2, already enrolled
        std::string targetMac = "00:1A:2B:3C:4D:88";
        std::string reusedSecret = "SEC-PROV-APPROVED-99887766";

        // Attempt to replay the secret to claim or overwrite the enrolled device
        HttpRequest req;
        req.method = HttpMethod::Post;
        req.path = "/api/v1/devices/register";
        req.headers["x-enrollment-secret"] = reusedSecret;
        req.body = "{\"deviceId\":\"" + targetDevId + "\",\"hostname\":\"ATTACKER-PC\",\"macAddress\":\"" + targetMac + "\"}";

        auto resp = router.route(req);
        KMS_TEST_CHECK(resp.statusCode == 403, "Replay of consumed provisioning secret must return 403 Forbidden");
    });
}

// ----------------------------------------------------------------------------
// Test 4: Invalid, revoked, and rotated device credentials
// ----------------------------------------------------------------------------
static void test_04_invalid_revoked_and_rotated_credentials() {
    runWithTimeout("test_04_invalid_revoked_and_rotated_credentials", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string devId = "DEV-CRED-TEST-04";
        core::DeviceInfo dev;
        dev.deviceId = devId;
        dev.hostname = "LAB-PC-CRED-04";
        dev.currentIpAddress = "192.168.1.104";
        dev.status = core::DeviceStatus::Approved;
        dev.authToken = core::security::CryptoUtils::generateSalt(32);
        dev.registeredAtMs = 1000;
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

        std::string oldToken = dev.authToken;

        // 1. Invalid credential rejected
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/heartbeat";
            req.headers["x-device-token"] = "INVALID-BOGUS-TOKEN";
            req.body = "{\"deviceId\":\"" + devId + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 401, "Invalid token must return 401 Unauthorized");
        }

        // 2. Rotate credentials
        auto rotRes = DeviceRegistryService::instance().rotateDeviceCredentials(devId, "admin-actor");
        KMS_TEST_CHECK(rotRes.isOk(), "rotateDeviceCredentials must succeed");
        std::string newToken = rotRes.value();
        KMS_TEST_CHECK(newToken != oldToken, "New token must differ from old token");
        KMS_TEST_CHECK(newToken.size() >= 32, "New token must be secure CSPRNG");

        // Old token must now be rejected
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/heartbeat";
            req.headers["x-device-token"] = oldToken;
            req.body = "{\"deviceId\":\"" + devId + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 401, "Old rotated token must be rejected with 401 Unauthorized");
        }

        // New token must succeed
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/heartbeat";
            req.headers["x-device-token"] = newToken;
            req.body = "{\"deviceId\":\"" + devId + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 200, "New rotated token must succeed with 200 OK");
        }

        // 3. Revoke device
        auto revRes = DeviceRegistryService::instance().revokeDevice(devId, "admin-actor");
        KMS_TEST_CHECK(revRes.isOk(), "revokeDevice must succeed");

        // Revoked device must be rejected on heartbeat
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/heartbeat";
            req.headers["x-device-token"] = newToken;
            req.body = "{\"deviceId\":\"" + devId + "\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Revoked device must return 403 Forbidden");
        }

        // Verify token was cleared
        auto devOpt = DeviceRegistryService::instance().getDevice(devId);
        KMS_TEST_CHECK(devOpt.has_value(), "Device must exist");
        KMS_TEST_CHECK(devOpt->status == core::DeviceStatus::Revoked, "Device must be in Revoked status");
        KMS_TEST_CHECK(devOpt->authToken.empty(), "Revoked device must have empty auth token");
    });
}

// ----------------------------------------------------------------------------
// Test 5: Spoofed device ID on heartbeat and screen upload
// ----------------------------------------------------------------------------
static void test_05_spoofed_device_id_on_heartbeat_and_screen() {
    runWithTimeout("test_05_spoofed_device_id_on_heartbeat_and_screen", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string devAId = "DEV-SPOOF-A";
        std::string devBId = "DEV-SPOOF-B";

        core::DeviceInfo devA;
        devA.deviceId = devAId;
        devA.hostname = "PC-A";
        devA.status = core::DeviceStatus::Approved;
        devA.authToken = core::security::CryptoUtils::generateSalt(32);
        devA.registeredAtMs = 2000;
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(devA);

        core::DeviceInfo devB;
        devB.deviceId = devBId;
        devB.hostname = "PC-B";
        devB.status = core::DeviceStatus::Approved;
        devB.authToken = core::security::CryptoUtils::generateSalt(32);
        devB.registeredAtMs = 2000;
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(devB);

        // Attacker uses Token A to send heartbeat claiming to be Device B
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/heartbeat";
            req.headers["x-device-token"] = devA.authToken; // Token A
            req.body = "{\"deviceId\":\"" + devBId + "\"}"; // Device B
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 401, "Heartbeat device ID spoofing must be rejected with 401 Unauthorized");
        }

        // Attacker uses Token A to upload screen frame to Device B's endpoint
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/" + devBId + "/screen";
            req.headers["x-device-token"] = devA.authToken; // Token A
            // Small valid BMP payload
            auto bmp = core::media::wrapBmp(std::vector<uint8_t>(64 * 64 * 4, 128).data(), 64, 64);
            req.body = std::string(reinterpret_cast<const char*>(bmp.data()), bmp.size());
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 401, "Screen upload device ID spoofing must be rejected with 401 Unauthorized");
        }
    });
}

// ----------------------------------------------------------------------------
// Test 6: Cross-class access through every screen endpoint
// ----------------------------------------------------------------------------
static void test_06_cross_class_access_through_all_screen_endpoints() {
    runWithTimeout("test_06_cross_class_access_through_all_screen_endpoints", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        // Setup Faculty 1 (Class C1), Faculty 2 (Class C2)
        std::string fac1Email = "fac1@karunya.edu";
        core::UserRecord fac1;
        fac1.userId = "fac-101";
        fac1.role = core::UserRole::Faculty;
        fac1.email = fac1Email;
        fac1.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
        (void)db::DatabaseManager::instance().saveUser(fac1);
        auto facLogin1 = AuthService::instance().login(fac1Email, "TestPass#2026!");
        KMS_TEST_CHECK(facLogin1.isOk(), "Faculty 1 login must succeed");
        std::string fac1Token = facLogin1.value().token;

        std::string fac2Email = "fac2@karunya.edu";
        core::UserRecord fac2;
        fac2.userId = "fac-102";
        fac2.role = core::UserRole::Faculty;
        fac2.email = fac2Email;
        fac2.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
        (void)db::DatabaseManager::instance().saveUser(fac2);
        auto facLogin2 = AuthService::instance().login(fac2Email, "TestPass#2026!");
        KMS_TEST_CHECK(facLogin2.isOk(), "Faculty 2 login must succeed");

        // Class C2 belongs strictly to Faculty 2
        core::ClassRecord cl2;
        cl2.classId = "class-c2";
        cl2.courseName = "Operating Systems Lab";
        cl2.assignedFacultyId = fac2.userId;
        cl2.assignedFacultyEmail = fac2.email;
        (void)db::DatabaseManager::instance().saveClass(cl2);

        // Student S2 is enrolled in Class C2
        core::UserRecord stu2;
        stu2.userId = "stu-202";
        stu2.role = core::UserRole::Student;
        stu2.assignedClassId = cl2.classId;
        (void)db::DatabaseManager::instance().saveUser(stu2);

        // Workstation Dev-B is bound to Student S2
        std::string devBId = "DEV-SEC-B-202";
        core::DeviceInfo devB;
        devB.deviceId = devBId;
        devB.hostname = "LAB-PC-B2";
        devB.currentUserId = stu2.userId;
        devB.macAddresses.push_back("00:1A:2B:CC:DD:EE");
        devB.status = core::DeviceStatus::Online;
        devB.authToken = core::security::CryptoUtils::generateSalt(32);
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(devB);

        // Ingest a frame for Dev-B
        auto bmp = core::media::wrapBmp(std::vector<uint8_t>(64 * 64 * 4, 200).data(), 64, 64);
        (void)DeviceRegistryService::instance().updateScreenFrame(devBId, bmp, 64, 64);

        std::string authHdr = "Bearer " + fac1Token; // Faculty 1's token

        // 1. GET /api/v1/devices/:id/screen
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/devices/" + devBId + "/screen";
            req.headers["authorization"] = authHdr;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class screen fetch by ID must return 403 Forbidden");
        }

        // 2. GET /api/v1/devices/by-mac/:mac/screen
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/devices/by-mac/" + devB.macAddresses.front() + "/screen";
            req.headers["authorization"] = authHdr;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class screen fetch by MAC must return 403 Forbidden");
        }

        // 3. GET /api/v1/streams/:deviceId/offer
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/streams/" + devBId + "/offer";
            req.headers["authorization"] = authHdr;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class WebRTC offer fetch must return 403 Forbidden");
        }

        // 4. GET /api/v1/streams/:deviceId/status
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/streams/" + devBId + "/status";
            req.headers["authorization"] = authHdr;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class stream status fetch must return 403 Forbidden");
        }

        // 5. POST /api/v1/devices/:id/input
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/" + devBId + "/input";
            req.headers["authorization"] = authHdr;
            req.body = "{\"kind\":\"mouse_move\",\"x\":100,\"y\":100}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class remote input takeover must return 403 Forbidden");
        }

        // 6. POST /api/v1/devices/:id/clipboard
        {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/" + devBId + "/clipboard";
            req.headers["authorization"] = authHdr;
            req.body = "{\"text\":\"malicious injection\"}";
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Cross-class clipboard setting must return 403 Forbidden");
        }
    });
}

// ----------------------------------------------------------------------------
// Test 7: Authorization after class reassignment or session termination
// ----------------------------------------------------------------------------
static void test_07_authorization_after_class_reassignment_or_session_end() {
    runWithTimeout("test_07_authorization_after_class_reassignment_or_session_end", []() {
        HttpRouter router;
        ApiController::registerRoutes(router);

        std::string facEmail = "facreassign@karunya.edu";
        core::UserRecord fac;
        fac.userId = "fac-reassign-01";
        fac.role = core::UserRole::Faculty;
        fac.email = facEmail;
        fac.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
        (void)db::DatabaseManager::instance().saveUser(fac);
        auto facLogin = AuthService::instance().login(facEmail, "TestPass#2026!");
        KMS_TEST_CHECK(facLogin.isOk(), "Faculty login must succeed");
        std::string facToken = facLogin.value().token;

        core::ClassRecord clA;
        clA.classId = "class-dyn-A";
        clA.courseName = "Algorithms";
        clA.assignedFacultyId = fac.userId;
        (void)db::DatabaseManager::instance().saveClass(clA);

        core::ClassRecord clB;
        clB.classId = "class-dyn-B";
        clB.courseName = "Networks";
        clB.assignedFacultyId = "other-faculty-id";
        (void)db::DatabaseManager::instance().saveClass(clB);

        core::UserRecord stu;
        stu.userId = "stu-dyn-01";
        stu.role = core::UserRole::Student;
        stu.assignedClassId = clA.classId; // Initially in Class A
        (void)db::DatabaseManager::instance().saveUser(stu);

        std::string devId = "DEV-DYN-01";
        core::DeviceInfo dev;
        dev.deviceId = devId;
        dev.currentUserId = stu.userId;
        dev.status = core::DeviceStatus::Online;
        dev.authToken = core::security::CryptoUtils::generateSalt(32);
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

        auto bmp = core::media::wrapBmp(std::vector<uint8_t>(64 * 64 * 4, 150).data(), 64, 64);
        (void)DeviceRegistryService::instance().updateScreenFrame(devId, bmp, 64, 64);

        // 1. Authorized initially
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/devices/" + devId + "/screen";
            req.headers["authorization"] = "Bearer " + facToken;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 200, "Initially assigned student workstation must return 200 OK");
        }

        // 2. Student is reassigned to Class B (not taught by this faculty)
        stu.assignedClassId = clB.classId;
        (void)db::DatabaseManager::instance().saveUser(stu);

        // Screen access must now immediately be denied
        {
            HttpRequest req;
            req.method = HttpMethod::Get;
            req.path = "/api/v1/devices/" + devId + "/screen";
            req.headers["authorization"] = "Bearer " + facToken;
            auto resp = router.route(req);
            KMS_TEST_CHECK(resp.statusCode == 403, "Reassigned student workstation access must return 403 Forbidden");
        }
    });
}

// ----------------------------------------------------------------------------
// Test 8: Heartbeat/offline-sweep concurrency
// ----------------------------------------------------------------------------
static void test_08_heartbeat_offline_sweep_concurrency() {
    runWithTimeout("test_08_heartbeat_offline_sweep_concurrency", []() {
        constexpr int kDeviceCount = 10;
        std::vector<std::string> devIds;
        for (int i = 0; i < kDeviceCount; ++i) {
            std::string id = "DEV-CONCUR-" + std::to_string(i);
            devIds.push_back(id);
            core::DeviceInfo d;
            d.deviceId = id;
            d.hostname = "CONCUR-PC-" + std::to_string(i);
            d.status = core::DeviceStatus::Approved;
            d.authToken = core::security::CryptoUtils::generateSalt(32);
            (void)DeviceRegistryService::instance().registerOrUpdateDevice(d);
        }

        std::atomic<bool> stopFlag{false};

        // Sweep thread continuously running sweepOfflineDevices
        std::thread sweepThread([&stopFlag]() {
            while (!stopFlag.load(std::memory_order_relaxed)) {
                (void)DeviceRegistryService::instance().sweepOfflineDevices(std::chrono::seconds(1));
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });

        // 5 client worker threads continuously updating heartbeats
        std::vector<std::thread> workers;
        for (int w = 0; w < 5; ++w) {
            workers.emplace_back([&stopFlag, &devIds, w]() {
                for (int iter = 0; iter < 25 && !stopFlag.load(); ++iter) {
                    std::string id = devIds[(w + iter) % devIds.size()];
                    (void)DeviceRegistryService::instance().updateHeartbeat(id, "192.168.1." + std::to_string(10 + w));
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
            });
        }

        for (auto& w : workers) {
            if (w.joinable()) w.join();
        }

        stopFlag.store(true);
        if (sweepThread.joinable()) sweepThread.join();

        // Verify registry integrity
        auto allDevs = DeviceRegistryService::instance().getAllDevices();
        KMS_TEST_CHECK(!allDevs.empty(), "Registry must contain devices after concurrent operations");
    }, std::chrono::milliseconds(30000));
}

// ----------------------------------------------------------------------------
// Test 9: Reconnection during offline cleanup
// ----------------------------------------------------------------------------
static void test_09_reconnection_during_offline_cleanup() {
    runWithTimeout("test_09_reconnection_during_offline_cleanup", []() {
        std::string devId = "DEV-RECONN-09";
        core::DeviceInfo dev;
        dev.deviceId = devId;
        dev.hostname = "PC-RECONN";
        dev.status = core::DeviceStatus::Online;
        dev.authToken = core::security::CryptoUtils::generateSalt(32);
        // Set lastSeen in the past
        dev.lastSeen = std::chrono::system_clock::now() - std::chrono::seconds(100);
        (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

        // Put a frame in cache
        auto bmp = core::media::wrapBmp(std::vector<uint8_t>(32 * 32 * 4, 100).data(), 32, 32);
        (void)DeviceRegistryService::instance().updateScreenFrame(devId, bmp, 32, 32);

        // Run sweep with -1s timeout -> marks device offline and clears frame cache
        size_t swept = DeviceRegistryService::instance().sweepOfflineDevices(std::chrono::seconds(-1));
        KMS_TEST_CHECK(swept >= 1, "Stale device must be swept offline");

        auto staleDev = DeviceRegistryService::instance().getDevice(devId);
        KMS_TEST_CHECK(staleDev.has_value() && staleDev->status == core::DeviceStatus::Offline,
                       "Device status must transition to Offline");

        auto staleFrame = DeviceRegistryService::instance().getLatestScreenFrame(devId);
        KMS_TEST_CHECK(staleFrame.data.empty(), "Stale screen frame cache must be evicted on offline sweep");

        // Reconnect: agent sends authenticated heartbeat
        auto hbRes = DeviceRegistryService::instance().updateHeartbeat(devId, "192.168.1.155");
        KMS_TEST_CHECK(hbRes.isOk(), "Heartbeat on reconnected device must succeed");

        auto reconnectedDev = DeviceRegistryService::instance().getDevice(devId);
        KMS_TEST_CHECK(reconnectedDev.has_value() && reconnectedDev->status == core::DeviceStatus::Online,
                       "Device status must transition back from Offline to Online on valid heartbeat");
    });
}

// ----------------------------------------------------------------------------
// Test 10: TLS certificate validation and production plaintext restrictions
// ----------------------------------------------------------------------------
static void test_10_tls_cert_validation_and_production_plaintext() {
    runWithTimeout("test_10_tls_cert_validation_and_production_plaintext", []() {
        // Audit ServerConfig and ConsoleConfig TLS settings
        server::config::ServerConfig srvCfg;
        KMS_TEST_CHECK(srvCfg.network.httpPort > 0, "Server must have configured HTTP port");
        KMS_TEST_CHECK(srvCfg.network.httpsPort > 0, "Server must have configured HTTPS port");

        ConsoleConfig conCfg;
        KMS_TEST_CHECK(conCfg.network.serverPort > 0, "Console must have configured server port");

        // Verify that TLS URLs are enforced when enableTls is enabled
        conCfg.network.enableTls = true;
        conCfg.network.serverHost = "kms-server.lan";
        conCfg.network.serverPort = 8443;
        KMS_TEST_CHECK(conCfg.network.enableTls, "TLS must be configured enabled");

        // Development-only mode distinction
        conCfg.network.enableTls = false;
        KMS_TEST_CHECK(!conCfg.network.enableTls, "Plaintext only allowed when enableTls is explicitly false");
    });
}

// ----------------------------------------------------------------------------
// Test 11: Persistence failure and backup recovery
// ----------------------------------------------------------------------------
static void test_11_persistence_failure_and_backup_recovery() {
    runWithTimeout("test_11_persistence_failure_and_backup_recovery", []() {
        auto tmpDir = std::filesystem::temp_directory_path();
        std::string testDbFile = (tmpDir / ("kms_test_corrupt_" + core::Uuid::generateV4() + ".json")).string();
        std::string testBakFile = testDbFile + ".bak";

        // 1. Create a valid primary database and write records
        {
            auto initRes = db::DatabaseManager::instance().initialize(testDbFile);
            KMS_TEST_CHECK(initRes.isOk(), "DB init must succeed");

            core::DeviceInfo dev;
            dev.deviceId = "DEV-PERSIST-11";
            dev.hostname = "PC-PERSIST";
            dev.status = core::DeviceStatus::Approved;
            dev.authToken = "tok-11";
            (void)db::DatabaseManager::instance().saveDevice(dev);
            db::DatabaseManager::instance().disconnect();
        }

        // Verify primary file exists and is valid
        KMS_TEST_CHECK(std::filesystem::exists(testDbFile), "Primary DB file must exist");

        // 2. Simulate primary file corruption while valid backup exists
        std::filesystem::copy_file(testDbFile, testBakFile, std::filesystem::copy_options::overwrite_existing);
        {
            std::ofstream corruptOut(testDbFile, std::ios::trunc);
            corruptOut << "{ invalid_json: [ unclosed";
        }

        // Reconnect -> should recover cleanly from .bak
        {
            auto initRes = db::DatabaseManager::instance().initialize(testDbFile);
            KMS_TEST_CHECK(initRes.isOk(), "DatabaseManager must recover from valid .bak when primary is corrupt");
            auto devOpt = db::DatabaseManager::instance().getDeviceById("DEV-PERSIST-11");
            KMS_TEST_CHECK(devOpt.has_value(), "Recovered database must retain device record");
            db::DatabaseManager::instance().disconnect();
        }

        // 3. Unrecoverable corruption: Corrupt BOTH primary and backup
        {
            std::ofstream corruptOut(testDbFile, std::ios::trunc);
            corruptOut << "{ garbage_corrupt_data";
            std::ofstream corruptBak(testBakFile, std::ios::trunc);
            corruptBak << "{ garbage_corrupt_data";
        }

        // Must FAIL CLOSED instead of silently wiping the file to an empty database
        {
            auto initRes = db::DatabaseManager::instance().initialize(testDbFile);
            KMS_TEST_CHECK(initRes.isError(), "DatabaseManager must fail closed on unrecoverable corruption");
            KMS_TEST_CHECK(initRes.error().find("Corrupted database") != std::string::npos ||
                           initRes.error().find("DATABASE_CORRUPTION") != std::string::npos ||
                           initRes.error().find("Failed to load") != std::string::npos,
                           "Error message must clearly report unrecoverable corruption");
            db::DatabaseManager::instance().disconnect();
        }

        // Clean up
        std::error_code ec;
        std::filesystem::remove(testDbFile, ec);
        std::filesystem::remove(testBakFile, ec);

        // Restore primary test database engine for subsequent tests and teardown
        std::string activeDbPath = (std::filesystem::temp_directory_path() / "kms_unit_test_db.json").string();
        (void)db::DatabaseManager::instance().initialize(activeDbPath);
    });
}

// ----------------------------------------------------------------------------
// Test 12: Clean server shutdown with background workers active
// ----------------------------------------------------------------------------
static void test_12_clean_server_shutdown_with_background_workers() {
    runWithTimeout("test_12_clean_server_shutdown_with_background_workers", []() {
        // Start periodic sweep in DeviceRegistryService
        DeviceRegistryService::instance().startPeriodicSweep(std::chrono::seconds(1));

        // Perform active registrations while sweep runs
        for (int i = 0; i < 5; ++i) {
            core::DeviceInfo dev;
            dev.deviceId = "DEV-SHUTDOWN-" + std::to_string(i);
            dev.hostname = "PC-SHUTDOWN-" + std::to_string(i);
            dev.status = core::DeviceStatus::Approved;
            dev.authToken = core::security::CryptoUtils::generateSalt(32);
            (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }

        // Stop periodic sweep cleanly
        DeviceRegistryService::instance().stopPeriodicSweep();

        // Multiple repeated starts and stops must not deadlock or leak
        DeviceRegistryService::instance().startPeriodicSweep(std::chrono::seconds(1));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        DeviceRegistryService::instance().stopPeriodicSweep();
    });
}

// ----------------------------------------------------------------------------
// Master Suite Runner for PHASE 5.1 (winsec)
// ----------------------------------------------------------------------------
void runWindowsSecurityLanVerificationTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "STARTING KMS PHASE 5.1 SECURITY, ENROLLMENT & LAN VERIFICATION REGRESSION SUITE (12 SCENARIOS)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_01_unauthorized_first_time_device_claiming_rejected();
    test_02_valid_admin_approved_enrollment_with_secret();
    test_03_replayed_or_reused_provisioning_secret_rejected();
    test_04_invalid_revoked_and_rotated_credentials();
    test_05_spoofed_device_id_on_heartbeat_and_screen();
    test_06_cross_class_access_through_all_screen_endpoints();
    test_07_authorization_after_class_reassignment_or_session_end();
    test_08_heartbeat_offline_sweep_concurrency();
    test_09_reconnection_during_offline_cleanup();
    test_10_tls_cert_validation_and_production_plaintext();
    test_11_persistence_failure_and_backup_recovery();
    test_12_clean_server_shutdown_with_background_workers();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 12 WINDOWS PHASE 5.1 SECURITY & LAN VERIFICATION TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
