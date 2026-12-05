#define _CRT_SECURE_NO_WARNINGS
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"
#include "platform/interface/PlatformFactory.hpp"

#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <chrono>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace kms::db {

namespace fs = std::filesystem;

static std::string resolveSafeDatabasePath(const std::string& userSpecifiedPath) {
    // 1. If explicit non-default path provided, use it
    if (!userSpecifiedPath.empty() && userSpecifiedPath != "data/kms_database.json") {
        return userSpecifiedPath;
    }

    // 2. Delegate to centralized PathManager
    core::PathManager::instance().initializeEnvironment();
    return core::PathManager::instance().getDatabaseFilePath();
}

static core::UserRole stringToRole(const std::string& roleStr) {
    if (roleStr == "Admin") return core::UserRole::Admin;
    if (roleStr == "Faculty") return core::UserRole::Faculty;
    if (roleStr == "Student") return core::UserRole::Student;
    return core::UserRole::Unknown;
}

static core::DeviceStatus stringToDeviceStatus(const std::string& s) {
    if (s == "PendingApproval") return core::DeviceStatus::PendingApproval;
    if (s == "Approved") return core::DeviceStatus::Approved;
    if (s == "Online") return core::DeviceStatus::Online;
    if (s == "InSession") return core::DeviceStatus::InSession;
    if (s == "Offline") return core::DeviceStatus::Offline;
    if (s == "Disabled") return core::DeviceStatus::Disabled;
    return core::DeviceStatus::Unregistered;
}

static core::OperatingSystemType stringToOsType(const std::string& s) {
    if (s == "Windows") return core::OperatingSystemType::Windows;
    if (s == "macOS" || s == "MacOS") return core::OperatingSystemType::MacOS;
    if (s == "Linux") return core::OperatingSystemType::Linux;
    return core::OperatingSystemType::Unknown;
}
 
static core::Result<void> writeJsonToDiskSafely(const std::string& path, const std::string& jsonStr) {
    try {
        fs::path p(path);
        if (p.has_parent_path()) {
            fs::create_directories(p.parent_path());
        }
    } catch (const std::exception& e) {
        return core::Result<void>::err("Failed to create database directory: " + std::string(e.what()));
    }

    static std::atomic<uint64_t> s_writeSeq{0};
    uint64_t seq = ++s_writeSeq;
    std::string tempPath = path + "." + std::to_string(seq) + ".tmp";
    std::string bakPath = path + ".bak";
    std::error_code ec;

    // 1. Maintain .bak copy ONLY if primary file exists, is non-empty, and is valid JSON
    // Protects .bak against being overwritten by corrupt or truncated primary files
    if (fs::exists(path, ec) && fs::file_size(path, ec) > 0) {
        std::ifstream testF(path, std::ios::in | std::ios::binary);
        if (testF.is_open()) {
            std::string existingContent((std::istreambuf_iterator<char>(testF)), std::istreambuf_iterator<char>());
            testF.close();
            auto parsed = core::json::Value::parse(existingContent);
            if (parsed.isObject() && parsed.hasKey("users")) {
                std::string tempBak = bakPath + "." + std::to_string(seq) + ".tmp";
#ifdef _WIN32
                std::wstring tempBakW = fs::path(tempBak).wstring();
                std::wstring bakPathW = fs::path(bakPath).wstring();
                FILE* bfp = _wfopen(tempBakW.c_str(), L"wb");
                if (bfp) {
                    fwrite(existingContent.data(), 1, existingContent.size(), bfp);
                    fflush(bfp);
                    int bfd = _fileno(bfp);
                    if (bfd >= 0) _commit(bfd);
                    fclose(bfp);
                    if (!MoveFileExW(tempBakW.c_str(), bakPathW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        CopyFileW(tempBakW.c_str(), bakPathW.c_str(), FALSE);
                    }
                    fs::remove(tempBak, ec);
                }
#else
                FILE* bfp = fopen(tempBak.c_str(), "wb");
                if (bfp) {
                    fwrite(existingContent.data(), 1, existingContent.size(), bfp);
                    fflush(bfp);
                    int bfd = fileno(bfp);
                    if (bfd >= 0) fsync(bfd);
                    fclose(bfp);
                    ec.clear();
                    fs::rename(tempBak, bakPath, ec);
                    fs::remove(tempBak, ec);
                }
#endif
            }
        }
    }

    // 2. Write full payload to temporary file and fsync
    {
#ifdef _WIN32
        std::wstring tempW = fs::path(tempPath).wstring();
        FILE* fp = _wfopen(tempW.c_str(), L"wb");
        if (!fp) {
            return core::Result<void>::err("Failed to open temp database file for writing: " + tempPath);
        }
        size_t written = fwrite(jsonStr.data(), 1, jsonStr.size(), fp);
        fflush(fp);
        int fd = _fileno(fp);
        if (fd >= 0) {
            _commit(fd);
        }
        fclose(fp);
        if (written != jsonStr.size()) {
            fs::remove(tempPath, ec);
            return core::Result<void>::err("Incomplete write to temp database file: " + tempPath);
        }
#else
        FILE* fp = fopen(tempPath.c_str(), "wb");
        if (!fp) {
            return core::Result<void>::err("Failed to open temp database file for writing: " + tempPath);
        }
        size_t written = fwrite(jsonStr.data(), 1, jsonStr.size(), fp);
        fflush(fp);
        int fd = fileno(fp);
        if (fd >= 0) {
            fsync(fd);
        }
        fclose(fp);
        if (written != jsonStr.size()) {
            fs::remove(tempPath, ec);
            return core::Result<void>::err("Incomplete write to temp database file: " + tempPath);
        }
#endif
    }

    // 3. Atomically replace primary file using MoveFileExW / ReplaceFileW / CopyFileW with retry
    bool committed = false;
    for (int attempt = 0; attempt < 25; ++attempt) {
#ifdef _WIN32
        std::wstring tempW = fs::path(tempPath).wstring();
        std::wstring pathW = fs::path(path).wstring();
        if (MoveFileExW(tempW.c_str(), pathW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            committed = true;
            break;
        }
        if (ReplaceFileW(pathW.c_str(), tempW.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            committed = true;
            break;
        }
        if (CopyFileW(tempW.c_str(), pathW.c_str(), FALSE)) {
            committed = true;
            break;
        }
#else
        ec.clear();
        fs::rename(tempPath, path, ec);
        if (!ec) {
            committed = true;
            break;
        }
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(10 + attempt * 5));
    }

    // Clean up temporary file
    fs::remove(tempPath, ec);

    if (!committed) {
        return core::Result<void>::err("Failed to commit database file atomically to: " + path);
    }

    return core::Result<void>::ok();
}

DatabaseManager& DatabaseManager::instance() {
    static DatabaseManager s_instance;
    return s_instance;
}

DatabaseManager::DatabaseManager(DatabaseConfig config)
    : m_config(std::move(config)) {
}

DatabaseManager::~DatabaseManager() {
    disconnect();
}

core::Result<void> DatabaseManager::initialize(const std::string& dbFilePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (core::PathManager::instance().isViewerMode()) {
        KMS_LOG_INFO("KMS Database Engine operating in VIEWER mode (skipping local persistence, querying Primary server via API).");
        m_initialized = true;
        m_connected = true;
        return core::Result<void>::ok();
    }

    if (!dbFilePath.empty()) {
        if (m_config.filePath != dbFilePath) {
            m_config.filePath = dbFilePath;
            m_initialized = false;
        }
    } else if (m_config.filePath == "data/kms_database.json" || m_config.filePath.empty()) {
        m_config.filePath = resolveSafeDatabasePath("");
    }

    // Explicit environment variable overrides (only apply if storageBackend was not explicitly configured)
    if (m_config.storageBackend.empty()) {
        const char* envBackend = std::getenv("KMS_STORAGE_BACKEND");
        if (envBackend && std::strlen(envBackend) > 0) {
            m_config.storageBackend = envBackend;
        } else if (!dbFilePath.empty() && (dbFilePath.ends_with(".json") || dbFilePath.find(".json") != std::string::npos)) {
            m_config.storageBackend = "json";
        } else {
            m_config.storageBackend = "postgres";
        }
    }

    if (const char* envHost = std::getenv("KMS_DB_HOST")) m_config.host = envHost;
    if (const char* envPort = std::getenv("KMS_DB_PORT")) { try { m_config.port = static_cast<uint16_t>(std::stoi(envPort)); } catch(...) {} }
    if (const char* envName = std::getenv("KMS_DB_NAME")) m_config.dbName = envName;
    if (const char* envUser = std::getenv("KMS_DB_USER")) m_config.user = envUser;
    if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) m_config.password = envPass;
    if (const char* envSsl = std::getenv("KMS_DB_SSLMODE")) m_config.sslMode = envSsl;
    if (const char* envCa = std::getenv("KMS_DB_SSLROOTCERT")) m_config.sslRootCert = envCa;

    // Retrieve database password from Windows DPAPI secret store if empty
    if (m_config.password.empty()) {
        try {
            auto credStore = platform::PlatformFactory::createCredentialStore();
            if (credStore) {
                auto dbSec = credStore->retrieveSecret("kms_db_password");
                if (!dbSec.isOk() || dbSec.value().empty()) {
                    dbSec = credStore->retrieveSecret("kms_postgres_password");
                }
                if (dbSec.isOk() && !dbSec.value().empty()) {
                    m_config.password = dbSec.value();
                    KMS_LOG_INFO("DatabaseManager: Retrieved database password from protected secret store.");
                }
            }
        } catch (...) {}
    }

    if (m_initialized) {
        return core::Result<void>::ok();
    }

    // 1. PostgreSQL Authoritative Storage Backend
    if (m_config.storageBackend == "postgres") {
        PostgresConfig pgCfg;
        pgCfg.host = m_config.host;
        pgCfg.port = m_config.port;
        pgCfg.dbName = m_config.dbName;
        pgCfg.user = m_config.user;
        pgCfg.password = m_config.password;
        pgCfg.connectTimeoutSeconds = m_config.connectTimeoutSeconds;
        pgCfg.sslMode = m_config.sslMode;
        pgCfg.sslRootCert = m_config.sslRootCert;

        m_postgresClient = std::make_unique<PostgresClient>(pgCfg);
        auto connRes = m_postgresClient->connect();
        if (!connRes.isOk()) {
            KMS_LOG_ERROR("FATAL: PostgreSQL storage mode required but connection failed: " + connRes.error());
            m_initialized = false;
            m_connected = false;
            return connRes;
        }

        auto migRes = m_postgresClient->runMigrations();
        if (!migRes.isOk()) {
            KMS_LOG_ERROR("FATAL: PostgreSQL schema migrations failed: " + migRes.error());
            m_initialized = false;
            m_connected = false;
            return migRes;
        }

        // Cache initial records from PostgreSQL into memory
        auto pgUsers = m_postgresClient->getAllUsers();
        m_users.clear();
        for (const auto& u : pgUsers) {
            m_users[u.userId] = u;
        }
        rebuildUserIndices_locked();

        auto pgClasses = m_postgresClient->getAllClasses(true);
        m_classes.clear();
        for (const auto& c : pgClasses) {
            m_classes[c.classId] = c;
        }

        auto pgDevices = m_postgresClient->getAllDevices();
        m_devices.clear();
        for (const auto& d : pgDevices) {
            m_devices[d.deviceId] = d;
        }

        auto pgSessions = m_postgresClient->getAllSessions();
        m_sessions.clear();
        for (const auto& s : pgSessions) {
            m_sessions[s.sessionId] = s;
        }

        m_dbVersion = m_postgresClient->getDatabaseVersion();

        if (m_users.empty()) {
            const char* envAdminPass = std::getenv("KMS_ADMIN_INITIAL_PASSWORD");
            if (envAdminPass && std::strlen(envAdminPass) > 0) {
                core::UserRecord admin;
                admin.userId = "admin-001";
                admin.username = "admin@karunya.edu";
                admin.email = "admin@karunya.edu";
                admin.passwordHash = core::security::CryptoUtils::hashPassword(envAdminPass);
                admin.fullName = "System Administrator";
                admin.role = core::UserRole::Admin;
                admin.isActive = true;
                admin.department = "IT Infrastructure & Security";
                admin.mustChangePassword = true;
                (void)m_postgresClient->saveUser(admin);
                m_users[admin.userId] = admin;
                rebuildUserIndices_locked();
                KMS_LOG_INFO("Database seeded initial administrator in PostgreSQL from KMS_ADMIN_INITIAL_PASSWORD");
            }
        }

        m_initialized = true;
        m_connected = true;
        KMS_LOG_INFO("KMS Storage Mode: POSTGRESQL (Authoritative Persistence Engine Active: " + m_config.host + ":" + std::to_string(m_config.port) + "/" + m_config.dbName + ")");
        return core::Result<void>::ok();
    }

    // 2. Transactional JSON Persistent Storage Engine
    auto loadRes = loadFromDisk_locked();
    if (!loadRes.isOk()) {
        std::error_code ec;
        if (loadRes.error().find("Corrupted database") != std::string::npos ||
            loadRes.error().find("DATABASE_CORRUPTION") != std::string::npos) {
            KMS_LOG_ERROR("Database file exists but could not be loaded or recovered: " + loadRes.error());
            return loadRes;
        }

        if (!fs::exists(m_config.filePath, ec)) {
            KMS_LOG_INFO("Database file does not exist (" + loadRes.error() + "). Creating fresh database file.");
            (void)seedInitialDataIfEmpty_locked();
            (void)saveToDisk_locked();
        } else {
            KMS_LOG_ERROR("Database file exists but could not be loaded or recovered: " + loadRes.error());
            return loadRes;
        }
    } else if (m_users.empty()) {
        (void)seedInitialDataIfEmpty_locked();
        (void)saveToDisk_locked();
    }

    m_initialized = true;
    m_connected = true;
    KMS_LOG_INFO("KMS Storage Mode: JSON_FILE (Development Fallback: " + m_config.filePath + " Users: " + std::to_string(m_users.size()) + ", Classes: " + std::to_string(m_classes.size()) + ", Devices: " + std::to_string(m_devices.size()) + ")");
    return core::Result<void>::ok();
}

core::Result<void> DatabaseManager::connect() {
    return initialize();
}

void DatabaseManager::disconnect() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_connected) {
        if (m_config.storageBackend == "postgres" && m_postgresClient) {
            m_postgresClient->disconnect();
            KMS_LOG_INFO("KMS PostgreSQL database disconnected.");
        } else {
            (void)saveToDisk_locked();
            KMS_LOG_INFO("KMS Database Engine disconnected and flushed to disk.");
        }
        m_connected = false;
    }
    m_initialized = false;
}

