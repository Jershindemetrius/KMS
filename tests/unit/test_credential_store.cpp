#include "platform/interface/ICredentialStore.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <memory>
#include <string>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {

void testCredentialStore_CurrentPlatform() {
    // Create the credential store implementation for the current platform
    auto store = platform::PlatformFactory::createCredentialStore();

    // On unsupported platforms, createCredentialStore returns nullptr - skip test cleanly
    if (!store) {
        std::cout << "[SKIP] testCredentialStore_CurrentPlatform: PlatformFactory::createCredentialStore() returned null (unsupported platform)" << std::endl;
        return;
    }

    const std::string testKey = "test_key_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string testSecret = "test_secret_value_12345";

    // Test storeSecret
    auto storeRes = store->storeSecret(testKey, testSecret);
    KMS_TEST_CHECK(storeRes.isOk(), "storeSecret returns OK: " + (storeRes.isOk() ? "yes" : storeRes.error()));

    // Test hasSecret
    bool hasIt = store->hasSecret(testKey);
    KMS_TEST_CHECK(hasIt, "hasSecret returns true after store");

    // Test retrieveSecret
    auto retrieveRes = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveRes.isOk(), "retrieveSecret returns OK: " + (retrieveRes.isOk() ? "yes" : retrieveRes.error()));
    KMS_TEST_CHECK(retrieveRes.value() == testSecret, "retrieveSecret returns correct value");

    // Test update (store again with different value)
    const std::string updatedSecret = "updated_secret_value_67890";
    auto updateRes = store->storeSecret(testKey, updatedSecret);
    KMS_TEST_CHECK(updateRes.isOk(), "storeSecret (update) returns OK");

    auto retrieveRes2 = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveRes2.isOk(), "retrieveSecret after update returns OK");
    KMS_TEST_CHECK(retrieveRes2.value() == updatedSecret, "retrieveSecret returns updated value");

    // Test deleteSecret
    auto deleteRes = store->deleteSecret(testKey);
    KMS_TEST_CHECK(deleteRes.isOk(), "deleteSecret returns OK: " + (deleteRes.isOk() ? "yes" : deleteRes.error()));

    // Verify deletion
    bool hasAfterDelete = store->hasSecret(testKey);
    KMS_TEST_CHECK(!hasAfterDelete, "hasSecret returns false after delete");

    auto retrieveAfterDelete = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveAfterDelete.isError(), "retrieveSecret returns error after delete");

    // Test missing value
    auto missingRes = store->retrieveSecret("nonexistent_key_" + testKey);
    KMS_TEST_CHECK(missingRes.isError(), "retrieveSecret returns error for missing key");

    // Cleanup
    (void)store->deleteSecret(testKey);

    std::cout << "[PASS] testCredentialStore_CurrentPlatform" << std::endl;
}

void testCredentialStore_Windows() {
#ifdef _WIN32
    auto store = platform::PlatformFactory::createCredentialStore();
    if (!store) {
        std::cout << "[SKIP] testCredentialStore_Windows: PlatformFactory::createCredentialStore() returned null" << std::endl;
        return;
    }

    const std::string testKey = "test_key_win_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string testSecret = "windows_test_secret";

    auto storeRes = store->storeSecret(testKey, testSecret);
    KMS_TEST_CHECK(storeRes.isOk(), "storeSecret OK: " + (storeRes.isOk() ? "yes" : storeRes.error()));

    auto retrieveRes = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveRes.isOk() && retrieveRes.value() == testSecret, "retrieveSecret returns correct value");

    (void)store->deleteSecret(testKey);
    std::cout << "[PASS] testCredentialStore_Windows" << std::endl;
#else
    std::cout << "[SKIP] testCredentialStore_Windows: Not on Windows" << std::endl;
#endif
}

void testCredentialStore_macOS() {
#ifdef __APPLE__
    auto store = platform::PlatformFactory::createCredentialStore();
    if (!store) {
        std::cout << "[SKIP] testCredentialStore_macOS: PlatformFactory::createCredentialStore() returned null" << std::endl;
        return;
    }

    const std::string testKey = "test_key_macos_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string testSecret = "macos_test_secret";

    auto storeRes = store->storeSecret(testKey, testSecret);
    KMS_TEST_CHECK(storeRes.isOk(), "storeSecret OK: " + (storeRes.isOk() ? "yes" : storeRes.error()));

    auto retrieveRes = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveRes.isOk() && retrieveRes.value() == testSecret, "retrieveSecret returns correct value");

    (void)store->deleteSecret(testKey);
    std::cout << "[PASS] testCredentialStore_macOS" << std::endl;
#else
    std::cout << "[SKIP] testCredentialStore_macOS: Not on macOS" << std::endl;
#endif
}

void testCredentialStore_Linux() {
#if defined(__linux__) && !defined(__APPLE__)
    auto store = platform::PlatformFactory::createCredentialStore();
    if (!store) {
        std::cout << "[SKIP] testCredentialStore_Linux: PlatformFactory::createCredentialStore() returned null" << std::endl;
        return;
    }

    const std::string testKey = "test_key_linux_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string testSecret = "linux_test_secret";

    auto storeRes = store->storeSecret(testKey, testSecret);
    KMS_TEST_CHECK(storeRes.isOk(), "storeSecret OK: " + (storeRes.isOk() ? "yes" : storeRes.error()));

    auto retrieveRes = store->retrieveSecret(testKey);
    KMS_TEST_CHECK(retrieveRes.isOk() && retrieveRes.value() == testSecret, "retrieveSecret returns correct value");

    (void)store->deleteSecret(testKey);
    std::cout << "[PASS] testCredentialStore_Linux" << std::endl;
#else
    std::cout << "[SKIP] testCredentialStore_Linux: Not on Linux" << std::endl;
#endif
}

void runCredentialStoreTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS Credential Store Unit Tests..." << std::endl;
    std::cout << "========================================" << std::endl;

    testCredentialStore_CurrentPlatform();
    testCredentialStore_Windows();
    testCredentialStore_macOS();
    testCredentialStore_Linux();

    std::cout << "========================================" << std::endl;
    std::cout << "All KMS Credential Store Unit Tests Passed!" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests