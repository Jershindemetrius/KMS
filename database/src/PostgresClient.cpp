#define _CRT_SECURE_NO_WARNINGS
#include "PostgresClient.hpp"
#include "core/logging/Logger.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/common/DateTime.hpp"

#include <sstream>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <algorithm>
#include <cstring>
#include <cctype>
#include <cstdlib>

namespace kms::db {

namespace fs = std::filesystem;

std::string PgRow::get(const std::string& colName, const std::string& defaultVal) const {
    for (size_t i = 0; i < columnNames.size(); ++i) {
        if (columnNames[i] == colName) {
            return (i < values.size()) ? values[i] : defaultVal;
        }
    }
    return defaultVal;
}

int64_t PgRow::getInt64(const std::string& colName, int64_t defaultVal) const {
    std::string s = get(colName);
    if (s.empty()) return defaultVal;
    try {
        return std::stoll(s);
    } catch (...) {
        return defaultVal;
    }
}

bool PgRow::getBool(const std::string& colName, bool defaultVal) const {
    std::string s = get(colName);
    if (s.empty()) return defaultVal;
    return (s == "t" || s == "true" || s == "1" || s == "TRUE");
}

static core::UserRole pgStringToRole(const std::string& s) {
    return core::stringToRole(s);
}

static std::string pgRoleToString(core::UserRole r) {
    return std::string(core::roleToString(r));
}

static core::DeviceStatus pgStringToDeviceStatus(const std::string& s) {
    return core::stringToDeviceStatus(s);
}

static std::string pgDeviceStatusToString(core::DeviceStatus s) {
    return std::string(core::deviceStatusToString(s));
}

static core::OperatingSystemType pgStringToOsType(const std::string& s) {
    if (s == "Windows") return core::OperatingSystemType::Windows;
    if (s == "macOS" || s == "MacOS") return core::OperatingSystemType::MacOS;
    if (s == "Linux") return core::OperatingSystemType::Linux;
    return core::OperatingSystemType::Unknown;
}

static std::string pgOsTypeToString(core::OperatingSystemType o) {
    return std::string(core::osTypeToString(o));
}

static core::SessionStatus stringToSessionStatus(const std::string& s) {
    if (s == "Scheduled") return core::SessionStatus::Scheduled;
    if (s == "Active") return core::SessionStatus::Active;
    if (s == "Paused") return core::SessionStatus::Paused;
    if (s == "Completed") return core::SessionStatus::Completed;
    if (s == "Terminated") return core::SessionStatus::Terminated;
    return core::SessionStatus::Scheduled;
}

static std::string sessionStatusToString(core::SessionStatus s) {
    switch (s) {
        case core::SessionStatus::Scheduled: return "Scheduled";
        case core::SessionStatus::Active: return "Active";
        case core::SessionStatus::Paused: return "Paused";
        case core::SessionStatus::Completed: return "Completed";
        case core::SessionStatus::Terminated: return "Terminated";
        default: return "Scheduled";
    }
}

PostgresClient::PostgresClient(PostgresConfig config)
    : m_config(std::move(config)) {
}

PostgresClient::~PostgresClient() {
    disconnect();
}

std::string PostgresClient::buildSanitizedConnInfo() const {
    std::ostringstream ss;
    ss << "host=" << m_config.host
       << " port=" << m_config.port
       << " dbname=" << m_config.dbName
       << " user=" << m_config.user
       << " connect_timeout=" << m_config.connectTimeoutSeconds
       << " sslmode=" << m_config.sslMode;
    return ss.str();
}

core::Result<void> PostgresClient::connect() {
    std::lock_guard<std::mutex> lock(m_mutex);
#ifdef KMS_POSTGRES_SUPPORT
    if (m_conn) {
        PQfinish(m_conn);
        m_conn = nullptr;
    }

    // Phase 10 defense-in-depth: in production, reject insecure database transport
    if (const char* envProd = std::getenv("KMS_ENV")) {
        bool isProd = (std::strcmp(envProd, "production") == 0 || std::strcmp(envProd, "PRODUCTION") == 0);
        if (isProd) {
            bool isRemoteHost = (m_config.host != "127.0.0.1" && m_config.host != "localhost" && m_config.host != "::1" && !m_config.host.empty());
            if (isRemoteHost && m_config.sslMode != "verify-ca" && m_config.sslMode != "verify-full") {
                return core::Result<void>::err("Production mode requires verified TLS for remote PostgreSQL (sslmode=verify-ca or verify-full with KMS_DB_SSLROOTCERT)");
            }
            if (!isRemoteHost && m_config.sslMode == "disable") {
                return core::Result<void>::err("Production mode requires encrypted TLS connection for PostgreSQL (sslmode=disable forbidden)");
            }
            if (m_config.sslMode == "verify-ca" || m_config.sslMode == "verify-full") {
                if (m_config.sslRootCert.empty() || !std::filesystem::exists(m_config.sslRootCert)) {
                    return core::Result<void>::err("Production PostgreSQL sslmode=" + m_config.sslMode + " requires valid CA bundle at KMS_DB_SSLROOTCERT");
                }
            }
        }
    }

    std::ostringstream ss;
    ss << "host=" << m_config.host
       << " port=" << m_config.port
       << " dbname=" << m_config.dbName
       << " user=" << m_config.user
       << " password=" << m_config.password
       << " connect_timeout=" << m_config.connectTimeoutSeconds
       << " sslmode=" << m_config.sslMode;
    if (!m_config.sslRootCert.empty()) {
        ss << " sslrootcert=" << m_config.sslRootCert;
    }

    std::string connStr = ss.str();
    m_conn = PQconnectdb(connStr.c_str());

    if (!m_conn || PQstatus(m_conn) != CONNECTION_OK) {
        std::string err = m_conn ? PQerrorMessage(m_conn) : "Failed to allocate PGconn";
        // Clean trailing newline
        if (!err.empty() && err.back() == '\n') err.pop_back();
        if (m_conn) {
            PQfinish(m_conn);
            m_conn = nullptr;
        }
        m_connected = false;
        KMS_LOG_ERROR("PostgreSQL connection to " + buildSanitizedConnInfo() + " failed: " + err);
        return core::Result<void>::err("PostgreSQL connection failed: " + err);
    }

    m_connected = true;
    KMS_LOG_INFO("Successfully connected to PostgreSQL at " + buildSanitizedConnInfo());
    return core::Result<void>::ok();
#else
    m_connected = false;
    return core::Result<void>::err("PostgreSQL client driver (libpq) not compiled in this build");
#endif
}

void PostgresClient::disconnect() {
    std::lock_guard<std::mutex> lock(m_mutex);
#ifdef KMS_POSTGRES_SUPPORT
    if (m_conn) {
        PQfinish(m_conn);
        m_conn = nullptr;
    }
#endif
    m_connected = false;
}

bool PostgresClient::isConnected() const noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
#ifdef KMS_POSTGRES_SUPPORT
    return m_connected && m_conn && (PQstatus(m_conn) == CONNECTION_OK);
#else
    return false;
#endif
}

PgResultWrapper PostgresClient::queryParams(const std::string& sql, const std::vector<std::string>& params) {
    std::lock_guard<std::mutex> lock(m_mutex);
    PgResultWrapper res;
#ifdef KMS_POSTGRES_SUPPORT
    if (!m_conn || PQstatus(m_conn) != CONNECTION_OK) {
        res.ok = false;
        res.error = "Not connected to PostgreSQL database";
        return res;
    }

    std::vector<const char*> paramValues;
    paramValues.reserve(params.size());
    for (const auto& p : params) {
        paramValues.push_back(p.c_str());
    }

    PGresult* pgRes = PQexecParams(
        m_conn,
        sql.c_str(),
        static_cast<int>(params.size()),
        nullptr, // Let server infer types
        paramValues.data(),
        nullptr,
        nullptr,
        0 // Text format
    );

    if (!pgRes) {
        res.ok = false;
        res.error = PQerrorMessage(m_conn);
        return res;
    }

    ExecStatusType status = PQresultStatus(pgRes);
    if (status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK || status == PGRES_EMPTY_QUERY) {
        res.ok = true;
        char* cmdTuples = PQcmdTuples(pgRes);
        if (cmdTuples && cmdTuples[0] != '\0') {
            try { res.rowsAffected = std::stoi(cmdTuples); } catch (...) {}
        }

        int numRows = PQntuples(pgRes);
        int numCols = PQnfields(pgRes);

        std::vector<std::string> colNames;
        colNames.reserve(numCols);
        for (int c = 0; c < numCols; ++c) {
            colNames.push_back(PQfname(pgRes, c));
        }

        res.rows.reserve(numRows);
        for (int r = 0; r < numRows; ++r) {
            PgRow row;
            row.columnNames = colNames;
            row.values.reserve(numCols);
            for (int c = 0; c < numCols; ++c) {
                if (PQgetisnull(pgRes, r, c)) {
                    row.values.push_back("");
                } else {
                    row.values.push_back(PQgetvalue(pgRes, r, c));
                }
            }
            res.rows.push_back(std::move(row));
        }
    } else {
        res.ok = false;
        res.error = PQresultErrorMessage(pgRes);
        if (res.error.empty()) res.error = PQerrorMessage(m_conn);
        if (!res.error.empty() && res.error.back() == '\n') res.error.pop_back();
    }

    PQclear(pgRes);
    return res;
#else
    res.ok = false;
    res.error = "PostgreSQL support not compiled";
    return res;
#endif
}

