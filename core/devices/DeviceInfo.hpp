#pragma once

#include "core/common/Types.hpp"
#include "core/devices/DeviceCapabilities.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace kms::core {

struct DeviceInfo {
    DeviceId deviceId;                      // Cryptographic permanent identity (UUIDv4)
    std::string deviceUuid;                 // Primary Device UUID (mirrors deviceId)
    std::string hostname;                   // Human-readable machine name
    std::vector<std::string> macAddresses;  // Hardware inventory attributes (not auth credential)
    std::string macAddress;                 // Primary MAC address
    std::string currentIpAddress;           // Current IP route
    OperatingSystemType osType{OperatingSystemType::Unknown};
    std::string platform;                   // Platform string (e.g. Windows, macOS, Linux)
    std::string osVersion;
    std::string cpuArchitecture;
    std::string agentVersion;
    DeviceStatus status{DeviceStatus::Unregistered};
    DeviceCapabilities capabilities;
    Timestamp lastSeen{std::chrono::system_clock::now()};
    int64_t lastSeenAtMs{0};
    int64_t registeredAtMs{0};
    std::string assignedLab;
    std::string assignedSeat;
    std::string currentUserId;              // Assigned User ID (e.g. Student / Faculty)
    std::string assignedUserId;             // Alias / mirror of currentUserId
    std::string assignedUserRole;           // Assigned User Role ("Student", "Faculty")
    std::string authToken;                  // Cryptographic bearer token issued upon registration for secure agent APIs
    std::string provisioningSecret;         // Single-use enrollment secret for secure initial workstation claiming

    uint64_t revision{1};
    int64_t updatedAtMs{0};
    bool deleted{false};
};

} // namespace kms::core
