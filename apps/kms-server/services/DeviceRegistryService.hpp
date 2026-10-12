#pragma once

#include "core/devices/DeviceInfo.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/common/Result.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include <map>
#include <mutex>
#include <vector>
#include <optional>
#include <chrono>
#include <thread>
#include <atomic>
#include <condition_variable>

namespace kms::server::services {

class DeviceRegistryService {
public:
    static DeviceRegistryService& instance();

    [[nodiscard]] core::Result<void> registerOrUpdateDevice(const core::DeviceInfo& device);
    [[nodiscard]] core::Result<void> updateDevice(const core::DeviceInfo& device);
    [[nodiscard]] core::Result<void> deleteDevice(const core::DeviceId& deviceId);
    [[nodiscard]] core::Result<void> approveDevice(const core::DeviceId& deviceId);
    [[nodiscard]] core::Result<void> rejectDevice(const core::DeviceId& deviceId);
    [[nodiscard]] core::Result<void> updateHeartbeat(const core::DeviceId& deviceId, const std::string& currentIp);
    [[nodiscard]] core::Result<void> setDeviceStatus(const core::DeviceId& deviceId, core::DeviceStatus status);

    // User <-> Physical Device Binding & Management
    [[nodiscard]] core::Result<void> assignDeviceToUser(const core::DeviceId& deviceId, const core::UserId& userId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> unassignDevice(const core::DeviceId& deviceId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> unassignUser(const core::UserId& userId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> transferDevice(const core::UserId& userId, const core::DeviceId& fromDeviceId, const core::DeviceId& toDeviceId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> disableDevice(const core::DeviceId& deviceId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> enableDevice(const core::DeviceId& deviceId, const std::string& actorId = "");
    [[nodiscard]] core::Result<void> revokeDevice(const core::DeviceId& deviceId, const std::string& actorId = "");
    [[nodiscard]] core::Result<std::string> rotateDeviceCredentials(const core::DeviceId& deviceId, const std::string& actorId = "");

    [[nodiscard]] std::optional<core::DeviceInfo> getDevice(const core::DeviceId& deviceId) const;
    [[nodiscard]] std::optional<core::DeviceInfo> getByMac(const std::string& mac) const;
    [[nodiscard]] std::optional<core::DeviceInfo> getUserDevice(const core::UserId& userId) const;
    [[nodiscard]] std::optional<core::UserRecord> getDeviceUser(const core::DeviceId& deviceId) const;
    [[nodiscard]] std::vector<core::DeviceInfo> getAllDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getPendingDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getOnlineDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getAvailableDevices() const;
    [[nodiscard]] std::vector<core::DeviceInfo> getAssignedDevices() const;
    [[nodiscard]] size_t getOnlineDeviceCount() const;
    [[nodiscard]] size_t sweepOfflineDevices(std::chrono::seconds timeout = std::chrono::seconds(core::constants::HEARTBEAT_TIMEOUT_SECONDS));
    void startPeriodicSweep(std::chrono::seconds interval = std::chrono::seconds(10));
    void stopPeriodicSweep();

struct ScreenFrameBuffer {
    std::vector<uint8_t> data;
    int width{1280};
    int height{720};
    int64_t timestampMs{0};
};

struct DeviceCommand {
    std::string commandId;
    std::string action;
    std::string payload;
    int64_t timestampMs{0};
};

    // Command Queue for Remote Agent Operations
    void queueCommand(const core::DeviceId& deviceId, const DeviceCommand& cmd);
    void queueBroadcastCommand(const DeviceCommand& cmd);
    void queueCommand(const core::DeviceId& deviceId, std::string action, std::string payload = "{}") {
        DeviceCommand cmd;
        cmd.commandId = core::Uuid::generateV4();
        cmd.action = std::move(action);
        cmd.payload = std::move(payload);
        cmd.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        queueCommand(deviceId, cmd);
    }
    void queueBroadcastCommand(std::string action, std::string payload = "{}") {
        DeviceCommand cmd;
        cmd.commandId = core::Uuid::generateV4();
        cmd.action = std::move(action);
        cmd.payload = std::move(payload);
        cmd.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        queueBroadcastCommand(cmd);
    }
    [[nodiscard]] std::vector<DeviceCommand> popPendingCommands(const core::DeviceId& deviceId);

    // Real-time High-Definition Screen Frame Cache
    [[nodiscard]] core::Result<void> updateScreenFrame(const core::DeviceId& deviceId, std::vector<uint8_t> frameData, int width = 1280, int height = 720);
    [[nodiscard]] ScreenFrameBuffer getLatestScreenFrame(const core::DeviceId& deviceId) const;

    void reloadFromDatabase();

    struct BroadcastItem {
        uint64_t seq{0};
        int64_t timestampMs{0};
        DeviceCommand cmd;
    };

    DeviceRegistryService();
    ~DeviceRegistryService();
    mutable std::mutex m_mutex;
    std::map<core::DeviceId, core::DeviceInfo> m_devices;
    std::map<std::string, core::DeviceId> m_macIndex;          // Normalized MAC -> Canonical deviceId
    std::map<core::DeviceId, ScreenFrameBuffer> m_screenFrames; // Canonical deviceId -> Frame
    std::map<std::string, core::DeviceId> m_frameAliasMap;     // Alias (IP, hostname, etc.) -> Canonical deviceId
    std::map<std::string, int64_t> m_frameAliasTimestamp;      // Alias -> Last seen epoch ms (TTL tracking)
    std::map<core::DeviceId, std::vector<DeviceCommand>> m_pendingCommands;
    std::vector<BroadcastItem> m_broadcastHistory;
    uint64_t m_nextBroadcastSeq{1};
    std::map<core::DeviceId, uint64_t> m_deviceLastBroadcastSeq;
    std::map<core::DeviceId, int64_t> m_lastHeartbeatPersistedMs;

    std::thread m_sweepThread;
    std::atomic<bool> m_sweepRunning{false};
    std::condition_variable m_sweepCv;
    std::mutex m_sweepCvMutex;
};

} // namespace kms::server::services
