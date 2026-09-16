#include "SessionCoordinatorService.hpp"
#include "PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include <algorithm>

namespace kms::server::services {

SessionCoordinatorService& SessionCoordinatorService::instance() {
    static SessionCoordinatorService s_instance;
    return s_instance;
}

SessionCoordinatorService::SessionCoordinatorService() {
    seedInitialClasses();
}

void SessionCoordinatorService::reloadFromDatabase() {
    std::lock_guard<std::mutex> lock(m_mutex);
    (void)db::DatabaseManager::instance().initialize();
    auto classes = db::DatabaseManager::instance().getAllClasses();
    m_classes.clear();
    for (const auto& c : classes) {
        m_classes[c.classId] = c;
    }
}

void SessionCoordinatorService::seedInitialClasses() {
    m_classes.clear();
    (void)db::DatabaseManager::instance().initialize();
    auto dbClasses = db::DatabaseManager::instance().getAllClasses();
    for (const auto& c : dbClasses) {
        m_classes[c.classId] = c;
    }
    KMS_LOG_INFO("Loaded " + std::to_string(m_classes.size()) + " academic classes from persistent database");
}

core::Result<void> SessionCoordinatorService::createClass(const ClassRecord& classRec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    ClassRecord rec = classRec;
    if (rec.classId.empty()) {
        rec.classId = core::Uuid::generateV4();
    }
    m_classes[rec.classId] = rec;

    // Persist to Database on disk
    auto dbRes = db::DatabaseManager::instance().saveClass(rec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist class to database: " + dbRes.error());
    } else {
        PeerSyncService::instance().notifyDatabaseChanged();
    }

    KMS_LOG_INFO("Created academic class: " + rec.courseCode + " - " + rec.courseName + " (" + rec.section + ") and stored in database");
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::updateClass(const ClassRecord& classRec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classRec.classId);
    if (it == m_classes.end()) {
        return core::Result<void>::err("Class not found: " + classRec.classId);
    }
    it->second = classRec;

    auto dbRes = db::DatabaseManager::instance().saveClass(classRec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist updated class to database: " + dbRes.error());
    } else {
        PeerSyncService::instance().notifyDatabaseChanged();
    }

    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::deleteClass(const core::ClassId& classId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_classes.erase(classId);

    auto dbRes = db::DatabaseManager::instance().deleteClass(classId);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to delete class from database: " + dbRes.error());
    } else {
        PeerSyncService::instance().notifyDatabaseChanged();
    }

    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::assignFacultyToClass(const core::ClassId& classId, const std::string& facultyId, const std::string& facultyEmail, const std::string& facultyName) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it == m_classes.end()) {
        return core::Result<void>::err("Class not found: " + classId);
    }
    it->second.assignedFacultyId = facultyId;
    it->second.assignedFacultyEmail = facultyEmail;
    it->second.assignedFacultyName = facultyName;

    (void)db::DatabaseManager::instance().saveClass(it->second);
    PeerSyncService::instance().notifyDatabaseChanged();
    KMS_LOG_INFO("Assigned faculty " + facultyEmail + " to class " + it->second.courseCode);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::assignStudentToClass(const core::ClassId& classId, const std::string& studentIdOrEmail) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it == m_classes.end()) {
        return core::Result<void>::err("Class not found: " + classId);
    }
    if (std::find(it->second.enrolledStudentIds.begin(), it->second.enrolledStudentIds.end(), studentIdOrEmail) == it->second.enrolledStudentIds.end()) {
        it->second.enrolledStudentIds.push_back(studentIdOrEmail);
        (void)db::DatabaseManager::instance().saveClass(it->second);
        PeerSyncService::instance().notifyDatabaseChanged();
    }
    KMS_LOG_INFO("Assigned student " + studentIdOrEmail + " to class " + it->second.courseCode);
    return core::Result<void>::ok();
}

std::vector<ClassRecord> SessionCoordinatorService::getAllClasses() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<ClassRecord> list;
    for (const auto& [_, c] : m_classes) {
        list.push_back(c);
    }
    return list;
}

std::vector<ClassRecord> SessionCoordinatorService::getClassesForFaculty(const std::string& facultyEmailOrId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<ClassRecord> list;
    for (const auto& [_, c] : m_classes) {
        if (c.assignedFacultyId == facultyEmailOrId ||
            core::iequals(c.assignedFacultyEmail, facultyEmailOrId)) {
            list.push_back(c);
        }
    }
    return list;
}

