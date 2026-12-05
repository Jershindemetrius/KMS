#include "SessionCoordinatorService.hpp"
#include <iostream>
#include "AuthService.hpp"
#include "AuditService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/Uuid.hpp"
#include "core/logging/Logger.hpp"
#include <algorithm>
#include <sstream>
#include <unordered_set>

namespace kms::server::services {

static std::string trimString(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        start++;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        end--;
    }
    return std::string(s.substr(start, end - start));
}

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
    auto classes = db::DatabaseManager::instance().getAllClasses(false);
    m_classes.clear();
    for (const auto& c : classes) {
        m_classes[c.classId] = c;
    }
    auto sessions = db::DatabaseManager::instance().getAllSessions();
    m_sessions.clear();
    for (const auto& s : sessions) {
        m_sessions[s.sessionId] = s;
    }
}

void SessionCoordinatorService::seedInitialClasses() {
    m_classes.clear();
    m_sessions.clear();
    (void)db::DatabaseManager::instance().initialize();
    auto dbClasses = db::DatabaseManager::instance().getAllClasses(false);
    for (const auto& c : dbClasses) {
        m_classes[c.classId] = c;
    }
    auto dbSessions = db::DatabaseManager::instance().getAllSessions();
    for (const auto& s : dbSessions) {
        m_sessions[s.sessionId] = s;
    }
    KMS_LOG_INFO("Loaded " + std::to_string(m_classes.size()) + " academic classes and " + std::to_string(m_sessions.size()) + " monitoring sessions from persistent database");
}

