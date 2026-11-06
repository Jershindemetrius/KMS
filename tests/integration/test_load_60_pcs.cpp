#include "apps/kms-server/services/BulkImportService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-agent/services/AgentPolicyWatchdog.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/HttpRouter.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/media/QoiCodec.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-console/api/FrameRefreshManager.hpp"

#include <iostream>
#include <cstdlib>
#include <vector>
#include <thread>
#include <future>
#include <chrono>
#include <sstream>
#include <iomanip>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

using namespace kms;
using namespace kms::server::services;
using namespace kms::agent::services;

void testBulkCsvImport() {
    std::cout << "Testing Bulk CSV Student/Faculty Importer...\n";

    for (const char* uname : {"csv_student1", "csv_student2", "csv_student3", "csv_faculty1"}) {
        auto uOpt = AuthService::instance().getUserByUsername(uname);
        if (uOpt) {
            (void)AuthService::instance().deleteUser(uOpt->userId);
        }
    }

    std::string sampleCsv =
        "username,password,fullName,email,role,regOrEmpId,department\n"
        "csv_student1,pass123,Alice Smith,alice@karunya.edu,Student,URK21CS101,CSE\n"
        "csv_student2,pass123,Bob Jones,bob@karunya.edu,Student,URK21CS102,CSE\n"
        "csv_student3,pass123,Charlie Brown,charlie@karunya.edu,Student,URK21CS103,CSE\n"
        "csv_faculty1,facpass123,Dr. Alice Faculty,afac@karunya.edu,Faculty,EMP901,CSE\n";

    auto res = BulkImportService::instance().importUsersFromCsv(sampleCsv);
    KMS_TEST_CHECK(res.isOk(), "Bulk CSV import must succeed");
    auto summary = res.value();
    KMS_TEST_CHECK(summary.totalRows == 4, "Total rows imported mismatch");
    KMS_TEST_CHECK(summary.importedCount == 4, "Imported count mismatch");
    KMS_TEST_CHECK(summary.failedCount == 0, "Failed count should be zero");

    // Verify imported student can authenticate
    auto authRes = AuthService::instance().login("csv_student1", "pass123");
    KMS_TEST_CHECK(authRes.isOk(), "Imported student login must succeed");
    KMS_TEST_CHECK(authRes.value().fullName == "Alice Smith", "Imported student fullName mismatch");

    std::cout << "[PASS] testBulkCsvImport\n";
}

void testPolicyWatchdogFailSafe() {
    std::cout << "Testing Fail-Safe Policy Watchdog & Zero Residual State...\n";

    auto& watchdog = AgentPolicyWatchdog::instance();
    watchdog.start();

    core::LabSessionPolicy policy;
    policy.screenMonitoringEnabled = true;
    policy.clipboardAccess = core::PolicyPermission::Deny;
    policy.appSwitching = core::PolicyPermission::Deny;
    policy.blockedProcessNames = {"notepad.exe", "calc.exe"};

    watchdog.applyPolicy(policy);
    KMS_TEST_CHECK(watchdog.isPolicyActive(), "Policy watchdog should be active");

    // Reset to default
    watchdog.resetToDefaultState();
    KMS_TEST_CHECK(!watchdog.isPolicyActive(), "Policy watchdog should be inactive after reset");

    watchdog.stop();
    std::cout << "[PASS] testPolicyWatchdogFailSafe\n";
}

struct HttpTestResponse {
    int statusCode{0};
    std::string body;
};

static HttpTestResponse sendSocketHttp(const std::string& host, uint16_t port, const std::string& method, const std::string& path, const std::string& body, const std::string& token = "", const std::string& contentType = "application/json") {
    HttpTestResponse resp;
    struct addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        return resp;
    }

    socket_t s = INVALID_SOCK;
    int connectRetries = 5;
    while (connectRetries-- > 0) {
        s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (s == INVALID_SOCK) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

#ifdef _WIN32
        DWORD tv = 10000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
        struct timeval tv;
        tv.tv_sec = 10;
        tv.tv_usec = 0;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

        if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0) {
            break;
        }
#ifdef _WIN32
        int err = WSAGetLastError();
#else
        int err = errno;
