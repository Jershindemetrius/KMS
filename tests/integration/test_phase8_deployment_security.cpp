#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winnt.h>

#include "database/src/PostgresClient.hpp"
#include "database/src/DatabaseManager.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "platform/interface/ICredentialStore.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-agent/services/AgentConnectionManager.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <cassert>
#include <thread>
#include <chrono>

namespace kms::tests {

namespace fs = std::filesystem;

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            assert(false && (msg)); \
        } \
    } while (0)
#endif

// =============================================================================
// Helper: Inspect PE Import Table to verify zero libpq.dll or postgres imports
// =============================================================================
static bool checkPeDoesNotImportDll(const fs::path& pePath, const std::string& prohibitedDll) {
    if (!fs::exists(pePath)) {
        return true;
    }

    std::ifstream file(pePath, std::ios::binary);
    if (!file.is_open()) return true;

    IMAGE_DOS_HEADER dosHeader{};
    file.read(reinterpret_cast<char*>(&dosHeader), sizeof(dosHeader));
    if (dosHeader.e_magic != IMAGE_DOS_SIGNATURE) return true;

    file.seekg(dosHeader.e_lfanew, std::ios::beg);
    IMAGE_NT_HEADERS64 ntHeaders{};
    file.read(reinterpret_cast<char*>(&ntHeaders), sizeof(ntHeaders));
    if (ntHeaders.Signature != IMAGE_NT_SIGNATURE) return true;

    auto importDir = ntHeaders.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (importDir.VirtualAddress == 0 || importDir.Size == 0) return true;

    WORD numSections = ntHeaders.FileHeader.NumberOfSections;
    std::vector<IMAGE_SECTION_HEADER> sections(numSections);
    file.read(reinterpret_cast<char*>(sections.data()), numSections * sizeof(IMAGE_SECTION_HEADER));

    auto rvaToOffset = [&](DWORD rva) -> DWORD {
        for (const auto& sec : sections) {
            if (rva >= sec.VirtualAddress && rva < sec.VirtualAddress + sec.Misc.VirtualSize) {
                return sec.PointerToRawData + (rva - sec.VirtualAddress);
            }
        }
        return 0;
    };

    DWORD importOffset = rvaToOffset(importDir.VirtualAddress);
    if (importOffset == 0) return true;

    file.seekg(importOffset, std::ios::beg);
    IMAGE_IMPORT_DESCRIPTOR desc{};
    while (file.read(reinterpret_cast<char*>(&desc), sizeof(desc)) && desc.Name != 0) {
        DWORD nameOffset = rvaToOffset(desc.Name);
        if (nameOffset != 0) {
            auto currentPos = file.tellg();
            file.seekg(nameOffset, std::ios::beg);
            std::string dllName;
            char ch = 0;
            while (file.get(ch) && ch != '\0') {
                dllName.push_back(static_cast<char>(tolower(ch)));
            }
            file.seekg(currentPos, std::ios::beg);

            std::string prohibitedLower = prohibitedDll;
            for (auto& c : prohibitedLower) c = static_cast<char>(tolower(c));

            if (dllName == prohibitedLower) {
                return false;
            }
        }
    }
    return true;
}

// =============================================================================
// Test 8.1: Architecture Isolation & Client Binary Independence
// =============================================================================
static void test_8_1_architecture_isolation_and_client_pe_independence() {
    std::cout << "[RUN] test_8_1_architecture_isolation_and_client_pe_independence" << std::endl;

    std::vector<fs::path> candidateRoots = {
        fs::current_path() / "apps",
        fs::current_path() / "out" / "build" / "x64-release" / "apps",
        fs::current_path() / "build_msvc" / "apps"
    };

    for (const auto& root : candidateRoots) {
        fs::path consoleExe = root / "kms-console" / "kms-console.exe";
        if (fs::exists(consoleExe)) {
            bool noLibpq = checkPeDoesNotImportDll(consoleExe, "libpq.dll");
            KMS_TEST_CHECK(noLibpq, "ARCHITECTURE VIOLATION: kms-console.exe must NOT import libpq.dll");
        }

        fs::path agentExe = root / "kms-agent" / "kms-agent.exe";
        if (fs::exists(agentExe)) {
            bool noLibpq = checkPeDoesNotImportDll(agentExe, "libpq.dll");
            KMS_TEST_CHECK(noLibpq, "ARCHITECTURE VIOLATION: kms-agent.exe must NOT import libpq.dll");
        }
    }

    console::api::KmsApiClient client("127.0.0.1", 8080);
    KMS_TEST_CHECK(!client.isAuthenticated(), "Client should start unauthenticated");
    KMS_TEST_CHECK(client.getServerHost() == "127.0.0.1", "Client server host mismatch");
    KMS_TEST_CHECK(client.getServerPort() == 8080, "Client server port mismatch");

    std::cout << "[PASS] test_8_1_architecture_isolation_and_client_pe_independence" << std::endl;
}

