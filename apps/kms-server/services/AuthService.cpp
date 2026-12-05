#define _CRT_SECURE_NO_WARNINGS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "AuthService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/PathManager.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/logging/Logger.hpp"
#include "SessionCoordinatorService.hpp"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cctype>

namespace kms::server::services {

static std::string getSessionsFilePath() {
    return core::PathManager::instance().getDataDirectory() + "/kms_sessions.json";
}

core::Result<void> AuthService::validatePasswordStrength(std::string_view password) {
    if (password.size() < 8) {
        return core::Result<void>::err("Password must be at least 8 characters long");
    }
    bool hasLetter = false;
    bool hasDigitOrSpecial = false;
    for (char c : password) {
        if (std::isalpha(static_cast<unsigned char>(c))) hasLetter = true;
        else hasDigitOrSpecial = true;
    }
    if (!hasLetter || !hasDigitOrSpecial) {
        return core::Result<void>::err("Password must contain both letters and digits or special characters");
    }
    return core::Result<void>::ok();
}

void AuthService::saveSessionsLocked() {
    // HIGH-6: Sessions are maintained purely in-memory for security
    // Remove any legacy cleartext session files from disk if present
    std::string path = getSessionsFilePath();
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void AuthService::loadSessionsLocked() {
    // HIGH-6: In-memory session model ensures tokens are never persisted in plaintext on disk
    std::string path = getSessionsFilePath();
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

bool AuthService::checkLoginIpRateLimit(const std::string& ip) {
    if (ip.empty() || ip == "127.0.0.1" || ip == "localhost" || ip == "::1") {
        return true;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();
    auto& entry = m_loginIpAttempts[ip];
    if (std::chrono::duration_cast<std::chrono::seconds>(now - entry.second).count() > 60) {
        entry.first = 0;
        entry.second = now;
    }
    if (++entry.first > 20) {
        return false;
    }
    return true;
}

AuthService& AuthService::instance() {
    static AuthService s_instance;
    return s_instance;
}

AuthService::AuthService() {
    seedInitialUsers();
    loadSessionsLocked();
}

static std::string toLowerKey(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

void AuthService::indexUserLocked(const UserRecord& user) {
    if (user.deleted) return;
    if (!user.email.empty()) {
        m_emailIndex[toLowerKey(user.email)] = user.userId;
    }
    if (!user.username.empty()) {
        m_usernameIndex[toLowerKey(user.username)] = user.userId;
    }
    if (!user.registrationNumber.empty()) {
        m_regNoIndex[toLowerKey(user.registrationNumber)] = user.userId;
    }
    if (!user.employeeId.empty()) {
        m_employeeIdIndex[toLowerKey(user.employeeId)] = user.userId;
    }
}

void AuthService::unindexUserLocked(const UserRecord& user) {
    if (!user.email.empty()) {
        m_emailIndex.erase(toLowerKey(user.email));
    }
    if (!user.username.empty()) {
        m_usernameIndex.erase(toLowerKey(user.username));
    }
    if (!user.registrationNumber.empty()) {
        m_regNoIndex.erase(toLowerKey(user.registrationNumber));
    }
    if (!user.employeeId.empty()) {
        m_employeeIdIndex.erase(toLowerKey(user.employeeId));
    }
}

void AuthService::rebuildIndexesLocked() {
    m_emailIndex.clear();
    m_usernameIndex.clear();
    m_regNoIndex.clear();
    m_employeeIdIndex.clear();
    for (const auto& [_, u] : m_users) {
        indexUserLocked(u);
    }
}

void AuthService::reloadFromDatabase() {
    std::lock_guard<std::mutex> lock(m_mutex);
    (void)db::DatabaseManager::instance().initialize();
    auto users = db::DatabaseManager::instance().getAllUsers();
    m_users.clear();
    for (const auto& u : users) {
        m_users[u.userId] = u;
    }
    rebuildIndexesLocked();
}

void AuthService::seedInitialUsers() {
    m_users.clear();

    // 1. Initialize persistent database manager
    (void)db::DatabaseManager::instance().initialize();
    auto dbUsers = db::DatabaseManager::instance().getAllUsers();

    if (!dbUsers.empty()) {
        for (const auto& u : dbUsers) {
            m_users[u.userId] = u;
        }
        rebuildIndexesLocked();
        KMS_LOG_INFO("Loaded " + std::to_string(m_users.size()) + " users from persistent database");
        return;
    }

    // 2. Initial Administrator setup check
    const char* envAdminPass = std::getenv("KMS_ADMIN_INITIAL_PASSWORD");
    if (envAdminPass && std::strlen(envAdminPass) > 0) {
        UserRecord admin;
        admin.userId = "admin-001";
        admin.username = "admin@karunya.edu";
        admin.email = "admin@karunya.edu";
        admin.passwordHash = core::security::CryptoUtils::hashPassword(envAdminPass);
        admin.fullName = "System Administrator";
        admin.role = core::UserRole::Admin;
        admin.isActive = true;
        admin.department = "IT Infrastructure & Security";
        admin.mustChangePassword = true;
        admin.revision = 1;
        admin.updatedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        admin.deleted = false;
        
        m_users[admin.userId] = admin;
        (void)db::DatabaseManager::instance().saveUser(admin);
        rebuildIndexesLocked();
        KMS_LOG_INFO("Seeded initial administrator from KMS_ADMIN_INITIAL_PASSWORD");
    } else {
        rebuildIndexesLocked();
        KMS_LOG_INFO("Fresh KMS installation: No default administrator password configured. First-run administrator setup required via /api/v1/auth/setup-admin.");
    }
}

bool AuthService::hasAnyAdmin() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && u.role == core::UserRole::Admin) {
            return true;
        }
    }
    auto dbAdmins = db::DatabaseManager::instance().getUsersByRole(core::UserRole::Admin);
    for (const auto& u : dbAdmins) {
        if (!u.deleted && u.isActive) return true;
    }
    return false;
}

core::Result<UserRecord> AuthService::setupInitialAdmin(const std::string& email, const std::string& username, const std::string& passwordPlaintext, const std::string& fullName) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && u.role == core::UserRole::Admin) {
            return core::Result<UserRecord>::err("An administrator account already exists. First-run setup is locked.");
        }
    }
    auto dbAdmins = db::DatabaseManager::instance().getUsersByRole(core::UserRole::Admin);
    for (const auto& u : dbAdmins) {
        if (!u.deleted && u.isActive) {
            return core::Result<UserRecord>::err("An administrator account already exists. First-run setup is locked.");
        }
    }

    if (email.empty() || passwordPlaintext.empty()) {
        return core::Result<UserRecord>::err("Email and password are required.");
    }

    auto passVal = validatePasswordStrength(passwordPlaintext);
    if (!passVal.isOk()) {
        return core::Result<UserRecord>::err(passVal.error());
    }

    UserRecord admin;
    admin.userId = "admin-001";
    admin.email = email;
    admin.username = username.empty() ? email : username;
    admin.fullName = fullName.empty() ? "System Administrator" : fullName;
    admin.passwordHash = core::security::CryptoUtils::hashPassword(passwordPlaintext);
    admin.role = core::UserRole::Admin;
    admin.isActive = true;
    admin.department = "IT Infrastructure & Security";
    admin.mustChangePassword = false;
    admin.revision = 1;
    admin.updatedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    admin.deleted = false;

    m_users[admin.userId] = admin;
    indexUserLocked(admin);
    auto saveRes = db::DatabaseManager::instance().saveUser(admin);
    if (!saveRes.isOk()) {
        return core::Result<UserRecord>::err("Failed to persist initial administrator: " + saveRes.error());
    }

    KMS_LOG_INFO("Initial administrator created successfully: " + admin.email);
    return core::Result<UserRecord>::ok(admin);
}

core::Result<ActiveSession> AuthService::login(const std::string& emailOrUsername, const std::string& passwordPlaintext, int tokenExpiryMinutes, const std::string& deviceId, const std::string& clientIp) {
    std::lock_guard<std::mutex> lock(m_mutex);

    std::string key = toLowerKey(emailOrUsername);
    auto nowTimeSys = std::chrono::system_clock::now();
    auto nowSteady = std::chrono::steady_clock::now();

    // Brute-force rate limiting and lockout check
    auto itAttempt = m_loginAttempts.find(key);
    if (itAttempt != m_loginAttempts.end()) {
        if (nowTimeSys < itAttempt->second.lockedUntil) {
            auto remainingSec = std::chrono::duration_cast<std::chrono::seconds>(itAttempt->second.lockedUntil - nowTimeSys).count();
            return core::Result<ActiveSession>::err("Account temporarily locked due to too many failed login attempts. Please try again in " + std::to_string(remainingSec) + " seconds.");
        }
    }

    const UserRecord* foundUser = nullptr;

    auto itEmail = m_emailIndex.find(key);
    if (itEmail != m_emailIndex.end()) {
        auto itU = m_users.find(itEmail->second);
        if (itU != m_users.end() && !itU->second.deleted) {
            foundUser = &itU->second;
        }
    }
    if (!foundUser) {
        auto itUser = m_usernameIndex.find(key);
        if (itUser != m_usernameIndex.end()) {
            auto itU = m_users.find(itUser->second);
            if (itU != m_users.end() && !itU->second.deleted) {
                foundUser = &itU->second;
            }
        }
    }
    if (!foundUser) {
        auto itReg = m_regNoIndex.find(key);
        if (itReg != m_regNoIndex.end()) {
            auto itU = m_users.find(itReg->second);
            if (itU != m_users.end() && !itU->second.deleted) {
                foundUser = &itU->second;
            }
        }
    }

    if (!foundUser) {
        // Query persistent DatabaseManager directly in case user was freshly created or imported
        auto dbUser = db::DatabaseManager::instance().getUserByEmail(emailOrUsername);
        if (!dbUser.has_value()) {
            dbUser = db::DatabaseManager::instance().getUserByUsername(emailOrUsername);
        }
        if (!dbUser.has_value()) {
            dbUser = db::DatabaseManager::instance().getUserByRegistrationNumber(emailOrUsername);
        }
        if (dbUser.has_value()) {
            m_users[dbUser->userId] = dbUser.value();
            indexUserLocked(dbUser.value());
            foundUser = &m_users[dbUser->userId];
        }
    }

    if (!foundUser) {
        auto& attempt = m_loginAttempts[key];
        attempt.failedAttempts++;
        if (attempt.failedAttempts >= 5) {
            attempt.lockedUntil = nowTimeSys + std::chrono::minutes(5);
            return core::Result<ActiveSession>::err("Account locked for 5 minutes due to too many failed login attempts");
        }
        return core::Result<ActiveSession>::err("Invalid email or password");
    }

    if (!foundUser->isActive || foundUser->deleted) {
        return core::Result<ActiveSession>::err("ACCOUNT_DISABLED: Account has been disabled or deactivated by administrator");
    }

    // Defense in depth: enforce user-to-device binding here as well, not only
    // in the API route. Any caller of login() gets the same guarantee: an account
    // bound to a workstation cannot authenticate from a different one.
    // Uses only data already held under m_mutex (no cross-service calls, no lock-order risk).
    if (!deviceId.empty() && !foundUser->assignedDeviceId.empty() && deviceId != foundUser->assignedDeviceId) {
        return core::Result<ActiveSession>::err("DEVICE_NOT_ASSIGNED_TO_USER: This account is bound to workstation " + foundUser->assignedDeviceId + " and is not authorized to log in from this machine.");
    }

    // Verify password strictly against stored hash
    bool passValid = core::security::CryptoUtils::verifyPassword(passwordPlaintext, foundUser->passwordHash);

    if (!passValid) {
        auto& attempt = m_loginAttempts[key];
        attempt.failedAttempts++;
        if (attempt.failedAttempts >= 5) {
            attempt.lockedUntil = nowTimeSys + std::chrono::minutes(5);
            return core::Result<ActiveSession>::err("Account locked for 5 minutes due to too many failed login attempts");
        }
        return core::Result<ActiveSession>::err("Invalid email or password");
    }

    // Single active session enforcement for student accounts during exam lab operations
    if (foundUser->role == core::UserRole::Student && !deviceId.empty()) {
        for (const auto& [t, existingSess] : m_activeSessions) {
            if (existingSess.userId == foundUser->userId && nowSteady < existingSess.expiresAt) {  // nowSteady is steady_clock
                if (!existingSess.deviceId.empty() && existingSess.deviceId != deviceId) {
                    return core::Result<ActiveSession>::err("ACTIVE_SESSION_EXISTS: An active session already exists for this student on workstation " + existingSess.deviceId);
                }
            }
        }
    }

    // Reset failed login counter on success
    m_loginAttempts.erase(key);

    int expiryMin = (tokenExpiryMinutes > 0) ? tokenExpiryMinutes : 60;

    // Generate Session Token
    std::string token = core::security::CryptoUtils::generateSessionToken(foundUser->userId, core::roleToString(foundUser->role));
    ActiveSession session;
    session.token = token;
    session.userId = foundUser->userId;
    session.username = foundUser->email;
    session.email = foundUser->email;
    session.role = foundUser->role;
    session.fullName = foundUser->fullName;
    session.deviceId = deviceId;
    session.clientIp = clientIp;
    session.tokenExpiryMinutes = expiryMin;
    session.createdAtMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    session.createdSteady = nowSteady;
    session.hasCreatedSteady = true;
    session.expiresAt = nowSteady + std::chrono::minutes(expiryMin);
    session.mustChangePassword = foundUser->mustChangePassword;

    // Invalidate any expired sessions or older session for this user on the SAME device
    std::vector<std::string> staleTokens;
    for (const auto& [oldTok, oldSess] : m_activeSessions) {
        if (nowSteady >= oldSess.expiresAt) {
            staleTokens.push_back(oldTok);
        } else if (oldSess.userId == foundUser->userId) {
            if (!deviceId.empty() && oldSess.deviceId == deviceId) {
                staleTokens.push_back(oldTok);
            }
        }
    }
    for (const auto& oldTok : staleTokens) {
        m_activeSessions.erase(oldTok);
    }

    m_activeSessions[token] = session;
    saveSessionsLocked();
    KMS_LOG_INFO("User authenticated successfully: " + foundUser->email + " (" + std::string(core::roleToString(foundUser->role)) + ")");
    return core::Result<ActiveSession>::ok(session);
}

void AuthService::logout(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeSessions.erase(token);
    saveSessionsLocked();
}

std::optional<ActiveSession> AuthService::validateToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_activeSessions.find(token);
    if (it == m_activeSessions.end()) {
        return std::nullopt;
    }

    auto now = std::chrono::steady_clock::now();  // BUG-009: Use steady_clock
    if (now > it->second.expiresAt) {
        m_activeSessions.erase(it);
        saveSessionsLocked();
        return std::nullopt;
    }

    // Sliding window extension: extend by configured tokenExpiryMinutes,
    // capped at maximum 24 hours from initial creation. The cap is computed
    // on the steady clock (immune to wall-clock skew); createdAtMs is a
    // system-clock display value and must not be mixed into steady arithmetic.
    int expiryMin = (it->second.tokenExpiryMinutes > 0) ? it->second.tokenExpiryMinutes : 60;
    if (!it->second.hasCreatedSteady) {
        it->second.createdSteady = now - std::chrono::minutes(expiryMin);
        it->second.hasCreatedSteady = true;
    }
    auto maxExpiry = it->second.createdSteady + std::chrono::hours(24);
    auto candidate = now + std::chrono::minutes(expiryMin);
    if (candidate > maxExpiry) {
        it->second.expiresAt = maxExpiry;
    } else {
        it->second.expiresAt = candidate;
    }
    return it->second;
}

