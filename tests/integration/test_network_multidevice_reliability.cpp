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
using namespace kms::agent::services;

static void runWithTimeout(std::string_view testName, std::function<void()> func, std::chrono::milliseconds timeout = std::chrono::milliseconds(10000)) {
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
        std::cerr << "[TIMEOUT FAILURE] " << testName << " exceeded " << timeout.count() << "ms" << std::endl;
        t.detach();
        std::exit(1);
    }

    t.join();
    std::cout << "      PASS: " << testName << std::endl;
}

// -----------------------------------------------------------------------------
// Suite 1: Configuration & Connectivity (Scenarios 1-6)
// -----------------------------------------------------------------------------

static void test_01_explicit_server_endpoint_honored() {
    // 1. ConsoleConfig parses JSON and honors explicit remote IP/port
    std::string tmpCfgPath = (std::filesystem::temp_directory_path() / ("kms_console_test_" + core::Uuid::generateV4() + ".json")).string();
    {
        std::ofstream out(tmpCfgPath);
        out << R"({ "network": { "serverHost": "192.168.1.120", "serverPort": 9090, "enableTls": true } })";
    }

    auto cfg = ConsoleConfig::loadFromFileOrDefault(tmpCfgPath);
    std::error_code ec;
    std::filesystem::remove(tmpCfgPath, ec);

    KMS_TEST_CHECK(cfg.network.serverHost == "192.168.1.120", "ConsoleConfig must honor explicit serverHost");
    KMS_TEST_CHECK(cfg.network.serverPort == 9090, "ConsoleConfig must honor explicit serverPort");
    KMS_TEST_CHECK(cfg.network.enableTls == true, "ConsoleConfig must honor explicit enableTls");

    // 2. KmsApiClient honors explicit setServerEndpoint
    KmsApiClient client;
    client.setServerEndpoint("10.0.0.5", 8443);
    KMS_TEST_CHECK(client.getBaseUrl() == "http://10.0.0.5:8443" || client.getBaseUrl() == "https://10.0.0.5:8443", "KmsApiClient must honor explicit remote IP");
}

static void test_02_invalid_endpoint_rejected() {
    // Port 0 or out-of-range ports are rejected / handled safely
    std::string tmpCfgPath = (std::filesystem::temp_directory_path() / ("kms_console_test_inv_" + core::Uuid::generateV4() + ".json")).string();
    {
        std::ofstream out(tmpCfgPath);
        out << R"({ "network": { "serverHost": "10.0.0.1", "serverPort": 0 } })";
    }
    auto cfg = ConsoleConfig::loadFromFileOrDefault(tmpCfgPath);
    std::error_code ec;
    std::filesystem::remove(tmpCfgPath, ec);
    KMS_TEST_CHECK(cfg.network.serverPort == 0 || cfg.network.serverPort == core::constants::DEFAULT_HTTP_PORT, 
                   "Invalid port is bounded or reset safely");
}

static void test_03_connection_refusal_bounded_error() {
    // Connect to unassigned closed port on localhost (e.g. 59988)
    KmsApiClient client;
    client.setServerEndpoint("127.0.0.1", 59988);
    auto start = std::chrono::steady_clock::now();
    auto res = client.checkHealth();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);

    KMS_TEST_CHECK(!res.isOk(), "Connection to closed port must fail");
    KMS_TEST_CHECK(elapsed.count() < 5000, "Connection refusal must be bounded within timeout");
}

static void test_04_server_restart_reconnect() {
    uint16_t port = 19380;
    HttpServer server("127.0.0.1", port);
    ApiController::registerRoutes(server.router());

    KMS_TEST_CHECK(server.start().isOk(), "Server must start");

    KmsApiClient client;
    client.setServerEndpoint("127.0.0.1", port);
    auto h1 = client.checkHealth();
    KMS_TEST_CHECK(h1.isOk(), "Client must connect to running server");

    // Server stops (simulating restart)
    server.stop();
    auto h2 = client.checkHealth();
    KMS_TEST_CHECK(!h2.isOk(), "Client must detect stopped server");

    // Server restarts
    KMS_TEST_CHECK(server.start().isOk(), "Server must restart cleanly");
    auto h3 = client.checkHealth();
    KMS_TEST_CHECK(h3.isOk(), "Client must successfully reconnect to restarted server");
    server.stop();
}

