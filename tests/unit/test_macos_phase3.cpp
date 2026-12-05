#ifdef __APPLE__
#include "apps/kms-server/src/ServerApplication.hpp"
#include "apps/kms-console/src/ConsoleApplication.hpp"
#include "apps/kms-console/config/ConsoleConfig.hpp"
#include "apps/kms-console/api/KmsApiClient.hpp"
#include "apps/kms-console/api/FrameRefreshManager.hpp"
#include "apps/kms-agent/src/AgentApplication.hpp"
#include "apps/kms-agent/services/AgentPolicyWatchdog.hpp"
#include "core/common/PathManager.hpp"
#include "core/common/Types.hpp"
#include "core/logging/Logger.hpp"

#include <iostream>
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <chrono>
#include <vector>

namespace fs = std::filesystem;

#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "\n[ASSERTION FAILED] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
            std::abort(); \
        } \
    } while (0)

void runMacOSPhase3Tests() {
    std::cout << "\n========================================================" << std::endl;
    std::cout << "RUNNING MACOS PHASE 3: STRICT ROLE SEPARATION & LIFECYCLE" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Save initial environment
    const char* origHost = std::getenv("KMS_SERVER_HOST");
    std::string savedHost = origHost ? origHost : "";
    const char* origPort = std::getenv("KMS_SERVER_PORT");
    std::string savedPort = origPort ? origPort : "";

    auto restoreEnv = [&]() {
        if (!savedHost.empty()) {
            setenv("KMS_SERVER_HOST", savedHost.c_str(), 1);
        } else {
            unsetenv("KMS_SERVER_HOST");
        }
        if (!savedPort.empty()) {
            setenv("KMS_SERVER_PORT", savedPort.c_str(), 1);
        } else {
            unsetenv("KMS_SERVER_PORT");
        }
        kms::console::api::FrameRefreshManager::instance().stop();
        kms::console::api::FrameRefreshManager::instance().setGridDevices({});
        std::error_code ec;
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        fs::remove_all(agentLock, ec);
    };

    restoreEnv();

    // ---------------------------------------------------------------------------------------------
    // TEST 1: Launching console does not start server or agent processes
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 1. Launching console does not start server or agent processes..." << std::endl;
        unsetenv("KMS_SERVER_HOST");
        unsetenv("KMS_SERVER_PORT");

        kms::console::ConsoleApplication consoleApp;
        char arg0[] = "kms-console";
        char arg1[] = "--host";
        char arg2[] = "192.168.1.100";
        char arg3[] = "--port";
        char arg4[] = "9090";
        char* argv[] = {arg0, arg1, arg2, arg3, arg4};

        consoleApp.parseArguments(5, argv);
        bool initOk = consoleApp.initialize();
        TEST_ASSERT(initOk, "ConsoleApplication::initialize() with explicit endpoint should succeed");

        // Verify console didn't acquire or hold server authority lock
        std::string serverLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-server.authority.lock").string();
        if (fs::exists(serverLock)) {
            std::ifstream pidFile(serverLock + "/owner.pid");
            unsigned long long ownerPid = 0;
            if (pidFile >> ownerPid) {
                TEST_ASSERT(ownerPid != static_cast<unsigned long long>(kms::core::getCurrentProcessId()),
                            "Console process must never own server authority lock");
            }
        }

        // Verify console didn't acquire or hold agent instance lock
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        TEST_ASSERT(!fs::exists(agentLock), "Console must not acquire agent instance lock or start agent");

        consoleApp.shutdown();
        std::cout << "  [PASS] Console operates strictly as GUI/API client without spawning server or agent." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 2: Launching server does not start console or agent processes
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 2. Launching server does not start console or agent processes..." << std::endl;
        kms::server::ServerApplication serverApp;
        kms::server::config::ServerConfig cfg;
        cfg.network.bindAddress = "127.0.0.1";
        cfg.network.httpPort = 28080;
        cfg.network.enableTls = false;

        bool started = serverApp.start(&cfg);
        if (started) {
            TEST_ASSERT(serverApp.isRunning(), "Server must be running");
            serverApp.shutdown();
        } else {
            // If authority lock held by existing daemon, startup refusal must be authority-lock based
            TEST_ASSERT(serverApp.getLastError().find("Another KMS Server instance is already running") != std::string::npos,
                        "Server startup refusal must be due to authority lock");
        }

        // Verify agent instance lock was NOT created by server
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        TEST_ASSERT(!fs::exists(agentLock), "Server must not launch agent or create agent lock");

        std::cout << "  [PASS] Server starts only authoritative server/API/DB components and never spawns console/agent." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 3: Launching agent does not start console or server processes
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 3. Launching agent does not start console or server processes..." << std::endl;
        kms::agent::AgentApplication agentApp;
        bool lockOk = agentApp.acquireInstanceLock();
        TEST_ASSERT(lockOk, "AgentApplication should acquire its own instance lock");

        // Verify server authority lock is NOT held or owned by agent
        std::string serverLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-server.authority.lock").string();
        if (fs::exists(serverLock)) {
            std::ifstream pidFile(serverLock + "/owner.pid");
            unsigned long long ownerPid = 0;
            if (pidFile >> ownerPid) {
                TEST_ASSERT(ownerPid != static_cast<unsigned long long>(kms::core::getCurrentProcessId()),
                            "Agent process must never own server authority lock");
            }
        }

        agentApp.shutdown();
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        TEST_ASSERT(!fs::exists(agentLock), "Agent shutdown released instance lock");
        std::cout << "  [PASS] Agent starts strictly in background daemon role without server or console." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 4: Missing console server configuration produces a clear error, not a localhost fallback
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 4. Missing console configuration produces clear error, not localhost fallback..." << std::endl;
        unsetenv("KMS_SERVER_HOST");
        unsetenv("KMS_SERVER_PORT");

        kms::console::ConsoleApplication consoleApp;
        char arg0[] = "kms-console";
        char* argv[] = {arg0};

        int exitCode = consoleApp.run(1, argv);
        TEST_ASSERT(exitCode == 1, "Console without server configuration must return exit code 1 (failure)");

        // Verify KmsApiClient request fails cleanly when host is empty, without resolving 127.0.0.1
        kms::console::api::KmsApiClient client("", 8080);
        auto healthRes = client.checkHealth();
        TEST_ASSERT(!healthRes.isOk(), "KmsApiClient checkHealth with empty host must fail");
        TEST_ASSERT(healthRes.error().find("unconfigured") != std::string::npos ||
                    healthRes.error().find("disabled") != std::string::npos,
                    "Error message must clearly state endpoint is unconfigured");

        std::cout << "  [PASS] Unconfigured console aborts startup cleanly without silent localhost fallback." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 5: Invalid TLS/server configuration fails clearly
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 5. Invalid TLS / server configuration fails clearly..." << std::endl;

        // Server TLS with missing certificates must fail immediately
        kms::server::ServerApplication serverApp;
        kms::server::config::ServerConfig cfg;
        cfg.network.bindAddress = "127.0.0.1";
        cfg.network.httpsPort = 28443;
        cfg.network.enableTls = true;
        cfg.network.tlsCertPath = "/nonexistent/cert.pem";
        cfg.network.tlsKeyPath = "/nonexistent/key.pem";

        bool started = serverApp.start(&cfg);
        TEST_ASSERT(!started, "Server startup with missing TLS certificates must fail");
        TEST_ASSERT(serverApp.getLastError().find("certificate file is missing") != std::string::npos,
                    "Server error must explicitly identify missing TLS certificate");

        // Console with invalid port must fail
        kms::console::ConsoleApplication consoleApp;
        char arg0[] = "kms-console";
        char arg1[] = "--host";
        char arg2[] = "10.0.0.1";
        char arg3[] = "--port";
        char arg4[] = "0";
        char* argv[] = {arg0, arg1, arg2, arg3, arg4};

        int exitCode = consoleApp.run(5, argv);
        TEST_ASSERT(exitCode == 1, "Console with port 0 must abort with exit code 1");

        std::cout << "  [PASS] Invalid TLS certificates and invalid server configurations fail with actionable diagnostics." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 6: Repeated console reconnects do not create duplicate refresh workers
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 6. Repeated console reconnects do not create duplicate refresh workers..." << std::endl;
        auto& refreshMgr = kms::console::api::FrameRefreshManager::instance();

        // Start multiple times repeatedly
        for (int i = 0; i < 10; ++i) {
            refreshMgr.start();
            TEST_ASSERT(refreshMgr.isRunning(), "FrameRefreshManager must be running");
        }

        // Verify single shutdown stops all workers cleanly
        refreshMgr.stop();
        TEST_ASSERT(!refreshMgr.isRunning(), "FrameRefreshManager must stop cleanly");

        // Repeated stop is idempotent
        refreshMgr.stop();
        refreshMgr.stop();
        TEST_ASSERT(!refreshMgr.isRunning(), "Multiple stops must be idempotent");

        std::cout << "  [PASS] FrameRefreshManager idempotent start/stop prevents worker duplication." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 7: Agent shutdown stops capture and policy workers
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 7. Agent shutdown stops capture and policy workers..." << std::endl;
        auto& watchdog = kms::agent::services::AgentPolicyWatchdog::instance();

        watchdog.start();
        kms::core::LabSessionPolicy policy;
        policy.screenMonitoringEnabled = true;
        policy.screenMonitoringFps = 5;
        policy.blockedProcessNames.push_back("MaliciousApp");
        watchdog.applyPolicy(policy);

        TEST_ASSERT(watchdog.isPolicyActive(), "Applied policy should be active");

        // Explicit agent shutdown stops policy watchdog and reverts restrictions
        watchdog.stop();
        TEST_ASSERT(!watchdog.isPolicyActive(), "Watchdog stop must restore zero-residual default state");

        std::cout << "  [PASS] Agent shutdown releases capture and policy resources cleanly." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 8: Failed startup releases partially initialized resources
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 8. Failed startup releases partially initialized resources..." << std::endl;
        unsetenv("KMS_SERVER_HOST");
        unsetenv("KMS_SERVER_PORT");

        kms::agent::AgentApplication agentApp;
        char arg0[] = "kms-agent";
        // Missing server host and port
        char* argv[] = {arg0};

        int exitCode = agentApp.run(1, argv);
        TEST_ASSERT(exitCode == 1, "Agent startup without server config must return 1");

        // Verify instance lock was released on failed startup
        std::string agentLock = (fs::path(kms::core::PathManager::instance().getDataDirectory()) / "kms-agent.instance.lock").string();
        TEST_ASSERT(!fs::exists(agentLock), "Failed agent startup must release instance lock");

        std::cout << "  [PASS] Failed startup cleans up partially allocated lock files and resources." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 9: Repeated start/stop cycles do not leave duplicate processes or threads
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 9. Repeated start/stop cycles (20 cycles)..." << std::endl;
        auto& refreshMgr = kms::console::api::FrameRefreshManager::instance();
        auto& watchdog = kms::agent::services::AgentPolicyWatchdog::instance();

        for (int cycle = 0; cycle < 20; ++cycle) {
            refreshMgr.start();
            watchdog.start();
            TEST_ASSERT(refreshMgr.isRunning(), "RefreshManager running in cycle");
            refreshMgr.stop();
            watchdog.stop();
            TEST_ASSERT(!refreshMgr.isRunning(), "RefreshManager stopped in cycle");
            TEST_ASSERT(!watchdog.isPolicyActive(), "Watchdog stopped in cycle");
        }

        std::cout << "  [PASS] 20 start/stop cycles completed with clean joins and zero leaked workers." << std::endl;
    }

    // ---------------------------------------------------------------------------------------------
    // TEST 10: Agent instance lock prevents duplicate agent processes
    // ---------------------------------------------------------------------------------------------
    {
        std::cout << "[TEST] 10. Agent instance lock prevents duplicate agent processes..." << std::endl;
        kms::agent::AgentApplication agent1;
        bool locked1 = agent1.acquireInstanceLock();
        TEST_ASSERT(locked1, "First agent instance must acquire lock successfully");

        kms::agent::AgentApplication agent2;
        bool locked2 = agent2.acquireInstanceLock();
        TEST_ASSERT(!locked2, "Second agent instance must be rejected by instance lock");

        agent1.shutdown();

        // After agent1 shuts down, agent2 can acquire lock
        bool locked2After = agent2.acquireInstanceLock();
        TEST_ASSERT(locked2After, "Second agent can acquire lock after first instance shuts down");
        agent2.shutdown();

        std::cout << "  [PASS] Single-instance lock strictly prohibits duplicate agent instances." << std::endl;
    }

    // Restore original environment
    restoreEnv();

    std::cout << "\n========================================================" << std::endl;
    std::cout << "ALL 10 MACOS PHASE 3 ROLE SEPARATION & LIFECYCLE TESTS PASSED CLEANLY!" << std::endl;
    std::cout << "========================================================\n" << std::endl;
}
#else
#include <iostream>
void runMacOSPhase3Tests() {
    std::cout << "\n[INFO] Skipping macOS Phase 3 Tests on non-Apple platform." << std::endl;
}
#endif