std::optional<ActiveSession> AuthService::getActiveSessionForUser(const core::UserId& userId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();  // BUG-009: Use steady_clock
    for (const auto& [_, sess] : m_activeSessions) {
        if (sess.userId == userId && now < sess.expiresAt) {
            return sess;
        }
    }
    return std::nullopt;
}

bool AuthService::hasActiveSessionOnDifferentDevice(const core::UserId& userId, const std::string& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::steady_clock::now();  // BUG-009: Use steady_clock
    for (const auto& [_, sess] : m_activeSessions) {
        if (sess.userId == userId && now < sess.expiresAt) {
            if (!sess.deviceId.empty() && sess.deviceId != deviceId) {
                return true;
            }
        }
    }
    return false;
}

core::Result<void> AuthService::createUser(const UserRecord& user) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // O(1) Uniqueness validation via secondary index maps (BUG-21)
    std::string lowerEmail = toLowerKey(user.email);
    std::string lowerUsername = toLowerKey(user.username.empty() ? user.email : user.username);
    std::string lowerRegNo = toLowerKey(user.registrationNumber);
    std::string lowerEmpId = toLowerKey(user.employeeId);

    auto describeHolder = [&](const std::string& holderId) {
        auto it = m_users.find(holderId);
        if (it == m_users.end() || it->second.deleted) return std::string(" (inactive record)");
        std::string desc = " (registered as ";
        desc += std::string(core::roleToString(it->second.role));
        desc += it->second.isActive ? ", active)" : ", DISABLED)";
        return desc;
    };

    if (!lowerEmail.empty()) {
        auto itE = m_emailIndex.find(lowerEmail);
        if (itE != m_emailIndex.end()) {
            return core::Result<void>::err("Email already exists: " + user.email + describeHolder(itE->second));
        }
    }
    if (!lowerUsername.empty()) {
        auto itU = m_usernameIndex.find(lowerUsername);
        if (itU != m_usernameIndex.end()) {
            return core::Result<void>::err("Username already exists: " + user.username + describeHolder(itU->second));
        }
    }
    if (!lowerRegNo.empty()) {
        auto itR = m_regNoIndex.find(lowerRegNo);
        if (itR != m_regNoIndex.end()) {
            return core::Result<void>::err("Registration number already exists: " + user.registrationNumber + describeHolder(itR->second));
        }
    }
    if (!lowerEmpId.empty()) {
        auto itM = m_employeeIdIndex.find(lowerEmpId);
        if (itM != m_employeeIdIndex.end()) {
            return core::Result<void>::err("Employee ID already exists: " + user.employeeId + describeHolder(itM->second));
        }
    }

    UserRecord newRecord = user;
    newRecord.dobPassword.clear();
    if (newRecord.userId.empty()) {
        newRecord.userId = core::Uuid::generateV4();
    }
    if (newRecord.username.empty()) {
        newRecord.username = newRecord.email;
    }

    // Persist to Database on disk
    auto dbRes = db::DatabaseManager::instance().saveUser(newRecord);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist user to database: " + dbRes.error());
        return core::Result<void>::err("Failed to persist user: " + dbRes.error());
    }

    m_users[newRecord.userId] = newRecord;
    indexUserLocked(newRecord);

    return core::Result<void>::ok();
}

