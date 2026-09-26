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

#if defined(_WIN32) || defined(__APPLE__)
#include "apps/kms-server/gui/NativeDesktopApp.hpp"
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#include "apps/kms-server/gui/LinuxNativeApp.hpp"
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
                ownerAlive = true;
                CloseHandle(process);
            }
#else
            ownerAlive = (kill(static_cast<pid_t>(ownerPid), 0) == 0 || errno == EPERM);
#endif
        }
        if (ownerAlive) {
            KMS_LOG_ERROR("Another KMS server authority is already registered at " + m_authorityLockPath);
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

int ServerApplication::run(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // 0. Initialize VS Code-like multi-location directory hierarchy
    core::PathManager::instance().initializeEnvironment();
    core::Logger::instance().setLogFile(core::PathManager::instance().getServerLogFilePath());

    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO(std::string(core::constants::APP_LONG_NAME) + " - Server v" + std::string(core::constants::APP_VERSION));
    KMS_LOG_INFO("Operating Mode: Offline-First Private Campus Network");
    KMS_LOG_INFO("Multi-Location System Hierarchy Configured:");
    KMS_LOG_INFO("  [Binaries]   " + core::PathManager::instance().getBinDirectory());
    KMS_LOG_INFO("  [Database]   " + core::PathManager::instance().getDatabaseFilePath());
    KMS_LOG_INFO("  [Config]     " + core::PathManager::instance().getServerConfigFilePath());
    KMS_LOG_INFO("  [Logs]       " + core::PathManager::instance().getServerLogFilePath());
    KMS_LOG_INFO("  [Documents]  " + core::PathManager::instance().getUserDocumentsDirectory());
    KMS_LOG_INFO("=================================================");

    if (!acquireAuthorityLock()) {
        return 1;
    }

    // 1. Ensure Database Engine is initialized automatically
    (void)db::DatabaseManager::instance().initialize(core::PathManager::instance().getDatabaseFilePath());

    // 2. Load Server Configuration
    m_config = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());
    KMS_LOG_INFO("Configured HTTP Port: " + std::to_string(m_config.network.httpPort));

    // 3. Bind exactly the configured API port. A second port would create a
    // different endpoint and can split clients across server authorities.
    m_httpServer = std::make_unique<http::HttpServer>(
        m_config.network.bindAddress,
        m_config.network.httpPort,
        ""
    );
    api::ApiController::registerRoutes(m_httpServer->router());
    auto startRes = m_httpServer->start();
    if (!startRes.isOk()) {
        KMS_LOG_ERROR("KMS API failed to bind configured port " + std::to_string(m_config.network.httpPort) + ": " + startRes.error());
        releaseAuthorityLock();
        return 1;
    }
    KMS_LOG_INFO("HTTP REST API Server successfully listening on configured port " + std::to_string(m_config.network.httpPort));

    // 4. Auto-launch background workstation agent if present
    std::string agentExe = core::PathManager::instance().getAgentExecutablePath();
    if (fs::exists(agentExe)) {
#ifdef _WIN32
        ShellExecuteA(nullptr, "open", agentExe.c_str(), "--background", core::PathManager::instance().getBinDirectory().c_str(), SW_HIDE);
        KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#endif
    }

    m_running = true;

#if defined(_WIN32) || defined(__APPLE__)
    // Launch Native Desktop GUI window (Unified KMS client for Windows and macOS)
    int exitCode = gui::NativeDesktopApp::run(m_config.network.httpPort);
    shutdown();
    return exitCode;
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
    // Launch Native Linux GUI window (with headless fallback if no display)
    int exitCode = gui::LinuxNativeApp::run(m_config.network.httpPort);
    shutdown();
    return exitCode;
#else
    // Keep server running on non-Windows/non-macOS/non-Linux headless daemon
    while (m_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return 0;
#endif
}

void ServerApplication::shutdown() {
    if (m_running) {
        m_running = false;
    }
    if (m_httpServer && m_httpServer->isRunning()) {
        m_httpServer->stop();
    }
    releaseAuthorityLock();
    if (!m_running) {
        KMS_LOG_INFO("KMS Server shutting down gracefully.");
    }
}

} // namespace kms::server
