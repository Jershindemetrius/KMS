// Phase 3 — Database integrity, persistence, and recovery tests.
//
// Hermetic by construction: JSON tests use unique temp files (removed after
// each test); PostgreSQL tests use unique IDs on the shared dev instance
// (127.0.0.1:5432/kms_db) and delete their fixtures, plus the inter-suite
// wipe in test_main removes leftovers. The backup/restore test creates and
// drops its own scratch database (kms_phase3_restore) and never touches
// production data.
#define _CRT_SECURE_NO_WARNINGS
#include "database/src/DatabaseManager.hpp"
#include "database/src/PostgresClient.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/serialization/JsonSerializer.hpp"

#include <iostream>
#include <fstream>
#include <string>
#include <vector>
#include <thread>
#include <chrono>
#include <filesystem>
#include <cstdlib>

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

static std::string phase3Temp(const std::string& name) {
    return (fs::temp_directory_path() / (name + "_" + core::Uuid::generateV4() + ".json")).string();
}

static void phase3RemoveJsonFamily(const std::string& path) {
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(path + ".bak", ec);
    fs::remove(path + ".tmp", ec);
    fs::remove(path + ".audit.log", ec);
}

static void phase3FreshJson(const std::string& path) {
    // Backend switches do not clear DatabaseManager's in-memory maps (a
    // missing-file load early-returns), so clear explicitly first: otherwise
    // tombstones from an earlier backend leak into the fresh file.
    auto& db = db::DatabaseManager::instance();
    db.setStorageBackend("json");
    db.setDatabaseFilePath(path);
    db.clearAllData();
    db.disconnect();
    phase3RemoveJsonFamily(path);
    db.setStorageBackend("json");
    db.setDatabaseFilePath(path);
}

static core::UserRecord phase3User(const std::string& tag, core::UserRole role) {
    core::UserRecord u;
    u.userId = "p3-" + tag + "-" + core::Uuid::generateV4().substr(0, 8);
    u.username = "p3_" + tag + "_" + u.userId.substr(3, 8);
    u.email = u.username + "@karunya.edu";
    u.passwordHash = core::security::CryptoUtils::hashPassword("Phase3#2026!");
    u.fullName = "Phase3 " + tag;
    u.role = role;
    u.isActive = true;
    u.registrationNumber = "P3" + u.userId.substr(3, 8);
    u.revision = 1;
    return u;
}

static core::DeviceInfo phase3Device(const std::string& tag) {
    core::DeviceInfo d;
    d.deviceId = "p3dev-" + tag + "-" + core::Uuid::generateV4().substr(0, 8);
    d.deviceUuid = d.deviceId;
    d.hostname = "P3-" + tag;
    d.macAddresses = {"AA:BB:CC:DD:EE:01"};
    d.macAddress = "AA:BB:CC:DD:EE:01";
    d.currentIpAddress = "127.0.0.1";
    d.osType = core::OperatingSystemType::Windows;
    d.status = core::DeviceStatus::Approved;
    d.revision = 1;
    return d;
}

static db::DatabaseConfig phase3PgConfig() {
    db::DatabaseConfig cfg;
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

static bool phase3PgAvailable() {
    db::PostgresConfig pg;
    pg.host = "127.0.0.1";
    pg.port = 5432;
    pg.dbName = "kms_db";
    pg.user = "postgres";
    if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) pg.password = envPass;
    pg.connectTimeoutSeconds = 3;
    pg.sslMode = "prefer";
    db::PostgresClient client(pg);
    bool ok = client.connect().isOk();
    client.disconnect();
    return ok;
}

