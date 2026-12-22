#include "StreamSignalingService.hpp"
#include "AuditService.hpp"
#include "SessionCoordinatorService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include "core/common/Uuid.hpp"
#include <chrono>

namespace kms::server::services {

StreamSignalingService& StreamSignalingService::instance() {
    static StreamSignalingService s_instance;
    return s_instance;
}

core::Result<void> StreamSignalingService::authorizeStreamAccess(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole,
    bool allowDisabled) {

    if (deviceId.empty() || requestingUserId.empty()) {
        return core::Result<void>::error("Invalid device or user identity");
    }

    auto devOpt = db::DatabaseManager::instance().getDeviceById(deviceId);
    if (!devOpt.has_value()) {
        return core::Result<void>::error("Device not found: " + deviceId);
    }
    const auto& dev = devOpt.value();

    // Check device operational status: Disabled (unless allowed), Revoked, or PendingApproval devices cannot stream
    if ((!allowDisabled && dev.status == core::DeviceStatus::Disabled) ||
        dev.status == core::DeviceStatus::Revoked ||
        dev.status == core::DeviceStatus::PendingApproval) {
        return core::Result<void>::error("Forbidden: Workstation is disabled, revoked, or pending approval");
    }

    if (requestingRole == core::UserRole::Admin) {
        return core::Result<void>::ok();
    }

    if (requestingRole == core::UserRole::Student) {
        // Workstation device itself uploading/accessing its stream or authenticated student
        if (requestingUserId == deviceId || (!dev.currentUserId.empty() && dev.currentUserId == requestingUserId)) {
            return core::Result<void>::ok();
        }
        auto stuOpt = db::DatabaseManager::instance().getUserById(requestingUserId);
        if (stuOpt.has_value()) {
            if (dev.assignedSeat == stuOpt->registrationNumber || dev.currentUserId == stuOpt->email) {
                return core::Result<void>::ok();
            }
        }
        return core::Result<void>::error("Forbidden: Students cannot access stream feeds of other workstations");
    }

    if (requestingRole == core::UserRole::Faculty) {
        auto facOpt = db::DatabaseManager::instance().getUserById(requestingUserId);
        std::string facEmail = facOpt ? facOpt->email : "";

        // 1. Check if device is bound to a student in one of faculty's classes
        if (!dev.currentUserId.empty()) {
            auto studentOpt = db::DatabaseManager::instance().getUserById(dev.currentUserId);
            if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByRegistrationNumber(dev.currentUserId);
            if (!studentOpt) studentOpt = db::DatabaseManager::instance().getUserByEmail(dev.currentUserId);

            if (studentOpt.has_value() && !studentOpt->assignedClassId.empty()) {
                auto clOpt = db::DatabaseManager::instance().getClassById(studentOpt->assignedClassId);
                if (clOpt.has_value()) {
                    if ((!requestingUserId.empty() && clOpt->assignedFacultyId == requestingUserId) ||
                        (!facEmail.empty() && !clOpt->assignedFacultyEmail.empty() && core::iequals(clOpt->assignedFacultyEmail, facEmail))) {
                        return core::Result<void>::ok();
                    }
                }
            }
        }

        // 2. Check if device is part of an active session owned by this faculty
        auto sessions = db::DatabaseManager::instance().getAllSessions();
        for (const auto& s : sessions) {
            if (s.facultyId == requestingUserId && (s.status == core::SessionStatus::Active || s.status == core::SessionStatus::Scheduled)) {
                for (const auto& p : s.participants) {
                    if (p.deviceId == deviceId) {
                        return core::Result<void>::ok();
                    }
                }
            }
        }

        return core::Result<void>::error("Forbidden: Faculty can only access streams of students in their assigned class");
    }

    return core::Result<void>::error("Forbidden: Unauthorized access to stream signaling");
}

core::Result<void> StreamSignalingService::startStream(
    const core::DeviceId& deviceId,
    core::media::StreamTransportType transportType,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    if (requestingRole != core::UserRole::Admin && requestingRole != core::UserRole::Faculty) {
        return core::Result<void>::error("Forbidden: Only faculty or administrator can initiate a stream session");
    }

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "STREAM_START_REJECTED", "FAILURE", auth.error(), deviceId);
        return auth;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& state = m_streams[deviceId];
    state.metrics.deviceId = deviceId;
    state.metrics.transportType = transportType;
    state.metrics.state = core::media::StreamState::Live;
    state.lastActivityMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    state.metrics.lastFrameTimestampMs = state.lastActivityMs;

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "STREAM_STARTED", "SUCCESS", "Transport: " + std::string(core::media::transportTypeToString(transportType)), deviceId);
    KMS_LOG_INFO("Real-time stream started for device " + deviceId + " using " + std::string(core::media::transportTypeToString(transportType)));
    return core::Result<void>::ok();
}

