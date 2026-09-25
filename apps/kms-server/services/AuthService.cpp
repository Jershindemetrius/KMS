#include "AuthService.hpp"
#include "PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"

namespace kms::server::services {

AuthService& AuthService::instance() {
    static AuthService s_instance;
    return s_instance;
}

AuthService::AuthService() {
    seedInitialUsers();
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

    // 2. Master University System Administrator (Only initial account if fresh)
    UserRecord admin;
    admin.userId = "admin-001";
    admin.username = "admin@karunya.edu";
    admin.email = "admin@karunya.edu";
    admin.passwordHash = core::security::CryptoUtils::hashPassword("admin123");
    admin.fullName = "System Administrator";
    admin.role = core::UserRole::Admin;
    admin.isActive = true;
    admin.department = "IT Infrastructure & Security";
    admin.mustChangePassword = true;
    
    m_users[admin.userId] = admin;
    (void)db::DatabaseManager::instance().saveUser(admin);
    rebuildIndexesLocked();

    KMS_LOG_WARN("[SECURITY WARNING] Seeded default development administrator (admin@karunya.edu / admin123). This default credential MUST be updated before production deployment!");
}

core::Result<ActiveSession> AuthService::login(const std::string& emailOrUsername, const std::string& passwordPlaintext, int tokenExpiryMinutes) {
    std::lock_guard<std::mutex> lock(m_mutex);

    const UserRecord* foundUser = nullptr;
    std::string key = toLowerKey(emailOrUsername);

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
        }
    }

    if (!foundUser) {
        return core::Result<ActiveSession>::err("Invalid email or password");
    }

    if (!foundUser->isActive) {
        return core::Result<ActiveSession>::err("Account has been disabled by administrator");
    }

    // Verify password strictly against stored hash
    bool passValid = core::security::CryptoUtils::verifyPassword(passwordPlaintext, foundUser->passwordHash);

    if (!passValid && !foundUser->dobPassword.empty()) {
        std::string cleanPlain = passwordPlaintext;
        cleanPlain.erase(std::remove(cleanPlain.begin(), cleanPlain.end(), '-'), cleanPlain.end());
        std::string cleanDob = foundUser->dobPassword;
        cleanDob.erase(std::remove(cleanDob.begin(), cleanDob.end(), '-'), cleanDob.end());
        if (!cleanPlain.empty() && cleanPlain == cleanDob) {
            passValid = true;
        }
    }

    if (!passValid) {
        return core::Result<ActiveSession>::err("Invalid email or password");
    }

    // Generate Session Token
    std::string token = core::security::CryptoUtils::generateSessionToken(foundUser->userId, core::roleToString(foundUser->role));
    ActiveSession session;
    session.token = token;
    session.userId = foundUser->userId;
    session.username = foundUser->email;
    session.email = foundUser->email;
    session.role = foundUser->role;
    session.fullName = foundUser->fullName;
    session.expiresAt = std::chrono::system_clock::now() + std::chrono::minutes(tokenExpiryMinutes);
    session.mustChangePassword = foundUser->mustChangePassword;

    m_activeSessions[token] = session;
    KMS_LOG_INFO("User authenticated successfully: " + foundUser->email + " (" + std::string(core::roleToString(foundUser->role)) + ")");
    return core::Result<ActiveSession>::ok(session);
}

void AuthService::logout(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_activeSessions.erase(token);
}

std::optional<ActiveSession> AuthService::validateToken(const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_activeSessions.find(token);
    if (it == m_activeSessions.end()) {
        return std::nullopt;
    }

    if (std::chrono::system_clock::now() > it->second.expiresAt) {
        m_activeSessions.erase(it);
        return std::nullopt;
    }

    // Sliding window expiration refresh
    it->second.expiresAt = std::chrono::system_clock::now() + std::chrono::minutes(60);
    return it->second;
}

