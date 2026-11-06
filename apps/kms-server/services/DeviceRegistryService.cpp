#include "DeviceRegistryService.hpp"
#include "AuditService.hpp"
#include "AuthService.hpp"
#include "StreamSignalingService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Uuid.hpp"
#include "core/security/CryptoUtils.hpp"
#include <set>
#include <string>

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

DeviceRegistryService::~DeviceRegistryService() {
    stopPeriodicSweep();
}

void DeviceRegistryService::startPeriodicSweep(std::chrono::seconds interval) {
    if (m_sweepRunning.load()) return;
    m_sweepRunning.store(true);
    m_sweepThread = std::thread([this, interval]() {
        while (m_sweepRunning.load()) {
            {
                std::unique_lock<std::mutex> lk(m_sweepCvMutex);
                m_sweepCv.wait_for(lk, interval, [this]() { return !m_sweepRunning.load(); });
            }
            if (!m_sweepRunning.load()) break;
            sweepOfflineDevices(std::chrono::seconds(core::constants::HEARTBEAT_TIMEOUT_SECONDS));
        }
    });
    KMS_LOG_INFO("DeviceRegistryService: Periodic background offline sweep started (interval=" + std::to_string(interval.count()) + "s)");
}

void DeviceRegistryService::stopPeriodicSweep() {
    if (m_sweepRunning.exchange(false)) {
        m_sweepCv.notify_all();
        if (m_sweepThread.joinable()) {
            m_sweepThread.join();
        }
        KMS_LOG_INFO("DeviceRegistryService: Periodic background offline sweep stopped.");
    }
}

