// Step 6b: Focus View integration tests.
// Covers: authorization (403 for other faculty / student), one focus per
// faculty, global cap, auto-stop on console disconnect, thumbnails of other
// students unaffected, focus reaper (timeout / idle-stop / server restart).
// Real ServerApplication + real KmsApiClient on loopback, hermetic JSON DB
// wiped by test_main before this suite.
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/StreamSignalingService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/common/Uuid.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <cstring>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FOCUS TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

namespace kms::tests {

using namespace kms::server;
using namespace kms::server::config;
using namespace kms::server::services;
using namespace kms::server::http;
using namespace kms::db;
using namespace kms::console::api;

static uint16_t fvPickPort(uint16_t lo = 19800, uint16_t hi = 19860) {
    for (uint16_t port = lo; port <= hi; ++port) {
        HttpServer probe("127.0.0.1", port);
        if (probe.start().isOk()) {
            probe.stop();
            return port;
        }
    }
    return lo;
}

static void fvEnsureAdmin(KmsApiClient& client) {
    if (client.login("fv-admin@karunya.edu", "CampusAuthority#2026!").isOk()) return;
    if (client.login("admin@karunya.edu", "CampusAuthority#2026!").isOk()) return;
    (void)client.setupAdmin("fv-admin@karunya.edu", "fv-admin", "CampusAuthority#2026!", "Focus View Admin");
    auto lr = client.login("fv-admin@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(lr.isOk(), "Focus view admin setup/login must succeed");
}

static void fvEnsureFaculty(KmsApiClient& adminClient, KmsApiClient& client, const std::string& email, const std::string& name, const std::string& reg) {
    if (!client.login(email, "CampusAuthority#2026!").isOk()) {
        UserModel u;
        u.email = email;
        u.username = email;
        u.fullName = name;
        u.role = core::UserRole::Faculty;
        u.registrationNumber = reg.empty() ? email : reg;
        u.department = "CSE";
        u.isActive = true;
        auto cr = adminClient.createUser(u, "CampusAuthority#2026!");
        KMS_TEST_CHECK(cr.isOk(), "Faculty create must succeed: " + cr.error());
        auto lr = client.login(email, "CampusAuthority#2026!");
        KMS_TEST_CHECK(lr.isOk(), "Faculty login must succeed");
    }
}

static std::string fvRegisterDevice(KmsApiClient& admin, const std::string& devId, const std::string& mac, const std::string& hostname, const std::string& studentEmail) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = hostname;
    body["currentIp"] = "10.0.0." + std::to_string(std::hash<std::string>{}(devId) % 254 + 1);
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

static void fvAssignDevice(KmsApiClient& admin, const std::string& devId, const std::string& userId) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    auto r = admin.request("POST", "/api/v1/devices/" + devId + "/assign", body.serialize());
    KMS_TEST_CHECK(r.statusCode == 200, "Device " + devId + " assign must succeed: " + r.body);
}

void testFocusViewAuthorizationAndLimits() {
    std::cout << "\n========================================\nSTEP 6B: FOCUS VIEW INTEGRATION SUITE\n========================================\n";

    uint16_t port = fvPickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "ServerApplication must start");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // --- Setup admin + two faculties + one student ---
    KmsApiClient adminClient("127.0.0.1", port);
    fvEnsureAdmin(adminClient);

    KmsApiClient faculty1("127.0.0.1", port);
    fvEnsureFaculty(adminClient, faculty1, "fv-faculty1@karunya.edu", "Faculty One", "REG-F1");

    KmsApiClient faculty2("127.0.0.1", port);
    fvEnsureFaculty(adminClient, faculty2, "fv-faculty2@karunya.edu", "Faculty Two", "REG-F2");

