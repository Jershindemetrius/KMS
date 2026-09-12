#include "core/common/Types.hpp"
#include "core/common/Result.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/policies/PolicyModel.hpp"
#include "core/logging/Logger.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/commands/CommandTypes.hpp"
#include "core/discovery/DiscoveryPacket.hpp"
#include "core/monitoring/MonitoringTypes.hpp"
#include "database/src/DatabaseManager.hpp"
#include <iostream>
#include <cassert>
#include <filesystem>

namespace kms::tests {

void testResultMonad() {
    auto okRes = core::Result<int>::ok(42);
    assert(okRes.isOk());
    assert(!okRes.isError());
    assert(okRes.value() == 42);

    auto errRes = core::Result<int>::err("Failed to compute");
    assert(!errRes.isOk());
    assert(errRes.isError());
    assert(errRes.error() == "Failed to compute");
    assert(errRes.valueOr(100) == 100);

    auto voidOk = core::Result<void>::ok();
    assert(voidOk.isOk());

    auto voidErr = core::Result<void>::err("Void operation failed");
    assert(voidErr.isError());
    assert(voidErr.error() == "Void operation failed");

    std::cout << "[PASS] testResultMonad" << std::endl;
}

void testUuidGeneration() {
    auto id1 = core::Uuid::generateV4();
    auto id2 = core::Uuid::generateV4();
    assert(!id1.empty());
    assert(!id2.empty());
    assert(id1 != id2);
    assert(id1.length() == 36);
    assert(id1[14] == '4'); // UUID v4 version check

    std::cout << "[PASS] testUuidGeneration (Sample: " << id1 << ")" << std::endl;
}

void testPolicyModelDefaults() {
    core::LabSessionPolicy policy;
    assert(policy.screenMonitoringEnabled == true);
    assert(policy.remoteControl == core::PolicyPermission::Deny);
    assert(policy.keyboardInput == core::PolicyPermission::Allow);
    assert(policy.mouseInput == core::PolicyPermission::Allow);
    assert(policy.appSwitching == core::PolicyPermission::Allow);
    assert(policy.clipboardAccess == core::PolicyPermission::Allow);

    std::cout << "[PASS] testPolicyModelDefaults" << std::endl;
}

void testDeviceModel() {
    core::DeviceInfo device;
    device.deviceId = core::Uuid::generateV4();
    device.hostname = "LAB-PC-01";
    device.status = core::DeviceStatus::Approved;
    device.capabilities.canCaptureScreen = true;
    device.capabilities.canInjectKeyboard = true;

    assert(core::deviceStatusToString(device.status) == "Approved");
    assert(device.capabilities.canCaptureScreen == true);

    std::cout << "[PASS] testDeviceModel" << std::endl;
}

void testJsonSerializer() {
    core::json::Value root(core::json::Object{});
    root["name"] = "KMS-Server";
    root["port"] = 8443;
    root["ssl"] = true;

    core::json::Value features(core::json::Array{});
    features.push_back("monitoring");
    features.push_back("remote_control");
    features.push_back("rest_api");
    root["features"] = features;

    std::string serialized = root.serialize();
    assert(!serialized.empty());

    auto parsed = core::json::Value::parse(serialized);
    assert(parsed.isObject());
    assert(parsed["name"].asString() == "KMS-Server");
    assert(parsed["port"].asInt() == 8443);
    assert(parsed["ssl"].asBool() == true);
    assert(parsed["features"].isArray());
    assert(parsed["features"].asArray().size() == 3);
    assert(parsed["features"][0].asString() == "monitoring");

    std::cout << "[PASS] testJsonSerializer" << std::endl;
}

void testCryptoUtils() {
    // Test SHA-256 known vector: sha256("") = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
    std::string emptyHash = core::security::CryptoUtils::sha256("");
    assert(emptyHash == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    // Test Argon2id password hashing and verification
    std::string password = "SecretLabPassword2026!";
    std::string hash = core::security::CryptoUtils::hashPassword(password);
    assert(core::security::CryptoUtils::verifyPassword(password, hash));
    assert(!core::security::CryptoUtils::verifyPassword("WrongPassword", hash));

    // Test session token generation
    std::string token = core::security::CryptoUtils::generateSessionToken("user-123", "Faculty");
    assert(!token.empty());
    assert(token.length() == 64);

    std::cout << "[PASS] testCryptoUtils" << std::endl;
}

void testCommandsAndDiscovery() {
    // Test Command serialization
    core::commands::DeviceCommand cmd;
    cmd.commandId = core::Uuid::generateV4();
    cmd.targetDeviceId = "pc-001";
    cmd.requestingUserId = "faculty-01";
    cmd.type = core::commands::CommandType::LockDevice;
    core::json::Value payload(core::json::Object{});
    payload["message"] = "Exam in progress";
    cmd.payload = payload;

    auto cmdJson = cmd.toJson();
    assert(cmdJson["type"].asString() == "LOCK_DEVICE");
    assert(cmdJson["targetDeviceId"].asString() == "pc-001");

    // Test Discovery Packet
    core::discovery::DiscoveryBroadcastPayload disc;
    disc.serverHostname = "kms-server.local";
    disc.ipAddress = "192.168.10.10";
    disc.httpPort = 8080;
    disc.httpsPort = 8443;
    disc.wssPort = 8444;

    std::string discStr = disc.serialize();
    auto discParsed = core::discovery::DiscoveryBroadcastPayload::deserialize(discStr);
    assert(discParsed.serverHostname == "kms-server.local");
    assert(discParsed.ipAddress == "192.168.10.10");
    assert(discParsed.httpsPort == 8443);

    std::cout << "[PASS] testCommandsAndDiscovery" << std::endl;
}

void testDatabasePersistence() {
    std::string testDbPath = "data/test_persistence_db.json";
    std::filesystem::remove(testDbPath);

    db::DatabaseConfig cfg;
    cfg.filePath = testDbPath;
    db::DatabaseManager dbManager(cfg);

    auto initRes = dbManager.initialize(testDbPath);
    assert(initRes.isOk());

    // 1. Verify default admin seeded
    auto adminOpt = dbManager.getUserByEmail("admin@karunya.edu");
    assert(adminOpt.has_value());
    assert(adminOpt->role == core::UserRole::Admin);

    // 2. Save Faculty & Student
    core::UserRecord fac;
    fac.userId = "fac-001";
    fac.email = "dr.smith@karunya.edu";
    fac.fullName = "Dr. John Smith";
    fac.role = core::UserRole::Faculty;
    fac.courseCoordinator = "Advanced AI Lab";
    fac.department = "CSE";
    fac.passwordHash = core::security::CryptoUtils::hashPassword("smith123");
    auto facRes = dbManager.saveUser(fac);
    assert(facRes.isOk());

    core::UserRecord stu;
    stu.userId = "stu-001";
    stu.email = "ur19cs001@karunya.edu";
    stu.registrationNumber = "URK19CS001";
    stu.fullName = "Alice Student";
    stu.role = core::UserRole::Student;
    stu.department = "CSE";
    stu.passwordHash = core::security::CryptoUtils::hashPassword("alice123");
    auto stuRes = dbManager.saveUser(stu);
    assert(stuRes.isOk());

    // 3. Save Academic Class
    core::ClassRecord cls;
    cls.classId = "class-101";
    cls.courseCode = "CS3021";
    cls.courseName = "Deep Learning Systems";
    cls.section = "Section B";
    cls.assignedFacultyEmail = "dr.smith@karunya.edu";
    cls.enrolledStudentIds = {"ur19cs001@karunya.edu"};
    auto clsRes = dbManager.saveClass(cls);
    assert(clsRes.isOk());

    // 4. Save Device
    core::DeviceInfo dev;
    dev.deviceId = "dev-node-01";
    dev.hostname = "LAB-STATION-01";
    dev.currentIpAddress = "192.168.10.55";
    dev.status = core::DeviceStatus::Approved;
    dev.assignedSeat = "URK19CS001";
    auto devRes = dbManager.saveDevice(dev);
    assert(devRes.isOk());

    // 5. Save Audit Event
    core::AuditEvent evt;
    evt.eventId = "evt-001";
    evt.actorId = "dr.smith@karunya.edu";
    evt.actorRole = core::UserRole::Faculty;
    evt.action = "START_LAB_SESSION";
    evt.outcome = "SUCCESS";
    evt.targetDeviceId = "dev-node-01";
    dbManager.saveAuditEvent(evt);

    // 6. Verify file exists on disk
    assert(std::filesystem::exists(testDbPath));

    // 7. Simulate server restart: Read into a fresh new DatabaseManager instance
    db::DatabaseConfig cfgReload;
    cfgReload.filePath = testDbPath;
    db::DatabaseManager dbManagerReloaded(cfgReload);
    auto reloadRes = dbManagerReloaded.loadFromDisk();
    assert(reloadRes.isOk());

    // 8. Assert all entities restored with full fidelity
    auto reloadedFac = dbManagerReloaded.getUserByEmail("dr.smith@karunya.edu");
    assert(reloadedFac.has_value());
    assert(reloadedFac->fullName == "Dr. John Smith");
    assert(reloadedFac->courseCoordinator == "Advanced AI Lab");
    assert(core::security::CryptoUtils::verifyPassword("smith123", reloadedFac->passwordHash));

    auto reloadedStu = dbManagerReloaded.getUserByRegistrationNumber("URK19CS001");
    assert(reloadedStu.has_value());
    assert(reloadedStu->email == "ur19cs001@karunya.edu");

    auto reloadedCls = dbManagerReloaded.getClassById("class-101");
    assert(reloadedCls.has_value());
    assert(reloadedCls->courseName == "Deep Learning Systems");
    assert(reloadedCls->enrolledStudentIds.size() == 1);
    assert(reloadedCls->enrolledStudentIds[0] == "ur19cs001@karunya.edu");

    auto reloadedDev = dbManagerReloaded.getDeviceById("dev-node-01");
    assert(reloadedDev.has_value());
    assert(reloadedDev->hostname == "LAB-STATION-01");
    assert(reloadedDev->currentIpAddress == "192.168.10.55");
    assert(reloadedDev->status == core::DeviceStatus::Approved);

    auto recentAudits = dbManagerReloaded.getRecentAuditEvents(10);
    assert(!recentAudits.empty());
    assert(recentAudits[0].action == "START_LAB_SESSION");

    // Clean up test file
    std::filesystem::remove(testDbPath);

    std::cout << "[PASS] testDatabasePersistence (100% disk persistence verified)" << std::endl;
}

void testCaseInsensitiveStringEquals() {
    assert(core::iequals("Karunya", "karunya"));
    assert(core::iequals("ADMIN@KARUNYA.EDU", "admin@karunya.edu"));
    assert(!core::iequals("Student1", "Student2"));
    assert(core::iequals("", ""));
    std::cout << "[PASS] testCaseInsensitiveStringEquals" << std::endl;
}

void runAllTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS Core Unit Tests (Phase 0)..." << std::endl;
    std::cout << "========================================" << std::endl;
    testResultMonad();
    testUuidGeneration();
    testPolicyModelDefaults();
    testDeviceModel();
    testJsonSerializer();
    testCryptoUtils();
    testCommandsAndDiscovery();
    testDatabasePersistence();
    testCaseInsensitiveStringEquals();
    std::cout << "========================================" << std::endl;
    std::cout << "All KMS Phase 0 Unit Tests Passed! (9/9)" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests
