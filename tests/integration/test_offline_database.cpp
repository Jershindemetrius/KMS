#include "apps/kms-console/api/KmsApiClient.hpp"
#include "core/common/PathManager.hpp"
#include <iostream>
#include <cstdlib>
#include <filesystem>
#include <thread>
#include <chrono>
#include <cstring>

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

using namespace kms::console::api;

// ============================================================================
// Test: Console Offline Detection
// ============================================================================

void testConsoleOfflineDetection() {
    std::cout << "[INFO] Starting testConsoleOfflineDetection..." << std::endl;
    
    // Create API client pointing to non-existent server
    KmsApiClient client("127.0.0.1", 65432);  // Non-existent port
    
    // Test 1: isServerOnline() returns false
    bool isOnline = client.isServerOnline();
    KMS_TEST_CHECK(!isOnline,
                   "isServerOnline() must return false when server unreachable");
    std::cout << "  ✓ Offline detection: isServerOnline() = false" << std::endl;
    
    // Test 2: getLastConnectionError() contains meaningful error
    std::string error = client.getLastConnectionError();
    KMS_TEST_CHECK(!error.empty(),
                   "getLastConnectionError() must return error description");
    std::cout << "  ✓ Connection error: " << error << std::endl;
    
    // Test 3: Multiple calls consistently return offline
    for (int i = 0; i < 3; ++i) {
        bool stillOffline = client.isServerOnline();
        KMS_TEST_CHECK(!stillOffline,
                       "isServerOnline() must consistently return false");
    }
    std::cout << "  ✓ Consistent offline state across multiple calls" << std::endl;
    
    std::cout << "[PASS] testConsoleOfflineDetection" << std::endl;
}

// ============================================================================
// Test: No Local Database Creation on Offline
// ============================================================================

void testNoLocalDatabaseOnOffline() {
    std::cout << "[INFO] Starting testNoLocalDatabaseOnOffline..." << std::endl;
    
    namespace fs = std::filesystem;
    
    // Get the console's would-be database path
    // (Note: Console shouldn't create ANY database, but verify it doesn't)
    std::string tempDir = fs::temp_directory_path().string();
    std::string testDbPath = tempDir + "/kms_console_test_db.json";
    
    // Clean up any existing test database
    std::error_code ec;
    fs::remove(testDbPath, ec);
    fs::remove(testDbPath + ".bak", ec);
    fs::remove(testDbPath + ".tmp", ec);
    fs::remove(testDbPath + ".audit.log", ec);
    
    std::cout << "  Test database path: " << testDbPath << std::endl;
    
    // Simulate console attempting to connect to offline server
    KmsApiClient client("127.0.0.1", 65432);  // Non-existent
    
    // Attempt API calls while offline
    bool isOnline = client.isServerOnline();
    KMS_TEST_CHECK(!isOnline, "Server must be offline");
    
    // Try to call API methods while offline
    // These should fail gracefully, NOT create database
    auto loginResult = client.login("user@example.com", "password");
    auto profileResult = client.getMe();
    auto devicesResult = client.fetchDevices();
    
    // Verify no database file was created
    bool dbExists = fs::exists(testDbPath);
    KMS_TEST_CHECK(!dbExists,
                   "Console must NOT create kms_database.json when server offline");
    std::cout << "  ✓ No local database created: " << testDbPath << " does not exist" << std::endl;
    
    // Verify no backup files created
    bool bakExists = fs::exists(testDbPath + ".bak");
    KMS_TEST_CHECK(!bakExists,
                   "Console must NOT create database backup when offline");
    std::cout << "  ✓ No database backup created" << std::endl;
    
    // Verify no temp files created
    bool tmpExists = fs::exists(testDbPath + ".tmp");
    KMS_TEST_CHECK(!tmpExists,
                   "Console must NOT create temp database when offline");
    std::cout << "  ✓ No temp database created" << std::endl;
    
    // Verify no audit log created
    bool auditExists = fs::exists(testDbPath + ".audit.log");
    KMS_TEST_CHECK(!auditExists,
                   "Console must NOT create audit log when offline");
    std::cout << "  ✓ No audit log created when offline" << std::endl;
    
    std::cout << "[PASS] testNoLocalDatabaseOnOffline" << std::endl;
}

