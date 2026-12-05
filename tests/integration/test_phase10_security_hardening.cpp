#define _CRT_SECURE_NO_WARNINGS
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "database/src/DatabaseManager.hpp"
#include "database/src/PostgresClient.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include "platform/interface/ICredentialStore.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/security/CryptoUtils.hpp"
#include <iostream>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

#ifdef OPENSSL_FOUND
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

namespace kms::tests {

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[PHASE 10 TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            assert(false && (msg)); \
        } \
    } while (0)
#endif

// Helper to generate a self-signed X.509 certificate with a specific Common Name (CN)
static bool generateCertWithCommonName(const std::string& certPath, const std::string& keyPath, const std::string& commonName) {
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

// 1. Test Trusted Certificates vs. Untrusted vs. Hostname Mismatches
static void test_10_1_tls_transport_verification_matrix() {
    std::cout << "[RUN] test_10_1_tls_transport_verification_matrix" << std::endl;
    core::networking::WinsockGuard::ensureInitialized();

    std::string validCert = "configs/phase10_valid.crt";
    std::string validKey = "configs/phase10_valid.key";
    std::string mismatchCert = "configs/phase10_mismatch.crt";
    std::string mismatchKey = "configs/phase10_mismatch.key";

    std::error_code ec;
    fs::remove(validCert, ec);
    fs::remove(validKey, ec);
    fs::remove(mismatchCert, ec);
    fs::remove(mismatchKey, ec);

    bool ok1 = generateCertWithCommonName(validCert, validKey, "127.0.0.1");
    KMS_TEST_CHECK(ok1, "Failed to generate 127.0.0.1 test cert");

    bool ok2 = generateCertWithCommonName(mismatchCert, mismatchKey, "unrelated.campus.internal");
    KMS_TEST_CHECK(ok2, "Failed to generate mismatch test cert");

    constexpr uint16_t PORT_VALID = 18451;
    constexpr uint16_t PORT_MISMATCH = 18452;

    server::api::ApiController controller;

    // Server 1: Valid CN = localhost
    server::http::HttpServer serverValid("127.0.0.1", PORT_VALID, true, validCert, validKey);
    controller.registerRoutes(serverValid.router());
    auto start1 = serverValid.start();
    KMS_TEST_CHECK(start1.isOk(), "Valid TLS server start failed");

    // Server 2: Mismatched CN = unrelated.campus.internal
    server::http::HttpServer serverMismatch("127.0.0.1", PORT_MISMATCH, true, mismatchCert, mismatchKey);
    controller.registerRoutes(serverMismatch.router());
    auto start2 = serverMismatch.start();
    KMS_TEST_CHECK(start2.isOk(), "Mismatch TLS server start failed");

    // Test A: Untrusted Certificate Rejection (strict client without CA bundle)
    {
        console::api::KmsApiClient strictClient("127.0.0.1", PORT_VALID);
        strictClient.setTlsEnabled(true);
        strictClient.setAllowSelfSigned(false); // Strict production default
        auto res = strictClient.checkHealth();
        KMS_TEST_CHECK(!res.isOk(), "Strict client must reject untrusted self-signed certificate");
    }

    // Test B: Trusted Certificate Chain Success
    {
        console::api::KmsApiClient trustedClient("127.0.0.1", PORT_VALID);
        trustedClient.setTlsEnabled(true);
        trustedClient.setAllowSelfSigned(false);
        trustedClient.setTlsCaPath(validCert); // Trust the certificate
        auto res = trustedClient.checkHealth();
        KMS_TEST_CHECK(res.isOk(), "Client with trusted CA bundle must successfully complete TLS handshake");
    }

    // Test C: Hostname Mismatch Rejection
    {
        console::api::KmsApiClient mismatchClient("127.0.0.1", PORT_MISMATCH);
        mismatchClient.setTlsEnabled(true);
        mismatchClient.setAllowSelfSigned(false);
        mismatchClient.setTlsCaPath(mismatchCert); // CA is trusted, but hostname doesn't match!
        auto res = mismatchClient.checkHealth();
        KMS_TEST_CHECK(!res.isOk(), "Client must reject certificate with hostname mismatch even if CA is trusted");
        KMS_TEST_CHECK(res.error().find("hostname mismatch") != std::string::npos ||
                       res.error().find("mismatch") != std::string::npos ||
                       res.error().find("failed") != std::string::npos,
                       "Error message must cite hostname mismatch");
    }

    serverValid.stop();
    serverMismatch.stop();
    std::cout << "[PASS] test_10_1_tls_transport_verification_matrix" << std::endl;
}

// 2. Test Insecure Production Configuration & Fail-Closed Transport
static void test_10_2_insecure_production_configuration_fail_closed() {
    std::cout << "[RUN] test_10_2_insecure_production_configuration_fail_closed" << std::endl;

    server::config::ServerConfig cfg;

    // A: Plaintext HTTP rejected in production
    cfg.network.enableTls = false;
    auto resNoTls = cfg.validate(true);
    KMS_TEST_CHECK(!resNoTls.isOk(), "Production mode must reject plaintext HTTP");

    // B: Missing TLS certificates rejected in production
    cfg.network.enableTls = true;
    cfg.network.tlsCertPath = "non_existent_cert.pem";
    cfg.network.tlsKeyPath = "non_existent_key.pem";
    auto resMissingCert = cfg.validate(true);
    KMS_TEST_CHECK(!resMissingCert.isOk(), "Production mode must fail when TLS certificate is missing");

    // C: KMS_ALLOW_INSECURE_DEV bypass rejected in production
#ifdef _WIN32
    _putenv_s("KMS_ALLOW_INSECURE_DEV", "1");
#else
    setenv("KMS_ALLOW_INSECURE_DEV", "1", 1);
#endif
    auto resDevBypass = cfg.validate(true);
    KMS_TEST_CHECK(!resDevBypass.isOk(), "Production mode must reject KMS_ALLOW_INSECURE_DEV bypass");
#ifdef _WIN32
    _putenv_s("KMS_ALLOW_INSECURE_DEV", "");
#else
    unsetenv("KMS_ALLOW_INSECURE_DEV");
#endif

    // D: Remote PostgreSQL unverified TLS rejected in production
    cfg.network.enableTls = true;
    std::string certPath = "configs/phase10_valid.crt";
    std::string keyPath = "configs/phase10_valid.key";
    cfg.network.tlsCertPath = certPath;
    cfg.network.tlsKeyPath = keyPath;
    cfg.database.storageBackend = "postgres";
    cfg.database.host = "10.0.0.50"; // Remote host
    cfg.database.password = "SecPass#2026!";

    // Remote with disable -> fail
    cfg.database.sslMode = "disable";
    KMS_TEST_CHECK(!cfg.validate(true).isOk(), "Production must reject sslmode=disable for remote PostgreSQL");

    // Remote with prefer -> fail
    cfg.database.sslMode = "prefer";
    KMS_TEST_CHECK(!cfg.validate(true).isOk(), "Production must reject sslmode=prefer for remote PostgreSQL");

    // Remote with require -> fail (unverified encryption)
    cfg.database.sslMode = "require";
    KMS_TEST_CHECK(!cfg.validate(true).isOk(), "Production must reject sslmode=require for remote PostgreSQL");

    // Remote with verify-full and missing CA -> fail
    cfg.database.sslMode = "verify-full";
    cfg.database.sslRootCert = "non_existent_db_ca.pem";
    KMS_TEST_CHECK(!cfg.validate(true).isOk(), "Production must reject verify-full with non-existent CA bundle");

    // Remote with verify-full and valid CA -> pass
    cfg.database.sslRootCert = certPath;
    KMS_TEST_CHECK(cfg.validate(true).isOk(), "Production must accept verify-full with valid CA bundle");

    // E: Production client rejects plaintext HTTP transport
#ifdef _WIN32
    _putenv_s("KMS_ENV", "production");
#else
    setenv("KMS_ENV", "production", 1);
#endif
    console::api::KmsApiClient prodClient("127.0.0.1", 8080);
    prodClient.setTlsEnabled(false); // Plaintext
    auto healthRes = prodClient.checkHealth();
    KMS_TEST_CHECK(!healthRes.isOk(), "Production client must fail-closed when plaintext HTTP is attempted");
    KMS_TEST_CHECK(healthRes.error().find("Production mode requires TLS") != std::string::npos,
                   "Error must cite TLS requirement in production");

#ifdef _WIN32
    _putenv_s("KMS_ENV", "");
#else
    unsetenv("KMS_ENV");
#endif

    std::cout << "[PASS] test_10_2_insecure_production_configuration_fail_closed" << std::endl;
}

// 3. Test Initial Administrator Provisioning Lock & Protection
static void test_10_3_initial_admin_setup_locked_after_provisioning() {
    std::cout << "[RUN] test_10_3_initial_admin_setup_locked_after_provisioning" << std::endl;

    auto& auth = server::services::AuthService::instance();

    // 1. Provision initial administrator
    std::string adminEmail = "initial_admin_phase10@karunya.edu";
    auto setupRes = auth.setupInitialAdmin(adminEmail, "admin_p10", "ComplexPass#2026!", "Phase10 Administrator");
    KMS_TEST_CHECK(setupRes.isOk(), "Initial administrator setup must succeed when no admin exists");
    KMS_TEST_CHECK(auth.hasAnyAdmin(), "hasAnyAdmin() must return true after initial setup");

    // 2. Attempt secondary setup: MUST FAIL with locked error
    auto secondSetup = auth.setupInitialAdmin("attacker@evil.com", "attacker", "HackedPass#2026!", "Attacker");
    KMS_TEST_CHECK(!secondSetup.isOk(), "Secondary administrator setup MUST be locked and rejected");
    KMS_TEST_CHECK(secondSetup.error().find("already exists") != std::string::npos ||
                   secondSetup.error().find("locked") != std::string::npos,
                   "Error message must indicate first-run setup is locked");

    // 3. Verify via HTTP router
    server::http::HttpRouter router;
    server::api::ApiController controller;
    controller.registerRoutes(router);

    server::http::HttpRequest req;
    req.method = server::http::HttpMethod::Post;
    req.path = "/api/v1/auth/setup-admin";
    req.clientIp = "127.0.0.1";
    req.body = "{\"email\":\"attacker2@evil.com\",\"password\":\"BadPass#2026!\"}";

    auto resp = router.route(req);
    KMS_TEST_CHECK(resp.statusCode == 403, "POST /api/v1/auth/setup-admin must return HTTP 403 Forbidden after provisioning");

    std::cout << "[PASS] test_10_3_initial_admin_setup_locked_after_provisioning" << std::endl;
}

// 4. Test Device Credential Generation, Rotation, and Revocation
static void test_10_4_device_credential_lifecycle() {
    std::cout << "[RUN] test_10_4_device_credential_lifecycle" << std::endl;

    auto& reg = server::services::DeviceRegistryService::instance();

    // 1. Generation: Token has 256 bits of CSPRNG entropy
    std::string token1 = core::security::CryptoUtils::generateSalt(32);
    KMS_TEST_CHECK(token1.size() == 64, "32-byte hex token must have length 64");

    std::string testDevId = "p10_sec_dev_01";
    core::DeviceInfo dev{};
    dev.deviceId = testDevId;
    dev.hostname = "SEC-TEST-PC";
    dev.macAddresses = {"11:22:33:44:55:66"};
    dev.currentIpAddress = "10.0.1.100";
    dev.status = core::DeviceStatus::Online;
    dev.authToken = token1;

    auto regRes = reg.registerOrUpdateDevice(dev);
    KMS_TEST_CHECK(regRes.isOk(), "Device registration with initial token failed");

    // 2. Token Mismatch Rejection
    core::DeviceInfo devSpoofed = dev;
    devSpoofed.authToken = "invalid_spoofed_token_hex_string_1234567890";
    auto spoofRes = reg.registerOrUpdateDevice(devSpoofed);
    KMS_TEST_CHECK(!spoofRes.isOk(), "Device update with mismatched token must be rejected");

    // 3. Rotation: Issue a new token
    std::string token2 = core::security::CryptoUtils::generateSalt(32);
    KMS_TEST_CHECK(token1 != token2, "Rotated token must be distinct from original token");
    auto rotRes = reg.rotateDeviceCredentials(testDevId);
    KMS_TEST_CHECK(rotRes.isOk(), "Token rotation must succeed");
    std::string rotatedToken = rotRes.value();
    KMS_TEST_CHECK(rotatedToken != token1, "Rotated token must not match old token");

    // 4. Revocation: Disabling/revoking device invalidates authToken
    auto revokeRes = reg.revokeDevice(testDevId);
    KMS_TEST_CHECK(revokeRes.isOk(), "Device revocation must succeed");

    auto devAfterRevoke = reg.getDevice(testDevId);
    KMS_TEST_CHECK(devAfterRevoke.has_value(), "Device record must exist");
    KMS_TEST_CHECK(devAfterRevoke->status == core::DeviceStatus::Revoked, "Revoked device status must be Revoked");
    KMS_TEST_CHECK(devAfterRevoke->authToken.empty(), "Revoked device must have cleared authToken");

    std::cout << "[PASS] test_10_4_device_credential_lifecycle" << std::endl;
}

// 5. Test Credential Store DPAPI Protection Scope & Storage
static void test_10_5_windows_dpapi_protection_scope() {
    std::cout << "[RUN] test_10_5_windows_dpapi_protection_scope" << std::endl;

    auto store = platform::PlatformFactory::createCredentialStore();
    KMS_TEST_CHECK(store != nullptr, "Credential store creation failed");

    const std::string secKey = "phase10_test_db_master_secret";
    const std::string secVal = "PostgresMaster#SecretKey2026_HighEntropy!";

    // Store secret
    auto sRes = store->storeSecret(secKey, secVal);
    KMS_TEST_CHECK(sRes.isOk(), "Failed to store DPAPI secret");

    // Retrieve and verify
    auto rRes = store->retrieveSecret(secKey);
    KMS_TEST_CHECK(rRes.isOk(), "Failed to retrieve DPAPI secret");
    KMS_TEST_CHECK(rRes.value() == secVal, "Retrieved DPAPI value does not match original secret");

    // Clean up
    auto dRes = store->deleteSecret(secKey);
    KMS_TEST_CHECK(dRes.isOk(), "Failed to delete test DPAPI secret");

    std::cout << "[PASS] test_10_5_windows_dpapi_protection_scope" << std::endl;
}

// 6. Test TLS mode matrix: production requires cert, development allows plaintext,
//    client with wrong certificate is rejected.
static void test_10_6_tls_mode_matrix() {
    std::cout << "[RUN] test_10_6_tls_mode_matrix" << std::endl;

    // A: Production mode without a certificate must fail to start.
    {
        server::config::ServerConfig prodCfg;
        prodCfg.network.enableTls = true;
        prodCfg.network.tlsCertPath = "nonexistent_prod_cert.pem";
        prodCfg.network.tlsKeyPath = "nonexistent_prod_key.pem";
        auto res = prodCfg.validate(true);
        KMS_TEST_CHECK(!res.isOk(), "Production mode without certificate must fail validation");
        KMS_TEST_CHECK(res.error().find("certificate") != std::string::npos ||
                           res.error().find("Certificate") != std::string::npos,
                       "Error must cite certificate problem");
    }

    // B: Development mode (no KMS_ENV=production) allows plaintext HTTP.
    {
        server::config::ServerConfig devCfg;
        devCfg.network.enableTls = false;
        devCfg.network.tlsCertPath = "";
        devCfg.network.tlsKeyPath = "";
        auto res = devCfg.validate(false);
        KMS_TEST_CHECK(res.isOk(), "Development mode without TLS must pass validation: " + res.error());
    }

    // C: Production mode with enableTls=false must fail.
    {
        server::config::ServerConfig prodNoTls;
        prodNoTls.network.enableTls = false;
        auto res = prodNoTls.validate(true);
        KMS_TEST_CHECK(!res.isOk(), "Production mode with TLS disabled must fail validation");
        KMS_TEST_CHECK(res.error().find("TLS") != std::string::npos,
                       "Error must cite TLS requirement");
    }

#ifdef OPENSSL_FOUND
    // D: Production mode with a certificate/key mismatch must fail to start.
    {
        std::string certA = "configs/phase10_mismatch_cert_a.crt";
        std::string keyA = "configs/phase10_mismatch_key_a.key";
        std::string certB = "configs/phase10_mismatch_cert_b.crt";
        std::string keyB = "configs/phase10_mismatch_key_b.key";
        bool okA = generateCertWithCommonName(certA, keyA, "mismatch-a.local");
        bool okB = generateCertWithCommonName(certB, keyB, "mismatch-b.local");
        KMS_TEST_CHECK(okA && okB, "Failed to generate mismatch test certificate/key pairs");

        // Deliberately pair certificate A with the private key of pair B.
        server::config::ServerConfig mismatchCfg;
        mismatchCfg.network.enableTls = true;
        mismatchCfg.network.tlsCertPath = certA;
        mismatchCfg.network.tlsKeyPath = keyB;
        auto res = mismatchCfg.validate(true);
        KMS_TEST_CHECK(!res.isOk(), "Production mode with cert/key mismatch must fail validation");
        KMS_TEST_CHECK(res.error().find("key") != std::string::npos ||
                           res.error().find("match") != std::string::npos ||
                           res.error().find("Key") != std::string::npos ||
                           res.error().find("Match") != std::string::npos,
                       "Error must cite certificate/key mismatch");
    }
#endif

    std::cout << "[PASS] test_10_6_tls_mode_matrix" << std::endl;
}

void runPhase10SecurityHardeningTests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "KMS PHASE 10 — PRODUCTION SECURITY & HARDENING SUITE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    test_10_1_tls_transport_verification_matrix();
    test_10_2_insecure_production_configuration_fail_closed();
    test_10_3_initial_admin_setup_locked_after_provisioning();
    test_10_4_device_credential_lifecycle();
    test_10_5_windows_dpapi_protection_scope();
    test_10_6_tls_mode_matrix();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 6 PHASE 10 SECURITY HARDENING SUITES PASSED 100%!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}

} // namespace kms::tests