bool DatabaseManager::isConnected() const noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_config.storageBackend == "postgres") {
        return m_connected && m_postgresClient && m_postgresClient->isConnected();
    }
    return m_connected;
}

core::Result<void> DatabaseManager::runMigrations() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_config.storageBackend == "postgres" && m_postgresClient) {
        return m_postgresClient->runMigrations();
    }
    KMS_LOG_INFO("Executing database migrations: v1.0.0 JSON persistent storage ready.");
    return core::Result<void>::ok();
}

std::string DatabaseManager::getStorageBackend() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_config.storageBackend;
}

void DatabaseManager::setStorageBackend(const std::string& backend) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_config.storageBackend != backend) {
        m_config.storageBackend = backend;
        m_initialized = false;
        m_connected = false;
    }
}

PostgresClient* DatabaseManager::getPostgresClient() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_postgresClient.get();
}

core::Result<PostgresClient::MigrationStats> DatabaseManager::migrateJsonToPostgres(const std::string& jsonPath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_postgresClient || !m_postgresClient->isConnected()) {
        PostgresConfig pgCfg;
        pgCfg.host = m_config.host;
        pgCfg.port = m_config.port;
        pgCfg.dbName = m_config.dbName;
        pgCfg.user = m_config.user;
        pgCfg.password = m_config.password;
        pgCfg.connectTimeoutSeconds = m_config.connectTimeoutSeconds;
        pgCfg.sslMode = m_config.sslMode;
        pgCfg.sslRootCert = m_config.sslRootCert;
        m_postgresClient = std::make_unique<PostgresClient>(pgCfg);
        auto cRes = m_postgresClient->connect();
        if (!cRes.isOk()) {
            return core::Result<PostgresClient::MigrationStats>::err("PostgreSQL connection failed before migration: " + cRes.error());
        }
    }
    std::string path = jsonPath.empty() ? m_config.filePath : jsonPath;
    auto res = m_postgresClient->migrateFromJson(path);
    if (res.isOk()) {
        auto pgUsers = m_postgresClient->getAllUsers();
        m_users.clear();
        for (const auto& u : pgUsers) m_users[u.userId] = u;
        rebuildUserIndices_locked();
        auto pgClasses = m_postgresClient->getAllClasses(true);
        m_classes.clear();
        for (const auto& c : pgClasses) m_classes[c.classId] = c;
        auto pgDevices = m_postgresClient->getAllDevices();
        m_devices.clear();
        for (const auto& d : pgDevices) m_devices[d.deviceId] = d;
        m_dbVersion = m_postgresClient->getDatabaseVersion();
    }
    return res;
}

core::Result<void> DatabaseManager::exportPostgresToJson(const std::string& targetJsonPath) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_postgresClient || !m_postgresClient->isConnected()) {
        return core::Result<void>::err("PostgreSQL client is not connected");
    }
    std::string path = targetJsonPath.empty() ? m_config.filePath : targetJsonPath;
    return m_postgresClient->exportToJson(path);
}


void DatabaseManager::setDatabaseFilePath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_config.filePath = path;
}

const std::string& DatabaseManager::getDatabaseFilePath() const {
    return m_config.filePath;
}

void DatabaseManager::clearAllData() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_users.clear();
    m_userByEmailIndex.clear();
    m_userByUsernameIndex.clear();
    m_userByRegNoIndex.clear();
    m_classes.clear();
    m_devices.clear();
    m_auditEvents.clear();
    m_sessions.clear();
    rebuildUserIndices_locked();
    (void)saveToDisk_locked();
}

core::Result<void> DatabaseManager::seedInitialDataIfEmpty() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return seedInitialDataIfEmpty_locked();
}

core::Result<void> DatabaseManager::seedInitialDataIfEmpty_locked() {
    if (m_users.empty()) {
        const char* envAdminPass = std::getenv("KMS_ADMIN_INITIAL_PASSWORD");
        if (envAdminPass && std::strlen(envAdminPass) > 0) {
            core::UserRecord admin;
            admin.userId = "admin-001";
            admin.username = "admin@karunya.edu";
            admin.email = "admin@karunya.edu";
            admin.passwordHash = core::security::CryptoUtils::hashPassword(envAdminPass);
            admin.fullName = "System Administrator";
            admin.role = core::UserRole::Admin;
            admin.isActive = true;
            admin.department = "IT Infrastructure & Security";
            admin.mustChangePassword = true;
            m_users[admin.userId] = admin;
            (void)saveToDisk_locked();
            KMS_LOG_INFO("Database seeded initial administrator from KMS_ADMIN_INITIAL_PASSWORD");
        } else {
            KMS_LOG_INFO("Fresh database: No default admin seeded. First-run administrator setup required via /api/v1/auth/setup-admin.");
        }
    }
    return core::Result<void>::ok();
}

core::Result<void> DatabaseManager::loadFromDisk() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return loadFromDisk_locked();
}