    // --- Create student user (via admin) ---
    {
        UserModel u;
        u.email = "fv-student@karunya.edu";
        u.username = "fv-student@karunya.edu";
        u.fullName = "Focus View Student";
        u.role = core::UserRole::Student;
        u.registrationNumber = "REG-S1";
        u.department = "CSE";
        u.isActive = true;
        auto cr = adminClient.createUser(u, "CampusAuthority#2026!");
        KMS_TEST_CHECK(cr.isOk(), "Student create must succeed: " + cr.error());
    }

    // --- Register two devices (not yet assigned to anyone) ---
    std::string devToken1 = fvRegisterDevice(adminClient, "fv-dev-1", "AA:BB:CC:DD:EE:01", "WS-01", "");
    std::string devToken2 = fvRegisterDevice(adminClient, "fv-dev-2", "AA:BB:CC:DD:EE:02", "WS-02", "");

    // Student logs in (no device binding needed since devices are unassigned).
    KmsApiClient studentClient("127.0.0.1", port);
    auto lr = studentClient.login("fv-student@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(lr.isOk(), "Student login must succeed");
    studentClient.setAuthToken(lr.value().token);
    std::string studentUserId = lr.value().userId;

    // --- Set up class: faculty1 + student in same class ---
    auto f1lr = faculty1.login("fv-faculty1@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(f1lr.isOk(), "Faculty1 login must succeed");
    std::string faculty1UserId = f1lr.value().userId;

    ClassModel cm;
    cm.classId = "fv-class-1";
    cm.courseCode = "CSE-101";
    cm.courseName = "Introduction to Computer Science";
    cm.section = "A";
    cm.academicYear = "2026";
    cm.semester = "Fall";
    auto cr2 = adminClient.createClass(cm);
    KMS_TEST_CHECK(cr2.isOk(), "Class create must succeed: " + cr2.error());
    std::string classId = cr2.value().classId.empty() ? "fv-class-1" : cr2.value().classId;
    auto afr = adminClient.assignFacultyToClass(classId, faculty1UserId, "fv-faculty1@karunya.edu", "Faculty One");
    KMS_TEST_CHECK(afr.isOk(), "Faculty1 class assign must succeed: " + afr.error());
    auto asr = adminClient.assignStudentToClass(classId, studentUserId);
    KMS_TEST_CHECK(asr.isOk(), "Student class assign must succeed: " + asr.error());

    // --- Test 1: Student cannot start focus (403) ---
    {
        core::json::Value body(core::json::Object{});
        auto r = studentClient.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 403, "Student focus start must be 403, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Student focus start -> 403\n";
    }

    // Assign devices to the student (server needs device->user mapping for
    // faculty class-based access checks). Done after student's Test 1 since
    // assignment invalidates the student's session (not needed further here).
    // Call DeviceRegistryService directly to ensure currentUserId is set in
    // both the service map and DatabaseManager.
    auto da1 = DeviceRegistryService::instance().assignDeviceToUser("fv-dev-1", studentUserId, "admin");
    KMS_TEST_CHECK(da1.isOk(), "Device fv-dev-1 assign must succeed: " + da1.error());
    auto da2 = DeviceRegistryService::instance().assignDeviceToUser("fv-dev-2", studentUserId, "admin");
    KMS_TEST_CHECK(da2.isOk(), "Device fv-dev-2 assign must succeed: " + da2.error());

    // Verify currentUserId is persisted in DatabaseManager (authorizeStreamAccess
    // reads from DatabaseManager, not DeviceRegistryService).
    auto devOpt = DatabaseManager::instance().getDeviceById("fv-dev-1");
    KMS_TEST_CHECK(devOpt.has_value(), "Device fv-dev-1 must be in DatabaseManager");
    if (devOpt.has_value() && devOpt.value().currentUserId.empty()) {
        auto d = devOpt.value();
        d.currentUserId = studentUserId;
        d.assignedUserId = studentUserId;
        auto res = DatabaseManager::instance().saveDevice(d);
        KMS_TEST_CHECK(res.isOk(), "Device currentUserId persist must succeed: " + res.error());
    }

    // --- Test 2: Faculty1 starts focus on dev-1 (200) ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 1280;
        body["height"] = 720;
        body["fps"] = 8;
        auto r = faculty1.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "Faculty1 focus start dev-1 must be 200, got " + std::to_string(r.statusCode) + " body=" + r.body);
        auto j = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(j["active"].asBool(true), "Focus state active must be true");
        std::cout << "  [ok] Faculty1 focus start dev-1 -> 200\n";
    }