#endif
        CLOSE_SOCK(s);
        s = INVALID_SOCK;
        if (connectRetries > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        } else {
            std::cerr << "[TEST_SOCKET_ERROR] connect failed with error: " << err << "\n";
            freeaddrinfo(res);
            return resp;
        }
    }
    freeaddrinfo(res);

    if (s == INVALID_SOCK) {
        return resp;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n";
    req << "Host: " << host << ":" << port << "\r\n";
    req << "User-Agent: KMS-TestLoad60/1.0\r\n";
    req << "Content-Length: " << body.size() << "\r\n";
    if (!contentType.empty()) {
        req << "Content-Type: " << contentType << "\r\n";
    }
    if (!token.empty()) {
        req << "X-Device-Token: " << token << "\r\n";
        req << "Authorization: Bearer " << token << "\r\n";
    }
    req << "Connection: close\r\n\r\n";
    req << body;

    std::string reqStr = req.str();
    size_t totalSent = 0;
    while (totalSent < reqStr.size()) {
        int sent = send(s, reqStr.data() + totalSent, static_cast<int>(reqStr.size() - totalSent), 0);
        if (sent <= 0) {
            CLOSE_SOCK(s);
            return resp;
        }
        totalSent += sent;
    }

    std::string raw;
    char buf[4096];
    while (true) {
        int r = recv(s, buf, sizeof(buf), 0);
        if (r <= 0) break;
        raw.append(buf, r);
    }
    CLOSE_SOCK(s);

    size_t pos = raw.find(' ');
    if (pos != std::string::npos && pos + 3 < raw.size()) {
        try {
            resp.statusCode = std::stoi(raw.substr(pos + 1, 3));
        } catch (...) {}
    }
    size_t bodyPos = raw.find("\r\n\r\n");
    if (bodyPos != std::string::npos) {
        resp.body = raw.substr(bodyPos + 4);
    }
    return resp;
}

