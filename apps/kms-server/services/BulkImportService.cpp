#include "BulkImportService.hpp"
#include "DeviceRegistryService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include <sstream>
#include <fstream>
#include <algorithm>
#include <unordered_set>

namespace kms::server::services {

BulkImportService& BulkImportService::instance() {
    static BulkImportService inst;
    return inst;
}

static std::vector<std::string> parseCsvLine(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool inQuotes = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            if (inQuotes && i + 1 < line.size() && line[i + 1] == '"') {
                field += '"';
                ++i; // skip escaped quote
            } else {
                inQuotes = !inQuotes;
            }
        } else if (c == ',' && !inQuotes) {
            fields.push_back(field);
            field.clear();
        } else if (c != '\r') {
            field += c;
        }
    }
    fields.push_back(field);
    return fields;
}

static std::string trim(const std::string& str) {
    auto start = str.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = str.find_last_not_of(" \t\r\n");
    return str.substr(start, end - start + 1);
}

// 1. Specific Spec: Faculty Creation (Bulk CSV)
// Expected CSV Columns: Karunya Mail, Password(DOB), Course Coordinator
core::Result<ImportSummary> BulkImportService::importFacultyCsv(const std::string& csvContent) {
    ImportSummary summary;
    std::istringstream stream(csvContent);
    std::string line;
    bool isHeader = true;
    size_t lineNumber = 0;

    struct StagedFaculty {
        size_t lineNum;
        std::string email;
        std::string password;
        std::string coordinator;
    };
    std::vector<StagedFaculty> staged;
    std::unordered_set<std::string> seenEmails;

    // Pass 1: Syntax & Validation Check (No DB mutation)
    while (std::getline(stream, line)) {
        lineNumber++;
        std::string trimmed = trim(line);
        if (trimmed.empty()) continue;

        auto fields = parseCsvLine(trimmed);
        if (isHeader) {
            isHeader = false;
            if (!fields.empty() && (fields[0] == "Karunya Mail" || fields[0] == "email" || fields[0] == "Email" || fields[0] == "username")) {
                continue;
            }
        }

        summary.totalRows++;
        if (fields.size() < 2) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Insufficient columns (expected: Karunya Mail, Password(DOB), Course Coordinator)");
            continue;
        }

        std::string email = trim(fields[0]);
        std::string password = trim(fields[1]);
        std::string coordinator = (fields.size() > 2) ? trim(fields[2]) : "General Faculty";

        if (email.empty() || password.empty()) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Karunya Mail and Password (DOB) are required");
            continue;
        }

        std::string lowerEmail = email;
        std::transform(lowerEmail.begin(), lowerEmail.end(), lowerEmail.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seenEmails.insert(lowerEmail).second) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate email within CSV batch: " + email);
            continue;
        }

        staged.push_back({lineNumber, email, password, coordinator});
    }

    // Transactional check: If any line failed validation, abort before any DB writes
    if (summary.failedCount > 0) {
        core::Logger::instance().warn("Faculty CSV validation failed (" + std::to_string(summary.failedCount) + " errors). Transaction aborted.");
        summary.importedCount = 0;
        return core::Result<ImportSummary>::ok(summary);
    }

    // Pass 2: Transactional Execution with Rollback
    std::vector<core::UserId> createdUserIds;
    for (const auto& row : staged) {
        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = row.email;
        u.username = row.email;
        u.fullName = row.coordinator.empty() ? row.email : row.coordinator;
        u.passwordHash = core::security::CryptoUtils::hashPassword(row.password);
        u.dobPassword.clear();
        u.role = core::UserRole::Faculty;
        u.courseCoordinator = row.coordinator;
        u.department = "Computer Science & Engineering";
        u.employeeId = row.email;
        u.isActive = true;

        auto createRes = AuthService::instance().createUser(u);
        if (createRes.isOk()) {
            createdUserIds.push_back(u.userId);
            summary.importedCount++;
        } else {
            auto existingOpt = kms::db::DatabaseManager::instance().getUserByEmail(row.email);
            if (!existingOpt.has_value()) {
                existingOpt = kms::db::DatabaseManager::instance().getUserByUsername(row.email);
            }
            if (existingOpt.has_value()) {
                UserRecord existing = existingOpt.value();
                // Security: Do NOT overwrite existing password hash (prevents account takeover via CSV)
                existing.courseCoordinator = row.coordinator;
                existing.fullName = u.fullName;
                auto updateRes = AuthService::instance().updateUser(existing);
                if (updateRes.isOk()) {
                    summary.importedCount++;
                } else {
                    for (const auto& uid : createdUserIds) {
                        (void)AuthService::instance().deleteUser(uid);
                    }
                    summary.importedCount = 0;
                    summary.failedCount = summary.totalRows;
                    summary.errorMessages.push_back("Line " + std::to_string(row.lineNum) + " (" + row.email + "): " + updateRes.error() + ". Rolled back transaction.");
                    return core::Result<ImportSummary>::ok(summary);
                }
            } else {
                for (const auto& uid : createdUserIds) {
                    (void)AuthService::instance().deleteUser(uid);
                }
                summary.importedCount = 0;
                summary.failedCount = summary.totalRows;
                summary.errorMessages.push_back("Line " + std::to_string(row.lineNum) + " (" + row.email + "): " + createRes.error() + ". Rolled back transaction.");
                return core::Result<ImportSummary>::ok(summary);
            }
        }
    }

    core::Logger::instance().info("Faculty CSV import completed: " + std::to_string(summary.importedCount) + "/" + std::to_string(summary.totalRows));
    return core::Result<ImportSummary>::ok(summary);
}

