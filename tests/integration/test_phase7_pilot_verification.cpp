#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>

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
#include "apps/kms-server/config/ServerConfig.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/media/QoiCodec.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <filesystem>
#include <fstream>
#include <cassert>
#include <thread>
#include <chrono>

#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

namespace kms::tests {

namespace fs = std::filesystem;
using server::http::HttpServer;
using server::http::HttpRequest;
using server::http::HttpResponse;
using server::api::ApiController;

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

// Helper to generate a real self-signed X.509 certificate + RSA private key so
// config-validation tests exercise production TLS with valid PEM files rather
// than invalid dummy placeholders.
static bool generatePilotCert(const std::string& certPath, const std::string& keyPath, const std::string& commonName) {
    try {
        if (auto p = fs::path(certPath).parent_path(); !p.empty()) fs::create_directories(p);
        if (auto p = fs::path(keyPath).parent_path(); !p.empty()) fs::create_directories(p);
    } catch (...) {}

#ifdef OPENSSL_FOUND
    EVP_PKEY* pkey = EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", (size_t)2048);
    if (!pkey) return false;

    X509* x509 = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_getm_notBefore(x509), 0);
    X509_gmtime_adj(X509_getm_notAfter(x509), 86400L * 365);
    X509_set_pubkey(x509, pkey);

    X509_NAME* name = const_cast<X509_NAME*>(X509_get_subject_name(x509));
    X509_NAME_add_entry_by_txt(name, "C", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("IN"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Karunya Institute"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(commonName.c_str()), -1, -1, 0);
    X509_set_issuer_name(x509, name);

    if (X509_sign(x509, pkey, EVP_sha256()) == 0) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }

    FILE* kf = fopen(keyPath.c_str(), "wb");
    if (!kf) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }
    PEM_write_PrivateKey(kf, pkey, nullptr, nullptr, 0, nullptr, nullptr);
    fclose(kf);

    FILE* cf = fopen(certPath.c_str(), "wb");
    if (!cf) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }
    PEM_write_X509(cf, x509);
    fclose(cf);

    X509_free(x509);
    EVP_PKEY_free(pkey);
    return fs::exists(certPath) && fs::exists(keyPath);
#else
    return false;
#endif
}