void test60DeviceScaleConcurrency() {
    std::cout << "Testing 60-PC Scale High-Concurrency Simulation over HTTP Sockets...\n";

    core::networking::WinsockGuard::ensureInitialized();
    uint16_t testPort = 19189;
    std::unique_ptr<server::http::HttpServer> testServer;
    for (uint16_t p = 19189; p <= 19220; ++p) {
        auto candidate = std::make_unique<server::http::HttpServer>("127.0.0.1", p, false);
        server::api::ApiController::registerRoutes(candidate->router());
        if (candidate->start().isOk()) {
            testPort = p;
            testServer = std::move(candidate);
            break;
        }
    }
    KMS_TEST_CHECK(testServer != nullptr, "Test HTTP server must start on an available port in range 19189-19220");

    // Admin token for grid telemetry check
    std::string adminToken;
    auto loginRes = AuthService::instance().login("admin@karunya.edu", "AdminPass#2026!");
    if (!loginRes.isOk()) {
        loginRes = AuthService::instance().login("admin@karunya.edu", "Admin Pass 123");
    }
    if (!loginRes.isOk()) {
        auto adminUser = AuthService::instance().getUserByEmail("admin@karunya.edu");
        if (adminUser) {
            (void)AuthService::instance().adminResetPassword(adminUser->userId, "AdminPass#2026!");
            loginRes = AuthService::instance().login("admin@karunya.edu", "AdminPass#2026!");
        } else {
            (void)AuthService::instance().setupInitialAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
            loginRes = AuthService::instance().login("admin@karunya.edu", "AdminPass#2026!");
        }
    }
    if (loginRes.isOk()) {
        adminToken = loginRes.value().token;
    }
    KMS_TEST_CHECK(!adminToken.empty(), "Admin token must not be empty for grid telemetry");

    const int NUM_DEVICES = 60;
    std::vector<std::future<bool>> futures;
    auto startTime = std::chrono::high_resolution_clock::now();

    for (int i = 1; i <= NUM_DEVICES; ++i) {
        futures.push_back(std::async(std::launch::async, [i, testPort]() {
            std::string devId = "dev-scale-" + std::to_string(i);
            std::string hostName = "KMS-LAB3-PC" + std::to_string(i);
            std::string ip = "192.168.1." + std::to_string(100 + i);

            std::stringstream macSs;
            macSs << "02:00:00:00:00:" << std::hex << std::setfill('0') << std::setw(2) << i;
            std::string normMac = core::normalizeMac(macSs.str());

            // 1. Socket HTTP POST /api/v1/devices/register
            core::json::Value regObj(core::json::Object{});
            regObj["deviceId"] = devId;
            regObj["hostname"] = hostName;
            regObj["currentIp"] = ip;
            core::json::Array macArr;
            macArr.push_back(normMac);
            regObj["macAddresses"] = core::json::Value(macArr);
            regObj["macAddress"] = normMac;
            regObj["agentVersion"] = "1.0.0";
            regObj["os"] = "Windows";

            auto regResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/register", regObj.serialize());
            if (regResp.statusCode != 200) {
                std::cerr << "[FAIL Dev " << i << "] register failed with " << regResp.statusCode << " body: " << regResp.body << "\n";
                return false;
            }

            auto regJson = core::json::Value::parse(regResp.body);
            std::string devToken = regJson["authToken"].asString();
            if (devToken.empty()) {
                std::cerr << "[FAIL Dev " << i << "] authToken empty in regResp\n";
                return false;
            }

            // Approve device
            auto appRes = DeviceRegistryService::instance().approveDevice(devId);
            if (!appRes.isOk()) {
                std::cerr << "[FAIL Dev " << i << "] approveDevice failed: " << appRes.error() << "\n";
                return false;
            }

            // 2. Socket HTTP POST /api/v1/devices/heartbeat
            core::json::Value hbObj(core::json::Object{});
            hbObj["deviceId"] = devId;
            hbObj["currentIp"] = ip;
            auto hbResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/heartbeat", hbObj.serialize(), devToken);
            if (hbResp.statusCode != 200) {
                std::cerr << "[FAIL Dev " << i << "] heartbeat failed with " << hbResp.statusCode << " body: " << hbResp.body << "\n";
                return false;
            }

            // 3. Socket HTTP POST screen frame (QOI compressed thumbnail)
            std::vector<uint8_t> mockBgra(320 * 180 * 4, static_cast<uint8_t>(i % 256));
            auto qoiBuf = core::media::encodeQoi(mockBgra.data(), 320, 180, true);
            std::string screenPayload(reinterpret_cast<const char*>(qoiBuf.data()), qoiBuf.size());
            auto screenResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/" + devId + "/screen?id=" + devId, screenPayload, devToken, "image/qoi");
            if (screenResp.statusCode != 200) {
                std::cerr << "[FAIL Dev " << i << "] screen upload failed with " << screenResp.statusCode << " body: " << screenResp.body << "\n";
                return false;
            }

            return true;
        }));
    }

    for (auto& f : futures) {
        bool res = f.get();
        KMS_TEST_CHECK(res == true, "Device thread socket simulation failed");
    }

    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - startTime
    ).count();

    // 4. Socket HTTP GET /api/v1/devices/grid?thumb=320x180
    auto gridResp = sendSocketHttp("127.0.0.1", testPort, "GET", "/api/v1/devices/grid?thumb=320x180", "", adminToken);
    KMS_TEST_CHECK(gridResp.statusCode == 200, "Device grid query over socket must return 200, got " + std::to_string(gridResp.statusCode) + " body: " + gridResp.body);
    auto gridJson = core::json::Value::parse(gridResp.body);
    KMS_TEST_CHECK(gridJson.isObject() && gridJson.hasKey("devices"), "Grid response must contain devices array");
    KMS_TEST_CHECK(gridJson["count"].asInt64() >= NUM_DEVICES, "Grid count must be at least 60");

    // 5. KmsApiClient fetches all 60 screen frames (200 OK then 304 Not Modified)
    console::api::KmsApiClient::instance().setServerEndpoint("127.0.0.1", testPort);
    auto clientAuthRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    if (!clientAuthRes.isOk()) {
        clientAuthRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "Admin Pass 123");
    }
    KMS_TEST_CHECK(clientAuthRes.isOk(), "KmsApiClient login must succeed for 60-device screen fetch");

    size_t fetched200Count = 0;
    size_t fetched304Count = 0;
    for (int i = 1; i <= NUM_DEVICES; ++i) {
        std::string dId = "dev-scale-" + std::to_string(i);
        auto f200 = console::api::KmsApiClient::instance().fetchScreenFrame(dId, true, 0);
        if (f200.statusCode == 200 && f200.timestampMs > 0) {
            fetched200Count++;
            auto f304 = console::api::KmsApiClient::instance().fetchScreenFrame(dId, true, f200.timestampMs);
            if (f304.statusCode == 304) {
                fetched304Count++;
            }
        }
    }
    KMS_TEST_CHECK(fetched200Count == NUM_DEVICES, "All 60 screen frames must return 200 with valid metadata on first fetch");
    KMS_TEST_CHECK(fetched304Count == NUM_DEVICES, "All 60 screen frames must return 304 Not Modified on conditional fetch");

    if (testServer) {
        testServer->stop();
    }


    std::cout << "Successfully processed 60 concurrent lab workstations over HTTP sockets in "
              << elapsed << " ms!\n";
    std::cout << "[PASS] test60DeviceScaleConcurrency\n";
}

