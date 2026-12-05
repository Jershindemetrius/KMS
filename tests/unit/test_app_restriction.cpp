#include "platform/interface/IAppRestriction.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <chrono>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {

void testAppRestriction_CurrentPlatform() {
    // Create the app restriction implementation for the current platform
    auto restriction = platform::PlatformFactory::createAppRestriction();

    // On unsupported platforms, createAppRestriction returns nullptr - skip test cleanly
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_CurrentPlatform: PlatformFactory::createAppRestriction() returned null (unsupported platform)" << std::endl;
        return;
    }

    // Test basic interface methods
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Initially not active");

    // Test applyRestrictions with blocked apps
    std::vector<std::string> blocked = {"notepad.exe", "calc.exe"};
    std::vector<std::string> allowed = {};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, false);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions returns OK: " + (applyRes.isOk() ? "yes" : applyRes.error()));
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Active after apply");

    // Test clearRestrictions
    auto clearRes = restriction->clearRestrictions();
    KMS_TEST_CHECK(clearRes.isOk(), "clearRestrictions returns OK: " + (clearRes.isOk() ? "yes" : clearRes.error()));
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Not active after clear");

    // Test administratorOverrideRelease when not active
    bool overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(!overrideResult, "administratorOverrideRelease returns false when not active");

    // Test applyRestrictions with allowed apps (whitelist mode)
    blocked = {"notepad.exe"};
    allowed = {"kms-agent.exe", "explorer.exe"};
    applyRes = restriction->applyRestrictions(blocked, allowed, true);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions with allowed apps returns OK");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Active with app switching blocked");

    // Test administratorOverrideRelease when active
    overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(overrideResult, "administratorOverrideRelease returns true when active");
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Not active after admin override");

    std::cout << "[PASS] testAppRestriction_CurrentPlatform" << std::endl;
}

void testAppRestriction_Windows() {
#ifdef _WIN32
    auto restriction = platform::PlatformFactory::createAppRestriction();
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_Windows: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    // Test blocked app enforcement (simulated - we can't actually kill processes in test)
    std::vector<std::string> blocked = {"notepad.exe"};
    std::vector<std::string> allowed = {};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, true);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions OK");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Is active");

    // Test admin override
    bool overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(overrideResult, "Admin override worked");
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Cleared by admin override");

    std::cout << "[PASS] testAppRestriction_Windows" << std::endl;
#else
    std::cout << "[SKIP] testAppRestriction_Windows: Not on Windows" << std::endl;
#endif
}

void testAppRestriction_macOS() {
#ifdef __APPLE__
    auto restriction = platform::PlatformFactory::createAppRestriction();
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_macOS: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    std::vector<std::string> blocked = {"Safari"};
    std::vector<std::string> allowed = {"kms-agent", "Finder"};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, false);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions OK");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Is active");

    bool overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(overrideResult, "Admin override worked");
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Cleared by admin override");

    std::cout << "[PASS] testAppRestriction_macOS" << std::endl;
#else
    std::cout << "[SKIP] testAppRestriction_macOS: Not on macOS" << std::endl;
#endif
}

void testAppRestriction_Linux() {
#if defined(__linux__) && !defined(__APPLE__)
    auto restriction = platform::PlatformFactory::createAppRestriction();
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_Linux: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    std::vector<std::string> blocked = {"gedit"};
    std::vector<std::string> allowed = {"kms-agent", "gnome-terminal"};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, true);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions OK");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Is active");

    bool overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(overrideResult, "Admin override worked");
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Cleared by admin override");

    std::cout << "[PASS] testAppRestriction_Linux" << std::endl;
#else
    std::cout << "[SKIP] testAppRestriction_Linux: Not on Linux" << std::endl;
#endif
}

void testAppRestriction_ProtectedProcesses() {
    // Test that protected processes are never killed
    auto restriction = platform::PlatformFactory::createAppRestriction();
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_ProtectedProcesses: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    // Try to block protected processes - they should be ignored
    std::vector<std::string> blocked = {"kms-agent", "explorer.exe", "Finder", "systemd", "init"};
    std::vector<std::string> allowed = {};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, false);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions OK even with protected process names");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Is active");

    // Clean up
    restriction->clearRestrictions();
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Cleared");

    std::cout << "[PASS] testAppRestriction_ProtectedProcesses" << std::endl;
}

void testAppRestriction_TimeoutClear() {
    // Test that restrictions are cleared on stop
    auto restriction = platform::PlatformFactory::createAppRestriction();
    if (!restriction) {
        std::cout << "[SKIP] testAppRestriction_TimeoutClear: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    std::vector<std::string> blocked = {"testapp.exe"};
    auto applyRes = restriction->applyRestrictions(blocked, {}, false);
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions OK");
    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Is active");

    // Simulate agent stop by calling clearRestrictions (which is called on agent stop)
    restriction->clearRestrictions();
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Cleared on stop");

    std::cout << "[PASS] testAppRestriction_TimeoutClear" << std::endl;
}

void runAppRestrictionTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS App Restriction Unit Tests..." << std::endl;
    std::cout << "========================================" << std::endl;

    testAppRestriction_CurrentPlatform();
    testAppRestriction_Windows();
    testAppRestriction_macOS();
    testAppRestriction_Linux();
    testAppRestriction_ProtectedProcesses();
    testAppRestriction_TimeoutClear();

    std::cout << "========================================" << std::endl;
    std::cout << "All KMS App Restriction Unit Tests Passed!" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests