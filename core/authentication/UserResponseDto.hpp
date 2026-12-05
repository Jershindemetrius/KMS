#pragma once

#include "core/common/Types.hpp"
#include <string>

namespace kms::core {

struct UserResponseDto {
    UserId userId;
    std::string username;
    std::string fullName;
    std::string email;
    UserRole role;
    std::string department;
    std::string registrationNumber;
    std::string employeeId;
    std::string assignedClassId;
    std::string assignedClassName;
    std::string assignedDeviceId;
    bool isActive;
    bool mustChangePassword{false};

    static UserResponseDto fromRecord(const struct UserRecord& record);
};

} // namespace kms::core
