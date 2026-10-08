#pragma once

#include "core/common/Types.hpp"
#include <string>
#include <vector>
#include <cstdint>

namespace kms::core {

struct ClassRecord {
    ClassId classId;
    std::string courseCode;
    std::string courseName;
    std::string section{"Section A"};
    std::string academicYear{"2026-2027"};
    int semester{6};
    std::string assignedFacultyId;
    std::string assignedFacultyEmail;
    std::string assignedFacultyName;
    std::string labRoom{"Room 305 (Main Lab)"};
    std::string scheduleTiming{"08:30 AM - 11:00 AM"};
    std::vector<std::string> enrolledStudentIds; // Canonical student user IDs / emails / regNos

    uint64_t revision{1};
    int64_t updatedAtMs{0};
    bool deleted{false};
};

} // namespace kms::core

namespace kms::server::services {
    using ClassRecord = kms::core::ClassRecord;
}
