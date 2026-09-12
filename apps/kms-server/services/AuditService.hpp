#pragma once

#include "core/logging/ILogger.hpp"
#include <vector>
#include <mutex>
#include <string>

namespace kms::server::services {

class AuditService {
public:
    static AuditService& instance();

    void recordEvent(
        const std::string& actorId,
        core::UserRole role,
        const std::string& action,
        const std::string& outcome,
        const std::string& detailsJson = "{}",
        const core::DeviceId& targetDeviceId = "",
        const std::string& ipAddress = "127.0.0.1"
    );

    [[nodiscard]] std::vector<core::AuditEvent> getRecentEvents(size_t limit = 100) const;
    [[nodiscard]] std::vector<core::AuditEvent> searchEvents(const std::string& query) const;

    void reloadFromDatabase();

private:
    AuditService();
    mutable std::mutex m_mutex;
    std::vector<core::AuditEvent> m_events;
};

} // namespace kms::server::services
