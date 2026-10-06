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
#include <fstream>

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
    setServerEndpoint(baseUrl, core::constants::DEFAULT_HTTP_PORT);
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
    m_serverPort = (port == 0) ? core::constants::DEFAULT_HTTP_PORT : port;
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

static std::string extractErrorMessage(const KmsApiClient::HttpResponseRaw& r) {
    auto errJson = core::json::Value::parse(r.body);
    if (errJson.isObject()) {
        if (errJson.hasKey("message") && errJson["message"].isString()) {
            return errJson["message"].asString();
        }
        if (errJson.hasKey("error") && errJson["error"].isString()) {
            return errJson["error"].asString();
        }
    }
    if (!r.body.empty() && r.body.size() < 256) {
        return r.body;
    }
    return "HTTP " + std::to_string(r.statusCode);
}

KmsApiClient::HttpResponseRaw KmsApiClient::request(const std::string& method, const std::string& path, const std::string& jsonBody) const {
    HttpResponseRaw res;
    core::networking::WinsockGuard::ensureInitialized();

    std::string host;
    uint16_t port = core::constants::DEFAULT_HTTP_PORT;
    std::string token;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        host = m_serverHost;
        port = m_serverPort;
        token = m_authToken;
    }

    std::string resolveHost = host.empty() ? "127.0.0.1" : host;
    std::string portStr = std::to_string(port);

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* addrResult = nullptr;
    int gaiRes = getaddrinfo(resolveHost.c_str(), portStr.c_str(), &hints, &addrResult);
    if (gaiRes != 0 || !addrResult) {
        res.statusCode = 0;
        res.body = "Unable to resolve server host: " + resolveHost;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
        return res;
    }

    socket_t sock = INVALID_SOCK;
    for (addrinfo* ptr = addrResult; ptr != nullptr; ptr = ptr->ai_next) {
        sock = socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol);
        if (sock == INVALID_SOCK) continue;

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

        if (connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) != SOCK_ERR) {
            break;
        }

        CLOSE_SOCK(sock);
        sock = INVALID_SOCK;
    }
    freeaddrinfo(addrResult);

    // Fallback: If connecting to server failed, probe the alternate standard port (8080 <-> 8443)
    if (sock == INVALID_SOCK && (port == 8080 || port == 8443)) {
        uint16_t altPort = (port == 8443) ? 8080 : ((port == 8080) ? 8443 : 0);
        if (altPort != 0) {
            std::string altPortStr = std::to_string(altPort);
            addrinfo* altResult = nullptr;
            if (getaddrinfo(resolveHost.c_str(), altPortStr.c_str(), &hints, &altResult) == 0 && altResult) {
                for (addrinfo* ptr = altResult; ptr != nullptr; ptr = ptr->ai_next) {
                    sock = socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol);
                    if (sock == INVALID_SOCK) continue;

#ifdef _WIN32
                    DWORD timeout = 2500;
                    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
                    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
                    struct timeval tv;
                    tv.tv_sec = 2;
                    tv.tv_usec = 500000;
                    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif

                    if (connect(sock, ptr->ai_addr, static_cast<int>(ptr->ai_addrlen)) != SOCK_ERR) {
                        port = altPort;
                        {
                            std::lock_guard<std::mutex> lock(m_mutex);
                            m_serverPort = altPort;
                        }
                        break;
                    }

                    CLOSE_SOCK(sock);
                    sock = INVALID_SOCK;
                }
                freeaddrinfo(altResult);
            }
        }
    }

    if (sock == INVALID_SOCK) {
        res.statusCode = 0;
        res.body = "Failed to connect to server at " + host + ":" + std::to_string(port);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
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
    const char* sendPtr = reqStr.c_str();
    size_t remaining = reqStr.size();
    bool sendOk = true;
    while (remaining > 0) {
        int sent = send(sock, sendPtr, static_cast<int>(remaining), 0);
        if (sent <= 0) {
            sendOk = false;
            break;
        }
        sendPtr += sent;
        remaining -= static_cast<size_t>(sent);
    }

    if (!sendOk) {
        CLOSE_SOCK(sock);
        res.statusCode = 0;
        res.body = "Failed to send request";
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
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
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverOnline = false;
            m_lastConnectionError = res.body;
        }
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

    std::string hLine;
    while (std::getline(hs, hLine)) {
        if (!hLine.empty() && hLine.back() == '\r') hLine.pop_back();
        size_t colon = hLine.find(':');
        if (colon != std::string::npos) {
            std::string k = hLine.substr(0, colon);
            std::string v = hLine.substr(colon + 1);
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            res.headers[k] = v;
        }
    }

    // Mark server as online on successful response
    if (res.statusCode > 0) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = true;
        m_lastConnectionError.clear();
    }

    return res;
}