core::Result<void> DatabaseManager::loadFromDisk_locked() {
    std::string path = m_config.filePath;
    std::error_code ec;
    if (!fs::exists(path)) {
        std::string bakPath = path + ".bak";
        if (fs::exists(bakPath)) {
            KMS_LOG_WARN("Primary database file missing, recovering from backup: " + bakPath);
            std::ifstream bakIn(bakPath, std::ios::in | std::ios::binary);
            if (bakIn.is_open()) {
                std::string bakData((std::istreambuf_iterator<char>(bakIn)), std::istreambuf_iterator<char>());
                bakIn.close();
                (void)writeJsonToDiskSafely(path, bakData);
            }
        }
    }
    if (!fs::exists(path)) {
        return core::Result<void>::err("Database file does not exist: " + path);
    }

    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return core::Result<void>::err("Unable to open database file: " + path);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    file.close();
    std::string content = buffer.str();

    core::json::Value root = content.empty() ? core::json::Value(nullptr) : core::json::Value::parse(content);

    // If primary file is empty or corrupted, attempt recovery from .bak
    if (!root.isObject()) {
        std::string bakPath = path + ".bak";
        bool recovered = false;
        if (fs::exists(bakPath)) {
            std::ifstream bakFile(bakPath, std::ios::in | std::ios::binary);
            if (bakFile.is_open()) {
                std::stringstream bakBuf;
                bakBuf << bakFile.rdbuf();
                std::string bakContent = bakBuf.str();
                if (!bakContent.empty()) {
                    auto bakRoot = core::json::Value::parse(bakContent);
                    if (bakRoot.isObject()) {
                        KMS_LOG_WARN("Primary database file is corrupt! Successfully recovered from backup: " + bakPath);
                        auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                        std::string corruptPath = path + ".corrupt." + std::to_string(nowMs);
                        fs::rename(path, corruptPath, ec);
                        (void)writeJsonToDiskSafely(path, bakContent);
                        root = std::move(bakRoot);
                        recovered = true;
                    }
                }
            }
        }

        if (!recovered) {
            auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            std::string corruptPath = path + ".corrupt." + std::to_string(nowMs);
            fs::rename(path, corruptPath, ec);
            return core::Result<void>::err("Corrupted database format: root is not an object. Quarantined to " + corruptPath);
        }
    }

    // Load database metadata and version (BUG FIX: m_dbVersion persistence)
    if (root.hasKey("metadata") && root["metadata"].isObject()) {
        const auto& meta = root["metadata"];
        if (meta.hasKey("dbVersion")) {
            m_dbVersion = static_cast<uint64_t>(meta["dbVersion"].asInt64(static_cast<int64_t>(m_dbVersion)));
        }
    }
    if (root.hasKey("dbVersion")) {
        m_dbVersion = static_cast<uint64_t>(root["dbVersion"].asInt64(static_cast<int64_t>(m_dbVersion)));
    }

    m_users.clear();
    m_classes.clear();
    m_devices.clear();
    m_auditEvents.clear();
    m_sessions.clear();

    // 1. Parse Users
    if (root.hasKey("users") && root["users"].isArray()) {
        for (const auto& uVal : root["users"].asArray()) {
            if (!uVal.isObject()) continue;
            core::UserRecord u;
            u.userId = uVal["userId"].asString();
            u.username = uVal["username"].asString();
            u.passwordHash = uVal["passwordHash"].asString();
            u.fullName = uVal["fullName"].asString();
            u.email = uVal["email"].asString();
            u.role = stringToRole(uVal["role"].asString());
            u.isActive = uVal["isActive"].asBool(true);
            u.registrationNumber = uVal["registrationNumber"].asString();
            u.employeeId = uVal["employeeId"].asString();
            u.department = uVal["department"].asString();
            u.macAddress = uVal["macAddress"].asString();
            u.ipOrHostname = uVal["ipOrHostname"].asString();
            u.courseCoordinator = uVal["courseCoordinator"].asString();
            u.assignedClassId = uVal["assignedClassId"].asString();
            u.assignedClassName = uVal["assignedClassName"].asString();
            u.assignedDeviceId = uVal["assignedDeviceId"].asStringOr("");
            u.dobPassword.clear();
            u.mustChangePassword = uVal["mustChangePassword"].asBool(false);
            u.revision = static_cast<uint64_t>(uVal["revision"].asInt64(1));
            u.updatedAtMs = uVal["updatedAtMs"].asInt64(0);
            u.deleted = uVal["deleted"].asBool(false);
            if (!u.userId.empty()) {
                m_users[u.userId] = u;
            }
        }
    }

    // 2. Parse Classes
    if (root.hasKey("classes") && root["classes"].isArray()) {
        for (const auto& cVal : root["classes"].asArray()) {
            if (!cVal.isObject()) continue;
            core::ClassRecord c;
            c.classId = cVal["classId"].asString();
            c.courseCode = cVal["courseCode"].asString();
            c.courseName = cVal["courseName"].asString();
            c.section = cVal["section"].asStringOr("Section A");
            c.academicYear = cVal["academicYear"].asStringOr("2026-2027");
            c.semester = cVal["semester"].asInt(6);
            c.assignedFacultyId = cVal["assignedFacultyId"].asString();
            c.assignedFacultyEmail = cVal["assignedFacultyEmail"].asString();
            c.assignedFacultyName = cVal["assignedFacultyName"].asString();
            c.labRoom = cVal["labRoom"].asStringOr("Room 305 (Main Lab)");
            c.scheduleTiming = cVal["scheduleTiming"].asStringOr("08:30 AM - 11:00 AM");
            c.revision = static_cast<uint64_t>(cVal["revision"].asInt64(1));
            c.updatedAtMs = cVal["updatedAtMs"].asInt64(0);
            c.deleted = cVal["deleted"].asBool(false);

            if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                for (const auto& sVal : cVal["enrolledStudentIds"].asArray()) {
                    if (sVal.isString()) {
                        c.enrolledStudentIds.push_back(sVal.asString());
                    }
                }
            }
            if (!c.classId.empty()) {
                m_classes[c.classId] = c;
            }
        }
    }

    // 3. Parse Devices
    if (root.hasKey("devices") && root["devices"].isArray()) {
        for (const auto& dVal : root["devices"].asArray()) {
            if (!dVal.isObject()) continue;
            core::DeviceInfo d;
            d.deviceId = dVal["deviceId"].asString();
            d.deviceUuid = dVal["deviceUuid"].asStringOr(d.deviceId);
            d.hostname = dVal["hostname"].asString();
            d.currentIpAddress = dVal["currentIpAddress"].asString();
            d.osType = stringToOsType(dVal["osType"].asString());
            d.platform = dVal["platform"].asStringOr(std::string(core::osTypeToString(d.osType)));
            d.osVersion = dVal["osVersion"].asString();
            d.cpuArchitecture = dVal["cpuArchitecture"].asString();
            d.agentVersion = dVal["agentVersion"].asString();
            d.status = stringToDeviceStatus(dVal["status"].asString());
            d.assignedLab = dVal["assignedLab"].asStringOr("");
            d.assignedSeat = dVal["assignedSeat"].asStringOr("");
            d.assignedUserId = dVal["assignedUserId"].asStringOr(dVal["currentUserId"].asStringOr(""));
            d.currentUserId = d.assignedUserId;
            d.assignedUserRole = dVal["assignedUserRole"].asStringOr("");
            d.authToken = dVal["authToken"].asStringOr("");
            d.provisioningSecret = dVal["provisioningSecret"].asStringOr("");
            d.registeredAtMs = dVal["registeredAtMs"].asInt64(0);
            d.lastSeenAtMs = dVal["lastSeenAtMs"].asInt64(0);
            d.revision = static_cast<uint64_t>(dVal["revision"].asInt64(1));
            d.updatedAtMs = dVal["updatedAtMs"].asInt64(0);
            d.deleted = dVal["deleted"].asBool(false);

            if (dVal.hasKey("lastSeenEpochMs")) {
                int64_t ms = dVal["lastSeenEpochMs"].asInt64(0);
                if (ms > 0) {
                    d.lastSeen = std::chrono::system_clock::time_point(std::chrono::milliseconds(ms));
                    d.lastSeenAtMs = ms;
                }
            }

            if (dVal.hasKey("capabilities") && dVal["capabilities"].isObject()) {
                const auto& c = dVal["capabilities"];
                d.capabilities.canCaptureScreen = c["canCaptureScreen"].asBool(false);
                d.capabilities.canInjectKeyboard = c["canInjectKeyboard"].asBool(false);
                d.capabilities.canInjectMouse = c["canInjectMouse"].asBool(false);
                d.capabilities.canRestrictAppSwitching = c["canRestrictAppSwitching"].asBool(false);
                d.capabilities.canBlockClipboard = c["canBlockClipboard"].asBool(false);
                d.capabilities.canLockScreen = c["canLockScreen"].asBool(false);
                d.capabilities.canEnumerateProcesses = c["canEnumerateProcesses"].asBool(false);
                d.capabilities.canTerminateProcess = c["canTerminateProcess"].asBool(false);
                d.capabilities.hasAdminPrivileges = c["hasAdminPrivileges"].asBool(false);
            }

            if (dVal.hasKey("macAddresses") && dVal["macAddresses"].isArray()) {
                for (const auto& mVal : dVal["macAddresses"].asArray()) {
                    if (mVal.isString()) {
                        d.macAddresses.push_back(mVal.asString());
                    }
                }
            }
            d.macAddress = dVal["macAddress"].asStringOr("");
            if (d.macAddress.empty() && !d.macAddresses.empty()) {
                d.macAddress = d.macAddresses.front();
            }
            if (!d.deviceId.empty()) {
                m_devices[d.deviceId] = d;
            }
        }
    }

    // 4. Parse Audit Events
    if (root.hasKey("auditEvents") && root["auditEvents"].isArray()) {
        for (const auto& aVal : root["auditEvents"].asArray()) {
            if (!aVal.isObject()) continue;
            core::AuditEvent a;
            a.eventId = aVal["eventId"].asString();
            a.actorId = aVal["actorId"].asString();
            a.actorRole = stringToRole(aVal["actorRole"].asString());
            a.action = aVal["action"].asString();
            a.outcome = aVal["outcome"].asString();
            a.detailsJson = aVal["detailsJson"].asStringOr("{}");
            a.targetDeviceId = aVal["targetDeviceId"].asString();
            a.ipAddress = aVal["ipAddress"].asStringOr("127.0.0.1");
            int64_t epochMs = aVal["timestampMs"].asInt64(0);
            if (epochMs > 0) {
                a.timestamp = std::chrono::system_clock::time_point(std::chrono::milliseconds(epochMs));
            } else {
                a.timestamp = std::chrono::system_clock::now();
            }
            if (!a.eventId.empty()) {
                m_auditEvents.push_back(a);
            }
        }
    }

    // 4b. Replay any uncommitted journal entries from append-only audit log
    std::string auditLogPath = path + ".audit.log";
    if (fs::exists(auditLogPath)) {
        std::ifstream auditFile(auditLogPath);
        std::string line;
        while (std::getline(auditFile, line)) {
            if (line.empty()) continue;
            auto aVal = core::json::Value::parse(line);
            if (!aVal.isObject()) continue;
            std::string eid = aVal["eventId"].asString();
            if (eid.empty()) continue;
            bool exists = false;
            for (const auto& existing : m_auditEvents) {
                if (existing.eventId == eid) {
                    exists = true;
                    break;
                }
            }
            if (exists) continue;

            core::AuditEvent a;
            a.eventId = eid;
            a.actorId = aVal["actorId"].asString();
            a.actorRole = stringToRole(aVal["actorRole"].asString());
            a.action = aVal["action"].asString();
            a.outcome = aVal["outcome"].asString();
            a.detailsJson = aVal["detailsJson"].asStringOr("{}");
            a.targetDeviceId = aVal["targetDeviceId"].asString();
            a.ipAddress = aVal["ipAddress"].asStringOr("127.0.0.1");
            int64_t epochMs = aVal["timestampMs"].asInt64(0);
            if (epochMs > 0) {
                a.timestamp = std::chrono::system_clock::time_point(std::chrono::milliseconds(epochMs));
            } else {
                a.timestamp = std::chrono::system_clock::now();
            }
            m_auditEvents.push_back(a);
        }
    }

    // 5. Parse Sessions (BUG-09)
    if (root.hasKey("sessions") && root["sessions"].isArray()) {
        for (const auto& sVal : root["sessions"].asArray()) {
            if (!sVal.isObject()) continue;
            core::MonitoringSession s;
            s.sessionId = sVal["sessionId"].asString();
            s.sessionTitle = sVal["sessionTitle"].asString();
            s.classId = sVal["classId"].asString();
            s.facultyId = sVal["facultyId"].asString();
            s.status = static_cast<core::SessionStatus>(sVal["status"].asInt(static_cast<int>(core::SessionStatus::Active)));

            int64_t startMs = sVal["startTimeMs"].asInt64(0);
            if (startMs > 0) {
                s.startTime = std::chrono::system_clock::time_point(std::chrono::milliseconds(startMs));
            }
            int64_t endMs = sVal["endTimeMs"].asInt64(0);
            if (endMs > 0) {
                s.endTime = std::chrono::system_clock::time_point(std::chrono::milliseconds(endMs));
            }

            if (sVal.hasKey("participants") && sVal["participants"].isArray()) {
                for (const auto& pVal : sVal["participants"].asArray()) {
                    if (!pVal.isObject()) continue;
                    core::SessionParticipant p;
                    p.studentId = pVal["studentId"].asString();
                    p.deviceId = pVal["deviceId"].asString();
                    p.ipAddress = pVal["ipAddress"].asString();
                    p.isConnected = pVal["isConnected"].asBool(false);
                    p.isScreenSharing = pVal["isScreenSharing"].asBool(false);
                    int64_t joinMs = pVal["joinedAtMs"].asInt64(0);
                    if (joinMs > 0) {
                        p.joinedAt = std::chrono::system_clock::time_point(std::chrono::milliseconds(joinMs));
                    }
                    s.participants.push_back(p);
                }
            }

            if (!s.sessionId.empty()) {
                m_sessions[s.sessionId] = s;
            }
        }
    }

    rebuildUserIndices_locked();
    KMS_LOG_INFO("Successfully loaded database from: " + path);
    return core::Result<void>::ok();
}

