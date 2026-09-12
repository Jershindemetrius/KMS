#pragma once

#include "core/devices/DeviceInfo.hpp"
#include "core/common/Result.hpp"
#include <map>
#include <mutex>
#include <vector>
#include <optional>

namespace kms::server::services {

class DeviceRegistryService {
public:
    static DeviceRegistryService& instance();

    [[nodiscard]] core::Result<void> registerOrUpdateDevice(const core::DeviceInfo& device);
    [[nodiscard]] core::Result<void> approveDevice(const core::DeviceId& deviceId);
    [[nodiscard]] core::Result<void> rejectDevice(const core::DeviceId& deviceId);
    [[nodiscard]] core::Result<void> updateHeartbeat(const core::DeviceId& deviceId, const std::string& currentIp);
    [[nodiscard]] core::Result<void> setDeviceStatus(const core::DeviceId& deviceId, core::DeviceStatus status);

    [[nodiscard]] std::optional<core::DeviceInfo> getDevice(const core::DeviceId& deviceId) const;
    [[nodiscard]] std::vector<core::DeviceInfo> getAllDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getPendingDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getOnlineDevices() const;
    [[nodiscard]] size_t getOnlineDeviceCount() const;

    void reloadFromDatabase();

private:
    DeviceRegistryService();
    mutable std::mutex m_mutex;
    std::map<core::DeviceId, core::DeviceInfo> m_devices;
};

} // namespace kms::server::services