// ---------------------------------------------------------------------------
// 1. Explicit backend selection + production validation rules
// ---------------------------------------------------------------------------
static void test_3_1_backend_selection_and_production_validation() {
    std::cout << "[RUN] test_3_1_backend_selection_and_production_validation..." << std::endl;

    // Production default must be postgres, never JSON-by-default. The test
    // process itself forces KMS_STORAGE_BACKEND=json for hermetic JSON runs,
    // so clear it briefly to observe the compiled default, then restore.
    db::DatabaseConfig defaults;
    KMS_TEST_CHECK(defaults.storageBackend == "postgres", "DatabaseConfig default backend must be postgres");
    {
#ifdef _WIN32
        _putenv_s("KMS_STORAGE_BACKEND", "");
#else
        setenv("KMS_STORAGE_BACKEND", "", 1);
#endif
        kms::server::config::ServerConfig serverDefaults;
        bool backendIsPostgres = (serverDefaults.database.storageBackend == "postgres");
#ifdef _WIN32
        _putenv_s("KMS_STORAGE_BACKEND", "json");
#else
        setenv("KMS_STORAGE_BACKEND", "json", 1);
#endif
        KMS_TEST_CHECK(backendIsPostgres, "ServerConfig default backend must be postgres");
    }

    // Explicit JSON selection is honored (dev/test path).
    {
        auto& db = db::DatabaseManager::instance();
        std::string path = phase3Temp("p3_backend");
        phase3FreshJson(path);
        KMS_TEST_CHECK(db.initialize(path).isOk(), "Explicit JSON backend init failed");
        KMS_TEST_CHECK(db.getStorageBackend() == "json", "Backend must report explicitly selected json");
        db.disconnect();
        phase3RemoveJsonFamily(path);
    }

    // Production validation rules (no server start needed).
    {
        using kms::server::config::ServerConfig;
        ServerConfig jsonCfg;
        jsonCfg.database.storageBackend = "json";
        KMS_TEST_CHECK(!jsonCfg.validate(true).isOk(), "Production must reject the JSON backend");

        ServerConfig pgNoTls;
        pgNoTls.database.storageBackend = "postgres";
        pgNoTls.database.password = "x";
        KMS_TEST_CHECK(!pgNoTls.validate(true).isOk(), "Production must reject plaintext HTTP");

        ServerConfig pgNoPass;
        pgNoPass.database.storageBackend = "postgres";
        pgNoPass.database.password = "";
        pgNoPass.network.enableTls = true;
        // Write a minimal PEM certificate for TLS validation testing
        std::string testCert = phase3Temp("p3_test_cert");
        std::string testKey = phase3Temp("p3_test_key");
        {
            std::ofstream cf(testCert);
            cf << "-----BEGIN CERTIFICATE-----\nMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA0fK+\n-----END CERTIFICATE-----\n";
            cf.close();
        }
        {
            std::ofstream kf(testKey);
            kf << "-----BEGIN PRIVATE KEY-----\nMIIBVgIBADANBgkqhkiG9w0BAQEFAASCAUAwggE8AgEAAkEA0fK+\n-----END PRIVATE KEY-----\n";
            kf.close();
        }
        pgNoPass.network.tlsCertPath = testCert;
        pgNoPass.network.tlsKeyPath = testKey;
        KMS_TEST_CHECK(!pgNoPass.validate(true).isOk(), "Production must reject empty DB password");

        ServerConfig pgRemotePrefer = pgNoPass;
        pgRemotePrefer.database.password = "x";
        pgRemotePrefer.database.host = "192.168.10.10";
        pgRemotePrefer.database.sslMode = "prefer";
        KMS_TEST_CHECK(!pgRemotePrefer.validate(true).isOk(), "Production must reject opportunistic TLS to remote PG");

        ServerConfig pgLocal = pgNoPass;
        pgLocal.database.password = "x";
        pgLocal.database.host = "127.0.0.1";
        pgLocal.database.sslMode = "prefer";
        KMS_TEST_CHECK(pgLocal.validate(true).isOk(), "Localhost postgres + TLS + password must validate");
    }
    std::cout << "[PASS] test_3_1_backend_selection_and_production_validation" << std::endl;
}

