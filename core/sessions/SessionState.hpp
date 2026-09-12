#pragma once

#include "core/common/Types.hpp"
#include "core/policies/PolicyModel.hpp"
#include <string>
#include <vector>
#include <chrono>

namespace kms::core {

enum class SessionStatus {
    Scheduled,
    Active,
    Paused,
    Completed,
    Terminated
};

struct SessionParticipant {
    UserId studentId;
    DeviceId deviceId;
    std::string ipAddress;
    bool isConnected{false};
    bool isScreenSharing{false};
    Timestamp joinedAt;
};

struct MonitoringSession {
    SessionId sessionId;
    std::string sessionTitle;
    ClassId classId;
    UserId facultyId;
    SessionStatus status{SessionStatus::Scheduled};
    LabSessionPolicy policy;
    Timestamp startTime;
    Timestamp endTime;
    std::vector<SessionParticipant> participants;
};

} // namespace kms::core
