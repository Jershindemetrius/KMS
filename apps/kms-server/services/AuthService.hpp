#pragma once

#include "core/common/Types.hpp"
#include "core/common/Result.hpp"
#include "core/authentication/UserRecord.hpp"
#include <string>
#include <map>
#include <mutex>
#include <optional>
#include <chrono>
#include <vector>

namespace kms::server::services {

struct ActiveSession {
    std::string token;
    core::UserId userId;
    std::string username;
    core::UserRole role{core::UserRole::Unknown};
    std::string fullName;
    std::string email;
    std::string deviceId;
    std::string clientIp;
    std::chrono::steady_clock::time_point expiresAt;  // BUG-009: Use steady_clock for immunity to clock skew
    bool mustChangePassword{false};
    int tokenExpiryMinutes{60};
    int64_t createdAtMs{0};
    // Steady-clock creation point for the 24h sliding-window cap.
    // createdAtMs (system clock, persisted/displayed) must never be mixed
    // with steady_clock arithmetic (see BUG-009 fix in validateToken).
    std::chrono::steady_clock::time_point createdSteady{};
    bool hasCreatedSteady{false};
};

class AuthService {
public:
    static AuthService& instance();

    [[nodiscard]] static core::Result<void> validatePasswordStrength(std::string_view password);

    [[nodiscard]] core::Result<ActiveSession> login(const std::string& emailOrUsername, const std::string& passwordPlaintext, int tokenExpiryMinutes = 60, const std::string& deviceId = "", const std::string& clientIp = "");
    void logout(const std::string& token);
    [[nodiscard]] std::optional<ActiveSession> validateToken(const std::string& token);
    [[nodiscard]] std::optional<ActiveSession> getActiveSessionForUser(const core::UserId& userId) const;
    [[nodiscard]] bool hasActiveSessionOnDifferentDevice(const core::UserId& userId, const std::string& deviceId) const;

    [[nodiscard]] core::Result<void> createUser(const UserRecord& user);
    [[nodiscard]] core::Result<void> updateUser(const UserRecord& user);
    [[nodiscard]] core::Result<void> deleteUser(const core::UserId& userId);
    [[nodiscard]] core::Result<void> changePassword(const core::UserId& userId, const std::string& oldPassword, const std::string& newPassword);
    [[nodiscard]] core::Result<void> changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword);
    [[nodiscard]] core::Result<void> adminResetPassword(const core::UserId& userId, const std::string& newPassword);
    [[nodiscard]] bool hasAnyAdmin() const;
    [[nodiscard]] core::Result<UserRecord> setupInitialAdmin(const std::string& email, const std::string& username, const std::string& passwordPlaintext, const std::string& fullName);
    [[nodiscard]] core::Result<void> assignStudentToClass(const std::string& emailOrRegNo, const std::string& classId, const std::string& className = "");
    [[nodiscard]] core::Result<void> assignFacultyToClass(const std::string& emailOrEmpId, const std::string& classId);

    [[nodiscard]] std::vector<UserRecord> getAllUsers() const;
    [[nodiscard]] std::vector<UserRecord> getUsersByRole(core::UserRole role) const;
    [[nodiscard]] std::optional<UserRecord> getUserById(const core::UserId& userId) const;
    [[nodiscard]] std::optional<UserRecord> getUserByUsername(const std::string& username) const;
    [[nodiscard]] std::optional<UserRecord> getUserByEmail(const std::string& email) const;
    [[nodiscard]] std::optional<UserRecord> getUserByRegistrationNumber(const std::string& regNo) const;
    void invalidateUserSessions(const core::UserId& userId);

    [[nodiscard]] bool checkLoginIpRateLimit(const std::string& ip);

    void reloadFromDatabase();

private:
    AuthService();
    void seedInitialUsers();
    void invalidateUserSessionsLocked(const core::UserId& userId);
    void indexUserLocked(const UserRecord& user);
    void unindexUserLocked(const UserRecord& user);
    void rebuildIndexesLocked();
    void saveSessionsLocked();
    void loadSessionsLocked();

    struct LoginAttempt {
        int failedAttempts{0};
        std::chrono::system_clock::time_point lockedUntil{};
    };

    mutable std::mutex m_mutex;
    std::map<core::UserId, UserRecord> m_users;
    std::map<std::string, ActiveSession> m_activeSessions; // Token -> Session
    std::map<std::string, LoginAttempt> m_loginAttempts;   // key -> attempt record
    std::map<std::string, std::pair<int, std::chrono::steady_clock::time_point>> m_loginIpAttempts;

    // BUG-21: Secondary index maps for O(1) lookups and uniqueness validation
    std::map<std::string, core::UserId> m_emailIndex;
    std::map<std::string, core::UserId> m_usernameIndex;
    std::map<std::string, core::UserId> m_regNoIndex;
    std::map<std::string, core::UserId> m_employeeIdIndex;
};

} // namespace kms::server::services