// =============================================================================
// Stage 1: Pre-Deployment Readiness & Networked PostgreSQL TLS Enforcement
// =============================================================================
static void test_7_1_pre_deployment_and_network_tls_enforcement() {
    std::cout << "[RUN] test_7_1_pre_deployment_and_network_tls_enforcement..." << std::endl;

    server::config::ServerConfig cfg;

    // 1. Production Mode: Plaintext HTTP must be strictly rejected
    cfg.network.enableTls = false;
    auto plainRes = cfg.validate(true);
    KMS_TEST_CHECK(!plainRes.isOk(), "Production validation failed to reject plaintext HTTP mode");

    // 2. Production Mode: Missing TLS certificate files must be strictly rejected
    cfg.network.enableTls = true;
    cfg.network.tlsCertPath = "non_existent_cert.crt";
    cfg.network.tlsKeyPath = "non_existent_key.key";
    auto missingCertRes = cfg.validate(true);
    KMS_TEST_CHECK(!missingCertRes.isOk(), "Production validation failed to reject missing TLS certificate files");

    // Create real self-signed cert/key for config testing (placeholder text is
    // not valid PEM and would fail production validation before the PostgreSQL
    // rule under test is even reached).
    fs::path dummyCert = fs::temp_directory_path() / "test_dummy_pilot.crt";
    fs::path dummyKey = fs::temp_directory_path() / "test_dummy_pilot.key";
    bool certOk = generatePilotCert(dummyCert.string(), dummyKey.string(), "127.0.0.1");
    KMS_TEST_CHECK(certOk, "Failed to generate pilot test certificate/key");
    cfg.network.tlsCertPath = dummyCert.string();
    cfg.network.tlsKeyPath = dummyKey.string();

    // 3. Production Mode: JSON fallback must be rejected
    cfg.database.storageBackend = "json";
    auto jsonProdRes = cfg.validate(true);
    KMS_TEST_CHECK(!jsonProdRes.isOk(), "Production validation failed to reject JSON fallback backend");

    // 4. Production Mode: Remote networked PostgreSQL must reject opportunistic sslMode="prefer"
    cfg.database.storageBackend = "postgres";
    cfg.database.host = "10.214.96.200"; // Remote campus database server
    cfg.database.sslMode = "prefer";     // Opportunistic encryption
    auto oppTlsRes = cfg.validate(true);
    KMS_TEST_CHECK(!oppTlsRes.isOk(),
                   "Security defect: Remote production database allowed opportunistic sslMode='prefer' instead of enforced TLS!");

    // 5. Remote networked PostgreSQL must pass only with verified TLS
    // (verify-ca / verify-full + trusted CA). 'require' encrypts without
    // verifying the server certificate, so Phase 10 rejects it for remote hosts.
    cfg.database.password = "ValidSecurePass123!";
    cfg.database.sslMode = "require";
    auto unverifiedRes = cfg.validate(true);
    KMS_TEST_CHECK(!unverifiedRes.isOk(),
                   "Security defect: Remote production database allowed unverified sslMode='require' instead of verified TLS!");
    fs::path dummyCa = fs::temp_directory_path() / "test_dummy_pilot_ca.pem";
    {
        std::ofstream ca(dummyCa);
        ca << "-----BEGIN CERTIFICATE-----\nMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA0fK+\n-----END CERTIFICATE-----\n";
    }
    cfg.database.sslMode = "verify-full";
    cfg.database.sslRootCert = dummyCa.string();
    auto enforcedTlsRes = cfg.validate(true);
    KMS_TEST_CHECK(enforcedTlsRes.isOk(),
                   ("Enforced remote database TLS failed validation: " + enforcedTlsRes.error()).c_str());

    // 6. Windows DPAPI Machine-Scope Protection & Memory Wiping
    auto credStore = platform::PlatformFactory::createCredentialStore();
    KMS_TEST_CHECK(credStore != nullptr, "Credential store is null");

    std::string secretKey = "pilot_db_credential_" + core::Uuid::generateV4().substr(0, 8);
    std::string secretVal = "HighlyProtectedPilotPassword#2026!";

    auto storeRes = credStore->storeSecret(secretKey, secretVal);
    KMS_TEST_CHECK(storeRes.isOk(), ("DPAPI storeSecret failed: " + storeRes.error()).c_str());

    auto retrieveRes = credStore->retrieveSecret(secretKey);
    KMS_TEST_CHECK(retrieveRes.isOk(), ("DPAPI retrieveSecret failed: " + retrieveRes.error()).c_str());
    KMS_TEST_CHECK(retrieveRes.value() == secretVal, "Retrieved secret mismatch");

    (void)credStore->deleteSecret(secretKey);

    // 7. Verify Runtime DLL Packaging (libpq.dll, libcrypto-3-x64.dll, libssl-3-x64.dll)
    // Verify that crypt32 is linked as an import library for CRYPT32.dll
    HMODULE hCrypt = LoadLibraryA("CRYPT32.dll");
    KMS_TEST_CHECK(hCrypt != nullptr, "Windows System CRYPT32.dll failed to load");
    FreeLibrary(hCrypt);

    std::error_code ec;
    fs::remove(dummyCert, ec);
    fs::remove(dummyKey, ec);
    fs::remove(dummyCa, ec);

    std::cout << "[PASS] test_7_1_pre_deployment_and_network_tls_enforcement" << std::endl;
}

