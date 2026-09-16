#include "DeviceRegistryService.hpp"
#include "PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/logging/Logger.hpp"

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
    it->second = device;
    (void)db::DatabaseManager::instance().saveDevice(device);
    PeerSyncService::instance().notifyDatabaseChanged();
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::deleteDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_devices.erase(deviceId);
    m_screenFrames.erase(deviceId);
    (void)db::DatabaseManager::instance().deleteDevice(deviceId);
    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Device deleted from registry & database: " + deviceId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::registerOrUpdateDevice(const core::DeviceInfo& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(device.deviceId);
    if (it != m_devices.end()) {
        it->second.hostname = device.hostname;
        it->second.currentIpAddress = device.currentIpAddress;
        it->second.osType = device.osType;
        it->second.osVersion = device.osVersion;
        it->second.cpuArchitecture = device.cpuArchitecture;
        it->second.agentVersion = device.agentVersion;
        it->second.capabilities = device.capabilities;
        it->second.lastSeen = std::chrono::system_clock::now();
        if (it->second.status == core::DeviceStatus::Approved || it->second.status == core::DeviceStatus::Offline) {
            it->second.status = core::DeviceStatus::Online;
        }
        (void)db::DatabaseManager::instance().saveDevice(it->second);
        PeerSyncService::instance().notifyDatabaseChanged();
        KMS_LOG_INFO("Device updated in registry & database: " + device.hostname + " (" + device.deviceId + ")");
    } else {
        core::DeviceInfo newDev = device;
        if (newDev.status == core::DeviceStatus::Unregistered) {
            newDev.status = core::DeviceStatus::PendingApproval;
        }
        newDev.lastSeen = std::chrono::system_clock::now();
        m_devices[device.deviceId] = newDev;
        (void)db::DatabaseManager::instance().saveDevice(newDev);
        PeerSyncService::instance().notifyDatabaseChanged();
        KMS_LOG_INFO("New device registered in database: " + device.hostname + " (" + device.deviceId + ")");
    }
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::approveDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    it->second.status = core::DeviceStatus::Approved;
    (void)db::DatabaseManager::instance().saveDevice(it->second);
    KMS_LOG_INFO("Device approved by administrator & saved: " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::rejectDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    it->second.status = core::DeviceStatus::Disabled;
    (void)db::DatabaseManager::instance().saveDevice(it->second);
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
    it->second.status = status;
    (void)db::DatabaseManager::instance().saveDevice(it->second);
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

core::Result<void> DeviceRegistryService::updateScreenFrame(const core::DeviceId& deviceId, std::vector<uint8_t> frameData, int /*width*/, int /*height*/) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_screenFrames[deviceId] = std::move(frameData);
    return core::Result<void>::ok();
}

std::vector<uint8_t> DeviceRegistryService::getLatestScreenFrame(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_screenFrames.find(deviceId);
    if (it != m_screenFrames.end()) {
        return it->second;
    }
    return {};
}

} // namespace kms::server::services
