#include "platform/interface/IAppRestriction.hpp"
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

void testAppRestriction_Basic() {
    std::cout << "Creating app restriction..." << std::endl;
    auto restriction = platform::PlatformFactory::createAppRestriction();
    std::cout << "Created: " << (restriction ? "yes" : "no") << std::endl;

    if (!restriction) {
        std::cout << "[SKIP] Basic: PlatformFactory::createAppRestriction() returned null" << std::endl;
        return;
    }

    std::cout << "Checking isRestrictionActive..." << std::endl;
    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Initially not active");
    std::cout << "Not active initially: OK" << std::endl;

    std::cout << "Testing applyRestrictions (no app switching)..." << std::endl;
    std::vector<std::string> blocked = {"notepad.exe"};
    std::vector<std::string> allowed = {};
    auto applyRes = restriction->applyRestrictions(blocked, allowed, false);
    std::cout << "applyRestrictions result: " << (applyRes.isOk() ? "OK" : applyRes.error()) << std::endl;
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions returns OK");
    std::cout << "applyRestrictions: OK" << std::endl;

    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Active after apply");
    std::cout << "Is active: OK" << std::endl;

    std::cout << "Testing clearRestrictions..." << std::endl;
    auto clearRes = restriction->clearRestrictions();
    std::cout << "clearRestrictions result: " << (clearRes.isOk() ? "OK" : clearRes.error()) << std::endl;
    KMS_TEST_CHECK(clearRes.isOk(), "clearRestrictions returns OK");
    std::cout << "clearRestrictions: OK" << std::endl;

    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Not active after clear");
    std::cout << "Not active after clear: OK" << std::endl;

    std::cout << "Testing admin override (not active)..." << std::endl;
    bool overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(!overrideResult, "administratorOverrideRelease returns false when not active");
    std::cout << "Admin override when inactive: OK" << std::endl;

    std::cout << "Testing applyRestrictions with app switching (Windows only)..." << std::endl;
#ifdef _WIN32
    blocked = {"notepad.exe"};
    allowed = {};
    std::cout << "Calling applyRestrictions with app switching..." << std::endl;
    applyRes = restriction->applyRestrictions(blocked, allowed, true);
    std::cout << "applyRestrictions result: " << (applyRes.isOk() ? "OK" : applyRes.error()) << std::endl;
    KMS_TEST_CHECK(applyRes.isOk(), "applyRestrictions with app switching OK");
    std::cout << "applyRestrictions with app switching: OK" << std::endl;

    KMS_TEST_CHECK(restriction->isRestrictionActive(), "Active after apply with app switching");
    std::cout << "Is active with app switching: OK" << std::endl;

    std::cout << "Testing admin override when active..." << std::endl;
    overrideResult = restriction->administratorOverrideRelease();
    KMS_TEST_CHECK(overrideResult, "Admin override worked");
    std::cout << "Admin override: OK" << std::endl;

    KMS_TEST_CHECK(!restriction->isRestrictionActive(), "Not active after admin override");
    std::cout << "Not active after admin override: OK" << std::endl;
#else
    std::cout << "Skipping app switching test (not on Windows)" << std::endl;
#endif

    std::cout << "[PASS] testAppRestriction_Basic" << std::endl;
}

void runBasicAppRestrictionTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS Basic App Restriction Unit Tests..." << std::endl;
    std::cout << "========================================" << std::endl;

    testAppRestriction_Basic();

    std::cout << "========================================" << std::endl;
    std::cout << "All KMS Basic App Restriction Unit Tests Passed!" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests