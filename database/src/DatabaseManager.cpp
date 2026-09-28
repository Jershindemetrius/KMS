#define _CRT_SECURE_NO_WARNINGS
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/DateTime.hpp"
#include "core/logging/Logger.hpp"

#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <chrono>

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

    std::string tempPath = path + ".tmp";
    std::string bakPath = path + ".bak";
    std::error_code ec;

    // 1. Maintain .bak copy if primary file exists
    if (fs::exists(path, ec)) {
        fs::copy_file(path, bakPath, fs::copy_options::overwrite_existing, ec);
    }

    // 2. Write full payload to temporary file
    {
        std::ofstream tempFile(tempPath, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!tempFile.is_open()) {
            return core::Result<void>::err("Failed to open temp database file for writing: " + tempPath);
        }
        tempFile.write(jsonStr.data(), static_cast<std::streamsize>(jsonStr.size()));
        tempFile.flush();
    }

    // 3. Atomically overwrite primary file using copy_file with retry
    bool committed = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        ec.clear();
        fs::copy_file(tempPath, path, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            committed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    // 4. Fallback to direct file stream write if copy_file had a transient NTFS access violation
    if (!committed) {
        for (int attempt = 0; attempt < 5; ++attempt) {
            std::ofstream direct(path, std::ios::out | std::ios::trunc | std::ios::binary);
            if (direct.is_open()) {
                direct.write(jsonStr.data(), static_cast<std::streamsize>(jsonStr.size()));
                direct.flush();
                committed = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    // 5. Clean up temporary file
    fs::remove(tempPath, ec);

    if (!committed) {
        return core::Result<void>::err("Failed to commit database file to: " + path + " (" + ec.message() + ")");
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
    if (!dbFilePath.empty()) {
        m_config.filePath = dbFilePath;
    } else if (m_config.filePath == "data/kms_database.json" || m_config.filePath.empty()) {
        m_config.filePath = resolveSafeDatabasePath("");
    }

    if (m_initialized) {
        return core::Result<void>::ok();
    }

    auto loadRes = loadFromDisk_locked();
    if (!loadRes.isOk()) {
        KMS_LOG_WARN("Could not load database from disk (" + loadRes.error() + "). Creating fresh database file.");
        (void)seedInitialDataIfEmpty_locked();
        (void)saveToDisk_locked();
    } else if (m_users.empty()) {
        (void)seedInitialDataIfEmpty_locked();
        (void)saveToDisk_locked();
    }

    m_initialized = true;
    m_connected = true;
    KMS_LOG_INFO("KMS Database Engine initialized at: " + m_config.filePath + " (Users: " + std::to_string(m_users.size()) + ", Classes: " + std::to_string(m_classes.size()) + ", Devices: " + std::to_string(m_devices.size()) + ")");
    return core::Result<void>::ok();
}

core::Result<void> DatabaseManager::connect() {
    return initialize();
}

void DatabaseManager::disconnect() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_connected) {
        (void)saveToDisk_locked();
        m_connected = false;
        KMS_LOG_INFO("KMS Database Engine disconnected and flushed to disk.");
    }
}

bool DatabaseManager::isConnected() const noexcept {
    return m_connected;
}

core::Result<void> DatabaseManager::runMigrations() {
    KMS_LOG_INFO("Executing database migrations: v1.0.0 JSON persistent storage ready.");
    return core::Result<void>::ok();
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
    m_devices.clear();
    m_auditEvents.clear();
    m_sessions.clear();
    (void)saveToDisk_locked();
}

core::Result<void> DatabaseManager::seedInitialDataIfEmpty() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return seedInitialDataIfEmpty_locked();
}

core::Result<void> DatabaseManager::seedInitialDataIfEmpty_locked() {
    if (m_users.empty()) {
        core::UserRecord admin;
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
        KMS_LOG_INFO("Database seeded master administrator (admin@karunya.edu / admin123)");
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
            fs::copy_file(bakPath, path, fs::copy_options::overwrite_existing, ec);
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
    if (content.empty()) {
        return core::Result<void>::err("Database file is empty: " + path);
    }

    core::json::Value root = core::json::Value::parse(content);
    if (!root.isObject()) {
        return core::Result<void>::err("Corrupted database format: root is not an object");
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
            d.hostname = dVal["hostname"].asString();
            d.currentIpAddress = dVal["currentIpAddress"].asString();
            d.osType = stringToOsType(dVal["osType"].asString());
            d.osVersion = dVal["osVersion"].asString();
            d.cpuArchitecture = dVal["cpuArchitecture"].asString();
            d.agentVersion = dVal["agentVersion"].asString();
            d.status = stringToDeviceStatus(dVal["status"].asString());
            d.assignedSeat = dVal["assignedSeat"].asString();
            d.authToken = dVal["authToken"].asStringOr("");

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

    KMS_LOG_INFO("Successfully loaded database from: " + path);
    return core::Result<void>::ok();
}

core::Result<void> DatabaseManager::commitCandidateState_locked(
    std::map<core::UserId, core::UserRecord> users,
    std::map<core::ClassId, core::ClassRecord> classes,
    std::map<core::DeviceId, core::DeviceInfo> devices,
    uint64_t candidateVersion) {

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
        dObj["hostname"] = d.hostname;
        dObj["currentIpAddress"] = d.currentIpAddress;
        dObj["osType"] = std::string(core::osTypeToString(d.osType));
        dObj["osVersion"] = d.osVersion;
        dObj["cpuArchitecture"] = d.cpuArchitecture;
        dObj["agentVersion"] = d.agentVersion;
        dObj["status"] = std::string(core::deviceStatusToString(d.status));
        dObj["assignedSeat"] = d.assignedSeat;
        dObj["authToken"] = d.authToken;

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
    return commitCandidateState_locked(m_users, m_classes, m_devices, m_dbVersion);
}

core::Result<void> DatabaseManager::saveToDisk() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return saveToDisk_locked();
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
        if (u.revision <= itCandidate->second.revision) {
            u.revision = itCandidate->second.revision + 1;
        }
    } else {
        if (u.revision == 0) u.revision = 1;
    }
    u.deleted = false;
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
    u.deleted = true;
    u.revision += 1;
    u.updatedAtMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());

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

std::optional<core::UserRecord> DatabaseManager::getUserById(const core::UserId& userId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_users.find(userId);
    if (it != m_users.end() && !it->second.deleted) return it->second;
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByEmail(const std::string& email) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && core::iequals(u.email, email)) return u;
    }
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByUsername(const std::string& username) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && (core::iequals(u.username, username) || core::iequals(u.email, username))) return u;
    }
    return std::nullopt;
}

std::optional<core::UserRecord> DatabaseManager::getUserByRegistrationNumber(const std::string& regNo) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, u] : m_users) {
        if (!u.deleted && !u.registrationNumber.empty() && core::iequals(u.registrationNumber, regNo)) return u;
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
    candidateClasses[classRec.classId] = classRec;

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
    candidateClasses.erase(it);

    // 3. Commit candidate state atomically
    return commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
}

std::vector<core::ClassRecord> DatabaseManager::getAllClasses() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::ClassRecord> list;
    list.reserve(m_classes.size());
    for (const auto& [_, c] : m_classes) {
        list.push_back(c);
    }
    return list;
}

std::vector<core::ClassRecord> DatabaseManager::getClassesForFaculty(const std::string& facultyEmailOrId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::ClassRecord> list;
    for (const auto& [_, c] : m_classes) {
        if (c.assignedFacultyId == facultyEmailOrId ||
            core::iequals(c.assignedFacultyEmail, facultyEmailOrId)) {
            list.push_back(c);
        }
    }
    return list;
}

std::optional<core::ClassRecord> DatabaseManager::getClassById(const core::ClassId& classId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it != m_classes.end()) return it->second;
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

    // Transactional mutation:
    // 1. Create candidate state
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;

    // 2. Apply mutation to candidate
    auto it = candidateDevices.find(deviceId);
    if (it == candidateDevices.end()) {
        return core::Result<void>::ok();
    }
    candidateDevices.erase(it);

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
    m_auditEvents.push_back(event);
    if (m_auditEvents.size() > 5000) {
        m_auditEvents.erase(m_auditEvents.begin(), m_auditEvents.begin() + 1000);
    }
    (void)saveToDisk_locked();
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


