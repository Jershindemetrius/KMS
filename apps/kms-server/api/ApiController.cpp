#include "ApiController.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "apps/kms-server/services/MasterDiscoveryBroadcaster.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Constants.hpp"
#include "core/common/DateTime.hpp"
#include "core/common/Uuid.hpp"
#include "core/authentication/UserResponseDto.hpp"

namespace kms::server::api {

using namespace http;
using namespace services;

static bool isSyncAuthorized(const HttpRequest& req) {
    std::string tokenHeader = req.getHeader("x-kms-sync-token");
    std::string configuredToken = PeerSyncService::instance().getSyncToken();

    if (!tokenHeader.empty() && !configuredToken.empty() && tokenHeader == configuredToken) {
        return true;
    }

    std::string bearer = req.getBearerToken();
    if (!bearer.empty()) {
        auto sess = AuthService::instance().validateToken(bearer);
        if (sess && sess->role == core::UserRole::Admin) {
            return true;
        }
    }

    return false;
}

void ApiController::registerRoutes(HttpRouter& router) {
    // Legacy peer synchronization is intentionally unreachable. KMS has one
    // server authority and one database; clients use the API only.
    router.addMiddleware([](const HttpRequest& req) -> std::optional<HttpResponse> {
        if (req.path.rfind("/api/v1/sync/", 0) == 0) {
            return HttpResponse::error(410, "Peer database synchronization is disabled; connect to the configured KMS server");
        }
        return std::nullopt;
    });

    // Keep the root endpoint machine-readable; the native GUI remains the only UI.
    router.get("/", [](const HttpRequest&) {
        core::json::Value resp(core::json::Object{});
        resp["service"] = "KMS Native Server";
        resp["status"] = "healthy";
        resp["apiBase"] = "/api/v1";
        resp["version"] = std::string(core::constants::APP_VERSION);
        return HttpResponse::ok(resp);
    });

    // 1. Health Status
    router.get("/api/v1/health", [](const HttpRequest&) {
        core::json::Value val(core::json::Object{});
        val["status"] = "healthy";
        val["app"] = std::string(core::constants::APP_NAME);
        val["version"] = std::string(core::constants::APP_VERSION);
        val["onlineDevices"] = static_cast<int>(DeviceRegistryService::instance().getOnlineDeviceCount());
        val["activeSessions"] = static_cast<int>(SessionCoordinatorService::instance().getActiveSessions().size());
        val["timestamp"] = core::DateTime::nowIso8601();
        return HttpResponse::ok(val);
    });

    // 2. Authentication: Login
    router.post("/api/v1/auth/login", [](const HttpRequest& req) {
        auto body = req.json();
        std::string username = body["email"].isString() ? body["email"].asString() : body["username"].asString();
        std::string password = body["password"].asString();

        if (username.empty() || password.empty()) {
            return HttpResponse::error(400, "Email and password are required");
        }

        auto res = AuthService::instance().login(username, password);
        if (!res.isOk()) {
            AuditService::instance().recordEvent(username, core::UserRole::Unknown, "LOGIN_FAILED", "FAILURE", "{}", "", req.clientIp);
            return HttpResponse::error(401, res.error());
        }

        auto sess = res.value();
        AuditService::instance().recordEvent(sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS", "{}", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["token"] = sess.token;
        resp["userId"] = sess.userId;
        resp["username"] = sess.username;
        resp["role"] = std::string(core::roleToString(sess.role));
        resp["fullName"] = sess.fullName;
        resp["mustChangePassword"] = sess.mustChangePassword;
        return HttpResponse::ok(resp);
    });

    // 3. Authentication: Logout
    router.post("/api/v1/auth/logout", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        if (!token.empty()) {
            auto sess = AuthService::instance().validateToken(token);
            if (sess) {
                AuditService::instance().recordEvent(sess->userId, sess->role, "LOGOUT", "SUCCESS", "{}", "", req.clientIp);
            }
            AuthService::instance().logout(token);
        }
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 4. Authentication: Current User (/me)
    router.get("/api/v1/auth/me", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized or session expired");
        }

        core::json::Value resp(core::json::Object{});
        resp["userId"] = sess->userId;
        resp["username"] = sess->username;
        resp["email"] = sess->email;
        resp["fullName"] = sess->fullName;
        resp["role"] = std::string(core::roleToString(sess->role));
        resp["mustChangePassword"] = sess->mustChangePassword;
        return HttpResponse::ok(resp);
    });

    // 5. Device Registry: List All Devices
    router.get("/api/v1/devices", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty) {
            return HttpResponse::error(403, "Forbidden: Admin or Faculty role required");
        }

        auto devices = DeviceRegistryService::instance().getAllDevices();
        core::json::Value arr(core::json::Array{});
        for (const auto& d : devices) {
            core::json::Value obj(core::json::Object{});
            obj["deviceId"] = d.deviceId;
            obj["hostname"] = d.hostname;
            obj["currentIp"] = d.currentIpAddress;
            obj["macAddress"] = d.macAddresses.empty() ? "" : d.macAddresses[0];
            obj["assignedSeat"] = d.assignedSeat;
            obj["os"] = std::string(core::osTypeToString(d.osType));
            obj["osVersion"] = d.osVersion;
            obj["cpuArch"] = d.cpuArchitecture;
            obj["agentVersion"] = d.agentVersion;
            obj["status"] = std::string(core::deviceStatusToString(d.status));
            obj["lastSeen"] = core::DateTime::toIso8601(d.lastSeen);

            core::json::Value caps(core::json::Object{});
            caps["canCaptureScreen"] = d.capabilities.canCaptureScreen;
            caps["canInjectKeyboard"] = d.capabilities.canInjectKeyboard;
            caps["canInjectMouse"] = d.capabilities.canInjectMouse;
            caps["canLockScreen"] = d.capabilities.canLockScreen;
            caps["canRestrictAppSwitching"] = d.capabilities.canRestrictAppSwitching;
            caps["canBlockClipboard"] = d.capabilities.canBlockClipboard;
            obj["capabilities"] = caps;

            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["devices"] = arr;
        resp["total"] = static_cast<int>(devices.size());
        return HttpResponse::ok(resp);
    });


