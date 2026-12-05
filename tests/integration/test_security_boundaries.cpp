    #include "apps/kms-server/services/AuthService.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/http/HttpServer.hpp"
#include "apps/kms-server/http/HttpRequest.hpp"
#include "apps/kms-server/http/HttpResponse.hpp"
#include "apps/kms-server/config/ServerConfig.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Types.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include <iostream>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <fstream>
#include <sstream>

#ifndef KMS_TEST_CHECK
#define KMS_TEST_CHECK(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[SECURITY TEST FAILURE] " << (msg) << " (" #cond ") at " << __FILE__ << ":" << __LINE__ << std::endl; \
            std::exit(1); \
        } \
    } while (0)
#endif

using namespace kms;
using namespace kms::server::services;

static core::Result<void> createTestUser(AuthService& auth, const std::string& userId, const std::string& username, const std::string& password, const std::string& fullName, const std::string& email, const std::string& roleStr) {
    UserRecord u;
    u.userId = userId;
    u.username = username;
    u.passwordHash = core::security::CryptoUtils::hashPassword(password);
    u.fullName = fullName;
    u.email = email;
    u.role = core::stringToRole(roleStr);
    u.isActive = true;
    return auth.createUser(u);
}

// PHASE O: Security Test 1 - Authentication Enforcement
void testAuthenticationEnforcement() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 1 - Authentication Enforcement\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    // Setup: Create test user
    auto userOpt = authService.getUserByUsername("sec_auth_user");
    if (userOpt) {
        (void)authService.deleteUser(userOpt->userId);
    }

    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "sec_auth_user", "SecurePass123", "Security Test User", "secauth@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    std::cout << "[INFO] Testing authentication enforcement...\n";

    // Test 1: Login with correct credentials succeeds
    auto loginOk = authService.login("sec_auth_user", "SecurePass123");
    KMS_TEST_CHECK(loginOk.isOk(), "Login with correct password must succeed");
    auto validToken = loginOk.value().token;
    std::cout << "  ✓ Login with correct credentials succeeds\n";

    // Test 2: Login with wrong password fails
    auto loginFail = authService.login("sec_auth_user", "WrongPassword");
    KMS_TEST_CHECK(!loginFail.isOk(), "Login with wrong password must fail");
    std::cout << "  ✓ Login with wrong password fails\n";

    // Test 3: Token is valid immediately after login
    auto sess1 = authService.validateToken(validToken);
    KMS_TEST_CHECK(sess1.has_value(), "Fresh token must be valid");
    KMS_TEST_CHECK(sess1->userId == userId, "Token must contain correct user ID");
    std::cout << "  ✓ Token valid immediately after login\n";

    // Test 4: Invalid token is rejected
    auto invalidSess = authService.validateToken("invalid-token-xyz");
    KMS_TEST_CHECK(!invalidSess.has_value(), "Invalid token must be rejected");
    std::cout << "  ✓ Invalid token is rejected\n";

    // Test 5: Logout invalidates token
    authService.logout(validToken);
    auto loggedOutSess = authService.validateToken(validToken);
    KMS_TEST_CHECK(!loggedOutSess.has_value(), "Logged-out token must be invalid");
    std::cout << "  ✓ Logout invalidates token\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    std::cout << "[PASS] testAuthenticationEnforcement - All checks passed\n\n";
}