std::string DatabaseManager::exportFullDatabaseJson() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    core::json::Value root(core::json::Object{});

    // Metadata
    core::json::Value meta(core::json::Object{});
    meta["version"] = "1.0.0";
    meta["dbVersion"] = static_cast<int64_t>(m_dbVersion);
    meta["format"] = "kms-database";
    meta["lastUpdated"] = core::DateTime::nowIso8601();
    meta["usersCount"] = static_cast<int>(m_users.size());
    meta["classesCount"] = static_cast<int>(m_classes.size());
    meta["devicesCount"] = static_cast<int>(m_devices.size());
    root["metadata"] = meta;

    // Users
    core::json::Value usersArr(core::json::Array{});
    for (const auto& [_, u] : m_users) {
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
        // Multi-server campus auth requires replicating salted Argon2id passwordHash strictly across
        // authenticated peer KMS nodes (authorized via X-KMS-Sync-Token) so users can authenticate locally
        // across any campus lab node offline.
        // It is NEVER logged, NEVER sent to client browsers, and NEVER exposed via client REST APIs.
        // Plaintext dobPassword is completely excluded and never exported.
        uObj["revision"] = static_cast<int64_t>(u.revision);
        uObj["updatedAtMs"] = u.updatedAtMs;
        uObj["deleted"] = u.deleted;
        usersArr.push_back(uObj);
    }
    root["users"] = usersArr;

    // Classes
    core::json::Value classesArr(core::json::Array{});
    for (const auto& [_, c] : m_classes) {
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

        core::json::Value stArr(core::json::Array{});
        for (const auto& s : c.enrolledStudentIds) {
            stArr.push_back(core::json::Value(s));
        }
        cObj["enrolledStudentIds"] = stArr;
        classesArr.push_back(cObj);
    }
    root["classes"] = classesArr;

    // Devices
    core::json::Value devArr(core::json::Array{});
    for (const auto& [_, d] : m_devices) {
        core::json::Value dObj(core::json::Object{});
        dObj["deviceId"] = d.deviceId;
        dObj["hostname"] = d.hostname;
        dObj["currentIpAddress"] = d.currentIpAddress;
        dObj["osType"] = d.osType == core::OperatingSystemType::Windows ? "Windows" : (d.osType == core::OperatingSystemType::MacOS ? "MacOS" : "Linux");
        dObj["osVersion"] = d.osVersion;
        dObj["cpuArchitecture"] = d.cpuArchitecture;
        dObj["agentVersion"] = d.agentVersion;
        dObj["status"] = d.status == core::DeviceStatus::Online ? "Online" : (d.status == core::DeviceStatus::Approved ? "Approved" : "PendingApproval");
        dObj["assignedSeat"] = d.assignedSeat;

        core::json::Value macArr(core::json::Array{});
        for (const auto& m : d.macAddresses) {
            macArr.push_back(core::json::Value(m));
        }
        dObj["macAddresses"] = macArr;
        devArr.push_back(dObj);
    }
    root["devices"] = devArr;

    return root.serialize();
}

