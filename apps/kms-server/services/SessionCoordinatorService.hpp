#pragma once

#include "core/sessions/ClassRecord.hpp"
#include "core/sessions/SessionState.hpp"
#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include <map>
#include <mutex>
#include <vector>
#include <optional>
#include <string>

namespace kms::server::services {

struct AssignStudentResult {
    enum class Status {
        Ok,
        IdempotentOk,
        AlreadyAssignedConflict,
        ClassNotFound,
        StudentNotFound,
        InvalidRole,
        Forbidden,
        DatabaseError
    };
    Status status{Status::Ok};
    std::string message;
    std::string studentId;
    std::string studentEmail;
    std::string currentClassId;
    std::string currentClassName;
};

struct RosterPreviewItem {
    std::string identifier;
    std::string studentId;
    std::string studentName;
    std::string studentEmail;
    std::string registrationNumber;
    std::string status; // "VALID", "ALREADY_ASSIGNED", "NOT_FOUND", "INVALID_ROLE", "DUPLICATE", "INACTIVE"
    std::string currentClassId;
    std::string currentClassName;
};

struct RosterPreviewResult {
    size_t totalRows{0};
    size_t validCount{0};
    size_t alreadyAssignedCount{0};
    size_t notFoundCount{0};
    size_t invalidRoleCount{0};
    size_t duplicateCount{0};
    size_t inactiveCount{0};
    std::vector<RosterPreviewItem> items;
};

struct RosterImportResult {
    size_t totalRows{0};
    size_t importedCount{0};
    size_t skippedCount{0};
    size_t failedCount{0};
    std::vector<std::string> errorMessages;
};

struct EligibleStudentItem {
    std::string userId;
    std::string registrationNumber;
    std::string fullName;
    std::string email;
    bool isAssignedToThisClass{false};
    bool isAssignedElsewhere{false};
    std::string currentClassId;
    std::string currentClassName;
};

struct RaisedHand {
    std::string userId;
    int64_t raisedAtMs{0};
};

class SessionCoordinatorService {
public:
    static SessionCoordinatorService& instance();

    // Authoritative Classes & Sections Management
    [[nodiscard]] core::Result<void> createClass(const ClassRecord& classRec, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> updateClass(const ClassRecord& classRec, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> deleteClass(const core::ClassId& classId, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> assignFacultyToClass(const core::ClassId& classId, const std::string& facultyIdentifier, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> removeFacultyFromClass(const core::ClassId& classId, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);

    // Single-Student Assignment & Removal with Invariant Enforcement
    [[nodiscard]] AssignStudentResult assignStudentToClass(const core::ClassId& classId, const std::string& studentIdentifier, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> removeStudentFromClass(const core::ClassId& classId, const std::string& studentIdentifier, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] core::Result<void> transferStudentClass(const std::string& studentIdentifier, const core::ClassId& targetClassId, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);

    // Bulk Roster Operations & Eligibility
    [[nodiscard]] RosterPreviewResult previewRosterImport(const core::ClassId& classId, const std::string& csvContentOrList, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] RosterImportResult commitRosterImport(const core::ClassId& classId, const std::vector<std::string>& validIdentifiers, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);
    [[nodiscard]] std::vector<EligibleStudentItem> getEligibleStudents(const core::ClassId& classId, const std::string& requestingUserId = "", core::UserRole requestingRole = core::UserRole::Admin);

    [[nodiscard]] std::vector<ClassRecord> getAllClasses(bool includeDeleted = false) const;
    [[nodiscard]] std::vector<ClassRecord> getClassesForFaculty(const std::string& facultyEmailOrId, bool includeDeleted = false) const;
    [[nodiscard]] std::optional<ClassRecord> getClassById(const core::ClassId& classId, bool includeDeleted = false) const;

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

    // Student hand-raise state (ephemeral, in-memory; cleared only by explicit
    // lower. Readers must filter stale entries by user existence themselves
    // to avoid a SessionCoordinator -> AuthService lock cycle on every write).
    void setHandRaised(const core::UserId& userId, bool raised);
    [[nodiscard]] std::vector<RaisedHand> getRaisedHands() const;

    void reloadFromDatabase();

private:
    SessionCoordinatorService();
    void seedInitialClasses();

    mutable std::mutex m_mutex;
    std::map<core::ClassId, ClassRecord> m_classes;
    std::map<core::SessionId, core::MonitoringSession> m_sessions;
    std::map<core::UserId, int64_t> m_raisedHands;
};

} // namespace kms::server::services