void DatabaseManager::rebuildUserIndices_locked() {
    m_userByEmailIndex.clear();
    m_userByUsernameIndex.clear();
    m_userByRegNoIndex.clear();
    for (const auto& [id, u] : m_users) {
        if (!u.deleted) {
            if (!u.email.empty()) {
                std::string lowerEmail = u.email;
                std::transform(lowerEmail.begin(), lowerEmail.end(), lowerEmail.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                m_userByEmailIndex[lowerEmail] = id;
            }
            if (!u.username.empty()) {
                std::string lowerUser = u.username;
                std::transform(lowerUser.begin(), lowerUser.end(), lowerUser.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                m_userByUsernameIndex[lowerUser] = id;
            }
            if (!u.registrationNumber.empty()) {
                std::string lowerReg = u.registrationNumber;
                std::transform(lowerReg.begin(), lowerReg.end(), lowerReg.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                m_userByRegNoIndex[lowerReg] = id;
            }
        }
    }
}

core::Result<void> DatabaseManager::commitCandidateState_locked(
    std::map<core::UserId, core::UserRecord> users,
    std::map<core::ClassId, core::ClassRecord> classes,
    std::map<core::DeviceId, core::DeviceInfo> devices,
    uint64_t candidateVersion) {

    if (m_config.storageBackend == "postgres" && m_postgresClient) {
        auto txRes = m_postgresClient->beginTransaction();
        if (!txRes.isOk()) return txRes;

        for (const auto& [_, u] : users) {
            auto sRes = m_postgresClient->saveUser(u);
            if (!sRes.isOk()) {
                (void)m_postgresClient->rollbackTransaction();
                return sRes;
            }
        }
        for (const auto& [_, c] : classes) {
            auto sRes = m_postgresClient->saveClass(c);
            if (!sRes.isOk()) {
                (void)m_postgresClient->rollbackTransaction();
                return sRes;
            }
        }
        for (const auto& [_, d] : devices) {
            auto sRes = m_postgresClient->saveDevice(d);
            if (!sRes.isOk()) {
                (void)m_postgresClient->rollbackTransaction();
                return sRes;
            }
        }
        auto verRes = m_postgresClient->setDatabaseVersion(candidateVersion);
        if (!verRes.isOk()) {
            (void)m_postgresClient->rollbackTransaction();
            return verRes;
        }

        auto commitRes = m_postgresClient->commitTransaction();
        if (!commitRes.isOk()) {
            (void)m_postgresClient->rollbackTransaction();
            return commitRes;
        }

        m_users = std::move(users);
        m_classes = std::move(classes);
        m_devices = std::move(devices);
        m_dbVersion = candidateVersion;
        rebuildUserIndices_locked();
        return core::Result<void>::ok();
    }

    std::string path = m_config.filePath;

    core::json::Value root(core::json::Object{});


    // Metadata
    core::json::Value meta(core::json::Object{});
    meta["version"] = "1.0.0";
    meta["dbVersion"] = static_cast<int64_t>(candidateVersion);
    meta["format"] = "kms-database";
    meta["lastUpdated"] = core::DateTime::nowIso8601();
    root["metadata"] = meta;

    // 1. Users Array
    core::json::Value usersArr(core::json::Array{});
    for (const auto& [_, u] : users) {
        core::json::Value uObj(core::json::Object{});
        uObj["userId"] = u.userId;
        uObj["username"] = u.username;
        uObj["passwordHash"] = u.passwordHash;
        uObj["fullName"] = u.fullName;
        uObj["email"] = u.email;
        uObj["role"] = std::string(core::roleToString(u.role));
        uObj["isActive"] = u.isActive;
        uObj["registrationNumber"] = u.registrationNumber;
        uObj["employeeId"] = u.employeeId;
        uObj["department"] = u.department;
        uObj["macAddress"] = u.macAddress;
        uObj["ipOrHostname"] = u.ipOrHostname;
        uObj["courseCoordinator"] = u.courseCoordinator;
        uObj["assignedClassId"] = u.assignedClassId;
        uObj["assignedClassName"] = u.assignedClassName;
        uObj["assignedDeviceId"] = u.assignedDeviceId;
        uObj["mustChangePassword"] = u.mustChangePassword;
        uObj["revision"] = static_cast<int64_t>(u.revision);
        uObj["updatedAtMs"] = u.updatedAtMs;
        uObj["deleted"] = u.deleted;
        usersArr.push_back(uObj);
    }
    root["users"] = usersArr;

    // 2. Classes Array
    core::json::Value classesArr(core::json::Array{});
    for (const auto& [_, c] : classes) {
        core::json::Value cObj(core::json::Object{});
        cObj["classId"] = c.classId;
        cObj["courseCode"] = c.courseCode;
        cObj["courseName"] = c.courseName;
        cObj["section"] = c.section;
        cObj["academicYear"] = c.academicYear;
        cObj["semester"] = c.semester;
        cObj["assignedFacultyId"] = c.assignedFacultyId;
        cObj["assignedFacultyEmail"] = c.assignedFacultyEmail;
        cObj["assignedFacultyName"] = c.assignedFacultyName;
        cObj["labRoom"] = c.labRoom;
        cObj["scheduleTiming"] = c.scheduleTiming;
        cObj["revision"] = static_cast<int64_t>(c.revision);
        cObj["updatedAtMs"] = c.updatedAtMs;
        cObj["deleted"] = c.deleted;

        core::json::Value stArr(core::json::Array{});
        for (const auto& s : c.enrolledStudentIds) {
            stArr.push_back(core::json::Value(s));
        }
        cObj["enrolledStudentIds"] = stArr;
        classesArr.push_back(cObj);
    }
    root["classes"] = classesArr;


    // 3. Devices Array
    core::json::Value devArr(core::json::Array{});
    for (const auto& [_, d] : devices) {
        core::json::Value dObj(core::json::Object{});
        dObj["deviceId"] = d.deviceId;
        dObj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
        dObj["hostname"] = d.hostname;
        dObj["currentIpAddress"] = d.currentIpAddress;
        dObj["osType"] = std::string(core::osTypeToString(d.osType));
        dObj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
        dObj["osVersion"] = d.osVersion;
        dObj["cpuArchitecture"] = d.cpuArchitecture;
        dObj["agentVersion"] = d.agentVersion;
        dObj["status"] = std::string(core::deviceStatusToString(d.status));
        dObj["assignedLab"] = d.assignedLab;
        dObj["assignedSeat"] = d.assignedSeat;
        dObj["assignedUserId"] = d.currentUserId;
        dObj["currentUserId"] = d.currentUserId;
        dObj["assignedUserRole"] = d.assignedUserRole;
        dObj["authToken"] = d.authToken;
        dObj["provisioningSecret"] = d.provisioningSecret;
        dObj["registeredAtMs"] = d.registeredAtMs;
        dObj["lastSeenEpochMs"] = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(d.lastSeen.time_since_epoch()).count());
        dObj["lastSeenAtMs"] = dObj["lastSeenEpochMs"];
        dObj["revision"] = static_cast<int64_t>(d.revision);
        dObj["updatedAtMs"] = d.updatedAtMs;
        dObj["deleted"] = d.deleted;

        core::json::Value caps(core::json::Object{});
        caps["canCaptureScreen"] = d.capabilities.canCaptureScreen;
        caps["canInjectKeyboard"] = d.capabilities.canInjectKeyboard;
        caps["canInjectMouse"] = d.capabilities.canInjectMouse;
        caps["canRestrictAppSwitching"] = d.capabilities.canRestrictAppSwitching;
        caps["canBlockClipboard"] = d.capabilities.canBlockClipboard;
        caps["canLockScreen"] = d.capabilities.canLockScreen;
        caps["canEnumerateProcesses"] = d.capabilities.canEnumerateProcesses;
        caps["canTerminateProcess"] = d.capabilities.canTerminateProcess;
        caps["hasAdminPrivileges"] = d.capabilities.hasAdminPrivileges;
        dObj["capabilities"] = caps;

        core::json::Value macArr(core::json::Array{});
        for (const auto& m : d.macAddresses) {
            macArr.push_back(core::json::Value(m));
        }
        dObj["macAddresses"] = macArr;
        dObj["macAddress"] = d.macAddress.empty() && !d.macAddresses.empty() ? d.macAddresses.front() : d.macAddress;
        devArr.push_back(dObj);
    }
    root["devices"] = devArr;

    // 4. Audit Events Array
    core::json::Value auditArr(core::json::Array{});
    for (const auto& a : m_auditEvents) {
        core::json::Value aObj(core::json::Object{});
        aObj["eventId"] = a.eventId;
        aObj["actorId"] = a.actorId;
        aObj["actorRole"] = std::string(core::roleToString(a.actorRole));
        aObj["action"] = a.action;
        aObj["outcome"] = a.outcome;
        aObj["detailsJson"] = a.detailsJson;
        aObj["targetDeviceId"] = a.targetDeviceId;
        aObj["ipAddress"] = a.ipAddress;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(a.timestamp.time_since_epoch()).count();
        aObj["timestampMs"] = ms;
        auditArr.push_back(aObj);
    }
    root["auditEvents"] = auditArr;

    // 5. Sessions Array (BUG-09)
    core::json::Value sessionsArr(core::json::Array{});
    for (const auto& [_, s] : m_sessions) {
        core::json::Value sObj(core::json::Object{});
        sObj["sessionId"] = s.sessionId;
        sObj["sessionTitle"] = s.sessionTitle;
        sObj["classId"] = s.classId;
        sObj["facultyId"] = s.facultyId;
        sObj["status"] = static_cast<int>(s.status);
        sObj["startTimeMs"] = std::chrono::duration_cast<std::chrono::milliseconds>(s.startTime.time_since_epoch()).count();
        sObj["endTimeMs"] = std::chrono::duration_cast<std::chrono::milliseconds>(s.endTime.time_since_epoch()).count();

        core::json::Value partArr(core::json::Array{});
        for (const auto& p : s.participants) {
            core::json::Value pObj(core::json::Object{});
            pObj["studentId"] = p.studentId;
            pObj["deviceId"] = p.deviceId;
            pObj["ipAddress"] = p.ipAddress;
            pObj["isConnected"] = p.isConnected;
            pObj["isScreenSharing"] = p.isScreenSharing;
            pObj["joinedAtMs"] = std::chrono::duration_cast<std::chrono::milliseconds>(p.joinedAt.time_since_epoch()).count();
            partArr.push_back(pObj);
        }
        sObj["participants"] = partArr;
        sessionsArr.push_back(sObj);
    }
    root["sessions"] = sessionsArr;

    std::string jsonStr = root.serialize();
    auto writeRes = writeJsonToDiskSafely(path, jsonStr);
    if (!writeRes.isOk()) {
        return writeRes;
    }

    // ATOMIC COMMIT: Only mutate in-memory state after successful disk write
    m_users = std::move(users);
    m_classes = std::move(classes);
    m_devices = std::move(devices);
    m_dbVersion = candidateVersion;
    rebuildUserIndices_locked();

    // Clean up journaled audit log since all events are now in the primary DB file
    std::error_code ecAudit;
    fs::remove(path + ".audit.log", ecAudit);

    return core::Result<void>::ok();
}

core::Result<void> DatabaseManager::commitCandidateState(
    std::map<core::UserId, core::UserRecord> users,
    std::map<core::ClassId, core::ClassRecord> classes,
    std::map<core::DeviceId, core::DeviceInfo> devices,
    uint64_t candidateVersion) {

    std::lock_guard<std::mutex> lock(m_mutex);
    return commitCandidateState_locked(std::move(users), std::move(classes), std::move(devices), candidateVersion);
}

core::Result<void> DatabaseManager::saveToDisk_locked() {
    if (core::PathManager::instance().isViewerMode()) {
        return core::Result<void>::ok();
    }
    return commitCandidateState_locked(m_users, m_classes, m_devices, m_dbVersion);
}

core::Result<void> DatabaseManager::saveToDisk() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return saveToDisk_locked();
}

std::map<core::UserId, core::UserRecord> DatabaseManager::getUsersMap() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_users;
}