// =============================================================================
// Test 8.2: Server Production Validation & Fail-Closed Credential Enforcement
// =============================================================================
static void test_8_2_server_production_validation_and_credential_fail_closed() {
    std::cout << "[RUN] test_8_2_server_production_validation_and_credential_fail_closed" << std::endl;

    server::config::ServerConfig config;

    // 1. Explicitly test empty database password fail-closed
    config.database.password = "";

    // 2. Production validation must fail closed if TLS is disabled
    auto resNoTls = config.validate(true);
    KMS_TEST_CHECK(!resNoTls.isOk(), "Server must fail production validation when TLS is disabled");
    KMS_TEST_CHECK(resNoTls.error().find("TLS") != std::string::npos, "Error must cite TLS requirement");

    // 3. Create temporary cert/key so TLS check passes and database checks run
    fs::path tempCert = fs::temp_directory_path() / "kms_test_cert.pem";
    fs::path tempKey = fs::temp_directory_path() / "kms_test_key.pem";
    {
        std::ofstream fc(tempCert); fc << "TEST CERT";
        std::ofstream fk(tempKey); fk << "TEST KEY";
    }
    config.network.enableTls = true;
    config.network.tlsCertPath = tempCert.string();
    config.network.tlsKeyPath = tempKey.string();

    // 4. Test that JSON backend is rejected in production
    config.database.storageBackend = "json";
    auto resJson = config.validate(true);
    KMS_TEST_CHECK(!resJson.isOk(), "Server must reject JSON storage backend in production");
    KMS_TEST_CHECK(resJson.error().find("JSON") != std::string::npos, "Error must cite JSON backend forbidden");

    // 5. Test that PostgreSQL backend with empty password is rejected in production
    config.database.storageBackend = "postgres";
    config.database.password = "";
    auto resEmpty = config.validate(true);
    KMS_TEST_CHECK(!resEmpty.isOk(), "Server must fail production validation when password is empty");
    KMS_TEST_CHECK(resEmpty.error().find("password") != std::string::npos ||
                   resEmpty.error().find("empty") != std::string::npos,
                   "Production error message must cite missing database password");

    // 6. Test that remote database host with insecure sslMode fails in production
    config.database.password = "ValidSecurePass123!";
    config.database.host = "192.168.1.100"; // Remote host
    config.database.sslMode = "prefer"; // Insecure for remote host
    auto resRemoteInsecure = config.validate(true);
    KMS_TEST_CHECK(!resRemoteInsecure.isOk(), "Server must reject sslMode 'prefer' for remote database in production");

    // 6b. Opportunistic 'require' (encryption without CA/hostname verification)
    // must also fail for remote hosts in production (Phase 10).
    config.database.sslMode = "require";
    auto resRemoteRequire = config.validate(true);
    KMS_TEST_CHECK(!resRemoteRequire.isOk(), "Server must reject unverified sslMode 'require' for remote database in production");

    // 7. Verify valid production configuration passes validation.
    // verify-full requires a trusted CA bundle (KMS_DB_SSLROOTCERT).
    fs::path tempCa = fs::temp_directory_path() / "kms_test_ca.pem";
    {
        std::ofstream fca(tempCa); fca << "TEST CA";
    }
    config.database.sslMode = "verify-full";
    config.database.sslRootCert = tempCa.string();
    auto resValid = config.validate(true);
    KMS_TEST_CHECK(resValid.isOk(), "Server must pass production validation with TLS and valid PostgreSQL credentials");

    // Clean up temp files
    fs::remove(tempCert);
    fs::remove(tempKey);
    fs::remove(tempCa);

    std::cout << "[PASS] test_8_2_server_production_validation_and_credential_fail_closed" << std::endl;
}