void DeviceRegistryService::reloadFromDatabase() {
    std::lock_guard<std::mutex> lock(m_mutex);
    (void)db::DatabaseManager::instance().initialize();
    auto devices = db::DatabaseManager::instance().getAllDevices();
    m_devices.clear();
    m_macIndex.clear();
    m_adminDisabledDevices.clear();
    for (const auto& d : devices) {
        m_devices[d.deviceId] = d;
        if (d.status == core::DeviceStatus::Disabled) {
            m_adminDisabledDevices.insert(d.deviceId);
        }
        for (const auto& mac : d.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) {
                m_macIndex[norm] = d.deviceId;
            }
        }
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
    for (const auto& mac : updatedDev.macAddresses) {
        std::string norm = core::normalizeMac(mac);
        if (!norm.empty()) {
            m_macIndex[norm] = updatedDev.deviceId;
        }
    }
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::deleteDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        for (auto iter = m_devices.begin(); iter != m_devices.end(); ++iter) {
            if (iter->second.deviceUuid == deviceId) {
                it = iter;
                break;
            }
        }
    }
    if (it == m_devices.end()) {
        // Not found in memory cache, but must forward deletion to database
        return db::DatabaseManager::instance().deleteDevice(deviceId);
    }

    // 1. Save current state for rollback
    core::DeviceInfo oldDev = it->second;
    std::string actualId = oldDev.deviceId;

    // 2. Remove from memory (Candidate)
    m_devices.erase(it);
    m_screenFrames.erase(actualId);
    m_frameAliasMap.erase(actualId);
    m_frameAliasTimestamp.erase(actualId);
    m_deviceIdToAliases.erase(actualId);  // BUG-001/BUG-003 FIX: Clean up reverse index
    m_pendingCommands.erase(actualId);
    m_deviceLastBroadcastSeq.erase(actualId);
    m_lastHeartbeatPersistedMs.erase(actualId);
    if (!oldDev.deviceUuid.empty()) {
        m_devices.erase(oldDev.deviceUuid);
        m_screenFrames.erase(oldDev.deviceUuid);
    }
    if (!oldDev.hostname.empty()) {
        m_frameAliasMap.erase(oldDev.hostname);
        m_frameAliasTimestamp.erase(oldDev.hostname);
    }
    if (!oldDev.currentIpAddress.empty()) {
        m_frameAliasMap.erase(oldDev.currentIpAddress);
        m_frameAliasTimestamp.erase(oldDev.currentIpAddress);
    }
    for (const auto& mac : oldDev.macAddresses) {
        std::string norm = core::normalizeMac(mac);
        if (!norm.empty()) {
            m_macIndex.erase(norm);
            m_frameAliasMap.erase(norm);
            m_frameAliasTimestamp.erase(norm);
        }
    }

    // 3. Persist deletion to Database on disk
    auto dbRes = db::DatabaseManager::instance().deleteDevice(actualId);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to delete device from database: " + dbRes.error());
        // Rollback memory
        m_devices[actualId] = oldDev;
        for (const auto& mac : oldDev.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) {
                m_macIndex[norm] = oldDev.deviceId;
            }
        }
        return dbRes;
    }

    // Drop ephemeral stream state post-commit (transient by design; rebuilt on next offer).
    StreamSignalingService::instance().clearDeviceSession(actualId);

    KMS_LOG_INFO("Device deleted from registry & database: " + actualId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::registerOrUpdateDevice(const core::DeviceInfo& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    // 1. Match primary identity: stable Device UUID first
    auto it = m_devices.find(device.deviceId);

    // 2. Fall back to MAC address if not found by UUID (pre-enrolled hardware)
    if (it == m_devices.end()) {
        for (const auto& mac : device.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) {
                auto macIt = m_macIndex.find(norm);
                if (macIt != m_macIndex.end()) {
                    it = m_devices.find(macIt->second);
                    if (it != m_devices.end()) {
                        break;
                    }
                }
            }
        }
    }

    // 3. Fall back to IP or Hostname for pre-provisioned devices without hardware MAC binding yet
    if (it == m_devices.end()) {
        auto toLower = [](std::string s) {
            for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        std::string devHostLower = toLower(device.hostname);
        for (auto entry = m_devices.begin(); entry != m_devices.end(); ++entry) {
            if (!entry->second.provisioningSecret.empty() && entry->second.macAddresses.empty()) {
                bool ipMatch = (!entry->second.currentIpAddress.empty() &&
                               entry->second.currentIpAddress != "127.0.0.1" &&
                               entry->second.currentIpAddress != "::1" &&
                               entry->second.currentIpAddress != "localhost" &&
                               (entry->second.currentIpAddress == device.currentIpAddress));
                bool hostMatch = false;
                if (!entry->second.hostname.empty() && !devHostLower.empty()) {
                    std::string exHostLower = toLower(entry->second.hostname);
                    hostMatch = (exHostLower == devHostLower ||
                                 exHostLower == "lab-" + devHostLower ||
                                 devHostLower == "lab-" + exHostLower ||
                                 (!entry->second.assignedSeat.empty() && toLower(entry->second.assignedSeat) == devHostLower));
                }
                if (ipMatch || hostMatch) {
                    it = entry;
                    break;
                }
            }
        }
    }

    if (it != m_devices.end()) {
        // Enforce administrative lifecycle status constraints
        if (it->second.status == core::DeviceStatus::Disabled) {
            return core::Result<void>::err("Device disabled by administrator");
        }
        if (it->second.status == core::DeviceStatus::Revoked) {
            return core::Result<void>::err("Device identity has been revoked");
        }

        // Security check: verify device token if existing device has credentials and is already enrolled
        bool hasHardwareBinding = !it->second.macAddresses.empty();
        bool isEnrolled = (it->second.status == core::DeviceStatus::Online) ||
                          (it->second.status == core::DeviceStatus::InSession) ||
                          (!device.hostname.empty() && !it->second.hostname.empty() && device.hostname != it->second.hostname);
        if (hasHardwareBinding && !device.macAddresses.empty()) {
            bool macMatches = false;
            for (const auto& m : device.macAddresses) {
                if (std::find(it->second.macAddresses.begin(), it->second.macAddresses.end(), m) != it->second.macAddresses.end()) {
                    macMatches = true;
                    break;
                }
            }
            if (!macMatches) {
                isEnrolled = true;
            }
        }
        if (isEnrolled) {
            bool macMatches = false;
            for (const auto& m : device.macAddresses) {
                if (std::find(it->second.macAddresses.begin(), it->second.macAddresses.end(), m) != it->second.macAddresses.end()) {
                    macMatches = true;
                    break;
                }
            }
            // Replay protection: if client provided a provisioning secret for already-enrolled device
            if (!device.provisioningSecret.empty() && it->second.provisioningSecret.empty()) {
                return core::Result<void>::err("Provisioning secret already consumed for enrolled device");
            }
            if (!it->second.authToken.empty()) {
                if (!device.authToken.empty() && !core::security::CryptoUtils::constantTimeCompare(device.authToken, it->second.authToken)) {
                    return core::Result<void>::err("Device token mismatch: unauthorized device update attempt");
                }
                if (!macMatches && device.authToken.empty()) {
                    return core::Result<void>::err("Device token mismatch: unauthorized device update attempt");
                }
            }
        } else {
            // Pre-provisioned device initial claiming
            if (!it->second.provisioningSecret.empty()) {
                if (device.provisioningSecret.empty() ||
                    !core::security::CryptoUtils::constantTimeCompare(device.provisioningSecret, it->second.provisioningSecret)) {
                    return core::Result<void>::err("Invalid or missing provisioning secret for pre-provisioned device");
                }
            }
        }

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
        if (!device.macAddresses.empty()) {
            updatedDev.macAddresses = device.macAddresses;
        }
        if (!device.authToken.empty()) {
            updatedDev.authToken = device.authToken;
        } else if (updatedDev.authToken.empty()) {
            updatedDev.authToken = core::security::CryptoUtils::generateSalt(32);
        }
        // Consume single-use provisioning secret on successful enrollment
        if (!it->second.provisioningSecret.empty() && !device.provisioningSecret.empty()) {
            updatedDev.provisioningSecret.clear();
        }
        if (device.registeredAtMs > 0) {
            updatedDev.registeredAtMs = device.registeredAtMs;
        } else if (updatedDev.registeredAtMs == 0) {
            updatedDev.registeredAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        if (device.status != core::DeviceStatus::Unregistered) {
            updatedDev.status = device.status;
        } else if (updatedDev.status == core::DeviceStatus::Approved || updatedDev.status == core::DeviceStatus::Offline ||
            (!it->second.provisioningSecret.empty())) {
            updatedDev.status = core::DeviceStatus::Approved;
        }

        auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
        if (!dbRes.isOk()) {
            KMS_LOG_WARN("Failed to persist device update to database: " + dbRes.error());
            return dbRes;
        }

        it->second = updatedDev;
        for (const auto& mac : updatedDev.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) {
                m_macIndex[norm] = updatedDev.deviceId;
            }
        }
        KMS_LOG_INFO("Device updated in registry & database: " + updatedDev.hostname + " (" + updatedDev.deviceId + ")");
    } else {
        // New registration
        core::DeviceInfo newDev = device;
        bool isPreProvisioned = !newDev.provisioningSecret.empty() && newDev.registeredAtMs == 0;
        if (!isPreProvisioned && newDev.status == core::DeviceStatus::Unregistered) {
            newDev.status = core::DeviceStatus::PendingApproval;
        }
        if (!isPreProvisioned && newDev.authToken.empty()) {
            newDev.authToken = core::security::CryptoUtils::generateSalt(32);
        }
        if (!isPreProvisioned && newDev.registeredAtMs == 0) {
            newDev.registeredAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }
        newDev.lastSeen = std::chrono::system_clock::now();

        auto dbRes = db::DatabaseManager::instance().saveDevice(newDev);
        if (!dbRes.isOk()) {
            KMS_LOG_WARN("Failed to persist new device registration to database: " + dbRes.error());
            return dbRes;
        }

        m_devices[newDev.deviceId] = newDev;
        for (const auto& mac : newDev.macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) {
                m_macIndex[norm] = newDev.deviceId;
            }
        }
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
    if (it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Cannot approve a revoked device; device must be re-enrolled");
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Approved;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device approval to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    KMS_LOG_INFO("Device approved by administrator & saved: " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::rejectDevice(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Cannot reject an already revoked device");
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Disabled;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device rejection to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    KMS_LOG_INFO("Device rejected/disabled & saved: " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::updateHeartbeat(const core::DeviceId& deviceId, const std::string& currentIp) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Unregistered device sending heartbeat: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Device identity has been revoked");
    }
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    it->second.lastSeen = std::chrono::system_clock::now();
    it->second.lastSeenAtMs = nowMs;
    if (!currentIp.empty()) {
        it->second.currentIpAddress = currentIp;
    }
    bool statusChanged = false;
    if (it->second.status == core::DeviceStatus::Offline || it->second.status == core::DeviceStatus::Approved) {
        it->second.status = core::DeviceStatus::Online;
        statusChanged = true;
    }
    auto& lastPersist = m_lastHeartbeatPersistedMs[deviceId];
    // BUG-012 FIX: Align persistence interval with heartbeat frequency (10s default)
    // Use 10 seconds instead of 15 to ensure more timely DB updates
    if (statusChanged || (nowMs - lastPersist > 10000)) {
        lastPersist = nowMs;
        (void)db::DatabaseManager::instance().saveDevice(it->second);
    }
    // BUG-011: Enforce alias cap after heartbeat updates
    enforceAliasCap();
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::setDeviceStatus(const core::DeviceId& deviceId, core::DeviceStatus status) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Revoked && status != core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Forbidden: Cannot change status of a revoked device");
    }
    if (it->second.status == core::DeviceStatus::PendingApproval && status == core::DeviceStatus::Online) {
        return core::Result<void>::err("Forbidden: Cannot transition pending-approval device directly to Online; must be approved first");
    }

    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = status;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist device status update to database: " + dbRes.error());
        return dbRes;
    }

    it->second = updatedDev;
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::assignDeviceToUser(const core::DeviceId& deviceId, const core::UserId& userId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // 1. Validate User
    auto userOpt = db::DatabaseManager::instance().getUserById(userId);
    if (!userOpt.has_value()) {
        userOpt = db::DatabaseManager::instance().getUserByEmail(userId);
    }
    if (!userOpt.has_value()) {
        userOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(userId);
    }
    if (!userOpt.has_value()) {
        return core::Result<void>::err("User not found: " + userId);
    }
    if (!userOpt->isActive || userOpt->deleted) {
        return core::Result<void>::err("Cannot assign device to inactive or deleted user");
    }

    // 2. Validate Device
    auto devIt = m_devices.find(deviceId);
    if (devIt == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    if (devIt->second.status == core::DeviceStatus::Disabled ||
        devIt->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Cannot assign disabled or revoked device");
    }
    if (devIt->second.status == core::DeviceStatus::PendingApproval) {
        devIt->second.status = core::DeviceStatus::Approved;
    }

    // Idempotent check
    if (devIt->second.currentUserId == userOpt->userId && userOpt->assignedDeviceId == deviceId) {
        return core::Result<void>::ok();
    }

    // 3. Conflict Check: Is device already assigned to another active user?
    if (!devIt->second.currentUserId.empty() && devIt->second.currentUserId != userOpt->userId) {
        auto existingUserOpt = db::DatabaseManager::instance().getUserById(devIt->second.currentUserId);
        if (existingUserOpt && existingUserOpt->isActive && !existingUserOpt->deleted) {
            return core::Result<void>::err("Conflict: Device " + deviceId + " is already assigned to user " + existingUserOpt->email);
        }
    }

    // 4. If user was previously assigned to a different device, unassign old device
    if (!userOpt->assignedDeviceId.empty() && userOpt->assignedDeviceId != deviceId) {
        auto oldDevIt = m_devices.find(userOpt->assignedDeviceId);
        if (oldDevIt != m_devices.end()) {
            oldDevIt->second.currentUserId.clear();
            oldDevIt->second.assignedUserId.clear();
            oldDevIt->second.assignedUserRole.clear();
            oldDevIt->second.revision++;
            (void)db::DatabaseManager::instance().saveDevice(oldDevIt->second);
        }
    }

    // 5. Apply Assignment
    core::DeviceInfo updatedDev = devIt->second;
    updatedDev.currentUserId = userOpt->userId;
    updatedDev.assignedUserId = userOpt->userId;
    updatedDev.assignedUserRole = std::string(core::roleToString(userOpt->role));
    if (updatedDev.status == core::DeviceStatus::PendingApproval || updatedDev.status == core::DeviceStatus::Unregistered) {
        updatedDev.status = core::DeviceStatus::Approved;
    }
    updatedDev.updatedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    updatedDev.revision++;

    core::UserRecord updatedUser = *userOpt;
    updatedUser.assignedDeviceId = deviceId;
    updatedUser.updatedAtMs = updatedDev.updatedAtMs;
    updatedUser.revision++;

    // 6. Atomically persist both to DatabaseManager
    auto devDbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!devDbRes.isOk()) {
        return devDbRes;
    }
    auto userDbRes = db::DatabaseManager::instance().saveUser(updatedUser);
    if (!userDbRes.isOk()) {
        return userDbRes;
    }
    (void)AuthService::instance().updateUser(updatedUser);

    // Transfer/revoke safety: old sessions were issued for the previous device
    // binding. Invalidate them so the previous workstation is rejected immediately
    // and the single-active-session rule cannot block login on the new device.
    // Same dependency direction as the updateUser call above (no new lock order).
    AuthService::instance().invalidateUserSessions(updatedUser.userId);

    devIt->second = updatedDev;
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_ASSIGNED", "SUCCESS", "Assigned device " + deviceId + " to user " + updatedUser.email, deviceId);
    KMS_LOG_INFO("Assigned device " + updatedDev.hostname + " (" + deviceId + ") to user " + updatedUser.email + " (" + updatedUser.userId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::unassignDevice(const core::DeviceId& deviceId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto devIt = m_devices.find(deviceId);
    if (devIt == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }

    std::string previousUserId = devIt->second.currentUserId;
    if (!previousUserId.empty()) {
        auto userOpt = db::DatabaseManager::instance().getUserById(previousUserId);
        if (userOpt) {
            core::UserRecord u = *userOpt;
            u.assignedDeviceId.clear();
            u.updatedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            u.revision++;
            (void)db::DatabaseManager::instance().saveUser(u);
            (void)AuthService::instance().updateUser(u);
        }
        AuthService::instance().invalidateUserSessions(previousUserId);
    }

    core::DeviceInfo updatedDev = devIt->second;
    updatedDev.currentUserId.clear();
    updatedDev.assignedUserId.clear();
    updatedDev.assignedUserRole.clear();
    updatedDev.updatedAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    updatedDev.revision++;

    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) return dbRes;

    devIt->second = updatedDev;
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_UNASSIGNED", "SUCCESS", "Unassigned device " + deviceId, deviceId);
    KMS_LOG_INFO("Unassigned device " + updatedDev.hostname + " (" + deviceId + ")");
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::unassignUser(const core::UserId& userId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto userOpt = db::DatabaseManager::instance().getUserById(userId);
    if (userOpt) {
        core::UserRecord u = *userOpt;
        if (!u.assignedDeviceId.empty()) {
            auto devIt = m_devices.find(u.assignedDeviceId);
            if (devIt != m_devices.end()) {
                devIt->second.currentUserId.clear();
                devIt->second.assignedUserId.clear();
                devIt->second.assignedUserRole.clear();
                devIt->second.revision++;
                (void)db::DatabaseManager::instance().saveDevice(devIt->second);
            }
            u.assignedDeviceId.clear();
            u.revision++;
            (void)db::DatabaseManager::instance().saveUser(u);
        }
    }
    for (auto& [did, d] : m_devices) {
        if (d.currentUserId == userId) {
            d.currentUserId.clear();
            d.assignedUserId.clear();
            d.assignedUserRole.clear();
            d.revision++;
            (void)db::DatabaseManager::instance().saveDevice(d);
        }
    }
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "USER_DEVICE_UNASSIGNED", "SUCCESS", "Unassigned device for user " + userId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::transferDevice(const core::UserId& userId, const core::DeviceId& fromDeviceId, const core::DeviceId& toDeviceId, const std::string& actorId) {
    auto unassignRes = unassignDevice(fromDeviceId, actorId);
    if (!unassignRes.isOk()) return unassignRes;

    auto assignRes = assignDeviceToUser(toDeviceId, userId, actorId);
    if (!assignRes.isOk()) {
        (void)assignDeviceToUser(fromDeviceId, userId, actorId);
        return assignRes;
    }

    AuthService::instance().invalidateUserSessions(userId);
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_TRANSFERRED", "SUCCESS", "Transferred user " + userId + " from device " + fromDeviceId + " to " + toDeviceId, toDeviceId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::disableDevice(const core::DeviceId& deviceId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Cannot disable an already revoked device");
    }
    if (it->second.status == core::DeviceStatus::PendingApproval) {
        return core::Result<void>::err("Cannot disable a pending device; device has not been approved");
    }
    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Disabled;
    updatedDev.revision++;
    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) return dbRes;
    it->second = updatedDev;
    m_adminDisabledDevices.insert(deviceId);
    if (!updatedDev.currentUserId.empty()) {
        AuthService::instance().invalidateUserSessions(updatedDev.currentUserId);
    }
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_DISABLED", "SUCCESS", "Disabled device " + deviceId, deviceId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::enableDevice(const core::DeviceId& deviceId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<void>::err("Cannot enable a revoked device; credentials have been permanently revoked");
    }
    if (it->second.status == core::DeviceStatus::PendingApproval) {
        return core::Result<void>::err("Cannot enable a pending-approval device; use approve endpoint");
    }
    core::DeviceInfo updatedDev = it->second;
    updatedDev.status = core::DeviceStatus::Approved;
    updatedDev.revision++;
    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) return dbRes;
    it->second = updatedDev;
    m_adminDisabledDevices.erase(deviceId);
    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_ENABLED", "SUCCESS", "Enabled device " + deviceId, deviceId);
    return core::Result<void>::ok();
}

core::Result<void> DeviceRegistryService::revokeDevice(const core::DeviceId& deviceId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<void>::err("Device not found: " + deviceId);
    }
    core::DeviceInfo updatedDev = it->second;
    updatedDev.authToken.clear();
    updatedDev.status = core::DeviceStatus::Revoked;
    std::string prevUser = updatedDev.currentUserId;
    if (prevUser.empty()) prevUser = updatedDev.assignedUserId;
    updatedDev.currentUserId.clear();
    updatedDev.assignedUserId.clear();
    updatedDev.assignedUserRole.clear();
    updatedDev.revision++;
    auto dbRes = db::DatabaseManager::instance().saveDevice(updatedDev);
    if (!dbRes.isOk()) return dbRes;
    it->second = updatedDev;

    if (!prevUser.empty()) {
        auto userOpt = db::DatabaseManager::instance().getUserById(prevUser);
        if (userOpt) {
            core::UserRecord u = *userOpt;
            u.assignedDeviceId.clear();
            (void)db::DatabaseManager::instance().saveUser(u);
            (void)AuthService::instance().updateUser(u);
            AuthService::instance().invalidateUserSessions(prevUser);
        }
    }

    AuditService::instance().recordEvent(actorId.empty() ? "admin" : actorId, core::UserRole::Admin, "DEVICE_REVOKED", "SUCCESS", "Revoked credentials for device " + deviceId, deviceId);
    return core::Result<void>::ok();
}