std::map<core::ClassId, core::ClassRecord> DatabaseManager::getClassesMap() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_classes;
}

std::map<core::DeviceId, core::DeviceInfo> DatabaseManager::getDevicesMap() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_devices;
}

// ================= USER OPERATIONS =================

core::Result<void> DatabaseManager::saveUser(const core::UserRecord& user) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (user.userId.empty()) {
        return core::Result<void>::err("Cannot save user with empty userId");
    }

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    core::UserRecord u = user;
    int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    if (u.updatedAtMs <= 0) {
        u.updatedAtMs = nowMs;
    }
    auto itCandidate = candidateUsers.find(u.userId);
    if (itCandidate != candidateUsers.end()) {
        if (itCandidate->second.deleted && !u.deleted && u.revision <= itCandidate->second.revision) {
            return core::Result<void>::err("Cannot resurrect deleted user without newer revision");
        }
        if (u.revision <= itCandidate->second.revision) {
            u.revision = itCandidate->second.revision + 1;
        }
    } else {
        if (u.revision == 0) u.revision = 1;
    }
    candidateUsers[u.userId] = u;

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

core::Result<void> DatabaseManager::deleteUser(const core::UserId& userId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto itOuter = m_users.find(userId);
    if (itOuter == m_users.end()) {
        return core::Result<void>::ok();
    }

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    auto itCandidate = candidateUsers.find(userId);
    if (itCandidate == candidateUsers.end()) {
        return core::Result<void>::ok();
    }

    core::UserRecord& u = itCandidate->second;
    int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    u.deleted = true;
    u.passwordHash.clear();
    u.dobPassword.clear();
    u.revision += 1;
    u.updatedAtMs = nowMs;

    // Clean up student enrollment from all classes
    for (auto& [cId, c] : candidateClasses) {
        auto itSt = std::remove_if(c.enrolledStudentIds.begin(), c.enrolledStudentIds.end(), [&](const std::string& sId) {
            return sId == u.userId || sId == u.email || sId == u.registrationNumber || sId == u.username;
        });
        if (itSt != c.enrolledStudentIds.end()) {
            c.enrolledStudentIds.erase(itSt, c.enrolledStudentIds.end());
            c.revision += 1;
            c.updatedAtMs = nowMs;
        }
    }
    u.assignedClassId.clear();
    u.assignedClassName.clear();

    // Clear device bindings referencing this user so no dangling
    // device.currentUserId/assignedUserId survives the delete (both backends
    // persist via the candidate commit below).
    for (auto& [dId, d] : candidateDevices) {
        if (d.currentUserId == u.userId || d.assignedUserId == u.userId) {
            d.currentUserId.clear();
            d.assignedUserId.clear();
            d.assignedUserRole.clear();
            d.revision += 1;
            d.updatedAtMs = nowMs;
        }
    }
    u.assignedDeviceId.clear();

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

std::vector<core::UserRecord> DatabaseManager::getAllUsers() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::UserRecord> list;
    list.reserve(m_users.size());
    for (const auto& [_, u] : m_users) {
        if (!u.deleted) {
            list.push_back(u);
        }
    }
    return list;
}

std::vector<core::UserRecord> DatabaseManager::getUsersByRole(core::UserRole role) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::UserRecord> list;
    list.reserve(m_users.size());
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && u.role == role) {
            list.push_back(u);
        }
    }
    return list;
}