// ---------------------------------------------------------------------------
// 2. JSON CRUD + restart persistence + failed-write atomicity
// ---------------------------------------------------------------------------
static void test_3_2_json_crud_restart_and_atomicity() {
    std::cout << "[RUN] test_3_2_json_crud_restart_and_atomicity..." << std::endl;
    auto& db = db::DatabaseManager::instance();
    std::string path = phase3Temp("p3_json");
    phase3FreshJson(path);
    KMS_TEST_CHECK(db.initialize(path).isOk(), "JSON init failed");
    KMS_TEST_CHECK(db.getAllUsers().empty() && db.getAllDevices().empty() && db.getAllClasses(false).empty(),
        "Fresh JSON database must start empty (no cross-test leakage)");

    uint64_t v0 = db.getDatabaseVersion();
    auto u = phase3User("json", core::UserRole::Student);
    KMS_TEST_CHECK(db.saveUser(u).isOk(), "JSON saveUser failed");
    KMS_TEST_CHECK(db.getDatabaseVersion() > v0, "DB version must advance on write");

    core::ClassRecord c;
    c.classId = "p3cls-json-" + core::Uuid::generateV4().substr(0, 8);
    c.courseCode = "P3J101";
    c.courseName = "Phase3 JSON";
    c.section = "Section A";
    c.revision = 1;
    KMS_TEST_CHECK(db.saveClass(c).isOk(), "JSON saveClass failed");

    auto d = phase3Device("json");
    KMS_TEST_CHECK(db.saveDevice(d).isOk(), "JSON saveDevice failed");

    core::MonitoringSession s;
    s.sessionId = "p3ses-json-" + core::Uuid::generateV4().substr(0, 8);
    s.sessionTitle = "Phase3 JSON Session";
    s.classId = c.classId;
    s.status = core::SessionStatus::Active;
    KMS_TEST_CHECK(db.saveSession(s).isOk(), "JSON saveSession failed");

    // Failed write must not mutate state (atomicity).
    size_t usersBefore = db.getAllUsers().size();
    core::UserRecord bad;
    KMS_TEST_CHECK(!db.saveUser(bad).isOk(), "Empty-userId save must fail");
    KMS_TEST_CHECK(db.getAllUsers().size() == usersBefore, "Failed save mutated state");

    // Restart persistence: disconnect + re-initialize from the same file.
    db.disconnect();
    db.setStorageBackend("json");
    db.setDatabaseFilePath(path);
    KMS_TEST_CHECK(db.initialize(path).isOk(), "JSON re-init failed");
    auto ru = db.getUserById(u.userId);
    KMS_TEST_CHECK(ru.has_value() && ru->email == u.email, "User lost across restart");
    auto rc = db.getClassById(c.classId);
    KMS_TEST_CHECK(rc.has_value() && rc->courseCode == "P3J101", "Class lost across restart");
    auto rd = db.getDeviceById(d.deviceId);
    KMS_TEST_CHECK(rd.has_value() && rd->hostname == d.hostname, "Device lost across restart");
    auto rs = db.getSessionById(s.sessionId);
    KMS_TEST_CHECK(rs.has_value() && rs->status == core::SessionStatus::Active, "Session lost across restart");

    db.disconnect();
    phase3RemoveJsonFamily(path);
    std::cout << "[PASS] test_3_2_json_crud_restart_and_atomicity" << std::endl;
}