core::Result<void> AuthService::createUser(const UserRecord& user) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // O(1) Uniqueness validation via secondary index maps (BUG-21)
    std::string lowerEmail = toLowerKey(user.email);
    std::string lowerUsername = toLowerKey(user.username.empty() ? user.email : user.username);
    std::string lowerRegNo = toLowerKey(user.registrationNumber);
    std::string lowerEmpId = toLowerKey(user.employeeId);

    if (!lowerEmail.empty() && m_emailIndex.count(lowerEmail)) {
        return core::Result<void>::err("Email already exists: " + user.email);
    }
    if (!lowerUsername.empty() && m_usernameIndex.count(lowerUsername)) {
        return core::Result<void>::err("Username already exists: " + user.username);
    }
    if (!lowerRegNo.empty() && m_regNoIndex.count(lowerRegNo)) {
        return core::Result<void>::err("Registration number already exists: " + user.registrationNumber);
    }
    if (!lowerEmpId.empty() && m_employeeIdIndex.count(lowerEmpId)) {
        return core::Result<void>::err("Employee ID already exists: " + user.employeeId);
    }

    UserRecord newRecord = user;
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
    PeerSyncService::instance().notifyDatabaseChanged();

    return core::Result<void>::ok();
}

core::Result<void> AuthService::updateUser(const UserRecord& user) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(user.userId);
    if (it == m_users.end() || it->second.deleted) {
        return core::Result<void>::err("User not found");
    }

    // Persist to Database on disk
    auto dbRes = db::DatabaseManager::instance().saveUser(user);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist updated user to database: " + dbRes.error());
        return core::Result<void>::err("Failed to persist user update: " + dbRes.error());
    }

    unindexUserLocked(it->second);
    it->second = user;
    indexUserLocked(user);
    PeerSyncService::instance().notifyDatabaseChanged();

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

    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("User " + userId + " deleted and sessions invalidated");
    return core::Result<void>::ok();
}

core::Result<void> AuthService::changePassword(const core::UserId& userId, const std::string& oldPassword, const std::string& newPassword) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it == m_users.end()) {
        return core::Result<void>::err("User not found");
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

    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Password changed and sessions invalidated for user: " + it->second.email);
    return core::Result<void>::ok();
}

core::Result<void> AuthService::changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword) {
    std::lock_guard<std::mutex> lock(m_mutex);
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

            PeerSyncService::instance().notifyDatabaseChanged();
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

    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Password reset by administrator for user: " + it->second.email);
    return core::Result<void>::ok();
}

core::Result<void> AuthService::assignStudentToClass(const std::string& emailOrRegNo, const std::string& classId, const std::string& className) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [_, u] : m_users) {
        if (core::iequals(u.email, emailOrRegNo) ||
            core::iequals(u.registrationNumber, emailOrRegNo) ||
            core::iequals(u.userId, emailOrRegNo)) {

            // 1. Create candidate for persistence check
            UserRecord updatedUser = u;
            updatedUser.assignedClassId = classId;
            updatedUser.assignedClassName = className;

            // 2. Persist to Database on disk first
            auto dbRes = db::DatabaseManager::instance().saveUser(updatedUser);
            if (!dbRes.isOk()) {
                KMS_LOG_WARN("Failed to persist student class assignment to database: " + dbRes.error());
                return dbRes;
            }

            // 3. Only update memory cache on successful persistence
            u = updatedUser;
            PeerSyncService::instance().notifyDatabaseChanged();
            return core::Result<void>::ok();
        }
    }
    return core::Result<void>::err("Student record not found for assignment: " + emailOrRegNo);
}

std::vector<UserRecord> AuthService::getAllUsers() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<UserRecord> list;
    for (const auto& [_, u] : m_users) {
        list.push_back(u);
    }
    return list;
}

std::vector<UserRecord> AuthService::getUsersByRole(core::UserRole role) const {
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
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it != m_users.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<UserRecord> AuthService::getUserByUsername(const std::string& username) const {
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