// 2. Specific Spec: Student Creation (Bulk CSV)
// Expected CSV Columns: Karunya Mail, Register No, Password(DOB), Mac Address, IP Address / Host Name
core::Result<ImportSummary> BulkImportService::importStudentCsv(const std::string& csvContent) {
    ImportSummary summary;
    std::istringstream stream(csvContent);
    std::string line;
    bool isHeader = true;
    size_t lineNumber = 0;

    struct StagedStudent {
        size_t lineNum;
        std::string email;
        std::string regNo;
        std::string password;
        std::string mac;
        std::string ipOrHost;
    };
    std::vector<StagedStudent> staged;
    std::unordered_set<std::string> seenEmails;
    std::unordered_set<std::string> seenRegNos;

    // Pass 1: Validation
    while (std::getline(stream, line)) {
        lineNumber++;
        std::string trimmed = trim(line);
        if (trimmed.empty()) continue;

        auto fields = parseCsvLine(trimmed);
        if (isHeader) {
            isHeader = false;
            if (!fields.empty() && (fields[0] == "Karunya Mail" || fields[0] == "email" || fields[0] == "Email" || fields[0] == "username")) {
                continue;
            }
        }

        summary.totalRows++;
        if (fields.size() < 3) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Insufficient columns (expected: Karunya Mail, Register No, Password(DOB), Mac Address, IP/Host Name)");
            continue;
        }

        std::string email = trim(fields[0]);
        std::string regNo = trim(fields[1]);
        std::string password = trim(fields[2]);
        std::string mac = (fields.size() > 3) ? trim(fields[3]) : "";
        std::string ipOrHost = (fields.size() > 4) ? trim(fields[4]) : "";

        if (email.empty() || regNo.empty() || password.empty()) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Karunya Mail, Register No, and Password (DOB) are required");
            continue;
        }

        std::string lowerEmail = email;
        std::transform(lowerEmail.begin(), lowerEmail.end(), lowerEmail.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seenEmails.insert(lowerEmail).second) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate email within CSV batch: " + email);
            continue;
        }

        std::string lowerReg = regNo;
        std::transform(lowerReg.begin(), lowerReg.end(), lowerReg.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seenRegNos.insert(lowerReg).second) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate registration number within CSV batch: " + regNo);
            continue;
        }

        staged.push_back({lineNumber, email, regNo, password, mac, ipOrHost});
    }

    if (summary.failedCount > 0) {
        core::Logger::instance().warn("Student CSV validation failed (" + std::to_string(summary.failedCount) + " errors). Transaction aborted.");
        summary.importedCount = 0;
        return core::Result<ImportSummary>::ok(summary);
    }

    // Pass 2: Transactional Execution with Rollback
    std::vector<core::UserId> createdUserIds;
    std::vector<core::DeviceId> createdDeviceIds;

    for (const auto& row : staged) {
        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = row.email;
        u.username = row.email;
        u.registrationNumber = row.regNo;
        u.fullName = row.regNo + " (" + row.email.substr(0, row.email.find('@')) + ")";
        u.passwordHash = core::security::CryptoUtils::hashPassword(row.password);
        u.dobPassword.clear();
        u.macAddress = row.mac;
        u.ipOrHostname = row.ipOrHost;
        u.role = core::UserRole::Student;
        u.department = "Computer Science & Engineering";
        u.isActive = true;

        auto createRes = AuthService::instance().createUser(u);
        bool success = createRes.isOk();
        if (success) {
            createdUserIds.push_back(u.userId);
        } else {
            auto existingOpt = kms::db::DatabaseManager::instance().getUserByEmail(row.email);
            if (!existingOpt.has_value()) {
                existingOpt = kms::db::DatabaseManager::instance().getUserByRegistrationNumber(row.regNo);
            }
            if (existingOpt.has_value()) {
                UserRecord existing = existingOpt.value();
                // Security: Do NOT overwrite existing password hash (prevents account takeover via CSV)
                existing.registrationNumber = row.regNo;
                if (!row.mac.empty()) existing.macAddress = row.mac;
                if (!row.ipOrHost.empty()) existing.ipOrHostname = row.ipOrHost;
                auto updateRes = AuthService::instance().updateUser(existing);
                success = updateRes.isOk();
            }
        }

        if (!success) {
            for (const auto& uid : createdUserIds) {
                (void)AuthService::instance().deleteUser(uid);
            }
            for (const auto& did : createdDeviceIds) {
                (void)DeviceRegistryService::instance().deleteDevice(did);
            }
            summary.importedCount = 0;
            summary.failedCount = summary.totalRows;
            summary.errorMessages.push_back("Line " + std::to_string(row.lineNum) + " (" + row.email + "): " + createRes.error() + ". Rolled back transaction.");
            return core::Result<ImportSummary>::ok(summary);
        }

        summary.importedCount++;

        // Only register a device if a valid MAC address is explicitly provided in the CSV.
        // Never auto-create phantom devices with fabricated fake IP addresses or fake MAC addresses.
        if (!row.mac.empty() && row.mac.find(':') != std::string::npos) {
            core::DeviceInfo dev;
            dev.deviceId = core::Uuid::generateV4();
            dev.hostname = !row.ipOrHost.empty() ? row.ipOrHost : ("LAB-" + row.regNo);
            dev.currentIpAddress = (row.ipOrHost.find('.') != std::string::npos) ? row.ipOrHost : "";
            dev.macAddresses = {row.mac};
            dev.osType = core::OperatingSystemType::Windows;
            dev.status = core::DeviceStatus::PendingApproval;
            dev.assignedSeat = row.regNo;
            auto devRes = DeviceRegistryService::instance().registerOrUpdateDevice(dev);
            if (devRes.isOk()) {
                createdDeviceIds.push_back(dev.deviceId);
            }
        }
    }

    core::Logger::instance().info("Student CSV import completed: " + std::to_string(summary.importedCount) + "/" + std::to_string(summary.totalRows));
    return core::Result<ImportSummary>::ok(summary);
}