core::Result<void> AuthService::updateUser(const UserRecord& user) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(user.userId);
    if (it == m_users.end() || it->second.deleted) {
        return core::Result<void>::err("User not found");
    }

    // Uniqueness validation on update (BUG-22)
    std::string lowerEmail = toLowerKey(user.email);
    std::string lowerUsername = toLowerKey(user.username.empty() ? user.email : user.username);
    std::string lowerRegNo = toLowerKey(user.registrationNumber);
    std::string lowerEmpId = toLowerKey(user.employeeId);

    auto describeOther = [&](const std::string& holderId) {
        auto hit = m_users.find(holderId);
        if (hit == m_users.end() || hit->second.deleted) return std::string(" (inactive record)");
        std::string desc = " (registered as ";
        desc += std::string(core::roleToString(hit->second.role));
        desc += hit->second.isActive ? ", active)" : ", DISABLED)";
        return desc;
    };

    if (!lowerEmail.empty()) {
        auto itE = m_emailIndex.find(lowerEmail);
        if (itE != m_emailIndex.end() && itE->second != user.userId) {
            return core::Result<void>::err("Email already exists: " + user.email + describeOther(itE->second));
        }
    }
    if (!lowerUsername.empty()) {
        auto itU = m_usernameIndex.find(lowerUsername);
        if (itU != m_usernameIndex.end() && itU->second != user.userId) {
            return core::Result<void>::err("Username already exists: " + user.username + describeOther(itU->second));
        }
    }
    if (!lowerRegNo.empty()) {
        auto itR = m_regNoIndex.find(lowerRegNo);
        if (itR != m_regNoIndex.end() && itR->second != user.userId) {
            return core::Result<void>::err("Registration number already exists: " + user.registrationNumber + describeOther(itR->second));
        }
    }
    if (!lowerEmpId.empty()) {
        auto itEmp = m_employeeIdIndex.find(lowerEmpId);
        if (itEmp != m_employeeIdIndex.end() && itEmp->second != user.userId) {
            return core::Result<void>::err("Employee ID already exists: " + user.employeeId + describeOther(itEmp->second));
        }
    }

    UserRecord updatedRecord = user;
    updatedRecord.dobPassword.clear();

    // Persist to Database on disk
    auto dbRes = db::DatabaseManager::instance().saveUser(updatedRecord);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist updated user to database: " + dbRes.error());
        return core::Result<void>::err("Failed to persist user update: " + dbRes.error());
    }

    const std::string oldPasswordHash = it->second.passwordHash;
    const core::UserRole oldRole = it->second.role;

    unindexUserLocked(it->second);
    it->second = updatedRecord;
    indexUserLocked(updatedRecord);

    if (!updatedRecord.isActive ||
        updatedRecord.passwordHash != oldPasswordHash ||
        updatedRecord.role != oldRole) {
        // Password rotation via the admin update path must kill sessions
        // exactly like changePassword/adminResetPassword do (PUT /users/:id
        // password edits previously bypassed invalidation). A role change
        // (e.g. admin demotion) drops existing sessions so stale privilege
        // sessions cannot survive the update.
        invalidateUserSessionsLocked(user.userId);
    }

    return core::Result<void>::ok();
}

void AuthService::invalidateUserSessionsLocked(const core::UserId& userId) {
    for (auto sessionIt = m_activeSessions.begin(); sessionIt != m_activeSessions.end(); ) {
        if (sessionIt->second.userId == userId) {
            sessionIt = m_activeSessions.erase(sessionIt);
        } else {
            ++sessionIt;
        }
    }
    saveSessionsLocked();
    KMS_LOG_INFO("Invalidated all active sessions for user: " + userId);
}

void AuthService::invalidateUserSessions(const core::UserId& userId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    invalidateUserSessionsLocked(userId);
}

core::Result<void> AuthService::deleteUser(const core::UserId& userId) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // 1. Persist deletion to Database on disk first
    auto dbRes = db::DatabaseManager::instance().deleteUser(userId);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to delete user from database: " + dbRes.error());
        return core::Result<void>::err("Failed to persist user deletion: " + dbRes.error());
    }

    // 2. Only remove from memory cache on successful persistence
    auto it = m_users.find(userId);
    if (it != m_users.end()) {
        unindexUserLocked(it->second);
        m_users.erase(it);
    }

    // 3. Security: Invalidate all active sessions for this user
    invalidateUserSessionsLocked(userId);

    KMS_LOG_INFO("User " + userId + " deleted and sessions invalidated");
    return core::Result<void>::ok();
}