void testScreenFrameHeaderContractAnd304() {
    std::cout << "Testing Screen Frame Response Contract, X-Frame-Timestamp, and 304 Not Modified...\n";

    core::networking::WinsockGuard::ensureInitialized();
    uint16_t testPort = 19230;
    std::unique_ptr<server::http::HttpServer> testServer;
    for (uint16_t p = 19230; p <= 19250; ++p) {
        auto candidate = std::make_unique<server::http::HttpServer>("127.0.0.1", p, false);
        server::api::ApiController::registerRoutes(candidate->router());
        if (candidate->start().isOk()) {
            testPort = p;
            testServer = std::move(candidate);
            break;
        }
    }
    KMS_TEST_CHECK(testServer != nullptr, "Test HTTP server must start for screen frame contract test");

    console::api::KmsApiClient::instance().setServerEndpoint("127.0.0.1", testPort);

    // Register & approve test device
    std::string devId = "dev-contract-test";
    core::json::Value regObj(core::json::Object{});
    regObj["deviceId"] = devId;
    regObj["hostname"] = "KMS-CONTRACT-PC";
    regObj["currentIp"] = "127.0.0.1";
    regObj["macAddress"] = "02:00:00:00:99:99";
    regObj["agentVersion"] = "1.0.0";
    regObj["os"] = "macOS";

    auto regResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/register", regObj.serialize());
    KMS_TEST_CHECK(regResp.statusCode == 200, "Device registration must succeed");
    auto regJson = core::json::Value::parse(regResp.body);
    std::string devToken = regJson["authToken"].asString();
    KMS_TEST_CHECK(!devToken.empty(), "Auth token must not be empty");

    (void)DeviceRegistryService::instance().approveDevice(devId);

    // Upload screen frame
    std::vector<uint8_t> mockBgra(1280 * 720 * 4, 128);
    auto bmpBuf = core::media::wrapBmp(mockBgra.data(), 1280, 720);
    std::string screenPayload(reinterpret_cast<const char*>(bmpBuf.data()), bmpBuf.size());

    auto uploadResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/" + devId + "/screen?id=" + devId, screenPayload, devToken, "image/bmp");
    KMS_TEST_CHECK(uploadResp.statusCode == 200, "Screen frame upload must succeed");

    // Authenticate KmsApiClient as admin (self-contained for hermetic suites).
    (void)console::api::KmsApiClient::instance().setupAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
    auto loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    if (!loginRes.isOk()) {
        loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "Admin Pass 123");
    }
    if (!loginRes.isOk()) {
        (void)AuthService::instance().setupInitialAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
        loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    }
    KMS_TEST_CHECK(loginRes.isOk(), "KmsApiClient admin login must succeed for screen frame access");

    // 1. Initial Fetch (sinceMs = 0) via KmsApiClient
    auto fetch1 = console::api::KmsApiClient::instance().fetchScreenFrame(devId, false, 0);

    KMS_TEST_CHECK(fetch1.statusCode == 200, "Initial screen fetch must return 200");
    KMS_TEST_CHECK(fetch1.width > 0, "Frame width must be > 0");
    KMS_TEST_CHECK(fetch1.height > 0, "Frame height must be > 0");
    KMS_TEST_CHECK(fetch1.timestampMs > 0, "Frame timestampMs must be > 0");
    KMS_TEST_CHECK(!fetch1.data.empty(), "Frame data must not be empty");

    // 2. Conditional Fetch (sinceMs = fetch1.timestampMs) -> 304 Not Modified
    auto fetch2 = console::api::KmsApiClient::instance().fetchScreenFrame(devId, false, fetch1.timestampMs);
    KMS_TEST_CHECK(fetch2.statusCode == 304, "Conditional fetch must return 304 Not Modified");
    KMS_TEST_CHECK(fetch2.timestampMs == fetch1.timestampMs, "304 response must preserve X-Frame-Timestamp metadata");
    KMS_TEST_CHECK(fetch2.data.empty(), "304 response body should be empty to save bandwidth");

    // 3. Test FrameRefreshManager state handling
    auto& frm = console::api::FrameRefreshManager::instance();
    frm.setGridDevices({devId});
    frm.stop();
    frm.setGridDevices({});

    if (testServer) {
        testServer->stop();
    }

    std::cout << "[PASS] testScreenFrameHeaderContractAnd304\n";
}