core::Result<int> DatabaseManager::mergeDatabaseJson(std::string_view jsonStr) {
    std::lock_guard<std::mutex> lock(m_mutex);
    core::json::Value root = core::json::Value::parse(jsonStr);
    if (!root.isObject()) {
        return core::Result<int>::err("Invalid database JSON payload");
    }

    // 1. Create candidate state for atomic commit
    auto candidateUsers = m_users;
    auto candidateClasses = m_classes;
    auto candidateDevices = m_devices;
    int changesCount = 0;

    // 2. Merge Users into candidate
    if (root.hasKey("users") && root["users"].isArray()) {
        for (const auto& uVal : root["users"].asArray()) {
            if (!uVal.isObject()) continue;
            std::string uId = uVal["userId"].asString();
            if (uId.empty()) continue;

            core::UserRecord u;
            u.userId = uId;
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

            u.dobPassword.clear();

            u.mustChangePassword = uVal["mustChangePassword"].asBool(false);
            u.revision = static_cast<uint64_t>(uVal["revision"].asInt64(1));
            u.updatedAtMs = uVal["updatedAtMs"].asInt64(0);
            u.deleted = uVal["deleted"].asBool(false);

            auto it = candidateUsers.find(uId);
            if (it == candidateUsers.end()) {
                candidateUsers[uId] = u;
                changesCount++;
            } else {
                // Conflict Resolution: revision -> updatedAtMs tie-break
                bool incomingIsNewer = (u.revision > it->second.revision) ||
                    (u.revision == it->second.revision && u.updatedAtMs > it->second.updatedAtMs);

                // Tombstone protection: A deleted entity cannot be resurrected by lower or equal revision
                if (it->second.deleted && !u.deleted && u.revision <= it->second.revision) {
                    incomingIsNewer = false;
                }

                if (incomingIsNewer) {
                    it->second = u;
                    changesCount++;
                }
            }
        }
    }

    // 3. Merge Classes into candidate
    if (root.hasKey("classes") && root["classes"].isArray()) {
        for (const auto& cVal : root["classes"].asArray()) {
            if (!cVal.isObject()) continue;
            std::string cId = cVal["classId"].asString();
            if (cId.empty()) continue;

            core::ClassRecord c;
            c.classId = cId;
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

            if (cVal.hasKey("enrolledStudentIds") && cVal["enrolledStudentIds"].isArray()) {
                for (const auto& sVal : cVal["enrolledStudentIds"].asArray()) {
                    if (sVal.isString()) {
                        c.enrolledStudentIds.push_back(sVal.asString());
                    }
                }
            }

            auto it = candidateClasses.find(cId);
            if (it == candidateClasses.end()) {
                candidateClasses[cId] = c;
                changesCount++;
            } else {
                // Deep comparison to avoid no-op version increments
                bool changed = (it->second.courseCode != c.courseCode ||
                                it->second.courseName != c.courseName ||
                                it->second.section != c.section ||
                                it->second.academicYear != c.academicYear ||
                                it->second.semester != c.semester ||
                                it->second.assignedFacultyId != c.assignedFacultyId ||
                                it->second.assignedFacultyEmail != c.assignedFacultyEmail ||
                                it->second.assignedFacultyName != c.assignedFacultyName ||
                                it->second.labRoom != c.labRoom ||
                                it->second.scheduleTiming != c.scheduleTiming ||
                                it->second.enrolledStudentIds != c.enrolledStudentIds);

                if (changed) {
                    it->second = c;
                    changesCount++;
                }
            }
        }
    }

    // 4. Merge Devices into candidate
    if (root.hasKey("devices") && root["devices"].isArray()) {
        for (const auto& dVal : root["devices"].asArray()) {
            if (!dVal.isObject()) continue;
            std::string dId = dVal["deviceId"].asString();
            if (dId.empty()) continue;

            core::DeviceInfo d;
            d.deviceId = dId;
            d.hostname = dVal["hostname"].asString();
            d.currentIpAddress = dVal["currentIpAddress"].asString();
            d.osType = stringToOsType(dVal["osType"].asString());
            d.osVersion = dVal["osVersion"].asString();
            d.cpuArchitecture = dVal["cpuArchitecture"].asString();
            d.agentVersion = dVal["agentVersion"].asString();
            d.status = stringToDeviceStatus(dVal["status"].asString());
            d.assignedSeat = dVal["assignedSeat"].asString();

            if (dVal.hasKey("macAddresses") && dVal["macAddresses"].isArray()) {
                for (const auto& mVal : dVal["macAddresses"].asArray()) {
                    if (mVal.isString()) d.macAddresses.push_back(mVal.asString());
                }
            }

            auto it = candidateDevices.find(dId);
            if (it == candidateDevices.end()) {
                candidateDevices[dId] = d;
                changesCount++;
            } else {
                // Deep comparison to avoid no-op version increments
                bool changed = (it->second.hostname != d.hostname ||
                                it->second.currentIpAddress != d.currentIpAddress ||
                                it->second.osType != d.osType ||
                                it->second.osVersion != d.osVersion ||
                                it->second.cpuArchitecture != d.cpuArchitecture ||
                                it->second.agentVersion != d.agentVersion ||
                                it->second.status != d.status ||
                                it->second.assignedSeat != d.assignedSeat ||
                                it->second.macAddresses != d.macAddresses);

                if (changed) {
                    it->second = d;
                    changesCount++;
                }
            }
        }
    }

    if (changesCount == 0) {
        return core::Result<int>::ok(0);
    }

    // 5. Atomic Commit of merged state
    auto res = commitCandidateState_locked(std::move(candidateUsers), std::move(candidateClasses), std::move(candidateDevices), m_dbVersion + 1);
    if (!res.isOk()) {
        return core::Result<int>::err(res.error());
    }

    KMS_LOG_INFO("Wireless Mesh Database Sync merged " + std::to_string(changesCount) + " records (New DB Version: " + std::to_string(m_dbVersion) + ")");
    return core::Result<int>::ok(changesCount);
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

} // namespace kms::db
