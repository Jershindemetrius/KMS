#define _CRT_SECURE_NO_WARNINGS
#include "ServerApplication.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/gui/KmsApiClient.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include "core/discovery/DiscoveryPacket.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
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

static std::string resolvePrimaryLanIp() {
    if (const char* envIp = std::getenv("KMS_SERVER_LAN_IP")) {
        if (envIp && std::strlen(envIp) > 0) return std::string(envIp);
    }
    if (const char* envHost = std::getenv("KMS_SERVER_HOST")) {
        if (envHost && std::string(envHost) != "0.0.0.0" && std::string(envHost) != "127.0.0.1") {
            return std::string(envHost);
        }
    }

    core::networking::WinsockGuard::ensureInitialized();

    // 1. Outbound routing socket inspection to discover real LAN adapter IP
    socket_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s != INVALID_SOCK) {
        sockaddr_in probe{};
        probe.sin_family = AF_INET;
        probe.sin_port = htons(53);
        inet_pton(AF_INET, "8.8.8.8", &probe.sin_addr);
        if (connect(s, reinterpret_cast<sockaddr*>(&probe), sizeof(probe)) != SOCKET_ERROR) {
            sockaddr_in local{};
#ifdef _WIN32
            int len = sizeof(local);
#else
            socklen_t len = sizeof(local);
#endif
            if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) != SOCKET_ERROR) {
                char ipBuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &local.sin_addr, ipBuf, sizeof(ipBuf));
                CLOSE_SOCK(s);
                std::string ip(ipBuf);
                if (!ip.empty() && ip != "0.0.0.0" && ip != "127.0.0.1") {
                    return ip;
                }
            }
        }
        CLOSE_SOCK(s);
    }

    // 2. Local adapter enumeration fallback
    char hostname[256] = {0};
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(hostname, nullptr, &hints, &res) == 0 && res) {
            for (auto* ptr = res; ptr != nullptr; ptr = ptr->ai_next) {
                auto* ipv4 = reinterpret_cast<sockaddr_in*>(ptr->ai_addr);
                char ipBuf[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &ipv4->sin_addr, ipBuf, sizeof(ipBuf));
                std::string ip(ipBuf);
                if (!ip.empty() && ip != "127.0.0.1" && ip.find("169.254.") != 0) {
                    freeaddrinfo(res);
                    return ip;
                }
            }
            freeaddrinfo(res);
        }
    }
    return "127.0.0.1";
}

void ServerApplication::startBeacon() {
    if (m_beaconRunning) return;
    m_beaconRunning = true;
    m_beaconThread = std::make_unique<std::thread>([this]() {
        core::networking::WinsockGuard::ensureInitialized();
        socket_t sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCK) return;

        int opt = 1;
#ifdef _WIN32
        setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
        setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &opt, sizeof(opt));
#endif
        sockaddr_in broadcastAddr{};
        broadcastAddr.sin_family = AF_INET;
        broadcastAddr.sin_port = htons(core::constants::UDP_BEACON_PORT);
        broadcastAddr.sin_addr.s_addr = INADDR_BROADCAST;

        std::string lanIp = (m_config.network.bindAddress != "0.0.0.0" && m_config.network.bindAddress != "127.0.0.1")
            ? m_config.network.bindAddress : resolvePrimaryLanIp();

        char hostBuf[256] = {0};
        std::string hostName = "kms-primary";
        if (gethostname(hostBuf, sizeof(hostBuf)) == 0 && hostBuf[0] != '\0') {
            hostName = std::string(hostBuf);
        }

        KMS_LOG_INFO("UDP Beacon 5353 actively broadcasting LAN endpoint: " + lanIp + ":" + std::to_string(m_config.network.httpPort));

        while (m_beaconRunning) {
            core::discovery::DiscoveryBroadcastPayload payload;
            payload.serverHostname = hostName;
            payload.ipAddress = lanIp;
            payload.httpPort = m_config.network.httpPort;
            payload.httpsPort = m_config.network.httpsPort;
            payload.wssPort = m_config.network.wssPort;
            payload.enableTls = m_config.network.enableTls;
            payload.port = m_config.network.enableTls ? m_config.network.httpsPort : m_config.network.httpPort;
            payload.serverVersion = std::string(core::constants::APP_VERSION);
            payload.dbVersion = db::DatabaseManager::instance().getDatabaseVersion();
            payload.timestampEpochMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();

            std::string serialized = payload.serialize();
            sendto(sock, serialized.data(), static_cast<int>(serialized.size()), 0,
                   reinterpret_cast<sockaddr*>(&broadcastAddr), sizeof(broadcastAddr));

            for (int i = 0; i < 20 && m_beaconRunning; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
        CLOSE_SOCK(sock);
    });
}

void ServerApplication::stopBeacon() {
    if (!m_beaconRunning) return;
    m_beaconRunning = false;
    if (m_beaconThread && m_beaconThread->joinable()) {
        m_beaconThread->join();
    }
    m_beaconThread.reset();
}

