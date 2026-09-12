#pragma once

#include "core/common/Types.hpp"
#include "core/common/Result.hpp"
#include "core/authentication/UserRecord.hpp"
#include "database/src/DatabaseManager.hpp"
#include <vector>
#include <optional>

namespace kms::db::repositories {

class UserRepository {
public:
    virtual ~UserRepository() = default;

    [[nodiscard]] virtual core::Result<void> saveUser(const core::UserRecord& user) = 0;
    [[nodiscard]] virtual std::optional<core::UserRecord> findById(const core::UserId& userId) = 0;
    [[nodiscard]] virtual std::optional<core::UserRecord> findByUsername(const std::string& username) = 0;
    [[nodiscard]] virtual std::optional<core::UserRecord> findByEmail(const std::string& email) = 0;
    [[nodiscard]] virtual std::vector<core::UserRecord> findAll() = 0;
    [[nodiscard]] virtual std::vector<core::UserRecord> findByRole(core::UserRole role) = 0;
    [[nodiscard]] virtual core::Result<void> deleteUser(const core::UserId& userId) = 0;
};

class DatabaseUserRepository : public UserRepository {
public:
    core::Result<void> saveUser(const core::UserRecord& user) override {
        return DatabaseManager::instance().saveUser(user);
    }

    std::optional<core::UserRecord> findById(const core::UserId& userId) override {
        return DatabaseManager::instance().getUserById(userId);
    }

    std::optional<core::UserRecord> findByUsername(const std::string& username) override {
        return DatabaseManager::instance().getUserByUsername(username);
    }

    std::optional<core::UserRecord> findByEmail(const std::string& email) override {
        return DatabaseManager::instance().getUserByEmail(email);
    }

    std::vector<core::UserRecord> findAll() override {
        return DatabaseManager::instance().getAllUsers();
    }

    std::vector<core::UserRecord> findByRole(core::UserRole role) override {
        return DatabaseManager::instance().getUsersByRole(role);
    }

    core::Result<void> deleteUser(const core::UserId& userId) override {
        return DatabaseManager::instance().deleteUser(userId);
    }
};

using InMemoryUserRepository = DatabaseUserRepository;

} // namespace kms::db::repositories