core::Result<void> StreamSignalingService::stopStream(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    if (requestingRole != core::UserRole::Admin && requestingRole != core::UserRole::Faculty) {
        return core::Result<void>::error("Forbidden: Only faculty or administrator can terminate a stream session");
    }

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(deviceId);
    if (it != m_streams.end()) {
        it->second.metrics.state = core::media::StreamState::Inactive;
        it->second.currentOffer.reset();
        it->second.currentAnswer.reset();
        it->second.iceCandidates.clear();
    }

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "STREAM_STOPPED", "SUCCESS", "Stream halted", deviceId);
    KMS_LOG_INFO("Real-time stream stopped for device " + deviceId);
    return core::Result<void>::ok();
}

core::Result<void> StreamSignalingService::updateStreamMetrics(
    const core::DeviceId& deviceId,
    int fps,
    int width,
    int height,
    int bitrateKbps,
    int latencyMs,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& state = m_streams[deviceId];
    state.metrics.deviceId = deviceId;
    state.metrics.currentFps = fps;
    state.metrics.resolutionWidth = width;
    state.metrics.resolutionHeight = height;
    state.metrics.bitrateKbps = bitrateKbps;
    state.metrics.latencyMs = latencyMs;
    state.metrics.lastFrameTimestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    state.lastActivityMs = state.metrics.lastFrameTimestampMs;
    pruneStaleSessionsLocked(state.lastActivityMs);
    return core::Result<void>::ok();
}

std::optional<core::media::StreamSessionMetrics> StreamSignalingService::getStreamMetrics(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(deviceId);
    if (it != m_streams.end()) {
        return it->second.metrics;
    }

    core::media::StreamSessionMetrics m;
    m.deviceId = deviceId;
    m.state = core::media::StreamState::Inactive;
    return m;
}

core::Result<void> StreamSignalingService::postOffer(
    const core::DeviceId& deviceId,
    const core::media::SdpSessionDescription& offer,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    if (offer.type.size() > kMaxSdpTypeChars || offer.sdp.size() > kMaxSdpBytes) {
        return core::Result<void>::err("SDP offer payload too large");
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& state = m_streams[deviceId];
    state.metrics.deviceId = deviceId;
    state.metrics.state = core::media::StreamState::Offering;
    state.currentOffer = offer;
    state.currentOffer->targetDeviceId = deviceId;
    state.currentOffer->timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    state.lastActivityMs = state.currentOffer->timestampMs;
    pruneStaleSessionsLocked(state.lastActivityMs);

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "WEBRTC_OFFER_POSTED", "SUCCESS", "Type: " + offer.type, deviceId);
    return core::Result<void>::ok();
}

std::optional<core::media::SdpSessionDescription> StreamSignalingService::getOffer(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    if (requestingRole != core::UserRole::Admin && requestingRole != core::UserRole::Faculty) {
        return std::nullopt;
    }

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(deviceId);
    if (it != m_streams.end() && it->second.currentOffer.has_value()) {
        return it->second.currentOffer;
    }
    return std::nullopt;
}

