#pragma once

#include "core/common/Result.hpp"
#include "core/common/Types.hpp"
#include "core/common/Constants.hpp"
#include "core/media/WebRtcSignaling.hpp"
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <cstdint>
#include <mutex>
#include <atomic>
#include <functional>

namespace kms::console::api {

// Phase 4: single-flight guard for UI-triggered network operations (login,
// refresh, first-run setup). tryAcquire() returns false while an operation of
// the same kind is already running so duplicate clicks/keys/timer ticks can
// never launch duplicate requests. Trivially unit-testable; consumed by all
// three native consoles.
class SingleFlightGuard {
public:
    [[nodiscard]] bool tryAcquire() noexcept {
        bool expected = false;
        return m_busy.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
    }
    void release() noexcept { m_busy.store(false, std::memory_order_release); }
    [[nodiscard]] bool isBusy() const noexcept { return m_busy.load(std::memory_order_acquire); }

private:
    std::atomic<bool> m_busy{false};
};

// ================= SHARED UI CONTRACT MODELS (RULE 19) =================

struct AuthModel {
    std::string token;
    std::string userId;
    std::string username;
    std::string email;
    std::string fullName;
    core::UserRole role{core::UserRole::Unknown};
    bool mustChangePassword{false};
    // Self-profile fields (from /auth/me; empty when the server predates them).
    std::string department;
    std::string registrationNumber;
    std::string employeeId;
    std::string macAddress;
    std::string ipOrHostname;
    std::string assignedClassId;
    std::string assignedClassName;
    std::string assignedDeviceId;
    bool isActive{true};
};

struct RaisedHandModel {
    std::string userId;
    std::string email;
    std::string fullName;
    std::string registrationNumber;
    std::string classId;
    std::string className;
    int64_t raisedAtMs{0};
};

struct UserModel {
    std::string userId;
    std::string username;
    std::string email;
    std::string fullName;
    core::UserRole role{core::UserRole::Unknown};
    std::string department;
    std::string courseCoordinator;
    std::string registrationNumber;
    std::string assignedClassName;
    std::string assignedClassId;
    std::string assignedDeviceId;
    std::string macAddress;
    std::string ipOrHostname;
    bool isActive{true};
};

struct DeviceModel {
    std::string deviceId;
    std::string hostname;
    std::string currentIp;
    std::string macAddress;
    std::string assignedSeat;
    std::string assignedUserId;
    std::string assignedUserRole;
    std::string os;
    std::string osVersion;
    std::string cpuArch;
    std::string agentVersion;
    std::string status;
    std::string lastSeen;
    bool isOnline{false};
    bool isLocked{false};
    bool canCaptureScreen{false};
    bool canInjectKeyboard{false};
    bool canInjectMouse{false};
    bool canLockScreen{false};
};

struct ClassModel {
    std::string classId;
    std::string courseCode;
    std::string courseName;
    std::string section;
    std::string academicYear;
    std::string semester;
    std::string assignedFacultyId;
    std::string assignedFacultyEmail;
    std::string assignedFacultyName;
    std::string labRoom;
    std::string scheduleTiming;
    std::vector<std::string> enrolledStudentIds;
};

struct SessionModel {
    std::string sessionId;
    std::string classId;
    std::string courseCode;
    std::string courseName;
    std::string section;
    std::string facultyEmail;
    std::string status;
    std::string startTime;
};

struct PolicyModel {
    bool lockScreens{false};
    bool blockUsb{false};
    bool restrictInternet{false};
    std::vector<std::string> allowedDomains;
    std::vector<std::string> blockedApps;
    // Phase 2: actually-enforced session policy fields (KMS-D-016).
    bool blockClipboard{false};
    bool blockAppSwitching{false};
    bool screenMonitoring{true};
    std::string classId; // scope; empty = caller's own active sessions
};

struct StudentActiveSessionModel {
    bool active{false};
    std::string sessionId;
    std::string title;
    std::string classId;
    std::string facultyName;
    std::string startTime;
    bool screenMonitoring{true};
    bool remoteControl{false};
    bool blockClipboard{false};
    bool blockAppSwitching{false};
};

struct EligibleStudentModel {
    std::string userId;
    std::string registrationNumber;
    std::string fullName;
    std::string email;
    bool isAssignedToThisClass{false};
    bool isAssignedElsewhere{false};
    std::string currentClassId;
    std::string currentClassName;
};

struct RosterPreviewItemModel {
    std::string identifier;
    std::string status; // valid, alreadyAssignedElsewhere, notFound, invalidRole, duplicate, inactive
    std::string studentId;
    std::string registrationNumber;
    std::string fullName;
    std::string email;
    std::string currentClassId;
    std::string currentClassName;
    std::string message;
};

struct CsvImportSummaryModel {
    int imported{0};
    int failed{0};
};

struct RosterPreviewSummaryModel {
    size_t total{0};
    size_t valid{0};
    size_t alreadyAssignedElsewhere{0};
    size_t notFound{0};
    size_t invalidRole{0};
    size_t duplicate{0};
    size_t inactive{0};
    std::vector<RosterPreviewItemModel> items;
};

struct RosterImportResultModel {
    size_t assigned{0};
    size_t skippedAlreadyAssigned{0};
    size_t notFound{0};
    size_t invalidRole{0};
    size_t duplicates{0};
    size_t inactive{0};
    std::vector<std::string> assignedStudentIds;
};

struct AuditModel {
    std::string eventId;
    std::string timestamp;
    std::string userId;
    std::string role;
    std::string action;
    std::string status;
    std::string details;
    std::string clientIp;
};

struct HealthModel {
    std::string status;
    std::string app;
    std::string version;
    int onlineDevices{0};
    int activeSessions{0};
    bool requiresSetup{false};
};

/**
 * KmsApiClient: HTTP REST API client for KMS Console (Windows, Linux, macOS).
 * Pure API client - connects to remote KMS Server.
 * Owns ZERO databases and performs ZERO peer synchronization.
 */
class KmsApiClient {
public:
    static KmsApiClient& instance();