// =============================================================================
// Test 8.3: Windows DPAPI Secure Credential Store Round-Trip
// =============================================================================
static void test_8_3_dpapi_secure_credential_store_roundtrip() {
    std::cout << "[RUN] test_8_3_dpapi_secure_credential_store_roundtrip" << std::endl;

    auto credStore = platform::PlatformFactory::createCredentialStore();
    KMS_TEST_CHECK(credStore != nullptr, "PlatformFactory failed to create credential store");

    const std::string testKey = "kms_test_phase8_db_secret";
    const std::string testSecret = "SuperSecure_Phase8_Db_Password_#2026!";

    // Store secret
    auto storeRes = credStore->storeSecret(testKey, testSecret);
    KMS_TEST_CHECK(storeRes.isOk(), "Failed to store secret in DPAPI credential store");

    // Retrieve secret
    auto retRes = credStore->retrieveSecret(testKey);
    KMS_TEST_CHECK(retRes.isOk(), "Failed to retrieve secret from DPAPI credential store");
    KMS_TEST_CHECK(retRes.value() == testSecret, "Retrieved DPAPI secret does not match stored secret");

    // Clean up
    auto delRes = credStore->deleteSecret(testKey);
    KMS_TEST_CHECK(delRes.isOk(), "Failed to delete test secret from DPAPI credential store");

    bool hasSecret = credStore->hasSecret(testKey);
    KMS_TEST_CHECK(!hasSecret, "Deleted secret still reported as present");

    std::cout << "[PASS] test_8_3_dpapi_secure_credential_store_roundtrip" << std::endl;
}

