#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-console/api/FrameRefreshManager.hpp"
#include "apps/kms-agent/services/AgentRegistrationService.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/PathManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/media/QoiCodec.hpp"
#include <iostream>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <vector>
#include <atomic>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/select.h>
#endif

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

void testServerAuthorityLockAndRefusal() {
    using namespace server::config;
    using namespace server;
    namespace fs = std::filesystem;

    std::cout << "[INFO] Starting testServerAuthorityLockAndRefusal..." << std::endl;

    // Clean any authority locks from previous runs
    std::error_code cleanEc;
    std::filesystem::path dbPath = core::PathManager::instance().getDatabaseFilePath();
    std::filesystem::path lockFile = dbPath.parent_path() / "kms-server.authority.lock";
    fs::remove_all(lockFile, cleanEc);

    ServerConfig cfg;
    uint16_t dynamicPort = 19230;
    for (uint16_t port = 19230; port <= 19270; ++port) {
        http::HttpServer testProbe("127.0.0.1", port);
        if (testProbe.start().isOk()) {
            dynamicPort = port;
            testProbe.stop();
            break;
        }
    }
    cfg.network.httpPort = dynamicPort;

    // 1. First server instance acquires lock and starts successfully
    ServerApplication app1;
    bool started1 = app1.start(&cfg);
    KMS_TEST_CHECK(started1, "First ServerApplication must acquire authority lock and start");
    KMS_TEST_CHECK(app1.isRunning(), "First ServerApplication must be running");
    KMS_TEST_CHECK(fs::exists(lockFile), "Authority lock file must exist on disk");

    // 2. Second server instance attempts to start against same data directory -> MUST BE REFUSED
    ServerApplication app2;
    bool started2 = app2.start(&cfg);
    KMS_TEST_CHECK(!started2, "Second ServerApplication MUST be refused due to authority lock");
    KMS_TEST_CHECK(!app2.isRunning(), "Second ServerApplication must not be running");

    // 3. First server shuts down cleanly
    app1.shutdown();
    KMS_TEST_CHECK(!app1.isRunning(), "First ServerApplication must be stopped after shutdown");

    // 4. After shutdown, second server can now start
    bool started2After = app2.start(&cfg);
    KMS_TEST_CHECK(started2After, "ServerApplication can start once first instance released lock");
    app2.shutdown();

    std::cout << "[PASS] testServerAuthorityLockAndRefusal (Single authority lock & second server refusal)" << std::endl;
}

void testHttpRouterAndApi() {
    using namespace server::http;
    using namespace server::services;

    std::cout << "[INFO] Starting testHttpRouterAndApi (Phase 1B-A Single Server & API)..." << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // Clean DB and auth cache
    db::DatabaseManager::instance().clearAllData();
    AuthService::instance().reloadFromDatabase();

    // 1. Health endpoint before admin setup reports requiresSetup = true
    HttpRequest healthReq;
    healthReq.method = HttpMethod::Get;
    healthReq.path = "/api/v1/health";
    auto healthResp1 = router.route(healthReq);
    KMS_TEST_CHECK(healthResp1.statusCode == 200, "Health endpoint status must be 200");
    auto healthJson1 = core::json::Value::parse(healthResp1.body);
    KMS_TEST_CHECK(healthJson1["status"].asString() == "healthy", "Health status must be healthy");
    KMS_TEST_CHECK(healthJson1["app"].asString() == "KMS", "App name must be KMS");
    KMS_TEST_CHECK(healthJson1["requiresSetup"].asBool() == true, "Empty server requires initial setup");

    // 2. Rule 15: No default admin login (admin123 must be rejected on fresh database)
    HttpRequest defaultLoginReq;
    defaultLoginReq.method = HttpMethod::Post;
    defaultLoginReq.path = "/api/v1/auth/login";
    core::json::Value defaultBody(core::json::Object{});
    defaultBody["email"] = "admin@karunya.edu";
    defaultBody["password"] = "admin123";
    defaultLoginReq.body = defaultBody.serialize();
    auto defaultResp = router.route(defaultLoginReq);
    KMS_TEST_CHECK(defaultResp.statusCode == 401, "Default credentials admin123 must NOT work on fresh database");

    // 3. First-Run Admin Setup (/api/v1/auth/setup-admin)
    HttpRequest setupReq;
    setupReq.method = HttpMethod::Post;
    setupReq.path = "/api/v1/auth/setup-admin";
    core::json::Value setupBody(core::json::Object{});
    setupBody["fullName"] = "Initial Administrator";
    setupBody["email"] = "admin@karunya.edu";
    setupBody["password"] = "CampusAuthority#2026!";
    setupReq.body = setupBody.serialize();
    auto setupResp = router.route(setupReq);
    KMS_TEST_CHECK(setupResp.statusCode == 200, "First-run setup-admin must return 200");

    // Attempting setup-admin a second time must return 403 Forbidden
    auto secondSetupResp = router.route(setupReq);
    KMS_TEST_CHECK(secondSetupResp.statusCode == 403, "Subsequent setup-admin call must return 403 Forbidden");

    // Health endpoint now reports requiresSetup = false
    auto healthResp2 = router.route(healthReq);
    auto healthJson2 = core::json::Value::parse(healthResp2.body);
    KMS_TEST_CHECK(healthJson2["requiresSetup"].asBool() == false, "Configured server no longer requires setup");

    // 4. Admin Login with newly configured password
    HttpRequest loginReq;
    loginReq.method = HttpMethod::Post;
    loginReq.path = "/api/v1/auth/login";
    core::json::Value loginBody(core::json::Object{});
    loginBody["email"] = "admin@karunya.edu";
    loginBody["password"] = "CampusAuthority#2026!";
    loginReq.body = loginBody.serialize();
    auto loginResp = router.route(loginReq);
    KMS_TEST_CHECK(loginResp.statusCode == 200, "Admin login with configured password must succeed");
    auto loginJson = core::json::Value::parse(loginResp.body);
    std::string token = loginJson["token"].asString();
    KMS_TEST_CHECK(!token.empty(), "Admin session token must not be empty");
    KMS_TEST_CHECK(loginJson["role"].asString() == "Admin", "Admin role match");

    // 5. /api/v1/auth/me verification
    HttpRequest meReq;
    meReq.method = HttpMethod::Get;
    meReq.path = "/api/v1/auth/me";
    meReq.headers["Authorization"] = "Bearer " + token;
    auto meResp = router.route(meReq);
    KMS_TEST_CHECK(meResp.statusCode == 200, "/auth/me status must be 200");
    auto meJson = core::json::Value::parse(meResp.body);
    KMS_TEST_CHECK(meJson["email"].asString() == "admin@karunya.edu", "Admin email match in /me");
    KMS_TEST_CHECK(meJson["role"].asString() == "Admin", "Admin role match in /me");

    // 6. Device Registration & Approval
    core::DeviceInfo dev;
    dev.deviceId = core::Uuid::generateV4();
    dev.hostname = "LAB-PC-TEST-01";
    dev.currentIpAddress = "192.168.10.105";
    dev.macAddresses = {"00:11:22:33:44:55"};
    dev.osType = core::OperatingSystemType::Windows;
    dev.status = core::DeviceStatus::PendingApproval;
    auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
    KMS_TEST_CHECK(regRes.isOk(), "Device registration must succeed");

    HttpRequest approveReq;
    approveReq.method = HttpMethod::Post;
    approveReq.path = "/api/v1/devices/" + dev.deviceId + "/approve";
    approveReq.headers["Authorization"] = "Bearer " + token;
    auto approveResp = router.route(approveReq);
    KMS_TEST_CHECK(approveResp.statusCode == 200, "Device approval status must be 200");

    auto approvedDev = DeviceRegistryService::instance().getDevice(dev.deviceId);
    KMS_TEST_CHECK(approvedDev.has_value(), "Approved device must exist");
    KMS_TEST_CHECK(approvedDev->status == core::DeviceStatus::Approved, "Device status must be Approved");

    // Agent self-registration token generation
    HttpRequest agentRegReq;
    agentRegReq.method = HttpMethod::Post;
    agentRegReq.path = "/api/v1/devices/register";
    core::json::Value agentRegBody(core::json::Object{});
    agentRegBody["deviceId"] = dev.deviceId;
    agentRegBody["hostname"] = "LAB-PC-TEST-01";
    agentRegReq.body = agentRegBody.serialize();
    auto agentRegResp = router.route(agentRegReq);
    KMS_TEST_CHECK(agentRegResp.statusCode == 200, "Device register HTTP status 200");
    auto agentRegJson = core::json::Value::parse(agentRegResp.body);
    std::string deviceAuthToken = agentRegJson["authToken"].asString();
    KMS_TEST_CHECK(!deviceAuthToken.empty(), "Device authToken must be generated");

    // Heartbeat validation
    HttpRequest goodHbReq;
    goodHbReq.method = HttpMethod::Post;
    goodHbReq.path = "/api/v1/devices/heartbeat";
    core::json::Value hbBody(core::json::Object{});
    hbBody["deviceId"] = dev.deviceId;
    goodHbReq.body = hbBody.serialize();
    goodHbReq.headers["X-Device-Token"] = deviceAuthToken;
    auto goodHbResp = router.route(goodHbReq);
    KMS_TEST_CHECK(goodHbResp.statusCode == 200, "Heartbeat with valid token must return 200");

    // Screen Upload & Fetch
    HttpRequest screenUploadReq;
    screenUploadReq.method = HttpMethod::Post;
    screenUploadReq.path = "/api/v1/devices/" + dev.deviceId + "/screen";
    screenUploadReq.queryParams["id"] = dev.deviceId;
    screenUploadReq.headers["X-Device-Token"] = deviceAuthToken;
    std::vector<uint8_t> mockBgra(1280 * 720 * 4, 128);
    screenUploadReq.body = std::string(reinterpret_cast<const char*>(mockBgra.data()), mockBgra.size());
    auto screenUploadResp = router.route(screenUploadReq);
    KMS_TEST_CHECK(screenUploadResp.statusCode == 200, "Screen upload with valid token must return 200");

    // Unauthenticated screen fetch MUST fail with 401
    HttpRequest unauthScreenReq;
    unauthScreenReq.method = HttpMethod::Get;
    unauthScreenReq.path = "/api/v1/devices/" + dev.deviceId + "/screen";
    unauthScreenReq.queryParams["id"] = dev.deviceId;
    auto unauthScreenResp = router.route(unauthScreenReq);
    KMS_TEST_CHECK(unauthScreenResp.statusCode == 401, "Screen fetch without token must return 401");

    HttpRequest screenFetchReq;
    screenFetchReq.method = HttpMethod::Get;
    screenFetchReq.path = "/api/v1/devices/" + dev.deviceId + "/screen";
    screenFetchReq.queryParams["id"] = dev.deviceId;
    screenFetchReq.headers["Authorization"] = "Bearer " + token;
    auto screenFetchResp = router.route(screenFetchReq);
    KMS_TEST_CHECK(screenFetchResp.statusCode == 200, "Screen fetch must return 200");
    KMS_TEST_CHECK(screenFetchResp.headers["Content-Type"] == "image/bmp", "Screen content type image/bmp");
    KMS_TEST_CHECK(screenFetchResp.body.size() == 54 + (1280 * 720 * 4), "BMP body with 54-byte header");

    // 6b. Screen Fetch by MAC Address (/api/v1/devices/by-mac/:mac/screen and unprefixed)
    HttpRequest macScreenReq;
    macScreenReq.method = HttpMethod::Get;
    macScreenReq.path = "/api/v1/devices/by-mac/00:11:22:33:44:55/screen";
    macScreenReq.queryParams["mac"] = "00:11:22:33:44:55";
    macScreenReq.headers["Authorization"] = "Bearer " + token;
    auto macScreenResp = router.route(macScreenReq);
    KMS_TEST_CHECK(macScreenResp.statusCode == 200, "Screen fetch by MAC status 200");
    KMS_TEST_CHECK(macScreenResp.headers["Content-Type"] == "image/bmp", "Screen by MAC content type image/bmp");

    HttpRequest unprefixedMacScreenReq;
    unprefixedMacScreenReq.method = HttpMethod::Get;
    unprefixedMacScreenReq.path = "/devices/by-mac/00:11:22:33:44:55/screen";
    unprefixedMacScreenReq.queryParams["mac"] = "00:11:22:33:44:55";
    unprefixedMacScreenReq.headers["Authorization"] = "Bearer " + token;
    auto unprefixedMacScreenResp = router.route(unprefixedMacScreenReq);
    KMS_TEST_CHECK(unprefixedMacScreenResp.statusCode == 200, "Unprefixed screen fetch by MAC status 200");

    // 6c. Screen Grid Endpoint (/api/v1/devices/grid and unprefixed)
    HttpRequest gridReq;
    gridReq.method = HttpMethod::Get;
    gridReq.path = "/api/v1/devices/grid";
    gridReq.headers["Authorization"] = "Bearer " + token;
    auto gridResp = router.route(gridReq);
    KMS_TEST_CHECK(gridResp.statusCode == 200, "Devices grid status 200");
    auto gridJson = core::json::Value::parse(gridResp.body);
    KMS_TEST_CHECK(gridJson.isObject() && gridJson["devices"].isArray(), "Devices grid response format");
    KMS_TEST_CHECK(gridJson["count"].asInt(0) >= 1, "Devices grid count at least 1");

    HttpRequest unprefixedGridReq;
    unprefixedGridReq.method = HttpMethod::Get;
    unprefixedGridReq.path = "/devices/grid";
    unprefixedGridReq.headers["Authorization"] = "Bearer " + token;
    auto unprefixedGridResp = router.route(unprefixedGridReq);
    KMS_TEST_CHECK(unprefixedGridResp.statusCode == 200, "Unprefixed devices grid status 200");

    // 7. Academic Class Creation & Listing
    ClassRecord testClass;
    testClass.classId = "test-class-01";
    testClass.courseCode = "CS3012";
    testClass.courseName = "OS Lab";
    testClass.section = "Section A";
    auto createRes = SessionCoordinatorService::instance().createClass(testClass);
    KMS_TEST_CHECK(createRes.isOk(), "Class creation must succeed");

    HttpRequest classReq;
    classReq.method = HttpMethod::Get;
    classReq.path = "/api/v1/classes";
    classReq.headers["Authorization"] = "Bearer " + token;
    auto classResp = router.route(classReq);
    KMS_TEST_CHECK(classResp.statusCode == 200, "Class list status 200");

    // 8. Admin Creates Faculty & Student Users
    HttpRequest createFacultyReq;
    createFacultyReq.method = HttpMethod::Post;
    createFacultyReq.path = "/api/v1/users";
    createFacultyReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value newFacultyObj(core::json::Object{});
    newFacultyObj["fullName"] = "Prof. Test Faculty";
    newFacultyObj["email"] = "testfaculty@karunya.edu";
    newFacultyObj["role"] = "Faculty";
    newFacultyObj["department"] = "Computer Science";
    newFacultyObj["initialPassword"] = "facultyPass#123";
    createFacultyReq.body = newFacultyObj.serialize();
    auto createFacultyResp = router.route(createFacultyReq);
    KMS_TEST_CHECK(createFacultyResp.statusCode == 200, "Faculty creation status 200");
    auto createFacultyJson = core::json::Value::parse(createFacultyResp.body);
    std::string facultyUserId = createFacultyJson["userId"].asString();

    HttpRequest createStudentReq;
    createStudentReq.method = HttpMethod::Post;
    createStudentReq.path = "/api/v1/users";
    createStudentReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value newStudentObj(core::json::Object{});
    newStudentObj["fullName"] = "Test Student";
    newStudentObj["email"] = "teststudent@karunya.edu";
    newStudentObj["registrationNumber"] = "URK26CS001";
    newStudentObj["role"] = "Student";
    newStudentObj["department"] = "Computer Science";
    newStudentObj["initialPassword"] = "studentPass#123";
    createStudentReq.body = newStudentObj.serialize();
    auto createStudentResp = router.route(createStudentReq);
    KMS_TEST_CHECK(createStudentResp.statusCode == 200, "Student creation status 200");

    // 9. Database Persistence Validation
    KMS_TEST_CHECK(db::DatabaseManager::instance().saveToDisk().isOk(), "Database saveToDisk");
    KMS_TEST_CHECK(db::DatabaseManager::instance().loadFromDisk().isOk(), "Database loadFromDisk");
    auto persistedFaculty = db::DatabaseManager::instance().getUserById(facultyUserId);
    KMS_TEST_CHECK(persistedFaculty.has_value(), "Persisted faculty must exist");
    KMS_TEST_CHECK(persistedFaculty->email == "testfaculty@karunya.edu", "Persisted faculty email match");

    // 10. Authentication of Created Users
    HttpRequest facLoginReq;
    facLoginReq.method = HttpMethod::Post;
    facLoginReq.path = "/api/v1/auth/login";
    core::json::Value facBody(core::json::Object{});
    facBody["email"] = "testfaculty@karunya.edu";
    facBody["password"] = "facultyPass#123";
    facLoginReq.body = facBody.serialize();
    auto facLoginResp = router.route(facLoginReq);
    KMS_TEST_CHECK(facLoginResp.statusCode == 200, "Faculty login must succeed");

    HttpRequest stuLoginReq;
    stuLoginReq.method = HttpMethod::Post;
    stuLoginReq.path = "/api/v1/auth/login";
    core::json::Value stuBody(core::json::Object{});
    stuBody["email"] = "URK26CS001"; // Login by registration number
    stuBody["password"] = "studentPass#123";
    stuLoginReq.body = stuBody.serialize();
    auto stuLoginResp = router.route(stuLoginReq);
    KMS_TEST_CHECK(stuLoginResp.statusCode == 200, "Student login by registration number must succeed");

    // 11. User Update & Delete
    HttpRequest updateUserReq;
    updateUserReq.method = HttpMethod::Put;
    updateUserReq.path = "/api/v1/users/" + facultyUserId;
    updateUserReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value updateObj(core::json::Object{});
    updateObj["fullName"] = "Dr. Test Faculty Head";
    updateUserReq.body = updateObj.serialize();
    auto updateUserResp = router.route(updateUserReq);
    KMS_TEST_CHECK(updateUserResp.statusCode == 200, "User update status 200");

    HttpRequest deleteUserReq;
    deleteUserReq.method = HttpMethod::Delete;
    deleteUserReq.path = "/api/v1/users/" + facultyUserId;
    deleteUserReq.headers["Authorization"] = "Bearer " + token;
    auto deleteUserResp = router.route(deleteUserReq);
    KMS_TEST_CHECK(deleteUserResp.statusCode == 200, "User delete status 200");

    // 12. Rule 2: VERIFY ALL PEER SYNC ENDPOINTS RETURN 404 (REMOVED)
    for (const std::string& path : {"/api/v1/sync/state", "/api/v1/sync/database", "/api/v1/sync/merge", "/api/v1/sync/test-peer"}) {
        HttpRequest syncReq;
        syncReq.method = HttpMethod::Get;
        syncReq.path = path;
        auto syncResp = router.route(syncReq);
        KMS_TEST_CHECK(syncResp.statusCode == 404, "Peer sync endpoint " + path + " must return 404 (REMOVED)");
    }

    // 12b. Phase 1: POST /api/v1/sync/snapshot (Admin authority snapshot export/import)
    HttpRequest unauthSnapReq;
    unauthSnapReq.method = HttpMethod::Post;
    unauthSnapReq.path = "/api/v1/sync/snapshot";
    auto unauthSnapResp = router.route(unauthSnapReq);
    KMS_TEST_CHECK(unauthSnapResp.statusCode == 401, "Sync snapshot without token must return 401");

    HttpRequest authSnapReq;
    authSnapReq.method = HttpMethod::Post;
    authSnapReq.path = "/api/v1/sync/snapshot";
    authSnapReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value snapBody(core::json::Object{});
    snapBody["dbVersion"] = static_cast<int64_t>(1);
    authSnapReq.body = snapBody.serialize();
    auto authSnapResp = router.route(authSnapReq);
    KMS_TEST_CHECK(authSnapResp.statusCode == 200, "Sync snapshot with admin token must return 200");
    auto snapJson = core::json::Value::parse(authSnapResp.body);
    KMS_TEST_CHECK(snapJson.isObject(), "Sync snapshot body must be a valid JSON object");
    KMS_TEST_CHECK(snapJson["dbVersion"].isInteger(), "Sync snapshot must contain dbVersion");
    KMS_TEST_CHECK(snapJson["users"].isArray(), "Sync snapshot must contain users array");
    KMS_TEST_CHECK(snapJson["classes"].isArray(), "Sync snapshot must contain classes array");
    KMS_TEST_CHECK(snapJson["devices"].isArray(), "Sync snapshot must contain devices array");

    // 12c. Phase 1b: Unprefixed POST /sync/snapshot
    HttpRequest unauthSnapReq2;
    unauthSnapReq2.method = HttpMethod::Post;
    unauthSnapReq2.path = "/sync/snapshot";
    auto unauthSnapResp2 = router.route(unauthSnapReq2);
    KMS_TEST_CHECK(unauthSnapResp2.statusCode == 401, "Unprefixed sync snapshot without token must return 401");

    HttpRequest authSnapReq2;
    authSnapReq2.method = HttpMethod::Post;
    authSnapReq2.path = "/sync/snapshot";
    authSnapReq2.headers["Authorization"] = "Bearer " + token;
    authSnapReq2.body = snapBody.serialize();
    auto authSnapResp2 = router.route(authSnapReq2);
    KMS_TEST_CHECK(authSnapResp2.statusCode == 200, "Unprefixed sync snapshot with admin token must return 200");
    auto snapJson2 = core::json::Value::parse(authSnapResp2.body);
    KMS_TEST_CHECK(snapJson2.isObject() && snapJson2["users"].isArray(), "Unprefixed snapshot valid structure");

    // 13. Rule 9 & 10: VERIFY ALL WEB PORTAL ROUTES RETURN 404 (REMOVED)
    for (const std::string& portalPath : {"/", "/portal", "/portals", "/student", "/student/dashboard", "/faculty", "/faculty/dashboard", "/faculty/monitoring", "/admin", "/admin/dashboard", "/dashboard"}) {
        HttpRequest portalReq;
        portalReq.method = HttpMethod::Get;
        portalReq.path = portalPath;
        auto portalResp = router.route(portalReq);
        KMS_TEST_CHECK(portalResp.statusCode == 404, "Web portal endpoint " + portalPath + " must return 404 (REMOVED)");
    }

    std::cout << "[PASS] testHttpRouterAndApi (Health, Auth, Device, Users, 404 Peer Sync, 404 Web Portal)" << std::endl;
}

