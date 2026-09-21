#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/StaticFileHandler.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include <iostream>
#include <cassert>

namespace kms::tests {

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
    assert(healthResp.statusCode == 200);
    auto healthJson = core::json::Value::parse(healthResp.body);
    assert(healthJson["status"].asString() == "healthy");
    assert(healthJson["app"].asString() == "KMS");

    // 2. Test Admin Login Endpoint
    HttpRequest loginReq;
    loginReq.method = HttpMethod::Post;
    loginReq.path = "/api/v1/auth/login";
    core::json::Value loginBody(core::json::Object{});
    loginBody["email"] = "admin@karunya.edu";
    loginBody["password"] = "admin123";
    loginReq.body = loginBody.serialize();

    auto loginResp = router.route(loginReq);
    assert(loginResp.statusCode == 200);
    auto loginJson = core::json::Value::parse(loginResp.body);
    std::string token = loginJson["token"].asString();
    assert(!token.empty());
    assert(loginJson["role"].asString() == "Admin");

    // 3. Test Device Registration & Approval
    core::DeviceInfo dev;
    dev.deviceId = core::Uuid::generateV4();
    dev.hostname = "LAB-PC-TEST-01";
    dev.currentIpAddress = "192.168.10.105";
    dev.osType = core::OperatingSystemType::Windows;
    dev.status = core::DeviceStatus::PendingApproval;
    auto regRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
    assert(regRes.isOk());

    HttpRequest approveReq;
    approveReq.method = HttpMethod::Post;
    approveReq.path = "/api/v1/devices/" + dev.deviceId + "/approve";
    approveReq.headers["Authorization"] = "Bearer " + token;

    auto approveResp = router.route(approveReq);
    std::cout << "[DEBUG] approveReq: status=" << approveResp.statusCode << " body=" << approveResp.body << std::endl;
    assert(approveResp.statusCode == 200);

    auto approvedDev = DeviceRegistryService::instance().getDevice(dev.deviceId);
    assert(approvedDev.has_value());
    assert(approvedDev->status == core::DeviceStatus::Approved);

    // 4. Test Class Creation & List
    ClassRecord testClass;
    testClass.classId = "test-class-01";
    testClass.courseCode = "CS3012";
    testClass.courseName = "OS Lab";
    testClass.section = "Section A";
    auto createRes = SessionCoordinatorService::instance().createClass(testClass);
    assert(createRes.isOk());

    HttpRequest classReq;
    classReq.method = HttpMethod::Get;
    classReq.path = "/api/v1/classes";
    classReq.headers["Authorization"] = "Bearer " + token;
    auto classResp = router.route(classReq);
    assert(classResp.statusCode == 200);
    auto classJson = core::json::Value::parse(classResp.body);
    assert(classJson["classes"].asArray().size() >= 1);

    // 5. Test Static File MIME Types
    assert(StaticFileHandler::getMimeType("index.html") == "text/html; charset=utf-8");
    assert(StaticFileHandler::getMimeType("style.css") == "text/css; charset=utf-8");
    assert(StaticFileHandler::getMimeType("bundle.js") == "application/javascript; charset=utf-8");
    assert(StaticFileHandler::getMimeType("icon.svg") == "image/svg+xml");

    // 6. Phase 1A Detailed Integration Tests
    // -------------------------------------------------------------------------
    // Scenario 1: Admin Creates User (POST /api/v1/users)
    HttpRequest createUserReq;
    createUserReq.method = HttpMethod::Post;
    createUserReq.path = "/api/v1/users";
    createUserReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value newUserObj(core::json::Object{});
    newUserObj["fullName"] = "Dr. Test Faculty";
    newUserObj["email"] = "testfaculty@karunya.edu";
    newUserObj["role"] = "Faculty";
    newUserObj["department"] = "Computer Science & Engineering";
    newUserObj["initialPassword"] = "faculty123";
    createUserReq.body = newUserObj.serialize();

    auto createUserResp = router.route(createUserReq);
    assert(createUserResp.statusCode == 200);
    auto createUserJson = core::json::Value::parse(createUserResp.body);
    assert(createUserJson["success"].asBool() == true);
    std::string createdUserId = createUserJson["userId"].asString();
    assert(!createdUserId.empty());

