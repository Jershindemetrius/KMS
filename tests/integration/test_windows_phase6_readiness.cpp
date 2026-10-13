#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "database/src/PostgresClient.hpp"
#include "database/src/DatabaseManager.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "platform/interface/ICredentialStore.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include "core/serialization/JsonSerializer.hpp"

#include <iostream>
#include <chrono>
#include <thread>
#include <future>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <cassert>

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

namespace fs = std::filesystem;

static kms::db::DatabaseConfig getValidPostgresConfig() {
    kms::db::DatabaseConfig cfg;
    cfg.storageBackend = "postgres";
    cfg.host = "127.0.0.1";
    cfg.port = 5432;
    cfg.dbName = "kms_db";
    cfg.user = "postgres";
    cfg.password = "";
    if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) {
        cfg.password = envPass;
    } else {
        auto credStore = kms::platform::PlatformFactory::createCredentialStore();
        if (credStore) {
            auto secret = credStore->retrieveSecret("kms_db_password");
            if (secret.isOk()) cfg.password = secret.value();
        }
    }
    cfg.connectTimeoutSeconds = 5;
    cfg.sslMode = "prefer";
    return cfg;
}

static kms::db::PostgresConfig toPostgresConfig(const kms::db::DatabaseConfig& cfg) {
    kms::db::PostgresConfig p;
    p.host = cfg.host;
    p.port = cfg.port;
    p.dbName = cfg.dbName;
    p.user = cfg.user;
    p.password = cfg.password;
    p.connectTimeoutSeconds = cfg.connectTimeoutSeconds;
    p.sslMode = cfg.sslMode;
    return p;
}