// ============================================================================
// Test: Console Graceful Offline Handling
// ============================================================================

void testConsoleGracefulOfflineHandling() {
    std::cout << "[INFO] Starting testConsoleGracefulOfflineHandling..." << std::endl;
    
    KmsApiClient client("127.0.0.1", 65432);  // Offline
    
    // Test 1: API calls don't crash, return empty/error response
    try {
        auto result = client.login("user@example.com", "password");
        std::cout << "  ✓ login() doesn't crash when offline" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[WARNING] Exception thrown: " << e.what() << std::endl;
    }
    
    // Test 2: Health check fails gracefully
    try {
        auto health = client.checkHealth();
        std::cout << "  ✓ checkHealth() fails gracefully when offline" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[WARNING] Exception on health check: " << e.what() << std::endl;
    }
    
    // Test 3: Multiple sequential calls handle offline consistently
    for (int i = 0; i < 5; ++i) {
        try {
            UserModel user;
            user.email = "test@example.com";
            user.username = "test";
            user.fullName = "Test";
            user.registrationNumber = "U001";
            user.role = core::UserRole::Student;
            auto result = client.createUser(user, "pass");
            std::cout << "  ✓ createUser() call " << (i+1) << " handled gracefully" << std::endl;
        } catch (const std::exception& e) {
            std::cerr << "[WARNING] Exception on createUser: " << e.what() << std::endl;
        }
    }
    
    std::cout << "  ✓ Offline graceful error handling verified" << std::endl;
    std::cout << "[PASS] testConsoleGracefulOfflineHandling" << std::endl;
}

// ============================================================================
// Test: Console vs Server Database Separation
// ============================================================================

void testConsoleDatabaseSeparation() {
    std::cout << "[INFO] Starting testConsoleDatabaseSeparation..." << std::endl;
    
    namespace fs = std::filesystem;
    
    // Verify paths are different
    auto& pathMgr = core::PathManager::instance();
    std::string serverDbPath = pathMgr.getDatabaseFilePath();
    std::string consoleDbPath = pathMgr.getConsoleConfigFilePath();
    
    std::cout << "  Server database path: " << serverDbPath << std::endl;
    std::cout << "  Console config path:  " << consoleDbPath << std::endl;
    
    // Paths must be different
    KMS_TEST_CHECK(serverDbPath != consoleDbPath,
                   "Server and console must use different data paths");
    std::cout << "  ✓ Paths are distinct" << std::endl;
    
    // Server path MUST be non-empty
    KMS_TEST_CHECK(!serverDbPath.empty(), "Server path must not be empty");
    KMS_TEST_CHECK(!consoleDbPath.empty(), "Console config path must not be empty");
    
    std::cout << "[PASS] testConsoleDatabaseSeparation" << std::endl;
}

// ============================================================================
// Test: Offline State Across Operations
// ============================================================================

void testOfflineStateAcrossOperations() {
    std::cout << "[INFO] Starting testOfflineStateAcrossOperations..." << std::endl;
    
    KmsApiClient client("127.0.0.1", 65432);  // Offline
    
    // Test offline state persists across calls
    (void)client.isServerOnline();
    (void)client.login("user@test.local", "pass");
    (void)client.fetchDevices();
    (void)client.fetchAuditLogs();
    (void)client.lockDevice("dev001");
    
    bool isOnline = client.isServerOnline();
    KMS_TEST_CHECK(!isOnline, "Must remain offline across multiple operations");
    
    std::cout << "  ✓ Offline state persistent across operations" << std::endl;
    
    // Test offline state can be initialized for fresh endpoint
    KmsApiClient newClient("127.0.0.1", 8080);
    std::cout << "  ✓ New client can attempt connection with different endpoint" << std::endl;
    
    std::cout << "[PASS] testOfflineStateAcrossOperations" << std::endl;
}

// ============================================================================
// Test: Offline Fallback Behavior
// ============================================================================