std::optional<core::UserRecord> DatabaseManager::getUserById(const core::UserId& userId, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it != m_users.end() && (includeDeleted || !it->second.deleted)) return it->second;
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByEmail(const std::string& email, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string lower = email;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto it = m_userByEmailIndex.find(lower);
    if (it != m_userByEmailIndex.end()) {
        auto uIt = m_users.find(it->second);
        if (uIt != m_users.end() && (includeDeleted || !uIt->second.deleted)) return uIt->second;
    }
    if (includeDeleted) {
        for (const auto& [id, u] : m_users) {
            std::string uLower = u.email;
            std::transform(uLower.begin(), uLower.end(), uLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (uLower == lower) return u;
        }
    }
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByUsername(const std::string& username, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string lower = username;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto it = m_userByUsernameIndex.find(lower);
    if (it != m_userByUsernameIndex.end()) {
        auto uIt = m_users.find(it->second);
        if (uIt != m_users.end() && (includeDeleted || !uIt->second.deleted)) return uIt->second;
    }
    auto itEmail = m_userByEmailIndex.find(lower);
    if (itEmail != m_userByEmailIndex.end()) {
        auto uIt = m_users.find(itEmail->second);
        if (uIt != m_users.end() && (includeDeleted || !uIt->second.deleted)) return uIt->second;
    }
    if (includeDeleted) {
        for (const auto& [id, u] : m_users) {
            std::string uLower = u.username;
            std::transform(uLower.begin(), uLower.end(), uLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (uLower == lower) return u;
            std::string eLower = u.email;
            std::transform(eLower.begin(), eLower.end(), eLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (eLower == lower) return u;
        }
    }
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByRegistrationNumber(const std::string& regNo, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string lower = regNo;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto it = m_userByRegNoIndex.find(lower);
    if (it != m_userByRegNoIndex.end()) {
        auto uIt = m_users.find(it->second);
        if (uIt != m_users.end() && (includeDeleted || !uIt->second.deleted)) return uIt->second;
    }
    if (includeDeleted) {
        for (const auto& [id, u] : m_users) {
            std::string rLower = u.registrationNumber;
            std::transform(rLower.begin(), rLower.end(), rLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (rLower == lower) return u;
        }
    }
    return std::nullopt;
}

// ================= CLASS OPERATIONS =================

core::Result<void> DatabaseManager::saveClass(const core::ClassRecord& classRec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (classRec.classId.empty()) {
        return core::Result<void>::err("Cannot save class with empty classId");
    }

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    core::ClassRecord c = classRec;
    int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    if (c.updatedAtMs <= 0) {
        c.updatedAtMs = nowMs;
    }

    auto itCandidate = candidateClasses.find(c.classId);
    if (itCandidate != candidateClasses.end()) {
        if (itCandidate->second.deleted && !c.deleted && c.revision <= itCandidate->second.revision) {
            return core::Result<void>::err("Cannot resurrect deleted class without newer revision");
        }
        if (c.revision <= itCandidate->second.revision) {
            c.revision = itCandidate->second.revision + 1;
        }
    } else {
        if (c.revision == 0) c.revision = 1;
    }

    candidateClasses[c.classId] = c;

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

core::Result<void> DatabaseManager::deleteClass(const core::ClassId& classId) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    auto it = candidateClasses.find(classId);
    if (it == candidateClasses.end()) {
        return core::Result<void>::ok();
    }

    int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());

    core::ClassRecord& c = it->second;
    c.deleted = true;
    c.enrolledStudentIds.clear();
    c.revision += 1;
    c.updatedAtMs = nowMs;

    // Clean up all students assigned to this class
    for (auto& [uId, u] : candidateUsers) {
        if (u.assignedClassId == classId) {
            u.assignedClassId.clear();
            u.assignedClassName.clear();
            u.revision += 1;
            u.updatedAtMs = nowMs;
        }
    }

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

std::vector<core::ClassRecord> DatabaseManager::getAllClasses(bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::ClassRecord> list;
    list.reserve(m_classes.size());
    for (const auto& [_, c] : m_classes) {
        if (includeDeleted || !c.deleted) {
            list.push_back(c);
        }
    }
    return list;
}

std::vector<core::ClassRecord> DatabaseManager::getClassesForFaculty(const std::string& facultyEmailOrId, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::ClassRecord> list;
    for (const auto& [_, c] : m_classes) {
        if (!includeDeleted && c.deleted) continue;
        if (c.assignedFacultyId == facultyEmailOrId ||
            core::iequals(c.assignedFacultyEmail, facultyEmailOrId)) {
            list.push_back(c);
        }
    }
    return list;
}

std::optional<core::ClassRecord> DatabaseManager::getClassById(const core::ClassId& classId, bool includeDeleted) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it != m_classes.end() && (includeDeleted || !it->second.deleted)) return it->second;

    for (const auto& [_, c] : m_classes) {
        if (!includeDeleted && c.deleted) continue;
        if (core::iequals(c.classId, classId) ||
            core::iequals(c.courseCode, classId) ||
            core::iequals(c.courseCode + " - " + c.section, classId) ||
            core::iequals(c.courseCode + " (" + c.section + ")", classId) ||
            core::iequals(c.courseCode + " - " + c.courseName, classId)) {
            return c;
        }
    }
    return std::nullopt;
}


// ================= DEVICE OPERATIONS =================

core::Result<void> DatabaseManager::saveDevice(const core::DeviceInfo& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (device.deviceId.empty()) {
        return core::Result<void>::err("Cannot save device with empty deviceId");
    }

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    candidateDevices[device.deviceId] = device;

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

core::Result<void> DatabaseManager::deleteDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_config.storageBackend == "postgres" && m_postgresClient) {
        auto pgRes = m_postgresClient->deleteDevice(deviceId);
        if (!pgRes.isOk()) {
            KMS_LOG_WARN("PostgresClient::deleteDevice warning: " + pgRes.error());
        }
    }

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate (match deviceId or deviceUuid)
    bool erased = false;
    std::string erasedUuid;
    auto it = candidateDevices.find(deviceId);
    if (it != candidateDevices.end()) {
        erased = true;
        erasedUuid = it->second.deviceUuid;
        candidateDevices.erase(it);
    } else {
        for (auto iter = candidateDevices.begin(); iter != candidateDevices.end(); ++iter) {
            if (iter->second.deviceUuid == deviceId) {
                erased = true;
                erasedUuid = iter->second.deviceUuid;
                candidateDevices.erase(iter);
                break;
            }
        }
    }

    // Clear user bindings referencing the deleted device so no dangling
    // User.assignedDeviceId survives the delete (both backends persist via
    // the candidate commit below).
    if (erased) {
        int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        for (auto& [uId, u] : candidateUsers) {
            if (!u.assignedDeviceId.empty() &&
                (u.assignedDeviceId == deviceId || (!erasedUuid.empty() && u.assignedDeviceId == erasedUuid))) {
                u.assignedDeviceId.clear();
                u.revision += 1;
                u.updatedAtMs = nowMs;
            }
        }
    }

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

std::vector<core::DeviceInfo> DatabaseManager::getAllDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    list.reserve(m_devices.size());
    for (const auto& [_, d] : m_devices) {
        list.push_back(d);
    }
    return list;
}

std::vector<core::DeviceInfo> DatabaseManager::getOnlineDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    list.reserve(m_devices.size());
    for (const auto& [_, d] : m_devices) {
        if (d.status == core::DeviceStatus::Online || d.status == core::DeviceStatus::InSession || d.status == core::DeviceStatus::Approved) {
            list.push_back(d);
        }
    }
    return list;
}

std::vector<core::DeviceInfo> DatabaseManager::getPendingDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    list.reserve(m_devices.size());
    for (const auto& [_, d] : m_devices) {
        if (d.status == core::DeviceStatus::PendingApproval) {
            list.push_back(d);
        }
    }
    return list;
}

std::optional<core::DeviceInfo> DatabaseManager::getDeviceById(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it != m_devices.end()) return it->second;
    return std::nullopt;
}

// ================= AUDIT OPERATIONS =================

void DatabaseManager::saveAuditEvent(const core::AuditEvent& event) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_config.storageBackend == "postgres" && m_postgresClient) {
        auto pgRes = m_postgresClient->saveAuditEvent(event);
        if (!pgRes.isOk()) {
            KMS_LOG_WARN("PostgresClient::saveAuditEvent failed (event kept in memory only): " + pgRes.error());
        }
        m_auditEvents.push_back(event);
        if (m_auditEvents.size() > 5000) {
            m_auditEvents.erase(m_auditEvents.begin(), m_auditEvents.begin() + 1000);
        }
        return;
    }

    m_auditEvents.push_back(event);
    if (m_auditEvents.size() > 5000) {
        m_auditEvents.erase(m_auditEvents.begin(), m_auditEvents.begin() + 1000);
    }

    // Append to audit journal file immediately without rewriting entire database file
    std::string auditLogPath = m_config.filePath + ".audit.log";
    std::ofstream auditFile(auditLogPath, std::ios::app);
    if (auditFile.is_open()) {
        core::json::Value evObj(core::json::Object{});
        evObj["eventId"] = event.eventId;
        evObj["timestamp"] = core::DateTime::toIso8601(event.timestamp);
        evObj["timestampMs"] = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(event.timestamp.time_since_epoch()).count());
        evObj["actorId"] = event.actorId;
        evObj["actorRole"] = std::string(core::roleToString(event.actorRole));
        evObj["action"] = event.action;
        evObj["outcome"] = event.outcome;
        evObj["detailsJson"] = event.detailsJson;
        evObj["targetDeviceId"] = event.targetDeviceId;
        evObj["ipAddress"] = event.ipAddress;
        auditFile << evObj.serialize() << "\n";
    }

    static uint32_t auditCounter = 0;
    if (++auditCounter >= 50) {
        auditCounter = 0;
        (void)saveToDisk_locked();
    }
}


std::vector<core::AuditEvent> DatabaseManager::getRecentAuditEvents(size_t limit) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::AuditEvent> list;
    size_t count = (std::min)(limit, m_auditEvents.size());
    for (size_t i = 0; i < count; ++i) {
        list.push_back(m_auditEvents[m_auditEvents.size() - 1 - i]);
    }
    return list;
}

std::vector<core::AuditEvent> DatabaseManager::searchAuditEvents(const std::string& query) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::AuditEvent> results;
    for (const auto& evt : m_auditEvents) {
        if (evt.action.find(query) != std::string::npos ||
            evt.actorId.find(query) != std::string::npos ||
            evt.targetDeviceId.find(query) != std::string::npos) {
            results.push_back(evt);
        }
    }
    return results;
}



uint64_t DatabaseManager::getDatabaseVersion() const noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_dbVersion;
}

void DatabaseManager::incrementDatabaseVersion() noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_dbVersion;
}

// ================= SESSION OPERATIONS (BUG-09) =================

core::Result<void> DatabaseManager::saveSession(const core::MonitoringSession& session) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_config.storageBackend == "postgres" && m_postgresClient) {
        auto pgRes = m_postgresClient->saveSession(session);
        if (!pgRes.isOk()) {
            return pgRes;
        }
        m_sessions[session.sessionId] = session;
        return core::Result<void>::ok();
    }
    m_sessions[session.sessionId] = session;
    return saveToDisk_locked();
}


std::vector<core::MonitoringSession> DatabaseManager::getAllSessions() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::MonitoringSession> list;
    list.reserve(m_sessions.size());
    for (const auto& [_, s] : m_sessions) {
        list.push_back(s);
    }
    return list;
}

std::optional<core::MonitoringSession> DatabaseManager::getSessionById(const core::SessionId& sessionId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it != m_sessions.end()) {
        return it->second;
    }
    return std::nullopt;
}

// ================= SNAPSHOT & PEER RECONCILIATION =================

