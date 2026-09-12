#pragma once

#include "core/logging/ILogger.hpp"
#include "database/src/DatabaseManager.hpp"
#include <vector>
#include <string>

namespace kms::db::repositories {

class AuditRepository {
public:
    virtual ~AuditRepository() = default;

    virtual void saveEvent(const core::AuditEvent& event) = 0;
    [[nodiscard]] virtual std::vector<core::AuditEvent> findRecent(size_t limit) = 0;
    [[nodiscard]] virtual std::vector<core::AuditEvent> search(const std::string& query) = 0;
};

class DatabaseAuditRepository : public AuditRepository {
public:
    void saveEvent(const core::AuditEvent& event) override {
        DatabaseManager::instance().saveAuditEvent(event);
    }

    std::vector<core::AuditEvent> findRecent(size_t limit) override {
        return DatabaseManager::instance().getRecentAuditEvents(limit);
    }

    std::vector<core::AuditEvent> search(const std::string& query) override {
        return DatabaseManager::instance().searchAuditEvents(query);
    }
};

using InMemoryAuditRepository = DatabaseAuditRepository;

} // namespace kms::db::repositories
