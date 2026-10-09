#pragma once

#include <string>
#include <string_view>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <processthreadsapi.h>
#else
#include <unistd.h>
#endif

namespace kms::core {

[[nodiscard]] inline bool iequals(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char c1, char c2) {
        return std::tolower(static_cast<unsigned char>(c1)) == std::tolower(static_cast<unsigned char>(c2));
    });
}

[[nodiscard]] inline std::string normalizeMac(std::string_view mac) {
    std::string hex;
    hex.reserve(12);
    for (char c : mac) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            hex.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (hex.size() != 12) {
        return "";
    }
    if (hex == "000000000000" || hex == "ffffffffffff") {
        return "";
    }
    std::string result;
    result.reserve(17);
    for (size_t i = 0; i < 12; i += 2) {
        if (i > 0) result.push_back(':');
        result.push_back(hex[i]);
        result.push_back(hex[i + 1]);
    }
    return result;
}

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

[[nodiscard]] constexpr UserRole stringToRole(std::string_view roleStr) noexcept {
    if (roleStr == "Admin") return UserRole::Admin;
    if (roleStr == "Faculty") return UserRole::Faculty;
    if (roleStr == "Student") return UserRole::Student;
    return UserRole::Unknown;
}

enum class DeviceStatus {
    Unregistered,
    PendingApproval,
    Approved,
    Online,
    InSession,
    Offline,
    Disabled,
    Revoked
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
        case DeviceStatus::Revoked: return "Revoked";
        default: return "Unknown";
    }
}

[[nodiscard]] constexpr DeviceStatus stringToDeviceStatus(std::string_view statusStr) noexcept {
    if (statusStr == "PendingApproval" || statusStr == "Pending" || statusStr == "PENDING" || statusStr == "PENDING_APPROVAL") return DeviceStatus::PendingApproval;
    if (statusStr == "Approved" || statusStr == "Active" || statusStr == "ACTIVE" || statusStr == "APPROVED") return DeviceStatus::Approved;
    if (statusStr == "Online" || statusStr == "ONLINE") return DeviceStatus::Online;
    if (statusStr == "InSession" || statusStr == "IN_SESSION") return DeviceStatus::InSession;
    if (statusStr == "Offline" || statusStr == "OFFLINE") return DeviceStatus::Offline;
    if (statusStr == "Disabled" || statusStr == "Blocked" || statusStr == "BLOCKED" || statusStr == "DISABLED") return DeviceStatus::Disabled;
    if (statusStr == "Revoked" || statusStr == "REVOKED") return DeviceStatus::Revoked;
    if (statusStr == "Unassigned" || statusStr == "UNASSIGNED" || statusStr == "Unregistered" || statusStr == "UNREGISTERED") return DeviceStatus::Unregistered;
    return DeviceStatus::Unregistered;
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

[[nodiscard]] inline uint32_t getCurrentProcessId() noexcept {
#ifdef _WIN32
    return static_cast<uint32_t>(::GetCurrentProcessId());
#else
    return static_cast<uint32_t>(::getpid());
#endif
}

} // namespace kms::core

