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
    core::UserRole role;
    std::string fullName;
    std::string email;
    std::chrono::system_clock::time_point expiresAt;
};

class AuthService {
public:
    static AuthService& instance();

    [[nodiscard]] core::Result<ActiveSession> login(const std::string& emailOrUsername, const std::string& passwordPlaintext, int tokenExpiryMinutes = 60);
    void logout(const std::string& token);
    [[nodiscard]] std::optional<ActiveSession> validateToken(const std::string& token);

    [[nodiscard]] core::Result<void> createUser(const UserRecord& user);
    [[nodiscard]] core::Result<void> updateUser(const UserRecord& user);
    [[nodiscard]] core::Result<void> deleteUser(const core::UserId& userId);
    [[nodiscard]] core::Result<void> changePassword(const core::UserId& userId, const std::string& oldPassword, const std::string& newPassword);
    [[nodiscard]] core::Result<void> changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword);
    [[nodiscard]] core::Result<void> adminResetPassword(const core::UserId& userId, const std::string& newPassword);
    [[nodiscard]] core::Result<void> assignStudentToClass(const std::string& emailOrRegNo, const std::string& classId, const std::string& className);

    [[nodiscard]] std::vector<UserRecord> getAllUsers() const;
    [[nodiscard]] std::vector<UserRecord> getUsersByRole(core::UserRole role) const;
    [[nodiscard]] std::optional<UserRecord> getUserById(const core::UserId& userId) const;
    [[nodiscard]] std::optional<UserRecord> getUserByUsername(const std::string& username) const;
    [[nodiscard]] std::optional<UserRecord> getUserByEmail(const std::string& email) const;
    [[nodiscard]] std::optional<UserRecord> getUserByRegistrationNumber(const std::string& regNo) const;
    void invalidateUserSessions(const core::UserId& userId);

    void reloadFromDatabase();

private:
    AuthService();
    void seedInitialUsers();
    void invalidateUserSessionsLocked(const core::UserId& userId);

    mutable std::mutex m_mutex;
    std::map<core::UserId, UserRecord> m_users;
    std::map<std::string, ActiveSession> m_activeSessions; // Token -> Session
};

} // namespace kms::server::services
