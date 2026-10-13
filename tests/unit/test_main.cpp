#include "database/src/DatabaseManager.hpp"
#include <filesystem>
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

void testBulkCsvImport();
void testPolicyWatchdogFailSafe();
void test60DeviceScaleConcurrency();
void testScreenFrameHeaderContractAnd304();
void testReconnectAndServerRestartRecovery();
void testTlsTransportFullSuite();

namespace kms::tests {
    void runAllTests();
    void testServerAuthorityLockAndRefusal();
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
#endif
}

int main(int argc, char* argv[]) {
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
        "offlinedb", "secbound", "bulk", "watchdog", "scale60",
        "frames304", "reconnect", "stress-screen", "stress-res",
        "tls", "classmgmt", "hardening24", "winthread", "wininput",
        "winproc", "winnet", "winsec", "winready", "winverify61",
        "winpilot7", "winphase8"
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

    // 1. Core Unit Tests
    if (want("core")) kms::tests::runAllTests();

    // 2. Server API and Authority Tests
    if (want("authority")) kms::tests::testServerAuthorityLockAndRefusal();
    if (want("api")) kms::tests::testHttpRouterAndApi();
    if (want("consistency")) kms::tests::testClientDataConsistencyWindowsMac();
    if (want("sync")) kms::tests::testSyncSnapshotReplication();
    if (want("webrtc")) kms::tests::testWebRtcSignalingAndStreamAuthorization();
    if (want("binding")) kms::tests::testDeviceBindingAndAuthorization();
    if (want("binding")) kms::tests::testConcurrentAssignConsistency();

    // 3. Agent Lifecycle & Security Concurrency Tests
    if (want("agent")) kms::tests::testAgentLifecycleAndServices();
    if (want("secneg")) kms::tests::testSecurityNegativeAndConcurrency();

    // 4. Cross-Platform Consistency Tests (PHASE F)
    if (want("crossplatform")) runCrossPlatformConsistencyTests();

    // 5. API Paths Integration Tests (PHASE H)
    if (want("apipaths")) runApiPathTests();

    // 6. Offline Database Prevention Tests (PHASE I)
    if (want("offlinedb")) runOfflineDatabaseTests();

    // 7. Security Boundary Tests (PHASE O)
    if (want("secbound")) runSecurityBoundaryTests();

    // 8. Scale, Watchdog & Concurrency Integration Tests
    if (want("bulk")) testBulkCsvImport();
    if (want("watchdog")) testPolicyWatchdogFailSafe();
    if (want("scale60")) test60DeviceScaleConcurrency();
    if (want("frames304")) testScreenFrameHeaderContractAnd304();
    if (want("reconnect")) testReconnectAndServerRestartRecovery();

    // 9. Stress Tests (PHASE N)
    if (want("stress-screen")) runStressScreenCaptureTests();
    if (want("stress-res")) runStressResourcesTests();

    // 10. Real TLS Transport Suite (PHASE 8)
    if (want("tls")) testTlsTransportFullSuite();

    // 11. Class Management & Academic Invariants Acceptance Suite (Scenarios 1-24)
    if (want("classmgmt")) kms::tests::runClassManagementAcceptanceTests();

    // 12. Complete Logical, Security, and Device Hardening Suite (24 Integration Scenarios)
    if (want("hardening24")) kms::tests::testCompleteHardeningIntegration24Scenarios();

#ifdef _WIN32
    // 13. Windows Threading, Deadlock & Lifecycle Regression Suite (PHASE 1 & 2)
    if (want("winthread")) kms::tests::runWindowsThreadingLifecycleTests();

    // 14. Windows Remote Input & Clipboard Reliability Suite (PHASE 3)
    if (want("wininput")) kms::tests::runWindowsRemoteInputClipboardTests();

    // 15. Windows Process Restrictions & Session UI Reliability Suite (PHASE 4)
    if (want("winproc")) kms::tests::runWindowsProcessRestrictionSessionUiTests();

    // 16. Windows Network & Multi-Device Reliability Suite (PHASE 5)
    if (want("winnet")) kms::tests::runNetworkMultiDeviceReliabilityTests();

    // 17. Windows Security, Enrollment Hardening & Physical LAN Verification Suite (PHASE 5.1)
    if (want("winsec")) kms::tests::runWindowsSecurityLanVerificationTests();

    // 18. Windows Phase 6 Readiness Suite (PostgreSQL, DPAPI, TLS, Migrations)
    if (want("winready")) kms::tests::runWindowsPhase6ReadinessTests();

    // 19. Windows Phase 6.1 Independent Verification & Security Audit Suite
    if (want("winverify61")) kms::tests::runPhase61VerificationTests();

    // 20. Windows Phase 7 Physical Laboratory Pilot Verification Suite
    if (want("winpilot7")) kms::tests::runPhase7PilotVerificationTests();

    // 21. Windows Phase 8 Deployment Architecture & Security Suite
    if (want("winphase8")) kms::tests::runPhase8DeploymentSecurityTests();
#endif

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