    KmsApiClient();
    explicit KmsApiClient(const std::string& baseUrl);
    KmsApiClient(std::string host, uint16_t port);
    ~KmsApiClient() = default;

    void setServerEndpoint(std::string host, uint16_t port);
    void setTlsEnabled(bool enabled);
    [[nodiscard]] bool isTlsEnabled() const;
    void setTlsCaPath(std::string caPath);
    void setAllowSelfSigned(bool allow);

    [[nodiscard]] std::string getServerHost() const;
    [[nodiscard]] uint16_t getServerPort() const;
    [[nodiscard]] std::string getBaseUrl() const;
    [[nodiscard]] std::string getAuthToken() const;
    void setAuthToken(const std::string& token);
    [[nodiscard]] bool isAuthenticated() const;
    [[nodiscard]] AuthModel getCurrentUser() const;
    void clearAuth();

    // Health
    [[nodiscard]] core::Result<HealthModel> checkHealth();

    // Get connection status (useful for UI to show "Server Offline" state)
    // NOTE: isServerOnline() performs a live blocking health check — never
    // call it from a render path. UI threads must use wasServerOnline() /
    // getLastConnectionError(), which read the cached result of the most
    // recent request (updated under lock by every request()).
    [[nodiscard]] bool isServerOnline() const;
    [[nodiscard]] bool wasServerOnline() const;
    [[nodiscard]] std::string getLastConnectionError() const;

    // Authentication & Setup
    [[nodiscard]] core::Result<void> setupAdmin(const std::string& email, const std::string& username, const std::string& password, const std::string& fullName);
    [[nodiscard]] core::Result<AuthModel> login(const std::string& emailOrUser, const std::string& password);
    // Phase 2: device-bound login. Accounts bound to a workstation must
    // present its deviceId + deviceToken (headers or body), otherwise the
    // server fail-closes with DEVICE_NOT_ASSIGNED_TO_USER — including the
    // console itself when it runs on a bound lab PC.
    [[nodiscard]] core::Result<AuthModel> login(const std::string& emailOrUser, const std::string& password, const std::string& deviceId, const std::string& deviceToken);
    [[nodiscard]] core::Result<AuthModel> getMe();
    [[nodiscard]] core::Result<void> logout();
    [[nodiscard]] core::Result<void> changePassword(const std::string& oldPass, const std::string& newPass);

