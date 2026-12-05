// Phase 9: remote controls, policy enforcement, and command outcomes.
// Non-destructive: exercises queue/validate/authorize/report paths only.
// No reboot, lock, or power command is ever executed here (no agent runs).
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/sessions/ClassRecord.hpp"

#include <iostream>
#include <cstdlib>
#include <cstdint>
#include <string>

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

void testPhase9RemoteCommands() {
    using namespace server::http;
    using namespace server::services;

    std::cout << "[INFO] Starting testPhase9RemoteCommands..." << std::endl;

    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    if (!AuthService::instance().hasAnyAdmin()) {
        auto adminRes = AuthService::instance().setupInitialAdmin(
            "admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
        KMS_TEST_CHECK(adminRes.isOk(), "Initial admin setup must succeed");
    }
    auto admLogin = AuthService::instance().login("admin@karunya.edu", "AdminPass#2026!");
    KMS_TEST_CHECK(admLogin.isOk(), "Admin login must succeed");
    std::string adminToken = admLogin.value().token;
    std::string adminAuth = "Bearer " + adminToken;

    auto postJson = [&](const std::string& path, const std::string& body,
                        const std::string& auth) {
        HttpRequest req;
        req.method = HttpMethod::Post;
        req.path = path;
        req.body = body;
        if (!auth.empty()) req.headers["Authorization"] = auth;
        return router.route(req);
    };

    // ---- Fixture device (approved, with device token) ----
    std::string devId = "dev-phase9-" + core::Uuid::generateV4().substr(0, 8);
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "PHASE9-TEST-PC";
    dev.status = core::DeviceStatus::PendingApproval;
    dev.authToken = core::Uuid::generateV4();
    KMS_TEST_CHECK(DeviceRegistryService::instance().registerOrUpdateDevice(dev).isOk(),
                   "Phase9 device registration must succeed");
    KMS_TEST_CHECK(DeviceRegistryService::instance().approveDevice(devId).isOk(),
                   "Phase9 device approval must succeed");

    // ---- 1. Authorization rejection ----
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "reboot"; b["target"] = "all"; b["confirm"] = true;
        auto noAuth = postJson("/api/v1/remote/power", b.serialize(), "");
        KMS_TEST_CHECK(noAuth.statusCode == 401, "Power without token must return 401");
    }
    // Student caller -> 403.
    core::UserRecord stu;
    stu.userId = core::Uuid::generateV4();
    stu.email = "phase9_student@karunya.edu";
    stu.username = stu.email;
    stu.fullName = "Phase9 Student";
    stu.role = core::UserRole::Student;
    stu.isActive = true;
    stu.passwordHash = core::security::CryptoUtils::hashPassword("StudentPass#2026");
    KMS_TEST_CHECK(AuthService::instance().createUser(stu).isOk(), "Create phase9 student");
    auto stuLogin = AuthService::instance().login(stu.email, "StudentPass#2026");
    KMS_TEST_CHECK(stuLogin.isOk(), "Phase9 student login must succeed");
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "reboot"; b["target"] = "all"; b["confirm"] = true;
        auto denied = postJson("/api/v1/remote/power", b.serialize(), "Bearer " + stuLogin.value().token);
        KMS_TEST_CHECK(denied.statusCode == 403, "Student power call must return 403");
    }

    // ---- 2. Power validation + confirmation gate ----
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "self-destruct"; b["target"] = "all"; b["confirm"] = true;
        auto bad = postJson("/api/v1/remote/power", b.serialize(), adminAuth);
        KMS_TEST_CHECK(bad.statusCode == 400, "Unknown power action must return 400");
    }
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "reboot"; b["target"] = "all";
        auto noconfirm = postJson("/api/v1/remote/power", b.serialize(), adminAuth);
        KMS_TEST_CHECK(noconfirm.statusCode == 400, "Power without confirm:true must return 400");
    }

    // ---- 3. Successful queue + traceable outcome lifecycle ----
    std::string powerCmd;
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "reboot"; b["target"] = "all"; b["confirm"] = true;
        auto ok = postJson("/api/v1/remote/power", b.serialize(), adminAuth);
        KMS_TEST_CHECK(ok.statusCode == 200, "Confirmed admin power must return 200");
        auto j = core::json::Value::parse(ok.body);
        KMS_TEST_CHECK(j["queued"].asBool(false), "Power response must report queued:true");
        powerCmd = j["commandId"].asString();
        KMS_TEST_CHECK(!powerCmd.empty(), "Power response must carry a commandId");
        auto oc = DeviceRegistryService::instance().getCommandOutcome(powerCmd);
        KMS_TEST_CHECK(oc.has_value() && oc->status == "QUEUED", "New command must start QUEUED");
    }
    // Unknown command outcome -> 404.
    {
        HttpRequest req;
        req.method = HttpMethod::Get;
        req.path = "/api/v1/remote/commands/does-not-exist";
        req.queryParams["id"] = "does-not-exist";
        req.headers["Authorization"] = adminAuth;
        auto r = router.route(req);
        KMS_TEST_CHECK(r.statusCode == 404, "Unknown commandId must return 404");
    }
    // Heartbeat delivers (QUEUED -> DELIVERED via popPendingCommands).
    {
        HttpRequest hb;
        hb.method = HttpMethod::Post;
        hb.path = "/api/v1/devices/heartbeat";
        core::json::Value hbb(core::json::Object{});
        hbb["deviceId"] = devId;
        hb.body = hbb.serialize();
        hb.headers["X-Device-Token"] = dev.authToken;
        auto hr = router.route(hb);
        KMS_TEST_CHECK(hr.statusCode == 200, "Heartbeat must return 200");
        auto oc = DeviceRegistryService::instance().getCommandOutcome(powerCmd);
        KMS_TEST_CHECK(oc.has_value() && oc->status == "DELIVERED", "Popped command must be DELIVERED");
    }
    // Agent outcome report: EXECUTED sticks; terminal states never regress.
    {
        auto report = [&](const std::string& status, const std::string& tok) {
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/" + devId + "/command-results";
            req.queryParams["id"] = devId;
            core::json::Value b(core::json::Object{});
            b["commandId"] = powerCmd; b["status"] = status; b["detail"] = "unit-test";
            req.body = b.serialize();
            if (!tok.empty()) req.headers["X-Device-Token"] = tok;
            return router.route(req);
        };
        KMS_TEST_CHECK(report("EXECUTED", "wrong-token").statusCode == 401,
                       "Command-results with bad device token must return 401");
        KMS_TEST_CHECK(report("BOGUS", dev.authToken).statusCode == 400,
                       "Command-results with bad status must return 400");
        KMS_TEST_CHECK(report("EXECUTED", dev.authToken).statusCode == 200,
                       "Command-results EXECUTED must return 200");
        auto oc = DeviceRegistryService::instance().getCommandOutcome(powerCmd);
        KMS_TEST_CHECK(oc.has_value() && oc->status == "EXECUTED", "Outcome must be EXECUTED");
        KMS_TEST_CHECK(report("DELIVERED", dev.authToken).statusCode == 200,
                       "Duplicate/late DELIVERED report must still return 200");
        auto oc2 = DeviceRegistryService::instance().getCommandOutcome(powerCmd);
        KMS_TEST_CHECK(oc2.has_value() && oc2->status == "EXECUTED",
                       "Terminal EXECUTED must not regress to DELIVERED");
    }

    // ---- 4. Duplicate queue suppression (idempotent commandIds) ----
    {
        DeviceRegistryService::DeviceCommand cmd;
        cmd.commandId = "phase9-dup-1";
        cmd.action = "message";
        cmd.payload = "{}";
        cmd.timestampMs = 1;
        DeviceRegistryService::instance().queueCommand(devId, cmd);
        DeviceRegistryService::instance().queueCommand(devId, cmd); // retry
        auto pending = DeviceRegistryService::instance().popPendingCommands(devId);
        size_t n = 0;
        for (const auto& c : pending) {
            if (c.commandId == "phase9-dup-1") ++n;
        }
        KMS_TEST_CHECK(n == 1, "Duplicate commandId must be delivered exactly once");
    }

    // ---- 5. Message / broadcast / URL validation ----
    {
        core::json::Value b(core::json::Object{});
        b["message"] = ""; b["target"] = "all";
        KMS_TEST_CHECK(postJson("/api/v1/remote/message", b.serialize(), adminAuth).statusCode == 400,
                       "Empty message must return 400");
        b["message"] = std::string(3000, 'x');
        KMS_TEST_CHECK(postJson("/api/v1/remote/message", b.serialize(), adminAuth).statusCode == 400,
                       "Oversize message must return 400");
        b["message"] = "hello"; b["target"] = "no-such-device";
        KMS_TEST_CHECK(postJson("/api/v1/remote/message", b.serialize(), adminAuth).statusCode == 404,
                       "Message to unknown device must return 404");
        core::json::Value ok(core::json::Object{});
        ok["message"] = "hello lab"; ok["target"] = "all";
        auto r = postJson("/api/v1/remote/message", ok.serialize(), adminAuth);
        KMS_TEST_CHECK(r.statusCode == 200, "Admin broadcast message must return 200");
        auto msgJson = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(!msgJson["commandId"].asString().empty(),
                       "Message response must carry a commandId");

        core::json::Value bc(core::json::Object{});
        bc["title"] = ""; bc["content"] = "x";
        KMS_TEST_CHECK(postJson("/api/v1/remote/broadcast", bc.serialize(), adminAuth).statusCode == 400,
                       "Empty broadcast title must return 400");

        core::json::Value u(core::json::Object{});
        u["url"] = "ftp://evil.example/tool"; u["target"] = "all";
        KMS_TEST_CHECK(postJson("/api/v1/remote/open-url", u.serialize(), adminAuth).statusCode == 400,
                       "Non-http(s) URL must return 400");
        u["url"] = "https://kms.edu/x; rm -rf /";
        KMS_TEST_CHECK(postJson("/api/v1/remote/open-url", u.serialize(), adminAuth).statusCode == 400,
                       "URL with shell characters must return 400");
        u["url"] = "https://kms.edu/lms"; u["target"] = "no-such-device";
        KMS_TEST_CHECK(postJson("/api/v1/remote/open-url", u.serialize(), adminAuth).statusCode == 404,
                       "URL to unknown device must return 404");
    }

    // ---- 6. Faculty scoping (no classes/sessions -> 404, never fleet) ----
    core::UserRecord fac;
    fac.userId = core::Uuid::generateV4();
    fac.email = "phase9_faculty@karunya.edu";
    fac.username = fac.email;
    fac.fullName = "Phase9 Faculty";
    fac.role = core::UserRole::Faculty;
    fac.isActive = true;
    fac.passwordHash = core::security::CryptoUtils::hashPassword("FacultyPass#2026");
    KMS_TEST_CHECK(AuthService::instance().createUser(fac).isOk(), "Create phase9 faculty");
    auto facLogin = AuthService::instance().login(fac.email, "FacultyPass#2026");
    KMS_TEST_CHECK(facLogin.isOk(), "Phase9 faculty login must succeed");
    std::string facAuth = "Bearer " + facLogin.value().token;
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "reboot"; b["target"] = "all"; b["confirm"] = true;
        auto r = postJson("/api/v1/remote/power", b.serialize(), facAuth);
        KMS_TEST_CHECK(r.statusCode == 404, "Out-of-scope faculty fleet power must return 404");
        core::json::Value m(core::json::Object{});
        m["message"] = "hi"; m["target"] = devId;
        auto r2 = postJson("/api/v1/remote/message", m.serialize(), facAuth);
        KMS_TEST_CHECK(r2.statusCode == 403, "Faculty messaging an unowned device must return 403");
    }

    // ---- 7. Input validation (unbound device: no policy gate in the way) ----
    {
        auto inputPost = [&](const std::string& kind, int64_t x, int64_t y) {
            core::json::Value b(core::json::Object{});
            b["kind"] = kind; b["x"] = x; b["y"] = y;
            HttpRequest req;
            req.method = HttpMethod::Post;
            req.path = "/api/v1/devices/" + devId + "/input";
            req.queryParams["id"] = devId;
            req.body = b.serialize();
            req.headers["Authorization"] = adminAuth;
            return router.route(req);
        };
        KMS_TEST_CHECK(inputPost("mouse_move", -5, 10).statusCode == 400,
                       "Out-of-range x must return 400");
        KMS_TEST_CHECK(inputPost("nope", 10, 10).statusCode == 400,
                       "Unknown input kind must return 400");
        KMS_TEST_CHECK(inputPost("mouse_move", 5000, 5000).statusCode == 200,
                       "Valid input must return 200 (queued)");
    }

    // ---- 8. Session end restores workstations (unlock + restore_normal) ----
    {
        core::UserRecord stu2 = stu;
        stu2.userId = core::Uuid::generateV4();
        stu2.email = "phase9_student2@karunya.edu";
        stu2.username = stu2.email;
        KMS_TEST_CHECK(AuthService::instance().createUser(stu2).isOk(), "Create phase9 student2");

        core::ClassRecord cls;
        cls.classId = "CLS-PHASE9-A";
        cls.courseCode = "CS900";
        cls.courseName = "Phase9 Lab";
        cls.section = "A";
        cls.assignedFacultyId = fac.userId;
        cls.assignedFacultyEmail = fac.email;
        cls.assignedFacultyName = fac.fullName;
        KMS_TEST_CHECK(SessionCoordinatorService::instance().createClass(cls).isOk(),
                       "Create phase9 class must succeed");
        auto asg = SessionCoordinatorService::instance().assignStudentToClass(cls.classId, stu2.userId);
        KMS_TEST_CHECK(asg.status == AssignStudentResult::Status::Ok,
                       "Enroll phase9 student2 must succeed");
        KMS_TEST_CHECK(DeviceRegistryService::instance()
                           .assignDeviceToUser(devId, stu2.userId, fac.userId)
                           .isOk(),
                       "Bind phase9 device to student2 must succeed");

        core::json::Value sb(core::json::Object{});
        sb["classId"] = cls.classId;
        auto started = postJson("/api/v1/sessions/start", sb.serialize(), facAuth);
        KMS_TEST_CHECK(started.statusCode == 200, "Faculty session start must return 200");
        auto startedJson = core::json::Value::parse(started.body);
        std::string sessId = startedJson["sessionId"].asString();
        KMS_TEST_CHECK(!sessId.empty(), "Started session must have an id");

        HttpRequest endReq;
        endReq.method = HttpMethod::Post;
        endReq.path = "/api/v1/sessions/" + sessId + "/end";
        endReq.queryParams["id"] = sessId;
        endReq.headers["Authorization"] = facAuth;
        auto ended = router.route(endReq);
        KMS_TEST_CHECK(ended.statusCode == 200, "Faculty session end must return 200");

        HttpRequest hb;
        hb.method = HttpMethod::Post;
        hb.path = "/api/v1/devices/heartbeat";
        core::json::Value hbb(core::json::Object{});
        hbb["deviceId"] = devId;
        hb.body = hbb.serialize();
        hb.headers["X-Device-Token"] = dev.authToken;
        auto hbResp = router.route(hb);
        KMS_TEST_CHECK(hbResp.statusCode == 200, "Post-end heartbeat must return 200");
        // Session end must have queued unlock + restore_normal, delivered here.
        bool sawUnlock = false, sawRestore = false;
        auto hbJson = core::json::Value::parse(hbResp.body);
        KMS_TEST_CHECK(hbJson.hasKey("commands") && hbJson["commands"].isArray(),
                       "Heartbeat must carry a commands array");
        for (const auto& c : hbJson["commands"].asArray()) {
            std::string a = c["action"].isString() ? c["action"].asString() : "";
            if (a == "unlock") sawUnlock = true;
            if (a == "restore_normal") sawRestore = true;
        }
        KMS_TEST_CHECK(sawUnlock, "Session end must queue unlock for participant devices");
        KMS_TEST_CHECK(sawRestore, "Session end must queue restore_normal for participant devices");
        KMS_TEST_CHECK(DeviceRegistryService::instance().popPendingCommands(devId).empty(),
                       "Post-end commands must have been delivered on heartbeat");
        (void)AuthService::instance().deleteUser(stu2.userId);
    }

    // ---- Cleanup ----
    (void)DeviceRegistryService::instance().deleteDevice(devId);
    (void)AuthService::instance().deleteUser(stu.userId);
    (void)AuthService::instance().deleteUser(fac.userId);

    std::cout << "[PASS] testPhase9RemoteCommands (auth, validation, outcomes, dedup, scope, session restore)" << std::endl;
}

} // namespace kms::tests