std::string DatabaseManager::createSyncSnapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    core::json::Value root(core::json::Object{});
    root["dbVersion"] = static_cast<int64_t>(m_dbVersion);

    core::json::Value uArr(core::json::Array{});
    for (const auto& [_, u] : m_users) {
        core::json::Value obj(core::json::Object{});
        obj["userId"] = u.userId;
        obj["username"] = u.username;
        obj["email"] = u.email;
        obj["fullName"] = u.fullName;
        obj["role"] = std::string(core::roleToString(u.role));
        obj["isActive"] = u.isActive;
        obj["registrationNumber"] = u.registrationNumber;
        obj["employeeId"] = u.employeeId;
        obj["department"] = u.department;
        obj["macAddress"] = u.macAddress;
        obj["ipOrHostname"] = u.ipOrHostname;
        obj["courseCoordinator"] = u.courseCoordinator;
        obj["assignedClassId"] = u.assignedClassId;
        obj["assignedClassName"] = u.assignedClassName;
        obj["assignedDeviceId"] = u.assignedDeviceId;
        obj["mustChangePassword"] = u.mustChangePassword;
        obj["revision"] = static_cast<int64_t>(u.revision);
        obj["updatedAtMs"] = static_cast<int64_t>(u.updatedAtMs);
        obj["deleted"] = u.deleted;
        uArr.push_back(obj);
    }
    root["users"] = std::move(uArr);

    core::json::Value cArr(core::json::Array{});
    for (const auto& [_, c] : m_classes) {
        core::json::Value obj(core::json::Object{});
        obj["classId"] = c.classId;
        obj["courseCode"] = c.courseCode;
        obj["courseName"] = c.courseName;
        obj["section"] = c.section;
        obj["academicYear"] = c.academicYear;
        obj["semester"] = c.semester;
        obj["assignedFacultyId"] = c.assignedFacultyId;
        obj["assignedFacultyEmail"] = c.assignedFacultyEmail;
        obj["assignedFacultyName"] = c.assignedFacultyName;
        obj["labRoom"] = c.labRoom;
        obj["scheduleTiming"] = c.scheduleTiming;
        core::json::Value stArr(core::json::Array{});
        for (const auto& s : c.enrolledStudentIds) {
            stArr.push_back(core::json::Value(s));
        }
        obj["enrolledStudentIds"] = std::move(stArr);
        obj["revision"] = static_cast<int64_t>(c.revision);
        obj["updatedAtMs"] = static_cast<int64_t>(c.updatedAtMs);
        obj["deleted"] = c.deleted;
        cArr.push_back(obj);
    }
    root["classes"] = std::move(cArr);

    core::json::Value dArr(core::json::Array{});
    for (const auto& [_, d] : m_devices) {
        core::json::Value obj(core::json::Object{});
        obj["deviceId"] = d.deviceId;
        obj["deviceUuid"] = d.deviceUuid.empty() ? d.deviceId : d.deviceUuid;
        obj["hostname"] = d.hostname;
        obj["assignedLab"] = d.assignedLab;
        obj["assignedSeat"] = d.assignedSeat;
        obj["currentIpAddress"] = d.currentIpAddress;
        obj["osType"] = std::string(core::osTypeToString(d.osType));
        obj["platform"] = d.platform.empty() ? std::string(core::osTypeToString(d.osType)) : d.platform;
        obj["status"] = std::string(core::deviceStatusToString(d.status));
        obj["assignedUserId"] = d.currentUserId;
        obj["assignedUserRole"] = d.assignedUserRole;
        obj["macAddress"] = d.macAddress.empty() && !d.macAddresses.empty() ? d.macAddresses.front() : d.macAddress;
        core::json::Value macs(core::json::Array{});
        for (const auto& m : d.macAddresses) macs.push_back(core::json::Value(m));
        obj["macAddresses"] = macs;
        obj["revision"] = static_cast<int64_t>(d.revision);
        obj["updatedAtMs"] = d.updatedAtMs;
        obj["deleted"] = d.deleted;
        dArr.push_back(obj);
    }
    root["devices"] = std::move(dArr);
    root["timestamp"] = core::DateTime::nowIso8601();

    return root.serialize();
}

core::Result<void> DatabaseManager::applySyncSnapshot(const std::string& snapshotJson) {
    auto parsed = core::json::Value::parse(snapshotJson);
    if (!parsed.isObject()) {
        return core::Result<void>::error("Invalid snapshot JSON payload");
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    // 1. Process Users
    if (parsed.hasKey("users") && parsed["users"].isArray()) {
        for (const auto& uVal : parsed["users"].asArray()) {
            if (!uVal.isObject()) continue;
            std::string uid = uVal["userId"].asString();
            if (uid.empty()) continue;

            uint64_t incomingRev = static_cast<uint64_t>(uVal["revision"].asInt64(1));
            auto it = m_users.find(uid);
            if (it != m_users.end()) {
                if (incomingRev <= it->second.revision) {
                    continue; // Stale incoming user, ignore
                }
                // Update existing user
                it->second.username = uVal["username"].asStringOr(it->second.username);
                it->second.fullName = uVal["fullName"].asStringOr(it->second.fullName);
                it->second.email = uVal["email"].asStringOr(it->second.email);
                it->second.role = stringToRole(uVal["role"].asString());
                it->second.isActive = uVal["isActive"].asBool(true);
                it->second.registrationNumber = uVal["registrationNumber"].asStringOr(it->second.registrationNumber);
                it->second.employeeId = uVal["employeeId"].asStringOr(it->second.employeeId);
                it->second.department = uVal["department"].asStringOr(it->second.department);
                it->second.macAddress = uVal["macAddress"].asStringOr(it->second.macAddress);
                it->second.ipOrHostname = uVal["ipOrHostname"].asStringOr(it->second.ipOrHostname);
                it->second.courseCoordinator = uVal["courseCoordinator"].asStringOr(it->second.courseCoordinator);
                it->second.assignedClassId = uVal["assignedClassId"].asStringOr("");
                it->second.assignedClassName = uVal["assignedClassName"].asStringOr("");
                it->second.assignedDeviceId = uVal["assignedDeviceId"].asStringOr("");
                it->second.revision = incomingRev;
                it->second.updatedAtMs = uVal["updatedAtMs"].asInt64(0);
                it->second.deleted = uVal["deleted"].asBool(false);
            } else {
                // New user
                core::UserRecord u;
                u.userId = uid;
                u.username = uVal["username"].asString();
                u.fullName = uVal["fullName"].asString();
                u.email = uVal["email"].asString();
                u.role = stringToRole(uVal["role"].asString());
                u.isActive = uVal["isActive"].asBool(true);
                u.registrationNumber = uVal["registrationNumber"].asString();
                u.employeeId = uVal["employeeId"].asString();
                u.department = uVal["department"].asString();
                u.macAddress = uVal["macAddress"].asString();
                u.ipOrHostname = uVal["ipOrHostname"].asString();
                u.courseCoordinator = uVal["courseCoordinator"].asString();
                u.assignedClassId = uVal["assignedClassId"].asString();
                u.assignedClassName = uVal["assignedClassName"].asString();
                u.assignedDeviceId = uVal["assignedDeviceId"].asStringOr("");
                u.revision = incomingRev;
                u.updatedAtMs = uVal["updatedAtMs"].asInt64(0);
                u.deleted = uVal["deleted"].asBool(false);
                m_users[uid] = u;
            }
        }
    }

    // 2. Process Classes
    if (parsed.hasKey("classes") && parsed["classes"].isArray()) {
        for (const auto& cVal : parsed["classes"].asArray()) {
            if (!cVal.isObject()) continue;
            std::string cid = cVal["classId"].asString();
            if (cid.empty()) continue;

            uint64_t incomingRev = static_cast<uint64_t>(cVal["revision"].asInt64(1));
            auto it = m_classes.find(cid);
            if (it != m_classes.end()) {
                if (incomingRev <= it->second.revision) {
                    continue; // Stale incoming class, preserve newer local state!
                }
                it->second.courseCode = cVal["courseCode"].asStringOr(it->second.courseCode);
                it->second.courseName = cVal["courseName"].asStringOr(it->second.courseName);
                it->second.section = cVal["section"].asStringOr(it->second.section);
                it->second.academicYear = cVal["academicYear"].asStringOr(it->second.academicYear);
                it->second.semester = cVal["semester"].asInt(it->second.semester);
                it->second.assignedFacultyId = cVal["assignedFacultyId"].asStringOr(it->second.assignedFacultyId);
                it->second.assignedFacultyEmail = cVal["assignedFacultyEmail"].asStringOr(it->second.assignedFacultyEmail);
                it->second.assignedFacultyName = cVal["assignedFacultyName"].asStringOr(it->second.assignedFacultyName);
                it->second.labRoom = cVal["labRoom"].asStringOr(it->second.labRoom);
                it->second.scheduleTiming = cVal["scheduleTiming"].asStringOr(it->second.scheduleTiming);
                it->second.revision = incomingRev;
                it->second.updatedAtMs = cVal["updatedAtMs"].asInt64(0);
                it->second.deleted = cVal["deleted"].asBool(false);

                if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                    it->second.enrolledStudentIds.clear();
                    for (const auto& st : cVal["enrolledStudentIds"].asArray()) {
                        it->second.enrolledStudentIds.push_back(st.asString());
                    }
                }
            } else {
                core::ClassRecord c;
                c.classId = cid;
                c.courseCode = cVal["courseCode"].asString();
                c.courseName = cVal["courseName"].asString();
                c.section = cVal["section"].asString();
                c.academicYear = cVal["academicYear"].asString();
                c.semester = cVal["semester"].asInt(6);
                c.assignedFacultyId = cVal["assignedFacultyId"].asString();
                c.assignedFacultyEmail = cVal["assignedFacultyEmail"].asString();
                c.assignedFacultyName = cVal["assignedFacultyName"].asString();
                c.labRoom = cVal["labRoom"].asString();
                c.scheduleTiming = cVal["scheduleTiming"].asString();
                c.revision = incomingRev;
                c.updatedAtMs = cVal["updatedAtMs"].asInt64(0);
                c.deleted = cVal["deleted"].asBool(false);

                if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                    for (const auto& st : cVal["enrolledStudentIds"].asArray()) {
                        c.enrolledStudentIds.push_back(st.asString());
                    }
                }
                m_classes[cid] = c;
            }
        }
    }

    // 3. Process Devices
    if (parsed.hasKey("devices") && parsed["devices"].isArray()) {
        for (const auto& dVal : parsed["devices"].asArray()) {
            if (!dVal.isObject()) continue;
            std::string did = dVal["deviceId"].asString();
            if (did.empty()) continue;

            uint64_t incomingRev = static_cast<uint64_t>(dVal["revision"].asInt64(1));
            auto it = m_devices.find(did);
            if (it != m_devices.end()) {
                if (incomingRev <= it->second.revision) {
                    continue; // Stale incoming device
                }
                it->second.hostname = dVal["hostname"].asStringOr(it->second.hostname);
                it->second.assignedLab = dVal["assignedLab"].asStringOr(it->second.assignedLab);
                it->second.assignedSeat = dVal["assignedSeat"].asStringOr(it->second.assignedSeat);
                it->second.currentIpAddress = dVal["currentIpAddress"].asStringOr(it->second.currentIpAddress);
                it->second.assignedUserId = dVal["assignedUserId"].asStringOr(it->second.assignedUserId);
                it->second.currentUserId = it->second.assignedUserId;
                it->second.assignedUserRole = dVal["assignedUserRole"].asStringOr(it->second.assignedUserRole);
                it->second.status = stringToDeviceStatus(dVal["status"].asString());
                it->second.revision = incomingRev;
                it->second.updatedAtMs = dVal["updatedAtMs"].asInt64(0);
                it->second.deleted = dVal["deleted"].asBool(false);
            } else {
                core::DeviceInfo d;
                d.deviceId = did;
                d.deviceUuid = dVal["deviceUuid"].asStringOr(did);
                d.hostname = dVal["hostname"].asString();
                d.assignedLab = dVal["assignedLab"].asStringOr("");
                d.assignedSeat = dVal["assignedSeat"].asStringOr("");
                d.currentIpAddress = dVal["currentIpAddress"].asStringOr("");
                d.assignedUserId = dVal["assignedUserId"].asStringOr("");
                d.currentUserId = d.assignedUserId;
                d.assignedUserRole = dVal["assignedUserRole"].asStringOr("");
                d.status = stringToDeviceStatus(dVal["status"].asString());
                d.revision = incomingRev;
                d.updatedAtMs = dVal["updatedAtMs"].asInt64(0);
                d.deleted = dVal["deleted"].asBool(false);
                m_devices[did] = d;
            }
        }
    }

    // 4. User <-> Class Roster Consistency Reconciliation
    for (auto& [cid, cl] : m_classes) {
        if (cl.deleted) {
            for (auto& [_, u] : m_users) {
                if (u.assignedClassId == cid) {
                    u.assignedClassId.clear();
                    u.assignedClassName.clear();
                }
            }
            cl.enrolledStudentIds.clear();
        } else {
            for (const auto& sId : cl.enrolledStudentIds) {
                auto uIt = m_users.find(sId);
                if (uIt != m_users.end()) {
                    uIt->second.assignedClassId = cl.classId;
                    uIt->second.assignedClassName = cl.courseCode + "-" + cl.section;
                } else {
                    for (auto& [_, u] : m_users) {
                        if (u.registrationNumber == sId || u.username == sId || u.email == sId) {
                            u.assignedClassId = cl.classId;
                            u.assignedClassName = cl.courseCode + "-" + cl.section;
                            break;
                        }
                    }
                }
            }
        }
    }

    // 5. User <-> Device Dual Representation Reconciliation
    for (auto& [did, d] : m_devices) {
        if (!d.currentUserId.empty()) {
            auto uIt = m_users.find(d.currentUserId);
            if (uIt != m_users.end()) {
                uIt->second.assignedDeviceId = d.deviceId;
            }
        }
    }
    for (auto& [uid, u] : m_users) {
        if (!u.assignedDeviceId.empty()) {
            auto dIt = m_devices.find(u.assignedDeviceId);
            if (dIt != m_devices.end()) {
                dIt->second.currentUserId = u.userId;
                dIt->second.assignedUserId = u.userId;
                dIt->second.assignedUserRole = std::string(core::roleToString(u.role));
            }
        }
    }

    return saveToDisk_locked();
}

