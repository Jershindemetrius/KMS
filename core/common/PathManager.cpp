#include "PathManager.hpp"
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#else
#include <unistd.h>
#include <sys/types.h>
#include <pwd.h>
#include <climits>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

namespace kms::core {

namespace fs = std::filesystem;

PathManager& PathManager::instance() {
    static PathManager s_instance;
    return s_instance;
}

PathManager::PathManager() {
    discoverPlatformPaths();
}

void PathManager::discoverPlatformPaths() {
#if defined(_WIN32)
    // 1. Executable / Binary Directory
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    fs::path exeFs(exePath);
    m_binDir = exeFs.parent_path().string();

    // 2. Local AppData (High-volume Data, Logs, Certs) -> %LOCALAPPDATA%\KMS
    wchar_t localApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp))) {
        fs::path baseLocal = fs::path(localApp) / "Karunya" / "KMS";
        m_dataDir = (baseLocal / "data").string();
        m_logsDir = (baseLocal / "logs").string();
        m_certsDir = (baseLocal / "certs").string();
    } else {
        m_dataDir = (exeFs.parent_path() / "data").string();
        m_logsDir = (exeFs.parent_path() / "logs").string();
        m_certsDir = (exeFs.parent_path() / "certs").string();
    }

    // 3. Roaming AppData (Config & Preferences) -> %APPDATA%\KMS\config
    wchar_t roamingApp[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, roamingApp))) {
        fs::path baseRoaming = fs::path(roamingApp) / "Karunya" / "KMS";
        m_configDir = (baseRoaming / "config").string();
    } else {
        m_configDir = (exeFs.parent_path() / "config").string();
    }

    // 4. User Documents -> %USERPROFILE%\Documents\KMS
    wchar_t docsPath[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYDOCUMENTS, nullptr, 0, docsPath))) {
        m_userDocsDir = (fs::path(docsPath) / "KMS").string();
    } else {
        m_userDocsDir = (exeFs.parent_path() / "documents").string();
    }

#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    std::string homeDir = home ? home : "/Users/Shared";

    char pathBuf[1024] = {0};
    uint32_t size = sizeof(pathBuf);
    if (_NSGetExecutablePath(pathBuf, &size) == 0) {
        char realPathBuf[PATH_MAX] = {0};
        if (realpath(pathBuf, realPathBuf)) {
            m_binDir = fs::path(realPathBuf).parent_path().string();
        } else {
            m_binDir = fs::path(pathBuf).parent_path().string();
        }
    } else {
        m_binDir = "/Applications/KMS.app/Contents/MacOS";
    }

    m_dataDir = homeDir + "/Library/Application Support/KMS/data";
    m_configDir = homeDir + "/Library/Preferences/KMS";
    m_logsDir = homeDir + "/Library/Logs/KMS";
    m_certsDir = homeDir + "/Library/Application Support/KMS/certs";
    m_userDocsDir = homeDir + "/Documents/KMS";

#else // Linux / Unix
    const char* home = std::getenv("HOME");
    std::string homeDir = home ? home : "/tmp";

    const char* xdgData = std::getenv("XDG_DATA_HOME");
    std::string baseData = (xdgData && strlen(xdgData) > 0) ? xdgData : (homeDir + "/.local/share");

    const char* xdgConfig = std::getenv("XDG_CONFIG_HOME");
    std::string baseConfig = (xdgConfig && strlen(xdgConfig) > 0) ? xdgConfig : (homeDir + "/.config");

    m_binDir = baseData + "/kms/bin";
    // Prefer exe-relative bin dir via /proc/self/exe; fall back to XDG default above.
    {
        char exeBuf[PATH_MAX] = {0};
        ssize_t exeLen = readlink("/proc/self/exe", exeBuf, sizeof(exeBuf) - 1);
        if (exeLen > 0) {
            exeBuf[exeLen] = '\0';
            fs::path exePath(exeBuf);
            if (!exePath.parent_path().empty()) {
                m_binDir = exePath.parent_path().string();
            }
        }
    }
    m_dataDir = baseData + "/kms/data";
    m_configDir = baseConfig + "/kms";
    m_logsDir = baseData + "/kms/logs";
    m_certsDir = baseData + "/kms/certs";
    m_userDocsDir = homeDir + "/Documents/KMS";
#endif
}

std::string PathManager::getBinDirectory() const { return m_binDir; }
std::string PathManager::getServerExecutablePath() const {
#if defined(_WIN32)
    fs::path p = fs::path(m_binDir) / "kms-server.exe";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-server" / "kms-server.exe";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#else
    fs::path p = fs::path(m_binDir) / "kms-server";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-server" / "kms-server";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#endif
}