core::Result<void> PostgresClient::executeParams(const std::string& sql, const std::vector<std::string>& params) {
    auto res = queryParams(sql, params);
    if (!res.ok) {
        return core::Result<void>::err(res.error);
    }
    return core::Result<void>::ok();
}

// Migration scripts contain many statements, but PQexecParams (extended
// query protocol) accepts exactly one command per call ("cannot insert
// multiple commands into a prepared statement"). Split top-level statements
// here so embedded migrations actually apply on fresh databases. The splitter
// is quote-aware for single-quoted literals ('' escapes); migration scripts
// must not embed semicolons inside string literals.
core::Result<void> PostgresClient::executeScript(const std::string& sql) {
    std::string current;
    current.reserve(256);
    auto flush = [&](bool& ok, std::string& err) {
        size_t a = current.find_first_not_of(" \t\r\n");
        if (a == std::string::npos) {
            current.clear();
            return;
        }
        size_t b = current.find_last_not_of(" \t\r\n");
        std::string stmt = current.substr(a, b - a + 1);
        current.clear();
        if (stmt.empty()) return;
        auto res = executeParams(stmt, {});
        if (!res.isOk()) {
            ok = false;
            err = res.error();
        }
    };
    bool ok = true;
    std::string err;
    bool inString = false;
    bool inLineComment = false;
    bool inBlockComment = false;
    for (size_t i = 0; i < sql.size() && ok; ++i) {
        char c = sql[i];
        if (inLineComment) {
            current.push_back(c);
            if (c == '\n') inLineComment = false;
        } else if (inBlockComment) {
            current.push_back(c);
            if (c == '*' && i + 1 < sql.size() && sql[i + 1] == '/') {
                current.push_back('/');
                ++i;
                inBlockComment = false;
            }
        } else if (inString) {
            current.push_back(c);
            if (c == '\'') {
                if (i + 1 < sql.size() && sql[i + 1] == '\'') {
                    current.push_back('\'');
                    ++i;
                } else {
                    inString = false;
                }
            }
        } else if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
            inLineComment = true;
            current.push_back('-');
            current.push_back('-');
            ++i;
        } else if (c == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
            inBlockComment = true;
            current.push_back('/');
            current.push_back('*');
            ++i;
        } else if (c == '\'') {
            inString = true;
            current.push_back(c);
        } else if (c == ';') {
            flush(ok, err);
        } else {
            current.push_back(c);
        }
    }
    if (ok) flush(ok, err);
    if (!ok) return core::Result<void>::err(err);
    return core::Result<void>::ok();
}

core::Result<void> PostgresClient::beginTransaction() {
    return executeParams("BEGIN;");
}

core::Result<void> PostgresClient::commitTransaction() {
    return executeParams("COMMIT;");
}

core::Result<void> PostgresClient::rollbackTransaction() {
    return executeParams("ROLLBACK;");
}