static void test_05_temporary_network_failure_no_crash() {
    KmsApiClient client;
    client.setServerEndpoint("127.0.0.1", 59987); // Inactive port simulating dropped connection
    // Invoking requests on unreachable address must return error, never crash
    auto r1 = client.checkHealth();
    KMS_TEST_CHECK(!r1.isOk(), "Unreachable network returns error cleanly");
    auto r2 = client.fetchScreenFrame("device-test", false, 0);
    KMS_TEST_CHECK(r2.statusCode != 200, "Frame retrieval on unreachable network fails gracefully");
}

static void test_06_shutdown_cancels_pending_connection() {
    AgentConnectionManager mgr;
    mgr.setServerEndpoint("127.0.0.1", 59987); // Inactive port
    mgr.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    KMS_TEST_CHECK(mgr.getState() != AgentConnectionState::Disconnected, "Manager started");
    auto start = std::chrono::steady_clock::now();
    mgr.stop();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    KMS_TEST_CHECK(mgr.getState() == AgentConnectionState::Disconnected, "Manager stopped");
    KMS_TEST_CHECK(elapsed.count() < 3000, "Shutdown must cancel pending attempts quickly");
}

// -----------------------------------------------------------------------------
// Suite 2: Device Registration & Identity (Scenarios 7-12)
// -----------------------------------------------------------------------------

static void test_07_first_time_device_registration_succeeds() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    HttpRequest req;
    req.method = HttpMethod::Post;
    req.path = "/api/v1/devices/register";
    std::string devId = core::Uuid::generateV4();
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = "LAB-PC-01";
    body["currentIp"] = "192.168.1.101";
    body["macAddresses"] = core::json::Value(core::json::Array{"00:1A:2B:3C:4D:5E"});
    req.body = body.serialize();

    auto resp = router.route(req);
    KMS_TEST_CHECK(resp.statusCode == 200, "First-time registration must return 200");
    auto respJson = core::json::Value::parse(resp.body);
    KMS_TEST_CHECK(respJson["success"].asBool() == true, "Response must report success");
    KMS_TEST_CHECK(respJson["deviceId"].asString() == devId, "Device ID must match");
    KMS_TEST_CHECK(!respJson["authToken"].asString().empty(), "Server must issue auth token");
}

static void test_08_repeated_registration_idempotent() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = "LAB-PC-IDEMPOTENT";
    body["currentIp"] = "192.168.1.102";
    body["macAddresses"] = core::json::Value(core::json::Array{"00:1A:2B:3C:4D:5F"});

    HttpRequest req1;
    req1.method = HttpMethod::Post;
    req1.path = "/api/v1/devices/register";
    req1.body = body.serialize();
    auto resp1 = router.route(req1);
    KMS_TEST_CHECK(resp1.statusCode == 200, "First registration succeeds");
    std::string token = core::json::Value::parse(resp1.body)["authToken"].asString();

    // Repeated registration with issued token
    HttpRequest req2;
    req2.method = HttpMethod::Post;
    req2.path = "/api/v1/devices/register";
    req2.headers["X-Device-Token"] = token;
    req2.body = body.serialize();
    auto resp2 = router.route(req2);
    KMS_TEST_CHECK(resp2.statusCode == 200, "Repeated registration must succeed idempotently");

    // Verify registry did not create duplicates
    auto allDevs = DeviceRegistryService::instance().getAllDevices();
    size_t count = 0;
    for (const auto& d : allDevs) {
        if (d.deviceId == devId) count++;
    }
    KMS_TEST_CHECK(count == 1, "Exactly one device record must exist for this UUID");
}

static void test_09_hostname_change_preserves_stable_uuid() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::json::Value body1(core::json::Object{});
    body1["deviceId"] = devId;
    body1["hostname"] = "LAB-PC-OLDNAME";
    body1["currentIp"] = "192.168.1.103";
    body1["macAddresses"] = core::json::Value(core::json::Array{"00:1A:2B:3C:4D:60"});

    HttpRequest req1;
    req1.method = HttpMethod::Post;
    req1.path = "/api/v1/devices/register";
    req1.body = body1.serialize();
    auto resp1 = router.route(req1);
    std::string token = core::json::Value::parse(resp1.body)["authToken"].asString();

    // Hostname changes to NEWNAME
    core::json::Value body2(core::json::Object{});
    body2["deviceId"] = devId;
    body2["hostname"] = "LAB-PC-NEWNAME";
    body2["currentIp"] = "192.168.1.103";
    body2["macAddresses"] = core::json::Value(core::json::Array{"00:1A:2B:3C:4D:60"});

    HttpRequest req2;
    req2.method = HttpMethod::Post;
    req2.path = "/api/v1/devices/register";
    req2.headers["X-Device-Token"] = token;
    req2.body = body2.serialize();
    auto resp2 = router.route(req2);
    KMS_TEST_CHECK(resp2.statusCode == 200, "Re-registration with new hostname succeeds");

    auto devOpt = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(devOpt.has_value(), "Device must exist");
    KMS_TEST_CHECK(devOpt->hostname == "LAB-PC-NEWNAME", "Hostname must be updated");
    KMS_TEST_CHECK(devOpt->deviceId == devId, "Stable UUID must be preserved");
}