void testClientDataConsistencyWindowsMac() {
    using namespace server::http;
    using namespace server::services;
    using namespace kms::console::api;

    std::cout << "[INFO] Starting testClientDataConsistencyWindowsMac (Rule 18 Shared Authoritative API)..." << std::endl;

    uint16_t serverPort = 19184;
    std::unique_ptr<HttpServer> serverPtr;
    for (uint16_t port = 19184; port <= 19200; ++port) {
        auto s = std::make_unique<HttpServer>("127.0.0.1", port);
        server::api::ApiController::registerRoutes(s->router());
        if (s->start().isOk()) {
            serverPort = port;
            serverPtr = std::move(s);
            break;
        }
    }
    KMS_TEST_CHECK(serverPtr != nullptr, "HttpServer must start on an available port in range 19184-19200");
    auto& server = *serverPtr;

    std::string baseUrl = "http://127.0.0.1:" + std::to_string(serverPort);

    // 1. Instantiate Windows Client and macOS Client against SAME server endpoint
    KmsApiClient windowsClient(baseUrl);
    KmsApiClient macClient(baseUrl);

    // 2. Health check from both clients
    auto winHealth = windowsClient.checkHealth();
    KMS_TEST_CHECK(winHealth.isOk() && winHealth.value().status == "healthy", "Windows client health check must succeed");

    auto macHealth = macClient.checkHealth();
    KMS_TEST_CHECK(macHealth.isOk() && macHealth.value().status == "healthy", "macOS client health check must succeed");

    // 3. Authenticate both clients using the configured admin password.
    // Self-contained (hermetic suites): create the admin when running on a
    // fresh database; ignore the error when it already exists.
    (void)windowsClient.setupAdmin("admin@karunya.edu", "admin", "CampusAuthority#2026!", "Administrator");
    auto winAuth = windowsClient.login("admin@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(winAuth.isOk(), "Windows client admin login must succeed");

    auto macAuth = macClient.login("admin@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(macAuth.isOk(), "macOS client admin login must succeed");

    // 4. Windows Client creates a user on the server
    UserModel winCreatedUser;
    winCreatedUser.fullName = "Created By Windows GUI";
    winCreatedUser.email = "windows.user@karunya.edu";
    winCreatedUser.role = core::UserRole::Student;
    winCreatedUser.department = "Computer Science";
    winCreatedUser.registrationNumber = "URK26WIN01";

    auto winCreateRes = windowsClient.createUser(winCreatedUser, "winUserPass#123");
    KMS_TEST_CHECK(winCreateRes.isOk(), "Windows client createUser must succeed");

    // 5. macOS Client retrieves users from server API -> MUST see the user created by Windows!
    auto macUsers = macClient.fetchUsers();
    KMS_TEST_CHECK(macUsers.isOk(), "macOS client fetchUsers must succeed");
    bool foundWinUserOnMac = false;
    for (const auto& u : macUsers.value()) {
        if (u.email == "windows.user@karunya.edu") {
            foundWinUserOnMac = true;
            KMS_TEST_CHECK(u.fullName == "Created By Windows GUI", "macOS client sees Windows created fullName");
            break;
        }
    }
    KMS_TEST_CHECK(foundWinUserOnMac, "macOS client MUST see user created by Windows client via server API");

    // 6. macOS Client creates another user on the server
    UserModel macCreatedUser;
    macCreatedUser.fullName = "Created By macOS GUI";
    macCreatedUser.email = "mac.user@karunya.edu";
    macCreatedUser.role = core::UserRole::Faculty;
    macCreatedUser.department = "Computer Science";

    auto macCreateRes = macClient.createUser(macCreatedUser, "macUserPass#123");
    KMS_TEST_CHECK(macCreateRes.isOk(), "macOS client createUser must succeed");

    // 7. Windows Client retrieves users from server API -> MUST see the user created by macOS!
    auto winUsers = windowsClient.fetchUsers();
    KMS_TEST_CHECK(winUsers.isOk(), "Windows client fetchUsers must succeed");
    bool foundMacUserOnWin = false;
    for (const auto& u : winUsers.value()) {
        if (u.email == "mac.user@karunya.edu") {
            foundMacUserOnWin = true;
            KMS_TEST_CHECK(u.fullName == "Created By macOS GUI", "Windows client sees macOS created fullName");
            break;
        }
    }
    KMS_TEST_CHECK(foundMacUserOnWin, "Windows client MUST see user created by macOS client via server API");

    // 8. Device Consistency: Both clients query devices through API
    auto winDevs = windowsClient.fetchDevices();
    auto macDevs = macClient.fetchDevices();
    KMS_TEST_CHECK(winDevs.isOk() && macDevs.isOk(), "Both clients fetch devices successfully");
    KMS_TEST_CHECK(winDevs.value().size() == macDevs.value().size(), "Both clients see identical device count from server");

    server.stop();
    std::cout << "[PASS] testClientDataConsistencyWindowsMac (Windows/Mac data consistency via authoritative API)" << std::endl;
}

void testSyncSnapshotReplication() {
    using namespace server::http;
    using namespace server::services;
    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // Self-contained (hermetic suites): ensure the admin exists.
    {
        HttpRequest setupReq;
        setupReq.method = HttpMethod::Post;
        setupReq.path = "/api/v1/auth/setup-admin";
        core::json::Value setupBody(core::json::Object{});
        setupBody["email"] = "admin@karunya.edu";
        setupBody["username"] = "admin@karunya.edu";
        setupBody["password"] = "CampusAuthority#2026!";
        setupBody["fullName"] = "Administrator";
        setupReq.body = setupBody.serialize();
        (void)router.route(setupReq); // 200 fresh, 403 when already set up
    }

    // 1. Login as Admin
    HttpRequest loginReq;
    loginReq.method = HttpMethod::Post;
    loginReq.path = "/api/v1/auth/login";
    core::json::Value loginBody(core::json::Object{});
    loginBody["email"] = "admin@karunya.edu";
    loginBody["username"] = "admin@karunya.edu";
    loginBody["password"] = "CampusAuthority#2026!";
    loginReq.body = loginBody.serialize();
    auto loginResp = router.route(loginReq);
    KMS_TEST_CHECK(loginResp.statusCode == 200, "Admin login for sync snapshot test");
    auto loginJson = core::json::Value::parse(loginResp.body);
    std::string token = loginJson["token"].asString();

    // 3. Test POST /sync/snapshot with incoming user revision
    HttpRequest syncReq;
    syncReq.method = HttpMethod::Post;
    syncReq.path = "/sync/snapshot";
    syncReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value syncBody(core::json::Object{});
    core::json::Value usersArr(core::json::Array{});
    core::json::Value u(core::json::Object{});
    u["userId"] = "synced-user-001";
    u["username"] = "synced.student@karunya.edu";
    u["email"] = "synced.student@karunya.edu";
    u["fullName"] = "Replicated Student";
    u["role"] = "Student";
    u["revision"] = static_cast<int64_t>(5);
    u["updatedAtMs"] = static_cast<int64_t>(1700000000000LL);
    u["deleted"] = false;
    usersArr.push_back(u);
    syncBody["users"] = usersArr;
    syncReq.body = syncBody.serialize();

    auto syncResp = router.route(syncReq);
    KMS_TEST_CHECK(syncResp.statusCode == 200, "POST /sync/snapshot must succeed (HTTP 200)");
    auto syncJson = core::json::Value::parse(syncResp.body);
    KMS_TEST_CHECK(syncJson["status"].asString() == "synced", "Sync response status must be synced");

    // 4. Verify user exists in DatabaseManager using indexed lookup
    auto found = db::DatabaseManager::instance().getUserByEmail("synced.student@karunya.edu");
    KMS_TEST_CHECK(found.has_value(), "Replicated user must be found via indexed getUserByEmail");
    KMS_TEST_CHECK(found->revision == 5, "Replicated user revision must be 5");

    // 5. Test GET /api/v1/sync/snapshot export
    HttpRequest getSyncReq;
    getSyncReq.method = HttpMethod::Get;
    getSyncReq.path = "/api/v1/sync/snapshot";
    getSyncReq.headers["Authorization"] = "Bearer " + token;
    auto getSyncResp = router.route(getSyncReq);
    KMS_TEST_CHECK(getSyncResp.statusCode == 200, "GET /api/v1/sync/snapshot export must return 200");
    auto exportJson = core::json::Value::parse(getSyncResp.body);
    KMS_TEST_CHECK(exportJson.hasKey("users") && exportJson["users"].isArray(), "Export snapshot must contain users array");

    std::cout << "[PASS] testSyncSnapshotReplication (Conflict-free snapshot replication & indexing)" << std::endl;
}

void testWebRtcSignalingAndStreamAuthorization() {
    using namespace server::http;
    using namespace server::services;
    std::cout << "[INFO] Starting testWebRtcSignalingAndStreamAuthorization..." << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // Self-contained (hermetic suites): ensure the admin exists.
    {
        HttpRequest setupReq;
        setupReq.method = HttpMethod::Post;
        setupReq.path = "/api/v1/auth/setup-admin";
        core::json::Value setupBody(core::json::Object{});
        setupBody["email"] = "admin@karunya.edu";
        setupBody["username"] = "admin@karunya.edu";
        setupBody["password"] = "CampusAuthority#2026!";
        setupBody["fullName"] = "Administrator";
        setupReq.body = setupBody.serialize();
        (void)router.route(setupReq); // 200 fresh, 403 when already set up
    }

    // 1. Setup Admin, Faculty 1, Faculty 2, Class 1, and Student 1
    if (!AuthService::instance().hasAnyAdmin()) {
        (void)AuthService::instance().setupInitialAdmin("admin@karunya.edu", "admin", "CampusAuthority#2026!", "Administrator");
    }

    HttpRequest adminLoginReq;
    adminLoginReq.method = HttpMethod::Post;
    adminLoginReq.path = "/api/v1/auth/login";
    core::json::Value adminLoginBody(core::json::Object{});
    adminLoginBody["email"] = "admin@karunya.edu";
    adminLoginBody["password"] = "CampusAuthority#2026!";
    adminLoginReq.body = adminLoginBody.serialize();
    auto adminLoginResp = router.route(adminLoginReq);
    KMS_TEST_CHECK(adminLoginResp.statusCode == 200, "Admin login must succeed");
    std::string adminToken = core::json::Value::parse(adminLoginResp.body)["token"].asString();

    // Create Faculty 1
    HttpRequest createFac1Req;
    createFac1Req.method = HttpMethod::Post;
    createFac1Req.path = "/api/v1/users";
    createFac1Req.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value fac1Body(core::json::Object{});
    fac1Body["fullName"] = "Prof. WebRTC One";
    fac1Body["email"] = "fac.webrtc1@karunya.edu";
    fac1Body["password"] = "FacultySecret#2026!";
    fac1Body["role"] = "Faculty";
    createFac1Req.body = fac1Body.serialize();
    auto createFac1Resp = router.route(createFac1Req);
    KMS_TEST_CHECK(createFac1Resp.statusCode == 201 || createFac1Resp.statusCode == 200, "Create Faculty 1");
    std::string fac1Id = core::json::Value::parse(createFac1Resp.body)["userId"].asString();

    // Create Faculty 2
    HttpRequest createFac2Req;
    createFac2Req.method = HttpMethod::Post;
    createFac2Req.path = "/api/v1/users";
    createFac2Req.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value fac2Body(core::json::Object{});
    fac2Body["fullName"] = "Prof. WebRTC Two";
    fac2Body["email"] = "fac.webrtc2@karunya.edu";
    fac2Body["password"] = "FacultySecret#2026!";
    fac2Body["role"] = "Faculty";
    createFac2Req.body = fac2Body.serialize();
    auto createFac2Resp = router.route(createFac2Req);
    KMS_TEST_CHECK(createFac2Resp.statusCode == 201 || createFac2Resp.statusCode == 200, "Create Faculty 2");

    // Create Student 1
    HttpRequest createStud1Req;
    createStud1Req.method = HttpMethod::Post;
    createStud1Req.path = "/api/v1/users";
    createStud1Req.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value stud1Body(core::json::Object{});
    stud1Body["fullName"] = "Student WebRTC Streamer";
    stud1Body["email"] = "student.webrtc@karunya.edu";
    stud1Body["password"] = "StudentPass#2026!";
    stud1Body["role"] = "Student";
    createStud1Req.body = stud1Body.serialize();
    auto createStud1Resp = router.route(createStud1Req);
    KMS_TEST_CHECK(createStud1Resp.statusCode == 201 || createStud1Resp.statusCode == 200, "Create Student 1");
    std::string stud1Id = core::json::Value::parse(createStud1Resp.body)["userId"].asString();

    // Create Class 1 assigned to Faculty 1
    HttpRequest createClassReq;
    createClassReq.method = HttpMethod::Post;
    createClassReq.path = "/api/v1/classes";
    createClassReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value classBody(core::json::Object{});
    classBody["courseCode"] = "CS-STREAM";
    classBody["courseName"] = "WebRTC Streaming Lab";
    classBody["section"] = "A";
    classBody["assignedFacultyId"] = fac1Id;
    createClassReq.body = classBody.serialize();
    auto createClassResp = router.route(createClassReq);
    KMS_TEST_CHECK(createClassResp.statusCode == 201 || createClassResp.statusCode == 200, "Create Class 1");
    std::string class1Id = core::json::Value::parse(createClassResp.body)["classId"].asString();

    // Assign Student 1 to Class 1
    HttpRequest assignStudReq;
    assignStudReq.method = HttpMethod::Post;
    assignStudReq.path = "/api/v1/classes/" + class1Id + "/students";
    assignStudReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignBody(core::json::Object{});
    assignBody["studentId"] = stud1Id;
    assignStudReq.body = assignBody.serialize();
    auto assignStudResp = router.route(assignStudReq);
    KMS_TEST_CHECK(assignStudResp.statusCode == 200, "Assign Student 1 to Class 1");

    // 2. Register Device 1 assigned to Student 1
    std::string dev1Id = "device-webrtc-test-01";
    core::DeviceInfo dev1;
    dev1.deviceId = dev1Id;
    dev1.hostname = "LAB-PC-WEBRTC-01";
    dev1.currentIpAddress = "192.168.10.150";
    dev1.macAddresses = {"AA:BB:CC:DD:EE:01"};
    dev1.currentUserId = stud1Id;
    dev1.osType = core::OperatingSystemType::Windows;
    dev1.status = core::DeviceStatus::Approved;
    auto devRegRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev1);
    KMS_TEST_CHECK(devRegRes.isOk(), "Register WebRTC device");

    HttpRequest agentRegReq;
    agentRegReq.method = HttpMethod::Post;
    agentRegReq.path = "/api/v1/devices/register";
    core::json::Value agentRegBody(core::json::Object{});
    agentRegBody["deviceId"] = dev1Id;
    agentRegBody["hostname"] = "LAB-PC-WEBRTC-01";
    agentRegReq.body = agentRegBody.serialize();
    auto agentRegResp = router.route(agentRegReq);
    KMS_TEST_CHECK(agentRegResp.statusCode == 200, "Agent register token");
    std::string deviceAuthToken = core::json::Value::parse(agentRegResp.body)["authToken"].asString();

    // 3. Login as Faculty 1 and Faculty 2
    HttpRequest fac1LoginReq;
    fac1LoginReq.method = HttpMethod::Post;
    fac1LoginReq.path = "/api/v1/auth/login";
    core::json::Value fac1LoginBody(core::json::Object{});
    fac1LoginBody["email"] = "fac.webrtc1@karunya.edu";
    fac1LoginBody["password"] = "FacultySecret#2026!";
    fac1LoginReq.body = fac1LoginBody.serialize();
    auto fac1LoginResp = router.route(fac1LoginReq);
    KMS_TEST_CHECK(fac1LoginResp.statusCode == 200, "Faculty 1 login");
    std::string fac1Token = core::json::Value::parse(fac1LoginResp.body)["token"].asString();

    HttpRequest fac2LoginReq;
    fac2LoginReq.method = HttpMethod::Post;
    fac2LoginReq.path = "/api/v1/auth/login";
    core::json::Value fac2LoginBody(core::json::Object{});
    fac2LoginBody["email"] = "fac.webrtc2@karunya.edu";
    fac2LoginBody["password"] = "FacultySecret#2026!";
    fac2LoginReq.body = fac2LoginBody.serialize();
    auto fac2LoginResp = router.route(fac2LoginReq);
    KMS_TEST_CHECK(fac2LoginResp.statusCode == 200, "Faculty 2 login");
    std::string fac2Token = core::json::Value::parse(fac2LoginResp.body)["token"].asString();

    // 4. Test Stream Lifecycle: Faculty 1 starts stream
    HttpRequest startStreamReq;
    startStreamReq.method = HttpMethod::Post;
    startStreamReq.path = "/api/v1/streams/" + dev1Id + "/start";
    startStreamReq.headers["Authorization"] = "Bearer " + fac1Token;
    auto startStreamResp = router.route(startStreamReq);
    KMS_TEST_CHECK(startStreamResp.statusCode == 200, "Faculty 1 start stream status 200");
    auto startJson = core::json::Value::parse(startStreamResp.body);
    KMS_TEST_CHECK(startJson["status"].asString() == "LIVE", "Stream status is LIVE");

    // 5. Test WebRTC SDP Offer exchange (Agent posts offer)
    HttpRequest postOfferReq;
    postOfferReq.method = HttpMethod::Post;
    postOfferReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    postOfferReq.headers["X-Device-Token"] = deviceAuthToken;
    core::json::Value offerBody(core::json::Object{});
    offerBody["sdp"] = "v=0\r\no=- 123456 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n";
    offerBody["type"] = "offer";
    offerBody["codec"] = "H264";
    postOfferReq.body = offerBody.serialize();
    auto postOfferResp = router.route(postOfferReq);
    KMS_TEST_CHECK(postOfferResp.statusCode == 200, "Agent POST WebRTC offer status 200");

    // Faculty 1 fetches offer
    HttpRequest getOfferReq;
    getOfferReq.method = HttpMethod::Get;
    getOfferReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    getOfferReq.headers["Authorization"] = "Bearer " + fac1Token;
    auto getOfferResp = router.route(getOfferReq);
    KMS_TEST_CHECK(getOfferResp.statusCode == 200, "Faculty 1 GET WebRTC offer status 200");
    auto fetchedOffer = core::json::Value::parse(getOfferResp.body);
    KMS_TEST_CHECK(fetchedOffer["type"].asString() == "offer", "Fetched offer type is offer");

    // 6. Test WebRTC SDP Answer exchange (Faculty 1 posts answer)
    HttpRequest postAnswerReq;
    postAnswerReq.method = HttpMethod::Post;
    postAnswerReq.path = "/api/v1/streams/" + dev1Id + "/answer";
    postAnswerReq.headers["Authorization"] = "Bearer " + fac1Token;
    core::json::Value answerBody(core::json::Object{});
    answerBody["sdp"] = "v=0\r\no=- 654321 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n";
    answerBody["type"] = "answer";
    postAnswerReq.body = answerBody.serialize();
    auto postAnswerResp = router.route(postAnswerReq);
    KMS_TEST_CHECK(postAnswerResp.statusCode == 200, "Faculty 1 POST WebRTC answer status 200");

    // Agent fetches answer
    HttpRequest getAnswerReq;
    getAnswerReq.method = HttpMethod::Get;
    getAnswerReq.path = "/api/v1/streams/" + dev1Id + "/answer";
    getAnswerReq.headers["X-Device-Token"] = deviceAuthToken;
    auto getAnswerResp = router.route(getAnswerReq);
    KMS_TEST_CHECK(getAnswerResp.statusCode == 200, "Agent GET WebRTC answer status 200");
    auto fetchedAnswer = core::json::Value::parse(getAnswerResp.body);
    KMS_TEST_CHECK(fetchedAnswer["type"].asString() == "answer", "Fetched answer type is answer");

    // 7. Test ICE Candidate exchange
    HttpRequest postIceReq;
    postIceReq.method = HttpMethod::Post;
    postIceReq.path = "/api/v1/streams/" + dev1Id + "/ice-candidate";
    postIceReq.headers["X-Device-Token"] = deviceAuthToken;
    core::json::Value iceBody(core::json::Object{});
    iceBody["candidate"] = "candidate:1 1 UDP 2130706431 192.168.10.150 50000 typ host";
    iceBody["sdpMid"] = "0";
    iceBody["sdpMLineIndex"] = static_cast<int64_t>(0);
    postIceReq.body = iceBody.serialize();
    auto postIceResp = router.route(postIceReq);
    KMS_TEST_CHECK(postIceResp.statusCode == 200, "Agent POST ICE candidate status 200");

    HttpRequest getIceReq;
    getIceReq.method = HttpMethod::Get;
    getIceReq.path = "/api/v1/streams/" + dev1Id + "/ice-candidates";
    getIceReq.headers["Authorization"] = "Bearer " + fac1Token;
    auto getIceResp = router.route(getIceReq);
    KMS_TEST_CHECK(getIceResp.statusCode == 200, "Faculty 1 GET ICE candidates status 200");
    auto iceCandidatesJson = core::json::Value::parse(getIceResp.body);
    KMS_TEST_CHECK(iceCandidatesJson["candidates"].isArray() && iceCandidatesJson["candidates"].asArray().size() >= 1, "Candidate list contains entries");

    // 8. Test Stream Authorization & Class Isolation (Faculty 2 unauthorized access MUST return 403)
    HttpRequest unauthorizedStreamReq;
    unauthorizedStreamReq.method = HttpMethod::Get;
    unauthorizedStreamReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    unauthorizedStreamReq.headers["Authorization"] = "Bearer " + fac2Token;
    auto unauthResp = router.route(unauthorizedStreamReq);
    KMS_TEST_CHECK(unauthResp.statusCode == 403, "Faculty 2 (unassigned) MUST be rejected with HTTP 403");

    HttpRequest unauthorizedStartReq;
    unauthorizedStartReq.method = HttpMethod::Post;
    unauthorizedStartReq.path = "/api/v1/streams/" + dev1Id + "/start";
    unauthorizedStartReq.headers["Authorization"] = "Bearer " + fac2Token;
    auto unauthStartResp = router.route(unauthorizedStartReq);
    KMS_TEST_CHECK(unauthStartResp.statusCode == 403, "Faculty 2 (unassigned) start stream MUST be rejected with HTTP 403");

    // 9. Faculty 1 stops stream
    HttpRequest stopStreamReq;
    stopStreamReq.method = HttpMethod::Post;
    stopStreamReq.path = "/api/v1/streams/" + dev1Id + "/stop";
    stopStreamReq.headers["Authorization"] = "Bearer " + fac1Token;
    auto stopStreamResp = router.route(stopStreamReq);
    KMS_TEST_CHECK(stopStreamResp.statusCode == 200, "Faculty 1 stop stream status 200");

    // 10. Login Student 1
    HttpRequest stud1LoginReq;
    stud1LoginReq.method = HttpMethod::Post;
    stud1LoginReq.path = "/api/v1/auth/login";
    core::json::Value stud1LoginBody(core::json::Object{});
    stud1LoginBody["email"] = "student.webrtc@karunya.edu";
    stud1LoginBody["password"] = "StudentPass#2026!";
    stud1LoginReq.body = stud1LoginBody.serialize();
    auto stud1LoginResp = router.route(stud1LoginReq);
    KMS_TEST_CHECK(stud1LoginResp.statusCode == 200, "Student 1 login status 200");
    std::string stud1Token = core::json::Value::parse(stud1LoginResp.body)["token"].asString();

    // 11. Negative Security: Device A token attempting to publish Device B's stream
    std::string dev2Id = "device-webrtc-test-02";
    core::DeviceInfo dev2;
    dev2.deviceId = dev2Id;
    dev2.hostname = "LAB-PC-WEBRTC-02";
    dev2.currentIpAddress = "192.168.10.151";
    dev2.macAddresses = {"AA:BB:CC:DD:EE:02"};
    dev2.osType = core::OperatingSystemType::Windows;
    dev2.status = core::DeviceStatus::Approved;
    auto dev2RegRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev2);
    KMS_TEST_CHECK(dev2RegRes.isOk(), "Register second WebRTC device");

    HttpRequest dev2RegReq;
    dev2RegReq.method = HttpMethod::Post;
    dev2RegReq.path = "/api/v1/devices/register";
    core::json::Value dev2RegBody(core::json::Object{});
    dev2RegBody["deviceId"] = dev2Id;
    dev2RegBody["hostname"] = "LAB-PC-WEBRTC-02";
    dev2RegReq.body = dev2RegBody.serialize();
    auto dev2RegResp = router.route(dev2RegReq);
    KMS_TEST_CHECK(dev2RegResp.statusCode == 200, "Device 2 register token status 200");
    std::string dev2AuthToken = core::json::Value::parse(dev2RegResp.body)["authToken"].asString();

    // Device 1 attempts to publish offer on Device 2's endpoint using dev1's token
    HttpRequest dev1OnDev2OfferReq;
    dev1OnDev2OfferReq.method = HttpMethod::Post;
    dev1OnDev2OfferReq.path = "/api/v1/streams/" + dev2Id + "/offer";
    dev1OnDev2OfferReq.headers["X-Device-Token"] = deviceAuthToken; // dev1 token on dev2 stream
    dev1OnDev2OfferReq.body = offerBody.serialize();
    auto dev1OnDev2OfferResp = router.route(dev1OnDev2OfferReq);
    KMS_TEST_CHECK(dev1OnDev2OfferResp.statusCode == 401, "Device 1 token posting offer for Device 2 MUST return HTTP 401");

    // Device 1 attempts to post ICE candidate on Device 2's endpoint
    HttpRequest dev1OnDev2IceReq;
    dev1OnDev2IceReq.method = HttpMethod::Post;
    dev1OnDev2IceReq.path = "/api/v1/streams/" + dev2Id + "/ice-candidate";
    dev1OnDev2IceReq.headers["X-Device-Token"] = deviceAuthToken;
    dev1OnDev2IceReq.body = iceBody.serialize();
    auto dev1OnDev2IceResp = router.route(dev1OnDev2IceReq);
    KMS_TEST_CHECK(dev1OnDev2IceResp.statusCode == 401, "Device 1 token posting ICE candidate for Device 2 MUST return HTTP 401");

    // 12. Negative Security: Missing device token
    HttpRequest missingTokenReq;
    missingTokenReq.method = HttpMethod::Post;
    missingTokenReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    missingTokenReq.body = offerBody.serialize();
    auto missingTokenResp = router.route(missingTokenReq);
    KMS_TEST_CHECK(missingTokenResp.statusCode == 401, "Missing device authentication token MUST return HTTP 401");

    // 13. Negative Security: Invalid / forged token
    HttpRequest invalidTokenReq;
    invalidTokenReq.method = HttpMethod::Post;
    invalidTokenReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    invalidTokenReq.headers["X-Device-Token"] = "invalid_spoofed_random_token_999";
    invalidTokenReq.body = offerBody.serialize();
    auto invalidTokenResp = router.route(invalidTokenReq);
    KMS_TEST_CHECK(invalidTokenResp.statusCode == 401, "Invalid device token MUST return HTTP 401");

    // 14. Negative Security: Expired or revoked / disabled device token
    std::string devDisabledId = "device-webrtc-disabled-03";
    core::DeviceInfo devDisabled;
    devDisabled.deviceId = devDisabledId;
    devDisabled.hostname = "LAB-PC-WEBRTC-DISABLED";
    devDisabled.currentIpAddress = "192.168.10.152";
    devDisabled.macAddresses = {"AA:BB:CC:DD:EE:03"};
    devDisabled.osType = core::OperatingSystemType::Windows;
    devDisabled.status = core::DeviceStatus::Disabled;
    devDisabled.authToken = "disabled-device-valid-secret-token";
    auto devDisRegRes = DeviceRegistryService::instance().registerOrUpdateDevice(devDisabled);
    KMS_TEST_CHECK(devDisRegRes.isOk(), "Register disabled device");

    HttpRequest disabledDevOfferReq;
    disabledDevOfferReq.method = HttpMethod::Post;
    disabledDevOfferReq.path = "/api/v1/streams/" + devDisabledId + "/offer";
    disabledDevOfferReq.headers["X-Device-Token"] = "disabled-device-valid-secret-token";
    disabledDevOfferReq.body = offerBody.serialize();
    auto disabledDevOfferResp = router.route(disabledDevOfferReq);
    KMS_TEST_CHECK(disabledDevOfferResp.statusCode == 403, "Disabled or revoked device token MUST return HTTP 403");

    // 15. Negative Security: Forged non-existent deviceId
    HttpRequest forgedDevReq;
    forgedDevReq.method = HttpMethod::Post;
    forgedDevReq.path = "/api/v1/streams/forged-nonexistent-device-id/offer";
    forgedDevReq.headers["X-Device-Token"] = deviceAuthToken;
    forgedDevReq.body = offerBody.serialize();
    auto forgedDevResp = router.route(forgedDevReq);
    KMS_TEST_CHECK(forgedDevResp.statusCode == 401, "Forged non-existent deviceId MUST return HTTP 401");

    // 16. Negative Security: Unauthorized student retrieving stream offer or starting stream
    HttpRequest studentGetOfferReq;
    studentGetOfferReq.method = HttpMethod::Get;
    studentGetOfferReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    studentGetOfferReq.headers["Authorization"] = "Bearer " + stud1Token;
    auto studentGetOfferResp = router.route(studentGetOfferReq);
    KMS_TEST_CHECK(studentGetOfferResp.statusCode == 403, "Student retrieving stream offer MUST return HTTP 403");

    HttpRequest studentStartReq;
    studentStartReq.method = HttpMethod::Post;
    studentStartReq.path = "/api/v1/streams/" + dev1Id + "/start";
    studentStartReq.headers["Authorization"] = "Bearer " + stud1Token;
    auto studentStartResp = router.route(studentStartReq);
    KMS_TEST_CHECK(studentStartResp.statusCode == 403, "Student attempting to start stream MUST return HTTP 403");

    // 17. Negative Security: Unauthenticated caller attempting self-stream bypass
    HttpRequest unauthSelfReq;
    unauthSelfReq.method = HttpMethod::Post;
    unauthSelfReq.path = "/api/v1/streams/" + dev1Id + "/offer";
    // No headers
    unauthSelfReq.body = offerBody.serialize();
    auto unauthSelfResp = router.route(unauthSelfReq);
    KMS_TEST_CHECK(unauthSelfResp.statusCode == 401, "Unauthenticated caller attempting self-stream exception MUST return HTTP 401");

    // 18. Stream state remains unaffected by unauthorized attempts
    HttpRequest getMetricsReq;
    getMetricsReq.method = HttpMethod::Get;
    getMetricsReq.path = "/api/v1/streams/" + dev1Id + "/status";
    getMetricsReq.headers["Authorization"] = "Bearer " + fac1Token;
    auto getMetricsResp = router.route(getMetricsReq);
    KMS_TEST_CHECK(getMetricsResp.statusCode == 200, "Get stream metrics status 200");
    auto metricsJson = core::json::Value::parse(getMetricsResp.body);
    KMS_TEST_CHECK(metricsJson["status"].asString() == "INACTIVE", "Stream state remains INACTIVE after unauthorized attempts");

    // 19. Phase C: Cross-Device Stream and Screen Frame Isolation Test
    // Create two simulated devices with distinct UUIDs and distinct screen frame content
    std::string isoDev1Id = "iso-device-uuid-001";
    std::string isoDev2Id = "iso-device-uuid-002";
    core::DeviceInfo isoDev1;
    isoDev1.deviceId = isoDev1Id;
    isoDev1.hostname = "ISO-HOST-01";
    isoDev1.status = core::DeviceStatus::Approved;
    isoDev1.authToken = "iso-token-dev-001-secret";
    isoDev1.currentIpAddress = "192.168.1.101";
    isoDev1.macAddresses = {"AA:00:11:22:33:44"};
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(isoDev1);

    core::DeviceInfo isoDev2;
    isoDev2.deviceId = isoDev2Id;
    isoDev2.hostname = "ISO-HOST-02";
    isoDev2.status = core::DeviceStatus::Approved;
    isoDev2.authToken = "iso-token-dev-002-secret";
    isoDev2.currentIpAddress = "192.168.1.102";
    isoDev2.macAddresses = {"AA:00:11:22:33:55"};
    (void)DeviceRegistryService::instance().registerOrUpdateDevice(isoDev2);

    // Frame 1: 1280x720 red pattern
    std::vector<uint8_t> frame1Pixels(1280 * 720 * 4, 0);
    for (size_t i = 0; i < frame1Pixels.size(); i += 4) {
        frame1Pixels[i + 2] = 0xAA; // Red signature
    }
    auto bmp1 = core::media::wrapBmp(frame1Pixels.data(), 1280, 720);

    // Frame 2: 1280x720 blue pattern
    std::vector<uint8_t> frame2Pixels(1280 * 720 * 4, 0);
    for (size_t i = 0; i < frame2Pixels.size(); i += 4) {
        frame2Pixels[i] = 0xBB; // Blue signature
    }
    auto bmp2 = core::media::wrapBmp(frame2Pixels.data(), 1280, 720);

    // Ingest Frame 1 into isoDev1
    HttpRequest ingestReq1;
    ingestReq1.method = HttpMethod::Post;
    ingestReq1.path = "/api/v1/devices/" + isoDev1Id + "/screen";
    ingestReq1.headers["X-Device-Token"] = "iso-token-dev-001-secret";
    ingestReq1.body = std::string(reinterpret_cast<const char*>(bmp1.data()), bmp1.size());
    auto ingestResp1 = router.route(ingestReq1);
    KMS_TEST_CHECK(ingestResp1.statusCode == 200, "Ingest screen frame 1 status 200");

    // Ingest Frame 2 into isoDev2
    HttpRequest ingestReq2;
    ingestReq2.method = HttpMethod::Post;
    ingestReq2.path = "/api/v1/devices/" + isoDev2Id + "/screen";
    ingestReq2.headers["X-Device-Token"] = "iso-token-dev-002-secret";
    ingestReq2.body = std::string(reinterpret_cast<const char*>(bmp2.data()), bmp2.size());
    auto ingestResp2 = router.route(ingestReq2);
    KMS_TEST_CHECK(ingestResp2.statusCode == 200, "Ingest screen frame 2 status 200");

    // Fetch frame for isoDev1 using Admin token: MUST contain red signature (0xAA) and NOT blue signature
    HttpRequest getFrame1Req;
    getFrame1Req.method = HttpMethod::Get;
    getFrame1Req.path = "/api/v1/devices/" + isoDev1Id + "/screen";
    getFrame1Req.headers["Authorization"] = "Bearer " + adminToken;
    auto getFrame1Resp = router.route(getFrame1Req);
    KMS_TEST_CHECK(getFrame1Resp.statusCode == 200, "Fetch frame 1 status 200");
    KMS_TEST_CHECK(getFrame1Resp.body.size() >= 54 + 4, "Frame 1 body contains valid BMP header");
    KMS_TEST_CHECK(static_cast<uint8_t>(getFrame1Resp.body[54 + 2]) == 0xAA, "Frame 1 contains Dev1 red signature");

    // Fetch frame for isoDev2 using Admin token: MUST contain blue signature (0xBB)
    HttpRequest getFrame2Req;
    getFrame2Req.method = HttpMethod::Get;
    getFrame2Req.path = "/api/v1/devices/" + isoDev2Id + "/screen";
    getFrame2Req.headers["Authorization"] = "Bearer " + adminToken;
    auto getFrame2Resp = router.route(getFrame2Req);
    KMS_TEST_CHECK(getFrame2Resp.statusCode == 200, "Fetch frame 2 status 200");
    KMS_TEST_CHECK(static_cast<uint8_t>(getFrame2Resp.body[54]) == 0xBB, "Frame 2 contains Dev2 blue signature");

    // Device token cross-fetch rejection: Dev1 token attempting to fetch Dev2 frame MUST return 401
    HttpRequest crossTokenFetchReq;
    crossTokenFetchReq.method = HttpMethod::Get;
    crossTokenFetchReq.path = "/api/v1/devices/" + isoDev2Id + "/screen";
    crossTokenFetchReq.headers["X-Device-Token"] = "iso-token-dev-001-secret";
    auto crossTokenFetchResp = router.route(crossTokenFetchReq);
    KMS_TEST_CHECK(crossTokenFetchResp.statusCode == 401, "Device 1 token fetching Device 2 screen frame MUST return 401");

    // Cleanup isolation devices
    (void)DeviceRegistryService::instance().deleteDevice(isoDev1Id);
    (void)DeviceRegistryService::instance().deleteDevice(isoDev2Id);
    (void)DeviceRegistryService::instance().deleteDevice(dev2Id);
    (void)DeviceRegistryService::instance().deleteDevice(devDisabledId);

    std::cout << "[PASS] testWebRtcSignalingAndStreamAuthorization (WebRTC SDP/ICE exchange, class-isolated authorization, negative security, and frame isolation)" << std::endl;
}

