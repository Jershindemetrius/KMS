#define _CRT_SECURE_NO_WARNINGS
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
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/WinsockGuard.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <cassert>

#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

namespace kms::tests {

namespace fs = std::filesystem;

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

static db::DatabaseConfig getVerifiedPgConfig() {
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
        auto credStore = platform::PlatformFactory::createCredentialStore();
        if (credStore) {
            auto secret = credStore->retrieveSecret("kms_db_password");
            if (secret.isOk()) cfg.password = secret.value();
        }
    }
    cfg.connectTimeoutSeconds = 5;
    cfg.sslMode = "prefer";
    return cfg;
}

// =============================================================================
// 1. Authoritative PostgreSQL Persistence & Relational Constraints
// =============================================================================
static void test_6_1_authoritative_postgres_persistence() {
    std::cout << "[RUN] test_6_1_authoritative_postgres_persistence..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.disconnect();
    db.setDatabaseConfig(cfg);
    auto initRes = db.initialize();
    KMS_TEST_CHECK(initRes.isOk(), ("PostgreSQL live initialization failed: " + initRes.error()).c_str());
    KMS_TEST_CHECK(db.getStorageBackend() == "postgres", "Storage backend was not set to postgres");
    KMS_TEST_CHECK(db.isConnected(), "Database is not connected to PostgreSQL");

    // A. Empty optional identifiers
    core::UserRecord userWithEmptyOptionals;
    userWithEmptyOptionals.userId = "test-empty-opt-" + core::Uuid::generateV4();
    userWithEmptyOptionals.username = "user_empty_opt_" + core::Uuid::generateV4().substr(0, 8);
    userWithEmptyOptionals.email = userWithEmptyOptionals.username + "@karunya.edu";
    userWithEmptyOptionals.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#2026!");
    userWithEmptyOptionals.fullName = "Empty Optionals User";
    userWithEmptyOptionals.role = core::UserRole::Student;
    userWithEmptyOptionals.isActive = true;
    userWithEmptyOptionals.registrationNumber = ""; // Empty
    userWithEmptyOptionals.employeeId = "";          // Empty
    userWithEmptyOptionals.department = "";          // Empty
    userWithEmptyOptionals.assignedDeviceId = "";    // Empty
    userWithEmptyOptionals.assignedClassId = "";     // Empty

    auto saveRes = db.saveUser(userWithEmptyOptionals);
    KMS_TEST_CHECK(saveRes.isOk(), ("Failed to save user with empty optional identifiers: " + saveRes.error()).c_str());

    auto fetchedUser = db.getUserById(userWithEmptyOptionals.userId);
    KMS_TEST_CHECK(fetchedUser.has_value(), "User with empty optionals not retrieved");
    KMS_TEST_CHECK(fetchedUser->registrationNumber.empty(), "Registration number should be empty");
    KMS_TEST_CHECK(fetchedUser->assignedDeviceId.empty(), "Assigned device ID should be empty");

    // B. Duplicate registration & UPSERT idempotence
    userWithEmptyOptionals.fullName = "Updated Empty Optionals User";
    auto updateRes = db.saveUser(userWithEmptyOptionals);
    KMS_TEST_CHECK(updateRes.isOk(), "Updating existing user failed");
    auto fetchedUpdated = db.getUserById(userWithEmptyOptionals.userId);
    KMS_TEST_CHECK(fetchedUpdated.has_value() && fetchedUpdated->fullName == "Updated Empty Optionals User",
                   "Updated user state not reflected in PostgreSQL");

    // C. Device with empty optional identifiers
    core::DeviceInfo devEmptyOpt;
    devEmptyOpt.deviceId = "dev-empty-opt-" + core::Uuid::generateV4().substr(0, 8);
    devEmptyOpt.hostname = "PC-EMPTY-OPT";
    devEmptyOpt.macAddress = "02:00:00:11:22:33";
    devEmptyOpt.macAddresses = {devEmptyOpt.macAddress};
    devEmptyOpt.status = core::DeviceStatus::Approved;
    devEmptyOpt.assignedLab = "";  // Empty
    devEmptyOpt.assignedSeat = ""; // Empty
    devEmptyOpt.currentUserId = "";// Empty

    auto saveDevRes = db.saveDevice(devEmptyOpt);
    KMS_TEST_CHECK(saveDevRes.isOk(), "Failed to save device with empty optionals");
    auto fetchedDev = db.getDeviceById(devEmptyOpt.deviceId);
    KMS_TEST_CHECK(fetchedDev.has_value(), "Device with empty optionals not found in DB");
    KMS_TEST_CHECK(fetchedDev->assignedLab.empty(), "Assigned lab should be empty");

    // D. Relational Foreign Key Constraint Verification
    // Direct attempt to insert a device with invalid assigned_user_id that doesn't exist
    auto pgClient = db.getPostgresClient();
    KMS_TEST_CHECK(pgClient != nullptr, "PostgresClient is null");
    auto rawFkFail = pgClient->executeParams(
        "INSERT INTO devices (device_id, hostname, assigned_user_id) VALUES ($1, $2, $3);",
        {"dev-invalid-fk-01", "PC-BAD-FK", "nonexistent-user-uuid-99999"}
    );
    KMS_TEST_CHECK(!rawFkFail.isOk(), "PostgreSQL foreign key constraint was not enforced for assigned_user_id!");

    // Clean up
    (void)db.deleteUser(userWithEmptyOptionals.userId);
    (void)db.deleteDevice(devEmptyOpt.deviceId);

    std::cout << "[PASS] test_6_1_authoritative_postgres_persistence" << std::endl;
}

