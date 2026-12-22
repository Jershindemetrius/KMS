#include "ApiController.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Constants.hpp"
#include "core/common/DateTime.hpp"
#include "core/common/Uuid.hpp"
#include "core/authentication/UserResponseDto.hpp"
#include "core/media/QoiCodec.hpp"
#include "core/logging/Logger.hpp"
#include "apps/kms-server/http/WebSocketServer.hpp"
#include "apps/kms-server/services/StreamSignalingService.hpp"
#include <algorithm>
#include <optional>
#include <set>
#include <utility>

namespace kms::server::api {

using namespace http;
using namespace services;

// Display status: staleness only overrides statuses that imply liveness
// (Online/InSession/Approved). PendingApproval, Unregistered and Disabled
// always show their stored state — otherwise devices awaiting approval read
// as Offline and admins cannot distinguish the approval queue from dead PCs.
static std::string deriveDisplayStatus(core::DeviceStatus stored,
                                       const std::chrono::system_clock::time_point& lastSeen) {
    if (stored == core::DeviceStatus::Online || stored == core::DeviceStatus::InSession ||
        stored == core::DeviceStatus::Approved) {
        auto elapsedSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now() - lastSeen).count();
        if (elapsedSec > core::constants::HEARTBEAT_TIMEOUT_SECONDS) {
            return "Offline";
        }
    }
    return std::string(core::deviceStatusToString(stored));
}

// Map a user/agent-supplied OS string to the enum. Accepts the canonical
// osTypeToString values ("Windows", "macOS", "Linux") plus common variants;
// anything else stays Unknown rather than guessing (e.g. never infer from TTL).
static core::OperatingSystemType parseOsType(const core::json::Value& body) {
    std::string osStr;
    if (body.hasKey("os") && body["os"].isString()) {
        osStr = body["os"].asString();
    } else if (body.hasKey("osType") && body["osType"].isString()) {
        osStr = body["osType"].asString();
    }
    if (osStr == "Windows" || osStr == "windows" || osStr == "WIN") return core::OperatingSystemType::Windows;
    if (osStr == "Linux" || osStr == "linux") return core::OperatingSystemType::Linux;
    if (osStr == "macOS" || osStr == "MacOS" || osStr == "macos" || osStr == "Darwin" || osStr == "darwin")
        return core::OperatingSystemType::MacOS;
    // Fallback: match distinctive substrings so free-text entries such as
    // "Windows 11 Enterprise" or "Ubuntu Linux 24.04" still classify.
    std::string lowered = osStr;
    for (char& ch : lowered) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
    }
    if (lowered.find("windows") != std::string::npos || lowered.find("microsoft") != std::string::npos)
        return core::OperatingSystemType::Windows;
    if (lowered.find("macos") != std::string::npos || lowered.find("mac os") != std::string::npos ||
        lowered.find("darwin") != std::string::npos || lowered.find("apple") != std::string::npos)
        return core::OperatingSystemType::MacOS;
    if (lowered.find("linux") != std::string::npos || lowered.find("ubuntu") != std::string::npos ||
        lowered.find("debian") != std::string::npos || lowered.find("fedora") != std::string::npos)
        return core::OperatingSystemType::Linux;
    return core::OperatingSystemType::Unknown;
}

// Resolve stream-signaling identity: prefer an authenticated user session
// (bearer or x-device-token carrying a session token); otherwise accept a
// device token that is cryptographically valid for that exact deviceId, in
// which case the caller acts as the device itself. Returns nullopt when
// neither holds — callers must answer 401. There is no unauthenticated
// "agent" fallback: a bare string grants nothing.
[[maybe_unused]] static std::optional<std::pair<std::string, core::UserRole>> resolveStreamIdentity(
    const HttpRequest& req, const std::string& deviceId) {
    std::string bearerToken = req.getBearerToken();
    std::string deviceToken = req.getHeader("x-device-token");
    if (auto sess = AuthService::instance().validateToken(bearerToken)) {
        return std::make_pair(sess->userId, sess->role);
    }
    if (auto sess = AuthService::instance().validateToken(deviceToken)) {
        return std::make_pair(sess->userId, sess->role);
    }
    if (!deviceId.empty()) {
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (devOpt && !devOpt->authToken.empty()) {
            if (!deviceToken.empty() &&
                core::security::CryptoUtils::constantTimeCompare(deviceToken, devOpt->authToken)) {
                return std::make_pair(devOpt->deviceId, core::UserRole::Student);
            }
            if (!bearerToken.empty() &&
                core::security::CryptoUtils::constantTimeCompare(bearerToken, devOpt->authToken)) {
                return std::make_pair(devOpt->deviceId, core::UserRole::Student);
            }
        }
    }
    return std::nullopt;
}

// ---- Phase 2 centralized authorization guards (KMS-D-006) ----
// Every protected route must answer 401 when the request carries no valid
// session and 403 only when the session's role is insufficient. Routing both
// cases through these helpers makes the two impossible to collapse again.
using SessionOpt = std::optional<ActiveSession>;
static std::optional<HttpResponse> denyUnlessAdmin(const SessionOpt& sess) {
    if (!sess) return HttpResponse::error(401, "Unauthorized: authentication required");
    if (sess->mustChangePassword)
        return HttpResponse::error(403, "Forbidden: Password change required before accessing system resources");
    if (sess->role != core::UserRole::Admin)
        return HttpResponse::error(403, "Forbidden: Admin privileges required");
    return std::nullopt;
}
// Staff = Admin or Faculty (faculty monitoring, remote control, class roster).
static std::optional<HttpResponse> denyUnlessStaff(const SessionOpt& sess) {
    if (!sess) return HttpResponse::error(401, "Unauthorized: authentication required");
    if (sess->mustChangePassword)
        return HttpResponse::error(403, "Forbidden: Password change required before accessing system resources");
    if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty)
        return HttpResponse::error(403, "Forbidden: Admin or Faculty privileges required");
    return std::nullopt;
}
// Phase 9: faculty fleet commands are scoped to devices the caller is
// authorized for — workstations bound to students in their owned classes or
// in their own active sessions (same rule as authorizeStreamAccess, applied
// to broadcasts instead of single streams). Admins stay fleet-wide.
// Returns nullopt for admin callers; otherwise the scoped device list
// (possibly empty, which callers report as 404, never as silent success).
static std::optional<std::vector<std::string>> facultyCommandScope(const ActiveSession& sess) {
    if (sess.role == core::UserRole::Admin) return std::nullopt;
    std::set<std::string> ids;
    for (const auto& as : SessionCoordinatorService::instance().getActiveSessions()) {
        if (as.status != core::SessionStatus::Active) continue;
        if (as.facultyId != sess.userId) continue;
        for (const auto& p : as.participants) {
            auto dev = DeviceRegistryService::instance().getUserDevice(p.studentId);
            if (dev) ids.insert(dev->deviceId);
        }
    }
    for (const auto& c : SessionCoordinatorService::instance().getClassesForFaculty(sess.userId)) {
        for (const auto& studentId : c.enrolledStudentIds) {
            auto dev = DeviceRegistryService::instance().getUserDevice(studentId);
            if (dev) ids.insert(dev->deviceId);
        }
    }
    return std::vector<std::string>(ids.begin(), ids.end());
}
// Phase 9: explicit single-device targets must exist and, for faculty, pass
// the same stream-access rule as screen/input (previously any string was
// queued blindly, including unknown or foreign devices).
static std::optional<HttpResponse> checkCommandTarget(const SessionOpt& sess, const std::string& deviceId) {
    if (deviceId.empty()) return HttpResponse::error(400, "target deviceId is required");
    auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
    if (!devOpt) return HttpResponse::error(404, "Device not registered: " + deviceId);
    if (sess && sess->role == core::UserRole::Faculty) {
        auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, sess->userId, sess->role, /*allowDisabled=*/true);
        if (!authRes.isOk()) return HttpResponse::error(403, "Forbidden: " + authRes.error());
    }
    return std::nullopt;
}
// Unified device-status vocabulary (KMS-D-011): both device update paths
// accept the same set. Revoked stays exclusive to the revoke endpoint so a
// generic update can never bypass revocation side-effects (token wipe,
// unbind, session invalidation).
static bool parseDeviceStatusValue(const std::string& s, core::DeviceStatus& out) {
    if (core::iequals(s, "Online")) { out = core::DeviceStatus::Online; return true; }
    if (core::iequals(s, "Offline")) { out = core::DeviceStatus::Offline; return true; }
    if (core::iequals(s, "InSession")) { out = core::DeviceStatus::InSession; return true; }
    if (core::iequals(s, "Approved")) { out = core::DeviceStatus::Approved; return true; }
    if (core::iequals(s, "PendingApproval")) { out = core::DeviceStatus::PendingApproval; return true; }
    if (core::iequals(s, "Disabled")) { out = core::DeviceStatus::Disabled; return true; }
    return false;
}
// Resolve a by-mac-or-id token to a canonical deviceId (KMS-D-008): try the
// registry by id first, then scan normalized MACs (macAddress + macAddresses[]).
static std::optional<std::string> resolveDeviceIdByMacOrId(const std::string& macOrId) {
    if (macOrId.empty()) return std::nullopt;
    if (DeviceRegistryService::instance().getDevice(macOrId)) return macOrId;
    const std::string want = core::normalizeMac(macOrId);
    if (want.empty()) return std::nullopt;
    for (const auto& d : DeviceRegistryService::instance().getAllDevices()) {
        if (!d.macAddress.empty() && core::normalizeMac(d.macAddress) == want) return d.deviceId;
        for (const auto& m : d.macAddresses) {
            if (core::normalizeMac(m) == want) return d.deviceId;
        }
    }
    return std::nullopt;
}

// Auto-provision a workstation device from user-form network details (MAC,
// IP/hostname) and bind it to the user. Returns the bound deviceId, or ""
// when no details were supplied or provisioning failed (best-effort: the user
// record itself is unaffected). Mirrors the bulk-import path so single-user
// creation behaves identically: register as PendingApproval, then assign
// (which approves and binds). Without this, MAC/IP typed into the student
// form only lands on the user record and never appears under Lab Workstations.
static std::string provisionDeviceFromUserDetails(const core::UserRecord& u, const std::string& actorId,
                                                    core::OperatingSystemType osHint = core::OperatingSystemType::Unknown) {
    if (u.userId.empty() || (u.macAddress.empty() && u.ipOrHostname.empty())) {
        return "";
    }
    core::DeviceInfo dev;
    dev.deviceId = core::Uuid::generateV4();
    const bool looksHostname = !u.ipOrHostname.empty() && u.ipOrHostname.find('.') == std::string::npos;
    if (looksHostname) {
        dev.hostname = u.ipOrHostname;
    } else if (!u.registrationNumber.empty()) {
        dev.hostname = "LAB-" + u.registrationNumber;
    } else {
        dev.hostname = "LAB-WS-" + dev.deviceId.substr(0, 8);
    }
    dev.currentIpAddress = (!u.ipOrHostname.empty() && !looksHostname) ? u.ipOrHostname : "";
    if (!u.macAddress.empty()) {
        dev.macAddresses = { u.macAddress };
    }
    dev.osType = osHint;
    dev.status = core::DeviceStatus::PendingApproval;
    dev.assignedSeat = u.registrationNumber;
    if (!DeviceRegistryService::instance().registerOrUpdateDevice(dev).isOk()) {
        return "";
    }
    if (!DeviceRegistryService::instance().assignDeviceToUser(dev.deviceId, u.userId, actorId).isOk()) {
        return "";
    }
    return dev.deviceId;
}

void ApiController::registerRoutes(HttpRouter& router) {
    // Phase 1 (Workstream B): Global enforcement of forced password rotation.
    // If a request carries a valid Bearer token for an account with mustChangePassword=true,
    // all endpoints are blocked with 403 Forbidden except password rotation, logout, and self status inspection.
    router.addMiddleware([](const HttpRequest& req) -> std::optional<HttpResponse> {
        std::string token = req.getBearerToken();
        if (token.empty()) {
            return std::nullopt;
        }

        if (req.path == "/api/v1/auth/change-password" ||
            req.path == "/api/v1/auth/logout" ||
            req.path == "/api/v1/auth/me" ||
            req.path == "/api/v1/health") {
            return std::nullopt;
        }

        auto sess = AuthService::instance().validateToken(token);
        if (sess && sess->mustChangePassword) {
            core::json::Value errObj(core::json::Object{});
            errObj["error"] = "Password change required before accessing system resources";
            errObj["mustChangePassword"] = true;
            return HttpResponse::json(403, errObj);
        }

        return std::nullopt;
    });

    // 1. Health Status
    router.get("/api/v1/health", [](const HttpRequest&) {
        core::json::Value val(core::json::Object{});
        val["status"] = "healthy";
        val["app"] = std::string(core::constants::APP_NAME);
        val["version"] = std::string(core::constants::APP_VERSION);
        val["onlineDevices"] = static_cast<int>(DeviceRegistryService::instance().getOnlineDeviceCount());
        val["activeSessions"] = static_cast<int>(SessionCoordinatorService::instance().getActiveSessions().size());
        val["requiresSetup"] = !AuthService::instance().hasAnyAdmin();
        val["timestamp"] = core::DateTime::nowIso8601();
        return HttpResponse::ok(val);
    });

    router.post("/api/v1/health", [](const HttpRequest&) {
        core::json::Value val(core::json::Object{});
        val["status"] = "healthy";
        val["app"] = std::string(core::constants::APP_NAME);
        val["version"] = std::string(core::constants::APP_VERSION);
        val["onlineDevices"] = static_cast<int>(DeviceRegistryService::instance().getOnlineDeviceCount());
        val["activeSessions"] = static_cast<int>(SessionCoordinatorService::instance().getActiveSessions().size());
        val["requiresSetup"] = !AuthService::instance().hasAnyAdmin();
        val["timestamp"] = core::DateTime::nowIso8601();
        return HttpResponse::ok(val);
    });

    // 1b. First-run Administrator Setup (One-time, locked once admin exists)
    router.post("/api/v1/auth/setup-admin", [](const HttpRequest& req) {
        if (!AuthService::instance().checkLoginIpRateLimit(req.clientIp)) {
            core::json::Value errObj(core::json::Object{});
            errObj["error"] = "RATE_LIMIT_EXCEEDED";
            errObj["message"] = "Too many attempts from this IP. Please wait 1 minute.";
            return HttpResponse::json(429, errObj);
        }
        if (AuthService::instance().hasAnyAdmin()) {
            return HttpResponse::error(403, "Administrator setup has already been completed. First-run setup is locked.");
        }
        auto body = req.json();
        std::string email = body["email"].isString() ? body["email"].asString() : "";
        std::string username = body["username"].isString() ? body["username"].asString() : email;
        std::string password = body["password"].isString() ? body["password"].asString() : "";
        std::string fullName = body["fullName"].isString() ? body["fullName"].asString() : "System Administrator";

        if (email.empty() || password.empty()) {
            return HttpResponse::error(400, "email and password are required for initial administrator setup");
        }

        auto res = AuthService::instance().setupInitialAdmin(email, username, password, fullName);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        AuditService::instance().recordEvent(res.value().userId, core::UserRole::Admin, "ADMIN_SETUP", "SUCCESS", "Initial administrator registered", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["message"] = "Initial administrator created successfully";
        resp["userId"] = res.value().userId;
        resp["email"] = res.value().email;
        return HttpResponse::ok(resp);
    });

    // 2. Authentication: Login
    router.post("/api/v1/auth/login", [](const HttpRequest& req) {
        // IP rate limiting: delegate to AuthService rate limiter
        if (!AuthService::instance().checkLoginIpRateLimit(req.clientIp)) {
            core::json::Value errObj(core::json::Object{});
            errObj["error"] = "RATE_LIMIT_EXCEEDED";
            errObj["message"] = "Too many login attempts from this IP. Please wait 1 minute.";
            return HttpResponse::json(429, errObj);
        }

        auto body = req.json();
        if (!body.isObject()) {
            return HttpResponse::error(400, "Malformed request body: JSON Object expected");
        }
        std::string username;
        if (body.hasKey("email") && body["email"].isString()) username = body["email"].asString();
        else if (body.hasKey("username") && body["username"].isString()) username = body["username"].asString();
        else if (body.hasKey("usernameOrEmail") && body["usernameOrEmail"].isString()) username = body["usernameOrEmail"].asString();
        std::string password = body.hasKey("password") ? body["password"].asString() : "";

        if (username.empty() || password.empty()) {
            return HttpResponse::error(400, "Email and password are required");
        }

        // Physical Device Binding & Authentication Verification
        std::string reqDeviceId = req.getHeader("x-device-id");
        if (reqDeviceId.empty() && body.hasKey("deviceId") && body["deviceId"].isString()) {
            reqDeviceId = body["deviceId"].asString();
        }
        if (reqDeviceId.empty() && body.hasKey("deviceUuid") && body["deviceUuid"].isString()) {
            reqDeviceId = body["deviceUuid"].asString();
        }
        std::string reqDeviceToken = req.getHeader("x-device-token");
        if (reqDeviceToken.empty() && body.hasKey("deviceToken") && body["deviceToken"].isString()) {
            reqDeviceToken = body["deviceToken"].asString();
        }

        // If the device token was supplied without deviceId, look up device by token
        if (reqDeviceId.empty() && !reqDeviceToken.empty()) {
            auto allDevs = DeviceRegistryService::instance().getAllDevices();
            for (const auto& d : allDevs) {
                if (!d.authToken.empty() && core::security::CryptoUtils::constantTimeCompare(d.authToken, reqDeviceToken)) {
                    reqDeviceId = d.deviceId;
                    break;
                }
            }
        }

        // Pre-validate Target User Account
        std::optional<core::UserRecord> targetUser = AuthService::instance().getUserByEmail(username);
        if (!targetUser) targetUser = AuthService::instance().getUserByUsername(username);
        if (!targetUser) targetUser = AuthService::instance().getUserByRegistrationNumber(username);

        if (targetUser) {
            if (!targetUser->isActive || targetUser->deleted) {
                AuditService::instance().recordEvent(username, targetUser->role, "LOGIN_FAILED", "FAILURE", "Account disabled", reqDeviceId, req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "ACCOUNT_DISABLED";
                errObj["message"] = "Account has been disabled or deactivated by administrator.";
                return HttpResponse::json(403, errObj);
            }
        }

        // 1. If device ID is provided, check device existence
        if (!reqDeviceId.empty()) {
            auto devOpt = DeviceRegistryService::instance().getDevice(reqDeviceId);
            if (!devOpt.has_value()) {
                AuditService::instance().recordEvent(username, targetUser ? targetUser->role : core::UserRole::Unknown, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Unknown device: " + reqDeviceId, reqDeviceId, req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                errObj["message"] = "Unknown device: " + reqDeviceId;
                return HttpResponse::json(403, errObj);
            }

            // 2. Student Role Enforcements: One student bound to specific physical workstation
            // Fail closed with a generic error: never echo the bound workstation id
            // (login-oracle / account-enumeration hardening). Phase 2 (KMS-D-019):
            // faculty and student mismatch now return the IDENTICAL code and
            // body so the response reveals nothing about the account's role or
            // binding state.
            if (targetUser && targetUser->role == core::UserRole::Student) {
                if (!targetUser->assignedDeviceId.empty() && reqDeviceId != targetUser->assignedDeviceId) {
                    AuditService::instance().recordEvent(targetUser->userId, targetUser->role, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Student " + targetUser->email + " attempted login from unauthorized device " + reqDeviceId + " (bound to " + targetUser->assignedDeviceId + ")", reqDeviceId, req.clientIp);
                    core::json::Value errObj(core::json::Object{});
                    errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                    errObj["message"] = "Invalid email or password";
                    return HttpResponse::json(403, errObj);
                }
                // Check if this physical workstation is assigned to ANOTHER active student
                if (!devOpt->currentUserId.empty() && devOpt->currentUserId != targetUser->userId) {
                    auto otherUser = db::DatabaseManager::instance().getUserById(devOpt->currentUserId);
                    if (otherUser && otherUser->isActive && !otherUser->deleted && otherUser->role == core::UserRole::Student) {
                        AuditService::instance().recordEvent(targetUser->userId, targetUser->role, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Workstation " + reqDeviceId + " is assigned to student " + otherUser->email, reqDeviceId, req.clientIp);
                        core::json::Value errObj(core::json::Object{});
                        errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                        errObj["message"] = "Forbidden: Workstation is assigned to another student.";
                        return HttpResponse::json(403, errObj);
                    }
                }
            }

            // 3. Faculty Role Enforcements (generic error: do not disclose binding).
            // Phase 2 (KMS-D-019): identical code/body as the student branch.
            if (targetUser && targetUser->role == core::UserRole::Faculty) {
                if (!targetUser->assignedDeviceId.empty() && reqDeviceId != targetUser->assignedDeviceId) {
                    AuditService::instance().recordEvent(targetUser->userId, targetUser->role, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Faculty " + targetUser->email + " attempted login from unauthorized device " + reqDeviceId, reqDeviceId, req.clientIp);
                    core::json::Value errObj(core::json::Object{});
                    errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                    errObj["message"] = "Invalid email or password";
                    return HttpResponse::json(403, errObj);
                }
            }

            // 4. Check device status (Disabled / Revoked / PendingApproval)
            if (devOpt->status == core::DeviceStatus::Disabled) {
                AuditService::instance().recordEvent(username, targetUser ? targetUser->role : core::UserRole::Unknown, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Disabled/Blocked device: " + reqDeviceId, reqDeviceId, req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_DISABLED";
                errObj["message"] = "Forbidden: Workstation is disabled or blocked by administrator.";
                return HttpResponse::json(403, errObj);
            }
            if (devOpt->status == core::DeviceStatus::Revoked || devOpt->authToken.empty()) {
                AuditService::instance().recordEvent(username, targetUser ? targetUser->role : core::UserRole::Unknown, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Revoked device: " + reqDeviceId, reqDeviceId, req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_REVOKED";
                errObj["message"] = "Forbidden: Device credentials have been revoked.";
                return HttpResponse::json(403, errObj);
            }
            if (devOpt->status == core::DeviceStatus::PendingApproval) {
                AuditService::instance().recordEvent(username, targetUser ? targetUser->role : core::UserRole::Unknown, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Pending device: " + reqDeviceId, reqDeviceId, req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_PENDING_APPROVAL";
                errObj["message"] = "Forbidden: Workstation is pending administrator approval.";
                return HttpResponse::json(403, errObj);
            }

            // 5. Cryptographic Device Token Verification (fail closed: a device
            // with a token set rejects missing as well as mismatched tokens)
            if (!devOpt->authToken.empty()) {
                if (reqDeviceToken.empty() ||
                    !core::security::CryptoUtils::constantTimeCompare(devOpt->authToken, reqDeviceToken)) {
                    AuditService::instance().recordEvent(username, targetUser ? targetUser->role : core::UserRole::Unknown, "INVALID_DEVICE_CREDENTIAL", "FAILURE", "Device token mismatch: " + reqDeviceId, reqDeviceId, req.clientIp);
                    core::json::Value errObj(core::json::Object{});
                    errObj["error"] = "INVALID_DEVICE_CREDENTIAL";
                    errObj["message"] = "Unauthorized: Invalid device authentication token";
                    return HttpResponse::json(401, errObj);
                }
            }
        } else {
            // No device presented but the account is bound to a workstation:
            // treat empty as mismatch (fail closed, generic error).
            // Phase 2 (KMS-D-019): same code/body as wrong-device branches.
            if (targetUser && !targetUser->assignedDeviceId.empty()) {
                AuditService::instance().recordEvent(targetUser->userId, targetUser->role, "UNAUTHORIZED_DEVICE_ATTEMPT", "FAILURE", "Bound account " + targetUser->email + " attempted login without device context", "", req.clientIp);
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                errObj["message"] = "Invalid email or password";
                return HttpResponse::json(403, errObj);
            }
        }

        auto res = AuthService::instance().login(username, password, 60, reqDeviceId, req.clientIp);
        if (!res.isOk()) {
            AuditService::instance().recordEvent(username, core::UserRole::Unknown, "LOGIN_FAILED", "FAILURE", res.error(), reqDeviceId, req.clientIp);
            if (res.error().find("ACTIVE_SESSION_EXISTS") != std::string::npos) {
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "ACTIVE_SESSION_EXISTS";
                // Generic message: the service string names the other
                // workstation, which must not leak to the new login attempt.
                errObj["message"] = "An active session already exists for this account. Sign out the other session or ask an administrator to intervene.";
                return HttpResponse::json(409, errObj);
            }
            // Device-binding failures stay generic: never echo which
            // workstation an account is bound to (oracle hardening).
            if (res.error().find("DEVICE_NOT_ASSIGNED") != std::string::npos) {
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "DEVICE_NOT_ASSIGNED_TO_USER";
                errObj["message"] = "Forbidden: Workstation is not assigned to this user.";
                return HttpResponse::json(403, errObj);
            }
            if (res.error().find("ACCOUNT_DISABLED") != std::string::npos) {
                core::json::Value errObj(core::json::Object{});
                errObj["error"] = "ACCOUNT_DISABLED";
                errObj["message"] = "Account has been disabled or deactivated by administrator.";
                return HttpResponse::json(403, errObj);
            }
            int code = (res.error().find("locked") != std::string::npos) ? 429 : 401;
            core::json::Value errObj(core::json::Object{});
            errObj["error"] = (code == 429) ? "ACCOUNT_LOCKED" : "INVALID_CREDENTIALS";
            errObj["message"] = res.error();
            return HttpResponse::json(code, errObj);
        }

        auto sess = res.value();

        AuditService::instance().recordEvent(sess.userId, sess.role, "LOGIN_SUCCESS", "SUCCESS", "{}", reqDeviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["token"] = sess.token;
        resp["userId"] = sess.userId;
        resp["username"] = sess.username;
        resp["role"] = std::string(core::roleToString(sess.role));
        resp["fullName"] = sess.fullName;
        resp["mustChangePassword"] = sess.mustChangePassword;
        if (targetUser && !targetUser->assignedDeviceId.empty()) {
            resp["assignedDeviceId"] = targetUser->assignedDeviceId;
        }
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
        // Self-profile fields so student/faculty panels never need the
        // Admin-only user routes for their own data.
        if (auto selfOpt = AuthService::instance().getUserById(sess->userId)) {
            resp["department"] = selfOpt->department;
            resp["registrationNumber"] = selfOpt->registrationNumber;
            resp["employeeId"] = selfOpt->employeeId;
            resp["macAddress"] = selfOpt->macAddress;
            resp["ipOrHostname"] = selfOpt->ipOrHostname;
            resp["assignedClassId"] = selfOpt->assignedClassId;
            resp["assignedClassName"] = selfOpt->assignedClassName;
            resp["assignedDeviceId"] = selfOpt->assignedDeviceId;
            resp["isActive"] = selfOpt->isActive;
        }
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
            obj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
            obj["hostname"] = d.hostname;
            obj["currentIp"] = d.currentIpAddress;
            obj["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
            std::string primMac = d.macAddress;
            if (primMac.empty() && !d.macAddresses.empty()) primMac = d.macAddresses.front();
            obj["macAddress"] = primMac;
            core::json::Value macs(core::json::Array{});
            for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
            obj["macAddresses"] = macs;
            obj["assignedLab"] = d.assignedLab;
            obj["assignedSeat"] = d.assignedSeat;
            obj["assignedUserId"] = d.currentUserId;
            obj["assignedUserRole"] = d.assignedUserRole;
            if (!d.currentUserId.empty()) {
                auto uOpt = db::DatabaseManager::instance().getUserById(d.currentUserId);
                if (uOpt) {
                    obj["assignedUserName"] = uOpt->fullName;
                    obj["assignedUserEmail"] = uOpt->email;
                    obj["assignedUserRegNo"] = uOpt->registrationNumber;
                }
            }
            obj["os"] = std::string(core::osTypeToString(d.osType));
            obj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
            obj["osVersion"] = d.osVersion;
            obj["cpuArch"] = d.cpuArchitecture;
            obj["status"] = deriveDisplayStatus(d.status, d.lastSeen);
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

    // 5b. Device Registry: Get Single Device (used by console Edit/details views)
    router.get("/api/v1/devices/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty) {
            return HttpResponse::error(403, "Forbidden: Admin or Faculty role required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt.has_value()) {
            return HttpResponse::error(404, "Device not found: " + deviceId);
        }
        const auto& d = devOpt.value();

        core::json::Value obj(core::json::Object{});
        obj["deviceId"] = d.deviceId;
        obj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
        obj["hostname"] = d.hostname;
        obj["currentIp"] = d.currentIpAddress;
        obj["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
        std::string primMac = d.macAddress;
        if (primMac.empty() && !d.macAddresses.empty()) primMac = d.macAddresses.front();
        obj["macAddress"] = primMac;
        core::json::Value macs(core::json::Array{});
        for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
        obj["macAddresses"] = macs;
        obj["assignedLab"] = d.assignedLab;
        obj["assignedSeat"] = d.assignedSeat;
        obj["assignedUserId"] = d.currentUserId;
        obj["currentUserId"] = d.currentUserId;
        obj["assignedUserRole"] = d.assignedUserRole;
        obj["os"] = std::string(core::osTypeToString(d.osType));
        obj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
        obj["osVersion"] = d.osVersion;
        obj["cpuArch"] = d.cpuArchitecture;
        obj["agentVersion"] = d.agentVersion;
        obj["status"] = deriveDisplayStatus(d.status, d.lastSeen);
        obj["lastSeen"] = core::DateTime::toIso8601(d.lastSeen);

        core::json::Value caps(core::json::Object{});
        caps["canCaptureScreen"] = d.capabilities.canCaptureScreen;
        caps["canInjectKeyboard"] = d.capabilities.canInjectKeyboard;
        caps["canInjectMouse"] = d.capabilities.canInjectMouse;
        caps["canLockScreen"] = d.capabilities.canLockScreen;
        caps["canRestrictAppSwitching"] = d.capabilities.canRestrictAppSwitching;
        caps["canBlockClipboard"] = d.capabilities.canBlockClipboard;
        obj["capabilities"] = caps;

        return HttpResponse::ok(obj);
    });

    // 6. Device Registry: Approve Device
    router.post("/api/v1/devices/:id/approve", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt.has_value()) return HttpResponse::error(404, "Device not found: " + deviceId);
        // Phase 5: terminal/blocked states cannot be approved back to life.
        if (devOpt->status == core::DeviceStatus::Revoked) {
            return HttpResponse::error(409, "Device credentials have been revoked; re-register the workstation instead");
        }
        if (devOpt->status == core::DeviceStatus::Disabled) {
            return HttpResponse::error(409, "Device is disabled; enable it before approving");
        }
        if (devOpt->status == core::DeviceStatus::Approved) {
            core::json::Value already(core::json::Object{});
            already["success"] = true;
            already["deviceId"] = deviceId;
            already["status"] = "Approved";
            return HttpResponse::ok(already);
        }
        auto res = DeviceRegistryService::instance().approveDevice(deviceId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_APPROVED", "SUCCESS", "{}", deviceId, req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 6b. Device Registry: Reject Device
    router.post("/api/v1/devices/:id/reject", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt.has_value()) return HttpResponse::error(404, "Device not found: " + deviceId);
        // Phase 5: rejecting a revoked device is meaningless; report conflict.
        if (devOpt->status == core::DeviceStatus::Revoked) {
            return HttpResponse::error(409, "Device credentials have already been revoked");
        }
        auto res = DeviceRegistryService::instance().rejectDevice(deviceId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_REJECTED", "SUCCESS", "{}", deviceId, req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 6c. Device Registry: Assign Device to User
    router.post("/api/v1/devices/:id/assign", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        auto body = req.json();
        std::string userId = body.hasKey("userId") ? body["userId"].asString() : (body.hasKey("studentId") ? body["studentId"].asString() : "");
        if (userId.empty()) {
            return HttpResponse::error(400, "userId is required for device assignment");
        }

        // Phase 5: revoked workstations cannot be (re)assigned.
        if (auto devOpt = DeviceRegistryService::instance().getDevice(deviceId)) {
            if (devOpt->status == core::DeviceStatus::Revoked) {
                return HttpResponse::error(409, "Device credentials have been revoked; re-register the workstation instead");
            }
        }
        auto res = DeviceRegistryService::instance().assignDeviceToUser(deviceId, userId, sess->userId);
        if (!res.isOk()) {
            int code = (res.error().find("Conflict") != std::string::npos) ? 409 : 400;
            return HttpResponse::error(code, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["userId"] = userId;
        return HttpResponse::ok(resp);
    });

    // 6d. Device Registry: Unassign Device
    router.post("/api/v1/devices/:id/unassign", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        auto res = DeviceRegistryService::instance().unassignDevice(deviceId, sess->userId);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 6e. Device Registry: Transfer Device
    router.post("/api/v1/devices/:id/transfer", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string fromDeviceId = req.getPathParam("id");
        if (fromDeviceId.empty() && req.queryParams.count("id")) fromDeviceId = req.queryParams.at("id");

        auto body = req.json();
        std::string userId = body.hasKey("userId") ? body["userId"].asString() : "";
        std::string targetDeviceId = body.hasKey("targetDeviceId") ? body["targetDeviceId"].asString() : (body.hasKey("toDeviceId") ? body["toDeviceId"].asString() : "");

        if (targetDeviceId.empty()) {
            return HttpResponse::error(400, "targetDeviceId is required for device transfer");
        }

        if (userId.empty()) {
            auto devOpt = DeviceRegistryService::instance().getDevice(fromDeviceId);
            if (devOpt && !devOpt->currentUserId.empty()) {
                userId = devOpt->currentUserId;
            } else {
                return HttpResponse::error(400, "userId is required when fromDevice is not currently assigned");
            }
        }

        auto res = DeviceRegistryService::instance().transferDevice(userId, fromDeviceId, targetDeviceId, sess->userId);
        if (!res.isOk()) {
            int code = (res.error().find("Conflict") != std::string::npos) ? 409 : 400;
            return HttpResponse::error(code, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["userId"] = userId;
        resp["fromDeviceId"] = fromDeviceId;
        resp["toDeviceId"] = targetDeviceId;
        return HttpResponse::ok(resp);
    });

    // 6f. Device Registry: Disable / Block Device
    auto disableDeviceHandler = [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        auto res = DeviceRegistryService::instance().disableDevice(deviceId, sess->userId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["status"] = "Disabled";
        return HttpResponse::ok(resp);
    };
    router.post("/api/v1/devices/:id/disable", disableDeviceHandler);
    router.post("/api/v1/devices/:id/block", disableDeviceHandler);
    router.post("/devices/:id/disable", disableDeviceHandler);
    router.post("/devices/:id/block", disableDeviceHandler);

    // 6g. Device Registry: Enable Device
    router.post("/api/v1/devices/:id/enable", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        // Phase 5: enabling must not resurrect revoked credentials.
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt.has_value()) return HttpResponse::error(404, "Device not found: " + deviceId);
        if (devOpt->status == core::DeviceStatus::Revoked) {
            return HttpResponse::error(409, "Device credentials have been revoked; re-register the workstation instead");
        }
        auto res = DeviceRegistryService::instance().enableDevice(deviceId, sess->userId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["status"] = "Approved";
        return HttpResponse::ok(resp);
    });

    // 6h. Device Registry: Revoke Device Credentials
    router.post("/api/v1/devices/:id/revoke", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        auto res = DeviceRegistryService::instance().revokeDevice(deviceId, sess->userId);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["status"] = "Revoked";
        return HttpResponse::ok(resp);
    });

    // 6i. Device Registry: List Available / Unassigned Devices
    auto availableDevicesHandler = [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto devs = DeviceRegistryService::instance().getAvailableDevices();
        core::json::Value arr(core::json::Array{});
        for (const auto& d : devs) {
            core::json::Value obj(core::json::Object{});
            obj["deviceId"] = d.deviceId;
            obj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
            obj["hostname"] = d.hostname;
            std::string primMac = d.macAddress;
            if (primMac.empty() && !d.macAddresses.empty()) primMac = d.macAddresses.front();
            obj["macAddress"] = primMac;
            { core::json::Value macs(core::json::Array{}); // alias (KMS-D-014)
              for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
              obj["macAddresses"] = macs; }
            obj["currentIp"] = d.currentIpAddress;
            obj["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
            obj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
            obj["os"] = std::string(core::osTypeToString(d.osType));
            obj["status"] = std::string(core::deviceStatusToString(d.status));
            obj["assignedLab"] = d.assignedLab;
            obj["assignedSeat"] = d.assignedSeat;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["devices"] = arr;
        resp["total"] = static_cast<int>(devs.size());
        return HttpResponse::ok(resp);
    };
    router.get("/api/v1/devices/available", availableDevicesHandler);
    router.get("/api/v1/devices/unassigned", availableDevicesHandler);

    // 6j. Device Registry: List Assigned Devices
    router.get("/api/v1/devices/assigned", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto devs = DeviceRegistryService::instance().getAssignedDevices();
        core::json::Value arr(core::json::Array{});
        for (const auto& d : devs) {
            core::json::Value obj(core::json::Object{});
            obj["deviceId"] = d.deviceId;
            obj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
            obj["hostname"] = d.hostname;
            std::string primMac = d.macAddress;
            if (primMac.empty() && !d.macAddresses.empty()) primMac = d.macAddresses.front();
            obj["macAddress"] = primMac;
            { core::json::Value macs(core::json::Array{}); // alias (KMS-D-014)
              for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
              obj["macAddresses"] = macs; }
            obj["currentIp"] = d.currentIpAddress;
            obj["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
            obj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
            obj["os"] = std::string(core::osTypeToString(d.osType));
            obj["status"] = std::string(core::deviceStatusToString(d.status));
            obj["assignedUserId"] = d.currentUserId;
            obj["assignedUserRole"] = d.assignedUserRole;
            auto uOpt = db::DatabaseManager::instance().getUserById(d.currentUserId);
            if (uOpt) {
                obj["assignedUserName"] = uOpt->fullName;
                obj["assignedUserEmail"] = uOpt->email;
                obj["assignedUserRegNo"] = uOpt->registrationNumber;
            }
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["devices"] = arr;
        resp["total"] = static_cast<int>(devs.size());
        return HttpResponse::ok(resp);
    });

    // 6k. User Device Lookup: GET /api/v1/users/:id/device
    router.get("/api/v1/users/:id/device", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string userId = req.getPathParam("id");
        if (userId.empty() && req.queryParams.count("id")) userId = req.queryParams.at("id");

        if (sess->role != core::UserRole::Admin && sess->role != core::UserRole::Faculty && sess->userId != userId) {
            return HttpResponse::error(403, "Forbidden");
        }

        auto devOpt = DeviceRegistryService::instance().getUserDevice(userId);
        if (!devOpt.has_value()) {
            return HttpResponse::error(404, "No device assigned to user: " + userId);
        }

        const auto& d = devOpt.value();
        core::json::Value resp(core::json::Object{});
        resp["deviceId"] = d.deviceId;
        resp["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
        resp["hostname"] = d.hostname;
        std::string primMac = d.macAddress;
        if (primMac.empty() && !d.macAddresses.empty()) primMac = d.macAddresses.front();
        resp["macAddress"] = primMac;
        { core::json::Value macs(core::json::Array{});
          for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
          resp["macAddresses"] = macs; } // alias (KMS-D-014)
        resp["currentIp"] = d.currentIpAddress;
        resp["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
        resp["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
        resp["status"] = std::string(core::deviceStatusToString(d.status));
        resp["assignedUserId"] = d.currentUserId;
        return HttpResponse::ok(resp);
    });

    // 7. Academic Classes: List
    router.get("/api/v1/classes", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }

        std::vector<ClassRecord> classes;
        if (sess->role == core::UserRole::Faculty) {
            classes = SessionCoordinatorService::instance().getClassesForFaculty(sess->userId);
        } else if (sess->role == core::UserRole::Admin) {
            classes = SessionCoordinatorService::instance().getAllClasses();
        } else if (sess->role == core::UserRole::Student) {
            auto stuOpt = AuthService::instance().getUserById(sess->userId);
            if (stuOpt && !stuOpt->assignedClassId.empty()) {
                auto clOpt = SessionCoordinatorService::instance().getClassById(stuOpt->assignedClassId);
                if (clOpt.has_value()) {
                    classes.push_back(clOpt.value());
                }
            }
        } else {
            return HttpResponse::error(403, "Forbidden: Unknown role");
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
            core::json::Value stArr(core::json::Array{});
            for (const auto& s : c.enrolledStudentIds) {
                stArr.push_back(core::json::Value(s));
            }
            obj["enrolledStudentIds"] = stArr;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["classes"] = arr;
        return HttpResponse::ok(resp);
    });

    // 7a-2. Academic Classes: Get Single Class
    router.get("/api/v1/classes/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string classId = req.getPathParam("id");
        if (classId.empty() && req.queryParams.count("id")) classId = req.queryParams.at("id");

        auto classOpt = SessionCoordinatorService::instance().getClassById(classId);
        if (!classOpt.has_value()) {
            return HttpResponse::error(404, "Class not found: " + classId);
        }

        const auto& c = classOpt.value();
        if (sess->role == core::UserRole::Faculty) {
            if (c.assignedFacultyId != sess->userId && !core::iequals(c.assignedFacultyEmail, sess->email)) {
                return HttpResponse::error(403, "Forbidden: Cannot access another faculty's class");
            }
        } else if (sess->role == core::UserRole::Student) {
            auto stuOpt = AuthService::instance().getUserById(sess->userId);
            std::string stuClassId = stuOpt ? stuOpt->assignedClassId : "";
            if (stuClassId != classId) {
                return HttpResponse::error(403, "Forbidden: Cannot access another class");
            }
        } else if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden");
        }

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
        core::json::Value stArr(core::json::Array{});
        for (const auto& s : c.enrolledStudentIds) {
            stArr.push_back(core::json::Value(s));
        }
        obj["enrolledStudentIds"] = stArr;

        core::json::Value resp(core::json::Object{});
        resp["class"] = obj;
        return HttpResponse::ok(resp);
    });

    // 7b. Academic Classes: Create Class
    router.post("/api/v1/classes", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string courseCode = body["courseCode"].asString();
        std::string courseName = body["courseName"].asString();
        if (courseCode.empty() || courseName.empty()) {
            return HttpResponse::error(400, "courseCode and courseName are required");
        }

        auto sanitizeIdPart = [](std::string_view in) {
            std::string out;
            for (char ch : in) {
                if (std::isalnum(static_cast<unsigned char>(ch))) {
                    out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
                } else if (ch == '-' || ch == '_') {
                    out.push_back('-');
                }
            }
            return out.empty() ? "DEFAULT" : out;
        };

        std::string section = body["section"].isString() ? body["section"].asString() : "Section A";
        std::string cleanCourse = sanitizeIdPart(courseCode);
        std::string cleanSection = sanitizeIdPart(section);
        std::string classId = body["classId"].isString() ? sanitizeIdPart(body["classId"].asString()) : ("CLS-" + cleanCourse + "-" + cleanSection);

        core::ClassRecord c;
        c.classId = classId;
        c.courseCode = courseCode;
        c.courseName = courseName;
        c.section = section;
        c.labRoom = body["labRoom"].isString() ? body["labRoom"].asString() : "";
        c.scheduleTiming = body["scheduleTiming"].isString() ? body["scheduleTiming"].asString() : (body["timing"].isString() ? body["timing"].asString() : "");
        c.academicYear = body["academicYear"].isString() ? body["academicYear"].asString() : "2026-2027";
        c.semester = body["semester"].asInt(6);
        c.assignedFacultyEmail = body["assignedFacultyEmail"].isString() ? body["assignedFacultyEmail"].asString() : "";
        c.assignedFacultyName = body["assignedFacultyName"].isString() ? body["assignedFacultyName"].asString() : "";
        c.assignedFacultyId = body["assignedFacultyId"].isString() ? body["assignedFacultyId"].asString() : "";

        auto res = SessionCoordinatorService::instance().createClass(c, sess->userId, sess->role);
        if (!res.isOk()) {
            int code = (res.error().find("already exists") != std::string::npos) ? 409 : 400;
            return HttpResponse::error(code, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 7c. Academic Classes: Assign Faculty to Class
    router.post("/api/v1/classes/:id/faculty", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string classId = req.getPathParam("id");
        auto body = req.json();
        std::string facultyId = body["facultyId"].isString() ? body["facultyId"].asString() : "";
        std::string facultyEmail = body["facultyEmail"].isString() ? body["facultyEmail"].asString() : "";
        std::string facultyIdentifier = !facultyId.empty() ? facultyId : facultyEmail;

        if (facultyIdentifier.empty()) {
            return HttpResponse::error(400, "facultyId or facultyEmail is required");
        }

        auto assignRes = SessionCoordinatorService::instance().assignFacultyToClass(classId, facultyIdentifier, sess->userId, sess->role);
        if (!assignRes.isOk()) {
            int code = (assignRes.error().find("not found") != std::string::npos) ? 404 : 400;
            return HttpResponse::error(code, "Failed to assign faculty: " + assignRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        resp["facultyId"] = facultyIdentifier;
        return HttpResponse::ok(resp);
    });

    // 7c-2. Academic Classes: Remove Faculty from Class
    router.del("/api/v1/classes/:id/faculty", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string classId = req.getPathParam("id");
        auto remRes = SessionCoordinatorService::instance().removeFacultyFromClass(classId, sess->userId, sess->role);
        if (!remRes.isOk()) {
            return HttpResponse::error(400, remRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 7d. Academic Classes: Get Enrolled Students
    router.get("/api/v1/classes/:id/students", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string classId = req.getPathParam("id");
        auto classOpt = SessionCoordinatorService::instance().getClassById(classId);
        if (!classOpt.has_value()) {
            return HttpResponse::error(404, "Class not found: " + classId);
        }

        const auto& c = classOpt.value();
        if (sess->role == core::UserRole::Faculty) {
            if (c.assignedFacultyId != sess->userId && !core::iequals(c.assignedFacultyEmail, sess->email)) {
                return HttpResponse::error(403, "Forbidden: Cannot access student roster of another faculty's class");
            }
        } else if (sess->role == core::UserRole::Student) {
            auto stuOpt = AuthService::instance().getUserById(sess->userId);
            std::string stuClassId = stuOpt ? stuOpt->assignedClassId : "";
            if (stuClassId != classId) {
                return HttpResponse::error(403, "Forbidden: Cannot access other student rosters");
            }
        } else if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden");
        }

        core::json::Value studentsArr(core::json::Array{});
        for (const auto& sId : c.enrolledStudentIds) {
            auto uOpt = db::DatabaseManager::instance().getUserById(sId);
            if (!uOpt) uOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(sId);
            if (!uOpt) uOpt = db::DatabaseManager::instance().getUserByUsername(sId);
            if (!uOpt) uOpt = db::DatabaseManager::instance().getUserByEmail(sId);

            if (uOpt.has_value() && !uOpt->deleted) {
                core::json::Value sObj(core::json::Object{});
                sObj["userId"] = uOpt->userId;
                sObj["registrationNumber"] = uOpt->registrationNumber;
                sObj["fullName"] = uOpt->fullName;
                sObj["email"] = uOpt->email;
                sObj["department"] = uOpt->department;
                sObj["macAddress"] = uOpt->macAddress;
                sObj["ipOrHostname"] = uOpt->ipOrHostname;
                sObj["isActive"] = uOpt->isActive;
                studentsArr.push_back(sObj);
            }
        }

        core::json::Value resp(core::json::Object{});
        resp["classId"] = classId;
        resp["count"] = static_cast<int>(studentsArr.asArray().size());
        resp["students"] = studentsArr;
        return HttpResponse::ok(resp);
    });

    // 7e. Academic Classes: Get Eligible Students
    router.get("/api/v1/classes/:id/eligible-students", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string classId = req.getPathParam("id");
        auto list = SessionCoordinatorService::instance().getEligibleStudents(classId, sess->userId, sess->role);

        core::json::Value arr(core::json::Array{});
        for (const auto& item : list) {
            core::json::Value obj(core::json::Object{});
            obj["userId"] = item.userId;
            obj["registrationNumber"] = item.registrationNumber;
            obj["fullName"] = item.fullName;
            obj["email"] = item.email;
            obj["isAssignedToThisClass"] = item.isAssignedToThisClass;
            obj["isAssignedElsewhere"] = item.isAssignedElsewhere;
            obj["currentClassId"] = item.currentClassId;
            obj["currentClassName"] = item.currentClassName;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["classId"] = classId;
        resp["eligibleStudents"] = arr;
        return HttpResponse::ok(resp);
    });

    // 7f. Academic Classes: Assign Student to Class (Enforcing One-Student-One-Class Rule)
    router.post("/api/v1/classes/:id/students", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string classId = req.getPathParam("id");
        auto body = req.json();
        std::string studentId = body["studentId"].isString() ? body["studentId"].asString() : "";
        if (studentId.empty() && body["email"].isString()) studentId = body["email"].asString();
        if (studentId.empty() && body["registrationNumber"].isString()) studentId = body["registrationNumber"].asString();

        if (studentId.empty()) {
            return HttpResponse::error(400, "studentId is required");
        }

        auto assignRes = SessionCoordinatorService::instance().assignStudentToClass(classId, studentId, sess->userId, sess->role);
        if (assignRes.status == AssignStudentResult::Status::AlreadyAssignedConflict) {
            core::json::Value errObj(core::json::Object{});
            errObj["error"] = "STUDENT_ALREADY_ASSIGNED";
            errObj["message"] = "Student is already assigned to another class.";
            errObj["studentId"] = assignRes.studentId;
            errObj["studentEmail"] = assignRes.studentEmail;
            errObj["currentClassId"] = assignRes.currentClassId;
            errObj["currentClassName"] = assignRes.currentClassName;
            return HttpResponse::json(409, errObj);
        } else if (assignRes.status == AssignStudentResult::Status::ClassNotFound) {
            return HttpResponse::error(404, assignRes.message);
        } else if (assignRes.status == AssignStudentResult::Status::StudentNotFound) {
            return HttpResponse::error(404, assignRes.message);
        } else if (assignRes.status == AssignStudentResult::Status::InvalidRole) {
            return HttpResponse::error(400, assignRes.message);
        } else if (assignRes.status == AssignStudentResult::Status::Forbidden) {
            return HttpResponse::error(403, assignRes.message);
        } else if (assignRes.status == AssignStudentResult::Status::DatabaseError) {
            return HttpResponse::error(500, assignRes.message);
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        resp["studentId"] = assignRes.studentId;
        resp["studentEmail"] = assignRes.studentEmail;
        resp["status"] = (assignRes.status == AssignStudentResult::Status::IdempotentOk) ? "ALREADY_ENROLLED" : "ENROLLED";
        return HttpResponse::ok(resp);
    });

    // 7g. Academic Classes: Remove Student from Class
    router.del("/api/v1/classes/:id/students/:studentId", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string classId = req.getPathParam("id");
        std::string studentId = req.getPathParam("studentId");
        if (studentId.empty()) return HttpResponse::error(400, "studentId is required");

        auto remRes = SessionCoordinatorService::instance().removeStudentFromClass(classId, studentId, sess->userId, sess->role);
        if (!remRes.isOk()) {
            return HttpResponse::error(400, remRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        resp["removedStudentId"] = studentId;
        return HttpResponse::ok(resp);
    });

    // 7h. Academic Classes: Preview Roster Import
    router.post("/api/v1/classes/:id/roster/preview", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string classId = req.getPathParam("id");
        // Phase 5: an unknown class or a foreign class must not preview as an
        // empty (all-zero) result — answer 404/403 so callers can tell a bad
        // target from an empty CSV.
        {
            auto clsOpt = SessionCoordinatorService::instance().getClassById(classId);
            if (!clsOpt.has_value()) {
                return HttpResponse::error(404, "Class not found: " + classId);
            }
            if (sess->role == core::UserRole::Faculty &&
                clsOpt->assignedFacultyId != sess->userId) {
                return HttpResponse::error(403, "Forbidden: faculty may only preview rosters for their own classes");
            }
        }
        std::string csvData;
        if (req.headers.count("content-type") && req.headers.at("content-type").find("application/json") != std::string::npos) {
            auto body = req.json();
            if (body.hasKey("csv")) csvData = body["csv"].asString();
            else if (body.hasKey("studentIds") && body["studentIds"].isArray()) {
                for (const auto& item : body["studentIds"].asArray()) {
                    if (item.isString()) csvData += item.asString() + "\n";
                }
            }
        } else {
            csvData = req.body;
        }

        auto preview = SessionCoordinatorService::instance().previewRosterImport(classId, csvData, sess->userId, sess->role);

        core::json::Value resp(core::json::Object{});
        resp["total"] = static_cast<int>(preview.totalRows);
        resp["valid"] = static_cast<int>(preview.validCount);
        resp["alreadyAssignedElsewhere"] = static_cast<int>(preview.alreadyAssignedCount);
        resp["notFound"] = static_cast<int>(preview.notFoundCount);
        resp["invalidRole"] = static_cast<int>(preview.invalidRoleCount);
        resp["duplicate"] = static_cast<int>(preview.duplicateCount);
        resp["inactive"] = static_cast<int>(preview.inactiveCount);

        core::json::Value itemsArr(core::json::Array{});
        for (const auto& item : preview.items) {
            core::json::Value it(core::json::Object{});
            it["identifier"] = item.identifier;
            it["studentId"] = item.studentId;
            it["studentName"] = item.studentName;
            it["studentEmail"] = item.studentEmail;
            it["registrationNumber"] = item.registrationNumber;
            it["status"] = item.status;
            it["currentClassId"] = item.currentClassId;
            it["currentClassName"] = item.currentClassName;
            itemsArr.push_back(it);
        }
        resp["items"] = itemsArr;
        return HttpResponse::ok(resp);
    });

    // 7i. Academic Classes: Bulk Student Assignment / Commit
    // 7i. Academic Classes: Bulk Student Assignment / Roster Import Commit.
    // Phase 2 (KMS-D-001): this is the SINGLE canonical handler for both
    //   POST /api/v1/classes/:id/roster/import  (CSV import, GUI roster flow)
    //   POST /api/v1/classes/:id/students/bulk  (explicit id list)
    // A second registration of /roster/import used to shadow this handler at
    // startup (HttpRouter now throws on duplicates). The response carries
    // both the GUI roster schema (assigned/skippedAlreadyAssigned/notFound/
    // invalidRole/duplicates/inactive/assignedStudentIds, as parsed by
    // KmsApiClient::commitRosterCsv) and the legacy bulk keys
    // (totalRows/importedCount/skippedCount/failedCount/errors).
    auto bulkStudentAssignHandler = [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string classId = req.getPathParam("id");
        auto clsOpt = SessionCoordinatorService::instance().getClassById(classId);
        if (!clsOpt) {
            return HttpResponse::error(404, "Class not found: " + classId);
        }
        if (sess->role == core::UserRole::Faculty &&
            clsOpt->assignedFacultyId != sess->userId &&
            !core::iequals(clsOpt->assignedFacultyEmail, sess->email)) {
            return HttpResponse::error(403, "Forbidden: faculty may only import rosters for their own classes");
        }
        std::vector<std::string> validIds;
        // Preview breakdown for CSV-sourced imports (empty for id lists).
        size_t pvTotal = 0, pvValid = 0, pvAssigned = 0, pvNotFound = 0;
        size_t pvInvalidRole = 0, pvDuplicate = 0, pvInactive = 0;

        auto collectValid = [&validIds](const RosterPreviewResult& pv) {
            for (const auto& it : pv.items) {
                if (it.status == "VALID") {
                    validIds.push_back(it.studentId.empty() ? it.identifier : it.studentId);
                }
            }
        };

        if (req.headers.count("content-type") && req.headers.at("content-type").find("application/json") != std::string::npos) {
            auto body = req.json();
            if (body.hasKey("studentIds") && body["studentIds"].isArray()) {
                for (const auto& s : body["studentIds"].asArray()) {
                    if (s.isString()) validIds.push_back(s.asString());
                }
            } else if (body.hasKey("identifiers") && body["identifiers"].isArray()) {
                for (const auto& s : body["identifiers"].asArray()) {
                    if (s.isString()) validIds.push_back(s.asString());
                }
            } else if (body.hasKey("csv")) {
                auto preview = SessionCoordinatorService::instance().previewRosterImport(classId, body["csv"].asString(), sess->userId, sess->role);
                pvTotal = preview.totalRows; pvValid = preview.validCount;
                pvAssigned = preview.alreadyAssignedCount; pvNotFound = preview.notFoundCount;
                pvInvalidRole = preview.invalidRoleCount; pvDuplicate = preview.duplicateCount;
                pvInactive = preview.inactiveCount;
                collectValid(preview);
            } else if (body.hasKey("csvData")) {
                auto preview = SessionCoordinatorService::instance().previewRosterImport(classId, body["csvData"].asString(), sess->userId, sess->role);
                pvTotal = preview.totalRows; pvValid = preview.validCount;
                pvAssigned = preview.alreadyAssignedCount; pvNotFound = preview.notFoundCount;
                pvInvalidRole = preview.invalidRoleCount; pvDuplicate = preview.duplicateCount;
                pvInactive = preview.inactiveCount;
                collectValid(preview);
            }
        } else {
            auto preview = SessionCoordinatorService::instance().previewRosterImport(classId, req.body, sess->userId, sess->role);
            pvTotal = preview.totalRows; pvValid = preview.validCount;
            pvAssigned = preview.alreadyAssignedCount; pvNotFound = preview.notFoundCount;
            pvInvalidRole = preview.invalidRoleCount; pvDuplicate = preview.duplicateCount;
            pvInactive = preview.inactiveCount;
            collectValid(preview);
        }
        (void)pvValid;

        if (validIds.empty() && pvTotal == 0) {
            return HttpResponse::error(400, "Empty or invalid roster import payload");
        }

        auto commitRes = SessionCoordinatorService::instance().commitRosterImport(classId, validIds, sess->userId, sess->role);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        // GUI roster schema (KmsApiClient::commitRosterCsv).
        resp["assigned"] = static_cast<int>(commitRes.importedCount);
        resp["skippedAlreadyAssigned"] = static_cast<int>(pvAssigned + commitRes.skippedCount);
        resp["notFound"] = static_cast<int>(pvNotFound);
        resp["invalidRole"] = static_cast<int>(pvInvalidRole);
        resp["duplicates"] = static_cast<int>(pvDuplicate);
        resp["inactive"] = static_cast<int>(pvInactive);
        // Legacy bulk keys (kept for backward compatibility).
        resp["totalRows"] = static_cast<int>(commitRes.totalRows);
        resp["importedCount"] = static_cast<int>(commitRes.importedCount);
        resp["skippedCount"] = static_cast<int>(commitRes.skippedCount);
        resp["failedCount"] = static_cast<int>(commitRes.failedCount);
        core::json::Value errArr(core::json::Array{});
        for (const auto& msg : commitRes.errorMessages) {
            errArr.push_back(core::json::Value(msg));
        }
        resp["errors"] = errArr;
        if (commitRes.failedCount == 0) {
            core::json::Value idsArr(core::json::Array{});
            for (const auto& id : validIds) idsArr.push_back(core::json::Value(id));
            resp["assignedStudentIds"] = idsArr;
        }
        return HttpResponse::ok(resp);
    };

    router.post("/api/v1/classes/:id/roster/import", bulkStudentAssignHandler);
    router.post("/api/v1/classes/:id/students/bulk", bulkStudentAssignHandler);

    // 7j. Students: Explicit Transfer between Classes
    router.post("/api/v1/students/:id/transfer", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required to transfer students");
        }

        std::string studentId = req.getPathParam("id");
        auto body = req.json();
        std::string targetClassId = body["targetClassId"].isString() ? body["targetClassId"].asString() : "";
        if (targetClassId.empty()) {
            return HttpResponse::error(400, "targetClassId is required");
        }

        auto transferRes = SessionCoordinatorService::instance().transferStudentClass(studentId, targetClassId, sess->userId, sess->role);
        if (!transferRes.isOk()) {
            return HttpResponse::error(400, transferRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["studentId"] = studentId;
        resp["targetClassId"] = targetClassId;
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
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Faculty privileges required");
        }

        auto body = req.json();
        std::string classId = body["classId"].asString();
        std::string title = body["title"].asString();
        if (classId.empty()) {
            return HttpResponse::error(400, "classId is required to start a session");
        }
        // Phase 5: one active session per class — concurrent starts conflict.
        for (const auto& active : SessionCoordinatorService::instance().getActiveSessions()) {
            if (active.classId == classId) {
                core::json::Value conflict(core::json::Object{});
                conflict["error"] = "SESSION_ALREADY_ACTIVE";
                conflict["message"] = "An active session already exists for this class";
                conflict["sessionId"] = active.sessionId;
                return HttpResponse::json(409, conflict);
            }
        }

        core::LabSessionPolicy policy;
        policy.screenMonitoringEnabled = body["screenMonitoring"].asBool(true);
        policy.remoteControl = body["allowRemoteControl"].asBool(false) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
        policy.appSwitching = body["blockAppSwitching"].asBool(false) ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
        policy.clipboardAccess = body["blockClipboard"].asBool(false) ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;

        // Focus mode settings
        if (body.hasKey("focusMode")) policy.focusModeEnabled = body["focusMode"].asBool(false);
        if (body.hasKey("focusWidth")) {
            int fw = body["focusWidth"].asInt(core::constants::FOCUS_WIDTH_DEFAULT);
            if (fw < 160) fw = 160;
            if (fw > core::constants::FOCUS_WIDTH_MAX) fw = core::constants::FOCUS_WIDTH_MAX;
            policy.focusWidth = fw;
        }
        if (body.hasKey("focusHeight")) {
            int fh = body["focusHeight"].asInt(core::constants::FOCUS_HEIGHT_DEFAULT);
            if (fh < 144) fh = 144;
            if (fh > core::constants::FOCUS_HEIGHT_MAX) fh = core::constants::FOCUS_HEIGHT_MAX;
            policy.focusHeight = fh;
        }
        if (body.hasKey("focusFps")) {
            int ff = body["focusFps"].asInt(core::constants::FOCUS_FPS_DEFAULT);
            if (ff < core::constants::FOCUS_FPS_MIN) ff = core::constants::FOCUS_FPS_MIN;
            if (ff > core::constants::FOCUS_FPS_MAX) ff = core::constants::FOCUS_FPS_MAX;
            policy.focusFps = ff;
        }

        auto res = SessionCoordinatorService::instance().startSession(classId, sess->userId, title, policy);
        if (!res.isOk()) {
            int code = (res.error().find("Forbidden") != std::string::npos) ? 403 : 400;
            return HttpResponse::error(code, res.error());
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
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Faculty privileges required");
        }

        std::string sessionId = req.getPathParam("id");
        if (sessionId.empty() && req.queryParams.count("id")) sessionId = req.queryParams.at("id");
        // Phase 5: report the real outcome — 404 unknown, 409 already ended,
        // 403 not yours (previously everything was 404).
        {
            bool found = false, completed = false;
            for (const auto& s : SessionCoordinatorService::instance().getAllSessions()) {
                if (s.sessionId == sessionId) {
                    found = true;
                    completed = (s.status != core::SessionStatus::Active);
                    break;
                }
            }
            if (!found) return HttpResponse::error(404, "Session not found: " + sessionId);
            if (completed) return HttpResponse::error(409, "Session has already ended");
        }
        auto res = SessionCoordinatorService::instance().endSession(sessionId, sess->userId);
        if (!res.isOk()) {
            int code = 400;
            if (res.error().find("Forbidden") != std::string::npos) code = 403;
            else if (res.error().find("not found") != std::string::npos) code = 404;
            return HttpResponse::error(code, res.error());
        }

        // Phase 9: session end restores workstations — queue unlock +
        // restriction-clear so temporary exam locks do not survive the exam.
        // Agents also self-restore on the next policy-less heartbeat.
        {
            for (const auto& s : SessionCoordinatorService::instance().getAllSessions()) {
                if (s.sessionId != sessionId) continue;
                for (const auto& p : s.participants) {
                    std::string devId = p.deviceId;
                    if ((devId.empty() || devId == "unassigned-provisional") && !p.studentId.empty()) {
                        auto dev = DeviceRegistryService::instance().getUserDevice(p.studentId);
                        if (dev) devId = dev->deviceId;
                    }
                    if (devId.empty() || devId == "unassigned-provisional") continue;
                    if (!DeviceRegistryService::instance().getDevice(devId)) continue;
                    DeviceRegistryService::instance().queueCommand(devId, "unlock", "{}");
                    DeviceRegistryService::instance().queueCommand(devId, "restore_normal", "{}");
                    (void)DeviceRegistryService::instance().setDeviceStatus(devId, core::DeviceStatus::Online);
                }
                break;
            }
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
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        // Phase 5: support ?limit=N (default 50, cap 500) and ?search=text so
        // the console audit tab can page and filter without refetching.
        size_t limit = 50;
        if (req.queryParams.count("limit")) {
            try {
                int asked = std::stoi(req.queryParams.at("limit"));
                if (asked > 0) limit = static_cast<size_t>((std::min)(asked, 500));
            } catch (...) {}
        }
        std::string search;
        if (req.queryParams.count("search")) search = req.queryParams.at("search");
        if (search.empty() && req.queryParams.count("q")) search = req.queryParams.at("q");

        auto logs = search.empty() ? AuditService::instance().getRecentEvents(limit)
                                   : AuditService::instance().searchEvents(search);
        if (!search.empty() && logs.size() > limit) logs.resize(limit);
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

    // 11b. Audit Logs: Record Event (GUI endpoint for recording audit events).
    // Phase 2 (KMS-D-018): actor identity is server-stamped from the session.
    // Caller-supplied userId/role/clientIp used to be stored verbatim,
    // letting any admin token forge audit attribution. Only action/outcome/
    // details/target are accepted from the client now.
    router.post("/api/v1/audit/events", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessAdmin(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string action = body["action"].isString() ? body["action"].asString() : "";
        std::string outcome = body["outcome"].isString() ? body["outcome"].asString() : "SUCCESS";
        std::string details = body["details"].isString() ? body["details"].asString() : "";
        std::string resourceId = body["resourceId"].isString() ? body["resourceId"].asString() : "";
        if (resourceId.empty() && body["targetDeviceId"].isString()) resourceId = body["targetDeviceId"].asString();

        if (action.empty()) {
            return HttpResponse::error(400, "action is required for audit event");
        }
        if (action.size() > 128) {
            return HttpResponse::error(400, "action must be at most 128 characters");
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, action, outcome, details, resourceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["message"] = "Audit event recorded successfully";
        return HttpResponse::ok(resp);
    });

    // 12. User Management: List Users (with optional role filter)
    router.get("/api/v1/users", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        // Support ?role=Admin|Faculty|Student filter
        std::string roleFilter = req.getQueryParam("role");
        core::UserRole filterRole = core::UserRole::Unknown;
        if (!roleFilter.empty()) {
            if (core::iequals(roleFilter, "Admin")) filterRole = core::UserRole::Admin;
            else if (core::iequals(roleFilter, "Faculty")) filterRole = core::UserRole::Faculty;
            else if (core::iequals(roleFilter, "Student")) filterRole = core::UserRole::Student;
        }

        auto users = AuthService::instance().getAllUsers();
        core::json::Value arr(core::json::Array{});
        for (const auto& u : users) {
            if (u.deleted) continue;
            if (filterRole != core::UserRole::Unknown && u.role != filterRole) continue;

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
            obj["assignedDeviceId"] = dto.assignedDeviceId;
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

    // 12a. User Management: Get Single User by ID
    router.get("/api/v1/users/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string userId = req.getPathParam("id");
        auto userOpt = AuthService::instance().getUserById(userId);
        if (!userOpt) {
            return HttpResponse::error(404, "User not found");
        }

        auto u = userOpt.value();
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
        obj["assignedDeviceId"] = dto.assignedDeviceId;
        obj["isActive"] = dto.isActive;

        return HttpResponse::ok(obj);
    });

    // 12c. User Management: Get User by Email
    router.get("/api/v1/users/email/:email", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized or session expired");
        }

        std::string email = req.getPathParam("email");
        // Admins may look up anyone; everyone else only themselves.
        if (sess->role != core::UserRole::Admin &&
            !core::iequals(email, sess->email) && !core::iequals(email, sess->username)) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }
        auto userOpt = AuthService::instance().getUserByEmail(email);
        if (!userOpt) {
            return HttpResponse::error(404, "User not found");
        }

        auto u = userOpt.value();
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
        obj["macAddress"] = u.macAddress;
        obj["ipOrHostname"] = u.ipOrHostname;
        obj["assignedClassId"] = dto.assignedClassId;
        obj["assignedClassName"] = dto.assignedClassName;
        obj["assignedDeviceId"] = u.assignedDeviceId;
        obj["isActive"] = dto.isActive;

        return HttpResponse::ok(obj);
    });

    // 12b. User Management: Create User
    router.post("/api/v1/users", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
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

        std::string initialPassword = body.hasKey("initialPassword") ? body["initialPassword"].asString() : (body.hasKey("password") ? body["password"].asString() : "");
        std::string temporaryPassword;
        std::string hashedPassword;

        if (!initialPassword.empty()) {
            auto pwCheck = AuthService::validatePasswordStrength(initialPassword);
            if (!pwCheck.isOk()) {
                return HttpResponse::error(400, pwCheck.error());
            }
            hashedPassword = core::security::CryptoUtils::hashPassword(initialPassword);
        } else {
            // Secure temporary password generation
            temporaryPassword = "Kms@" + core::Uuid::generateV4().substr(0, 8) + "1!";
            hashedPassword = core::security::CryptoUtils::hashPassword(temporaryPassword);
        }

        core::UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = email;
        u.username = username;
        u.fullName = fullName;
        u.role = role;
        u.passwordHash = hashedPassword;
        u.dobPassword.clear();
        u.department = body["department"].asString();
        u.registrationNumber = body["registrationNumber"].asString();
        u.employeeId = body["employeeId"].asString();
        u.courseCoordinator = body.hasKey("courseCoordinator") ? body["courseCoordinator"].asString() : "";
        u.macAddress = body.hasKey("macAddress") ? body["macAddress"].asString() : "";
        u.ipOrHostname = body.hasKey("ipOrHostname") ? body["ipOrHostname"].asString() : "";
        std::string requestedClassId = body.hasKey("assignedClassId") ? body["assignedClassId"].asString() : "";
        if (requestedClassId.empty() && body.hasKey("classId")) requestedClassId = body["classId"].asString();
        if (requestedClassId.empty() && body.hasKey("assignedClass")) requestedClassId = body["assignedClass"].asString();
        std::string requestedDeviceId = body.hasKey("assignedDeviceId") ? body["assignedDeviceId"].asString() : (body.hasKey("deviceId") ? body["deviceId"].asString() : "");
        u.assignedClassId.clear();
        u.assignedClassName.clear();
        u.assignedDeviceId = requestedDeviceId;
        u.isActive = body.hasKey("isActive") ? body["isActive"].asBool(true) : true;
        if (body.hasKey("mustChangePassword")) {
            u.mustChangePassword = body["mustChangePassword"].asBool(true);
        } else if (!temporaryPassword.empty()) {
            u.mustChangePassword = true; // Auto-generated temporary password requires change
        } else {
            u.mustChangePassword = false;
        }

        auto createRes = AuthService::instance().createUser(u);
        if (!createRes.isOk()) {
            // Phase 5: uniqueness violations are conflicts, not bad requests.
            int code = (createRes.error().find("already exists") != std::string::npos) ? 409 : 400;
            return HttpResponse::error(code, createRes.error());
        }

        // Phase 5: post-creation bindings are best-effort. A failed binding
        // must not be reported as successful: collect warnings, keep the user
        // record honest, and audit only what actually happened.
        core::json::Value warningsArr(core::json::Array{});
        if (!requestedDeviceId.empty()) {
            auto devAssignRes = DeviceRegistryService::instance().assignDeviceToUser(requestedDeviceId, u.userId, sess->userId);
            if (!devAssignRes.isOk()) {
                KMS_LOG_WARN("Could not assign device on user creation: " + devAssignRes.error());
                warningsArr.push_back(core::json::Value("device binding failed: " + devAssignRes.error()));
                u.assignedDeviceId.clear();
            }
        } else {
            // No existing device selected: provision one from the form's
            // MAC/IP/hostname so it shows up under Lab Workstations, bound.
            // An explicit "os" form value is honored; otherwise Unknown until
            // the real agent checks in and overwrites it at registration.
            std::string provisioned = provisionDeviceFromUserDetails(u, sess->userId, parseOsType(body));
            if (!provisioned.empty()) {
                u.assignedDeviceId = provisioned;
            }
        }

        if (!requestedClassId.empty()) {
            if (u.role == core::UserRole::Student) {
                auto assignRes = SessionCoordinatorService::instance().assignStudentToClass(requestedClassId, u.userId, sess->userId, sess->role);
                if (assignRes.status == AssignStudentResult::Status::Ok || assignRes.status == AssignStudentResult::Status::IdempotentOk) {
                    u.assignedClassId = requestedClassId;
                    u.assignedClassName = assignRes.currentClassName;
                    (void)AuthService::instance().updateUser(u);
                } else {
                    warningsArr.push_back(core::json::Value("class enrollment failed: " + assignRes.message));
                }
            } else if (u.role == core::UserRole::Faculty) {
                auto facAssignRes = SessionCoordinatorService::instance().assignFacultyToClass(requestedClassId, u.userId, sess->userId, sess->role);
                if (facAssignRes.isOk()) {
                    u.assignedClassId = requestedClassId;
                    auto clOpt = SessionCoordinatorService::instance().getClassById(requestedClassId);
                    if (clOpt) u.assignedClassName = clOpt->courseCode + " (" + clOpt->section + ")";
                    (void)AuthService::instance().updateUser(u);
                } else {
                    warningsArr.push_back(core::json::Value("faculty assignment failed: " + facAssignRes.error()));
                }
            }
        }

        core::json::Value auditVal(core::json::Object{});
        auditVal["createdUserId"] = u.userId;
        auditVal["role"] = roleStr;
        if (!u.assignedDeviceId.empty()) {
            auditVal["assignedDeviceId"] = u.assignedDeviceId;
        }
        AuditService::instance().recordEvent(sess->userId, sess->role, "USER_CREATED", "SUCCESS", auditVal.serialize(), u.assignedDeviceId, req.clientIp);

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
        resp["assignedDeviceId"] = u.assignedDeviceId;
        resp["isActive"] = u.isActive;
        resp["mustChangePassword"] = u.mustChangePassword;
        if (!temporaryPassword.empty()) {
            resp["temporaryPassword"] = temporaryPassword;
        }
        if (!warningsArr.asArray().empty()) {
            resp["warnings"] = warningsArr;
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
        std::string oldPwd = body.hasKey("oldPassword") ? body["oldPassword"].asString() : (body.hasKey("currentPassword") ? body["currentPassword"].asString() : "");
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
        bool raised = body.hasKey("raised") ? body["raised"].asBool(true) :
                      body.hasKey("handRaised") ? body["handRaised"].asBool(true) : true;

        AuditService::instance().recordEvent(
            sess->userId, sess->role,
            raised ? "STUDENT_HAND_RAISED" : "STUDENT_HAND_LOWERED",
            "SUCCESS", body.serialize(), "", req.clientIp
        );
        SessionCoordinatorService::instance().setHandRaised(sess->userId, raised);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["handRaised"] = raised;
        return HttpResponse::ok(resp);
    });

    // 15b. Hand Raises: List raised hands (Faculty sees own classes, Admin sees all)
    router.get("/api/v1/hand-raises", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Faculty or Admin privileges required");
        }

        std::map<std::string, bool> visibleClassIds;
        bool allVisible = (sess->role == core::UserRole::Admin);
        if (!allVisible) {
            for (const auto& c : SessionCoordinatorService::instance().getClassesForFaculty(sess->userId)) {
                visibleClassIds[c.classId] = true;
            }
        }

        core::json::Value arr(core::json::Array{});
        for (const auto& h : SessionCoordinatorService::instance().getRaisedHands()) {
            auto uOpt = AuthService::instance().getUserById(h.userId);
            if (!uOpt || uOpt->deleted || !uOpt->isActive) continue;
            if (!allVisible) {
                if (uOpt->assignedClassId.empty() || !visibleClassIds.count(uOpt->assignedClassId)) continue;
            }
            core::json::Value obj(core::json::Object{});
            obj["userId"] = uOpt->userId;
            obj["email"] = uOpt->email;
            obj["fullName"] = uOpt->fullName;
            obj["registrationNumber"] = uOpt->registrationNumber;
            obj["classId"] = uOpt->assignedClassId;
            obj["className"] = uOpt->assignedClassName;
            obj["raisedAtMs"] = h.raisedAtMs;
            arr.push_back(obj);
        }

        core::json::Value resp(core::json::Object{});
        resp["raisedHands"] = arr;
        resp["count"] = static_cast<int>(arr.asArray().size());
        return HttpResponse::ok(resp);
    });

    // 15c. Hand Raises: Lower a student's hand (Faculty for own classes, Admin for all)
    router.post("/api/v1/hand-raises/:userId/lower", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Faculty or Admin privileges required");
        }

        std::string targetId = req.getPathParam("userId");
        if (targetId.empty() && req.queryParams.count("userId")) targetId = req.queryParams.at("userId");
        auto uOpt = AuthService::instance().getUserById(targetId);
        if (!uOpt || uOpt->deleted) {
            return HttpResponse::error(404, "User not found: " + targetId);
        }
        if (sess->role == core::UserRole::Faculty) {
            bool owns = false;
            for (const auto& c : SessionCoordinatorService::instance().getClassesForFaculty(sess->userId)) {
                if (c.classId == uOpt->assignedClassId) { owns = true; break; }
            }
            if (!owns) {
                return HttpResponse::error(403, "Forbidden: student is not in your classes");
            }
        }

        SessionCoordinatorService::instance().setHandRaised(targetId, false);
        AuditService::instance().recordEvent(sess->userId, sess->role, "HAND_LOWERED_BY_FACULTY", "SUCCESS", uOpt->email, targetId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 16. Device Control: Lock Station
    router.post("/api/v1/devices/:id/lock", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCK_DENIED", "FAILURE", "Device not registered", deviceId, req.clientIp);
            return HttpResponse::error(404, "Device not registered: " + deviceId);
        }
        if (devOpt->status == core::DeviceStatus::Revoked || devOpt->status == core::DeviceStatus::PendingApproval) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCK_DENIED", "FAILURE", "Cannot lock a revoked or pending-approval device", deviceId, req.clientIp);
            return HttpResponse::error(400, "Cannot lock a revoked or pending-approval device");
        }
        if (sess->role == core::UserRole::Faculty) {
            auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, sess->userId, sess->role, /*allowDisabled=*/true);
            if (!authRes.isOk()) {
                AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCK_DENIED", "FAILURE", authRes.error(), devOpt->deviceId, req.clientIp);
                return HttpResponse::error(403, "Forbidden: " + authRes.error());
            }
        }
        auto setRes = services::DeviceRegistryService::instance().setDeviceStatus(deviceId, core::DeviceStatus::Disabled);
        if (!setRes.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCK_DENIED", "FAILURE", setRes.error(), deviceId, req.clientIp);
            return HttpResponse::error(400, setRes.error());
        }
        services::DeviceRegistryService::instance().queueCommand(deviceId, "lock", "{}");
        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_LOCKED", "QUEUED", "Lock queued; agent applies on next heartbeat", deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["locked"] = true;
        resp["queued"] = true;
        resp["statusNote"] = "Lock command queued; the agent applies it on its next heartbeat";
        return HttpResponse::ok(resp);
    });

    // 17. Device Control: Unlock Station
    router.post("/api/v1/devices/:id/unlock", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCK_DENIED", "FAILURE", "Device not registered", deviceId, req.clientIp);
            return HttpResponse::error(404, "Device not registered: " + deviceId);
        }
        if (devOpt->status == core::DeviceStatus::Revoked || devOpt->status == core::DeviceStatus::PendingApproval) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCK_DENIED", "FAILURE", "Cannot unlock a revoked or unapproved device", deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: Cannot unlock a revoked or unapproved device");
        }
        if (services::DeviceRegistryService::instance().isAdministrativelyDisabled(deviceId)) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCK_DENIED", "FAILURE", "Cannot unlock an administratively disabled device", deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: Cannot unlock an administratively disabled device; administrator reactivation required");
        }
        if (sess->role == core::UserRole::Faculty) {
            auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, sess->userId, sess->role, /*allowDisabled=*/true);
            if (!authRes.isOk()) {
                AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCK_DENIED", "FAILURE", authRes.error(), devOpt->deviceId, req.clientIp);
                return HttpResponse::error(403, "Forbidden: " + authRes.error());
            }
        }
        auto setRes = services::DeviceRegistryService::instance().setDeviceStatus(deviceId, core::DeviceStatus::Online);
        if (setRes.isOk() && devOpt->status == core::DeviceStatus::InSession) {
            (void)services::DeviceRegistryService::instance().setDeviceStatus(deviceId, core::DeviceStatus::InSession);
        }
        if (!setRes.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCK_DENIED", "FAILURE", setRes.error(), deviceId, req.clientIp);
            return HttpResponse::error(400, setRes.error());
        }
        services::DeviceRegistryService::instance().queueCommand(deviceId, "unlock", "{}");
        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UNLOCKED", "QUEUED", "Unlock queued; agent applies on next heartbeat", deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["locked"] = false;
        resp["queued"] = true;
        resp["statusNote"] = "Unlock command queued; the agent applies it on its next heartbeat";
        return HttpResponse::ok(resp);
    });

    // 17b. Device Control: Remote Input ( faculty-driven takeover )
    // Contract: coordinates are normalized 0..10000 relative to the frame the
    // console displayed (frameW/frameH echo that frame's size for sanity).
    // The agent scales them onto its own virtual desktop. Keys are Win32 VK codes.
    router.post("/api/v1/devices/:id/input", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        if (!sess) {
            AuditService::instance().recordEvent("anonymous", core::UserRole::Unknown, "REMOTE_INPUT_DENIED", "FAILURE", "Forbidden: missing authentication", deviceId, req.clientIp);
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_INPUT_DENIED", "FAILURE", "Forbidden: unauthorized role", deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: Faculty or Admin privileges required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_INPUT_DENIED", "FAILURE", "Device not registered", deviceId, req.clientIp);
            return HttpResponse::error(404, "Device not registered");
        }
        if (devOpt->status == core::DeviceStatus::Disabled ||
            devOpt->status == core::DeviceStatus::Revoked ||
            devOpt->status == core::DeviceStatus::PendingApproval) {
            return HttpResponse::error(403, "Forbidden: Cannot send remote input to disabled, revoked, or unapproved device");
        }

        auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, sess->userId, sess->role);
        if (!authRes.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_INPUT_DENIED", "FAILURE", authRes.error(), devOpt->deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: " + authRes.error());
        }

        // Honor the active session's remote-control policy: an exam session
        // that denies remote control blocks takeover even for authorized staff.
        if (!devOpt->currentUserId.empty()) {
            auto activeSess = SessionCoordinatorService::instance().getActiveSessionForStudent(devOpt->currentUserId);
            if (activeSess && activeSess->policy.remoteControl != core::PolicyPermission::Allow) {
                AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_INPUT_DENIED", "FAILURE", "Remote control disabled by session policy", devOpt->deviceId, req.clientIp);
                return HttpResponse::error(403, "Forbidden: remote control is disabled by the active session policy");
            }
        }

        auto body = req.json();
        std::string kind = body["kind"].isString() ? body["kind"].asString() : "";
        auto inRange = [](int64_t v, int64_t lo, int64_t hi) { return v >= lo && v <= hi; };
        core::json::Value payload(core::json::Object{});
        if (kind == "mouse_move" || kind == "mouse_button") {
            int64_t x = body["x"].isNumber() ? body["x"].asInt64(0) : -1;
            int64_t y = body["y"].isNumber() ? body["y"].asInt64(0) : -1;
            if (!inRange(x, 0, 10000) || !inRange(y, 0, 10000)) {
                return HttpResponse::error(400, "x/y must be integers in 0..10000");
            }
            payload["kind"] = kind;
            payload["x"] = x;
            payload["y"] = y;
            if (kind == "mouse_button") {
                std::string button = body["button"].isString() ? body["button"].asString() : "";
                std::string state = body["state"].isString() ? body["state"].asString() : "";
                if (button != "left" && button != "right" && button != "middle") {
                    return HttpResponse::error(400, "button must be left, right or middle");
                }
                if (state != "down" && state != "up") {
                    return HttpResponse::error(400, "state must be down or up");
                }
                payload["button"] = button;
                payload["state"] = state;
            }
        } else if (kind == "key") {
            int64_t vk = body["vk"].isNumber() ? body["vk"].asInt64(0) : -1;
            std::string state = body["state"].isString() ? body["state"].asString() : "";
            if (!inRange(vk, 1, 255) || (state != "down" && state != "up")) {
                return HttpResponse::error(400, "vk must be 1..255 and state down or up");
            }
            payload["kind"] = kind;
            payload["vk"] = vk;
            payload["state"] = state;
        } else if (kind == "scroll") {
            int64_t dx = body["dx"].isNumber() ? body["dx"].asInt64(0) : 0;
            int64_t dy = body["dy"].isNumber() ? body["dy"].asInt64(0) : 0;
            int64_t x = body["x"].isNumber() ? body["x"].asInt64(0) : -1;
            int64_t y = body["y"].isNumber() ? body["y"].asInt64(0) : -1;
            if (!inRange(x, 0, 10000) || !inRange(y, 0, 10000) ||
                !inRange(dx, -1200, 1200) || !inRange(dy, -1200, 1200) ||
                (dx == 0 && dy == 0)) {
                return HttpResponse::error(400, "scroll needs x/y 0..10000 and non-zero dx/dy in WHEEL_DELTA units");
            }
            payload["kind"] = kind;
            payload["dx"] = dx;
            payload["dy"] = dy;
            payload["x"] = x;
            payload["y"] = y;
        } else if (kind == "text") {
            std::string text = body["text"].isString() ? body["text"].asString() : "";
            if (text.empty() || text.size() > 256) {
                return HttpResponse::error(400, "text must be 1..256 chars");
            }
            payload["kind"] = kind;
            payload["text"] = text;
        } else {
            return HttpResponse::error(400, "kind must be mouse_move, mouse_button, key, scroll or text");
        }

        DeviceRegistryService::instance().queueCommand(devOpt->deviceId, "input", payload.serialize());
        AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_INPUT", "QUEUED", kind, devOpt->deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        return HttpResponse::ok(resp);
    });

    router.post("/api/v1/devices/:id/clipboard", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");

        if (!sess) {
            AuditService::instance().recordEvent("anonymous", core::UserRole::Unknown, "CLIPBOARD_SET_DENIED", "FAILURE", "Forbidden: missing authentication", deviceId, req.clientIp);
            return HttpResponse::error(401, "Unauthorized: authentication required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "CLIPBOARD_SET_DENIED", "FAILURE", "Forbidden: unauthorized role", deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: Faculty or Admin privileges required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "CLIPBOARD_SET_DENIED", "FAILURE", "Device not registered", deviceId, req.clientIp);
            return HttpResponse::error(404, "Device not registered");
        }

        auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, sess->userId, sess->role);
        if (!authRes.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "CLIPBOARD_SET_DENIED", "FAILURE", authRes.error(), devOpt->deviceId, req.clientIp);
            return HttpResponse::error(403, "Forbidden: " + authRes.error());
        }

        if (!devOpt->currentUserId.empty()) {
            auto activeSess = SessionCoordinatorService::instance().getActiveSessionForStudent(devOpt->currentUserId);
            if (activeSess && activeSess->policy.clipboardAccess == core::PolicyPermission::Deny) {
                AuditService::instance().recordEvent(sess->userId, sess->role, "CLIPBOARD_SET_DENIED", "FAILURE", "Clipboard access disabled by session policy", devOpt->deviceId, req.clientIp);
                return HttpResponse::error(403, "Forbidden: clipboard access is disabled by the active session policy");
            }
        }

        auto body = req.json();
        std::string text = body["text"].isString() ? body["text"].asString() : "";
        if (text.size() > 65536) {
            return HttpResponse::error(400, "text must be at most 65536 bytes");
        }

        core::json::Value payload(core::json::Object{});
        payload["text"] = text;
        DeviceRegistryService::instance().queueCommand(devOpt->deviceId, "set_clipboard", payload.serialize());
        AuditService::instance().recordEvent(sess->userId, sess->role, "CLIPBOARD_SET_QUEUED", "QUEUED", "size: " + std::to_string(text.size()), devOpt->deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        return HttpResponse::ok(resp);
    });
    router.put("/api/v1/devices/:id/status", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string deviceId = req.getPathParam("id");
        auto body = req.json();
        std::string statusStr = body["status"].isString() ? body["status"].asString() : "";

        if (statusStr.empty()) {
            return HttpResponse::error(400, "status field is required");
        }

        // Phase 2 (KMS-D-011): same vocabulary as PUT /devices/:id.
        core::DeviceStatus status = core::DeviceStatus::Online;
        if (!parseDeviceStatusValue(statusStr, status)) {
            return HttpResponse::error(400, "Invalid status. Allowed: Online, Offline, InSession, Approved, PendingApproval, Disabled");
        }
        // Phase 5: disabling is an admin-only lifecycle transition; the
        // generic status path must not let faculty bypass /disable.
        if (status == core::DeviceStatus::Disabled && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: only an administrator can disable a workstation");
        }

        auto currentDev = services::DeviceRegistryService::instance().getDevice(deviceId);
        if (!currentDev) {
            return HttpResponse::error(404, "Device not found: " + deviceId);
        }
        if (currentDev->status == core::DeviceStatus::Revoked && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Only administrator can change status of a revoked device");
        }
        if (currentDev->status == core::DeviceStatus::PendingApproval && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Only administrator can approve a pending device");
        }

        auto setRes = services::DeviceRegistryService::instance().setDeviceStatus(deviceId, status);
        if (!setRes.isOk()) {
            if (setRes.error().find("not found") != std::string::npos) {
                return HttpResponse::error(404, setRes.error());
            }
            return HttpResponse::error(500, "Failed to set device status: " + setRes.error());
        }

        if (status == core::DeviceStatus::Disabled) {
            services::DeviceRegistryService::instance().markAdministrativelyDisabled(deviceId);
        } else {
            services::DeviceRegistryService::instance().unmarkAdministrativelyDisabled(deviceId);
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_STATUS_CHANGED", "SUCCESS", statusStr, deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["status"] = statusStr;
        return HttpResponse::ok(resp);
    });

    // 16a-2. Device Management: Rotate Device Credentials
    router.post("/api/v1/devices/:id/rotate-credentials", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Authentication token required");
        }
        if (sess->role != core::UserRole::Faculty && sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Administrator or Faculty role required");
        }

        std::string deviceId = req.getPathParam("id");

        if (sess->role == core::UserRole::Faculty) {
            auto devOpt = services::DeviceRegistryService::instance().getDevice(deviceId);
            if (!devOpt) {
                return HttpResponse::error(404, "Device not found: " + deviceId);
            }
            bool authorized = false;
            if (!devOpt->currentUserId.empty()) {
                auto userClasses = SessionCoordinatorService::instance().getClassesForFaculty(sess->userId);
                for (const auto& c : userClasses) {
                    for (const auto& sId : c.enrolledStudentIds) {
                        if (sId == devOpt->currentUserId) {
                            authorized = true;
                            break;
                        }
                    }
                    if (authorized) break;
                }
            }
            if (!authorized) {
                auto activeSessions = SessionCoordinatorService::instance().getActiveSessions();
                for (const auto& as : activeSessions) {
                    if (as.facultyId == sess->userId) {
                        for (const auto& p : as.participants) {
                            if (p.deviceId == deviceId) {
                                authorized = true;
                                break;
                            }
                        }
                    }
                    if (authorized) break;
                }
            }
            if (!authorized) {
                return HttpResponse::error(403, "Forbidden: Faculty may only rotate credentials for devices in their assigned classes or active sessions");
            }
        }
        auto rotateRes = services::DeviceRegistryService::instance().rotateDeviceCredentials(deviceId, sess->userId);
        if (!rotateRes.isOk()) {
            if (rotateRes.error().find("not found") != std::string::npos || rotateRes.error().find("Device not found") != std::string::npos) {
                return HttpResponse::error(404, rotateRes.error());
            }
            return HttpResponse::error(400, rotateRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["authToken"] = rotateRes.value();
        return HttpResponse::ok(resp);
    });

    // 16b. Device Management: Update Device (Full update)
    router.put("/api/v1/devices/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        std::string deviceId = req.getPathParam("id");
        auto body = req.json();

        auto devOpt = services::DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not found");
        }

        core::DeviceInfo dev = devOpt.value();
        if (body.hasKey("hostname")) dev.hostname = body["hostname"].asString();
        if (body.hasKey("macAddress")) {
            dev.macAddresses.clear();
            dev.macAddresses.push_back(body["macAddress"].asString());
        }
        if (body.hasKey("macAddresses") && body["macAddresses"].isArray()) {
            dev.macAddresses.clear();
            for (const auto& m : body["macAddresses"].asArray()) {
                if (m.isString()) dev.macAddresses.push_back(m.asString());
            }
        }
        if (body.hasKey("currentIp")) dev.currentIpAddress = body["currentIp"].asString();
        else if (body.hasKey("currentIpAddress")) dev.currentIpAddress = body["currentIpAddress"].asString();
        else if (body.hasKey("ipAddress")) dev.currentIpAddress = body["ipAddress"].asString();
        if (body.hasKey("os") || body.hasKey("osType")) {
            dev.osType = parseOsType(body);
        }
        if (body.hasKey("platform") && body["platform"].isString()) dev.platform = body["platform"].asString();
        if (body.hasKey("osVersion")) dev.osVersion = body["osVersion"].asString();
        if (body.hasKey("cpuArch")) dev.cpuArchitecture = body["cpuArch"].asString();
        else if (body.hasKey("cpuArchitecture")) dev.cpuArchitecture = body["cpuArchitecture"].asString();
        if (body.hasKey("agentVersion")) dev.agentVersion = body["agentVersion"].asString();
        if (body.hasKey("status")) {
            std::string statusStr = body["status"].asString();
            // Phase 2 (KMS-D-011): same vocabulary as PUT /devices/:id/status.
            // Unknown values are rejected instead of silently becoming
            // PendingApproval (which used to move devices into the approval
            // queue on any typo).
            core::DeviceStatus parsed = core::DeviceStatus::PendingApproval;
            if (!parseDeviceStatusValue(statusStr, parsed)) {
                return HttpResponse::error(400, "Invalid status. Allowed: Online, Offline, InSession, Approved, PendingApproval, Disabled");
            }
            // Phase 5: disabling via the generic update path is admin-only.
            if (parsed == core::DeviceStatus::Disabled && sess->role != core::UserRole::Admin) {
                return HttpResponse::error(403, "Forbidden: only an administrator can disable a workstation");
            }
            dev.status = parsed;
        }
        if (body.hasKey("assignedSeat")) dev.assignedSeat = body["assignedSeat"].asString();

        auto upRes = services::DeviceRegistryService::instance().updateDevice(dev);
        if (!upRes.isOk()) {
            if (upRes.error().find("not found") != std::string::npos) {
                return HttpResponse::error(404, upRes.error());
            }
            return HttpResponse::error(500, "Failed to update device: " + upRes.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_UPDATED", "SUCCESS", "Device updated", deviceId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["message"] = "Device updated successfully";
        return HttpResponse::ok(resp);
    });

    // 18. User Management: Bulk CSV Import
    router.post("/api/v1/users/import", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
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
        core::json::Value auditVal(core::json::Object{});
        auditVal["imported"] = static_cast<int>(summary.importedCount);
        AuditService::instance().recordEvent(sess->userId, sess->role, "BULK_USER_IMPORT", "SUCCESS", auditVal.serialize(), "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["importedCount"] = static_cast<int>(summary.importedCount);
        resp["failedCount"] = static_cast<int>(summary.failedCount);
        return HttpResponse::ok(resp);
    });

    // 18a. Import Faculty CSV
    router.post("/api/v1/import/faculty-csv", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string csvData = body["csv"].isString() ? body["csv"].asString() : "";

        if (csvData.empty()) {
            return HttpResponse::error(400, "CSV content cannot be empty");
        }

        auto res = BulkImportService::instance().importFacultyCsv(csvData);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        auto summary = res.value();
        AuditService::instance().recordEvent(sess->userId, sess->role, "FACULTY_CSV_IMPORT", "SUCCESS", std::to_string(summary.importedCount), "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["importedCount"] = static_cast<int>(summary.importedCount);
        resp["failedCount"] = static_cast<int>(summary.failedCount);
        return HttpResponse::ok(resp);
    });

    // 18b. Import Students CSV
    router.post("/api/v1/import/students-csv", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string csvData = body["csv"].isString() ? body["csv"].asString() : "";

        if (csvData.empty()) {
            return HttpResponse::error(400, "CSV content cannot be empty");
        }

        auto res = BulkImportService::instance().importStudentCsv(csvData);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        auto summary = res.value();
        AuditService::instance().recordEvent(sess->userId, sess->role, "STUDENTS_CSV_IMPORT", "SUCCESS", std::to_string(summary.importedCount), "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["importedCount"] = static_cast<int>(summary.importedCount);
        resp["failedCount"] = static_cast<int>(summary.failedCount);
        return HttpResponse::ok(resp);
    });

    // NOTE (Phase 2, KMS-D-001): the legacy second registration of
    // POST /api/v1/classes/:id/roster/import (BulkImportService-based) was
    // removed. The canonical bulkStudentAssignHandler above is the single
    // handler for this path; HttpRouter now throws on duplicate registration
    // so a shadow can never be reintroduced silently.

    // 20. Device Agent: Real Registration (Authenticated / Campus Token verified)
    router.post("/api/v1/devices/register", [](const HttpRequest& req) {
        // IP rate limiting: max 120 registrations per minute per IP (exempt loopback for local testing and reverse proxy)
        if (req.clientIp != "127.0.0.1" && req.clientIp != "::1" && req.clientIp != "localhost") {
            static std::mutex s_regIpMutex;
            static std::map<std::string, std::pair<int, std::chrono::steady_clock::time_point>> s_regIpAttempts;
            {
                std::lock_guard<std::mutex> lock(s_regIpMutex);
                auto now = std::chrono::steady_clock::now();
                auto& entry = s_regIpAttempts[req.clientIp];
                if (std::chrono::duration_cast<std::chrono::seconds>(now - entry.second).count() > 60) {
                    entry.first = 0;
                    entry.second = now;
                }
                if (++entry.first > 120) {
                    return HttpResponse::error(429, "Too many device registration attempts from this IP. Please wait 1 minute.");
                }
            }
        }

        auto body = req.json();
        core::DeviceInfo dev;
        std::string rawDevId = body["deviceId"].isString() ? body["deviceId"].asString() : core::Uuid::generateV4();
        std::string rawHost = body["hostname"].isString() ? body["hostname"].asString() : "Workstation";

        // Sanitize deviceId (1..64 chars, alphanumeric + hyphens + colons + underscores)
        if (rawDevId.empty() || rawDevId.size() > 64) {
            return HttpResponse::error(400, "Invalid deviceId length (must be 1-64 characters)");
        }
        for (char ch : rawDevId) {
            if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '-' && ch != '_' && ch != ':') {
                return HttpResponse::error(400, "Invalid characters in deviceId");
            }
        }
        dev.deviceId = rawDevId;

        // Sanitize hostname (1..128 chars, alphanumeric + hyphens + periods + underscores)
        if (rawHost.empty() || rawHost.size() > 128) {
            rawHost = "Workstation";
        }
        std::string cleanHost;
        for (char ch : rawHost) {
            if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_' || ch == '.') {
                cleanHost += ch;
            } else if (ch == ' ' || ch == '\t') {
                cleanHost += '-';
            }
        }
        if (cleanHost.empty()) cleanHost = "Workstation";
        dev.hostname = cleanHost;
        std::vector<std::string> parsedMacs;
        if (body["macAddresses"].isArray()) {
            for (const auto& item : body["macAddresses"].asArray()) {
                std::string norm = core::normalizeMac(item.asString());
                if (!norm.empty()) {
                    parsedMacs.push_back(norm);
                }
            }
        }
        if (parsedMacs.empty() && body["macAddress"].isString()) {
            std::string norm = core::normalizeMac(body["macAddress"].asString());
            if (!norm.empty()) {
                parsedMacs.push_back(norm);
            }
        }
        dev.macAddresses = std::move(parsedMacs);
        std::string reqIp = body["currentIp"].isString() ? body["currentIp"].asString() : "";
        if (reqIp.empty() || (reqIp == "127.0.0.1" && !req.clientIp.empty() && req.clientIp != "127.0.0.1")) {
            dev.currentIpAddress = req.clientIp;
        } else {
            dev.currentIpAddress = reqIp;
        }
        dev.agentVersion = body["agentVersion"].isString() ? body["agentVersion"].asString() : "1.0.0";
        // The agent reports its platform accurately; honor it so the grid stops
        // showing Unknown after check-in (PUT routes already parse these keys).
        dev.osType = parseOsType(body);
        if (body["osVersion"].isString()) dev.osVersion = body["osVersion"].asString();
        if (body["cpuArch"].isString()) dev.cpuArchitecture = body["cpuArch"].asString();
        else if (body["cpuArchitecture"].isString()) dev.cpuArchitecture = body["cpuArchitecture"].asString();
        if (body["platform"].isString()) dev.platform = body["platform"].asString();
        else if (body["os"].isString()) dev.platform = body["os"].asString();

        std::string provSecret = req.getHeader("x-enrollment-secret");
        if (provSecret.empty()) provSecret = req.getHeader("x-provisioning-secret");
        if (provSecret.empty() && body.hasKey("provisioningSecret") && body["provisioningSecret"].isString()) {
            provSecret = body["provisioningSecret"].asString();
        }
        if (provSecret.empty() && body.hasKey("enrollmentSecret") && body["enrollmentSecret"].isString()) {
            provSecret = body["enrollmentSecret"].asString();
        }
        dev.provisioningSecret = provSecret;

        std::string campusToken = req.headers.count("x-campus-token") ? req.headers.at("x-campus-token") : req.getBearerToken();
        bool isAuthenticated = false;
        if (!campusToken.empty()) {
            auto sess = AuthService::instance().validateToken(campusToken);
            if (sess && (sess->role == core::UserRole::Admin || sess->role == core::UserRole::Faculty)) {
                isAuthenticated = true;
            }
        }

        // Check if device already exists by UUID first (primary stable identity), then fallback to MAC
        std::optional<core::DeviceInfo> existing = DeviceRegistryService::instance().getDevice(dev.deviceId);
        if (!existing) {
            for (const auto& mac : dev.macAddresses) {
                existing = DeviceRegistryService::instance().getByMac(mac);
                if (existing) break;
            }
        }
        // Fallback: match pre-provisioned devices by IP or Hostname when hardware MAC is not bound yet
        if (!existing) {
            auto allDevs = DeviceRegistryService::instance().getAllDevices();
            auto toLower = [](std::string s) {
                for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            };
            std::string incomingHostLower = toLower(dev.hostname);
            for (const auto& d : allDevs) {
                // Only pre-provisioned unclaimed devices can be matched by IP or Hostname fallback
                if (!d.provisioningSecret.empty() && d.macAddresses.empty()) {
                    bool ipMatch = (!d.currentIpAddress.empty() &&
                                   d.currentIpAddress != "127.0.0.1" && d.currentIpAddress != "::1" && d.currentIpAddress != "localhost" &&
                                   (d.currentIpAddress == dev.currentIpAddress || d.currentIpAddress == req.clientIp));
                    bool hostMatch = false;
                    if (!d.hostname.empty() && !incomingHostLower.empty()) {
                        std::string dHostLower = toLower(d.hostname);
                        hostMatch = (dHostLower == incomingHostLower ||
                                     dHostLower == "lab-" + incomingHostLower ||
                                     incomingHostLower == "lab-" + dHostLower ||
                                     (!d.assignedSeat.empty() && toLower(d.assignedSeat) == incomingHostLower));
                    }
                    if (ipMatch || hostMatch) {
                        existing = d;
                        break;
                    }
                }
            }
        }

        if (existing) {
            if (existing->status == core::DeviceStatus::Revoked) {
                return HttpResponse::error(403, "Device identity has been revoked");
            }

            std::string devToken = req.getHeader("x-device-token");
            if (devToken.empty()) devToken = req.getBearerToken();

            // 1. Pre-provisioned device claiming: must validate provisioning secret
            if (!existing->provisioningSecret.empty()) {
                if (provSecret.empty() ||
                    !core::security::CryptoUtils::constantTimeCompare(provSecret, existing->provisioningSecret)) {
                    return HttpResponse::error(403, "Invalid or missing provisioning secret for pre-provisioned device");
                }
            } else if (!provSecret.empty()) {
                // Replay protection: if client provides a provisioning secret for an already-enrolled device
                return HttpResponse::error(403, "Provisioning secret already consumed for enrolled device");
            }

            // 2. Impersonation & takeover check:
            // - Active online devices require valid credentials to update, even if MAC matches (security invariant against LAN spoofing).
            // - Disabled devices require valid credentials to update.
            // - Enrolled devices whose MAC does not match require valid credentials.
            bool hasHardwareBinding = !existing->macAddresses.empty();
            bool isActiveOnline = (existing->status == core::DeviceStatus::Online || existing->status == core::DeviceStatus::InSession);
            if (isActiveOnline) {
                if (!existing->authToken.empty() && !isAuthenticated) {
                    if (devToken.empty() || !core::security::CryptoUtils::constantTimeCompare(devToken, existing->authToken)) {
                        return HttpResponse::error(403, "Invalid device credentials: valid device token required to update active online device");
                    }
                }
            } else if (existing->status == core::DeviceStatus::Disabled) {
                if (!existing->authToken.empty() && !isAuthenticated) {
                    if (devToken.empty() || !core::security::CryptoUtils::constantTimeCompare(devToken, existing->authToken)) {
                        return HttpResponse::error(403, "Device disabled by administrator: valid device token required");
                    }
                }
            } else {
                bool isEnrolled = (!dev.hostname.empty() && !existing->hostname.empty() && dev.hostname != existing->hostname);
                if (hasHardwareBinding && !dev.macAddresses.empty()) {
                    bool macMatches = false;
                    for (const auto& m : dev.macAddresses) {
                        if (std::find(existing->macAddresses.begin(), existing->macAddresses.end(), m) != existing->macAddresses.end()) {
                            macMatches = true;
                            break;
                        }
                    }
                    if (!macMatches) {
                        isEnrolled = true;
                    }
                }
                if (isEnrolled) {
                    bool macMatches = false;
                    for (const auto& m : dev.macAddresses) {
                        if (std::find(existing->macAddresses.begin(), existing->macAddresses.end(), m) != existing->macAddresses.end()) {
                            macMatches = true;
                            break;
                        }
                    }
                    if (!existing->authToken.empty() && !isAuthenticated && !macMatches) {
                        if (devToken.empty() || !core::security::CryptoUtils::constantTimeCompare(devToken, existing->authToken)) {
                            return HttpResponse::error(403, "Invalid device credentials: valid device token required to update enrolled device");
                        }
                    }
                }
            }

            dev.authToken = existing->authToken.empty() ? core::security::CryptoUtils::generateSalt(32) : existing->authToken;
            dev.status = (existing->status == core::DeviceStatus::Approved || existing->status == core::DeviceStatus::Online ||
                          (!existing->provisioningSecret.empty()) || !hasHardwareBinding)
                         ? core::DeviceStatus::Approved : existing->status;
            dev.deviceId = existing->deviceId;
            dev.provisioningSecret = provSecret; // Passed to DeviceRegistryService which verifies and permanently consumes it
            dev.registeredAtMs = (existing->registeredAtMs > 0) ? existing->registeredAtMs :
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        } else {
            // Check capacity limit to prevent DoS registration of fake fleets
            auto allDevs = DeviceRegistryService::instance().getAllDevices();
            if (allDevs.size() >= 500) {
                return HttpResponse::error(429, "Device registry capacity reached. Administrator review required.");
            }
            dev.authToken = core::security::CryptoUtils::generateSalt(32);
            dev.status = isAuthenticated ? core::DeviceStatus::Approved : core::DeviceStatus::PendingApproval;
            dev.registeredAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        auto res = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
        if (!res.isOk()) {
            return HttpResponse::error(400, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = dev.deviceId;
        resp["authToken"] = dev.authToken;
        resp["status"] = std::string(core::deviceStatusToString(dev.status));
        return HttpResponse::ok(resp);
    });

    // 21. Device Agent: Authenticated Heartbeat
    auto heartbeatHandler = [](const HttpRequest& req) {
        auto body = req.json();
        std::string deviceId = body["deviceId"].asString();
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }
        if (devOpt->status == core::DeviceStatus::Disabled ||
            devOpt->status == core::DeviceStatus::Revoked ||
            devOpt->status == core::DeviceStatus::PendingApproval) {
            return HttpResponse::error(403, "Device is disabled, revoked, or pending approval");
        }

        // Validate agent authentication token
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) {
            token = req.getBearerToken();
        }
        if (token.empty() || devOpt->authToken.empty() || !core::security::CryptoUtils::constantTimeCompare(token, devOpt->authToken)) {
            return HttpResponse::error(401, "Invalid or missing device authentication token");
        }

        if (devOpt->status == core::DeviceStatus::Disabled ||
            devOpt->status == core::DeviceStatus::Revoked ||
            devOpt->status == core::DeviceStatus::PendingApproval) {
            return HttpResponse::error(403, "Device is disabled, revoked, or pending approval");
        }

        std::string clientIp = body["currentIp"].isString() ? body["currentIp"].asString() : "";
        if (clientIp.empty() || (clientIp == "127.0.0.1" && !req.clientIp.empty() && req.clientIp != "127.0.0.1")) {
            clientIp = req.clientIp;
        }
        auto res = DeviceRegistryService::instance().updateHeartbeat(deviceId, clientIp);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["status"] = "Online";

        // Attach active session policy ONLY if device or student on device is in an active session
        std::optional<core::MonitoringSession> activeSess;
        if (!devOpt->currentUserId.empty()) {
            activeSess = SessionCoordinatorService::instance().getActiveSessionForStudent(devOpt->currentUserId);
        }
        if (activeSess) {
            core::json::Value pObj(core::json::Object{});
            pObj["screenMonitoringEnabled"] = activeSess->policy.screenMonitoringEnabled;
            pObj["screenMonitoringFps"] = activeSess->policy.screenMonitoringFps;
            pObj["screenMonitoringWidth"] = activeSess->policy.screenMonitoringWidth;
            pObj["screenMonitoringHeight"] = activeSess->policy.screenMonitoringHeight;
            pObj["focusModeEnabled"] = activeSess->policy.focusModeEnabled;
            pObj["focusWidth"] = activeSess->policy.focusWidth;
            pObj["focusHeight"] = activeSess->policy.focusHeight;
            pObj["focusFps"] = activeSess->policy.focusFps;
            pObj["remoteControl"] = (activeSess->policy.remoteControl == core::PolicyPermission::Allow) ? "Allow" : "Deny";
            pObj["clipboardAccess"] = (activeSess->policy.clipboardAccess == core::PolicyPermission::Deny) ? "Deny" : "Allow";
            pObj["screenLock"] = (activeSess->policy.screenLock == core::PolicyPermission::Allow) ? "Allow" : "Deny";
            pObj["appSwitching"] = (activeSess->policy.appSwitching == core::PolicyPermission::Deny) ? "Deny" : "Allow";
            core::json::Array blocked;
            for (const auto& b : activeSess->policy.blockedProcessNames) blocked.push_back(b);
            pObj["blockedProcessNames"] = core::json::Value(std::move(blocked));
            core::json::Array allowed;
            for (const auto& a : activeSess->policy.allowedProcessNames) allowed.push_back(a);
            pObj["allowedProcessNames"] = core::json::Value(std::move(allowed));
            resp["policy"] = pObj;
        }

        // Focus view override: when a faculty member is actively focusing this
        // workstation, tell the agent to capture at focus resolution/fps even
        // if the session policy did not enable focus mode globally.
        if (auto focusState = StreamSignalingService::instance().getFocusStateForDevice(deviceId)) {
            if (!resp.hasKey("policy")) {
                resp["policy"] = core::json::Value(core::json::Object{});
            }
            auto& pObj = resp["policy"];
            pObj["focusModeEnabled"] = true;
            pObj["focusWidth"] = focusState->width;
            pObj["focusHeight"] = focusState->height;
            pObj["focusFps"] = focusState->fps;
        }

        // Deliver pending queued commands to this agent
        auto pendingCmds = DeviceRegistryService::instance().popPendingCommands(deviceId);
        core::json::Array cmdArr;
        for (const auto& cmd : pendingCmds) {
            core::json::Value cObj(core::json::Object{});
            cObj["commandId"] = cmd.commandId;
            cObj["action"] = cmd.action;
            cObj["payload"] = cmd.payload;
            cObj["timestamp"] = cmd.timestampMs;
            cmdArr.push_back(std::move(cObj));
        }
        resp["commands"] = core::json::Value(std::move(cmdArr));

        return HttpResponse::ok(resp);
    };

    router.post("/api/v1/devices/heartbeat", heartbeatHandler);
    router.post("/api/v1/heartbeat", heartbeatHandler);

    // Phase 9: agent command-outcome reports (accepted/delivered/executed/
    // rejected/timeout/failed). Device-token auth; unknown ids still recorded.
    // Console polls GET /remote/commands/:id for traceable outcomes.
    router.post("/api/v1/devices/:id/command-results", [](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) token = req.getBearerToken();
        if (token.empty() || devOpt->authToken.empty() ||
            !core::security::CryptoUtils::constantTimeCompare(token, devOpt->authToken)) {
            return HttpResponse::error(401, "Invalid or missing device authentication token");
        }
        auto body = req.json();
        std::string commandId = body["commandId"].isString() ? body["commandId"].asString() : "";
        std::string status = body["status"].isString() ? body["status"].asString() : "";
        std::string detail = body["detail"].isString() ? body["detail"].asString() : "";
        if (commandId.empty() || commandId.size() > 128) {
            return HttpResponse::error(400, "commandId is required (max 128 chars)");
        }
        static const std::set<std::string> kAllowed = {
            "ACCEPTED", "QUEUED", "DELIVERED", "EXECUTED", "REJECTED", "TIMEOUT", "FAILED"};
        if (kAllowed.count(status) == 0) {
            return HttpResponse::error(400, "status must be ACCEPTED, QUEUED, DELIVERED, EXECUTED, REJECTED, TIMEOUT or FAILED");
        }
        if (detail.size() > 512) detail = detail.substr(0, 512);
        DeviceRegistryService::instance().reportCommandResult(commandId, status, detail);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["commandId"] = commandId;
        resp["status"] = status;
        return HttpResponse::ok(resp);
    });
    router.get("/api/v1/remote/commands/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }
        std::string commandId = req.getPathParam("id");
        if (commandId.empty() && req.queryParams.count("id")) commandId = req.queryParams.at("id");
        auto oc = DeviceRegistryService::instance().getCommandOutcome(commandId);
        if (!oc) {
            return HttpResponse::error(404, "Unknown commandId");
        }
        core::json::Value resp(core::json::Object{});
        resp["commandId"] = oc->commandId;
        resp["action"] = oc->action;
        resp["target"] = oc->targetDeviceId;
        resp["status"] = oc->status;
        resp["detail"] = oc->detail;
        resp["updatedMs"] = static_cast<int64_t>(oc->updatedMs);
        return HttpResponse::ok(resp);
    });

    // 22. Screen Streaming: Ingest Frame from Authenticated Agent (QOI compressed or raw)
    auto ingestScreenHandler = [](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }
        if (devOpt->status == core::DeviceStatus::Disabled ||
            devOpt->status == core::DeviceStatus::Revoked ||
            devOpt->status == core::DeviceStatus::PendingApproval) {
            return HttpResponse::error(403, "Device is disabled, revoked, or pending approval");
        }

        // Validate agent authentication token belongs strictly to this device
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) {
            token = req.getBearerToken();
        }
        if (token.empty() || devOpt->authToken.empty() || !core::security::CryptoUtils::constantTimeCompare(token, devOpt->authToken)) {
            return HttpResponse::error(401, "Invalid or missing device authentication token for device " + deviceId);
        }

        // BUG-010: Validate Content-Type header
        std::string contentType = req.getHeader("content-type");
        if (!contentType.empty()) {
            // Extract media type (before semicolon/charset)
            size_t semiPos = contentType.find(';');
            if (semiPos != std::string::npos) {
                contentType = contentType.substr(0, semiPos);
            }
            // Trim whitespace
            contentType.erase(0, contentType.find_first_not_of(" \t"));
            if (contentType.size() > 0) {
                contentType.erase(contentType.find_last_not_of(" \t") + 1);
            }

            // Allow only specific types
            static const std::set<std::string> kAllowedTypes = {
                "application/octet-stream", "image/bmp", "image/qoi"
            };
            if (kAllowedTypes.find(contentType) == kAllowedTypes.end()) {
                return HttpResponse::error(415, "Unsupported Content-Type: " + contentType);
            }
        }
        // If missing, treat as application/octet-stream (legacy compatibility)

        constexpr size_t kMaxFrameBytes = 16 * 1024 * 1024;
        // Optional: frames arriving from a direct LAN stream peer where the
        // console connects to the agent directly. The frame is still validated
        // and stored so the fallback HTTP path stays consistent.
        if (req.body.empty()) {
            return HttpResponse::error(400, "Screen frame payload is empty");
        }
        if (req.body.size() > kMaxFrameBytes) {
            return HttpResponse::error(413, "Screen frame payload exceeds the 16 MB limit");
        }

        std::vector<uint8_t> frameData(req.body.begin(), req.body.end());
        int w = 1280;
        int h = 720;
        if (core::media::isQoi(frameData.data(), frameData.size())) {
            int qoiW = 0, qoiH = 0;
            auto decoded = core::media::decodeQoi(frameData.data(), frameData.size(), qoiW, qoiH, true);
            if (decoded.empty()) {
                return HttpResponse::error(400, "Invalid QOI screen frame");
            }
            // BUG-004 FIX: Validate QOI dimensions after decode
            if (qoiW <= 0 || qoiW > 7680 || qoiH <= 0 || qoiH > 4320) {
                return HttpResponse::error(400, "QOI decoded dimensions out of bounds");
            }
            // BUG-004 FIX: Validate buffer size matches decoded dimensions
            size_t expectedSize = static_cast<size_t>(qoiW) * static_cast<size_t>(qoiH) * 4;
            if (decoded.size() != expectedSize) {
                return HttpResponse::error(400, "QOI buffer size mismatch: got " + std::to_string(decoded.size()) +
                                                 " expected " + std::to_string(expectedSize));
            }
            frameData = std::move(decoded);
            w = qoiW;
            h = qoiH;
        } else if (core::media::isBmp(frameData.data(), frameData.size())) {
            // Valid BMP image payload
        } else if (frameData.size() >= 4) {
            // Valid raw pixel/BGRA payload
        } else {
            return HttpResponse::error(415, "Screen frame must be a valid QOI, BMP, or raw pixel payload");
        }
        auto updateResult = DeviceRegistryService::instance().updateScreenFrame(
            devOpt->deviceId, std::move(frameData), w, h);
        if (!updateResult.isOk()) {
            return HttpResponse::error(400, updateResult.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    };
    router.post("/api/v1/devices/:id/screen", ingestScreenHandler);
    router.post("/devices/:id/screen", ingestScreenHandler);

    auto serveScreenFrame = [](const HttpRequest& req, const std::string& targetId) -> HttpResponse {
        std::string token = req.getHeader("x-device-token");
        if (token.empty()) {
            token = req.getBearerToken();
        }
        if (token.empty()) {
            return HttpResponse::error(401, "Authentication required: token missing");
        }

        auto devOpt = DeviceRegistryService::instance().getDevice(targetId);
        if (!devOpt) {
            return HttpResponse::error(404, "Device not registered");
        }
        if (devOpt->status == core::DeviceStatus::Disabled ||
            devOpt->status == core::DeviceStatus::Revoked ||
            devOpt->status == core::DeviceStatus::PendingApproval) {
            return HttpResponse::error(403, "Device is disabled, revoked, or pending approval");
        }

        bool isDevOwner = (!devOpt->authToken.empty() &&
                           core::security::CryptoUtils::constantTimeCompare(devOpt->authToken, token));
        auto authUser = AuthService::instance().validateToken(token);

        if (!isDevOwner && !authUser) {
            return HttpResponse::error(401, "Unauthorized access to device screen feed: valid token required");
        }

        if (authUser) {
            auto authRes = StreamSignalingService::instance().authorizeStreamAccess(devOpt->deviceId, authUser->userId, authUser->role);
            if (!authRes.isOk()) {
                return HttpResponse::error(403, "Forbidden: " + authRes.error());
            }
        }

        auto frame = DeviceRegistryService::instance().getLatestScreenFrame(devOpt->deviceId);
        // Phase 6: serve the cached frame whenever one exists — freshness is
        // the console's call (timestamp headers below). Only a missing frame
        // is 404, regardless of online state, so Offline-with-last-frame and
        // no-frame-ever stay distinguishable client-side.
        if (frame.data.empty()) {
            return HttpResponse::error(404, "No screen frame available for device: " + targetId);
        }

        // Conditional GET: check If-Modified-Since / sinceMs / timestampMs
        int64_t sinceMs = 0;
        if (req.queryParams.count("sinceMs")) {
            try { sinceMs = std::stoll(req.queryParams.at("sinceMs")); } catch (...) {}
        } else if (req.queryParams.count("timestampMs")) {
            try { sinceMs = std::stoll(req.queryParams.at("timestampMs")); } catch (...) {}
        } else if (req.headers.count("if-modified-since")) {
            try { sinceMs = std::stoll(req.headers.at("if-modified-since")); } catch (...) {}
        }

        if (sinceMs > 0 && frame.timestampMs <= sinceMs) {
            HttpResponse notMod;
            notMod.statusCode = 304;
            notMod.statusText = "Not Modified";
            notMod.headers["X-Frame-Timestamp"] = std::to_string(frame.timestampMs);
            notMod.headers["X-Timestamp-Ms"] = std::to_string(frame.timestampMs);
            notMod.headers["X-Frame-Width"] = std::to_string(frame.width > 0 ? frame.width : 1280);
            notMod.headers["X-Frame-Height"] = std::to_string(frame.height > 0 ? frame.height : 720);
            return notMod;
        }

        bool isThumb = false;
        if (req.queryParams.count("thumb")) {
            std::string t = req.queryParams.at("thumb");
            if (t == "320x180" || t == "true" || t == "1") isThumb = true;
        }

        // QOI thumbnail request: Accept: image/qoi header or ?fmt=qoi query param.
        // When set, thumbnails are returned as QOI-encoded downscaled images
        // instead of uncompressed BMP. Backward compatible: requests without
        // this header keep returning BMP exactly as before.
        bool wantQoi = false;
        if (req.headers.count("accept")) {
            const std::string& accept = req.headers.at("accept");
            if (accept.find("image/qoi") != std::string::npos) wantQoi = true;
        }
        if (req.queryParams.count("fmt") && req.queryParams.at("fmt") == "qoi") {
            wantQoi = true;
        }

        int frameW = frame.width > 0 ? frame.width : 1280;
        int frameH = frame.height > 0 ? frame.height : 720;
        const uint8_t* rawPixels = frame.data.data();
        size_t rawSize = frame.data.size();
        const bool isBmpPayload = (frame.data.size() >= 2 && frame.data[0] == 'B' && frame.data[1] == 'M');
        if (rawSize >= 54 && isBmpPayload) {
            rawPixels += 54;
            rawSize -= 54;
        }
        // Heap-safety: never trust stored dimensions over the actual buffer.
        // A short/corrupt buffer with large dimensions used to over-read in
        // wrapBmp below (crashed the server process). BMP payloads carry
        // their own header and pass through untouched.
        if (!isBmpPayload) {
            const int64_t need = static_cast<int64_t>(frameW) * static_cast<int64_t>(frameH) * 4;
            if (frameW <= 0 || frameH <= 0 || frameW > 7680 || frameH > 4320 ||
                static_cast<int64_t>(rawSize) < need) {
                return HttpResponse::error(404, "No valid screen frame available for device: " + targetId);
            }
        }

        std::vector<uint8_t> bmp;
        std::vector<uint8_t> qoi;
        int outW = frameW;
        int outH = frameH;
        bool isQoiPayload = false;
        // QOI thumbnail path: downscale + QOI encode when client requests it.
        if (isThumb && wantQoi && frameW >= 1280 && frameH >= 720 &&
            frameW % 4 == 0 && frameH % 4 == 0 &&
            static_cast<int64_t>(rawSize) >= static_cast<int64_t>(frameW) * frameH * 4) {
            auto thumbBgra = core::media::downsampleBgra4x(rawPixels, frameW, frameH);
            qoi = core::media::encodeQoi(thumbBgra.data(), frameW / 4, frameH / 4, true);
            isQoiPayload = !qoi.empty();
            outW = frameW / 4;
            outH = frameH / 4;
        }
        // BMP thumbnail path: existing behavior unchanged.
        else if (isThumb && !isBmpPayload && frameW >= 1280 && frameH >= 720 &&
            frameW % 4 == 0 && frameH % 4 == 0 &&
            static_cast<int64_t>(rawSize) >= static_cast<int64_t>(frameW) * frameH * 4) {
            auto thumbBgra = core::media::downsampleBgra4x(rawPixels, frameW, frameH);
            bmp = core::media::wrapBmp(thumbBgra.data(), frameW / 4, frameH / 4);
            outW = frameW / 4;
            outH = frameH / 4;
        } else if (!isThumb) {
            // QOI only when a focus stream is active AND the requester owns it
            // (faculty who started it, or admin). All other requests stay BMP.
            bool focusQoi = false;
            if (authUser) {
                auto focusState = StreamSignalingService::instance().getFocusState(
                    devOpt->deviceId, authUser->userId, authUser->role);
                if (focusState.has_value()) {
                    bool isOwner = (authUser->role == core::UserRole::Admin) ||
                                   (focusState->facultyId == authUser->userId);
                    if (isOwner) {
                        focusQoi = true;
                    }
                }
            }
            if (focusQoi) {
                qoi = core::media::encodeQoi(rawPixels, frameW, frameH, true);
                isQoiPayload = !qoi.empty();
                outW = frameW;
                outH = frameH;
            } else {
                if (frame.data.size() >= 54 && frame.data[0] == 'B' && frame.data[1] == 'M') {
                    bmp = frame.data;
                } else {
                    bmp = core::media::wrapBmp(frame.data.data(), frameW, frameH);
                }
            }
        } else {
            if (frame.data.size() >= 54 && frame.data[0] == 'B' && frame.data[1] == 'M') {
                bmp = frame.data;
            } else {
                bmp = core::media::wrapBmp(frame.data.data(), frameW, frameH);
            }
        }

        if (isQoiPayload) {
            auto resp = HttpResponse::raw(200, "image/qoi",
                std::string(reinterpret_cast<const char*>(qoi.data()), qoi.size()));
            resp.headers["Cache-Control"] = "no-cache, no-store, must-revalidate";
            resp.headers["X-Frame-Width"] = std::to_string(outW);
            resp.headers["X-Frame-Height"] = std::to_string(outH);
            resp.headers["X-Frame-Timestamp"] = std::to_string(frame.timestampMs);
            resp.headers["X-Timestamp-Ms"] = std::to_string(frame.timestampMs);
            resp.headers["X-Frame-Format"] = "qoi";
            return resp;
        }
        auto resp = HttpResponse::raw(200, "image/bmp", std::string(reinterpret_cast<const char*>(bmp.data()), bmp.size()));
        resp.headers["Cache-Control"] = "no-cache, no-store, must-revalidate";
        resp.headers["X-Frame-Width"] = std::to_string(outW);
        resp.headers["X-Frame-Height"] = std::to_string(outH);
        resp.headers["X-Frame-Timestamp"] = std::to_string(frame.timestampMs);
        resp.headers["X-Timestamp-Ms"] = std::to_string(frame.timestampMs);
        return resp;

    };

    // 23. Screen Streaming: Fetch Latest Remote Frame (by UUID)
    auto getScreenByIdHandler = [serveScreenFrame](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) {
            return HttpResponse::error(400, "deviceId is required");
        }
        return serveScreenFrame(req, deviceId);
    };
    router.get("/api/v1/devices/:id/screen", getScreenByIdHandler);
    router.get("/devices/:id/screen", getScreenByIdHandler);

    // 23b. Screen Streaming: Fetch Latest Remote Frame by MAC address.
    // Phase 2 (KMS-D-008): the mac token is resolved to a canonical deviceId
    // first (registry id, then normalized MAC scan). Previously the raw mac
    // string was passed as a device id, so grid thumbUrls 404'd unless
    // deviceId happened to equal the MAC.
    auto getScreenByMacHandler = [serveScreenFrame](const HttpRequest& req) {
        std::string mac = req.getPathParam("mac");
        if (mac.empty() && req.queryParams.count("mac")) mac = req.queryParams.at("mac");
        if (mac.empty()) {
            std::string p = req.path;
            auto pos1 = p.find("/by-mac/");
            if (pos1 != std::string::npos) {
                auto pos2 = p.find('/', pos1 + 8);
                if (pos2 != std::string::npos) mac = p.substr(pos1 + 8, pos2 - (pos1 + 8));
                else mac = p.substr(pos1 + 8);
            }
        }
        if (mac.empty()) {
            return HttpResponse::error(400, "mac address parameter is required");
        }
        auto resolved = resolveDeviceIdByMacOrId(mac);
        if (!resolved) {
            return HttpResponse::error(404, "Device not registered");
        }
        return serveScreenFrame(req, *resolved);
    };
    router.get("/api/v1/devices/by-mac/:mac/screen", getScreenByMacHandler);
    router.get("/devices/by-mac/:mac/screen", getScreenByMacHandler);

    // 23c. Devices Grid Endpoint: Thumbnail grid telemetry
    auto devicesGridHandler = [](const HttpRequest& req) {
        // The fleet grid exposes every workstation (hostname/IP/MAC/status).
        // It requires an authenticated *user* session (faculty/admin/student
        // dashboard scope); raw device tokens are bound to a single device
        // and must never enumerate the whole lab if one station is breached.
        std::string token = req.getBearerToken();
        if (token.empty()) {
            return HttpResponse::error(401, "Authentication required: token missing");
        }

        auto authUser = AuthService::instance().validateToken(token);
        if (!authUser) {
            return HttpResponse::error(401, "Unauthorized access to device grid");
        }

        auto allDevs = DeviceRegistryService::instance().getAllDevices();

        // Sort by assignedSeat, then MAC
        std::sort(allDevs.begin(), allDevs.end(), [](const core::DeviceInfo& a, const core::DeviceInfo& b) {
            if (!a.assignedSeat.empty() && !b.assignedSeat.empty() && a.assignedSeat != b.assignedSeat) {
                return a.assignedSeat < b.assignedSeat;
            }
            if (!a.assignedSeat.empty() && b.assignedSeat.empty()) return true;
            if (a.assignedSeat.empty() && !b.assignedSeat.empty()) return false;
            std::string macA = a.macAddresses.empty() ? "" : core::normalizeMac(a.macAddresses.front());
            std::string macB = b.macAddresses.empty() ? "" : core::normalizeMac(b.macAddresses.front());
            return macA < macB;
        });

        core::json::Array arr;

        for (const auto& dev : allDevs) {
            core::json::Value item(core::json::Object{});
            std::string normMac = dev.macAddresses.empty() ? "" : core::normalizeMac(dev.macAddresses.front());
            item["mac"] = normMac;
            item["ip"] = dev.currentIpAddress;
            item["hostname"] = dev.hostname;
            item["deviceId"] = dev.deviceId;
            item["assignedSeat"] = dev.assignedSeat;

            item["status"] = deriveDisplayStatus(dev.status, dev.lastSeen);

            // Freshness metadata
            int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            int64_t lastSeenMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                dev.lastSeen.time_since_epoch()).count();
            item["lastSeenMs"] = lastSeenMs;
            auto latestFrame = DeviceRegistryService::instance().getLatestScreenFrame(dev.deviceId);
            item["frameAgeMs"] = latestFrame.data.empty()
                ? static_cast<int64_t>(-1)
                : (nowMs - latestFrame.timestampMs);

            if (!dev.deviceId.empty()) {
                item["thumbUrl"] = "/api/v1/devices/" + dev.deviceId + "/screen?thumb=320x180";
            } else if (!normMac.empty()) {
                item["thumbUrl"] = "/api/v1/devices/by-mac/" + normMac + "/screen?thumb=320x180";
            }

            arr.push_back(std::move(item));
        }

        core::json::Value resp(core::json::Object{});
        resp["devices"] = core::json::Value(arr);
        resp["count"] = static_cast<int64_t>(arr.size());
        return HttpResponse::ok(resp);
    };
    router.get("/api/v1/devices/grid", devicesGridHandler);
    router.get("/devices/grid", devicesGridHandler);

    // 24a. Focus View: Start focus for a device (QOI single-student live view)
    router.post("/api/v1/devices/:id/focus/start", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");
        if (sess->role == core::UserRole::Student) {
            return HttpResponse::error(403, "Forbidden: Students cannot start focus view");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto body = req.json();
        int width = body.hasKey("width") ? body["width"].asInt(core::constants::FOCUS_WIDTH_DEFAULT) : core::constants::FOCUS_WIDTH_DEFAULT;
        int height = body.hasKey("height") ? body["height"].asInt(core::constants::FOCUS_HEIGHT_DEFAULT) : core::constants::FOCUS_HEIGHT_DEFAULT;
        int fps = body.hasKey("fps") ? body["fps"].asInt(core::constants::FOCUS_FPS_DEFAULT) : core::constants::FOCUS_FPS_DEFAULT;

        auto res = StreamSignalingService::instance().startFocus(
            deviceId, sess->userId, sess->role, width, height, fps);
        if (!res.isOk()) {
            int code = (res.error().find("Forbidden") != std::string::npos) ? 403 : 400;
            return HttpResponse::error(code, res.error());
        }

        // Immediately notify the agent to switch capture to focus resolution/fps.
        {
            core::json::Value fp(core::json::Object{});
            fp["width"] = width;
            fp["height"] = height;
            fp["fps"] = fps;
            DeviceRegistryService::instance().queueCommand(deviceId, "focus_start", fp.serialize());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["focusSessionId"] = res.value();
        resp["deviceId"] = deviceId;
        resp["width"] = width;
        resp["height"] = height;
        resp["fps"] = fps;
        return HttpResponse::ok(resp);
    });

    // 24b. Focus View: Stop focus for a device
    router.post("/api/v1/devices/:id/focus/stop", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto res = StreamSignalingService::instance().stopFocus(
            deviceId, sess->userId, sess->role);
        if (!res.isOk()) {
            int code = (res.error().find("Forbidden") != std::string::npos) ? 403 : 404;
            return HttpResponse::error(code, res.error());
        }

        // Return the agent to normal grid capture resolution/fps.
        DeviceRegistryService::instance().queueCommand(deviceId, "focus_stop", "{}");

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 24c. Focus View: Get focus state (console polling)
    router.get("/api/v1/devices/:id/focus/state", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto state = StreamSignalingService::instance().getFocusState(
            deviceId, sess->userId, sess->role);
        if (!state.has_value()) {
            core::json::Value resp(core::json::Object{});
            resp["active"] = false;
            return HttpResponse::ok(resp);
        }

        core::json::Value resp(core::json::Object{});
        resp["active"] = true;
        resp["focusSessionId"] = state->focusSessionId;
        resp["width"] = state->width;
        resp["height"] = state->height;
        resp["fps"] = state->fps;
        return HttpResponse::ok(resp);
    });

    // 24d. Focus View: Record console poll (idle-stop detection)
    router.post("/api/v1/devices/:id/focus/poll", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) return HttpResponse::error(401, "Unauthorized");

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto res = StreamSignalingService::instance().recordFocusPoll(
            deviceId, sess->userId, sess->role);
        if (!res.isOk()) {
            return HttpResponse::error(404, res.error());
        }
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 24e. WebRTC Screen Streaming & Signaling Endpoints
    struct StreamAuthPrincipal {
        std::string userId;
        core::UserRole role = core::UserRole::Student;
        bool authenticated = false;
        int status = 200;
        std::string error;
    };

    auto authenticateStreamRequest = [](const HttpRequest& req, const std::string& targetDeviceId) -> StreamAuthPrincipal {
        StreamAuthPrincipal princ;

        // 1. Extract credentials
        std::string devToken = req.getHeader("x-device-token");
        std::string bearerToken = req.getBearerToken();
        std::string token = !devToken.empty() ? devToken : bearerToken;

        if (token.empty()) {
            princ.status = 401;
            princ.error = "Authentication token required";
            return princ;
        }

        // 2. Try User Session authentication (Faculty, Admin, Student)
        auto sess = AuthService::instance().validateToken(bearerToken.empty() ? token : bearerToken);
        if (sess) {
            princ.userId = sess->userId;
            princ.role = sess->role;
            princ.authenticated = true;
            return princ;
        }

        // 3. Try Device Token authentication (Bound strictly to targetDeviceId)
        if (!targetDeviceId.empty()) {
            auto devOpt = DeviceRegistryService::instance().getDevice(targetDeviceId);
            if (devOpt && !devOpt->authToken.empty()) {
                bool tokenMatches = (!devToken.empty() && core::security::CryptoUtils::constantTimeCompare(devOpt->authToken, devToken)) ||
                                    (!bearerToken.empty() && core::security::CryptoUtils::constantTimeCompare(devOpt->authToken, bearerToken));
                if (tokenMatches) {
                    if (devOpt->status == core::DeviceStatus::Disabled ||
                        devOpt->status == core::DeviceStatus::Revoked ||
                        devOpt->status == core::DeviceStatus::PendingApproval) {
                        princ.status = 403;
                        princ.error = "Forbidden: Workstation is disabled, revoked, or pending approval";
                        return princ;
                    }
                    princ.userId = targetDeviceId; // Authenticated principal is bound to this device identity
                    princ.role = core::UserRole::Student;
                    princ.authenticated = true;
                    return princ;
                }
            }
        }

        // 4. If neither user session nor valid device token for this device matched, reject with 401
        princ.status = 401;
        princ.error = "Invalid or expired authentication credentials";
        return princ;
    };

    // 24f. Post WebRTC Offer
    router.post("/api/v1/streams/:deviceId/offer", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto body = req.json();
        core::media::SdpSessionDescription offer;
        offer.type = body["type"].isString() ? body["type"].asString() : "offer";
        offer.sdp = body["sdp"].isString() ? body["sdp"].asString() : "";
        offer.senderId = princ.userId;
        offer.targetDeviceId = deviceId;

        if (offer.sdp.empty()) return HttpResponse::error(400, "sdp is required");

        auto res = StreamSignalingService::instance().postOffer(deviceId, offer, princ.userId, princ.role);
        if (!res.isOk()) return HttpResponse::error(403, res.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 24g. Get WebRTC Offer
    router.get("/api/v1/streams/:deviceId/offer", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto auth = StreamSignalingService::instance().authorizeStreamAccess(deviceId, princ.userId, princ.role);
        if (!auth.isOk()) {
            return HttpResponse::error(403, auth.error());
        }

        auto offerOpt = StreamSignalingService::instance().getOffer(deviceId, princ.userId, princ.role);
        if (!offerOpt.has_value()) {
            if (princ.role != core::UserRole::Admin && princ.role != core::UserRole::Faculty) {
                return HttpResponse::error(403, "Forbidden: Only faculty or administrator can retrieve stream offers");
            }
            return HttpResponse::error(404, "No pending offer for device: " + deviceId);
        }

        core::json::Value resp(core::json::Object{});
        resp["deviceId"] = deviceId;
        resp["type"] = offerOpt->type;
        resp["sdp"] = offerOpt->sdp;
        resp["timestampMs"] = static_cast<int64_t>(offerOpt->timestampMs);
        return HttpResponse::ok(resp);
    });

    // 24h. Post WebRTC Answer
    router.post("/api/v1/streams/:deviceId/answer", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto body = req.json();
        core::media::SdpSessionDescription answer;
        answer.type = body["type"].isString() ? body["type"].asString() : "answer";
        answer.sdp = body["sdp"].isString() ? body["sdp"].asString() : "";
        answer.senderId = princ.userId;
        answer.targetDeviceId = deviceId;

        if (answer.sdp.empty()) return HttpResponse::error(400, "sdp is required");

        auto res = StreamSignalingService::instance().postAnswer(deviceId, answer, princ.userId, princ.role);
        if (!res.isOk()) return HttpResponse::error(403, res.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 24i. Get WebRTC Answer
    router.get("/api/v1/streams/:deviceId/answer", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto auth = StreamSignalingService::instance().authorizeStreamAccess(deviceId, princ.userId, princ.role);
        if (!auth.isOk()) {
            return HttpResponse::error(403, auth.error());
        }

        auto ansOpt = StreamSignalingService::instance().getAnswer(deviceId, princ.userId, princ.role);
        if (!ansOpt.has_value()) {
            return HttpResponse::error(404, "No answer available for device: " + deviceId);
        }

        core::json::Value resp(core::json::Object{});
        resp["deviceId"] = deviceId;
        resp["type"] = ansOpt->type;
        resp["sdp"] = ansOpt->sdp;
        resp["timestampMs"] = static_cast<int64_t>(ansOpt->timestampMs);
        return HttpResponse::ok(resp);
    });

    // 24j. Exchange ICE Candidate
    router.post("/api/v1/streams/:deviceId/ice-candidate", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto body = req.json();
        core::media::IceCandidate cand;
        cand.candidate = body["candidate"].isString() ? body["candidate"].asString() : "";
        cand.sdpMid = body["sdpMid"].isString() ? body["sdpMid"].asString() : "";
        cand.sdpMLineIndex = body["sdpMLineIndex"].isNumber() ? body["sdpMLineIndex"].asInt() : 0;
        cand.usernameFragment = body["usernameFragment"].isString() ? body["usernameFragment"].asString() : "";
        cand.senderId = princ.userId;
        cand.targetDeviceId = deviceId;

        auto res = StreamSignalingService::instance().addIceCandidate(deviceId, cand, princ.userId, princ.role);
        if (!res.isOk()) return HttpResponse::error(403, res.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 24k. Get Queued ICE Candidates
    router.get("/api/v1/streams/:deviceId/ice-candidates", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto auth = StreamSignalingService::instance().authorizeStreamAccess(deviceId, princ.userId, princ.role);
        if (!auth.isOk()) {
            return HttpResponse::error(403, auth.error());
        }

        auto cands = StreamSignalingService::instance().getAndClearIceCandidates(deviceId, princ.userId, princ.role);

        core::json::Value arr(core::json::Array{});
        for (const auto& c : cands) {
            core::json::Value cObj(core::json::Object{});
            cObj["candidate"] = c.candidate;
            cObj["sdpMid"] = c.sdpMid;
            cObj["sdpMLineIndex"] = c.sdpMLineIndex;
            cObj["usernameFragment"] = c.usernameFragment;
            arr.push_back(cObj);
        }

        core::json::Value resp(core::json::Object{});
        resp["deviceId"] = deviceId;
        resp["candidates"] = arr;
        return HttpResponse::ok(resp);
    });

    // 24l. Start Real-Time Stream Session
    router.post("/api/v1/streams/:deviceId/start", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto body = req.json();
        std::string transportStr = body["transport"].isString() ? body["transport"].asString() : "WEBRTC_H264";
        core::media::StreamTransportType transport = core::media::StreamTransportType::WebRtc_H264;
        if (transportStr == "WEBRTC_VP8") transport = core::media::StreamTransportType::WebRtc_VP8;
        else if (transportStr == "QOI_FALLBACK") transport = core::media::StreamTransportType::Qoi_Fallback;

        auto res = StreamSignalingService::instance().startStream(deviceId, transport, princ.userId, princ.role);
        if (!res.isOk()) return HttpResponse::error(403, res.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["transport"] = std::string(core::media::transportTypeToString(transport));
        resp["status"] = "LIVE";
        return HttpResponse::ok(resp);
    });

    // 24m. Stop Real-Time Stream Session
    router.post("/api/v1/streams/:deviceId/stop", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto res = StreamSignalingService::instance().stopStream(deviceId, princ.userId, princ.role);
        if (!res.isOk()) return HttpResponse::error(403, res.error());

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deviceId"] = deviceId;
        resp["status"] = "INACTIVE";
        return HttpResponse::ok(resp);
    });

    // 24n. Get Stream Session Metrics & Status
    router.get("/api/v1/streams/:deviceId/status", [authenticateStreamRequest](const HttpRequest& req) {
        std::string deviceId = req.getPathParam("deviceId");
        auto princ = authenticateStreamRequest(req, deviceId);
        if (!princ.authenticated) {
            return HttpResponse::error(princ.status, princ.error);
        }

        auto metricsOpt = StreamSignalingService::instance().getStreamMetrics(deviceId, princ.userId, princ.role);
        if (!metricsOpt.has_value()) {
            return HttpResponse::error(403, "Forbidden: Unauthorized access to stream metrics for device " + deviceId);
        }

        core::json::Value resp(core::json::Object{});
        resp["deviceId"] = deviceId;
        resp["status"] = std::string(core::media::streamStateToString(metricsOpt->state));
        resp["transport"] = std::string(core::media::transportTypeToString(metricsOpt->transportType));
        resp["fps"] = metricsOpt->currentFps;
        resp["width"] = metricsOpt->resolutionWidth;
        resp["height"] = metricsOpt->resolutionHeight;
        resp["bitrateKbps"] = metricsOpt->bitrateKbps;
        resp["latencyMs"] = metricsOpt->latencyMs;
        resp["lastFrameTimestampMs"] = static_cast<int64_t>(metricsOpt->lastFrameTimestampMs);
        return HttpResponse::ok(resp);
    });

    // 26b. Database Snapshot Replication & Conflict-Free Sync (/sync/snapshot)
    auto syncSnapshotPostHandler = [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        if (token.empty()) {
            return HttpResponse::error(401, "Unauthorized: Bearer token required for snapshot replication");
        }
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: Invalid or expired session token");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required for snapshot replication");
        }

        auto body = req.json();
        if (!body.isObject()) {
            return HttpResponse::error(400, "Invalid JSON payload for snapshot sync");
        }

        auto& db = db::DatabaseManager::instance();
        int appliedCount = 0;

        if (body.hasKey("users") && body["users"].isArray()) {
            for (const auto& uVal : body["users"].asArray()) {
                if (!uVal.isObject()) continue;
                std::string userId = uVal["userId"].asString();
                std::string email = uVal["email"].asString();
                std::string username = uVal["username"].asString();
                uint64_t incomingRev = static_cast<uint64_t>(uVal["revision"].asInt64(1));
                int64_t incomingUpdated = uVal["updatedAtMs"].asInt64(0);
                bool incomingDeleted = uVal["deleted"].asBool(false);

                // Reconcile using DatabaseManager index lookups (m_userByEmailIndex, m_userByUsernameIndex, id) including tombstones
                std::optional<core::UserRecord> existing;
                if (!userId.empty()) {
                    existing = db.getUserById(userId, true);
                }
                if (!existing && !email.empty()) {
                    existing = db.getUserByEmail(email, true);
                }
                if (!existing && !username.empty()) {
                    existing = db.getUserByUsername(username, true);
                }

                if (existing) {
                    // Rule: Never resurrect a deleted tombstone unless incoming has strictly higher revision
                    if (existing->deleted && !incomingDeleted && incomingRev <= existing->revision) {
                        continue;
                    }

                    if (incomingRev > existing->revision ||
                        (incomingRev == existing->revision && incomingUpdated > existing->updatedAtMs)) {
                        core::UserRecord rec = *existing;
                        if (uVal.hasKey("fullName")) rec.fullName = uVal["fullName"].asString();
                        if (uVal.hasKey("email")) rec.email = uVal["email"].asString();
                        if (uVal.hasKey("username")) rec.username = uVal["username"].asString();
                        if (uVal.hasKey("passwordHash") && !uVal["passwordHash"].asString().empty()) {
                            rec.passwordHash = uVal["passwordHash"].asString();
                        }
                        if (uVal.hasKey("role")) {
                            rec.role = core::stringToRole(uVal["role"].asString());
                        }
                        rec.isActive = uVal["isActive"].asBool(rec.isActive);
                        if (uVal.hasKey("registrationNumber")) rec.registrationNumber = uVal["registrationNumber"].asString();
                        if (uVal.hasKey("employeeId")) rec.employeeId = uVal["employeeId"].asString();
                        if (uVal.hasKey("department")) rec.department = uVal["department"].asString();
                        if (uVal.hasKey("macAddress")) rec.macAddress = uVal["macAddress"].asString();
                        if (uVal.hasKey("ipOrHostname")) rec.ipOrHostname = uVal["ipOrHostname"].asString();
                        if (uVal.hasKey("courseCoordinator")) rec.courseCoordinator = uVal["courseCoordinator"].asString();
                        if (uVal.hasKey("assignedClassId")) rec.assignedClassId = uVal["assignedClassId"].asString();
                        if (uVal.hasKey("assignedClassName")) rec.assignedClassName = uVal["assignedClassName"].asString();
                        rec.mustChangePassword = uVal["mustChangePassword"].asBool(rec.mustChangePassword);
                        rec.revision = incomingRev;
                        rec.updatedAtMs = incomingUpdated > 0 ? incomingUpdated : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                        rec.deleted = incomingDeleted;

                        (void)db.saveUser(rec);
                        appliedCount++;
                    }
                } else if (!userId.empty() && !incomingDeleted) {
                    core::UserRecord rec;
                    rec.userId = userId;
                    rec.username = username.empty() ? userId : username;
                    rec.email = email;
                    rec.fullName = uVal.hasKey("fullName") ? uVal["fullName"].asString() : "User";
                    rec.passwordHash = uVal.hasKey("passwordHash") ? uVal["passwordHash"].asString() : "";
                    rec.role = uVal.hasKey("role") ? core::stringToRole(uVal["role"].asString()) : core::UserRole::Student;
                    rec.isActive = uVal["isActive"].asBool(true);
                    rec.registrationNumber = uVal["registrationNumber"].asString();
                    rec.employeeId = uVal["employeeId"].asString();
                    rec.department = uVal["department"].asString();
                    rec.macAddress = uVal["macAddress"].asString();
                    rec.ipOrHostname = uVal["ipOrHostname"].asString();
                    rec.courseCoordinator = uVal["courseCoordinator"].asString();
                    rec.assignedClassId = uVal["assignedClassId"].asString();
                    rec.assignedClassName = uVal["assignedClassName"].asString();
                    rec.mustChangePassword = uVal["mustChangePassword"].asBool(false);
                    rec.revision = incomingRev;
                    rec.updatedAtMs = incomingUpdated > 0 ? incomingUpdated : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                    rec.deleted = false;

                    (void)db.saveUser(rec);
                    appliedCount++;
                }
            }
        }

        if (body.hasKey("classes") && body["classes"].isArray()) {
            for (const auto& cVal : body["classes"].asArray()) {
                if (!cVal.isObject()) continue;
                std::string classId = cVal["classId"].asString();
                if (classId.empty()) continue;

                uint64_t incomingRev = static_cast<uint64_t>(cVal["revision"].asInt64(1));
                int64_t incomingUpdated = cVal["updatedAtMs"].asInt64(0);
                bool incomingDeleted = cVal["deleted"].asBool(false);

                auto existing = db.getClassById(classId, true);
                if (existing) {
                    if (existing->deleted && !incomingDeleted && incomingRev <= existing->revision) {
                        continue; // Protect tombstone against stale resurrection
                    }

                    if (incomingRev > existing->revision ||
                        (incomingRev == existing->revision && incomingUpdated > existing->updatedAtMs)) {
                        core::ClassRecord rec = *existing;
                        if (cVal.hasKey("courseCode")) rec.courseCode = cVal["courseCode"].asString();
                        if (cVal.hasKey("courseName")) rec.courseName = cVal["courseName"].asString();
                        if (cVal.hasKey("section")) rec.section = cVal["section"].asString();
                        if (cVal.hasKey("academicYear")) rec.academicYear = cVal["academicYear"].asString();
                        if (cVal.hasKey("semester")) rec.semester = cVal["semester"].asInt(6);
                        if (cVal.hasKey("assignedFacultyId")) rec.assignedFacultyId = cVal["assignedFacultyId"].asString();
                        if (cVal.hasKey("assignedFacultyEmail")) rec.assignedFacultyEmail = cVal["assignedFacultyEmail"].asString();
                        if (cVal.hasKey("assignedFacultyName")) rec.assignedFacultyName = cVal["assignedFacultyName"].asString();
                        if (cVal.hasKey("labRoom")) rec.labRoom = cVal["labRoom"].asString();
                        if (cVal.hasKey("scheduleTiming")) rec.scheduleTiming = cVal["scheduleTiming"].asString();

                        if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                            rec.enrolledStudentIds.clear();
                            for (const auto& sVal : cVal["enrolledStudentIds"].asArray()) {
                                if (sVal.isString()) rec.enrolledStudentIds.push_back(sVal.asString());
                            }
                        }
                        rec.revision = incomingRev;
                        rec.updatedAtMs = incomingUpdated > 0 ? incomingUpdated : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                        rec.deleted = incomingDeleted;

                        (void)db.saveClass(rec);
                        appliedCount++;
                    }
                } else if (!incomingDeleted) {
                    core::ClassRecord rec;
                    rec.classId = classId;
                    rec.courseCode = cVal.hasKey("courseCode") ? cVal["courseCode"].asString() : "";
                    rec.courseName = cVal.hasKey("courseName") ? cVal["courseName"].asString() : "";
                    rec.section = cVal.hasKey("section") ? cVal["section"].asString() : "Section A";
                    rec.academicYear = cVal.hasKey("academicYear") ? cVal["academicYear"].asString() : "2026-2027";
                    rec.semester = cVal.hasKey("semester") ? cVal["semester"].asInt(6) : 6;
                    rec.assignedFacultyId = cVal.hasKey("assignedFacultyId") ? cVal["assignedFacultyId"].asString() : "";
                    rec.assignedFacultyEmail = cVal.hasKey("assignedFacultyEmail") ? cVal["assignedFacultyEmail"].asString() : "";
                    rec.assignedFacultyName = cVal.hasKey("assignedFacultyName") ? cVal["assignedFacultyName"].asString() : "";
                    rec.labRoom = cVal.hasKey("labRoom") ? cVal["labRoom"].asString() : "";
                    rec.scheduleTiming = cVal.hasKey("scheduleTiming") ? cVal["scheduleTiming"].asString() : "";

                    if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                        for (const auto& sVal : cVal["enrolledStudentIds"].asArray()) {
                            if (sVal.isString()) rec.enrolledStudentIds.push_back(sVal.asString());
                        }
                    }
                    rec.revision = incomingRev;
                    rec.updatedAtMs = incomingUpdated > 0 ? incomingUpdated : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                    rec.deleted = false;

                    (void)db.saveClass(rec);
                    appliedCount++;
                }
            }
        }

        if (appliedCount > 0) {
            SessionCoordinatorService::instance().reloadFromDatabase();
        }

        core::json::Value resp(core::json::Object{});
        resp["status"] = "synced";
        resp["success"] = true;
        resp["appliedCount"] = appliedCount;
        resp["dbVersion"] = static_cast<int64_t>(db.getDatabaseVersion());
        resp["totalUsers"] = static_cast<int64_t>(db.getAllUsers().size());
        resp["timestamp"] = core::DateTime::nowIso8601();

        core::json::Value uArr(core::json::Array{});
        for (const auto& u : db.getAllUsers()) {
            core::json::Value obj(core::json::Object{});
            obj["userId"] = u.userId;
            obj["username"] = u.username;
            obj["email"] = u.email;
            obj["fullName"] = u.fullName;
            obj["role"] = std::string(core::roleToString(u.role));
            obj["isActive"] = u.isActive;
            obj["registrationNumber"] = u.registrationNumber;
            obj["employeeId"] = u.employeeId;
            obj["department"] = u.department;
            obj["macAddress"] = u.macAddress;
            obj["ipOrHostname"] = u.ipOrHostname;
            obj["courseCoordinator"] = u.courseCoordinator;
            obj["assignedClassId"] = u.assignedClassId;
            obj["assignedClassName"] = u.assignedClassName;
            obj["mustChangePassword"] = u.mustChangePassword;
            obj["revision"] = static_cast<int64_t>(u.revision);
            obj["updatedAtMs"] = static_cast<int64_t>(u.updatedAtMs);
            obj["deleted"] = u.deleted;
            uArr.push_back(obj);
        }
        resp["users"] = std::move(uArr);

        core::json::Value cArr(core::json::Array{});
        for (const auto& [_, c] : db.getClassesMap()) {
            core::json::Value obj(core::json::Object{});
            obj["classId"] = c.classId;
            obj["courseCode"] = c.courseCode;
            obj["courseName"] = c.courseName;
            obj["section"] = c.section;
            obj["academicYear"] = c.academicYear;
            obj["semester"] = c.semester;
            obj["assignedFacultyId"] = c.assignedFacultyId;
            obj["assignedFacultyEmail"] = c.assignedFacultyEmail;
            obj["assignedFacultyName"] = c.assignedFacultyName;
            obj["labRoom"] = c.labRoom;
            obj["scheduleTiming"] = c.scheduleTiming;
            obj["timing"] = c.scheduleTiming; // alias (KMS-D-014)
            core::json::Value stArr(core::json::Array{});
            for (const auto& s : c.enrolledStudentIds) {
                stArr.push_back(core::json::Value(s));
            }
            obj["enrolledStudentIds"] = stArr;
            obj["revision"] = static_cast<int64_t>(c.revision);
            obj["updatedAtMs"] = static_cast<int64_t>(c.updatedAtMs);
            obj["deleted"] = c.deleted;
            cArr.push_back(obj);
        }
        resp["classes"] = std::move(cArr);

        core::json::Value dArr(core::json::Array{});
        for (const auto& [_, d] : db.getDevicesMap()) {
            core::json::Value obj(core::json::Object{});
            obj["deviceId"] = d.deviceId;
            obj["hostname"] = d.hostname;
            obj["currentIp"] = d.currentIpAddress;
            obj["currentIpAddress"] = d.currentIpAddress; // alias (KMS-D-014)
            obj["status"] = std::string(core::deviceStatusToString(d.status));
            dArr.push_back(obj);
        }
        resp["devices"] = std::move(dArr);

        return HttpResponse::ok(resp);
    };

    auto syncSnapshotGetHandler = [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        if (token.empty()) {
            return HttpResponse::error(401, "Unauthorized: Bearer token required for snapshot export");
        }
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized: Invalid or expired session token");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required for snapshot export");
        }

        auto& db = db::DatabaseManager::instance();
        core::json::Value root(core::json::Object{});
        root["dbVersion"] = static_cast<int64_t>(db.getDatabaseVersion());

        core::json::Value uArr(core::json::Array{});
        for (const auto& u : db.getAllUsers()) {
            core::json::Value obj(core::json::Object{});
            obj["userId"] = u.userId;
            obj["username"] = u.username;
            obj["email"] = u.email;
            obj["fullName"] = u.fullName;
            obj["role"] = std::string(core::roleToString(u.role));
            obj["isActive"] = u.isActive;
            obj["registrationNumber"] = u.registrationNumber;
            obj["employeeId"] = u.employeeId;
            obj["department"] = u.department;
            obj["macAddress"] = u.macAddress;
            obj["ipOrHostname"] = u.ipOrHostname;
            obj["courseCoordinator"] = u.courseCoordinator;
            obj["assignedClassId"] = u.assignedClassId;
            obj["assignedClassName"] = u.assignedClassName;
            obj["mustChangePassword"] = u.mustChangePassword;
            obj["revision"] = static_cast<int64_t>(u.revision);
            obj["updatedAtMs"] = static_cast<int64_t>(u.updatedAtMs);
            obj["deleted"] = u.deleted;
            uArr.push_back(obj);
        }
        root["users"] = uArr;

        core::json::Value cArr(core::json::Array{});
        for (const auto& [_, c] : db.getClassesMap()) {
            core::json::Value obj(core::json::Object{});
            obj["classId"] = c.classId;
            obj["courseCode"] = c.courseCode;
            obj["courseName"] = c.courseName;
            obj["section"] = c.section;
            obj["academicYear"] = c.academicYear;
            obj["semester"] = c.semester;
            obj["assignedFacultyId"] = c.assignedFacultyId;
            obj["assignedFacultyEmail"] = c.assignedFacultyEmail;
            obj["assignedFacultyName"] = c.assignedFacultyName;
            obj["labRoom"] = c.labRoom;
            obj["scheduleTiming"] = c.scheduleTiming;
            obj["timing"] = c.scheduleTiming; // alias (KMS-D-014)
            core::json::Value stArr(core::json::Array{});
            for (const auto& s : c.enrolledStudentIds) {
                stArr.push_back(core::json::Value(s));
            }
            obj["enrolledStudentIds"] = stArr;
            obj["revision"] = static_cast<int64_t>(c.revision);
            obj["updatedAtMs"] = static_cast<int64_t>(c.updatedAtMs);
            obj["deleted"] = c.deleted;
            cArr.push_back(obj);
        }
        root["classes"] = cArr;

        root["timestamp"] = core::DateTime::nowIso8601();
        return HttpResponse::ok(root);
    };


    router.post("/api/v1/sync/snapshot", syncSnapshotPostHandler);
    router.post("/sync/snapshot", syncSnapshotPostHandler);
    router.get("/api/v1/sync/snapshot", syncSnapshotGetHandler);
    router.get("/sync/snapshot", syncSnapshotGetHandler);

    // 27. Admin User Management: Edit/Update User
    router.put("/api/v1/users/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string userId = req.getPathParam("id");
        if (userId.empty() && req.queryParams.count("id")) userId = req.queryParams.at("id");
        if (userId.empty() && body.hasKey("userId")) userId = body["userId"].asString();
        if (userId.empty()) return HttpResponse::error(400, "userId is required");
        // Phase 5: never apply an update to a different record than addressed.
        if (body.hasKey("userId") && body["userId"].isString() && !body["userId"].asString().empty() &&
            body["userId"].asString() != userId) {
            return HttpResponse::error(400, "userId in path and body do not match");
        }

        auto existing = AuthService::instance().getUserById(userId);
        if (!existing.has_value()) return HttpResponse::error(404, "User not found");

        core::UserRecord u = existing.value();
        if (body.hasKey("fullName")) u.fullName = body["fullName"].asString();
        if (body.hasKey("department")) u.department = body["department"].asString();
        if (body.hasKey("courseCoordinator")) u.courseCoordinator = body["courseCoordinator"].asString();
        if (body.hasKey("registrationNumber")) u.registrationNumber = body["registrationNumber"].asString();
        if (body.hasKey("macAddress")) u.macAddress = body["macAddress"].asString();
        if (body.hasKey("ipOrHostname")) u.ipOrHostname = body["ipOrHostname"].asString();
        if (body.hasKey("isActive")) {
            u.isActive = body["isActive"].asBool();
        } else if (body.hasKey("status")) {
            u.isActive = (body["status"].asString() == "Active");
        }
        if (body.hasKey("password") && !body["password"].asString().empty()) {
            std::string newPw = body["password"].asString();
            auto pwCheck = AuthService::validatePasswordStrength(newPw);
            if (!pwCheck.isOk()) {
                return HttpResponse::error(400, pwCheck.error());
            }
            u.passwordHash = core::security::CryptoUtils::hashPassword(newPw);
            u.dobPassword.clear();
        }

        if (body.hasKey("assignedClassId") || body.hasKey("classId")) {
            std::string newClassId = body.hasKey("assignedClassId") ? body["assignedClassId"].asString() : body["classId"].asString();
            if (u.role == core::UserRole::Student) {
                if (newClassId != u.assignedClassId) {
                    if (newClassId.empty()) {
                        auto rmRes = SessionCoordinatorService::instance().removeStudentFromClass(u.assignedClassId, u.userId, sess->userId, sess->role);
                        if (!rmRes.isOk()) {
                            return HttpResponse::error(400, "Failed to remove student from class: " + rmRes.error());
                        }
                        u.assignedClassId.clear();
                        u.assignedClassName.clear();
                    } else {
                        // Phase 5: only record the new class when the roster
                        // write actually succeeded (conflicts stay 409).
                        if (!u.assignedClassId.empty()) {
                            auto tRes = SessionCoordinatorService::instance().transferStudentClass(u.userId, newClassId, sess->userId, sess->role);
                            if (!tRes.isOk()) {
                                int code = (tRes.error().find("AlreadyAssigned") != std::string::npos ||
                                            tRes.error().find("already assigned") != std::string::npos) ? 409 : 400;
                                return HttpResponse::error(code, tRes.error());
                            }
                        } else {
                            auto aRes = SessionCoordinatorService::instance().assignStudentToClass(newClassId, u.userId, sess->userId, sess->role);
                            if (aRes.status != AssignStudentResult::Status::Ok &&
                                aRes.status != AssignStudentResult::Status::IdempotentOk) {
                                int code = (aRes.status == AssignStudentResult::Status::AlreadyAssignedConflict) ? 409 : 400;
                                return HttpResponse::error(code, aRes.message);
                            }
                        }
                        u.assignedClassId = newClassId;
                        auto clOpt = SessionCoordinatorService::instance().getClassById(newClassId);
                        if (clOpt) u.assignedClassName = clOpt->courseCode + " (" + clOpt->section + ")";
                        else u.assignedClassName.clear();
                    }
                }
            } else if (u.role == core::UserRole::Faculty) {
                if (newClassId != u.assignedClassId) {
                    if (newClassId.empty()) {
                        (void)SessionCoordinatorService::instance().removeFacultyFromClass(u.assignedClassId, sess->userId, sess->role);
                        u.assignedClassId.clear();
                        u.assignedClassName.clear();
                    } else {
                        auto fRes = SessionCoordinatorService::instance().assignFacultyToClass(newClassId, u.userId, sess->userId, sess->role);
                        if (!fRes.isOk()) {
                            return HttpResponse::error(400, fRes.error());
                        }
                        u.assignedClassId = newClassId;
                        auto clOpt = SessionCoordinatorService::instance().getClassById(newClassId);
                        if (clOpt) u.assignedClassName = clOpt->courseCode + " (" + clOpt->section + ")";
                        else u.assignedClassName.clear();
                    }
                }
            }
        }

        if (body.hasKey("assignedDeviceId") || body.hasKey("deviceId")) {
            std::string newDevId = body.hasKey("assignedDeviceId") ? body["assignedDeviceId"].asString() : body["deviceId"].asString();
            if (newDevId != u.assignedDeviceId) {
                if (newDevId.empty()) {
                    (void)DeviceRegistryService::instance().unassignUser(u.userId, sess->userId);
                    u.assignedDeviceId.clear();
                } else {
                    auto dRes = DeviceRegistryService::instance().assignDeviceToUser(newDevId, u.userId, sess->userId);
                    if (!dRes.isOk()) {
                        int code = (dRes.error().find("Conflict") != std::string::npos ||
                                    dRes.error().find("already assigned") != std::string::npos ||
                                    dRes.error().find("Revoked") != std::string::npos) ? 409 : 400;
                        return HttpResponse::error(code, dRes.error());
                    }
                    u.assignedDeviceId = newDevId;
                }
            }
        }

        auto updateRes = AuthService::instance().updateUser(u);
        if (!updateRes.isOk()) {
            int code = (updateRes.error().find("already exists") != std::string::npos) ? 409 : 400;
            return HttpResponse::error(code, updateRes.error());
        }
        AuditService::instance().recordEvent(sess->userId, sess->role, "USER_UPDATED", "SUCCESS", userId, "", req.clientIp);

        // Same provisioning as creation: MAC/IP/hostname edits on an unbound
        // user materialize a bound workstation instead of dying as strings.
        if (u.assignedDeviceId.empty() && (body.hasKey("macAddress") || body.hasKey("ipOrHostname")) &&
            (!u.macAddress.empty() || !u.ipOrHostname.empty())) {
            std::string provisioned = provisionDeviceFromUserDetails(u, sess->userId);
            if (!provisioned.empty()) {
                u.assignedDeviceId = provisioned;
                (void)AuthService::instance().updateUser(u);
            }
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["userId"] = userId;
        resp["assignedClassId"] = u.assignedClassId;
        resp["assignedClassName"] = u.assignedClassName;
        resp["assignedDeviceId"] = u.assignedDeviceId;
        return HttpResponse::ok(resp);
    });

    // 28. Admin User Management: Delete User
    router.del("/api/v1/users/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string userId = req.getPathParam("id");
        if (userId.empty() && req.queryParams.count("id")) userId = req.queryParams.at("id");
        if (userId.empty()) return HttpResponse::error(400, "userId is required");

        // Phase 5: 404 for unknown records; release bindings first so no
        // orphan device/class references survive the delete.
        auto victim = AuthService::instance().getUserById(userId);
        if (!victim.has_value()) return HttpResponse::error(404, "User not found: " + userId);
        if (!victim->assignedDeviceId.empty()) {
            (void)DeviceRegistryService::instance().unassignUser(userId, sess->userId);
        }
        if (!victim->assignedClassId.empty()) {
            if (victim->role == core::UserRole::Student) {
                (void)SessionCoordinatorService::instance().removeStudentFromClass(victim->assignedClassId, userId, sess->userId, sess->role);
            } else if (victim->role == core::UserRole::Faculty) {
                (void)SessionCoordinatorService::instance().removeFacultyFromClass(victim->assignedClassId, sess->userId, sess->role);
            }
        }

        auto delRes = AuthService::instance().deleteUser(userId);
        if (!delRes.isOk()) return HttpResponse::error(400, delRes.error());

        AuditService::instance().recordEvent(sess->userId, sess->role, "USER_DELETED", "SUCCESS", userId, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deletedUserId"] = userId;
        return HttpResponse::ok(resp);
    });

    // 28b. Admin User Management: Change User Password by Email (Admin-only)
    router.post("/api/v1/users/change-password-by-email", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        auto body = req.json();
        std::string email = body["email"].isString() ? body["email"].asString() : "";
        std::string oldPassword = body["oldPassword"].isString() ? body["oldPassword"].asString() : "";
        std::string newPassword = body["newPassword"].isString() ? body["newPassword"].asString() : "";

        if (email.empty() || newPassword.empty()) {
            return HttpResponse::error(400, "email and newPassword are required");
        }

        // For admin-only password reset (old password not required)
        auto userOpt = AuthService::instance().getUserByEmail(email);
        if (!userOpt) {
            return HttpResponse::error(404, "User not found");
        }

        core::Result<void> pwdRes = oldPassword.empty()
            ? AuthService::instance().adminResetPassword(userOpt->userId, newPassword)
            : AuthService::instance().changePassword(userOpt->userId, oldPassword, newPassword);
        if (!pwdRes.isOk()) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "PASSWORD_RESET_FAILED", "FAILURE", "Failed to reset password for " + email, userOpt->userId, req.clientIp);
            return HttpResponse::error(400, pwdRes.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "PASSWORD_RESET", "SUCCESS", "Admin reset password for " + email, userOpt->userId, req.clientIp);
        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["message"] = "Password reset successfully";
        resp["userId"] = userOpt->userId;
        return HttpResponse::ok(resp);
    });

    // 29. Admin Class Management: Edit/Update Class
    router.put("/api/v1/classes/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string classId = req.getPathParam("id");
        if (classId.empty() && req.queryParams.count("id")) classId = req.queryParams.at("id");
        if (classId.empty() && body.hasKey("classId")) classId = body["classId"].asString();
        if (classId.empty()) return HttpResponse::error(400, "classId is required");
        // Phase 5: path/body mismatch must not silently update another class.
        if (body.hasKey("classId") && body["classId"].isString() && !body["classId"].asString().empty() &&
            body["classId"].asString() != classId) {
            return HttpResponse::error(400, "classId in path and body do not match");
        }

        auto existing = db::DatabaseManager::instance().getClassById(classId);
        if (!existing.has_value()) return HttpResponse::error(404, "Class not found");

        core::ClassRecord c = existing.value();
        if (body.hasKey("courseCode")) c.courseCode = body["courseCode"].asString();
        if (body.hasKey("courseName")) c.courseName = body["courseName"].asString();
        if (body.hasKey("section")) c.section = body["section"].asString();
        if (body.hasKey("assignedFacultyEmail")) c.assignedFacultyEmail = body["assignedFacultyEmail"].asString();
        if (body.hasKey("assignedFacultyId")) c.assignedFacultyId = body["assignedFacultyId"].asString();
        if (body.hasKey("assignedFacultyName")) c.assignedFacultyName = body["assignedFacultyName"].asString();
        if (body.hasKey("labRoom")) c.labRoom = body["labRoom"].asString();
        if (body.hasKey("scheduleTiming")) c.scheduleTiming = body["scheduleTiming"].asString();
        else if (body.hasKey("timing")) c.scheduleTiming = body["timing"].asString(); // alias (KMS-D-014)

        auto saveRes = SessionCoordinatorService::instance().updateClass(c, sess->userId, sess->role);
        if (!saveRes.isOk()) {
            // Phase 5: authorization failures are 403, not 400.
            int code = (saveRes.error().find("Forbidden") != std::string::npos) ? 403 : 400;
            return HttpResponse::error(code, saveRes.error());
        }

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["classId"] = classId;
        return HttpResponse::ok(resp);
    });

    // 30. Admin Class Management: Delete Class
    router.del("/api/v1/classes/:id", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string classId = req.getPathParam("id");
        if (classId.empty() && req.queryParams.count("id")) classId = req.queryParams.at("id");
        if (classId.empty()) return HttpResponse::error(400, "classId is required");

        auto delRes = SessionCoordinatorService::instance().deleteClass(classId, sess->userId, sess->role);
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
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        std::string deviceId = req.getPathParam("id");
        if (deviceId.empty() && req.queryParams.count("id")) deviceId = req.queryParams.at("id");
        if (deviceId.empty()) return HttpResponse::error(400, "deviceId is required");

        auto devOpt = DeviceRegistryService::instance().getDevice(deviceId);
        if (!devOpt.has_value()) return HttpResponse::error(404, "Device not found: " + deviceId);

        auto delRes = DeviceRegistryService::instance().deleteDevice(deviceId);
        if (!delRes.isOk()) {
            int code = (delRes.error().find("not found") != std::string::npos) ? 404 : 400;
            return HttpResponse::error(code, delRes.error());
        }

        // Phase 5: clear the user-side binding so no orphan reference survives.
        if (!devOpt->currentUserId.empty()) {
            if (auto uOpt = AuthService::instance().getUserById(devOpt->currentUserId)) {
                core::UserRecord cleared = uOpt.value();
                cleared.assignedDeviceId.clear();
                (void)AuthService::instance().updateUser(cleared);
            }
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "DEVICE_DELETE", "SUCCESS", "Workstation deleted and unregistered: " + deviceId, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["deletedDeviceId"] = deviceId;
        return HttpResponse::ok(resp);
    });

    // 32. Remote Controls: Lock All Workstations
    // Phase 9: faculty callers are scoped to their authorized devices (own
    // classes/sessions); only admins act fleet-wide. Per-device queueing
    // replaces the blanket broadcast for scoped calls so foreign labs are
    // never touched. Outcomes say QUEUED — agents apply on heartbeat.
    router.post("/api/v1/remote/lock-all", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto scope = facultyCommandScope(sess.value());
        if (scope && scope->empty()) {
            return HttpResponse::error(404, "No authorized workstations in scope: no owned classes or active sessions with bound devices");
        }
        if (scope) {
            for (const auto& id : *scope) {
                (void)DeviceRegistryService::instance().setDeviceStatus(id, core::DeviceStatus::Disabled);
                DeviceRegistryService::instance().queueCommand(id, "lock", "{}");
            }
            AuditService::instance().recordEvent(sess->userId, sess->role, "LOCK_ALL_SCREENS", "QUEUED",
                "Scoped lock queued for " + std::to_string(scope->size()) + " authorized workstations", "", req.clientIp);
            core::json::Value resp(core::json::Object{});
            resp["success"] = true;
            resp["locked"] = true;
            resp["queued"] = true;
            resp["scope"] = "authorized";
            resp["deviceCount"] = static_cast<int>(scope->size());
            resp["message"] = "Lock command queued for authorized workstations; agents apply it on next heartbeat.";
            return HttpResponse::ok(resp);
        }

        auto devices = DeviceRegistryService::instance().getAllDevices();
        for (const auto& d : devices) {
            if (d.status == core::DeviceStatus::Online || d.status == core::DeviceStatus::Approved || d.status == core::DeviceStatus::InSession) {
                (void)DeviceRegistryService::instance().setDeviceStatus(d.deviceId, core::DeviceStatus::Disabled);
                DeviceRegistryService::instance().queueCommand(d.deviceId, "lock", "{}");
            }
        }
        DeviceRegistryService::instance().queueBroadcastCommand("lock", "{}");
        AuditService::instance().recordEvent(sess->userId, sess->role, "LOCK_ALL_SCREENS", "QUEUED", "All student workstation screens locked", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["locked"] = true;
        resp["queued"] = true;
        resp["scope"] = "fleet";
        resp["deviceCount"] = static_cast<int>(devices.size());
        resp["message"] = "Lock command queued; agents apply it on next heartbeat.";
        return HttpResponse::ok(resp);
    });

    // 33. Remote Controls: Unlock All Workstations
    router.post("/api/v1/remote/unlock-all", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto scope = facultyCommandScope(sess.value());
        if (scope && scope->empty()) {
            return HttpResponse::error(404, "No authorized workstations in scope: no owned classes or active sessions with bound devices");
        }
        if (scope) {
            for (const auto& id : *scope) {
                (void)DeviceRegistryService::instance().setDeviceStatus(id, core::DeviceStatus::Online);
                DeviceRegistryService::instance().queueCommand(id, "unlock", "{}");
            }
            AuditService::instance().recordEvent(sess->userId, sess->role, "UNLOCK_ALL_SCREENS", "QUEUED",
                "Scoped unlock queued for " + std::to_string(scope->size()) + " authorized workstations", "", req.clientIp);
            core::json::Value resp(core::json::Object{});
            resp["success"] = true;
            resp["locked"] = false;
            resp["queued"] = true;
            resp["scope"] = "authorized";
            resp["deviceCount"] = static_cast<int>(scope->size());
            resp["message"] = "Unlock command queued for authorized workstations; agents apply it on next heartbeat.";
            return HttpResponse::ok(resp);
        }

        auto devices = DeviceRegistryService::instance().getAllDevices();
        for (const auto& d : devices) {
            if (d.status == core::DeviceStatus::Disabled && !DeviceRegistryService::instance().isAdministrativelyDisabled(d.deviceId)) {
                (void)DeviceRegistryService::instance().setDeviceStatus(d.deviceId, core::DeviceStatus::Online);
                DeviceRegistryService::instance().queueCommand(d.deviceId, "unlock", "{}");
            }
        }
        DeviceRegistryService::instance().queueBroadcastCommand("unlock", "{}");
        AuditService::instance().recordEvent(sess->userId, sess->role, "UNLOCK_ALL_SCREENS", "QUEUED", "All student workstation screens unlocked", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["locked"] = false;
        resp["queued"] = true;
        resp["scope"] = "fleet";
        resp["deviceCount"] = static_cast<int>(devices.size());
        resp["message"] = "Unlock command queued; agents apply it on next heartbeat.";
        return HttpResponse::ok(resp);
    });

    // 34. Remote Controls: Send Message / Announcement
    // Phase 9: bounded (1..2048), faculty scoped, single targets validated,
    // audit truncated (no secret/payload dump), commandId returned.
    router.post("/api/v1/remote/message", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string message = body["message"].isString() ? body["message"].asString() : "";
        std::string target = body["target"].isString() ? body["target"].asString() : "all";
        if (message.empty() || message.size() > 2048) {
            return HttpResponse::error(400, "message must be 1..2048 chars");
        }

        std::string cmdId;
        std::string resolvedTarget = target;
        core::json::Value p(core::json::Object{});
        p["message"] = message;
        if (target == "All Connected Workstations" || target.empty() || target == "all") {
            auto scope = facultyCommandScope(sess.value());
            if (scope && scope->empty()) {
                return HttpResponse::error(404, "No authorized workstations in scope");
            }
            if (scope) {
                for (const auto& id : *scope) {
                    (void)DeviceRegistryService::instance().queueCommandTracked(id, "message", p.serialize(), sess->userId);
                }
                cmdId = "scoped:" + std::to_string(scope->size());
                resolvedTarget = "scoped-authorized (" + std::to_string(scope->size()) + ")";
            } else {
                cmdId = DeviceRegistryService::instance().queueBroadcastTracked("message", p.serialize(), sess->userId);
            }
        } else {
            if (auto bad = checkCommandTarget(sess, target)) return *bad;
            cmdId = DeviceRegistryService::instance().queueCommandTracked(target, "message", p.serialize(), sess->userId);
            resolvedTarget = target;
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "SEND_MESSAGE", "QUEUED",
            "Message queued (" + std::to_string(message.size()) + " chars) for " + resolvedTarget + " cmd=" + cmdId, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        resp["commandId"] = cmdId;
        resp["target"] = resolvedTarget;
        return HttpResponse::ok(resp);
    });

    // 35. Remote Controls: Broadcast Notice
    // Phase 9: same scoping/bounds as message; title 1..128, content 1..2048.
    router.post("/api/v1/remote/broadcast", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string title = body["title"].isString() ? body["title"].asString() : "";
        std::string content = body["content"].isString() ? body["content"].asString() : "";
        if (title.empty() || title.size() > 128) {
            return HttpResponse::error(400, "title must be 1..128 chars");
        }
        if (content.empty() || content.size() > 2048) {
            return HttpResponse::error(400, "content must be 1..2048 chars");
        }

        core::json::Value p(core::json::Object{});
        p["title"] = title;
        p["content"] = content;
        std::string cmdId;
        auto scope = facultyCommandScope(sess.value());
        if (scope && scope->empty()) {
            return HttpResponse::error(404, "No authorized workstations in scope");
        }
        if (scope) {
            for (const auto& id : *scope) {
                (void)DeviceRegistryService::instance().queueCommandTracked(id, "broadcast", p.serialize(), sess->userId);
            }
            cmdId = "scoped:" + std::to_string(scope->size());
        } else {
            cmdId = DeviceRegistryService::instance().queueBroadcastTracked("broadcast", p.serialize(), sess->userId);
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "BROADCAST_NOTICE", "QUEUED",
            "Broadcast queued: " + title.substr(0, 64) + " (" + std::to_string(content.size()) + " chars) cmd=" + cmdId, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        resp["commandId"] = cmdId;
        return HttpResponse::ok(resp);
    });

    // 36. Remote Controls: Open URL
    // Phase 9: server validates scheme/host/size (agent re-validates);
    // faculty scoped; single targets validated; audit logs host only.
    router.post("/api/v1/remote/open-url", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string url = body["url"].isString() ? body["url"].asString() : "";
        std::string target = body["target"].isString() ? body["target"].asString() : "all";
        if (url.empty() || url.size() > 2048) {
            return HttpResponse::error(400, "url must be 1..2048 chars");
        }
        bool okScheme = (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0);
        bool badChars = (url.find_first_of(" \"'`$;|&<>\r\n") != std::string::npos);
        if (!okScheme || badChars) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_LAUNCH_URL_DENIED", "FAILURE", "URL rejected by server validation", "", req.clientIp);
            return HttpResponse::error(400, "url must start with http:// or https:// and contain no spaces, quotes, shell or angle characters");
        }
        std::string hostOnly = url;
        {
            auto slash = url.find('/', url.find("://") + 3);
            hostOnly = (slash == std::string::npos) ? url : url.substr(0, slash);
        }

        core::json::Value p(core::json::Object{});
        p["url"] = url;
        std::string cmdId;
        std::string resolvedTarget = target;
        if (target == "All Lab Workstations" || target.empty() || target == "all") {
            auto scope = facultyCommandScope(sess.value());
            if (scope && scope->empty()) {
                return HttpResponse::error(404, "No authorized workstations in scope");
            }
            if (scope) {
                for (const auto& id : *scope) {
                    (void)DeviceRegistryService::instance().queueCommandTracked(id, "open_url", p.serialize(), sess->userId);
                }
                cmdId = "scoped:" + std::to_string(scope->size());
                resolvedTarget = "scoped-authorized (" + std::to_string(scope->size()) + ")";
            } else {
                cmdId = DeviceRegistryService::instance().queueBroadcastTracked("open_url", p.serialize(), sess->userId);
            }
        } else {
            if (auto bad = checkCommandTarget(sess, target)) return *bad;
            cmdId = DeviceRegistryService::instance().queueCommandTracked(target, "open_url", p.serialize(), sess->userId);
            resolvedTarget = target;
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "REMOTE_LAUNCH_URL", "QUEUED",
            "URL dispatch queued: " + hostOnly.substr(0, 128) + " for " + resolvedTarget + " cmd=" + cmdId, "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        resp["commandId"] = cmdId;
        resp["target"] = resolvedTarget;
        return HttpResponse::ok(resp);
    });

    // 37. Remote Controls: Power Management (Reboot, Shutdown, Log Off)
    // Phase 9: allowlisted actions + explicit console confirmation token
    // (confirm:true); faculty scoped; outcome honestly QUEUED (not SUCCESS).
    router.post("/api/v1/remote/power", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string action = body["action"].isString() ? body["action"].asString() : "";
        std::string target = body["target"].isString() ? body["target"].asString() : "all";
        if (action != "reboot" && action != "shutdown" && action != "logoff") {
            return HttpResponse::error(400, "action must be reboot, shutdown or logoff");
        }
        // High-impact commands require explicit console confirmation.
        bool confirmed = body.hasKey("confirm") ? body["confirm"].asBool(false) : false;
        if (!confirmed) {
            AuditService::instance().recordEvent(sess->userId, sess->role, "POWER_" + action + "_DENIED", "FAILURE", "Missing explicit confirmation (confirm:true required)", "", req.clientIp);
            return HttpResponse::error(400, "Explicit confirmation required: resubmit with confirm:true");
        }

        core::json::Value p(core::json::Object{});
        p["action"] = action;
        std::string cmdId;
        std::string resolvedTarget = target;
        if (target == "All Lab Workstations" || target.empty() || target == "all") {
            auto scope = facultyCommandScope(sess.value());
            if (scope && scope->empty()) {
                return HttpResponse::error(404, "No authorized workstations in scope");
            }
            if (scope) {
                for (const auto& id : *scope) {
                    (void)DeviceRegistryService::instance().queueCommandTracked(id, "power", p.serialize(), sess->userId);
                }
                cmdId = "scoped:" + std::to_string(scope->size());
                resolvedTarget = "scoped-authorized (" + std::to_string(scope->size()) + ")";
            } else {
                cmdId = DeviceRegistryService::instance().queueBroadcastTracked("power", p.serialize(), sess->userId);
            }
        } else {
            if (auto bad = checkCommandTarget(sess, target)) return *bad;
            cmdId = DeviceRegistryService::instance().queueCommandTracked(target, "power", p.serialize(), sess->userId);
            resolvedTarget = target;
        }

        std::string eventName = "POWER_" + action;
        AuditService::instance().recordEvent(sess->userId, sess->role, eventName, "QUEUED",
            action + " queued for " + resolvedTarget + " cmd=" + cmdId + " (confirmed)", "", req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["queued"] = true;
        resp["commandId"] = cmdId;
        resp["action"] = action;
        resp["target"] = resolvedTarget;
        resp["statusNote"] = action + " queued; agents apply it on next heartbeat";
        return HttpResponse::ok(resp);
    });

    // 38. Remote Controls: Enforce Lab Rules.
    // Phase 2 (KMS-D-016): this used to be audit-only ("policyUpdated:true"
    // while nothing changed). It now applies the requested restrictions to
    // the caller's active exam session policy/policies, which agents pick up
    // on their next heartbeat (see heartbeatHandler). Faculty are scoped to
    // their own active sessions (optionally narrowed by classId); Admin must
    // pass classId to avoid touching every live exam in the building.
    router.post("/api/v1/remote/enforce-rules", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string classId = body["classId"].isString() ? body["classId"].asString() : "";
        // Legacy GUI fields (PolicyModel): lockScreens/blockUsb/restrictInternet.
        // Missing keys default to false (no-op): an empty body must never
        // lock every matched session by surprise. Consoles always send
        // explicit values (see KmsApiClient::remoteEnforceRules).
        bool lockScreens = body.hasKey("lockScreens") ? body["lockScreens"].asBool(false)
            : (body.hasKey("lock_screens") ? body["lock_screens"].asBool(false) : false);
        bool blockClipboard = body.hasKey("blockClipboard") ? body["blockClipboard"].asBool(false)
            : (body.hasKey("block_clipboard") ? body["block_clipboard"].asBool(false) : false);
        bool blockAppSwitch = body.hasKey("blockAppSwitching") ? body["blockAppSwitching"].asBool(false)
            : (body.hasKey("block_app_switching") ? body["block_app_switching"].asBool(false) : false);
        bool screenMonitoring = body.hasKey("screenMonitoring") ? body["screenMonitoring"].asBool(true)
            : (body.hasKey("screen_monitoring") ? body["screen_monitoring"].asBool(true) : true);

        if (sess->role == core::UserRole::Admin && classId.empty()) {
            return HttpResponse::error(400, "classId is required for Admin enforce-rules (prevents blanket policy change across all live exams)");
        }

        std::vector<std::string> targetSessionIds;
        for (const auto& as : SessionCoordinatorService::instance().getActiveSessions()) {
            if (as.status != core::SessionStatus::Active) continue;
            if (!classId.empty() && as.classId != classId) continue;
            if (sess->role == core::UserRole::Faculty && as.facultyId != sess->userId) continue;
            targetSessionIds.push_back(as.sessionId);
        }
        if (targetSessionIds.empty()) {
            return HttpResponse::error(404, "No active exam session found for the requested scope; start a session before enforcing rules");
        }

        std::vector<std::string> updated;
        for (const auto& sid : targetSessionIds) {
            auto all = SessionCoordinatorService::instance().getAllSessions();
            auto it = std::find_if(all.begin(), all.end(),
                [&sid](const core::MonitoringSession& s) { return s.sessionId == sid; });
            if (it == all.end()) continue;
            core::LabSessionPolicy policy = it->policy;
            policy.screenMonitoringEnabled = screenMonitoring;
            policy.screenLock = lockScreens ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            policy.clipboardAccess = blockClipboard ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
            policy.appSwitching = blockAppSwitch ? core::PolicyPermission::Deny : core::PolicyPermission::Allow;
            auto upd = SessionCoordinatorService::instance().updateSessionPolicy(sid, policy, sess->userId);
            if (upd.isOk()) updated.push_back(sid);
        }
        if (updated.empty()) {
            return HttpResponse::error(403, "Forbidden: none of the matched sessions belong to you");
        }

        core::json::Value det(core::json::Object{});
        det["lockScreens"] = lockScreens;
        det["blockClipboard"] = blockClipboard;
        det["blockAppSwitching"] = blockAppSwitch;
        det["screenMonitoring"] = screenMonitoring;
        AuditService::instance().recordEvent(sess->userId, sess->role, "ENFORCE_LAB_RULES", "SUCCESS", "Lab security rules applied to sessions: " + det.serialize(), classId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        resp["policyUpdated"] = true;
        core::json::Value arr(core::json::Array{});
        for (const auto& sid : updated) arr.push_back(core::json::Value(sid));
        resp["sessionsUpdated"] = arr;
        resp["lockScreens"] = lockScreens;
        resp["blockClipboard"] = blockClipboard;
        resp["blockAppSwitching"] = blockAppSwitch;
        resp["screenMonitoring"] = screenMonitoring;
        return HttpResponse::ok(resp);
    });

    // 39. Session Coordinator: Configure Timing & Details
    router.post("/api/v1/sessions/configure-timing", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (auto denied = denyUnlessStaff(sess)) {
            return *denied;
        }

        auto body = req.json();
        std::string classId = body["classId"].asString();
        if (classId.empty()) {
            return HttpResponse::error(400, "classId is required");
        }
        auto classOpt = db::DatabaseManager::instance().getClassById(classId);
        if (!classOpt.has_value()) {
            return HttpResponse::error(404, "Class not found: " + classId);
        }
        // Route through updateClass so faculty ownership is enforced and
        // persistence failures are reported (previously any faculty could
        // rewrite any class and errors were swallowed).
        core::ClassRecord c = classOpt.value();
        if (body.hasKey("courseCode")) c.courseCode = body["courseCode"].asString();
        if (body.hasKey("courseName")) c.courseName = body["courseName"].asString();
        if (body.hasKey("section")) c.section = body["section"].asString();
        if (body.hasKey("labRoom")) c.labRoom = body["labRoom"].asString();
        if (body.hasKey("scheduleTiming")) c.scheduleTiming = body["scheduleTiming"].asString();
        else if (body.hasKey("timing")) c.scheduleTiming = body["timing"].asString(); // alias (KMS-D-014)
        auto updRes = SessionCoordinatorService::instance().updateClass(c, sess->userId, sess->role);
        if (!updRes.isOk()) {
            int code = (updRes.error().find("Forbidden") != std::string::npos) ? 403 : 400;
            return HttpResponse::error(code, updRes.error());
        }

        AuditService::instance().recordEvent(sess->userId, sess->role, "CONFIGURE_SECTION_TIMING", "SUCCESS", body.serialize(), classId, req.clientIp);

        core::json::Value resp(core::json::Object{});
        resp["success"] = true;
        return HttpResponse::ok(resp);
    });

    // 40. Aliases for GUI Client Compatibility: /api/v1/commands/* and /api/v1/sessions/timing
    router.post("/api/v1/sessions/timing", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/sessions/configure-timing";
        return router.route(r);
    });
    router.post("/api/v1/commands/lock-all", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/lock-all";
        return router.route(r);
    });
    router.post("/api/v1/commands/unlock-all", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/unlock-all";
        return router.route(r);
    });
    router.post("/api/v1/commands/send-message", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/message";
        return router.route(r);
    });
    router.post("/api/v1/commands/open-url", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/open-url";
        return router.route(r);
    });
    router.post("/api/v1/commands/power", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/power";
        return router.route(r);
    });
    router.post("/api/v1/commands/enforce-rules", [&router](const HttpRequest& req) {
        HttpRequest r = req;
        r.path = "/api/v1/remote/enforce-rules";
        return router.route(r);
    });

    // 41. WebSocket Transport: RFC 6455 persistent bidirectional control channel.
    // Phase 2 (KMS-D-002): the upgrade used to be anonymous. A control channel
    // that bypasses the bearer/device-token model is a privilege-escalation
    // path, so the handshake now requires a valid user session or a
    // cryptographically valid device token for an enrolled device.
    router.get("/api/v1/ws", [](const HttpRequest& req) {
        if (!WebSocketServer::isUpgradeRequest(req)) {
            return HttpResponse::error(400, "Expected RFC 6455 WebSocket upgrade request");
        }
        std::string bearer = req.getBearerToken();
        std::string devToken = req.getHeader("x-device-token");
        std::string authedId;
        if (auto sess = AuthService::instance().validateToken(bearer)) {
            authedId = sess->userId;
        } else if (auto sess2 = AuthService::instance().validateToken(devToken)) {
            authedId = sess2->userId;
        } else {
            std::string candidate = !devToken.empty() ? devToken : bearer;
            if (!candidate.empty()) {
                for (const auto& d : DeviceRegistryService::instance().getAllDevices()) {
                    if (!d.authToken.empty() &&
                        core::security::CryptoUtils::constantTimeCompare(d.authToken, candidate)) {
                        authedId = d.deviceId;
                        break;
                    }
                }
            }
        }
        if (authedId.empty()) {
            return HttpResponse::error(401, "Unauthorized: valid session or device token required for WebSocket upgrade");
        }
        std::string regToken = !bearer.empty() ? bearer : devToken;
        WebSocketServer::instance().registerClient(authedId, regToken);
        AuditService::instance().recordEvent(authedId, core::UserRole::Unknown, "WS_UPGRADE", "SUCCESS", "WebSocket channel registered", "", req.clientIp);
        return WebSocketServer::createUpgradeResponse(req);
    });

    // 42. Database Consistency Diagnostics & Reconciliation (Requirement 53)
    router.get("/api/v1/system/integrity", [](const HttpRequest& req) {
        std::string token = req.getBearerToken();
        auto sess = AuthService::instance().validateToken(token);
        if (!sess) {
            return HttpResponse::error(401, "Unauthorized");
        }
        if (sess->role != core::UserRole::Admin) {
            return HttpResponse::error(403, "Forbidden: Admin privileges required");
        }

        bool autoRepair = (req.queryParams.count("autoRepair") && (req.queryParams.at("autoRepair") == "true" || req.queryParams.at("autoRepair") == "1"));
        auto report = db::DatabaseManager::instance().checkDatabaseIntegrity(autoRepair);

        core::json::Value resp(core::json::Object{});
        resp["isHealthy"] = report.isHealthy;
        resp["totalUsers"] = static_cast<int>(report.totalUsers);
        resp["totalClasses"] = static_cast<int>(report.totalClasses);
        resp["totalDevices"] = static_cast<int>(report.totalDevices);
        resp["totalSessions"] = static_cast<int>(report.totalSessions);
        resp["errorCount"] = static_cast<int>(report.errorCount);
        resp["warningCount"] = static_cast<int>(report.warningCount);

        core::json::Value issuesArr(core::json::Array{});
        for (const auto& iss : report.issues) {
            core::json::Value obj(core::json::Object{});
            obj["severity"] = iss.severity;
            obj["code"] = iss.code;
            obj["entityId"] = iss.entityId;
            obj["description"] = iss.description;
            issuesArr.push_back(obj);
        }
        resp["issues"] = issuesArr;
        return HttpResponse::ok(resp);
    });

}

} // namespace kms::server::api