core::Result<void> SessionCoordinatorService::createClass(const ClassRecord& classRec, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (requestingRole != core::UserRole::Admin && requestingRole != core::UserRole::Faculty) {
        return core::Result<void>::err("Forbidden: Admin or Faculty role required to create class");
    }

    ClassRecord rec = classRec;
    if (rec.classId.empty()) {
        rec.classId = core::Uuid::generateV4();
    }

    auto existing = db::DatabaseManager::instance().getClassById(rec.classId, true);
    if (existing.has_value() && !existing->deleted) {
        return core::Result<void>::err("Class already exists with ID: " + rec.classId);
    }

    if (existing.has_value() && existing->deleted) {
        // Deliberate recreate of a deleted class. Class IDs are deterministic
        // (CLS-<COURSE>-<SECTION>), so recreating the "same class" reuses the
        // tombstone ID by design. Move past the tombstone revision — otherwise
        // the resurrection guard rejects the save — and drop stale roster and
        // faculty references; enrollments were unassigned at delete time and
        // faculty is resolved fresh below for either requesting faculty.
        rec.revision = existing->revision + 1;
        rec.enrolledStudentIds.clear();
        rec.assignedFacultyId.clear();
        rec.assignedFacultyEmail.clear();
        rec.assignedFacultyName.clear();
    }

    // Role-based faculty resolution
    if (requestingRole == core::UserRole::Faculty) {
        auto facOpt = db::DatabaseManager::instance().getUserById(requestingUserId);
        if (facOpt && facOpt->role == core::UserRole::Faculty) {
            rec.assignedFacultyId = facOpt->userId;
            rec.assignedFacultyEmail = facOpt->email;
            rec.assignedFacultyName = facOpt->fullName;
        } else {
            return core::Result<void>::err("Faculty account could not be resolved from session");
        }
    } else if (requestingRole == core::UserRole::Admin) {
        if (!rec.assignedFacultyId.empty() || !rec.assignedFacultyEmail.empty()) {
            std::string facLookup = !rec.assignedFacultyId.empty() ? rec.assignedFacultyId : rec.assignedFacultyEmail;
            auto facOpt = db::DatabaseManager::instance().getUserById(facLookup);
            if (!facOpt) facOpt = db::DatabaseManager::instance().getUserByEmail(facLookup);
            if (!facOpt) facOpt = db::DatabaseManager::instance().getUserByUsername(facLookup);

            if (facOpt) {
                if (facOpt->role != core::UserRole::Faculty) {
                    return core::Result<void>::err("Assigned user is not a Faculty member");
                }
                rec.assignedFacultyId = facOpt->userId;
                rec.assignedFacultyEmail = facOpt->email;
                rec.assignedFacultyName = facOpt->fullName;
            }
        }
    }

    rec.deleted = false;
    rec.updatedAtMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());

    auto dbRes = db::DatabaseManager::instance().saveClass(rec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist class to database: " + dbRes.error());
        return dbRes;
    }

    m_classes[rec.classId] = rec;
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "CLASS_CREATED", "SUCCESS", rec.courseCode + " - " + rec.courseName, rec.classId);
    KMS_LOG_INFO("Created academic class: " + rec.courseCode + " - " + rec.courseName + " (" + rec.section + ") in database");
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::updateClass(const ClassRecord& classRec, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto existing = db::DatabaseManager::instance().getClassById(classRec.classId);
    if (!existing.has_value()) {
        return core::Result<void>::err("Class not found: " + classRec.classId);
    }

    if (requestingRole == core::UserRole::Faculty) {
        if (existing->assignedFacultyId != requestingUserId && !core::iequals(existing->assignedFacultyEmail, requestingUserId)) {
            return core::Result<void>::err("Forbidden: Faculty can only update classes assigned to them");
        }
    } else if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin or Faculty role required");
    }

    ClassRecord rec = classRec;
    if (requestingRole == core::UserRole::Faculty) {
        rec.assignedFacultyId = existing->assignedFacultyId;
        rec.assignedFacultyEmail = existing->assignedFacultyEmail;
        rec.assignedFacultyName = existing->assignedFacultyName;
    }

    auto dbRes = db::DatabaseManager::instance().saveClass(rec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist updated class to database: " + dbRes.error());
        return dbRes;
    }

    m_classes[rec.classId] = rec;
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "CLASS_UPDATED", "SUCCESS", rec.courseCode + " - " + rec.courseName, rec.classId);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::deleteClass(const core::ClassId& classId, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin privileges required to delete class");
    }

    auto existing = db::DatabaseManager::instance().getClassById(classId);
    if (!existing.has_value()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    // Safely complete any active monitoring sessions associated with this class
    for (auto& [sId, sess] : m_sessions) {
        if (sess.classId == classId && sess.status == core::SessionStatus::Active) {
            sess.status = core::SessionStatus::Completed;
            sess.endTime = std::chrono::system_clock::now();
            (void)db::DatabaseManager::instance().saveSession(sess);
            KMS_LOG_INFO("Automatically completed active session " + sId + " upon class deletion: " + classId);
        }
    }

    auto dbRes = db::DatabaseManager::instance().deleteClass(classId);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to delete class from database: " + dbRes.error());
        return dbRes;
    }

    m_classes.erase(classId);

    // Unassign EVERY user pointing at this class — enrolled students, students
    // assigned through other paths (roster only covers one of them), and the
    // assigned faculty — so no record references the deleted class and the
    // class can later be recreated cleanly by the same or another faculty.
    // Best-effort per user, mirroring the faculty cleanup in assignFacultyToClass.
    for (const auto& u : db::DatabaseManager::instance().getAllUsers()) {
        if (!u.deleted && u.assignedClassId == classId) {
            core::UserRecord su = u;
            su.assignedClassId.clear();
            su.assignedClassName.clear();
            (void)db::DatabaseManager::instance().saveUser(su);
            (void)AuthService::instance().updateUser(su);
        }
    }

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "CLASS_DELETED", "SUCCESS", "Class deleted and students unassigned", classId);
    KMS_LOG_INFO("Deleted class " + classId + " and cleared enrolled student assignments");
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::assignFacultyToClass(const core::ClassId& classId, const std::string& facultyIdentifier, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin privileges required to assign faculty");
    }

    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    auto facOpt = db::DatabaseManager::instance().getUserById(facultyIdentifier);
    if (!facOpt) facOpt = db::DatabaseManager::instance().getUserByEmail(facultyIdentifier);
    if (!facOpt) facOpt = db::DatabaseManager::instance().getUserByUsername(facultyIdentifier);
    if (!facOpt) facOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(facultyIdentifier);

    if (!facOpt.has_value()) {
        return core::Result<void>::err("Faculty user not found in database: " + facultyIdentifier);
    }

    if (facOpt->role != core::UserRole::Faculty) {
        return core::Result<void>::err("User " + facultyIdentifier + " is not a Faculty account");
    }

    if (!facOpt->isActive) {
        return core::Result<void>::err("Faculty account is inactive: " + facultyIdentifier);
    }

    ClassRecord updatedRec = classOpt.value();
    std::string prevFacId = updatedRec.assignedFacultyId;
    updatedRec.assignedFacultyId = facOpt->userId;
    updatedRec.assignedFacultyEmail = facOpt->email;
    updatedRec.assignedFacultyName = facOpt->fullName;

    auto dbRes = db::DatabaseManager::instance().saveClass(updatedRec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist faculty assignment to database: " + dbRes.error());
        return dbRes;
    }

    // If a different faculty was previously assigned to this class, clear their assigned class
    if (!prevFacId.empty() && prevFacId != facOpt->userId) {
        auto prevFacUser = db::DatabaseManager::instance().getUserById(prevFacId);
        if (prevFacUser && prevFacUser->assignedClassId == classId) {
            core::UserRecord prevUser = prevFacUser.value();
            prevUser.assignedClassId.clear();
            prevUser.assignedClassName.clear();
            (void)db::DatabaseManager::instance().saveUser(prevUser);
            (void)AuthService::instance().updateUser(prevUser);
        }
    }

    // Update the newly assigned Faculty UserRecord with assignedClassId & assignedClassName
    core::UserRecord updatedFaculty = facOpt.value();
    updatedFaculty.assignedClassId = classId;
    updatedFaculty.assignedClassName = updatedRec.courseCode + " (" + updatedRec.section + ")";
    (void)db::DatabaseManager::instance().saveUser(updatedFaculty);
    (void)AuthService::instance().updateUser(updatedFaculty);

    m_classes[classId] = updatedRec;
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "FACULTY_ASSIGNED_TO_CLASS", "SUCCESS", facOpt->email, classId);
    KMS_LOG_INFO("Assigned faculty " + facOpt->email + " (" + facOpt->fullName + ") to class " + updatedRec.courseCode);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::removeFacultyFromClass(const core::ClassId& classId, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin privileges required to remove faculty");
    }

    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    ClassRecord updatedRec = classOpt.value();
    std::string prevFac = updatedRec.assignedFacultyEmail;
    std::string prevFacId = updatedRec.assignedFacultyId;
    updatedRec.assignedFacultyId.clear();
    updatedRec.assignedFacultyEmail.clear();
    updatedRec.assignedFacultyName.clear();

    auto dbRes = db::DatabaseManager::instance().saveClass(updatedRec);
    if (!dbRes.isOk()) {
        return dbRes;
    }

    if (!prevFacId.empty()) {
        auto prevFacUser = db::DatabaseManager::instance().getUserById(prevFacId);
        if (prevFacUser && prevFacUser->assignedClassId == classId) {
            core::UserRecord prevUser = prevFacUser.value();
            prevUser.assignedClassId.clear();
            prevUser.assignedClassName.clear();
            (void)db::DatabaseManager::instance().saveUser(prevUser);
            (void)AuthService::instance().updateUser(prevUser);
        }
    }

    m_classes[classId] = updatedRec;
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "FACULTY_REMOVED_FROM_CLASS", "SUCCESS", prevFac, classId);
    KMS_LOG_INFO("Removed faculty from class " + updatedRec.courseCode);
    return core::Result<void>::ok();
}