core::Result<void> StreamSignalingService::postAnswer(
    const core::DeviceId& deviceId,
    const core::media::SdpSessionDescription& answer,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    if (requestingRole != core::UserRole::Admin && requestingRole != core::UserRole::Faculty) {
        return core::Result<void>::error("Forbidden: Only faculty or administrator can submit a stream answer");
    }

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    if (answer.type.size() > kMaxSdpTypeChars || answer.sdp.size() > kMaxSdpBytes) {
        return core::Result<void>::err("SDP answer payload too large");
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& state = m_streams[deviceId];
    state.metrics.deviceId = deviceId;
    state.metrics.state = core::media::StreamState::Answered;
    state.currentAnswer = answer;
    state.currentAnswer->targetDeviceId = deviceId;
    state.currentAnswer->timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    state.lastActivityMs = state.currentAnswer->timestampMs;
    pruneStaleSessionsLocked(state.lastActivityMs);

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "WEBRTC_ANSWER_POSTED", "SUCCESS", "Type: " + answer.type, deviceId);
    return core::Result<void>::ok();
}

std::optional<core::media::SdpSessionDescription> StreamSignalingService::getAnswer(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(deviceId);
    if (it != m_streams.end() && it->second.currentAnswer.has_value()) {
        return it->second.currentAnswer;
    }
    return std::nullopt;
}

core::Result<void> StreamSignalingService::addIceCandidate(
    const core::DeviceId& deviceId,
    const core::media::IceCandidate& candidate,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    if (candidate.candidate.size() > kMaxIceCandidateBytes || candidate.sdpMid.size() > kMaxIceFieldChars ||
        candidate.usernameFragment.size() > kMaxIceFieldChars) {
        return core::Result<void>::err("ICE candidate payload too large");
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto& state = m_streams[deviceId];
    auto cand = candidate;
    cand.targetDeviceId = deviceId;
    cand.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    if (state.iceCandidates.size() > 64) {
        state.iceCandidates.pop_front();
    }
    state.iceCandidates.push_back(cand);
    state.lastActivityMs = cand.timestampMs;
    pruneStaleSessionsLocked(state.lastActivityMs);
    return core::Result<void>::ok();
}

std::vector<core::media::IceCandidate> StreamSignalingService::getAndClearIceCandidates(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return {};
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_streams.find(deviceId);
    if (it == m_streams.end()) {
        return {};
    }

    std::vector<core::media::IceCandidate> list(it->second.iceCandidates.begin(), it->second.iceCandidates.end());
    it->second.iceCandidates.clear();
    return list;
}

void StreamSignalingService::clearDeviceSession(const core::DeviceId& deviceId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_streams.erase(deviceId);
    // Also clean up focus stream if any
    auto fit = m_focusStreams.find(deviceId);
    if (fit != m_focusStreams.end()) {
        m_facultyFocus[fit->second.facultyId].erase(deviceId);
        if (m_facultyFocus[fit->second.facultyId].empty()) {
            m_facultyFocus.erase(fit->second.facultyId);
        }
        m_focusStreams.erase(fit);
    }
}

// ============================================================================
// Focus mode (QOI-based single-student live view)
// ============================================================================

core::Result<std::string> StreamSignalingService::startFocus(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole,
    int width,
    int height,
    int fps) {

    // Authorization: same rule as stream access
    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_START_REJECTED", "FAILURE", auth.error(), deviceId);
        return core::Result<std::string>::err(auth.error());
    }

    // Students cannot start focus (only faculty/admin)
    if (requestingRole == core::UserRole::Student) {
        auto err = core::Result<std::string>::err("Forbidden: Students cannot start focus view");
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_START_REJECTED", "FAILURE", err.error(), deviceId);
        return err;
    }

    // Clamp dimensions and fps (limits from Constants.hpp)
    if (width < 160) width = 160;
    if (width > core::constants::FOCUS_WIDTH_MAX) width = core::constants::FOCUS_WIDTH_MAX;
    if (height < 144) height = 144;
    if (height > core::constants::FOCUS_HEIGHT_MAX) height = core::constants::FOCUS_HEIGHT_MAX;
    if (fps < core::constants::FOCUS_FPS_MIN) fps = core::constants::FOCUS_FPS_MIN;
    if (fps > core::constants::FOCUS_FPS_MAX) fps = core::constants::FOCUS_FPS_MAX;

    std::lock_guard<std::mutex> lock(m_mutex);

    // One focus per faculty
    auto facIt = m_facultyFocus.find(requestingUserId);
    if (facIt != m_facultyFocus.end() && !facIt->second.empty()) {
        auto err = core::Result<std::string>::err("Forbidden: Faculty already has an active focus stream");
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_START_REJECTED", "FAILURE", err.error(), deviceId);
        return err;
    }

    // Global cap
    if (static_cast<int>(m_focusStreams.size()) >= core::constants::FOCUS_GLOBAL_MAX_DEFAULT) {
        auto err = core::Result<std::string>::err("Forbidden: Global focus stream cap reached");
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_START_REJECTED", "FAILURE", err.error(), deviceId);
        return err;
    }

    // Device must not already be in focus
    if (m_focusStreams.find(deviceId) != m_focusStreams.end()) {
        auto err = core::Result<std::string>::err("Forbidden: Device already in focus view");
        AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_START_REJECTED", "FAILURE", err.error(), deviceId);
        return err;
    }

    // Create focus session
    std::string focusSessionId = "focus-" + core::Uuid::generateV4().substr(0, 12);
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // Apply defaults when caller did not specify (0 means unset)
    if (width <= 0) width = core::constants::FOCUS_WIDTH_DEFAULT;
    if (height <= 0) height = core::constants::FOCUS_HEIGHT_DEFAULT;
    if (fps <= 0) fps = core::constants::FOCUS_FPS_DEFAULT;

    FocusStreamInfo info;
    info.focusSessionId = focusSessionId;
    info.facultyId = requestingUserId;
    info.width = width;
    info.height = height;
    info.fps = fps;
    info.startedAtMs = nowMs;
    info.lastPolledMs = nowMs;
    info.maxDurationMs = static_cast<int64_t>(core::constants::FOCUS_MAX_DURATION_MIN) * 60 * 1000;

    m_focusStreams[deviceId] = info;
    m_facultyFocus[requestingUserId].insert(deviceId);

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_STARTED", "SUCCESS",
        "width=" + std::to_string(width) + " height=" + std::to_string(height) + " fps=" + std::to_string(fps), deviceId);
    KMS_LOG_INFO("Focus view started for device " + deviceId + " by faculty " + requestingUserId);

    return core::Result<std::string>::ok(focusSessionId);
}

