#pragma once

#include "Types.hpp"
#include <string>
#include <chrono>
#include <iomanip>
#include <sstream>

namespace kms::core {

class DateTime {
public:
    [[nodiscard]] static std::string toIso8601(Timestamp tp) {
        auto timeT = std::chrono::system_clock::to_time_t(tp);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch()) % 1000;
        
        std::tm tmBuffer{};
#if defined(_WIN32)
        gmtime_s(&tmBuffer, &timeT);
#else
        gmtime_r(&timeT, &tmBuffer);
#endif

        std::stringstream ss;
        ss << std::put_time(&tmBuffer, "%Y-%m-%dT%H:%M:%S")
           << "." << std::setfill('0') << std::setw(3) << ms.count() << "Z";
        return ss.str();
    }

    [[nodiscard]] static std::string nowIso8601() {
        return toIso8601(std::chrono::system_clock::now());
    }
};

} // namespace kms::core
