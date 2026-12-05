#include "AuditService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include <algorithm>

namespace kms::server::services {

AuditService& AuditService::instance() {
    static AuditService s_instance;
    return s_instance;
}

AuditService::AuditService() {
    reloadFromDatabase();
}

void AuditService::reloadFromDatabase() {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto initRes = db::DatabaseManager::instance().initialize();
    if (!initRes.isOk()) {
        KMS_LOG_WARN("AuditService failed to initialize DatabaseManager: " + initRes.error());
        return;
    }
    m_events = db::DatabaseManager::instance().getRecentAuditEvents(5000);
    KMS_LOG_INFO("Loaded " + std::to_string(m_events.size()) + " audit events from persistent database");
}

void AuditService::recordEvent(
    const std::string& actorId,
    core::UserRole role,
    const std::string& action,
    const std::string& outcome,
    const std::string& detailsJson,
    const core::DeviceId& targetDeviceId,
    const std::string& ipAddress
) {
    std::lock_guard<std::mutex> lock(m_mutex);

    core::AuditEvent evt;
    evt.eventId = core::Uuid::generateV4();
    evt.timestamp = std::chrono::system_clock::now();
    evt.actorId = actorId;
    evt.actorRole = role;
    evt.action = action;
    evt.outcome = outcome;
    evt.detailsJson = detailsJson;
    evt.targetDeviceId = targetDeviceId;
    evt.ipAddress = ipAddress;

    m_events.push_back(evt);
    if (m_events.size() > 5000) {
        m_events.erase(m_events.begin(), m_events.begin() + (m_events.size() - 5000));
    }
    db::DatabaseManager::instance().saveAuditEvent(evt);

    KMS_LOG_INFO("[AUDIT] " + action + " by " + actorId + " (" + std::string(core::roleToString(role)) + ") -> " + outcome);
}

std::vector<core::AuditEvent> AuditService::getRecentEvents(size_t limit) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::AuditEvent> list;
    size_t count = std::min(limit, m_events.size());
    for (size_t i = 0; i < count; ++i) {
        list.push_back(m_events[m_events.size() - 1 - i]);
    }
    return list;
}

std::vector<core::AuditEvent> AuditService::searchEvents(const std::string& query) const {
    auto dbResults = db::DatabaseManager::instance().searchAuditEvents(query);
    if (!dbResults.empty()) return dbResults;

    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::AuditEvent> results;
    for (const auto& evt : m_events) {
        if (evt.action.find(query) != std::string::npos ||
            evt.actorId.find(query) != std::string::npos ||
            evt.targetDeviceId.find(query) != std::string::npos) {
            results.push_back(evt);
        }
    }
    return results;
}

} // namespace kms::server::services