AssignStudentResult SessionCoordinatorService::assignStudentToClass(const core::ClassId& classId, const std::string& studentIdentifier, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);

    // Step 1: Verify target class exists
    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return { AssignStudentResult::Status::ClassNotFound, "Class not found: " + classId, "", "", "", "" };
    }

    const auto& targetClass = classOpt.value();

    // Step 2: Check authorization
    if (requestingRole == core::UserRole::Faculty) {
        if (targetClass.assignedFacultyId != requestingUserId && !core::iequals(targetClass.assignedFacultyEmail, requestingUserId)) {
            return { AssignStudentResult::Status::Forbidden, "Forbidden: Faculty can only assign students to their own classes", "", "", "", "" };
        }
    } else if (requestingRole != core::UserRole::Admin) {
        return { AssignStudentResult::Status::Forbidden, "Forbidden: Admin or Faculty role required", "", "", "", "" };
    }

    // Step 3: Resolve student
    auto studentOpt = db::DatabaseManager::instance().getUserById(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByUsername(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByEmail(studentIdentifier);

    // Step 4: Verify student exists
    if (!studentOpt.has_value() || studentOpt->deleted) {
        return { AssignStudentResult::Status::StudentNotFound, "Student not found in directory: " + studentIdentifier, "", "", "", "" };
    }

    // Step 5: Verify student role
    if (studentOpt->role != core::UserRole::Student) {
        return { AssignStudentResult::Status::InvalidRole, "User is not a student account: " + studentIdentifier, studentOpt->userId, studentOpt->email, "", "" };
    }

    // Step 6: Check current assignment (One-Student-One-Class Rule)
    if (studentOpt->assignedClassId == classId) {
        // Ensure student identifier is in enrolledStudentIds
        ClassRecord updatedClass = targetClass;
        bool inRoster = (std::find(updatedClass.enrolledStudentIds.begin(), updatedClass.enrolledStudentIds.end(), studentOpt->userId) != updatedClass.enrolledStudentIds.end());
        if (!inRoster) {
            updatedClass.enrolledStudentIds.push_back(studentOpt->userId);
            (void)db::DatabaseManager::instance().saveClass(updatedClass);
            m_classes[classId] = updatedClass;
        }
        return {
            AssignStudentResult::Status::IdempotentOk,
            "Student is already enrolled in this class",
            studentOpt->userId,
            studentOpt->email,
            classId,
            targetClass.courseCode + " (" + targetClass.section + ")"
        };
    }

    if (!studentOpt->assignedClassId.empty() && studentOpt->assignedClassId != classId) {
        std::string currentClassName = studentOpt->assignedClassName;
        if (currentClassName.empty()) {
            auto curClass = db::DatabaseManager::instance().getClassById(studentOpt->assignedClassId);
            if (curClass) currentClassName = curClass->courseCode + " (" + curClass->section + ")";
        }
        return {
            AssignStudentResult::Status::AlreadyAssignedConflict,
            "Student is already assigned to another class.",
            studentOpt->userId,
            studentOpt->email,
            studentOpt->assignedClassId,
            currentClassName
        };
    }

    // Step 7: Add to target class roster
    ClassRecord updatedClass = targetClass;
    bool addedToRoster = false;
    if (std::find(updatedClass.enrolledStudentIds.begin(), updatedClass.enrolledStudentIds.end(), studentOpt->userId) == updatedClass.enrolledStudentIds.end()) {
        updatedClass.enrolledStudentIds.push_back(studentOpt->userId);
        addedToRoster = true;
    }

    // Step 8: Update student record
    core::UserRecord updatedStudent = studentOpt.value();
    updatedStudent.assignedClassId = classId;
    updatedStudent.assignedClassName = targetClass.courseCode + " (" + targetClass.section + ")";

    // Step 9: Persist roster and assignment. The two writes are not a single
    // transaction, so roll back the roster addition if the user save fails —
    // otherwise the class lists a student whose record points elsewhere.
    auto classSaveRes = db::DatabaseManager::instance().saveClass(updatedClass);
    if (!classSaveRes.isOk()) {
        return { AssignStudentResult::Status::DatabaseError, "Failed to update class roster: " + classSaveRes.error(), studentOpt->userId, studentOpt->email, "", "" };
    }
    auto studentSaveRes = db::DatabaseManager::instance().saveUser(updatedStudent);
    if (!studentSaveRes.isOk()) {
        if (addedToRoster) {
            auto itRb = std::find(updatedClass.enrolledStudentIds.begin(), updatedClass.enrolledStudentIds.end(), studentOpt->userId);
            if (itRb != updatedClass.enrolledStudentIds.end()) {
                updatedClass.enrolledStudentIds.erase(itRb);
                (void)db::DatabaseManager::instance().saveClass(updatedClass);
            }
        }
        return { AssignStudentResult::Status::DatabaseError, "Failed to update student assignment: " + studentSaveRes.error(), studentOpt->userId, studentOpt->email, "", "" };
    }
    (void)AuthService::instance().updateUser(updatedStudent);

    m_classes[classId] = updatedClass;

    // Step 10: Audit
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "STUDENT_ASSIGNED_TO_CLASS", "SUCCESS", updatedStudent.email, classId);
    KMS_LOG_INFO("Assigned student " + updatedStudent.email + " to class " + targetClass.courseCode + " (" + targetClass.section + ")");

    return {
        AssignStudentResult::Status::Ok,
        "Student assigned successfully",
        updatedStudent.userId,
        updatedStudent.email,
        classId,
        updatedStudent.assignedClassName
    };
}

