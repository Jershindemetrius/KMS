#pragma once

#include "core/common/Types.hpp"
#include <string>

namespace kms::core {

struct UserRecord {
    UserId userId;
    std::string username;
    std::string passwordHash;
    std::string fullName;
    std::string email;              // Karunya Mail
    UserRole role{UserRole::Unknown};
    bool isActive{true};
    std::string registrationNumber; // Register No (for students)
    std::string employeeId;         // Employee ID (for faculty)
    std::string department;
    std::string macAddress;         // MAC Address
    std::string ipOrHostname;       // IP Address / Host Name
    std::string courseCoordinator;  // Course Coordinator role/name (for faculty)
    std::string assignedClassId;    // Respective Class ID
    std::string assignedClassName;  // Respective Class Name/Section
    std::string dobPassword;        // Initial DOB password
};

} // namespace kms::core

namespace kms::server::services {
    using UserRecord = kms::core::UserRecord;
}