bool ServerApplication::start(const config::ServerConfig* customConfig, bool launchGui) {
    if (m_running) return true;

    // 1. ServerConfig loading
    if (customConfig) {
        m_config = *customConfig;
    } else {
        m_config = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());
    }

    // 1b. Role configuration: Primary vs Viewer
    if (m_config.isViewer()) {
        std::string primaryUrl = "http://" + m_config.primaryHost + ":" + std::to_string(m_config.primaryPort);
        core::PathManager::instance().setRole("viewer", primaryUrl);
    } else {
        core::PathManager::instance().setRole("primary", "");
    }

    // 0. PathManager initialization (skips environment creation in viewer mode)
    core::PathManager::instance().initializeEnvironment();
    core::Logger::instance().setLogFile(core::PathManager::instance().getServerLogFilePath());

    // Handle Viewer mode: lab PC has no local DB, all via KmsApiClient -> Primary IP (local lock skipped)
    if (m_config.isViewer()) {
        std::string primaryUrl = "http://" + m_config.primaryHost + ":" + std::to_string(m_config.primaryPort);
        core::PathManager::instance().setViewerMode(true, primaryUrl);
        gui::KmsApiClient::instance().setServerEndpoint(m_config.primaryHost, m_config.primaryPort);

        KMS_LOG_INFO("=================================================");
        KMS_LOG_INFO("KMS SERVER STARTING [VIEWER MODE]");
        KMS_LOG_INFO("Authority:");
        KMS_LOG_INFO("  PRIMARY INSTANCE @ " + m_config.primaryHost + ":" + std::to_string(m_config.primaryPort));
        KMS_LOG_INFO("Database:");
        KMS_LOG_INFO("  NONE (No local kms_database.json writes - all via KmsApiClient)");
        KMS_LOG_INFO("Lock:");
        KMS_LOG_INFO("  SKIPPED (Viewer mode does not hold authority lock)");
        KMS_LOG_INFO("=================================================");

        m_running = true;

        if (launchGui) {
#ifndef KMS_TEST_NO_GUI
#if defined(_WIN32) || defined(__APPLE__)
            int exitCode = gui::NativeDesktopApp::run(m_config.primaryPort);
            shutdown();
            (void)exitCode;
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
            int exitCode = gui::LinuxNativeApp::run(m_config.primaryPort);
            shutdown();
            (void)exitCode;
#endif
#endif
        }
        return true;
    }

    std::string dbPath = core::PathManager::instance().getDatabaseFilePath();
    std::string apiEndpoint = m_config.network.bindAddress + ":" + std::to_string(m_config.network.httpPort);

    // Rule 21 Mandatory Startup Logging
    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO("KMS SERVER STARTING [PRIMARY MODE]");
    KMS_LOG_INFO("Authority:");
    KMS_LOG_INFO("  THIS INSTANCE");
    KMS_LOG_INFO("Database:");
    KMS_LOG_INFO("  " + dbPath);
    KMS_LOG_INFO("API:");
    KMS_LOG_INFO("  " + apiEndpoint);
    KMS_LOG_INFO("UDP Beacon 5353:");
    KMS_LOG_INFO("  ACTIVE");
    KMS_LOG_INFO("=================================================");

    // 2. Server Authority Lock Acquisition (Primary only)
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

    // 5. Start UDP Beacon on port 5353 broadcasting server info and dbVersion
    startBeacon();

    // 6. Auto-launch background workstation agent if present
    std::string agentExe = core::PathManager::instance().getAgentExecutablePath();
    if (fs::exists(agentExe)) {
#ifdef _WIN32
        std::string agentDir = fs::path(agentExe).parent_path().string();
        std::string quotedExe = "\"" + agentExe + "\"";
        ShellExecuteA(nullptr, "open", quotedExe.c_str(), "--background", agentDir.c_str(), SW_HIDE);
        KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#endif
    }

    m_running = true;

    // 7. Native GUI Client (Connects to configured API)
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
    config::ServerConfig cfg = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--headless" || arg == "--no-gui") {
            headless = true;
        } else if (arg == "--viewer" || arg == "--role=viewer" || arg == "-viewer") {
            cfg.role = "viewer";
        } else if (arg == "--role" && i + 1 < argc) {
            cfg.role = argv[++i];
        } else if (arg.rfind("--primary=", 0) == 0) {
            std::string p(arg.substr(10));
            auto col = p.find(':');
            if (col != std::string::npos) {
                cfg.primaryHost = p.substr(0, col);
                try { cfg.primaryPort = static_cast<uint16_t>(std::stoi(p.substr(col + 1))); } catch (...) {}
            } else {
                cfg.primaryHost = p;
            }
        } else if (arg == "--primary" && i + 1 < argc) {
            std::string p(argv[++i]);
            auto col = p.find(':');
            if (col != std::string::npos) {
                cfg.primaryHost = p.substr(0, col);
                try { cfg.primaryPort = static_cast<uint16_t>(std::stoi(p.substr(col + 1))); } catch (...) {}
            } else {
                cfg.primaryHost = p;
            }
        } else if (arg == "--port" && i + 1 < argc) {
            try { cfg.network.httpPort = static_cast<uint16_t>(std::stoi(argv[++i])); } catch (...) {}
        } else if (arg == "--bind" && i + 1 < argc) {
            cfg.network.bindAddress = argv[++i];
        }
    }

    if (!start(&cfg, !headless)) {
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
    stopBeacon();
    if (!m_running && !m_authorityLockHeld) return;

    m_running = false;
    if (m_httpServer && m_httpServer->isRunning()) {
        m_httpServer->stop();
    }
    releaseAuthorityLock();
    KMS_LOG_INFO("KMS Server shutting down gracefully.");
}

} // namespace kms::server