core::Result<void> SessionCoordinatorService::removeStudentFromClass(const core::ClassId& classId, const std::string& studentIdentifier, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);

    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    const auto& targetClass = classOpt.value();
    if (requestingRole == core::UserRole::Faculty) {
        if (targetClass.assignedFacultyId != requestingUserId && !core::iequals(targetClass.assignedFacultyEmail, requestingUserId)) {
            return core::Result<void>::err("Forbidden: Faculty can only remove students from their own classes");
        }
    } else if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin or Faculty role required");
    }

    auto studentOpt = db::DatabaseManager::instance().getUserById(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByUsername(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByEmail(studentIdentifier);

    ClassRecord updatedClass = targetClass;
    std::string sId = studentOpt ? studentOpt->userId : studentIdentifier;
    std::string sEmail = studentOpt ? studentOpt->email : studentIdentifier;
    std::string sReg = studentOpt ? studentOpt->registrationNumber : studentIdentifier;

    auto it = std::remove_if(updatedClass.enrolledStudentIds.begin(), updatedClass.enrolledStudentIds.end(), [&](const std::string& id) {
        return id == sId || id == sEmail || id == sReg || id == studentIdentifier;
    });
    updatedClass.enrolledStudentIds.erase(it, updatedClass.enrolledStudentIds.end());

    if (studentOpt && studentOpt->assignedClassId == classId) {
        core::UserRecord updatedStudent = studentOpt.value();
        updatedStudent.assignedClassId.clear();
        updatedStudent.assignedClassName.clear();
        (void)db::DatabaseManager::instance().saveUser(updatedStudent);
        (void)AuthService::instance().updateUser(updatedStudent);
    }

    auto dbRes = db::DatabaseManager::instance().saveClass(updatedClass);
    if (!dbRes.isOk()) {
        // Roll back the user-side clear so roster and record stay consistent.
        // Retry of the removal remains safe afterwards.
        if (studentOpt && studentOpt->assignedClassId == classId) {
            core::UserRecord restoreStudent = studentOpt.value();
            (void)db::DatabaseManager::instance().saveUser(restoreStudent);
            (void)AuthService::instance().updateUser(restoreStudent);
        }
        return dbRes;
    }

    m_classes[classId] = updatedClass;
    AuditService::instance().recordEvent(requestingUserId, requestingRole, "STUDENT_REMOVED_FROM_CLASS", "SUCCESS", sEmail, classId);
    KMS_LOG_INFO("Removed student " + sEmail + " from class " + targetClass.courseCode);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::transferStudentClass(const std::string& studentIdentifier, const core::ClassId& targetClassId, const std::string& requestingUserId, core::UserRole requestingRole) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (requestingRole != core::UserRole::Admin) {
        return core::Result<void>::err("Forbidden: Admin privileges required to transfer student between classes");
    }

    auto targetClassOpt = db::DatabaseManager::instance().getClassById(targetClassId);
    if (!targetClassOpt.has_value()) {
        return core::Result<void>::err("Target class not found: " + targetClassId);
    }

    auto studentOpt = db::DatabaseManager::instance().getUserById(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByUsername(studentIdentifier);
    if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByEmail(studentIdentifier);

    if (!studentOpt.has_value() || studentOpt->deleted) {
        return core::Result<void>::err("Student not found: " + studentIdentifier);
    }
    if (studentOpt->role != core::UserRole::Student) {
        return core::Result<void>::err("User is not a student");
    }

    if (studentOpt->assignedClassId == targetClassId) {
        return core::Result<void>::ok();
    }

    // Unassign from old class if exists
    if (!studentOpt->assignedClassId.empty()) {
        auto oldClassOpt = db::DatabaseManager::instance().getClassById(studentOpt->assignedClassId);
        if (oldClassOpt) {
            ClassRecord oldClass = oldClassOpt.value();
            auto it = std::remove_if(oldClass.enrolledStudentIds.begin(), oldClass.enrolledStudentIds.end(), [&](const std::string& id) {
                return id == studentOpt->userId || id == studentOpt->email || id == studentOpt->registrationNumber;
            });
            oldClass.enrolledStudentIds.erase(it, oldClass.enrolledStudentIds.end());
            (void)db::DatabaseManager::instance().saveClass(oldClass);
            m_classes[oldClass.classId] = oldClass;
        }
    }

    // Add to target class
    ClassRecord targetClass = targetClassOpt.value();
    bool addedToTarget = false;
    if (std::find(targetClass.enrolledStudentIds.begin(), targetClass.enrolledStudentIds.end(), studentOpt->userId) == targetClass.enrolledStudentIds.end()) {
        targetClass.enrolledStudentIds.push_back(studentOpt->userId);
        addedToTarget = true;
    }
    auto targetSaveRes = db::DatabaseManager::instance().saveClass(targetClass);
    if (!targetSaveRes.isOk()) {
        return core::Result<void>::err("Failed to update target class roster: " + targetSaveRes.error());
    }
    m_classes[targetClassId] = targetClass;

    // Update student
    core::UserRecord updatedStudent = studentOpt.value();
    updatedStudent.assignedClassId = targetClassId;
    updatedStudent.assignedClassName = targetClass.courseCode + " (" + targetClass.section + ")";
    auto stuSaveRes = db::DatabaseManager::instance().saveUser(updatedStudent);
    if (!stuSaveRes.isOk()) {
        // Roll back the target roster addition so a retry starts clean.
        if (addedToTarget) {
            auto itRb = std::find(targetClass.enrolledStudentIds.begin(), targetClass.enrolledStudentIds.end(), studentOpt->userId);
            if (itRb != targetClass.enrolledStudentIds.end()) {
                targetClass.enrolledStudentIds.erase(itRb);
                (void)db::DatabaseManager::instance().saveClass(targetClass);
                m_classes[targetClassId] = targetClass;
            }
        }
        return core::Result<void>::err("Failed to update student assignment: " + stuSaveRes.error());
    }
    (void)AuthService::instance().updateUser(updatedStudent);

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "STUDENT_CLASS_TRANSFERRED", "SUCCESS", updatedStudent.email + " -> " + targetClass.courseCode, targetClassId);
    KMS_LOG_INFO("Transferred student " + updatedStudent.email + " to class " + targetClass.courseCode);
    return core::Result<void>::ok();
}

static std::vector<std::string> parseRosterCsvLine(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool inQuotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            if (inQuotes && i + 1 < line.size() && line[i + 1] == '"') {
                field += '"';
                ++i;
            } else {
                inQuotes = !inQuotes;
            }
        } else if (c == ',' && !inQuotes) {
            fields.push_back(trimString(field));
            field.clear();
        } else if (c != '\r') {
            field += c;
        }
    }
    fields.push_back(trimString(field));
    return fields;
}

