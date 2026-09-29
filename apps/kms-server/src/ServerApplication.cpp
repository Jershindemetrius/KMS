#define _CRT_SECURE_NO_WARNINGS
#include "ServerApplication.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cerrno>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <csignal>
#include <unistd.h>
#endif

#ifndef KMS_TEST_NO_GUI
#if defined(_WIN32) || defined(__APPLE__)
#include "apps/kms-server/gui/NativeDesktopApp.hpp"
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#include "apps/kms-server/gui/LinuxNativeApp.hpp"
#endif
#endif

namespace kms::server {

namespace fs = std::filesystem;

ServerApplication::ServerApplication() = default;
ServerApplication::~ServerApplication() {
    shutdown();
}

bool ServerApplication::acquireAuthorityLock() {
    fs::path databasePath = core::PathManager::instance().getDatabaseFilePath();
    m_authorityLockPath = (databasePath.parent_path() / "kms-server.authority.lock").string();
    std::error_code error;
    if (fs::exists(m_authorityLockPath)) {
        std::ifstream ownerFile(fs::path(m_authorityLockPath) / "owner.pid");
        unsigned long long ownerPid = 0;
        ownerFile >> ownerPid;
        bool ownerAlive = false;
        if (ownerPid != 0) {
#ifdef _WIN32
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(ownerPid));
            if (process) {
                DWORD exitCode = 0;
                if (GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE) {
                    char procPath[MAX_PATH] = {0};
                    DWORD size = MAX_PATH;
                    if (QueryFullProcessImageNameA(process, 0, procPath, &size)) {
                        std::string name(procPath);
                        if (name.find("kms-server") != std::string::npos) {
                            ownerAlive = true;
                        }
                    } else {
                        ownerAlive = true;
                    }
                }
                CloseHandle(process);
            }
#else
            if (kill(static_cast<pid_t>(ownerPid), 0) == 0 || errno == EPERM) {
                std::string cmdlinePath = "/proc/" + std::to_string(ownerPid) + "/cmdline";
                std::ifstream cmdline(cmdlinePath);
                if (cmdline.is_open()) {
                    std::string line;
                    std::getline(cmdline, line);
                    if (line.find("kms-server") != std::string::npos) {
                        ownerAlive = true;
                    }
                } else {
                    ownerAlive = true;
                }
            }
#endif
        }
        if (ownerAlive) {
            KMS_LOG_ERROR("Another active KMS server authority is running at " + m_authorityLockPath + " (PID " + std::to_string(ownerPid) + ")");
            return false;
        }
        fs::remove_all(m_authorityLockPath, error);
        if (error) {
            KMS_LOG_ERROR("Unable to remove stale KMS authority lock: " + error.message());
            return false;
        }
    }

    if (!fs::create_directory(m_authorityLockPath, error)) {
        KMS_LOG_ERROR("Unable to acquire KMS server authority lock " + m_authorityLockPath + ": " + error.message());
        return false;
    }

    m_authorityLockHeld = true;
    std::ofstream ownerFile(fs::path(m_authorityLockPath) / "owner.pid", std::ios::trunc);
#ifdef _WIN32
    ownerFile << static_cast<unsigned long long>(GetCurrentProcessId());
#else
    ownerFile << static_cast<unsigned long long>(getpid());
#endif
    return true;
}

void ServerApplication::releaseAuthorityLock() {
    if (!m_authorityLockHeld) return;

    std::error_code error;
    fs::remove_all(m_authorityLockPath, error);
    if (error) {
        KMS_LOG_WARN("Unable to release KMS server authority lock: " + error.message());
    }
    m_authorityLockHeld = false;
}

