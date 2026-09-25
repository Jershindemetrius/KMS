#pragma once

#include "core/common/Types.hpp"
#include "core/devices/DeviceCapabilities.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace kms::core {

struct DeviceInfo {
    DeviceId deviceId;                      // Cryptographic permanent identity (UUIDv4)
    std::string hostname;                   // Human-readable machine name
    std::vector<std::string> macAddresses;  // Hardware inventory attributes (not auth credential)
    std::string currentIpAddress;           // Current IP route
    OperatingSystemType osType{OperatingSystemType::Unknown};
    std::string osVersion;
    std::string cpuArchitecture;
    std::string agentVersion;
    DeviceStatus status{DeviceStatus::Unregistered};
    DeviceCapabilities capabilities;
    Timestamp lastSeen{std::chrono::system_clock::now()};
    std::string assignedLab;
    std::string assignedSeat;
    std::string currentUserId;
    std::string authToken;                  // Cryptographic bearer token issued upon registration for secure agent APIs
};

} // namespace kms::core