core::Result<void> PostgresClient::runMigrations() {
    auto txRes = beginTransaction();
    if (!txRes.isOk()) return txRes;

    // Concurrency safety: acquire transaction advisory lock to serialize concurrent server migrations
    auto lockRes = queryParams("SELECT pg_advisory_xact_lock(742918237);");
    if (!lockRes.ok) {
        (void)rollbackTransaction();
        return core::Result<void>::err("Failed to acquire PostgreSQL advisory migration lock: " + lockRes.error);
    }

    // Ensure schema_migrations tracking table exists
    auto initMigrationsTable = executeParams(
        "CREATE TABLE IF NOT EXISTS schema_migrations ("
        "  version INT PRIMARY KEY,"
        "  name VARCHAR(128) NOT NULL,"
        "  applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()"
        ");"
    );
    if (!initMigrationsTable.isOk()) {
        (void)rollbackTransaction();
        return initMigrationsTable;
    }

    // Check if migration 1 is already applied
    auto check1 = queryParams("SELECT version FROM schema_migrations WHERE version = 1;");
    if (!check1.ok || check1.rows.empty()) {
        // Execute Initial Schema DDL statements
        std::string migrationSql = R"SQL(
CREATE EXTENSION IF NOT EXISTS "uuid-ossp";

CREATE TABLE IF NOT EXISTS schema_migrations (
    version INT PRIMARY KEY,
    name VARCHAR(128) NOT NULL,
    applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS roles (
    role_name VARCHAR(32) PRIMARY KEY,
    description TEXT
);

INSERT INTO roles (role_name, description) VALUES
    ('Admin', 'System Administrator with full lab & access configuration privileges'),
    ('Faculty', 'Instructor with lab monitoring, screen broadcast, and PC restriction privileges'),
    ('Student', 'Lab participant with read-only profile and session status access')
ON CONFLICT (role_name) DO NOTHING;

CREATE TABLE IF NOT EXISTS users (
    user_id VARCHAR(64) PRIMARY KEY,
    username VARCHAR(64) NOT NULL,
    password_hash VARCHAR(255) NOT NULL,
    full_name VARCHAR(128) NOT NULL,
    email VARCHAR(128),
    role VARCHAR(32) NOT NULL REFERENCES roles(role_name),
    is_active BOOLEAN NOT NULL DEFAULT TRUE,
    registration_number VARCHAR(32),
    employee_id VARCHAR(32),
    department VARCHAR(64),
    mac_address VARCHAR(32),
    ip_or_hostname VARCHAR(128),
    course_coordinator VARCHAR(128),
    assigned_class_id VARCHAR(64),
    assigned_class_name VARCHAR(128),
    assigned_device_id VARCHAR(64),
    must_change_password BOOLEAN NOT NULL DEFAULT FALSE,
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_users_role ON users(role);
CREATE INDEX IF NOT EXISTS idx_users_email ON users(email);
CREATE INDEX IF NOT EXISTS idx_users_username ON users(username);
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;

CREATE TABLE IF NOT EXISTS classes (
    class_id VARCHAR(64) PRIMARY KEY,
    course_code VARCHAR(32) NOT NULL,
    course_name VARCHAR(128) NOT NULL,
    section VARCHAR(32) NOT NULL DEFAULT 'Section A',
    academic_year VARCHAR(16) NOT NULL DEFAULT '2026-2027',
    semester INT NOT NULL DEFAULT 1,
    assigned_faculty_id VARCHAR(64),
    assigned_faculty_email VARCHAR(128),
    assigned_faculty_name VARCHAR(128),
    lab_room VARCHAR(64) NOT NULL DEFAULT 'Main Lab',
    schedule_timing VARCHAR(64),
    enrolled_student_ids TEXT[] NOT NULL DEFAULT '{}',
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE TABLE IF NOT EXISTS devices (
    device_id VARCHAR(64) PRIMARY KEY,
    device_uuid VARCHAR(64),
    hostname VARCHAR(128) NOT NULL,
    mac_addresses TEXT[] NOT NULL DEFAULT '{}',
    mac_address VARCHAR(32),
    current_ip VARCHAR(64),
    os_type VARCHAR(32) NOT NULL DEFAULT 'Windows',
    platform VARCHAR(32) NOT NULL DEFAULT 'Windows',
    os_version VARCHAR(128),
    cpu_architecture VARCHAR(32),
    agent_version VARCHAR(32),
    status VARCHAR(32) NOT NULL DEFAULT 'PENDING_APPROVAL',
    capabilities_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    last_seen_at_ms BIGINT NOT NULL DEFAULT 0,
    registered_at_ms BIGINT NOT NULL DEFAULT 0,
    assigned_lab VARCHAR(64),
    assigned_seat VARCHAR(16),
    assigned_user_id VARCHAR(64) REFERENCES users(user_id) ON DELETE SET NULL,
    assigned_user_role VARCHAR(32),
    auth_token VARCHAR(255),
    provisioning_secret VARCHAR(255),
    revision BIGINT NOT NULL DEFAULT 1,
    updated_at_ms BIGINT NOT NULL DEFAULT 0,
    deleted BOOLEAN NOT NULL DEFAULT FALSE,
    last_seen TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_devices_status ON devices(status);
CREATE INDEX IF NOT EXISTS idx_devices_hostname ON devices(hostname);
CREATE INDEX IF NOT EXISTS idx_devices_mac ON devices(mac_address);

CREATE TABLE IF NOT EXISTS device_assignments (
    assignment_id VARCHAR(64) PRIMARY KEY,
    device_id VARCHAR(64) NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
    user_id VARCHAR(64) NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    assigned_by VARCHAR(64),
    assigned_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    unassigned_at TIMESTAMPTZ,
    is_active BOOLEAN NOT NULL DEFAULT TRUE
);

CREATE INDEX IF NOT EXISTS idx_device_assignments_user ON device_assignments(user_id);
CREATE INDEX IF NOT EXISTS idx_device_assignments_device ON device_assignments(device_id);
CREATE INDEX IF NOT EXISTS idx_users_reg_no ON users(registration_number);
CREATE INDEX IF NOT EXISTS idx_classes_course_code ON classes(course_code);
CREATE INDEX IF NOT EXISTS idx_classes_faculty ON classes(assigned_faculty_id);

CREATE TABLE IF NOT EXISTS monitoring_sessions (
    session_id VARCHAR(64) PRIMARY KEY,
    session_title VARCHAR(128) NOT NULL,
    class_id VARCHAR(64) REFERENCES classes(class_id) ON DELETE SET NULL,
    faculty_id VARCHAR(64) REFERENCES users(user_id) ON DELETE SET NULL,
    status VARCHAR(32) NOT NULL DEFAULT 'SCHEDULED',
    policy_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    start_time_ms BIGINT NOT NULL DEFAULT 0,
    end_time_ms BIGINT NOT NULL DEFAULT 0,
    participants_json JSONB NOT NULL DEFAULT '[]'::jsonb,
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_status ON monitoring_sessions(status);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_class ON monitoring_sessions(class_id);

CREATE TABLE IF NOT EXISTS audit_logs (
    log_id VARCHAR(64) PRIMARY KEY,
    timestamp_ms BIGINT NOT NULL DEFAULT 0,
    actor_id VARCHAR(64) NOT NULL,
    actor_role VARCHAR(32) NOT NULL,
    target_device_id VARCHAR(64),
    action VARCHAR(64) NOT NULL,
    result VARCHAR(32) NOT NULL,
    details_json JSONB NOT NULL DEFAULT '{}'::jsonb,
    ip_address VARCHAR(64),
    created_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

CREATE INDEX IF NOT EXISTS idx_audit_logs_timestamp ON audit_logs(timestamp_ms DESC);
CREATE INDEX IF NOT EXISTS idx_audit_logs_actor ON audit_logs(actor_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_action ON audit_logs(action);

CREATE TABLE IF NOT EXISTS kms_metadata (
    meta_key VARCHAR(64) PRIMARY KEY,
    meta_value TEXT NOT NULL,
    updated_at TIMESTAMPTZ NOT NULL DEFAULT NOW()
);

INSERT INTO schema_migrations (version, name) VALUES (1, '001_initial_schema') ON CONFLICT (version) DO NOTHING;
)SQL";

        auto execRes = executeScript(migrationSql);
        if (!execRes.isOk()) {
            (void)rollbackTransaction();
            KMS_LOG_ERROR("Migration failed: " + execRes.error());
            return execRes;
        }
        KMS_LOG_INFO("Successfully applied PostgreSQL schema migration v1.");
    } else {
        KMS_LOG_INFO("PostgreSQL schema migration v1 already applied.");
    }

    // Migration 2: Soft-delete partial unique indexes on users (username & email)
    auto check2 = queryParams("SELECT version FROM schema_migrations WHERE version = 2;");
    if (!check2.ok || check2.rows.empty()) {
        std::string migration2Sql = R"SQL(
ALTER TABLE users DROP CONSTRAINT IF EXISTS users_username_key;
ALTER TABLE users DROP CONSTRAINT IF EXISTS users_email_key;
DROP INDEX IF EXISTS idx_users_username_active;
DROP INDEX IF EXISTS idx_users_email_active;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_username_active ON users (username) WHERE deleted = FALSE;
CREATE UNIQUE INDEX IF NOT EXISTS idx_users_email_active ON users (email) WHERE deleted = FALSE;
INSERT INTO schema_migrations (version, name) VALUES (2, '002_soft_delete_unique_partial_indexes') ON CONFLICT (version) DO NOTHING;
)SQL";
        auto exec2Res = executeScript(migration2Sql);
        if (!exec2Res.isOk()) {
            (void)rollbackTransaction();
            KMS_LOG_ERROR("Migration v2 failed: " + exec2Res.error());
            return exec2Res;
        }
        KMS_LOG_INFO("Successfully applied PostgreSQL schema migration v2 (soft delete partial unique indexes).");
    } else {
        KMS_LOG_INFO("PostgreSQL schema migration v2 already applied.");
    }

    // Migration 3: Repair schema objects present in 001_initial_schema.sql
    // but missing from databases bootstrapped by the embedded v1 path
    // (device_assignments table + lookup indexes). Fully idempotent.
    auto check3 = queryParams("SELECT version FROM schema_migrations WHERE version = 3;");
    if (!check3.ok || check3.rows.empty()) {
        std::string migration3Sql = R"SQL(
CREATE TABLE IF NOT EXISTS device_assignments (
    assignment_id VARCHAR(64) PRIMARY KEY,
    device_id VARCHAR(64) NOT NULL REFERENCES devices(device_id) ON DELETE CASCADE,
    user_id VARCHAR(64) NOT NULL REFERENCES users(user_id) ON DELETE CASCADE,
    assigned_by VARCHAR(64),
    assigned_at TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    unassigned_at TIMESTAMPTZ,
    is_active BOOLEAN NOT NULL DEFAULT TRUE
);
CREATE INDEX IF NOT EXISTS idx_device_assignments_user ON device_assignments(user_id);
CREATE INDEX IF NOT EXISTS idx_device_assignments_device ON device_assignments(device_id);
CREATE INDEX IF NOT EXISTS idx_users_reg_no ON users(registration_number);
CREATE INDEX IF NOT EXISTS idx_classes_course_code ON classes(course_code);
CREATE INDEX IF NOT EXISTS idx_classes_faculty ON classes(assigned_faculty_id);
CREATE INDEX IF NOT EXISTS idx_devices_hostname ON devices(hostname);
CREATE INDEX IF NOT EXISTS idx_devices_mac ON devices(mac_address);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_status ON monitoring_sessions(status);
CREATE INDEX IF NOT EXISTS idx_monitoring_sessions_class ON monitoring_sessions(class_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_actor ON audit_logs(actor_id);
CREATE INDEX IF NOT EXISTS idx_audit_logs_action ON audit_logs(action);
INSERT INTO schema_migrations (version, name) VALUES (3, '003_repair_missing_schema_objects') ON CONFLICT (version) DO NOTHING;
)SQL";
        auto exec3Res = executeScript(migration3Sql);
        if (!exec3Res.isOk()) {
            (void)rollbackTransaction();
            KMS_LOG_ERROR("Migration v3 failed: " + exec3Res.error());
            return exec3Res;
        }
        KMS_LOG_INFO("Successfully applied PostgreSQL schema migration v3 (repair missing schema objects).");
    } else {
        KMS_LOG_INFO("PostgreSQL schema migration v3 already applied.");
    }

    auto commitRes = commitTransaction();
    if (!commitRes.isOk()) {
        (void)rollbackTransaction();
        return commitRes;
    }

    return core::Result<void>::ok();
}

// User Operations
core::Result<void> PostgresClient::saveUser(const core::UserRecord& user) {
    std::string sql = R"SQL(
INSERT INTO users (
    user_id, username, password_hash, full_name, email, role, is_active,
    registration_number, employee_id, department, mac_address, ip_or_hostname,
    course_coordinator, assigned_class_id, assigned_class_name, assigned_device_id,
    must_change_password, revision, updated_at_ms, deleted, updated_at
) VALUES (
    $1, $2, $3, $4, $5, $6, $7,
    $8, $9, $10, $11, $12,
    $13, $14, $15, $16,
    $17, $18, $19, $20, NOW()
)
ON CONFLICT (user_id) DO UPDATE SET
    username = EXCLUDED.username,
    password_hash = EXCLUDED.password_hash,
    full_name = EXCLUDED.full_name,
    email = EXCLUDED.email,
    role = EXCLUDED.role,
    is_active = EXCLUDED.is_active,
    registration_number = EXCLUDED.registration_number,
    employee_id = EXCLUDED.employee_id,
    department = EXCLUDED.department,
    mac_address = EXCLUDED.mac_address,
    ip_or_hostname = EXCLUDED.ip_or_hostname,
    course_coordinator = EXCLUDED.course_coordinator,
    assigned_class_id = EXCLUDED.assigned_class_id,
    assigned_class_name = EXCLUDED.assigned_class_name,
    assigned_device_id = EXCLUDED.assigned_device_id,
    must_change_password = EXCLUDED.must_change_password,
    revision = EXCLUDED.revision,
    updated_at_ms = EXCLUDED.updated_at_ms,
    deleted = EXCLUDED.deleted,
    updated_at = NOW();
)SQL";

    std::vector<std::string> params = {
        user.userId,
        user.username,
        user.passwordHash,
        user.fullName,
        user.email,
        pgRoleToString(user.role),
        user.isActive ? "true" : "false",
        user.registrationNumber,
        user.employeeId,
        user.department,
        user.macAddress,
        user.ipOrHostname,
        user.courseCoordinator,
        user.assignedClassId,
        user.assignedClassName,
        user.assignedDeviceId,
        user.mustChangePassword ? "true" : "false",
        std::to_string(user.revision),
        std::to_string(user.updatedAtMs),
        user.deleted ? "true" : "false"
    };

    return executeParams(sql, params);
}

core::Result<void> PostgresClient::deleteUser(const core::UserId& userId) {
    return executeParams("UPDATE users SET deleted = TRUE, updated_at = NOW() WHERE user_id = $1;", {userId});
}

static core::UserRecord rowToUser(const PgRow& row) {
    core::UserRecord u;
    u.userId = row.get("user_id");
    u.username = row.get("username");
    u.passwordHash = row.get("password_hash");
    u.fullName = row.get("full_name");
    u.email = row.get("email");
    u.role = pgStringToRole(row.get("role"));
    u.isActive = row.getBool("is_active", true);
    u.registrationNumber = row.get("registration_number");
    u.employeeId = row.get("employee_id");
    u.department = row.get("department");
    u.macAddress = row.get("mac_address");
    u.ipOrHostname = row.get("ip_or_hostname");
    u.courseCoordinator = row.get("course_coordinator");
    u.assignedClassId = row.get("assigned_class_id");
    u.assignedClassName = row.get("assigned_class_name");
    u.assignedDeviceId = row.get("assigned_device_id");
    u.mustChangePassword = row.getBool("must_change_password", false);
    u.revision = static_cast<uint64_t>(row.getInt64("revision", 1));
    u.updatedAtMs = row.getInt64("updated_at_ms", 0);
    u.deleted = row.getBool("deleted", false);
    return u;
}

std::vector<core::UserRecord> PostgresClient::getAllUsers() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM users WHERE deleted = FALSE ORDER BY created_at ASC;");
    std::vector<core::UserRecord> users;
    for (const auto& r : res.rows) {
        users.push_back(rowToUser(r));
    }
    return users;
}

std::vector<core::UserRecord> PostgresClient::getUsersByRole(core::UserRole role) const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM users WHERE role = $1 AND deleted = FALSE ORDER BY created_at ASC;", {pgRoleToString(role)});
    std::vector<core::UserRecord> users;
    for (const auto& r : res.rows) {
        users.push_back(rowToUser(r));
    }
    return users;
}

std::optional<core::UserRecord> PostgresClient::getUserById(const core::UserId& userId, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM users WHERE user_id = $1 LIMIT 1;"
        : "SELECT * FROM users WHERE user_id = $1 AND deleted = FALSE LIMIT 1;";
    auto res = self->queryParams(sql, {userId});
    if (res.ok && !res.rows.empty()) {
        return rowToUser(res.rows.front());
    }
    return std::nullopt;
}

std::optional<core::UserRecord> PostgresClient::getUserByEmail(const std::string& email, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM users WHERE LOWER(email) = LOWER($1) LIMIT 1;"
        : "SELECT * FROM users WHERE LOWER(email) = LOWER($1) AND deleted = FALSE LIMIT 1;";
    auto res = self->queryParams(sql, {email});
    if (res.ok && !res.rows.empty()) {
        return rowToUser(res.rows.front());
    }
    return std::nullopt;
}

std::optional<core::UserRecord> PostgresClient::getUserByUsername(const std::string& username, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM users WHERE LOWER(username) = LOWER($1) LIMIT 1;"
        : "SELECT * FROM users WHERE LOWER(username) = LOWER($1) AND deleted = FALSE LIMIT 1;";
    auto res = self->queryParams(sql, {username});
    if (res.ok && !res.rows.empty()) {
        return rowToUser(res.rows.front());
    }
    return std::nullopt;
}

std::optional<core::UserRecord> PostgresClient::getUserByRegistrationNumber(const std::string& regNo, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM users WHERE LOWER(registration_number) = LOWER($1) LIMIT 1;"
        : "SELECT * FROM users WHERE LOWER(registration_number) = LOWER($1) AND deleted = FALSE LIMIT 1;";
    auto res = self->queryParams(sql, {regNo});
    if (res.ok && !res.rows.empty()) {
        return rowToUser(res.rows.front());
    }
    return std::nullopt;
}

// Class Operations
core::Result<void> PostgresClient::saveClass(const core::ClassRecord& classRec) {
    std::string sql = R"SQL(
INSERT INTO classes (
    class_id, course_code, course_name, section, academic_year, semester,
    assigned_faculty_id, assigned_faculty_email, assigned_faculty_name,
    lab_room, schedule_timing, enrolled_student_ids, revision, updated_at_ms, deleted, updated_at
) VALUES (
    $1, $2, $3, $4, $5, $6,
    $7, $8, $9,
    $10, $11, $12::text[], $13, $14, $15, NOW()
)
ON CONFLICT (class_id) DO UPDATE SET
    course_code = EXCLUDED.course_code,
    course_name = EXCLUDED.course_name,
    section = EXCLUDED.section,
    academic_year = EXCLUDED.academic_year,
    semester = EXCLUDED.semester,
    assigned_faculty_id = EXCLUDED.assigned_faculty_id,
    assigned_faculty_email = EXCLUDED.assigned_faculty_email,
    assigned_faculty_name = EXCLUDED.assigned_faculty_name,
    lab_room = EXCLUDED.lab_room,
    schedule_timing = EXCLUDED.schedule_timing,
    enrolled_student_ids = EXCLUDED.enrolled_student_ids,
    revision = EXCLUDED.revision,
    updated_at_ms = EXCLUDED.updated_at_ms,
    deleted = EXCLUDED.deleted,
    updated_at = NOW();
)SQL";

    std::string studentArray = "{";
    for (size_t i = 0; i < classRec.enrolledStudentIds.size(); ++i) {
        if (i > 0) studentArray += ",";
        studentArray += "\"" + classRec.enrolledStudentIds[i] + "\"";
    }
    studentArray += "}";

    std::vector<std::string> params = {
        classRec.classId,
        classRec.courseCode,
        classRec.courseName,
        classRec.section,
        classRec.academicYear,
        std::to_string(classRec.semester),
        classRec.assignedFacultyId,
        classRec.assignedFacultyEmail,
        classRec.assignedFacultyName,
        classRec.labRoom,
        classRec.scheduleTiming,
        studentArray,
        std::to_string(classRec.revision),
        std::to_string(classRec.updatedAtMs),
        classRec.deleted ? "true" : "false"
    };

    return executeParams(sql, params);
}

core::Result<void> PostgresClient::deleteClass(const core::ClassId& classId) {
    return executeParams("UPDATE classes SET deleted = TRUE, updated_at = NOW() WHERE class_id = $1;", {classId});
}

static core::ClassRecord rowToClass(const PgRow& row) {
    core::ClassRecord c;
    c.classId = row.get("class_id");
    c.courseCode = row.get("course_code");
    c.courseName = row.get("course_name");
    c.section = row.get("section", "Section A");
    c.academicYear = row.get("academic_year", "2026-2027");
    c.semester = static_cast<int>(row.getInt64("semester", 1));
    c.assignedFacultyId = row.get("assigned_faculty_id");
    c.assignedFacultyEmail = row.get("assigned_faculty_email");
    c.assignedFacultyName = row.get("assigned_faculty_name");
    c.labRoom = row.get("lab_room", "Main Lab");
    c.scheduleTiming = row.get("schedule_timing");
    c.revision = static_cast<uint64_t>(row.getInt64("revision", 1));
    c.updatedAtMs = row.getInt64("updated_at_ms", 0);
    c.deleted = row.getBool("deleted", false);

    std::string arr = row.get("enrolled_student_ids");
    if (!arr.empty() && arr.front() == '{' && arr.back() == '}') {
        std::string inner = arr.substr(1, arr.size() - 2);
        std::stringstream ss(inner);
        std::string item;
        while (std::getline(ss, item, ',')) {
            if (!item.empty() && item.front() == '"' && item.back() == '"') {
                item = item.substr(1, item.size() - 2);
            }
            if (!item.empty()) c.enrolledStudentIds.push_back(item);
        }
    }
    return c;
}

std::vector<core::ClassRecord> PostgresClient::getAllClasses(bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM classes ORDER BY course_code ASC;"
        : "SELECT * FROM classes WHERE deleted = FALSE ORDER BY course_code ASC;";
    auto res = self->queryParams(sql);
    std::vector<core::ClassRecord> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToClass(r));
    }
    return list;
}