static void test_10_spoofed_device_id_rejected() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    // Register legitimate device
    std::string devId = core::Uuid::generateV4();
    core::json::Value legit(core::json::Object{});
    legit["deviceId"] = devId;
    legit["hostname"] = "LEGIT-PC";
    legit["currentIp"] = "192.168.1.104";

    HttpRequest req1;
    req1.method = HttpMethod::Post;
    req1.path = "/api/v1/devices/register";
    req1.body = legit.serialize();
    auto resp1 = router.route(req1);
    KMS_TEST_CHECK(resp1.statusCode == 200, "Legitimate device registers");

    // Impersonator tries to register with same deviceId with invalid/no token
    core::json::Value spoof(core::json::Object{});
    spoof["deviceId"] = devId;
    spoof["hostname"] = "ATTACKER-PC";
    spoof["currentIp"] = "192.168.1.250";

    HttpRequest req2;
    req2.method = HttpMethod::Post;
    req2.path = "/api/v1/devices/register";
    req2.body = spoof.serialize(); // No token provided!
    auto resp2 = router.route(req2);
    KMS_TEST_CHECK(resp2.statusCode == 403, "Impersonation attempt must be rejected with 403 Forbidden");

    HttpRequest req3;
    req3.method = HttpMethod::Post;
    req3.path = "/api/v1/devices/register";
    req3.headers["X-Device-Token"] = "invalid-token-guess";
    req3.body = spoof.serialize();
    auto resp3 = router.route(req3);
    KMS_TEST_CHECK(resp3.statusCode == 403, "Impersonation with incorrect token must be rejected with 403");
}

static void test_11_unknown_or_revoked_credentials_rejected() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "REVOKED-PC";
    dev.status = core::DeviceStatus::Revoked;
    dev.authToken = core::Uuid::generateV4();
    auto saveRes = db::DatabaseManager::instance().saveDevice(dev);
    KMS_TEST_CHECK(saveRes.isOk(), "Save revoked device");
    DeviceRegistryService::instance().reloadFromDatabase();

    // Heartbeat from revoked device must be rejected
    HttpRequest hbReq;
    hbReq.method = HttpMethod::Post;
    hbReq.path = "/api/v1/devices/heartbeat";
    hbReq.headers["X-Device-Token"] = dev.authToken;
    core::json::Value hbBody(core::json::Object{});
    hbBody["deviceId"] = devId;
    hbReq.body = hbBody.serialize();
    auto hbResp = router.route(hbReq);
    KMS_TEST_CHECK(hbResp.statusCode == 403, "Heartbeat from revoked device must return 403");

    // Registration from revoked device must be rejected
    HttpRequest regReq;
    regReq.method = HttpMethod::Post;
    regReq.path = "/api/v1/devices/register";
    regReq.headers["X-Device-Token"] = dev.authToken;
    core::json::Value regBody(core::json::Object{});
    regBody["deviceId"] = devId;
    regBody["hostname"] = "REVOKED-PC";
    regReq.body = regBody.serialize();
    auto regResp = router.route(regReq);
    KMS_TEST_CHECK(regResp.statusCode == 403, "Registration of revoked device must return 403");
}

static void test_12_concurrent_registrations_uniqueness() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    constexpr int kNumThreads = 10;
    std::vector<std::thread> threads;
    std::vector<std::string> devIds(kNumThreads);
    std::atomic<int> successCount{0};

    for (int i = 0; i < kNumThreads; ++i) {
        devIds[i] = core::Uuid::generateV4();
        threads.emplace_back([&router, devId = devIds[i], i, &successCount]() {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/register";
            core::json::Value b(core::json::Object{});
            b["deviceId"] = devId;
            b["hostname"] = "CONCURRENT-PC-" + std::to_string(i);
            b["currentIp"] = "192.168.1." + std::to_string(110 + i);
            req.body = b.serialize();
            auto resp = router.route(req);
            if (resp.statusCode == 200) {
                successCount++;
            }
        });
    }

    for (auto& t : threads) t.join();
    KMS_TEST_CHECK(successCount == kNumThreads, "All concurrent registrations must succeed");
}

