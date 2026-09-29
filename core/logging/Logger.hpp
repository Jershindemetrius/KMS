#pragma once

#include "ILogger.hpp"
#include <mutex>
#include <memory>
#include <fstream>

namespace kms::core {

class Logger : public ILogger {
public:
    static Logger& instance();

    void log(LogLevel level, std::string_view message, std::string_view file = "", int line = 0) override;
    void trace(std::string_view message) override;
    void debug(std::string_view message) override;
    void info(std::string_view message) override;
    void warn(std::string_view message) override;
    void error(std::string_view message) override;
    void critical(std::string_view message) override;

    void setLogLevel(LogLevel level) noexcept;
    void setLogFile(const std::string& logFilePath);

private:
    Logger() = default;
    ~Logger() override;

    LogLevel m_minLevel{LogLevel::Debug};
    std::string m_logFilePath;
    std::ofstream m_logFileStream;
    std::mutex m_mutex;
};

// Convenience logging macros
#define KMS_LOG_TRACE(msg) ::kms::core::Logger::instance().log(::kms::core::LogLevel::Trace, (msg), __FILE__, __LINE__)
#define KMS_LOG_DEBUG(msg) ::kms::core::Logger::instance().log(::kms::core::LogLevel::Debug, (msg), __FILE__, __LINE__)
#define KMS_LOG_INFO(msg)  ::kms::core::Logger::instance().log(::kms::core::LogLevel::Info, (msg), __FILE__, __LINE__)
#define KMS_LOG_WARN(msg)  ::kms::core::Logger::instance().log(::kms::core::LogLevel::Warning, (msg), __FILE__, __LINE__)
#define KMS_LOG_ERROR(msg) ::kms::core::Logger::instance().log(::kms::core::LogLevel::Error, (msg), __FILE__, __LINE__)
#define KMS_LOG_CRIT(msg)  ::kms::core::Logger::instance().log(::kms::core::LogLevel::Critical, (msg), __FILE__, __LINE__)

} // namespace kms::core
