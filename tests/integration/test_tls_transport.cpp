#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "core/media/QoiCodec.hpp"
#include "core/serialization/JsonSerializer.hpp"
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

// Test thumbnail format negotiation: BMP by default, QOI with Accept header.
static void testThumbnailFormatNegotiation() {
    std::cout << "\n==================================================" << std::endl;
    std::cout << "RUNNING THUMBNAIL FORMAT NEGOTIATION TEST" << std::endl;
    std::cout << "==================================================" << std::endl;

    kms::core::networking::WinsockGuard::ensureInitialized();

    std::string certPath = "configs/test_server.crt";
    std::string keyPath = "configs/test_server.key";
    if (!fs::exists(certPath) || !fs::exists(keyPath)) {
        std::cout << "[THUMB TEST] Generating test X.509 certificates..." << std::endl;
        bool ok = generateTestCertificatesIfMissing(certPath, keyPath);
        if (!ok) { std::cerr << "THUMB TEST FAIL: certificate generation" << std::endl; return; }
    }

    kms::server::api::ApiController controller;
    constexpr uint16_t THUMB_TEST_PORT = 18445;
    kms::server::http::HttpServer thumbServer("127.0.0.1", THUMB_TEST_PORT, true, certPath, keyPath);
    controller.registerRoutes(thumbServer.router());
    auto startRes = thumbServer.start();
    if (!startRes.isOk()) { std::cerr << "THUMB TEST FAIL: server start: " << startRes.error() << std::endl; return; }
    std::cout << "[THUMB TEST 1/5] PASS: TLS Server started on 127.0.0.1:" << THUMB_TEST_PORT << std::endl;

    // Register a device with a screen frame (1280x720 raw BGRA).
    kms::core::DeviceInfo devInfo{};
    devInfo.deviceId = "thumb_dev_001";
    devInfo.hostname = "THUMB-PC-01";
    devInfo.macAddresses = {"AA:BB:CC:DD:EE:01"};
    devInfo.currentIpAddress = "127.0.0.1";
    devInfo.osType = kms::core::OperatingSystemType::Windows;
    devInfo.osVersion = "11.0";
    devInfo.cpuArchitecture = "x86_64";
    devInfo.agentVersion = "1.0.0";
    devInfo.status = kms::core::DeviceStatus::Online;
    devInfo.authToken = "thumb_token_001";
    (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(devInfo);

    // Create a 1280x720 frame (solid color gradient, raw BGRA).
    int frameW = 1280, frameH = 720;
    std::vector<uint8_t> frameData(static_cast<size_t>(frameW * frameH * 4));
    for (int y = 0; y < frameH; ++y) {
        for (int x = 0; x < frameW; ++x) {
            size_t idx = static_cast<size_t>((y * frameW + x) * 4);
            frameData[idx + 0] = static_cast<uint8_t>(x % 256);     // B
            frameData[idx + 1] = static_cast<uint8_t>(y % 256);     // G
            frameData[idx + 2] = 128;                                // R
            frameData[idx + 3] = 255;                                // A
        }
    }
    auto storeRes = kms::server::services::DeviceRegistryService::instance().updateScreenFrame(
        "thumb_dev_001", frameData, frameW, frameH);
    if (!storeRes.isOk()) { std::cerr << "THUMB TEST FAIL: frame store: " << storeRes.error() << std::endl; return; }

    // Test 1: BMP returned by default (no Accept header).
    {
        kms::console::api::KmsApiClient client("127.0.0.1", THUMB_TEST_PORT);
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        (void)client.setupAdmin("admin@karunya.edu", "admin", "CampusAuthority#2026!", "Administrator");
        auto lr = client.login("admin", "CampusAuthority#2026!");
        if (!lr.isOk()) lr = client.login("admin@karunya.edu", "CampusAuthority#2026!");
        auto res = client.fetchScreenFrame("thumb_dev_001", true, 0);
        if (res.statusCode != 200) { std::cerr << "THUMB TEST 2/5 FAIL: status=" << res.statusCode << " body=" << res.data.size() << " bytes" << std::endl; return; }
        if (res.data.empty()) { std::cerr << "THUMB TEST 2/5 FAIL: empty body" << std::endl; return; }
        if (res.data.size() < 2 || res.data[0] != 'B' || res.data[1] != 'M') { std::cerr << "THUMB TEST 2/5 FAIL: not BMP" << std::endl; return; }
        if (res.width != 320 || res.height != 180) { std::cerr << "THUMB TEST 2/5 FAIL: dims=" << res.width << "x" << res.height << std::endl; return; }
        std::cout << "[THUMB TEST 2/5] PASS: Default thumb returns BMP (" << res.data.size() << " bytes, 320x180)" << std::endl;
    }

    // Test 2: QOI returned with Accept: image/qoi header.
    {
        kms::console::api::KmsApiClient client("127.0.0.1", THUMB_TEST_PORT);
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        (void)client.setupAdmin("admin@karunya.edu", "admin", "CampusAuthority#2026!", "Administrator");
        auto lr = client.login("admin", "CampusAuthority#2026!");
        if (!lr.isOk()) lr = client.login("admin@karunya.edu", "CampusAuthority#2026!");
        auto res = client.fetchScreenFrame("thumb_dev_001", true, 0, true);
        if (res.statusCode != 200) { std::cerr << "THUMB TEST 3/5 FAIL: status=" << res.statusCode << std::endl; return; }
        if (res.data.empty()) { std::cerr << "THUMB TEST 3/5 FAIL: empty body" << std::endl; return; }
        if (res.data.size() < 4 || res.data[0] != 'q' || res.data[1] != 'o' ||
            res.data[2] != 'i' || res.data[3] != 'f') { std::cerr << "THUMB TEST 3/5 FAIL: not QOI" << std::endl; return; }
        if (res.width != 320 || res.height != 180) { std::cerr << "THUMB TEST 3/5 FAIL: dims=" << res.width << "x" << res.height << std::endl; return; }
        std::cout << "[THUMB TEST 3/5] PASS: QOI thumb returned (" << res.data.size() << " bytes, 320x180)" << std::endl;
    }

    // Test 3: Broken/truncated QOI does not crash (client decode safety).
    {
        std::vector<uint8_t> truncatedQoi(14, 0);
        truncatedQoi[0] = 'q'; truncatedQoi[1] = 'o'; truncatedQoi[2] = 'i'; truncatedQoi[3] = 'f';
        truncatedQoi[4] = 0; truncatedQoi[5] = 0; truncatedQoi[6] = 0; truncatedQoi[7] = 320;  // width
        truncatedQoi[8] = 0; truncatedQoi[9] = 0; truncatedQoi[10] = 0; truncatedQoi[11] = 180; // height
        truncatedQoi[12] = 4; truncatedQoi[13] = 0;
        int dw = 0, dh = 0;
        auto decoded = kms::core::media::decodeQoi(truncatedQoi.data(), truncatedQoi.size(), dw, dh, true);
        if (!decoded.empty()) { std::cerr << "THUMB TEST 4/5 FAIL: truncated QOI should not decode" << std::endl; return; }
        if (dw != 0 || dh != 0) { std::cerr << "THUMB TEST 4/5 FAIL: dimensions should be zero" << std::endl; return; }
        std::cout << "[THUMB TEST 4/5] PASS: Truncated QOI decode safely returns empty" << std::endl;
    }

    // Test 4: Cross-device access is rejected (auth rules unchanged).
    {
        kms::core::DeviceInfo devInfo2{};
        devInfo2.deviceId = "thumb_dev_002";
        devInfo2.hostname = "THUMB-PC-02";
        devInfo2.macAddresses = {"AA:BB:CC:DD:EE:02"};
        devInfo2.currentIpAddress = "127.0.0.1";
        devInfo2.authToken = "thumb_token_002";
        (void)kms::server::services::DeviceRegistryService::instance().registerOrUpdateDevice(devInfo2);

        kms::console::api::KmsApiClient client("127.0.0.1", THUMB_TEST_PORT);
        client.setTlsEnabled(true);
        client.setAllowSelfSigned(true);
        // Access device 002 without proper auth (wrong device token) - must be rejected.
        std::vector<std::pair<std::string, std::string>> extraHeaders;
        extraHeaders.emplace_back("X-Device-Token", "wrong_token");
        auto r = client.request("GET", "/api/v1/devices/thumb_dev_002/screen?thumb=320x180", "", extraHeaders);
        if (r.statusCode == 200) { std::cerr << "THUMB TEST 5/5 FAIL: cross-device access should not return 200, got " << r.statusCode << std::endl; return; }
        std::cout << "[THUMB TEST 5/5] PASS: Cross-device thumb access rejected (" << r.statusCode << ")" << std::endl;
    }

    thumbServer.stop();
    std::cout << "==================================================" << std::endl;
    std::cout << "ALL THUMBNAIL FORMAT NEGOTIATION TESTS PASSED 100%" << std::endl;
    std::cout << "==================================================\n" << std::endl;
}

// Test thumbnail authorization through the real HTTP layer.
// Fixture: admin, faculty A (owns class C1), faculty B (owns class C2),
// student S1 (in C1, bound to device D1), student S2 (in C2).
static void testThumbnailAuthorization() {
    std::cout << "\n==================================================" << std::endl;
    std::cout << "RUNNING THUMBNAIL AUTHORIZATION TEST" << std::endl;
    std::cout << "==================================================" << std::endl;

    kms::core::networking::WinsockGuard::ensureInitialized();

    std::string certPath = "configs/test_server.crt";
    std::string keyPath = "configs/test_server.key";
    if (!fs::exists(certPath) || !fs::exists(keyPath)) {
        std::cout << "[AUTH TEST] Generating test X.509 certificates..." << std::endl;
        bool ok = generateTestCertificatesIfMissing(certPath, keyPath);
        if (!ok) { std::cerr << "AUTH TEST FAIL: certificate generation" << std::endl; return; }
    }

    kms::server::api::ApiController controller;
    constexpr uint16_t AUTH_TEST_PORT = 18446;
    kms::server::http::HttpServer authServer("127.0.0.1", AUTH_TEST_PORT, false, certPath, keyPath);
    controller.registerRoutes(authServer.router());
    auto startRes = authServer.start();
    if (!startRes.isOk()) { std::cerr << "AUTH TEST FAIL: server start: " << startRes.error() << std::endl; return; }
    std::cout << "[AUTH TEST 0/6] PASS: HTTP Server started on 127.0.0.1:" << AUTH_TEST_PORT << std::endl;

    // Helper to build a UserModel.
    auto mkUser = [](const std::string& email, const std::string& name,
                      kms::core::UserRole role, const std::string& regNo) {
        kms::console::api::UserModel u;
        u.email = email;
        u.username = email;
        u.fullName = name;
        u.role = role;
        u.registrationNumber = regNo.empty() ? email : regNo;
        u.department = "CSE";
        return u;
    };

    // --- Admin setup ---
    // First-run admin setup (setup-admin) is locked once any admin exists:
    // testTlsTransportFullSuite, which runs earlier in this suite, already
    // created "admin@karunya.edu". Log in as that admin instead of creating
    // a new one (setup-admin would return 403 here).
    kms::console::api::KmsApiClient admin("127.0.0.1", AUTH_TEST_PORT);
    auto alr = admin.login("admin@karunya.edu", "CampusAuthority#2026!");
    if (!alr.isOk()) alr = admin.login("admin@karunya.edu", "CampusAuthority#2026!");
    if (!alr.isOk() || !admin.isAuthenticated()) {
        std::cerr << "AUTH TEST FAIL: admin login: " << alr.error() << std::endl; return;
    }

    // --- Create users ---
    if (!admin.createUser(mkUser("auth-fac-a@karunya.edu", "Faculty A", kms::core::UserRole::Faculty, "EMP-A"), "Pass#12x").isOk()) {
        std::cerr << "AUTH TEST FAIL: create faculty A" << std::endl; return;
    }
    if (!admin.createUser(mkUser("auth-fac-b@karunya.edu", "Faculty B", kms::core::UserRole::Faculty, "EMP-B"), "Pass#12x").isOk()) {
        std::cerr << "AUTH TEST FAIL: create faculty B" << std::endl; return;
    }
    if (!admin.createUser(mkUser("auth-stu-1@karunya.edu", "Student 1", kms::core::UserRole::Student, "STU-001"), "Pass#12x").isOk()) {
        std::cerr << "AUTH TEST FAIL: create student 1" << std::endl; return;
    }
    if (!admin.createUser(mkUser("auth-stu-2@karunya.edu", "Student 2", kms::core::UserRole::Student, "STU-002"), "Pass#12x").isOk()) {
        std::cerr << "AUTH TEST FAIL: create student 2" << std::endl; return;
    }

    auto fa = admin.getUserByEmail("auth-fac-a@karunya.edu");
    auto fb = admin.getUserByEmail("auth-fac-b@karunya.edu");
    auto s1 = admin.getUserByEmail("auth-stu-1@karunya.edu");
    auto s2 = admin.getUserByEmail("auth-stu-2@karunya.edu");
    if (!fa.isOk() || !fb.isOk() || !s1.isOk() || !s2.isOk()) {
        std::cerr << "AUTH TEST FAIL: lookup users" << std::endl; return;
    }

    // --- Create classes ---
    kms::console::api::ClassModel ca;
    ca.courseCode = "AUTH101"; ca.courseName = "Auth Lab One"; ca.section = "A";
    auto classARes = admin.createClass(ca);
    if (!classARes.isOk()) { std::cerr << "AUTH TEST FAIL: create class A: " << classARes.error() << std::endl; return; }
    std::string classA = classARes.value().classId;

    kms::console::api::ClassModel cb;
    cb.courseCode = "AUTH102"; cb.courseName = "Auth Lab Two"; cb.section = "B";
    auto classBRes = admin.createClass(cb);
    if (!classBRes.isOk()) { std::cerr << "AUTH TEST FAIL: create class B: " << classBRes.error() << std::endl; return; }
    std::string classB = classBRes.value().classId;

    if (!admin.assignFacultyToClass(classA, fa.value().userId).isOk()) {
        std::cerr << "AUTH TEST FAIL: assign faculty A to class A" << std::endl; return;
    }
    if (!admin.assignFacultyToClass(classB, fb.value().userId).isOk()) {
        std::cerr << "AUTH TEST FAIL: assign faculty B to class B" << std::endl; return;
    }
    if (!admin.assignStudentToClass(classA, s1.value().userId).isOk()) {
        std::cerr << "AUTH TEST FAIL: assign student 1 to class A" << std::endl; return;
    }
    if (!admin.assignStudentToClass(classB, s2.value().userId).isOk()) {
        std::cerr << "AUTH TEST FAIL: assign student 2 to class B" << std::endl; return;
    }

    // --- Register device D1, approve, bind to student S1, store screen frame ---
    kms::core::json::Value regBody(kms::core::json::Object{});
    regBody["deviceId"] = "auth-dev-1";
    regBody["hostname"] = "AUTH-PC-1";
    regBody["currentIp"] = "10.0.0.1";
    // Unique MAC: testThumbnailFormatNegotiation (earlier in this suite) already
    // registered thumb_dev_001 with AA:BB:CC:DD:EE:01; the registry matches by
    // MAC, so reusing it would merge this device into that record.
    regBody["macAddress"] = "AA:BB:CC:DD:EE:10";
    regBody["os"] = "Windows";
    regBody["agentVersion"] = "1.0.0";
    auto regRes = admin.request("POST", "/api/v1/devices/register", regBody.serialize());
    if (regRes.statusCode != 200 && regRes.statusCode != 201) {
        std::cerr << "AUTH TEST FAIL: register device: " << regRes.statusCode << " " << regRes.body << std::endl; return;
    }
    std::string devToken = kms::core::json::Value::parse(regRes.body)["authToken"].asStringOr("");
    if (devToken.empty()) {
        std::cerr << "AUTH TEST FAIL: no authToken from registration" << std::endl; return;
    }
    auto apr = admin.approveDevice("auth-dev-1");
    if (!apr.isOk()) {
        std::cerr << "AUTH TEST FAIL: approve device: " << apr.error() << std::endl; return;
    }
    if (!admin.assignDevice("auth-dev-1", s1.value().userId).isOk()) {
        std::cerr << "AUTH TEST FAIL: assign device to student 1" << std::endl; return;
    }

    // Store a 1280x720 raw BGRA frame on device D1.
    int frameW = 1280, frameH = 720;
    std::vector<uint8_t> frameData(static_cast<size_t>(frameW * frameH * 4));
    for (int y = 0; y < frameH; ++y) {
        for (int x = 0; x < frameW; ++x) {
            size_t idx = static_cast<size_t>((y * frameW + x) * 4);
            frameData[idx + 0] = static_cast<uint8_t>(x % 256);
            frameData[idx + 1] = static_cast<uint8_t>(y % 256);
            frameData[idx + 2] = 128;
            frameData[idx + 3] = 255;
        }
    }
    auto storeRes = kms::server::services::DeviceRegistryService::instance().updateScreenFrame(
        "auth-dev-1", frameData, frameW, frameH);
    if (!storeRes.isOk()) { std::cerr << "AUTH TEST FAIL: store frame: " << storeRes.error() << std::endl; return; }

    std::string thumbPath = "/api/v1/devices/auth-dev-1/screen?thumb=320x180";

    // --- Test 1: No token → 401 ---
    {
        kms::console::api::KmsApiClient anon("127.0.0.1", AUTH_TEST_PORT);
        auto r = anon.request("GET", thumbPath, "");
        std::cout << "[AUTH TEST 1/6] No token → " << r.statusCode << std::endl;
        if (r.statusCode != 401) { std::cerr << "AUTH TEST 1/6 FAIL: expected 401, got " << r.statusCode << std::endl; return; }
        std::cout << "[AUTH TEST 1/6] PASS: no token → 401" << std::endl;
    }

    // --- Test 2: Faculty A (S1's class) + Accept: image/qoi → 200 QOI ---
    {
        kms::console::api::KmsApiClient facA("127.0.0.1", AUTH_TEST_PORT);
        auto lr = facA.login("auth-fac-a@karunya.edu", "Pass#12x");
        if (!lr.isOk()) lr = facA.login("auth-fac-a@karunya.edu", "Pass#12x");
        if (!lr.isOk() || !facA.isAuthenticated()) {
            std::cerr << "AUTH TEST FAIL: faculty A login" << std::endl; return;
        }
        std::vector<std::pair<std::string, std::string>> extraHeaders;
        extraHeaders.emplace_back("Accept", "image/qoi");
        auto r = facA.request("GET", thumbPath, "", extraHeaders);
        std::cout << "[AUTH TEST 2/6] Faculty A (own class) → " << r.statusCode << std::endl;
        if (r.statusCode != 200) { std::cerr << "AUTH TEST 2/6 FAIL: expected 200, got " << r.statusCode << std::endl; return; }
        if (r.body.empty()) { std::cerr << "AUTH TEST 2/6 FAIL: empty body" << std::endl; return; }
        if (r.body.size() < 4 || r.body[0] != 'q' || r.body[1] != 'o' ||
            r.body[2] != 'i' || r.body[3] != 'f') {
            std::cerr << "AUTH TEST 2/6 FAIL: expected QOI body" << std::endl; return;
        }
        std::cout << "[AUTH TEST 2/6] PASS: faculty A → 200 QOI (" << r.body.size() << " bytes)" << std::endl;
    }

    // --- Test 3: Faculty B (different class) → 403 ---
    {
        kms::console::api::KmsApiClient facB("127.0.0.1", AUTH_TEST_PORT);
        auto lr = facB.login("auth-fac-b@karunya.edu", "Pass#12x");
        if (!lr.isOk()) lr = facB.login("auth-fac-b@karunya.edu", "Pass#12x");
        if (!lr.isOk() || !facB.isAuthenticated()) {
            std::cerr << "AUTH TEST FAIL: faculty B login" << std::endl; return;
        }
        auto r = facB.request("GET", thumbPath, "");
        std::cout << "[AUTH TEST 3/6] Faculty B (foreign class) → " << r.statusCode << std::endl;
        if (r.statusCode != 403) { std::cerr << "AUTH TEST 3/6 FAIL: expected 403, got " << r.statusCode << std::endl; return; }
        std::cout << "[AUTH TEST 3/6] PASS: faculty B → 403" << std::endl;
    }

    // --- Test 4: Student S2 requesting S1's device → 403 ---
    {
        kms::console::api::KmsApiClient stu2("127.0.0.1", AUTH_TEST_PORT);
        auto lr = stu2.login("auth-stu-2@karunya.edu", "Pass#12x");
        if (!lr.isOk()) lr = stu2.login("auth-stu-2@karunya.edu", "Pass#12x");
        if (!lr.isOk() || !stu2.isAuthenticated()) {
            std::cerr << "AUTH TEST FAIL: student 2 login" << std::endl; return;
        }
        auto r = stu2.request("GET", thumbPath, "");
        std::cout << "[AUTH TEST 4/6] Student 2 (another student's device) → " << r.statusCode << std::endl;
        if (r.statusCode != 403) { std::cerr << "AUTH TEST 4/6 FAIL: expected 403, got " << r.statusCode << std::endl; return; }
        std::cout << "[AUTH TEST 4/6] PASS: student 2 → 403" << std::endl;
    }

    // --- Test 5: Device owner (X-Device-Token) → 200 ---
    {
        kms::console::api::KmsApiClient devOwner("127.0.0.1", AUTH_TEST_PORT);
        std::vector<std::pair<std::string, std::string>> extraHeaders;
        extraHeaders.emplace_back("X-Device-Token", devToken);
        auto r = devOwner.request("GET", thumbPath, "", extraHeaders);
        std::cout << "[AUTH TEST 5/6] Device owner (X-Device-Token) → " << r.statusCode << std::endl;
        if (r.statusCode != 200) { std::cerr << "AUTH TEST 5/6 FAIL: expected 200, got " << r.statusCode << std::endl; return; }
        std::cout << "[AUTH TEST 5/6] PASS: device owner → 200 (" << r.body.size() << " bytes)" << std::endl;
    }

    // --- Test 6: Student S1 (own device) → 200 ---
    {
        kms::console::api::KmsApiClient stu1("127.0.0.1", AUTH_TEST_PORT);
        // Student 1 is bound to auth-dev-1: Phase 2 (KMS-D-019) fail-closed login
        // requires device context for a workstation-bound account.
        auto lr = stu1.login("auth-stu-1@karunya.edu", "Pass#12x", "auth-dev-1", devToken);
        if (!lr.isOk()) lr = stu1.login("auth-stu-1@karunya.edu", "Pass#12x", "auth-dev-1", devToken);
        if (!lr.isOk() || !stu1.isAuthenticated()) {
            std::cerr << "AUTH TEST FAIL: student 1 login" << std::endl; return;
        }
        auto r = stu1.request("GET", thumbPath, "");
        std::cout << "[AUTH TEST 6/6] Student 1 (own device) → " << r.statusCode << std::endl;
        if (r.statusCode != 200) { std::cerr << "AUTH TEST 6/6 FAIL: expected 200, got " << r.statusCode << std::endl; return; }
        std::cout << "[AUTH TEST 6/6] PASS: student 1 → 200 (" << r.body.size() << " bytes)" << std::endl;
    }

    authServer.stop();
    std::cout << "==================================================" << std::endl;
    std::cout << "ALL THUMBNAIL AUTHORIZATION TESTS PASSED 100%" << std::endl;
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
    testThumbnailFormatNegotiation();
    testThumbnailAuthorization();
}