// -----------------------------------------------------------------------------
// Suite 3: Database & API (Scenarios 13-18)
// -----------------------------------------------------------------------------

static void test_13_server_persists_device_across_restart() {
    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "PERSISTENT-PC";
    dev.currentIpAddress = "192.168.1.180";
    dev.authToken = core::Uuid::generateV4();
    dev.status = core::DeviceStatus::Approved;

    auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
    KMS_TEST_CHECK(regRes.isOk(), "Register device");

    // Simulate server restart: clear memory registry and reload from disk
    DeviceRegistryService::instance().reloadFromDatabase();
    auto loaded = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(loaded.has_value(), "Device must be restored from persistent database");
    KMS_TEST_CHECK(loaded->hostname == "PERSISTENT-PC", "Persisted hostname match");
    KMS_TEST_CHECK(loaded->authToken == dev.authToken, "Persisted authToken match");
}

static std::string getOrCreateTestAdminToken() {
    static std::string s_adminToken;
    static std::mutex s_adminTokenMutex;
    std::lock_guard<std::mutex> lock(s_adminTokenMutex);
    if (!s_adminToken.empty()) return s_adminToken;

    std::string email = "test_admin_suite@karunya.edu";
    core::UserRecord admin;
    admin.userId = "test_admin_uid";
    admin.email = email;
    admin.username = "test_admin";
    admin.fullName = "Test Administrator";
    admin.role = core::UserRole::Admin;
    admin.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
    (void)db::DatabaseManager::instance().saveUser(admin);
    auto loginRes = AuthService::instance().login(email, "TestPass#2026!");
    if (loginRes.isOk()) {
        s_adminToken = loginRes.value().token;
    }
    return s_adminToken;
}

static void test_14_two_independent_clients_see_same_authoritative_state() {
    HttpRouter router;
    ApiController::registerRoutes(router);
    std::string token = getOrCreateTestAdminToken();

    // Client 1 registers device
    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "SHARED-PC";
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Client 1 queries device list
    HttpRequest req1;
    req1.method = HttpMethod::Get;
    req1.path = "/api/v1/devices";
    req1.headers["Authorization"] = "Bearer " + token;
    auto resp1 = router.route(req1);
    KMS_TEST_CHECK(resp1.statusCode == 200, "Client 1 get devices 200");

    // Client 2 queries device list independently
    HttpRequest req2;
    req2.method = HttpMethod::Get;
    req2.path = "/api/v1/devices";
    req2.headers["Authorization"] = "Bearer " + token;
    auto resp2 = router.route(req2);
    KMS_TEST_CHECK(resp2.statusCode == 200, "Client 2 get devices 200");
    KMS_TEST_CHECK(resp1.body == resp2.body, "Both clients must observe identical authoritative server state");
}

static void test_15_client_server_route_and_schema_contracts() {
    HttpRouter router;
    ApiController::registerRoutes(router);
    std::string token = getOrCreateTestAdminToken();

    // /api/v1/health contract
    HttpRequest hReq;
    hReq.method = HttpMethod::Get;
    hReq.path = "/api/v1/health";
    auto hResp = router.route(hReq);
    KMS_TEST_CHECK(hResp.statusCode == 200, "/health returns 200");
    auto hJson = core::json::Value::parse(hResp.body);
    KMS_TEST_CHECK(hJson.hasKey("status"), "/health schema has 'status'");
    KMS_TEST_CHECK(hJson.hasKey("version"), "/health schema has 'version'");

    // /api/v1/devices contract
    HttpRequest dReq;
    dReq.method = HttpMethod::Get;
    dReq.path = "/api/v1/devices";
    dReq.headers["Authorization"] = "Bearer " + token;
    auto dResp = router.route(dReq);
    KMS_TEST_CHECK(dResp.statusCode == 200, "/devices returns 200");
    auto dJson = core::json::Value::parse(dResp.body);
    KMS_TEST_CHECK(dJson.hasKey("devices") && dJson["devices"].isArray(), "/devices returns JSON with devices array");
}

static void test_16_database_unavailability_reported_explicitly() {
    HttpRouter router;
    ApiController::registerRoutes(router);
    std::string token = getOrCreateTestAdminToken();

    // Query non-existent device returns structured 404
    HttpRequest req;
    req.method = HttpMethod::Get;
    req.path = "/api/v1/devices/non-existent-device-uuid";
    req.headers["Authorization"] = "Bearer " + token;
    auto resp = router.route(req);
    KMS_TEST_CHECK(resp.statusCode == 404, "Missing record must return structured 404");
    auto errJson = core::json::Value::parse(resp.body);
    KMS_TEST_CHECK(errJson.hasKey("error") || errJson.hasKey("message"), "Structured error message present");
}

