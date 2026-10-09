#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/sessions/ClassRecord.hpp"
#include "core/authentication/UserRecord.hpp"
#include "database/src/DatabaseManager.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"

#include <iostream>
#include <cassert>
#include <filesystem>
#include <vector>
#include <string>

using namespace kms;
using namespace kms::server::services;
using namespace kms::server::http;
using namespace kms::console::api;

namespace kms::tests {

static void logTest(const std::string& name) {
    std::cout << "[TEST RUNNING] " << name << " ... " << std::flush;
}

static void logPass() {
    std::cout << "PASS" << std::endl;
}

void runClassManagementAcceptanceTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "CLASS MANAGEMENT ACCEPTANCE TESTS (SCENARIOS 1-24)" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    auto& db = db::DatabaseManager::instance();
    auto& auth = AuthService::instance();
    auto& coordinator = SessionCoordinatorService::instance();

    // Setup test users: Admin, Faculty A, Faculty B, Student 1, Student 2, Student 3
    UserRecord adminUser;
    adminUser.userId = "USR-ADMIN-01";
    adminUser.email = "admin@karunya.edu";
    adminUser.username = "admin";
    adminUser.fullName = "System Administrator";
    adminUser.role = core::UserRole::Admin;
    adminUser.isActive = true;
    (void)db.saveUser(adminUser);

    UserRecord facultyA;
    facultyA.userId = "USR-FAC-01";
    facultyA.email = "prof.alpha@karunya.edu";
    facultyA.username = "prof.alpha";
    facultyA.fullName = "Dr. Alpha Faculty";
    facultyA.role = core::UserRole::Faculty;
    facultyA.isActive = true;
    (void)db.saveUser(facultyA);

    UserRecord facultyB;
    facultyB.userId = "USR-FAC-02";
    facultyB.email = "prof.beta@karunya.edu";
    facultyB.username = "prof.beta";
    facultyB.fullName = "Dr. Beta Faculty";
    facultyB.role = core::UserRole::Faculty;
    facultyB.isActive = true;
    (void)db.saveUser(facultyB);

    UserRecord student1;
    student1.userId = "USR-STU-01";
    student1.email = "23cs001@karunya.edu";
    student1.registrationNumber = "23CS001";
    student1.fullName = "Student Alpha";
    student1.role = core::UserRole::Student;
    student1.isActive = true;
    (void)db.saveUser(student1);

    UserRecord student2;
    student2.userId = "USR-STU-02";
    student2.email = "23cs002@karunya.edu";
    student2.registrationNumber = "23CS002";
    student2.fullName = "Student Beta";
    student2.role = core::UserRole::Student;
    student2.isActive = true;
    (void)db.saveUser(student2);

    UserRecord student3;
    student3.userId = "USR-STU-03";
    student3.email = "23cs003@karunya.edu";
    student3.registrationNumber = "23CS003";
    student3.fullName = "Student Gamma";
    student3.role = core::UserRole::Student;
    student3.isActive = true;
    (void)db.saveUser(student3);

    auth.reloadFromDatabase();

    // Create test classes: Class 1 and Class 2
    core::ClassRecord class1;
    class1.classId = "CLS-CS301-A";
    class1.courseCode = "CS301";
    class1.courseName = "Operating Systems";
    class1.section = "Section A";
    class1.assignedFacultyId = facultyA.userId;
    class1.assignedFacultyEmail = facultyA.email;
    class1.assignedFacultyName = facultyA.fullName;
    auto c1Res = coordinator.createClass(class1, adminUser.userId, adminUser.role);
    assert(c1Res.isOk());

    core::ClassRecord class2;
    class2.classId = "CLS-CS302-B";
    class2.courseCode = "CS302";
    class2.courseName = "Computer Networks";
    class2.section = "Section B";
    class2.assignedFacultyId = facultyB.userId;
    class2.assignedFacultyEmail = facultyB.email;
    class2.assignedFacultyName = facultyB.fullName;
    auto c2Res = coordinator.createClass(class2, adminUser.userId, adminUser.role);
    assert(c2Res.isOk());

