#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/StaticFileHandler.hpp"
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "apps/kms-server/services/MasterDiscoveryBroadcaster.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/PathManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include <iostream>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {

void testServerStartupConfigurationWiring() {
    using namespace server::config;
    using namespace server::services;
    using namespace server;

    // Clean any authority locks from previous runs
    std::error_code cleanEc;
    std::filesystem::path dbPath = core::PathManager::instance().getDatabaseFilePath();
    std::filesystem::remove_all(dbPath.parent_path() / "kms-server.authority.lock", cleanEc);

    ServerConfig cfg;
    cfg.network.httpPort = 19185;
    cfg.network.discoveryPort = 19186;
    cfg.network.syncToken = "real-env-sync-token-2026";

    ServerApplication app;
    bool started = app.start(&cfg, false);
    KMS_TEST_CHECK(started, "ServerApplication::start must succeed");
    KMS_TEST_CHECK(app.isRunning(), "ServerApplication must be running");
    KMS_TEST_CHECK(PeerSyncService::instance().getSyncToken() == "real-env-sync-token-2026", "PeerSyncService syncToken must be configured by ServerApplication");
    KMS_TEST_CHECK(PeerSyncService::instance().isRunning(), "PeerSyncService must be running after ServerApplication startup");
    KMS_TEST_CHECK(MasterDiscoveryBroadcaster::instance().isRunning(), "MasterDiscoveryBroadcaster must be running after ServerApplication startup");

    app.shutdown();
    KMS_TEST_CHECK(!app.isRunning(), "ServerApplication must stop after shutdown");
    KMS_TEST_CHECK(!PeerSyncService::instance().isRunning(), "PeerSyncService must be stopped after shutdown");
    KMS_TEST_CHECK(!MasterDiscoveryBroadcaster::instance().isRunning(), "MasterDiscoveryBroadcaster must be stopped after shutdown");

    std::cout << "[PASS] testServerStartupConfigurationWiring (ServerConfig -> ServerApplication -> PeerSync & Discovery)" << std::endl;
}

