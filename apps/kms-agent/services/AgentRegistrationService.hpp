#pragma once

#include "core/devices/DeviceInfo.hpp"
#include "core/common/Result.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>

namespace kms::agent::services {

class AgentRegistrationService {
public:
    explicit AgentRegistrationService(std::string identityFilePath = "configs/device_identity.json");

    [[nodiscard]] core::DeviceId loadOrCreatePermanentDeviceId();
    [[nodiscard]] core::DeviceInfo collectDeviceInfo();
    [[nodiscard]] core::json::Value createRegistrationPayload();

    [[nodiscard]] const core::DeviceInfo& getDeviceInfo() const noexcept { return m_deviceInfo; }
    void setDeviceStatus(core::DeviceStatus status) { m_deviceInfo.status = status; }

private:
    std::string m_identityFilePath;
    core::DeviceInfo m_deviceInfo;
};

} // namespace kms::agent::services
