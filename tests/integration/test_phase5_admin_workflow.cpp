// Phase 5: administrator workflow integration tests (user CRUD, class
// assignment, roster preview/commit, device lifecycle, session lifecycle,
// audit). Drives a real ServerApplication through the real KmsApiClient.
// The hermetic runner wipes the database before this suite.
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "database/src/DatabaseManager.hpp"
#include <chrono>
#include <iostream>
#include <thread>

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

static uint16_t p5PickPort(uint16_t lo = 19800, uint16_t hi = 19860) {
    for (uint16_t port = lo; port <= hi; ++port) {
        HttpServer probe("127.0.0.1", port);
        if (probe.start().isOk()) {
            probe.stop();
            return port;
        }
    }
    return lo;
}

static UserModel p5MakeUser(const std::string& email, const std::string& name,
                            core::UserRole role, const std::string& regNo = "") {
    UserModel u;
    u.email = email;
    u.username = email;
    u.fullName = name;
    u.role = role;
    u.registrationNumber = regNo.empty() ? email : regNo;
    u.department = "CSE";
    return u;
}

static std::string p5RegisterDevice(KmsApiClient& admin, const std::string& devId, const std::string& mac) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = devId;
    body["currentIp"] = "10.5.0.9";
    body["macAddress"] = mac;
    body["os"] = "Windows";
    body["agentVersion"] = "1.0.0";
    auto r = admin.request("POST", "/api/v1/devices/register", body.serialize());
    KMS_TEST_CHECK(r.statusCode == 200 || r.statusCode == 201, std::string("device register: ") + r.body);
    return core::json::Value::parse(r.body)["authToken"].asStringOr("");
}

static bool p5AuditHas(KmsApiClient& admin, const std::string& action) {
    auto r = admin.request("GET", "/api/v1/audit?limit=500");
    if (r.statusCode != 200) return false;
    return r.body.find(action) != std::string::npos;
}