void testHttpRouterAndApi() {
    using namespace server::http;
    using namespace server::services;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // 1. Test Health Endpoint
    HttpRequest healthReq;
    healthReq.method = HttpMethod::Get;
    healthReq.path = "/api/v1/health";
    auto healthResp = router.route(healthReq);
    KMS_TEST_CHECK(healthResp.statusCode == 200, "Health endpoint status must be 200");
    auto healthJson = core::json::Value::parse(healthResp.body);
    KMS_TEST_CHECK(healthJson["status"].asString() == "healthy", "Health status must be healthy");
    KMS_TEST_CHECK(healthJson["app"].asString() == "KMS", "App name must be KMS");

    // 2. Test Admin Login Endpoint
    HttpRequest loginReq;
    loginReq.method = HttpMethod::Post;
    loginReq.path = "/api/v1/auth/login";
    core::json::Value loginBody(core::json::Object{});
    loginBody["email"] = "admin@karunya.edu";
    loginBody["password"] = "admin123";
    loginReq.body = loginBody.serialize();

    auto loginResp = router.route(loginReq);
    KMS_TEST_CHECK(loginResp.statusCode == 200, "Admin login status must be 200");
    auto loginJson = core::json::Value::parse(loginResp.body);
    std::string token = loginJson["token"].asString();
    KMS_TEST_CHECK(!token.empty(), "Admin session token must not be empty");
    KMS_TEST_CHECK(loginJson["role"].asString() == "Admin", "Admin login role must be Admin");

    // 3. Test Device Registration & Approval
    core::DeviceInfo dev;
    dev.deviceId = core::Uuid::generateV4();
    dev.hostname = "LAB-PC-TEST-01";
    dev.currentIpAddress = "192.168.10.105";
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

    // 3b. Test Agent Token Authentication & BMP Screen Ingestion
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
    KMS_TEST_CHECK(!deviceAuthToken.empty(), "Device authToken must be generated and returned");

    // Invalid Token Heartbeat (must be rejected with 401)
    HttpRequest badHbReq;
    badHbReq.method = HttpMethod::Post;
    badHbReq.path = "/api/v1/devices/heartbeat";
    core::json::Value hbBody(core::json::Object{});
    hbBody["deviceId"] = dev.deviceId;
    badHbReq.body = hbBody.serialize();
    badHbReq.headers["X-Device-Token"] = "invalid-token-12345";
    auto badHbResp = router.route(badHbReq);
    KMS_TEST_CHECK(badHbResp.statusCode == 401, "Heartbeat with invalid token must return 401");

    // Valid Token Heartbeat (must succeed with 200)
    HttpRequest goodHbReq;
    goodHbReq.method = HttpMethod::Post;
    goodHbReq.path = "/api/v1/devices/heartbeat";
    goodHbReq.body = hbBody.serialize();
    goodHbReq.headers["X-Device-Token"] = deviceAuthToken;
    auto goodHbResp = router.route(goodHbReq);
    KMS_TEST_CHECK(goodHbResp.statusCode == 200, "Heartbeat with valid token must return 200");

    // Ingest Screen Frame with Token
    HttpRequest screenUploadReq;
    screenUploadReq.method = HttpMethod::Post;
    screenUploadReq.path = "/api/v1/devices/" + dev.deviceId + "/screen";
    screenUploadReq.queryParams["id"] = dev.deviceId;
    screenUploadReq.headers["X-Device-Token"] = deviceAuthToken;
    std::vector<uint8_t> mockBgra(1280 * 720 * 4, 128);
    screenUploadReq.body = std::string(reinterpret_cast<const char*>(mockBgra.data()), mockBgra.size());
    auto screenUploadResp = router.route(screenUploadReq);
    KMS_TEST_CHECK(screenUploadResp.statusCode == 200, "Screen upload with valid token must return 200");

    // Fetch Screen Frame (Returns image/bmp with 54-byte BMP header for browser/GUI rendering)
    HttpRequest screenFetchReq;
    screenFetchReq.method = HttpMethod::Get;
    screenFetchReq.path = "/api/v1/devices/" + dev.deviceId + "/screen";
    screenFetchReq.queryParams["id"] = dev.deviceId;
    auto screenFetchResp = router.route(screenFetchReq);
    KMS_TEST_CHECK(screenFetchResp.statusCode == 200, "Screen fetch must return 200");
    KMS_TEST_CHECK(screenFetchResp.headers["Content-Type"] == "image/bmp", "Screen content type must be image/bmp");
    KMS_TEST_CHECK(screenFetchResp.body.size() == 54 + (1280 * 720 * 4), "BMP body must include 54-byte header");
    KMS_TEST_CHECK(screenFetchResp.body[0] == 'B' && screenFetchResp.body[1] == 'M', "BMP magic bytes 'BM'");

    // 4. Test Class Creation & List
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
    KMS_TEST_CHECK(classResp.statusCode == 200, "Class list status must be 200");
    auto classJson = core::json::Value::parse(classResp.body);
    KMS_TEST_CHECK(classJson["classes"].asArray().size() >= 1, "Class list size must be >= 1");

    // 5. Test Static File MIME Types
    KMS_TEST_CHECK(StaticFileHandler::getMimeType("index.html") == "text/html; charset=utf-8", "MIME type index.html");
    KMS_TEST_CHECK(StaticFileHandler::getMimeType("style.css") == "text/css; charset=utf-8", "MIME type style.css");
    KMS_TEST_CHECK(StaticFileHandler::getMimeType("bundle.js") == "application/javascript; charset=utf-8", "MIME type bundle.js");
    KMS_TEST_CHECK(StaticFileHandler::getMimeType("icon.svg") == "image/svg+xml", "MIME type icon.svg");

    // 6. Phase 1A End-to-End User CRUD & Auth Integration Tests
    // -------------------------------------------------------------------------
    // Scenario 1: Admin Creates Faculty User (POST /api/v1/users)
    HttpRequest createFacultyReq;
    createFacultyReq.method = HttpMethod::Post;
    createFacultyReq.path = "/api/v1/users";
    createFacultyReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value newFacultyObj(core::json::Object{});
    newFacultyObj["fullName"] = "Test Faculty";
    newFacultyObj["email"] = "testfaculty@karunya.edu";
    newFacultyObj["role"] = "Faculty";
    newFacultyObj["department"] = "Computer Science & Engineering";
    newFacultyObj["initialPassword"] = "faculty123";
    createFacultyReq.body = newFacultyObj.serialize();

    auto createFacultyResp = router.route(createFacultyReq);
    KMS_TEST_CHECK(createFacultyResp.statusCode == 200, "Faculty creation HTTP status must be 200");
    auto createFacultyJson = core::json::Value::parse(createFacultyResp.body);
    KMS_TEST_CHECK(createFacultyJson["success"].asBool() == true, "Faculty creation success flag");
    std::string facultyUserId = createFacultyJson["userId"].asString();
    KMS_TEST_CHECK(!facultyUserId.empty(), "Faculty userId must not be empty");

    // Scenario 2: Admin Creates Student User (POST /api/v1/users)
    HttpRequest createStudentReq;
    createStudentReq.method = HttpMethod::Post;
    createStudentReq.path = "/api/v1/users";
    createStudentReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value newStudentObj(core::json::Object{});
    newStudentObj["fullName"] = "Test Student";
    newStudentObj["email"] = "teststudent@karunya.edu";
    newStudentObj["registrationNumber"] = "TEST001";
    newStudentObj["role"] = "Student";
    newStudentObj["department"] = "Computer Science & Engineering";
    newStudentObj["initialPassword"] = "student123";
    createStudentReq.body = newStudentObj.serialize();

    auto createStudentResp = router.route(createStudentReq);
    KMS_TEST_CHECK(createStudentResp.statusCode == 200, "Student creation HTTP status must be 200");
    auto createStudentJson = core::json::Value::parse(createStudentResp.body);
    KMS_TEST_CHECK(createStudentJson["success"].asBool() == true, "Student creation success flag");
    std::string studentUserId = createStudentJson["userId"].asString();
    KMS_TEST_CHECK(!studentUserId.empty(), "Student userId must not be empty");

    // Scenario 3: GET /api/v1/users Returns Both Created Users
    HttpRequest listUsersReq;
    listUsersReq.method = HttpMethod::Get;
    listUsersReq.path = "/api/v1/users";
    listUsersReq.headers["Authorization"] = "Bearer " + token;
    auto listUsersResp = router.route(listUsersReq);
    KMS_TEST_CHECK(listUsersResp.statusCode == 200, "List users status must be 200");
    auto listUsersJson = core::json::Value::parse(listUsersResp.body);
    bool foundFaculty = false;
    bool foundStudent = false;
    for (const auto& u : listUsersJson["users"].asArray()) {
        if (u["email"].asString() == "testfaculty@karunya.edu") {
            foundFaculty = true;
            KMS_TEST_CHECK(u["fullName"].asString() == "Test Faculty", "Faculty fullName match");
            KMS_TEST_CHECK(u["role"].asString() == "Faculty", "Faculty role match");
        } else if (u["email"].asString() == "teststudent@karunya.edu") {
            foundStudent = true;
            KMS_TEST_CHECK(u["fullName"].asString() == "Test Student", "Student fullName match");
            KMS_TEST_CHECK(u["registrationNumber"].asString() == "TEST001", "Student regNo match");
            KMS_TEST_CHECK(u["role"].asString() == "Student", "Student role match");
        }
    }
    KMS_TEST_CHECK(foundFaculty, "Faculty user found in list");
    KMS_TEST_CHECK(foundStudent, "Student user found in list");

    // Scenario 4: User Persistence After Database Disk Save & Reload
    KMS_TEST_CHECK(db::DatabaseManager::instance().saveToDisk().isOk(), "Database saveToDisk");
    KMS_TEST_CHECK(db::DatabaseManager::instance().loadFromDisk().isOk(), "Database loadFromDisk");
    auto persistedFaculty = db::DatabaseManager::instance().getUserById(facultyUserId);
    KMS_TEST_CHECK(persistedFaculty.has_value(), "Persisted faculty found");
    KMS_TEST_CHECK(persistedFaculty->email == "testfaculty@karunya.edu", "Persisted faculty email");
    auto persistedStudent = db::DatabaseManager::instance().getUserById(studentUserId);
    KMS_TEST_CHECK(persistedStudent.has_value(), "Persisted student found");
    KMS_TEST_CHECK(persistedStudent->registrationNumber == "TEST001", "Persisted student regNo");

    // Scenario 5: Faculty Authentication & /api/v1/auth/me Verification
    AuthService::instance().reloadFromDatabase();
    HttpRequest facultyLoginReq;
    facultyLoginReq.method = HttpMethod::Post;
    facultyLoginReq.path = "/api/v1/auth/login";
    core::json::Value facultyLoginBody(core::json::Object{});
    facultyLoginBody["email"] = "testfaculty@karunya.edu";
    facultyLoginBody["password"] = "faculty123";
    facultyLoginReq.body = facultyLoginBody.serialize();

    auto facultyLoginResp = router.route(facultyLoginReq);
    KMS_TEST_CHECK(facultyLoginResp.statusCode == 200, "Faculty login status 200");
    auto facultyLoginJson = core::json::Value::parse(facultyLoginResp.body);
    std::string facultyToken = facultyLoginJson["token"].asString();
    KMS_TEST_CHECK(!facultyToken.empty(), "Faculty token not empty");

    HttpRequest facultyMeReq;
    facultyMeReq.method = HttpMethod::Get;
    facultyMeReq.path = "/api/v1/auth/me";
    facultyMeReq.headers["Authorization"] = "Bearer " + facultyToken;
    auto facultyMeResp = router.route(facultyMeReq);
    KMS_TEST_CHECK(facultyMeResp.statusCode == 200, "Faculty /me status 200");
    auto facultyMeJson = core::json::Value::parse(facultyMeResp.body);
    KMS_TEST_CHECK(facultyMeJson["role"].asString() == "Faculty", "Faculty /me role must be Faculty");
    KMS_TEST_CHECK(facultyMeJson["email"].asString() == "testfaculty@karunya.edu", "Faculty /me email");
    KMS_TEST_CHECK(facultyMeJson["fullName"].asString() == "Test Faculty", "Faculty /me fullName");

    // Scenario 6: Student Authentication via Registration Number & /api/v1/auth/me Verification
    HttpRequest studentLoginReq;
    studentLoginReq.method = HttpMethod::Post;
    studentLoginReq.path = "/api/v1/auth/login";
    core::json::Value studentLoginBody(core::json::Object{});
    studentLoginBody["email"] = "TEST001"; // Authenticate using registration number
    studentLoginBody["password"] = "student123";
    studentLoginReq.body = studentLoginBody.serialize();

    auto studentLoginResp = router.route(studentLoginReq);
    KMS_TEST_CHECK(studentLoginResp.statusCode == 200, "Student login via regNo status 200");
    auto studentLoginJson = core::json::Value::parse(studentLoginResp.body);
    std::string studentToken = studentLoginJson["token"].asString();
    KMS_TEST_CHECK(!studentToken.empty(), "Student token not empty");

    HttpRequest studentMeReq;
    studentMeReq.method = HttpMethod::Get;
    studentMeReq.path = "/api/v1/auth/me";
    studentMeReq.headers["Authorization"] = "Bearer " + studentToken;
    auto studentMeResp = router.route(studentMeReq);
    KMS_TEST_CHECK(studentMeResp.statusCode == 200, "Student /me status 200");
    auto studentMeJson = core::json::Value::parse(studentMeResp.body);
    KMS_TEST_CHECK(studentMeJson["role"].asString() == "Student", "Student /me role must be Student");
    KMS_TEST_CHECK(studentMeJson["email"].asString() == "teststudent@karunya.edu", "Student /me email");
    KMS_TEST_CHECK(studentMeJson["fullName"].asString() == "Test Student", "Student /me fullName");

    // Scenario 7: User Update Propagation
    HttpRequest updateUserReq;
    updateUserReq.method = HttpMethod::Put;
    updateUserReq.path = "/api/v1/users/" + facultyUserId;
    updateUserReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value updateObj(core::json::Object{});
    updateObj["fullName"] = "Prof. Test Faculty Updated";
    updateUserReq.body = updateObj.serialize();

    auto updateUserResp = router.route(updateUserReq);
    KMS_TEST_CHECK(updateUserResp.statusCode == 200, "User update status 200");

    auto listUpdatedResp = router.route(listUsersReq);
    KMS_TEST_CHECK(listUpdatedResp.statusCode == 200, "List updated status 200");
    auto listUpdatedJson = core::json::Value::parse(listUpdatedResp.body);
    bool foundUpdatedFaculty = false;
    for (const auto& u : listUpdatedJson["users"].asArray()) {
        if (u["userId"].asString() == facultyUserId) {
            foundUpdatedFaculty = true;
            KMS_TEST_CHECK(u["fullName"].asString() == "Prof. Test Faculty Updated", "Updated fullName match");
            break;
        }
    }
    KMS_TEST_CHECK(foundUpdatedFaculty, "Updated faculty found");

    // Scenario 8: User Deletion & Tombstone Exclusion
    HttpRequest deleteUserReq;
    deleteUserReq.method = HttpMethod::Delete;
    deleteUserReq.path = "/api/v1/users/" + facultyUserId;
    deleteUserReq.headers["Authorization"] = "Bearer " + token;
    auto deleteUserResp = router.route(deleteUserReq);
    KMS_TEST_CHECK(deleteUserResp.statusCode == 200, "User delete status 200");

    auto listAfterDelResp = router.route(listUsersReq);
    KMS_TEST_CHECK(listAfterDelResp.statusCode == 200, "List after delete status 200");
    auto listAfterDelJson = core::json::Value::parse(listAfterDelResp.body);
    for (const auto& u : listAfterDelJson["users"].asArray()) {
        KMS_TEST_CHECK(u["userId"].asString() != facultyUserId, "Deleted user must not appear in list");
    }

    // Scenario 9: Peer Database Merge Transfers User & Peer AuthService Reload
    core::UserRecord peerCreatedUser;
    peerCreatedUser.userId = "peer-user-777";
    peerCreatedUser.username = "peerstudent@karunya.edu";
    peerCreatedUser.email = "peerstudent@karunya.edu";
    peerCreatedUser.fullName = "Peer Sync Student";
    peerCreatedUser.role = core::UserRole::Student;
    peerCreatedUser.registrationNumber = "TEST007";
    peerCreatedUser.passwordHash = core::security::CryptoUtils::hashPassword("student123");
    peerCreatedUser.revision = 10;
    peerCreatedUser.updatedAtMs = 9999999999LL;
    peerCreatedUser.deleted = false;

    core::json::Value peerExportObj(core::json::Object{});
    core::json::Value peerUsersArr(core::json::Array{});
    core::json::Value pUserVal(core::json::Object{});
    pUserVal["userId"] = peerCreatedUser.userId;
    pUserVal["username"] = peerCreatedUser.username;
    pUserVal["email"] = peerCreatedUser.email;
    pUserVal["fullName"] = peerCreatedUser.fullName;
    pUserVal["role"] = "Student";
    pUserVal["passwordHash"] = peerCreatedUser.passwordHash;
    pUserVal["registrationNumber"] = peerCreatedUser.registrationNumber;
    pUserVal["revision"] = static_cast<int64_t>(peerCreatedUser.revision);
    pUserVal["updatedAtMs"] = peerCreatedUser.updatedAtMs;
    pUserVal["deleted"] = false;
    peerUsersArr.push_back(pUserVal);
    peerExportObj["users"] = peerUsersArr;

    PeerSyncService::instance().setSyncToken("test-sync-token-secret-12345");
    std::string syncTokenVal = PeerSyncService::instance().getSyncToken();

    HttpRequest mergeReq;
    mergeReq.method = HttpMethod::Post;
    mergeReq.path = "/api/v1/sync/merge";
    mergeReq.headers["X-KMS-Sync-Token"] = syncTokenVal;
    mergeReq.body = peerExportObj.serialize();

    auto mergeResp = router.route(mergeReq);
    KMS_TEST_CHECK(mergeResp.statusCode == 200, "Peer merge status 200");

    AuthService::instance().reloadFromDatabase();
    auto peerAuthRes = AuthService::instance().login("peerstudent@karunya.edu", "student123");
    KMS_TEST_CHECK(peerAuthRes.isOk(), "Peer student authentication");
    KMS_TEST_CHECK(peerAuthRes.value().fullName == "Peer Sync Student", "Peer student fullName match");

    // Scenario 10: Stale Peer Data Rejection (Revision & Tombstone Rules)
    core::json::Value staleExportObj(core::json::Object{});
    core::json::Value staleUsersArr(core::json::Array{});
    core::json::Value staleUserVal(core::json::Object{});
    staleUserVal["userId"] = peerCreatedUser.userId;
    staleUserVal["username"] = peerCreatedUser.username;
    staleUserVal["email"] = peerCreatedUser.email;
    staleUserVal["fullName"] = "Stale Overwrite Attempt";
    staleUserVal["role"] = "Student";
    staleUserVal["passwordHash"] = peerCreatedUser.passwordHash;
    staleUserVal["revision"] = static_cast<int64_t>(5); // Lower revision than 10
    staleUserVal["updatedAtMs"] = peerCreatedUser.updatedAtMs;
    staleUserVal["deleted"] = false;
    staleUsersArr.push_back(staleUserVal);
    staleExportObj["users"] = staleUsersArr;

    HttpRequest staleMergeReq;
    staleMergeReq.method = HttpMethod::Post;
    staleMergeReq.path = "/api/v1/sync/merge";
    staleMergeReq.headers["X-KMS-Sync-Token"] = syncTokenVal;
    staleMergeReq.body = staleExportObj.serialize();

    auto staleMergeResp = router.route(staleMergeReq);
    KMS_TEST_CHECK(staleMergeResp.statusCode == 200, "Stale merge route status 200");

    auto currentPeerUser = db::DatabaseManager::instance().getUserById("peer-user-777");
    KMS_TEST_CHECK(currentPeerUser.has_value(), "Peer user present");
    KMS_TEST_CHECK(currentPeerUser->fullName == "Peer Sync Student", "Stale overwrite must be rejected");

    // Scenario 11: Unauthorized Sync Request is Rejected
    HttpRequest unauthSyncReq;
    unauthSyncReq.method = HttpMethod::Get;
    unauthSyncReq.path = "/api/v1/sync/database";
    auto unauthSyncResp = router.route(unauthSyncReq);
    KMS_TEST_CHECK(unauthSyncResp.statusCode == 401, "Unauthorized sync GET must return 401");

    // Scenario 12: Authorized Sync Request Succeeds
    HttpRequest authSyncReq;
    authSyncReq.method = HttpMethod::Get;
    authSyncReq.path = "/api/v1/sync/database";
    authSyncReq.headers["X-KMS-Sync-Token"] = syncTokenVal;
    auto authSyncResp = router.route(authSyncReq);
    KMS_TEST_CHECK(authSyncResp.statusCode == 200, "Authorized sync GET must return 200");
    KMS_TEST_CHECK(!authSyncResp.body.empty(), "Authorized sync GET body not empty");

    // Scenario 13: Portal Hub Entry Point (/) & Invalid Auth Validation
    HttpRequest portalReq;
    portalReq.method = HttpMethod::Get;
    portalReq.path = "/";
    auto portalResp = router.route(portalReq);
    KMS_TEST_CHECK(portalResp.statusCode == 200, "/ endpoint must return status 200");
    KMS_TEST_CHECK(portalResp.body.find("Karunya Monitoring System") != std::string::npos, "/ body contains KMS title");

    HttpRequest unauthMeReq;
    unauthMeReq.method = HttpMethod::Get;
    unauthMeReq.path = "/api/v1/auth/me";
    auto unauthMeResp = router.route(unauthMeReq);
    KMS_TEST_CHECK(unauthMeResp.statusCode == 401, "Unauthenticated /auth/me must return 401");

    HttpRequest invalidLoginReq;
    invalidLoginReq.method = HttpMethod::Post;
    invalidLoginReq.path = "/api/v1/auth/login";
    core::json::Value badLoginBody(core::json::Object{});
    badLoginBody["email"] = "admin@karunya.edu";
    badLoginBody["password"] = "wrongpassword999";
    invalidLoginReq.body = badLoginBody.serialize();
    auto invalidLoginResp = router.route(invalidLoginReq);
    KMS_TEST_CHECK(invalidLoginResp.statusCode == 401, "Invalid password login must return 401");

    std::cout << "[PASS] testHttpRouterAndApi (including 13 Phase 1A Integration Scenarios)" << std::endl;
}

