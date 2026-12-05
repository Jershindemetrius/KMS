#include "core/authentication/UserResponseDto.hpp"
#include "core/authentication/UserRecord.hpp"

namespace kms::core {

UserResponseDto UserResponseDto::fromRecord(const UserRecord& record) {
    return {
        record.userId,
        record.username,
        record.fullName,
        record.email,
        record.role,
        record.department,
        record.registrationNumber,
        record.employeeId,
        record.assignedClassId,
        record.assignedClassName,
        record.assignedDeviceId,
        record.isActive,
        record.mustChangePassword
    };
}

} // namespace kms::core