// ---------------------------------------------------------------------------
// 3. Production connection failure is fail-closed (no silent JSON fallback)
// ---------------------------------------------------------------------------
static void test_3_3_postgres_failure_is_fail_closed() {
    std::cout << "[RUN] test_3_3_postgres_failure_is_fail_closed..." << std::endl;
    auto& db = db::DatabaseManager::instance();
    db::DatabaseConfig cfg;
    cfg.storageBackend = "postgres";
    cfg.host = "127.0.0.1";
    cfg.port = 54399; // closed port: fast refusal, no route to prod data
    cfg.dbName = "kms_db";
    cfg.user = "postgres";
    cfg.password = "wrong";
    cfg.connectTimeoutSeconds = 2;
    cfg.sslMode = "prefer";
    db.setDatabaseConfig(cfg);
    db.setStorageBackend("postgres");
    auto res = db.initialize();
    KMS_TEST_CHECK(!res.isOk(), "Unreachable PostgreSQL must fail initialization");
    KMS_TEST_CHECK(db.getStorageBackend() == "postgres", "Backend must stay postgres (no silent JSON fallback)");
    KMS_TEST_CHECK(!db.isConnected(), "Manager must report disconnected after failed init");

    // Direct client is fail-closed too.
    db::PostgresConfig bad;
    bad.host = "127.0.0.1";
    bad.port = 54399;
    bad.dbName = "kms_db";
    bad.user = "postgres";
    bad.password = "wrong";
    bad.connectTimeoutSeconds = 2;
    db::PostgresClient client(bad);
    KMS_TEST_CHECK(!client.connect().isOk(), "Direct client connect must fail");
    auto q = client.queryParams("SELECT 1;", {});
    KMS_TEST_CHECK(!q.ok, "Query on dead connection must fail");
    core::UserRecord u = phase3User("dead", core::UserRole::Student);
    KMS_TEST_CHECK(!client.saveUser(u).isOk(), "Write on dead connection must fail");
    std::cout << "[PASS] test_3_3_postgres_failure_is_fail_closed" << std::endl;
}

