#pragma once

#include "core/sessions/ClassRecord.hpp"
#include "core/sessions/SessionState.hpp"
#include "core/common/Result.hpp"
#include "database/src/DatabaseManager.hpp"
#include <vector>
#include <optional>

namespace kms::db::repositories {

class ClassRepository {
public:
    virtual ~ClassRepository() = default;

    [[nodiscard]] virtual core::Result<void> save(const core::ClassRecord& classRec) = 0;
    [[nodiscard]] virtual std::optional<core::ClassRecord> findById(const core::ClassId& classId) = 0;
    [[nodiscard]] virtual std::vector<core::ClassRecord> findAll() = 0;
    [[nodiscard]] virtual std::vector<core::ClassRecord> findByFaculty(const std::string& facultyEmailOrId) = 0;
    [[nodiscard]] virtual core::Result<void> deleteClass(const core::ClassId& classId) = 0;
};

class DatabaseClassRepository : public ClassRepository {
public:
    core::Result<void> save(const core::ClassRecord& classRec) override {
        return DatabaseManager::instance().saveClass(classRec);
    }

    std::optional<core::ClassRecord> findById(const core::ClassId& classId) override {
        return DatabaseManager::instance().getClassById(classId);
    }

    std::vector<core::ClassRecord> findAll() override {
        return DatabaseManager::instance().getAllClasses();
    }

    std::vector<core::ClassRecord> findByFaculty(const std::string& facultyEmailOrId) override {
        return DatabaseManager::instance().getClassesForFaculty(facultyEmailOrId);
    }

    core::Result<void> deleteClass(const core::ClassId& classId) override {
        return DatabaseManager::instance().deleteClass(classId);
    }
};

class SessionRepository {
public:
    virtual ~SessionRepository() = default;

    [[nodiscard]] virtual std::optional<core::MonitoringSession> findById(const core::SessionId& sessionId) = 0;
    [[nodiscard]] virtual std::vector<core::MonitoringSession> findAll() = 0;
    [[nodiscard]] virtual std::vector<core::MonitoringSession> findActive() = 0;
};

} // namespace kms::db::repositories