static bool isRosterHeader(const std::string& token) {
    return core::iequals(token, "registrationNumber") || core::iequals(token, "regNo") ||
           core::iequals(token, "registerNumber") || core::iequals(token, "Register No") ||
           core::iequals(token, "Register Number") || core::iequals(token, "username") ||
           core::iequals(token, "Karunya Mail") || core::iequals(token, "email") ||
           core::iequals(token, "studentId") || core::iequals(token, "Roll No") ||
           core::iequals(token, "student_id") || core::iequals(token, "reg_no") ||
           core::iequals(token, "studentName") || core::iequals(token, "name");
}

RosterPreviewResult SessionCoordinatorService::previewRosterImport(const core::ClassId& classId, const std::string& csvContentOrList, const std::string& requestingUserId, core::UserRole requestingRole) {
    RosterPreviewResult res;
    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return res;
    }

    if (requestingRole == core::UserRole::Faculty) {
        if (classOpt->assignedFacultyId != requestingUserId && !core::iequals(classOpt->assignedFacultyEmail, requestingUserId)) {
            return res;
        }
    } else if (requestingRole != core::UserRole::Admin) {
        return res;
    }

    std::istringstream stream(csvContentOrList);
    std::string line;
    std::unordered_set<std::string> seenInBatch;

    while (std::getline(stream, line)) {
        std::string trimmed = trimString(line);
        if (trimmed.empty()) continue;

        auto fields = parseRosterCsvLine(trimmed);
        if (fields.empty()) continue;

        // Check if line or primary column is a CSV header
        if (isRosterHeader(trimmed) || (!fields.empty() && isRosterHeader(fields[0]))) {
            continue;
        }

        std::string identifier = fields[0];
        if (identifier.empty()) continue;

        res.totalRows++;
        std::string lowerId = identifier;
        std::transform(lowerId.begin(), lowerId.end(), lowerId.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        if (!seenInBatch.insert(lowerId).second) {
            res.duplicateCount++;
            res.items.push_back({ identifier, "", "", "", "", "DUPLICATE", "", "" });
            continue;
        }

        auto studentOpt = db::DatabaseManager::instance().getUserById(identifier);
        if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(identifier);
        if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByUsername(identifier);
        if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByEmail(identifier);

        if (!studentOpt.has_value() || studentOpt->deleted) {
            res.notFoundCount++;
            res.items.push_back({ identifier, "", "", "", "", "NOT_FOUND", "", "" });
            continue;
        }

        if (!studentOpt->isActive) {
            res.inactiveCount++;
            res.items.push_back({ identifier, studentOpt->userId, studentOpt->fullName, studentOpt->email, studentOpt->registrationNumber, "INACTIVE", studentOpt->assignedClassId, studentOpt->assignedClassName });
            continue;
        }

        if (studentOpt->role != core::UserRole::Student) {
            res.invalidRoleCount++;
            res.items.push_back({ identifier, studentOpt->userId, studentOpt->fullName, studentOpt->email, studentOpt->registrationNumber, "INVALID_ROLE", "", "" });
            continue;
        }

        if (!studentOpt->assignedClassId.empty() && studentOpt->assignedClassId != classId) {
            res.alreadyAssignedCount++;
            res.items.push_back({ identifier, studentOpt->userId, studentOpt->fullName, studentOpt->email, studentOpt->registrationNumber, "ALREADY_ASSIGNED", studentOpt->assignedClassId, studentOpt->assignedClassName });
            continue;
        }

        // Valid for assignment
        res.validCount++;
        res.items.push_back({ identifier, studentOpt->userId, studentOpt->fullName, studentOpt->email, studentOpt->registrationNumber, "VALID", studentOpt->assignedClassId, studentOpt->assignedClassName });
    }

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "BULK_ROSTER_PREVIEWED", "SUCCESS", "Total: " + std::to_string(res.totalRows) + ", Valid: " + std::to_string(res.validCount), classId);
    return res;
}