core::Result<void> AuthService::changePassword(const core::UserId& userId, const std::string& oldPassword, const std::string& newPassword) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it == m_users.end()) {
        return core::Result<void>::err("User not found");
    }

    auto passVal = validatePasswordStrength(newPassword);
    if (!passVal.isOk()) {
        return passVal;
    }

    if (!core::security::CryptoUtils::verifyPassword(oldPassword, it->second.passwordHash)) {
        return core::Result<void>::err("Incorrect old password");
    }

    // 1. Create candidate for persistence check
    UserRecord updatedUser = it->second;
    updatedUser.passwordHash = core::security::CryptoUtils::hashPassword(newPassword);
    updatedUser.mustChangePassword = false;

    // 2. Persist to Database on disk first
    auto dbRes = db::DatabaseManager::instance().saveUser(updatedUser);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist password change to database: " + dbRes.error());
        return dbRes;
    }

    // 3. Only update memory cache on successful persistence
    it->second = updatedUser;

    // 4. Security: Invalidate all active sessions for this user
    invalidateUserSessionsLocked(userId);

    KMS_LOG_INFO("Password changed and sessions invalidated for user: " + it->second.email);
    return core::Result<void>::ok();
}

core::Result<void> AuthService::changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto passVal = validatePasswordStrength(newPassword);
    if (!passVal.isOk()) {
        return passVal;
    }

    for (auto& [_, u] : m_users) {
        if (core::iequals(u.email, email) || core::iequals(u.username, email)) {
            if (!core::security::CryptoUtils::verifyPassword(oldPassword, u.passwordHash)) {
                return core::Result<void>::err("Current password is incorrect");
            }

            // 1. Create candidate for persistence check
            UserRecord updatedUser = u;
            updatedUser.passwordHash = core::security::CryptoUtils::hashPassword(newPassword);
            updatedUser.mustChangePassword = false;

            // 2. Persist to Database on disk first
            auto dbRes = db::DatabaseManager::instance().saveUser(updatedUser);
            if (!dbRes.isOk()) {
                KMS_LOG_WARN("Failed to persist password change by email to database: " + dbRes.error());
                return dbRes;
            }

            // 3. Only update memory cache on successful persistence
            u = updatedUser;

            // 4. Security: Invalidate all active sessions for this user
            invalidateUserSessionsLocked(u.userId);

                    KMS_LOG_INFO("Password changed successfully for: " + u.email);
            return core::Result<void>::ok();
        }
    }
    return core::Result<void>::err("User account not found for email: " + email);
}

core::Result<void> AuthService::adminResetPassword(const core::UserId& userId, const std::string& newPassword) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it == m_users.end()) {
        return core::Result<void>::err("User not found");
    }

    auto passVal = validatePasswordStrength(newPassword);
    if (!passVal.isOk()) {
        return passVal;
    }

    // 1. Create candidate for persistence check
    UserRecord updatedUser = it->second;
    updatedUser.passwordHash = core::security::CryptoUtils::hashPassword(newPassword);
    updatedUser.mustChangePassword = true;

    // 2. Persist to Database on disk first
    auto dbRes = db::DatabaseManager::instance().saveUser(updatedUser);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist admin password reset to database: " + dbRes.error());
        return dbRes;
    }

    // 3. Only update memory cache on successful persistence
    it->second = updatedUser;

    // 4. Security: Invalidate all active sessions for this user
    invalidateUserSessionsLocked(userId);

    KMS_LOG_INFO("Password reset by administrator for user: " + it->second.email);
    return core::Result<void>::ok();
}