std::string PathManager::getConsoleExecutablePath() const {
#if defined(_WIN32)
    fs::path p = fs::path(m_binDir) / "kms-console.exe";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-console" / "kms-console.exe";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#else
    fs::path p = fs::path(m_binDir) / "kms-console";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-console" / "kms-console";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#endif
}

std::string PathManager::getAgentExecutablePath() const {
#if defined(_WIN32)
    fs::path p = fs::path(m_binDir) / "kms-agent.exe";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-agent" / "kms-agent.exe";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#else
    fs::path p = fs::path(m_binDir) / "kms-agent";
    if (fs::exists(p)) return p.string();
    fs::path pSibling = fs::path(m_binDir).parent_path() / "kms-agent" / "kms-agent";
    if (fs::exists(pSibling)) return pSibling.string();
    return p.string();
#endif
}

std::string PathManager::getCertGenExecutablePath() const {
#if defined(_WIN32)
    return (fs::path(m_binDir) / "kms-certgen.exe").string();
#else
    return (fs::path(m_binDir) / "kms-certgen").string();
#endif
}

std::string PathManager::getDataDirectory() const { return m_dataDir; }

void PathManager::setRole(const std::string& role, const std::string& primaryUrl) {
    if (role == "viewer") {
        setViewerMode(true, primaryUrl);
    } else {
        setViewerMode(false, "");
    }
}

std::string PathManager::getRole() const {
    return m_isViewerMode ? "viewer" : "primary";
}

bool PathManager::isPrimaryRole() const noexcept {
    return !m_isViewerMode;
}

void PathManager::setViewerMode(bool isViewer, const std::string& primaryUrl) {
    m_isViewerMode = isViewer;
    if (!primaryUrl.empty()) {
        std::string clean = primaryUrl;
        if (clean.rfind("primary:", 0) == 0) {
            clean = clean.substr(8);
        }
        if (clean.rfind("http://", 0) != 0 && clean.rfind("https://", 0) != 0) {
            clean = "http://" + clean;
        }
        m_primaryServerUrl = clean;
    }
}

bool PathManager::isViewerMode() const noexcept {
    return m_isViewerMode;
}

std::string PathManager::getPrimaryServerUrl() const {
    return m_primaryServerUrl;
}

std::string PathManager::getDatabaseFilePath() const {
    if (m_isViewerMode) {
        return m_primaryServerUrl;
    }

#if defined(_WIN32)
    char* roleBuf = nullptr;
    size_t rsz = 0;
    if (_dupenv_s(&roleBuf, &rsz, "KMS_SERVER_ROLE") == 0 && roleBuf != nullptr) {
        std::string role(roleBuf);
        free(roleBuf);
        if (role == "viewer") {
            return m_primaryServerUrl;
        }
    }
    char* buf = nullptr;
    size_t sz = 0;
    if (_dupenv_s(&buf, &sz, "KMS_DATABASE_PATH") == 0 && buf != nullptr) {
        std::string envPath(buf);
        free(buf);
        if (!envPath.empty()) {
            return envPath;
        }
    }
    char* dataDirBuf = nullptr;
    if (_dupenv_s(&dataDirBuf, &sz, "KMS_SERVER_DATA_DIR") == 0 && dataDirBuf != nullptr) {
        std::string envDataDir(dataDirBuf);
        free(dataDirBuf);
        if (!envDataDir.empty()) {
            return (fs::path(envDataDir) / "kms_database.json").string();
        }
    }
#else
    const char* envRole = std::getenv("KMS_SERVER_ROLE");
    if (envRole && std::strcmp(envRole, "viewer") == 0) {
        return m_primaryServerUrl;
    }
    const char* env = std::getenv("KMS_DATABASE_PATH");
    if (env && strlen(env) > 0) {
        return std::string(env);
    }
    const char* envDataDir = std::getenv("KMS_SERVER_DATA_DIR");
    if (envDataDir && strlen(envDataDir) > 0) {
        return (fs::path(envDataDir) / "kms_database.json").string();
    }
#endif

    // Authoritative server database path owned by server data installation
    return (fs::path(m_dataDir) / "kms_database.json").string();
}

std::string PathManager::getConfigDirectory() const { return m_configDir; }
std::string PathManager::getServerConfigFilePath() const {
    return (fs::path(m_configDir) / "server_config.json").string();
}

std::string PathManager::getConsoleConfigFilePath() const {
    return (fs::path(m_configDir) / "console_config.json").string();
}

std::string PathManager::getUserPreferencesFilePath() const {
    return (fs::path(m_configDir) / "user_preferences.json").string();
}