RosterImportResult SessionCoordinatorService::commitRosterImport(const core::ClassId& classId, const std::vector<std::string>& validIdentifiers, const std::string& requestingUserId, core::UserRole requestingRole) {
    RosterImportResult res;
    res.totalRows = validIdentifiers.size();

    for (const auto& id : validIdentifiers) {
        auto assignRes = assignStudentToClass(classId, id, requestingUserId, requestingRole);
        if (assignRes.status == AssignStudentResult::Status::Ok || assignRes.status == AssignStudentResult::Status::IdempotentOk) {
            res.importedCount++;
        } else if (assignRes.status == AssignStudentResult::Status::AlreadyAssignedConflict) {
            res.skippedCount++;
            res.errorMessages.push_back("Student '" + id + "' is already assigned to another class (" + assignRes.currentClassName + ")");
        } else {
            res.failedCount++;
            res.errorMessages.push_back("Failed to assign student '" + id + "': " + assignRes.message);
        }
    }

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "BULK_ROSTER_IMPORTED", "SUCCESS", "Imported: " + std::to_string(res.importedCount) + ", Skipped: " + std::to_string(res.skippedCount), classId);
    return res;
}

std::vector<EligibleStudentItem> SessionCoordinatorService::getEligibleStudents(const core::ClassId& classId, const std::string& requestingUserId, core::UserRole requestingRole) {
    (void)requestingUserId;
    (void)requestingRole;
    std::vector<EligibleStudentItem> list;
    auto students = db::DatabaseManager::instance().getUsersByRole(core::UserRole::Student);

    for (const auto& s : students) {
        if (!s.isActive || s.deleted) continue;
        EligibleStudentItem item;
        item.userId = s.userId;
        item.registrationNumber = s.registrationNumber;
        item.fullName = s.fullName;
        item.email = s.email;
        item.currentClassId = s.assignedClassId;
        item.currentClassName = s.assignedClassName;
        item.isAssignedToThisClass = (s.assignedClassId == classId);
        item.isAssignedElsewhere = (!s.assignedClassId.empty() && s.assignedClassId != classId);
        list.push_back(item);
    }
    return list;
}

