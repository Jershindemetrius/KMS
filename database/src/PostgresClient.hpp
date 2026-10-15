#pragma once

#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/sessions/ClassRecord.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/sessions/SessionState.hpp"
#include "core/logging/ILogger.hpp"
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <optional>

#ifdef KMS_POSTGRES_SUPPORT
#include <libpq-fe.h>
#endif

namespace kms::db {

struct PostgresConfig {
    std::string host{"127.0.0.1"};
    uint16_t port{5432};
    std::string dbName{"kms_db"};
    std::string user{"postgres"};
    std::string password{""};
    int connectTimeoutSeconds{5};
    std::string sslMode{"prefer"}; // "disable", "prefer", "require", "verify-ca", "verify-full"
    std::string sslRootCert{""};   // CA bundle path for verify-ca / verify-full (KMS_DB_SSLROOTCERT)
};

struct PgRow {
    std::vector<std::string> values;
    std::vector<std::string> columnNames;

    [[nodiscard]] std::string get(const std::string& colName, const std::string& defaultVal = "") const;
    [[nodiscard]] int64_t getInt64(const std::string& colName, int64_t defaultVal = 0) const;
    [[nodiscard]] bool getBool(const std::string& colName, bool defaultVal = false) const;
};

struct PgResultWrapper {
    bool ok{false};
    std::string error;
    int rowsAffected{0};
    std::vector<PgRow> rows;
};

class PostgresClient {
public:
    explicit PostgresClient(PostgresConfig config = PostgresConfig{});
    ~PostgresClient();

    [[nodiscard]] core::Result<void> connect();
    void disconnect();
    [[nodiscard]] bool isConnected() const noexcept;

    [[nodiscard]] core::Result<void> runMigrations();

    // Parameterized SQL execution
    [[nodiscard]] PgResultWrapper queryParams(const std::string& sql, const std::vector<std::string>& params = {});
    [[nodiscard]] core::Result<void> executeParams(const std::string& sql, const std::vector<std::string>& params = {});
    // Multi-statement migration scripts (split into single commands because
    // PQexecParams accepts exactly one statement per call).
    [[nodiscard]] core::Result<void> executeScript(const std::string& sql);

    // Transaction Management
    [[nodiscard]] core::Result<void> beginTransaction();
    [[nodiscard]] core::Result<void> commitTransaction();
    [[nodiscard]] core::Result<void> rollbackTransaction();

    // User Operations
    [[nodiscard]] core::Result<void> saveUser(const core::UserRecord& user);
    [[nodiscard]] core::Result<void> deleteUser(const core::UserId& userId);
    [[nodiscard]] std::vector<core::UserRecord> getAllUsers() const;
    [[nodiscard]] std::vector<core::UserRecord> getUsersByRole(core::UserRole role) const;
    [[nodiscard]] std::optional<core::UserRecord> getUserById(const core::UserId& userId, bool includeDeleted = false) const;
    [[nodiscard]] std::optional<core::UserRecord> getUserByEmail(const std::string& email, bool includeDeleted = false) const;
    [[nodiscard]] std::optional<core::UserRecord> getUserByUsername(const std::string& username, bool includeDeleted = false) const;
    [[nodiscard]] std::optional<core::UserRecord> getUserByRegistrationNumber(const std::string& regNo, bool includeDeleted = false) const;

    // Class Operations
    [[nodiscard]] core::Result<void> saveClass(const core::ClassRecord& classRec);
    [[nodiscard]] core::Result<void> deleteClass(const core::ClassId& classId);
    [[nodiscard]] std::vector<core::ClassRecord> getAllClasses(bool includeDeleted = false) const;
    [[nodiscard]] std::vector<core::ClassRecord> getClassesForFaculty(const std::string& facultyEmailOrId, bool includeDeleted = false) const;
    [[nodiscard]] std::optional<core::ClassRecord> getClassById(const core::ClassId& classId, bool includeDeleted = false) const;

    // Device Operations
    [[nodiscard]] core::Result<void> saveDevice(const core::DeviceInfo& device);
    [[nodiscard]] core::Result<void> deleteDevice(const core::DeviceId& deviceId);
    [[nodiscard]] std::vector<core::DeviceInfo> getAllDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getOnlineDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getPendingDevices() const;
    [[nodiscard]] std::optional<core::DeviceInfo> getDeviceById(const core::DeviceId& deviceId) const;
    [[nodiscard]] std::optional<core::DeviceInfo> getDeviceByUuid(const std::string& uuid) const;

    // Audit Operations
    [[nodiscard]] core::Result<void> saveAuditEvent(const core::AuditEvent& event);
    [[nodiscard]] std::vector<core::AuditEvent> getRecentAuditEvents(size_t limit = 100) const;
    [[nodiscard]] std::vector<core::AuditEvent> searchAuditEvents(const std::string& query) const;

    // Session Operations
    [[nodiscard]] core::Result<void> saveSession(const core::MonitoringSession& session);
    [[nodiscard]] std::vector<core::MonitoringSession> getAllSessions() const;
    [[nodiscard]] std::optional<core::MonitoringSession> getSessionById(const core::SessionId& sessionId) const;

    // Metadata & Version Tracking
    [[nodiscard]] uint64_t getDatabaseVersion() const;
    [[nodiscard]] core::Result<void> setDatabaseVersion(uint64_t version);

    // Migration from JSON
    struct MigrationStats {
        size_t usersMigrated{0};
        size_t classesMigrated{0};
        size_t devicesMigrated{0};
        size_t sessionsMigrated{0};
        size_t auditLogsMigrated{0};
        std::string backupPath;
    };
    [[nodiscard]] core::Result<MigrationStats> migrateFromJson(const std::string& jsonFilePath);
    [[nodiscard]] core::Result<void> exportToJson(const std::string& targetJsonPath) const;

    [[nodiscard]] const PostgresConfig& getConfig() const noexcept { return m_config; }

private:
    [[nodiscard]] std::string buildSanitizedConnInfo() const;

    PostgresConfig m_config;
    mutable std::mutex m_mutex;
#ifdef KMS_POSTGRES_SUPPORT
    PGconn* m_conn{nullptr};
#endif
    bool m_connected{false};
};

// Strict safety guards for database testing and cleanup
class TestDatabaseSafety {
public:
    // Positively identify if a database name is a designated test database under the strict
    // KMS Test Database Naming Policy:
    // 1. Must NOT be empty and must be between 3 and 63 characters (valid PostgreSQL identifier).
    // 2. Must NOT contain prohibited substrings anywhere (case-insensitive):
    //    "prod", "production", "live", "archive", "analytics", "customer", "client",
    //    "dev", "development", "stage", "staging", "corp", "internal", "kms_db", "postgres", "template".
    // 3. Must satisfy the strict designated naming convention:
    //    - Equals exact "kms_test"
    //    - OR starts with strict prefix "kms_test_" (e.g. "kms_test_db", "kms_test_ci", "kms_test_unit")
    //    - OR is explicitly listed in the operator allowlist (KMS_TEST_DB_ALLOWLIST).
    // Ordinary database names (e.g. "finance_test", "analytics_test") and misleading names
    // (e.g. "production_test_archive", "contest_analytics", "customer_data") are strictly rejected.
    [[nodiscard]] static bool isDesignatedTestDatabase(const std::string& dbName);

    // Validates whether destructive cleanup is allowed for the given configuration.
    // Fails closed if the database cannot be positively identified as a test database,
    // or if KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1 is missing.
    [[nodiscard]] static bool validateOrRefuseDestructiveCleanup(
        const PostgresConfig& config, std::string& outReason);
};

} // namespace kms::db