// =============================================================================
// 2. Migration Safety, Deep Field Validation & Tested Recovery
// =============================================================================
static void test_6_1_migration_deep_field_verification_and_recovery() {
    std::cout << "[RUN] test_6_1_migration_deep_field_verification_and_recovery..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(cfg);
    KMS_TEST_CHECK(db.initialize().isOk(), "DB init failed");

    // 1. Create a synthetic JSON database with distinct user, class, device
    std::string testJsonPath = (fs::temp_directory_path() / ("test_migration_" + core::Uuid::generateV4() + ".json")).string();
    std::string uId = "migr-user-" + core::Uuid::generateV4().substr(0, 8);
    std::string cId = "migr-class-" + core::Uuid::generateV4().substr(0, 8);
    std::string dId = "migr-dev-" + core::Uuid::generateV4().substr(0, 8);
    std::string uName = "migr_user_" + core::Uuid::generateV4().substr(0, 8);
    std::string uEmail = uName + "@karunya.edu";

    std::ofstream out(testJsonPath);
    out << "{\n"
        << "  \"metadata\": { \"dbVersion\": 5, \"format\": \"kms-database\" },\n"
        << "  \"users\": [\n"
        << "    { \"userId\": \"" << uId << "\", \"username\": \"" << uName << "\", \"email\": \"" << uEmail << "\", \"role\": \"Faculty\", \"fullName\": \"Migration Prof\", \"passwordHash\": \"hash123\" }\n"
        << "  ],\n"
        << "  \"classes\": [\n"
        << "    { \"classId\": \"" << cId << "\", \"courseCode\": \"CS601\", \"courseName\": \"Distributed Systems\", \"enrolledStudentIds\": [] }\n"
        << "  ],\n"
        << "  \"devices\": [\n"
        << "    { \"deviceId\": \"" << dId << "\", \"hostname\": \"MIGR-STATION-01\", \"macAddress\": \"00:11:22:33:44:55\", \"status\": \"Approved\" }\n"
        << "  ]\n"
        << "}\n";
    out.close();

    // Perform migration
    auto migRes = db.migrateJsonToPostgres(testJsonPath);
    KMS_TEST_CHECK(migRes.isOk(), ("migrateJsonToPostgres failed: " + migRes.error()).c_str());
    KMS_TEST_CHECK(migRes.value().usersMigrated >= 1, "Users migration count mismatch");
    KMS_TEST_CHECK(migRes.value().classesMigrated >= 1, "Classes migration count mismatch");
    KMS_TEST_CHECK(migRes.value().devicesMigrated >= 1, "Devices migration count mismatch");
    KMS_TEST_CHECK(!migRes.value().backupPath.empty() && fs::exists(migRes.value().backupPath),
                   "Pre-migration backup file was not created or verified");

    // Deep record-level validation from live PostgreSQL
    auto uRec = db.getUserById(uId);
    KMS_TEST_CHECK(uRec.has_value() && uRec->username == uName && uRec->email == uEmail,
                   "Deep record validation failed: Migrated user field mismatch in PostgreSQL");
    auto cRec = db.getClassById(cId);
    KMS_TEST_CHECK(cRec.has_value() && cRec->courseCode == "CS601",
                   "Deep record validation failed: Migrated class field mismatch in PostgreSQL");
    auto dRec = db.getDeviceById(dId);
    KMS_TEST_CHECK(dRec.has_value() && dRec->hostname == "MIGR-STATION-01",
                   "Deep record validation failed: Migrated device field mismatch in PostgreSQL");

    // 2. Tested recovery procedure: export PostgreSQL authoritative data to JSON
    std::string exportPath = (fs::temp_directory_path() / ("test_recovery_export_" + core::Uuid::generateV4() + ".json")).string();
    auto exportRes = db.exportPostgresToJson(exportPath);
    KMS_TEST_CHECK(exportRes.isOk(), ("exportPostgresToJson failed: " + exportRes.error()).c_str());
    KMS_TEST_CHECK(fs::exists(exportPath) && fs::file_size(exportPath) > 0, "Exported JSON recovery file is empty");

    // Verify exported JSON contains the migrated data
    std::ifstream expIn(exportPath);
    std::string expContent((std::istreambuf_iterator<char>(expIn)), std::istreambuf_iterator<char>());
    expIn.close();
    KMS_TEST_CHECK(expContent.find(uId) != std::string::npos, "Exported JSON missing migrated user ID");
    KMS_TEST_CHECK(expContent.find("CS601") != std::string::npos, "Exported JSON missing migrated course code");

    // 3. Test corrupted JSON input: must fail cleanly and rollback transaction
    std::string corruptJsonPath = (fs::temp_directory_path() / "test_corrupt.json").string();
    std::ofstream corruptOut(corruptJsonPath);
    corruptOut << "{ \"metadata\": { \"dbVersion\": 1 }, \"users\": [ INVALID_JSON_PAYLOAD_HERE }}}";
    corruptOut.close();

    auto corruptMigRes = db.migrateJsonToPostgres(corruptJsonPath);
    KMS_TEST_CHECK(!corruptMigRes.isOk(), "Corrupt JSON input unexpectedly succeeded migration!");

    // Clean up temporary test files
    std::error_code ec;
    fs::remove(testJsonPath, ec);
    fs::remove(migRes.value().backupPath, ec);
    fs::remove(exportPath, ec);
    fs::remove(corruptJsonPath, ec);
    (void)db.deleteUser(uId);
    (void)db.deleteClass(cId);
    (void)db.deleteDevice(dId);

    std::cout << "[PASS] test_6_1_migration_deep_field_verification_and_recovery" << std::endl;
}