core::Result<std::string> DeviceRegistryService::rotateDeviceCredentials(const core::DeviceId& deviceId, const std::string& actorId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return core::Result<std::string>::err("Device not found: " + deviceId);
    }
    if (it->second.status == core::DeviceStatus::Disabled || it->second.status == core::DeviceStatus::Revoked) {
        return core::Result<std::string>::err("Cannot rotate credentials for disabled or revoked device");
    }
    // BUG-002 FIX: Save old token for rollback on DB failure
    std::string oldTok = it->second.authToken;
    std::string newTok = core::security::CryptoUtils::generateSalt(32);
    it->second.authToken = newTok;
    it->second.revision++;
    auto dbRes = db::DatabaseManager::instance().saveDevice(it->second);
    if (!dbRes.isOk()) {
        // Rollback: restore old token on DB failure
        it->second.authToken = oldTok;
        it->second.revision--;
        return core::Result<std::string>::err("Failed to persist rotated credentials: " + dbRes.error());
    }
    AuditService::instance().recordEvent(actorId.empty() ? "system" : actorId, core::UserRole::Admin, "DEVICE_CREDENTIALS_ROTATED", "SUCCESS", "Rotated credentials for device " + deviceId, deviceId);
    KMS_LOG_INFO("Rotated credentials for device " + it->second.hostname + " (" + deviceId + ")");
    return core::Result<std::string>::ok(newTok);
}

std::optional<core::DeviceInfo> DeviceRegistryService::getUserDevice(const core::UserId& userId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, dev] : m_devices) {
        if (dev.currentUserId == userId || dev.assignedUserId == userId) {
            return dev;
        }
    }
    auto userOpt = db::DatabaseManager::instance().getUserById(userId);
    if (userOpt && !userOpt->assignedDeviceId.empty()) {
        auto devIt = m_devices.find(userOpt->assignedDeviceId);
        if (devIt != m_devices.end()) {
            return devIt->second;
        }
    }
    return std::nullopt;
}

std::optional<core::UserRecord> DeviceRegistryService::getDeviceUser(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it != m_devices.end() && !it->second.currentUserId.empty()) {
        return db::DatabaseManager::instance().getUserById(it->second.currentUserId);
    }
    return std::nullopt;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getAvailableDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    for (const auto& [_, dev] : m_devices) {
        if (dev.currentUserId.empty() && dev.status != core::DeviceStatus::Disabled && dev.status != core::DeviceStatus::Unregistered) {
            list.push_back(dev);
        }
    }
    return list;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getAssignedDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::DeviceInfo> list;
    for (const auto& [_, dev] : m_devices) {
        if (!dev.currentUserId.empty()) {
            list.push_back(dev);
        }
    }
    return list;
}

