#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/StaticFileHandler.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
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

    std::cout << "[PASS] testHttpRouterAndApi" << std::endl;
}

} // namespace kms::tests