core::Result<HealthModel> KmsApiClient::checkHealth() {
    auto r = request("GET", "/api/v1/health");
    if (r.statusCode != 200) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = false;
        m_lastConnectionError = r.body.empty() ? ("HTTP " + std::to_string(r.statusCode)) : r.body;
        return core::Result<HealthModel>::err(m_lastConnectionError);
    }
    auto json = core::json::Value::parse(r.body);
    if (!json.isObject()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = false;
        m_lastConnectionError = "Invalid JSON response from health endpoint";
        return core::Result<HealthModel>::err(m_lastConnectionError);
    }
    HealthModel h;
    h.status = json["status"].asStringOr("healthy");
    h.app = json["app"].asStringOr("");
    h.version = json["version"].asStringOr("");
    h.onlineDevices = json["onlineDevices"].asInt(0);
    h.activeSessions = json["activeSessions"].asInt(0);
    h.requiresSetup = json["requiresSetup"].asBool(false);
    
    // Mark server as online on successful health check
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_serverOnline = true;
        m_lastConnectionError.clear();
    }
    return core::Result<HealthModel>::ok(h);
}

bool KmsApiClient::isServerOnline() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverOnline;
}

std::string KmsApiClient::getLastConnectionError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastConnectionError;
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
    return core::Result<void>::err(extractErrorMessage(r));
}

