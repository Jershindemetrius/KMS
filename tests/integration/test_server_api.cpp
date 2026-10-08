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
#include "core/common/Uuid.hpp"
#include "core/common/PathManager.hpp"
#include <iostream>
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

    // 3. Authenticate both clients using the configured admin password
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

    // 1. Setup Admin, Faculty 1, Faculty 2, Class 1, and Student 1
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

    std::cout << "[PASS] testWebRtcSignalingAndStreamAuthorization (WebRTC SDP/ICE exchange & class-isolated authorization)" << std::endl;
}

} // namespace kms::tests