std::optional<core::DeviceInfo> DeviceRegistryService::getByMac(const std::string& mac) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string norm = core::normalizeMac(mac);
    if (norm.empty()) {
        return std::nullopt;
    }
    auto it = m_macIndex.find(norm);
    if (it != m_macIndex.end()) {
        auto devIt = m_devices.find(it->second);
        if (devIt != m_devices.end()) {
            return devIt->second;
        }
    }
    for (const auto& [id, dev] : m_devices) {
        for (const auto& m : dev.macAddresses) {
            if (core::normalizeMac(m) == norm) {
                return dev;
            }
        }
    }
    return std::nullopt;
}

std::optional<core::DeviceInfo> DeviceRegistryService::getDevice(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_devices.find(deviceId);
    if (it != m_devices.end()) {
        return it->second;
    }
    // Check normalized MAC
    std::string norm = core::normalizeMac(deviceId);
    if (!norm.empty()) {
        auto macIt = m_macIndex.find(norm);
        if (macIt != m_macIndex.end()) {
            auto devIt = m_devices.find(macIt->second);
            if (devIt != m_devices.end()) {
                return devIt->second;
            }
        }
    }
    // Also check aliases / hostname / IP
    for (const auto& [id, dev] : m_devices) {
        if (!dev.hostname.empty() && dev.hostname == deviceId) {
            return dev;
        }
        if (!dev.currentIpAddress.empty() && dev.currentIpAddress == deviceId) {
            return dev;
        }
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
    list.reserve(m_devices.size());
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::PendingApproval) {
            list.push_back(dev);
        }
    }
    return list;
}

std::vector<core::DeviceInfo> DeviceRegistryService::getOnlineDevices() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::system_clock::now();
    std::vector<core::DeviceInfo> list;
    list.reserve(m_devices.size());
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - dev.lastSeen);
            if (elapsed <= std::chrono::seconds(core::constants::HEARTBEAT_TIMEOUT_SECONDS)) {
                list.push_back(dev);
            }
        }
    }
    return list;
}

size_t DeviceRegistryService::getOnlineDeviceCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::system_clock::now();
    size_t count = 0;
    for (const auto& [_, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - dev.lastSeen);
            if (elapsed <= std::chrono::seconds(core::constants::HEARTBEAT_TIMEOUT_SECONDS)) {
                ++count;
            }
        }
    }
    return count;
}

size_t DeviceRegistryService::sweepOfflineDevices(std::chrono::seconds timeout) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto now = std::chrono::system_clock::now();
    size_t count = 0;
    std::vector<core::DeviceInfo> sweptDevs;
    for (auto& [id, dev] : m_devices) {
        if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
            auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - dev.lastSeen);
            if (elapsed > timeout) {
                dev.status = core::DeviceStatus::Offline;
                sweptDevs.push_back(dev);
                m_screenFrames.erase(dev.deviceId);
                ++count;
                KMS_LOG_INFO("Device timed out and marked offline: " + dev.hostname + " (" + dev.deviceId + ")");
            }
        }
    }
    if (!sweptDevs.empty()) {
        if (db::DatabaseManager::instance().getStorageBackend() == "postgres") {
            for (const auto& dev : sweptDevs) {
                (void)db::DatabaseManager::instance().saveDevice(dev);
            }
        } else {
            // In JSON mode, saving one device persists the entire updated in-memory database to disk once
            (void)db::DatabaseManager::instance().saveDevice(sweptDevs.back());
        }
    }
    return count;
}

// BUG-011: Helper to enforce alias cap (called after any alias insertion)
void DeviceRegistryService::enforceAliasCap() {
    // Alias entries are cheap (two small map nodes each): size the cap for a
    // full 60-workstation lab where each device carries a UUID + hostname +
    // IP + several MAC aliases (~8 per device => ~480). LRU eviction below
    // keeps only the coldest aliases out; the old 100-entry cap thrashed
    // live aliases and forced repeated O(n) registry scans on every fetch.
    static constexpr size_t kMaxFrameAliases = 1024;
    while (m_frameAliasMap.size() > kMaxFrameAliases) {
        auto oldest = m_frameAliasTimestamp.begin();
        for (auto it = m_frameAliasTimestamp.begin(); it != m_frameAliasTimestamp.end(); ++it) {
            if (it->second < oldest->second) {
                oldest = it;
            }
        }
        if (oldest != m_frameAliasTimestamp.end()) {
            m_frameAliasMap.erase(oldest->first);
            m_frameAliasTimestamp.erase(oldest);
        } else {
            m_frameAliasMap.clear();
            m_frameAliasTimestamp.clear();
            break;
        }
    }
}

core::Result<void> DeviceRegistryService::updateScreenFrame(const core::DeviceId& deviceId, std::vector<uint8_t> frameData, int width, int height) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // Sanitize scope ID if IPv6
    std::string cleanId = deviceId;
    size_t pctPos = cleanId.find('%');
    if (pctPos != std::string::npos) {
        cleanId = cleanId.substr(0, pctPos);
    }

    // Determine canonical device ID
    core::DeviceId canonicalId = cleanId.empty() ? deviceId : cleanId;
    const core::DeviceInfo* matchedDev = nullptr;

    auto itDev = m_devices.find(canonicalId);
    if (itDev != m_devices.end()) {
        canonicalId = itDev->second.deviceId;
        matchedDev = &itDev->second;
    } else {
        // Search registry by alias
        for (const auto& [id, dev] : m_devices) {
            if (id == deviceId || id == cleanId ||
                (!dev.hostname.empty() && (dev.hostname == deviceId || dev.hostname == cleanId)) ||
                (!dev.currentIpAddress.empty() && (dev.currentIpAddress == deviceId || dev.currentIpAddress == cleanId))) {
                canonicalId = dev.deviceId;
                matchedDev = &dev;
                break;
            }
        }
    }

    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // Heap-safety: the serve path renders width*height*4 raw bytes. Reject
    // absurd dimensions and short buffers up front instead of over-reading.
    if (width <= 0 || height <= 0 || width > 7680 || height > 4320) {
        return core::Result<void>::err("Invalid screen frame dimensions");
    }
    // BUG-001: Safe multiplication check against 256MB limit
    int64_t safe_w = static_cast<int64_t>(width);
    int64_t safe_h = static_cast<int64_t>(height);
    int64_t frame_size = safe_w * safe_h * 4;
    const int64_t k_max_frame_bytes = 256 * 1024 * 1024; // 256 MB
    if (frame_size > k_max_frame_bytes) {
        return core::Result<void>::err("Frame size exceeds 256MB limit");
    }
    if (frameData.empty()) {
        return core::Result<void>::err("Screen frame payload is empty");
    }
    const bool isBmp = (frameData.size() >= 2 && frameData[0] == 'B' && frameData[1] == 'M');
    if (!isBmp && frameData.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4) {
        return core::Result<void>::err("Screen frame buffer smaller than its dimensions");
    }

    // Store single canonical frame buffer (moves memory, no duplication)
    m_screenFrames[canonicalId] = ScreenFrameBuffer{std::move(frameData), width, height, nowMs};

    // BUG-003: Populate reverse index for efficient alias eviction
    // (Will be maintained during eviction below)
    if (matchedDev) {
        auto& aliases = m_deviceIdToAliases[canonicalId];
        aliases.clear();
        if (!matchedDev->hostname.empty()) aliases.insert(matchedDev->hostname);
        if (!matchedDev->currentIpAddress.empty()) aliases.insert(matchedDev->currentIpAddress);
        if (!matchedDev->deviceUuid.empty()) aliases.insert(matchedDev->deviceUuid);
        for (const auto& mac : matchedDev->macAddresses) {
            std::string norm = core::normalizeMac(mac);
            if (!norm.empty()) aliases.insert(norm);
        }
    }

    // Frame cache memory bounds: total bytes + count + TTL
    constexpr size_t kMaxTotalFrameBytes = 256 * 1024 * 1024; // 256 MB
    constexpr size_t kMaxFrameCount = 100;
    constexpr int64_t kFrameTTLMs = 60000; // 60 seconds

    // Evict stale frames (TTL)
    for (auto it = m_screenFrames.begin(); it != m_screenFrames.end(); ) {
        if (nowMs - it->second.timestampMs > kFrameTTLMs) {
            std::string evictedId = it->first;
            it = m_screenFrames.erase(it);
            // BUG-003/BUG-005: Use reverse index to efficiently remove aliases
            auto alias_it = m_deviceIdToAliases.find(evictedId);
            if (alias_it != m_deviceIdToAliases.end()) {
                for (const auto& alias : alias_it->second) {
                    m_frameAliasMap.erase(alias);
                    m_frameAliasTimestamp.erase(alias);
                }
                m_deviceIdToAliases.erase(alias_it);
            } else {
                // Fallback for entries not in reverse index
                for (auto aliasIt = m_frameAliasMap.begin(); aliasIt != m_frameAliasMap.end(); ) {
                    if (aliasIt->second == evictedId) {
                        m_frameAliasTimestamp.erase(aliasIt->first);
                        aliasIt = m_frameAliasMap.erase(aliasIt);
                    } else {
                        ++aliasIt;
                    }
                }
            }
        } else {
            ++it;
        }
    }

    // Cap total frame bytes (evict oldest first)
    size_t totalBytes = 0;
    for (const auto& kv : m_screenFrames) {
        totalBytes += kv.second.data.size();
    }
    while (totalBytes > kMaxTotalFrameBytes && !m_screenFrames.empty()) {
        auto oldestIt = m_screenFrames.begin();
        for (auto it = m_screenFrames.begin(); it != m_screenFrames.end(); ++it) {
            if (it->second.timestampMs < oldestIt->second.timestampMs) {
                oldestIt = it;
            }
        }
        totalBytes -= oldestIt->second.data.size();
        std::string evictedId = oldestIt->first;
        m_screenFrames.erase(oldestIt);
        // BUG-003: Use reverse index
        auto alias_it = m_deviceIdToAliases.find(evictedId);
        if (alias_it != m_deviceIdToAliases.end()) {
            for (const auto& alias : alias_it->second) {
                m_frameAliasMap.erase(alias);
                m_frameAliasTimestamp.erase(alias);
            }
            m_deviceIdToAliases.erase(alias_it);
        } else {
            for (auto aliasIt = m_frameAliasMap.begin(); aliasIt != m_frameAliasMap.end(); ) {
                if (aliasIt->second == evictedId) {
                    m_frameAliasTimestamp.erase(aliasIt->first);
                    aliasIt = m_frameAliasMap.erase(aliasIt);
                } else {
                    ++aliasIt;
                }
            }
        }
    }

    // Cap frame count (fallback)
    while (m_screenFrames.size() >= kMaxFrameCount) {
        auto oldestIt = m_screenFrames.begin();
        for (auto it = m_screenFrames.begin(); it != m_screenFrames.end(); ++it) {
            if (it->second.timestampMs < oldestIt->second.timestampMs) {
                oldestIt = it;
            }
        }
        std::string evictedId = oldestIt->first;
        m_screenFrames.erase(oldestIt);
        // BUG-003: Use reverse index
        auto alias_it = m_deviceIdToAliases.find(evictedId);
        if (alias_it != m_deviceIdToAliases.end()) {
            for (const auto& alias : alias_it->second) {
                m_frameAliasMap.erase(alias);
                m_frameAliasTimestamp.erase(alias);
            }
            m_deviceIdToAliases.erase(alias_it);
        } else {
            for (auto aliasIt = m_frameAliasMap.begin(); aliasIt != m_frameAliasMap.end(); ) {
                if (aliasIt->second == evictedId) {
                    m_frameAliasTimestamp.erase(aliasIt->first);
                    aliasIt = m_frameAliasMap.erase(aliasIt);
                } else {
                    ++aliasIt;
                }
            }
        }
    }

    // BUG-005: Combine TTL pruning and cap enforcement into single atomic pass
    // Prune expired aliases (TTL: 60s) to prevent memory leaks
    for (auto it = m_frameAliasTimestamp.begin(); it != m_frameAliasTimestamp.end(); ) {
        if (nowMs - it->second > 60000) {
            m_frameAliasMap.erase(it->first);
            it = m_frameAliasTimestamp.erase(it);
        } else {
            ++it;
        }
    }

    // BUG-011: Enforce alias cap (now a reusable helper)
    enforceAliasCap();

    return core::Result<void>::ok();
}