void testReconnectAndServerRestartRecovery() {
    std::cout << "Testing Reconnect and Server Restart Recovery...\n";

    core::networking::WinsockGuard::ensureInitialized();
    uint16_t testPort = 19260;
    auto testServer = std::make_unique<server::http::HttpServer>("127.0.0.1", testPort, false);
    server::api::ApiController::registerRoutes(testServer->router());
    KMS_TEST_CHECK(testServer->start().isOk(), "HTTP server must start for reconnect test");

    console::api::KmsApiClient::instance().setServerEndpoint("127.0.0.1", testPort);

    // Register & approve test device
    std::string devId = "dev-reconnect-test";
    core::json::Value regObj(core::json::Object{});
    regObj["deviceId"] = devId;
    regObj["hostname"] = "KMS-RECONNECT-PC";
    regObj["currentIp"] = "127.0.0.1";
    regObj["macAddress"] = "02:00:00:00:88:88";
    regObj["agentVersion"] = "1.0.0";
    regObj["os"] = "Linux";

    auto regResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/register", regObj.serialize());
    KMS_TEST_CHECK(regResp.statusCode == 200, "Device registration must succeed");
    auto regJson = core::json::Value::parse(regResp.body);
    std::string devToken = regJson["authToken"].asString();

    (void)DeviceRegistryService::instance().approveDevice(devId);

    // 1. Initial Frame Upload & Fetch
    std::vector<uint8_t> mockBgra(320 * 180 * 4, 200);
    auto bmpBuf = core::media::wrapBmp(mockBgra.data(), 320, 180);
    std::string screenPayload(reinterpret_cast<const char*>(bmpBuf.data()), bmpBuf.size());

    auto uploadResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/" + devId + "/screen?id=" + devId, screenPayload, devToken, "image/bmp");
    KMS_TEST_CHECK(uploadResp.statusCode == 200, "Screen upload must succeed");

    (void)console::api::KmsApiClient::instance().setupAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
    auto loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    if (!loginRes.isOk()) {
        loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "Admin Pass 123");
    }
    if (!loginRes.isOk()) {
        (void)AuthService::instance().setupInitialAdmin("admin@karunya.edu", "admin", "AdminPass#2026!", "Administrator");
        loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    }
    KMS_TEST_CHECK(loginRes.isOk(), "Admin login must succeed");

    auto f1 = console::api::KmsApiClient::instance().fetchScreenFrame(devId, false, 0);
    KMS_TEST_CHECK(f1.statusCode == 200, "Fetch before outage must succeed (200)");

    // 2. Simulate Server Restart (Stop Server)
    testServer->stop();

    // Query server while offline -> returns 0 (Connection refused / network drop)
    auto fOffline = console::api::KmsApiClient::instance().fetchScreenFrame(devId, false, f1.timestampMs);
    KMS_TEST_CHECK(fOffline.statusCode == 0, "Fetch during server restart/outage must return 0 (network error)");

    // 3. Restart Server on same port
    testServer = std::make_unique<server::http::HttpServer>("127.0.0.1", testPort, false);
    server::api::ApiController::registerRoutes(testServer->router());
    KMS_TEST_CHECK(testServer->start().isOk(), "Server must restart successfully on same port");

    // Re-authenticate & resume telemetry
    loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "AdminPass#2026!");
    if (!loginRes.isOk()) {
        loginRes = console::api::KmsApiClient::instance().login("admin@karunya.edu", "Admin Pass 123");
    }
    KMS_TEST_CHECK(loginRes.isOk(), "Re-login after server restart must succeed");

    // Upload fresh frame after restart
    uploadResp = sendSocketHttp("127.0.0.1", testPort, "POST", "/api/v1/devices/" + devId + "/screen?id=" + devId, screenPayload, devToken, "image/bmp");
    KMS_TEST_CHECK(uploadResp.statusCode == 200, "Screen upload after server restart must succeed");

    // Fetch frame again after server restart
    auto f2 = console::api::KmsApiClient::instance().fetchScreenFrame(devId, false, 0);
    KMS_TEST_CHECK(f2.statusCode == 200, "Screen fetch after server restart recovery must succeed (200)");
    KMS_TEST_CHECK(!f2.data.empty(), "Recovered frame data must not be empty");

    testServer->stop();
    std::cout << "[PASS] testReconnectAndServerRestartRecovery\n";
}