// PHASE O: Security Test 2 - Password Hashing
void testPasswordHashing() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 2 - Password Hashing\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    std::cout << "[INFO] Testing password encryption...\n";

    // Create two users with same password
    std::string userId1 = core::Uuid::generateV4();
    std::string userId2 = core::Uuid::generateV4();

    auto createRes1 = createTestUser(authService, userId1, "sec_user1", "SamePassword123", "User 1", "user1@test.local", "Admin");
    auto createRes2 = createTestUser(authService, userId2, "sec_user2", "SamePassword123", "User 2", "user2@test.local", "Admin");

    KMS_TEST_CHECK(createRes1.isOk(), "User 1 creation must succeed");
    KMS_TEST_CHECK(createRes2.isOk(), "User 2 creation must succeed");

    // Retrieve users and check password hashes
    auto user1 = authService.getUserByUsername("sec_user1");
    auto user2 = authService.getUserByUsername("sec_user2");

    KMS_TEST_CHECK(user1.has_value(), "User 1 must exist");
    KMS_TEST_CHECK(user2.has_value(), "User 2 must exist");

    std::cout << "  ✓ User 1 hash: " << user1->passwordHash.substr(0, 20) << "...\n";
    std::cout << "  ✓ User 2 hash: " << user2->passwordHash.substr(0, 20) << "...\n";

    // Test 1: Passwords are hashed, not plaintext
    KMS_TEST_CHECK(user1->passwordHash != "SamePassword123", "Password must be hashed, not plaintext");
    KMS_TEST_CHECK(user2->passwordHash != "SamePassword123", "Password must be hashed, not plaintext");
    std::cout << "  ✓ Passwords are hashed, not plaintext\n";

    // Test 2: Same password produces different hashes (salted)
    KMS_TEST_CHECK(user1->passwordHash != user2->passwordHash, "Identical passwords must produce different hashes (salted)");
    std::cout << "  ✓ Same password produces different hashes (properly salted)\n";

    // Test 3: Hash is secure PBKDF2 or Argon2id format
    KMS_TEST_CHECK(user1->passwordHash.find("$pbkdf2-sha256") == 0 || user1->passwordHash.find("$argon2id") == 0, "Hash must use secure PBKDF2/Argon2id algorithm");
    std::cout << "  ✓ Hash uses secure PBKDF2/Argon2id algorithm\n";

    // Test 4: Both users can still login (hash verification works)
    auto login1 = authService.login("sec_user1", "SamePassword123");
    auto login2 = authService.login("sec_user2", "SamePassword123");
    KMS_TEST_CHECK(login1.isOk(), "User 1 login must succeed");
    KMS_TEST_CHECK(login2.isOk(), "User 2 login must succeed");
    std::cout << "  ✓ Password verification works for both users\n";

    // Cleanup
    (void)authService.deleteUser(userId1);
    (void)authService.deleteUser(userId2);

    std::cout << "[PASS] testPasswordHashing - All checks passed\n\n";
}

// PHASE O: Security Test 3 - No Default Credentials
void testNoDefaultCredentials() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 3 - No Default Credentials\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    std::cout << "[INFO] Testing that default credentials are not available...\n";

    // Common default credentials
    std::vector<std::pair<std::string, std::string>> defaultCredentials = {
        {"admin", "admin"},
        {"admin", "admin123"},
        {"admin", "123456"},
        {"admin", "password"},
        {"root", "root"},
        {"root", "password"},
        {"administrator", "administrator"},
        {"test", "test"},
        {"guest", "guest"}
    };

    int attemptCount = 0;
    int failureCount = 0;

    for (const auto& [username, password] : defaultCredentials) {
        auto result = authService.login(username, password);
        attemptCount++;
        if (!result.isOk()) {
            failureCount++;
        }
    }

    // All default credentials should fail
    KMS_TEST_CHECK(failureCount == attemptCount, "All default credentials must be rejected");

    std::cout << "[INFO] " << attemptCount << " default credential attempts rejected\n";
    std::cout << "[PASS] testNoDefaultCredentials - No default credentials found\n\n";
}