std::vector<ClassRecord> SessionCoordinatorService::getAllClasses(bool includeDeleted) const {
    return db::DatabaseManager::instance().getAllClasses(includeDeleted);
}

std::vector<ClassRecord> SessionCoordinatorService::getClassesForFaculty(const std::string& facultyEmailOrId, bool includeDeleted) const {
    return db::DatabaseManager::instance().getClassesForFaculty(facultyEmailOrId, includeDeleted);
}

std::optional<ClassRecord> SessionCoordinatorService::getClassById(const core::ClassId& classId, bool includeDeleted) const {
    return db::DatabaseManager::instance().getClassById(classId, includeDeleted);
}

core::Result<core::SessionId> SessionCoordinatorService::startSession(
    const core::ClassId& classId,
    const core::UserId& facultyId,
    const std::string& sessionTitle,
    const core::LabSessionPolicy& policy
) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return core::Result<core::SessionId>::err("Class not found: " + classId);
    }

    const auto& targetClass = classOpt.value();
    // Faculty may only start sessions for classes assigned to them; admins are unrestricted.
    {
        auto reqUserOpt = AuthService::instance().getUserById(facultyId);
        if (reqUserOpt && reqUserOpt->role == core::UserRole::Faculty) {
            if (targetClass.assignedFacultyId != facultyId &&
                !core::iequals(targetClass.assignedFacultyEmail, reqUserOpt->email)) {
                return core::Result<core::SessionId>::err("Forbidden: Faculty can only start sessions for their own classes");
            }
        }
    }

    core::MonitoringSession sess;
    sess.sessionId = core::Uuid::generateV4();
    sess.classId = classId;
    sess.facultyId = facultyId;
    sess.sessionTitle = sessionTitle.empty() ? (targetClass.courseCode + " — " + targetClass.section + " Lab Session") : sessionTitle;
    sess.status = core::SessionStatus::Active;
    sess.policy = policy;
    sess.startTime = std::chrono::system_clock::now();

    for (const auto& stId : targetClass.enrolledStudentIds) {
        core::SessionParticipant p;
        p.studentId = stId;
        p.deviceId = "unassigned-provisional";
        p.isConnected = false;
        p.joinedAt = sess.startTime;
        sess.participants.push_back(p);
    }

    m_sessions[sess.sessionId] = sess;
    auto dbRes1 = db::DatabaseManager::instance().saveSession(sess);
    if (!dbRes1.isOk()) {
        KMS_LOG_WARN("Failed to persist session to database: " + dbRes1.error());
    }
    KMS_LOG_INFO("Lab Monitoring Session started: " + sess.sessionTitle + " (" + sess.sessionId + ")");
    return core::Result<core::SessionId>::ok(sess.sessionId);
}

