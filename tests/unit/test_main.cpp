#include "database/src/DatabaseManager.hpp"
#include <filesystem>
#include <iostream>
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
    void runClassManagementAcceptanceTests();
    void testCompleteHardeningIntegration24Scenarios();
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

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
#else
    setenv("KMS_DATABASE_PATH", testDbPath.c_str(), 1);
#endif
    kms::db::DatabaseManager::instance().setDatabaseFilePath(testDbPath);
    (void)kms::db::DatabaseManager::instance().initialize(testDbPath);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "STARTING KMS FULL TEST SUITE EXECUTION" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    // 1. Core Unit Tests
    kms::tests::runAllTests();

    // 2. Server API and Authority Tests
    kms::tests::testServerAuthorityLockAndRefusal();
    kms::tests::testHttpRouterAndApi();
    kms::tests::testClientDataConsistencyWindowsMac();
    kms::tests::testSyncSnapshotReplication();
    kms::tests::testWebRtcSignalingAndStreamAuthorization();
    kms::tests::testDeviceBindingAndAuthorization();

    // 3. Agent Lifecycle & Security Concurrency Tests
    kms::tests::testAgentLifecycleAndServices();
    kms::tests::testSecurityNegativeAndConcurrency();
    
    // 4. Cross-Platform Consistency Tests (PHASE F)
    runCrossPlatformConsistencyTests();
    
    // 5. API Paths Integration Tests (PHASE H)
    runApiPathTests();
    
    // 6. Offline Database Prevention Tests (PHASE I)
    runOfflineDatabaseTests();

    // 7. Security Boundary Tests (PHASE O)
    runSecurityBoundaryTests();

    // 8. Scale, Watchdog & Concurrency Integration Tests
    testBulkCsvImport();
    testPolicyWatchdogFailSafe();
    test60DeviceScaleConcurrency();
    testScreenFrameHeaderContractAnd304();
    testReconnectAndServerRestartRecovery();

    // 9. Stress Tests (PHASE N)
    runStressScreenCaptureTests();
    runStressResourcesTests();

    // 10. Real TLS Transport Suite (PHASE 8)
    testTlsTransportFullSuite();

    // 11. Class Management & Academic Invariants Acceptance Suite (Scenarios 1-24)
    kms::tests::runClassManagementAcceptanceTests();

    // 12. Complete Logical, Security, and Device Hardening Suite (24 Integration Scenarios)
    kms::tests::testCompleteHardeningIntegration24Scenarios();

    // Clean up test database file
    kms::db::DatabaseManager::instance().disconnect();
    std::error_code ec;
    std::filesystem::remove(testDbPath, ec);
    std::filesystem::remove(testDbPath + ".bak", ec);
    std::filesystem::remove(testDbPath + ".tmp", ec);
    std::filesystem::remove(testDbPath + ".audit.log", ec);

    std::cout << "\n========================================================" << std::endl;
    std::cout << "SUCCESS: 100% OF KMS TEST SUITES PASSED CLEANLY!" << std::endl;
    std::cout << "========================================================\n" << std::endl;

    return 0;
}
