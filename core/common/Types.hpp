#pragma once

#include <string>
#include <string_view>
#include <cstdint>
#include <vector>
#include <chrono>
#include <optional>

#ifndef _WIN32
#include <strings.h>
#ifndef _stricmp
#define _stricmp strcasecmp
#endif
#ifndef _strnicmp
#define _strnicmp strncasecmp
#endif
#endif

namespace kms::core {

using DeviceId = std::string;
using UserId = std::string;
using SessionId = std::string;
using ClassId = std::string;
using Timestamp = std::chrono::system_clock::time_point;

enum class UserRole {
    Admin,
    Faculty,
    Student,
    Unknown
};

[[nodiscard]] constexpr std::string_view roleToString(UserRole role) noexcept {
    switch (role) {
        case UserRole::Admin: return "Admin";
        case UserRole::Faculty: return "Faculty";
        case UserRole::Student: return "Student";
        default: return "Unknown";
    }
}

enum class DeviceStatus {
    Unregistered,
    PendingApproval,
    Approved,
    Online,
    InSession,
    Offline,
    Disabled
};

[[nodiscard]] constexpr std::string_view deviceStatusToString(DeviceStatus status) noexcept {
    switch (status) {
        case DeviceStatus::Unregistered: return "Unregistered";
        case DeviceStatus::PendingApproval: return "PendingApproval";
        case DeviceStatus::Approved: return "Approved";
        case DeviceStatus::Online: return "Online";
        case DeviceStatus::InSession: return "InSession";
        case DeviceStatus::Offline: return "Offline";
        case DeviceStatus::Disabled: return "Disabled";
        default: return "Unknown";
    }
}

enum class OperatingSystemType {
    Windows,
    MacOS,
    Linux,
    Unknown
};

[[nodiscard]] constexpr std::string_view osTypeToString(OperatingSystemType os) noexcept {
    switch (os) {
        case OperatingSystemType::Windows: return "Windows";
        case OperatingSystemType::MacOS: return "macOS";
        case OperatingSystemType::Linux: return "Linux";
        default: return "Unknown";
    }
}

} // namespace kms::core