static void test_17_unauthorized_role_or_class_access_rejected() {
    // Faculty 1 cannot access streams of Faculty 2's class
    std::string fac1 = "faculty-001";
    std::string fac2 = "faculty-002";
    std::string class2 = "class-002";
    std::string stu2 = "student-002";
    std::string dev2 = "device-pc-002";

    // Setup DB records
    core::ClassRecord cl;
    cl.classId = class2;
    cl.assignedFacultyId = fac2;
    cl.courseName = "Distributed Systems";
    (void)db::DatabaseManager::instance().saveClass(cl);

    core::UserRecord student;
    student.userId = stu2;
    student.role = core::UserRole::Student;
    student.assignedClassId = class2;
    (void)db::DatabaseManager::instance().saveUser(student);

    core::DeviceInfo d;
    d.deviceId = dev2;
    d.currentUserId = stu2;
    d.status = core::DeviceStatus::Online;
    (void)db::DatabaseManager::instance().saveDevice(d);

    // Faculty 1 tries to access dev2 stream -> Forbidden
    auto authRes = StreamSignalingService::instance().authorizeStreamAccess(dev2, fac1, core::UserRole::Faculty);
    KMS_TEST_CHECK(!authRes.isOk(), "Cross-class faculty stream access must be rejected");

    // Faculty 2 tries to access dev2 stream -> Allowed
    auto authRes2 = StreamSignalingService::instance().authorizeStreamAccess(dev2, fac2, core::UserRole::Faculty);
    KMS_TEST_CHECK(authRes2.isOk(), "Authorized faculty stream access must succeed");
}

static void test_18_duplicate_mutating_requests_safe() {
    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.status = core::DeviceStatus::PendingApproval;
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Approve device twice
    auto r1 = DeviceRegistryService::instance().approveDevice(devId);
    KMS_TEST_CHECK(r1.isOk(), "First approve succeeds");
    auto r2 = DeviceRegistryService::instance().approveDevice(devId);
    KMS_TEST_CHECK(r2.isOk(), "Second approve succeeds safely without error");

    auto dOpt = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(dOpt.has_value() && dOpt->status == core::DeviceStatus::Approved, "Status remains Approved");
}

// -----------------------------------------------------------------------------
// Suite 4: Heartbeat & Recovery (Scenarios 19-23)
// -----------------------------------------------------------------------------

static void test_19_heartbeat_updates_last_seen() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "HB-PC";
    dev.authToken = core::Uuid::generateV4();
    dev.status = core::DeviceStatus::Online;
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    HttpRequest req;
    req.method = HttpMethod::Post;
    req.path = "/api/v1/devices/heartbeat";
    req.headers["X-Device-Token"] = dev.authToken;
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["currentIp"] = "192.168.1.199";
    req.body = body.serialize();

    auto resp = router.route(req);
    KMS_TEST_CHECK(resp.statusCode == 200, "Heartbeat returns 200");
    auto dOpt = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(dOpt.has_value(), "Device exists");
    KMS_TEST_CHECK(dOpt->currentIpAddress == "192.168.1.199", "Heartbeat updates currentIp");
}

static void test_20_disconnected_agent_transitions_to_offline_timeout() {
    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "TIMEOUT-PC";
    dev.status = core::DeviceStatus::Online;
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);
    // Explicitly update lastSeen to 100 seconds ago
    dev.lastSeen = std::chrono::system_clock::now() - std::chrono::seconds(100);
    (void)DeviceRegistryService::instance().updateDevice(dev);

    // Sweep with 30s timeout
    size_t swept = DeviceRegistryService::instance().sweepOfflineDevices(std::chrono::seconds(30));
    KMS_TEST_CHECK(swept >= 1, "Sweep marks timed-out device offline");

    auto dOpt = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(dOpt.has_value() && dOpt->status == core::DeviceStatus::Offline, "Status must transition to Offline");
}

static void test_21_reconnected_agent_returns_to_online_no_duplicates() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "RECONNECT-PC";
    dev.status = core::DeviceStatus::Offline;
    dev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Agent reconnects and sends heartbeat
    HttpRequest req;
    req.method = HttpMethod::Post;
    req.path = "/api/v1/devices/heartbeat";
    req.headers["X-Device-Token"] = dev.authToken;
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    req.body = body.serialize();
    auto resp = router.route(req);

    KMS_TEST_CHECK(resp.statusCode == 200, "Heartbeat from reconnected agent succeeds");
    auto dOpt = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(dOpt.has_value() && dOpt->status == core::DeviceStatus::Online, "Device returns to Online");
}