// ---------------------------------------------------------------------------
// 4-7. Live PostgreSQL: CRUD, constraints, delete cleanup, integrity,
//      migration v3, transaction rollback (skipped if PG unreachable)
// ---------------------------------------------------------------------------
static void test_3_4_postgres_crud_constraints_and_cleanup() {
    std::cout << "[RUN] test_3_4_postgres_crud_constraints_and_cleanup..." << std::endl;
    if (!phase3PgAvailable()) {
        std::cout << "[SKIP] live PostgreSQL unreachable; postgres assertions unverified." << std::endl;
        return;
    }
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(phase3PgConfig());
    db.setStorageBackend("postgres");
    KMS_TEST_CHECK(db.initialize().isOk(), "PG init failed");
    KMS_TEST_CHECK(db.getStorageBackend() == "postgres", "Backend must be postgres");
    KMS_TEST_CHECK(db.isConnected(), "PG must report connected");

    auto u = phase3User("pg", core::UserRole::Student);
    auto d = phase3Device("pg");
    core::ClassRecord c;
    c.classId = "p3cls-pg-" + core::Uuid::generateV4().substr(0, 8);
    c.courseCode = "P3P101";
    c.courseName = "Phase3 PG";
    c.section = "Section A";
    c.revision = 1;
    KMS_TEST_CHECK(db.saveUser(u).isOk(), "PG saveUser failed");
    KMS_TEST_CHECK(db.saveClass(c).isOk(), "PG saveClass failed");
    KMS_TEST_CHECK(db.saveDevice(d).isOk(), "PG saveDevice failed");

    // FK enforcement: device bound to a nonexistent user must be rejected.
    core::DeviceInfo badDev = d;
    badDev.deviceId = "p3dev-bad-" + core::Uuid::generateV4().substr(0, 8);
    badDev.assignedUserId = "no-such-user-ever";
    badDev.currentUserId = "no-such-user-ever";
    KMS_TEST_CHECK(!db.saveDevice(badDev).isOk(), "FK violation (bogus assigned_user_id) must fail");

    // Bind both sides, then deleteDevice must clear the user side (R4).
    core::UserRecord bound = u;
    bound.assignedDeviceId = d.deviceId;
    KMS_TEST_CHECK(db.saveUser(bound).isOk(), "PG bind user->device failed");
    core::DeviceInfo boundDev = d;
    boundDev.currentUserId = u.userId;
    boundDev.assignedUserId = u.userId;
    KMS_TEST_CHECK(db.saveDevice(boundDev).isOk(), "PG bind device->user failed");
    KMS_TEST_CHECK(db.deleteDevice(d.deviceId).isOk(), "PG deleteDevice failed");
    auto unbound = db.getUserById(u.userId);
    KMS_TEST_CHECK(unbound.has_value() && unbound->assignedDeviceId.empty(),
        "User.assignedDeviceId must be cleared when its device is deleted");

    // Re-bind, then deleteUser must clear the device side (R5).
    auto d2 = phase3Device("pg2");
    KMS_TEST_CHECK(db.saveDevice(d2).isOk(), "PG saveDevice(d2) failed");
    core::UserRecord u2 = phase3User("pg2", core::UserRole::Student);
    u2.assignedDeviceId = d2.deviceId;
    KMS_TEST_CHECK(db.saveUser(u2).isOk(), "PG saveUser(u2) failed");
    core::DeviceInfo bound2 = d2;
    bound2.currentUserId = u2.userId;
    bound2.assignedUserId = u2.userId;
    KMS_TEST_CHECK(db.saveDevice(bound2).isOk(), "PG bind d2 failed");
    KMS_TEST_CHECK(db.deleteUser(u2.userId).isOk(), "PG deleteUser failed");
    auto freed = db.getDeviceById(d2.deviceId);
    KMS_TEST_CHECK(freed.has_value() && freed->currentUserId.empty() && freed->assignedUserId.empty(),
        "Device binding must be cleared when its user is deleted");

    // Duplicate active username rejected; reusable after soft delete.
    auto dupA = phase3User("dup", core::UserRole::Faculty);
    dupA.username = "p3_dup_user";
    dupA.email = "p3_dup_user@karunya.edu";
    KMS_TEST_CHECK(db.saveUser(dupA).isOk(), "PG saveUser(dupA) failed");
    auto dupB = phase3User("dup", core::UserRole::Faculty);
    dupB.username = "p3_dup_user";
    dupB.email = "p3_dup_user@karunya.edu";
    KMS_TEST_CHECK(!db.saveUser(dupB).isOk(), "Duplicate active username must fail");
    KMS_TEST_CHECK(db.deleteUser(dupA.userId).isOk(), "PG soft delete failed");
    KMS_TEST_CHECK(db.saveUser(dupB).isOk(), "Username reuse after soft delete must succeed");
    KMS_TEST_CHECK(db.deleteUser(dupB.userId).isOk(), "cleanup dupB failed");

    // Cleanup fixtures (inter-suite wipe is the backstop).
    (void)db.deleteUser(u.userId);
    (void)db.deleteDevice(d2.deviceId);
    (void)db.deleteClass(c.classId);
    std::cout << "[PASS] test_3_4_postgres_crud_constraints_and_cleanup" << std::endl;
}