    // Devices & Binding (Parts 4, 8, 13, 14, 17)
    [[nodiscard]] core::Result<std::vector<DeviceModel>> fetchDevices();
    [[nodiscard]] core::Result<std::vector<DeviceModel>> getAllDevices();
    [[nodiscard]] core::Result<DeviceModel> getDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> lockDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> unlockDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> deleteDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> registerOrUpdateDevice(const DeviceModel& device);
    [[nodiscard]] core::Result<void> updateDevice(const std::string& deviceId, const DeviceModel& device);
    [[nodiscard]] core::Result<void> setDeviceStatus(const std::string& deviceId, core::DeviceStatus status);
    [[nodiscard]] core::Result<void> assignDevice(const std::string& deviceId, const std::string& userId);
    [[nodiscard]] core::Result<void> unassignDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> unassignUser(const std::string& userId);
    [[nodiscard]] core::Result<void> transferDevice(const std::string& userId, const std::string& fromDeviceId, const std::string& toDeviceId);
    [[nodiscard]] core::Result<void> approveDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> rejectDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> disableDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> enableDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<void> revokeDevice(const std::string& deviceId);
    [[nodiscard]] core::Result<std::vector<DeviceModel>> fetchAvailableDevices();
    [[nodiscard]] core::Result<std::vector<DeviceModel>> fetchAssignedDevices();
    [[nodiscard]] core::Result<DeviceModel> fetchUserDevice(const std::string& userId);

    // Users
    [[nodiscard]] core::Result<std::vector<UserModel>> fetchUsers();
    [[nodiscard]] core::Result<std::vector<UserModel>> getUsersByRole(core::UserRole role);
    [[nodiscard]] core::Result<UserModel> getUserById(const std::string& userId);
    [[nodiscard]] core::Result<UserModel> getUserByEmail(const std::string& email);
    [[nodiscard]] core::Result<UserModel> createUser(const UserModel& user, const std::string& password);
    [[nodiscard]] core::Result<void> updateUser(const std::string& userId, const UserModel& user);
    [[nodiscard]] core::Result<void> deleteUser(const std::string& userId);
    [[nodiscard]] core::Result<void> changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword);
    [[nodiscard]] core::Result<void> importUsersCsv(const std::string& csvContent);
    // Phase 5: summary variants so the GUI can distinguish success, partial
    // success (imported>0 + failed>0), and failure.
    [[nodiscard]] core::Result<CsvImportSummaryModel> importUsersCsvSummary(const std::string& csvContent);

    // Classes & Rosters (Canonical Academic APIs)
    [[nodiscard]] core::Result<std::vector<ClassModel>> fetchClasses();
    [[nodiscard]] core::Result<std::vector<ClassModel>> getAllClasses();
    [[nodiscard]] core::Result<ClassModel> getClassById(const std::string& classId);
    [[nodiscard]] core::Result<ClassModel> createClass(const ClassModel& cl);
    [[nodiscard]] core::Result<void> updateClass(const std::string& classId, const ClassModel& cl);
    [[nodiscard]] core::Result<void> deleteClass(const std::string& classId);
    [[nodiscard]] core::Result<void> assignFacultyToClass(const std::string& classId, const std::string& facultyId, const std::string& facultyEmail = "", const std::string& facultyName = "");
    [[nodiscard]] core::Result<void> removeFacultyFromClass(const std::string& classId);
    [[nodiscard]] core::Result<std::vector<UserModel>> getClassStudents(const std::string& classId);
    [[nodiscard]] core::Result<std::vector<EligibleStudentModel>> getEligibleStudents(const std::string& classId);
    [[nodiscard]] core::Result<void> assignStudentToClass(const std::string& classId, const std::string& studentId);
    [[nodiscard]] core::Result<void> removeStudentFromClass(const std::string& classId, const std::string& studentId);
    [[nodiscard]] core::Result<RosterPreviewSummaryModel> previewRosterCsv(const std::string& classId, const std::string& csvContent);
    [[nodiscard]] core::Result<RosterImportResultModel> commitRosterCsv(const std::string& classId, const std::string& csvContent);
    [[nodiscard]] core::Result<void> bulkAssignStudents(const std::string& classId, const std::vector<std::string>& studentIds);
    [[nodiscard]] core::Result<void> transferStudent(const std::string& studentId, const std::string& targetClassId);

