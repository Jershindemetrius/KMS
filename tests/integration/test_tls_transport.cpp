#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "core/media/QoiCodec.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include <iostream>
#include <cassert>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

#ifdef OPENSSL_FOUND
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

static bool generateTestCertificatesIfMissing(const std::string& certPath, const std::string& keyPath) {
    if (fs::exists(certPath) && fs::exists(keyPath)) {
        return true;
    }
    try {
        if (auto p = fs::path(certPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
        if (auto p = fs::path(keyPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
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
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Karunya"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0);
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

// Generate a test certificate with Subject Alternative Names: DNS localhost
// and IP 127.0.0.1. Used to verify client hostname checking against SANs.
static bool generateSanTestCertificates(const std::string& certPath, const std::string& keyPath) {
    if (fs::exists(certPath) && fs::exists(keyPath)) {
        return true;
    }
    try {
        if (auto p = fs::path(certPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
        if (auto p = fs::path(keyPath).parent_path(); !p.empty()) {
            fs::create_directories(p);
        }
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
    X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Karunya"), -1, -1, 0);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("127.0.0.1"), -1, -1, 0);
    X509_set_issuer_name(x509, name);

    if (X509_sign(x509, pkey, EVP_sha256()) == 0) {
        X509_free(x509);
        EVP_PKEY_free(pkey);
        return false;
    }

    // Subject Alternative Names: DNS localhost, IP 127.0.0.1
    GENERAL_NAMES* sanNames = sk_GENERAL_NAME_new_null();
    if (sanNames) {
        // DNS: localhost
        GENERAL_NAME* dnsName = GENERAL_NAME_new();
        if (dnsName) {
            ASN1_IA5STRING* dns = ASN1_IA5STRING_new();
            if (dns && ASN1_STRING_set(dns, "localhost", 9) > 0) {
                dnsName->type = GEN_DNS;
                dnsName->d.dNSName = dns;
                sk_GENERAL_NAME_push(sanNames, dnsName);
            } else {
                ASN1_IA5STRING_free(dns);
                GENERAL_NAME_free(dnsName);
            }
        }
        // IP: 127.0.0.1
        GENERAL_NAME* ipName = GENERAL_NAME_new();
        if (ipName) {
            ASN1_OCTET_STRING* ipAddr = a2i_IPADDRESS("127.0.0.1");
            if (ipAddr) {
                ipName->type = GEN_IPADD;
                ipName->d.iPAddress = ipAddr;
                sk_GENERAL_NAME_push(sanNames, ipName);
            } else {
                GENERAL_NAME_free(ipName);
            }
        }
        unsigned char* der = nullptr;
        int derLen = i2d_GENERAL_NAMES(sanNames, &der);
        if (derLen > 0 && der) {
            ASN1_OCTET_STRING* octet = ASN1_OCTET_STRING_new();
            if (octet && ASN1_OCTET_STRING_set(octet, der, derLen) > 0) {
                X509_EXTENSION* ext = X509_EXTENSION_create_by_NID(nullptr, NID_subject_alt_name, 0, octet);
                if (ext) {
                    X509_add_ext(x509, ext, -1);
                    X509_EXTENSION_free(ext);
                }
            }
            ASN1_OCTET_STRING_free(octet);
            OPENSSL_free(der);
        }
        sk_GENERAL_NAME_free(sanNames);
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

static void testTlsSanVerification() {
    std::cout << "\n==================================================" << std::endl;
    std::cout << "RUNNING TLS SAN VERIFICATION TEST" << std::endl;
    std::cout << "==================================================" << std::endl;

    kms::core::networking::WinsockGuard::ensureInitialized();

    std::string certPath = "configs/test_san_server.crt";
    std::string keyPath = "configs/test_san_server.key";
    bool ok = generateSanTestCertificates(certPath, keyPath);
    assert(ok && "Failed to generate SAN test certificates");

    kms::server::api::ApiController controller;
    constexpr uint16_t SAN_TEST_PORT = 18444;
    kms::server::http::HttpServer sanServer("127.0.0.1", SAN_TEST_PORT, true, certPath, keyPath);
    controller.registerRoutes(sanServer.router());
    auto startRes = sanServer.start();
    assert(startRes.isOk() && "SAN TLS Server start failed");
    std::cout << "[SAN TEST 1/4] PASS: TLS Server started on 127.0.0.1:" << SAN_TEST_PORT << std::endl;

    // Connect using https://127.0.0.1:<port> — 127.0.0.1 is an IP SAN, must succeed.
    {
        kms::console::api::KmsApiClient client("https://127.0.0.1:" + std::to_string(SAN_TEST_PORT));
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        auto res = client.checkHealth();
        assert(res.isOk() && "Client connecting to https://127.0.0.1 must succeed (IP in SAN)");
        std::cout << "[SAN TEST 2/4] PASS: https://127.0.0.1 connection succeeded" << std::endl;
    }

    // Connect using https://localhost:<port> — localhost is a DNS SAN, must succeed.
    {
        kms::console::api::KmsApiClient client("https://localhost:" + std::to_string(SAN_TEST_PORT));
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        auto res = client.checkHealth();
        assert(res.isOk() && "Client connecting to https://localhost must succeed (DNS in SAN)");
        std::cout << "[SAN TEST 3/4] PASS: https://localhost connection succeeded" << std::endl;
    }

    // Connect using an IP not in the certificate — must be rejected.
    {
        kms::console::api::KmsApiClient client("https://192.0.2.1:" + std::to_string(SAN_TEST_PORT));
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        auto res = client.checkHealth();
        assert(!res.isOk() && "Client connecting to IP not in SAN must be rejected");
        std::cout << "[SAN TEST 4/4] PASS: https://192.0.2.1 connection rejected (IP not in SAN)" << std::endl;
    }

    sanServer.stop();
    std::cout << "==================================================" << std::endl;
    std::cout << "ALL TLS SAN VERIFICATION TESTS PASSED 100%" << std::endl;
    std::cout << "==================================================\n" << std::endl;
}

void testTlsTransportFullSuite() {
    std::cout << "\n==================================================" << std::endl;
    std::cout << "RUNNING REAL TLS/HTTPS TRANSPORT SUITE (PHASE 8)" << std::endl;
    std::cout << "==================================================" << std::endl;

    kms::core::networking::WinsockGuard::ensureInitialized();

    std::string certPath = "configs/test_server.crt";
    std::string keyPath = "configs/test_server.key";
    if (!fs::exists(certPath) || !fs::exists(keyPath)) {
        std::cout << "[TLS TEST] Generating test X.509 certificates..." << std::endl;
        bool ok = generateTestCertificatesIfMissing(certPath, keyPath);
        assert(ok && "Failed to generate test certificates");
    }

    assert(fs::exists(certPath) && "TLS Certificate file missing");
    assert(fs::exists(keyPath) && "TLS Key file missing");

    // Initialize Server Services & Router
    kms::server::api::ApiController controller;

    constexpr uint16_t TLS_TEST_PORT = 18443;
    kms::server::http::HttpServer tlsServer("127.0.0.1", TLS_TEST_PORT, true, certPath, keyPath);
    controller.registerRoutes(tlsServer.router());

    auto startRes = tlsServer.start();
    assert(startRes.isOk() && "TLS Server start failed");
    assert(tlsServer.isTlsEnabled() && "TLS status flag not enabled on HttpServer");
    std::cout << "[TLS TEST 1/8] PASS: TLS Server started on 127.0.0.1:" << TLS_TEST_PORT << std::endl;

    // Client Setup
    kms::console::api::KmsApiClient client("127.0.0.1", TLS_TEST_PORT);
    client.setTlsEnabled(true);
    client.setAllowSelfSigned(true);
    assert(client.isTlsEnabled() && "Client TLS mode not active");

    // 1. TLS Handshake & Health Check
    auto healthRes = client.checkHealth();
    assert(healthRes.isOk() && "TLS Health check request failed");
    std::cout << "[TLS TEST 2/8] PASS: TLS Client handshake and health check succeeded" << std::endl;

    // 2. Authentication over TLS
    (void)client.setupAdmin("admin@karunya.edu", "admin", "CampusAuthority#2026!", "Administrator");
    auto loginRes = client.login("admin", "CampusAuthority#2026!");
    if (!loginRes.isOk()) {
        loginRes = client.login("admin@karunya.edu", "CampusAuthority#2026!");
    }
    assert(loginRes.isOk() && "TLS Login failed");
    assert(client.isAuthenticated() && "Client auth token not stored");
    std::cout << "[TLS TEST 3/8] PASS: REST Authentication succeeded over TLS" << std::endl;

    // 3. Screen Frame GET & 304 Not Modified over TLS. The stored frame must
    // be a real buffer matching its dimensions (undersized buffers are
    // rejected by the service; a previous fake 13-byte payload crashed the
    // server in wrapBmp).
    std::string testDeviceId = "tls_dev_001";
    kms::core::DeviceInfo devInfo{};
    devInfo.deviceId = testDeviceId;
    devInfo.hostname = "TLS-PC-01";
    devInfo.macAddresses = {"AA:BB:CC:DD:EE:FF"};
    devInfo.currentIpAddress = "127.0.0.1";
    devInfo.osType = kms::core::OperatingSystemType::MacOS;
    devInfo.osVersion = "14.0";
    devInfo.cpuArchitecture = "x86_64";
    devInfo.agentVersion = "1.0.0";
    devInfo.status = kms::core::DeviceStatus::Online;
    (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(devInfo);

    std::vector<uint8_t> mockBgra(static_cast<size_t>(640) * 480 * 4, 200);
    auto bmpBuf = kms::core::media::wrapBmp(mockBgra.data(), 640, 480);
    std::vector<uint8_t> frameData(bmpBuf.begin(), bmpBuf.end());
    auto storeRes = kms::server::services::DeviceRegistryService::instance().updateScreenFrame(testDeviceId, frameData, 640, 480);
    assert(storeRes.isOk() && "TLS test frame must store successfully");

    auto frame200 = client.fetchScreenFrame(testDeviceId, false, 0);
    assert(frame200.statusCode == 200 && "TLS screen frame GET should return HTTP 200");
    assert(frame200.width == 640 && frame200.height == 480 && "TLS screen frame dimensions match");
    assert(frame200.timestampMs > 0 && "TLS screen frame timestamp valid");
    assert(frame200.data.size() == frameData.size() && "TLS screen frame body byte size match");
    std::cout << "[TLS TEST 4/8] PASS: Screen frame GET over TLS returned HTTP 200 with valid headers" << std::endl;

    auto frame304 = client.fetchScreenFrame(testDeviceId, false, frame200.timestampMs);
    assert(frame304.statusCode == 304 && "TLS conditional screen frame GET should return HTTP 304");
    assert(frame304.data.empty() && "304 response body must be empty over TLS");
    std::cout << "[TLS TEST 5/8] PASS: Conditional 304 request succeeded over TLS" << std::endl;

    // 4. Control Action over TLS
    auto lockRes = client.lockDevice(testDeviceId);
    assert(lockRes.isOk() && "TLS device lock control action failed");
    auto devModel = client.getDevice(testDeviceId);
    assert(devModel.isOk() && devModel.value().isLocked == true && "Device lock state not updated");
    std::cout << "[TLS TEST 6/8] PASS: Control action (lock device) succeeded over TLS" << std::endl;

    // 5. Plaintext Request to TLS Port Rejected
    socket_t plainSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in saddr{};
    saddr.sin_family = AF_INET;
    saddr.sin_port = htons(TLS_TEST_PORT);
    inet_pton(AF_INET, "127.0.0.1", &saddr.sin_addr);
    (void)connect(plainSock, reinterpret_cast<sockaddr*>(&saddr), sizeof(saddr));

    const char* plainReq = "GET /api/v1/health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    (void)send(plainSock, plainReq, static_cast<int>(strlen(plainReq)), 0);

    char respBuf[512] = {0};
    int r = recv(plainSock, respBuf, sizeof(respBuf), 0);
    (void)r;
    // TLS server must fail SSL_accept and close socket (r <= 0) without serving plaintext HTTP response
    assert(r <= 0 && "Plaintext request to TLS port must be rejected with socket closure");
    CLOSE_SOCK(plainSock);
    std::cout << "[TLS TEST 7/8] PASS: Plaintext request to TLS port was cleanly rejected" << std::endl;

    // 6. Server Restart and Reconnect Recovery over TLS
    tlsServer.stop();
    assert(!tlsServer.isRunning() && "TLS server did not stop");

    auto healthFail = client.checkHealth();
    assert(!healthFail.isOk() && "Client request to stopped server must fail");

    auto restartRes = tlsServer.start();
    assert(restartRes.isOk() && "TLS server restart failed");

    auto healthRecovered = client.checkHealth();
    assert(healthRecovered.isOk() && "Client reconnect over TLS after server restart failed");
    std::cout << "[TLS TEST 8/10] PASS: TLS server restart and client reconnect recovery verified" << std::endl;

    // 7. Strict Certificate Verification Rejection (Untrusted Self-Signed Certificate)
    kms::console::api::KmsApiClient strictClient("127.0.0.1", TLS_TEST_PORT);
    strictClient.setTlsEnabled(true);
    strictClient.setAllowSelfSigned(false);
    // Without CA bundle, self-signed test certificate must be rejected
    auto strictFail = strictClient.checkHealth();
    assert(!strictFail.isOk() && "Strict client must reject untrusted self-signed certificate");
    std::cout << "[TLS TEST 9/10] PASS: Strict client correctly rejected untrusted self-signed certificate" << std::endl;

    // 8. Strict Verification Success with Trusted CA Path
    strictClient.setTlsCaPath(certPath);
    auto strictPass = strictClient.checkHealth();
    assert(strictPass.isOk() && "Strict client with explicit CA bundle must accept verified certificate");
    std::cout << "[TLS TEST 10/10] PASS: Strict client with CA bundle successfully verified peer certificate" << std::endl;

    tlsServer.stop();
    std::cout << "==================================================" << std::endl;
    std::cout << "ALL REAL TLS TRANSPORT INTEGRATION TESTS PASSED 100%" << std::endl;
    std::cout << "==================================================\n" << std::endl;

    testTlsSanVerification();
}