    // ----------------------------------------------------
    // Test 1 — Student assignment (Student A -> Class 1)
    // ----------------------------------------------------
    logTest("Test 1: Student Assignment (Student 1 -> Class 1)");
    auto t1Res = coordinator.assignStudentToClass("CLS-CS301-A", student1.userId, adminUser.userId, adminUser.role);
    assert(t1Res.status == AssignStudentResult::Status::Ok);
    auto u1 = db.getUserById(student1.userId);
    assert(u1.has_value() && u1->assignedClassId == "CLS-CS301-A");
    auto cl1 = coordinator.getClassById("CLS-CS301-A");
    assert(cl1.has_value());
    assert(std::find(cl1->enrolledStudentIds.begin(), cl1->enrolledStudentIds.end(), student1.userId) != cl1->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 2 — Duplicate assignment (Student A -> Class 1 again)
    // ----------------------------------------------------
    logTest("Test 2: Duplicate Assignment Idempotence");
    auto t2Res = coordinator.assignStudentToClass("CLS-CS301-A", student1.userId, adminUser.userId, adminUser.role);
    assert(t2Res.status == AssignStudentResult::Status::IdempotentOk);
    cl1 = coordinator.getClassById("CLS-CS301-A");
    size_t countStu1 = std::count(cl1->enrolledStudentIds.begin(), cl1->enrolledStudentIds.end(), student1.userId);
    assert(countStu1 == 1);
    logPass();

    // ----------------------------------------------------
    // Test 3 — Cross-class assignment (Student 1 -> Class 2: Must return 409 Conflict)
    // ----------------------------------------------------
    logTest("Test 3: Cross-Class Assignment Rejection (One-Student-One-Class Conflict)");
    auto t3Res = coordinator.assignStudentToClass("CLS-CS302-B", student1.userId, adminUser.userId, adminUser.role);
    assert(t3Res.status == AssignStudentResult::Status::AlreadyAssignedConflict);
    assert(t3Res.currentClassId == "CLS-CS301-A");
    // Verify Student 1 remains assigned to Class 1 and NOT Class 2
    u1 = db.getUserById(student1.userId);
    assert(u1.has_value() && u1->assignedClassId == "CLS-CS301-A");
    auto cl2 = coordinator.getClassById("CLS-CS302-B");
    assert(cl2.has_value());
    assert(std::find(cl2->enrolledStudentIds.begin(), cl2->enrolledStudentIds.end(), student1.userId) == cl2->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 4 — Invalid student (404)
    // ----------------------------------------------------
    logTest("Test 4: Invalid Student Assignment (404)");
    auto t4Res = coordinator.assignStudentToClass("CLS-CS301-A", "NON_EXISTENT_STU", adminUser.userId, adminUser.role);
    assert(t4Res.status == AssignStudentResult::Status::StudentNotFound);
    logPass();

    // ----------------------------------------------------
    // Test 5 — Wrong role (Assign Faculty as Student -> 400)
    // ----------------------------------------------------
    logTest("Test 5: Wrong Role Validation (Faculty assigned as Student -> 400)");
    auto t5Res = coordinator.assignStudentToClass("CLS-CS301-A", facultyA.userId, adminUser.userId, adminUser.role);
    assert(t5Res.status == AssignStudentResult::Status::InvalidRole);
    logPass();

    // ----------------------------------------------------
    // Test 6 — Invalid faculty (404)
    // ----------------------------------------------------
    logTest("Test 6: Invalid Faculty Assignment (404)");
    auto t6Res = coordinator.assignFacultyToClass("CLS-CS301-A", "NON_EXISTENT_FAC", adminUser.userId, adminUser.role);
    assert(!t6Res.isOk());
    logPass();

    // ----------------------------------------------------
    // Test 7 — Wrong faculty role (Student assigned as faculty -> rejected)
    // ----------------------------------------------------
    logTest("Test 7: Wrong Faculty Role (Student assigned as Faculty -> rejected)");
    auto t7Res = coordinator.assignFacultyToClass("CLS-CS301-A", student2.userId, adminUser.userId, adminUser.role);
    assert(!t7Res.isOk());
    logPass();

    // ----------------------------------------------------
    // Test 8 — Faculty multiple classes (Faculty A assigned to Class 1, Class 2, Class 3)
    // ----------------------------------------------------
    logTest("Test 8: Faculty Multiple Classes Allowed");
    core::ClassRecord class3;
    class3.classId = "CLS-CS303-C";
    class3.courseCode = "CS303";
    class3.courseName = "Software Engineering";
    class3.section = "Section C";
    (void)coordinator.createClass(class3, adminUser.userId, adminUser.role);
    auto t8Res1 = coordinator.assignFacultyToClass("CLS-CS301-A", facultyA.userId, adminUser.userId, adminUser.role);
    auto t8Res2 = coordinator.assignFacultyToClass("CLS-CS303-C", facultyA.userId, adminUser.userId, adminUser.role);
    assert(t8Res1.isOk());
    assert(t8Res2.isOk());
    auto facAClasses = coordinator.getClassesForFaculty(facultyA.userId);
    assert(facAClasses.size() >= 2);
    logPass();

    // ----------------------------------------------------
    // Test 9 — Faculty ownership isolation (Faculty A cannot modify Faculty B's class)
    // ----------------------------------------------------
    logTest("Test 9: Faculty Ownership Authorization & Isolation (403 Forbidden)");
    auto t9Res = coordinator.assignStudentToClass("CLS-CS302-B", student2.userId, facultyA.userId, core::UserRole::Faculty);
    assert(t9Res.status == AssignStudentResult::Status::Forbidden);
    // But Faculty B can assign student2 to Class 2
    auto t9ResAuth = coordinator.assignStudentToClass("CLS-CS302-B", student2.userId, facultyB.userId, core::UserRole::Faculty);
    assert(t9ResAuth.status == AssignStudentResult::Status::Ok);
    logPass();

    // ----------------------------------------------------
    // Test 10 — Bulk import preview and commit
    // ----------------------------------------------------
    logTest("Test 10: Bulk Import Preview and Commit Integrity");
    std::string csvRoster = "registrationNumber\n"
                            "23CS003\n"              // Unassigned Student 3 -> VALID
                            "23CS001\n"              // Already in Class 1 -> ALREADY_ASSIGNED_ELSEWHERE
                            "NON_EXISTENT_REG\n"     // Not found -> NOT_FOUND
                            "prof.alpha\n";          // Faculty -> INVALID_ROLE

    auto prevRes = coordinator.previewRosterImport("CLS-CS302-B", csvRoster, adminUser.userId, adminUser.role);
    assert(prevRes.validCount == 1);
    assert(prevRes.alreadyAssignedCount == 1);
    assert(prevRes.notFoundCount == 1);
    assert(prevRes.invalidRoleCount == 1);

    std::vector<std::string> validIds;
    for (const auto& item : prevRes.items) {
        if (item.status == "VALID") {
            validIds.push_back(item.identifier);
        }
    }

    auto commitRes = coordinator.commitRosterImport("CLS-CS302-B", validIds, adminUser.userId, adminUser.role);
    assert(commitRes.importedCount == 1);
    assert(commitRes.failedCount == 0);

    // Verify Student 3 is now in Class 2 and Student 1 was NOT modified
    auto u3 = db.getUserById(student3.userId);
    assert(u3.has_value() && u3->assignedClassId == "CLS-CS302-B");
    u1 = db.getUserById(student1.userId);
    assert(u1.has_value() && u1->assignedClassId == "CLS-CS301-A");
    logPass();

    // ----------------------------------------------------
    // Test 11 — Bulk duplicate rows in CSV
    // ----------------------------------------------------
    logTest("Test 11: Bulk Duplicate Rows Handling");
    // Create new student 4
    UserRecord student4;
    student4.userId = "USR-STU-04";
    student4.email = "23cs004@karunya.edu";
    student4.registrationNumber = "23CS004";
    student4.role = core::UserRole::Student;
    student4.isActive = true;
    (void)db.saveUser(student4);

    std::string dupCsv = "registrationNumber\n23CS004\n23CS004\n23CS004\n";
    auto prevDup = coordinator.previewRosterImport("CLS-CS303-C", dupCsv, adminUser.userId, adminUser.role);
    assert(prevDup.validCount == 1);
    assert(prevDup.duplicateCount == 2);
    logPass();

    // ----------------------------------------------------
    // Test 12 — Class deletion cleans students
    // ----------------------------------------------------
    logTest("Test 12: Class Deletion Atomically Cleans Student Assignments");
    // Class 3 has student 4 assigned
    (void)coordinator.assignStudentToClass("CLS-CS303-C", student4.userId, adminUser.userId, adminUser.role);
    auto u4Before = db.getUserById(student4.userId);
    assert(u4Before.has_value() && u4Before->assignedClassId == "CLS-CS303-C");

    auto delClRes = coordinator.deleteClass("CLS-CS303-C", adminUser.userId, adminUser.role);
    assert(delClRes.isOk());
    auto u4After = db.getUserById(student4.userId);
    assert(u4After.has_value() && u4After->assignedClassId.empty() && u4After->assignedClassName.empty());
    logPass();

    // ----------------------------------------------------
    // Test 13 — Student deletion cleans class roster
    // ----------------------------------------------------
    logTest("Test 13: Student Deletion Cleans Class Roster");
    // Student 2 is in Class 2
    auto delUserRes = db.deleteUser(student2.userId);
    assert(delUserRes.isOk());
    auto cl2After = coordinator.getClassById("CLS-CS302-B");
    assert(cl2After.has_value());
    assert(std::find(cl2After->enrolledStudentIds.begin(), cl2After->enrolledStudentIds.end(), student2.userId) == cl2After->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 14 — Restart persistence
    // ----------------------------------------------------
    logTest("Test 14: Server / Database Restart State Persistence");
    std::string dbFile = db.getDatabaseFilePath();
    db.disconnect();
    auto initRes = db.initialize(dbFile);
    assert(initRes.isOk());
    coordinator.reloadFromDatabase();
    auto restoredCl1 = coordinator.getClassById("CLS-CS301-A");
    assert(restoredCl1.has_value());
    assert(restoredCl1->assignedFacultyId == facultyA.userId);
    assert(std::find(restoredCl1->enrolledStudentIds.begin(), restoredCl1->enrolledStudentIds.end(), student1.userId) != restoredCl1->enrolledStudentIds.end());
    auto restoredU1 = db.getUserById(student1.userId);
    assert(restoredU1.has_value() && restoredU1->assignedClassId == "CLS-CS301-A");
    logPass();

    // ----------------------------------------------------
    // Test 15-20 — Peer Synchronization & Stale Protection
    // ----------------------------------------------------
    logTest("Test 15-20: Multi-Server Peer Synchronization and Stale Protection");
    // Server A state to snapshot JSON
    auto snapshotJson = db.createSyncSnapshot();
    assert(!snapshotJson.empty());

    // Create temporary Server B database
    std::string serverBDbPath = (std::filesystem::temp_directory_path() / "kms_peer_server_b_db.json").string();
    std::error_code ec;
    std::filesystem::remove(serverBDbPath, ec);
    std::filesystem::remove(serverBDbPath + ".bak", ec);

    db::DatabaseManager serverB;
    serverB.setDatabaseFilePath(serverBDbPath);
    (void)serverB.initialize(serverBDbPath);

    // Apply snapshot from Server A to Server B
    auto applyRes = serverB.applySyncSnapshot(snapshotJson);
    assert(applyRes.isOk());

    auto sBClass1 = serverB.getClassById("CLS-CS301-A");
    assert(sBClass1.has_value());
    assert(sBClass1->assignedFacultyId == facultyA.userId);
    assert(std::find(sBClass1->enrolledStudentIds.begin(), sBClass1->enrolledStudentIds.end(), student1.userId) != sBClass1->enrolledStudentIds.end());

    // Test Stale Peer Protection: Stale Server B snapshot must NOT overwrite newer revision on Server A
    core::ClassRecord staleClass = sBClass1.value();
    staleClass.courseName = "STALE OVERWRITE ATTEMPT";
    staleClass.revision = 1; // Stale revision
    // Bump Server A revision
    auto cl1New = db.getClassById("CLS-CS301-A");
    assert(cl1New.has_value());
    cl1New->courseName = "Operating Systems Advanced 2026";
    (void)db.saveClass(cl1New.value());

    // Replay stale snapshot to Server A
    auto staleSnapshot = serverB.createSyncSnapshot();
    (void)db.applySyncSnapshot(staleSnapshot);

    auto protectedCl1 = db.getClassById("CLS-CS301-A");
    assert(protectedCl1.has_value());
    assert(protectedCl1->courseName == "Operating Systems Advanced 2026"); // Newer revision preserved!

    serverB.disconnect();
    std::filesystem::remove(serverBDbPath, ec);
    logPass();

    // ----------------------------------------------------
    // Test 21 — Faculty dashboard isolation
    // ----------------------------------------------------
    logTest("Test 21: Faculty Dashboard Isolation");
    auto facClasses = coordinator.getClassesForFaculty(facultyA.userId);
    for (const auto& c : facClasses) {
        assert(c.assignedFacultyId == facultyA.userId || core::iequals(c.assignedFacultyEmail, facultyA.email));
    }
    logPass();

    // ----------------------------------------------------
    // Test 22 — Student dashboard isolation
    // ----------------------------------------------------
    logTest("Test 22: Student Dashboard Isolation");
    auto stuRec = db.getUserById(student1.userId);
    assert(stuRec.has_value());
    assert(stuRec->assignedClassId == "CLS-CS301-A");
    logPass();

    // ----------------------------------------------------
    // Test 23 — Explicit student transfer
    // ----------------------------------------------------
    logTest("Test 23: Explicit Student Transfer Between Classes");
    // Transfer Student 1 from Class 1 to Class 2
    auto trRes = coordinator.transferStudentClass("CLS-CS302-B", student1.userId, adminUser.userId, adminUser.role);
    assert(trRes.isOk());
    auto u1AfterTr = db.getUserById(student1.userId);
    assert(u1AfterTr.has_value() && u1AfterTr->assignedClassId == "CLS-CS302-B");
    auto cl1AfterTr = coordinator.getClassById("CLS-CS301-A");
    assert(std::find(cl1AfterTr->enrolledStudentIds.begin(), cl1AfterTr->enrolledStudentIds.end(), student1.userId) == cl1AfterTr->enrolledStudentIds.end());
    auto cl2AfterTr = coordinator.getClassById("CLS-CS302-B");
    assert(std::find(cl2AfterTr->enrolledStudentIds.begin(), cl2AfterTr->enrolledStudentIds.end(), student1.userId) != cl2AfterTr->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 24 — Removal clears both sides
    // ----------------------------------------------------
    logTest("Test 24: Remove Student Clears Dual Representation");
    auto remRes = coordinator.removeStudentFromClass("CLS-CS302-B", student1.userId, adminUser.userId, adminUser.role);
    assert(remRes.isOk());
    auto u1AfterRem = db.getUserById(student1.userId);
    assert(u1AfterRem.has_value() && u1AfterRem->assignedClassId.empty() && u1AfterRem->assignedClassName.empty());
    auto cl2AfterRem = coordinator.getClassById("CLS-CS302-B");
    assert(std::find(cl2AfterRem->enrolledStudentIds.begin(), cl2AfterRem->enrolledStudentIds.end(), student1.userId) == cl2AfterRem->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 25 — API Student Creation with Class Binding
    // ----------------------------------------------------
    logTest("Test 25: API Student Creation with Class Binding");
    HttpRouter router;
    server::api::ApiController::registerRoutes(router);

    // Login as admin to get bearer token
    HttpRequest adminLoginReq;
    adminLoginReq.method = HttpMethod::Post;
    adminLoginReq.path = "/api/v1/auth/login";
    core::json::Value adminLogBody(core::json::Object{});
    adminLogBody["email"] = "admin@karunya.edu";
    adminLogBody["password"] = "SecureAdminPass123!";
    adminLoginReq.body = adminLogBody.serialize();
    // Save admin password
    adminUser.passwordHash = core::security::CryptoUtils::hashPassword("SecureAdminPass123!");
    (void)db.saveUser(adminUser);
    auth.reloadFromDatabase();

    auto logResp = router.route(adminLoginReq);
    std::string adminToken;
    if (logResp.statusCode == 200) {
        auto logJson = core::json::Value::parse(logResp.body);
        adminToken = logJson["token"].asString();
    }

    HttpRequest createStuReq;
    createStuReq.method = HttpMethod::Post;
    createStuReq.path = "/api/v1/users";
    createStuReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value newStuBody(core::json::Object{});
    newStuBody["email"] = "23cs099@karunya.edu";
    newStuBody["fullName"] = "Student Endpoint Test";
    newStuBody["role"] = "Student";
    newStuBody["registrationNumber"] = "23CS099";
    newStuBody["assignedClassId"] = "CLS-CS301-A";
    createStuReq.body = newStuBody.serialize();

    auto createStuResp = router.route(createStuReq);
    assert(createStuResp.statusCode == 200);
    auto createStuJson = core::json::Value::parse(createStuResp.body);
    assert(createStuJson["assignedClassId"].asString() == "CLS-CS301-A");
    assert(!createStuJson["assignedClassName"].asString().empty());

    std::string newStuId = createStuJson["userId"].asString();
    auto enrolledInCl1 = coordinator.getClassById("CLS-CS301-A");
    assert(enrolledInCl1.has_value());
    assert(std::find(enrolledInCl1->enrolledStudentIds.begin(), enrolledInCl1->enrolledStudentIds.end(), newStuId) != enrolledInCl1->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 26 — API Faculty Creation with Class Binding
    // ----------------------------------------------------
    logTest("Test 26: API Faculty Creation with Class Binding");
    HttpRequest createFacReq;
    createFacReq.method = HttpMethod::Post;
    createFacReq.path = "/api/v1/users";
    createFacReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value newFacBody(core::json::Object{});
    newFacBody["email"] = "prof.gamma@karunya.edu";
    newFacBody["fullName"] = "Dr. Gamma Faculty";
    newFacBody["role"] = "Faculty";
    newFacBody["employeeId"] = "FAC099";
    newFacBody["assignedClassId"] = "CLS-CS302-B";
    createFacReq.body = newFacBody.serialize();

    auto createFacResp = router.route(createFacReq);
    assert(createFacResp.statusCode == 200);
    auto createFacJson = core::json::Value::parse(createFacResp.body);
    assert(createFacJson["assignedClassId"].asString() == "CLS-CS302-B");

    std::string newFacId = createFacJson["userId"].asString();
    auto cl2WithFac = coordinator.getClassById("CLS-CS302-B");
    assert(cl2WithFac.has_value());
    assert(cl2WithFac->assignedFacultyId == newFacId || cl2WithFac->assignedFacultyEmail == "prof.gamma@karunya.edu");
    logPass();

    // ----------------------------------------------------
    // Test 27 — API Student Update Transfers Class
    // ----------------------------------------------------
    logTest("Test 27: API Student Update Transfers Class");
    HttpRequest updateStuReq;
    updateStuReq.method = HttpMethod::Put;
    updateStuReq.path = "/api/v1/users/" + newStuId;
    updateStuReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value updateStuBody(core::json::Object{});
    updateStuBody["assignedClassId"] = "CLS-CS302-B";
    updateStuReq.body = updateStuBody.serialize();

    auto updateStuResp = router.route(updateStuReq);
    assert(updateStuResp.statusCode == 200);

    auto stuAfterPut = db.getUserById(newStuId);
    assert(stuAfterPut.has_value());
    assert(stuAfterPut->assignedClassId == "CLS-CS302-B");

    auto cl1AfterPut = coordinator.getClassById("CLS-CS301-A");
    assert(std::find(cl1AfterPut->enrolledStudentIds.begin(), cl1AfterPut->enrolledStudentIds.end(), newStuId) == cl1AfterPut->enrolledStudentIds.end());
    auto cl2AfterPut = coordinator.getClassById("CLS-CS302-B");
    assert(std::find(cl2AfterPut->enrolledStudentIds.begin(), cl2AfterPut->enrolledStudentIds.end(), newStuId) != cl2AfterPut->enrolledStudentIds.end());
    logPass();

    // ----------------------------------------------------
    // Test 28 — API Faculty Update Reassigns Class
    // ----------------------------------------------------
    logTest("Test 28: API Faculty Update Reassigns Class");
    HttpRequest updateFacReq;
    updateFacReq.method = HttpMethod::Put;
    updateFacReq.path = "/api/v1/users/" + newFacId;
    updateFacReq.headers["Authorization"] = "Bearer " + adminToken;
    core::json::Value updateFacBody(core::json::Object{});
    updateFacBody["assignedClassId"] = "CLS-CS301-A";
    updateFacReq.body = updateFacBody.serialize();

    auto updateFacResp = router.route(updateFacReq);
    assert(updateFacResp.statusCode == 200);

    auto facAfterPut = db.getUserById(newFacId);
    assert(facAfterPut.has_value());
    assert(facAfterPut->assignedClassId == "CLS-CS301-A");

    auto cl1WithGamma = coordinator.getClassById("CLS-CS301-A");
    assert(cl1WithGamma.has_value() && cl1WithGamma->assignedFacultyId == newFacId);
    logPass();

    // ----------------------------------------------------
    // Test 29 — GET /api/v1/users reflects assigned classes accurately
    // ----------------------------------------------------
    logTest("Test 29: GET /api/v1/users reflects assigned classes accurately");
    HttpRequest getUsersReq;
    getUsersReq.method = HttpMethod::Get;
    getUsersReq.path = "/api/v1/users";
    getUsersReq.headers["Authorization"] = "Bearer " + adminToken;

    auto getUsersResp = router.route(getUsersReq);
    assert(getUsersResp.statusCode == 200);
    auto getUsersJson = core::json::Value::parse(getUsersResp.body);
    assert(getUsersJson["users"].isArray());

    bool foundStu = false, foundFac = false;
    for (const auto& uItem : getUsersJson["users"].asArray()) {
        if (uItem["userId"].asString() == newStuId) {
            assert(uItem["assignedClassId"].asString() == "CLS-CS302-B");
            foundStu = true;
        }
        if (uItem["userId"].asString() == newFacId) {
            assert(uItem["assignedClassId"].asString() == "CLS-CS301-A");
            foundFac = true;
        }
    }
    assert(foundStu && foundFac);
    logPass();

    // Clean up created test users
    (void)db.deleteUser(newStuId);
    (void)db.deleteUser(newFacId);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "SUCCESS: ALL 29 CLASS MANAGEMENT ACCEPTANCE TESTS PASSED!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests
