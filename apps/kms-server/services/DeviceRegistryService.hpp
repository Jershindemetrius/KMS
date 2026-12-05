#pragma once

#include "core/devices/DeviceInfo.hpp"
#include "core/authentication/UserRecord.hpp"
#include "core/common/Result.hpp"
#include "core/common/Uuid.hpp"
#include "core/common/Constants.hpp"
#include <map>
#include <set>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <deque>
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

    [[nodiscard]] bool isAdministrativelyDisabled(const core::DeviceId& deviceId) const;
    void markAdministrativelyDisabled(const core::DeviceId& deviceId);
    void unmarkAdministrativelyDisabled(const core::DeviceId& deviceId);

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

    // Phase 9: traceable command outcomes. Queueing records QUEUED; agents
    // report back via POST /devices/:id/command-results (accepted/delivered/
    // executed/rejected/timeout/failed). Console polls per-command status.
    struct CommandOutcome {
        std::string commandId;
        std::string action;
        std::string targetDeviceId;
        std::string status;  // QUEUED|ACCEPTED|DELIVERED|EXECUTED|REJECTED|TIMEOUT|FAILED
        std::string detail;
        std::string actorId;
        int64_t updatedMs{0};
    };
    // Queue helpers returning the generated commandId for correlation.
    std::string queueCommandTracked(const core::DeviceId& deviceId, const std::string& action,
                                    const std::string& payload, const std::string& actorId);
    std::string queueBroadcastTracked(const std::string& action, const std::string& payload,
                                      const std::string& actorId);
    void reportCommandResult(const std::string& commandId, const std::string& status,
                             const std::string& detail);
    [[nodiscard]] std::optional<CommandOutcome> getCommandOutcome(const std::string& commandId) const;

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
    mutable std::map<std::string, int64_t> m_frameAliasTimestamp;      // Alias -> Last seen epoch ms (TTL tracking)
    std::map<core::DeviceId, std::set<std::string>> m_deviceIdToAliases;  // BUG-003: deviceId -> set of aliases (for efficient eviction)
    std::map<core::DeviceId, std::vector<DeviceCommand>> m_pendingCommands;
    std::map<std::string, CommandOutcome> m_commandOutcomes; // commandId -> latest outcome (cap 2000)
    std::map<core::DeviceId, std::deque<std::string>> m_deviceCommandIds;  // BUG-012: deviceId -> deque of commandIds (max 100 per device)
    std::vector<BroadcastItem> m_broadcastHistory;
    uint64_t m_nextBroadcastSeq{1};
    std::map<core::DeviceId, uint64_t> m_deviceLastBroadcastSeq;
    std::map<core::DeviceId, int64_t> m_lastHeartbeatPersistedMs;
    std::set<core::DeviceId> m_adminDisabledDevices;

    std::thread m_sweepThread;
    std::atomic<bool> m_sweepRunning{false};
    std::condition_variable m_sweepCv;
    std::mutex m_sweepCvMutex;

private:
    // BUG-011: Helper to enforce alias cap
    void enforceAliasCap();
};

} // namespace kms::server::services