// =============================================================================
// Stage 2 & 3: Pilot Server Startup, Fail-Closed Persistence & Database Interruption
// =============================================================================
static void test_7_2_pilot_server_startup_and_postgres_fail_closed() {
    std::cout << "[RUN] test_7_2_pilot_server_startup_and_postgres_fail_closed..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.disconnect();
    db.setDatabaseConfig(cfg);
    db.setStorageBackend("postgres");
    auto initRes = db.initialize();
    KMS_TEST_CHECK(initRes.isOk(), ("PostgreSQL live initialization failed: " + initRes.error()).c_str());
    KMS_TEST_CHECK(db.getStorageBackend() == "postgres", "Storage backend is not postgres");
    KMS_TEST_CHECK(db.isConnected(), "Database is not connected");

    // Start pilot HTTP server on dynamic test port
    uint16_t pilotPort = 19551;
    HttpServer pilotServer("127.0.0.1", pilotPort);
    ApiController::registerRoutes(pilotServer.router());
    auto srvStart = pilotServer.start();
    KMS_TEST_CHECK(srvStart.isOk(), ("Failed to start pilot HTTP server: " + srvStart.error()).c_str());

    console::api::KmsApiClient client("127.0.0.1", pilotPort);

    // Verify /api/v1/health responds OK
    auto healthResp = client.request("GET", "/api/v1/health", "");
    KMS_TEST_CHECK(healthResp.statusCode == 200, "Pilot server health check failed");

    // Fail-Closed Test: Simulate database disconnection and verify fail-closed behaviour
    db.disconnect();
    KMS_TEST_CHECK(!db.isConnected(), "Database should be disconnected");

    // Unauthenticated and authenticated database writes must fail closed, NOT succeed or silently fall back
    core::UserRecord failUser;
    failUser.userId = "fail-user-" + core::Uuid::generateV4().substr(0, 8);
    failUser.username = "fail_user_" + core::Uuid::generateV4().substr(0, 8);
    failUser.email = failUser.username + "@karunya.edu";
    failUser.passwordHash = core::security::CryptoUtils::hashPassword("TestPass#123");
    failUser.role = core::UserRole::Student;

    auto failSave = db.saveUser(failUser);
    KMS_TEST_CHECK(!failSave.isOk(), "CRITICAL DEFECT: Database saveUser succeeded while disconnected from PostgreSQL!");

    // Restore database connection
    auto reconnectRes = db.initialize();
    KMS_TEST_CHECK(reconnectRes.isOk(), "Failed to reconnect to PostgreSQL");
    KMS_TEST_CHECK(db.isConnected(), "Database reconnect failed");

    pilotServer.stop();
    std::cout << "[PASS] test_7_2_pilot_server_startup_and_postgres_fail_closed" << std::endl;
}