core::Result<void> AuthService::assignStudentToClass(const std::string& emailOrRegNo, const std::string& classId, const std::string& /*className*/) {
    auto res = SessionCoordinatorService::instance().assignStudentToClass(classId, emailOrRegNo, "SYSTEM", core::UserRole::Admin);
    if (res.status == AssignStudentResult::Status::Ok || res.status == AssignStudentResult::Status::IdempotentOk) {
        reloadFromDatabase();
        return core::Result<void>::ok();
    }
    return core::Result<void>::err(res.message);
}

core::Result<void> AuthService::assignFacultyToClass(const std::string& emailOrEmpId, const std::string& classId) {
    auto res = SessionCoordinatorService::instance().assignFacultyToClass(classId, emailOrEmpId, "SYSTEM", core::UserRole::Admin);
    if (res.isOk()) {
        reloadFromDatabase();
        return core::Result<void>::ok();
    }
    return res;
}

std::vector<UserRecord> AuthService::getAllUsers() const {
    auto dbUsers = db::DatabaseManager::instance().getAllUsers();
    if (!dbUsers.empty()) {
        return dbUsers;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<UserRecord> list;
    for (const auto& [_, u] : m_users) {
        list.push_back(u);
    }
    return list;
}

std::vector<UserRecord> AuthService::getUsersByRole(core::UserRole role) const {
    auto dbUsers = db::DatabaseManager::instance().getUsersByRole(role);
    if (!dbUsers.empty()) {
        return dbUsers;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<UserRecord> list;
    for (const auto& [_, u] : m_users) {
        if (u.role == role) {
            list.push_back(u);
        }
    }
    return list;
}

std::optional<UserRecord> AuthService::getUserById(const core::UserId& userId) const {
    auto dbUser = db::DatabaseManager::instance().getUserById(userId);
    if (dbUser.has_value()) {
        return dbUser;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it != m_users.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<UserRecord> AuthService::getUserByUsername(const std::string& username) const {
    auto dbUser = db::DatabaseManager::instance().getUserByUsername(username);
    if (dbUser.has_value()) {
        return dbUser;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string key = toLowerKey(username);
    auto itIdx = m_usernameIndex.find(key);
    if (itIdx != m_usernameIndex.end()) {
        auto it = m_users.find(itIdx->second);
        if (it != m_users.end() && !it->second.deleted) {
            return it->second;
        }
    }
    // Also check email index if username matches email format
    auto itEmail = m_emailIndex.find(key);
    if (itEmail != m_emailIndex.end()) {
        auto it = m_users.find(itEmail->second);
        if (it != m_users.end() && !it->second.deleted) {
            return it->second;
        }
    }
    return std::nullopt;
}

std::optional<UserRecord> AuthService::getUserByEmail(const std::string& email) const {
    auto dbUser = db::DatabaseManager::instance().getUserByEmail(email);
    if (dbUser.has_value()) {
        return dbUser;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto itIdx = m_emailIndex.find(toLowerKey(email));
    if (itIdx != m_emailIndex.end()) {
        auto it = m_users.find(itIdx->second);
        if (it != m_users.end() && !it->second.deleted) {
            return it->second;
        }
    }
    return std::nullopt;
}

std::optional<UserRecord> AuthService::getUserByRegistrationNumber(const std::string& regNo) const {
    auto dbUser = db::DatabaseManager::instance().getUserByRegistrationNumber(regNo);
    if (dbUser.has_value()) {
        return dbUser;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    auto itIdx = m_regNoIndex.find(toLowerKey(regNo));
    if (itIdx != m_regNoIndex.end()) {
        auto it = m_users.find(itIdx->second);
        if (it != m_users.end() && !it->second.deleted) {
            return it->second;
        }
    }
    return std::nullopt;
}

} // namespace kms::server::services
