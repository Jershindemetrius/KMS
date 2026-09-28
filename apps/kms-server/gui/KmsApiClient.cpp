#define _CRT_SECURE_NO_WARNINGS
#include "KmsApiClient.hpp"
#include "core/networking/SocketCompat.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/logging/Logger.hpp"
#include <sstream>
#include <cstring>
#include <cstdlib>
#include <algorithm>

namespace kms::server::gui {

KmsApiClient& KmsApiClient::instance() {
    static KmsApiClient s_instance;
    return s_instance;
}

KmsApiClient::KmsApiClient() {
    // Check environment overrides for initial endpoint
    if (const char* envHost = std::getenv("KMS_SERVER_HOST")) {
        if (envHost && std::strlen(envHost) > 0) {
            m_serverHost = envHost;
        }
    }
    if (const char* envPort = std::getenv("KMS_SERVER_PORT")) {
        if (envPort && std::strlen(envPort) > 0) {
            try {
                m_serverPort = static_cast<uint16_t>(std::stoi(envPort));
            } catch (...) {}
        }
    }
}

KmsApiClient::KmsApiClient(std::string host, uint16_t port) {
    setServerEndpoint(std::move(host), port);
}

KmsApiClient::KmsApiClient(const std::string& baseUrl) {
    setServerEndpoint(baseUrl, 8443);
}

void KmsApiClient::setServerEndpoint(std::string host, uint16_t port) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (host.rfind("http://", 0) == 0) host = host.substr(7);
    if (host.rfind("https://", 0) == 0) host = host.substr(8);
    size_t colon = host.find(':');
    if (colon != std::string::npos) {
        try {
            port = static_cast<uint16_t>(std::stoi(host.substr(colon + 1)));
        } catch (...) {}
        host = host.substr(0, colon);
    }
    m_serverHost = host.empty() ? "127.0.0.1" : host;
    m_serverPort = (port == 0) ? 8443 : port;
}

const std::string& KmsApiClient::getServerHost() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverHost;
}

uint16_t KmsApiClient::getServerPort() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverPort;
}

std::string KmsApiClient::getBaseUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return "http://" + m_serverHost + ":" + std::to_string(m_serverPort);
}

const std::string& KmsApiClient::getAuthToken() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_authToken;
}

bool KmsApiClient::isAuthenticated() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_authToken.empty();
}

const AuthModel& KmsApiClient::getCurrentUser() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_currentUser;
}

void KmsApiClient::clearAuth() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_authToken.clear();
    m_currentUser = AuthModel{};
}

KmsApiClient::HttpResponseRaw KmsApiClient::request(const std::string& method, const std::string& path, const std::string& jsonBody) const {
    HttpResponseRaw res;
    core::networking::WinsockGuard::ensureInitialized();

    std::string host;
    uint16_t port = 8443;
    std::string token;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        host = m_serverHost;
        port = m_serverPort;
        token = m_authToken;
    }

    socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCK) {
        res.statusCode = 0;
        res.body = "Failed to create socket";
        return res;
    }

