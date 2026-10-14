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

    // Adopt the server's canonical device ID after registration merge (e.g.
    // the record was pre-provisioned with a different UUID). Updates the
    // in-memory identity in place (live references stay valid) and persists
    // it to the identity vault so later heartbeats/frames address the record
    // the server actually owns. Without this, every heartbeat and frame POST
    // 404s and the agent flaps Online -> Reconnecting forever.
    void updateDeviceId(const core::DeviceId& deviceId);

    [[nodiscard]] const core::DeviceInfo& getDeviceInfo() const noexcept { return m_deviceInfo; }
    void setDeviceStatus(core::DeviceStatus status) { m_deviceInfo.status = status; }
    void setCustomHostname(std::string name) { m_customHostname = std::move(name); }
    [[nodiscard]] const std::string& getCustomHostname() const noexcept { return m_customHostname; }

private:
    static void persistDeviceId(const std::string& identityFilePath, const std::string& deviceId);

    std::string m_identityFilePath;
    std::string m_customHostname;
    core::DeviceInfo m_deviceInfo;
};

} // namespace kms::agent::services