    // Sessions
    [[nodiscard]] core::Result<std::vector<SessionModel>> fetchSessions();
    [[nodiscard]] core::Result<SessionModel> startSession(const std::string& classId, const std::string& title);
    [[nodiscard]] core::Result<void> endSession(const std::string& sessionId);
    [[nodiscard]] core::Result<void> configureActiveTiming(const std::string& courseCode, const std::string& courseName, const std::string& section, const std::string& timing, const std::string& room, const std::string& facultyEmail, const std::string& facultyName);

    // Audit
    [[nodiscard]] core::Result<std::vector<AuditModel>> fetchAuditLogs(size_t limit = 100);
    // Phase 5: server-side ?search= filter for the audit tab.
    [[nodiscard]] core::Result<std::vector<AuditModel>> fetchAuditLogsFiltered(size_t limit, const std::string& search);
    [[nodiscard]] core::Result<std::vector<AuditModel>> getRecentEvents(size_t count = 15);
    [[nodiscard]] core::Result<void> recordEvent(const std::string& userId, core::UserRole role, const std::string& action, const std::string& status, const std::string& details, const std::string& resourceId, const std::string& clientIp);
    
    // Bulk Import
    [[nodiscard]] core::Result<void> importFacultyCsv(const std::string& filePath);
    [[nodiscard]] core::Result<void> importStudentsCsv(const std::string& filePath);
    // Phase 5: summary variants (see importUsersCsvSummary).
    [[nodiscard]] core::Result<CsvImportSummaryModel> importFacultyCsvSummary(const std::string& filePath);
    [[nodiscard]] core::Result<CsvImportSummaryModel> importStudentsCsvSummary(const std::string& filePath);

    // Remote Actions
    [[nodiscard]] core::Result<void> remoteLockAll();
    [[nodiscard]] core::Result<void> remoteUnlockAll();
    [[nodiscard]] core::Result<void> remoteSendMessage(const std::string& message, const std::string& target = "");
    [[nodiscard]] core::Result<void> remoteOpenUrl(const std::string& url, const std::string& target = "");
    [[nodiscard]] core::Result<void> remotePowerAction(const std::string& action, const std::string& target = "");
    [[nodiscard]] core::Result<void> remoteEnforceRules(const PolicyModel& rules);
    // Phase 2 (KMS-D-009): faculty desktop broadcast (POST /api/v1/remote/broadcast).
    [[nodiscard]] core::Result<void> remoteBroadcast(const std::string& title, const std::string& content);
    // Phase 2 (KMS-D-017): student's own live session + enforced policy.
    [[nodiscard]] core::Result<StudentActiveSessionModel> fetchStudentActiveSession();
    // Phase 2 (KMS-D-005): true once per 401-answered request made with a
    // token (i.e. the session died server-side). GUI consumes it to force logout.
    [[nodiscard]] bool consumeSessionExpired();
    using SessionExpiredCallback = std::function<void()>;
    void setSessionExpiredCallback(SessionExpiredCallback cb);
    // Remote Takeover: per-device input injection (POST /api/v1/devices/:id/input).
    // Coordinates are normalized 0..10000 relative to the displayed frame.
    [[nodiscard]] core::Result<void> sendRemoteMouseMove(const std::string& deviceId, int x, int y);
    [[nodiscard]] core::Result<void> sendRemoteMouseButton(const std::string& deviceId, const std::string& button, const std::string& state, int x, int y);
    [[nodiscard]] core::Result<void> sendRemoteKey(const std::string& deviceId, int vk, const std::string& state);
    [[nodiscard]] core::Result<void> sendRemoteScroll(const std::string& deviceId, int dx, int dy, int x, int y);
    [[nodiscard]] core::Result<void> sendRemoteText(const std::string& deviceId, const std::string& text);
    [[nodiscard]] core::Result<void> setStudentHandRaised(bool raised);
    [[nodiscard]] core::Result<std::vector<RaisedHandModel>> fetchRaisedHands();
    [[nodiscard]] core::Result<void> lowerHandRaise(const std::string& userId);