// -----------------------------------------------------------------------------
// Test 1: PostgreSQL connection success and failure handling (sanitized logs, timeout)
// -----------------------------------------------------------------------------
static void test_01_postgres_connection_success_and_failure() {
    std::cout << "[RUN] test_01_postgres_connection_success_and_failure..." << std::endl;

    // 1. Valid connection
    auto cfg = getValidPostgresConfig();
    kms::db::PostgresClient client(toPostgresConfig(cfg));
    auto connectRes = client.connect();
    KMS_TEST_CHECK(connectRes.isOk(), ("PostgreSQL connection to live 16 instance failed: " + connectRes.error()).c_str());
    KMS_TEST_CHECK(client.isConnected(), "PostgresClient reports not connected despite ok result");
    KMS_TEST_CHECK(client.queryParams("SELECT 1;").ok, "PostgresClient query failed on live connection");

    // 2. Failure: Invalid password - must fail closed
    auto badPwdCfg = cfg;
    badPwdCfg.password = "DefinitelyWrongPassword123!";
    kms::db::PostgresClient badPwdClient(toPostgresConfig(badPwdCfg));
    auto badRes = badPwdClient.connect();
    KMS_TEST_CHECK(!badRes.isOk(), "Connection with invalid password unexpectedly succeeded");
    KMS_TEST_CHECK(!badPwdClient.isConnected(), "Client reports connected after auth failure");
    // Ensure error does not leak plaintext password
    KMS_TEST_CHECK(badRes.error().find("DefinitelyWrongPassword123!") == std::string::npos,
                   "Security violation: Connection error string leaked password!");

    // 3. Failure: Non-existent port with bounded timeout
    auto badHostCfg = cfg;
    badHostCfg.port = 5439; // Port without PostgreSQL listener
    badHostCfg.connectTimeoutSeconds = 1;
    auto start = std::chrono::steady_clock::now();
    kms::db::PostgresClient badHostClient(toPostgresConfig(badHostCfg));
    auto timeoutRes = badHostClient.connect();
    auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
    KMS_TEST_CHECK(!timeoutRes.isOk(), "Connection to closed port unexpectedly succeeded");
    KMS_TEST_CHECK(elapsed <= 4, "Connection timeout was not bounded (exceeded limit)");

    std::cout << "[PASS] test_01_postgres_connection_success_and_failure" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 2: Schema initialization and versioned migrations
// -----------------------------------------------------------------------------
static void test_02_schema_initialization_and_versioned_migrations() {
    std::cout << "[RUN] test_02_schema_initialization_and_versioned_migrations..." << std::endl;

    auto cfg = getValidPostgresConfig();
    kms::db::PostgresClient client(toPostgresConfig(cfg));
    auto connRes = client.connect();
    KMS_TEST_CHECK(connRes.isOk(), "Failed to connect for schema migration test");

    auto migRes = client.runMigrations();
    KMS_TEST_CHECK(migRes.isOk(), ("Migration failed: " + migRes.error()).c_str());

    // Verify version tracking
    uint64_t v = client.getDatabaseVersion();
    KMS_TEST_CHECK(v >= 1, "Database version is not >= 1 after running initial migration");

    // Verify idempotent re-run (should not fail on existing tables or schema_migrations)
    auto rerunRes = client.runMigrations();
    KMS_TEST_CHECK(rerunRes.isOk(), ("Idempotent re-run of migration failed: " + rerunRes.error()).c_str());

    // Verify required tables exist
    auto resTables = client.queryParams(
        "SELECT table_name FROM information_schema.tables WHERE table_schema = 'public';");
    std::vector<std::string> found;
    for (const auto& r : resTables.rows) {
        found.push_back(r.get("table_name"));
    }
    auto hasTable = [&](const std::string& name) {
        for (const auto& t : found) {
            if (t == name) return true;
        }
        return false;
    };
    KMS_TEST_CHECK(hasTable("users"), "Table 'users' missing from PostgreSQL schema");
    KMS_TEST_CHECK(hasTable("classes"), "Table 'classes' missing from PostgreSQL schema");
    KMS_TEST_CHECK(hasTable("devices"), "Table 'devices' missing from PostgreSQL schema");
    KMS_TEST_CHECK(hasTable("monitoring_sessions") || hasTable("sessions"), "Table 'monitoring_sessions' missing from PostgreSQL schema");
    KMS_TEST_CHECK(hasTable("audit_logs"), "Table 'audit_logs' missing from PostgreSQL schema");
    KMS_TEST_CHECK(hasTable("schema_migrations"), "Table 'schema_migrations' missing from PostgreSQL schema");

    std::cout << "[PASS] test_02_schema_initialization_and_versioned_migrations" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 3: CRUD operations for all authoritative entities
// -----------------------------------------------------------------------------
static void test_03_crud_operations_all_authoritative_entities() {
    std::cout << "[RUN] test_03_crud_operations_all_authoritative_entities..." << std::endl;

    auto cfg = getValidPostgresConfig();
    kms::db::PostgresClient client(toPostgresConfig(cfg));
    KMS_TEST_CHECK(client.connect().isOk(), "Failed to connect for CRUD test");

    // --- USERS CRUD ---
    core::UserRecord user;
    user.userId = "usr-crud-test-01";
    user.username = "crud_student";
    user.passwordHash = "hash123";
    user.fullName = "Test CRUD Student";
    user.email = "crud_student@karunya.edu";
    user.role = core::UserRole::Student;
    user.isActive = true;
    user.registrationNumber = "URK24CS001";
    user.department = "CSE";

    auto saveUserRes = client.saveUser(user);
    KMS_TEST_CHECK(saveUserRes.isOk(), ("saveUser failed: " + saveUserRes.error()).c_str());

    auto fetchedUserOpt = client.getUserById(user.userId);
    KMS_TEST_CHECK(fetchedUserOpt.has_value(), "getUserById returned empty");
    KMS_TEST_CHECK(fetchedUserOpt->username == "crud_student", "Fetched username mismatch");
    KMS_TEST_CHECK(fetchedUserOpt->role == core::UserRole::Student, "Fetched role mismatch");

    auto students = client.getUsersByRole(core::UserRole::Student);
    bool foundUserInRole = false;
    for (const auto& u : students) {
        if (u.userId == user.userId) { foundUserInRole = true; break; }
    }
    KMS_TEST_CHECK(foundUserInRole, "User not found in getUsersByRole");

    // Soft delete user
    auto delUserRes = client.deleteUser(user.userId);
    KMS_TEST_CHECK(delUserRes.isOk(), "deleteUser failed");
    KMS_TEST_CHECK(!client.getUserById(user.userId, false).has_value(), "Deleted user still returned without includeDeleted");
    auto deletedUserOpt = client.getUserById(user.userId, true);
    KMS_TEST_CHECK(deletedUserOpt.has_value() && deletedUserOpt->deleted, "Deleted user not flagged deleted with includeDeleted");

    // --- CLASSES CRUD ---
    core::ClassRecord cls;
    cls.classId = "cls-crud-test-01";
    cls.courseCode = "CS301";
    cls.courseName = "Database Systems";
    cls.section = "Section A";
    cls.labRoom = "Lab 3";
    cls.enrolledStudentIds = {user.userId, "std-extra-01"};

    auto saveClassRes = client.saveClass(cls);
    KMS_TEST_CHECK(saveClassRes.isOk(), ("saveClass failed: " + saveClassRes.error()).c_str());

    auto fetchedClsOpt = client.getClassById(cls.classId);
    KMS_TEST_CHECK(fetchedClsOpt.has_value(), "getClassById returned empty");
    KMS_TEST_CHECK(fetchedClsOpt->courseName == "Database Systems", "Course name mismatch");
    KMS_TEST_CHECK(fetchedClsOpt->enrolledStudentIds.size() == 2, "Enrolled students count mismatch");

    // Update class
    cls.courseName = "Advanced Database Systems";
    KMS_TEST_CHECK(client.saveClass(cls).isOk(), "Update class failed");
    auto updatedClsOpt = client.getClassById(cls.classId);
    KMS_TEST_CHECK(updatedClsOpt.has_value() && updatedClsOpt->courseName == "Advanced Database Systems", "Updated course name mismatch");

    // --- DEVICES CRUD ---
    core::DeviceInfo dev;
    dev.deviceId = "dev-crud-test-01";
    dev.deviceUuid = "uuid-crud-test-01";
    dev.hostname = "LAB3-PC-15";
    dev.macAddress = "00:11:22:33:44:55";
    dev.macAddresses = {dev.macAddress};
    dev.currentIpAddress = "192.168.1.115";
    dev.osType = core::OperatingSystemType::Windows;
    dev.platform = "Windows 11 Enterprise";
    dev.status = core::DeviceStatus::Approved;
    dev.assignedLab = "Lab 3";
    dev.assignedSeat = "Seat 15";
    dev.assignedUserId = user.userId;
    dev.authToken = "crud-token-secret-999";

    auto saveDevRes = client.saveDevice(dev);
    KMS_TEST_CHECK(saveDevRes.isOk(), ("saveDevice failed: " + saveDevRes.error()).c_str());

    auto fetchedDevOpt = client.getDeviceById(dev.deviceId);
    KMS_TEST_CHECK(fetchedDevOpt.has_value(), "getDeviceById returned empty");
    KMS_TEST_CHECK(fetchedDevOpt->hostname == "LAB3-PC-15", "Device hostname mismatch");
    KMS_TEST_CHECK(fetchedDevOpt->status == core::DeviceStatus::Approved, "Device status mismatch");

    auto fetchedDevByUuid = client.getDeviceByUuid(dev.deviceUuid);
    KMS_TEST_CHECK(fetchedDevByUuid.has_value(), "getDeviceByUuid returned empty");
    KMS_TEST_CHECK(fetchedDevByUuid->deviceId == dev.deviceId, "Device UUID lookup returned wrong device");

    // --- SESSIONS CRUD ---
    core::UserRecord facUser;
    facUser.userId = "fac-001";
    facUser.username = "faculty_prof";
    facUser.email = "faculty_prof@karunya.edu";
    facUser.role = core::UserRole::Faculty;
    facUser.fullName = "Dr. Professor Faculty";
    KMS_TEST_CHECK(client.saveUser(facUser).isOk(), "Failed to save faculty user for session");

    core::MonitoringSession sess;
    sess.sessionId = "sess-crud-test-01";
    sess.sessionTitle = "Lab Session CS301";
    sess.classId = cls.classId;
    sess.facultyId = "fac-001";
    sess.status = core::SessionStatus::Active;
    sess.policy.screenMonitoringEnabled = true;
    sess.policy.screenMonitoringFps = 15;
    sess.policy.remoteControl = core::PolicyPermission::Allow;
    sess.policy.clipboardAccess = core::PolicyPermission::Deny;
    sess.policy.screenLock = core::PolicyPermission::Deny;

    core::SessionParticipant p;
    p.studentId = user.userId;
    p.deviceId = dev.deviceId;
    p.ipAddress = dev.currentIpAddress;
    p.isConnected = true;
    sess.participants.push_back(p);

    auto saveSessRes = client.saveSession(sess);
    KMS_TEST_CHECK(saveSessRes.isOk(), ("saveSession failed: " + saveSessRes.error()).c_str());

    auto fetchedSessOpt = client.getSessionById(sess.sessionId);
    KMS_TEST_CHECK(fetchedSessOpt.has_value(), "getSessionById returned empty");
    KMS_TEST_CHECK(fetchedSessOpt->sessionTitle == "Lab Session CS301", "Session title mismatch");
    KMS_TEST_CHECK(fetchedSessOpt->policy.screenMonitoringFps == 15, "Session policy fps mismatch");
    KMS_TEST_CHECK(fetchedSessOpt->policy.remoteControl == core::PolicyPermission::Allow, "Session remoteControl mismatch");
    KMS_TEST_CHECK(fetchedSessOpt->participants.size() == 1, "Session participants count mismatch");

    // --- AUDIT LOGS CRUD ---
    core::AuditEvent audit;
    audit.eventId = "aud-crud-test-01";
    audit.actorId = "fac-001";
    audit.actorRole = core::UserRole::Faculty;
    audit.targetDeviceId = dev.deviceId;
    audit.action = "START_SESSION";
    audit.outcome = "SUCCESS";
    audit.detailsJson = "{\"classId\":\"cls-crud-test-01\"}";
    audit.ipAddress = "192.168.1.50";

    client.saveAuditEvent(audit);

    auto recentLogs = client.getRecentAuditEvents(20);
    bool foundAudit = false;
    for (const auto& a : recentLogs) {
        if (a.eventId == audit.eventId) { foundAudit = true; break; }
    }
    KMS_TEST_CHECK(foundAudit, "Audit event not found in recent logs");

    std::cout << "[PASS] test_03_crud_operations_all_authoritative_entities" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 4: Transaction rollback after failed updates
// -----------------------------------------------------------------------------
static void test_04_transaction_rollback_after_failed_updates() {
    std::cout << "[RUN] test_04_transaction_rollback_after_failed_updates..." << std::endl;

    auto cfg = getValidPostgresConfig();
    kms::db::PostgresClient client(toPostgresConfig(cfg));
    KMS_TEST_CHECK(client.connect().isOk(), "Failed to connect for transaction rollback test");

    core::UserRecord user;
    user.userId = "usr-tx-rollback-01";
    user.username = "tx_original_user";
    user.fullName = "Initial Unmodified Name";
    user.email = "tx_user@karunya.edu";
    user.role = core::UserRole::Student;
    KMS_TEST_CHECK(client.saveUser(user).isOk(), "Initial save user failed");

    // Begin Transaction
    KMS_TEST_CHECK(client.beginTransaction().isOk(), "Failed to begin transaction");

    // Execute update inside transaction
    auto updateRes = client.queryParams(
        "UPDATE users SET full_name = 'Modified In Uncommitted Tx' WHERE user_id = $1;", {user.userId});
    KMS_TEST_CHECK(updateRes.ok, "Update inside transaction failed");

    // Trigger Rollback
    KMS_TEST_CHECK(client.rollbackTransaction().isOk(), "Failed to rollback transaction");

    // Verify row was restored to original state
    auto userAfterRollback = client.getUserById(user.userId);
    KMS_TEST_CHECK(userAfterRollback.has_value(), "User missing after rollback");
    KMS_TEST_CHECK(userAfterRollback->fullName == "Initial Unmodified Name",
                   "Atomic rollback violation: Uncommitted update persisted after rollback!");

    // Test Commit Transaction
    KMS_TEST_CHECK(client.beginTransaction().isOk(), "Failed to begin second transaction");
    auto updateRes2 = client.queryParams(
        "UPDATE users SET full_name = 'Committed Modified Name' WHERE user_id = $1;", {user.userId});
    KMS_TEST_CHECK(updateRes2.ok, "Second update inside transaction failed");
    KMS_TEST_CHECK(client.commitTransaction().isOk(), "Failed to commit transaction");

    auto userAfterCommit = client.getUserById(user.userId);
    KMS_TEST_CHECK(userAfterCommit.has_value() && userAfterCommit->fullName == "Committed Modified Name",
                   "Commit failed to persist update");

    std::cout << "[PASS] test_04_transaction_rollback_after_failed_updates" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 5: Concurrent device registration and assignment updates
// -----------------------------------------------------------------------------
static void test_05_concurrent_device_registration_and_assignment_updates() {
    std::cout << "[RUN] test_05_concurrent_device_registration_and_assignment_updates..." << std::endl;

    auto cfg = getValidPostgresConfig();
    const int kThreads = 6;
    const int kDevicesPerThread = 10;
    std::vector<std::future<bool>> futures;

    // Pre-insert assigned users to satisfy foreign key referential integrity
    {
        kms::db::PostgresClient setupClient(toPostgresConfig(cfg));
        KMS_TEST_CHECK(setupClient.connect().isOk(), "Failed to connect setup client for test 5");
        for (int t = 0; t < kThreads; ++t) {
            core::UserRecord u;
            u.userId = "user-assigned-t" + std::to_string(t);
            u.username = "user_assigned_" + std::to_string(t);
            u.email = "assigned" + std::to_string(t) + "@karunya.edu";
            u.role = core::UserRole::Student;
            u.fullName = "Student Worker " + std::to_string(t);
            KMS_TEST_CHECK(setupClient.saveUser(u).isOk(), "Failed to save user for test 5");
        }
    }

    for (int t = 0; t < kThreads; ++t) {
        futures.push_back(std::async(std::launch::async, [t, cfg]() {
            kms::db::PostgresClient client(toPostgresConfig(cfg));
            if (!client.connect().isOk()) return false;

            for (int d = 0; d < kDevicesPerThread; ++d) {
                std::string devId = "dev-concur-t" + std::to_string(t) + "-d" + std::to_string(d);
                core::DeviceInfo dev;
                dev.deviceId = devId;
                dev.deviceUuid = "uuid-" + devId;
                dev.hostname = "CONCUR-PC-" + std::to_string(t) + "-" + std::to_string(d);
                dev.macAddress = "02:00:00:" + std::to_string(t) + ":" + std::to_string(d) + ":01";
                dev.status = core::DeviceStatus::Approved;
                dev.assignedLab = "Concurrent Lab";
                dev.assignedSeat = "Seat-" + std::to_string(d);

                if (!client.saveDevice(dev).isOk()) return false;

                // Update assignment in-place
                dev.assignedUserId = "user-assigned-t" + std::to_string(t);
                dev.status = core::DeviceStatus::InSession;
                if (!client.saveDevice(dev).isOk()) return false;
            }
            return true;
        }));
    }

    for (auto& f : futures) {
        KMS_TEST_CHECK(f.get(), "Concurrent device registration worker reported failure");
    }

    // Verify all devices exist
    kms::db::PostgresClient verifier(toPostgresConfig(cfg));
    KMS_TEST_CHECK(verifier.connect().isOk(), "Failed to connect verifier client");
    for (int t = 0; t < kThreads; ++t) {
        for (int d = 0; d < kDevicesPerThread; ++d) {
            std::string devId = "dev-concur-t" + std::to_string(t) + "-d" + std::to_string(d);
            auto opt = verifier.getDeviceById(devId);
            KMS_TEST_CHECK(opt.has_value(), ("Missing concurrent device: " + devId).c_str());
            KMS_TEST_CHECK(opt->status == core::DeviceStatus::InSession, "Concurrent device state mismatch");
        }
    }

    std::cout << "[PASS] test_05_concurrent_device_registration_and_assignment_updates" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 6: Persistence across server restart (disconnect/reconnect)
// -----------------------------------------------------------------------------
static void test_06_persistence_across_restart() {
    std::cout << "[RUN] test_06_persistence_across_restart..." << std::endl;

    auto cfg = getValidPostgresConfig();

    std::string persistentDevId = "dev-restart-test-99";
    std::string persistentUuid = "uuid-restart-test-99-unique";

    // 1. First server session: write record via DatabaseManager
    {
        auto& db = kms::db::DatabaseManager::instance();
        db.disconnect();
        db.setDatabaseConfig(cfg);
        auto initRes = db.initialize();
        KMS_TEST_CHECK(initRes.isOk(), "Failed to initialize DatabaseManager with PostgreSQL");

        core::DeviceInfo dev;
        dev.deviceId = persistentDevId;
        dev.deviceUuid = persistentUuid;
        dev.hostname = "RESTART-SURVIVOR-PC";
        dev.macAddress = "EE:FF:11:22:33:44";
        dev.currentIpAddress = "192.168.1.99";
        dev.status = core::DeviceStatus::Approved;
        dev.assignedLab = "Lab Restart";
        dev.assignedSeat = "Seat 42";

        KMS_TEST_CHECK(db.saveDevice(dev).isOk(), "Failed to save device in first session");

        // Simulate complete server shutdown
        db.disconnect();
    }

    // 2. Second server session: restart server and verify record survived
    {
        auto& db = kms::db::DatabaseManager::instance();
        db.setDatabaseConfig(cfg);
        auto initRes = db.initialize();
        KMS_TEST_CHECK(initRes.isOk(), "Failed to re-initialize DatabaseManager with PostgreSQL");

        auto loadedDev = db.getDeviceById(persistentDevId);
        KMS_TEST_CHECK(loadedDev.has_value(), "Device lost after server restart!");
        KMS_TEST_CHECK(loadedDev->deviceUuid == persistentUuid, "Device UUID corrupted across restart");
        KMS_TEST_CHECK(loadedDev->hostname == "RESTART-SURVIVOR-PC", "Hostname corrupted across restart");
        KMS_TEST_CHECK(loadedDev->assignedLab == "Lab Restart", "Lab assignment lost across restart");
        KMS_TEST_CHECK(loadedDev->assignedSeat == "Seat 42", "Seat assignment lost across restart");

        db.disconnect();
    }

    std::cout << "[PASS] test_06_persistence_across_restart" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 7: JSON-to-PostgreSQL migration and data verification
// -----------------------------------------------------------------------------
static void test_07_json_to_postgres_migration_and_verification() {
    std::cout << "[RUN] test_07_json_to_postgres_migration_and_verification..." << std::endl;

    fs::path tempJsonPath = fs::temp_directory_path() / ("kms_mig_src_" + core::Uuid::generateV4() + ".json");

    // Generate test JSON source database
    core::json::Value root(core::json::Object{});
    root["dbVersion"] = static_cast<int64_t>(1);

    core::json::Value users(core::json::Array{});
    for (int i = 1; i <= 3; ++i) {
        core::json::Value u(core::json::Object{});
        u["userId"] = "mig-usr-" + std::to_string(i);
        u["username"] = "mig_user_" + std::to_string(i);
        u["passwordHash"] = "hash_mig_" + std::to_string(i);
        u["fullName"] = "Migrated User " + std::to_string(i);
        u["email"] = "mig" + std::to_string(i) + "@karunya.edu";
        u["role"] = (i == 1) ? "Admin" : ((i == 2) ? "Faculty" : "Student");
        u["isActive"] = true;
        users.push_back(u);
    }
    root["users"] = users;

    core::json::Value classes(core::json::Array{});
    core::json::Value c1(core::json::Object{});
    c1["classId"] = "mig-cls-01";
    c1["courseCode"] = "CS401";
    c1["courseName"] = "Cloud Architecture";
    classes.push_back(c1);
    root["classes"] = classes;

    core::json::Value devices(core::json::Array{});
    for (int i = 1; i <= 4; ++i) {
        core::json::Value d(core::json::Object{});
        d["deviceId"] = "mig-dev-" + std::to_string(i);
        d["deviceUuid"] = "uuid-mig-dev-" + std::to_string(i);
        d["hostname"] = "MIG-PC-" + std::to_string(i);
        d["macAddress"] = "AA:BB:CC:DD:EE:0" + std::to_string(i);
        d["osType"] = "Windows";
        d["status"] = "Approved";
        devices.push_back(d);
    }
    root["devices"] = devices;

    core::json::Value sessions(core::json::Array{});
    core::json::Value s1(core::json::Object{});
    s1["sessionId"] = "mig-sess-01";
    s1["sessionTitle"] = "Migrated Session 1";
    s1["classId"] = "mig-cls-01";
    s1["facultyId"] = "mig-usr-2";
    s1["status"] = "Active";
    sessions.push_back(s1);
    root["sessions"] = sessions;

    core::json::Value audits(core::json::Array{});
    core::json::Value a1(core::json::Object{});
    a1["eventId"] = "mig-aud-01";
    a1["actorId"] = "mig-usr-1";
    a1["actorRole"] = "Admin";
    a1["action"] = "MIGRATION_INIT";
    a1["outcome"] = "SUCCESS";
    audits.push_back(a1);
    root["auditEvents"] = audits;

    std::ofstream srcFile(tempJsonPath);
    srcFile << root.serialize();
    srcFile.close();

    // Perform migration using DatabaseManager
    auto cfg = getValidPostgresConfig();
    auto& db = kms::db::DatabaseManager::instance();
    db.disconnect();
    db.setDatabaseConfig(cfg);
    KMS_TEST_CHECK(db.initialize().isOk(), "Failed to init DB for migration");

    auto migRes = db.migrateJsonToPostgres(tempJsonPath.string());
    KMS_TEST_CHECK(migRes.isOk(), ("migrateJsonToPostgres failed: " + migRes.error()).c_str());

    auto stats = migRes.value();
    KMS_TEST_CHECK(stats.usersMigrated == 3, "Migrated users count mismatch");
    KMS_TEST_CHECK(stats.classesMigrated == 1, "Migrated classes count mismatch");
    KMS_TEST_CHECK(stats.devicesMigrated == 4, "Migrated devices count mismatch");
    KMS_TEST_CHECK(stats.sessionsMigrated == 1, "Migrated sessions count mismatch");
    KMS_TEST_CHECK(stats.auditLogsMigrated == 1, "Migrated audit logs count mismatch");

    // Verify source JSON file still exists and was not deleted/corrupted
    KMS_TEST_CHECK(fs::exists(tempJsonPath), "Migration deleted the original JSON source file!");

    // Verify backup copy was created
    KMS_TEST_CHECK(fs::exists(stats.backupPath), "Backup file was not created");

    // Verify records exist in PostgreSQL
    auto uOpt = db.getUserById("mig-usr-2");
    KMS_TEST_CHECK(uOpt.has_value() && uOpt->fullName == "Migrated User 2", "Migrated user verification failed");
    auto dOpt = db.getDeviceById("mig-dev-3");
    KMS_TEST_CHECK(dOpt.has_value() && dOpt->hostname == "MIG-PC-3", "Migrated device verification failed");

    // Clean up temp files
    std::error_code ec;
    fs::remove(tempJsonPath, ec);
    fs::remove(stats.backupPath, ec);

    std::cout << "[PASS] test_07_json_to_postgres_migration_and_verification" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 8: Duplicate migration idempotence
// -----------------------------------------------------------------------------
static void test_08_duplicate_migration_idempotence() {
    std::cout << "[RUN] test_08_duplicate_migration_idempotence..." << std::endl;

    fs::path tempJsonPath = fs::temp_directory_path() / ("kms_mig_idemp_" + core::Uuid::generateV4() + ".json");

    core::json::Value root(core::json::Object{});
    root["dbVersion"] = static_cast<int64_t>(1);

    core::json::Value users(core::json::Array{});
    core::json::Value u(core::json::Object{});
    u["userId"] = "idemp-usr-01";
    u["username"] = "idemp_user";
    u["fullName"] = "Idempotent User";
    u["email"] = "idemp@karunya.edu";
    u["role"] = "Faculty";
    users.push_back(u);
    root["users"] = users;

    std::ofstream srcFile(tempJsonPath);
    srcFile << root.serialize();
    srcFile.close();

    auto cfg = getValidPostgresConfig();
    auto& db = kms::db::DatabaseManager::instance();
    db.disconnect();
    db.setDatabaseConfig(cfg);
    KMS_TEST_CHECK(db.initialize().isOk(), "Failed to init DB for idempotence test");

    // First migration
    auto res1 = db.migrateJsonToPostgres(tempJsonPath.string());
    KMS_TEST_CHECK(res1.isOk(), "First migration run failed");

    // Second migration: MUST be idempotent without constraint violations
    auto res2 = db.migrateJsonToPostgres(tempJsonPath.string());
    KMS_TEST_CHECK(res2.isOk(), ("Second duplicate migration run failed: " + res2.error()).c_str());

    auto uOpt = db.getUserById("idemp-usr-01");
    KMS_TEST_CHECK(uOpt.has_value() && uOpt->fullName == "Idempotent User", "User corrupted after duplicate migration");

    std::error_code ec;
    fs::remove(tempJsonPath, ec);
    fs::remove(res1.value().backupPath, ec);
    fs::remove(res2.value().backupPath, ec);

    std::cout << "[PASS] test_08_duplicate_migration_idempotence" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 9: Database disconnection and recovery handling
// -----------------------------------------------------------------------------
static void test_09_database_disconnection_and_recovery() {
    std::cout << "[RUN] test_09_database_disconnection_and_recovery..." << std::endl;

    auto cfg = getValidPostgresConfig();
    kms::db::PostgresClient client(toPostgresConfig(cfg));
    KMS_TEST_CHECK(client.connect().isOk(), "Initial connect failed");
    KMS_TEST_CHECK(client.isConnected(), "Client not connected");

    // Explicit disconnect
    client.disconnect();
    KMS_TEST_CHECK(!client.isConnected(), "Client still reports connected after disconnect");
    KMS_TEST_CHECK(!client.queryParams("SELECT 1;").ok, "Query should fail when disconnected");

    // Reconnect and resume operations
    auto reconnRes = client.connect();
    KMS_TEST_CHECK(reconnRes.isOk(), "Reconnection failed");
    KMS_TEST_CHECK(client.isConnected(), "Client not connected after reconnect");

    auto res = client.queryParams("SELECT 1 AS num;");
    KMS_TEST_CHECK(res.ok && !res.rows.empty() && res.rows[0].get("num") == "1",
                   "Query failed after reconnection");

    std::cout << "[PASS] test_09_database_disconnection_and_recovery" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 10: Windows DPAPI credential protection and failure handling
// -----------------------------------------------------------------------------
static void test_10_dpapi_credential_protection_and_failure_handling() {
    std::cout << "[RUN] test_10_dpapi_credential_protection_and_failure_handling..." << std::endl;

    auto credStore = platform::PlatformFactory::createCredentialStore();
    KMS_TEST_CHECK(credStore != nullptr, "PlatformFactory failed to create credential store");

    std::string key = "test_agent_auth_secret_key";
    std::string rawSecret = "CONFIDENTIAL_AGENT_DEVICE_BEARER_TOKEN_2026_XYZ!@#";

    // 1. Store secret
    auto storeRes = credStore->storeSecret(key, rawSecret);
    KMS_TEST_CHECK(storeRes.isOk(), ("storeSecret failed: " + storeRes.error()).c_str());
    KMS_TEST_CHECK(credStore->hasSecret(key), "hasSecret returned false after store");

    // 2. Ciphertext verification: Inspect file on disk to guarantee raw secret is encrypted
    fs::path vaultDir = fs::path(core::PathManager::instance().getConfigDirectory()) / "vault";
    fs::path secretFile = vaultDir / (key + ".dpapi");
    KMS_TEST_CHECK(fs::exists(secretFile), "Secret file was not created on disk");

    std::ifstream secretIn(secretFile, std::ios::binary);
    std::string fileBytes((std::istreambuf_iterator<char>(secretIn)), std::istreambuf_iterator<char>());
    secretIn.close();

    KMS_TEST_CHECK(fileBytes.find(rawSecret) == std::string::npos,
                   "Security violation: DPAPI credential store wrote secret in plaintext to disk!");
    KMS_TEST_CHECK(fileBytes.size() > rawSecret.size(), "Ciphertext size is suspiciously small");

    // 3. Retrieve secret and verify exact roundtrip
    auto retRes = credStore->retrieveSecret(key);
    KMS_TEST_CHECK(retRes.isOk(), ("retrieveSecret failed: " + retRes.error()).c_str());
    KMS_TEST_CHECK(retRes.value() == rawSecret, "Decrypted secret mismatch");

    // 4. Missing secret handling
    auto missingRes = credStore->retrieveSecret("non_existent_secret_key_12345");
    KMS_TEST_CHECK(!missingRes.isOk(), "Retrieving non-existent secret unexpectedly succeeded");

    // 5. Corrupted ciphertext handling (tamper recovery)
    std::ofstream corruptOut(secretFile, std::ios::binary | std::ios::trunc);
    corruptOut << "GARBAGE_TAMPERED_CIPHERTEXT_BYTES_NOT_DPAPI_BLOB";
    corruptOut.close();

    auto corruptRes = credStore->retrieveSecret(key);
    KMS_TEST_CHECK(!corruptRes.isOk(), "Corrupted ciphertext unexpectedly succeeded in decryption");

    // 6. Delete secret
    auto delRes = credStore->deleteSecret(key);
    KMS_TEST_CHECK(delRes.isOk(), "deleteSecret failed");
    KMS_TEST_CHECK(!credStore->hasSecret(key), "hasSecret returned true after delete");
    KMS_TEST_CHECK(!fs::exists(secretFile), "Secret file still exists on disk after deletion");

    std::cout << "[PASS] test_10_dpapi_credential_protection_and_failure_handling" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 11: Production TLS validation and plaintext fallback restrictions
// -----------------------------------------------------------------------------
static void test_11_tls_cert_validation_and_production_fallback() {
    std::cout << "[RUN] test_11_tls_cert_validation_and_production_fallback..." << std::endl;

    // 1. Production config validation: missing certs must fail closed
    server::config::ServerConfig cfg;
    cfg.network.enableTls = true;
    cfg.network.tlsCertPath = "C:/NonExistent/Production/Cert.crt";
    cfg.network.tlsKeyPath = "C:/NonExistent/Production/Key.key";

    auto valRes = cfg.validate(true);
    KMS_TEST_CHECK(!valRes.isOk(), "ServerConfig with non-existent TLS files unexpectedly passed production validation");

    // 2. Plaintext production fallback forbidden
    cfg.network.enableTls = false;
    auto plainProdRes = cfg.validate(true);
    KMS_TEST_CHECK(!plainProdRes.isOk(), "Security violation: Production mode permitted disabling TLS!");

    // 3. PostgreSQL TLS mode configuration
    cfg.network.enableTls = true;
    fs::path dummyCert = fs::temp_directory_path() / "test_dummy.crt";
    fs::path dummyKey = fs::temp_directory_path() / "test_dummy.key";
    {
        std::ofstream c(dummyCert); c << "CERT";
        std::ofstream k(dummyKey); k << "KEY";
    }
    cfg.network.tlsCertPath = dummyCert.string();
    cfg.network.tlsKeyPath = dummyKey.string();

    cfg.database.storageBackend = "postgres";
    cfg.database.sslMode = "disable";

    auto insecureDbRes = cfg.validate(true);
    KMS_TEST_CHECK(!insecureDbRes.isOk(), "Security violation: Production mode permitted dbSslMode=disable!");

    std::error_code ec;
    fs::remove(dummyCert, ec);
    fs::remove(dummyKey, ec);

    std::cout << "[PASS] test_11_tls_cert_validation_and_production_fallback" << std::endl;
}

// -----------------------------------------------------------------------------
// Test 12: Clean server shutdown with active background workers
// -----------------------------------------------------------------------------
static void test_12_clean_shutdown_with_active_requests_and_background_workers() {
    std::cout << "[RUN] test_12_clean_shutdown_with_active_requests_and_background_workers..." << std::endl;

    auto dbCfg = getValidPostgresConfig();
    auto& db = kms::db::DatabaseManager::instance();
    db.disconnect();
    db.setDatabaseConfig(dbCfg);
    KMS_TEST_CHECK(db.initialize().isOk(), "Failed to init DB for shutdown test");

    auto& registry = server::services::DeviceRegistryService::instance();
    registry.startPeriodicSweep(std::chrono::seconds(1));

    // Register active devices
    for (int i = 0; i < 5; ++i) {
        core::DeviceInfo dev;
        dev.deviceId = "shutdown-dev-" + std::to_string(i);
        dev.hostname = "SHUTDOWN-PC-" + std::to_string(i);
        dev.macAddress = "00:55:44:33:22:0" + std::to_string(i);
        dev.status = core::DeviceStatus::Online;
        (void)registry.registerOrUpdateDevice(dev);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    // Gracefully stop background sweeper
    registry.stopPeriodicSweep();

    // Disconnect database
    db.disconnect();
    KMS_TEST_CHECK(!db.isConnected(), "Database still reports connected after shutdown");

    std::cout << "[PASS] test_12_clean_shutdown_with_active_requests_and_background_workers" << std::endl;
}

// -----------------------------------------------------------------------------
// Master Runner for Phase 6
// -----------------------------------------------------------------------------
void runWindowsPhase6ReadinessTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS PHASE 6 — POSTGRESQL RUNTIME INTEGRATION & DEPLOYMENT READINESS SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_01_postgres_connection_success_and_failure();
    test_02_schema_initialization_and_versioned_migrations();
    test_03_crud_operations_all_authoritative_entities();
    test_04_transaction_rollback_after_failed_updates();
    test_05_concurrent_device_registration_and_assignment_updates();
    test_06_persistence_across_restart();
    test_07_json_to_postgres_migration_and_verification();
    test_08_duplicate_migration_idempotence();
    test_09_database_disconnection_and_recovery();
    test_10_dpapi_credential_protection_and_failure_handling();
    test_11_tls_cert_validation_and_production_fallback();
    test_12_clean_shutdown_with_active_requests_and_background_workers();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 12 WINDOWS PHASE 6 READINESS TESTS PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
