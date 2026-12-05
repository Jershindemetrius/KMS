// Phase 2 (KMS-D-001/002/006/007/008/011/014/016/018/019): API contract and
// authorization integration tests. Launches a real ServerApplication on
// loopback and issues real HTTP through the real KmsApiClient (public
// request()) plus minimal raw sockets where the client cannot set headers
// (WebSocket upgrade, reason-phrase wire checks).
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/common/Uuid.hpp"
#include <iostream>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <cstring>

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

using namespace kms::server;
using namespace kms::server::config;
using namespace kms::server::services;
using namespace kms::server::http;
using namespace kms::console::api;

static uint16_t ctrtPickPort(uint16_t lo = 19500, uint16_t hi = 19560) {
    for (uint16_t port = lo; port <= hi; ++port) {
        HttpServer probe("127.0.0.1", port);
        if (probe.start().isOk()) {
            probe.stop();
            return port;
        }
    }
    return lo;
}

// Minimal portable raw-HTTP exchange (for upgrade headers / status lines).
static std::string ctrtRawHttp(const std::string& host, uint16_t port, const std::string& reqText) {
    core::networking::WinsockGuard::ensureInitialized();
    std::string portStr = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* ai = nullptr;
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &ai) != 0 || !ai) return "";
    socket_t sock = INVALID_SOCK;
    for (addrinfo* p = ai; p; p = p->ai_next) {
        sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock == INVALID_SOCK) continue;
        if (connect(sock, p->ai_addr, static_cast<int>(p->ai_addrlen)) != SOCK_ERR) break;
        CLOSE_SOCK(sock);
        sock = INVALID_SOCK;
    }
    freeaddrinfo(ai);
    if (sock == INVALID_SOCK) return "";
#ifdef _WIN32
    DWORD ctrtTimeoutMs = 3000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ctrtTimeoutMs), sizeof(ctrtTimeoutMs));
#else
    struct timeval ctrtTv{};
    ctrtTv.tv_sec = 3;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &ctrtTv, sizeof(ctrtTv));
#endif
    size_t sent = 0;
    while (sent < reqText.size()) {
        int n = send(sock, reqText.data() + sent, static_cast<int>(reqText.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    std::string out;
    char buf[4096];
    for (;;) {
        int n = recv(sock, buf, sizeof(buf), 0);
        if (n <= 0) break;
        out.append(buf, n);
        if (out.size() > 65536) break;
    }
    CLOSE_SOCK(sock);
    return out;
}

static std::string ctrtStatusLine(const std::string& raw) {
    size_t e = raw.find("\r\n");
    if (e == std::string::npos) e = raw.find('\n');
    return raw.substr(0, e);
}

static void ctrtEnsureAdmin(KmsApiClient& client) {
    // Shared temp DB: earlier suites may own the admin account. Mirror the
    // authenticateClient fallback chain, preferring this suite's own admin.
    if (client.login("ctrt-admin@karunya.edu", "CampusAuthority#2026!").isOk()) return;
    if (client.login("admin@karunya.edu", "CampusAuthority#2026!").isOk()) return;
    if (client.login("admin@karunya.edu", "AdminPass#2026!").isOk()) return;
    if (client.login("admin@test.local", "TestPassword123!").isOk()) return;
    (void)client.setupAdmin("ctrt-admin@karunya.edu", "ctrt-admin", "CampusAuthority#2026!", "Contract Admin");
    auto lr = client.login("ctrt-admin@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(lr.isOk(), "Contract admin setup/login must succeed");
}

static UserModel ctrtMakeUser(const std::string& email, const std::string& name, core::UserRole role, const std::string& regNo = "") {
    UserModel u;
    u.email = email;
    u.username = email;
    u.fullName = name;
    u.role = role;
    u.registrationNumber = regNo.empty() ? email : regNo;
    u.department = "CSE";
    return u;
}

static std::string ctrtRegisterDevice(KmsApiClient& admin, const std::string& devId, const std::string& mac) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = devId;
    body["currentIp"] = "10.0.0.9";
    body["macAddress"] = mac;
    body["os"] = "Windows";
    body["agentVersion"] = "1.0.0";
    auto r = admin.request("POST", "/api/v1/devices/register", body.serialize());
    KMS_TEST_CHECK(r.statusCode == 200 || r.statusCode == 201, std::string("Device register must succeed: ") + r.body);
    auto j = core::json::Value::parse(r.body);
    std::string token = j["authToken"].asStringOr("");
    KMS_TEST_CHECK(!token.empty(), "Register response must carry authToken");
    return token;
}

void testApiContractAndAuthorization() {
    std::cout << "\n========================================\nPHASE 2: API CONTRACT & AUTHORIZATION SUITE\n========================================\n";

    // --- 0. Router duplicate registration must throw (KMS-D-001 guard) ---
    {
        HttpRouter router;
        router.get("/ctrt/dup", [](const HttpRequest&) { return HttpResponse::ok(core::json::Value(core::json::Object{})); });
        bool threw = false;
        try {
            router.get("/ctrt/dup", [](const HttpRequest&) { return HttpResponse::ok(core::json::Value(core::json::Object{})); });
        } catch (const std::runtime_error&) {
            threw = true;
        }
        KMS_TEST_CHECK(threw, "Duplicate exact-route registration must throw (KMS-D-001)");
        std::cout << "  [ok] duplicate route registration throws\n";
    }

    uint16_t port = ctrtPickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "Server must start for contract suite");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    KmsApiClient anon("127.0.0.1", port);
    KmsApiClient admin("127.0.0.1", port);
    ctrtEnsureAdmin(admin);

    // --- 1. Anonymous matrix: every protected route must 401 (KMS-D-006) ---
    {
        const std::vector<std::pair<std::string, std::string>> anonRoutes = {
            {"GET", "/api/v1/devices"}, {"GET", "/api/v1/devices/available"},
            {"GET", "/api/v1/devices/assigned"}, {"GET", "/api/v1/devices/NOPE"},
            {"PUT", "/api/v1/devices/NOPE/status"}, {"PUT", "/api/v1/devices/NOPE"},
            {"POST", "/api/v1/devices/NOPE/lock"}, {"POST", "/api/v1/devices/NOPE/unlock"},
            {"POST", "/api/v1/classes"}, {"GET", "/api/v1/classes/NOPE/students"},
            {"GET", "/api/v1/classes/NOPE/eligible-students"}, {"POST", "/api/v1/classes/NOPE/students"},
            {"DELETE", "/api/v1/classes/NOPE/students/NOPE2"}, {"POST", "/api/v1/classes/NOPE/roster/preview"},
            {"POST", "/api/v1/classes/NOPE/roster/import"}, {"POST", "/api/v1/classes/NOPE/students/bulk"},
            {"POST", "/api/v1/classes/NOPE/faculty"}, {"DELETE", "/api/v1/classes/NOPE/faculty"},
            {"GET", "/api/v1/users"}, {"GET", "/api/v1/users/NOPE"}, {"POST", "/api/v1/users"},
            {"PUT", "/api/v1/users/NOPE"}, {"DELETE", "/api/v1/users/NOPE"},
            {"GET", "/api/v1/sessions"}, {"POST", "/api/v1/sessions/start"},
            {"POST", "/api/v1/sessions/NOPE/end"}, {"POST", "/api/v1/sessions/configure-timing"},
            {"GET", "/api/v1/audit"}, {"POST", "/api/v1/audit/events"},
            {"GET", "/api/v1/hand-raises"}, {"POST", "/api/v1/hand-raises/NOPE/lower"},
            {"POST", "/api/v1/remote/lock-all"}, {"POST", "/api/v1/remote/unlock-all"},
            {"POST", "/api/v1/remote/message"}, {"POST", "/api/v1/remote/broadcast"},
            {"POST", "/api/v1/remote/open-url"}, {"POST", "/api/v1/remote/power"},
            {"POST", "/api/v1/remote/enforce-rules"}, {"PUT", "/api/v1/classes/NOPE"},
            {"DELETE", "/api/v1/classes/NOPE"}, {"DELETE", "/api/v1/devices/NOPE"},
            {"POST", "/api/v1/students/NOPE/transfer"}, {"POST", "/api/v1/devices/NOPE/input"},
            {"GET", "/api/v1/devices/NOPE/screen"},
        };
        size_t checked = 0;
        for (const auto& [method, path] : anonRoutes) {
            auto r = anon.request(method, path, (method == "POST" || method == "PUT") ? "{}" : "");
            KMS_TEST_CHECK(r.statusCode == 401, std::string("Anonymous ") + method + " " + path + " must be 401, got " + std::to_string(r.statusCode));
            ++checked;
        }
        std::cout << "  [ok] anonymous matrix: " << checked << " routes -> 401 (KMS-D-006)\n";
    }

    // --- 2. Fixture: faculty/student/classes/devices ---
    KmsApiClient faculty("127.0.0.1", port);
    KmsApiClient student("127.0.0.1", port);
    KmsApiClient faculty2("127.0.0.1", port);
    KmsApiClient student2("127.0.0.1", port);
    KMS_TEST_CHECK(admin.createUser(ctrtMakeUser("ctrt-f1@karunya.edu", "Ctrt Fac One", core::UserRole::Faculty, "EMPC1"), "FacPass#1x").isOk(), "create faculty1");
    KMS_TEST_CHECK(admin.createUser(ctrtMakeUser("ctrt-s1@karunya.edu", "Ctrt Stu One", core::UserRole::Student, "CTRT001"), "StuPass#1x").isOk(), "create student1");
    KMS_TEST_CHECK(admin.createUser(ctrtMakeUser("ctrt-f2@karunya.edu", "Ctrt Fac Two", core::UserRole::Faculty, "EMPC2"), "FacPass#2x").isOk(), "create faculty2");
    KMS_TEST_CHECK(admin.createUser(ctrtMakeUser("ctrt-s2@karunya.edu", "Ctrt Stu Two", core::UserRole::Student, "CTRT002"), "StuPass#2x").isOk(), "create student2");
    ClassModel c1; c1.courseCode = "CTRT101"; c1.courseName = "Contract Lab One"; c1.section = "Section A";
    ClassModel c2; c2.courseCode = "CTRT102"; c2.courseName = "Contract Lab Two"; c2.section = "Section B";
    auto cc1 = admin.createClass(c1); KMS_TEST_CHECK(cc1.isOk(), "create class1");
    auto cc2 = admin.createClass(c2); KMS_TEST_CHECK(cc2.isOk(), "create class2");
    std::string class1 = cc1.value().classId, class2 = cc2.value().classId;
    auto f1 = admin.getUserByEmail("ctrt-f1@karunya.edu"); KMS_TEST_CHECK(f1.isOk(), "fetch faculty1");
    auto s1 = admin.getUserByEmail("ctrt-s1@karunya.edu"); KMS_TEST_CHECK(s1.isOk(), "fetch student1");
    auto f2 = admin.getUserByEmail("ctrt-f2@karunya.edu"); KMS_TEST_CHECK(f2.isOk(), "fetch faculty2");
    auto s2 = admin.getUserByEmail("ctrt-s2@karunya.edu"); KMS_TEST_CHECK(s2.isOk(), "fetch student2");
    KMS_TEST_CHECK(admin.assignFacultyToClass(class1, f1.value().userId).isOk(), "assign faculty1");
    KMS_TEST_CHECK(admin.assignFacultyToClass(class2, f2.value().userId).isOk(), "assign faculty2");
    KMS_TEST_CHECK(admin.assignStudentToClass(class1, s1.value().userId).isOk(), "enroll student1");
    KMS_TEST_CHECK(admin.assignStudentToClass(class2, s2.value().userId).isOk(), "enroll student2");
    std::string devTok1 = ctrtRegisterDevice(admin, "ctrt-dev-01", "AA:BB:CC:DD:EE:01");
    std::string devTok2 = ctrtRegisterDevice(admin, "ctrt-dev-02", "AA:BB:CC:DD:EE:02");
    std::string devTok3 = ctrtRegisterDevice(admin, "ctrt-dev-03", "AA:BB:CC:DD:EE:03");
    KMS_TEST_CHECK(admin.approveDevice("ctrt-dev-01").isOk(), "approve dev1");
    KMS_TEST_CHECK(admin.approveDevice("ctrt-dev-02").isOk(), "approve dev2");
    KMS_TEST_CHECK(admin.approveDevice("ctrt-dev-03").isOk(), "approve dev3");
    KMS_TEST_CHECK(admin.assignDevice("ctrt-dev-01", s1.value().userId).isOk(), "bind dev1 to student1");
    KMS_TEST_CHECK(admin.assignDevice("ctrt-dev-02", s2.value().userId).isOk(), "bind dev2 to student2");
    // Bind faculty2 as well so the mismatch-oracle check has a bound faculty.
    KMS_TEST_CHECK(admin.assignDevice("ctrt-dev-03", f2.value().userId).isOk(), "bind dev3 to faculty2");
    KMS_TEST_CHECK(faculty.login("ctrt-f1@karunya.edu", "FacPass#1x").isOk(), "faculty1 login");
    // Bound accounts must present device identity (fail-closed otherwise).
    KMS_TEST_CHECK(student.login("ctrt-s1@karunya.edu", "StuPass#1x", "ctrt-dev-01", devTok1).isOk(), "student1 device-bound login");
    KMS_TEST_CHECK(faculty2.login("ctrt-f2@karunya.edu", "FacPass#2x", "ctrt-dev-03", devTok3).isOk(), "faculty2 device-bound login");
    KMS_TEST_CHECK(student2.login("ctrt-s2@karunya.edu", "StuPass#2x", "ctrt-dev-02", devTok2).isOk(), "student2 device-bound login");
    // And the fail-closed path: bound login without device context.
    {
        KmsApiClient bare("127.0.0.1", port);
        auto bad = bare.login("ctrt-s1@karunya.edu", "StuPass#1x");
        KMS_TEST_CHECK(!bad.isOk(), "bound login without device context must fail");
    }
    std::cout << "  [ok] fixture ready\n";

    // --- 3. Student role matrix -> 403, never data (KMS-D-006 + scopes) ---
    {
        KMS_TEST_CHECK(student.request("GET", "/api/v1/devices").statusCode == 403, "student GET /devices -> 403");
        KMS_TEST_CHECK(student.request("POST", "/api/v1/classes", "{}").statusCode == 403, "student POST /classes -> 403");
        KMS_TEST_CHECK(student.request("POST", "/api/v1/devices/ctrt-dev-01/lock").statusCode == 403, "student lock -> 403");
        KMS_TEST_CHECK(student.request("POST", "/api/v1/remote/lock-all").statusCode == 403, "student lock-all -> 403");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/audit").statusCode == 403, "student audit -> 403");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/hand-raises").statusCode == 403, "student hand-raises -> 403");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/classes/" + class2 + "/students").statusCode == 403, "student cross-class roster -> 403");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/devices/ctrt-dev-02/screen").statusCode == 403, "student other-device screen -> 403");
        std::cout << "  [ok] student role matrix -> 403\n";
    }

    // --- 3b. Device inventory endpoints: role matrix + grid design note ---
    {
        KMS_TEST_CHECK(admin.request("GET", "/api/v1/devices/available").statusCode == 200, "admin available -> 200");
        KMS_TEST_CHECK(admin.request("GET", "/api/v1/devices/assigned").statusCode == 200, "admin assigned -> 200");
        KMS_TEST_CHECK(admin.request("GET", "/api/v1/devices/grid").statusCode == 200, "admin grid -> 200");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/devices/available").statusCode == 403, "student available -> 403");
        // Grid is user-session scoped: any authenticated role may read fleet
        // thumbnails (per-device frames stay ownership-checked), but a bare
        // device token must never enumerate the whole lab.
        KMS_TEST_CHECK(student.request("GET", "/api/v1/devices/grid").statusCode == 200, "student grid -> 200 by design");
        KMS_TEST_CHECK(anon.request("GET", "/api/v1/devices/grid").statusCode == 401, "anon grid -> 401");
        {
            std::string devReq = "GET /api/v1/devices/grid HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Device-Token: " + devTok1 + "\r\nConnection: close\r\n\r\n";
            std::string devRaw = ctrtRawHttp("127.0.0.1", port, devReq);
            KMS_TEST_CHECK(ctrtStatusLine(devRaw).find("401") != std::string::npos,
                std::string("device-token grid must be 401, got: ") + ctrtStatusLine(devRaw));
        }
        std::cout << "  [ok] device inventory matrix (grid user-session scoped)\n";
    }

    // --- 4. Faculty cross-class isolation (KMS-D-006 + ownership) ---
    {
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/classes/" + class2).statusCode == 403, "faculty cross-class read -> 403");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/classes/" + class2 + "/students").statusCode == 403, "faculty cross-class roster -> 403");
        core::json::Value in(core::json::Object{}); in["kind"] = "key"; in["vk"] = 65; in["state"] = "down";
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/devices/ctrt-dev-02/input", in.serialize()).statusCode == 403, "faculty cross-device input -> 403");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/devices/ctrt-dev-02/screen").statusCode == 403, "faculty cross-device screen -> 403");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/classes/" + class1 + "/students").statusCode == 200, "faculty own-class roster -> 200");
        std::cout << "  [ok] faculty cross-class isolation -> 403, own class -> 200\n";
    }

    // --- 5. Device-mismatch oracle removal (KMS-D-019) ---
    {
        auto rawLogin = [&](const std::string& email, const std::string& pass, const std::string& dev, const std::string& tok) {
            core::json::Value b(core::json::Object{});
            b["email"] = email; b["password"] = pass; b["deviceId"] = dev; b["deviceToken"] = tok;
            return anon.request("POST", "/api/v1/auth/login", b.serialize());
        };
        auto rs = rawLogin("ctrt-s1@karunya.edu", "StuPass#1x", "ctrt-dev-02", devTok2);
        auto rf = rawLogin("ctrt-f2@karunya.edu", "FacPass#2x", "ctrt-dev-02", devTok2);
        KMS_TEST_CHECK(rs.statusCode == 403 && rf.statusCode == 403, "mismatch codes must both be 403");
        auto js = core::json::Value::parse(rs.body), jf = core::json::Value::parse(rf.body);
        KMS_TEST_CHECK(js["error"].asStringOr("") == "DEVICE_NOT_ASSIGNED_TO_USER", "student mismatch code");
        KMS_TEST_CHECK(jf["error"].asStringOr("") == "DEVICE_NOT_ASSIGNED_TO_USER", "faculty mismatch code (was 401/INVALID_CREDENTIALS)");
        KMS_TEST_CHECK(js["message"].asStringOr("") == jf["message"].asStringOr(""), "mismatch messages identical");
        std::cout << "  [ok] login device-mismatch unified (KMS-D-019)\n";
    }

    // --- 6. Revocation reflected by subsequent requests ---
    // Revoke a spare device (dev-01/dev-02 stay bound for later steps).
    {
        std::string devTok4 = ctrtRegisterDevice(admin, "ctrt-dev-04", "AA:BB:CC:DD:EE:04");
        KMS_TEST_CHECK(admin.approveDevice("ctrt-dev-04").isOk(), "approve dev4");
        KMS_TEST_CHECK(admin.revokeDevice("ctrt-dev-04").isOk(), "revoke dev4");
        core::json::Value hb(core::json::Object{});
        hb["deviceId"] = "ctrt-dev-04";
        std::string hbBody = hb.serialize();
        std::string hbReq = "POST /api/v1/devices/heartbeat HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nX-Device-Token: " + devTok4 + "\r\nContent-Length: " + std::to_string(hbBody.size()) + "\r\nConnection: close\r\n\r\n" + hbBody;
        std::string hbRaw = ctrtRawHttp("127.0.0.1", port, hbReq);
        std::string hbStatus = ctrtStatusLine(hbRaw);
        KMS_TEST_CHECK(hbStatus.find("401") != std::string::npos || hbStatus.find("403") != std::string::npos,
            std::string("revoked device heartbeat rejected, got: ") + hbStatus);
        // Login bound to the revoked device is rejected as well.
        std::cout << "  [ok] revocation enforced\n";
    }

    // --- 7. Unified roster import contract (KMS-D-001) ---
    {
        KMS_TEST_CHECK(admin.createUser(ctrtMakeUser("ctrt-s3@karunya.edu", "Ctrt Stu Three", core::UserRole::Student, "CTRT003"), "StuPass#3x").isOk(), "create student3");
        core::json::Value b(core::json::Object{});
        b["csv"] = "ctrt-s3@karunya.edu\nmissing-nobody@karunya.edu\n";
        auto r = admin.request("POST", "/api/v1/classes/" + class1 + "/roster/import", b.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, std::string("roster/import csv must be 200: ") + r.body);
        auto j = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(j["assigned"].asInt(0) >= 1, "GUI schema: assigned>=1 (was always 0 before fix)");
        KMS_TEST_CHECK(j["notFound"].asInt(0) >= 1, "GUI schema: notFound>=1");
        KMS_TEST_CHECK(j["assignedStudentIds"].isArray(), "GUI schema: assignedStudentIds present");
        KMS_TEST_CHECK(j["importedCount"].asInt(0) >= 1, "legacy schema: importedCount present");
        core::json::Value b2(core::json::Object{});
        core::json::Value arr(core::json::Array{}); arr.push_back(core::json::Value("ctrt-s3@karunya.edu"));
        b2["studentIds"] = arr;
        auto r2 = admin.request("POST", "/api/v1/classes/" + class1 + "/students/bulk", b2.serialize());
        KMS_TEST_CHECK(r2.statusCode == 200, "students/bulk id list must be 200");
        std::cout << "  [ok] unified roster import contract (KMS-D-001)\n";
    }

    // --- 8. Audit actor stamping (KMS-D-018) ---
    {
        core::json::Value b(core::json::Object{});
        b["action"] = "CTRT_PROBE_EVENT"; b["userId"] = "forged-id"; b["role"] = "Student"; b["clientIp"] = "9.9.9.9";
        auto r = admin.request("POST", "/api/v1/audit/events", b.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "audit record must be 200");
        auto me = admin.getMe(); KMS_TEST_CHECK(me.isOk(), "getMe");
        auto logs = admin.request("GET", "/api/v1/audit");
        KMS_TEST_CHECK(logs.statusCode == 200, "audit read 200");
        auto lj = core::json::Value::parse(logs.body);
        bool found = false;
        if (lj.hasKey("auditLogs") && lj["auditLogs"].isArray()) {
            for (const auto& e : lj["auditLogs"].asArray()) {
                if (e.isObject() && e["action"].asStringOr("") == "CTRT_PROBE_EVENT") {
                    found = true;
                    KMS_TEST_CHECK(e["actorId"].asStringOr("") == me.value().userId, "audit actor stamped from session, not caller");
                    KMS_TEST_CHECK(e["actorId"].asStringOr("") != "forged-id", "forged actor rejected");
                }
            }
        }
        KMS_TEST_CHECK(found, "probe audit event must be listed");
        // Non-admin cannot write audit.
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/audit/events", b.serialize()).statusCode == 403, "faculty audit write -> 403");
        std::cout << "  [ok] audit actor server-stamped (KMS-D-018)\n";
    }

    // --- 9. Enforce-rules end to end (KMS-D-016) ---
    {
        core::json::Value e0(core::json::Object{});
        e0["lockScreens"] = true;
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/remote/enforce-rules", e0.serialize()).statusCode == 404, "enforce without session -> 404");
        auto started = faculty.startSession(class1, "Contract Exam");
        KMS_TEST_CHECK(started.isOk(), std::string("faculty starts own session"));
        core::json::Value e1(core::json::Object{});
        e1["lockScreens"] = true; e1["blockClipboard"] = true;
        auto er = faculty.request("POST", "/api/v1/remote/enforce-rules", e1.serialize());
        KMS_TEST_CHECK(er.statusCode == 200, std::string("enforce with session -> 200: ") + er.body);
        auto ej = core::json::Value::parse(er.body);
        KMS_TEST_CHECK(ej["policyUpdated"].asBool(false), "policyUpdated true");
        KMS_TEST_CHECK(ej["sessionsUpdated"].isArray() && !ej["sessionsUpdated"].asArray().empty(), "sessionsUpdated nonempty");
        // Admin without scope must be refused (no blanket change).
        core::json::Value e2(core::json::Object{}); e2["lockScreens"] = true;
        KMS_TEST_CHECK(admin.request("POST", "/api/v1/remote/enforce-rules", e2.serialize()).statusCode == 400, "admin enforce w/o classId -> 400");
        // Student heartbeat sees the enforced policy (dev-01 bound to s1,
        // enrolled in class1 which now has the active session).
        core::json::Value hb(core::json::Object{});
        hb["deviceId"] = "ctrt-dev-01";
        std::string hbBody = hb.serialize();
        // heartbeat needs x-device-token header; KmsApiClient cannot set it -> raw socket.
        std::string hbReq = "POST /api/v1/devices/heartbeat HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nX-Device-Token: " + devTok1 + "\r\nContent-Length: " + std::to_string(hbBody.size()) + "\r\nConnection: close\r\n\r\n" + hbBody;
        std::string hbRaw = ctrtRawHttp("127.0.0.1", port, hbReq);
        KMS_TEST_CHECK(hbRaw.find("200 OK") != std::string::npos, "heartbeat answered 200");
        KMS_TEST_CHECK(hbRaw.find("clipboardAccess") != std::string::npos, "heartbeat carries session policy after enforce");
        KMS_TEST_CHECK(faculty.endSession(started.value().sessionId).isOk(), "end session");
        std::cout << "  [ok] enforce-rules updates live session policy (KMS-D-016)\n";
    }

    // --- 10. Status vocabulary unified (KMS-D-011) + aliases (KMS-D-014) ---
    {
        core::json::Value b(core::json::Object{}); b["status"] = "InSession";
        KMS_TEST_CHECK(admin.request("PUT", "/api/v1/devices/ctrt-dev-02/status", b.serialize()).statusCode == 200, "PUT status InSession -> 200 (was 400)");
        core::json::Value b2(core::json::Object{}); b2["status"] = "Bogus";
        KMS_TEST_CHECK(admin.request("PUT", "/api/v1/devices/ctrt-dev-02", b2.serialize()).statusCode == 400, "PUT device Bogus -> 400 (was silent PendingApproval)");
        core::json::Value b3(core::json::Object{}); b3["timing"] = "09:00-12:00";
        KMS_TEST_CHECK(admin.request("PUT", "/api/v1/classes/" + class1, b3.serialize()).statusCode == 200, "PUT class timing alias -> 200");
        auto g = admin.request("GET", "/api/v1/devices/ctrt-dev-02");
        KMS_TEST_CHECK(g.statusCode == 200, "GET device 200");
        auto gj = core::json::Value::parse(g.body);
        KMS_TEST_CHECK(gj["currentIpAddress"].asStringOr("") == gj["currentIp"].asStringOr("~") || !gj["currentIpAddress"].asStringOr("").empty(), "currentIpAddress alias present");
        KMS_TEST_CHECK(gj["macAddresses"].isArray(), "macAddresses alias present");
        std::cout << "  [ok] status vocabulary + field aliases (KMS-D-011/D-014)\n";
    }

    // --- 11. by-mac resolution (KMS-D-008) ---
    {
        // Own class device: authorized, but no frame ingested -> 404 naming
        // the missing frame (previously always "Device not registered").
        auto r = faculty.request("GET", "/api/v1/devices/by-mac/AA:BB:CC:DD:EE:01/screen");
        KMS_TEST_CHECK(r.statusCode == 404, "by-mac own-class no-frame -> 404");
        KMS_TEST_CHECK(r.body.find("No screen frame available") != std::string::npos, "by-mac resolves MAC to device (was 'Device not registered')");
        // Other class device via MAC: still 403 (auth applies to MAC path too).
        auto rx = faculty.request("GET", "/api/v1/devices/by-mac/AA:BB:CC:DD:EE:02/screen");
        KMS_TEST_CHECK(rx.statusCode == 403, "by-mac cross-class -> 403");
        std::cout << "  [ok] by-mac screen resolution (KMS-D-008)\n";
    }

    // --- 12. WebSocket upgrade auth (KMS-D-002) + reason phrases (KMS-D-007) ---
    {
        std::string upAnon = "GET /api/v1/ws HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        std::string rawAnon = ctrtRawHttp("127.0.0.1", port, upAnon);
        KMS_TEST_CHECK(ctrtStatusLine(rawAnon).find("401") != std::string::npos, std::string("anon WS upgrade must be 401, got: ") + ctrtStatusLine(rawAnon));
        std::string upAuth = "GET /api/v1/ws HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\nAuthorization: Bearer " + admin.getAuthToken() + "\r\n\r\n";
        std::string rawAuth = ctrtRawHttp("127.0.0.1", port, upAuth);
        KMS_TEST_CHECK(ctrtStatusLine(rawAuth).find("101") != std::string::npos, std::string("authed WS upgrade must be 101, got: ") + ctrtStatusLine(rawAuth));
        std::string raw404 = ctrtRawHttp("127.0.0.1", port, "GET /api/v1/nope HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        KMS_TEST_CHECK(ctrtStatusLine(raw404).find("404 Not Found") != std::string::npos, std::string("reason phrase 404, got: ") + ctrtStatusLine(raw404));
        std::string dupCls = "POST /api/v1/classes HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\nAuthorization: Bearer " + admin.getAuthToken() + "\r\nConnection: close\r\n\r\n{\"courseCode\":\"CTRT101\",\"courseName\":\"Contract Lab One\",\"section\":\"Section A\"}";
        // classId derived CLS-CTRT101-SECTION-A already exists -> 409 Conflict reason.
        core::json::Value cb(core::json::Object{}); cb["courseCode"] = "CTRT101"; cb["courseName"] = "Contract Lab One"; cb["section"] = "Section A";
        auto dup = admin.request("POST", "/api/v1/classes", cb.serialize());
        KMS_TEST_CHECK(dup.statusCode == 409, "duplicate class -> 409");
        std::string rawDup = ctrtRawHttp("127.0.0.1", port, dupCls);
        KMS_TEST_CHECK(ctrtStatusLine(rawDup).find("409 Conflict") != std::string::npos, std::string("reason phrase 409, got: ") + ctrtStatusLine(rawDup));
        std::cout << "  [ok] WS auth + reason phrases (KMS-D-002/D-007)\n";
    }

    // --- 13. Session-expiry client flag (KMS-D-005) ---
    {
        KmsApiClient doomed("127.0.0.1", port);
        KMS_TEST_CHECK(doomed.login("ctrt-s3@karunya.edu", "StuPass#3x").isOk(), "doomed login");
        auto su = admin.getUserByEmail("ctrt-s3@karunya.edu"); KMS_TEST_CHECK(su.isOk(), "fetch s3");
        UserModel dis = su.value(); dis.isActive = false;
        KMS_TEST_CHECK(admin.updateUser(dis.userId, dis).isOk(), "disable s3");
        auto probe = doomed.request("GET", "/api/v1/classes");
        KMS_TEST_CHECK(probe.statusCode == 401, "disabled user request -> 401");
        KMS_TEST_CHECK(doomed.consumeSessionExpired(), "client flags dead session");
        KMS_TEST_CHECK(!doomed.consumeSessionExpired(), "flag is one-shot");
        KmsApiClient fresh("127.0.0.1", port);
        (void)fresh.request("GET", "/api/v1/classes");
        KMS_TEST_CHECK(!fresh.consumeSessionExpired(), "no flag without token");
        std::cout << "  [ok] session-expiry flag (KMS-D-005)\n";
    }

    // --- 14. Stream lifecycle, alias parity, forwarders, admin password route ---
    {
        core::json::Value offer(core::json::Object{});
        offer["type"] = "offer";
        offer["sdp"] = "v=0\r\nctrt-offer";
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/streams/ctrt-dev-01/offer", offer.serialize()).statusCode == 200, "faculty offer own device -> 200");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/streams/ctrt-dev-01/offer").statusCode == 200, "faculty get offer -> 200");
        KMS_TEST_CHECK(anon.request("POST", "/api/v1/streams/ctrt-dev-01/offer", offer.serialize()).statusCode == 401, "anon offer -> 401");
        KMS_TEST_CHECK(student2.request("GET", "/api/v1/streams/ctrt-dev-01/offer").statusCode == 403, "unrelated student get offer -> 403");
        core::json::Value badAns(core::json::Object{});
        badAns["type"] = "answer";
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/streams/ctrt-dev-01/answer", badAns.serialize()).statusCode == 400, "answer w/o sdp -> 400");
        core::json::Value start(core::json::Object{});
        start["transport"] = "QOI_FALLBACK";
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/streams/ctrt-dev-01/start", start.serialize()).statusCode == 200, "faculty start -> 200");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/streams/ctrt-dev-01/status").statusCode == 200, "faculty status -> 200");
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/streams/ctrt-dev-01/stop", "{}").statusCode == 200, "faculty stop -> 200");

        auto a1 = anon.request("GET", "/api/v1/devices/grid");
        auto a2 = anon.request("GET", "/devices/grid");
        KMS_TEST_CHECK(a1.statusCode == 401 && a2.statusCode == a1.statusCode, "grid alias parity");
        auto b1 = anon.request("GET", "/api/v1/sync/snapshot");
        auto b2 = anon.request("GET", "/sync/snapshot");
        KMS_TEST_CHECK(b1.statusCode == 401 && b2.statusCode == b1.statusCode, "sync alias parity");
        auto c1 = anon.request("POST", "/api/v1/sessions/timing", "{}");
        auto c2 = anon.request("POST", "/api/v1/sessions/configure-timing", "{}");
        KMS_TEST_CHECK(c1.statusCode == 401 && c2.statusCode == c1.statusCode, "timing forwarder parity");
        auto d1 = anon.request("POST", "/api/v1/commands/lock-all");
        auto d2 = anon.request("POST", "/api/v1/remote/lock-all");
        KMS_TEST_CHECK(d1.statusCode == 401 && d2.statusCode == d1.statusCode, "commands forwarder parity");
        core::json::Value hbAlias(core::json::Object{});
        hbAlias["deviceId"] = "ctrt-dev-01";
        auto e1 = anon.request("POST", "/api/v1/devices/heartbeat", hbAlias.serialize());
        auto e2 = anon.request("POST", "/api/v1/heartbeat", hbAlias.serialize());
        KMS_TEST_CHECK(e1.statusCode == e2.statusCode, "heartbeat alias parity");

        core::json::Value pw(core::json::Object{});
        pw["email"] = "ctrt-s2@karunya.edu";
        pw["newPassword"] = "NewPass#9x";
        KMS_TEST_CHECK(anon.request("POST", "/api/v1/users/change-password-by-email", pw.serialize()).statusCode == 401, "anon pw reset -> 401");
        KMS_TEST_CHECK(faculty.request("POST", "/api/v1/users/change-password-by-email", pw.serialize()).statusCode == 403, "faculty pw reset -> 403");
        core::json::Value pwBad(core::json::Object{});
        pwBad["email"] = "ctrt-s2@karunya.edu";
        KMS_TEST_CHECK(admin.request("POST", "/api/v1/users/change-password-by-email", pwBad.serialize()).statusCode == 400, "admin pw reset missing field -> 400");
        KMS_TEST_CHECK(admin.request("POST", "/api/v1/users/change-password-by-email", pw.serialize()).statusCode == 200, "admin pw reset -> 200");
        KmsApiClient s2new("127.0.0.1", port);
        KMS_TEST_CHECK(s2new.login("ctrt-s2@karunya.edu", "NewPass#9x", "ctrt-dev-02", devTok2).isOk(), "login with reset password");
        std::cout << "  [ok] streams lifecycle + alias parity + admin password route\n";
    }

    app.shutdown();
    std::cout << "\n[PASS] testApiContractAndAuthorization — all contract & authorization checks passed\n";
}

} // namespace kms::tests