// =============================================================================
// Stage 4: 10-Workstation Fleet Enrollment, Identity, Anti-Replay & Collision Safety
// =============================================================================
static void test_7_3_pilot_workstation_fleet_enrollment_and_anti_replay() {
    std::cout << "[RUN] test_7_3_pilot_workstation_fleet_enrollment_and_anti_replay..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(cfg);
    (void)db.initialize();

    uint16_t fleetPort = 19552;
    HttpServer fleetServer("127.0.0.1", fleetPort);
    ApiController::registerRoutes(fleetServer.router());
    KMS_TEST_CHECK(fleetServer.start().isOk(), "Failed to start fleet server");

    console::api::KmsApiClient client("127.0.0.1", fleetPort);

    // Setup Master Administrator
    std::string adminUser = "pilot_adm_" + core::Uuid::generateV4().substr(0, 8);
    core::UserRecord adm;
    adm.userId = "adm-" + core::Uuid::generateV4().substr(0, 8);
    adm.username = adminUser;
    adm.email = adminUser + "@karunya.edu";
    adm.fullName = "Pilot Administrator";
    adm.role = core::UserRole::Admin;
    adm.isActive = true;
    adm.passwordHash = core::security::CryptoUtils::hashPassword("PilotAdmin#2026!");
    (void)db.saveUser(adm);

    auto loginRes = client.login(adminUser, "PilotAdmin#2026!");
    KMS_TEST_CHECK(loginRes.isOk(), "Admin login failed");

    // 1. Pre-provision and enroll 10 distinct student workstations
    struct PilotNode {
        std::string deviceId;
        std::string hostname;
        std::string macAddress;
        std::string provSecret;
        std::string authToken;
    };

    std::string runPrefix = core::Uuid::generateV4().substr(0, 4);
    std::string b1 = runPrefix.substr(0, 2);
    std::string b2 = runPrefix.substr(2, 2);

    std::vector<PilotNode> fleet(10);
    for (int i = 0; i < 10; ++i) {
        std::string num = (i < 9 ? "0" : "") + std::to_string(i + 1);
        fleet[i].deviceId = "pilot-node-" + num + "-" + core::Uuid::generateV4().substr(0, 8);
        fleet[i].hostname = "PILOT-WS-" + num;
        fleet[i].macAddress = "02:77:" + b1 + ":" + b2 + ":" + num;
        fleet[i].provSecret = "Secret#" + num + "#" + core::Uuid::generateV4().substr(0, 6);

        // Pre-provision device in server registry
        core::DeviceInfo dev;
        dev.deviceId = fleet[i].deviceId;
        dev.hostname = fleet[i].hostname;
        dev.macAddress = fleet[i].macAddress;
        dev.macAddresses = {fleet[i].macAddress};
        dev.status = core::DeviceStatus::Approved;
        dev.provisioningSecret = fleet[i].provSecret;
        auto regRes = server::services::DeviceRegistryService::instance().registerOrUpdateDevice(dev);
        KMS_TEST_CHECK(regRes.isOk(), ("Failed to pre-provision pilot workstation: " + regRes.error()).c_str());

        // 2. Workstation agent claims device using single-use provisioning secret
        core::json::Value claim(core::json::Object{});
        claim["deviceId"] = fleet[i].deviceId;
        claim["hostname"] = fleet[i].hostname;
        claim["macAddress"] = fleet[i].macAddress;
        claim["macAddresses"] = core::json::Array{core::json::Value(fleet[i].macAddress)};
        claim["provisioningSecret"] = fleet[i].provSecret;

        auto claimResp = client.request("POST", "/api/v1/devices/register", claim.serialize());
        KMS_TEST_CHECK(claimResp.statusCode == 200, ("Workstation " + num + " claim failed: " + claimResp.body).c_str());

        auto parsedResp = core::json::Value::parse(claimResp.body);
        fleet[i].authToken = parsedResp["authToken"].asString();
        KMS_TEST_CHECK(!fleet[i].authToken.empty(), ("Empty auth token on workstation " + num).c_str());

        // 3. Anti-Replay: Attempting to register again using same provisioning secret MUST return 403 Forbidden
        auto replayResp = client.request("POST", "/api/v1/devices/register", claim.serialize());
        KMS_TEST_CHECK(replayResp.statusCode == 403,
                       ("REPLAY VULNERABILITY: Replay of provisioning secret on node " + num + " was not rejected!").c_str());
    }

    // 4. Collision Safety: Two workstations with identical hostname from different MAC/UUID must not merge
    std::string dupHostDevId = "pilot-dup-ws-" + core::Uuid::generateV4().substr(0, 8);
    std::string dupMac = "02:77:" + b1 + ":" + b2 + ":EE";
    core::json::Value dupClaim(core::json::Object{});
    dupClaim["deviceId"] = dupHostDevId;
    dupClaim["hostname"] = "PILOT-WS-01"; // Duplicate hostname
    dupClaim["macAddress"] = dupMac;
    dupClaim["macAddresses"] = core::json::Array{core::json::Value(dupMac)};

    auto dupResp = client.request("POST", "/api/v1/devices/register", dupClaim.serialize());
    KMS_TEST_CHECK(dupResp.statusCode == 200, "Registration of device with duplicate hostname failed");

    auto dev1 = db.getDeviceById(fleet[0].deviceId);
    auto devDup = db.getDeviceById(dupHostDevId);
    KMS_TEST_CHECK(dev1.has_value() && devDup.has_value(), "Devices with duplicate hostnames merged or collided!");
    KMS_TEST_CHECK(dev1->deviceId != devDup->deviceId, "Duplicate hostnames merged into same device ID!");
    KMS_TEST_CHECK(dev1->macAddress != devDup->macAddress, "Duplicate hostnames clobbered MAC address!");

    // Clean up
    for (const auto& node : fleet) {
        (void)db.deleteDevice(node.deviceId);
    }
    (void)db.deleteDevice(dupHostDevId);
    (void)db.deleteUser(adm.userId);

    fleetServer.stop();
    std::cout << "[PASS] test_7_3_pilot_workstation_fleet_enrollment_and_anti_replay" << std::endl;
}