std::optional<ClassRecord> SessionCoordinatorService::getClassById(const core::ClassId& classId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it != m_classes.end()) {
        return it->second;
    }
    return std::nullopt;
}

core::Result<core::SessionId> SessionCoordinatorService::startSession(
    const core::ClassId& classId,
    const core::UserId& facultyId,
    const std::string& sessionTitle,
    const core::LabSessionPolicy& policy
) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it == m_classes.end()) {
        return core::Result<core::SessionId>::err("Class not found: " + classId);
    }

    core::MonitoringSession sess;
    sess.sessionId = core::Uuid::generateV4();
    sess.classId = classId;
    sess.facultyId = facultyId;
    sess.sessionTitle = sessionTitle.empty() ? (it->second.courseCode + " — " + it->second.section + " Lab Session") : sessionTitle;
    sess.status = core::SessionStatus::Active;
    sess.policy = policy;
    sess.startTime = std::chrono::system_clock::now();

    for (const auto& stId : it->second.enrolledStudentIds) {
        core::SessionParticipant p;
        p.studentId = stId;
        p.deviceId = "unassigned-provisional";
        p.isConnected = false;
        p.joinedAt = sess.startTime;
        sess.participants.push_back(p);
    }

    m_sessions[sess.sessionId] = sess;
    KMS_LOG_INFO("Lab Monitoring Session started: " + sess.sessionTitle + " (" + sess.sessionId + ")");
    return core::Result<core::SessionId>::ok(sess.sessionId);
}

core::Result<void> SessionCoordinatorService::endSession(const core::SessionId& sessionId, const core::UserId& requestingUserId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return core::Result<void>::err("Session not found: " + sessionId);
    }

    it->second.status = core::SessionStatus::Completed;
    it->second.endTime = std::chrono::system_clock::now();
    KMS_LOG_INFO("Lab Monitoring Session ended: " + it->second.sessionTitle + " by " + requestingUserId);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::updateSessionPolicy(const core::SessionId& sessionId, const core::LabSessionPolicy& policy, const core::UserId& requestingUserId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return core::Result<void>::err("Session not found: " + sessionId);
    }

    it->second.policy = policy;
    KMS_LOG_INFO("Session policy updated for session " + sessionId + " by " + requestingUserId);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::configureActiveSessionTiming(const core::ClassId& classId, const std::string& section, const std::string& timing, const std::string& room) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_classes.find(classId);
    if (it == m_classes.end()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    if (!section.empty()) it->second.section = section;
    if (!timing.empty()) it->second.scheduleTiming = timing;
    if (!room.empty()) it->second.labRoom = room;

    (void)db::DatabaseManager::instance().saveClass(it->second);
    KMS_LOG_INFO("Updated class " + it->second.courseCode + " section to " + it->second.section + ", timing: " + it->second.scheduleTiming);
    return core::Result<void>::ok();
}

std::optional<core::MonitoringSession> SessionCoordinatorService::getSession(const core::SessionId& sessionId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it != m_sessions.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<core::MonitoringSession> SessionCoordinatorService::getActiveSessionForFaculty(const core::UserId& facultyId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, s] : m_sessions) {
        if (s.facultyId == facultyId && s.status == core::SessionStatus::Active) {
            return s;
        }
    }
    return std::nullopt;
}

std::optional<core::MonitoringSession> SessionCoordinatorService::getActiveSessionForStudent(const core::UserId& studentId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [_, s] : m_sessions) {
        if (s.status == core::SessionStatus::Active) {
            for (const auto& p : s.participants) {
                if (p.studentId == studentId) {
                    return s;
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<core::MonitoringSession> SessionCoordinatorService::getAllSessions() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::MonitoringSession> list;
    for (const auto& [_, s] : m_sessions) {
        list.push_back(s);
    }
    return list;
}

std::vector<core::MonitoringSession> SessionCoordinatorService::getActiveSessions() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::MonitoringSession> list;
    for (const auto& [_, s] : m_sessions) {
        if (s.status == core::SessionStatus::Active) {
            list.push_back(s);
        }
    }
    return list;
}

} // namespace kms::server::services
