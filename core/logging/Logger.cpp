#include "Logger.hpp"
#include <iostream>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <filesystem>

namespace kms::core {

namespace fs = std::filesystem;

Logger& Logger::instance() {
    static Logger s_instance;
    return s_instance;
}

Logger::~Logger() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_logFileStream.is_open()) {
        m_logFileStream.flush();
        m_logFileStream.close();
    }
}

void Logger::setLogLevel(LogLevel level) noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_minLevel = level;
}

void Logger::setLogFile(const std::string& logFilePath) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_logFileStream.is_open()) {
        m_logFileStream.flush();
        m_logFileStream.close();
    }
    m_logFilePath = logFilePath;
    try {
        fs::path p(m_logFilePath);
        if (p.has_parent_path()) {
            fs::create_directories(p.parent_path());
        }
        m_logFileStream.open(m_logFilePath, std::ios::app | std::ios::out);
        if (!m_logFileStream.is_open()) {
            std::cerr << "[Logger] Failed to open log file: " << m_logFilePath << std::endl;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Logger] Failed to set log file '" << m_logFilePath << "': " << e.what() << std::endl;
    } catch (...) {
        std::cerr << "[Logger] Failed to set log file '" << m_logFilePath << "' (unknown error)" << std::endl;
    }
}

void Logger::log(LogLevel level, std::string_view message, std::string_view file, int line) {
    if (static_cast<int>(level) < static_cast<int>(m_minLevel)) {
        return;
    }

    auto now = std::chrono::system_clock::now();
    auto nowTimeT = std::chrono::system_clock::to_time_t(now);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;

    std::tm tmBuffer{};
#if defined(_WIN32)
    localtime_s(&tmBuffer, &nowTimeT);
#else
    localtime_r(&nowTimeT, &tmBuffer);
#endif

    std::ostringstream ss;
    ss << "[" << std::put_time(&tmBuffer, "%Y-%m-%d %H:%M:%S")
       << "." << std::setfill('0') << std::setw(3) << ms.count() << "] "
       << "[" << logLevelToString(level) << "] "
       << message;

    if (!file.empty() && level >= LogLevel::Warning) {
        ss << " (" << file << ":" << line << ")";
    }
    ss << "\n";

    std::string formatted = ss.str();

    std::lock_guard<std::mutex> lock(m_mutex);
    std::ostream& out = (level >= LogLevel::Error) ? std::cerr : std::cout;
    out << formatted;
    if (level >= LogLevel::Error) out.flush();

    if (m_logFileStream.is_open()) {
        m_logFileStream << formatted;
        if (level >= LogLevel::Error) {
            m_logFileStream.flush();
        }
    }
}

void Logger::trace(std::string_view message) { log(LogLevel::Trace, message); }
void Logger::debug(std::string_view message) { log(LogLevel::Debug, message); }
void Logger::info(std::string_view message)  { log(LogLevel::Info, message); }
void Logger::warn(std::string_view message)  { log(LogLevel::Warning, message); }
void Logger::error(std::string_view message) { log(LogLevel::Error, message); }
void Logger::critical(std::string_view message) { log(LogLevel::Critical, message); }

} // namespace kms::core