core::Result<void> SessionCoordinatorService::endSession(const core::SessionId& sessionId, const core::UserId& requestingUserId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return core::Result<void>::err("Session not found: " + sessionId);
    }

    bool isOwner = (!it->second.facultyId.empty() && it->second.facultyId == requestingUserId);
    bool isAdmin = false;
    auto userOpt = AuthService::instance().getUserById(requestingUserId);
    if (userOpt && userOpt->role == core::UserRole::Admin) {
        isAdmin = true;
    }
    if (!isOwner && !isAdmin) {
        return core::Result<void>::err("Forbidden: Only the assigned faculty or an administrator can end this session");
    }

    it->second.status = core::SessionStatus::Completed;
    it->second.endTime = std::chrono::system_clock::now();
    auto dbRes2 = db::DatabaseManager::instance().saveSession(it->second);
    if (!dbRes2.isOk()) {
        KMS_LOG_WARN("Failed to persist session end state to database: " + dbRes2.error());
    }
    KMS_LOG_INFO("Lab Monitoring Session ended: " + it->second.sessionTitle + " by " + requestingUserId);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::updateSessionPolicy(const core::SessionId& sessionId, const core::LabSessionPolicy& policy, const core::UserId& requestingUserId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end()) {
        return core::Result<void>::err("Session not found: " + sessionId);
    }

    bool isOwner = (!it->second.facultyId.empty() && it->second.facultyId == requestingUserId);
    bool isAdmin = false;
    auto userOpt2 = AuthService::instance().getUserById(requestingUserId);
    if (userOpt2 && userOpt2->role == core::UserRole::Admin) {
        isAdmin = true;
    }
    if (!isOwner && !isAdmin) {
        return core::Result<void>::err("Forbidden: Only the assigned faculty or an administrator can update this session policy");
    }

    it->second.policy = policy;
    auto dbRes3 = db::DatabaseManager::instance().saveSession(it->second);
    if (!dbRes3.isOk()) {
        KMS_LOG_WARN("Failed to persist session policy update to database: " + dbRes3.error());
    }
    KMS_LOG_INFO("Session policy updated for session " + sessionId + " by " + requestingUserId);
    return core::Result<void>::ok();
}

core::Result<void> SessionCoordinatorService::configureActiveSessionTiming(const core::ClassId& classId, const std::string& section, const std::string& timing, const std::string& room) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto classOpt = db::DatabaseManager::instance().getClassById(classId);
    if (!classOpt.has_value()) {
        return core::Result<void>::err("Class not found: " + classId);
    }

    ClassRecord updatedRec = classOpt.value();
    if (!section.empty()) updatedRec.section = section;
    if (!timing.empty()) updatedRec.scheduleTiming = timing;
    if (!room.empty()) updatedRec.labRoom = room;

    auto dbRes = db::DatabaseManager::instance().saveClass(updatedRec);
    if (!dbRes.isOk()) {
        KMS_LOG_WARN("Failed to persist session timing update to database: " + dbRes.error());
        return dbRes;
    }

    m_classes[classId] = updatedRec;
    KMS_LOG_INFO("Updated class " + updatedRec.courseCode + " section to " + updatedRec.section + ", timing: " + updatedRec.scheduleTiming);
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
    list.reserve(m_sessions.size());
    for (const auto& [_, s] : m_sessions) {
        list.push_back(s);
    }
    return list;
}

std::vector<core::MonitoringSession> SessionCoordinatorService::getActiveSessions() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<core::MonitoringSession> list;
    list.reserve(m_sessions.size());
    for (const auto& [_, s] : m_sessions) {
        if (s.status == core::SessionStatus::Active) {
            list.push_back(s);
        }
    }
    return list;
}

void SessionCoordinatorService::setHandRaised(const core::UserId& userId, bool raised) {
    if (userId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (raised) {
        int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        m_raisedHands[userId] = nowMs;
    } else {
        m_raisedHands.erase(userId);
    }
}

std::vector<RaisedHand> SessionCoordinatorService::getRaisedHands() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<RaisedHand> list;
    list.reserve(m_raisedHands.size());
    for (const auto& [uid, ts] : m_raisedHands) {
        list.push_back(RaisedHand{uid, ts});
    }
    return list;
}

} // namespace kms::server::services