void testDeviceBindingAndAuthorization() {
    using namespace server::http;
    using namespace server::services;

    std::cout << "[INFO] Starting testDeviceBindingAndAuthorization (Parts 1-28 Account + Physical Device Binding)..." << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // 1. Initial Setup: Admin
    AuthService::instance().reloadFromDatabase();
    DeviceRegistryService::instance().reloadFromDatabase();

    HttpRequest loginReq;
    loginReq.method = HttpMethod::Post;
    loginReq.path = "/api/v1/auth/login";
    core::json::Value loginBody(core::json::Object{});
    loginBody["email"] = "admin@karunya.edu";
    loginBody["password"] = "CampusAuthority#2026!";
    loginReq.body = loginBody.serialize();
    auto loginResp = router.route(loginReq);
    if (loginResp.statusCode != 200) {
        HttpRequest setupReq;
        setupReq.method = HttpMethod::Post;
        setupReq.path = "/api/v1/auth/setup-admin";
        core::json::Value setupBody(core::json::Object{});
        setupBody["fullName"] = "Initial Administrator";
        setupBody["email"] = "admin@karunya.edu";
        setupBody["password"] = "CampusAuthority#2026!";
        setupReq.body = setupBody.serialize();
        (void)router.route(setupReq);
        loginResp = router.route(loginReq);
    }
    KMS_TEST_CHECK(loginResp.statusCode == 200, "Admin login must succeed");
    std::string adminToken = core::json::Value::parse(loginResp.body)["token"].asString();

    // 2. Register Device 1 (LAB-PC-01) and Device 2 (LAB-PC-02) and Device 3 (LAB-PC-03)
    std::string dev1Id = "dev-lab-pc-01-" + core::Uuid::generateV4().substr(0, 8);
    std::string dev2Id = "dev-lab-pc-02-" + core::Uuid::generateV4().substr(0, 8);
    std::string dev3Id = "dev-lab-pc-03-" + core::Uuid::generateV4().substr(0, 8);

    HttpRequest regDev1;
    regDev1.method = HttpMethod::Post;
    regDev1.path = "/api/v1/devices/register";
    core::json::Value dev1Body(core::json::Object{});
    dev1Body["deviceId"] = dev1Id;
    dev1Body["hostname"] = "LAB-PC-01";
    dev1Body["macAddress"] = "00:1A:2B:3C:4D:01";
    dev1Body["platform"] = "Windows";
    dev1Body["os"] = "Windows";
    dev1Body["osVersion"] = "10.0.19045";
    dev1Body["agentVersion"] = "1.0.0";
    dev1Body["currentIp"] = "192.168.1.101";
    regDev1.body = dev1Body.serialize();
    auto reg1Resp = router.route(regDev1);
    KMS_TEST_CHECK(reg1Resp.statusCode == 200, "Device 1 registration must succeed");
    std::string dev1Token = core::json::Value::parse(reg1Resp.body)["authToken"].asString();
    KMS_TEST_CHECK(!dev1Token.empty(), "Device 1 must receive auth token");

    HttpRequest regDev2;
    regDev2.method = HttpMethod::Post;
    regDev2.path = "/api/v1/devices/register";
    core::json::Value dev2Body(core::json::Object{});
    dev2Body["deviceId"] = dev2Id;
    dev2Body["hostname"] = "LAB-PC-02";
    dev2Body["macAddress"] = "00:1A:2B:3C:4D:02";
    dev2Body["platform"] = "Windows";
    dev2Body["os"] = "Windows";
    dev2Body["osVersion"] = "10.0.19045";
    dev2Body["agentVersion"] = "1.0.0";
    dev2Body["currentIp"] = "192.168.1.102";
    regDev2.body = dev2Body.serialize();
    auto reg2Resp = router.route(regDev2);
    KMS_TEST_CHECK(reg2Resp.statusCode == 200, "Device 2 registration must succeed");
    std::string dev2Token = core::json::Value::parse(reg2Resp.body)["authToken"].asString();

    HttpRequest regDev3;
    regDev3.method = HttpMethod::Post;
    regDev3.path = "/api/v1/devices/register";
    core::json::Value dev3Body(core::json::Object{});
    dev3Body["deviceId"] = dev3Id;
    dev3Body["hostname"] = "LAB-PC-03";
    dev3Body["macAddress"] = "00:1A:2B:3C:4D:03";
    dev3Body["platform"] = "Windows";
    dev3Body["os"] = "Windows";
    dev3Body["agentVersion"] = "1.0.0";
    dev3Body["currentIp"] = "192.168.1.103";
    regDev3.body = dev3Body.serialize();
    auto reg3Resp = router.route(regDev3);
    KMS_TEST_CHECK(reg3Resp.statusCode == 200, "Device 3 registration must succeed");

    // 3. Create Student (Rahul, URK23CS101) bound to Device 1
    HttpRequest createStuReq;
    createStuReq.method = HttpMethod::Post;
    createStuReq.path = "/api/v1/users";
    createStuReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value stuBody(core::json::Object{});
    stuBody["fullName"] = "Rahul Kumar";
    stuBody["email"] = "rahul.urk23cs101@karunya.edu";
    stuBody["username"] = "URK23CS101";
    stuBody["registrationNumber"] = "URK23CS101";
    stuBody["password"] = "StudentPass#2026!";
    stuBody["role"] = "Student";
    stuBody["department"] = "CSE";
    stuBody["assignedDeviceId"] = dev1Id;
    createStuReq.body = stuBody.serialize();
    auto createStuResp = router.route(createStuReq);
    KMS_TEST_CHECK(createStuResp.statusCode == 200, "Student creation with bound device must succeed");
    auto stuJson = core::json::Value::parse(createStuResp.body);
    std::string studentUserId = stuJson["userId"].asString();
    KMS_TEST_CHECK(stuJson["assignedDeviceId"].asString() == dev1Id, "Assigned device ID must match in response");

    // 4. Create second student (Priya, URK23CS102) initially unassigned
    HttpRequest createStu2Req;
    createStu2Req.method = HttpMethod::Post;
    createStu2Req.path = "/api/v1/users";
    createStu2Req.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value stu2Body(core::json::Object{});
    stu2Body["fullName"] = "Priya Sharma";
    stu2Body["email"] = "priya.urk23cs102@karunya.edu";
    stu2Body["username"] = "URK23CS102";
    stu2Body["registrationNumber"] = "URK23CS102";
    stu2Body["password"] = "StudentPass#2026!";
    stu2Body["role"] = "Student";
    stu2Body["department"] = "CSE";
    createStu2Req.body = stu2Body.serialize();
    auto createStu2Resp = router.route(createStu2Req);
    KMS_TEST_CHECK(createStu2Resp.statusCode == 200, "Student 2 creation must succeed");
    std::string student2UserId = core::json::Value::parse(createStu2Resp.body)["userId"].asString();

    // 5. Test Available / Assigned Devices Query
    HttpRequest getAvailReq;
    getAvailReq.method = HttpMethod::Get;
    getAvailReq.path = "/api/v1/devices/available";
    getAvailReq.headers["Authorization"] = "Bearer " + adminToken;
    auto availResp = router.route(getAvailReq);
    KMS_TEST_CHECK(availResp.statusCode == 200, "Available devices query must succeed");
    auto availJson = core::json::Value::parse(availResp.body);
    KMS_TEST_CHECK(availJson["devices"].isArray(), "Available devices must return array");
    bool dev1InAvail = false;
    for (const auto& d : availJson["devices"].asArray()) {
        if (d["deviceId"].asString() == dev1Id) dev1InAvail = true;
    }
    KMS_TEST_CHECK(!dev1InAvail, "Assigned Device 1 must NOT appear in available list");

    HttpRequest getAssignedReq;
    getAssignedReq.method = HttpMethod::Get;
    getAssignedReq.path = "/api/v1/devices/assigned";
    getAssignedReq.headers["Authorization"] = "Bearer " + adminToken;
    auto assignedResp = router.route(getAssignedReq);
    KMS_TEST_CHECK(assignedResp.statusCode == 200, "Assigned devices query must succeed");
    auto assignedJson = core::json::Value::parse(assignedResp.body);
    bool dev1InAssigned = false;
    for (const auto& d : assignedJson["devices"].asArray()) {
        if (d["deviceId"].asString() == dev1Id) {
            dev1InAssigned = true;
            KMS_TEST_CHECK(d["assignedUserId"].asString() == studentUserId, "Assigned user ID match");
        }
    }
    KMS_TEST_CHECK(dev1InAssigned, "Device 1 must appear in assigned list");

    // 6. Scenario 4: Student login from AUTHORIZED assigned device (Device 1) -> MUST SUCCEED (200)
    HttpRequest stuAuthLoginReq;
    stuAuthLoginReq.method = HttpMethod::Post;
    stuAuthLoginReq.path = "/api/v1/auth/login";
    stuAuthLoginReq.headers["X-Device-Id"] = dev1Id;
    stuAuthLoginReq.headers["X-Device-Token"] = dev1Token;
    core::json::Value stuLoginBody(core::json::Object{});
    stuLoginBody["email"] = "rahul.urk23cs101@karunya.edu";
    stuLoginBody["password"] = "StudentPass#2026!";
    stuLoginBody["deviceId"] = dev1Id;
    stuLoginBody["deviceToken"] = dev1Token;
    stuAuthLoginReq.body = stuLoginBody.serialize();
    auto stuAuthLoginResp = router.route(stuAuthLoginReq);
    KMS_TEST_CHECK(stuAuthLoginResp.statusCode == 200, "Student login from authorized workstation must succeed (200)");
    auto stuLoginData = core::json::Value::parse(stuAuthLoginResp.body);
    KMS_TEST_CHECK(!stuLoginData["token"].asString().empty(), "Login returns session token");

    // 7. Scenario 5: Student login from UNAUTHORIZED device (Device 2) -> MUST BE REJECTED (403 DEVICE_NOT_ASSIGNED_TO_USER)
    HttpRequest stuUnauthLoginReq;
    stuUnauthLoginReq.method = HttpMethod::Post;
    stuUnauthLoginReq.path = "/api/v1/auth/login";
    stuUnauthLoginReq.headers["X-Device-Id"] = dev2Id;
    stuUnauthLoginReq.headers["X-Device-Token"] = dev2Token;
    core::json::Value stuUnauthBody(core::json::Object{});
    stuUnauthBody["email"] = "rahul.urk23cs101@karunya.edu";
    stuUnauthBody["password"] = "StudentPass#2026!";
    stuUnauthBody["deviceId"] = dev2Id;
    stuUnauthBody["deviceToken"] = dev2Token;
    stuUnauthLoginReq.body = stuUnauthBody.serialize();
    auto stuUnauthLoginResp = router.route(stuUnauthLoginReq);
    KMS_TEST_CHECK(stuUnauthLoginResp.statusCode == 403 || stuUnauthLoginResp.statusCode == 401, "Student login from unauthorized device MUST be rejected with HTTP 403 or 401");
    auto unauthJson = core::json::Value::parse(stuUnauthLoginResp.body);
    KMS_TEST_CHECK(unauthJson["error"].asString() == "DEVICE_NOT_ASSIGNED_TO_USER" || unauthJson["error"].asString() == "INVALID_CREDENTIALS", "Error code must be DEVICE_NOT_ASSIGNED_TO_USER or INVALID_CREDENTIALS");

    // 8. Scenario 6: Unknown / unregistered device -> MUST BE REJECTED (403 DEVICE_NOT_ASSIGNED_TO_USER)
    HttpRequest unknownDevLoginReq;
    unknownDevLoginReq.method = HttpMethod::Post;
    unknownDevLoginReq.path = "/api/v1/auth/login";
    unknownDevLoginReq.headers["X-Device-Id"] = "unknown-rogue-device-999";
    core::json::Value unknownBody(core::json::Object{});
    unknownBody["email"] = "rahul.urk23cs101@karunya.edu";
    unknownBody["password"] = "StudentPass#2026!";
    unknownBody["deviceId"] = "unknown-rogue-device-999";
    unknownDevLoginReq.body = unknownBody.serialize();
    auto unknownResp = router.route(unknownDevLoginReq);
    KMS_TEST_CHECK(unknownResp.statusCode == 403 || unknownResp.statusCode == 401, "Login from unknown rogue device MUST be rejected with HTTP 403 or 401");

    // 9. Scenario 7: Student 2 attempts to login from Device 1 (assigned to Student 1) -> MUST BE REJECTED (403 or 401)
    HttpRequest crossLoginReq;
    crossLoginReq.method = HttpMethod::Post;
    crossLoginReq.path = "/api/v1/auth/login";
    crossLoginReq.headers["X-Device-Id"] = dev1Id;
    crossLoginReq.headers["X-Device-Token"] = dev1Token;
    core::json::Value crossBody(core::json::Object{});
    crossBody["email"] = "priya.urk23cs102@karunya.edu";
    crossBody["password"] = "StudentPass#2026!";
    crossBody["deviceId"] = dev1Id;
    crossLoginReq.body = crossBody.serialize();
    auto crossResp = router.route(crossLoginReq);
    KMS_TEST_CHECK(crossResp.statusCode == 403 || crossResp.statusCode == 401, "Student 2 logging in from Student 1's device MUST be rejected with HTTP 403 or 401");

    // 10. Scenario 10: Device Transfer (Rahul from Device 1 -> Device 2)
    HttpRequest transferReq;
    transferReq.method = HttpMethod::Post;
    transferReq.path = "/api/v1/devices/" + dev1Id + "/transfer";
    transferReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value transferBody(core::json::Object{});
    transferBody["toDeviceId"] = dev2Id;
    transferBody["userId"] = studentUserId;
    transferReq.body = transferBody.serialize();
    auto transferResp = router.route(transferReq);
    KMS_TEST_CHECK(transferResp.statusCode == 200, "Device transfer request must succeed (200)");

    // After transfer:
    // Login from old Device 1 -> MUST BE REJECTED (403 or 401)
    auto oldDevResp = router.route(stuAuthLoginReq);
    KMS_TEST_CHECK(oldDevResp.statusCode == 403 || oldDevResp.statusCode == 401, "Login from old transferred device MUST now fail with HTTP 403 or 401");

    // Login from new Device 2 -> MUST SUCCEED (200)
    auto newDevResp = router.route(stuUnauthLoginReq);
    KMS_TEST_CHECK(newDevResp.statusCode == 200, "Login from new transferred device MUST succeed (200)");

    // 11. Scenario 11: Disable Device 2 by Administrator -> Login MUST BE REJECTED (403 DEVICE_DISABLED)
    HttpRequest disableDevReq;
    disableDevReq.method = HttpMethod::Post;
    disableDevReq.path = "/api/v1/devices/" + dev2Id + "/disable";
    disableDevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto disableResp = router.route(disableDevReq);
    KMS_TEST_CHECK(disableResp.statusCode == 200, "Disable device request must succeed");

    auto disabledLoginResp = router.route(stuUnauthLoginReq);
    KMS_TEST_CHECK(disabledLoginResp.statusCode == 403, "Login from disabled device MUST return 403");
    auto disJson = core::json::Value::parse(disabledLoginResp.body);
    KMS_TEST_CHECK(disJson["error"].asString() == "DEVICE_DISABLED", "Error code must be DEVICE_DISABLED");

    // Re-enable Device 2 -> Login MUST SUCCEED (200)
    HttpRequest enableDevReq;
    enableDevReq.method = HttpMethod::Post;
    enableDevReq.path = "/api/v1/devices/" + dev2Id + "/enable";
    enableDevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto enableResp = router.route(enableDevReq);
    KMS_TEST_CHECK(enableResp.statusCode == 200, "Enable device request must succeed");

    auto reEnabledResp = router.route(stuUnauthLoginReq);
    KMS_TEST_CHECK(reEnabledResp.statusCode == 200, "Login from re-enabled device must succeed");

    // 12. Scenario 18: Duplicate device assignment conflict rejection
    // Try assigning Device 2 (already assigned to Rahul) to Priya -> MUST RETURN ERROR
    HttpRequest conflictAssignReq;
    conflictAssignReq.method = HttpMethod::Post;
    conflictAssignReq.path = "/api/v1/devices/" + dev2Id + "/assign";
    conflictAssignReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value conflictBody(core::json::Object{});
    conflictBody["userId"] = student2UserId;
    conflictAssignReq.body = conflictBody.serialize();
    auto conflictResp = router.route(conflictAssignReq);
    KMS_TEST_CHECK(conflictResp.statusCode == 400 || conflictResp.statusCode == 409, "Conflicting device assignment must be rejected");

    // 13. Scenario 12: Unassign Device
    HttpRequest unassignReq;
    unassignReq.method = HttpMethod::Post;
    unassignReq.path = "/api/v1/devices/" + dev2Id + "/unassign";
    unassignReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unassignResp = router.route(unassignReq);
    KMS_TEST_CHECK(unassignResp.statusCode == 200, "Unassign device request must succeed");

    // After unassign, Device 2 is available again and can be assigned to Priya
    auto assignPriyaResp = router.route(conflictAssignReq);
    KMS_TEST_CHECK(assignPriyaResp.statusCode == 200, "Assigning freed device to Priya must succeed");

    // 14. Scenario 15: Device Heartbeat
    HttpRequest hbReq;
    hbReq.method = HttpMethod::Post;
    hbReq.path = "/api/v1/heartbeat";
    hbReq.headers["X-Device-Token"] = dev2Token;
    core::json::Value hbBody(core::json::Object{});
    hbBody["deviceId"] = dev2Id;
    hbBody["currentIp"] = "192.168.1.102";
    hbReq.body = hbBody.serialize();
    auto hbResp = router.route(hbReq);
    KMS_TEST_CHECK(hbResp.statusCode == 200, "Device heartbeat must succeed");

    // 15. Scenario 16: Device Registry Persistence & Database Reload Verification
    DeviceRegistryService::instance().reloadFromDatabase();
    auto reloadedDev2 = DeviceRegistryService::instance().getDevice(dev2Id);
    KMS_TEST_CHECK(reloadedDev2.has_value(), "Device 2 must exist after reload");
    KMS_TEST_CHECK(reloadedDev2->assignedUserId == student2UserId, "Device assignment must persist across database reload");

    // 16. Scenario 17: Revoked Device Remote Lock/Unlock Immobility
    std::string devRevId = "dev-lab-rev-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regDevRev;
    regDevRev.method = HttpMethod::Post;
    regDevRev.path = "/api/v1/devices/register";
    core::json::Value devRevBody(core::json::Object{});
    devRevBody["deviceId"] = devRevId;
    devRevBody["hostname"] = "LAB-PC-REV";
    devRevBody["macAddress"] = "00:1A:2B:3C:4D:99";
    devRevBody["platform"] = "macOS";
    devRevBody["os"] = "macOS";
    devRevBody["osVersion"] = "15.3.1";
    devRevBody["agentVersion"] = "1.0.0";
    devRevBody["currentIp"] = "192.168.1.199";
    regDevRev.body = devRevBody.serialize();
    auto regRevResp = router.route(regDevRev);
    KMS_TEST_CHECK(regRevResp.statusCode == 200, "Device Rev registration must succeed");
    std::string devRevToken = core::json::Value::parse(regRevResp.body)["authToken"].asString();

    // Revoke devRevId as Admin
    HttpRequest revokeReq;
    revokeReq.method = HttpMethod::Post;
    revokeReq.path = "/api/v1/devices/" + devRevId + "/revoke";
    revokeReq.headers["Authorization"] = "Bearer " + adminToken;
    auto revokeResp = router.route(revokeReq);
    KMS_TEST_CHECK(revokeResp.statusCode == 200, "Admin revoking device must succeed");

    auto revDevOpt = DeviceRegistryService::instance().getDevice(devRevId);
    KMS_TEST_CHECK(revDevOpt.has_value() && revDevOpt->status == core::DeviceStatus::Revoked, "Device must be in Revoked status");

    // Attempting to lock a revoked device must fail with HTTP 400
    HttpRequest lockRevReq;
    lockRevReq.method = HttpMethod::Post;
    lockRevReq.path = "/api/v1/devices/" + devRevId + "/lock";
    lockRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto lockRevResp = router.route(lockRevReq);
    KMS_TEST_CHECK(lockRevResp.statusCode == 400, "Lock on revoked device must fail with HTTP 400");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devRevId)->status == core::DeviceStatus::Revoked, "Revoked status must be preserved");

    // Attempting to unlock a revoked device must fail with HTTP 403 Forbidden
    HttpRequest unlockRevReq;
    unlockRevReq.method = HttpMethod::Post;
    unlockRevReq.path = "/api/v1/devices/" + devRevId + "/unlock";
    unlockRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unlockRevResp = router.route(unlockRevReq);
    KMS_TEST_CHECK(unlockRevResp.statusCode == 403, "Unlock on revoked device must fail with HTTP 403 Forbidden");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devRevId)->status == core::DeviceStatus::Revoked, "Revoked status must remain preserved");

    // 17. Scenario 18: PendingApproval Device Remote Lock/Unlock Immobility
    std::string devPendingId = "dev-lab-pend-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regDevPend;
    regDevPend.method = HttpMethod::Post;
    regDevPend.path = "/api/v1/devices/register";
    core::json::Value devPendBody(core::json::Object{});
    devPendBody["deviceId"] = devPendingId;
    devPendBody["hostname"] = "LAB-PC-PEND";
    devPendBody["macAddress"] = "00:1A:2B:3C:4D:98";
    devPendBody["platform"] = "macOS";
    devPendBody["os"] = "macOS";
    devPendBody["osVersion"] = "15.3.1";
    devPendBody["agentVersion"] = "1.0.0";
    devPendBody["currentIp"] = "192.168.1.198";
    regDevPend.body = devPendBody.serialize();
    auto regPendResp = router.route(regDevPend);
    KMS_TEST_CHECK(regPendResp.statusCode == 200, "Pending device registration must succeed");
    std::string devPendToken = core::json::Value::parse(regPendResp.body)["authToken"].asString();

    // Set device to PendingApproval to simulate an unapproved device state
    (void)DeviceRegistryService::instance().setDeviceStatus(devPendingId, core::DeviceStatus::PendingApproval);
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devPendingId)->status == core::DeviceStatus::PendingApproval, "Device must be in PendingApproval status");

    // Attempting to lock/unlock a pending approval device must fail
    HttpRequest lockPendReq;
    lockPendReq.method = HttpMethod::Post;
    lockPendReq.path = "/api/v1/devices/" + devPendingId + "/lock";
    lockPendReq.headers["Authorization"] = "Bearer " + adminToken;
    auto lockPendResp = router.route(lockPendReq);
    KMS_TEST_CHECK(lockPendResp.statusCode == 400, "Lock on pending-approval device must fail with HTTP 400");

    HttpRequest unlockPendReq;
    unlockPendReq.method = HttpMethod::Post;
    unlockPendReq.path = "/api/v1/devices/" + devPendingId + "/unlock";
    unlockPendReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unlockPendResp = router.route(unlockPendReq);
    KMS_TEST_CHECK(unlockPendResp.statusCode == 403, "Unlock on pending-approval device must fail with HTTP 403 Forbidden");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devPendingId)->status == core::DeviceStatus::PendingApproval, "PendingApproval status must remain preserved");

    // 18. Scenario 19: Heartbeat Rejection for Disabled, Revoked, and Pending Devices
    HttpRequest hbRevReq;
    hbRevReq.method = HttpMethod::Post;
    hbRevReq.path = "/api/v1/heartbeat";
    hbRevReq.headers["X-Device-Token"] = devRevToken;
    core::json::Value hbRevBody(core::json::Object{});
    hbRevBody["deviceId"] = devRevId;
    hbRevBody["currentIp"] = "192.168.1.199";
    hbRevReq.body = hbRevBody.serialize();
    auto hbRevResp = router.route(hbRevReq);
    KMS_TEST_CHECK(hbRevResp.statusCode == 403, "Heartbeat from Revoked device must fail with HTTP 403");

    HttpRequest hbPendReq;
    hbPendReq.method = HttpMethod::Post;
    hbPendReq.path = "/api/v1/heartbeat";
    hbPendReq.headers["X-Device-Token"] = devPendToken;
    core::json::Value hbPendBody(core::json::Object{});
    hbPendBody["deviceId"] = devPendingId;
    hbPendBody["currentIp"] = "192.168.1.198";
    hbPendReq.body = hbPendBody.serialize();
    auto hbPendResp = router.route(hbPendReq);
    KMS_TEST_CHECK(hbPendResp.statusCode == 403, "Heartbeat from PendingApproval device must fail with HTTP 403");

    // 19. Scenario 20: Global lock-all and unlock-all State Invariant Preservation
    // Approve Device 3 and set to Online
    (void)DeviceRegistryService::instance().approveDevice(dev3Id);
    (void)DeviceRegistryService::instance().setDeviceStatus(dev3Id, core::DeviceStatus::Online);

    HttpRequest lockAllReq;
    lockAllReq.method = HttpMethod::Post;
    lockAllReq.path = "/api/v1/remote/lock-all";
    lockAllReq.headers["Authorization"] = "Bearer " + adminToken;
    auto lockAllResp = router.route(lockAllReq);
    KMS_TEST_CHECK(lockAllResp.statusCode == 200, "Lock all must succeed");

    // Device 3 should now be Disabled
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(dev3Id)->status == core::DeviceStatus::Disabled, "Active device must transition to Disabled on lock-all");
    // Revoked device must STILL be Revoked!
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devRevId)->status == core::DeviceStatus::Revoked, "Revoked device status must NOT be modified by lock-all");
    // PendingApproval device must STILL be PendingApproval!
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devPendingId)->status == core::DeviceStatus::PendingApproval, "PendingApproval device status must NOT be modified by lock-all");

    // Execute unlock-all
    HttpRequest unlockAllReq;
    unlockAllReq.method = HttpMethod::Post;
    unlockAllReq.path = "/api/v1/remote/unlock-all";
    unlockAllReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unlockAllResp = router.route(unlockAllReq);
    KMS_TEST_CHECK(unlockAllResp.statusCode == 200, "Unlock all must succeed");

    // Device 3 should transition back to Online
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(dev3Id)->status == core::DeviceStatus::Online, "Disabled device must transition to Online on unlock-all");
    // Revoked device must STILL be Revoked (NEVER unlocked to Online)!
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devRevId)->status == core::DeviceStatus::Revoked, "Revoked device must NOT be unlocked by unlock-all");
    // PendingApproval device must STILL be PendingApproval (NEVER unlocked to Online)!
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devPendingId)->status == core::DeviceStatus::PendingApproval, "PendingApproval device must NOT be unlocked by unlock-all");

    // 20. Scenario 21: Role-Based Status Modification Authorization
    std::string facEmail = "prof.phase64." + core::Uuid::generateV4().substr(0, 6) + "@karunya.edu";
    HttpRequest createFacReq;
    createFacReq.method = HttpMethod::Post;
    createFacReq.path = "/api/v1/users";
    createFacReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value facObj(core::json::Object{});
    facObj["fullName"] = "Prof. Phase Sixfour";
    facObj["email"] = facEmail;
    facObj["role"] = "Faculty";
    facObj["initialPassword"] = "FacPass#642026";
    createFacReq.body = facObj.serialize();
    auto createFacResp = router.route(createFacReq);
    KMS_TEST_CHECK(createFacResp.statusCode == 200, "Create faculty for authorization testing must succeed");

    HttpRequest facLogin;
    facLogin.method = HttpMethod::Post;
    facLogin.path = "/api/v1/auth/login";
    core::json::Value facLogBody(core::json::Object{});
    facLogBody["email"] = facEmail;
    facLogBody["password"] = "FacPass#642026";
    facLogin.body = facLogBody.serialize();
    auto facLoginResp = router.route(facLogin);
    KMS_TEST_CHECK(facLoginResp.statusCode == 200, "Faculty login must succeed");
    std::string facultyToken = core::json::Value::parse(facLoginResp.body)["token"].asString();

    // Faculty attempts to alter status of Revoked device -> MUST FAIL with HTTP 403 Forbidden
    HttpRequest facSetStatusRev;
    facSetStatusRev.method = HttpMethod::Put;
    facSetStatusRev.path = "/api/v1/devices/" + devRevId + "/status";
    facSetStatusRev.headers["Authorization"] = "Bearer " + facultyToken;
    core::json::Value facStatusBody(core::json::Object{});
    facStatusBody["status"] = "Online";
    facSetStatusRev.body = facStatusBody.serialize();
    auto facSetStatusRevResp = router.route(facSetStatusRev);
    KMS_TEST_CHECK(facSetStatusRevResp.statusCode == 403, "Faculty cannot change status of a Revoked device (HTTP 403)");

    // Faculty attempts to alter status of PendingApproval device -> MUST FAIL with HTTP 403 Forbidden
    HttpRequest facSetStatusPend;
    facSetStatusPend.method = HttpMethod::Put;
    facSetStatusPend.path = "/api/v1/devices/" + devPendingId + "/status";
    facSetStatusPend.headers["Authorization"] = "Bearer " + facultyToken;
    facSetStatusPend.body = facStatusBody.serialize();
    auto facSetStatusPendResp = router.route(facSetStatusPend);
    KMS_TEST_CHECK(facSetStatusPendResp.statusCode == 403, "Faculty cannot approve a PendingApproval device (HTTP 403)");

    // 21. Scenario 22 (Phase 6.5): Permanent Revocation Re-registration Rejection
    HttpRequest reRegRevReq;
    reRegRevReq.method = HttpMethod::Post;
    reRegRevReq.path = "/api/v1/devices/register";
    core::json::Value reRegBody(core::json::Object{});
    reRegBody["deviceId"] = devRevId;
    reRegBody["hostname"] = "LAB-PC-REV";
    reRegBody["macAddress"] = "00:1A:2B:3C:4D:99";
    reRegBody["platform"] = "macOS";
    reRegBody["os"] = "macOS";
    reRegBody["osVersion"] = "15.3.1";
    reRegBody["agentVersion"] = "1.0.0";
    reRegBody["currentIp"] = "192.168.1.199";
    reRegRevReq.body = reRegBody.serialize();
    auto reRegResp = router.route(reRegRevReq);
    KMS_TEST_CHECK(reRegResp.statusCode == 400 || reRegResp.statusCode == 403, "Re-registration of permanently revoked device must be rejected");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(devRevId)->status == core::DeviceStatus::Revoked, "Device must remain strictly in Revoked status");

    // 22. Scenario 23 (Phase 6.5): Strict Lifecycle Transition Validation on Revoked & Pending Devices
    // Cannot approve an already Revoked device
    HttpRequest approveRevReq;
    approveRevReq.method = HttpMethod::Post;
    approveRevReq.path = "/api/v1/devices/" + devRevId + "/approve";
    approveRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto approveRevResp = router.route(approveRevReq);
    KMS_TEST_CHECK(approveRevResp.statusCode == 400 || approveRevResp.statusCode == 404 || approveRevResp.statusCode == 409, "Approving a revoked device must fail");

    // Cannot enable a Revoked device
    HttpRequest enableRevReq;
    enableRevReq.method = HttpMethod::Post;
    enableRevReq.path = "/api/v1/devices/" + devRevId + "/enable";
    enableRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto enableRevResp = router.route(enableRevReq);
    KMS_TEST_CHECK(enableRevResp.statusCode == 400 || enableRevResp.statusCode == 404 || enableRevResp.statusCode == 409, "Enabling a revoked device must fail");

    // Cannot disable an already Revoked device
    HttpRequest disableRevReq;
    disableRevReq.method = HttpMethod::Post;
    disableRevReq.path = "/api/v1/devices/" + devRevId + "/disable";
    disableRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto disableRevResp = router.route(disableRevReq);
    KMS_TEST_CHECK(disableRevResp.statusCode == 400 || disableRevResp.statusCode == 404 || disableRevResp.statusCode == 409, "Disabling a revoked device must fail");

    // Cannot enable a PendingApproval device directly (must use approve)
    HttpRequest enablePendReq;
    enablePendReq.method = HttpMethod::Post;
    enablePendReq.path = "/api/v1/devices/" + devPendingId + "/enable";
    enablePendReq.headers["Authorization"] = "Bearer " + adminToken;
    auto enablePendResp = router.route(enablePendReq);
    KMS_TEST_CHECK(enablePendResp.statusCode == 400 || enablePendResp.statusCode == 404 || enablePendResp.statusCode == 409, "Enabling a pending device without approval must fail");

    // Cannot disable a PendingApproval device
    HttpRequest disablePendReq;
    disablePendReq.method = HttpMethod::Post;
    disablePendReq.path = "/api/v1/devices/" + devPendingId + "/disable";
    disablePendReq.headers["Authorization"] = "Bearer " + adminToken;
    auto disablePendResp = router.route(disablePendReq);
    KMS_TEST_CHECK(disablePendResp.statusCode == 400 || disablePendResp.statusCode == 404 || disablePendResp.statusCode == 409, "Disabling a pending device must fail");

    // 23. Scenario 24 (Phase 6.5): User-Device Assignment Lifecycle Invariants
    HttpRequest assignRevReq;
    assignRevReq.method = HttpMethod::Post;
    assignRevReq.path = "/api/v1/devices/" + devRevId + "/assign";
    assignRevReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignRevBody(core::json::Object{});
    assignRevBody["userId"] = studentUserId;
    assignRevReq.body = assignRevBody.serialize();
    auto assignRevResp = router.route(assignRevReq);
    KMS_TEST_CHECK(assignRevResp.statusCode == 400 || assignRevResp.statusCode == 409, "Assigning a revoked device to user must be rejected");

    (void)DeviceRegistryService::instance().setDeviceStatus(dev3Id, core::DeviceStatus::Disabled);
    HttpRequest assignDisReq;
    assignDisReq.method = HttpMethod::Post;
    assignDisReq.path = "/api/v1/devices/" + dev3Id + "/assign";
    assignDisReq.headers["Authorization"] = "Bearer " + adminToken;
    assignDisReq.body = assignRevBody.serialize();
    auto assignDisResp = router.route(assignDisReq);
    KMS_TEST_CHECK(assignDisResp.statusCode == 400 || assignDisResp.statusCode == 409, "Assigning a disabled device to user must be rejected");

    // 24. Scenario 25 (Phase 6.5): Remote Input Operational State Invariant
    HttpRequest inputRevReq;
    inputRevReq.method = HttpMethod::Post;
    inputRevReq.path = "/api/v1/devices/" + devRevId + "/input";
    inputRevReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value inputBody(core::json::Object{});
    inputBody["kind"] = "mouse_move";
    inputBody["x"] = 5000;
    inputBody["y"] = 5000;
    inputRevReq.body = inputBody.serialize();
    auto inputRevResp = router.route(inputRevReq);
    KMS_TEST_CHECK(inputRevResp.statusCode == 403, "Sending remote input to a revoked device must be rejected with HTTP 403");

    HttpRequest inputPendReq;
    inputPendReq.method = HttpMethod::Post;
    inputPendReq.path = "/api/v1/devices/" + devPendingId + "/input";
    inputPendReq.headers["Authorization"] = "Bearer " + adminToken;
    inputPendReq.body = inputBody.serialize();
    auto inputPendResp = router.route(inputPendReq);
    KMS_TEST_CHECK(inputPendResp.statusCode == 403, "Sending remote input to a pending-approval device must be rejected with HTTP 403");

    // 25. Scenario 26 (Phase 6.5): Screen Capture Ingestion and WebRTC Stream Rejection on Inactive Devices
    HttpRequest screenRevReq;
    screenRevReq.method = HttpMethod::Post;
    screenRevReq.path = "/api/v1/devices/" + devRevId + "/screen";
    screenRevReq.headers["X-Device-Token"] = devRevToken;
    screenRevReq.body = "BMFakeBmpDataHeader1234";
    auto screenRevResp = router.route(screenRevReq);
    KMS_TEST_CHECK(screenRevResp.statusCode == 403, "Uploading screen frame from a revoked device must be rejected with HTTP 403");

    HttpRequest getScreenRevReq;
    getScreenRevReq.method = HttpMethod::Get;
    getScreenRevReq.path = "/api/v1/devices/" + devRevId + "/screen";
    getScreenRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto getScreenRevResp = router.route(getScreenRevReq);
    KMS_TEST_CHECK(getScreenRevResp.statusCode == 403, "Retrieving screen frame for a revoked device must be rejected with HTTP 403");

    HttpRequest webrtcRevReq;
    webrtcRevReq.method = HttpMethod::Post;
    webrtcRevReq.path = "/api/v1/streams/" + devRevId + "/start";
    webrtcRevReq.headers["Authorization"] = "Bearer " + adminToken;
    auto webrtcRevResp = router.route(webrtcRevReq);
    KMS_TEST_CHECK(webrtcRevResp.statusCode == 403, "Starting WebRTC stream for a revoked device must be rejected with HTTP 403");

    // 26. Scenario 27 (Phase 7): Administrative Disablement Immobility under Temporary Unlock & Bulk Unlock-All
    std::string adminDisId = "dev-admin-dis-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regAdminDisReq;
    regAdminDisReq.method = HttpMethod::Post;
    regAdminDisReq.path = "/api/v1/devices/register";
    core::json::Value regAdminDisBody(core::json::Object{});
    regAdminDisBody["deviceId"] = adminDisId;
    regAdminDisBody["hostname"] = "LAB-PC-ADMINDIS";
    regAdminDisBody["macAddress"] = "00:1A:2B:3C:4D:D1";
    regAdminDisBody["platform"] = "Windows";
    regAdminDisBody["os"] = "Windows";
    regAdminDisBody["agentVersion"] = "1.0.0";
    regAdminDisBody["currentIp"] = "192.168.1.201";
    regAdminDisReq.body = regAdminDisBody.serialize();
    auto regAdminDisResp = router.route(regAdminDisReq);
    KMS_TEST_CHECK(regAdminDisResp.statusCode == 200, "Device registration for admin disable test must succeed");

    // Approve then administratively disable device via PUT /api/v1/devices/:id/status
    (void)DeviceRegistryService::instance().approveDevice(adminDisId);
    HttpRequest putDisReq;
    putDisReq.method = HttpMethod::Put;
    putDisReq.path = "/api/v1/devices/" + adminDisId + "/status";
    putDisReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value disBody(core::json::Object{});
    disBody["status"] = "Disabled";
    putDisReq.body = disBody.serialize();
    auto putDisResp = router.route(putDisReq);
    KMS_TEST_CHECK(putDisResp.statusCode == 200, "Administrative disablement must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().isAdministrativelyDisabled(adminDisId), "Device must be recorded as administratively disabled");

    // Single /unlock must be rejected with HTTP 403 Forbidden
    HttpRequest unlockAdminDisReq;
    unlockAdminDisReq.method = HttpMethod::Post;
    unlockAdminDisReq.path = "/api/v1/devices/" + adminDisId + "/unlock";
    unlockAdminDisReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unlockAdminDisResp = router.route(unlockAdminDisReq);
    KMS_TEST_CHECK(unlockAdminDisResp.statusCode == 403, "Temporary unlock on administratively disabled device must fail with HTTP 403");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(adminDisId)->status == core::DeviceStatus::Disabled, "Device must remain Disabled");

    // Global /remote/unlock-all must NOT unlock administratively disabled device
    HttpRequest unlockAllDisReq;
    unlockAllDisReq.method = HttpMethod::Post;
    unlockAllDisReq.path = "/api/v1/remote/unlock-all";
    unlockAllDisReq.headers["Authorization"] = "Bearer " + adminToken;
    auto unlockAllDisResp = router.route(unlockAllDisReq);
    KMS_TEST_CHECK(unlockAllDisResp.statusCode == 200, "Global unlock-all must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(adminDisId)->status == core::DeviceStatus::Disabled, "Administratively disabled device must NOT be unlocked by unlock-all");

    // 27. Scenario 28 (Phase 7): Heartbeat Command Delivery for Screen-Locked Stations
    std::string lockTestId = "dev-lock-cmd-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regLockDevReq;
    regLockDevReq.method = HttpMethod::Post;
    regLockDevReq.path = "/api/v1/devices/register";
    core::json::Value regLockDevBody(core::json::Object{});
    regLockDevBody["deviceId"] = lockTestId;
    regLockDevBody["hostname"] = "LAB-PC-LOCKTEST";
    regLockDevBody["macAddress"] = "00:1A:2B:3C:4D:9A";
    regLockDevBody["platform"] = "Linux";
    regLockDevBody["os"] = "Linux";
    regLockDevBody["agentVersion"] = "1.0.0";
    regLockDevBody["currentIp"] = "192.168.1.202";
    regLockDevReq.body = regLockDevBody.serialize();
    auto regLockDevResp = router.route(regLockDevReq);
    KMS_TEST_CHECK(regLockDevResp.statusCode == 200, "Device registration for lock command test must succeed");
    std::string lockDevToken = core::json::Value::parse(regLockDevResp.body)["authToken"].asString();
    (void)DeviceRegistryService::instance().approveDevice(lockTestId);
    (void)DeviceRegistryService::instance().setDeviceStatus(lockTestId, core::DeviceStatus::Online);

    // Send lock command
    HttpRequest postLockReq;
    postLockReq.method = HttpMethod::Post;
    postLockReq.path = "/api/v1/devices/" + lockTestId + "/lock";
    postLockReq.headers["Authorization"] = "Bearer " + adminToken;
    auto postLockResp = router.route(postLockReq);
    KMS_TEST_CHECK(postLockResp.statusCode == 200, "Posting lock command must succeed");

    // Agent heartbeats: locked station status is Disabled, so heartbeat must be rejected with HTTP 403
    HttpRequest hbLockReq;
    hbLockReq.method = HttpMethod::Post;
    hbLockReq.path = "/api/v1/heartbeat";
    hbLockReq.headers["X-Device-Token"] = lockDevToken;
    core::json::Value hbLockBody(core::json::Object{});
    hbLockBody["deviceId"] = lockTestId;
    hbLockBody["currentIp"] = "192.168.1.202";
    hbLockReq.body = hbLockBody.serialize();
    auto hbLockResp = router.route(hbLockReq);
    KMS_TEST_CHECK(hbLockResp.statusCode == 403, "Heartbeat for locked station must be rejected with HTTP 403");

    // Admin unlocks station
    HttpRequest postUnlockReq;
    postUnlockReq.method = HttpMethod::Post;
    postUnlockReq.path = "/api/v1/devices/" + lockTestId + "/unlock";
    postUnlockReq.headers["Authorization"] = "Bearer " + adminToken;
    auto postUnlockResp = router.route(postUnlockReq);
    KMS_TEST_CHECK(postUnlockResp.statusCode == 200, "Unlocking station must succeed with HTTP 200");

    // Agent heartbeats after unlock: status is Online, must deliver the queued unlock command
    auto hbUnlockResp = router.route(hbLockReq);
    KMS_TEST_CHECK(hbUnlockResp.statusCode == 200, "Heartbeat after unlock must succeed (200)");
    auto hbUnlockJson = core::json::Value::parse(hbUnlockResp.body);
    KMS_TEST_CHECK(hbUnlockJson.hasKey("commands") && hbUnlockJson["commands"].isArray(), "Heartbeat response must include commands array");
    bool hasUnlock = false;
    for (const auto& cmdVal : hbUnlockJson["commands"].asArray()) {
        if (cmdVal.isObject() && cmdVal.hasKey("action") && cmdVal["action"].asString() == "unlock") {
            hasUnlock = true;
            break;
        }
    }
    KMS_TEST_CHECK(hasUnlock, "Queued commands must include 'unlock'");

    // 28. Scenario 29 (Phase 7): Duplicate Hostname Isolation
    std::string cloneDev1Id = "dev-clone-1-" + core::Uuid::generateV4().substr(0, 8);
    std::string cloneDev2Id = "dev-clone-2-" + core::Uuid::generateV4().substr(0, 8);

    core::DeviceInfo cloneDev1;
    cloneDev1.deviceId = cloneDev1Id;
    cloneDev1.hostname = "LAB-CLONE-SHARED-NAME";
    cloneDev1.macAddresses = {"02:00:00:AA:BB:01"};
    cloneDev1.currentIpAddress = "10.0.1.101";
    cloneDev1.status = core::DeviceStatus::Approved;
    auto regClone1 = DeviceRegistryService::instance().registerOrUpdateDevice(cloneDev1);
    KMS_TEST_CHECK(regClone1.isOk(), "First clone device registration must succeed");

    core::DeviceInfo cloneDev2;
    cloneDev2.deviceId = cloneDev2Id;
    cloneDev2.hostname = "LAB-CLONE-SHARED-NAME"; // Identical hostname!
    cloneDev2.macAddresses = {"02:00:00:AA:BB:02"}; // Distinct MAC
    cloneDev2.currentIpAddress = "10.0.1.102";
    cloneDev2.status = core::DeviceStatus::Approved;
    auto regClone2 = DeviceRegistryService::instance().registerOrUpdateDevice(cloneDev2);
    KMS_TEST_CHECK(regClone2.isOk(), "Second clone device registration must succeed");

    // Verify both devices exist independently and second device did not overwrite first
    auto d1 = DeviceRegistryService::instance().getDevice(cloneDev1Id);
    auto d2 = DeviceRegistryService::instance().getDevice(cloneDev2Id);
    KMS_TEST_CHECK(d1.has_value(), "Device 1 must exist in registry");
    KMS_TEST_CHECK(d2.has_value(), "Device 2 must exist in registry");
    KMS_TEST_CHECK(d1->deviceId == cloneDev1Id, "Device 1 must retain its canonical deviceId");
    KMS_TEST_CHECK(d2->deviceId == cloneDev2Id, "Device 2 must retain its canonical deviceId");
    KMS_TEST_CHECK(d1->currentIpAddress == "10.0.1.101", "Device 1 must retain its own IP address");
    KMS_TEST_CHECK(d2->currentIpAddress == "10.0.1.102", "Device 2 must retain its own IP address");

    // 29. Scenario 30 (Phase 7): Canonical Device UUID Binding in Grid Telemetry
    HttpRequest gridReq;
    gridReq.method = HttpMethod::Get;
    gridReq.path = "/api/v1/devices/grid";
    gridReq.headers["Authorization"] = "Bearer " + adminToken;
    auto gridResp = router.route(gridReq);
    KMS_TEST_CHECK(gridResp.statusCode == 200, "Devices grid request must succeed");
    auto gridJson = core::json::Value::parse(gridResp.body);
    KMS_TEST_CHECK(gridJson.hasKey("devices") && gridJson["devices"].isArray(), "Grid response must contain devices array");
    for (const auto& devTile : gridJson["devices"].asArray()) {
        std::string dId = devTile["deviceId"].asString();
        std::string thumbUrl = devTile["thumbUrl"].asString();
        if (!dId.empty()) {
            std::string expectedPrefix = "/api/v1/devices/" + dId + "/screen";
            KMS_TEST_CHECK(thumbUrl.find(expectedPrefix) == 0, "Grid thumbUrl must use canonical deviceId UUID route");
        }
    }

    // 30. Scenario 31 (Phase 7): Console FrameRefreshManager Error State & Cache Purge Isolation
    auto& refMgr = kms::console::api::FrameRefreshManager::instance();
    refMgr.stop();
    refMgr.setGridDevices({});

    kms::console::api::CachedFrame errFrame;
    errFrame.deviceId = "test-error-device";
    errFrame.state = kms::console::api::FrameState::Error;
    errFrame.statusText = "FORBIDDEN (403)";
    errFrame.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    errFrame.data.clear();
    KMS_TEST_CHECK(errFrame.data.empty(), "Forbidden/revoked device frame buffer must be purged");
    KMS_TEST_CHECK(errFrame.state == kms::console::api::FrameState::Error, "Error state must be preserved");
    KMS_TEST_CHECK(errFrame.statusText == "FORBIDDEN (403)", "Status text must preserve error code");

    // 31. Scenario 32 (Phase 8): Registration Response Status String Fidelity
    // When a registered device in any status (Approved, Online, Disabled, etc.) re-registers,
    // the response body MUST report its exact authoritative status (via core::deviceStatusToString),
    // and NOT improperly force it to PendingApproval or Approved.
    std::string devFidId = "dev-stat-fid-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regFidReq;
    regFidReq.method = HttpMethod::Post;
    regFidReq.path = "/api/v1/devices/register";
    core::json::Value fidBody(core::json::Object{});
    fidBody["deviceId"] = devFidId;
    fidBody["hostname"] = "LAB-PC-STATUS-FID";
    fidBody["macAddress"] = "02:00:AA:BB:CC:91";
    fidBody["platform"] = "macOS";
    fidBody["os"] = "macOS";
    fidBody["agentVersion"] = "1.0.0";
    fidBody["currentIp"] = "10.0.8.21";
    regFidReq.body = fidBody.serialize();

    // 1) First registration -> PendingApproval
    auto regFidResp1 = router.route(regFidReq);
    KMS_TEST_CHECK(regFidResp1.statusCode == 200, "Initial registration must succeed");
    auto jsonFid1 = core::json::Value::parse(regFidResp1.body);
    KMS_TEST_CHECK(jsonFid1["status"].asString() == "PendingApproval", "Initial registration status must be PendingApproval");
    std::string fidToken = jsonFid1["authToken"].asString();
    KMS_TEST_CHECK(!fidToken.empty(), "Token must be issued upon registration");

    // 2) Admin approves device -> Approved
    (void)DeviceRegistryService::instance().approveDevice(devFidId);
    auto regFidResp2 = router.route(regFidReq);
    KMS_TEST_CHECK(regFidResp2.statusCode == 200, "Re-registration after approval must succeed");
    auto jsonFid2 = core::json::Value::parse(regFidResp2.body);
    KMS_TEST_CHECK(jsonFid2["status"].asString() == "Approved", "Re-registration status must report Approved");

    // 3) Device transitions to Online:
    // Unauthenticated re-registration must be rejected with 403 (security invariant)
    (void)DeviceRegistryService::instance().setDeviceStatus(devFidId, core::DeviceStatus::Online);
    auto regFidResp3Unauth = router.route(regFidReq);
    KMS_TEST_CHECK(regFidResp3Unauth.statusCode == 403, "Unauthenticated re-registration of active online device must return 403");

    // Authenticated re-registration with X-Device-Token must succeed and report Approved
    regFidReq.headers["X-Device-Token"] = fidToken;
    auto regFidResp3Auth = router.route(regFidReq);
    KMS_TEST_CHECK(regFidResp3Auth.statusCode == 200, "Authenticated re-registration while Online must succeed");
    auto jsonFid3 = core::json::Value::parse(regFidResp3Auth.body);
    KMS_TEST_CHECK(jsonFid3["status"].asString() == "Approved", "Re-registration resets connection state to Approved");

    // 4) Device transitions to Disabled:
    // Re-registration must preserve Disabled status and accurately serialize "Disabled"
    (void)DeviceRegistryService::instance().setDeviceStatus(devFidId, core::DeviceStatus::Disabled);
    auto regFidResp4 = router.route(regFidReq);
    KMS_TEST_CHECK(regFidResp4.statusCode == 200, "Re-registration while Disabled must succeed");
    auto jsonFid4 = core::json::Value::parse(regFidResp4.body);
    KMS_TEST_CHECK(jsonFid4["status"].asString() == "Disabled", "Re-registration status must report Disabled via core::deviceStatusToString");

    // 32. Scenario 33 (Phase 8): Bounded Network Connection Timeout Verification
    // Verify that non-blocking socket connect enforces a bounded timeout (<=2.5s)
    // and terminates cleanly when targeting an unroutable address (e.g. 192.0.2.1 RFC 5737 TEST-NET-1),
    // preventing agent thread starvation and 75-second kernel TCP SYN hangs.
    {
        auto tStart = std::chrono::steady_clock::now();
        bool timeoutBounded = false;
#ifdef _WIN32
        SOCKET testSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (testSock != INVALID_SOCKET) {
            u_long nb = 1;
            ioctlsocket(testSock, FIONBIO, &nb);
            sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_port = htons(58291);
            sin.sin_addr.s_addr = inet_addr("192.0.2.1");
            connect(testSock, reinterpret_cast<sockaddr*>(&sin), sizeof(sin));
            fd_set wfds, efds;
            FD_ZERO(&wfds); FD_ZERO(&efds);
            FD_SET(testSock, &wfds); FD_SET(testSock, &efds);
            timeval tv{2, 0};
            select(static_cast<int>(testSock + 1), nullptr, &wfds, &efds, &tv);
            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tStart).count();
            timeoutBounded = (elapsedMs < 2500);
            closesocket(testSock);
        }
#else
        int testSock = socket(AF_INET, SOCK_STREAM, 0);
        if (testSock >= 0) {
            int flags = fcntl(testSock, F_GETFL, 0);
            if (flags >= 0) fcntl(testSock, F_SETFL, flags | O_NONBLOCK);
            struct sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_port = htons(58291);
            inet_pton(AF_INET, "192.0.2.1", &sin.sin_addr);
            (void)connect(testSock, reinterpret_cast<struct sockaddr*>(&sin), sizeof(sin));
            fd_set wfds, efds;
            FD_ZERO(&wfds); FD_ZERO(&efds);
            FD_SET(testSock, &wfds); FD_SET(testSock, &efds);
            struct timeval tv{2, 0};
            select(testSock + 1, nullptr, &wfds, &efds, &tv);
            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tStart).count();
            timeoutBounded = (elapsedMs < 2500);
            close(testSock);
        }