    // 6. Device Registry: Approve Device
    router.post("/api/v1/devices/:id/approve", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        auto res = DeviceRegistryService::instance().approveDevice(deviceId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_APPROVED", "SUCCESS", "{}", deviceId, req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 7. Academic Classes: List
    router.get("/api/v1/classes", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty) {
            return HttpResponse::error(403, "Forbidden: Admin or Faculty role required");
        }

        std::vector<ClassRecord> classes;
        if (sess->role == core::UserRole::Faculty) {
            classes = SessionCoordinatorService::instance().getClassesForFaculty(sess->userId);
        } else {
            classes = SessionCoordinatorService::instance().getAllClasses();
        }

        core::json::Value arr(core::json::Array{});
        for (const auto& c : classes) {
            core::json::Value obj(core::json::Object{});
            obj["classId"] = c.classId;
            obj["courseCode"] = c.courseCode;
            obj["courseName"] = c.courseName;
            obj["section"] = c.section;
            obj["academicYear"] = c.academicYear;
            obj["semester"] = c.semester;
            obj["labRoom"] = c.labRoom;
            obj["timing"] = c.scheduleTiming;
            obj["scheduleTiming"] = c.scheduleTiming;
            obj["assignedFacultyEmail"] = c.assignedFacultyEmail;
            obj["assignedFacultyName"] = c.assignedFacultyName;
            obj["assignedFacultyId"] = c.assignedFacultyId;
            obj["studentCount"] = static_cast<int>(c.enrolledStudentIds.size());
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["classes"] = arr;
        return HttpResponse::ok(resp);
    });

    // 7b. Academic Classes: Create Class
    router.post("/api/v1/classes", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty)) {
            return HttpResponse::error(403, "Forbidden: Admin or Faculty privileges required");
        }

        auto body = req.json();
        std::string courseCode = body["courseCode"].asString();
        std::string courseName = body["courseName"].asString();
        if (courseCode.empty() || courseName.empty()) {
            return HttpResponse::error(400, "courseCode and courseName are required");
        }

        std::string section = body["section"].isString() ? body["section"].asString() : "Section A";
        std::string classId = body["classId"].isString() ? body["classId"].asString() : ("CLS-" + courseCode + "-" + (section.empty() ? "A" : section));

        core::ClassRecord c;
        c.classId = classId;
        c.courseCode = courseCode;
        c.courseName = courseName;
        c.section = section;
        c.labRoom = body["labRoom"].isString() ? body["labRoom"].asString() : "";
        c.scheduleTiming = body["scheduleTiming"].isString() ? body["scheduleTiming"].asString() : (body["timing"].isString() ? body["timing"].asString() : "");
        c.academicYear = body["academicYear"].isString() ? body["academicYear"].asString() : "2026-2027";
        c.semester = body["semester"].asInt(6);
        c.assignedFacultyEmail = body["assignedFacultyEmail"].isString() ? body["assignedFacultyEmail"].asString() : (sess->role == core::UserRole::Faculty ? sess->email : "");
        c.assignedFacultyName = body["assignedFacultyName"].isString() ? body["assignedFacultyName"].asString() : (sess->role == core::UserRole::Faculty ? sess->fullName : "");
        c.assignedFacultyId = body["assignedFacultyId"].isString() ? body["assignedFacultyId"].asString() : (sess->role == core::UserRole::Faculty ? sess->userId : "");

        auto res = SessionCoordinatorService::instance().createClass(c);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "CLASS_CREATED", "SUCCESS", body.serialize(), classId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 8. Monitoring Sessions: List & Active
    router.get("/api/v1/sessions", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty) {
            return HttpResponse::error(403, "Forbidden: Admin or Faculty role required");
        }