DeviceRegistryService::ScreenFrameBuffer DeviceRegistryService::getLatestScreenFrame(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // Helper lambda to lookup a key in canonical storage
    auto findFrame = [this, nowMs](const std::string& key) -> const ScreenFrameBuffer* {
        auto itAlias = m_frameAliasMap.find(key);
        if (itAlias != m_frameAliasMap.end()) {
            // BUG-013 FIX: Update alias timestamp on access to prevent premature eviction
            m_frameAliasTimestamp[key] = nowMs;
            auto itFrame = m_screenFrames.find(itAlias->second);
            if (itFrame != m_screenFrames.end() && !itFrame->second.data.empty()) {
                return &itFrame->second;
            }
        }
        auto itDirect = m_screenFrames.find(key);
        if (itDirect != m_screenFrames.end() && !itDirect->second.data.empty()) {
            return &itDirect->second;
        }
        return nullptr;
    };

    // Check normalized MAC address first
    std::string normMac = core::normalizeMac(deviceId);
    if (!normMac.empty()) {
        auto itMac = m_macIndex.find(normMac);
        if (itMac != m_macIndex.end()) {
            const auto* frame = findFrame(itMac->second);
            if (frame) return *frame;
        }
    }

    // 1. Direct match or alias lookup
    if (const auto* frame = findFrame(deviceId)) {
        return *frame;
    }

    // 2. Stripped scope ID match
    std::string cleanId = deviceId;
    size_t pctPos = cleanId.find('%');
    if (pctPos != std::string::npos) {
        cleanId = cleanId.substr(0, pctPos);
        if (const auto* frame = findFrame(cleanId)) {
            return *frame;
        }
    }

    // 3. Search registry device aliases
    for (const auto& [id, dev] : m_devices) {
        if (id == deviceId || id == cleanId ||
            (!dev.hostname.empty() && (dev.hostname == deviceId || dev.hostname == cleanId)) ||
            (!dev.currentIpAddress.empty() && (dev.currentIpAddress == deviceId || dev.currentIpAddress == cleanId))) {
            if (const auto* frame = findFrame(dev.deviceId)) return *frame;
            if (!dev.hostname.empty()) {
                if (const auto* frame = findFrame(dev.hostname)) return *frame;
            }
            if (!dev.currentIpAddress.empty()) {
                if (const auto* frame = findFrame(dev.currentIpAddress)) return *frame;
            }
        }
    }

    // Isolated per-device feed: no global fallback across disparate machines (Privacy protection)
    return ScreenFrameBuffer{};
}

void DeviceRegistryService::queueCommand(const core::DeviceId& deviceId, const DeviceCommand& cmd) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto& q = m_pendingCommands[deviceId];
    // Phase 9: idempotency — retries reuse the same commandId; ignore an
    // exact duplicate already pending instead of executing twice.
    for (const auto& existing : q) {
        if (existing.commandId == cmd.commandId) return;
    }
    q.push_back(cmd);
    // Cap per-device pending queue to prevent memory exhaustion
    constexpr size_t kMaxPendingPerDevice = 200;
    if (q.size() > kMaxPendingPerDevice) {
        q.erase(q.begin(), q.begin() + (q.size() - kMaxPendingPerDevice));
    }
    // Phase 9: every queued command starts life as QUEUED for traceability.
    CommandOutcome oc;
    oc.commandId = cmd.commandId;
    oc.action = cmd.action;
    oc.targetDeviceId = deviceId;
    oc.status = "QUEUED";
    oc.updatedMs = cmd.timestampMs;
    m_commandOutcomes[cmd.commandId] = oc;

    // BUG-012: Track per-device command IDs for targeted eviction
    auto& deviceCmdIds = m_deviceCommandIds[deviceId];
    deviceCmdIds.push_back(cmd.commandId);

    // Per-device cap: keep only 100 most recent outcomes for this device
    constexpr size_t kMaxOutcomesPerDevice = 100;
    while (deviceCmdIds.size() > kMaxOutcomesPerDevice) {
        std::string oldId = deviceCmdIds.front();
        deviceCmdIds.pop_front();
        m_commandOutcomes.erase(oldId);
    }

    // Global cap: keep only 1000 total outcomes across all devices
    constexpr size_t kMaxGlobalOutcomes = 1000;
    while (m_commandOutcomes.size() > kMaxGlobalOutcomes) {
        m_commandOutcomes.erase(m_commandOutcomes.begin());
    }
}

void DeviceRegistryService::queueBroadcastCommand(const DeviceCommand& cmd) {
    std::lock_guard<std::mutex> lock(m_mutex);
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // 1. Prune broadcasts older than TTL (60 seconds)
    for (auto it = m_broadcastHistory.begin(); it != m_broadcastHistory.end(); ) {
        if (nowMs - it->timestampMs > 60000) {
            it = m_broadcastHistory.erase(it);
        } else {
            ++it;
        }
    }

    // 2. Cap broadcast queue size (max 50)
    while (m_broadcastHistory.size() >= 50) {
        m_broadcastHistory.erase(m_broadcastHistory.begin());
    }

    m_broadcastHistory.push_back(BroadcastItem{m_nextBroadcastSeq++, nowMs, cmd});
    // Phase 9: broadcast commands are traceable too (fleet target).
    CommandOutcome oc;
    oc.commandId = cmd.commandId;
    oc.action = cmd.action;
    oc.targetDeviceId = "*";
    oc.status = "QUEUED";
    oc.updatedMs = nowMs;
    m_commandOutcomes[cmd.commandId] = oc;

    // BUG-012: Track in a synthetic * device for broadcast
    auto& broadcastCmdIds = m_deviceCommandIds["*"];
    broadcastCmdIds.push_back(cmd.commandId);

    // Per-broadcast cap: keep only 100 most recent broadcast outcomes
    constexpr size_t kMaxOutcomesPerBroadcast = 100;
    while (broadcastCmdIds.size() > kMaxOutcomesPerBroadcast) {
        std::string oldId = broadcastCmdIds.front();
        broadcastCmdIds.pop_front();
        m_commandOutcomes.erase(oldId);
    }

    // Global cap: keep only 1000 total outcomes across all devices
    constexpr size_t kMaxGlobalOutcomes = 1000;
    while (m_commandOutcomes.size() > kMaxGlobalOutcomes) {
        m_commandOutcomes.erase(m_commandOutcomes.begin());
    }
}