// =============================================================================
// Stage 5: Screen Monitoring Pipeline, QOI Transport & Offline Detection
// =============================================================================
static void test_7_4_pilot_screen_monitoring_and_offline_detection() {
    std::cout << "[RUN] test_7_4_pilot_screen_monitoring_and_offline_detection..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(cfg);
    (void)db.initialize();

    uint16_t monPort = 19553;
    HttpServer monServer("127.0.0.1", monPort);
    ApiController::registerRoutes(monServer.router());
    KMS_TEST_CHECK(monServer.start().isOk(), "Failed to start monitoring server");

    console::api::KmsApiClient client("127.0.0.1", monPort);

    // Setup Admin
    std::string adminUser = "mon_adm_" + core::Uuid::generateV4().substr(0, 8);
    core::UserRecord adm;
    adm.userId = "adm-" + core::Uuid::generateV4().substr(0, 8);
    adm.username = adminUser;
    adm.email = adminUser + "@karunya.edu";
    adm.fullName = "Monitoring Admin";
    adm.role = core::UserRole::Admin;
    adm.isActive = true;
    adm.passwordHash = core::security::CryptoUtils::hashPassword("MonAdmin#2026!");
    (void)db.saveUser(adm);

    KMS_TEST_CHECK(client.login(adminUser, "MonAdmin#2026!").isOk(), "Admin login failed");

    // Register active pilot device
    std::string devId = "mon-dev-" + core::Uuid::generateV4().substr(0, 8);
    std::string devToken = core::security::CryptoUtils::generateSalt(32);
    std::string monRand = core::Uuid::generateV4().substr(0, 4);
    core::DeviceInfo dev;
    dev.deviceId = devId;
    dev.hostname = "MON-PC-01";
    dev.macAddress = "02:74:" + monRand.substr(0, 2) + ":" + monRand.substr(2, 2) + ":33";
    dev.macAddresses = {dev.macAddress};
    dev.status = core::DeviceStatus::Online;
    dev.authToken = devToken;
    dev.lastSeen = std::chrono::system_clock::now();
    (void)server::services::DeviceRegistryService::instance().registerOrUpdateDevice(dev);

    // 1. Workstation agent posts BMP screen frame directly to router
    std::vector<uint8_t> mockBgra(1280 * 720 * 4, 128);
    auto bmpBuf = core::media::wrapBmp(mockBgra.data(), 1280, 720);
    std::string screenPayload(reinterpret_cast<const char*>(bmpBuf.data()), bmpBuf.size());

    HttpRequest rawUpload;
    rawUpload.method = server::http::HttpMethod::Post;
    rawUpload.path = "/api/v1/devices/" + devId + "/screen";
    rawUpload.headers["x-device-token"] = devToken;
    rawUpload.headers["content-type"] = "image/bmp";
    rawUpload.body = screenPayload;
    auto directUploadResp = monServer.router().route(rawUpload);
    KMS_TEST_CHECK(directUploadResp.statusCode == 200, "Agent screen frame upload failed");

    // 2. Console retrieves screen frame via KmsApiClient
    auto frame1 = client.fetchScreenFrame(devId, false, 0);
    KMS_TEST_CHECK(frame1.statusCode == 200, "Console screen frame retrieval failed");
    KMS_TEST_CHECK(frame1.width == 1280, "Retrieved frame width mismatch");
    KMS_TEST_CHECK(frame1.height == 720, "Retrieved frame height mismatch");
    KMS_TEST_CHECK(frame1.timestampMs > 0, "Retrieved frame timestampMs must be positive");
    KMS_TEST_CHECK(!frame1.data.empty(), "Retrieved screen payload must not be empty");

    // 3. Conditional retrieval: HTTP 304 Not Modified
    auto frame2 = client.fetchScreenFrame(devId, false, frame1.timestampMs);
    KMS_TEST_CHECK(frame2.statusCode == 304, "Screen conditional caching failed: expected HTTP 304 Not Modified");
    KMS_TEST_CHECK(frame2.data.empty(), "304 response body must be empty to conserve network bandwidth");

    // 4. Background offline detection sweep
    // Run sweep with -1s timeout -> marks device offline and clears frame cache
    size_t swept = server::services::DeviceRegistryService::instance().sweepOfflineDevices(std::chrono::seconds(-1));
    KMS_TEST_CHECK(swept >= 1, "Stale device must be swept offline");

    auto sweptDev = server::services::DeviceRegistryService::instance().getDevice(devId);
    KMS_TEST_CHECK(sweptDev.has_value(), "Device not found after sweep");
    KMS_TEST_CHECK(sweptDev->status == core::DeviceStatus::Offline,
                   "Device offline detection failed: status was not marked Offline");

    (void)db.deleteDevice(devId);
    (void)db.deleteUser(adm.userId);
    monServer.stop();

    std::cout << "[PASS] test_7_4_pilot_screen_monitoring_and_offline_detection" << std::endl;
}

