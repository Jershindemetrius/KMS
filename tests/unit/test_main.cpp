#include "database/src/DatabaseManager.hpp"
#include <filesystem>

void testBulkCsvImport();
void testPolicyWatchdogFailSafe();
void test60DeviceScaleConcurrency();

namespace kms::tests {
    void runAllTests();
    void testHttpRouterAndApi();
    void testAgentLifecycleAndServices();
    void testServerStartupConfigurationWiring();
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    
    std::string testDbPath = "data/kms_unit_test_db.json";
    std::filesystem::remove(testDbPath);
    kms::db::DatabaseManager::instance().setDatabaseFilePath(testDbPath);
    (void)kms::db::DatabaseManager::instance().initialize(testDbPath);

    kms::tests::runAllTests();
    kms::tests::testServerStartupConfigurationWiring();
    kms::tests::testHttpRouterAndApi();
    kms::tests::testAgentLifecycleAndServices();
    
    // Scale & Advanced Integration Tests
    testBulkCsvImport();
    testPolicyWatchdogFailSafe();
    test60DeviceScaleConcurrency();

    // Clean up test database file
    kms::db::DatabaseManager::instance().disconnect();
    std::error_code ec;
    std::filesystem::remove(testDbPath, ec);

    return 0;
}