core::Result<void> StreamSignalingService::stopFocus(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto fit = m_focusStreams.find(deviceId);
    if (fit == m_focusStreams.end()) {
        return core::Result<void>::err("No active focus stream for device: " + deviceId);
    }

    // Faculty can only stop their own focus; admin can stop any
    if (requestingRole == core::UserRole::Faculty &&
        fit->second.facultyId != requestingUserId) {
        return core::Result<void>::err("Forbidden: Not your focus stream");
    }

    m_facultyFocus[fit->second.facultyId].erase(deviceId);
    if (m_facultyFocus[fit->second.facultyId].empty()) {
        m_facultyFocus.erase(fit->second.facultyId);
    }
    m_focusStreams.erase(fit);

    AuditService::instance().recordEvent(requestingUserId, requestingRole, "FOCUS_STOPPED", "SUCCESS", "Focus view halted", deviceId);
    KMS_LOG_INFO("Focus view stopped for device " + deviceId);
    return core::Result<void>::ok();
}

std::optional<StreamSignalingService::FocusState> StreamSignalingService::getFocusState(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto fit = m_focusStreams.find(deviceId);
    if (fit == m_focusStreams.end()) {
        return std::nullopt;
    }

    FocusState state;
    state.active = true;
    state.focusSessionId = fit->second.focusSessionId;
    state.facultyId = fit->second.facultyId;
    state.width = fit->second.width;
    state.height = fit->second.height;
    state.fps = fit->second.fps;
    state.startedAtMs = fit->second.startedAtMs;
    state.lastPolledMs = fit->second.lastPolledMs;
    state.maxDurationMs = fit->second.maxDurationMs;
    return state;
}

std::optional<StreamSignalingService::FocusState> StreamSignalingService::getFocusStateForDevice(
    const core::DeviceId& deviceId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto fit = m_focusStreams.find(deviceId);
    if (fit == m_focusStreams.end()) {
        return std::nullopt;
    }
    FocusState state;
    state.active = true;
    state.focusSessionId = fit->second.focusSessionId;
    state.facultyId = fit->second.facultyId;
    state.width = fit->second.width;
    state.height = fit->second.height;
    state.fps = fit->second.fps;
    state.startedAtMs = fit->second.startedAtMs;
    state.lastPolledMs = fit->second.lastPolledMs;
    state.maxDurationMs = fit->second.maxDurationMs;
    return state;
}

