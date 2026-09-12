#pragma once

#include "core/devices/DeviceInfo.hpp"
#include "core/common/Result.hpp"
#include "database/src/DatabaseManager.hpp"
#include <vector>
#include <optional>

namespace kms::db::repositories {

class DeviceRepository {
public:
    virtual ~DeviceRepository() = default;

    [[nodiscard]] virtual core::Result<void> save(const core::DeviceInfo& device) = 0;
    [[nodiscard]] virtual std::optional<core::DeviceInfo> findById(const core::DeviceId& deviceId) = 0;
    [[nodiscard]] virtual std::vector<core::DeviceInfo> findAll() = 0;
    [[nodiscard]] virtual std::vector<core::DeviceInfo> findOnline() = 0;
    [[nodiscard]] virtual std::vector<core::DeviceInfo> findPending() = 0;
    [[nodiscard]] virtual core::Result<void> deleteDevice(const core::DeviceId& deviceId) = 0;
};

class DatabaseDeviceRepository : public DeviceRepository {
public:
    core::Result<void> save(const core::DeviceInfo& device) override {
        return DatabaseManager::instance().saveDevice(device);
    }

    std::optional<core::DeviceInfo> findById(const core::DeviceId& deviceId) override {
        return DatabaseManager::instance().getDeviceById(deviceId);
    }

    std::vector<core::DeviceInfo> findAll() override {
        return DatabaseManager::instance().getAllDevices();
    }

    std::vector<core::DeviceInfo> findOnline() override {
        return DatabaseManager::instance().getOnlineDevices();
    }

    std::vector<core::DeviceInfo> findPending() override {
        return DatabaseManager::instance().getPendingDevices();
    }

    core::Result<void> deleteDevice(const core::DeviceId& deviceId) override {
        return DatabaseManager::instance().deleteDevice(deviceId);
    }
};

using InMemoryDeviceRepository = DatabaseDeviceRepository;

} // namespace kms::db::repositories