core::Result<AuthModel> KmsApiClient::login(const std::string& emailOrUser, const std::string& password) {
    core::json::Value body(core::json::Object{});
    body["email"] = emailOrUser;
    body["password"] = password;

    auto r = request("POST", "/api/v1/auth/login", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<AuthModel>::err(extractErrorMessage(r));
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
    return core::Result<void>::err(extractErrorMessage(r));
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
        return core::Result<UserModel>::err(extractErrorMessage(r));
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

core::Result<void> KmsApiClient::changePasswordByEmail(const std::string& email, const std::string& oldPassword, const std::string& newPassword) {
    core::json::Value body(core::json::Object{});
    body["email"] = email;
    body["oldPassword"] = oldPassword;
    body["newPassword"] = newPassword;
    
    auto r = request("POST", "/api/v1/users/change-password-by-email", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<void>::err("Failed to change password: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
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

core::Result<ClassModel> KmsApiClient::getClassById(const std::string& classId) {
    auto allClasses = getAllClasses();
    if (!allClasses.isOk()) {
        return core::Result<ClassModel>::err(allClasses.error());
    }
    
    for (const auto& cl : allClasses.value()) {
        if (cl.classId == classId) {
            return core::Result<ClassModel>::ok(cl);
        }
    }
    return core::Result<ClassModel>::err("Class not found: " + classId);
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
    body["scheduleTiming"] = timing;
    body["room"] = room;
    body["labRoom"] = room;
    body["facultyEmail"] = facultyEmail;
    body["facultyName"] = facultyName;
    std::string classId = "CLS-" + courseCode + "-" + section;
    body["classId"] = classId;

    auto r = request("POST", "/api/v1/sessions/configure-timing", body.serialize());
    if (r.statusCode != 200) {
        // Fallback to legacy path if server only supports that
        r = request("POST", "/api/v1/sessions/timing", body.serialize());
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to configure timing: " + extractErrorMessage(r));
}

core::Result<std::vector<AuditModel>> KmsApiClient::fetchAuditLogs(size_t limit) {
    auto r = request("GET", "/api/v1/audit?limit=" + std::to_string(limit));
    if (r.statusCode != 200) {
        return core::Result<std::vector<AuditModel>>::err("Failed to fetch audit logs: " + extractErrorMessage(r));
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
    auto r = request("POST", "/api/v1/remote/lock-all");
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/lock-all");
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to lock all workstations: " + extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteUnlockAll() {
    auto r = request("POST", "/api/v1/remote/unlock-all");
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/unlock-all");
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to unlock all workstations: " + extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteSendMessage(const std::string& message, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["message"] = message;
    body["target"] = target;
    auto r = request("POST", "/api/v1/remote/message", body.serialize());
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/send-message", body.serialize());
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to send remote message: " + extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remoteOpenUrl(const std::string& url, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["url"] = url;
    body["target"] = target;
    auto r = request("POST", "/api/v1/remote/open-url", body.serialize());
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/open-url", body.serialize());
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to open remote URL: " + extractErrorMessage(r));
}

core::Result<void> KmsApiClient::remotePowerAction(const std::string& action, const std::string& target) {
    core::json::Value body(core::json::Object{});
    body["action"] = action;
    body["target"] = target;
    auto r = request("POST", "/api/v1/remote/power", body.serialize());
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/power", body.serialize());
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to dispatch power command: " + extractErrorMessage(r));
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

    auto r = request("POST", "/api/v1/remote/enforce-rules", body.serialize());
    if (r.statusCode != 200) {
        r = request("POST", "/api/v1/commands/enforce-rules", body.serialize());
    }
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to enforce policies: " + extractErrorMessage(r));
}

core::Result<void> KmsApiClient::setStudentHandRaised(bool raised) {
    core::json::Value body(core::json::Object{});
    body["raised"] = raised;
    body["handRaised"] = raised;
    auto r = request("POST", "/api/v1/student/hand-raise", body.serialize());
    return r.statusCode == 200 ? core::Result<void>::ok() : core::Result<void>::err("Failed to set hand raise status: " + extractErrorMessage(r));
}

KmsApiClient::ScreenFrameResult KmsApiClient::fetchScreenFrame(const std::string& macOrId, bool thumb, int64_t sinceMs) {
    ScreenFrameResult result;
    if (macOrId.empty()) return result;

    std::string path;
    std::string normMac = core::normalizeMac(macOrId);
    if (!normMac.empty()) {
        path = "/api/v1/devices/by-mac/" + normMac + "/screen";
    } else {
        path = "/api/v1/devices/" + macOrId + "/screen";
    }

    if (thumb) {
        path += "?thumb=320x180";
        if (sinceMs > 0) path += "&sinceMs=" + std::to_string(sinceMs);
    } else {
        if (sinceMs > 0) path += "?sinceMs=" + std::to_string(sinceMs);
    }

    auto r = request("GET", path);
    result.statusCode = r.statusCode;
    if (r.statusCode == 304) {
        result.timestampMs = sinceMs;
        return result;
    }
    if (r.statusCode == 200) {
        result.data.assign(r.body.begin(), r.body.end());
        if (r.headers.count("x-timestamp-ms")) {
            try {
                result.timestampMs = std::stoll(r.headers.at("x-timestamp-ms"));
            } catch (...) {}
        }
        if (result.data.size() >= 54 && result.data[0] == 'B' && result.data[1] == 'M') {
            int32_t w = *reinterpret_cast<const int32_t*>(result.data.data() + 18);
            int32_t h = *reinterpret_cast<const int32_t*>(result.data.data() + 22);
            result.width = w > 0 ? w : -w;
            result.height = h > 0 ? h : -h;
        } else {
            result.width = thumb ? 320 : 1280;
            result.height = thumb ? 180 : 720;
        }
    }
    return result;
}

// NEW METHODS - Added for GUI API migration

core::Result<std::vector<UserModel>> KmsApiClient::getUsersByRole(core::UserRole role) {
    std::string roleStr;
    if (role == core::UserRole::Admin) roleStr = "Admin";
    else if (role == core::UserRole::Faculty) roleStr = "Faculty";
    else if (role == core::UserRole::Student) roleStr = "Student";
    else roleStr = "Unknown";
    
    auto r = request("GET", "/api/v1/users?role=" + roleStr);
    if (r.statusCode != 200) {
        return core::Result<std::vector<UserModel>>::err("Failed to fetch users by role: " + extractErrorMessage(r));
    }
    
    std::vector<UserModel> users;
    auto json = core::json::Value::parse(r.body);
    if (json.isArray()) {
        const auto& arr = json.asArray();
        for (size_t i = 0; i < arr.size(); ++i) {
            UserModel u;
            const auto& obj = json[i];
            u.userId = obj.hasKey("userId") && obj["userId"].isString() ? obj["userId"].asString() : "";
            u.username = obj.hasKey("username") && obj["username"].isString() ? obj["username"].asString() : "";
            u.email = obj.hasKey("email") && obj["email"].isString() ? obj["email"].asString() : "";
            u.fullName = obj.hasKey("fullName") && obj["fullName"].isString() ? obj["fullName"].asString() : "";
            u.role = role;
            users.push_back(u);
        }
    }
    return core::Result<std::vector<UserModel>>::ok(users);
}

core::Result<UserModel> KmsApiClient::getUserById(const std::string& userId) {
    auto r = request("GET", "/api/v1/users/" + userId);
    if (r.statusCode != 200) {
        return core::Result<UserModel>::err("Failed to fetch user: " + extractErrorMessage(r));
    }
    
    UserModel u;
    auto json = core::json::Value::parse(r.body);
    if (json.isObject()) {
        u.userId = json.hasKey("userId") && json["userId"].isString() ? json["userId"].asString() : "";
        u.username = json.hasKey("username") && json["username"].isString() ? json["username"].asString() : "";
        u.email = json.hasKey("email") && json["email"].isString() ? json["email"].asString() : "";
        u.fullName = json.hasKey("fullName") && json["fullName"].isString() ? json["fullName"].asString() : "";
        std::string roleStr = json.hasKey("role") && json["role"].isString() ? json["role"].asString() : "Unknown";
        if (roleStr == "Admin") u.role = core::UserRole::Admin;
        else if (roleStr == "Faculty") u.role = core::UserRole::Faculty;
        else if (roleStr == "Student") u.role = core::UserRole::Student;
    }
    return core::Result<UserModel>::ok(u);
}

core::Result<UserModel> KmsApiClient::getUserByEmail(const std::string& email) {
    auto r = request("GET", "/api/v1/users/email/" + email);
    if (r.statusCode != 200) {
        return core::Result<UserModel>::err("Failed to fetch user: " + extractErrorMessage(r));
    }
    
    UserModel u;
    auto json = core::json::Value::parse(r.body);
    if (json.isObject()) {
        u.userId = json.hasKey("userId") && json["userId"].isString() ? json["userId"].asString() : "";
        u.username = json.hasKey("username") && json["username"].isString() ? json["username"].asString() : "";
        u.email = json.hasKey("email") && json["email"].isString() ? json["email"].asString() : "";
        u.fullName = json.hasKey("fullName") && json["fullName"].isString() ? json["fullName"].asString() : "";
    }
    return core::Result<UserModel>::ok(u);
}

core::Result<void> KmsApiClient::assignStudentToClass(const std::string& classId, const std::string& studentId) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["studentId"] = studentId;
    
    auto r = request("POST", "/api/v1/classes/" + classId + "/students", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to assign student to class: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<std::vector<DeviceModel>> KmsApiClient::getAllDevices() {
    return fetchDevices();
}

core::Result<void> KmsApiClient::registerOrUpdateDevice(const DeviceModel& device) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = device.deviceId;
    body["hostname"] = device.hostname;
    body["macAddress"] = device.macAddress;
    body["currentIp"] = device.currentIp;
    body["os"] = device.os;
    body["status"] = device.status;
    
    auto r = request("POST", "/api/v1/devices/register", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to register device: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::setDeviceStatus(const std::string& deviceId, core::DeviceStatus status) {
    core::json::Value body(core::json::Object{});
    std::string statusStr;
    if (status == core::DeviceStatus::Online) statusStr = "Online";
    else if (status == core::DeviceStatus::Offline) statusStr = "Offline";
    else if (status == core::DeviceStatus::Approved) statusStr = "Approved";
    else if (status == core::DeviceStatus::Disabled) statusStr = "Disabled";
    else statusStr = "Unknown";
    body["status"] = statusStr;
    
    auto r = request("PUT", "/api/v1/devices/" + deviceId + "/status", body.serialize());
    if (r.statusCode != 200) {
        return core::Result<void>::err("Failed to set device status: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<DeviceModel> KmsApiClient::getDevice(const std::string& deviceId) {
    auto allDevices = getAllDevices();
    if (!allDevices.isOk()) {
        return core::Result<DeviceModel>::err(allDevices.error());
    }
    
    for (const auto& dev : allDevices.value()) {
        if (dev.deviceId == deviceId) {
            return core::Result<DeviceModel>::ok(dev);
        }
    }
    return core::Result<DeviceModel>::err("Device not found: " + deviceId);
}

core::Result<void> KmsApiClient::updateDevice(const std::string& deviceId, const DeviceModel& device) {
    core::json::Value body(core::json::Object{});
    body["deviceId"] = device.deviceId;
    body["hostname"] = device.hostname;
    body["macAddress"] = device.macAddress;
    body["currentIp"] = device.currentIp;
    body["os"] = device.os;
    body["osVersion"] = device.osVersion;
    body["cpuArch"] = device.cpuArch;
    body["agentVersion"] = device.agentVersion;
    body["status"] = device.status;
    body["assignedSeat"] = device.assignedSeat;
    
    auto r = request("PUT", "/api/v1/devices/" + deviceId, body.serialize());
    if (r.statusCode != 200) {
        return core::Result<void>::err("Failed to update device: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<std::vector<ClassModel>> KmsApiClient::getAllClasses() {
    return fetchClasses();
}

core::Result<void> KmsApiClient::assignFacultyToClass(const std::string& classId, const std::string& facultyEmail, const std::string& facultyId, const std::string& facultyName) {
    core::json::Value body(core::json::Object{});
    body["classId"] = classId;
    body["facultyEmail"] = facultyEmail;
    body["facultyId"] = facultyId;
    body["facultyName"] = facultyName;
    
    auto r = request("POST", "/api/v1/classes/" + classId + "/faculty", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to assign faculty to class: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<std::vector<AuditModel>> KmsApiClient::getRecentEvents(size_t count) {
    return fetchAuditLogs(count);
}

core::Result<void> KmsApiClient::recordEvent(const std::string& userId, core::UserRole role, const std::string& action, const std::string& status, const std::string& details, const std::string& resourceId, const std::string& clientIp) {
    core::json::Value body(core::json::Object{});
    body["userId"] = userId;
    std::string roleStr;
    if (role == core::UserRole::Admin) roleStr = "Admin";
    else if (role == core::UserRole::Faculty) roleStr = "Faculty";
    else if (role == core::UserRole::Student) roleStr = "Student";
    else roleStr = "Unknown";
    body["role"] = roleStr;
    body["action"] = action;
    body["status"] = status;
    body["details"] = details;
    body["resourceId"] = resourceId;
    body["clientIp"] = clientIp;
    
    auto r = request("POST", "/api/v1/audit/events", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to record event: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::importFacultyCsv(const std::string& filePath) {
    // Read file
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<void>::err("Failed to open CSV file: " + filePath);
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    
    core::json::Value body(core::json::Object{});
    body["csv"] = content;
    
    auto r = request("POST", "/api/v1/import/faculty-csv", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to import faculty CSV: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

core::Result<void> KmsApiClient::importStudentsCsv(const std::string& filePath) {
    // Read file
    std::ifstream file(filePath);
    if (!file.is_open()) {
        return core::Result<void>::err("Failed to open CSV file: " + filePath);
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    
    core::json::Value body(core::json::Object{});
    body["csv"] = content;
    
    auto r = request("POST", "/api/v1/import/students-csv", body.serialize());
    if (r.statusCode != 200 && r.statusCode != 201) {
        return core::Result<void>::err("Failed to import students CSV: " + extractErrorMessage(r));
    }
    return core::Result<void>::ok();
}

} // namespace kms::server::gui