core::Result<ImportSummary> BulkImportService::importUsersFromCsv(const std::string& csvContent) {
    ImportSummary summary;
    std::istringstream stream(csvContent);
    std::string line;
    bool isHeader = true;
    size_t lineNumber = 0;

    struct StagedUser {
        size_t lineNum;
        std::string username;
        std::string password;
        std::string fullName;
        std::string email;
        std::string roleStr;
        std::string regId;
        std::string dept;
    };
    std::vector<StagedUser> staged;
    std::unordered_set<std::string> seenUsernames;
    std::unordered_set<std::string> seenEmails;

    // Pass 1: Validation
    while (std::getline(stream, line)) {
        lineNumber++;
        std::string trimmed = trim(line);
        if (trimmed.empty()) continue;

        auto fields = parseCsvLine(trimmed);
        if (isHeader) {
            isHeader = false;
            if (!fields.empty() && (fields[0] == "username" || fields[0] == "Username" || fields[0] == "Karunya Mail")) {
                continue;
            }
        }

        summary.totalRows++;
        if (fields.size() < 5) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Insufficient columns (expected at least 5)");
            continue;
        }

        std::string username = trim(fields[0]);
        std::string password = trim(fields[1]);
        std::string fullName = trim(fields[2]);
        std::string email = trim(fields[3]);
        std::string roleStr = trim(fields[4]);
        std::string regId = (fields.size() > 5) ? trim(fields[5]) : "";
        std::string dept = (fields.size() > 6) ? trim(fields[6]) : "CSE";

        if (username.empty() || password.empty() || fullName.empty()) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Required fields (username, password, fullName) missing");
            continue;
        }

        std::string lowerUser = username;
        std::transform(lowerUser.begin(), lowerUser.end(), lowerUser.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seenUsernames.insert(lowerUser).second) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate username within CSV batch: " + username);
            continue;
        }

        if (!email.empty()) {
            std::string lowerEmail = email;
            std::transform(lowerEmail.begin(), lowerEmail.end(), lowerEmail.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!seenEmails.insert(lowerEmail).second) {
                summary.failedCount++;
                summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate email within CSV batch: " + email);
                continue;
            }
        }

        staged.push_back({lineNumber, username, password, fullName, email, roleStr, regId, dept});
    }

    if (summary.failedCount > 0) {
        core::Logger::instance().warn("Users CSV validation failed (" + std::to_string(summary.failedCount) + " errors). Transaction aborted.");
        summary.importedCount = 0;
        return core::Result<ImportSummary>::ok(summary);
    }

    // Pass 2: Transactional Execution with Rollback
    std::vector<core::UserId> createdUserIds;
    for (const auto& row : staged) {
        core::UserRole role = core::UserRole::Student;
        std::string roleLower = row.roleStr;
        std::transform(roleLower.begin(), roleLower.end(), roleLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (roleLower == "admin" || roleLower == "administrator") {
            role = core::UserRole::Admin;
        } else if (roleLower == "faculty" || roleLower == "teacher" || roleLower == "instructor") {
            role = core::UserRole::Faculty;
        }

        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.username = row.username;
        u.passwordHash = core::security::CryptoUtils::hashPassword(row.password);
        u.fullName = row.fullName;
        u.email = row.email;
        u.role = role;
        u.isActive = true;
        u.department = row.dept;

        if (role == core::UserRole::Student) {
            u.registrationNumber = row.regId.empty() ? row.username : row.regId;
        } else if (role == core::UserRole::Faculty) {
            u.employeeId = row.regId.empty() ? row.username : row.regId;
        }

        auto createRes = AuthService::instance().createUser(u);
        if (createRes.isOk()) {
            createdUserIds.push_back(u.userId);
            summary.importedCount++;
        } else {
            // Rollback all previously created users in this transaction!
            for (const auto& uid : createdUserIds) {
                (void)AuthService::instance().deleteUser(uid);
            }
            summary.importedCount = 0;
            summary.failedCount = summary.totalRows;
            summary.errorMessages.push_back("Line " + std::to_string(row.lineNum) + " (" + row.username + "): " + createRes.error() + ". Rolled back transaction.");
            return core::Result<ImportSummary>::ok(summary);
        }
    }

    return core::Result<ImportSummary>::ok(summary);
}