#ifdef _WIN32
    DWORD timeout = 4000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
    struct timeval tv;
    tv.tv_sec = 4;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

    sockaddr_in srvAddr{};
    srvAddr.sin_family = AF_INET;
    srvAddr.sin_port = htons(port);
    if (host == "localhost" || host.empty()) {
        srvAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else if (inet_pton(AF_INET, host.c_str(), &srvAddr.sin_addr) <= 0) {
        struct hostent* he = gethostbyname(host.c_str());
        if (he && he->h_addr_list && he->h_addr_list[0]) {
            std::memcpy(&srvAddr.sin_addr, he->h_addr_list[0], sizeof(srvAddr.sin_addr));
        } else {
            CLOSE_SOCK(sock);
            res.statusCode = 0;
            res.body = "Unable to resolve server host: " + host;
            return res;
        }
    }

    if (connect(sock, reinterpret_cast<sockaddr*>(&srvAddr), sizeof(srvAddr)) == SOCK_ERR) {
        CLOSE_SOCK(sock);
        res.statusCode = 0;
        res.body = "Failed to connect to server at " + host + ":" + std::to_string(port);
        return res;
    }

    std::stringstream reqStream;
    reqStream << method << " " << path << " HTTP/1.1\r\n";
    reqStream << "Host: " << host << ":" << port << "\r\n";
    reqStream << "User-Agent: KMS-NativeClient/1.0\r\n";
    reqStream << "Accept: application/json\r\n";
    reqStream << "Connection: close\r\n";
    if (!token.empty()) {
        reqStream << "Authorization: Bearer " << token << "\r\n";
    }
    if (!jsonBody.empty()) {
        reqStream << "Content-Type: application/json\r\n";
        reqStream << "Content-Length: " << jsonBody.size() << "\r\n";
    }
    reqStream << "\r\n";
    if (!jsonBody.empty()) {
        reqStream << jsonBody;
    }

    std::string reqStr = reqStream.str();
    int sent = send(sock, reqStr.c_str(), static_cast<int>(reqStr.size()), 0);
    if (sent <= 0) {
        CLOSE_SOCK(sock);
        res.statusCode = 0;
        res.body = "Failed to send request";
        return res;
    }

    std::string rawResponse;
    char buffer[4096];
    while (true) {
        int r = recv(sock, buffer, sizeof(buffer), 0);
        if (r <= 0) break;
        rawResponse.append(buffer, r);
    }
    CLOSE_SOCK(sock);

    if (rawResponse.empty()) {
        res.statusCode = 0;
        res.body = "Empty response received from server";
        return res;
    }

    size_t headerEnd = rawResponse.find("\r\n\r\n");
    size_t delimLen = 4;
    if (headerEnd == std::string::npos) {
        headerEnd = rawResponse.find("\n\n");
        delimLen = 2;
    }

    std::string headers = (headerEnd != std::string::npos) ? rawResponse.substr(0, headerEnd) : rawResponse;
    if (headerEnd != std::string::npos) {
        res.body = rawResponse.substr(headerEnd + delimLen);
    }

    std::stringstream hs(headers);
    std::string statusLine;
    if (std::getline(hs, statusLine)) {
        std::stringstream ss(statusLine);
        std::string httpVer;
        int code = 0;
        ss >> httpVer >> code;
        res.statusCode = code;
    }

    return res;
}

core::Result<HealthModel> KmsApiClient::checkHealth() {
    auto r = request("GET", "/api/v1/health");
    if (r.statusCode != 200) {
        return core::Result<HealthModel>::err(r.body.empty() ? ("HTTP " + std::to_string(r.statusCode)) : r.body);
    }
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        return core::Result<HealthModel>::err("Invalid JSON response from health endpoint");
    }
    HealthModel h;
    h.status = json["status"].asStringOr("healthy");
    h.app = json["app"].asStringOr("");
    h.version = json["version"].asStringOr("");
    h.onlineDevices = json["onlineDevices"].asInt(0);
    h.activeSessions = json["activeSessions"].asInt(0);
    h.requiresSetup = json["requiresSetup"].asBool(false);
    return core::Result<HealthModel>::ok(h);
}

core::Result<void> KmsApiClient::setupAdmin(const std::string& email, const std::string& username, const std::string& password, const std::string& fullName) {
    core::json::Value body(core::json::Object{});
    body["email"] = email;
    body["username"] = username;
    body["password"] = password;
    body["fullName"] = fullName;

    auto r = request("POST", "/api/v1/auth/setup-admin", body.serialize());
    if (r.statusCode == 200) {
        return core::Result<void>::ok();
    }
    auto errJson = core::json::Value::parse(r.body);
    std::string msg = errJson.isObject() && errJson.hasKey("error") ? errJson["error"].asString() : r.body;
    return core::Result<void>::err(msg.empty() ? ("HTTP " + std::to_string(r.statusCode)) : msg);
}

core::Result<AuthModel> KmsApiClient::login(const std::string& emailOrUser, const std::string& password) {
    core::json::Value body(core::json::Object{});
    body["email"] = emailOrUser;
    body["password"] = password;

    auto r = request("POST", "/api/v1/auth/login", body.serialize());
    if (r.statusCode != 200) {
        auto errJson = core::json::Value::parse(r.body);
        std::string msg = errJson.isObject() && errJson.hasKey("error") ? errJson["error"].asString() : r.body;
        return core::Result<AuthModel>::err(msg.empty() ? ("Login failed (HTTP " + std::to_string(r.statusCode) + ")") : msg);
    }

    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        return core::Result<AuthModel>::err("Malformed server login response");
    }

    AuthModel auth;
    auth.token = json["token"].asStringOr("");
    auth.userId = json["userId"].asStringOr("");
    auth.username = json["username"].asStringOr("");
    auth.fullName = json["fullName"].asStringOr("");
    auth.role = core::stringToRole(json["role"].asStringOr("Student"));
    auth.mustChangePassword = json["mustChangePassword"].asBool(false);
    auth.email = emailOrUser;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_authToken = auth.token;
        m_currentUser = auth;
    }

    return core::Result<AuthModel>::ok(auth);
}

