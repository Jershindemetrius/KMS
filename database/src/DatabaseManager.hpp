#pragma once

#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/sessions/ClassRecord.hpp"
#include "core/sessions/SessionState.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/logging/ILogger.hpp"
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <optional>
#include <mutex>
#include <memory>

#include "PostgresClient.hpp"

namespace kms::db {

struct DatabaseConfig {
    std::string storageBackend{"postgres"}; // "postgres" or "json"
    std::string host{"127.0.0.1"};
    uint16_t port{5432};
    std::string dbName{"kms_db"};
    std::string user{"postgres"};
    std::string password{""};
    std::string filePath{"data/kms_database.json"};
    int connectTimeoutSeconds{5};
    std::string sslMode{"prefer"};
    std::string sslRootCert{""};
};

class DatabaseManager {
public:
    static DatabaseManager& instance();

    explicit DatabaseManager(DatabaseConfig config = DatabaseConfig{});
    ~DatabaseManager();

    [[nodiscard]] core::Result<void> initialize(const std::string& dbFilePath = "");
    [[nodiscard]] core::Result<void> connect();
    void disconnect();
    [[nodiscard]] bool isConnected() const noexcept;
    [[nodiscard]] core::Result<void> runMigrations();

    [[nodiscard]] std::string getStorageBackend() const;
    void setStorageBackend(const std::string& backend);
    [[nodiscard]] PostgresClient* getPostgresClient() const;
    [[nodiscard]] core::Result<PostgresClient::MigrationStats> migrateJsonToPostgres(const std::string& jsonPath = "");
    [[nodiscard]] core::Result<void> exportPostgresToJson(const std::string& targetJsonPath) const;

    void setDatabaseFilePath(const std::string& path);
    [[nodiscard]] const std::string& getDatabaseFilePath() const;
    void setDatabaseConfig(const DatabaseConfig& cfg) { m_config = cfg; }
    [[nodiscard]] const DatabaseConfig& getDatabaseConfig() const noexcept { return m_config; }

    [[nodiscard]] core::Result<void> loadFromDisk();
    [[nodiscard]] core::Result<void> saveToDisk();
    [[nodiscard]] core::Result<void> seedInitialDataIfEmpty();
    void clearAllData();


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

    // Audit Operations
    void saveAuditEvent(const core::AuditEvent& event);
    [[nodiscard]] std::vector<core::AuditEvent> getRecentAuditEvents(size_t limit = 100) const;
    [[nodiscard]] std::vector<core::AuditEvent> searchAuditEvents(const std::string& query) const;

    // Session Operations (BUG-09)
    [[nodiscard]] core::Result<void> saveSession(const core::MonitoringSession& session);
    [[nodiscard]] std::vector<core::MonitoringSession> getAllSessions() const;
    [[nodiscard]] std::optional<core::MonitoringSession> getSessionById(const core::SessionId& sessionId) const;

    // Database Version Tracking
    [[nodiscard]] uint64_t getDatabaseVersion() const noexcept;
    void incrementDatabaseVersion() noexcept;

    // Transactional Commit Path
    [[nodiscard]] core::Result<void> commitCandidateState(
        std::map<core::UserId, core::UserRecord> users,
        std::map<core::ClassId, core::ClassRecord> classes,
        std::map<core::DeviceId, core::DeviceInfo> devices,
        uint64_t candidateVersion
    );

    // Snapshot & Peer Synchronization
    [[nodiscard]] std::string createSyncSnapshot() const;
    [[nodiscard]] core::Result<void> applySyncSnapshot(const std::string& snapshotJson);

    // Snapshot Accessors
    [[nodiscard]] std::map<core::UserId, core::UserRecord> getUsersMap() const;
    [[nodiscard]] std::map<core::ClassId, core::ClassRecord> getClassesMap() const;
    [[nodiscard]] std::map<core::DeviceId, core::DeviceInfo> getDevicesMap() const;

    // Database Consistency Diagnostics (Requirement 53)
    struct IntegrityIssue {
        std::string severity; // "ERROR", "WARNING"
        std::string code;
        std::string entityId;
        std::string description;
    };

    struct IntegrityReport {
        bool isHealthy{true};
        size_t totalUsers{0};
        size_t totalClasses{0};
        size_t totalDevices{0};
        size_t totalSessions{0};
        size_t errorCount{0};
        size_t warningCount{0};
        std::vector<IntegrityIssue> issues;
    };

    [[nodiscard]] IntegrityReport checkDatabaseIntegrity(bool autoRepair = false);

private:
    [[nodiscard]] core::Result<void> loadFromDisk_locked();
    [[nodiscard]] core::Result<void> seedInitialDataIfEmpty_locked();
    [[nodiscard]] core::Result<void> saveToDisk_locked();
    [[nodiscard]] core::Result<void> commitCandidateState_locked(
        std::map<core::UserId, core::UserRecord> users,
        std::map<core::ClassId, core::ClassRecord> classes,
        std::map<core::DeviceId, core::DeviceInfo> devices,
        uint64_t candidateVersion
    );
    void rebuildUserIndices_locked();

    DatabaseConfig m_config;
    bool m_connected{false};
    bool m_initialized{false};
    uint64_t m_dbVersion{1};
    mutable std::mutex m_mutex;

    std::map<core::UserId, core::UserRecord> m_users;
    std::unordered_map<std::string, core::UserId> m_userByEmailIndex;
    std::unordered_map<std::string, core::UserId> m_userByUsernameIndex;
    std::unordered_map<std::string, core::UserId> m_userByRegNoIndex;
    std::map<core::ClassId, core::ClassRecord> m_classes;
    std::map<core::DeviceId, core::DeviceInfo> m_devices;
    std::vector<core::AuditEvent> m_auditEvents;
    std::map<core::SessionId, core::MonitoringSession> m_sessions;
    std::unique_ptr<PostgresClient> m_postgresClient;
};


} // namespace kms::db
