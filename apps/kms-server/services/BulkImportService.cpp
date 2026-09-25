#include "BulkImportService.hpp"
#include "DeviceRegistryService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include <sstream>
#include <fstream>
#include <algorithm>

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
            inQuotes = !inQuotes;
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

        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = email;
        u.username = email;
        u.fullName = coordinator.empty() ? email : coordinator;
        u.passwordHash = core::security::CryptoUtils::hashPassword(password);
        u.dobPassword = password;
        u.role = core::UserRole::Faculty;
        u.courseCoordinator = coordinator;
        u.department = "Computer Science & Engineering";
        u.employeeId = email;
        u.isActive = true;

        auto createRes = AuthService::instance().createUser(u);
        if (createRes.isOk()) {
            summary.importedCount++;
        } else {
            auto existingOpt = kms::db::DatabaseManager::instance().getUserByEmail(email);
            if (!existingOpt.has_value()) {
                existingOpt = kms::db::DatabaseManager::instance().getUserByUsername(email);
            }
            if (existingOpt.has_value()) {
                UserRecord existing = existingOpt.value();
                existing.passwordHash = u.passwordHash;
                existing.dobPassword = u.dobPassword;
                existing.courseCoordinator = coordinator;
                existing.fullName = u.fullName;
                auto updateRes = AuthService::instance().updateUser(existing);
                if (updateRes.isOk()) {
                    summary.importedCount++;
                } else {
                    summary.failedCount++;
                    summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + " (" + email + "): " + updateRes.error());
                }
            } else {
                summary.failedCount++;
                summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + " (" + email + "): " + createRes.error());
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

        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.email = email;
        u.username = email;
        u.registrationNumber = regNo;
        u.fullName = regNo + " (" + email.substr(0, email.find('@')) + ")";
        u.passwordHash = core::security::CryptoUtils::hashPassword(password);
        u.dobPassword = password;
        u.macAddress = mac;
        u.ipOrHostname = ipOrHost;
        u.role = core::UserRole::Student;
        u.department = "Computer Science & Engineering";
        u.isActive = true;

        auto createRes = AuthService::instance().createUser(u);
        bool success = createRes.isOk();
        if (!success) {
            auto existingOpt = kms::db::DatabaseManager::instance().getUserByEmail(email);
            if (!existingOpt.has_value()) {
                existingOpt = kms::db::DatabaseManager::instance().getUserByRegistrationNumber(regNo);
            }
            if (existingOpt.has_value()) {
                UserRecord existing = existingOpt.value();
                existing.passwordHash = u.passwordHash;
                existing.dobPassword = u.dobPassword;
                existing.registrationNumber = regNo;
                if (!mac.empty()) existing.macAddress = mac;
                if (!ipOrHost.empty()) existing.ipOrHostname = ipOrHost;
                auto updateRes = AuthService::instance().updateUser(existing);
                success = updateRes.isOk();
            }
        }

        if (success) {
            summary.importedCount++;

            // If IP/Hostname or MAC is provided, link or register device in DeviceRegistry
            if (!ipOrHost.empty()) {
                core::DeviceInfo dev;
                dev.deviceId = core::Uuid::generateV4();
                dev.hostname = ipOrHost.find('.') == std::string::npos ? ipOrHost : ("LAB-" + regNo);
                dev.currentIpAddress = ipOrHost.find('.') != std::string::npos ? ipOrHost : "192.168.10." + std::to_string(100 + (summary.importedCount % 100));
                dev.macAddresses = {mac.empty() ? "00:1A:2B:3C:4D:5E" : mac};
                dev.osType = core::OperatingSystemType::Windows;
                dev.status = core::DeviceStatus::Approved;
                dev.assignedSeat = regNo;
                (void)DeviceRegistryService::instance().registerOrUpdateDevice(dev);
            }
        } else {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + " (" + email + "): " + createRes.error());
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

        core::UserRole role = core::UserRole::Student;
        std::string roleLower = roleStr;
        std::transform(roleLower.begin(), roleLower.end(), roleLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (roleLower == "admin" || roleLower == "administrator") {
            role = core::UserRole::Admin;
        } else if (roleLower == "faculty" || roleLower == "teacher" || roleLower == "instructor") {
            role = core::UserRole::Faculty;
        }

        UserRecord u;
        u.userId = core::Uuid::generateV4();
        u.username = username;
        u.passwordHash = core::security::CryptoUtils::hashPassword(password);
        u.fullName = fullName;
        u.email = email;
        u.role = role;
        u.isActive = true;
        u.department = dept;

        if (role == core::UserRole::Student) {
            u.registrationNumber = regId.empty() ? username : regId;
        } else if (role == core::UserRole::Faculty) {
            u.employeeId = regId.empty() ? username : regId;
        }

        auto createRes = AuthService::instance().createUser(u);
        if (createRes.isOk()) {
            summary.importedCount++;
        } else {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + " (" + username + "): " + createRes.error());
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

        auto userOpt = AuthService::instance().getUserByUsername(identifier);
        if (!userOpt) {
            userOpt = AuthService::instance().getUserByRegistrationNumber(identifier);
        }
        if (userOpt) {
            (void)SessionCoordinatorService::instance().assignStudentToClass(classId, userOpt->email);
            (void)AuthService::instance().assignStudentToClass(userOpt->email, classId, classOpt->courseCode + " - " + classOpt->section);
            summary.importedCount++;
        } else {
            summary.failedCount++;
            summary.errorMessages.push_back("Line " + std::to_string(lineNumber) + ": Student '" + identifier + "' not found in directory");
        }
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