core::Result<AuthModel> KmsApiClient::getMe() {
    auto r = request("GET", "/api/v1/auth/me");
    if (r.statusCode != 200) {
        return core::Result<AuthModel>::err("Failed to retrieve current user info (HTTP " + std::to_string(r.statusCode) + ")");
    }
    auto json = core::json::Value::parse(r.body);
    AuthModel auth;
    auth.userId = json["userId"].asStringOr("");
    auth.username = json["username"].asStringOr("");
    auth.email = json["email"].asStringOr("");
    auth.fullName = json["fullName"].asStringOr("");
    auth.role = core::stringToRole(json["role"].asStringOr("Student"));
    auth.mustChangePassword = json["mustChangePassword"].asBool(false);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auth.token = m_authToken;
        m_currentUser = auth;
    }
    return core::Result<AuthModel>::ok(auth);
}

core::Result<void> KmsApiClient::logout() {
    (void)request("POST", "/api/v1/auth/logout");
    clearAuth();
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::changePassword(const std::string& oldPass, const std::string& newPass) {
    core::json::Value body(core::json::Object{});
    body["oldPassword"] = oldPass;
    body["newPassword"] = newPass;

    auto r = request("POST", "/api/v1/auth/change-password", body.serialize());
    if (r.statusCode == 200) {
        return core::Result<void>::ok();
    }
    auto errJson = core::json::Value::parse(r.body);
    std::string msg = errJson.isObject() && errJson.hasKey("error") ? errJson["error"].asString() : r.body;
    return core::Result<void>::err(msg.empty() ? "Password change failed" : msg);
}

core::Result<std::vector<DeviceModel>> KmsApiClient::fetchDevices() {
    auto r = request("GET", "/api/v1/devices");
    if (r.statusCode != 200) {
        return core::Result<std::vector<DeviceModel>>::err("Failed to fetch devices: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("devices") && json["devices"].isArray()) {
        items = json["devices"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<DeviceModel>>::err("Expected array of devices");
    }
    std::vector<DeviceModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        DeviceModel d;
        d.deviceId = item["deviceId"].asStringOr("");
        d.hostname = item["hostname"].asStringOr("");
        d.currentIp = item["currentIp"].asStringOr("");
        d.macAddress = item["macAddress"].asStringOr("");
        d.assignedSeat = item["assignedSeat"].asStringOr("");
        d.os = item["os"].asStringOr("");
        d.osVersion = item["osVersion"].asStringOr("");
        d.cpuArch = item["cpuArch"].asStringOr("");
        d.agentVersion = item["agentVersion"].asStringOr("");
        d.status = item["status"].asStringOr("PendingApproval");
        d.lastSeen = item["lastSeen"].asStringOr("");
        d.isOnline = (d.status == "Online" || d.status == "InSession" || d.status == "Approved");
        d.isLocked = (d.status == "Disabled");

        if (item.hasKey("capabilities") && item["capabilities"].isObject()) {
            const auto& caps = item["capabilities"];
            d.canCaptureScreen = caps["canCaptureScreen"].asBool(false);
            d.canInjectKeyboard = caps["canInjectKeyboard"].asBool(false);
            d.canInjectMouse = caps["canInjectMouse"].asBool(false);
            d.canLockScreen = caps["canLockScreen"].asBool(false);
        }
        list.push_back(d);
    }
    return core::Result<std::vector<DeviceModel>>::ok(list);
}

core::Result<void> KmsApiClient::lockDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + deviceId + "/lock");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to lock device");
}

core::Result<void> KmsApiClient::unlockDevice(const std::string& deviceId) {
    auto r = request("POST", "/api/v1/devices/" + deviceId + "/unlock");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to unlock device");
}

core::Result<void> KmsApiClient::deleteDevice(const std::string& deviceId) {
    auto r = request("DELETE", "/api/v1/devices/" + deviceId);
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to delete device");
}