bool ServerApplication::start(const config::ServerConfig* customConfig, bool launchGui) {
    if (m_running) return true;

    // 0. PathManager initialization
    core::PathManager::instance().initializeEnvironment();
    core::Logger::instance().setLogFile(core::PathManager::instance().getServerLogFilePath());

    // 1. ServerConfig loading
    if (customConfig) {
        m_config = *customConfig;
    } else {
        m_config = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());
    }

    std::string dbPath = core::PathManager::instance().getDatabaseFilePath();
    std::string apiEndpoint = m_config.network.bindAddress + ":" + std::to_string(m_config.network.httpPort);

    // Rule 21 Mandatory Startup Logging
    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO("KMS SERVER STARTING");
    KMS_LOG_INFO("Authority:");
    KMS_LOG_INFO("  THIS INSTANCE");
    KMS_LOG_INFO("Database:");
    KMS_LOG_INFO("  " + dbPath);
    KMS_LOG_INFO("API:");
    KMS_LOG_INFO("  " + apiEndpoint);
    KMS_LOG_INFO("Peer Sync:");
    KMS_LOG_INFO("  DISABLED / REMOVED");
    KMS_LOG_INFO("Master Discovery:");
    KMS_LOG_INFO("  DISABLED / REMOVED");
    KMS_LOG_INFO("Web Dashboard:");
    KMS_LOG_INFO("  DISABLED / REMOVED");
    KMS_LOG_INFO("=================================================");

    // 2. Server Authority Lock Acquisition
    if (!acquireAuthorityLock()) {
        KMS_LOG_ERROR("KMS Server Authority lock acquisition failed. Aborting startup.");
        return false;
    }

    // 3. DatabaseManager initialization (Single Authoritative Database)
    (void)db::DatabaseManager::instance().initialize(dbPath);

    // 4. Embedded Authoritative HTTP REST API Server
    uint16_t effectivePort = m_config.network.enableTls ? m_config.network.httpsPort : m_config.network.httpPort;
    m_httpServer = std::make_unique<http::HttpServer>(
        m_config.network.bindAddress,
        effectivePort,
        m_config.network.enableTls,
        m_config.network.tlsCertPath,
        m_config.network.tlsKeyPath
    );
    api::ApiController::registerRoutes(m_httpServer->router());
    auto startRes = m_httpServer->start();
    if (!startRes.isOk()) {
        KMS_LOG_ERROR("KMS API failed to bind configured port " + std::to_string(effectivePort) + ": " + startRes.error());
        shutdown();
        return false;
    }
    KMS_LOG_INFO("REST API Server successfully listening on configured port " + std::to_string(effectivePort) + (m_config.network.enableTls ? " (HTTPS/TLS)" : " (HTTP)"));

    // 5. Auto-launch background workstation agent if present
    std::string agentExe = core::PathManager::instance().getAgentExecutablePath();
    if (fs::exists(agentExe)) {
#ifdef _WIN32
        std::string quotedExe = "\"" + agentExe + "\"";
        std::string binDir = core::PathManager::instance().getBinDirectory();
        ShellExecuteA(nullptr, "open", quotedExe.c_str(), "--background", binDir.c_str(), SW_HIDE);
        KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#endif
    }

    m_running = true;

    // 6. Native GUI Client (Connects to configured API)
    if (launchGui) {
#ifndef KMS_TEST_NO_GUI
#if defined(_WIN32) || defined(__APPLE__)
        int exitCode = gui::NativeDesktopApp::run(m_config.network.httpPort);
        shutdown();
        (void)exitCode;
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
        int exitCode = gui::LinuxNativeApp::run(m_config.network.httpPort);
        shutdown();
        (void)exitCode;
#endif
#endif
    }

    return true;
}

int ServerApplication::run(int argc, char* argv[]) {
    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--headless" || std::string_view(argv[i]) == "--no-gui") {
            headless = true;
        }
    }

    if (!start(nullptr, !headless)) {
        return 1;
    }

    if (headless) {
        KMS_LOG_INFO("KMS Server running in headless background mode.");
        while (m_running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        shutdown();
    }
    return 0;
}

void ServerApplication::shutdown() {
    if (!m_running && !m_authorityLockHeld) return;

    m_running = false;
    if (m_httpServer && m_httpServer->isRunning()) {
        m_httpServer->stop();
    }
    releaseAuthorityLock();
    KMS_LOG_INFO("KMS Server shutting down gracefully.");
}

} // namespace kms::server