    struct ScreenFrameResult {
        int statusCode{0};
        std::vector<uint8_t> data;
        int64_t timestampMs{0};
        int width{0};
        int height{0};
    };
    [[nodiscard]] ScreenFrameResult fetchScreenFrame(const std::string& macOrId, bool thumb = false,
                                                      int64_t sinceMs = 0, bool wantQoi = false);

    // WebRTC Real-Time Screen Streaming & Signaling
    [[nodiscard]] core::Result<void> postWebRtcOffer(const std::string& deviceId, const std::string& sdp, const std::string& type = "offer");
    [[nodiscard]] core::Result<core::media::SdpSessionDescription> getWebRtcOffer(const std::string& deviceId);
    [[nodiscard]] core::Result<void> postWebRtcAnswer(const std::string& deviceId, const std::string& sdp, const std::string& type = "answer");
    [[nodiscard]] core::Result<core::media::SdpSessionDescription> getWebRtcAnswer(const std::string& deviceId);
    [[nodiscard]] core::Result<void> sendIceCandidate(const std::string& deviceId, const std::string& candidate, const std::string& sdpMid = "", int sdpMLineIndex = 0);
    [[nodiscard]] core::Result<std::vector<core::media::IceCandidate>> fetchIceCandidates(const std::string& deviceId);
    [[nodiscard]] core::Result<void> startRealtimeStream(const std::string& deviceId, const std::string& transport = "WEBRTC_H264");
    [[nodiscard]] core::Result<void> stopRealtimeStream(const std::string& deviceId);
    [[nodiscard]] core::Result<core::media::StreamSessionMetrics> fetchStreamStatus(const std::string& deviceId);

    // Focus View (QOI single-student live view)
    struct FocusState {
        bool active{false};
        std::string focusSessionId;
        int width{0};
        int height{0};
        int fps{0};
    };
    [[nodiscard]] core::Result<FocusState> startFocus(const std::string& deviceId, int width, int height, int fps);
    [[nodiscard]] core::Result<void> stopFocus(const std::string& deviceId);
    [[nodiscard]] core::Result<FocusState> getFocusState(const std::string& deviceId);
    [[nodiscard]] core::Result<void> recordFocusPoll(const std::string& deviceId);

    struct HttpResponseRaw {
        int statusCode{0};
        std::string body;
        std::map<std::string, std::string> headers;
    };
    [[nodiscard]] HttpResponseRaw request(const std::string& method, const std::string& path,
                                          const std::string& jsonBody = "",
                                          const std::vector<std::pair<std::string, std::string>>& extraHeaders = {}) const;

private:

    mutable std::mutex m_mutex;
    mutable std::string m_serverHost{"127.0.0.1"};
    mutable uint16_t m_serverPort{core::constants::DEFAULT_HTTP_PORT};
    std::string m_authToken;
    AuthModel m_currentUser;
    mutable bool m_serverOnline{false};
    mutable std::string m_lastConnectionError;
    mutable bool m_useTls{false};
    mutable std::string m_tlsCaPath;
    mutable bool m_allowSelfSigned{false};
    // Phase 2 (KMS-D-005): set when a request carrying a token gets HTTP 401.
    mutable bool m_sessionExpired{false};
    mutable SessionExpiredCallback m_sessionExpiredCallback;
};

} // namespace kms::console::api
