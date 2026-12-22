#pragma once

#include "core/common/Types.hpp"
#include "core/common/Result.hpp"
#include "core/media/WebRtcSignaling.hpp"
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <mutex>
#include <optional>
#include <set>

namespace kms::server::services {

class StreamSignalingService {
public:
    static StreamSignalingService& instance();

    // Stream Session Management & Authorization
    [[nodiscard]] core::Result<void> authorizeStreamAccess(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole,
        bool allowDisabled = false
    );

    [[nodiscard]] core::Result<void> startStream(
        const core::DeviceId& deviceId,
        core::media::StreamTransportType transportType,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] core::Result<void> stopStream(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] core::Result<void> updateStreamMetrics(
        const core::DeviceId& deviceId,
        int fps,
        int width,
        int height,
        int bitrateKbps,
        int latencyMs,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] std::optional<core::media::StreamSessionMetrics> getStreamMetrics(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    // WebRTC SDP Offer / Answer Exchange
    [[nodiscard]] core::Result<void> postOffer(
        const core::DeviceId& deviceId,
        const core::media::SdpSessionDescription& offer,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] std::optional<core::media::SdpSessionDescription> getOffer(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] core::Result<void> postAnswer(
        const core::DeviceId& deviceId,
        const core::media::SdpSessionDescription& answer,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] std::optional<core::media::SdpSessionDescription> getAnswer(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    // ICE Candidate Exchange
    [[nodiscard]] core::Result<void> addIceCandidate(
        const core::DeviceId& deviceId,
        const core::media::IceCandidate& candidate,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    [[nodiscard]] std::vector<core::media::IceCandidate> getAndClearIceCandidates(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
    );

    // Cleanup
    void clearDeviceSession(const core::DeviceId& deviceId);

    // ---- Focus mode (QOI-based single-student live view) ----
    // Start focus for a device. Returns the focus session id.
    // Enforces: one focus per faculty, global cap, authorization.
    [[nodiscard]] core::Result<std::string> startFocus(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole,
        int width,
        int height,
        int fps);

    // Stop focus for a device.
    [[nodiscard]] core::Result<void> stopFocus(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole);

    // Query focus state for a device (console polling).
    struct FocusState {
        bool active{false};
        std::string focusSessionId;
        std::string facultyId;
        int width{0};
        int height{0};
        int fps{0};
        int64_t startedAtMs{0};
        int64_t lastPolledMs{0};
        int64_t maxDurationMs{0};
    };
    [[nodiscard]] std::optional<FocusState> getFocusState(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole);

    // Internal (server-to-agent heartbeat) query: is a device currently in
    // focus mode? No user auth needed because this is only used by the
    // authenticated heartbeat handler.
    [[nodiscard]] std::optional<FocusState> getFocusStateForDevice(const core::DeviceId& deviceId) const;

    // Record that the console polled for focus frames (used for idle-stop).
    [[nodiscard]] core::Result<void> recordFocusPoll(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole);

    // Stop all focus streams for a faculty (logout / session end).
    void stopFocusForFaculty(const std::string& facultyId);

    // Stop all focus streams (server shutdown / session end).
    void stopAllFocus();

    // Reap expired focus streams: stops any focus whose max duration elapsed
    // or whose console has not polled within the idle stop window. Returns the
    // list of device ids that were stopped. Call with no lock held.
    std::vector<core::DeviceId> reapExpiredFocus();

private:
    StreamSignalingService() = default;

    // Ingest caps: signaling stores text blobs per device, so bound them.
    // (HTTP layer caps total body size; these stop slow memory growth.)
    static constexpr size_t kMaxSdpBytes = 65536;
    static constexpr size_t kMaxSdpTypeChars = 32;
    static constexpr size_t kMaxIceCandidateBytes = 4096;
    static constexpr size_t kMaxIceFieldChars = 256;
    static constexpr int64_t kStreamIdleTtlMs = 10 * 60 * 1000;
    static constexpr size_t kMaxStreamEntries = 1024;

    struct DeviceStreamState {
        core::media::StreamSessionMetrics metrics;
        std::optional<core::media::SdpSessionDescription> currentOffer;
        std::optional<core::media::SdpSessionDescription> currentAnswer;
        std::deque<core::media::IceCandidate> iceCandidates;
        int64_t lastActivityMs{0};
    };

    mutable std::mutex m_mutex;
    std::map<core::DeviceId, DeviceStreamState> m_streams;

    // Focus mode tracking: deviceId -> focus state, facultyId -> set of deviceIds
    struct FocusStreamInfo {
        std::string focusSessionId;
        std::string facultyId;
        int width{0};
        int height{0};
        int fps{0};
        int64_t startedAtMs{0};
        int64_t lastPolledMs{0};
        int64_t maxDurationMs{0};
    };
    std::map<core::DeviceId, FocusStreamInfo> m_focusStreams;      // device -> focus
    std::map<std::string, std::set<core::DeviceId>> m_facultyFocus; // faculty -> devices

    // Evict idle entries and enforce the entry cap. Call with m_mutex held.
    void pruneStaleSessionsLocked(int64_t nowMs);

    // Reap expired focus streams. Call with m_mutex held.
    std::vector<core::DeviceId> reapExpiredFocusLocked(int64_t nowMs, int64_t idleStopMs);
};

} // namespace kms::server::services