std::vector<DeviceRegistryService::DeviceCommand> DeviceRegistryService::popPendingCommands(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // 1. Prune expired broadcasts (TTL 60 seconds)
    for (auto it = m_broadcastHistory.begin(); it != m_broadcastHistory.end(); ) {
        if (nowMs - it->timestampMs > 60000) {
            it = m_broadcastHistory.erase(it);
        } else {
            ++it;
        }
    }

    // 2. Deliver un-consumed broadcast commands exactly once per device
    std::vector<DeviceCommand> cmds;
    auto itSeq = m_deviceLastBroadcastSeq.find(deviceId);
    uint64_t lastSeq = (itSeq != m_deviceLastBroadcastSeq.end()) ? itSeq->second : 0;
    uint64_t maxSeq = lastSeq;
    for (const auto& item : m_broadcastHistory) {
        if (item.seq > lastSeq) {
            cmds.push_back(item.cmd);
            if (item.seq > maxSeq) {
                maxSeq = item.seq;
            }
        }
    }
    m_deviceLastBroadcastSeq[deviceId] = maxSeq;

    // 3. Clear consumed broadcasts if all active online devices have seen them
    if (!m_devices.empty()) {
        uint64_t minSeenSeq = UINT64_MAX;
        size_t activeCount = 0;
        for (const auto& [id, dev] : m_devices) {
            if (dev.status == core::DeviceStatus::Online || dev.status == core::DeviceStatus::InSession) {
                ++activeCount;
                auto itSeq = m_deviceLastBroadcastSeq.find(id);
                uint64_t seq = (itSeq != m_deviceLastBroadcastSeq.end()) ? itSeq->second : 0;
                if (seq < minSeenSeq) {
                    minSeenSeq = seq;
                }
            }
        }
        if (activeCount <= 1 && maxSeq > 0) {
            minSeenSeq = maxSeq;
        }
        if (minSeenSeq > 0 && minSeenSeq != UINT64_MAX) {
            for (auto it = m_broadcastHistory.begin(); it != m_broadcastHistory.end(); ) {
                if (it->seq <= minSeenSeq) {
                    it = m_broadcastHistory.erase(it);
                } else {
                    ++it;
                }
            }
        }
    } else if (maxSeq > 0) {
        for (auto it = m_broadcastHistory.begin(); it != m_broadcastHistory.end(); ) {
            if (it->seq <= maxSeq) {
                it = m_broadcastHistory.erase(it);
            } else {
                ++it;
            }
        }
    }

    // 4. Cap broadcast queue size (max 20 entries)
    while (m_broadcastHistory.size() > 20) {
        m_broadcastHistory.erase(m_broadcastHistory.begin());
    }

    // 5. Add targeted commands for this device and clear them
    auto it = m_pendingCommands.find(deviceId);
    if (it != m_pendingCommands.end()) {
        cmds.insert(cmds.end(), it->second.begin(), it->second.end());
        m_pendingCommands.erase(it);
    }
    // Phase 9: mark popped commands DELIVERED (picked up on heartbeat).
    // Execution results arrive later via reportCommandResult.
    for (const auto& c : cmds) {
        auto oit = m_commandOutcomes.find(c.commandId);
        if (oit != m_commandOutcomes.end() && oit->second.status == "QUEUED") {
            oit->second.status = "DELIVERED";
            oit->second.updatedMs = nowMs;
        }
    }

    return cmds;
}

bool DeviceRegistryService::isAdministrativelyDisabled(const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_adminDisabledDevices.find(deviceId) != m_adminDisabledDevices.end();
}

void DeviceRegistryService::markAdministrativelyDisabled(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_adminDisabledDevices.insert(deviceId);
}

void DeviceRegistryService::unmarkAdministrativelyDisabled(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_adminDisabledDevices.erase(deviceId);
}

std::string DeviceRegistryService::queueCommandTracked(const core::DeviceId& deviceId,
                                                       const std::string& action,
                                                       const std::string& payload,
                                                       const std::string& actorId) {
    DeviceCommand cmd;
    cmd.commandId = core::Uuid::generateV4();
    cmd.action = action;
    cmd.payload = payload;
    cmd.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    queueCommand(deviceId, cmd);
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_commandOutcomes.find(cmd.commandId);
    if (it != m_commandOutcomes.end()) it->second.actorId = actorId;
    return cmd.commandId;
}

std::string DeviceRegistryService::queueBroadcastTracked(const std::string& action,
                                                         const std::string& payload,
                                                         const std::string& actorId) {
    DeviceCommand cmd;
    cmd.commandId = core::Uuid::generateV4();
    cmd.action = action;
    cmd.payload = payload;
    cmd.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    queueBroadcastCommand(cmd);
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_commandOutcomes.find(cmd.commandId);
    if (it != m_commandOutcomes.end()) it->second.actorId = actorId;
    return cmd.commandId;
}

void DeviceRegistryService::reportCommandResult(const std::string& commandId,
                                                const std::string& status,
                                                const std::string& detail) {
    static const std::set<std::string> kAllowed = {
        "ACCEPTED", "QUEUED", "DELIVERED", "EXECUTED", "REJECTED", "TIMEOUT", "FAILED"};
    if (commandId.empty() || kAllowed.count(status) == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_commandOutcomes.find(commandId);
    if (it == m_commandOutcomes.end()) {
        // Unknown id (e.g. restarted server): still record agent truth.
        CommandOutcome oc;
        oc.commandId = commandId;
        oc.status = status;
        oc.detail = detail.substr(0, 512);
        oc.updatedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        m_commandOutcomes[commandId] = oc;
        return;
    }
    // Terminal states win: never regress EXECUTED/FAILED back to DELIVERED.
    static const std::set<std::string> kTerminal = {"EXECUTED", "REJECTED", "TIMEOUT", "FAILED"};
    if (kTerminal.count(it->second.status) != 0) return;
    it->second.status = status;
    it->second.detail = detail.substr(0, 512);
    it->second.updatedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::optional<DeviceRegistryService::CommandOutcome>
DeviceRegistryService::getCommandOutcome(const std::string& commandId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_commandOutcomes.find(commandId);
    if (it == m_commandOutcomes.end()) return std::nullopt;
    return it->second;
}

} // namespace kms::server::services