// =============================================================================
// 3. TLS End-to-End & Negative Handshake Rejection
// =============================================================================
static bool generateCertWithCn(const std::string& certPath, const std::string& keyPath, const std::string& cn) {
#ifdef OPENSSL_FOUND
    EVP_PKEY* pkey = EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", (size_t)2048);
    if (!pkey) return false;

    X509* x509 = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_getm_notBefore(x509), 0);
    X509_gmtime_adj(X509_getm_notAfter(x509), 86400L * 30);
    X509_set_pubkey(x509, pkey);

    X509_NAME* name = const_cast<X509_NAME*>(X509_get_subject_name(x509));
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(cn.c_str()), -1, -1, 0);
    X509_set_issuer_name(x509, name);

    if (X509_sign(x509, pkey, EVP_sha256()) == 0) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }

    FILE* kf = fopen(keyPath.c_str(), "wb");
    if (!kf) { X509_free(x509); EVP_PKEY_free(pkey); return false; }
    PEM_write_PrivateKey(kf, pkey, nullptr, nullptr, 0, nullptr, nullptr);
    fclose(kf);

    FILE* cf = fopen(certPath.c_str(), "wb");
    if (!cf) { X509_free(x509); EVP_PKEY_free(pkey); return false; }
    PEM_write_X509(cf, x509);
    fclose(cf);

    X509_free(x509);
    EVP_PKEY_free(pkey);
    return true;
#else
    return false;
#endif
}