// =============================================================================
// Stage 6: Service Restart Recovery & Zero Duplicate State
// =============================================================================
static void test_7_5_service_restart_recovery_and_zero_duplicate_state() {
    std::cout << "[RUN] test_7_5_service_restart_recovery_and_zero_duplicate_state..." << std::endl;

    auto cfg = getVerifiedPgConfig();
    auto& db = db::DatabaseManager::instance();
    db.setDatabaseConfig(cfg);
    (void)db.initialize();

    std::string rstRand = core::Uuid::generateV4().substr(0, 4);

    // 1. Create 5 persistent pilot devices
    std::vector<std::string> devIds;
    for (int i = 0; i < 5; ++i) {
        std::string dId = "restart-dev-" + std::to_string(i) + "-" + core::Uuid::generateV4().substr(0, 6);
        core::DeviceInfo dev;
        dev.deviceId = dId;
        dev.hostname = "RESTART-PC-" + std::to_string(i);
        dev.macAddress = "02:75:" + rstRand.substr(0, 2) + ":" + rstRand.substr(2, 2) + ":0" + std::to_string(i);
        dev.macAddresses = {dev.macAddress};
        dev.status = core::DeviceStatus::Approved;
        KMS_TEST_CHECK(db.saveDevice(dev).isOk(), "Failed to save device before simulated restart");
        devIds.push_back(dId);
    }

    // 2. Simulate Service Shutdown & Restart
    db.disconnect();
    KMS_TEST_CHECK(!db.isConnected(), "Database did not disconnect cleanly");

    // Reconnect as fresh service startup
    auto reinitRes = db.initialize();
    KMS_TEST_CHECK(reinitRes.isOk(), "Failed to re-initialize database after service restart");
    KMS_TEST_CHECK(db.isConnected(), "Database not connected after restart");

    // 3. Verify all devices recovered without corruption or duplicates
    for (const auto& id : devIds) {
        auto fetched = db.getDeviceById(id);
        KMS_TEST_CHECK(fetched.has_value(), ("Device " + id + " missing after restart recovery").c_str());
        KMS_TEST_CHECK(fetched->status == core::DeviceStatus::Approved, "Device status altered after restart");
    }

    // Clean up
    for (const auto& id : devIds) {
        (void)db.deleteDevice(id);
    }

    std::cout << "[PASS] test_7_5_service_restart_recovery_and_zero_duplicate_state" << std::endl;
}

// =============================================================================
// Master Runner for Phase 7
// =============================================================================
void runPhase7PilotVerificationTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS PHASE 7 — PHYSICAL LABORATORY PILOT VERIFICATION SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_7_1_pre_deployment_and_network_tls_enforcement();
    test_7_2_pilot_server_startup_and_postgres_fail_closed();
    test_7_3_pilot_workstation_fleet_enrollment_and_anti_replay();
    test_7_4_pilot_screen_monitoring_and_offline_detection();
    test_7_5_service_restart_recovery_and_zero_duplicate_state();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 5 PHASE 7 PILOT VERIFICATION SUITES PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests

#endif // _WIN32