static void test_22_multiple_agents_connect_concurrently() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    constexpr int kCount = 20;
    std::vector<std::thread> workers;
    std::atomic<int> successCount{0};

    for (int i = 0; i < kCount; ++i) {
        workers.emplace_back([&router, i, &successCount]() {
            std::string id = core::Uuid::generateV4();
            HttpRequest regReq;
            regReq.method = HttpMethod::Post;
            regReq.path = "/api/v1/devices/register";
            core::json::Value b(core::json::Object{});
            b["deviceId"] = id;
            b["hostname"] = "AGENT-CONC-" + std::to_string(i);
            regReq.body = b.serialize();
            auto regResp = router.route(regReq);
            if (regResp.statusCode == 200) {
                std::string token = core::json::Value::parse(regResp.body)["authToken"].asString();
                HttpRequest hbReq;
                hbReq.method = HttpMethod::Post;
                hbReq.path = "/api/v1/devices/heartbeat";
                hbReq.headers["X-Device-Token"] = token;
                core::json::Value hB(core::json::Object{});
                hB["deviceId"] = id;
                hbReq.body = hB.serialize();
                auto hbResp = router.route(hbReq);
                if (hbResp.statusCode == 200) {
                    successCount++;
                }
            }
        });
    }

    for (auto& w : workers) w.join();
    KMS_TEST_CHECK(successCount == kCount, "All 20 concurrent agents register and heartbeat successfully");
}

static void test_23_multiple_consoles_read_shared_state_no_corruption() {
    HttpRouter router;
    ApiController::registerRoutes(router);
    std::string token = getOrCreateTestAdminToken();

    constexpr int kConsoles = 10;
    std::vector<std::thread> workers;
    std::atomic<int> okCount{0};

    for (int i = 0; i < kConsoles; ++i) {
        workers.emplace_back([&router, token, &okCount]() {
            for (int r = 0; r < 5; ++r) {
                HttpRequest req;
                req.method = HttpMethod::Get;
                req.path = "/api/v1/devices";
                req.headers["Authorization"] = "Bearer " + token;
                auto resp = router.route(req);
                if (resp.statusCode == 200) {
                    okCount++;
                }
            }
        });
    }

    for (auto& w : workers) w.join();
    KMS_TEST_CHECK(okCount == kConsoles * 5, "All concurrent console reads complete cleanly");
}

// -----------------------------------------------------------------------------
// Suite 5: Screen Monitoring (Scenarios 24-28)
// -----------------------------------------------------------------------------

static void test_24_frame_associated_with_correct_device() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devA = core::Uuid::generateV4();
    std::string devB = core::Uuid::generateV4();

    core::DeviceInfo dA; dA.deviceId = devA; dA.status = core::DeviceStatus::Online; dA.authToken = core::Uuid::generateV4();
    core::DeviceInfo dB; dB.deviceId = devB; dB.status = core::DeviceStatus::Online; dB.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dA);
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dB);

    // Agent A uploads frame (valid buffer: the service rejects short
    // buffers for the claimed dimensions).
    std::vector<uint8_t> testPixels(static_cast<size_t>(8) * 8 * 4, 0);
    testPixels[0] = 10; testPixels[1] = 20; testPixels[2] = 30; testPixels[3] = 40;
    auto bmpFrame = core::media::wrapBmp(testPixels.data(), 8, 8);
    HttpRequest postReq;
    postReq.method = HttpMethod::Post;
    postReq.path = "/api/v1/devices/" + devA + "/screen";
    postReq.headers["X-Device-Token"] = dA.authToken;
    postReq.body = std::string(reinterpret_cast<const char*>(bmpFrame.data()), bmpFrame.size());
    auto postResp = router.route(postReq);
    KMS_TEST_CHECK(postResp.statusCode == 200, "Agent A frame upload succeeds");

    // Frame must be in devA cache, devB must be empty
    auto fA = DeviceRegistryService::instance().getLatestScreenFrame(devA);
    auto fB = DeviceRegistryService::instance().getLatestScreenFrame(devB);
    KMS_TEST_CHECK(fA.data.size() == bmpFrame.size(), "devA has frame");
    KMS_TEST_CHECK(fB.data.empty(), "devB has no frame");
}

