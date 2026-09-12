#pragma once

#include "core/common/Types.hpp"
#include <string>
#include <string_view>

namespace kms::core {

enum class LogLevel {
    Trace,
    Debug,
    Info,
    Warning,
    Error,
    Critical
};

[[nodiscard]] constexpr std::string_view logLevelToString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO";
        case LogLevel::Warning: return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Critical: return "FATAL";
        default: return "LOG";
    }
}

class ILogger {
public:
    virtual ~ILogger() = default;

    virtual void log(LogLevel level, std::string_view message, std::string_view file = "", int line = 0) = 0;
    virtual void trace(std::string_view message) = 0;
    virtual void debug(std::string_view message) = 0;
    virtual void info(std::string_view message) = 0;
    virtual void warn(std::string_view message) = 0;
    virtual void error(std::string_view message) = 0;
    virtual void critical(std::string_view message) = 0;
};

struct AuditEvent {
    std::string eventId;
    Timestamp timestamp;
    std::string actorId;
    UserRole actorRole{UserRole::Unknown};
    DeviceId targetDeviceId;
    std::string action; // e.g. "USER_LOGIN", "DEVICE_REGISTER", "LOCK_SCREEN", "APPLY_POLICY"
    std::string outcome; // "SUCCESS", "FAILURE", "DENIED"
    std::string detailsJson;
    std::string ipAddress;
};

} // namespace kms::core
