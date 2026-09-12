#pragma once

#include "core/common/Types.hpp"
#include "core/devices/DeviceInfo.hpp"
#include "core/policies/PolicyModel.hpp"
#include <string>
#include <vector>

namespace kms::core::protocol {

enum class MessageType {
    // Handshake & Device Identity
    DiscoveryRequest,
    DiscoveryResponse,
    RegisterDeviceRequest,
    RegisterDeviceResponse,
    AuthenticateDeviceRequest,
    AuthenticateDeviceResponse,
    
    // Heartbeat & Telemetry
    HeartbeatPing,
    HeartbeatPong,
    DeviceTelemetry,

    // Monitoring Streams
    StartScreenStream,
    StopScreenStream,
    ConfigureStreamQuality, // Grid vs Focus mode
    ScreenFrameData,

    // Remote Interaction
    RemoteInputEvent,
    LockScreenCommand,
    UnlockScreenCommand,
    SendMessageCommand,

    // Lab Sessions & Policy
    SessionStartedNotification,
    SessionEndedNotification,
    ApplyPolicyCommand,
    RestoreNormalModeCommand,

    // Error / ACK
    Acknowledge,
    ErrorMessage
};

[[nodiscard]] constexpr std::string_view messageTypeToString(MessageType type) noexcept {
    switch (type) {
        case MessageType::DiscoveryRequest: return "DISCOVERY_REQ";
        case MessageType::DiscoveryResponse: return "DISCOVERY_RESP";
        case MessageType::RegisterDeviceRequest: return "REGISTER_DEVICE_REQ";
        case MessageType::RegisterDeviceResponse: return "REGISTER_DEVICE_RESP";
        case MessageType::AuthenticateDeviceRequest: return "AUTH_DEVICE_REQ";
        case MessageType::AuthenticateDeviceResponse: return "AUTH_DEVICE_RESP";
        case MessageType::HeartbeatPing: return "HEARTBEAT_PING";
        case MessageType::HeartbeatPong: return "HEARTBEAT_PONG";
        case MessageType::DeviceTelemetry: return "DEVICE_TELEMETRY";
        case MessageType::StartScreenStream: return "START_SCREEN_STREAM";
        case MessageType::StopScreenStream: return "STOP_SCREEN_STREAM";
        case MessageType::ConfigureStreamQuality: return "CONFIG_STREAM_QUALITY";
        case MessageType::ScreenFrameData: return "SCREEN_FRAME_DATA";
        case MessageType::RemoteInputEvent: return "REMOTE_INPUT_EVENT";
        case MessageType::LockScreenCommand: return "LOCK_SCREEN_CMD";
        case MessageType::UnlockScreenCommand: return "UNLOCK_SCREEN_CMD";
        case MessageType::SendMessageCommand: return "SEND_MESSAGE_CMD";
        case MessageType::SessionStartedNotification: return "SESSION_STARTED";
        case MessageType::SessionEndedNotification: return "SESSION_ENDED";
        case MessageType::ApplyPolicyCommand: return "APPLY_POLICY_CMD";
        case MessageType::RestoreNormalModeCommand: return "RESTORE_NORMAL_MODE_CMD";
        case MessageType::Acknowledge: return "ACK";
        case MessageType::ErrorMessage: return "ERROR";
        default: return "UNKNOWN";
    }
}

} // namespace kms::core::protocol