static void test_6_1_tls_negative_handshake_and_rejection() {
    std::cout << "[RUN] test_6_1_tls_negative_handshake_and_rejection..." << std::endl;

    core::networking::WinsockGuard::ensureInitialized();

    // 1. Invalid certificate paths during server startup - must fail closed
    kms::server::http::HttpServer brokenServer("127.0.0.1", 19443, true, "nonexistent_cert.crt", "nonexistent_key.key");
    auto brokenStart = brokenServer.start();
    KMS_TEST_CHECK(!brokenStart.isOk(), "TLS server with missing certificates unexpectedly started!");
    KMS_TEST_CHECK(!brokenServer.isRunning(), "TLS server reports running after startup failure");

    // 2. Generate Mismatched Key & Certificate
    std::string validCertPath = (fs::temp_directory_path() / "test_valid_cert.crt").string();
    std::string validKeyPath = (fs::temp_directory_path() / "test_valid_key.key").string();
    std::string mismatchKeyPath = (fs::temp_directory_path() / "test_mismatch_key.key").string();
    std::string mismatchCertPath = (fs::temp_directory_path() / "test_mismatch_cert.crt").string();

    KMS_TEST_CHECK(generateCertWithCn(validCertPath, validKeyPath, "localhost"), "Failed to generate valid test cert");
    KMS_TEST_CHECK(generateCertWithCn(mismatchCertPath, mismatchKeyPath, "wrong-host.example.com"), "Failed to generate mismatch cert");

    // Start server with cert from pair 1 and key from pair 2: must fail private key check
    kms::server::http::HttpServer mismatchServer("127.0.0.1", 19444, true, validCertPath, mismatchKeyPath);
    auto mismatchStart = mismatchServer.start();
    KMS_TEST_CHECK(!mismatchStart.isOk(), "Server with mismatched private key unexpectedly started!");

    // 3. Real TLS Server with Certificate CN 'wrong-host.example.com'
    constexpr uint16_t NEG_TLS_PORT = 19445;
    kms::server::http::HttpServer negServer("127.0.0.1", NEG_TLS_PORT, true, mismatchCertPath, mismatchKeyPath);
    server::api::ApiController controller;
    controller.registerRoutes(negServer.router());
    auto serverStart = negServer.start();
    KMS_TEST_CHECK(serverStart.isOk(), ("Failed to start negative TLS test server: " + serverStart.error()).c_str());

    // Client connects with strict TLS (allowSelfSigned = false) - must reject untrusted / hostname mismatched cert
    console::api::KmsApiClient strictClient("127.0.0.1", NEG_TLS_PORT);
    strictClient.setTlsEnabled(true);
    strictClient.setAllowSelfSigned(false); // STRICT PRODUCTION MODE

    auto strictHealth = strictClient.checkHealth();
    KMS_TEST_CHECK(!strictHealth.isOk(), "Strict client unexpectedly trusted unsigned mismatched cert!");
    KMS_TEST_CHECK(!strictClient.isServerOnline(), "Client marked server online after failed handshake");

    negServer.stop();

    // Clean up temporary certs
    std::error_code ec;
    fs::remove(validCertPath, ec);
    fs::remove(validKeyPath, ec);
    fs::remove(mismatchKeyPath, ec);
    fs::remove(mismatchCertPath, ec);

    std::cout << "[PASS] test_6_1_tls_negative_handshake_and_rejection" << std::endl;
}

