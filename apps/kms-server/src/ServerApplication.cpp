#include "ServerApplication.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/services/MasterDiscoveryBroadcaster.hpp"
#include "apps/kms-server/services/PeerSyncService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include "apps/kms-server/gui/NativeDesktopApp.hpp"
#elif defined(__APPLE__)
#include "apps/kms-server/gui/MacOSNativeApp.hpp"
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#include "apps/kms-server/gui/LinuxNativeApp.hpp"
#endif

namespace kms::server {

namespace fs = std::filesystem;

ServerApplication::ServerApplication() = default;
ServerApplication::~ServerApplication() {
    shutdown();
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

    // 1. Ensure Database Engine is initialized automatically
    (void)db::DatabaseManager::instance().initialize(core::PathManager::instance().getDatabaseFilePath());

    // 2. Load Server Configuration
    m_config = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());
    KMS_LOG_INFO("Configured HTTP Port: " + std::to_string(m_config.network.httpPort));

    // 3. Initialize Embedded HTTP & REST Server with port retry fallback
    uint16_t primaryPort = m_config.network.httpPort;
    bool started = false;
    for (uint16_t offset = 0; offset < 10; ++offset) {
        uint16_t portToTry = primaryPort + offset;
        m_httpServer = std::make_unique<http::HttpServer>(
            m_config.network.bindAddress,
            portToTry,
            m_config.portal.staticAssetsPath
        );
        api::ApiController::registerRoutes(m_httpServer->router());
        auto startRes = m_httpServer->start();
        if (startRes.isOk()) {
            m_config.network.httpPort = portToTry;
            started = true;
            KMS_LOG_INFO("HTTP REST API Server successfully listening on port " + std::to_string(portToTry));
            break;
        } else {
            KMS_LOG_WARN("Port " + std::to_string(portToTry) + " busy or unavailable, trying next port...");
        }
    }

    if (!started) {
        KMS_LOG_ERROR("Could not bind HTTP server on ports " + std::to_string(primaryPort) + "-" + std::to_string(primaryPort + 9) + ". Continuing with Native Desktop Interface.");
    }

    // 4. Start Master UDP Discovery Broadcaster & Peer-to-Peer Sync Engine for Campus LAN & Wi-Fi
    services::MasterDiscoveryBroadcaster::instance().start(m_config.network.httpPort, m_config.network.discoveryPort);
    if (!m_config.network.syncToken.empty()) {
        services::PeerSyncService::instance().setSyncToken(m_config.network.syncToken);
    } else {
        services::PeerSyncService::instance().ensureSyncTokenInitialized();
    }
    services::PeerSyncService::instance().start(m_config.network.httpPort, m_config.network.discoveryPort);

    // 5. Auto-launch background workstation agent if present
    std::string agentExe = core::PathManager::instance().getAgentExecutablePath();
    if (fs::exists(agentExe)) {
#ifdef _WIN32
        ShellExecuteA(nullptr, "open", agentExe.c_str(), "--background", core::PathManager::instance().getBinDirectory().c_str(), SW_HIDE);
        KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#endif
    }

    m_running = true;

#ifdef _WIN32
    // Launch Native Win32 Desktop GUI window
    int exitCode = gui::NativeDesktopApp::run(GetModuleHandle(nullptr), SW_SHOWNORMAL);
    shutdown();
    return exitCode;
#elif defined(__APPLE__)
    // Launch Native macOS Cocoa Desktop GUI window
    int exitCode = gui::MacOSNativeApp::run(m_config.network.httpPort);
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
    if (!m_running) return;

    m_running = false;
    services::PeerSyncService::instance().stop();
    services::MasterDiscoveryBroadcaster::instance().stop();
    if (m_httpServer) {
        m_httpServer->stop();
    }
    KMS_LOG_INFO("KMS Server shutting down gracefully.");
}

} // namespace kms::server
