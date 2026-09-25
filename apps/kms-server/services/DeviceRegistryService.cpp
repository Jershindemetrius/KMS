#include "DeviceRegistryService.hpp"
#include "PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/logging/Logger.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#endif

namespace kms::server::services {

DeviceRegistryService& DeviceRegistryService::instance() {
    static DeviceRegistryService s_instance;
    return s_instance;
}

DeviceRegistryService::DeviceRegistryService() {
    reloadFromDatabase();
}

void DeviceRegistryService::reloadFromDatabase() {
    std::lock_guard<std::mutex> lock(m_mutex);
    (void)db::DatabaseManager::instance().initialize();
    auto devices = db::DatabaseManager::instance().getAllDevices();
    m_devices.clear();
    for (const auto& d : devices) {
        m_devices[d.deviceId] = d;
    }
    KMS_LOG_INFO("Loaded " + std::to_string(m_devices.size()) + " devices from persistent database");
}

core::Result<void> DeviceRegistryService::updateDevice(const core::DeviceInfo& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(device.deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + device.deviceId);
    }

    // 1. Candidate for persistence check
    core::DeviceInfo updatedDev = it->second;
    updatedDev = device;

    // 2. Persist to Database on disk first
    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device update to database: " + dbRes.error());
        return dbRes;
    }

    // 3. Only update memory cache on successful persistence
    it->second = updatedDev;
    PeerSyncService::instance().notifyDatabaseChanged();
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::deleteDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::ok();
    }

    // 1. Save current state for rollback
    core::DeviceInfo oldDev = it->second;

    // 2. Remove from memory (Candidate)
    m_devices.erase(deviceId);
    m_screenFrames.erase(deviceId);

    // 3. Persist deletion to Database on disk
    auto dbRes = db::DatabaseManager::instance().deleteDevice(deviceId);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to delete device from database: " + dbRes.error());
        // Rollback memory
        m_devices[deviceId] = oldDev;
        return dbRes;
    }

    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Device deleted from registry & database: " + deviceId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::registerOrUpdateDevice(const core::DeviceInfo& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(device.deviceId);

    if (it != m_devices.end()) {
        // Update existing
        core::DeviceInfo updatedDev = it->second;
        updatedDev.hostname = device.hostname;
        updatedDev.currentIpAddress = device.currentIpAddress;
        updatedDev.osType = device.osType;
        updatedDev.osVersion = device.osVersion;
        updatedDev.cpuArchitecture = device.cpuArchitecture;
        updatedDev.agentVersion = device.agentVersion;
        updatedDev.capabilities = device.capabilities;
        updatedDev.lastSeen = std::chrono::system_clock::now();
        if (updatedDev.status == core::DeviceStatus::Approved || updatedDev.status == core::DeviceStatus::Offline) {
            updatedDev.status = core::DeviceStatus::Online;
        }

        auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
        if (!dbRes.isOk()) {
            KMS_LOG_WARN("Failed to persist device update to database: " + dbRes.error());
            return dbRes;
        }

        it->second = updatedDev;
        PeerSyncService::instance().notifyDatabaseChanged();
        KMS_LOG_INFO("Device updated in registry & database: " + updatedDev.hostname + " (" + updatedDev.deviceId + ")");
    } else {
        // New registration
        core::DeviceInfo newDev = device;
        if (newDev.status == core::DeviceStatus::Unregistered) {
            newDev.status = core::DeviceStatus::PendingApproval;
        }
        newDev.lastSeen = std::chrono::system_clock::now();

        auto dbRes = db::DatabaseManager::instance().saveDevice(newDev);
        if (!dbRes.isOk()) {
            KMS_LOG_WARN("Failed to persist new device registration to database: " + dbRes.error());
            return dbRes;
        }

        m_devices[device.deviceId] = newDev;
        PeerSyncService::instance().notifyDatabaseChanged();
        KMS_LOG_INFO("New device registered in database: " + newDev.hostname + " (" + newDev.deviceId + ")");
    }
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::approveDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Approved;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device approval to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Device approved by administrator & saved: " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::rejectDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Disabled;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device rejection to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Device rejected/disabled & saved: " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::updateHeartbeat(const core::DeviceId& deviceId, const std::string& currentIp) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Unregistered device sending heartbeat: " + deviceId);
    }
    it->second.lastSeen = std::chrono::system_clock::now();
    if (!currentIp.empty()) {
        it->second.currentIpAddress = currentIp;
    }
    if (it->second.status == core::DeviceStatus::Offline || it->second.status == core::DeviceStatus::Approved) {
        it->second.status = core::DeviceStatus::Online;
    }
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::setDeviceStatus(const core::DeviceId& deviceId, core::DeviceStatus status) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = status;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device status update to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    PeerSyncService::instance().notifyDatabaseChanged();
    return core::Result<void>::ok();
}

std::optional<core::DeviceInfo> DeviceRegistryService::getDevice(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it != m_devices.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getAllDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    list.reserve(m_devices.size());
    for (const auto& [_, dev] : m_devices) {
        list.push_back(dev);
    }
    return list;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getPendingDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::PendingApproval) {
            list.push_back(dev);
        }
    }
    return list;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getOnlineDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
            list.push_back(dev);
        }
    }
    return list;
}

size_t DeviceRegistryService::getOnlineDeviceCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
            ++count;
        }
    }
    return count;
}

core::Result<void> DeviceRegistryService::updateScreenFrame(const core::DeviceId& deviceId, std::vector<uint8_t> frameData, int width, int height) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_screenFrames[deviceId] = ScreenFrameBuffer{std::move(frameData), width, height};
    return core::Result<void>::ok();
}

DeviceRegistryService::ScreenFrameBuffer DeviceRegistryService::getLatestScreenFrame(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_screenFrames.find(deviceId);
    if (it != m_screenFrames.end() && !it->second.data.empty()) {
        return it->second;
    }
    return ScreenFrameBuffer{};
}

} // namespace kms::server::services