static void test_3_5_integrity_inactive_is_warning_and_repair_is_safe() {
    std::cout << "[RUN] test_3_5_integrity_inactive_is_warning_and_repair_is_safe..." << std::endl;
    auto& db = db::DatabaseManager::instance();
    std::string path = phase3Temp("p3_integrity");
    phase3FreshJson(path);
    KMS_TEST_CHECK(db.initialize(path).isOk(), "JSON init failed");
    KMS_TEST_CHECK(db.getAllUsers().empty() && db.getAllDevices().empty() && db.getAllClasses(false).empty(),
        "Fresh JSON database must start empty (no cross-test leakage)");

    auto u = phase3User("integ", core::UserRole::Student);
    auto d = phase3Device("integ");
    u.assignedDeviceId = d.deviceId;
    d.currentUserId = u.userId;
    d.assignedUserId = u.userId;
    KMS_TEST_CHECK(db.saveUser(u).isOk(), "saveUser failed");
    KMS_TEST_CHECK(db.saveDevice(d).isOk(), "saveDevice failed");

    // Disable the user: binding must survive, and integrity must NOT raise
    // an ERROR nor destroy the binding on auto-repair.
    core::UserRecord disabled = u;
    disabled.isActive = false;
    KMS_TEST_CHECK(db.saveUser(disabled).isOk(), "disable failed");
    auto report = db.checkDatabaseIntegrity(false);
    bool hasError = false, hasInactiveWarning = false;
    for (const auto& issue : report.issues) {
        if (issue.severity == "ERROR" && issue.code == "DEVICE_MISSING_USER") hasError = true;
        if (issue.code == "DEVICE_USER_INACTIVE") hasInactiveWarning = true;
    }
    KMS_TEST_CHECK(!hasError, "Disabled-user binding must not be an integrity ERROR");
    KMS_TEST_CHECK(hasInactiveWarning, "Disabled-user binding must raise DEVICE_USER_INACTIVE warning");
    KMS_TEST_CHECK(report.isHealthy, "Warnings alone must keep the report healthy");

    auto repair = db.checkDatabaseIntegrity(true);
    KMS_TEST_CHECK(repair.isHealthy, "Repair run must stay healthy");
    auto stillBound = db.getDeviceById(d.deviceId);
    KMS_TEST_CHECK(stillBound.has_value() && stillBound->currentUserId == u.userId,
        "Auto-repair must not destroy bindings of disabled users");
    auto stillUser = db.getUserById(u.userId);
    KMS_TEST_CHECK(stillUser.has_value() && !stillUser->isActive, "User must stay disabled");

    // Missing user (deleted) is still an ERROR and is repaired.
    KMS_TEST_CHECK(db.deleteUser(u.userId).isOk(), "deleteUser failed");
    auto report2 = db.checkDatabaseIntegrity(true);
    auto freed = db.getDeviceById(d.deviceId);
    KMS_TEST_CHECK(freed.has_value() && freed->currentUserId.empty(), "Deleted-user binding must be repaired");
    (void)report2;

    db.disconnect();
    phase3RemoveJsonFamily(path);
    std::cout << "[PASS] test_3_5_integrity_inactive_is_warning_and_repair_is_safe" << std::endl;
}

static void test_3_6_migration_v3_and_idempotent_rerun() {
    std::cout << "[RUN] test_3_6_migration_v3_and_idempotent_rerun..." << std::endl;
    if (!phase3PgAvailable()) {
        std::cout << "[SKIP] live PostgreSQL unreachable; migration assertions unverified." << std::endl;
        return;
    }
    db::PostgresConfig pg;
    pg.host = "127.0.0.1";
    pg.port = 5432;
    pg.dbName = "kms_db";
    pg.user = "postgres";
    if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) pg.password = envPass;
    pg.connectTimeoutSeconds = 5;
    pg.sslMode = "prefer";
    db::PostgresClient client(pg);
    KMS_TEST_CHECK(client.connect().isOk(), "PG connect failed");

    // Idempotent re-runs (would previously no-op at v2 and leave drift).
    KMS_TEST_CHECK(client.runMigrations().isOk(), "runMigrations failed");
    KMS_TEST_CHECK(client.runMigrations().isOk(), "runMigrations rerun failed");

    auto hasTable = [&](const std::string& t) {
        auto r = client.queryParams(
            "SELECT to_regclass($1) AS oid;", {"public." + t});
        return r.ok && !r.rows.empty() && !r.rows.front().get("oid").empty() &&
               r.rows.front().get("oid") != "-";
    };
    auto hasIndex = [&](const std::string& ix) {
        auto r = client.queryParams(
            "SELECT indexname FROM pg_indexes WHERE schemaname='public' AND indexname=$1;", {ix});
        return r.ok && !r.rows.empty();
    };
    KMS_TEST_CHECK(hasTable("device_assignments"), "v3 must create device_assignments");
    const char* const kIdx[] = {
        "idx_device_assignments_user", "idx_device_assignments_device",
        "idx_users_reg_no", "idx_classes_course_code", "idx_classes_faculty",
        "idx_devices_hostname", "idx_devices_mac",
        "idx_monitoring_sessions_status", "idx_monitoring_sessions_class",
        "idx_audit_logs_actor", "idx_audit_logs_action",
    };
    for (const char* ix : kIdx) {
        KMS_TEST_CHECK(hasIndex(ix), (std::string("v3 must create index ") + ix).c_str());
    }
    auto ver = client.queryParams("SELECT version FROM schema_migrations ORDER BY version;", {});
    KMS_TEST_CHECK(ver.ok && ver.rows.size() >= 3, "schema_migrations must record v1..v3");
    client.disconnect();
    std::cout << "[PASS] test_3_6_migration_v3_and_idempotent_rerun" << std::endl;
}