std::vector<core::ClassRecord> PostgresClient::getClassesForFaculty(const std::string& facultyEmailOrId, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM classes WHERE (assigned_faculty_id = $1 OR LOWER(assigned_faculty_email) = LOWER($1)) ORDER BY course_code ASC;"
        : "SELECT * FROM classes WHERE (assigned_faculty_id = $1 OR LOWER(assigned_faculty_email) = LOWER($1)) AND deleted = FALSE ORDER BY course_code ASC;";
    auto res = self->queryParams(sql, {facultyEmailOrId});
    std::vector<core::ClassRecord> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToClass(r));
    }
    return list;
}

std::optional<core::ClassRecord> PostgresClient::getClassById(const core::ClassId& classId, bool includeDeleted) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string sql = includeDeleted
        ? "SELECT * FROM classes WHERE class_id = $1 LIMIT 1;"
        : "SELECT * FROM classes WHERE class_id = $1 AND deleted = FALSE LIMIT 1;";
    auto res = self->queryParams(sql, {classId});
    if (res.ok && !res.rows.empty()) {
        return rowToClass(res.rows.front());
    }
    return std::nullopt;
}

// Device Operations
core::Result<void> PostgresClient::saveDevice(const core::DeviceInfo& device) {
    std::string sql = R"SQL(
INSERT INTO devices (
    device_id, device_uuid, hostname, mac_addresses, mac_address, current_ip,
    os_type, platform, os_version, cpu_architecture, agent_version, status,
    capabilities_json, last_seen_at_ms, registered_at_ms, assigned_lab, assigned_seat,
    assigned_user_id, assigned_user_role, auth_token, provisioning_secret, revision,
    updated_at_ms, deleted, last_seen
) VALUES (
    $1, $2, $3, $4::text[], $5, $6,
    $7, $8, $9, $10, $11, $12,
    $13::jsonb, $14, $15, $16, $17,
    NULLIF($18, ''), $19, $20, $21, $22,
    $23, $24, NOW()
)
ON CONFLICT (device_id) DO UPDATE SET
    device_uuid = EXCLUDED.device_uuid,
    hostname = EXCLUDED.hostname,
    mac_addresses = EXCLUDED.mac_addresses,
    mac_address = EXCLUDED.mac_address,
    current_ip = EXCLUDED.current_ip,
    os_type = EXCLUDED.os_type,
    platform = EXCLUDED.platform,
    os_version = EXCLUDED.os_version,
    cpu_architecture = EXCLUDED.cpu_architecture,
    agent_version = EXCLUDED.agent_version,
    status = EXCLUDED.status,
    capabilities_json = EXCLUDED.capabilities_json,
    last_seen_at_ms = EXCLUDED.last_seen_at_ms,
    registered_at_ms = EXCLUDED.registered_at_ms,
    assigned_lab = EXCLUDED.assigned_lab,
    assigned_seat = EXCLUDED.assigned_seat,
    assigned_user_id = EXCLUDED.assigned_user_id,
    assigned_user_role = EXCLUDED.assigned_user_role,
    auth_token = EXCLUDED.auth_token,
    provisioning_secret = EXCLUDED.provisioning_secret,
    revision = EXCLUDED.revision,
    updated_at_ms = EXCLUDED.updated_at_ms,
    deleted = EXCLUDED.deleted,
    last_seen = NOW();
)SQL";

    std::string macArray = "{";
    for (size_t i = 0; i < device.macAddresses.size(); ++i) {
        if (i > 0) macArray += ",";
        macArray += "\"" + device.macAddresses[i] + "\"";
    }
    macArray += "}";

    core::json::Value caps(core::json::Object{});
    caps["canCaptureScreen"] = device.capabilities.canCaptureScreen;
    caps["canInjectKeyboard"] = device.capabilities.canInjectKeyboard;
    caps["canInjectMouse"] = device.capabilities.canInjectMouse;
    caps["canLockScreen"] = device.capabilities.canLockScreen;
    caps["canRestrictAppSwitching"] = device.capabilities.canRestrictAppSwitching;
    caps["canBlockClipboard"] = device.capabilities.canBlockClipboard;

    std::vector<std::string> params = {
        device.deviceId,
        device.deviceUuid.empty() ? device.deviceId : device.deviceUuid,
        device.hostname,
        macArray,
        device.macAddress,
        device.currentIpAddress,
        pgOsTypeToString(device.osType),
        device.platform.empty() ? "Windows" : device.platform,
        device.osVersion,
        device.cpuArchitecture,
        device.agentVersion,
        pgDeviceStatusToString(device.status),
        caps.serialize(),
        std::to_string(device.lastSeenAtMs),
        std::to_string(device.registeredAtMs),
        device.assignedLab,
        device.assignedSeat,
        device.assignedUserId.empty() ? device.currentUserId : device.assignedUserId,
        device.assignedUserRole,
        device.authToken,
        device.provisioningSecret,
        std::to_string(device.revision),
        std::to_string(device.updatedAtMs),
        device.deleted ? "true" : "false"
    };

    return executeParams(sql, params);
}

