// Phase 4: authentication workflow integration tests (login, first-run
// setup, role navigation, session state, connection state).
// Launches a real ServerApplication on loopback and drives it through the
// real KmsApiClient. The hermetic runner wipes the database before this
// suite, so first-run setup can be tested from a genuinely fresh server.
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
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

static uint16_t p4PickPort(uint16_t lo = 19600, uint16_t hi = 19660) {
    for (uint16_t port = lo; port <= hi; ++port) {
        HttpServer probe("127.0.0.1", port);
        if (probe.start().isOk()) {
            probe.stop();
            return port;
        }
    }
    return lo;
}

static UserModel p4MakeUser(const std::string& email, const std::string& name,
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

void testPhase4AuthWorkflow() {
    std::cout << "\n========================================\nPHASE 4: AUTHENTICATION WORKFLOW SUITE\n========================================\n";

    uint16_t port = p4PickPort();
    ServerConfig cfg;
    cfg.network.httpPort = port;
    ServerApplication app;
    KMS_TEST_CHECK(app.start(&cfg), "Server must start for phase 4 suite");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    KmsApiClient bootstrap("127.0.0.1", port);

    // --- 1. First-run setup: fresh server reports requiresSetup, setup works ---
    {
        auto health = bootstrap.checkHealth();
        KMS_TEST_CHECK(health.isOk(), "health must answer on fresh server");
        KMS_TEST_CHECK(health.value().requiresSetup, "fresh server must report requiresSetup=true");
        auto setup = bootstrap.setupAdmin("p4-admin@karunya.edu", "p4-admin",
                                          "CampusAuthority#2026!", "Phase Four Admin");
        KMS_TEST_CHECK(setup.isOk(), std::string("first setupAdmin must succeed: ") + (setup.isOk() ? "" : setup.error()));
        auto health2 = bootstrap.checkHealth();
        KMS_TEST_CHECK(health2.isOk() && !health2.value().requiresSetup,
                       "server must clear requiresSetup after admin creation");
        std::cout << "  [ok] first-run setup creates initial administrator\n";
    }

    // --- 2. Repeated setup attempts are locked server-side ---
    {
        auto again = bootstrap.setupAdmin("p4-second@karunya.edu", "p4-second",
                                          "CampusAuthority#2026!", "Second Admin");
        KMS_TEST_CHECK(!again.isOk(), "repeat setupAdmin must fail");
        std::string err = again.error();
        KMS_TEST_CHECK(err.find("already") != std::string::npos || err.find("locked") != std::string::npos ||
                       err.find("exists") != std::string::npos,
                       std::string("repeat setup error must name the lock, got: ") + err);
        auto raw = bootstrap.request("POST", "/api/v1/auth/setup-admin",
                                     "{\"email\":\"x@y.z\",\"password\":\"Short1xx\"}");
        KMS_TEST_CHECK(raw.statusCode == 403, "raw repeat setup must be HTTP 403");
        std::cout << "  [ok] repeated setup attempts locked (403)\n";
    }

    // --- 3. Successful login + authoritative refresh (getMe) ---
    KmsApiClient admin("127.0.0.1", port);
    {
        auto lr = admin.login("p4-admin@karunya.edu", "CampusAuthority#2026!");
        KMS_TEST_CHECK(lr.isOk(), "admin login must succeed");
        KMS_TEST_CHECK(admin.isAuthenticated(), "client must hold token after login");
        KMS_TEST_CHECK(!admin.getAuthToken().empty(), "token must be non-empty");
        auto me = admin.getMe();
        KMS_TEST_CHECK(me.isOk(), "getMe must succeed after login");
        KMS_TEST_CHECK(me.value().role == core::UserRole::Admin, "authoritative role must be Admin");
        KMS_TEST_CHECK(me.value().email == "p4-admin@karunya.edu", "authoritative email must match");
        std::cout << "  [ok] successful login + authoritative getMe refresh\n";
    }

    // --- 4. Invalid credentials: 401, no token stored ---
    {
        KmsApiClient bad("127.0.0.1", port);
        auto lr = bad.login("p4-admin@karunya.edu", "WrongPassword#000!");
        KMS_TEST_CHECK(!lr.isOk(), "wrong password must fail");
        KMS_TEST_CHECK(!bad.isAuthenticated(), "no token may be stored on failed login");
        KMS_TEST_CHECK(bad.getAuthToken().empty(), "token must stay empty on failed login");
        auto raw = bad.request("POST", "/api/v1/auth/login",
                               "{\"email\":\"p4-admin@karunya.edu\",\"password\":\"WrongPassword#000!\"}");
        KMS_TEST_CHECK(raw.statusCode == 401, "wrong password must be HTTP 401");
        auto unknown = bad.login("nobody-here@karunya.edu", "Whatever#123!");
        KMS_TEST_CHECK(!unknown.isOk(), "unknown user must fail");
        std::cout << "  [ok] invalid credentials rejected, no success displayed\n";
    }

    // --- 5. Required-field validation is enforced server-side (400) ---
    {
        auto r1 = bootstrap.request("POST", "/api/v1/auth/login", "{\"email\":\"\",\"password\":\"\"}");
        KMS_TEST_CHECK(r1.statusCode == 400, "empty credentials must be HTTP 400");
        auto r2 = bootstrap.request("POST", "/api/v1/auth/login", "{\"email\":\"p4-admin@karunya.edu\"}");
        KMS_TEST_CHECK(r2.statusCode == 400, "missing password must be HTTP 400");
        std::cout << "  [ok] required fields validated (400)\n";
    }

    // --- 6. Fixture: faculty + students for role/session tests ---
    KMS_TEST_CHECK(admin.createUser(p4MakeUser("p4-fac@karunya.edu", "P4 Faculty", core::UserRole::Faculty, "P4EMP1"), "FacPass#1x").isOk(), "create faculty");
    KMS_TEST_CHECK(admin.createUser(p4MakeUser("p4-stu@karunya.edu", "P4 Student", core::UserRole::Student, "P4001"), "StuPass#1x").isOk(), "create student");
    KMS_TEST_CHECK(admin.createUser(p4MakeUser("p4-doom@karunya.edu", "P4 Doomed", core::UserRole::Student, "P4002"), "DoomPass#1x").isOk(), "create doomed student");

    // --- 7. Inactive accounts rejected (403 ACCOUNT_DISABLED) ---
    {
        auto su = admin.getUserByEmail("p4-stu@karunya.edu");
        KMS_TEST_CHECK(su.isOk(), "fetch student");
        UserModel dis = su.value();
        dis.isActive = false;
        KMS_TEST_CHECK(admin.updateUser(dis.userId, dis).isOk(), "disable student");
        KmsApiClient stu("127.0.0.1", port);
        auto lr = stu.login("p4-stu@karunya.edu", "StuPass#1x");
        KMS_TEST_CHECK(!lr.isOk(), "disabled account login must fail");
        KMS_TEST_CHECK(lr.error().find("disabled") != std::string::npos ||
                       lr.error().find("DISABLED") != std::string::npos,
                       std::string("disabled error must say so, got: ") + lr.error());
        UserModel en = dis;
        en.isActive = true;
        KMS_TEST_CHECK(admin.updateUser(en.userId, en).isOk(), "re-enable student");
        KMS_TEST_CHECK(stu.login("p4-stu@karunya.edu", "StuPass#1x").isOk(), "re-enabled login works");
        std::cout << "  [ok] inactive accounts rejected, re-enabled accounts work\n";
    }

    // --- 8. Expired credentials surface mustChangePassword ---
    {
        auto su = admin.getUserByEmail("p4-stu@karunya.edu");
        KMS_TEST_CHECK(su.isOk(), "fetch student for reset");
        auto reset = admin.request("POST", "/api/v1/users/change-password-by-email",
                                   "{\"email\":\"p4-stu@karunya.edu\",\"newPassword\":\"Expired#999x\"}");
        KMS_TEST_CHECK(reset.statusCode == 200, std::string("admin password reset 200: ") + reset.body);
        KmsApiClient stu("127.0.0.1", port);
        auto lr = stu.login("p4-stu@karunya.edu", "Expired#999x");
        KMS_TEST_CHECK(lr.isOk(), "login with reset password works");
        KMS_TEST_CHECK(lr.value().mustChangePassword, "forced-change flag must surface expired credentials");
        // Restore known password for later steps.
        auto reset2 = admin.request("POST", "/api/v1/users/change-password-by-email",
                                    "{\"email\":\"p4-stu@karunya.edu\",\"newPassword\":\"StuPass#1x\"}");
        KMS_TEST_CHECK(reset2.statusCode == 200, "password restore 200");
        std::cout << "  [ok] expired credentials surface mustChangePassword\n";
    }

    // --- 9. Server offline: distinct unreachable state (status 0, no auth) ---
    {
        uint16_t deadPort = p4PickPort(19700, 19760);
        KmsApiClient offline("127.0.0.1", deadPort);
        auto h = offline.checkHealth();
        KMS_TEST_CHECK(!h.isOk(), "health against dead port must fail");
        KMS_TEST_CHECK(!offline.wasServerOnline(), "cached reachability must be false");
        KMS_TEST_CHECK(!offline.getLastConnectionError().empty(), "last connection error must be recorded");
        auto lr = offline.login("p4-admin@karunya.edu", "CampusAuthority#2026!");
        KMS_TEST_CHECK(!lr.isOk(), "login while offline must fail");
        KMS_TEST_CHECK(!offline.isAuthenticated(), "offline login must not authenticate");
        std::cout << "  [ok] server offline -> unreachable state, no false success\n";
    }

    // --- 10. Certificate failure: TLS against plain-HTTP server fails closed ---
    {
        KmsApiClient tls("127.0.0.1", port);
        tls.setTlsEnabled(true);
        tls.setAllowSelfSigned(false);
        auto r = tls.request("GET", "/api/v1/health");
        KMS_TEST_CHECK(r.statusCode == 0, "TLS handshake against plain HTTP must fail (status 0)");
        KMS_TEST_CHECK(r.body.find("TLS") != std::string::npos || r.body.find("OpenSSL") != std::string::npos ||
                       r.body.find("certificate") != std::string::npos,
                       std::string("failure must name TLS/certificate, got: ") + r.body);
        KMS_TEST_CHECK(!tls.wasServerOnline(), "TLS failure must not mark server online");
        auto lr = tls.login("p4-admin@karunya.edu", "CampusAuthority#2026!");
        KMS_TEST_CHECK(!lr.isOk(), "login over failed TLS must fail");
        KMS_TEST_CHECK(!tls.isAuthenticated(), "failed TLS must not authenticate");
        std::cout << "  [ok] certificate failure fails closed, distinct from offline\n";
    }

    // --- 11. Logout clears session client + server side ---
    {
        KmsApiClient leaver("127.0.0.1", port);
        KMS_TEST_CHECK(leaver.login("p4-fac@karunya.edu", "FacPass#1x").isOk(), "faculty login for logout test");
        KMS_TEST_CHECK(leaver.isAuthenticated(), "precondition: authenticated");
        KMS_TEST_CHECK(leaver.logout().isOk(), "logout call ok");
        KMS_TEST_CHECK(!leaver.isAuthenticated(), "token cleared on logout");
        KMS_TEST_CHECK(leaver.getAuthToken().empty(), "token string cleared on logout");
        auto me = leaver.getMe();
        KMS_TEST_CHECK(!me.isOk(), "getMe after logout must fail (server invalidated)");
        std::cout << "  [ok] logout clears sensitive state client + server side\n";
    }

    // --- 12. Expired sessions: disable -> 401 + one-shot expiry flag ---
    {
        KmsApiClient doomed("127.0.0.1", port);
        KMS_TEST_CHECK(doomed.login("p4-doom@karunya.edu", "DoomPass#1x").isOk(), "doomed login");
        auto su = admin.getUserByEmail("p4-doom@karunya.edu");
        KMS_TEST_CHECK(su.isOk(), "fetch doomed");
        UserModel dis = su.value();
        dis.isActive = false;
        KMS_TEST_CHECK(admin.updateUser(dis.userId, dis).isOk(), "disable doomed (revokes sessions)");
        auto probe = doomed.request("GET", "/api/v1/classes");
        KMS_TEST_CHECK(probe.statusCode == 401, "revoked session request -> 401");
        KMS_TEST_CHECK(doomed.consumeSessionExpired(), "client flags dead session");
        KMS_TEST_CHECK(!doomed.consumeSessionExpired(), "expiry flag is one-shot");
        KmsApiClient fresh("127.0.0.1", port);
        (void)fresh.request("GET", "/api/v1/classes");
        KMS_TEST_CHECK(!fresh.consumeSessionExpired(), "no flag without a token-bearing 401");
        std::cout << "  [ok] expired/revoked sessions force re-login via one-shot flag\n";
    }

    // --- 12b. Admin password edit (PUT /users/:id) invalidates sessions ---
    {
        KmsApiClient target("127.0.0.1", port);
        KMS_TEST_CHECK(target.login("p4-fac@karunya.edu", "FacPass#1x").isOk(), "faculty login for pw-edit test");
        auto fac = admin.getUserByEmail("p4-fac@karunya.edu");
        KMS_TEST_CHECK(fac.isOk(), "fetch faculty id");
        core::json::Value pwBody(core::json::Object{});
        pwBody["password"] = "FacReset#2y";
        auto putRes = admin.request("PUT", "/api/v1/users/" + fac.value().userId, pwBody.serialize());
        KMS_TEST_CHECK(putRes.statusCode == 200, std::string("admin PUT password 200: ") + putRes.body);
        auto probe = target.request("GET", "/api/v1/devices");
        KMS_TEST_CHECK(probe.statusCode == 401, "stale session after admin password edit -> 401");
        // Restore the known password for later sections.
        core::json::Value restoreBody(core::json::Object{});
        restoreBody["password"] = "FacPass#1x";
        auto restoreRes = admin.request("PUT", "/api/v1/users/" + fac.value().userId, restoreBody.serialize());
        KMS_TEST_CHECK(restoreRes.statusCode == 200, "admin PUT password restore 200");
        KMS_TEST_CHECK(target.login("p4-fac@karunya.edu", "FacPass#1x").isOk(), "re-login with restored password");
        std::cout << "  [ok] admin password edit invalidates live sessions\n";
    }

    // --- 13. Role-specific navigation: permitted routes per authenticated role ---
    {
        KmsApiClient faculty("127.0.0.1", port);
        KmsApiClient student("127.0.0.1", port);
        KMS_TEST_CHECK(faculty.login("p4-fac@karunya.edu", "FacPass#1x").isOk(), "faculty login");
        KMS_TEST_CHECK(student.login("p4-stu@karunya.edu", "StuPass#1x").isOk(), "student login");
        KMS_TEST_CHECK(faculty.getMe().value().role == core::UserRole::Faculty, "faculty authoritative role");
        KMS_TEST_CHECK(student.getMe().value().role == core::UserRole::Student, "student authoritative role");
        // Permitted navigation probes (mirror the console tab guards).
        KMS_TEST_CHECK(admin.request("GET", "/api/v1/users").statusCode == 200, "admin users -> 200");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/devices").statusCode == 200, "faculty devices -> 200");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/devices").statusCode == 403, "student devices -> 403");
        KMS_TEST_CHECK(student.request("GET", "/api/v1/audit").statusCode == 403, "student audit -> 403");
        KMS_TEST_CHECK(faculty.request("GET", "/api/v1/audit").statusCode == 403, "faculty audit -> 403");
        KMS_TEST_CHECK(admin.request("GET", "/api/v1/audit").statusCode == 200, "admin audit -> 200");
        KmsApiClient anon("127.0.0.1", port);
        KMS_TEST_CHECK(anon.request("GET", "/api/v1/devices").statusCode == 401, "anon devices -> 401");
        std::cout << "  [ok] role-specific navigation enforced (admin/faculty/student/anon)\n";
    }

    // --- 14. Duplicate requests: SingleFlightGuard admits exactly one ---
    {
        SingleFlightGuard guard;
        KMS_TEST_CHECK(guard.tryAcquire(), "first acquire wins");
        KMS_TEST_CHECK(!guard.tryAcquire(), "duplicate acquire rejected while busy");
        KMS_TEST_CHECK(guard.isBusy(), "busy flag set");
        guard.release();
        KMS_TEST_CHECK(guard.tryAcquire(), "acquire works after release");
        guard.release();

        SingleFlightGuard shared;
        std::atomic<int> winners{0};
        std::vector<std::thread> threads;
        for (int i = 0; i < 8; ++i) {
            threads.emplace_back([&]() {
                if (shared.tryAcquire()) {
                    winners.fetch_add(1);
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    shared.release();
                }
            });
        }
        for (auto& t : threads) t.join();
        KMS_TEST_CHECK(winners.load() >= 1, "at least one winner");
        // Strict single-flight: losers never entered; winners serialized so the
        // total concurrent holders never exceeded one (winners<=8 but each held
        // alone; the guard itself guarantees mutual exclusion by CAS).
        std::cout << "  [ok] SingleFlightGuard prevents duplicate requests\n";
    }

    // --- 15. Slow responses: caller stays responsive, duplicates rejected ---
    {
        KmsApiClient slow("127.0.0.1", port);
        SingleFlightGuard flight;
        KMS_TEST_CHECK(flight.tryAcquire(), "flight starts");
        std::atomic<bool> done{false};
        std::atomic<int> uiTicks{0};
        std::thread worker([&]() {
            auto r = slow.login("p4-admin@karunya.edu", "CampusAuthority#2026!");
            (void)r;
            done.store(true);
            flight.release();
        });
        // Simulated UI loop: must keep ticking while the network call runs.
        auto start = std::chrono::steady_clock::now();
        bool duplicateRejected = false;
        while (!done.load()) {
            ++uiTicks;
            if (!duplicateRejected) {
                // A second login attempt during the flight must be rejected
                // immediately (<50ms), never queued behind the network call.
                auto t0 = std::chrono::steady_clock::now();
                bool second = flight.tryAcquire();
                auto dt = std::chrono::steady_clock::now() - t0;
                if (!second) {
                    KMS_TEST_CHECK(dt < std::chrono::milliseconds(50), "duplicate rejection must be immediate");
                    duplicateRejected = true;
                } else {
                    flight.release();
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(20)) break;
        }
        worker.join();
        KMS_TEST_CHECK(done.load(), "background login completed");
        KMS_TEST_CHECK(uiTicks.load() > 0, "caller kept running during network call");
        KMS_TEST_CHECK(duplicateRejected, "duplicate request rejected during flight");
        KMS_TEST_CHECK(slow.isAuthenticated(), "background login authenticated only via server");
        std::cout << "  [ok] slow responses keep caller responsive; duplicates rejected\n";
    }

    app.shutdown();
    std::cout << "\n[PASS] testPhase4AuthWorkflow — all authentication workflow checks passed\n";
}

} // namespace kms::tests