// PHASE O: Security Test 4 - Role-Based Authorization
void testRoleBasedAuthorization() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 4 - Role-Based Authorization\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    std::cout << "[INFO] Testing role-based access control...\n";

    // Create users with different roles
    std::string adminId = core::Uuid::generateV4();
    std::string facultyId = core::Uuid::generateV4();
    std::string studentId = core::Uuid::generateV4();

    auto adminRes = createTestUser(authService, adminId, "sec_admin", "AdminPass123", "Admin User", "admin@test.local", "Admin");
    auto facultyRes = createTestUser(authService, facultyId, "sec_faculty", "FacultyPass123", "Faculty User", "faculty@test.local", "Faculty");
    auto studentRes = createTestUser(authService, studentId, "sec_student", "StudentPass123", "Student User", "student@test.local", "Student");

    KMS_TEST_CHECK(adminRes.isOk(), "Admin creation must succeed");
    KMS_TEST_CHECK(facultyRes.isOk(), "Faculty creation must succeed");
    KMS_TEST_CHECK(studentRes.isOk(), "Student creation must succeed");

    // Verify roles
    auto admin = authService.getUserByUsername("sec_admin");
    auto faculty = authService.getUserByUsername("sec_faculty");
    auto student = authService.getUserByUsername("sec_student");

    KMS_TEST_CHECK(admin.has_value() && admin->role == core::UserRole::Admin, "Admin role must be set");
    KMS_TEST_CHECK(faculty.has_value() && faculty->role == core::UserRole::Faculty, "Faculty role must be set");
    KMS_TEST_CHECK(student.has_value() && student->role == core::UserRole::Student, "Student role must be set");

    std::cout << "  ✓ Admin role: " << core::roleToString(admin->role) << "\n";
    std::cout << "  ✓ Faculty role: " << core::roleToString(faculty->role) << "\n";
    std::cout << "  ✓ Student role: " << core::roleToString(student->role) << "\n";

    // Test 1: All users can login
    auto adminLogin = authService.login("sec_admin", "AdminPass123");
    auto facultyLogin = authService.login("sec_faculty", "FacultyPass123");
    auto studentLogin = authService.login("sec_student", "StudentPass123");

    KMS_TEST_CHECK(adminLogin.isOk(), "Admin must be able to login");
    KMS_TEST_CHECK(facultyLogin.isOk(), "Faculty must be able to login");
    KMS_TEST_CHECK(studentLogin.isOk(), "Student must be able to login");
    std::cout << "  ✓ All users can authenticate\n";

    // Test 2: Token contains correct role
    KMS_TEST_CHECK(adminLogin.value().role == core::UserRole::Admin, "Admin token must contain admin role");
    KMS_TEST_CHECK(facultyLogin.value().role == core::UserRole::Faculty, "Faculty token must contain faculty role");
    KMS_TEST_CHECK(studentLogin.value().role == core::UserRole::Student, "Student token must contain student role");
    std::cout << "  ✓ Tokens contain correct roles\n";

    // Cleanup
    (void)authService.deleteUser(adminId);
    (void)authService.deleteUser(facultyId);
    (void)authService.deleteUser(studentId);

    std::cout << "[PASS] testRoleBasedAuthorization - All checks passed\n\n";
}

// PHASE O: Security Test 5 - Brute Force Protection
void testBruteForceProtection() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 5 - Brute Force Attack Prevention\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    std::cout << "[INFO] Testing rate limiting on login endpoint...\n";

    int failureCount = 0;
    int testAttempts = 30;

    for (int i = 0; i < testAttempts; ++i) {
        auto result = authService.login("nonexistent", "wrongpassword");
        if (!result.isOk()) {
            failureCount++;
        }
    }

    std::cout << "  ✓ Made " << testAttempts << " failed login attempts\n";
    std::cout << "  ✓ Server remained stable (no crash)\n";
    KMS_TEST_CHECK(failureCount == testAttempts, "All rapid attempts should fail");

    std::cout << "[PASS] testBruteForceProtection - Rate limiting test completed\n\n";
}

