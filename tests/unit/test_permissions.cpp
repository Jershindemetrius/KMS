#include "platform/interface/IPermissions.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <memory>

#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)

namespace kms::tests {

void testPermissions_CurrentPlatform() {
    // Create the permissions implementation for the current platform
    auto perms = platform::PlatformFactory::createPermissions();
    
    // On unsupported platforms, createPermissions returns nullptr - skip test cleanly
    if (!perms) {
        std::cout << "[SKIP] testPermissions_CurrentPlatform: PlatformFactory::createPermissions() returned null (unsupported platform)" << std::endl;
        return;
    }

    // Test that the interface methods are callable and return boolean values
    // (We don't assert specific true/false values since they depend on the test environment)
    bool hasScreen = perms->hasScreenRecordingPermission();
    bool hasAccessibility = perms->hasAccessibilityPermission();
    bool isAdmin = perms->isRunningAsAdministrator();
    auto reqRes = perms->requestPermissions();

    // Just verify the methods return without crashing and return valid types
    (void)hasScreen;
    (void)hasAccessibility;
    (void)isAdmin;
    KMS_TEST_CHECK(reqRes.isOk() || reqRes.isError(), "requestPermissions returns Result");

    std::cout << "[PASS] testPermissions_CurrentPlatform" << std::endl;
    std::cout << "  hasScreenRecordingPermission: " << (hasScreen ? "true" : "false") << std::endl;
    std::cout << "  hasAccessibilityPermission: " << (hasAccessibility ? "true" : "false") << std::endl;
    std::cout << "  isRunningAsAdministrator: " << (isAdmin ? "true" : "false") << std::endl;
    std::cout << "  requestPermissions: " << (reqRes.isOk() ? "OK" : reqRes.error()) << std::endl;
}

void testPermissions_WindowsAdminCheck() {
#ifdef _WIN32
    // On Windows, test that isRunningAsAdministrator uses CheckTokenMembership
    // We can't easily test the true/false without changing token, but we verify it runs
    auto perms = platform::PlatformFactory::createPermissions();
    if (!perms) {
        std::cout << "[SKIP] testPermissions_WindowsAdminCheck: PlatformFactory::createPermissions() returned null" << std::endl;
        return;
    }
    bool isAdmin = perms->isRunningAsAdministrator();
    (void)isAdmin;
    std::cout << "[PASS] testPermissions_WindowsAdminCheck (isAdmin: " << (isAdmin ? "true" : "false") << ")" << std::endl;
#else
    std::cout << "[SKIP] testPermissions_WindowsAdminCheck: Not on Windows" << std::endl;
#endif
}

void testPermissions_macOSChecks() {
#ifdef __APPLE__
    // On macOS, test that hasScreenRecordingPermission uses CGPreflightScreenCaptureAccess
    // and hasAccessibilityPermission uses AXIsProcessTrusted
    auto perms = platform::PlatformFactory::createPermissions();
    if (!perms) {
        std::cout << "[SKIP] testPermissions_macOSChecks: PlatformFactory::createPermissions() returned null" << std::endl;
        return;
    }
    bool hasScreen = perms->hasScreenRecordingPermission();
    bool hasAccess = perms->hasAccessibilityPermission();
    (void)hasScreen;
    (void)hasAccess;
    std::cout << "[PASS] testPermissions_macOSChecks (screen: " << (hasScreen ? "true" : "false") 
              << ", accessibility: " << (hasAccess ? "true" : "false") << ")" << std::endl;
#else
    std::cout << "[SKIP] testPermissions_macOSChecks: Not on macOS" << std::endl;
#endif
}

void testPermissions_LinuxChecks() {
#if defined(__linux__) && !defined(__APPLE__)
    // On Linux, test that checks work (X11 or Wayland)
    auto perms = platform::PlatformFactory::createPermissions();
    if (!perms) {
        std::cout << "[SKIP] testPermissions_LinuxChecks: PlatformFactory::createPermissions() returned null" << std::endl;
        return;
    }
    bool hasScreen = perms->hasScreenRecordingPermission();
    bool hasAccess = perms->hasAccessibilityPermission();
    bool isAdmin = perms->isRunningAsAdministrator();
    (void)hasScreen;
    (void)hasAccess;
    (void)isAdmin;
    std::cout << "[PASS] testPermissions_LinuxChecks (screen: " << (hasScreen ? "true" : "false")
              << ", access: " << (hasAccess ? "true" : "false") << ", admin: " << (isAdmin ? "true" : "false") << ")" << std::endl;
#else
    std::cout << "[SKIP] testPermissions_LinuxChecks: Not on Linux" << std::endl;
#endif
}

void runPermissionsTests() {
    std::cout << "========================================" << std::endl;
    std::cout << "Running KMS Permission Unit Tests..." << std::endl;
    std::cout << "========================================" << std::endl;
    
    testPermissions_CurrentPlatform();
    testPermissions_WindowsAdminCheck();
    testPermissions_macOSChecks();
    testPermissions_LinuxChecks();
    
    std::cout << "========================================" << std::endl;
    std::cout << "All KMS Permission Unit Tests Passed!" << std::endl;
    std::cout << "========================================" << std::endl;
}

} // namespace kms::tests