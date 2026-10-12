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
    // 1. Trim leading and trailing whitespace
    size_t start = 0;
    while (start < mac.size() && (mac[start] == ' ' || mac[start] == '\t' || mac[start] == '\r' || mac[start] == '\n')) {
        ++start;
    }
    size_t end = mac.size();
    while (end > start && (mac[end - 1] == ' ' || mac[end - 1] == '\t' || mac[end - 1] == '\r' || mac[end - 1] == '\n')) {
        --end;
    }
    std::string_view trimmed = mac.substr(start, end - start);
    if (trimmed.empty()) {
        return "";
    }

    // 2. Syntax validation and format recognition
    // Accepted formats:
    // - Colon-separated: 17 chars (XX:XX:XX:XX:XX:XX)
    // - Hyphen-separated: 17 chars (XX-XX-XX-XX-XX-XX)
    // - Dot-separated (Cisco): 14 chars (XXXX.XXXX.XXXX)
    // - Bare hex: 12 chars (XXXXXXXXXXXX)
    char delimiter = 0;
    if (trimmed.size() == 17) {
        if (trimmed[2] == ':' && trimmed[5] == ':' && trimmed[8] == ':' && trimmed[11] == ':' && trimmed[14] == ':') {
            delimiter = ':';
        } else if (trimmed[2] == '-' && trimmed[5] == '-' && trimmed[8] == '-' && trimmed[11] == '-' && trimmed[14] == '-') {
            delimiter = '-';
        } else {
            return "";
        }
    } else if (trimmed.size() == 14) {
        if (trimmed[4] == '.' && trimmed[9] == '.') {
            delimiter = '.';
        } else {
            return "";
        }
    } else if (trimmed.size() == 12) {
        delimiter = 0;
    } else {
        return "";
    }

    std::string hex;
    hex.reserve(12);
    for (size_t i = 0; i < trimmed.size(); ++i) {
        char c = trimmed[i];
        if (delimiter != 0 && c == delimiter) {
            continue;
        }
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            hex.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else {
            // Any invalid non-hex character rejected
            return "";
        }
    }

    if (hex.size() != 12) {
        return "";
    }

    // 3. Reject all-zeroes and all-ones (broadcast)
    if (hex == "000000000000" || hex == "ffffffffffff") {
        return "";
    }

    // 4. Reject multicast addresses (least significant bit of first octet is 1)
    // hex[1] is the low nibble of the first octet.
    char lowNibble = hex[1];
    int lowVal = (lowNibble >= '0' && lowNibble <= '9') ? (lowNibble - '0') : (lowNibble - 'a' + 10);
    if ((lowVal & 0x01) != 0) {
        // Multicast / Group address (e.g. 01:00:5e:..., 33:33:..., ff:ff:...)
        return "";
    }

    // Note: Locally administered unicast has bit 1 == 1 (lowVal & 0x02 != 0) and bit 0 == 0 (lowVal & 0x01 == 0),
    // which is preserved! E.g. 02:xx:xx:xx:xx:xx is valid.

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