std::string PathManager::getLogsDirectory() const { return m_logsDir; }
std::string PathManager::getServerLogFilePath() const {
    return (fs::path(m_logsDir) / "kms_server.log").string();
}

std::string PathManager::getAgentLogFilePath() const {
    return (fs::path(m_logsDir) / "kms_agent.log").string();
}

std::string PathManager::getCertsDirectory() const { return m_certsDir; }

std::string PathManager::getUserDocumentsDirectory() const { return m_userDocsDir; }
std::string PathManager::getExportsDirectory() const {
    return (fs::path(m_userDocsDir) / "Exports").string();
}

std::string PathManager::getImportsDirectory() const {
    return (fs::path(m_userDocsDir) / "Imports").string();
}

std::string PathManager::getBackupsDirectory() const {
    return (fs::path(m_userDocsDir) / "Backups").string();
}

void PathManager::initializeEnvironment() {
    // Viewers have no local DB and skip environment directory initialization
    if (isViewerMode()) {
        KMS_LOG_INFO("PathManager: Viewer role active - skipping environment directory initialization.");
        return;
    }

    try {
        fs::create_directories(m_dataDir);
        fs::create_directories(m_configDir);
        fs::create_directories(m_logsDir);
        fs::create_directories(m_certsDir);
        fs::create_directories(getExportsDirectory());
        fs::create_directories(getImportsDirectory());
        fs::create_directories(getBackupsDirectory());

        seedDefaultConfigIfMissing();
        seedSampleImportTemplates();
    } catch (const std::exception& e) {
        KMS_LOG_ERROR("Failed to initialize environment directories or seed files: " + std::string(e.what()));
    } catch (...) {
        KMS_LOG_ERROR("Unknown error occurred while initializing environment directories.");
    }
}

void PathManager::seedDefaultConfigIfMissing() {
    std::string configPath = getServerConfigFilePath();
    if (!fs::exists(configPath)) {
        try {
            std::ofstream out(configPath);
            out << "{\n"
                << "  \"server\": {\n"
                << "    \"name\": \"Karunya Monitoring System Server\",\n"
                << "    \"environment\": \"Campus-Production\",\n"
                << "    \"version\": \"1.0.0\"\n"
                << "  },\n"
                << "  \"network\": {\n"
                << "    \"bindAddress\": \"0.0.0.0\",\n"
                << "    \"httpPort\": " << core::constants::DEFAULT_HTTP_PORT << ",\n"
                << "    \"httpsPort\": " << core::constants::DEFAULT_HTTPS_PORT << "\n"
                << "  },\n"
                << "  \"database\": {\n"
                << "    \"storageBackend\": \"postgres\",\n"
                << "    \"host\": \"127.0.0.1\",\n"
                << "    \"port\": 5432,\n"
                << "    \"dbName\": \"kms_db\",\n"
                << "    \"user\": \"postgres\",\n"
                << "    \"password\": \"Zanvis@2026\",\n"
                << "    \"filePath\": \"" << getDatabaseFilePath() << "\"\n"
                << "  },\n"
                << "  \"monitoring\": {\n"
                << "    \"maxFocusFps\": 30,\n"
                << "    \"heartbeatTimeoutSeconds\": 15,\n"
                << "    \"maxConcurrentDevices\": 120\n"
                << "  }\n"
                << "}\n";
        } catch (...) {}
    }
}

void PathManager::seedSampleImportTemplates() {
    std::string importsDir = getImportsDirectory();

    // 1. Faculty CSV Template
    std::string facultyCsv = (fs::path(importsDir) / "faculty_import_template.csv").string();
    if (!fs::exists(facultyCsv)) {
        try {
            std::ofstream out(facultyCsv);
            out << "Email,FullName,Department,EmployeeId,CourseCoordinator\n"
                << "faculty1@karunya.edu,Dr. Samuel Rajesh,Computer Science & Engineering,FAC-0101,CS3001\n"
                << "faculty2@karunya.edu,Dr. Grace Anitha,Information Technology,FAC-0102,IT3002\n";
        } catch (...) {}
    }

    // 2. Student CSV Template
    std::string studentCsv = (fs::path(importsDir) / "student_import_template.csv").string();
    if (!fs::exists(studentCsv)) {
        try {
            std::ofstream out(studentCsv);
            out << "Email,FullName,Department,RegistrationNumber,AssignedClassId,DOBPassword\n"
                << "ur24cs001@karunya.edu,Alex Joshua,Computer Science & Engineering,UR24CS001,CS3001-A,2005-04-12\n"
                << "ur24cs002@karunya.edu,Benita Sharon,Computer Science & Engineering,UR24CS002,CS3001-A,2005-08-23\n";
        } catch (...) {}
    }
}

} // namespace kms::core