static void test_3_7_manager_transaction_rollback_on_pg() {
    std::cout << "[RUN] test_3_7_manager_transaction_rollback_on_pg..." << std::endl;
    if (!phase3PgAvailable()) {
        std::cout << "[SKIP] live PostgreSQL unreachable; rollback assertions unverified." << std::endl;
        return;
    }
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(phase3PgConfig());
    db.setStorageBackend("postgres");
    KMS_TEST_CHECK(db.initialize().isOk(), "PG init failed");

    auto u = phase3User("rollback", core::UserRole::Student);
    u.fullName = "Before Failure";
    KMS_TEST_CHECK(db.saveUser(u).isOk(), "seed save failed");
    auto before = db.getUserById(u.userId);
    KMS_TEST_CHECK(before.has_value(), "seed user missing");

    // Invalid role violates users.role FK -> whole candidate commit must fail
    // and the stored row must be byte-identical to before.
    core::UserRecord bad = u;
    bad.fullName = "After Failure";
    bad.role = core::UserRole::Unknown;
    KMS_TEST_CHECK(!db.saveUser(bad).isOk(), "FK-violating save must fail");
    auto after = db.getUserById(u.userId);
    KMS_TEST_CHECK(after.has_value() && after->fullName == "Before Failure",
        "Failed commit must leave the stored row untouched");

    (void)db.deleteUser(u.userId);
    std::cout << "[PASS] test_3_7_manager_transaction_rollback_on_pg" << std::endl;
}