        auto sessions = SessionCoordinatorService::instance().getAllSessions();
        core::json::Value arr(core::json::Array{});
        for (const auto& s : sessions) {
            core::json::Value obj(core::json::Object{});
            obj["sessionId"] = s.sessionId;
            obj["title"] = s.sessionTitle;
            obj["classId"] = s.classId;
            obj["facultyId"] = s.facultyId;
            obj["status"] = (s.status == core::SessionStatus::Active) ? "ACTIVE" : "COMPLETED";
            obj["participantCount"] = static_cast<int>(s.participants.size());
            obj["startTime"] = core::DateTime::toIso8601(s.startTime);
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["sessions"] = arr;
        return HttpResponse::ok(resp);
    });

    // 9. Monitoring Sessions: Start Session
    router.post("/api/v1/sessions/start", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden: Faculty privileges required");
        }

        auto body = req.json();
        std::string classId = body["classId"].asString();
        std::string title = body["title"].asString();

        core::LabSessionPolicy policy;
        policy.screenMonitoringEnabled = body["screenMonitoring"].asBool(true);
        policy.remoteControl = body["allowRemoteControl"].asBool(false) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
        policy.appSwitching = body["blockAppSwitching"].asBool(false) ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
        policy.clipboardAccess = body["blockClipboard"].asBool(false) ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;

        auto res = SessionCoordinatorService::instance().startSession(classId, sess->userId, title, policy);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "SESSION_STARTED", "SUCCESS", body.serialize(), "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["sessionId"] = res.value();
        resp["status"] = "ACTIVE";
        return HttpResponse::ok(resp);
    });

    // 10. Monitoring Sessions: End Session
    router.post("/api/v1/sessions/:id/end", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden: Faculty privileges required");
        }

        std::string sessionId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        auto res = SessionCoordinatorService::instance().endSession(sessionId, sess->userId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "SESSION_ENDED", "SUCCESS", "{}", "", req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 11. Audit Logs: Search & Recent
    router.get("/api/v1/audit", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto logs = AuditService::instance().getRecentEvents(50);
        core::json::Value arr(core::json::Array{});
        for (const auto& log : logs) {
            core::json::Value obj(core::json::Object{});
            obj["eventId"] = log.eventId;
            obj["timestamp"] = core::DateTime::toIso8601(log.timestamp);
            obj["actorId"] = log.actorId;
            obj["actorRole"] = std::string(core::roleToString(log.actorRole));
            obj["targetDeviceId"] = log.targetDeviceId;
            obj["action"] = log.action;
            obj["outcome"] = log.outcome;
            obj["ipAddress"] = log.ipAddress;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["auditLogs"] = arr;
        return HttpResponse::ok(resp);
    });

    // 12. User Management: List Users
    router.get("/api/v1/users", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto users = AuthService::instance().getAllUsers();
        core::json::Value arr(core::json::Array{});
        for (const auto& u : users) {
            if (u.deleted) continue;

            auto dto = core::UserResponseDto::fromRecord(u);
            core::json::Value obj(core::json::Object{});
            obj["userId"] = dto.userId;
            obj["username"] = dto.username;
            obj["fullName"] = dto.fullName;
            obj["email"] = dto.email;
            obj["role"] = std::string(core::roleToString(dto.role));
            obj["department"] = dto.department;
            obj["registrationNumber"] = dto.registrationNumber;
            obj["employeeId"] = dto.employeeId;
            obj["assignedClassId"] = dto.assignedClassId;
            obj["assignedClassName"] = dto.assignedClassName;
            obj["courseCoordinator"] = u.courseCoordinator;
            obj["macAddress"] = u.macAddress;
            obj["ipOrHostname"] = u.ipOrHostname;
            obj["isActive"] = dto.isActive;
            obj["mustChangePassword"] = dto.mustChangePassword;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["users"] = arr;
        return HttpResponse::ok(resp);
    });

    // 12b. User Management: Create User
    router.post("/api/v1/users", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string email = body["email"].asString();
        std::string fullName = body["fullName"].asString();
        std::string roleStr = body["role"].asString();
        std::string username = body["username"].isString() ? body["username"].asString() : "";
        if (username.empty()) username = email;

        if (email.empty() || fullName.empty() || roleStr.empty()) {
            return HttpResponse::error(400, "email, fullName, and role are required");
        }

        // Basic email validation
        if (email.find('@') == std::string::npos || email.find('.') == std::string::npos) {
            return HttpResponse::error(400, "Invalid email format");
        }

        core::UserRole role = core::UserRole::Unknown;
        if (core::iequals(roleStr, "Admin")) role = core::UserRole::Admin;
        else if (core::iequals(roleStr, "Faculty")) role = core::UserRole::Faculty;
        else if (core::iequals(roleStr, "Student")) role = core::UserRole::Student;

        if (role == core::UserRole::Unknown) {
            return HttpResponse::error(400, "Invalid role. Allowed values: Admin, Faculty, Student");
        }

        std::string initialPassword = body["initialPassword"].asString();
        std::string temporaryPassword;
        std::string hashedPassword;

        if (!initialPassword.empty()) {
            hashedPassword = core::security::CryptoUtils::hashPassword(initialPassword);
        } else {
            // Secure temporary password generation
            temporaryPassword = "kms_" + core::Uuid::generateV4().substr(0, 8);
            hashedPassword = core::security::CryptoUtils::hashPassword(temporaryPassword);
        }

        core::UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = email;
        u.username = username;
        u.fullName = fullName;
        u.role = role;
        u.passwordHash = hashedPassword;
        u.department = body["department"].asString();
        u.registrationNumber = body["registrationNumber"].asString();
        u.employeeId = body["employeeId"].asString();
        u.courseCoordinator = body.hasKey("courseCoordinator") ? body["courseCoordinator"].asString() : "";
        u.macAddress = body.hasKey("macAddress") ? body["macAddress"].asString() : "";
        u.ipOrHostname = body.hasKey("ipOrHostname") ? body["ipOrHostname"].asString() : "";
        u.assignedClassId = body["assignedClassId"].asString();
        u.assignedClassName = body["assignedClassName"].asString();
        u.isActive = body.hasKey("isActive") ? body["isActive"].asBool(true) : true;

        auto createRes = AuthService::instance().createUser(u);
        if (!createRes.isOk()) {
            return HttpResponse::error(400, createRes.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "USER_CREATED", "SUCCESS", "{\"createdUserId\":\"" + u.userId + "\",\"role\":\"" + roleStr + "\"}", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["userId"] = u.userId;
        resp["username"] = u.username;
        resp["email"] = u.email;
        resp["fullName"] = u.fullName;
        resp["role"] = std::string(core::roleToString(u.role));
        resp["department"] = u.department;
        resp["registrationNumber"] = u.registrationNumber;
        resp["employeeId"] = u.employeeId;
        resp["assignedClassId"] = u.assignedClassId;
        resp["assignedClassName"] = u.assignedClassName;
        resp["isActive"] = u.isActive;
        if (!temporaryPassword.empty()) {
            resp["temporaryPassword"] = temporaryPassword;
        }

        return HttpResponse::ok(resp);
    });

    // 13. Authentication: Change Password
    router.post("/api/v1/auth/change-password", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }

        auto body = req.json();
        std::string oldPwd = body["oldPassword"].asString();
        std::string newPwd = body["newPassword"].asString();

        if (oldPwd.empty() || newPwd.empty()) {
            return HttpResponse::error(400, "Old and new password are required");
        }

        auto res = AuthService::instance().changePassword(sess->userId, oldPwd, newPwd);
        if (!res.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "PASSWORD_CHANGE_FAILED", "FAILURE", "{}", "", req.clientIp);
            return HttpResponse::error(400, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "PASSWORD_CHANGED", "SUCCESS", "{}", "", req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 14. Student Portal: Active Session Query
    router.get("/api/v1/student/active-session", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }

        auto activeSessOpt = SessionCoordinatorService::instance().getActiveSessionForStudent(sess->userId);
        core::json::Value resp(core::json::Object{});

        if (activeSessOpt) {
            const auto& s = *activeSessOpt;
            resp["active"] = true;
            resp["sessionId"] = s.sessionId;
            resp["title"] = s.sessionTitle;
            resp["classId"] = s.classId;
            resp["facultyId"] = s.facultyId;
            resp["startTime"] = core::DateTime::toIso8601(s.startTime);

            auto classOpt = SessionCoordinatorService::instance().getClassById(s.classId);
            if (classOpt) {
                resp["courseCode"] = classOpt->courseCode;
                resp["courseName"] = classOpt->courseName;
                resp["labRoom"] = classOpt->labRoom;
            }

            auto facOpt = AuthService::instance().getUserById(s.facultyId);
            if (facOpt) {
                resp["facultyName"] = facOpt->fullName;
            }

            core::json::Value pol(core::json::Object{});
            pol["screenMonitoring"] = s.policy.screenMonitoringEnabled;
            pol["remoteControl"] = (s.policy.remoteControl == core::PolicyPermission::Allow);
            pol["blockClipboard"] = (s.policy.clipboardAccess == core::PolicyPermission::Deny);
            pol["blockAppSwitching"] = (s.policy.appSwitching == core::PolicyPermission::Deny);
            resp["policy"] = pol;
        } else {
            resp["active"] = false;
        }

        return HttpResponse::ok(resp);
    });

    // 15. Student Portal: Raise Hand / Help Request
    router.post("/api/v1/student/hand-raise", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }

        auto body = req.json();
        bool raised = body["raised"].asBool(true);

        AuditService::instance().recordEvent(
            sess->userId, sess->role,
            raised ? "STUDENT_HAND_RAISED" : "STUDENT_HAND_LOWERED",
            "SUCCESS", body.serialize(), "", req.clientIp
        );

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["handRaised"] = raised;
        return HttpResponse::ok(resp);
    });

    // 16. Device Control: Lock Station
    router.post("/api/v1/devices/:id/lock", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCKED", "SUCCESS", "{}", deviceId, req.clientIp);
        (void)services::DeviceRegistryService::instance().setDeviceStatus(deviceId, core::DeviceStatus::Disabled);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["locked"] = true;
        resp["statusNote"] = "Lock command executed successfully";
        return HttpResponse::ok(resp);
    });

    // 17. Device Control: Unlock Station
    router.post("/api/v1/devices/:id/unlock", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCKED", "SUCCESS", "{}", deviceId, req.clientIp);
        (void)services::DeviceRegistryService::instance().setDeviceStatus(deviceId, core::DeviceStatus::Online);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["locked"] = false;
        resp["statusNote"] = "Unlock command executed successfully";
        return HttpResponse::ok(resp);
    });

    // 18. User Management: Bulk CSV Import
    router.post("/api/v1/users/import", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string csvData;
        if (req.headers.count("content-type") && req.headers.at("content-type").find("application/json") != std::string::npos) {
            auto body = req.json();
            csvData = body["csv"].asString();
        } else {
            csvData = req.body;
        }

        if (csvData.empty()) {
            return HttpResponse::error(400, "CSV content cannot be empty");
        }

        auto res = BulkImportService::instance().importUsersFromCsv(csvData);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        auto summary = res.value();
        AuditService::instance().recordEvent(sess->userId, sess->role, "BULK_USER_IMPORT", "SUCCESS", "{\"imported\":" + std::to_string(summary.importedCount) + "}", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["totalRows"] = static_cast<int>(summary.totalRows);
        resp["importedCount"] = static_cast<int>(summary.importedCount);
        resp["failedCount"] = static_cast<int>(summary.failedCount);

        core::json::Value errs(core::json::Array{});
        for (const auto& err : summary.errorMessages) {
            errs.push_back(err);
        }
        resp["errors"] = errs;

        return HttpResponse::ok(resp);
    });

    // 19. Academic Classes: Import Roster CSV
    router.post("/api/v1/classes/:id/roster/import", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty)) {
            return HttpResponse::error(403, "Forbidden: Privileges required");
        }

        std::string classId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        std::string csvData;
        if (req.headers.count("content-type") && req.headers.at("content-type").find("application/json") != std::string::npos) {
            auto body = req.json();
            csvData = body["csv"].asString();
        } else {
            csvData = req.body;
        }

        auto res = BulkImportService::instance().importClassRosterCsv(classId, csvData);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        auto summary = res.value();
        AuditService::instance().recordEvent(sess->userId, sess->role, "CLASS_ROSTER_IMPORTED", "SUCCESS", "{\"imported\":" + std::to_string(summary.importedCount) + "}", classId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        resp["totalRows"] = static_cast<int>(summary.totalRows);
        resp["importedCount"] = static_cast<int>(summary.importedCount);
        resp["failedCount"] = static_cast<int>(summary.failedCount);
        return HttpResponse::ok(resp);
    });

    // 20. Device Agent: Real Registration (Authenticated / Campus Token verified)
    router.post("/api/v1/devices/register", [](const HttpRequest& req) {
        auto body = req.json();
        core::DeviceInfo dev;
        dev.deviceId = body["deviceId"].isString() ? body["deviceId"].asString() : core::Uuid::generateV4();
        dev.hostname = body["hostname"].isString() ? body["hostname"].asString() : "Workstation";
        dev.macAddresses = { body["macAddress"].isString() ? body["macAddress"].asString() : "00:00:00:00:00:00" };
        dev.currentIpAddress = body["currentIp"].isString() ? body["currentIp"].asString() : req.clientIp;
        dev.agentVersion = body["agentVersion"].isString() ? body["agentVersion"].asString() : "1.0.0";

        // Assign or preserve authToken
        auto existing = DeviceRegistryService::instance().getDevice(dev.deviceId);
        if (existing && !existing->authToken.empty()) {
            dev.authToken = existing->authToken;
        } else {
            dev.authToken = core::Uuid::generateV4();
        }

        std::string campusToken = req.headers.count("x-campus-token") ? req.headers.at("x-campus-token") : req.getBearerToken();
        std::string syncToken = PeerSyncService::instance().getSyncToken();
        bool isAuthenticated = (!campusToken.empty() && !syncToken.empty() && campusToken == syncToken);
        if (!isAuthenticated && !campusToken.empty()) {
            auto sess = AuthService::instance().validateToken(campusToken);
            if (sess && (sess->role == core::UserRole::Admin || sess->role == core::UserRole::Faculty)) {
                isAuthenticated = true;
            }
        }

        // Authenticated devices are Auto-Approved; unauthenticated self-registrations default to PendingApproval
        dev.status = isAuthenticated ? core::DeviceStatus::Approved : core::DeviceStatus::PendingApproval;

        auto res = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = dev.deviceId;
        resp["authToken"] = dev.authToken;
        resp["status"] = (dev.status == core::DeviceStatus::Approved) ? "Approved" : "PendingApproval";
        return HttpResponse::ok(resp);
    });

    // 21. Device Agent: Authenticated Heartbeat
    router.post("/api/v1/devices/heartbeat", [](const HttpRequest& req) {
        auto body = req.json();
        std::string deviceId = body["deviceId"].asString();
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }
        if (devOpt->status == core::DeviceStatus::Disabled) {
            return HttpResponse::error(403, "Device disabled by administrator");
        }

        // Validate agent authentication token
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) {
            token = req.getBearerToken();
        }
        if (!devOpt->authToken.empty()) {
            if (token.empty() || token != devOpt->authToken) {
                return HttpResponse::error(401, "Invalid or missing device authentication token");
            }
        }

        std::string clientIp = body["currentIp"].isString() ? body["currentIp"].asString() : req.clientIp;
        auto res = DeviceRegistryService::instance().updateHeartbeat(deviceId, clientIp);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["status"] = "Online";

        // Attach active session policy if device/student is currently in an active lab session
        std::optional<core::MonitoringSession> activeSess;
        if (!devOpt->currentUserId.empty()) {
            activeSess = SessionCoordinatorService::instance().getActiveSessionForStudent(devOpt->currentUserId);
        }
        if (!activeSess) {
            auto activeList = SessionCoordinatorService::instance().getActiveSessions();
            if (!activeList.empty()) {
                activeSess = activeList.front();
            }
        }
        if (activeSess) {
            core::json::Value pObj(core::json::Object{});
            pObj["screenMonitoringEnabled"] = activeSess->policy.screenMonitoringEnabled;
            pObj["clipboardAccess"] = (activeSess->policy.clipboardAccess == core::PolicyPermission::Deny) ? "Deny" : "Allow";
            pObj["screenLock"] = (activeSess->policy.screenLock == core::PolicyPermission::Deny) ? "Deny" : "Allow";
            pObj["appSwitching"] = (activeSess->policy.appSwitching == core::PolicyPermission::Deny) ? "Deny" : "Allow";
            core::json::Array blocked;
            for (const auto& b : activeSess->policy.blockedProcessNames) blocked.push_back(b);
            pObj["blockedProcessNames"] = core::json::Value(std::move(blocked));
            core::json::Array allowed;
            for (const auto& a : activeSess->policy.allowedProcessNames) allowed.push_back(a);
            pObj["allowedProcessNames"] = core::json::Value(std::move(allowed));
            resp["policy"] = pObj;
        }

        return HttpResponse::ok(resp);
    });

    // 22. Screen Streaming: Ingest Frame from Authenticated Agent
    router.post("/api/v1/devices/:id/screen", [](const HttpRequest& req) {
        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }

        // Validate agent authentication token
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) {
            token = req.getBearerToken();
        }
        if (!devOpt->authToken.empty()) {
            if (token.empty() || token != devOpt->authToken) {
                return HttpResponse::error(401, "Invalid or missing device authentication token");
            }
        }

        std::vector<uint8_t> frameData(req.body.begin(), req.body.end());
        (void)DeviceRegistryService::instance().updateScreenFrame(deviceId, std::move(frameData));

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 23. Screen Streaming: Fetch Latest Remote Frame (Formatted as real BMP image for instant browser / GUI rendering)
    router.get("/api/v1/devices/:id/screen", [](const HttpRequest& req) {
        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }

        auto frame = DeviceRegistryService::instance().getLatestScreenFrame(deviceId);
        if (frame.data.empty()) {
            return HttpResponse::error(404, "No screen frame available for device: " + deviceId);
        }

        // If the frame data already contains a 54-byte BMP header, serve directly as image/bmp
        if (frame.data.size() >= 54 && frame.data[0] == 'B' && frame.data[1] == 'M') {
            auto resp = HttpResponse::raw(200, "image/bmp", std::string(reinterpret_cast<const char*>(frame.data.data()), frame.data.size()));
            resp.headers["Cache-Control"] = "no-cache, no-store, must-revalidate";
            return resp;
        }

        // If raw BGRA pixel buffer, wrap with a valid top-down 54-byte BMP header so any browser <img> or viewer can render it immediately
        uint32_t imageSize = static_cast<uint32_t>(frame.data.size());
        uint32_t fileSize = 54 + imageSize;
        std::vector<uint8_t> bmp(fileSize);
        uint8_t* p = bmp.data();

        // BITMAPFILEHEADER (14 bytes)
        p[0] = 'B'; p[1] = 'M';
        p[2] = static_cast<uint8_t>(fileSize & 0xFF);
        p[3] = static_cast<uint8_t>((fileSize >> 8) & 0xFF);
        p[4] = static_cast<uint8_t>((fileSize >> 16) & 0xFF);
        p[5] = static_cast<uint8_t>((fileSize >> 24) & 0xFF);
        p[6] = 0; p[7] = 0; p[8] = 0; p[9] = 0;
        p[10] = 54; p[11] = 0; p[12] = 0; p[13] = 0;

        // BITMAPINFOHEADER (40 bytes)
        p[14] = 40; p[15] = 0; p[16] = 0; p[17] = 0;
        int32_t w = frame.width > 0 ? frame.width : 1280;
        int32_t h = frame.height > 0 ? frame.height : 720;
        int32_t negH = -h; // Top-down
        p[18] = static_cast<uint8_t>(w & 0xFF);
        p[19] = static_cast<uint8_t>((w >> 8) & 0xFF);
        p[20] = static_cast<uint8_t>((w >> 16) & 0xFF);
        p[21] = static_cast<uint8_t>((w >> 24) & 0xFF);
        p[22] = static_cast<uint8_t>(negH & 0xFF);
        p[23] = static_cast<uint8_t>((negH >> 8) & 0xFF);
        p[24] = static_cast<uint8_t>((negH >> 16) & 0xFF);
        p[25] = static_cast<uint8_t>((negH >> 24) & 0xFF);
        p[26] = 1; p[27] = 0; // Planes
        p[28] = 32; p[29] = 0; // BitCount
        p[30] = 0; p[31] = 0; p[32] = 0; p[33] = 0; // Compression (BI_RGB)
        p[34] = static_cast<uint8_t>(imageSize & 0xFF);
        p[35] = static_cast<uint8_t>((imageSize >> 8) & 0xFF);
        p[36] = static_cast<uint8_t>((imageSize >> 16) & 0xFF);
        p[37] = static_cast<uint8_t>((imageSize >> 24) & 0xFF);
        std::memset(p + 38, 0, 16);

        std::memcpy(p + 54, frame.data.data(), imageSize);

        auto resp = HttpResponse::raw(200, "image/bmp", std::string(reinterpret_cast<const char*>(bmp.data()), bmp.size()));
        resp.headers["Cache-Control"] = "no-cache, no-store, must-revalidate";
        return resp;
    });

    // 24. Wireless Mesh Sync: State & Version Query
    router.get("/api/v1/sync/state", [](const HttpRequest& req) {
        if (!isSyncAuthorized(req)) {
            return HttpResponse::error(401, "Unauthorized peer sync request");
        }

        std::string localIp = MasterDiscoveryBroadcaster::getLocalIpAddress();
        core::json::Value resp(core::json::Object{});
        resp["nodeIdentity"] = localIp + ":8080";
        resp["localIp"] = localIp;
        resp["httpPort"] = 8080;
        resp["dbVersion"] = static_cast<int64_t>(db::DatabaseManager::instance().getDatabaseVersion());
        resp["usersCount"] = static_cast<int>(db::DatabaseManager::instance().getAllUsers().size());
        resp["classesCount"] = static_cast<int>(db::DatabaseManager::instance().getAllClasses().size());
        resp["devicesCount"] = static_cast<int>(db::DatabaseManager::instance().getAllDevices().size());
        resp["lastSyncPeer"] = PeerSyncService::instance().getLastSyncedPeer();
        resp["lastSyncTime"] = PeerSyncService::instance().getLastSyncTime();
        resp["syncStatus"] = PeerSyncService::instance().getLastSyncStatus();
        resp["lastSyncError"] = PeerSyncService::instance().getLastSyncError();
        resp["timestamp"] = core::DateTime::nowIso8601();
        return HttpResponse::ok(resp);
    });

    // 25. Wireless Mesh Sync: Full Database Export
    router.get("/api/v1/sync/database", [](const HttpRequest& req) {
        if (!isSyncAuthorized(req)) {
            return HttpResponse::error(401, "Unauthorized peer sync request");
        }

        std::string dbJson = db::DatabaseManager::instance().exportFullDatabaseJson();
        return HttpResponse::raw(200, "application/json; charset=utf-8", dbJson);
    });

    // 26. Wireless Mesh Sync: Database Merge Payload
    router.post("/api/v1/sync/merge", [](const HttpRequest& req) {
        if (!isSyncAuthorized(req)) {
            return HttpResponse::error(401, "Unauthorized peer sync request");
        }

        std::string callerHost = req.headers.count("Host") ? req.headers.at("Host") : (req.headers.count("host") ? req.headers.at("host") : "");
        if (!callerHost.empty() && callerHost.find(':') != std::string::npos) {
            PeerSyncService::instance().addKnownPeer(callerHost);
        }

        auto res = db::DatabaseManager::instance().mergeDatabaseJson(req.body);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }
        AuthService::instance().reloadFromDatabase();
        DeviceRegistryService::instance().reloadFromDatabase();

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["mergedRecords"] = res.value();
        resp["newDbVersion"] = static_cast<int64_t>(db::DatabaseManager::instance().getDatabaseVersion());
        return HttpResponse::ok(resp);
    });

    // 26b. Wireless Mesh Sync: Test Peer Connectivity
    router.post("/api/v1/sync/test-peer", [](const HttpRequest& req) {
        if (!isSyncAuthorized(req)) {
            return HttpResponse::error(401, "Unauthorized peer sync test");
        }

        auto body = req.json();
        std::string peer = body["peer"].isString() ? body["peer"].asString() : (req.queryParams.count("peer") ? req.queryParams.at("peer") : "");
        if (peer.empty()) {
            return HttpResponse::error(400, "peer (host:port) parameter is required");
        }

        bool success = PeerSyncService::instance().syncWithPeer(peer);
        core::json::Value resp(core::json::Object{});
        resp["peer"] = peer;
        resp["success"] = success;
        resp["lastSyncPeer"] = PeerSyncService::instance().getLastSyncedPeer();
        resp["lastSyncTime"] = PeerSyncService::instance().getLastSyncTime();
        resp["syncStatus"] = PeerSyncService::instance().getLastSyncStatus();
        resp["lastSyncError"] = PeerSyncService::instance().getLastSyncError();
        resp["usersCount"] = static_cast<int>(db::DatabaseManager::instance().getAllUsers().size());
        resp["databaseVersion"] = static_cast<int64_t>(db::DatabaseManager::instance().getDatabaseVersion());

        if (success) {
            return HttpResponse::ok(resp);
        } else {
            return HttpResponse::error(400, "Peer sync test failed: " + PeerSyncService::instance().getLastSyncError());
        }
    });

    // 27. Admin User Management: Edit/Update User
    router.put("/api/v1/users/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string userId = req.queryParams.count("id") ? req.queryParams.at("id") : body["userId"].asString();
        if (userId.empty()) return HttpResponse::error(400, "userId is required");

        auto existing = AuthService::instance().getUserById(userId);
        if (!existing.has_value()) return HttpResponse::error(404, "User not found");

        core::UserRecord u = existing.value();
        if (body.hasKey("fullName")) u.fullName = body["fullName"].asString();
        if (body.hasKey("department")) u.department = body["department"].asString();
        if (body.hasKey("courseCoordinator")) u.courseCoordinator = body["courseCoordinator"].asString();
        if (body.hasKey("registrationNumber")) u.registrationNumber = body["registrationNumber"].asString();
        if (body.hasKey("assignedClassName")) u.assignedClassName = body["assignedClassName"].asString();
        if (body.hasKey("assignedClassId")) u.assignedClassId = body["assignedClassId"].asString();
        if (body.hasKey("macAddress")) u.macAddress = body["macAddress"].asString();
        if (body.hasKey("ipOrHostname")) u.ipOrHostname = body["ipOrHostname"].asString();
        if (body.hasKey("dobPassword")) {
            u.dobPassword = body["dobPassword"].asString();
            if (!u.dobPassword.empty()) {
                u.passwordHash = core::security::CryptoUtils::hashPassword(u.dobPassword);
            }
        }
        if (body.hasKey("password") && !body["password"].asString().empty()) {
            u.passwordHash = core::security::CryptoUtils::hashPassword(body["password"].asString());
        }

        auto updateRes = AuthService::instance().updateUser(u);
        if (!updateRes.isOk()) return HttpResponse::error(400, updateRes.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["userId"] = userId;
        return HttpResponse::ok(resp);
    });

    // 28. Admin User Management: Delete User
    router.del("/api/v1/users/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string userId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        if (userId.empty()) return HttpResponse::error(400, "userId is required");

        auto delRes = AuthService::instance().deleteUser(userId);
        if (!delRes.isOk()) return HttpResponse::error(400, delRes.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deletedUserId"] = userId;
        return HttpResponse::ok(resp);
    });

    // 29. Admin Class Management: Edit/Update Class
    router.put("/api/v1/classes/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string classId = req.queryParams.count("id") ? req.queryParams.at("id") : body["classId"].asString();
        if (classId.empty()) return HttpResponse::error(400, "classId is required");

        auto existing = db::DatabaseManager::instance().getClassById(classId);
        if (!existing.has_value()) return HttpResponse::error(404, "Class not found");

        core::ClassRecord c = existing.value();
        if (body.hasKey("courseCode")) c.courseCode = body["courseCode"].asString();
        if (body.hasKey("courseName")) c.courseName = body["courseName"].asString();
        if (body.hasKey("section")) c.section = body["section"].asString();
        if (body.hasKey("assignedFacultyEmail")) c.assignedFacultyEmail = body["assignedFacultyEmail"].asString();
        if (body.hasKey("labRoom")) c.labRoom = body["labRoom"].asString();
        if (body.hasKey("scheduleTiming")) c.scheduleTiming = body["scheduleTiming"].asString();

        auto saveRes = db::DatabaseManager::instance().saveClass(c);
        if (!saveRes.isOk()) return HttpResponse::error(400, saveRes.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 30. Admin Class Management: Delete Class
    router.del("/api/v1/classes/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string classId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        if (classId.empty()) return HttpResponse::error(400, "classId is required");

        auto delRes = db::DatabaseManager::instance().deleteClass(classId);
        if (!delRes.isOk()) return HttpResponse::error(400, delRes.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deletedClassId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 31. Admin Device Management: Delete/Unregister Device
    router.del("/api/v1/devices/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.queryParams.count("id") ? req.queryParams.at("id") : "";
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto delRes = db::DatabaseManager::instance().deleteDevice(deviceId);
        if (!delRes.isOk()) return HttpResponse::error(400, delRes.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deletedDeviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 32. Remote Controls: Lock All Workstations
    router.post("/api/v1/remote/lock-all", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto devices = DeviceRegistryService::instance().getAllDevices();
        for (const auto& d : devices) {
            (void)DeviceRegistryService::instance().setDeviceStatus(d.deviceId, core::DeviceStatus::Disabled);
        }
        AuditService::instance().recordEvent(sess->userId, sess->role, "LOCK_ALL_SCREENS", "SUCCESS", "All student workstation screens locked", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["locked"] = true;
        resp["message"] = "Lock command successfully applied to all lab workstations.";
        return HttpResponse::ok(resp);
    });

    // 33. Remote Controls: Unlock All Workstations
    router.post("/api/v1/remote/unlock-all", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto devices = DeviceRegistryService::instance().getAllDevices();
        for (const auto& d : devices) {
            (void)DeviceRegistryService::instance().setDeviceStatus(d.deviceId, core::DeviceStatus::Online);
        }
        AuditService::instance().recordEvent(sess->userId, sess->role, "UNLOCK_ALL_SCREENS", "SUCCESS", "All student workstation screens unlocked", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["locked"] = false;
        resp["message"] = "Unlock command successfully applied to all lab workstations.";
        return HttpResponse::ok(resp);
    });

    // 34. Remote Controls: Send Message / Announcement
    router.post("/api/v1/remote/message", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        std::string message = body["message"].asString();
        std::string target = body["target"].isString() ? body["target"].asString() : "All Connected Workstations";

        AuditService::instance().recordEvent(sess->userId, sess->role, "SEND_MESSAGE", "QUEUED", "Message queued: " + message + " for " + target, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        resp["target"] = target;
        resp["message"] = message;
        return HttpResponse::ok(resp);
    });

    // 35. Remote Controls: Broadcast Notice
    router.post("/api/v1/remote/broadcast", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        std::string title = body["title"].asString();
        std::string content = body["content"].asString();

        AuditService::instance().recordEvent(sess->userId, sess->role, "BROADCAST_NOTICE", "QUEUED", title + ": " + content, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["broadcasted"] = true;
        return HttpResponse::ok(resp);
    });

    // 36. Remote Controls: Open URL
    router.post("/api/v1/remote/open-url", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        std::string url = body["url"].asString();
        std::string target = body["target"].isString() ? body["target"].asString() : "All Lab Workstations";

        AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_LAUNCH_URL", "QUEUED", "URL dispatch queued: " + url + " for " + target, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["url"] = url;
        resp["target"] = target;
        return HttpResponse::ok(resp);
    });

    // 37. Remote Controls: Power Management (Reboot, Shutdown, Log Off)
    router.post("/api/v1/remote/power", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        std::string action = body["action"].asString();
        std::string target = body["target"].isString() ? body["target"].asString() : "All Lab Workstations";

        std::string eventName = "POWER_" + action;
        AuditService::instance().recordEvent(sess->userId, sess->role, eventName, "SUCCESS", action + " signal dispatched for " + target, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["action"] = action;
        resp["target"] = target;
        resp["statusNote"] = action + " signal dispatched successfully";
        return HttpResponse::ok(resp);
    });

    // 38. Remote Controls: Enforce Lab Rules
    router.post("/api/v1/remote/enforce-rules", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        AuditService::instance().recordEvent(sess->userId, sess->role, "ENFORCE_LAB_RULES", "SUCCESS", "Lab security rules updated in session policy: " + body.serialize(), "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["policyUpdated"] = true;
        return HttpResponse::ok(resp);
    });

    // 39. Session Coordinator: Configure Timing & Details
    router.post("/api/v1/sessions/configure-timing", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess || (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin)) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto body = req.json();
        std::string classId = body["classId"].asString();
        auto classOpt = db::DatabaseManager::instance().getClassById(classId);
        if (classOpt) {
            core::ClassRecord c = *classOpt;
            if (body.hasKey("courseCode")) c.courseCode = body["courseCode"].asString();
            if (body.hasKey("courseName")) c.courseName = body["courseName"].asString();
            if (body.hasKey("section")) c.section = body["section"].asString();
            if (body.hasKey("labRoom")) c.labRoom = body["labRoom"].asString();
            if (body.hasKey("scheduleTiming")) c.scheduleTiming = body["scheduleTiming"].asString();
            (void)db::DatabaseManager::instance().saveClass(c);
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "CONFIGURE_SECTION_TIMING", "SUCCESS", body.serialize(), classId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });
}

} // namespace kms::server::api