void testTwoKmsServersAndPropagation() {
    using namespace server::http;
    using namespace server::services;
    using namespace server::api;
    namespace fs = std::filesystem;

    std::cout << "[INFO] Starting testTwoKmsServersAndPropagation (Server A & Server B P2P Sync & Error Handling)..." << std::endl;

    const std::string syncToken = "karunya-sync-mesh-token-2026";
    const uint16_t serverAPort = 19182;

    // 1. Setup Server A Database
    std::string dbAPath = "data/kms_test_db_a.json";
    std::error_code ec;
    fs::remove(dbAPath, ec);
    fs::remove(dbAPath + ".bak", ec);
    fs::remove(dbAPath + ".tmp", ec);

    db::DatabaseConfig cfgA;
    cfgA.filePath = dbAPath;
    db::DatabaseManager dbA(cfgA);
    (void)dbA.initialize(dbAPath);
    dbA.clearAllData();

    // 2. Setup Server A HTTP Server & Routes
    HttpServer serverA("127.0.0.1", serverAPort);
    
    serverA.router().get("/api/v1/sync/database", [&dbA, syncToken](const HttpRequest& req) {
        std::string tokenHeader = req.getHeader("x-kms-sync-token");
        if (tokenHeader != syncToken) {
            return HttpResponse::error(401, "Unauthorized peer sync request");
        }
        std::string dbJson = dbA.exportFullDatabaseJson();
        return HttpResponse::raw(200, "application/json; charset=utf-8", dbJson);
    });

    serverA.router().post("/api/v1/sync/merge", [&dbA, syncToken](const HttpRequest& req) {
        std::string tokenHeader = req.getHeader("x-kms-sync-token");
        if (tokenHeader != syncToken) {
            return HttpResponse::error(401, "Unauthorized peer sync request");
        }
        auto mergeRes = dbA.mergeDatabaseJson(req.body);
        if (!mergeRes.isOk()) {
            return HttpResponse::error(400, mergeRes.error());
        }
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["mergedRecords"] = mergeRes.value();
        return HttpResponse::ok(resp);
    });

    serverA.router().get("/api/v1/users", [&dbA](const HttpRequest&) {
        auto users = dbA.getAllUsers();
        core::json::Value arr(core::json::Array{});
        for (const auto& u : users) {
            core::json::Value uVal(core::json::Object{});
            uVal["userId"] = u.userId;
            uVal["email"] = u.email;
            uVal["fullName"] = u.fullName;
            uVal["role"] = std::string(core::roleToString(u.role));
            arr.push_back(uVal);
        }
        core::json::Value resp(core::json::Object{});
        resp["users"] = arr;
        return HttpResponse::ok(resp);
    });

    auto startResA = serverA.start();
    KMS_TEST_CHECK(startResA.isOk(), "Server A HttpServer must start on port 19182");

    // 3. Setup Server B Router and Services (clean isolated start for two-server test)
    db::DatabaseManager::instance().clearAllData();
    (void)db::DatabaseManager::instance().seedInitialDataIfEmpty();
    AuthService::instance().reloadFromDatabase();

    HttpRouter routerB;
    ApiController::registerRoutes(routerB);

    // Create Admin session on Server B for querying /api/v1/users
    HttpRequest adminLoginReq;
    adminLoginReq.method = HttpMethod::Post;
    adminLoginReq.path = "/api/v1/auth/login";
    core::json::Value adminLoginBody(core::json::Object{});
    adminLoginBody["email"] = "admin@karunya.edu";
    adminLoginBody["password"] = "admin123";
    adminLoginReq.body = adminLoginBody.serialize();
    auto adminLoginResp = routerB.route(adminLoginReq);
    KMS_TEST_CHECK(adminLoginResp.statusCode == 200, "Admin login on Server B must return 200");
    auto adminJson = core::json::Value::parse(adminLoginResp.body);
    std::string adminToken = adminJson["token"].asString();
    KMS_TEST_CHECK(!adminToken.empty(), "Admin session token on Server B must not be empty");

    // Configure Server B PeerSyncService with identical sync token
    PeerSyncService::instance().setSyncToken(syncToken);
    PeerSyncService::instance().start(19180, 19181);

    // -------------------------------------------------------------
    // SECTION 8 & 9: Create Faculty & Student on Server A -> Sync to B
    // -------------------------------------------------------------
    core::UserRecord facUser;
    facUser.userId = "fac-test-karunya-01";
    facUser.username = "testfaculty@karunya.edu";
    facUser.email = "testfaculty@karunya.edu";
    facUser.fullName = "Test Faculty Member";
    facUser.role = core::UserRole::Faculty;
    facUser.department = "Computer Science & Engineering";
    facUser.passwordHash = core::security::CryptoUtils::hashPassword("faculty123");
    facUser.revision = 1;
    facUser.deleted = false;
    auto saveFacA = dbA.saveUser(facUser);
    KMS_TEST_CHECK(saveFacA.isOk(), "Server A saveUser Faculty must succeed");

    core::UserRecord stuUser;
    stuUser.userId = "stu-test-karunya-01";
    stuUser.username = "teststudent@karunya.edu";
    stuUser.email = "teststudent@karunya.edu";
    stuUser.fullName = "Test Student Scholar";
    stuUser.role = core::UserRole::Student;
    stuUser.registrationNumber = "URK26CS001";
    stuUser.department = "Computer Science & Engineering";
    stuUser.passwordHash = core::security::CryptoUtils::hashPassword("student123");
    stuUser.revision = 1;
    stuUser.deleted = false;
    auto saveStuA = dbA.saveUser(stuUser);
    KMS_TEST_CHECK(saveStuA.isOk(), "Server A saveUser Student must succeed");

    // Server B fetches and synchronizes database from Server A over network HTTP
    bool syncOk1 = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(syncOk1, "Server B syncWithPeer(127.0.0.1:19182) must succeed");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncStatus() == "SUCCESS", "Sync status must be SUCCESS");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().empty(), "Sync error must be empty");

    // Verify Server B GET /api/v1/users contains both users
    HttpRequest listReqB;
    listReqB.method = HttpMethod::Get;
    listReqB.path = "/api/v1/users";
    listReqB.headers["Authorization"] = "Bearer " + adminToken;
    auto listRespB1 = routerB.route(listReqB);
    KMS_TEST_CHECK(listRespB1.statusCode == 200, "Server B GET /api/v1/users status must be 200");
    auto listJsonB1 = core::json::Value::parse(listRespB1.body);
    bool bHasFaculty = false;
    bool bHasStudent = false;
    for (const auto& u : listJsonB1["users"].asArray()) {
        if (u["email"].asString() == "testfaculty@karunya.edu") bHasFaculty = true;
        if (u["email"].asString() == "teststudent@karunya.edu") bHasStudent = true;
    }
    KMS_TEST_CHECK(bHasFaculty, "Server B GET /api/v1/users must contain testfaculty@karunya.edu");
    KMS_TEST_CHECK(bHasStudent, "Server B GET /api/v1/users must contain teststudent@karunya.edu");

    // -------------------------------------------------------------
    // SECTION 9: Authenticate Propagated Users on Server B & Verify /auth/me
    // -------------------------------------------------------------
    AuthService::instance().reloadFromDatabase();

    // Faculty Authentication on Server B
    HttpRequest facLoginReq;
    facLoginReq.method = HttpMethod::Post;
    facLoginReq.path = "/api/v1/auth/login";
    core::json::Value facBody(core::json::Object{});
    facBody["email"] = "testfaculty@karunya.edu";
    facBody["password"] = "faculty123";
    facLoginReq.body = facBody.serialize();
    auto facLoginResp = routerB.route(facLoginReq);
    KMS_TEST_CHECK(facLoginResp.statusCode == 200, "Faculty authentication on Server B must return 200");
    auto facRespJson = core::json::Value::parse(facLoginResp.body);
    std::string facToken = facRespJson["token"].asString();
    KMS_TEST_CHECK(!facToken.empty(), "Faculty session token must not be empty");

    HttpRequest facMeReq;
    facMeReq.method = HttpMethod::Get;
    facMeReq.path = "/api/v1/auth/me";
    facMeReq.headers["Authorization"] = "Bearer " + facToken;
    auto facMeResp = routerB.route(facMeReq);
    KMS_TEST_CHECK(facMeResp.statusCode == 200, "Faculty /api/v1/auth/me on Server B must return 200");
    auto facMeJson = core::json::Value::parse(facMeResp.body);
    KMS_TEST_CHECK(facMeJson["userId"].asString() == "fac-test-karunya-01", "Faculty /me userId match");
    KMS_TEST_CHECK(facMeJson["email"].asString() == "testfaculty@karunya.edu", "Faculty /me email match");
    KMS_TEST_CHECK(facMeJson["fullName"].asString() == "Test Faculty Member", "Faculty /me fullName match");
    KMS_TEST_CHECK(facMeJson["role"].asString() == "Faculty", "Faculty /me role match");

    // Student Authentication on Server B
    HttpRequest stuLoginReq;
    stuLoginReq.method = HttpMethod::Post;
    stuLoginReq.path = "/api/v1/auth/login";
    core::json::Value stuBody(core::json::Object{});
    stuBody["email"] = "teststudent@karunya.edu";
    stuBody["password"] = "student123";
    stuLoginReq.body = stuBody.serialize();
    auto stuLoginResp = routerB.route(stuLoginReq);
    KMS_TEST_CHECK(stuLoginResp.statusCode == 200, "Student authentication on Server B must return 200");
    auto stuRespJson = core::json::Value::parse(stuLoginResp.body);
    std::string stuToken = stuRespJson["token"].asString();
    KMS_TEST_CHECK(!stuToken.empty(), "Student session token must not be empty");

    HttpRequest stuMeReq;
    stuMeReq.method = HttpMethod::Get;
    stuMeReq.path = "/api/v1/auth/me";
    stuMeReq.headers["Authorization"] = "Bearer " + stuToken;
    auto stuMeResp = routerB.route(stuMeReq);
    KMS_TEST_CHECK(stuMeResp.statusCode == 200, "Student /api/v1/auth/me on Server B must return 200");
    auto stuMeJson = core::json::Value::parse(stuMeResp.body);
    KMS_TEST_CHECK(stuMeJson["userId"].asString() == "stu-test-karunya-01", "Student /me userId match");
    KMS_TEST_CHECK(stuMeJson["email"].asString() == "teststudent@karunya.edu", "Student /me email match");
    KMS_TEST_CHECK(stuMeJson["fullName"].asString() == "Test Student Scholar", "Student /me fullName match");
    KMS_TEST_CHECK(stuMeJson["role"].asString() == "Student", "Student /me role match");

    // -------------------------------------------------------------
    // SECTION 8: Server A Updates Faculty -> Server B Receives Update
    // -------------------------------------------------------------
    facUser.fullName = "Prof. Test Faculty Updated On Server A";
    facUser.revision += 1;
    (void)dbA.saveUser(facUser);

    bool syncOk2 = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(syncOk2, "Server B syncWithPeer after faculty update must succeed");

    auto listRespB2 = routerB.route(listReqB);
    KMS_TEST_CHECK(listRespB2.statusCode == 200, "Server B GET /api/v1/users status 200");
    auto listJsonB2 = core::json::Value::parse(listRespB2.body);
    bool facultyUpdatedOnB = false;
    for (const auto& u : listJsonB2["users"].asArray()) {
        if (u["email"].asString() == "testfaculty@karunya.edu") {
            if (u["fullName"].asString() == "Prof. Test Faculty Updated On Server A") {
                facultyUpdatedOnB = true;
            }
        }
    }
    KMS_TEST_CHECK(facultyUpdatedOnB, "Server B must reflect updated Faculty fullName");

    // -------------------------------------------------------------
    // SECTION 8: Server A Deletes Student -> Server B Receives Tombstone
    // -------------------------------------------------------------
    (void)dbA.deleteUser("stu-test-karunya-01");

    bool syncOk3 = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(syncOk3, "Server B syncWithPeer after student delete must succeed");

    auto listRespB3 = routerB.route(listReqB);
    auto listJsonB3 = core::json::Value::parse(listRespB3.body);
    bool studentFoundAfterDelete = false;
    for (const auto& u : listJsonB3["users"].asArray()) {
        if (u["email"].asString() == "teststudent@karunya.edu" || u["userId"].asString() == "stu-test-karunya-01") {
            studentFoundAfterDelete = true;
        }
    }
    KMS_TEST_CHECK(!studentFoundAfterDelete, "Deleted student must NOT appear in Server B /api/v1/users");

    // Verify tombstone remains internally in Server B
    auto optStu = db::DatabaseManager::instance().getUserById("stu-test-karunya-01");
    KMS_TEST_CHECK(!optStu.has_value(), "getUserById for deleted student must return nullopt (excluded)");
    std::string bDbJson = db::DatabaseManager::instance().exportFullDatabaseJson();
    KMS_TEST_CHECK(bDbJson.find("stu-test-karunya-01") != std::string::npos, "Tombstone for student must remain in full database export");
    KMS_TEST_CHECK(bDbJson.find("\"deleted\":true") != std::string::npos || bDbJson.find("\"deleted\": true") != std::string::npos, "Tombstone record has deleted=true");

    // Verify deleted student can NO LONGER authenticate on Server B
    AuthService::instance().reloadFromDatabase();
    auto deadAuthResp = routerB.route(stuLoginReq);
    KMS_TEST_CHECK(deadAuthResp.statusCode == 401, "Deleted student must receive 401 Unauthorized upon login attempt");

    // -------------------------------------------------------------
    // SECTION 10: Stale Update & Tombstone Protection Tests
    // -------------------------------------------------------------
    // Test 10a: Revision 10 cannot overwrite Revision 11
    core::UserRecord revUser;
    revUser.userId = "user-rev-test-101";
    revUser.username = "revtest@karunya.edu";
    revUser.email = "revtest@karunya.edu";
    revUser.fullName = "Authoritative Revision 11";
    revUser.role = core::UserRole::Student;
    revUser.revision = 11;
    revUser.updatedAtMs = 500000;
    revUser.deleted = false;
    (void)db::DatabaseManager::instance().saveUser(revUser);

    // Attempt stale overwrite with Revision 10
    core::json::Value staleRevJson(core::json::Object{});
    core::json::Value staleUsersArr(core::json::Array{});
    core::json::Value sUserVal(core::json::Object{});
    sUserVal["userId"] = "user-rev-test-101";
    sUserVal["username"] = "revtest@karunya.edu";
    sUserVal["email"] = "revtest@karunya.edu";
    sUserVal["fullName"] = "STALE OVERWRITE ATTEMPT REV 10";
    sUserVal["role"] = "Student";
    sUserVal["revision"] = static_cast<int64_t>(10); // Lower than 11
    sUserVal["updatedAtMs"] = static_cast<int64_t>(900000);
    sUserVal["deleted"] = false;
    staleUsersArr.push_back(sUserVal);
    staleRevJson["users"] = staleUsersArr;

    auto mergeStaleRes = db::DatabaseManager::instance().mergeDatabaseJson(staleRevJson.serialize());
    KMS_TEST_CHECK(mergeStaleRes.isOk(), "mergeDatabaseJson route ok");
    auto checkRev11User = db::DatabaseManager::instance().getUserById("user-rev-test-101");
    KMS_TEST_CHECK(checkRev11User.has_value(), "Revision test user present");
    KMS_TEST_CHECK(checkRev11User->fullName == "Authoritative Revision 11", "Revision 10 must NOT overwrite Revision 11");
    KMS_TEST_CHECK(checkRev11User->revision >= 11, "Revision must remain >= 11");

    // Test 10b: Tombstone (deleted=true, revision 12) cannot be resurrected by revision 11 (deleted=false)
    revUser.revision = 12;
    (void)db::DatabaseManager::instance().saveUser(revUser);
    (void)db::DatabaseManager::instance().deleteUser(revUser.userId); // Now deleted=true, revision >= 12

    core::json::Value resurrectJson(core::json::Object{});
    core::json::Value resArr(core::json::Array{});
    core::json::Value resVal(core::json::Object{});
    resVal["userId"] = "user-rev-test-101";
    resVal["username"] = "revtest@karunya.edu";
    resVal["email"] = "revtest@karunya.edu";
    resVal["fullName"] = "RESURRECTED ZOMBIE USER";
    resVal["role"] = "Student";
    resVal["revision"] = static_cast<int64_t>(11); // Stale revision 11
    resVal["updatedAtMs"] = static_cast<int64_t>(9999999);
    resVal["deleted"] = false; // Attempt resurrection
    resArr.push_back(resVal);
    resurrectJson["users"] = resArr;

    auto mergeResurrectRes = db::DatabaseManager::instance().mergeDatabaseJson(resurrectJson.serialize());
    KMS_TEST_CHECK(mergeResurrectRes.isOk(), "mergeDatabaseJson ok");
    auto tombCheck = db::DatabaseManager::instance().getUserById("user-rev-test-101");
    KMS_TEST_CHECK(!tombCheck.has_value(), "Tombstone revision 12 must NOT be resurrected by revision 11 deleted=false");

    // Test 10c: updatedAtMs tie-break
    core::UserRecord tieUser;
    tieUser.userId = "user-tie-break-202";
    tieUser.username = "tie@karunya.edu";
    tieUser.email = "tie@karunya.edu";
    tieUser.fullName = "Original Tie Target";
    tieUser.role = core::UserRole::Faculty;
    tieUser.revision = 15;
    tieUser.updatedAtMs = 1000000;
    tieUser.deleted = false;
    (void)db::DatabaseManager::instance().saveUser(tieUser);

    // Stale equal revision older timestamp (updatedAtMs = 900000)
    core::json::Value tieOlderJson(core::json::Object{});
    core::json::Value tieOlderArr(core::json::Array{});
    core::json::Value toVal(core::json::Object{});
    toVal["userId"] = "user-tie-break-202";
    toVal["username"] = "tie@karunya.edu";
    toVal["email"] = "tie@karunya.edu";
    toVal["fullName"] = "STALE EQUAL REV OLDER TIMESTAMP";
    toVal["role"] = "Faculty";
    toVal["revision"] = static_cast<int64_t>(15);
    toVal["updatedAtMs"] = static_cast<int64_t>(900000); // Older
    toVal["deleted"] = false;
    tieOlderArr.push_back(toVal);
    tieOlderJson["users"] = tieOlderArr;

    (void)db::DatabaseManager::instance().mergeDatabaseJson(tieOlderJson.serialize());
    auto tieCheck1 = db::DatabaseManager::instance().getUserById("user-tie-break-202");
    KMS_TEST_CHECK(tieCheck1.has_value() && tieCheck1->fullName == "Original Tie Target", "Equal revision with older timestamp must be rejected");

    // Equal revision newer timestamp (updatedAtMs = 1200000)
    core::json::Value tieNewerJson(core::json::Object{});
    core::json::Value tieNewerArr(core::json::Array{});
    core::json::Value tnVal(core::json::Object{});
    tnVal["userId"] = "user-tie-break-202";
    tnVal["username"] = "tie@karunya.edu";
    tnVal["email"] = "tie@karunya.edu";
    tnVal["fullName"] = "NEWER EQUAL REV WINNER";
    tnVal["role"] = "Faculty";
    tnVal["revision"] = static_cast<int64_t>(15);
    tnVal["updatedAtMs"] = static_cast<int64_t>(1200000); // Newer
    tnVal["deleted"] = false;
    tieNewerArr.push_back(tnVal);
    tieNewerJson["users"] = tieNewerArr;

    (void)db::DatabaseManager::instance().mergeDatabaseJson(tieNewerJson.serialize());
    auto tieCheck2 = db::DatabaseManager::instance().getUserById("user-tie-break-202");
    KMS_TEST_CHECK(tieCheck2.has_value() && tieCheck2->fullName == "NEWER EQUAL REV WINNER", "Equal revision with newer timestamp tie-break must win");

    // -------------------------------------------------------------
    // SECTION 11: Peer HTTP Error Handling & Diagnostic Status
    // -------------------------------------------------------------
    // Test 11a: 401 / 403 Authentication Failure
    PeerSyncService::instance().setSyncToken("unauthorized-bogus-token-777");
    bool unauthSyncRes = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(!unauthSyncRes, "Sync with unauthorized token must fail");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncStatus() == "AUTH_FAILED", "Status must be AUTH_FAILED");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().find("401") != std::string::npos ||
                   PeerSyncService::instance().getLastSyncError().find("Authentication failed") != std::string::npos,
                   "getLastSyncError must report Authentication failed");
    // Verify sync token is NEVER leaked in diagnostics
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().find("unauthorized-bogus-token-777") == std::string::npos,
                   "getLastSyncError must NEVER expose the sync token");
    PeerSyncService::instance().setSyncToken(syncToken); // Restore valid token

    // Test 11b: 404 Endpoint Failure
    serverA.router().get("/api/v1/sync/database", [](const HttpRequest&) {
        return HttpResponse::error(404, "Endpoint not found: /api/v1/sync/database");
    });
    bool ep404Res = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(!ep404Res, "Sync with 404 endpoint must fail");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncStatus() == "ENDPOINT_FAILED", "Status must be ENDPOINT_FAILED");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().find("404") != std::string::npos, "Error must indicate 404");

    // Test 11c: 500 Server Failure
    serverA.router().get("/api/v1/sync/database", [](const HttpRequest&) {
        return HttpResponse::error(500, "Internal Server Failure Simulation");
    });
    bool srv500Res = PeerSyncService::instance().syncWithPeer("127.0.0.1:19182");
    KMS_TEST_CHECK(!srv500Res, "Sync with 500 server failure must fail");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncStatus() == "SERVER_FAILED", "Status must be SERVER_FAILED");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().find("500") != std::string::npos, "Error must indicate 500");

    // Test 11d: Network Connection Failure (Closed Port)
    bool netFailRes = PeerSyncService::instance().syncWithPeer("127.0.0.1:19199");
    KMS_TEST_CHECK(!netFailRes, "Sync to closed port must fail");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncStatus() == "NETWORK_FAILED", "Status must be NETWORK_FAILED");
    KMS_TEST_CHECK(PeerSyncService::instance().getLastSyncError().find("Network failure") != std::string::npos, "Error must indicate network failure");

    // Cleanup Server A & temporary DB files
    serverA.stop();
    PeerSyncService::instance().stop();
    fs::remove(dbAPath, ec);
    fs::remove(dbAPath + ".bak", ec);
    fs::remove(dbAPath + ".tmp", ec);

    std::cout << "[PASS] testTwoKmsServersAndPropagation (Two Servers, Peer Propagation, Auth After Merge, Stale Protection, HTTP Error Diagnostics)" << std::endl;
}

} // namespace kms::tests