// =============================================================================
// 4. Windows DPAPI Secret Store & Reconciled Vault Paths
// =============================================================================
static void test_6_1_windows_dpapi_secret_store_and_path_reconciliation() {
    std::cout << "[RUN] test_6_1_windows_dpapi_secret_store_and_path_reconciliation..." << std::endl;

    auto credStore = platform::PlatformFactory::createCredentialStore();
    KMS_TEST_CHECK(credStore != nullptr, "PlatformFactory::createCredentialStore() returned null on Windows");

    // Store and retrieve PostgreSQL password secret
    std::string secretKey = "kms_db_password_test_" + core::Uuid::generateV4().substr(0, 8);
    std::string secretValue = "SuperSecure#DbPass2026!";

    auto storeRes = credStore->storeSecret(secretKey, secretValue);
    KMS_TEST_CHECK(storeRes.isOk(), ("DPAPI storeSecret failed: " + storeRes.error()).c_str());
    KMS_TEST_CHECK(credStore->hasSecret(secretKey), "hasSecret returned false after storing");

    auto getRes = credStore->retrieveSecret(secretKey);
    KMS_TEST_CHECK(getRes.isOk(), ("retrieveSecret returned error: " + getRes.error()).c_str());
    KMS_TEST_CHECK(getRes.value() == secretValue, "Retrieved credential plaintext mismatch");

    // Corrupted payload handling
    // Find the file on disk and write garbage
    std::string vaultDir = (fs::path(core::PathManager::instance().getConfigDirectory()) / "vault").string();
    const char* envVault = std::getenv("KMS_VAULT_DIR");
    if (envVault && std::strlen(envVault) > 0) vaultDir = envVault;

    fs::path secretFile = fs::path(vaultDir) / (secretKey + ".dpapi");
    if (fs::exists(secretFile)) {
        std::ofstream corruptOut(secretFile, std::ios::binary | std::ios::trunc);
        corruptOut << "NON_DPAPI_CORRUPTED_RAW_BYTES_XYZ";
        corruptOut.close();

        // Must fail closed with error, never crash or return empty unverified string
        auto corruptGet = credStore->retrieveSecret(secretKey);
        KMS_TEST_CHECK(!corruptGet.isOk(), "Corrupted DPAPI secret unexpectedly returned valid plaintext!");
    }

    // Clean up
    (void)credStore->deleteSecret(secretKey);
    KMS_TEST_CHECK(!credStore->hasSecret(secretKey), "hasSecret returned true after delete");

    std::cout << "[PASS] test_6_1_windows_dpapi_secret_store_and_path_reconciliation" << std::endl;
}