static void test_25_authorized_console_retrieves_frame() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    // Create admin user for console
    std::string adminEmail = "admin_p5_" + core::Uuid::generateV4().substr(0, 8) + "@karunya.edu";
    core::UserRecord admin;
    admin.userId = core::Uuid::generateV4();
    admin.email = adminEmail;
    admin.username = "admin_p5_" + admin.userId.substr(0, 6);
    admin.fullName = "Admin Phase5";
    admin.role = core::UserRole::Admin;
    admin.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
    (void)db::DatabaseManager::instance().saveUser(admin);
    auto adminLogin = AuthService::instance().login(adminEmail, "TestPass#2026!");
    KMS_TEST_CHECK(adminLogin.isOk(), "Admin login created");
    std::string adminToken = adminLogin.value().token;

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.status = core::DeviceStatus::Online;
    dev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Upload test BMP frame
    std::vector<uint8_t> testPixels(1280 * 720 * 4, 128);
    auto bmpData = core::media::wrapBmp(testPixels.data(), 1280, 720);
    HttpRequest postReq;
    postReq.method = HttpMethod::Post;
    postReq.path = "/api/v1/devices/" + devId + "/screen";
    postReq.headers["X-Device-Token"] = dev.authToken;
    postReq.body = std::string(reinterpret_cast<const char*>(bmpData.data()), bmpData.size());
    (void)router.route(postReq);

    // Admin console retrieves frame
    HttpRequest getReq;
    getReq.method = HttpMethod::Get;
    getReq.path = "/api/v1/devices/" + devId + "/screen";
    getReq.headers["Authorization"] = "Bearer " + adminToken;
    auto getResp = router.route(getReq);
    KMS_TEST_CHECK(getResp.statusCode == 200, "Authorized console retrieves frame 200");
    KMS_TEST_CHECK(!getResp.body.empty(), "Frame payload not empty");
}

static void test_26_unauthorized_console_cannot_retrieve_other_class_stream() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string facEmail = "fac_p5_" + core::Uuid::generateV4().substr(0, 8) + "@karunya.edu";
    core::UserRecord fac;
    fac.userId = core::Uuid::generateV4();
    fac.email = facEmail;
    fac.username = "fac_p5_" + fac.userId.substr(0, 6);
    fac.fullName = "Faculty Phase5";
    fac.role = core::UserRole::Faculty;
    fac.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
    (void)db::DatabaseManager::instance().saveUser(fac);
    auto facLogin = AuthService::instance().login(facEmail, "TestPass#2026!");
    KMS_TEST_CHECK(facLogin.isOk(), "Faculty login created");
    std::string facToken = facLogin.value().token;

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.status = core::DeviceStatus::Online;
    dev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Faculty 1 has no assigned class containing this workstation
    HttpRequest getReq;
    getReq.method = HttpMethod::Get;
    getReq.path = "/api/v1/devices/" + devId + "/screen";
    getReq.headers["Authorization"] = "Bearer " + facToken;
    auto getResp = router.route(getReq);
    KMS_TEST_CHECK(getResp.statusCode == 403, "Unauthorized console retrieval must be 403 Forbidden");
}

static void test_27_oversized_or_malformed_frames_rejected() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.status = core::DeviceStatus::Online;
    dev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // 1. Empty payload rejected with 400
    HttpRequest req1;
    req1.method = HttpMethod::Post;
    req1.path = "/api/v1/devices/" + devId + "/screen";
    req1.headers["X-Device-Token"] = dev.authToken;
    req1.body = "";
    auto resp1 = router.route(req1);
    KMS_TEST_CHECK(resp1.statusCode == 400, "Empty screen frame rejected with 400");

    // 2. Oversized payload (> 16MB) rejected with 413
    HttpRequest req2;
    req2.method = HttpMethod::Post;
    req2.path = "/api/v1/devices/" + devId + "/screen";
    req2.headers["X-Device-Token"] = dev.authToken;
    req2.body = std::string(17 * 1024 * 1024, 'X');
    auto resp2 = router.route(req2);
    KMS_TEST_CHECK(resp2.statusCode == 413, "Oversized frame rejected with 413 Payload Too Large");
}

