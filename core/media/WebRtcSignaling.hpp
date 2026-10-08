#pragma once

#include "core/common/Types.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <chrono>

namespace kms::core::media {

enum class StreamTransportType {
    WebRtc_H264,
    WebRtc_VP8,
    WebRtc_VP9,
    Qoi_Fallback
};

[[nodiscard]] constexpr std::string_view transportTypeToString(StreamTransportType t) noexcept {
    switch (t) {
        case StreamTransportType::WebRtc_H264: return "WEBRTC_H264";
        case StreamTransportType::WebRtc_VP8: return "WEBRTC_VP8";
        case StreamTransportType::WebRtc_VP9: return "WEBRTC_VP9";
        case StreamTransportType::Qoi_Fallback: return "QOI_FALLBACK";
        default: return "UNKNOWN";
    }
}

enum class StreamState {
    Inactive,
    Initiating,
    Offering,
    Answered,
    Connecting,
    Live,
    Paused,
    Error
};

[[nodiscard]] constexpr std::string_view streamStateToString(StreamState s) noexcept {
    switch (s) {
        case StreamState::Inactive: return "INACTIVE";
        case StreamState::Initiating: return "INITIATING";
        case StreamState::Offering: return "OFFERING";
        case StreamState::Answered: return "ANSWERED";
        case StreamState::Connecting: return "CONNECTING";
        case StreamState::Live: return "LIVE";
        case StreamState::Paused: return "PAUSED";
        case StreamState::Error: return "ERROR";
        default: return "UNKNOWN";
    }
}

struct SdpSessionDescription {
    std::string type; // "offer" or "answer"
    std::string sdp;
    std::string senderId;
    std::string targetDeviceId;
    int64_t timestampMs{0};
};

struct IceCandidate {
    std::string candidate;
    std::string sdpMid;
    int sdpMLineIndex{0};
    std::string usernameFragment;
    std::string senderId;
    std::string targetDeviceId;
    int64_t timestampMs{0};
};

struct StreamSessionMetrics {
    DeviceId deviceId;
    SessionId sessionId;
    ClassId classId;
    UserId studentId;
    UserId facultyId;
    StreamTransportType transportType{StreamTransportType::WebRtc_H264};
    StreamState state{StreamState::Inactive};
    int currentFps{15};
    int resolutionWidth{1280};
    int resolutionHeight{720};
    int bitrateKbps{1500};
    int latencyMs{45};
    int64_t lastFrameTimestampMs{0};
    std::string errorMessage;
};

} // namespace kms::core::media
