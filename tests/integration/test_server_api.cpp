#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/StaticFileHandler.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include <iostream>
#include <cstdlib>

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

    // Test 1: Config with KMS_SYNC_TOKEN passes into PeerSyncService
    ServerConfig cfg;
    cfg.network.syncToken = "real-env-sync-token-2026";

    if (!cfg.network.syncToken.empty()) {
        PeerSyncService::instance().setSyncToken(cfg.network.syncToken);
    }

    KMS_TEST_CHECK(PeerSyncService::instance().getSyncToken() == "real-env-sync-token-2026", "PeerSyncService syncToken wiring failed");

    // Test 2: Unconfigured sync token causes PeerSyncService start() to decline
    PeerSyncService::instance().setSyncToken("");
    KMS_TEST_CHECK(PeerSyncService::instance().getSyncToken().empty(), "PeerSyncService syncToken must be empty when unconfigured");

    std::cout << "[PASS] testServerStartupConfigurationWiring" << std::endl;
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

<<<<<<< HEAD
    // Scenario 13: Desktop Management Console HTML endpoint (/desktop and /app)
    HttpRequest desktopReq;
    desktopReq.method = HttpMethod::Get;
    desktopReq.path = "/desktop";
    auto desktopResp = router.route(desktopReq);
    KMS_TEST_CHECK(desktopResp.statusCode == 200, "Desktop console route must return 200");
    std::string ct = desktopResp.headers.count("Content-Type") ? desktopResp.headers.at("Content-Type") : (desktopResp.headers.count("content-type") ? desktopResp.headers.at("content-type") : "");
    KMS_TEST_CHECK(ct.find("text/html") != std::string::npos, "Desktop console content-type must be HTML");
    KMS_TEST_CHECK(desktopResp.body.find("Campus Management Console") != std::string::npos, "Desktop console HTML must contain Campus Management Console");
    KMS_TEST_CHECK(desktopResp.body.find("DEMO-PC01") != std::string::npos, "Desktop console HTML must contain DEMO-PC01");

    // Scenario 14: Remote Control - Lock All and Unlock All Workstations
    HttpRequest lockAllReq;
    lockAllReq.method = HttpMethod::Post;
    lockAllReq.path = "/api/v1/remote/lock-all";
    lockAllReq.headers["Authorization"] = "Bearer " + token;
    auto lockAllResp = router.route(lockAllReq);
    KMS_TEST_CHECK(lockAllResp.statusCode == 200, "Remote lock-all status must be 200");
    auto lockAllJson = core::json::Value::parse(lockAllResp.body);
    KMS_TEST_CHECK(lockAllJson["locked"].asBool() == true, "Remote lock-all must set locked true");

    HttpRequest unlockAllReq;
    unlockAllReq.method = HttpMethod::Post;
    unlockAllReq.path = "/api/v1/remote/unlock-all";
    unlockAllReq.headers["Authorization"] = "Bearer " + token;
    auto unlockAllResp = router.route(unlockAllReq);
    KMS_TEST_CHECK(unlockAllResp.statusCode == 200, "Remote unlock-all status must be 200");
    auto unlockAllJson = core::json::Value::parse(unlockAllResp.body);
    KMS_TEST_CHECK(unlockAllJson["locked"].asBool() == false, "Remote unlock-all must set locked false");

    // Scenario 15: Remote Control - Send Message & Open URL
    HttpRequest remoteMsgReq;
    remoteMsgReq.method = HttpMethod::Post;
    remoteMsgReq.path = "/api/v1/remote/message";
    remoteMsgReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value msgObj(core::json::Object{});
    msgObj["target"] = "DEMO-PC01";
    msgObj["message"] = "Test Announcement";
    remoteMsgReq.body = msgObj.serialize();
    auto remoteMsgResp = router.route(remoteMsgReq);
    KMS_TEST_CHECK(remoteMsgResp.statusCode == 200, "Remote message status must be 200");

    HttpRequest openUrlReq;
    openUrlReq.method = HttpMethod::Post;
    openUrlReq.path = "/api/v1/remote/open-url";
    openUrlReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value urlObj(core::json::Object{});
    urlObj["target"] = "All Lab Workstations";
    urlObj["url"] = "https://classroom.google.com";
    openUrlReq.body = urlObj.serialize();
    auto openUrlResp = router.route(openUrlReq);
    KMS_TEST_CHECK(openUrlResp.statusCode == 200, "Remote open URL status must be 200");

    // Scenario 16: Configure Section & Timing
    HttpRequest cfgTimingReq;
    cfgTimingReq.method = HttpMethod::Post;
    cfgTimingReq.path = "/api/v1/sessions/configure-timing";
    cfgTimingReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value timingObj(core::json::Object{});
    timingObj["classId"] = "test-class-01";
    timingObj["courseCode"] = "CS3012";
    timingObj["courseName"] = "Operating Systems Lab";
    timingObj["section"] = "Section A";
    timingObj["scheduleTiming"] = "08:30 AM - 11:00 AM";
    timingObj["labRoom"] = "Euler Lab 304";
    cfgTimingReq.body = timingObj.serialize();
    auto cfgTimingResp = router.route(cfgTimingReq);
    KMS_TEST_CHECK(cfgTimingResp.statusCode == 200, "Configure timing status must be 200");

    std::cout << "[PASS] testHttpRouterAndApi (including 16 Phase 1A Integration Scenarios & Desktop Console)" << std::endl;
=======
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
>>>>>>> 6abe1c7 (refactor: update macOS platform implementations)
}

} // namespace kms::tests