core::Result<void> PostgresClient::deleteDevice(const core::DeviceId& deviceId) {
    return executeParams("UPDATE devices SET deleted = TRUE, status = 'Disabled' WHERE device_id = $1 OR device_uuid = $1;", {deviceId});
}

static core::DeviceInfo rowToDevice(const PgRow& row) {
    core::DeviceInfo d;
    d.deviceId = row.get("device_id");
    d.deviceUuid = row.get("device_uuid", d.deviceId);
    d.hostname = row.get("hostname");
    d.macAddress = row.get("mac_address");
    d.currentIpAddress = row.get("current_ip");
    d.osType = pgStringToOsType(row.get("os_type"));
    d.platform = row.get("platform", "Windows");
    d.osVersion = row.get("os_version");
    d.cpuArchitecture = row.get("cpu_architecture");
    d.agentVersion = row.get("agent_version");
    d.status = pgStringToDeviceStatus(row.get("status"));
    d.lastSeenAtMs = row.getInt64("last_seen_at_ms", 0);
    d.registeredAtMs = row.getInt64("registered_at_ms", 0);
    d.assignedLab = row.get("assigned_lab");
    d.assignedSeat = row.get("assigned_seat");
    d.assignedUserId = row.get("assigned_user_id");
    d.currentUserId = d.assignedUserId;
    d.assignedUserRole = row.get("assigned_user_role");
    d.authToken = row.get("auth_token");
    d.provisioningSecret = row.get("provisioning_secret");
    d.revision = static_cast<uint64_t>(row.getInt64("revision", 1));
    d.updatedAtMs = row.getInt64("updated_at_ms", 0);
    d.deleted = row.getBool("deleted", false);

    std::string arr = row.get("mac_addresses");
    if (!arr.empty() && arr.front() == '{' && arr.back() == '}') {
        std::string inner = arr.substr(1, arr.size() - 2);
        std::stringstream ss(inner);
        std::string item;
        while (std::getline(ss, item, ',')) {
            if (!item.empty() && item.front() == '"' && item.back() == '"') {
                item = item.substr(1, item.size() - 2);
            }
            if (!item.empty()) d.macAddresses.push_back(item);
        }
    }
    if (d.macAddresses.empty() && !d.macAddress.empty()) {
        d.macAddresses.push_back(d.macAddress);
    }

    std::string capsJson = row.get("capabilities_json");
    if (!capsJson.empty()) {
        auto c = core::json::Value::parse(capsJson);
        if (c.isObject()) {
            d.capabilities.canCaptureScreen = c["canCaptureScreen"].asBool(true);
            d.capabilities.canInjectKeyboard = c["canInjectKeyboard"].asBool(true);
            d.capabilities.canInjectMouse = c["canInjectMouse"].asBool(true);
            d.capabilities.canLockScreen = c["canLockScreen"].asBool(true);
            d.capabilities.canRestrictAppSwitching = c["canRestrictAppSwitching"].asBool(true);
            d.capabilities.canBlockClipboard = c["canBlockClipboard"].asBool(true);
        }
    }
    return d;
}

std::vector<core::DeviceInfo> PostgresClient::getAllDevices() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM devices WHERE deleted = FALSE ORDER BY hostname ASC;");
    std::vector<core::DeviceInfo> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToDevice(r));
    }
    return list;
}

std::vector<core::DeviceInfo> PostgresClient::getOnlineDevices() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM devices WHERE status IN ('Online', 'InSession') AND deleted = FALSE ORDER BY hostname ASC;");
    std::vector<core::DeviceInfo> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToDevice(r));
    }
    return list;
}

std::vector<core::DeviceInfo> PostgresClient::getPendingDevices() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM devices WHERE status = 'PendingApproval' AND deleted = FALSE ORDER BY hostname ASC;");
    std::vector<core::DeviceInfo> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToDevice(r));
    }
    return list;
}

std::optional<core::DeviceInfo> PostgresClient::getDeviceById(const core::DeviceId& deviceId) const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM devices WHERE device_id = $1 LIMIT 1;", {deviceId});
    if (res.ok && !res.rows.empty()) {
        return rowToDevice(res.rows.front());
    }
    return std::nullopt;
}

std::optional<core::DeviceInfo> PostgresClient::getDeviceByUuid(const std::string& uuid) const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM devices WHERE device_uuid = $1 AND deleted = FALSE LIMIT 1;", {uuid});
    if (res.ok && !res.rows.empty()) {
        return rowToDevice(res.rows.front());
    }
    return std::nullopt;
}

// Session Operations
core::Result<void> PostgresClient::saveSession(const core::MonitoringSession& session) {
    std::string sql = R"SQL(
INSERT INTO monitoring_sessions (
    session_id, session_title, class_id, faculty_id, status,
    policy_json, start_time_ms, end_time_ms, participants_json
) VALUES (
    $1, $2, NULLIF($3, ''), NULLIF($4, ''), $5,
    $6::jsonb, $7, $8, $9::jsonb
)
ON CONFLICT (session_id) DO UPDATE SET
    session_title = EXCLUDED.session_title,
    class_id = EXCLUDED.class_id,
    faculty_id = EXCLUDED.faculty_id,
    status = EXCLUDED.status,
    policy_json = EXCLUDED.policy_json,
    start_time_ms = EXCLUDED.start_time_ms,
    end_time_ms = EXCLUDED.end_time_ms,
    participants_json = EXCLUDED.participants_json;
)SQL";

    core::json::Value pol(core::json::Object{});
    pol["screenMonitoringEnabled"] = session.policy.screenMonitoringEnabled;
    pol["screenMonitoringFps"] = session.policy.screenMonitoringFps;
    pol["remoteControl"] = (session.policy.remoteControl == core::PolicyPermission::Allow);
    pol["keyboardInput"] = (session.policy.keyboardInput == core::PolicyPermission::Allow);
    pol["mouseInput"] = (session.policy.mouseInput == core::PolicyPermission::Allow);
    pol["appSwitching"] = (session.policy.appSwitching == core::PolicyPermission::Allow);
    pol["clipboardAccess"] = (session.policy.clipboardAccess == core::PolicyPermission::Allow);
    pol["screenLock"] = (session.policy.screenLock == core::PolicyPermission::Allow);

    core::json::Value parts(core::json::Array{});
    for (const auto& p : session.participants) {
        core::json::Value pv(core::json::Object{});
        pv["studentId"] = p.studentId;
        pv["deviceId"] = p.deviceId;
        pv["ipAddress"] = p.ipAddress;
        pv["isConnected"] = p.isConnected;
        parts.push_back(pv);
    }

    auto startMs = std::chrono::duration_cast<std::chrono::milliseconds>(session.startTime.time_since_epoch()).count();
    auto endMs = std::chrono::duration_cast<std::chrono::milliseconds>(session.endTime.time_since_epoch()).count();

    std::vector<std::string> params = {
        session.sessionId,
        session.sessionTitle,
        session.classId,
        session.facultyId,
        sessionStatusToString(session.status),
        pol.serialize(),
        std::to_string(startMs),
        std::to_string(endMs),
        parts.serialize()
    };

    return executeParams(sql, params);
}