core::Result<std::vector<UserModel>> KmsApiClient::fetchUsers() {
    auto r = request("GET", "/api/v1/users");
    if (r.statusCode != 200) {
        return core::Result<std::vector<UserModel>>::err("Failed to fetch users: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("users") && json["users"].isArray()) {
        items = json["users"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<UserModel>>::err("Expected array of users");
    }

    std::vector<UserModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        UserModel u;
        u.userId = item["userId"].asStringOr("");
        u.username = item["username"].asStringOr("");
        u.email = item["email"].asStringOr("");
        u.fullName = item["fullName"].asStringOr("");
        u.role = core::stringToRole(item["role"].asStringOr("Student"));
        u.department = item["department"].asStringOr("");
        u.courseCoordinator = item["courseCoordinator"].asStringOr("");
        u.registrationNumber = item["registrationNumber"].asStringOr("");
        u.assignedClassName = item["assignedClassName"].asStringOr("");
        u.assignedClassId = item["assignedClassId"].asStringOr("");
        u.macAddress = item["macAddress"].asStringOr("");
        u.ipOrHostname = item["ipOrHostname"].asStringOr("");
        u.isActive = item["isActive"].asBool(true);
        list.push_back(u);
    }
    return core::Result<std::vector<UserModel>>::ok(list);
}

core::Result<UserModel> KmsApiClient::createUser(const UserModel& user, const std::string& password) {
    core::json::Value body(core::json::Object{});
    body["username"] = user.username.empty() ? user.email : user.username;
    body["email"] = user.email;
    body["fullName"] = user.fullName;
    body["password"] = password;
    body["role"] = std::string(core::roleToString(user.role));
    body["department"] = user.department;
    body["courseCoordinator"] = user.courseCoordinator;
    body["registrationNumber"] = user.registrationNumber;
    body["assignedClassName"] = user.assignedClassName;
    body["assignedClassId"] = user.assignedClassId;
    body["macAddress"] = user.macAddress;
    body["ipOrHostname"] = user.ipOrHostname;

    auto r = request("POST", "/api/v1/users", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        auto errJson = core::json::Value::parse(r.body);
        std::string msg = errJson.isObject() && errJson.hasKey("error") ? errJson["error"].asString() : r.body;
        return core::Result<UserModel>::err(msg.empty() ? ("Failed to create user (HTTP " + std::to_string(r.statusCode) + ")") : msg);
    }
    auto json = core::json::Value::parse(r.body);
    UserModel res = user;
    if (json.isObject() && json.hasKey("userId")) res.userId = json["userId"].asString();
    return core::Result<UserModel>::ok(res);
}

core::Result<void> KmsApiClient::updateUser(const std::string& userId, const UserModel& user) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    body["fullName"] = user.fullName;
    body["department"] = user.department;
    body["courseCoordinator"] = user.courseCoordinator;
    body["registrationNumber"] = user.registrationNumber;
    body["assignedClassName"] = user.assignedClassName;
    body["assignedClassId"] = user.assignedClassId;
    body["macAddress"] = user.macAddress;
    body["ipOrHostname"] = user.ipOrHostname;

    auto r = request("PUT", "/api/v1/users/" + userId, body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to update user");
}

core::Result<void> KmsApiClient::deleteUser(const std::string& userId) {
    auto r = request("DELETE", "/api/v1/users/" + userId);
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to delete user");
}

core::Result<void> KmsApiClient::importUsersCsv(const std::string& csvContent) {
    core::json::Value body(core::json::Object{});
    body["csv"] = csvContent;
    auto r = request("POST", "/api/v1/users/import", body.serialize());
    return (r.statusCode == 200 || r.statusCode == 201) ? core::Result<void>::ok() : core::Result<void>::err("Failed to import CSV");
}

core::Result<std::vector<ClassModel>> KmsApiClient::fetchClasses() {
    auto r = request("GET", "/api/v1/classes");
    if (r.statusCode != 200) {
        return core::Result<std::vector<ClassModel>>::err("Failed to fetch classes: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("classes") && json["classes"].isArray()) {
        items = json["classes"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    } else {
        return core::Result<std::vector<ClassModel>>::err("Expected array of classes");
    }

    std::vector<ClassModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        ClassModel c;
        c.classId = item["classId"].asStringOr("");
        c.courseCode = item["courseCode"].asStringOr("");
        c.courseName = item["courseName"].asStringOr("");
        c.section = item["section"].asStringOr("");
        c.academicYear = item["academicYear"].asStringOr("");
        c.semester = item["semester"].asStringOr("");
        c.assignedFacultyId = item["assignedFacultyId"].asStringOr("");
        c.assignedFacultyEmail = item["assignedFacultyEmail"].asStringOr("");
        c.assignedFacultyName = item["assignedFacultyName"].asStringOr("");
        c.labRoom = item["labRoom"].asStringOr("");
        c.scheduleTiming = item["scheduleTiming"].asStringOr("");
        if (item.hasKey("enrolledStudentIds") && item["enrolledStudentIds"].isArray()) {
            for (const auto& s : item["enrolledStudentIds"].asArray()) {
                if (s.isString()) c.enrolledStudentIds.push_back(s.asString());
            }
        }
        list.push_back(c);
    }
    return core::Result<std::vector<ClassModel>>::ok(list);
}

core::Result<ClassModel> KmsApiClient::createClass(const ClassModel& cl) {
    core::json::Value body(core::json::Object{});
    body["courseCode"] = cl.courseCode;
    body["courseName"] = cl.courseName;
    body["section"] = cl.section;
    body["academicYear"] = cl.academicYear;
    body["semester"] = cl.semester;
    body["assignedFacultyId"] = cl.assignedFacultyId;
    body["assignedFacultyEmail"] = cl.assignedFacultyEmail;
    body["assignedFacultyName"] = cl.assignedFacultyName;
    body["labRoom"] = cl.labRoom;
    body["scheduleTiming"] = cl.scheduleTiming;

    auto r = request("POST", "/api/v1/classes", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<ClassModel>::err("Failed to create class: HTTP " + std::to_string(r.statusCode));
    }
    auto json = core::json::Value::parse(r.body);
    ClassModel res = cl;
    if (json.isObject() && json.hasKey("classId")) res.classId = json["classId"].asString();
    return core::Result<ClassModel>::ok(res);
}

core::Result<void> KmsApiClient::updateClass(const std::string& classId, const ClassModel& cl) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["courseCode"] = cl.courseCode;
    body["courseName"] = cl.courseName;
    body["section"] = cl.section;
    body["academicYear"] = cl.academicYear;
    body["semester"] = cl.semester;
    body["assignedFacultyId"] = cl.assignedFacultyId;
    body["assignedFacultyEmail"] = cl.assignedFacultyEmail;
    body["assignedFacultyName"] = cl.assignedFacultyName;
    body["labRoom"] = cl.labRoom;
    body["scheduleTiming"] = cl.scheduleTiming;

    auto r = request("PUT", "/api/v1/classes/" + classId, body.serialize());
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to update class");
}

core::Result<void> KmsApiClient::deleteClass(const std::string& classId) {
    auto r = request("DELETE", "/api/v1/classes/" + classId);
    return (r.statusCode == 200 || r.statusCode == 204) ? core::Result<void>::ok() : core::Result<void>::err("Failed to delete class");
}

core::Result<std::vector<SessionModel>> KmsApiClient::fetchSessions() {
    auto r = request("GET", "/api/v1/sessions");
    if (r.statusCode != 200) {
        return core::Result<std::vector<SessionModel>>::err("Failed to fetch sessions");
    }
    auto json = core::json::Value::parse(r.body);
    core::json::Array items;
    if (json.isObject() && json.hasKey("sessions") && json["sessions"].isArray()) {
        items = json["sessions"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    }
    std::vector<SessionModel> list;
    for (const auto& item : items) {
        if (!item.isObject()) continue;
        SessionModel s;
        s.sessionId = item["sessionId"].asStringOr("");
        s.classId = item["classId"].asStringOr("");
        s.courseCode = item["courseCode"].asStringOr("");
        s.courseName = item["courseName"].asStringOr("");
        s.section = item["section"].asStringOr("");
        s.facultyEmail = item["facultyEmail"].asStringOr("");
        s.status = item["status"].asStringOr("");
        s.startTime = item["startTime"].asStringOr("");
        list.push_back(s);
    }
    return core::Result<std::vector<SessionModel>>::ok(list);
}

core::Result<SessionModel> KmsApiClient::startSession(const std::string& classId, const std::string& title) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["title"] = title;
    auto r = request("POST", "/api/v1/sessions/start", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<SessionModel>::err("Failed to start session");
    }
    auto json = core::json::Value::parse(r.body);
    SessionModel s;
    s.sessionId = json["sessionId"].asStringOr("");
    s.classId = classId;
    return core::Result<SessionModel>::ok(s);
}

core::Result<void> KmsApiClient::endSession(const std::string& sessionId) {
    auto r = request("POST", "/api/v1/sessions/" + sessionId + "/end");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to end session");
}

core::Result<void> KmsApiClient::configureActiveTiming(const std::string& courseCode, const std::string& courseName, const std::string& section, const std::string& timing, const std::string& room, const std::string& facultyEmail, const std::string& facultyName) {
    core::json::Value body(core::json::Object{});
    body["courseCode"] = courseCode;
    body["courseName"] = courseName;
    body["section"] = section;
    body["timing"] = timing;
    body["room"] = room;
    body["facultyEmail"] = facultyEmail;
    body["facultyName"] = facultyName;
    auto r = request("POST", "/api/v1/sessions/timing", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to configure timing");
}

core::Result<std::vector<AuditModel>> KmsApiClient::fetchAuditLogs(size_t limit) {
    auto r = request("GET", "/api/v1/audit?limit=" + std::to_string(limit));
    if (r.statusCode != 200) {
        return core::Result<std::vector<AuditModel>>::err("Failed to fetch audit logs");
    }
    auto json = core::json::Value::parse(r.body);
    std::vector<AuditModel> list;
    core::json::Array items;
    if (json.isObject() && json.hasKey("auditLogs") && json["auditLogs"].isArray()) {
        items = json["auditLogs"].asArray();
    } else if (json.isObject() && json.hasKey("audit") && json["audit"].isArray()) {
        items = json["audit"].asArray();
    } else if (json.isArray()) {
        items = json.asArray();
    }

    for (const auto& item : items) {
        if (!item.isObject()) continue;
        AuditModel a;
        a.eventId = item["eventId"].asStringOr("");
        a.timestamp = item["timestamp"].asStringOr("");
        a.userId = item.hasKey("actorId") ? item["actorId"].asStringOr("") : item["userId"].asStringOr("");
        a.role = item.hasKey("actorRole") ? item["actorRole"].asStringOr("") : item["role"].asStringOr("");
        a.action = item["action"].asStringOr("");
        a.status = item.hasKey("outcome") ? item["outcome"].asStringOr("") : item["status"].asStringOr("");
        a.details = item["details"].asStringOr("");
        a.clientIp = item.hasKey("ipAddress") ? item["ipAddress"].asStringOr("") : item["clientIp"].asStringOr("");
        list.push_back(a);
    }
    return core::Result<std::vector<AuditModel>>::ok(list);
}

core::Result<void> KmsApiClient::remoteLockAll() {
    auto r = request("POST", "/api/v1/commands/lock-all");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to lock all workstations");
}

core::Result<void> KmsApiClient::remoteUnlockAll() {
    auto r = request("POST", "/api/v1/commands/unlock-all");
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to unlock all workstations");
}

core::Result<void> KmsApiClient::remoteSendMessage(const std::string& message, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["message"] = message;
    body["target"] = target;
    auto r = request("POST", "/api/v1/commands/send-message", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to send remote message");
}

core::Result<void> KmsApiClient::remoteOpenUrl(const std::string& url, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["url"] = url;
    body["target"] = target;
    auto r = request("POST", "/api/v1/commands/open-url", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to open remote URL");
}

core::Result<void> KmsApiClient::remotePowerAction(const std::string& action, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["action"] = action;
    body["target"] = target;
    auto r = request("POST", "/api/v1/commands/power", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to dispatch power command");
}

core::Result<void> KmsApiClient::remoteEnforceRules(const PolicyModel& rules) {
    core::json::Value body(core::json::Object{});
    body["lockScreens"] = rules.lockScreens;
    body["blockUsb"] = rules.blockUsb;
    body["restrictInternet"] = rules.restrictInternet;
    core::json::Value domArr(core::json::Array{});
    for (const auto& d : rules.allowedDomains) domArr.push_back(core::json::Value(d));
    body["allowedDomains"] = domArr;
    core::json::Value appArr(core::json::Array{});
    for (const auto& a : rules.blockedApps) appArr.push_back(core::json::Value(a));
    body["blockedApps"] = appArr;

    auto r = request("POST", "/api/v1/commands/enforce-rules", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to enforce policies");
}

core::Result<void> KmsApiClient::setStudentHandRaised(bool raised) {
    core::json::Value body(core::json::Object{});
    body["handRaised"] = raised;
    auto r = request("POST", "/api/v1/student/hand-raise", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to set hand raise status");
}

} // namespace kms::server::gui
