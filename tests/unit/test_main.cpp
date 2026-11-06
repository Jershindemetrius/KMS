#include "database/src/DatabaseManager.hpp"
#include "database/src/PostgresClient.hpp"
#include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/SessionCoordinatorService.hpp"
#include "apps/kms-server/services/AuditService.hpp"
#include <filesystem>
#include <functional>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#ifndef _WIN32
#include <signal.h>
#else
#ifdef OPENSSL_FOUND
#include <openssl/applink.c>
#endif
#endif

extern "C" {
    void runCrossPlatformConsistencyTests();
    void runApiPathTests();
    void runOfflineDatabaseTests();
    void runSecurityBoundaryTests();
    void runStressScreenCaptureTests();
    void runStressResourcesTests();
}

#ifdef __APPLE__
void runMacOSScreenCaptureTests();
void runMacOSPhase2Tests();
void runMacOSPhase3Tests();
void runMacOSPackagingTests();
void runMacOSPhase5Tests();
#endif

namespace kms::tests {
    void runPermissionsTests();
    void runCredentialStoreTests();
    void runAppRestrictionTests();
    void runBasicAppRestrictionTests();
}

void testBulkCsvImport();
void testPolicyWatchdogFailSafe();void test60DeviceScaleConcurrency();
void testScreenFrameHeaderContractAnd304();
void testReconnectAndServerRestartRecovery();
void testTlsTransportFullSuite();

namespace kms::tests {
    void runAllTests();
    void testServerAuthorityLockAndRefusal();
    void testApiContractAndAuthorization();
    void testHttpRouterAndApi();
    void testClientDataConsistencyWindowsMac();
    void testAgentLifecycleAndServices();
    void testSecurityNegativeAndConcurrency();
    void testSyncSnapshotReplication();
    void testWebRtcSignalingAndStreamAuthorization();
    void testDeviceBindingAndAuthorization();
    void testConcurrentAssignConsistency();
    void runClassManagementAcceptanceTests();
    void testCompleteHardeningIntegration24Scenarios();
    void runPhase3DatabaseTests();
    void testPhase4AuthWorkflow();
    void testPhase5AdminWorkflow();
    void testPhase6FacultyMonitoring();
    void testFocusViewAuthorizationAndLimits();
    void testFocusViewReaper();
    void testFocusViewServerRestart();
    void testPhase7Layout();
    void testPhase9RemoteCommands();
    void testPhase1Stability();
    void setTestExecutablePath(const std::string& path);
    int runChildWorkerScenario(const std::string& scenario, int argc, char* argv[]);
#ifdef _WIN32
    void runWindowsThreadingLifecycleTests();
    void runWindowsRemoteInputClipboardTests();
    void runWindowsProcessRestrictionSessionUiTests();
    void runNetworkMultiDeviceReliabilityTests();
    void runWindowsSecurityLanVerificationTests();
    void runWindowsPhase6ReadinessTests();
    void runPhase61VerificationTests();
    void runPhase7PilotVerificationTests();
    void runPhase8DeploymentSecurityTests();
    void runPhase10SecurityHardeningTests();
#endif
}

int main(int argc, char* argv[]) {
    kms::tests::setTestExecutablePath(argv[0] ? argv[0] : "");

    // Priority 2 & 3: Dedicated child-process worker entrypoint.
    // If invoked with --child-worker=<scenario>, execute the isolated worker scenario
    // immediately without initializing full suites or running database cleanup.
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i] ? argv[i] : "";
        if (arg.rfind("--child-worker=", 0) == 0) {
            std::string scenario = arg.substr(15);
            return kms::tests::runChildWorkerScenario(scenario, argc, argv);
        }
    }

    // Suite selector: --suite=<name> (repeatable), --list-suites.
    // Default with no selector runs everything (previous behavior preserved).
    std::vector<std::string> suites;
    bool listOnly = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i] ? argv[i] : "";
        if (arg == "--list-suites") {
            listOnly = true;
        } else if (arg.rfind("--suite=", 0) == 0) {
            suites.push_back(arg.substr(8));
        }
    }
    auto want = [&](const char* name) {
        if (suites.empty()) return true;
        for (const auto& s : suites) {
            if (s == name) return true;
        }
        return false;
    };

    static const char* const kSuiteNames[] = {
        "core", "authority", "api", "consistency", "sync", "webrtc",
        "binding", "agent", "secneg", "crossplatform", "apipaths",
        "apicontract", "offlinedb", "secbound", "bulk", "watchdog", "scale60",
        "frames304", "reconnect", "stress-screen", "stress-res",
        "tls", "classmgmt", "hardening24", "phase3db", "phase4auth", "phase5admin", "phase6faculty", "focusview", "focusview-reaper", "focusview-restart", "phase7layout", "phase9remote", "phase1stability", "winthread", "wininput",
        "winproc", "winnet", "winsec", "winready", "winverify61",
        "winpilot7", "winphase8", "winphase10", "permissions", "credential_store", "app_restriction", "app_restriction_basic",
        "macscreen", "macphase2", "macphase3", "macpackaging", "macphase5"
    };
    if (listOnly) {
        for (const char* n : kSuiteNames) std::cout << n << "\n";
        return 0;
    }
    for (const auto& s : suites) {
        bool known = false;
        for (const char* n : kSuiteNames) {
            if (s == n) { known = true; break; }
        }
        if (!known) {
            std::cerr << "Unknown test suite: " << s << "\nValid suites:\n";
            for (const char* n : kSuiteNames) std::cerr << "  " << n << "\n";
            return 1;
        }
    }