static core::MonitoringSession rowToSession(const PgRow& row) {
    core::MonitoringSession s;
    s.sessionId = row.get("session_id");
    s.sessionTitle = row.get("session_title");
    s.classId = row.get("class_id");
    s.facultyId = row.get("faculty_id");
    s.status = stringToSessionStatus(row.get("status"));
    int64_t startMs = row.getInt64("start_time_ms", 0);
    int64_t endMs = row.getInt64("end_time_ms", 0);
    s.startTime = core::Timestamp(std::chrono::milliseconds(startMs));
    s.endTime = core::Timestamp(std::chrono::milliseconds(endMs));

    std::string polStr = row.get("policy_json");
    if (!polStr.empty()) {
        auto polVal = core::json::Value::parse(polStr);
        if (polVal.isObject()) {
            s.policy.screenMonitoringEnabled = polVal["screenMonitoringEnabled"].asBool(true);
            s.policy.screenMonitoringFps = static_cast<int>(polVal["screenMonitoringFps"].asInt64(10));
            s.policy.remoteControl = polVal["remoteControl"].asBool(false) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            s.policy.keyboardInput = polVal["keyboardInput"].asBool(true) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            s.policy.mouseInput = polVal["mouseInput"].asBool(true) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            s.policy.appSwitching = polVal["appSwitching"].asBool(true) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            s.policy.clipboardAccess = polVal["clipboardAccess"].asBool(true) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
            s.policy.screenLock = polVal["screenLock"].asBool(false) ? core::PolicyPermission::Allow : core::PolicyPermission::Deny;
        }
    }

    std::string partsStr = row.get("participants_json");
    if (!partsStr.empty()) {
        auto partsVal = core::json::Value::parse(partsStr);
        if (partsVal.isArray()) {
            for (const auto& pv : partsVal.asArray()) {
                if (!pv.isObject()) continue;
                core::SessionParticipant p;
                p.studentId = pv["studentId"].asString();
                p.deviceId = pv["deviceId"].asString();
                p.ipAddress = pv["ipAddress"].asString();
                p.isConnected = pv["isConnected"].asBool(false);
                s.participants.push_back(p);
            }
        }
    }
    return s;
}

std::vector<core::MonitoringSession> PostgresClient::getAllSessions() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM monitoring_sessions ORDER BY created_at DESC;");
    std::vector<core::MonitoringSession> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToSession(r));
    }
    return list;
}

std::optional<core::MonitoringSession> PostgresClient::getSessionById(const core::SessionId& sessionId) const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM monitoring_sessions WHERE session_id = $1 LIMIT 1;", {sessionId});
    if (res.ok && !res.rows.empty()) {
        return rowToSession(res.rows.front());
    }
    return std::nullopt;
}

// Audit Operations
core::Result<void> PostgresClient::saveAuditEvent(const core::AuditEvent& event) {
    std::string logId = event.eventId.empty() ? core::DateTime::nowIso8601() : event.eventId;
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(event.timestamp.time_since_epoch()).count();
    if (ms <= 0) {
        ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::string sql = R"SQL(
INSERT INTO audit_logs (
    log_id, timestamp_ms, actor_id, actor_role, target_device_id,
    action, result, details_json, ip_address
) VALUES (
    $1, $2, $3, $4, $5, $6, $7, $8::jsonb, $9
)
ON CONFLICT (log_id) DO UPDATE SET
    timestamp_ms = EXCLUDED.timestamp_ms,
    actor_id = EXCLUDED.actor_id,
    actor_role = EXCLUDED.actor_role,
    target_device_id = EXCLUDED.target_device_id,
    action = EXCLUDED.action,
    result = EXCLUDED.result,
    details_json = EXCLUDED.details_json,
    ip_address = EXCLUDED.ip_address;
)SQL";

    std::string details = event.detailsJson.empty() ? "{}" : event.detailsJson;
    // details_json is JSONB: wrap non-JSON payloads instead of losing the
    // event to a cast error (e.g. plain-text messages from callers).
    {
        auto parsed = core::json::Value::parse(details);
        if (!parsed.isObject()) {
            core::json::Value wrapper(core::json::Object{});
            wrapper["message"] = details;
            details = wrapper.serialize();
        }
    }
    std::vector<std::string> params = {
        logId,
        std::to_string(ms),
        event.actorId,
        pgRoleToString(event.actorRole),
        event.targetDeviceId,
        event.action,
        event.outcome,
        details,
        event.ipAddress
    };

    return executeParams(sql, params);
}

static core::AuditEvent rowToAudit(const PgRow& row) {
    core::AuditEvent e;
    e.eventId = row.get("log_id");
    int64_t ms = row.getInt64("timestamp_ms", 0);
    e.timestamp = core::Timestamp(std::chrono::milliseconds(ms));
    e.actorId = row.get("actor_id");
    e.actorRole = pgStringToRole(row.get("actor_role"));
    e.targetDeviceId = row.get("target_device_id");
    e.action = row.get("action");
    e.outcome = row.get("result");
    e.detailsJson = row.get("details_json");
    e.ipAddress = row.get("ip_address");
    return e;
}

std::vector<core::AuditEvent> PostgresClient::getRecentAuditEvents(size_t limit) const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT * FROM audit_logs ORDER BY timestamp_ms DESC LIMIT $1;", {std::to_string(limit)});
    std::vector<core::AuditEvent> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToAudit(r));
    }
    return list;
}

std::vector<core::AuditEvent> PostgresClient::searchAuditEvents(const std::string& query) const {
    auto self = const_cast<PostgresClient*>(this);
    std::string pattern = "%" + query + "%";
    auto res = self->queryParams(
        "SELECT * FROM audit_logs WHERE action ILIKE $1 OR actor_id ILIKE $1 OR target_device_id ILIKE $1 ORDER BY timestamp_ms DESC LIMIT 100;",
        {pattern}
    );
    std::vector<core::AuditEvent> list;
    for (const auto& r : res.rows) {
        list.push_back(rowToAudit(r));
    }
    return list;
}

// Metadata Operations
uint64_t PostgresClient::getDatabaseVersion() const {
    auto self = const_cast<PostgresClient*>(this);
    auto res = self->queryParams("SELECT meta_value FROM kms_metadata WHERE meta_key = 'dbVersion' LIMIT 1;");
    if (res.ok && !res.rows.empty()) {
        try {
            return std::stoull(res.rows.front().get("meta_value"));
        } catch (...) {}
    }
    return 1;
}

core::Result<void> PostgresClient::setDatabaseVersion(uint64_t version) {
    std::string sql = R"SQL(
INSERT INTO kms_metadata (meta_key, meta_value, updated_at)
VALUES ('dbVersion', $1, NOW())
ON CONFLICT (meta_key) DO UPDATE SET meta_value = EXCLUDED.meta_value, updated_at = NOW();
)SQL";
    return executeParams(sql, {std::to_string(version)});
}