DatabaseManager::IntegrityReport DatabaseManager::checkDatabaseIntegrity(bool autoRepair) {
    std::lock_guard<std::mutex> lock(m_mutex);
    IntegrityReport report;
    report.totalUsers = m_users.size();
    report.totalClasses = m_classes.size();
    report.totalDevices = m_devices.size();
    report.totalSessions = m_sessions.size();

    bool modified = false;

    // 1. Check User <-> Device Integrity
    for (auto& [uid, u] : m_users) {
        if (u.deleted) continue;
        if (!u.assignedDeviceId.empty()) {
            auto dIt = m_devices.find(u.assignedDeviceId);
            if (dIt == m_devices.end() || dIt->second.deleted) {
                report.issues.push_back({"ERROR", "USER_MISSING_DEVICE", u.userId, "User " + u.email + " references missing or deleted device: " + u.assignedDeviceId});
                report.errorCount++;
                if (autoRepair) {
                    u.assignedDeviceId.clear();
                    modified = true;
                }
            } else {
                if (dIt->second.currentUserId != u.userId && dIt->second.assignedUserId != u.userId) {
                    report.issues.push_back({"WARNING", "USER_DEVICE_MISMATCH", u.userId, "User " + u.email + " references device " + u.assignedDeviceId + " which has currentUserId: " + dIt->second.currentUserId});
                    report.warningCount++;
                    if (autoRepair) {
                        dIt->second.currentUserId = u.userId;
                        dIt->second.assignedUserId = u.userId;
                        dIt->second.assignedUserRole = std::string(core::roleToString(u.role));
                        modified = true;
                    }
                }
            }
        }
    }

    // 2. Check Device <-> User Integrity
    for (auto& [did, d] : m_devices) {
        if (d.deleted) continue;
        if (!d.currentUserId.empty()) {
            auto uIt = m_users.find(d.currentUserId);
            if (uIt == m_users.end() || uIt->second.deleted) {
                report.issues.push_back({"ERROR", "DEVICE_MISSING_USER", d.deviceId, "Device " + d.hostname + " assigned to missing or deleted user: " + d.currentUserId});
                report.errorCount++;
                if (autoRepair) {
                    d.currentUserId.clear();
                    d.assignedUserId.clear();
                    d.assignedUserRole.clear();
                    modified = true;
                }
            } else if (!uIt->second.isActive) {
                // Disabled accounts keep their bindings (re-enable restores
                // access); flag for review but never auto-repair destructive
                // unbinding here.
                report.issues.push_back({"WARNING", "DEVICE_USER_INACTIVE", d.deviceId, "Device " + d.hostname + " assigned to disabled user: " + d.currentUserId});
                report.warningCount++;
            }
        }
    }

    // 3. Check Class <-> User Roster Integrity
    for (auto& [cid, cl] : m_classes) {
        if (cl.deleted) {
            for (auto& [_, u] : m_users) {
                if (!u.deleted && u.assignedClassId == cid) {
                    report.issues.push_back({"ERROR", "STUDENT_ASSIGNED_DELETED_CLASS", u.userId, "Student " + u.email + " assigned to deleted class: " + cid});
                    report.errorCount++;
                    if (autoRepair) {
                        u.assignedClassId.clear();
                        u.assignedClassName.clear();
                        modified = true;
                    }
                }
            }
            continue;
        }

        // Faculty check
        if (!cl.assignedFacultyId.empty()) {
            auto fIt = m_users.find(cl.assignedFacultyId);
            if (fIt == m_users.end() || fIt->second.deleted || !fIt->second.isActive) {
                report.issues.push_back({"WARNING", "CLASS_MISSING_FACULTY", cl.classId, "Class " + cl.courseCode + " references missing faculty: " + cl.assignedFacultyId});
                report.warningCount++;
                if (autoRepair) {
                    cl.assignedFacultyId.clear();
                    cl.assignedFacultyEmail.clear();
                    cl.assignedFacultyName.clear();
                    modified = true;
                }
            }
        }

        // Student Roster check
        std::vector<std::string> validRoster;
        for (const auto& sId : cl.enrolledStudentIds) {
            auto uIt = m_users.find(sId);
            if (uIt == m_users.end()) {
                for (auto it = m_users.begin(); it != m_users.end(); ++it) {
                    if (it->second.registrationNumber == sId || it->second.email == sId || it->second.username == sId) {
                        uIt = it;
                        break;
                    }
                }
            }
            if (uIt == m_users.end() || uIt->second.deleted || !uIt->second.isActive) {
                report.issues.push_back({"WARNING", "ROSTER_MISSING_STUDENT", cl.classId, "Class " + cl.courseCode + " roster contains invalid student: " + sId});
                report.warningCount++;
            } else {
                validRoster.push_back(uIt->second.userId);
                if (uIt->second.assignedClassId != cl.classId) {
                    report.issues.push_back({"WARNING", "STUDENT_CLASS_MISMATCH", uIt->second.userId, "Student " + uIt->second.email + " enrolled in " + cl.courseCode + " but user record has: " + uIt->second.assignedClassId});
                    report.warningCount++;
                    if (autoRepair) {
                        uIt->second.assignedClassId = cl.classId;
                        uIt->second.assignedClassName = cl.courseCode + " - " + cl.section;
                        modified = true;
                    }
                }
            }
        }
        if (autoRepair && validRoster.size() != cl.enrolledStudentIds.size()) {
            cl.enrolledStudentIds = validRoster;
            modified = true;
        }
    }

    // 4. Check Duplicate Registration Numbers and Employee IDs
    std::unordered_map<std::string, std::string> seenRegNos;
    std::unordered_map<std::string, std::string> seenEmpIds;
    for (const auto& [uid, u] : m_users) {
        if (u.deleted) continue;
        if (!u.registrationNumber.empty()) {
            std::string norm = u.registrationNumber;
            std::transform(norm.begin(), norm.end(), norm.begin(), ::tolower);
            if (seenRegNos.count(norm)) {
                report.issues.push_back({"ERROR", "DUPLICATE_REGISTRATION_NUMBER", uid, "Duplicate registration number " + u.registrationNumber + " between " + uid + " and " + seenRegNos[norm]});
                report.errorCount++;
            } else {
                seenRegNos[norm] = uid;
            }
        }
        if (!u.employeeId.empty()) {
            std::string norm = u.employeeId;
            std::transform(norm.begin(), norm.end(), norm.begin(), ::tolower);
            if (seenEmpIds.count(norm)) {
                report.issues.push_back({"ERROR", "DUPLICATE_EMPLOYEE_ID", uid, "Duplicate employee ID " + u.employeeId + " between " + uid + " and " + seenEmpIds[norm]});
                report.errorCount++;
            } else {
                seenEmpIds[norm] = uid;
            }
        }
    }

    if (autoRepair && modified) {
        (void)saveToDisk_locked();
    }

    report.isHealthy = (report.errorCount == 0);
    return report;
}

} // namespace kms::db