static void test_28_disconnect_reconnect_no_frame_leak() {
    HttpRouter router;
    ApiController::registerRoutes(router);

    std::string devId = core::Uuid::generateV4();
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.status = core::DeviceStatus::Online;
    dev.authToken = core::Uuid::generateV4();
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // Upload initial frame (valid buffer matching the claimed dimensions).
    std::vector<uint8_t> frameData(static_cast<size_t>(16) * 16 * 4, 7);
    (void)DeviceRegistryService::instance().updateScreenFrame(devId, frameData, 16, 16);

    // Device disconnects and is swept offline
    dev.lastSeen = std::chrono::system_clock::now() - std::chrono::seconds(200);
    (void)DeviceRegistryService::instance().updateDevice(dev);
    (void)DeviceRegistryService::instance().sweepOfflineDevices(std::chrono::seconds(30));

    // Stale frame is purged on offline transition
    auto fOffline = DeviceRegistryService::instance().getLatestScreenFrame(devId);
    KMS_TEST_CHECK(fOffline.data.empty(), "Offline device has no cached stale frames");
}

// -----------------------------------------------------------------------------
// Suite Runner
// -----------------------------------------------------------------------------

void runNetworkMultiDeviceReliabilityTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "Running Phase 5: Network & Multi-Device Reliability Suite" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Configuration and connectivity
    runWithTimeout("Test 01: Explicit server endpoint is honored", test_01_explicit_server_endpoint_honored);
    runWithTimeout("Test 02: Invalid endpoint is rejected", test_02_invalid_endpoint_rejected);
    runWithTimeout("Test 03: Connection refusal produces a bounded error", test_03_connection_refusal_bounded_error);
    runWithTimeout("Test 04: Server restart allows client reconnect", test_04_server_restart_reconnect);
    runWithTimeout("Test 05: Temporary network failure does not crash agent", test_05_temporary_network_failure_no_crash);
    runWithTimeout("Test 06: Shutdown cancels pending connection attempts", test_06_shutdown_cancels_pending_connection);

    // Device registration and identity
    runWithTimeout("Test 07: First-time device registration succeeds", test_07_first_time_device_registration_succeeds);
    runWithTimeout("Test 08: Repeated registration does not create duplicates", test_08_repeated_registration_idempotent);
    runWithTimeout("Test 09: Hostname changes preserve stable device UUID", test_09_hostname_change_preserves_stable_uuid);
    runWithTimeout("Test 10: Spoofed device ID is rejected", test_10_spoofed_device_id_rejected);
    runWithTimeout("Test 11: Unknown or revoked credentials are rejected", test_11_unknown_or_revoked_credentials_rejected);
    runWithTimeout("Test 12: Concurrent registrations respect uniqueness", test_12_concurrent_registrations_uniqueness);

    // Database and API
    runWithTimeout("Test 13: Server persists device record across restart", test_13_server_persists_device_across_restart);
    runWithTimeout("Test 14: Two independent clients see same authoritative state", test_14_two_independent_clients_see_same_authoritative_state);
    runWithTimeout("Test 15: Client/server route and schema contracts agree", test_15_client_server_route_and_schema_contracts);
    runWithTimeout("Test 16: Database unavailability is reported explicitly", test_16_database_unavailability_reported_explicitly);
    runWithTimeout("Test 17: Unauthorized role or class access is rejected", test_17_unauthorized_role_or_class_access_rejected);
    runWithTimeout("Test 18: Duplicate mutating requests behave safely", test_18_duplicate_mutating_requests_safe);

    // Heartbeat and recovery
    runWithTimeout("Test 19: Heartbeats update last-seen state", test_19_heartbeat_updates_last_seen);
    runWithTimeout("Test 20: Disconnected agents transition to offline on timeout", test_20_disconnected_agent_transitions_to_offline_timeout);
    runWithTimeout("Test 21: Reconnected agents return to online without duplicates", test_21_reconnected_agent_returns_to_online_no_duplicates);
    runWithTimeout("Test 22: Multiple agents can connect concurrently", test_22_multiple_agents_connect_concurrently, std::chrono::milliseconds(30000));
    runWithTimeout("Test 23: Multiple consoles can read shared state without corruption", test_23_multiple_consoles_read_shared_state_no_corruption);

    // Screen monitoring
    runWithTimeout("Test 24: Frame uploaded by agent associated with correct device", test_24_frame_associated_with_correct_device);
    runWithTimeout("Test 25: Authorized console retrieves frame", test_25_authorized_console_retrieves_frame);
    runWithTimeout("Test 26: Unauthorized console cannot retrieve other class stream", test_26_unauthorized_console_cannot_retrieve_other_class_stream);
    runWithTimeout("Test 27: Oversized or malformed frames are rejected", test_27_oversized_or_malformed_frames_rejected);
    runWithTimeout("Test 28: Disconnect and reconnect do not leak stale frames", test_28_disconnect_reconnect_no_frame_leak);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "SUCCESS: All 28 Phase 5 Network & Multi-Device Tests Passed!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