    // Scenario 2: GET /api/v1/users Returns User
    HttpRequest listUsersReq;
    listUsersReq.method = HttpMethod::Get;
    listUsersReq.path = "/api/v1/users";
    listUsersReq.headers["Authorization"] = "Bearer " + token;
    auto listUsersResp = router.route(listUsersReq);
    assert(listUsersResp.statusCode == 200);
    auto listUsersJson = core::json::Value::parse(listUsersResp.body);
    bool foundCreatedUser = false;
    for (const auto& u : listUsersJson["users"].asArray()) {
        if (u["email"].asString() == "testfaculty@karunya.edu") {
            foundCreatedUser = true;
            assert(u["fullName"].asString() == "Dr. Test Faculty");
            assert(u["role"].asString() == "Faculty");
            break;
        }
    }
    assert(foundCreatedUser);

    // Scenario 3: User Persists After Database Reload
    assert(db::DatabaseManager::instance().saveToDisk().isOk());
    assert(db::DatabaseManager::instance().loadFromDisk().isOk());
    auto persistedUser = db::DatabaseManager::instance().getUserById(createdUserId);
    assert(persistedUser.has_value());
    assert(persistedUser->email == "testfaculty@karunya.edu");

    // Scenario 4: AuthService Authenticates Newly Created User
    AuthService::instance().reloadFromDatabase();
    auto authRes = AuthService::instance().login("testfaculty@karunya.edu", "faculty123");
    assert(authRes.isOk());
    assert(authRes.value().fullName == "Dr. Test Faculty");

    // Scenario 5: User Update Appears in GET /api/v1/users
    HttpRequest updateUserReq;
    updateUserReq.method = HttpMethod::Put;
    updateUserReq.path = "/api/v1/users/" + createdUserId;
    updateUserReq.headers["Authorization"] = "Bearer " + token;
    core::json::Value updateObj(core::json::Object{});
    updateObj["fullName"] = "Prof. Test Faculty Updated";
    updateUserReq.body = updateObj.serialize();

    auto updateUserResp = router.route(updateUserReq);
    assert(updateUserResp.statusCode == 200);

    auto listUpdatedResp = router.route(listUsersReq);
    assert(listUpdatedResp.statusCode == 200);
    auto listUpdatedJson = core::json::Value::parse(listUpdatedResp.body);
    bool foundUpdatedUser = false;
    for (const auto& u : listUpdatedJson["users"].asArray()) {
        if (u["userId"].asString() == createdUserId) {
            foundUpdatedUser = true;
            assert(u["fullName"].asString() == "Prof. Test Faculty Updated");
            break;
        }
    }
    assert(foundUpdatedUser);

    // Scenario 6: User Deletion Disappears from GET /api/v1/users
    HttpRequest deleteUserReq;
    deleteUserReq.method = HttpMethod::Delete;
    deleteUserReq.path = "/api/v1/users/" + createdUserId;
    deleteUserReq.headers["Authorization"] = "Bearer " + token;
    auto deleteUserResp = router.route(deleteUserReq);
    assert(deleteUserResp.statusCode == 200);

    auto listAfterDelResp = router.route(listUsersReq);
    assert(listAfterDelResp.statusCode == 200);
    auto listAfterDelJson = core::json::Value::parse(listAfterDelResp.body);
    for (const auto& u : listAfterDelJson["users"].asArray()) {
        assert(u["userId"].asString() != createdUserId);
    }

    // Scenario 7 & 8: Peer Database Merge Transfers User & Peer AuthService Reload Sees User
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
    assert(mergeResp.statusCode == 200);

    AuthService::instance().reloadFromDatabase();
    auto peerAuthRes = AuthService::instance().login("peerstudent@karunya.edu", "student123");
    assert(peerAuthRes.isOk());
    assert(peerAuthRes.value().fullName == "Peer Sync Student");

    // Scenario 9: Unauthorized Sync Request is Rejected
    HttpRequest unauthSyncReq;
    unauthSyncReq.method = HttpMethod::Get;
    unauthSyncReq.path = "/api/v1/sync/database";
    auto unauthSyncResp = router.route(unauthSyncReq);
    assert(unauthSyncResp.statusCode == 401);

    // Scenario 10: Authorized Sync Request Succeeds
    HttpRequest authSyncReq;
    authSyncReq.method = HttpMethod::Get;
    authSyncReq.path = "/api/v1/sync/database";
    authSyncReq.headers["X-KMS-Sync-Token"] = syncTokenVal;
    auto authSyncResp = router.route(authSyncReq);
    assert(authSyncResp.statusCode == 200);
    assert(!authSyncResp.body.empty());

    std::cout << "[PASS] testHttpRouterAndApi (including 10 Phase 1A API Integration Tests)" << std::endl;
}

} // namespace kms::tests