#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    
    std::string testDbPath = (std::filesystem::temp_directory_path() / "kms_unit_test_db.json").string();
    std::error_code cleanEc;
    std::filesystem::remove(testDbPath, cleanEc);
    std::filesystem::remove(testDbPath + ".bak", cleanEc);
    std::filesystem::remove(testDbPath + ".tmp", cleanEc);
    std::filesystem::remove(testDbPath + ".audit.log", cleanEc);
#if defined(_WIN32)
    _putenv_s("KMS_DATABASE_PATH", testDbPath.c_str());
    _putenv_s("KMS_STORAGE_BACKEND", "json");
#else
    setenv("KMS_DATABASE_PATH", testDbPath.c_str(), 1);
    setenv("KMS_STORAGE_BACKEND", "json", 1);
#endif
    kms::db::DatabaseManager::instance().setStorageBackend("json");
    kms::db::DatabaseManager::instance().setDatabaseFilePath(testDbPath);
    (void)kms::db::DatabaseManager::instance().initialize(testDbPath);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "STARTING KMS FULL TEST SUITE EXECUTION" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // Phase 2: hermetic suites. Every suite used to share one temp database
    // file plus in-memory service caches, so fixture collisions (e.g.
    // duplicate registration numbers) failed later suites with healthy code
    // (classmgmt leftovers broke hardening24 Scenario 23). Each selected
    // suite now starts from a fresh empty database with all service caches
    // reloaded. Sessions are in-memory only, so they are invalidated per user
    // before the wipe; every suite performs its own admin setup.
    auto resetTestDatabase = [&]() {
        using namespace kms::server::services;
        for (const auto& u : kms::db::DatabaseManager::instance().getAllUsers()) {
            AuthService::instance().invalidateUserSessions(u.userId);
            SessionCoordinatorService::instance().setHandRaised(u.userId, false);
        }
        // Clear in-memory maps first: deleting the files alone is NOT enough
        // (load of a missing file early-returns and stale maps get re-saved).
        kms::db::DatabaseManager::instance().clearAllData();
        kms::db::DatabaseManager::instance().disconnect();
        std::error_code resetEc;
        std::filesystem::remove(testDbPath, resetEc);
        std::filesystem::remove(testDbPath + ".bak", resetEc);
        std::filesystem::remove(testDbPath + ".tmp", resetEc);
        std::filesystem::remove(testDbPath + ".audit.log", resetEc);
        // Suites such as classmgmt switch the storage backend to PostgreSQL
        // mid-run and never switch back; without this, every later suite
        // silently runs against the shared live PG database instead of the
        // hermetic temp JSON file.
        kms::db::DatabaseManager::instance().setStorageBackend("json");
        kms::db::DatabaseManager::instance().setDatabaseFilePath(testDbPath);
        (void)kms::db::DatabaseManager::instance().initialize(testDbPath);
        AuthService::instance().reloadFromDatabase();
        DeviceRegistryService::instance().reloadFromDatabase();
        SessionCoordinatorService::instance().reloadFromDatabase();
        AuditService::instance().reloadFromDatabase();
        // The suites share the live dev PostgreSQL (127.0.0.1:5432/kms_db):
        // sync tests import its rows into the JSON DB, so its accumulated
        // junk (100+ users, 276 devices) broke later suites' integrity
        // checks even with a fresh JSON file. Wipe test data tables between
        // suites (FK-safe order; roles + schema_migrations preserved).
        // Unreachable PG => skip; PG-dependent suites fail on their own.
#ifdef KMS_POSTGRES_SUPPORT
        // Priority 1: Safe Test Database Protection Architecture.
        // Never default destructive cleanup to the regular application database ("kms_db").
        // Destructive cleanup requires an explicitly designated test database via KMS_TEST_DB_NAME
        // AND explicit authorization via KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1.
        // If not positively identified as a test database, fail closed and skip cleanup.
        static bool s_pgChecked = false;
        static bool s_pgAllowed = false;
        static kms::db::PostgresConfig s_testPgConfig;

        if (!s_pgChecked) {
            const char* testDbName = std::getenv("KMS_TEST_DB_NAME");
            if (!testDbName || std::string(testDbName).empty()) {
                s_pgAllowed = false;
                std::cout << "[test-safety] PostgreSQL destructive cleanup skipped: KMS_TEST_DB_NAME is not set. Regular application database 'kms_db' is protected." << std::endl;
            } else {
                s_testPgConfig.dbName = testDbName;
                if (const char* h = std::getenv("KMS_DB_HOST")) s_testPgConfig.host = h;
                if (const char* p = std::getenv("KMS_DB_PORT")) {
                    try { s_testPgConfig.port = static_cast<uint16_t>(std::stoi(p)); } catch (...) {}
                }
                if (const char* u = std::getenv("KMS_DB_USER")) s_testPgConfig.user = u;
                if (const char* pw = std::getenv("KMS_DB_PASSWORD")) s_testPgConfig.password = pw;
                s_testPgConfig.connectTimeoutSeconds = 1;

                std::string reason;
                if (!kms::db::TestDatabaseSafety::validateOrRefuseDestructiveCleanup(s_testPgConfig, reason)) {
                    s_pgAllowed = false;
                    std::cout << "[test-safety] " << reason << std::endl;
                } else {
                    kms::db::PostgresClient pgc(s_testPgConfig);
                    if (pgc.connect().isOk()) {
                        s_pgAllowed = true;
                        pgc.disconnect();
                    } else {
                        s_pgAllowed = false;
                        std::cout << "[test-safety] Designated test database '" << s_testPgConfig.dbName << "' unreachable (1s probe); skipping cleanup." << std::endl;
                    }
                }
            }
            s_pgChecked = true;
        }

        if (s_pgAllowed) {
            s_testPgConfig.connectTimeoutSeconds = 2;
            kms::db::PostgresClient pgc(s_testPgConfig);
            if (pgc.connect().isOk()) {
                static const char* const kTables[] = {
                    "device_assignments", "monitoring_sessions", "audit_logs",
                    "devices", "classes", "users", "kms_metadata",
                };
                for (const char* t : kTables) {
                    (void)pgc.executeParams(std::string("DELETE FROM ") + t, {});
                }
                pgc.disconnect();
            }
        }
#endif
    };

    struct SuiteEntry {
        const char* name;
        std::function<void()> run;
    };
    const std::vector<SuiteEntry> allSuites = {
        {"core", []() { kms::tests::runAllTests(); }},
        {"authority", []() { kms::tests::testServerAuthorityLockAndRefusal(); }},
        {"api", []() { kms::tests::testHttpRouterAndApi(); }},
        {"consistency", []() { kms::tests::testClientDataConsistencyWindowsMac(); }},
        {"sync", []() { kms::tests::testSyncSnapshotReplication(); }},
        {"webrtc", []() { kms::tests::testWebRtcSignalingAndStreamAuthorization(); }},
        {"binding", []() { kms::tests::testDeviceBindingAndAuthorization(); }},
        {"binding", []() { kms::tests::testConcurrentAssignConsistency(); }},
        {"agent", []() { kms::tests::testAgentLifecycleAndServices(); }},
        {"secneg", []() { kms::tests::testSecurityNegativeAndConcurrency(); }},
        {"crossplatform", []() { runCrossPlatformConsistencyTests(); }},
        {"apipaths", []() { runApiPathTests(); }},
        {"apicontract", []() { kms::tests::testApiContractAndAuthorization(); }},
        {"offlinedb", []() { runOfflineDatabaseTests(); }},
        {"secbound", []() { runSecurityBoundaryTests(); }},
        {"bulk", []() { testBulkCsvImport(); }},
        {"watchdog", []() { testPolicyWatchdogFailSafe(); }},
        {"scale60", []() { test60DeviceScaleConcurrency(); }},
        {"frames304", []() { testScreenFrameHeaderContractAnd304(); }},
        {"reconnect", []() { testReconnectAndServerRestartRecovery(); }},
        {"stress-screen", []() { runStressScreenCaptureTests(); }},
        {"stress-res", []() { runStressResourcesTests(); }},
        {"tls", []() { testTlsTransportFullSuite(); }},
        {"classmgmt", []() { kms::tests::runClassManagementAcceptanceTests(); }},
        {"hardening24", []() { kms::tests::testCompleteHardeningIntegration24Scenarios(); }},
        {"phase3db", []() { kms::tests::runPhase3DatabaseTests(); }},
        {"phase4auth", []() { kms::tests::testPhase4AuthWorkflow(); }},
        {"phase5admin", []() { kms::tests::testPhase5AdminWorkflow(); }},
        {"phase6faculty", []() { kms::tests::testPhase6FacultyMonitoring(); }},
        {"focusview", []() { kms::tests::testFocusViewAuthorizationAndLimits(); }},
        {"focusview-reaper", []() { kms::tests::testFocusViewReaper(); }},
        {"focusview-restart", []() { kms::tests::testFocusViewServerRestart(); }},
        {"phase7layout", []() { kms::tests::testPhase7Layout(); }},
        {"phase9remote", []() { kms::tests::testPhase9RemoteCommands(); }},
        {"phase1stability", []() { kms::tests::testPhase1Stability(); }},
        {"permissions", []() { kms::tests::runPermissionsTests(); }},
        {"credential_store", []() { kms::tests::runCredentialStoreTests(); }},
        {"app_restriction", []() { kms::tests::runAppRestrictionTests(); }},
        {"app_restriction_basic", []() { kms::tests::runBasicAppRestrictionTests(); }},
#ifdef _WIN32
        {"winthread", []() { kms::tests::runWindowsThreadingLifecycleTests(); }},
        {"wininput", []() { kms::tests::runWindowsRemoteInputClipboardTests(); }},
        {"winproc", []() { kms::tests::runWindowsProcessRestrictionSessionUiTests(); }},
        {"winnet", []() { kms::tests::runNetworkMultiDeviceReliabilityTests(); }},
        {"winsec", []() { kms::tests::runWindowsSecurityLanVerificationTests(); }},
        {"winready", []() { kms::tests::runWindowsPhase6ReadinessTests(); }},
        {"winverify61", []() { kms::tests::runPhase61VerificationTests(); }},
        {"winpilot7", []() { kms::tests::runPhase7PilotVerificationTests(); }},
        {"winphase8", []() { kms::tests::runPhase8DeploymentSecurityTests(); }},
        {"winphase10", []() { kms::tests::runPhase10SecurityHardeningTests(); }},
#endif
#ifdef __APPLE__
        {"macscreen", []() { runMacOSScreenCaptureTests(); }},
        {"macphase2", []() { runMacOSPhase2Tests(); }},
        {"macphase3", []() { runMacOSPhase3Tests(); }},
        {"macpackaging", []() { runMacOSPackagingTests(); }},
        {"macphase5", []() { runMacOSPhase5Tests(); }},
#endif
    };
    for (const auto& entry : allSuites) {
        if (!want(entry.name)) continue;
        resetTestDatabase();
        entry.run();
    }

    // Clean up test database file
    kms::db::DatabaseManager::instance().disconnect();
    std::error_code ec;
    std::filesystem::remove(testDbPath, ec);
    std::filesystem::remove(testDbPath + ".bak", ec);
    std::filesystem::remove(testDbPath + ".tmp", ec);
    std::filesystem::remove(testDbPath + ".audit.log", ec);

    std::cout << "\n========================================================" << std::endl;
    if (suites.empty()) {
        std::cout << "SUCCESS: 100% OF KMS TEST SUITES PASSED CLEANLY!" << std::endl;
    } else {
        std::cout << "SUCCESS: SELECTED KMS TEST SUITES PASSED CLEANLY!" << std::endl;
    }
    std::cout << "========================================================\n" << std::endl;

    return 0;
}