// Migration from JSON
core::Result<PostgresClient::MigrationStats> PostgresClient::migrateFromJson(const std::string& jsonFilePath) {
    MigrationStats stats;
    std::error_code ec;

    if (!fs::exists(jsonFilePath, ec)) {
        return core::Result<MigrationStats>::err("Source JSON database file not found: " + jsonFilePath);
    }

    // 1. Create timestamped backup of the original JSON database
    auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    stats.backupPath = jsonFilePath + ".migration." + std::to_string(nowMs) + ".bak";
    fs::copy_file(jsonFilePath, stats.backupPath, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        return core::Result<MigrationStats>::err("Failed to create migration backup file: " + ec.message());
    }
    KMS_LOG_INFO("Pre-migration backup preserved safely at: " + stats.backupPath);

    // 2. Read and parse source JSON database
    std::ifstream in(jsonFilePath, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return core::Result<MigrationStats>::err("Cannot open JSON file for reading: " + jsonFilePath);
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    auto root = core::json::Value::parse(content);
    if (!root.isObject()) {
        return core::Result<MigrationStats>::err("Source JSON database root is corrupt or not an object");
    }

    // 3. Ensure target PostgreSQL migrations are initialized
    auto migRes = runMigrations();
    if (!migRes.isOk()) {
        return core::Result<MigrationStats>::err("Failed to ensure PostgreSQL schema before migration: " + migRes.error());
    }

    // 4. Begin transactional migration
    auto txRes = beginTransaction();
    if (!txRes.isOk()) {
        return core::Result<MigrationStats>::err("Failed to begin transaction for migration: " + txRes.error());
    }

    try {
        // A. Migrate Users
        if (root.hasKey("users") && root["users"].isArray()) {
            for (const auto& uVal : root["users"].asArray()) {
                if (!uVal.isObject()) continue;
                core::UserRecord u;
                u.userId = uVal["userId"].asString();
                if (u.userId.empty()) continue;
                u.username = uVal["username"].asString();
                u.passwordHash = uVal["passwordHash"].asString();
                u.fullName = uVal["fullName"].asString();
                u.email = uVal["email"].asString();
                u.role = pgStringToRole(uVal["role"].asString());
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
                u.mustChangePassword = uVal["mustChangePassword"].asBool(false);
                u.revision = static_cast<uint64_t>(uVal["revision"].asInt64(1));
                u.updatedAtMs = uVal["updatedAtMs"].asInt64(0);
                u.deleted = uVal["deleted"].asBool(false);

                auto saveRes = saveUser(u);
                if (!saveRes.isOk()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Migration failed on user " + u.userId + ": " + saveRes.error());
                }
                stats.usersMigrated++;
            }
        }

        // B. Migrate Classes
        if (root.hasKey("classes") && root["classes"].isArray()) {
            for (const auto& cVal : root["classes"].asArray()) {
                if (!cVal.isObject()) continue;
                core::ClassRecord c;
                c.classId = cVal["classId"].asString();
                if (c.classId.empty()) continue;
                c.courseCode = cVal["courseCode"].asString();
                c.courseName = cVal["courseName"].asString();
                c.section = cVal["section"].asStringOr("Section A");
                c.academicYear = cVal["academicYear"].asStringOr("2026-2027");
                c.semester = cVal["semester"].asInt(1);
                c.assignedFacultyId = cVal["assignedFacultyId"].asStringOr("");
                c.assignedFacultyEmail = cVal["assignedFacultyEmail"].asStringOr("");
                c.assignedFacultyName = cVal["assignedFacultyName"].asStringOr("");
                c.labRoom = cVal["labRoom"].asStringOr("Main Lab");
                c.scheduleTiming = cVal["scheduleTiming"].asStringOr("");
                c.revision = static_cast<uint64_t>(cVal["revision"].asInt64(1));
                c.updatedAtMs = cVal["updatedAtMs"].asInt64(0);
                c.deleted = cVal["deleted"].asBool(false);

                if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                    for (const auto& sVal : cVal["enrolledStudentIds"].asArray()) {
                        if (sVal.isString()) c.enrolledStudentIds.push_back(sVal.asString());
                    }
                }

                auto saveRes = saveClass(c);
                if (!saveRes.isOk()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Migration failed on class " + c.classId + ": " + saveRes.error());
                }
                stats.classesMigrated++;
            }
        }

        // C. Migrate Devices
        if (root.hasKey("devices") && root["devices"].isArray()) {
            for (const auto& dVal : root["devices"].asArray()) {
                if (!dVal.isObject()) continue;
                core::DeviceInfo d;
                d.deviceId = dVal["deviceId"].asString();
                if (d.deviceId.empty()) continue;
                d.deviceUuid = dVal["deviceUuid"].asStringOr(d.deviceId);
                d.hostname = dVal["hostname"].asString();
                d.macAddress = dVal["macAddress"].asString();
                d.currentIpAddress = dVal["ipAddress"].asStringOr(dVal["currentIpAddress"].asStringOr(""));
                d.osType = pgStringToOsType(dVal["osType"].asString());
                d.platform = dVal["platform"].asStringOr("Windows");
                d.osVersion = dVal["osVersion"].asStringOr("");
                d.cpuArchitecture = dVal["cpuArchitecture"].asStringOr("");
                d.agentVersion = dVal["agentVersion"].asStringOr("");
                d.status = pgStringToDeviceStatus(dVal["status"].asString());
                d.lastSeenAtMs = dVal["lastSeenAtMs"].asInt64(0);
                d.registeredAtMs = dVal["registeredAtMs"].asInt64(0);
                d.assignedLab = dVal["assignedLab"].asStringOr("");
                d.assignedSeat = dVal["assignedSeat"].asStringOr("");
                d.assignedUserId = dVal["assignedUserId"].asStringOr(dVal["currentUserId"].asStringOr(""));
                d.currentUserId = d.assignedUserId;
                d.assignedUserRole = dVal["assignedUserRole"].asStringOr("");
                d.authToken = dVal["authToken"].asStringOr("");
                d.provisioningSecret = dVal["provisioningSecret"].asStringOr("");
                d.revision = static_cast<uint64_t>(dVal["revision"].asInt64(1));
                d.updatedAtMs = dVal["updatedAtMs"].asInt64(0);
                d.deleted = dVal["deleted"].asBool(false);

                if (dVal.hasKey("macAddresses") && dVal["macAddresses"].isArray()) {
                    for (const auto& mVal : dVal["macAddresses"].asArray()) {
                        if (mVal.isString()) d.macAddresses.push_back(mVal.asString());
                    }
                }
                if (d.macAddresses.empty() && !d.macAddress.empty()) {
                    d.macAddresses.push_back(d.macAddress);
                }

                auto saveRes = saveDevice(d);
                if (!saveRes.isOk()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Migration failed on device " + d.deviceId + ": " + saveRes.error());
                }
                stats.devicesMigrated++;
            }
        }

        // D. Migrate Sessions (accept both the JSON-DB shape written by
        // DatabaseManager: int status + startTimeMs/endTimeMs + participants
        // array, and the string-status shape written by exportToJson).
        if (root.hasKey("sessions") && root["sessions"].isArray()) {
            for (const auto& sVal : root["sessions"].asArray()) {
                if (!sVal.isObject()) continue;
                core::MonitoringSession s;
                s.sessionId = sVal["sessionId"].asString();
                if (s.sessionId.empty()) continue;
                s.sessionTitle = sVal["sessionTitle"].asString();
                s.classId = sVal["classId"].asString();
                s.facultyId = sVal["facultyId"].asString();
                if (sVal["status"].isNumber()) {
                    int64_t st = sVal["status"].asInt64(0);
                    if (st < 0 || st > 4) st = 0;
                    s.status = static_cast<core::SessionStatus>(st);
                } else {
                    s.status = stringToSessionStatus(sVal["status"].asString());
                }
                int64_t startMs = sVal["startTimeMs"].asInt64(0);
                int64_t endMs = sVal["endTimeMs"].asInt64(0);
                s.startTime = core::Timestamp(std::chrono::milliseconds(startMs));
                s.endTime = core::Timestamp(std::chrono::milliseconds(endMs));
                if (sVal.hasKey("participants") && sVal["participants"].isArray()) {
                    for (const auto& pVal : sVal["participants"].asArray()) {
                        if (!pVal.isObject()) continue;
                        core::SessionParticipant p;
                        p.studentId = pVal["studentId"].asString();
                        p.deviceId = pVal["deviceId"].asString();
                        p.ipAddress = pVal["ipAddress"].asString();
                        p.isConnected = pVal["isConnected"].asBool(false);
                        p.isScreenSharing = pVal["isScreenSharing"].asBool(false);
                        p.joinedAt = core::Timestamp(std::chrono::milliseconds(pVal["joinedAtMs"].asInt64(0)));
                        if (!p.studentId.empty()) s.participants.push_back(p);
                    }
                }
                auto saveRes = saveSession(s);
                if (!saveRes.isOk()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Migration failed on session " + s.sessionId + ": " + saveRes.error());
                }
                stats.sessionsMigrated++;
            }
        }

        // E. Migrate Audit Events (best-effort within the migration: a single
        // bad event must not fail the whole migration, but failures are
        // counted out and logged instead of silently counted as migrated).
        if (root.hasKey("auditEvents") && root["auditEvents"].isArray()) {
            for (const auto& aVal : root["auditEvents"].asArray()) {
                if (!aVal.isObject()) continue;
                core::AuditEvent a;
                a.eventId = aVal["eventId"].asString();
                a.actorId = aVal["actorId"].asString();
                a.actorRole = pgStringToRole(aVal["actorRole"].asString());
                a.targetDeviceId = aVal["targetDeviceId"].asString();
                a.action = aVal["action"].asString();
                a.outcome = aVal["outcome"].asString();
                a.detailsJson = aVal["detailsJson"].asStringOr("{}");
                a.ipAddress = aVal["ipAddress"].asString();
                int64_t tsMs = aVal["timestampMs"].asInt64(0);
                if (tsMs > 0) a.timestamp = core::Timestamp(std::chrono::milliseconds(tsMs));
                auto auditRes = saveAuditEvent(a);
                if (!auditRes.isOk()) {
                    KMS_LOG_WARN("Migration skipped audit event " + a.eventId + ": " + auditRes.error());
                    continue;
                }
                stats.auditLogsMigrated++;
            }
        }

        // F. Set database version from JSON metadata
        if (root.hasKey("dbVersion")) {
            auto verRes = setDatabaseVersion(static_cast<uint64_t>(root["dbVersion"].asInt64(1)));
            if (!verRes.isOk()) {
                (void)rollbackTransaction();
                return core::Result<MigrationStats>::err("Migration failed to persist database version: " + verRes.error());
            }
        }

        // G. Post-migration record-level validation: verify stable identifiers and critical fields from PostgreSQL
        if (root.hasKey("users") && root["users"].isArray()) {
            for (const auto& uVal : root["users"].asArray()) {
                if (!uVal.isObject()) continue;
                std::string uId = uVal["userId"].asString();
                if (uId.empty()) continue;
                auto pgU = getUserById(uId, true);
                if (!pgU.has_value() || pgU->username != uVal["username"].asString() || pgU->email != uVal["email"].asString()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Post-migration record validation failed for user " + uId);
                }
            }
        }
        if (root.hasKey("classes") && root["classes"].isArray()) {
            for (const auto& cVal : root["classes"].asArray()) {
                if (!cVal.isObject()) continue;
                std::string cId = cVal["classId"].asString();
                if (cId.empty()) continue;
                auto pgC = getClassById(cId, true);
                if (!pgC.has_value() || pgC->courseCode != cVal["courseCode"].asString()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Post-migration record validation failed for class " + cId);
                }
            }
        }
        if (root.hasKey("devices") && root["devices"].isArray()) {
            for (const auto& dVal : root["devices"].asArray()) {
                if (!dVal.isObject()) continue;
                std::string dId = dVal["deviceId"].asString();
                if (dId.empty()) continue;
                auto pgD = getDeviceById(dId);
                if (!pgD.has_value() || pgD->hostname != dVal["hostname"].asString()) {
                    (void)rollbackTransaction();
                    return core::Result<MigrationStats>::err("Post-migration record validation failed for device " + dId);
                }
            }
        }

        auto commitRes = commitTransaction();
        if (!commitRes.isOk()) {
            (void)rollbackTransaction();
            return core::Result<MigrationStats>::err("Failed to commit PostgreSQL migration transaction: " + commitRes.error());
        }

        KMS_LOG_INFO("Successfully migrated JSON database to PostgreSQL: Users=" + std::to_string(stats.usersMigrated) +
                     ", Classes=" + std::to_string(stats.classesMigrated) +
                     ", Devices=" + std::to_string(stats.devicesMigrated) +
                     ", Sessions=" + std::to_string(stats.sessionsMigrated) +
                     ", Audit=" + std::to_string(stats.auditLogsMigrated));

        return core::Result<MigrationStats>::ok(stats);

    } catch (const std::exception& e) {
        (void)rollbackTransaction();
        return core::Result<MigrationStats>::err("Exception during database migration: " + std::string(e.what()));
    }
}

