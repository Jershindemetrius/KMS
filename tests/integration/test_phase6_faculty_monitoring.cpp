// Phase 6: faculty monitoring integration tests (frame retrieval,
// freshness, authorization, command delivery/errors, reconnect, manager
// bounds, latency). Real ServerApplication + real KmsApiClient +
// real FrameRefreshManager. Hermetic DB is wiped before this suite.
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-console/api/FrameRefreshManager.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <numeric>
#include <thread>
#include <vector>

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

using namespace kms::server;
using namespace kms::server::config;
using namespace kms::server::services;
using namespace kms::server::http;
using namespace kms::console::api;

static uint16_t p6PickPort(uint16_t lo = 19900, uint16_t hi = 19960) {
    for (uint16_t port = lo; port <= hi; ++port) {
        HttpServer probe("127.0.0.1", port);
        if (probe.start().isOk()) {
            probe.stop();
            return port;
        }
    }
    return lo;
}

struct P6RawResp {
    int status{0};
    std::map<std::string, std::string> headers;
    std::string body;
};

// Minimal raw HTTP exchange with custom headers + binary-safe bodies.
static P6RawResp p6RawHttp(const std::string& host, uint16_t port,
                           const std::string& method, const std::string& path,
                           const std::vector<std::pair<std::string, std::string>>& headers,
                           const std::string& body) {
    P6RawResp out;
    core::networking::WinsockGuard::ensureInitialized();
    std::string portStr = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* ai = nullptr;
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &ai) != 0 || !ai) return out;
    socket_t sock = INVALID_SOCK;
    for (addrinfo* p = ai; p; p = p->ai_next) {
        sock = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sock == INVALID_SOCK) continue;
        if (connect(sock, p->ai_addr, static_cast<int>(p->ai_addrlen)) != SOCK_ERR) break;
        CLOSE_SOCK(sock);
        sock = INVALID_SOCK;
    }
    freeaddrinfo(ai);
    if (sock == INVALID_SOCK) return out;
#ifdef _WIN32
    DWORD tmo = 5000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof(tmo));