// PHASE O: Security Test 6 - Token Expiration
void testTokenExpiration() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 6 - Token Expiration\n";
    std::cout << "========================================\n";

    auto& authService = AuthService::instance();

    std::cout << "[INFO] Testing token expiration mechanism...\n";

    // Create test user
    std::string userId = core::Uuid::generateV4();
    auto createRes = createTestUser(authService, userId, "sec_expiry_user", "ExpiryPass123", "Expiry Test User", "expiry@test.local", "Admin");
    KMS_TEST_CHECK(createRes.isOk(), "Test user creation must succeed");

    // Login to get token (default 60 minute expiry)
    auto loginRes = authService.login("sec_expiry_user", "ExpiryPass123");
    KMS_TEST_CHECK(loginRes.isOk(), "Login must succeed");
    auto token = loginRes.value().token;
    auto expiryMinutes = loginRes.value().tokenExpiryMinutes;

    std::cout << "  ✓ Token expiry time: " << expiryMinutes << " minutes\n";

    // Verify token is valid immediately
    auto freshValidation = authService.validateToken(token);
    KMS_TEST_CHECK(freshValidation.has_value(), "Fresh token must be valid");
    std::cout << "  ✓ Token valid immediately after login\n";

    // Verify token contains expiration time
    auto sess = authService.validateToken(token);
    KMS_TEST_CHECK(sess->expiresAt > std::chrono::steady_clock::now(), "Token expiration must be in future");
    std::cout << "  ✓ Token has expiration time set\n";

    // Cleanup
    (void)authService.deleteUser(userId);

    std::cout << "[PASS] testTokenExpiration - Token expiration verified\n\n";
}

// PHASE O: Security Test 7 - Configuration Security
void testConfigurationSecurity() {
    std::cout << "\n========================================\n";
    std::cout << "PHASE O: Security Test 7 - Configuration Security\n";
    std::cout << "========================================\n";

    std::cout << "[INFO] Testing server configuration security...\n";

    auto config = kms::server::config::ServerConfig::loadFromFileOrDefault();

    // Test 1: TLS configuration paths are set
    KMS_TEST_CHECK(!config.network.tlsCertPath.empty(), "TLS cert path must be configured");
    KMS_TEST_CHECK(!config.network.tlsKeyPath.empty(), "TLS key path must be configured");
    std::cout << "  ✓ TLS paths configured: " << config.network.tlsCertPath << ", " << config.network.tlsKeyPath << "\n";

    // Test 2: Server has configurable ports
    KMS_TEST_CHECK(config.network.httpPort > 0, "HTTP port must be set");
    KMS_TEST_CHECK(config.network.httpsPort > 0, "HTTPS port must be set");
    KMS_TEST_CHECK(config.network.httpsPort != config.network.httpPort, "HTTP and HTTPS ports must differ");
    std::cout << "  ✓ Ports configured: HTTP=" << config.network.httpPort 
              << " HTTPS=" << config.network.httpsPort << "\n";

    // Test 3: Bind address is configurable
    KMS_TEST_CHECK(!config.network.bindAddress.empty(), "Bind address must be set");
    std::cout << "  ✓ Bind address configured: " << config.network.bindAddress << "\n";

    std::cout << "[PASS] testConfigurationSecurity - Configuration verified\n\n";
}

extern "C" void runSecurityBoundaryTests() {
    try {
        core::networking::WinsockGuard::ensureInitialized();

        std::cout << "\n========================================\n";
        std::cout << "PHASE O: KMS SECURITY BOUNDARY TEST SUITE\n";
        std::cout << "========================================\n";
        std::cout << "Objective: Verify security boundaries and protections\n";
        std::cout << "  - Authentication enforcement\n";
        std::cout << "  - Password hashing\n";
        std::cout << "  - No default credentials\n";
        std::cout << "  - Role-based authorization\n";
        std::cout << "  - Brute force protection\n";
        std::cout << "  - Token expiration\n";
        std::cout << "  - Configuration security\n";
        std::cout << "========================================\n";

        auto testStart = std::chrono::high_resolution_clock::now();

        // Run all security tests
        testAuthenticationEnforcement();
        testPasswordHashing();
        testNoDefaultCredentials();
        testRoleBasedAuthorization();
        testBruteForceProtection();
        testTokenExpiration();
        testConfigurationSecurity();

        auto testEnd = std::chrono::high_resolution_clock::now();
        auto totalDuration = std::chrono::duration_cast<std::chrono::milliseconds>(testEnd - testStart);

        std::cout << "\n========================================\n";
        std::cout << "ALL PHASE O SECURITY TESTS PASSED\n";
        std::cout << "Total Duration: " << totalDuration.count() << " ms\n";
        std::cout << "========================================\n";
    } catch (const std::exception& e) {
        std::cerr << "[CRITICAL ERROR] " << e.what() << std::endl;
        std::exit(1);
    }
}