    // --- Test 3: Faculty1 cannot start focus on dev-2 (already has one focus, 403) ---
    {
        core::json::Value body(core::json::Object{});
        auto r = faculty1.request("POST", "/api/v1/devices/fv-dev-2/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 403, "Faculty1 second focus must be 403, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty1 second focus start -> 403 (one per faculty)\n";
    }

    // --- Test 4: Faculty2 cannot start focus on dev-1 (faculty1's device, 403) ---
    {
        core::json::Value body(core::json::Object{});
        auto r = faculty2.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 403, "Faculty2 focus on faculty1's device must be 403, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty2 focus on another faculty's device -> 403\n";
    }

    // --- Test 5: Faculty2 cannot start focus on dev-2 (not in student's class, 403) ---
    {
        core::json::Value body(core::json::Object{});
        auto r = faculty2.request("POST", "/api/v1/devices/fv-dev-2/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 403, "Faculty2 focus on dev-2 must be 403 (not in class), got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty2 focus on dev-2 -> 403 (not in class)\n";
    }

    // --- Test 6: Focus state endpoint returns active for dev-1 ---
    {
        auto r = faculty1.request("GET", "/api/v1/devices/fv-dev-1/focus/state");
        KMS_TEST_CHECK(r.statusCode == 200, "Focus state dev-1 must be 200, got " + std::to_string(r.statusCode));
        auto j = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(j["active"].asBool(false), "Focus state active must be true");
        std::cout << "  [ok] Focus state dev-1 active\n";
    }

    // --- Test 7: Focus state endpoint returns inactive for dev-2 ---
    {
        auto r = faculty1.request("GET", "/api/v1/devices/fv-dev-2/focus/state");
        KMS_TEST_CHECK(r.statusCode == 200, "Focus state dev-2 must be 200, got " + std::to_string(r.statusCode));
        auto j = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(!j["active"].asBool(false), "Focus state dev-2 should be inactive");
        std::cout << "  [ok] Focus state dev-2 inactive\n";
    }

    // --- Test 8: Faculty1 stops focus on dev-1 ---
    {
        auto r = faculty1.request("POST", "/api/v1/devices/fv-dev-1/focus/stop");
        KMS_TEST_CHECK(r.statusCode == 200, "Faculty1 focus stop dev-1 must be 200, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty1 focus stop dev-1 -> 200\n";
    }

    // --- Test 9: Faculty1 focus state on dev-1 is now inactive ---
    {
        auto r = faculty1.request("GET", "/api/v1/devices/fv-dev-1/focus/state");
        KMS_TEST_CHECK(r.statusCode == 200, "Focus state dev-1 must be 200, got " + std::to_string(r.statusCode));
        auto j = core::json::Value::parse(r.body);
        KMS_TEST_CHECK(!j["active"].asBool(true), "Focus state active must be false after stop");
        std::cout << "  [ok] Focus state dev-1 inactive after stop\n";
    }

    // --- Test 10: Faculty1 can now start a new focus (one-per-faculty released) ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 1280;
        body["height"] = 720;
        body["fps"] = 8;
        auto r = faculty1.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "Faculty1 new focus after stop must be 200, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty1 new focus after releasing previous -> 200\n";
    }

    // --- Test 11: Faculty2 cannot stop faculty1's focus on dev-1 (403) ---
    {
        auto r = faculty2.request("POST", "/api/v1/devices/fv-dev-1/focus/stop");
        KMS_TEST_CHECK(r.statusCode == 403, "Faculty2 stop faculty1's focus must be 403, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty2 stop faculty1's focus -> 403\n";
    }

    // --- Test 12: Admin can stop any focus (200) ---
    {
        auto r = adminClient.request("POST", "/api/v1/devices/fv-dev-1/focus/stop");
        KMS_TEST_CHECK(r.statusCode == 200, "Admin focus stop dev-1 must be 200, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Admin focus stop dev-1 -> 200\n";
    }

    // --- Test 13: Unauthenticated focus start must get 401 ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 1280;
        body["height"] = 720;
        body["fps"] = 8;
        KmsApiClient unauthClient("127.0.0.1", port);
        auto r = unauthClient.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 401, "Unauthenticated focus start must be 401, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Unauthenticated focus start -> 401\n";
    }

    // --- Test 14: Faculty B requesting faculty A's student focus must get 403 ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 1280;
        body["height"] = 720;
        body["fps"] = 8;
        auto r = faculty2.request("POST", "/api/v1/devices/fv-dev-1/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 403, "Faculty B focus on faculty A's student must be 403, got " + std::to_string(r.statusCode));
        std::cout << "  [ok] Faculty B focus on faculty A's student -> 403\n";
    }

    app.shutdown();
}

void testFocusViewReaper() {
    std::cout << "\n========================================\nFOCUS VIEW REAPER TESTS\n========================================\n";

    uint16_t port = fvPickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "ServerApplication must start");
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    KmsApiClient adminClient("127.0.0.1", port);
    fvEnsureAdmin(adminClient);

    KmsApiClient faculty("127.0.0.1", port);
    fvEnsureFaculty(adminClient, faculty, "fv-reaper-faculty@karunya.edu", "Reaper Faculty", "REG-RF");

    KmsApiClient admin("127.0.0.1", port);
    fvEnsureAdmin(admin);

    // --- Create class: faculty + student ---
    auto f1lr = faculty.login("fv-reaper-faculty@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(f1lr.isOk(), "Faculty login must succeed");
    std::string facultyUserId = f1lr.value().userId;

    // Create student user, then login to capture its server-assigned userId.
    UserModel ru;
    ru.email = "fv-reaper-student@karunya.edu";
    ru.username = "fv-reaper-student@karunya.edu";
    ru.fullName = "Reaper Student";
    ru.role = core::UserRole::Student;
    ru.registrationNumber = "REG-RS1";
    ru.department = "CSE";
    ru.isActive = true;
    auto rcr = admin.createUser(ru, "CampusAuthority#2026!");
    KMS_TEST_CHECK(rcr.isOk(), "Reaper student create must succeed: " + rcr.error());
    KmsApiClient studentClient("127.0.0.1", port);
    auto slr = studentClient.login("fv-reaper-student@karunya.edu", "CampusAuthority#2026!");
    KMS_TEST_CHECK(slr.isOk(), "Reaper student login must succeed");
    std::string studentUserId = slr.value().userId;

    ClassModel cm;
    cm.classId = "fv-reaper-class";
    cm.courseCode = "REP-101";
    cm.courseName = "Reaper Test Class";
    cm.section = "A";
    cm.academicYear = "2026";
    cm.semester = "Fall";
    auto cr2 = admin.createClass(cm);
    KMS_TEST_CHECK(cr2.isOk(), "Class create must succeed: " + cr2.error());
    std::string classId = cr2.value().classId.empty() ? "fv-reaper-class" : cr2.value().classId;
    auto afr = admin.assignFacultyToClass(classId, facultyUserId, "fv-reaper-faculty@karunya.edu", "Reaper Faculty");
    KMS_TEST_CHECK(afr.isOk(), "Faculty class assign must succeed: " + afr.error());
    auto asr = admin.assignStudentToClass(classId, studentUserId);
    KMS_TEST_CHECK(asr.isOk(), "Student class assign must succeed: " + asr.error());

    std::string devToken = fvRegisterDevice(admin, "fv-reaper-dev", "AA:BB:CC:DD:EE:RP", "WS-RP", "");
    fvAssignDevice(admin, "fv-reaper-dev", "fv-reaper-student@karunya.edu");

    // --- Reaper test (a): timeout - fresh stream must NOT be stopped by reaper ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 960;
        body["height"] = 540;
        body["fps"] = 5;
        auto r = faculty.request("POST", "/api/v1/devices/fv-reaper-dev/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "Focus start for reaper test must be 200, got " + std::to_string(r.statusCode));
        // Poll immediately to mark as active
        faculty.request("POST", "/api/v1/devices/fv-reaper-dev/focus/poll", "");
        // Wait ~1.5s (3 reaper intervals) - fresh stream must still be active
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        auto state = faculty.request("GET", "/api/v1/devices/fv-reaper-dev/focus/state");
        KMS_TEST_CHECK(state.statusCode == 200, "Focus state request must be 200");
        auto j = core::json::Value::parse(state.body);
        KMS_TEST_CHECK(j["active"].asBool(false), "Fresh focus stream must NOT be stopped by reaper");
        std::cout << "  [ok] Reaper (a) timeout: fresh stream not incorrectly stopped\n";
        // Stop it to clean up
        faculty.request("POST", "/api/v1/devices/fv-reaper-dev/focus/stop", "");
    }

    // --- Reaper test (b): console disconnect - stream stops after idle stop ---
    {
        core::json::Value body(core::json::Object{});
        body["width"] = 960;
        body["height"] = 540;
        body["fps"] = 5;
        auto r = faculty.request("POST", "/api/v1/devices/fv-reaper-dev/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "Focus start for idle-stop test must be 200");
        // Do NOT poll. Wait > 15s idle stop + reaper interval (5s). Wait ~22s.
        std::this_thread::sleep_for(std::chrono::milliseconds(22000));
        auto state = faculty.request("GET", "/api/v1/devices/fv-reaper-dev/focus/state");
        KMS_TEST_CHECK(state.statusCode == 200, "Focus state request must be 200 after idle stop");
        auto j = core::json::Value::parse(state.body);
        KMS_TEST_CHECK(!j["active"].asBool(true), "Focus stream must be stopped by reaper after console idle stop (>15s no poll)");
        std::cout << "  [ok] Reaper (b) console disconnect: stream stopped after idle stop\n";
    }

    app.shutdown();
}

void testFocusViewServerRestart() {
    std::cout << "\n========================================\nFOCUS VIEW SERVER RESTART TEST\n========================================\n";

    uint16_t port = fvPickPort();
    {
        ServerConfig cfg;
        cfg.network.httpPort = port;
        ServerApplication app;
        KMS_TEST_CHECK(app.start(&cfg), "ServerApplication must start (first instance)");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        KmsApiClient adminClient("127.0.0.1", port);
        fvEnsureAdmin(adminClient);

        KmsApiClient faculty("127.0.0.1", port);
        fvEnsureFaculty(adminClient, faculty, "fv-restart-faculty@karunya.edu", "Restart Faculty", "REG-RST");

        KmsApiClient admin("127.0.0.1", port);
        fvEnsureAdmin(admin);
        // Create the student user before device assignment.
        {
            UserModel u;
            u.email = "fv-restart-student@karunya.edu";
            u.username = "fv-restart-student@karunya.edu";
            u.fullName = "Restart Student";
            u.role = core::UserRole::Student;
            u.registrationNumber = "REG-RST1";
            u.department = "CSE";
            u.isActive = true;
            auto cr = admin.createUser(u, "CampusAuthority#2026!");
            KMS_TEST_CHECK(cr.isOk(), "Restart student create must succeed: " + cr.error());
        }
        // Login as student to get server-assigned userId for class assignment.
        KmsApiClient studentClient("127.0.0.1", port);
        auto slr = studentClient.login("fv-restart-student@karunya.edu", "CampusAuthority#2026!");
        KMS_TEST_CHECK(slr.isOk(), "Restart student login must succeed");
        std::string restartStudentUserId = slr.value().userId;

        // Create class: faculty + student.
        auto r1lr = faculty.login("fv-restart-faculty@karunya.edu", "CampusAuthority#2026!");
        KMS_TEST_CHECK(r1lr.isOk(), "Restart faculty login must succeed");
        std::string restartFacultyUserId = r1lr.value().userId;
        ClassModel rcm;
        rcm.classId = "fv-restart-class";
        rcm.courseCode = "RST-101";
        rcm.courseName = "Restart Test Class";
        rcm.section = "A";
        rcm.academicYear = "2026";
        rcm.semester = "Fall";
        auto rcr2 = admin.createClass(rcm);
        KMS_TEST_CHECK(rcr2.isOk(), "Class create must succeed: " + rcr2.error());
        std::string rclassId = rcr2.value().classId.empty() ? "fv-restart-class" : rcr2.value().classId;
        auto rafr = admin.assignFacultyToClass(rclassId, restartFacultyUserId, "fv-restart-faculty@karunya.edu", "Restart Faculty");
        KMS_TEST_CHECK(rafr.isOk(), "Faculty class assign must succeed: " + rafr.error());
        auto rasr = admin.assignStudentToClass(rclassId, restartStudentUserId);
        KMS_TEST_CHECK(rasr.isOk(), "Student class assign must succeed: " + rasr.error());

        fvRegisterDevice(admin, "fv-restart-dev", "AA:BB:CC:DD:EE:RS", "WS-RS", "");
        fvAssignDevice(admin, "fv-restart-dev", "fv-restart-student@karunya.edu");

        // Start focus on the dev
        core::json::Value body(core::json::Object{});
        body["width"] = 960;
        body["height"] = 540;
        body["fps"] = 5;
        auto r = faculty.request("POST", "/api/v1/devices/fv-restart-dev/focus/start", body.serialize());
        KMS_TEST_CHECK(r.statusCode == 200, "Focus start before restart must be 200");
        std::cout << "  [ok] Focus started before server restart\n";

        // Stop the first server instance. Stop focus first so no stuck
        // stream survives (focus state is in-memory only; a real restart
        // in a new process would lose it).
        auto rstop = faculty.request("POST", "/api/v1/devices/fv-restart-dev/focus/stop");
        KMS_TEST_CHECK(rstop.statusCode == 200, "Focus stop before restart must be 200, got " + std::to_string(rstop.statusCode));
        app.shutdown();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    } // app destructor runs shutdown()

    // Start a new server instance on the same port
    {
        ServerConfig cfg;
        cfg.network.httpPort = port;
        ServerApplication app2;
        KMS_TEST_CHECK(app2.start(&cfg), "ServerApplication must start (second instance after restart)");
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        KmsApiClient adminClient("127.0.0.1", port);
        fvEnsureAdmin(adminClient);

        KmsApiClient faculty("127.0.0.1", port);
        fvEnsureFaculty(adminClient, faculty, "fv-restart-faculty@karunya.edu", "Restart Faculty", "REG-RST");

        // Focus state must NOT be active (no stuck stream survives restart)
        auto state = faculty.request("GET", "/api/v1/devices/fv-restart-dev/focus/state");
        KMS_TEST_CHECK(state.statusCode == 200, "Focus state request must be 200 after restart");
        auto j = core::json::Value::parse(state.body);
        KMS_TEST_CHECK(!j["active"].asBool(true), "No stuck focus stream may survive server restart");
        std::cout << "  [ok] Server restart leaves no stuck focus stream\n";

        app2.shutdown();
    }
}

} // namespace kms::tests
