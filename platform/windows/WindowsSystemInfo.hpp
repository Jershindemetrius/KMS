#pragma once

#include "platform/interface/ISystemInfo.hpp"

namespace kms::platform::windows {

class WindowsSystemInfo : public ISystemInfo {
public:
    WindowsSystemInfo() = default;
    ~WindowsSystemInfo() override = default;

    [[nodiscard]] std::string getHostname() override;
    [[nodiscard]] std::vector<std::string> getMacAddresses() override;
    [[nodiscard]] std::vector<std::string> getIpAddresses() override;
    [[nodiscard]] core::OperatingSystemType getOsType() override;
    [[nodiscard]] std::string getOsVersion() override;
    [[nodiscard]] std::string getCpuArchitecture() override;
    [[nodiscard]] core::DeviceCapabilities getCapabilities() override;
};

} // namespace kms::platform::windows
