#pragma once

#include "core/common/Types.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace kms::core::commands {

enum class CommandType {
    StartMonitoring,
    StopMonitoring,
    ConfigureQuality,
    LockDevice,
    UnlockDevice,
    BlankScreen,
    RestoreScreen,
    SendMessage,
    RemoteMouse,
    RemoteKeyboard,
    ApplyPolicy,
    RestoreNormalMode,
    RequestSystemInfo,
    TerminateProcess,
    Unknown
};

[[nodiscard]] constexpr std::string_view commandTypeToString(CommandType type) noexcept {
    switch (type) {
        case CommandType::StartMonitoring: return "START_MONITORING";
        case CommandType::StopMonitoring: return "STOP_MONITORING";
        case CommandType::ConfigureQuality: return "CONFIGURE_QUALITY";
        case CommandType::LockDevice: return "LOCK_DEVICE";
        case CommandType::UnlockDevice: return "UNLOCK_DEVICE";
        case CommandType::BlankScreen: return "BLANK_SCREEN";
        case CommandType::RestoreScreen: return "RESTORE_SCREEN";
        case CommandType::SendMessage: return "SEND_MESSAGE";
        case CommandType::RemoteMouse: return "REMOTE_MOUSE";
        case CommandType::RemoteKeyboard: return "REMOTE_KEYBOARD";
        case CommandType::ApplyPolicy: return "APPLY_POLICY";
        case CommandType::RestoreNormalMode: return "RESTORE_NORMAL_MODE";
        case CommandType::RequestSystemInfo: return "REQUEST_SYSTEM_INFO";
        case CommandType::TerminateProcess: return "TERMINATE_PROCESS";
        default: return "UNKNOWN";
    }
}

[[nodiscard]] inline CommandType stringToCommandType(std::string_view str) noexcept {
    if (str == "START_MONITORING") return CommandType::StartMonitoring;
    if (str == "STOP_MONITORING") return CommandType::StopMonitoring;
    if (str == "CONFIGURE_QUALITY") return CommandType::ConfigureQuality;
    if (str == "LOCK_DEVICE") return CommandType::LockDevice;
    if (str == "UNLOCK_DEVICE") return CommandType::UnlockDevice;
    if (str == "BLANK_SCREEN") return CommandType::BlankScreen;
    if (str == "RESTORE_SCREEN") return CommandType::RestoreScreen;
    if (str == "SEND_MESSAGE") return CommandType::SendMessage;
    if (str == "REMOTE_MOUSE") return CommandType::RemoteMouse;
    if (str == "REMOTE_KEYBOARD") return CommandType::RemoteKeyboard;
    if (str == "APPLY_POLICY") return CommandType::ApplyPolicy;
    if (str == "RESTORE_NORMAL_MODE") return CommandType::RestoreNormalMode;
    if (str == "REQUEST_SYSTEM_INFO") return CommandType::RequestSystemInfo;
    if (str == "TERMINATE_PROCESS") return CommandType::TerminateProcess;
    return CommandType::Unknown;
}

enum class CommandResultStatus {
    Success,
    Failed,
    Unsupported,
    PermissionDenied,
    Timeout
};

[[nodiscard]] constexpr std::string_view commandResultStatusToString(CommandResultStatus s) noexcept {
    switch (s) {
        case CommandResultStatus::Success: return "SUCCESS";
        case CommandResultStatus::Failed: return "FAILED";
        case CommandResultStatus::Unsupported: return "UNSUPPORTED";
        case CommandResultStatus::PermissionDenied: return "PERMISSION_DENIED";
        case CommandResultStatus::Timeout: return "TIMEOUT";
        default: return "UNKNOWN";
    }
}

struct DeviceCommand {
    std::string commandId;
    DeviceId targetDeviceId;
    UserId requestingUserId;
    SessionId sessionId;
    CommandType type{CommandType::Unknown};
    json::Value payload;
    Timestamp timestamp;
    std::string correlationId;

    [[nodiscard]] json::Value toJson() const {
        json::Value obj(json::Object{});
        obj["commandId"] = commandId;
        obj["targetDeviceId"] = targetDeviceId;
        obj["requestingUserId"] = requestingUserId;
        obj["sessionId"] = sessionId;
        obj["type"] = std::string(commandTypeToString(type));
        obj["payload"] = payload;
        obj["correlationId"] = correlationId;
        return obj;
    }
};

struct CommandExecutionResult {
    std::string commandId;
    DeviceId deviceId;
    CommandResultStatus status{CommandResultStatus::Success};
    std::string message;
    Timestamp executionTime;

    [[nodiscard]] json::Value toJson() const {
        json::Value obj(json::Object{});
        obj["commandId"] = commandId;
        obj["deviceId"] = deviceId;
        obj["status"] = std::string(commandResultStatusToString(status));
        obj["message"] = message;
        return obj;
    }
};

} // namespace kms::core::commands