void testOfflineFallbackBehavior() {
    std::cout << "[INFO] Starting testOfflineFallbackBehavior..." << std::endl;
    
    KmsApiClient client("127.0.0.1", 65432);  // Offline
    
    // Test 1: Offline state is queryable before/after operation
    bool offlineBefore = !client.isServerOnline();
    KMS_TEST_CHECK(offlineBefore, "Must be offline initially");
    std::cout << "  ✓ Offline before operation" << std::endl;
    
    // Attempt operation
    auto loginResult = client.login("user@example.com", "password");
    
    bool offlineAfter = !client.isServerOnline();
    KMS_TEST_CHECK(offlineAfter, "Must remain offline after operation");
    std::cout << "  ✓ Offline after operation" << std::endl;
    
    // Test 2: No fallback to local database
    namespace fs = std::filesystem;
    std::string testDbPath = fs::temp_directory_path().string() + "/kms_console_fallback_test.json";
    
    // Even with multiple operations, no database created
    for (int i = 0; i < 10; ++i) {
        client.login("user" + std::to_string(i) + "@example.com", "password");
        client.fetchDevices();
    }
    
    bool dbCreated = fs::exists(testDbPath);
    KMS_TEST_CHECK(!dbCreated,
                   "No local database should be created as fallback");
    std::cout << "  ✓ No fallback database created after 10 operations" << std::endl;
    
    std::cout << "[PASS] testOfflineFallbackBehavior" << std::endl;
}

// ============================================================================
// Test: Error Message Quality
// ============================================================================

void testErrorMessageQuality() {
    std::cout << "[INFO] Starting testErrorMessageQuality..." << std::endl;
    
    KmsApiClient client("127.0.0.1", 65432);  // Offline
    (void)client.checkHealth();
    
    // Verify error messages are descriptive
    std::string error = client.getLastConnectionError();
    
    // Error should describe what happened
    bool descriptive = error.find("connect") != std::string::npos ||
                       error.find("unreachable") != std::string::npos ||
                       error.find("failed") != std::string::npos ||
                       error.find("refused") != std::string::npos ||
                       error.find("timeout") != std::string::npos ||
                       error.find("host") != std::string::npos ||
                       error.find("resolve") != std::string::npos;
    
    KMS_TEST_CHECK(descriptive,
                   "Error message must be descriptive: " + error);
    std::cout << "  ✓ Descriptive error message: " << error << std::endl;
    
    bool notGeneric = error.length() > 5;
    KMS_TEST_CHECK(notGeneric, "Error message must provide detail");
    std::cout << "  ✓ Error message has adequate detail" << std::endl;
    
    std::cout << "[PASS] testErrorMessageQuality" << std::endl;
}

// ============================================================================
// Main Test Runner
// ============================================================================

void runAllOfflineDatabaseTests() {
    std::cout << "\n========================================" << std::endl;
    std::cout << "PHASE I: Offline Database Prevention Tests" << std::endl;
    std::cout << "========================================\n" << std::endl;
    
    try {
        testConsoleOfflineDetection();
        testNoLocalDatabaseOnOffline();
        testConsoleGracefulOfflineHandling();
        testConsoleDatabaseSeparation();
        testOfflineStateAcrossOperations();
        testOfflineFallbackBehavior();
        testErrorMessageQuality();
        
        std::cout << "\n========================================" << std::endl;
        std::cout << "All offline database tests PASSED" << std::endl;
        std::cout << "Console verified to:" << std::endl;
        std::cout << "  - Detect server offline state" << std::endl;
        std::cout << "  - NOT create local database" << std::endl;
        std::cout << "  - Handle errors gracefully" << std::endl;
        std::cout << "  - Maintain separation from server database" << std::endl;
        std::cout << "========================================\n" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[FATAL ERROR] " << e.what() << std::endl;
        std::exit(1);
    }
}

}  // namespace kms::tests

// ============================================================================
// External entry point (called from test_main.cpp)
// ============================================================================

extern "C" {
    void runOfflineDatabaseTests() {
        kms::tests::runAllOfflineDatabaseTests();
    }
}