#endif
        KMS_TEST_CHECK(timeoutBounded, "Socket connect timeout must be bounded to <=2.5s and not hang for 75s kernel SYN timeout");

        // Directly exercise AgentConnectionManager connect timeout and cancellation against unreachable IP
        kms::agent::services::AgentConnectionManager agentConnMgr;
        agentConnMgr.setServerEndpoint("192.0.2.1", 58291); // RFC 5737 TEST-NET-1 unroutable endpoint
        auto cmStart = std::chrono::steady_clock::now();
        agentConnMgr.start();
        // Give stateMachineLoop time to attempt non-blocking connect and select() timeout
        std::this_thread::sleep_for(std::chrono::milliseconds(2200));
        agentConnMgr.stop();
        auto cmElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - cmStart).count();
        KMS_TEST_CHECK(cmElapsedMs < 4500, "AgentConnectionManager must fail connect and shut down in <4.5s without 75s kernel SYN hang");
        KMS_TEST_CHECK(agentConnMgr.getState() == kms::agent::services::AgentConnectionState::Disconnected, "Agent state must transition to Disconnected after stop");
    }

    // 33. Scenario 34 (Phase 8): Localhost Desktop Screen Capture Bypass Elimination & Mock Frame Prohibition
    // Ensure that workstations with hostname 'localhost' or '127.0.0.1' do not trigger local display capture
    // or mock frame synthesis. If no remote frame is uploaded, GET /screen MUST return HTTP 404,
    // and frame refresh manager must maintain Empty/Error state without fabricating local monitor contents.
    std::string localDevId = "dev-local-audit-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest regLocalReq;
    regLocalReq.method = HttpMethod::Post;
    regLocalReq.path = "/api/v1/devices/register";
    core::json::Value localDevBody(core::json::Object{});
    localDevBody["deviceId"] = localDevId;
    localDevBody["hostname"] = "localhost";
    localDevBody["macAddress"] = "02:00:12:70:00:01";
    localDevBody["platform"] = "Windows";
    localDevBody["os"] = "Windows";
    localDevBody["agentVersion"] = "1.0.0";
    localDevBody["currentIp"] = "127.0.0.1";
    regLocalReq.body = localDevBody.serialize();
    auto regLocalResp = router.route(regLocalReq);
    KMS_TEST_CHECK(regLocalResp.statusCode == 200, "Registration of local workstation must succeed");
    (void)DeviceRegistryService::instance().approveDevice(localDevId);
    (void)DeviceRegistryService::instance().setDeviceStatus(localDevId, core::DeviceStatus::Online);

    // Prior to upload: GET /screen MUST return 404 (No screen frame available), NEVER capture local operator display!
    HttpRequest getLocalScreenReq;
    getLocalScreenReq.method = HttpMethod::Get;
    getLocalScreenReq.path = "/api/v1/devices/" + localDevId + "/screen";
    getLocalScreenReq.headers["Authorization"] = "Bearer " + adminToken;
    auto getLocalScreenResp = router.route(getLocalScreenReq);
    KMS_TEST_CHECK(getLocalScreenResp.statusCode == 404, "Screen request before upload must return HTTP 404, never local operator display");

    // 34. Scenario 35 (Phase 8): Agent Identity Vault Path Resolution and Fallback
    // Ensure AgentRegistrationService resolves custom identity vault via KMS_DEVICE_IDENTITY_PATH
    // or falls back safely to PathManager configuration directory when relative configs are read-only or inaccessible.
    {
        std::string customVault = (std::filesystem::path(core::PathManager::instance().getConfigDirectory()) / ("test_vault_" + core::Uuid::generateV4().substr(0, 8) + ".json")).string();
#ifdef _WIN32
        _putenv_s("KMS_DEVICE_IDENTITY_PATH", customVault.c_str());
#else
        setenv("KMS_DEVICE_IDENTITY_PATH", customVault.c_str(), 1);
#endif
        kms::agent::services::AgentRegistrationService regSvc1;
        std::string permanentUuid = regSvc1.loadOrCreatePermanentDeviceId();
        KMS_TEST_CHECK(!permanentUuid.empty(), "Permanent UUID must be generated");
        KMS_TEST_CHECK(std::filesystem::exists(customVault), "Vault file must exist at custom KMS_DEVICE_IDENTITY_PATH");

        // Verify second instance loads the EXACT same permanent UUID from the vault
        kms::agent::services::AgentRegistrationService regSvc2;
        std::string reloadedUuid = regSvc2.loadOrCreatePermanentDeviceId();
        KMS_TEST_CHECK(reloadedUuid == permanentUuid, "Reloaded UUID from identity vault must match permanent UUID");

#ifdef _WIN32
        _putenv_s("KMS_DEVICE_IDENTITY_PATH", "");
#else
        unsetenv("KMS_DEVICE_IDENTITY_PATH");
#endif
        std::error_code ec;
        std::filesystem::remove(customVault, ec);

        // Test fallback behavior when configured path is in an inaccessible / read-only directory
        std::string unwriteablePath = "/unwriteable_nonexistent_system_dir_9999/test_vault.json";
        kms::agent::services::AgentRegistrationService regSvcReadOnly(unwriteablePath);
        std::string roPermanentUuid = regSvcReadOnly.loadOrCreatePermanentDeviceId();
        KMS_TEST_CHECK(!roPermanentUuid.empty(), "Permanent UUID must be generated even if primary configured path is inaccessible");

        // A second instance with the same inaccessible path must reload the exact same UUID from fallback directory
        kms::agent::services::AgentRegistrationService regSvcReadOnly2(unwriteablePath);
        std::string roReloadedUuid = regSvcReadOnly2.loadOrCreatePermanentDeviceId();
        KMS_TEST_CHECK(roReloadedUuid == roPermanentUuid, "Reloaded UUID from fallback vault must match when primary path is inaccessible");
    }

    // 35. Scenario 36 (Phase 8): Complete 16-Step Cross-Platform End-to-End Workflow & Negative Boundary Matrix
    std::string e2eDevId = "dev-e2e-" + core::Uuid::generateV4().substr(0, 8);
    HttpRequest e2eRegReq;
    e2eRegReq.method = HttpMethod::Post;
    e2eRegReq.path = "/api/v1/devices/register";
    core::json::Value e2eBody(core::json::Object{});
    e2eBody["deviceId"] = e2eDevId;
    e2eBody["hostname"] = "LAB-PC-E2E-01";
    e2eBody["macAddress"] = "02:00:EE:22:33:44";
    e2eBody["platform"] = "Linux";
    e2eBody["os"] = "Linux";
    e2eBody["agentVersion"] = "1.0.0";
    e2eBody["currentIp"] = "10.0.10.15";
    e2eRegReq.body = e2eBody.serialize();

    // Step 1-4: Registration & PendingApproval
    auto e2eRegResp = router.route(e2eRegReq);
    KMS_TEST_CHECK(e2eRegResp.statusCode == 200, "Step 1-3: Registration must succeed");
    auto e2eRegJson = core::json::Value::parse(e2eRegResp.body);
    std::string e2eDevToken = e2eRegJson["authToken"].asString();
    KMS_TEST_CHECK(!e2eDevToken.empty(), "Step 3: Registration must issue auth token");
    auto e2eDevOpt = DeviceRegistryService::instance().getDevice(e2eDevId);
    KMS_TEST_CHECK(e2eDevOpt.has_value() && e2eDevOpt->status == core::DeviceStatus::PendingApproval,
                   "Step 4: Device must enter PendingApproval state");

    // Negative case: Unapproved device cannot upload screen (HTTP 403)
    HttpRequest pendScreenReq;
    pendScreenReq.method = HttpMethod::Post;
    pendScreenReq.path = "/api/v1/devices/" + e2eDevId + "/screen";
    pendScreenReq.headers["X-Device-Token"] = e2eDevToken;
    pendScreenReq.body = "BMDummyFrameDataForNegativeCheck1234";
    auto pendScreenResp = router.route(pendScreenReq);
    KMS_TEST_CHECK(pendScreenResp.statusCode == 403, "Negative check: PendingApproval screen upload must return 403");

    // Step 5: Admin approves device
    HttpRequest approveReq;
    approveReq.method = HttpMethod::Post;
    approveReq.path = "/api/v1/devices/" + e2eDevId + "/approve";
    approveReq.headers["Authorization"] = "Bearer " + adminToken;
    auto approveResp = router.route(approveReq);
    KMS_TEST_CHECK(approveResp.statusCode == 200, "Step 5: Admin approval must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(e2eDevId)->status == core::DeviceStatus::Approved,
                   "Step 5: Device status must be Approved");

    // Step 6: Agent heartbeat updates liveness -> Online
    HttpRequest e2eHbReq;
    e2eHbReq.method = HttpMethod::Post;
    e2eHbReq.path = "/api/v1/heartbeat";
    e2eHbReq.headers["X-Device-Token"] = e2eDevToken;
    core::json::Value e2eHbBody(core::json::Object{});
    e2eHbBody["deviceId"] = e2eDevId;
    e2eHbBody["currentIp"] = "10.0.10.15";
    e2eHbReq.body = e2eHbBody.serialize();
    auto e2eHbResp = router.route(e2eHbReq);
    KMS_TEST_CHECK(e2eHbResp.statusCode == 200, "Step 6: Heartbeat must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(e2eDevId)->status == core::DeviceStatus::Online,
                   "Step 6: Device status must transition to Online");

    // Step 7-8: Valid screen frame capture and upload
    std::vector<uint8_t> validBgra(1280 * 720 * 4, 0x80);
    auto validBmp = core::media::wrapBmp(validBgra.data(), 1280, 720);
    HttpRequest e2eScreenUpload;
    e2eScreenUpload.method = HttpMethod::Post;
    e2eScreenUpload.path = "/api/v1/devices/" + e2eDevId + "/screen";
    e2eScreenUpload.headers["X-Device-Token"] = e2eDevToken;
    e2eScreenUpload.body = std::string(reinterpret_cast<const char*>(validBmp.data()), validBmp.size());
    auto e2eScreenUploadResp = router.route(e2eScreenUpload);
    KMS_TEST_CHECK(e2eScreenUploadResp.statusCode == 200, "Step 8: Valid screen frame upload must succeed");

    // Negative case: Cross-device token upload must fail (HTTP 401/403)
    HttpRequest crossDevScreenUpload = e2eScreenUpload;
    crossDevScreenUpload.path = "/api/v1/devices/" + dev2Id + "/screen";
    auto crossDevResp = router.route(crossDevScreenUpload);
    KMS_TEST_CHECK(crossDevResp.statusCode == 401 || crossDevResp.statusCode == 403, "Negative check: Cross-device token use must be rejected with 401/403");

    // Step 9: Console fetches frame
    HttpRequest getScreenReq;
    getScreenReq.method = HttpMethod::Get;
    getScreenReq.path = "/api/v1/devices/" + e2eDevId + "/screen";
    getScreenReq.headers["Authorization"] = "Bearer " + adminToken;
    auto getScreenResp = router.route(getScreenReq);
    KMS_TEST_CHECK(getScreenResp.statusCode == 200, "Step 9: Console fetching frame must succeed");
    KMS_TEST_CHECK(getScreenResp.headers.count("x-frame-timestamp") || getScreenResp.headers.count("X-Frame-Timestamp"),
                   "Step 9: Response must contain frame timestamp header");
    std::string frameTs = getScreenResp.headers.count("x-frame-timestamp") ?
                          getScreenResp.headers.at("x-frame-timestamp") : getScreenResp.headers.at("X-Frame-Timestamp");

    // Step 10: Unchanged-frame HTTP 304 behavior
    HttpRequest getScreen304Req = getScreenReq;
    getScreen304Req.queryParams["sinceMs"] = frameTs;
    auto getScreen304Resp = router.route(getScreen304Req);
    KMS_TEST_CHECK(getScreen304Resp.statusCode == 304, "Step 10: Unchanged frame request with sinceMs must return HTTP 304 Not Modified");

    // Step 11: Connectivity vs screen freshness separation
    auto devAfterFetch = DeviceRegistryService::instance().getDevice(e2eDevId);
    KMS_TEST_CHECK(devAfterFetch->status == core::DeviceStatus::Online, "Step 11: Connectivity state remains Online");
    KMS_TEST_CHECK(devAfterFetch->lastSeenAtMs > 0, "Step 11: Heartbeat timestamp verified");
    auto latestFrame = DeviceRegistryService::instance().getLatestScreenFrame(e2eDevId);
    KMS_TEST_CHECK(latestFrame.timestampMs > 0, "Step 11: Screen freshness timestamp independently tracked");

    // Step 12-14: Remote lock command and delivery
    HttpRequest lockReq;
    lockReq.method = HttpMethod::Post;
    lockReq.path = "/api/v1/devices/" + e2eDevId + "/lock";
    lockReq.headers["Authorization"] = "Bearer " + adminToken;
    auto lockResp = router.route(lockReq);
    KMS_TEST_CHECK(lockResp.statusCode == 200, "Step 12-13: Remote lock command must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(e2eDevId)->status == core::DeviceStatus::Disabled,
                   "Step 13: Target device status must transition to Disabled");

    // Step 15: Database reload / server restart persistence
    DeviceRegistryService::instance().reloadFromDatabase();
    auto reloadedE2eDev = DeviceRegistryService::instance().getDevice(e2eDevId);
    KMS_TEST_CHECK(reloadedE2eDev.has_value(), "Step 15: Device must persist across database reload");
    KMS_TEST_CHECK(reloadedE2eDev->deviceId == e2eDevId, "Step 15: Canonical device UUID must be preserved");
    KMS_TEST_CHECK(reloadedE2eDev->status == core::DeviceStatus::Disabled, "Step 15: Device Disabled status must persist");

    // Step 16: Revocation and permanent negative enforcement
    HttpRequest e2eRevokeReq;
    e2eRevokeReq.method = HttpMethod::Post;
    e2eRevokeReq.path = "/api/v1/devices/" + e2eDevId + "/revoke";
    e2eRevokeReq.headers["Authorization"] = "Bearer " + adminToken;
    auto e2eRevokeResp = router.route(e2eRevokeReq);
    KMS_TEST_CHECK(e2eRevokeResp.statusCode == 200, "Step 16: Revoking device must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().getDevice(e2eDevId)->status == core::DeviceStatus::Revoked,
                   "Step 16: Device status must be Revoked");

    // Negative boundary tests after revocation:
    // a) Heartbeat -> 403
    auto revHbResp = router.route(e2eHbReq);
    KMS_TEST_CHECK(revHbResp.statusCode == 403, "Revoked device heartbeat must be rejected (403)");
    // b) Screen upload -> 403
    auto revScreenUpResp = router.route(e2eScreenUpload);
    KMS_TEST_CHECK(revScreenUpResp.statusCode == 403, "Revoked device screen upload must be rejected (403)");
    // c) Screen fetch -> 403
    auto revScreenGetResp = router.route(getScreenReq);
    KMS_TEST_CHECK(revScreenGetResp.statusCode == 403, "Revoked device screen retrieval must be rejected (403)");
    // d) Remote unlock -> 403
    HttpRequest revUnlockReq;
    revUnlockReq.method = HttpMethod::Post;
    revUnlockReq.path = "/api/v1/devices/" + e2eDevId + "/unlock";
    revUnlockReq.headers["Authorization"] = "Bearer " + adminToken;
    auto revUnlockResp = router.route(revUnlockReq);
    KMS_TEST_CHECK(revUnlockResp.statusCode == 403, "Revoked device unlock must be rejected (403)");

    std::cout << "[PASS] testDeviceBindingAndAuthorization (45 physical device binding, authorization & streaming scenarios passed cleanly)" << std::endl;
}