core::Result<ImportSummary> BulkImportService::importClassRosterCsv(const core::ClassId& classId, const std::string& csvContent) {
    auto classOpt = SessionCoordinatorService::instance().getClassById(classId);
    if (!classOpt) {
        return core::Result<ImportSummary>::err("Class ID " + classId + " not found");
    }

    ImportSummary summary;
    std::istringstream stream(csvContent);
    std::string line;
    bool isHeader = true;
    size_t lineNumber = 0;

    struct StagedRosterEntry {
        size_t lineNum;
        std::string identifier;
        std::string studentEmail;
    };
    std::vector<StagedRosterEntry> staged;
    std::unordered_set<std::string> seenIds;

    // Pass 1: Validation
    while (std::getline(stream, line)) {
        lineNumber++;
        std::string trimmed = trim(line);
        if (trimmed.empty()) continue;

        auto fields = parseCsvLine(trimmed);
        if (isHeader) {
            isHeader = false;
            if (!fields.empty() && (fields[0] == "username" || fields[0] == "RegistrationNumber" || fields[0] == "Karunya Mail")) {
                continue;
            }
        }

        summary.totalRows++;
        std::string identifier = trim(fields[0]);
        if (identifier.empty()) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Empty student identifier");
            continue;
        }

        std::string lowerId = identifier;
        std::transform(lowerId.begin(), lowerId.end(), lowerId.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!seenIds.insert(lowerId).second) {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Duplicate student identifier in roster CSV: " + identifier);
            continue;
        }

        auto userOpt = AuthService::instance().getUserByUsername(identifier);
        if (!userOpt) {
            userOpt = AuthService::instance().getUserByRegistrationNumber(identifier);
        }
        if (!userOpt) {
            userOpt = AuthService::instance().getUserByEmail(identifier);
        }

        if (userOpt) {
            staged.push_back({lineNumber, identifier, userOpt->email});
        } else {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Student '" + identifier + "' not found in directory");
        }
    }

    if (summary.failedCount > 0) {
        core::Logger::instance().warn("Class roster validation failed (" + std::to_string(summary.failedCount) + " errors). Transaction aborted.");
        summary.importedCount = 0;
        return core::Result<ImportSummary>::ok(summary);
    }

    // Pass 2: Execute Assignments
    for (const auto& entry : staged) {
        (void)SessionCoordinatorService::instance().assignStudentToClass(classId, entry.studentEmail);
        (void)AuthService::instance().assignStudentToClass(entry.studentEmail, classId, classOpt->courseCode + " - " + classOpt->section);
        summary.importedCount++;
    }

    return core::Result<ImportSummary>::ok(summary);
}

core::Result<ImportSummary> BulkImportService::importFacultyCsvFile(const std::string& filePath) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<ImportSummary>::err("Unable to open CSV file: " + filePath);
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return importFacultyCsv(buffer.str());
}

core::Result<ImportSummary> BulkImportService::importStudentCsvFile(const std::string& filePath) {
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<ImportSummary>::err("Unable to open CSV file: " + filePath);
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return importStudentCsv(buffer.str());
}

} // namespace kms::server::services