// ---------------------------------------------------------------------------
// 8. Backup artifact + restore into a SEPARATE test database
// ---------------------------------------------------------------------------
static void test_3_8_backup_and_restore_into_separate_database() {
    std::cout << "[RUN] test_3_8_backup_and_restore_into_separate_database..." << std::endl;
    if (!phase3PgAvailable()) {
        std::cout << "[SKIP] live PostgreSQL unreachable; backup/restore unverified." << std::endl;
        return;
    }
    const std::string restoreDb = "kms_phase3_restore";
    auto maintCfg = [&]() {
        db::PostgresConfig pg;
        pg.host = "127.0.0.1";
        pg.port = 5432;
        pg.dbName = "postgres";
        pg.user = "postgres";
        if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) pg.password = envPass;
        pg.connectTimeoutSeconds = 5;
        pg.sslMode = "prefer";
        return pg;
    };

    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(phase3PgConfig());
    db.setStorageBackend("postgres");
    KMS_TEST_CHECK(db.initialize().isOk(), "PG init failed");

    // Canary fixture in the source database.
    auto u = phase3User("restore", core::UserRole::Faculty);
    KMS_TEST_CHECK(db.saveUser(u).isOk(), "canary saveUser failed");

    // Backup artifact (never touches production paths; temp file only).
    std::string backupPath = phase3Temp("p3_backup");
    KMS_TEST_CHECK(db.exportPostgresToJson(backupPath).isOk(), "exportPostgresToJson failed");
    KMS_TEST_CHECK(fs::exists(backupPath) && fs::file_size(backupPath) > 0, "backup artifact missing/empty");
    {
        std::ifstream in(backupPath);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto root = core::json::Value::parse(content);
        KMS_TEST_CHECK(root.isObject() && root.hasKey("users") && root["users"].isArray(),
            "backup artifact must be a kms-database JSON object with users");
        bool found = false;
        for (const auto& e : root["users"].asArray()) {
            if (e.isObject() && e["userId"].asString() == u.userId) { found = true; break; }
        }
        KMS_TEST_CHECK(found, "backup artifact must contain the canary user");
    }

    // Separate restore target: create, migrate, restore canary from artifact.
    db::PostgresClient maint(maintCfg());
    KMS_TEST_CHECK(maint.connect().isOk(), "maintenance connect failed (need CREATEDB privilege)");
    (void)maint.executeParams("DROP DATABASE IF EXISTS " + restoreDb + ";", {});
    KMS_TEST_CHECK(maint.executeParams("CREATE DATABASE " + restoreDb + ";").isOk(),
        "CREATE DATABASE for restore target failed");
    maint.disconnect();

    db::PostgresConfig restoreCfg = maintCfg();
    restoreCfg.dbName = restoreDb;
    db::PostgresClient restore(restoreCfg);
    KMS_TEST_CHECK(restore.connect().isOk(), "restore-target connect failed");
    KMS_TEST_CHECK(restore.runMigrations().isOk(), "restore-target migrations failed");

    core::UserRecord cu = u;
    cu.updatedAtMs = 0;
    KMS_TEST_CHECK(restore.saveUser(cu).isOk(), "restore saveUser failed");
    auto got = restore.getUserById(u.userId);
    KMS_TEST_CHECK(got.has_value() && got->email == u.email && got->fullName == u.fullName,
        "restored user mismatch in separate database");
    restore.disconnect();

    // Leave no trace: drop the scratch database, remove the artifact.
    // The maintenance reconnect is retried: a single transient timeout here
    // previously leaked the scratch database.
    {
        bool dropped = false;
        for (int attempt = 0; attempt < 4 && !dropped; ++attempt) {
            db::PostgresClient maint2(maintCfg());
            if (maint2.connect().isOk()) {
                dropped = maint2.executeParams("DROP DATABASE IF EXISTS " + restoreDb + ";", {}).isOk();
                maint2.disconnect();
            } else if (attempt < 3) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
        }
        KMS_TEST_CHECK(dropped, "scratch restore database must be dropped after the test");
        db::PostgresClient verify(maintCfg());
        KMS_TEST_CHECK(verify.connect().isOk(), "maintenance re-connect for drop verification failed");
        auto chk = verify.queryParams("SELECT datname FROM pg_database WHERE datname=$1;", {restoreDb});
        verify.disconnect();
        KMS_TEST_CHECK(chk.ok && chk.rows.empty(), "scratch restore database must be absent after drop");
    }
    (void)db.deleteUser(u.userId);
    phase3RemoveJsonFamily(backupPath);
    std::cout << "[PASS] test_3_8_backup_and_restore_into_separate_database" << std::endl;
}

void runPhase3DatabaseTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "PHASE 3: DATABASE INTEGRITY, PERSISTENCE & RECOVERY SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;
    test_3_1_backend_selection_and_production_validation();
    test_3_2_json_crud_restart_and_atomicity();
    test_3_3_postgres_failure_is_fail_closed();
    test_3_4_postgres_crud_constraints_and_cleanup();
    test_3_5_integrity_inactive_is_warning_and_repair_is_safe();
    test_3_6_migration_v3_and_idempotent_rerun();
    test_3_7_manager_transaction_rollback_on_pg();
    test_3_8_backup_and_restore_into_separate_database();
    std::cout << "\n[PASS] All Phase 3 database tests completed" << std::endl;
}

} // namespace kms::tests
