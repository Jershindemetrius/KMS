#pragma once

#include "core/common/Types.hpp"
#include <string>
#include <cstdint>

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
    std::string assignedDeviceId;   // Bound Physical Device UUID / DeviceId
    // Plaintext credential field is permanently deprecated and unused.
    // Retained strictly as empty migration compatibility placeholder; never persisted or used for auth.
    std::string dobPassword;
    bool mustChangePassword{false}; // Requires password update before full access

    uint64_t revision{1};
    int64_t updatedAtMs{0};
    bool deleted{false};
};

} // namespace kms::core

namespace kms::server::services {
    using UserRecord = kms::core::UserRecord;
}