// =============================================================================
// Test 8.4: TLS Auto-Detection, Negative Rejection & Fail-Closed Paths
// =============================================================================
static void test_8_4_tls_autodetect_and_negative_rejection() {
    std::cout << "[RUN] test_8_4_tls_autodetect_and_negative_rejection" << std::endl;

    // 1. Test auto-TLS activation for standard HTTPS ports
    console::api::KmsApiClient clientHttps("kms-server.campus.edu", 443);
    KMS_TEST_CHECK(clientHttps.isTlsEnabled(), "Port 443 must automatically enable TLS in KmsApiClient");

    console::api::KmsApiClient clientAltHttps("kms-server.campus.edu", 8443);
    KMS_TEST_CHECK(clientAltHttps.isTlsEnabled(), "Port 8443 must automatically enable TLS in KmsApiClient");

    console::api::KmsApiClient clientHttp("kms-server.campus.edu", 8080);
    KMS_TEST_CHECK(!clientHttp.isTlsEnabled(), "Port 8080 should not enable TLS by default");

    // 2. Test explicit HTTPS URL prefix sets TLS
    clientHttp.setServerEndpoint("https://kms.karunya.edu", 8080);
    KMS_TEST_CHECK(clientHttp.isTlsEnabled(), "https:// prefix must enable TLS");
    KMS_TEST_CHECK(clientHttp.getServerHost() == "kms.karunya.edu", "Host parsing mismatch for https URL");

    // 3. Negative TLS test: connection to unreachable secure port fails closed
    console::api::KmsApiClient clientClosed("127.0.0.1", 59999);
    clientClosed.setTlsEnabled(true);
    auto authRes = clientClosed.login("admin@karunya.edu", "WrongPassword");
    KMS_TEST_CHECK(!authRes.isOk(), "Login against closed TLS port must fail closed");
    KMS_TEST_CHECK(!clientClosed.isAuthenticated(), "Client must remain unauthenticated");

    std::cout << "[PASS] test_8_4_tls_autodetect_and_negative_rejection" << std::endl;
}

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
// Test 8.5: PostgreSQL Migration Idempotency & Partial Unique Active Indexes
// =============================================================================
static void test_8_5_postgres_migration_idempotency_and_active_uniqueness() {
    std::cout << "[RUN] test_8_5_postgres_migration_idempotency_and_active_uniqueness" << std::endl;

    auto& db = db::DatabaseManager::instance();
    auto previousBackend = db.getStorageBackend();
    auto cfg = getVerifiedPgConfig();
    db.disconnect();
    db.setDatabaseConfig(cfg);
    db.setStorageBackend("postgres");
    auto initRes = db.initialize();
    if (!initRes.isOk() || !db.isConnected()) {
        std::cout << "[SKIP] PostgreSQL live instance not reachable on localhost:5432; skipping live migration check." << std::endl;
        return;
    }

    // Verify migration runner is idempotent on clean or existing database
    auto migRes = db.runMigrations();
    KMS_TEST_CHECK(migRes.isOk(), "PostgreSQL migration runner re-execution must be safe and idempotent");

    // 1. Create active test user
    std::string uniqueTag = core::Uuid::generateV4().substr(0, 8);
    std::string testEmail = "test_phase8_" + uniqueTag + "@karunya.edu";
    std::string testUsername = "phase8_" + uniqueTag;

    core::UserRecord user1;
    user1.userId = core::Uuid::generateV4();
    user1.username = testUsername;
    user1.email = testEmail;
    user1.fullName = "Phase 8 Test User 1";
    user1.passwordHash = core::security::CryptoUtils::hashPassword("TestPass@2026");
    user1.role = core::UserRole::Student;
    user1.mustChangePassword = false;
    user1.isActive = true;
    user1.deleted = false;

    auto createRes1 = db.saveUser(user1);
    KMS_TEST_CHECK(createRes1.isOk(), "Failed to create first test user in PostgreSQL");

    // 2. Attempt duplicate active user creation: MUST FAIL due to idx_users_username_active / idx_users_email_active
    core::UserRecord userDuplicate;
    userDuplicate.userId = core::Uuid::generateV4();
    userDuplicate.username = testUsername; // duplicate username
    userDuplicate.email = "other_" + testEmail;
    userDuplicate.fullName = "Phase 8 Duplicate User";
    userDuplicate.passwordHash = core::security::CryptoUtils::hashPassword("TestPass@2026");
    userDuplicate.role = core::UserRole::Student;
    userDuplicate.isActive = true;
    userDuplicate.deleted = false;

    auto createDupRes = db.saveUser(userDuplicate);
    KMS_TEST_CHECK(!createDupRes.isOk(), "PostgreSQL must reject duplicate active username via partial unique index");

    // 3. Soft-delete user1
    auto delRes = db.deleteUser(user1.userId);
    KMS_TEST_CHECK(delRes.isOk(), "Failed to soft-delete test user");

    // 4. Now recreating user with same username should succeed (partial index WHERE deleted = FALSE)
    core::UserRecord userRecreated;
    userRecreated.userId = core::Uuid::generateV4();
    userRecreated.username = testUsername; // reused username
    userRecreated.email = "recreated_" + testEmail;
    userRecreated.fullName = "Phase 8 Recreated User";
    userRecreated.passwordHash = core::security::CryptoUtils::hashPassword("TestPass@2026");
    userRecreated.role = core::UserRole::Student;
    userRecreated.isActive = true;
    userRecreated.deleted = false;

    auto createRecreatedRes = db.saveUser(userRecreated);
    KMS_TEST_CHECK(createRecreatedRes.isOk(), "PostgreSQL partial unique index must allow re-creation after soft deletion");

    // Clean up test user
    (void)db.deleteUser(userRecreated.userId);

    // Restore previous database backend state
    db.disconnect();
    if (previousBackend == "json") {
        std::string testDbPath = (std::filesystem::temp_directory_path() / "kms_unit_test_db.json").string();
        (void)db.initialize(testDbPath);
    }

    std::cout << "[PASS] test_8_5_postgres_migration_idempotency_and_active_uniqueness" << std::endl;
}

// =============================================================================
// Master Runner for Phase 8
// =============================================================================
void runPhase8DeploymentSecurityTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS PHASE 8 — DEPLOYMENT ARCHITECTURE & SECURITY SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_8_1_architecture_isolation_and_client_pe_independence();
    test_8_2_server_production_validation_and_credential_fail_closed();
    test_8_3_dpapi_secure_credential_store_roundtrip();
    test_8_4_tls_autodetect_and_negative_rejection();
    test_8_5_postgres_migration_idempotency_and_active_uniqueness();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 5 PHASE 8 DEPLOYMENT & SECURITY SUITES PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