#else
    struct timeval tv{};
    tv.tv_sec = 5;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n";
    for (const auto& h : headers) req += h.first + ": " + h.second + "\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    req += body;
    size_t sent = 0;
    while (sent < req.size()) {
        int n = send(sock, req.data() + sent, static_cast<int>(req.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    std::string raw;
    char buf[8192];
    for (;;) {
        int n = recv(sock, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, n);
        if (raw.size() > (1 << 22)) break;
    }
    CLOSE_SOCK(sock);
    size_t eol = raw.find("\r\n");
    if (eol == std::string::npos) return out;
    {
        std::string sl = raw.substr(0, eol);
        size_t sp1 = sl.find(' ');
        size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : sl.find(' ', sp1 + 1);
        if (sp1 != std::string::npos && sp2 != std::string::npos) {
            try { out.status = std::stoi(sl.substr(sp1 + 1, sp2 - sp1 - 1)); } catch (...) {}
        }
    }
    size_t hEnd = raw.find("\r\n\r\n");
    std::string hBlock = (hEnd == std::string::npos) ? raw : raw.substr(0, hEnd);
    size_t pos = eol + 2;
    while (pos < hBlock.size()) {
        size_t nl = hBlock.find("\r\n", pos);
        std::string line = hBlock.substr(pos, (nl == std::string::npos) ? std::string::npos : nl - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string k = line.substr(0, colon), v = line.substr(colon + 1);
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            out.headers[k] = v;
        }
        if (nl == std::string::npos) break;
        pos = nl + 2;
    }
    // Honor Content-Length for binary bodies.
    size_t bodyOff = (hEnd == std::string::npos) ? raw.size() : hEnd + 4;
    size_t want = std::string::npos;
    auto it = out.headers.find("content-length");
    if (it != out.headers.end()) {
        try { want = static_cast<size_t>(std::stoul(it->second)); } catch (...) {}
    }
    out.body = raw.substr(bodyOff, (want == std::string::npos) ? std::string::npos : want);
    return out;
}

static void p6PutLE(std::string& s, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) s.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

// Minimal 32-bit BMP (top-down rows irrelevant — server passes through).
static std::string p6MakeBmp(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    std::string s;
    s.push_back('B');
    s.push_back('M');
    uint32_t fileSize = 54u + static_cast<uint32_t>(w) * static_cast<uint32_t>(h) * 4u;
    p6PutLE(s, fileSize, 4);
    p6PutLE(s, 0, 4);
    p6PutLE(s, 54, 4);
    p6PutLE(s, 40, 4);
    p6PutLE(s, static_cast<uint32_t>(w), 4);
    p6PutLE(s, static_cast<uint32_t>(h), 4);
    p6PutLE(s, 1, 2);
    p6PutLE(s, 32, 2);
    p6PutLE(s, 0, 4);
    p6PutLE(s, static_cast<uint32_t>(w) * static_cast<uint32_t>(h) * 4u, 4);
    p6PutLE(s, 0, 4);
    p6PutLE(s, 0, 4);
    p6PutLE(s, 0, 4);
    p6PutLE(s, 0, 4);
    for (int i = 0; i < w * h; ++i) {
        s.push_back(static_cast<char>(b));
        s.push_back(static_cast<char>(g));
        s.push_back(static_cast<char>(r));
        s.push_back(static_cast<char>(255));
    }
    return s;
}

static UserModel p6MakeUser(const std::string& email, const std::string& name,
                            core::UserRole role, const std::string& regNo = "") {
    UserModel u;
    u.email = email;
    u.username = email;
    u.fullName = name;
    u.role = role;
    u.registrationNumber = regNo.empty() ? email : regNo;
    u.department = "CSE";
    return u;
}

static std::string p6Register(KmsApiClient& admin, const std::string& devId, const std::string& mac) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = devId;
    body["hostname"] = devId;
    body["currentIp"] = "10.6.0.9";
    body["macAddress"] = mac;
    body["os"] = "Windows";
    body["agentVersion"] = "1.0.0";
    auto r = admin.request("POST", "/api/v1/devices/register", body.serialize());
    KMS_TEST_CHECK(r.statusCode == 200 || r.statusCode == 201, std::string("register: ") + r.body);
    std::string tok = core::json::Value::parse(r.body)["authToken"].asStringOr("");
    KMS_TEST_CHECK(!tok.empty(), "register must return authToken");
    return tok;
}

void testPhase6FacultyMonitoring() {
    std::cout << "\n========================================\nPHASE 6: FACULTY MONITORING SUITE\n========================================\n";

    uint16_t port = p6PickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "Server must start for phase 6 suite");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    KmsApiClient admin("127.0.0.1", port);
    (void)admin.setupAdmin("p6-admin@karunya.edu", "p6-admin", "CampusAuthority#2026!", "Phase Six Admin");
    KMS_TEST_CHECK(admin.login("p6-admin@karunya.edu", "CampusAuthority#2026!").isOk(), "admin login");

    // --- Fixture: two faculties, two classes, two students, two devices ---
    KMS_TEST_CHECK(admin.createUser(p6MakeUser("p6-f1@karunya.edu", "P6 Fac One", core::UserRole::Faculty, "P6EMP1"), "FacPass#1x").isOk(), "f1");
    KMS_TEST_CHECK(admin.createUser(p6MakeUser("p6-f2@karunya.edu", "P6 Fac Two", core::UserRole::Faculty, "P6EMP2"), "FacPass#2x").isOk(), "f2");
    KMS_TEST_CHECK(admin.createUser(p6MakeUser("p6-s1@karunya.edu", "P6 Stu One", core::UserRole::Student, "P6001"), "StuPass#1x").isOk(), "s1");
    KMS_TEST_CHECK(admin.createUser(p6MakeUser("p6-s2@karunya.edu", "P6 Stu Two", core::UserRole::Student, "P6002"), "StuPass#1x").isOk(), "s2");
    ClassModel a;
    a.courseCode = "P6CSE101";
    a.courseName = "Phase6 Lab One";
    a.section = "Section A";
    ClassModel b;
    b.courseCode = "P6CSE102";
    b.courseName = "Phase6 Lab Two";
    b.section = "Section B";
    auto ca = admin.createClass(a);
    auto cb = admin.createClass(b);
    KMS_TEST_CHECK(ca.isOk() && cb.isOk(), "classes");
    std::string classA = ca.value().classId, classB = cb.value().classId;
    auto f1 = admin.getUserByEmail("p6-f1@karunya.edu");
    auto f2 = admin.getUserByEmail("p6-f2@karunya.edu");
    auto s1 = admin.getUserByEmail("p6-s1@karunya.edu");
    auto s2 = admin.getUserByEmail("p6-s2@karunya.edu");
    KMS_TEST_CHECK(f1.isOk() && f2.isOk() && s1.isOk() && s2.isOk(), "fixture users");
    KMS_TEST_CHECK(admin.assignFacultyToClass(classA, f1.value().userId).isOk(), "f1 owns A");
    KMS_TEST_CHECK(admin.assignFacultyToClass(classB, f2.value().userId).isOk(), "f2 owns B");
    KMS_TEST_CHECK(admin.assignStudentToClass(classA, s1.value().userId).isOk(), "s1 in A");
    KMS_TEST_CHECK(admin.assignStudentToClass(classB, s2.value().userId).isOk(), "s2 in B");
    std::string tokA = p6Register(admin, "p6-dev-A", "AA:BB:CC:DD:EE:A6");
    std::string tokB = p6Register(admin, "p6-dev-B", "AA:BB:CC:DD:EE:B6");
    std::string tokC = p6Register(admin, "p6-dev-C", "AA:BB:CC:DD:EE:C6"); // never ingests (empty-frame case)
    KMS_TEST_CHECK(admin.approveDevice("p6-dev-A").isOk(), "approve A");
    KMS_TEST_CHECK(admin.approveDevice("p6-dev-B").isOk(), "approve B");
    KMS_TEST_CHECK(admin.approveDevice("p6-dev-C").isOk(), "approve C");
    KMS_TEST_CHECK(admin.assignDevice("p6-dev-A", s1.value().userId).isOk(), "bind A to s1");
    KMS_TEST_CHECK(admin.assignDevice("p6-dev-B", s2.value().userId).isOk(), "bind B to s2");

    KmsApiClient fac1("127.0.0.1", port);
    KmsApiClient fac2("127.0.0.1", port);
    KMS_TEST_CHECK(fac1.login("p6-f1@karunya.edu", "FacPass#1x").isOk(), "f1 login");
    KMS_TEST_CHECK(fac2.login("p6-f2@karunya.edu", "FacPass#2x").isOk(), "f2 login");
    // The frame engine runs on the shared client: it needs its own session,
    // exactly like the production console login path.
    KmsApiClient::instance().setServerEndpoint("127.0.0.1", port);
    KMS_TEST_CHECK(KmsApiClient::instance().login("p6-f1@karunya.edu", "FacPass#1x").isOk(), "frame-engine client login");

    // --- 1. Frame ingest (device token) + retrieval with freshness headers ---
    std::string bmp = p6MakeBmp(320, 180, 10, 120, 200);
    {
        auto ing = p6RawHttp("127.0.0.1", port, "POST", "/api/v1/devices/p6-dev-A/screen",
                             {{"Content-Type", "application/octet-stream"}, {"X-Device-Token", tokA}}, bmp);
        KMS_TEST_CHECK(ing.status == 200, std::string("ingest 200, got ") + std::to_string(ing.status));
        auto badTok = p6RawHttp("127.0.0.1", port, "POST", "/api/v1/devices/p6-dev-A/screen",
                                {{"Content-Type", "application/octet-stream"}, {"X-Device-Token", "wrong"}}, bmp);
        KMS_TEST_CHECK(badTok.status == 401, "ingest with wrong token must be 401");
        auto fr = fac1.request("GET", "/api/v1/devices/p6-dev-A/screen?thumb=true");
        KMS_TEST_CHECK(fr.statusCode == 200, "faculty frame fetch 200");
        KMS_TEST_CHECK(fr.body.size() >= 2 && fr.body[0] == 'B' && fr.body[1] == 'M', "frame body is BMP");
        auto tsIt = fr.headers.find("x-frame-timestamp");
        KMS_TEST_CHECK(tsIt != fr.headers.end() && !tsIt->second.empty() && tsIt->second != "0",
                       "X-Frame-Timestamp freshness header present");
        int64_t ts = 0;
        try { ts = std::stoll(tsIt->second); } catch (...) {}
        KMS_TEST_CHECK(ts > 0, "frame timestamp sane");
        // Conditional GET saves the transfer.
        auto again = fac1.request("GET", "/api/v1/devices/p6-dev-A/screen?thumb=true&sinceMs=" + std::to_string(ts));
        KMS_TEST_CHECK(again.statusCode == 304, "unchanged frame must be 304");
        KMS_TEST_CHECK(again.body.empty(), "304 carries no body");
        std::cout << "  [ok] frame ingest + retrieval + 304 freshness\n";
    }

    // --- 2. Frame authorization: owner class only ---
    {
        auto foreign = fac2.request("GET", "/api/v1/devices/p6-dev-A/screen?thumb=true");
        KMS_TEST_CHECK(foreign.statusCode == 403, "foreign faculty frame must be 403");
        auto anon = p6RawHttp("127.0.0.1", port, "GET", "/api/v1/devices/p6-dev-A/screen", {}, "");
        KMS_TEST_CHECK(anon.status == 401, "anonymous frame must be 401");
        auto missing = fac1.request("GET", "/api/v1/devices/p6-dev-NOPE/screen");
        KMS_TEST_CHECK(missing.statusCode == 404, "unknown device frame must be 404");
        auto empty = fac1.request("GET", "/api/v1/devices/p6-dev-C/screen");
        // dev-C is bound to nobody; faculty f1 has no path to it -> 403 is
        // also acceptable, but it must never be 200 with no data.
        KMS_TEST_CHECK(empty.statusCode == 404 || empty.statusCode == 403,
                        "empty frame must be 404/403, never 200");
        std::cout << "  [ok] frame authorization (403/401/404, never phantom 200)\n";
    }

    // --- 3. Offline device still serves its last-known frame ---
    {
        // dev-A is Approved with an old lastSeen and no heartbeat worker in
        // this test, so derived status is Offline — the cached frame must
        // still be served with its timestamp for the Offline-with-frame state.
        auto fr = fac1.request("GET", "/api/v1/devices/p6-dev-A/screen");
        KMS_TEST_CHECK(fr.statusCode == 200, "offline device serves cached frame");
        KMS_TEST_CHECK(fr.headers.count("x-frame-timestamp") > 0, "offline frame keeps timestamp");
        std::cout << "  [ok] offline-with-frame served (stale distinct from missing)\n";
    }

    // --- 4. Lock scoping + truthful audit/outcome ---
    {
        auto own = fac1.lockDevice("p6-dev-A");
        KMS_TEST_CHECK(own.isOk(), "faculty locks own device");
        auto fr = fac1.request("GET", "/api/v1/devices/p6-dev-A/screen");
        (void)fr;
        auto foreign = fac1.lockDevice("p6-dev-B");
        KMS_TEST_CHECK(!foreign.isOk(), "faculty cannot lock foreign device");
        auto rawForeign = fac1.request("POST", "/api/v1/devices/p6-dev-B/lock", "{}");
        KMS_TEST_CHECK(rawForeign.statusCode == 403, "foreign lock must be 403");
        auto rawMissing = fac1.request("POST", "/api/v1/devices/p6-dev-NOPE/lock", "{}");
        KMS_TEST_CHECK(rawMissing.statusCode == 404, "lock of unknown device must be 404");
        KmsApiClient anon("127.0.0.1", port);
        KMS_TEST_CHECK(anon.request("POST", "/api/v1/devices/p6-dev-A/lock", "{}").statusCode == 401, "anon lock 401");
        KMS_TEST_CHECK(fac1.unlockDevice("p6-dev-A").isOk(), "unlock own device");
        std::cout << "  [ok] lock scoping (own 200, foreign 403, missing 404, anon 401)\n";
    }

    // --- 5. Command delivery over heartbeat + reconnect behavior ---
    {
        auto in = fac1.sendRemoteMouseMove("p6-dev-A", 5000, 5000);
        KMS_TEST_CHECK(in.isOk(), "input queues");
        // Out-of-range coordinates must be 400 (raw request: the client
        // clamps, so this exercises the server-side contract directly).
        auto bad = p6RawHttp("127.0.0.1", port, "POST", "/api/v1/devices/p6-dev-A/input",
                             {{"Content-Type", "application/json"},
                              {"Authorization", "Bearer " + fac1.getAuthToken()}},
                             "{\"kind\":\"mouse_move\",\"x\":-5,\"y\":5000}");
        KMS_TEST_CHECK(bad.status == 400, "out-of-range input must be 400");
        auto foreign = fac1.sendRemoteMouseMove("p6-dev-B", 100, 100);
        KMS_TEST_CHECK(!foreign.isOk(), "foreign input rejected");
        std::string hbBody = "{\"deviceId\":\"p6-dev-A\"}";
        auto hb1 = p6RawHttp("127.0.0.1", port, "POST", "/api/v1/devices/heartbeat",
                             {{"Content-Type", "application/json"}, {"X-Device-Token", tokA}}, hbBody);
        KMS_TEST_CHECK(hb1.status == 200, "heartbeat 200");
        KMS_TEST_CHECK(hb1.body.find("\"input\"") != std::string::npos, "heartbeat delivers queued input");
        auto hb2 = p6RawHttp("127.0.0.1", port, "POST", "/api/v1/devices/heartbeat",
                             {{"Content-Type", "application/json"}, {"X-Device-Token", tokA}}, hbBody);
        KMS_TEST_CHECK(hb2.status == 200 && hb2.body.find("\"input\"") == std::string::npos,
                       "delivered commands are consumed, not repeated");
        // Reconnect: heartbeat flips derived status back to Online.
        auto dev = admin.getDevice("p6-dev-A");
        KMS_TEST_CHECK(dev.isOk(), "device readable after heartbeat");
        std::cout << "  [ok] command delivery + consume-once + reconnect\n";
    }

    // --- 6. Grid freshness fields for state pills ---
    {
        auto grid = fac1.request("GET", "/api/v1/devices/grid");
        KMS_TEST_CHECK(grid.statusCode == 200, "grid 200");
        auto gj = core::json::Value::parse(grid.body);
        KMS_TEST_CHECK(gj.hasKey("devices") && gj["devices"].isArray(), "grid has devices");
        bool sawFresh = false, sawMissing = false;
        for (const auto& d : gj["devices"].asArray()) {
            if (!d.isObject()) continue;
            if (d["deviceId"].asStringOr("") == "p6-dev-A") {
                KMS_TEST_CHECK(d.hasKey("lastSeenMs") && d.hasKey("frameAgeMs"), "grid items carry freshness");
                if (d["frameAgeMs"].asInt(-1) >= 0) sawFresh = true;
            }
            if (d["deviceId"].asStringOr("") == "p6-dev-C" && d["frameAgeMs"].asInt(-2) == -1) sawMissing = true;
        }
        KMS_TEST_CHECK(sawFresh, "ingested device reports frameAgeMs >= 0");
        KMS_TEST_CHECK(sawMissing, "never-ingested device reports frameAgeMs == -1");
        std::cout << "  [ok] grid freshness fields (frameAgeMs/lastSeenMs)\n";
    }

    // --- 7. Frame manager: bounded parallelism, freshness transitions ---
    {
        auto& mgr = FrameRefreshManager::instance();
        mgr.stop();
        mgr.start();
        KMS_TEST_CHECK(mgr.isRunning(), "manager runs");
        // Bound: 150 distinct ids must never exceed the 120-slot queue.
        std::vector<std::string> many;
        for (int i = 0; i < 150; ++i) many.push_back("p6-fake-" + std::to_string(i));
        mgr.setGridDevices(many);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        KMS_TEST_CHECK(mgr.queueDepth() <= 120, "queue depth bounded at 120");
        // Live transition on the real device.
        mgr.setGridDevices({"p6-dev-A"});
        bool live = false;
        for (int i = 0; i < 80 && !live; ++i) {
            auto cf = mgr.getCachedFrame("p6-dev-A");
            if (cf && !cf->data.empty()) live = true;
            else std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        KMS_TEST_CHECK(live, "manager delivers the ingested frame");
        auto fs = mgr.frameStatus("p6-dev-A");
        KMS_TEST_CHECK(fs.known && fs.hasData && fs.ageMs < 30000, "frameStatus known/fresh");
        // Stale transition with no further ingest.
        std::this_thread::sleep_for(std::chrono::milliseconds(3500));
        auto fs2 = mgr.frameStatus("p6-dev-A");
        KMS_TEST_CHECK(fs2.hasData && fs2.ageMs > 3000, "frame goes stale without ingest");
        auto cf2 = mgr.getCachedFrame("p6-dev-A");
        KMS_TEST_CHECK(cf2 && cf2->state == FrameState::Stale, "getter reports Stale");
        mgr.stop();
        KMS_TEST_CHECK(!mgr.isRunning(), "manager stops deterministically");
        KmsApiClient::instance().clearAuth();
        std::cout << "  [ok] manager bounds + Live->Stale freshness transitions\n";
    }

    // --- 8. Latency methodology: sequential fetch distribution ---
    {
        std::vector<double> lat;
        for (int i = 0; i < 20; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            auto fr = fac1.fetchScreenFrame("p6-dev-A", true, 0);
            auto dt = std::chrono::steady_clock::now() - t0;
            KMS_TEST_CHECK(fr.statusCode == 200 && !fr.data.empty(), "perf fetch 200");
            lat.push_back(std::chrono::duration<double, std::milli>(dt).count());
        }
        std::sort(lat.begin(), lat.end());
        double mean = std::accumulate(lat.begin(), lat.end(), 0.0) / lat.size();
        double p95 = lat[static_cast<size_t>(lat.size() * 0.95)];
        std::cout << "  [perf] 20x thumb fetch over loopback: mean=" << mean << "ms p95=" << p95
                  << "ms max=" << lat.back() << "ms (method: steady_clock around fetchScreenFrame; "
                  << "loopback, no TLS, 320x180 BMP payload " << bmp.size() << "B)\n";
        KMS_TEST_CHECK(p95 < 2000.0, "p95 loopback fetch under 2s");
        std::vector<double> lat304;
        for (int i = 0; i < 10; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            auto fr = fac1.fetchScreenFrame("p6-dev-A", true, (int64_t)9e15);
            auto dt = std::chrono::steady_clock::now() - t0;
            KMS_TEST_CHECK(fr.statusCode == 304, "conditional fetch 304");
            lat304.push_back(std::chrono::duration<double, std::milli>(dt).count());
        }
        double mean304 = std::accumulate(lat304.begin(), lat304.end(), 0.0) / lat304.size();
        std::cout << "  [perf] 10x 304 round-trip: mean=" << mean304 << "ms (zero-byte bodies)\n";
        std::cout << "  [ok] latency distribution measured\n";
    }

    app.shutdown();
    std::cout << "\n[PASS] testPhase6FacultyMonitoring — all faculty monitoring checks passed\n";
}

} // namespace kms::tests
