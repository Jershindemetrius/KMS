#pragma once

#include "core/devices/DeviceInfo.hpp"
#include <string>
#include <vector>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif

namespace kms::platform {

class ISystemInfo {
public:
    virtual ~ISystemInfo() = default;

    [[nodiscard]] virtual std::string getHostname() = 0;
    [[nodiscard]] virtual std::vector<std::string> getMacAddresses() = 0;
    [[nodiscard]] virtual std::vector<std::string> getIpAddresses() = 0;
    [[nodiscard]] virtual core::OperatingSystemType getOsType() = 0;
    [[nodiscard]] virtual std::string getOsVersion() = 0;
    [[nodiscard]] virtual std::string getCpuArchitecture() = 0;
    [[nodiscard]] virtual core::DeviceCapabilities getCapabilities() = 0;
};

} // namespace kms::platform