core::Result<void> StreamSignalingService::recordFocusPoll(
    const core::DeviceId& deviceId,
    const std::string& requestingUserId,
    core::UserRole requestingRole) {

    auto auth = authorizeStreamAccess(deviceId, requestingUserId, requestingRole);
    if (!auth.isOk()) {
        return auth;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    auto fit = m_focusStreams.find(deviceId);
    if (fit == m_focusStreams.end()) {
        return core::Result<void>::err("No active focus stream for device: " + deviceId);
    }

    fit->second.lastPolledMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return core::Result<void>::ok();
}

void StreamSignalingService::stopFocusForFaculty(const std::string& facultyId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto fit = m_facultyFocus.find(facultyId);
    if (fit == m_facultyFocus.end()) return;

    auto devices = fit->second;
    for (const auto& devId : devices) {
        m_focusStreams.erase(devId);
        AuditService::instance().recordEvent(facultyId, core::UserRole::Faculty, "FOCUS_STOPPED", "SUCCESS", "Faculty logout/session end", devId);
    }
    m_facultyFocus.erase(fit);
}

void StreamSignalingService::stopAllFocus() {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [devId, info] : m_focusStreams) {
        AuditService::instance().recordEvent(info.facultyId, core::UserRole::Faculty, "FOCUS_STOPPED", "SUCCESS", "Server shutdown / session end", devId);
    }
    m_focusStreams.clear();
    m_facultyFocus.clear();
}

std::vector<core::DeviceId> StreamSignalingService::reapExpiredFocus() {
    std::lock_guard<std::mutex> lock(m_mutex);
    int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    int64_t idleStopMs = static_cast<int64_t>(core::constants::FOCUS_CONSOLE_IDLE_STOP_SEC) * 1000;
    return reapExpiredFocusLocked(nowMs, idleStopMs);
}

std::vector<core::DeviceId> StreamSignalingService::reapExpiredFocusLocked(int64_t nowMs, int64_t idleStopMs) {
    std::vector<core::DeviceId> stopped;
    for (auto it = m_focusStreams.begin(); it != m_focusStreams.end(); ) {
        const auto& info = it->second;
        bool expired = false;
        // Max duration exceeded
        if (nowMs - info.startedAtMs >= info.maxDurationMs) {
            expired = true;
        }
        // Console idle stop: no poll within the idle window
        else if (nowMs - info.lastPolledMs >= idleStopMs) {
            expired = true;
        }
        if (expired) {
            AuditService::instance().recordEvent(info.facultyId, core::UserRole::Faculty, "FOCUS_STOPPED", "SUCCESS",
                "Reaper: focus expired (max-duration or console idle)", it->first);
            KMS_LOG_INFO("Focus reaper stopped device " + it->first + " (faculty " + info.facultyId + ")");
            m_facultyFocus[info.facultyId].erase(it->first);
            if (m_facultyFocus[info.facultyId].empty()) {
                m_facultyFocus.erase(info.facultyId);
            }
            stopped.push_back(it->first);
            it = m_focusStreams.erase(it);
        } else {
            ++it;
        }
    }
    return stopped;
}

// ============================================================================

void StreamSignalingService::pruneStaleSessionsLocked(int64_t nowMs) {
    for (auto it = m_streams.begin(); it != m_streams.end(); ) {
        if (nowMs - it->second.lastActivityMs > kStreamIdleTtlMs) {
            it = m_streams.erase(it);
        } else {
            ++it;
        }
    }
    while (m_streams.size() > kMaxStreamEntries) {
        auto oldest = m_streams.begin();
        for (auto it = m_streams.begin(); it != m_streams.end(); ++it) {
            if (it->second.lastActivityMs < oldest->second.lastActivityMs) {
                oldest = it;
            }
        }
        m_streams.erase(oldest);
    }
}

} // namespace kms::server::services
