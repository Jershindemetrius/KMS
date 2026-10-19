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

namespace kms::server::services {

class StreamSignalingService {
public:
    static StreamSignalingService& instance();

    // Stream Session Management & Authorization
    [[nodiscard]] core::Result<void> authorizeStreamAccess(
        const core::DeviceId& deviceId,
        const std::string& requestingUserId,
        core::UserRole requestingRole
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

    // Evict idle entries and enforce the entry cap. Call with m_mutex held.
    void pruneStaleSessionsLocked(int64_t nowMs);
};

} // namespace kms::server::services