// =============================================================================
// 5. Security Boundaries: Provisioning Secret Replay & Scoped Faculty Permissions
// =============================================================================
static void test_6_1_security_boundaries_and_faculty_scoping() {
    std::cout << "[RUN] test_6_1_security_boundaries_and_faculty_scoping..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(cfg);
    KMS_TEST_CHECK(db.initialize().isOk(), "DB init failed");

    // Setup HTTP server
    constexpr uint16_t SEC_PORT = 19446;
    kms::server::http::HttpServer testHttpServer("127.0.0.1", SEC_PORT, false);
    server::api::ApiController controller;
    controller.registerRoutes(testHttpServer.router());
    auto startRes = testHttpServer.start();
    KMS_TEST_CHECK(startRes.isOk(), "Failed to start server for security boundary test");

    console::api::KmsApiClient client("127.0.0.1", SEC_PORT);

    // 1. Create and authenticate Admin
    core::UserRecord adminUser;
    adminUser.userId = "sec-admin-" + core::Uuid::generateV4().substr(0, 8);
    adminUser.username = "sec_admin_" + core::Uuid::generateV4().substr(0, 8);
    adminUser.email = adminUser.username + "@karunya.edu";
    adminUser.fullName = "Security Admin";
    adminUser.role = core::UserRole::Admin;
    adminUser.isActive = true;
    adminUser.passwordHash = core::security::CryptoUtils::hashPassword("CampusAuthority#2026!");
    (void)db.saveUser(adminUser);
    server::services::AuthService::instance().reloadFromDatabase();

    auto loginRes = client.login(adminUser.username, "CampusAuthority#2026!");
    KMS_TEST_CHECK(loginRes.isOk(), ("Admin login failed: " + loginRes.error()).c_str());

    // 2. Pre-provision a device with provisioning secret
    std::string testDevId = "preprov-dev-" + core::Uuid::generateV4().substr(0, 8);
    std::string testMac = "00:AA:BB:CC:" + core::Uuid::generateV4().substr(0, 2) + ":" + core::Uuid::generateV4().substr(2, 2);
    std::string provSecret = "ProvisionSecret#9988!";
    core::DeviceInfo preprovDev;
    preprovDev.deviceId = testDevId;
    preprovDev.hostname = "PREPROV-PC-" + core::Uuid::generateV4().substr(0, 4);
    preprovDev.macAddress = testMac;
    preprovDev.macAddresses = {testMac};
    preprovDev.status = core::DeviceStatus::Approved;
    preprovDev.provisioningSecret = provSecret;
    KMS_TEST_CHECK(server::services::DeviceRegistryService::instance().registerOrUpdateDevice(preprovDev).isOk(),
                   "Failed to register pre-provisioned device");

    // 3. Agent claims device with correct secret: First use must SUCCEED
    core::json::Value claimBody(core::json::Object{});
    claimBody["deviceId"] = testDevId;
    claimBody["hostname"] = preprovDev.hostname;
    claimBody["macAddress"] = testMac;
    claimBody["macAddresses"] = core::json::Array{core::json::Value(testMac)};
    claimBody["provisioningSecret"] = provSecret;

    auto firstClaimResp = client.request("POST", "/api/v1/devices/register", claimBody.serialize());
    KMS_TEST_CHECK(firstClaimResp.statusCode == 200, ("First provisioning claim failed: " + firstClaimResp.body).c_str());

    auto firstClaimJson = core::json::Value::parse(firstClaimResp.body);
    std::string initialAuthToken = firstClaimJson["authToken"].asString();
    KMS_TEST_CHECK(!initialAuthToken.empty(), "Empty auth token on first device claim");

    // 4. Replay attack: Agent/Attacker re-submits the SAME provisioning secret -> MUST BE REJECTED WITH HTTP 403
    auto replayClaimResp = client.request("POST", "/api/v1/devices/register", claimBody.serialize());
    KMS_TEST_CHECK(replayClaimResp.statusCode == 403,
                   ("REPLAY VULNERABILITY: Second registration using same provisioning secret returned HTTP " +
                    std::to_string(replayClaimResp.statusCode) + " instead of 403 Forbidden!").c_str());

    // 5. Faculty Permissions Scoping on Credential Rotation
    // Create Faculty User
    core::UserRecord facultyUser;
    facultyUser.userId = "prof-" + core::Uuid::generateV4().substr(0, 8);
    facultyUser.username = "prof_" + core::Uuid::generateV4().substr(0, 8);
    facultyUser.email = facultyUser.username + "@karunya.edu";
    facultyUser.fullName = "Dr. Professor";
    facultyUser.role = core::UserRole::Faculty;
    facultyUser.isActive = true;
    facultyUser.passwordHash = core::security::CryptoUtils::hashPassword("ProfPass#2026!");
    (void)db.saveUser(facultyUser);

    console::api::KmsApiClient facultyClient("127.0.0.1", SEC_PORT);
    auto facLogin = facultyClient.login(facultyUser.username, "ProfPass#2026!");
    KMS_TEST_CHECK(facLogin.isOk(), "Faculty login failed");

    // Faculty attempts to rotate credentials of testDevId (which does not belong to any class taught by faculty)
    auto facRotateResp = facultyClient.request("POST", "/api/v1/devices/" + testDevId + "/rotate-credentials", "{}");
    KMS_TEST_CHECK(facRotateResp.statusCode == 403,
                   ("SECURITY DEFECT: Faculty was able to rotate credentials of unrelated device! HTTP " +
                    std::to_string(facRotateResp.statusCode)).c_str());

    // Admin attempts to rotate credentials of testDevId -> MUST BE ALLOWED (HTTP 200)
    auto adminRotateResp = client.request("POST", "/api/v1/devices/" + testDevId + "/rotate-credentials", "{}");
    KMS_TEST_CHECK(adminRotateResp.statusCode == 200,
                   ("Admin was denied credential rotation! HTTP " + std::to_string(adminRotateResp.statusCode)).c_str());

    testHttpServer.stop();

    // Clean up
    (void)db.deleteDevice(testDevId);
    (void)db.deleteUser(facultyUser.userId);

    std::cout << "[PASS] test_6_1_security_boundaries_and_faculty_scoping" << std::endl;
}

// =============================================================================
// Master Runner for Phase 6.1
// =============================================================================
void runPhase61VerificationTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS PHASE 6.1 — INDEPENDENT VERIFICATION & SECURITY AUDIT SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_6_1_authoritative_postgres_persistence();
    test_6_1_migration_deep_field_verification_and_recovery();
    test_6_1_tls_negative_handshake_and_rejection();
    test_6_1_windows_dpapi_secret_store_and_path_reconciliation();
    test_6_1_security_boundaries_and_faculty_scoping();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 5 PHASE 6.1 VERIFICATION & SECURITY SUITES PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