core::Result<void> PostgresClient::exportToJson(const std::string& targetJsonPath) const {
    core::json::Value root(core::json::Object{});
    core::json::Value meta(core::json::Object{});
    meta["version"] = "1.0.0";
    meta["dbVersion"] = static_cast<int64_t>(getDatabaseVersion());
    meta["format"] = "kms-database";
    meta["lastUpdated"] = core::DateTime::nowIso8601();
    meta["exportedFrom"] = "PostgreSQL 16 Authoritative";
    root["metadata"] = meta;

    // Users
    auto users = getAllUsers();
    core::json::Value uArr(core::json::Array{});
    for (const auto& u : users) {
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
        uArr.push_back(uObj);
    }
    root["users"] = uArr;

    // Classes
    auto classes = getAllClasses(false);
    core::json::Value cArr(core::json::Array{});
    for (const auto& c : classes) {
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
        for (const auto& s : c.enrolledStudentIds) stArr.push_back(core::json::Value(s));
        cObj["enrolledStudentIds"] = stArr;
        cArr.push_back(cObj);
    }
    root["classes"] = cArr;

    // Devices
    auto devices = getAllDevices();
    core::json::Value dArr(core::json::Array{});
    for (const auto& d : devices) {
        core::json::Value dObj(core::json::Object{});
        dObj["deviceId"] = d.deviceId;
        dObj["deviceUuid"] = d.deviceUuid;
        dObj["hostname"] = d.hostname;
        dObj["macAddress"] = d.macAddress;
        dObj["currentIpAddress"] = d.currentIpAddress;
        dObj["osType"] = std::string(core::osTypeToString(d.osType));
        dObj["platform"] = d.platform;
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
        dObj["revision"] = static_cast<int64_t>(d.revision);
        dObj["updatedAtMs"] = d.updatedAtMs;
        dObj["deleted"] = d.deleted;
        core::json::Value macArr(core::json::Array{});
        for (const auto& m : d.macAddresses) macArr.push_back(core::json::Value(m));
        dObj["macAddresses"] = macArr;
        dArr.push_back(dObj);
    }
    root["devices"] = dArr;

    // Sessions
    auto sessions = getAllSessions();
    core::json::Value sArr(core::json::Array{});
    for (const auto& s : sessions) {
        core::json::Value sObj(core::json::Object{});
        sObj["sessionId"] = s.sessionId;
        sObj["sessionTitle"] = s.sessionTitle;
        sObj["classId"] = s.classId;
        sObj["facultyId"] = s.facultyId;
        sObj["status"] = static_cast<int>(s.status);
        sArr.push_back(sObj);
    }
    root["sessions"] = sArr;

    // Audit
    auto audits = getRecentAuditEvents(500);
    core::json::Value aArr(core::json::Array{});
    for (const auto& a : audits) {
        core::json::Value aObj(core::json::Object{});
        aObj["eventId"] = a.eventId;
        aObj["actorId"] = a.actorId;
        aObj["actorRole"] = std::string(core::roleToString(a.actorRole));
        aObj["action"] = a.action;
        aObj["outcome"] = a.outcome;
        aObj["detailsJson"] = a.detailsJson;
        aObj["targetDeviceId"] = a.targetDeviceId;
        aObj["ipAddress"] = a.ipAddress;
        aArr.push_back(aObj);
    }
    root["auditEvents"] = aArr;

    std::ofstream out(targetJsonPath, std::ios::trunc | std::ios::binary);
    if (!out.is_open()) {
        return core::Result<void>::err("Failed to open file for export: " + targetJsonPath);
    }
    out << root.serialize();
    out.close();
    return core::Result<void>::ok();
}

bool TestDatabaseSafety::isDesignatedTestDatabase(const std::string& dbName) {
    // Must not be empty, and must fit within PostgreSQL identifier limits (1-63 chars)
    if (dbName.empty() || dbName.size() < 3 || dbName.size() > 63) {
        return false;
    }

    // Must consist solely of valid PostgreSQL unquoted identifier characters [A-Za-z0-9_]
    for (char c : dbName) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
            return false;
        }
    }

    std::string lower = dbName;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    // 1. Prohibited Substring Filter:
    // Any database containing substrings associated with production, live, archive, analytics,
    // customer data, development, staging, or system databases is strictly and unconditionally refused.
    // This protects databases like "production_test_archive", "contest_analytics", "customer_data", etc.
    static const char* const kProhibitedSubstrings[] = {
        "prod", "production",
        "live",
        "archive",
        "analytics",
        "customer",
        "client",
        "dev", "development",
        "stage", "staging",
        "corp", "internal",
        "kms_db",
        "postgres",
        "template"
    };
    for (const char* p : kProhibitedSubstrings) {
        if (lower.find(p) != std::string::npos) {
            return false;
        }
    }

    // 2. Operator Allowlist Check via KMS_TEST_DB_ALLOWLIST
    // Comma-separated list of exact database names explicitly vetted by operator
    // (still subject to the prohibited substring filter above).
    const char* allowlistEnv = std::getenv("KMS_TEST_DB_ALLOWLIST");
    if (allowlistEnv && std::strlen(allowlistEnv) > 0) {
        std::string listStr = allowlistEnv;
        std::stringstream ss(listStr);
        std::string item;
        while (std::getline(ss, item, ',')) {
            size_t first = item.find_first_not_of(" \t\r\n");
            size_t last = item.find_last_not_of(" \t\r\n");
            if (first != std::string::npos && last != std::string::npos) {
                std::string trimmed = item.substr(first, last - first + 1);
                for (char& tc : trimmed) {
                    tc = static_cast<char>(std::tolower(static_cast<unsigned char>(tc)));
                }
                if (lower == trimmed) {
                    return true;
                }
            }
        }
    }

    // 3. Strict Designated Test Naming Convention:
    // Substring matching for "test" is prohibited to avoid matching words like "contest", "attest", etc.
    // Must match one of the explicit patterns:
    // A. Approved standard designated names:
    static const char* const kApprovedExactNames[] = {
        "kms_test",
        "kms_test_db",
        "kms_unit_test",
        "kms_integration_test",
        "kms_e2e_test"
    };
    for (const char* exact : kApprovedExactNames) {
        if (lower == exact) {
            return true;
        }
    }

    // B. Strict prefix: "kms_test_"
    if (lower.rfind("kms_test_", 0) == 0) {
        return true;
    }

    // C. Strict suffix: "_test_db" or "_test"
    // The "test" portion MUST be preceded by an underscore delimiter to prevent matching
    // words like "contest" or "protest".
    if (lower.size() >= 8 && lower.rfind("_test_db") == (lower.size() - 8)) {
        return true;
    }
    if (lower.size() >= 5 && lower.rfind("_test") == (lower.size() - 5)) {
        return true;
    }

    return false;
}

bool TestDatabaseSafety::validateOrRefuseDestructiveCleanup(
    const PostgresConfig& config, std::string& outReason) {
    if (config.dbName.empty()) {
        outReason = "Destructive cleanup refused: Database name is empty or not configured.";
        return false;
    }

    if (!isDesignatedTestDatabase(config.dbName)) {
        outReason = "Database '" + config.dbName + "' is NOT a designated test database under strict naming policy (destructive cleanup refused to protect regular application data).";
        return false;
    }

    const char* allowEnv = std::getenv("KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP");
    if (!allowEnv || (std::string(allowEnv) != "1" && std::string(allowEnv) != "true")) {
        outReason = "Destructive cleanup refused: KMS_ALLOW_DESTRUCTIVE_TEST_CLEANUP=1 must be explicitly set alongside a valid test database.";
        return false;
    }

    outReason = "OK";
    return true;
}

} // namespace kms::db