void testPhase5AdminWorkflow() {
    std::cout << "\n========================================\nPHASE 5: ADMINISTRATOR WORKFLOW SUITE\n========================================\n";

    uint16_t port = p5PickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "Server must start for phase 5 suite");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    KmsApiClient admin("127.0.0.1", port);
    (void)admin.setupAdmin("p5-admin@karunya.edu", "p5-admin", "CampusAuthority#2026!", "Phase Five Admin");
    KMS_TEST_CHECK(admin.login("p5-admin@karunya.edu", "CampusAuthority#2026!").isOk(), "admin login");

    // --- 1. User CRUD + duplicate conflict + audit trail ---
    {
        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-fac@karunya.edu", "P5 Faculty", core::UserRole::Faculty, "P5EMP1"), "FacPass#1x").isOk(), "create faculty");
        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-stu@karunya.edu", "P5 Student", core::UserRole::Student, "P5001"), "StuPass#1x").isOk(), "create student");
        auto dup = admin.createUser(p5MakeUser("p5-stu@karunya.edu", "P5 Student Dup", core::UserRole::Student, "P5001X"), "StuPass#2x");
        KMS_TEST_CHECK(!dup.isOk(), "duplicate email must fail");
        core::json::Value raw(core::json::Object{});
        raw["email"] = "p5-stu@karunya.edu"; raw["fullName"] = "Dup"; raw["role"] = "Student";
        auto dupRaw = admin.request("POST", "/api/v1/users", raw.serialize());
        KMS_TEST_CHECK(dupRaw.statusCode == 409, std::string("duplicate create must be 409, got ") + std::to_string(dupRaw.statusCode));

        auto f = admin.getUserByEmail("p5-fac@karunya.edu");
        KMS_TEST_CHECK(f.isOk() && f.value().isActive, "faculty readable + active");
        UserModel upd = f.value();
        upd.fullName = "P5 Faculty Renamed";
        KMS_TEST_CHECK(admin.updateUser(upd.userId, upd).isOk(), "update faculty");
        KMS_TEST_CHECK(admin.getUserById(upd.userId).value().fullName == "P5 Faculty Renamed", "update persisted");

        // Path/body mismatch must not retarget the write.
        core::json::Value mm(core::json::Object{});
        mm["userId"] = "someone-else"; mm["fullName"] = "Hacked";
        auto mmr = admin.request("PUT", "/api/v1/users/" + upd.userId, mm.serialize());
        KMS_TEST_CHECK(mmr.statusCode == 400, "userId path/body mismatch must be 400");

        // Deactivate then delete; record must vanish from DB + lists.
        UserModel dis = upd;
        dis.isActive = false;
        KMS_TEST_CHECK(admin.updateUser(dis.userId, dis).isOk(), "deactivate faculty");
        KMS_TEST_CHECK(!admin.getUserById(dis.userId).value().isActive, "deactivation persisted");
        KMS_TEST_CHECK(admin.deleteUser(dis.userId).isOk(), "delete faculty");
        KMS_TEST_CHECK(!admin.getUserById(dis.userId).isOk(), "deleted user not readable");
        KMS_TEST_CHECK(!kms::db::DatabaseManager::instance().getUserById(dis.userId).has_value(), "deleted user gone from database");
        auto delAgain = admin.request("DELETE", "/api/v1/users/" + dis.userId);
        KMS_TEST_CHECK(delAgain.statusCode == 404, "delete of missing user must be 404");

        KMS_TEST_CHECK(p5AuditHas(admin, "USER_CREATED"), "audit has USER_CREATED");
        KMS_TEST_CHECK(p5AuditHas(admin, "USER_UPDATED"), "audit has USER_UPDATED");
        KMS_TEST_CHECK(p5AuditHas(admin, "USER_DELETED"), "audit has USER_DELETED");
        std::cout << "  [ok] user CRUD, 409 duplicates, 404 deletes, audit trail\n";
    }

    // --- 2. Class assignment: faculty + students, duplicates, transfer ---
    std::string classA, classB;
    {
        ClassModel a; a.courseCode = "P5CSE101"; a.courseName = "Phase5 Lab One"; a.section = "Section A";
        ClassModel b; b.courseCode = "P5CSE102"; b.courseName = "Phase5 Lab Two"; b.section = "Section B";
        auto ca = admin.createClass(a);
        auto cb = admin.createClass(b);
        KMS_TEST_CHECK(ca.isOk() && cb.isOk(), "create classes");
        classA = ca.value().classId;
        classB = cb.value().classId;

        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-fac2@karunya.edu", "P5 Faculty Two", core::UserRole::Faculty, "P5EMP2"), "FacPass#2x").isOk(), "create faculty2");
        auto f2 = admin.getUserByEmail("p5-fac2@karunya.edu");
        KMS_TEST_CHECK(f2.isOk(), "fetch faculty2");
        KMS_TEST_CHECK(admin.assignFacultyToClass(classA, f2.value().userId).isOk(), "assign faculty to classA");

        auto s = admin.getUserByEmail("p5-stu@karunya.edu");
        KMS_TEST_CHECK(s.isOk(), "fetch student");
        KMS_TEST_CHECK(admin.assignStudentToClass(classA, s.value().userId).isOk(), "enroll student in classA");

        // Duplicate enrollment in another class must conflict with context.
        core::json::Value dup(core::json::Object{});
        dup["studentId"] = s.value().userId;
        auto dupR = admin.request("POST", "/api/v1/classes/" + classB + "/students", dup.serialize());
        KMS_TEST_CHECK(dupR.statusCode == 409, std::string("duplicate enrollment must be 409, got ") + std::to_string(dupR.statusCode));
        KMS_TEST_CHECK(dupR.body.find("STUDENT_ALREADY_ASSIGNED") != std::string::npos, "conflict names current assignment");

        // Transfer moves the single enrollment; old roster loses the student.
        KmsApiClient mover("127.0.0.1", port);
        KMS_TEST_CHECK(admin.transferStudent(s.value().userId, classB).isOk(), "transfer student to classB");
        auto rosterA = admin.getClassStudents(classA);
        auto rosterB = admin.getClassStudents(classB);
        KMS_TEST_CHECK(rosterA.isOk() && rosterB.isOk(), "rosters readable");
        bool inA = false, inB = false;
        for (const auto& u : rosterA.value()) if (u.userId == s.value().userId) inA = true;
        for (const auto& u : rosterB.value()) if (u.userId == s.value().userId) inB = true;
        KMS_TEST_CHECK(!inA && inB, "transfer moves enrollment exactly once");
        (void)mover;

        // Unassign faculty + remove student; GUI-visible lists update.
        KMS_TEST_CHECK(admin.removeFacultyFromClass(classA).isOk(), "unassign faculty");
        KMS_TEST_CHECK(admin.removeStudentFromClass(classB, s.value().userId).isOk(), "remove student");
        auto rosterB2 = admin.getClassStudents(classB);
        bool still = false;
        for (const auto& u : rosterB2.value()) if (u.userId == s.value().userId) still = true;
        KMS_TEST_CHECK(!still, "removed student gone from roster");

        // Class path/body mismatch + cross-class faculty update scoping.
        core::json::Value mm(core::json::Object{});
        mm["classId"] = "something-else";
        auto mmr = admin.request("PUT", "/api/v1/classes/" + classA, mm.serialize());
        KMS_TEST_CHECK(mmr.statusCode == 400, "classId path/body mismatch must be 400");
        std::cout << "  [ok] class assignment, duplicate 409, transfer, removal\n";
    }

    // --- 3. Roster preview/commit: row-level errors, no partial corruption ---
    {
        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-r1@karunya.edu", "P5 R One", core::UserRole::Student, "P5R001"), "StuPass#1x").isOk(), "r1");
        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-r2@karunya.edu", "P5 R Two", core::UserRole::Student, "P5R002"), "StuPass#1x").isOk(), "r2");
        auto r3 = p5MakeUser("p5-r3@karunya.edu", "P5 R Three", core::UserRole::Student, "P5R003");
        KMS_TEST_CHECK(admin.createUser(r3, "StuPass#1x").isOk(), "r3");
        auto r3get = admin.getUserByEmail("p5-r3@karunya.edu");
        UserModel r3dis = r3get.value();
        r3dis.isActive = false;
        KMS_TEST_CHECK(admin.updateUser(r3dis.userId, r3dis).isOk(), "deactivate r3");

        std::string csv = "p5-r1@karunya.edu\np5-r2@karunya.edu\np5-r2@karunya.edu\n"
                          "ghost-nobody@karunya.edu\np5-fac2@karunya.edu\np5-r3@karunya.edu\n";
        auto pv = admin.previewRosterCsv(classA, csv);
        KMS_TEST_CHECK(pv.isOk(), "preview ok");
        KMS_TEST_CHECK(pv.value().valid == 2, "preview: 2 valid");
        KMS_TEST_CHECK(pv.value().duplicate == 1, "preview: 1 duplicate");
        KMS_TEST_CHECK(pv.value().notFound == 1, "preview: 1 notFound");
        KMS_TEST_CHECK(pv.value().invalidRole == 1, "preview: 1 invalidRole");
        KMS_TEST_CHECK(pv.value().inactive == 1, "preview: 1 inactive");

        auto cm = admin.commitRosterCsv(classA, csv);
        KMS_TEST_CHECK(cm.isOk(), "commit ok");
        KMS_TEST_CHECK(cm.value().assigned == 2, "commit assigns only valid rows");
        auto roster = admin.getClassStudents(classA);
        KMS_TEST_CHECK(roster.value().size() == 2, "roster has exactly the valid students");

        // Failed bulk import must not corrupt the roster.
        auto bad = admin.commitRosterCsv(classA, "ghost-a@karunya.edu\nghost-b@karunya.edu\n");
        KMS_TEST_CHECK(bad.isOk(), "all-invalid commit still answers 200");
        KMS_TEST_CHECK(bad.value().assigned == 0, "all-invalid commit assigns nothing");
        auto roster2 = admin.getClassStudents(classA);
        KMS_TEST_CHECK(roster2.value().size() == 2, "roster uncorrupted by failed import");

        // Unknown-class preview is 404, not an empty 200.
        auto pv404 = admin.request("POST", "/api/v1/classes/NOPE-NOPE/roster/preview", "{\"csv\":\"a@b.c\"}");
        KMS_TEST_CHECK(pv404.statusCode == 404, "preview of unknown class must be 404");
        std::cout << "  [ok] roster preview/commit, row errors, no partial corruption\n";
    }

    // --- 4. Device lifecycle + guards ---
    {
        std::string tokA = p5RegisterDevice(admin, "p5-dev-A", "AA:BB:CC:DD:EE:A1");
        std::string tokB = p5RegisterDevice(admin, "p5-dev-B", "AA:BB:CC:DD:EE:B2");
        (void)tokA; (void)tokB;
        KMS_TEST_CHECK(admin.approveDevice("p5-dev-A").isOk(), "approve A");
        KMS_TEST_CHECK(admin.approveDevice("p5-dev-B").isOk(), "approve B");
        auto s = admin.getUserByEmail("p5-r1@karunya.edu");
        KMS_TEST_CHECK(admin.assignDevice("p5-dev-A", s.value().userId).isOk(), "assign A to r1");

        // Transfer moves the binding exactly once.
        KMS_TEST_CHECK(admin.transferDevice(s.value().userId, "p5-dev-A", "p5-dev-B").isOk(), "transfer A->B");
        auto devA = admin.getDevice("p5-dev-A");
        auto devB = admin.getDevice("p5-dev-B");
        KMS_TEST_CHECK(devA.isOk() && devB.isOk(), "devices readable");
        KMS_TEST_CHECK(devA.value().assignedUserId.empty(), "A unbound after transfer");
        KMS_TEST_CHECK(devB.value().assignedUserId == s.value().userId, "B bound after transfer");

        // Disable/enable round-trip, then revocation locks the lifecycle.
        KMS_TEST_CHECK(admin.disableDevice("p5-dev-B").isOk(), "disable B");
        KMS_TEST_CHECK(admin.enableDevice("p5-dev-B").isOk(), "enable B");
        KMS_TEST_CHECK(admin.revokeDevice("p5-dev-B").isOk(), "revoke B");
        auto enRev = admin.request("POST", "/api/v1/devices/p5-dev-B/enable", "{}");
        KMS_TEST_CHECK(enRev.statusCode == 409, "enable of revoked must be 409");
        auto apRev = admin.request("POST", "/api/v1/devices/p5-dev-B/approve", "{}");
        KMS_TEST_CHECK(apRev.statusCode == 409, "approve of revoked must be 409");
        core::json::Value asg(core::json::Object{});
        asg["userId"] = s.value().userId;
        auto asRev = admin.request("POST", "/api/v1/devices/p5-dev-B/assign", asg.serialize());
        KMS_TEST_CHECK(asRev.statusCode == 409, "assign of revoked must be 409");

        // Faculty cannot disable through the generic update path.
        KmsApiClient faculty("127.0.0.1", port);
        KMS_TEST_CHECK(faculty.login("p5-fac2@karunya.edu", "FacPass#2x").isOk(), "faculty login");
        core::json::Value st(core::json::Object{});
        st["status"] = "Disabled";
        auto fdis = faculty.request("PUT", "/api/v1/devices/p5-dev-A/status", st.serialize());
        KMS_TEST_CHECK(fdis.statusCode == 403, "faculty generic-disable must be 403");
        core::json::Value st2(core::json::Object{});
        st2["status"] = "Disabled";
        auto fdis2 = faculty.request("PUT", "/api/v1/devices/p5-dev-A", st2.serialize());
        KMS_TEST_CHECK(fdis2.statusCode == 403, "faculty update-disable must be 403");

        // Deleting a bound device clears the user-side binding.
        p5RegisterDevice(admin, "p5-dev-C", "AA:BB:CC:DD:EE:C3");
        KMS_TEST_CHECK(admin.approveDevice("p5-dev-C").isOk(), "approve C");
        KMS_TEST_CHECK(admin.assignDevice("p5-dev-C", s.value().userId).isOk(), "assign C to r1");
        KMS_TEST_CHECK(admin.deleteDevice("p5-dev-C").isOk(), "delete C");
        auto su = admin.getUserById(s.value().userId);
        KMS_TEST_CHECK(su.isOk() && su.value().assignedDeviceId.empty(), "user binding cleared on device delete");
        std::cout << "  [ok] device approval/transfer/revocation + privilege guards\n";
    }

    // --- 5. Examination session lifecycle ---
    {
        KmsApiClient faculty("127.0.0.1", port);
        KMS_TEST_CHECK(faculty.login("p5-fac2@karunya.edu", "FacPass#2x").isOk(), "faculty login for sessions");
        KMS_TEST_CHECK(admin.assignFacultyToClass(classB, admin.getUserByEmail("p5-fac2@karunya.edu").value().userId).isOk(), "faculty owns classB");
        auto started = faculty.startSession(classB, "P5 Midterm");
        KMS_TEST_CHECK(started.isOk(), "start session");
        std::string sid = started.value().sessionId;
        auto dupStart = faculty.request("POST", "/api/v1/sessions/start",
                                        ("{\"classId\":\"" + classB + "\",\"title\":\"Dup\"}").c_str());
        KMS_TEST_CHECK(dupStart.statusCode == 409, "duplicate active session must be 409");
        KMS_TEST_CHECK(faculty.endSession(sid).isOk(), "end session");
        auto endAgain = faculty.request("POST", "/api/v1/sessions/" + sid + "/end", "{}");
        KMS_TEST_CHECK(endAgain.statusCode == 409, "double end must be 409");

        // Non-owner faculty cannot end someone else's session.
        KMS_TEST_CHECK(admin.createUser(p5MakeUser("p5-fac3@karunya.edu", "P5 Faculty Three", core::UserRole::Faculty, "P5EMP3"), "FacPass#3x").isOk(), "faculty3");
        KmsApiClient fac3("127.0.0.1", port);
        KMS_TEST_CHECK(fac3.login("p5-fac3@karunya.edu", "FacPass#3x").isOk(), "faculty3 login");
        auto s2 = faculty.startSession(classB, "P5 Second");
        KMS_TEST_CHECK(s2.isOk(), "start second session");
        auto foreign = fac3.request("POST", "/api/v1/sessions/" + s2.value().sessionId + "/end", "{}");
        KMS_TEST_CHECK(foreign.statusCode == 403, "non-owner end must be 403");
        KMS_TEST_CHECK(faculty.endSession(s2.value().sessionId).isOk(), "owner ends second session");
        auto missing = faculty.request("POST", "/api/v1/sessions/NOPE/end", "{}");
        KMS_TEST_CHECK(missing.statusCode == 404, "end of missing session must be 404");
        std::cout << "  [ok] examination session lifecycle + ownership\n";
    }

    // --- 6. Audit query: limit + search ---
    {
        auto lim = admin.request("GET", "/api/v1/audit?limit=5");
        KMS_TEST_CHECK(lim.statusCode == 200, "audit limit query 200");
        auto all = admin.request("GET", "/api/v1/audit?limit=500");
        KMS_TEST_CHECK(all.statusCode == 200, "audit full query 200");
        auto sea = admin.request("GET", "/api/v1/audit?limit=500&search=USER_CREATED");
        KMS_TEST_CHECK(sea.statusCode == 200 && sea.body.find("USER_CREATED") != std::string::npos, "audit search finds USER_CREATED");
        std::cout << "  [ok] audit limit + search queries\n";
    }

    app.shutdown();
    std::cout << "\n[PASS] testPhase5AdminWorkflow — all administrator workflow checks passed\n";
}

} // namespace kms::tests