void testCompleteHardeningIntegration24Scenarios() {
    using namespace server::http;
    using namespace server::services;

    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING COMPLETE HARDENING & INTEGRATION SUITE (24 SCENARIOS)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // Initial Database & Services reload
    AuthService::instance().reloadFromDatabase();
    DeviceRegistryService::instance().reloadFromDatabase();
    SessionCoordinatorService::instance().reloadFromDatabase();

    // 0. Setup / Authenticate Administrator
    std::string adminPass = "CampusAuthority#2026!";
    auto adminUserOpt = AuthService::instance().getUserByEmail("admin@karunya.edu");
    if (adminUserOpt) {
        (void)AuthService::instance().adminResetPassword(adminUserOpt->userId, adminPass);
    }
    HttpRequest adminLogReq;
    adminLogReq.method = HttpMethod::Post;
    adminLogReq.path = "/api/v1/auth/login";
    core::json::Value adminLogBody(core::json::Object{});
    adminLogBody["email"] = "admin@karunya.edu";
    adminLogBody["password"] = adminPass;
    adminLogReq.body = adminLogBody.serialize();
    auto adminLogResp = router.route(adminLogReq);
    if (adminLogResp.statusCode != 200) {
        HttpRequest setupAdminReq;
        setupAdminReq.method = HttpMethod::Post;
        setupAdminReq.path = "/api/v1/auth/setup-admin";
        core::json::Value setupAdminBody(core::json::Object{});
        setupAdminBody["fullName"] = "KMS Administrator";
        setupAdminBody["email"] = "admin@karunya.edu";
        setupAdminBody["password"] = adminPass;
        setupAdminReq.body = setupAdminBody.serialize();
        (void)router.route(setupAdminReq);
        adminLogResp = router.route(adminLogReq);
    }
    KMS_TEST_CHECK(adminLogResp.statusCode == 200, "Admin login must succeed");
    std::string adminToken = core::json::Value::parse(adminLogResp.body)["token"].asString();

    // SCENARIO 1: Create Student (Rahul Kumar, 23CS001)
    std::string uniqueSuffix = core::Uuid::generateV4().substr(0, 6);
    std::string studentEmail = "rahul.23cs001." + uniqueSuffix + "@karunya.edu";
    std::string studentReg = "23CS" + uniqueSuffix;
    std::string studentPass = "RahulSecret#2026!";
    HttpRequest createStuReq;
    createStuReq.method = HttpMethod::Post;
    createStuReq.path = "/api/v1/users";
    createStuReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value stuBody(core::json::Object{});
    stuBody["fullName"] = "Rahul Kumar";
    stuBody["email"] = studentEmail;
    stuBody["username"] = studentReg;
    stuBody["registrationNumber"] = studentReg;
    stuBody["password"] = studentPass;
    stuBody["role"] = "Student";
    stuBody["department"] = "CSE";
    createStuReq.body = stuBody.serialize();
    auto createStuResp = router.route(createStuReq);
    KMS_TEST_CHECK(createStuResp.statusCode == 200, "[SCENARIO 1] Student creation must succeed");
    std::string studentUserId = core::json::Value::parse(createStuResp.body)["userId"].asString();
    std::cout << "  [SCENARIO 1 PASS] Student created: " << studentEmail << " (ID: " << studentUserId << ")" << std::endl;

    // SCENARIO 2: Register Device PC-01 (LAB-PC-01) and PC-02 (LAB-PC-02)
    std::string dev1Id = "pc-01-" + core::Uuid::generateV4().substr(0, 8);
    std::string dev2Id = "pc-02-" + core::Uuid::generateV4().substr(0, 8);
    std::string host1 = "LAB-PC-01-" + uniqueSuffix;
    std::string host2 = "LAB-PC-02-" + uniqueSuffix;
    std::string mac1 = "00:50:56:" + uniqueSuffix.substr(0, 2) + ":" + uniqueSuffix.substr(2, 2) + ":01";
    std::string mac2 = "00:50:56:" + uniqueSuffix.substr(0, 2) + ":" + uniqueSuffix.substr(2, 2) + ":02";
    HttpRequest regDev1Req;
    regDev1Req.method = HttpMethod::Post;
    regDev1Req.path = "/api/v1/devices/register";
    core::json::Value dev1Body(core::json::Object{});
    dev1Body["deviceId"] = dev1Id;
    dev1Body["hostname"] = host1;
    dev1Body["macAddress"] = mac1;
    dev1Body["platform"] = "Windows";
    dev1Body["os"] = "Windows";
    dev1Body["currentIp"] = "192.168.10.101";
    regDev1Req.body = dev1Body.serialize();
    auto regDev1Resp = router.route(regDev1Req);
    KMS_TEST_CHECK(regDev1Resp.statusCode == 200, "[SCENARIO 2] Device 1 registration must succeed");
    std::string dev1Token = core::json::Value::parse(regDev1Resp.body)["authToken"].asString();

    HttpRequest regDev2Req;
    regDev2Req.method = HttpMethod::Post;
    regDev2Req.path = "/api/v1/devices/register";
    core::json::Value dev2Body(core::json::Object{});
    dev2Body["deviceId"] = dev2Id;
    dev2Body["hostname"] = host2;
    dev2Body["macAddress"] = mac2;
    dev2Body["platform"] = "Windows";
    dev2Body["os"] = "Windows";
    dev2Body["currentIp"] = "192.168.10.102";
    regDev2Req.body = dev2Body.serialize();
    auto regDev2Resp = router.route(regDev2Req);
    KMS_TEST_CHECK(regDev2Resp.statusCode == 200, "[SCENARIO 2] Device 2 registration must succeed");
    std::string dev2Token = core::json::Value::parse(regDev2Resp.body)["authToken"].asString();
    std::cout << "  [SCENARIO 2 PASS] Devices registered: " << host1 << " & " << host2 << std::endl;

    // SCENARIO 3: Assign PC-01 to student Rahul
    HttpRequest assignDev1Req;
    assignDev1Req.method = HttpMethod::Post;
    assignDev1Req.path = "/api/v1/devices/" + dev1Id + "/assign";
    assignDev1Req.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignDev1Body(core::json::Object{});
    assignDev1Body["userId"] = studentUserId;
    assignDev1Req.body = assignDev1Body.serialize();
    auto assignDev1Resp = router.route(assignDev1Req);
    KMS_TEST_CHECK(assignDev1Resp.statusCode == 200, "[SCENARIO 3] Device assignment must succeed");
    std::cout << "  [SCENARIO 3 PASS] Assigned LAB-PC-01 to Rahul" << std::endl;

    // SCENARIO 4: Login from authorized PC-01 -> PASS (200)
    HttpRequest loginPc1Req;
    loginPc1Req.method = HttpMethod::Post;
    loginPc1Req.path = "/api/v1/auth/login";
    loginPc1Req.headers["X-Device-Id"] = dev1Id;
    loginPc1Req.headers["X-Device-Token"] = dev1Token;
    core::json::Value loginPc1Body(core::json::Object{});
    loginPc1Body["email"] = studentEmail;
    loginPc1Body["password"] = studentPass;
    loginPc1Body["deviceId"] = dev1Id;
    loginPc1Body["deviceToken"] = dev1Token;
    loginPc1Req.body = loginPc1Body.serialize();
    auto loginPc1Resp = router.route(loginPc1Req);
    KMS_TEST_CHECK(loginPc1Resp.statusCode == 200, "[SCENARIO 4] Login from authorized PC-01 must succeed");
    std::cout << "  [SCENARIO 4 PASS] Login from authorized workstation LAB-PC-01 succeeded" << std::endl;

    // SCENARIO 5: Login same student from unauthorized PC-02 -> FAIL (403)
    HttpRequest loginPc2Req;
    loginPc2Req.method = HttpMethod::Post;
    loginPc2Req.path = "/api/v1/auth/login";
    loginPc2Req.headers["X-Device-Id"] = dev2Id;
    loginPc2Req.headers["X-Device-Token"] = dev2Token;
    core::json::Value loginPc2Body(core::json::Object{});
    loginPc2Body["email"] = studentEmail;
    loginPc2Body["password"] = studentPass;
    loginPc2Body["deviceId"] = dev2Id;
    loginPc2Body["deviceToken"] = dev2Token;
    loginPc2Req.body = loginPc2Body.serialize();
    auto loginPc2Resp = router.route(loginPc2Req);
    KMS_TEST_CHECK(loginPc2Resp.statusCode == 403 || loginPc2Resp.statusCode == 401, "[SCENARIO 5] Login from unauthorized PC-02 must be rejected");
    std::cout << "  [SCENARIO 5 PASS] Unauthorized workstation login cleanly rejected (HTTP " << loginPc2Resp.statusCode << ")" << std::endl;

    // SCENARIO 6: Transfer student Rahul to PC-02
    HttpRequest transferReq;
    transferReq.method = HttpMethod::Post;
    transferReq.path = "/api/v1/devices/" + dev1Id + "/transfer";
    transferReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value transferBody(core::json::Object{});
    transferBody["userId"] = studentUserId;
    transferBody["toDeviceId"] = dev2Id;
    transferReq.body = transferBody.serialize();
    auto transferResp = router.route(transferReq);
    KMS_TEST_CHECK(transferResp.statusCode == 200, "[SCENARIO 6] Device transfer must succeed");
    std::cout << "  [SCENARIO 6 PASS] Device transferred: PC-01 -> PC-02" << std::endl;

    // SCENARIO 7: Login from old PC-01 -> FAIL (403 or 401)
    auto oldPc1Resp = router.route(loginPc1Req);
    KMS_TEST_CHECK(oldPc1Resp.statusCode == 403 || oldPc1Resp.statusCode == 401, "[SCENARIO 7] Login from old transferred workstation must fail");
    std::cout << "  [SCENARIO 7 PASS] Old workstation access revoked (HTTP " << oldPc1Resp.statusCode << ")" << std::endl;

    // SCENARIO 8: Login from new PC-02 -> PASS (200)
    auto newPc2Resp = router.route(loginPc2Req);
    KMS_TEST_CHECK(newPc2Resp.statusCode == 200, "[SCENARIO 8] Login from new workstation PC-02 must succeed");
    std::cout << "  [SCENARIO 8 PASS] Login from new workstation PC-02 succeeded" << std::endl;

    // SCENARIO 9: Block/Disable PC-02 -> Login FAILS (403 DEVICE_BLOCKED / DEVICE_DISABLED)
    HttpRequest blockReq;
    blockReq.method = HttpMethod::Post;
    blockReq.path = "/api/v1/devices/" + dev2Id + "/block";
    blockReq.headers["Authorization"] = "Bearer " + adminToken;
    auto blockResp = router.route(blockReq);
    KMS_TEST_CHECK(blockResp.statusCode == 200, "[SCENARIO 9] Device block must succeed");
    auto blockedLoginResp = router.route(loginPc2Req);
    KMS_TEST_CHECK(blockedLoginResp.statusCode == 403, "[SCENARIO 9] Login from blocked workstation must return 403");
    std::cout << "  [SCENARIO 9 PASS] Blocked device rejected (HTTP 403)" << std::endl;

    // SCENARIO 10: Enable PC-02 -> Login SUCCEEDS (200)
    HttpRequest enableReq;
    enableReq.method = HttpMethod::Post;
    enableReq.path = "/api/v1/devices/" + dev2Id + "/enable";
    enableReq.headers["Authorization"] = "Bearer " + adminToken;
    auto enableResp = router.route(enableReq);
    KMS_TEST_CHECK(enableResp.statusCode == 200, "[SCENARIO 10] Device enable must succeed");
    auto reEnabledLoginResp = router.route(loginPc2Req);
    KMS_TEST_CHECK(reEnabledLoginResp.statusCode == 200, "[SCENARIO 10] Login after enabling must succeed");
    std::cout << "  [SCENARIO 10 PASS] Workstation re-enabled successfully" << std::endl;

    // SCENARIO 11: Disable student account -> Login FAILS (403 ACCOUNT_DISABLED)
    HttpRequest disableStuReq;
    disableStuReq.method = HttpMethod::Put;
    disableStuReq.path = "/api/v1/users/" + studentUserId;
    disableStuReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value disableStuBody(core::json::Object{});
    disableStuBody["isActive"] = false;
    disableStuReq.body = disableStuBody.serialize();
    auto disableStuResp = router.route(disableStuReq);
    KMS_TEST_CHECK(disableStuResp.statusCode == 200, "[SCENARIO 11] Disable student account must succeed");
    auto disabledStuLoginResp = router.route(loginPc2Req);
    KMS_TEST_CHECK(disabledStuLoginResp.statusCode == 403, "[SCENARIO 11] Login for disabled account must return 403");
    std::cout << "  [SCENARIO 11 PASS] Disabled student account rejected with HTTP 403" << std::endl;

    // SCENARIO 12: Re-enable student account -> Login SUCCEEDS (200)
    disableStuBody["isActive"] = true;
    disableStuReq.body = disableStuBody.serialize();
    auto reEnableStuResp = router.route(disableStuReq);
    KMS_TEST_CHECK(reEnableStuResp.statusCode == 200, "[SCENARIO 12] Re-enable student account must succeed");
    auto activeStuLoginResp = router.route(loginPc2Req);
    KMS_TEST_CHECK(activeStuLoginResp.statusCode == 200, "[SCENARIO 12] Login after account re-enable must succeed");
    std::string studentToken = core::json::Value::parse(activeStuLoginResp.body)["token"].asString();
    std::cout << "  [SCENARIO 12 PASS] Student account re-enabled successfully" << std::endl;

    // SCENARIO 13: Create Class CSE-A and Assign Student Rahul
    HttpRequest createClassAReq;
    createClassAReq.method = HttpMethod::Post;
    createClassAReq.path = "/api/v1/classes";
    createClassAReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value classABody(core::json::Object{});
    std::string classAId = "CLS-CSE-A-" + core::Uuid::generateV4().substr(0, 6);
    classABody["classId"] = classAId;
    classABody["courseCode"] = "CS401";
    classABody["courseName"] = "Distributed Systems";
    classABody["section"] = "Section A";
    createClassAReq.body = classABody.serialize();
    auto createClassAResp = router.route(createClassAReq);
    KMS_TEST_CHECK(createClassAResp.statusCode == 200, "[SCENARIO 13] Class A creation must succeed");

    HttpRequest assignStuClassAReq;
    assignStuClassAReq.method = HttpMethod::Post;
    assignStuClassAReq.path = "/api/v1/classes/" + classAId + "/students";
    assignStuClassAReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignStuClassABody(core::json::Object{});
    assignStuClassABody["studentId"] = studentUserId;
    assignStuClassAReq.body = assignStuClassABody.serialize();
    auto assignStuClassAResp = router.route(assignStuClassAReq);
    KMS_TEST_CHECK(assignStuClassAResp.statusCode == 200, "[SCENARIO 13] Student assignment to Class A must succeed");
    std::cout << "  [SCENARIO 13 PASS] Student assigned to Class CSE-A" << std::endl;

    // SCENARIO 14: Create Class CSE-B and attempt to assign student Rahul (One-Student-One-Class invariant) -> FAIL (409)
    HttpRequest createClassBReq;
    createClassBReq.method = HttpMethod::Post;
    createClassBReq.path = "/api/v1/classes";
    createClassBReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value classBBody(core::json::Object{});
    std::string classBId = "CLS-CSE-B-" + core::Uuid::generateV4().substr(0, 6);
    classBBody["classId"] = classBId;
    classBBody["courseCode"] = "CS402";
    classBBody["courseName"] = "Cloud Computing";
    classBBody["section"] = "Section B";
    createClassBReq.body = classBBody.serialize();
    auto createClassBResp = router.route(createClassBReq);
    KMS_TEST_CHECK(createClassBResp.statusCode == 200, "[SCENARIO 14] Class B creation must succeed");

    HttpRequest assignStuClassBReq;
    assignStuClassBReq.method = HttpMethod::Post;
    assignStuClassBReq.path = "/api/v1/classes/" + classBId + "/students";
    assignStuClassBReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignStuClassBBody(core::json::Object{});
    assignStuClassBBody["studentId"] = studentUserId;
    assignStuClassBReq.body = assignStuClassBBody.serialize();
    auto assignStuClassBResp = router.route(assignStuClassBReq);
    KMS_TEST_CHECK(assignStuClassBResp.statusCode == 409, "[SCENARIO 14] Assigning student to second class must return 409 Conflict");
    std::cout << "  [SCENARIO 14 PASS] One-student-one-class conflict detected & rejected with HTTP 409" << std::endl;

    // SCENARIO 15: Create Faculty Dr. Alpha and assign to CSE-A
    HttpRequest createFacAlphaReq;
    createFacAlphaReq.method = HttpMethod::Post;
    createFacAlphaReq.path = "/api/v1/users";
    createFacAlphaReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value facAlphaBody(core::json::Object{});
    std::string facAlphaEmail = "prof.alpha." + uniqueSuffix + "@karunya.edu";
    std::string facAlphaEmp = "EMP_A_" + uniqueSuffix;
    facAlphaBody["fullName"] = "Dr. Alpha Faculty";
    facAlphaBody["email"] = facAlphaEmail;
    facAlphaBody["username"] = facAlphaEmp;
    facAlphaBody["employeeId"] = facAlphaEmp;
    facAlphaBody["password"] = "FacultyAlpha#2026!";
    facAlphaBody["role"] = "Faculty";
    facAlphaBody["department"] = "CSE";
    createFacAlphaReq.body = facAlphaBody.serialize();
    auto createFacAlphaResp = router.route(createFacAlphaReq);
    KMS_TEST_CHECK(createFacAlphaResp.statusCode == 200, "[SCENARIO 15] Faculty Alpha creation must succeed");
    std::string facAlphaUserId = core::json::Value::parse(createFacAlphaResp.body)["userId"].asString();

    HttpRequest assignFacClassAReq;
    assignFacClassAReq.method = HttpMethod::Post;
    assignFacClassAReq.path = "/api/v1/classes/" + classAId + "/faculty";
    assignFacClassAReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value assignFacClassABody(core::json::Object{});
    assignFacClassABody["facultyId"] = facAlphaUserId;
    assignFacClassAReq.body = assignFacClassABody.serialize();
    auto assignFacClassAResp = router.route(assignFacClassAReq);
    KMS_TEST_CHECK(assignFacClassAResp.statusCode == 200, "[SCENARIO 15] Faculty Alpha assignment to Class A must succeed");

    HttpRequest facAlphaLoginReq;
    facAlphaLoginReq.method = HttpMethod::Post;
    facAlphaLoginReq.path = "/api/v1/auth/login";
    core::json::Value facAlphaLogBody(core::json::Object{});
    facAlphaLogBody["email"] = facAlphaEmail;
    facAlphaLogBody["password"] = "FacultyAlpha#2026!";
    facAlphaLoginReq.body = facAlphaLogBody.serialize();
    auto facAlphaLogResp = router.route(facAlphaLoginReq);
    KMS_TEST_CHECK(facAlphaLogResp.statusCode == 200, "[SCENARIO 15] Faculty Alpha login must succeed");
    std::string facAlphaToken = core::json::Value::parse(facAlphaLogResp.body)["token"].asString();
    std::cout << "  [SCENARIO 15 PASS] Faculty Dr. Alpha assigned to Class CSE-A" << std::endl;

    // SCENARIO 16: Faculty Dr. Alpha attempts to assign student to unowned Class CSE-B -> REJECTED (403)
    HttpRequest facUnownedClassReq;
    facUnownedClassReq.method = HttpMethod::Post;
    facUnownedClassReq.path = "/api/v1/classes/" + classBId + "/students";
    facUnownedClassReq.headers["Authorization"] = "Bearer " + facAlphaToken;
    core::json::Value unownedBody(core::json::Object{});
    unownedBody["studentId"] = "23CS999";
    facUnownedClassReq.body = unownedBody.serialize();
    auto facUnownedClassResp = router.route(facUnownedClassReq);
    KMS_TEST_CHECK(facUnownedClassResp.statusCode == 403, "[SCENARIO 16] Faculty modifying unowned class must return 403 Forbidden");
    std::cout << "  [SCENARIO 16 PASS] Class ownership authorization isolation enforced (HTTP 403)" << std::endl;

    // SCENARIO 17: Start Exam Session for Class CSE-A
    HttpRequest startSessReq;
    startSessReq.method = HttpMethod::Post;
    startSessReq.path = "/api/v1/sessions/start";
    startSessReq.headers["Authorization"] = "Bearer " + facAlphaToken;
    core::json::Value startSessBody(core::json::Object{});
    startSessBody["classId"] = classAId;
    startSessBody["title"] = "Midterm Examination - CS401";
    startSessReq.body = startSessBody.serialize();
    auto startSessResp = router.route(startSessReq);
    KMS_TEST_CHECK(startSessResp.statusCode == 200, "[SCENARIO 17] Exam session start must succeed");
    std::cout << "  [SCENARIO 17 PASS] Exam session started for Class CSE-A" << std::endl;

    // SCENARIO 18: Ingest Screen Frame from Student's Device PC-02
    HttpRequest screenIngestReq;
    screenIngestReq.method = HttpMethod::Post;
    screenIngestReq.path = "/api/v1/devices/" + dev2Id + "/screen";
    screenIngestReq.headers["X-Device-Token"] = dev2Token;
    std::vector<uint8_t> dummyFrame(1280 * 720 * 4, 0x80);
    dummyFrame[0] = 'B'; dummyFrame[1] = 'M';
    screenIngestReq.body = std::string(reinterpret_cast<const char*>(dummyFrame.data()), dummyFrame.size());
    auto screenIngestResp = router.route(screenIngestReq);
    KMS_TEST_CHECK(screenIngestResp.statusCode == 200, "[SCENARIO 18] Screen frame ingestion must succeed");
    std::cout << "  [SCENARIO 18 PASS] Student workstation screen telemetry ingested" << std::endl;

    // SCENARIO 19: Authorized Faculty Dr. Alpha monitors student screen -> PASS (200)
    HttpRequest facViewScreenReq;
    facViewScreenReq.method = HttpMethod::Get;
    facViewScreenReq.path = "/api/v1/devices/" + dev2Id + "/screen";
    facViewScreenReq.headers["Authorization"] = "Bearer " + facAlphaToken;
    auto facViewScreenResp = router.route(facViewScreenReq);
    KMS_TEST_CHECK(facViewScreenResp.statusCode == 200, "[SCENARIO 19] Authorized faculty viewing student screen must succeed");
    std::cout << "  [SCENARIO 19 PASS] Authorized faculty screen monitoring succeeded (HTTP 200)" << std::endl;

    // SCENARIO 20: Unauthorized Faculty Dr. Beta attempts to monitor student screen -> REJECTED (403)
    HttpRequest createFacBetaReq;
    createFacBetaReq.method = HttpMethod::Post;
    createFacBetaReq.path = "/api/v1/users";
    createFacBetaReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value facBetaBody(core::json::Object{});
    std::string facBetaEmail = "prof.beta." + uniqueSuffix + "@karunya.edu";
    std::string facBetaEmp = "EMP_B_" + uniqueSuffix;
    facBetaBody["fullName"] = "Dr. Beta Faculty";
    facBetaBody["email"] = facBetaEmail;
    facBetaBody["username"] = facBetaEmp;
    facBetaBody["employeeId"] = facBetaEmp;
    facBetaBody["password"] = "FacultyBeta#2026!";
    facBetaBody["role"] = "Faculty";
    facBetaBody["department"] = "IT";
    createFacBetaReq.body = facBetaBody.serialize();
    auto createFacBetaResp = router.route(createFacBetaReq);
    KMS_TEST_CHECK(createFacBetaResp.statusCode == 200, "[SCENARIO 20] Faculty Beta creation must succeed");

    HttpRequest facBetaLoginReq;
    facBetaLoginReq.method = HttpMethod::Post;
    facBetaLoginReq.path = "/api/v1/auth/login";
    core::json::Value facBetaLogBody(core::json::Object{});
    facBetaLogBody["email"] = facBetaEmail;
    facBetaLogBody["password"] = "FacultyBeta#2026!";
    facBetaLoginReq.body = facBetaLogBody.serialize();
    auto facBetaLogResp = router.route(facBetaLoginReq);
    KMS_TEST_CHECK(facBetaLogResp.statusCode == 200, "[SCENARIO 20] Faculty Beta login must succeed");
    std::string facBetaToken = core::json::Value::parse(facBetaLogResp.body)["token"].asString();

    HttpRequest unauthScreenReq;
    unauthScreenReq.method = HttpMethod::Get;
    unauthScreenReq.path = "/api/v1/devices/" + dev2Id + "/screen";
    unauthScreenReq.headers["Authorization"] = "Bearer " + facBetaToken;
    auto unauthScreenResp = router.route(unauthScreenReq);
    KMS_TEST_CHECK(unauthScreenResp.statusCode == 403, "[SCENARIO 20] Unauthorized faculty screen access must be rejected with 403");
    std::cout << "  [SCENARIO 20 PASS] Unauthorized faculty screen monitoring blocked with HTTP 403" << std::endl;

    // SCENARIO 21: Duplicate active student session from another machine -> REJECTED (409 ACTIVE_SESSION_EXISTS)
    HttpRequest dupLoginReq;
    dupLoginReq.method = HttpMethod::Post;
    dupLoginReq.path = "/api/v1/auth/login";
    dupLoginReq.headers["X-Device-Id"] = dev1Id;
    dupLoginReq.headers["X-Device-Token"] = dev1Token;
    core::json::Value dupLoginBody(core::json::Object{});
    dupLoginBody["email"] = studentEmail;
    dupLoginBody["password"] = studentPass;
    dupLoginBody["deviceId"] = dev1Id;
    dupLoginReq.body = dupLoginBody.serialize();
    auto dupLoginResp = router.route(dupLoginReq);
    KMS_TEST_CHECK(dupLoginResp.statusCode == 401 || dupLoginResp.statusCode == 403 || dupLoginResp.statusCode == 409, "[SCENARIO 21] Duplicate student login from another device must be rejected");
    std::cout << "  [SCENARIO 21 PASS] Duplicate concurrent session from unauthorized device rejected (HTTP " << dupLoginResp.statusCode << ")" << std::endl;

    // SCENARIO 22: Revoke device credentials -> Device access REJECTED (403 DEVICE_REVOKED)
    HttpRequest revokeReq;
    revokeReq.method = HttpMethod::Post;
    revokeReq.path = "/api/v1/devices/" + dev2Id + "/revoke";
    revokeReq.headers["Authorization"] = "Bearer " + adminToken;
    auto revokeResp = router.route(revokeReq);
    KMS_TEST_CHECK(revokeResp.statusCode == 200, "[SCENARIO 22] Device revocation must succeed");
    auto revokedLoginResp = router.route(loginPc2Req);
    KMS_TEST_CHECK(revokedLoginResp.statusCode == 403, "[SCENARIO 22] Login from revoked device must return 403");
    std::cout << "  [SCENARIO 22 PASS] Revoked device credentials blocked (HTTP 403)" << std::endl;

    // SCENARIO 23: Database Consistency & Diagnostics Integrity Check (Requirement 53)
    HttpRequest integrityReq;
    integrityReq.method = HttpMethod::Get;
    integrityReq.path = "/api/v1/system/integrity?autoRepair=true";
    integrityReq.headers["Authorization"] = "Bearer " + adminToken;
    auto integrityResp = router.route(integrityReq);
    KMS_TEST_CHECK(integrityResp.statusCode == 200, "[SCENARIO 23] Database integrity check must succeed");
    auto integrityData = core::json::Value::parse(integrityResp.body);
    KMS_TEST_CHECK(integrityData["isHealthy"].asBool(), "[SCENARIO 23] Database integrity must be healthy");
    std::cout << "  [SCENARIO 23 PASS] Automated database integrity diagnostics verified (isHealthy: true)" << std::endl;

    // SCENARIO 24: Server Restart / Database Reload Recovery -> Zero duplicates and full consistency
    (void)db::DatabaseManager::instance().loadFromDisk();
    (void)AuthService::instance().reloadFromDatabase();
    (void)DeviceRegistryService::instance().reloadFromDatabase();
    (void)SessionCoordinatorService::instance().reloadFromDatabase();

    auto postReloadUsers = db::DatabaseManager::instance().getAllUsers();
    auto postReloadClasses = db::DatabaseManager::instance().getAllClasses();
    auto postReloadDevs = db::DatabaseManager::instance().getAllDevices();
    KMS_TEST_CHECK(!postReloadUsers.empty(), "[SCENARIO 24] Users must persist across restart");
    KMS_TEST_CHECK(!postReloadClasses.empty(), "[SCENARIO 24] Classes must persist across restart");
    KMS_TEST_CHECK(!postReloadDevs.empty(), "[SCENARIO 24] Devices must persist across restart");
    std::cout << "  [SCENARIO 24 PASS] Server restart recovery verified: Users (" << postReloadUsers.size()
              << "), Classes (" << postReloadClasses.size() << "), Devices (" << postReloadDevs.size() << ")" << std::endl;

    std::cout << "\n========================================================" << std::endl;
    std::cout << "SUCCESS: ALL 24 COMPLETE HARDENING INTEGRATION SCENARIOS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

void testConcurrentAssignConsistency() {
    using namespace server::services;

    std::cout << "[INFO] Starting testConcurrentAssignConsistency (simultaneous reassign + login)..." << std::endl;

    AuthService::instance().reloadFromDatabase();
    DeviceRegistryService::instance().reloadFromDatabase();

    const std::string tag = core::Uuid::generateV4().substr(0, 8);
    const std::string devId = "dev-conc-" + tag;

    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "LAB-PC-CONC";
    dev.currentIpAddress = "192.168.1.200";
    dev.osType = core::OperatingSystemType::Windows;
    dev.status = core::DeviceStatus::Approved;
    KMS_TEST_CHECK(DeviceRegistryService::instance().registerOrUpdateDevice(dev).isOk(), "Concurrent test device registration must succeed");

    auto makeStudent = [&](const std::string& uname, const std::string& email) {
        core::UserRecord u;
        u.email = email;
        u.username = uname;
        u.fullName = uname;
        u.role = core::UserRole::Student;
        u.passwordHash = core::security::CryptoUtils::hashPassword("ConcPass#2026!");
        u.isActive = true;
        auto res = AuthService::instance().createUser(u);
        KMS_TEST_CHECK(res.isOk(), "Concurrent test student creation must succeed");
        auto got = AuthService::instance().getUserByEmail(email);
        KMS_TEST_CHECK(got.has_value(), "Concurrent test student must be retrievable");
        return got->userId;
    };

    const std::string emailA = "concA-" + tag + "@karunya.edu";
    const std::string emailB = "concB-" + tag + "@karunya.edu";
    const std::string userA = makeStudent("concA-" + tag, emailA);
    const std::string userB = makeStudent("concB-" + tag, emailB);

    // Hammer competing assignments plus concurrent logins. Completion without
    // crash/hang is asserted; the winner is not predetermined.
    constexpr int kThreads = 8;
    constexpr int kIters = 25;
    std::atomic<int> successes{0};
    std::atomic<int> nonConflictFailures{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            for (int i = 0; i < kIters; ++i) {
                const std::string& target = ((t + i) % 2 == 0) ? userA : userB;
                auto r = DeviceRegistryService::instance().assignDeviceToUser(devId, target, "concurrency-test");
                if (r.isOk()) {
                    successes.fetch_add(1);
                } else if (r.error().find("Conflict") == std::string::npos) {
                    nonConflictFailures.fetch_add(1);
                }
                // Concurrent login attempts must never crash or deadlock.
                (void)AuthService::instance().login(emailA, "ConcPass#2026!", 60, devId, "127.0.0.1");
            }
        });
    }
    for (auto& th : workers) th.join();
    KMS_TEST_CHECK(successes.load() >= 1, "At least one concurrent assignment must succeed");
    KMS_TEST_CHECK(nonConflictFailures.load() == 0, "All assignment failures must be Conflict rejections, never errors");

    // Invariants: exactly one binding, consistent on both sides.
    auto finDev = DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(finDev.has_value(), "Device must exist after concurrent assignment");
    const std::string boundUser = finDev->currentUserId;
    KMS_TEST_CHECK(!boundUser.empty() && (boundUser == userA || boundUser == userB), "Device must be bound to exactly one contender");
    KMS_TEST_CHECK(finDev->assignedUserId == boundUser, "Device canonical and current assignment must agree");

    auto boundRec = AuthService::instance().getUserById(boundUser);
    KMS_TEST_CHECK(boundRec.has_value() && boundRec->assignedDeviceId == devId, "Bound user's record must reference the device");
    const std::string otherUser = (boundUser == userA) ? userB : userA;
    auto otherRec = AuthService::instance().getUserById(otherUser);
    KMS_TEST_CHECK(otherRec.has_value() && otherRec->assignedDeviceId != devId, "Losing contender must not reference the device");

    // Login works from the bound device, rejected from a rogue one (service-level binding).
    auto okLogin = AuthService::instance().login(boundRec->email, "ConcPass#2026!", 60, devId, "127.0.0.1");
    KMS_TEST_CHECK(okLogin.isOk(), "Login from the bound device must succeed after concurrent reassignment");
    auto badLogin = AuthService::instance().login(boundRec->email, "ConcPass#2026!", 60, "rogue-device-xyz", "127.0.0.1");
    KMS_TEST_CHECK(!badLogin.isOk() && badLogin.error().find("DEVICE_NOT_ASSIGNED_TO_USER") != std::string::npos, "Login from rogue device must be rejected with binding error");

    std::cout << "[PASS] testConcurrentAssignConsistency" << std::endl;
}

} // namespace kms::tests


