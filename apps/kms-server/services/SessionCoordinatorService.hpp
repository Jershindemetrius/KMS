#pragma once

#include "core/sessions/ClassRecord.hpp"
#include "core/sessions/SessionState.hpp"
#include "core/common/Result.hpp"
#include <map>
#include <mutex>
#include <vector>
#include <optional>
#include <string>

namespace kms::server::services {

class SessionCoordinatorService {
public:
    static SessionCoordinatorService& instance();

    // Classes & Sections Management
    [[nodiscard]] core::Result<void> createClass(const ClassRecord& classRec);
    [[nodiscard]] core::Result<void> updateClass(const ClassRecord& classRec);
    [[nodiscard]] core::Result<void> deleteClass(const core::ClassId& classId);
    [[nodiscard]] core::Result<void> assignFacultyToClass(const core::ClassId& classId, const std::string& facultyId, const std::string& facultyEmail, const std::string& facultyName);
    [[nodiscard]] core::Result<void> assignStudentToClass(const core::ClassId& classId, const std::string& studentIdOrEmail);
    [[nodiscard]] std::vector<ClassRecord> getAllClasses() const;
    [[nodiscard]] std::vector<ClassRecord> getClassesForFaculty(const std::string& facultyEmailOrId) const;
    [[nodiscard]] std::optional<ClassRecord> getClassById(const core::ClassId& classId) const;

    // Monitoring Sessions (Section & Timing)
    [[nodiscard]] core::Result<core::SessionId> startSession(
        const core::ClassId& classId,
        const core::UserId& facultyId,
        const std::string& sessionTitle,
        const core::LabSessionPolicy& policy
    );
    [[nodiscard]] core::Result<void> endSession(const core::SessionId& sessionId, const core::UserId& requestingUserId);
    [[nodiscard]] core::Result<void> updateSessionPolicy(const core::SessionId& sessionId, const core::LabSessionPolicy& policy, const core::UserId& requestingUserId);
    [[nodiscard]] core::Result<void> configureActiveSessionTiming(const core::ClassId& classId, const std::string& section, const std::string& timing, const std::string& room);

    [[nodiscard]] std::optional<core::MonitoringSession> getSession(const core::SessionId& sessionId) const;
    [[nodiscard]] std::optional<core::MonitoringSession> getActiveSessionForFaculty(const core::UserId& facultyId) const;
    [[nodiscard]] std::optional<core::MonitoringSession> getActiveSessionForStudent(const core::UserId& studentId) const;
    [[nodiscard]] std::vector<core::MonitoringSession> getAllSessions() const;
    [[nodiscard]] std::vector<core::MonitoringSession> getActiveSessions() const;

    void reloadFromDatabase();

private:
    SessionCoordinatorService();
    void seedInitialClasses();

    mutable std::mutex m_mutex;
    std::map<core::ClassId, ClassRecord> m_classes;
    std::map<core::SessionId, core::MonitoringSession> m_sessions;
};

} // namespace kms::server::services
