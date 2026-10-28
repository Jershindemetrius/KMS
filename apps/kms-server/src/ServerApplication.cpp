#define _CRT_SECURE_NO_WARNINGS
#include "ServerApplication.hpp"
#include "apps/kms-server/api/ApiController.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "apps/kms-server/services/StreamSignalingService.hpp"
#include "database/src/DatabaseManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include "core/discovery/DiscoveryPacket.hpp"
#include "core/networking/WinsockGuard.hpp"
#include "core/networking/SocketCompat.hpp"
#include "platform/interface/PlatformFactory.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <csignal>
#include <atomic>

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

// GUI launch removed - server is now headless only
// GUI is provided by separate kms-console application
// kms-console connects to kms-server via HTTP API

namespace kms::server {

namespace fs = std::filesystem;

namespace {
std::atomic<bool> s_signalStop{false};
void signalHandler(int) { s_signalStop.store(true); }
#ifdef _WIN32
BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_CLOSE_EVENT ||
        ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_SHUTDOWN_EVENT) {
        s_signalStop.store(true);
        return TRUE;
    }
    return FALSE;
}
#endif
} // namespace

ServerApplication::ServerApplication() = default;
static std::atomic<int> s_activeServerInstances{0};

ServerApplication::~ServerApplication() {
    shutdown();
}

bool ServerApplication::acquireAuthorityLock() {
    if (s_activeServerInstances.load() > 0) {
        KMS_LOG_ERROR("Another active KMS server authority instance is already running in this process");
        return false;
    }

    fs::path databasePath = core::PathManager::instance().getDatabaseFilePath();
    m_authorityLockPath = (databasePath.parent_path() / "kms-server.authority.lock").string();
    std::error_code error;
    fs::path lockDir(m_authorityLockPath);
    fs::path pidPath = lockDir / "owner.pid";

    if (fs::exists(pidPath)) {
        unsigned long long ownerPid = 0;
        bool pidParseOk = false;
        {
            std::ifstream ownerFile(pidPath);
            if (ownerFile.is_open()) {
                std::string pidText;
                ownerFile >> pidText;
                if (!pidText.empty()) {
                    try {
                        size_t pos = 0;
                        unsigned long long parsed = std::stoull(pidText, &pos);
                        if (pos == pidText.size()) {
                            ownerPid = parsed;
                            pidParseOk = (ownerPid != 0);
                        }
                    } catch (...) {
                        pidParseOk = false;
                    }
                }
            }
        } // Ensure ownerFile is closed before any further operations

        if (!pidParseOk) {
            KMS_LOG_WARN("Authority lock owner.pid is missing or corrupt at " + pidPath.string() + "; treating as stale after best-effort check.");
        }

        bool ownerAlive = false;
        bool livenessIndeterminate = false;
        if (pidParseOk && ownerPid != static_cast<unsigned long long>(core::getCurrentProcessId())) {
#ifdef _WIN32
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(ownerPid));
            if (process) {
                DWORD exitCode = 0;
                if (GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE) {
                    ownerAlive = true;
                }
                CloseHandle(process);
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_ACCESS_DENIED) {
                    // Process exists but we cannot query it; do not reclaim.
                    ownerAlive = true;
                } else if (err != ERROR_INVALID_PARAMETER && err != ERROR_NOT_FOUND) {
                    livenessIndeterminate = true;
                }
            }
#else
            if (kill(static_cast<pid_t>(ownerPid), 0) == 0 || errno == EPERM) {
                ownerAlive = true;
            } else if (errno != ESRCH) {
                livenessIndeterminate = true;
            }
#endif
        }
        if (livenessIndeterminate) {
            KMS_LOG_WARN("Authority lock liveness indeterminate for PID " + std::to_string(ownerPid) + "; refusing to truncate/reclaim lock.");
            return false;
        }
        if (ownerAlive) {
            KMS_LOG_ERROR("Another active KMS server authority is running at " + m_authorityLockPath + " (PID " + std::to_string(ownerPid) + ")");
            return false;
        }
    }

    fs::create_directories(lockDir, error);
    if (error && !fs::exists(lockDir)) {
        KMS_LOG_ERROR("Unable to acquire KMS server authority lock directory " + m_authorityLockPath + ": " + error.message());
        return false;
    }

    {
        std::ofstream ownerFile(pidPath, std::ios::trunc);
        if (!ownerFile.is_open()) {
            KMS_LOG_ERROR("Unable to write KMS server authority lock owner.pid at " + pidPath.string());
            return false;
        }
        ownerFile << static_cast<unsigned long long>(core::getCurrentProcessId());
    }


    s_activeServerInstances.fetch_add(1);
    m_authorityLockHeld = true;
    return true;
}

void ServerApplication::releaseAuthorityLock() {
    if (!m_authorityLockHeld) return;

    s_activeServerInstances.fetch_sub(1);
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
        if (connect(s, reinterpret_cast<sockaddr*>(&probe), sizeof(probe)) != SOCK_ERR) {
            sockaddr_in local{};
#ifdef _WIN32
            int len = sizeof(local);
#else
            socklen_t len = sizeof(local);
#endif
            if (getsockname(s, reinterpret_cast<sockaddr*>(&local), &len) != SOCK_ERR) {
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
        broadcastAddr.sin_port = htons(core::constants::getUdpBeaconPort());
        broadcastAddr.sin_addr.s_addr = INADDR_BROADCAST;

        std::string lanIp = (m_config.network.bindAddress != "0.0.0.0" && m_config.network.bindAddress != "127.0.0.1")
            ? m_config.network.bindAddress : resolvePrimaryLanIp();

        char hostBuf[256] = {0};
        std::string hostName = "kms-primary";
        if (gethostname(hostBuf, sizeof(hostBuf)) == 0 && hostBuf[0] != '\0') {
            hostName = std::string(hostBuf);
        }

        KMS_LOG_INFO("UDP Beacon " + std::to_string(core::constants::getUdpBeaconPort()) + " actively broadcasting LAN endpoint: " + lanIp + ":" + std::to_string(m_config.network.httpPort));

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

void ServerApplication::startFocusReaper() {
    if (m_focusReaperRunning) return;
    m_focusReaperRunning = true;
    m_focusReaperThread = std::make_unique<std::thread>(&ServerApplication::focusReaperLoop, this);
    KMS_LOG_INFO("Focus view reaper started (5s interval).");
}

void ServerApplication::stopFocusReaper() {
    if (!m_focusReaperRunning) return;
    m_focusReaperRunning = false;
    if (m_focusReaperThread && m_focusReaperThread->joinable()) {
        m_focusReaperThread->join();
    }
    m_focusReaperThread.reset();
    KMS_LOG_INFO("Focus view reaper stopped.");
}

void ServerApplication::focusReaperLoop() {
    while (m_focusReaperRunning) {
        for (int i = 0; i < 50 && m_focusReaperRunning; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!m_focusReaperRunning) break;
        auto stopped = services::StreamSignalingService::instance().reapExpiredFocus();
        if (!stopped.empty()) {
            KMS_LOG_INFO("Focus reaper stopped " + std::to_string(stopped.size()) + " expired focus stream(s).");
            // Notify affected consoles by recording device state change; the
            // next /focus/state poll for each device will report inactive.
            for (const auto& devId : stopped) {
                services::DeviceRegistryService::instance().setDeviceStatus(
                    devId, core::DeviceStatus::Online);
            }
        }
    }
}

bool ServerApplication::start(const config::ServerConfig* customConfig) {
    if (m_running) return true;

    // 0. PathManager initialization BEFORE ServerConfig load (creates config dirs first)
    core::PathManager::instance().initializeEnvironment();
    core::Logger::instance().setLogFile(core::PathManager::instance().getServerLogFilePath());

    // 1. ServerConfig loading
    if (customConfig) {
        m_config = *customConfig;
    } else {
        m_config = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());
    }

    if (m_config.database.password.empty()) {
        auto credStore = platform::PlatformFactory::createCredentialStore();
        if (credStore) {
            auto secRes = credStore->retrieveSecret("kms_db_password");
            if (secRes.isOk() && !secRes.value().empty()) {
                m_config.database.password = secRes.value();
            }
        }
    }

    bool isProduction = m_config.isProductionMode();
    KMS_LOG_INFO("KMS server security mode: " + std::string(isProduction ? "PRODUCTION (strict)" : "development"));

    auto valRes = m_config.validate(isProduction);
    if (!valRes.isOk()) {
        m_lastError = "KMS Server configuration validation failed: " + valRes.error();
        KMS_LOG_ERROR(m_lastError);
        return false;
    }

    // Only default role to "primary" when empty; preserve --viewer/--role/env.
    if (m_config.role.empty()) {
        m_config.role = "primary";
    }
    {
        std::string primaryUrl;
        if (m_config.isViewer()) {
            primaryUrl = m_config.primaryHost + ":" + std::to_string(m_config.primaryPort);
        }
        core::PathManager::instance().setRole(m_config.role, primaryUrl);
    }

    std::string dbPath = core::PathManager::instance().getDatabaseFilePath();
    std::string apiEndpoint = m_config.network.bindAddress + ":" + std::to_string(m_config.network.httpPort);

    // Rule 21 Mandatory Startup Logging
    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO("KMS SERVER STARTING [PRIMARY MODE]");
    KMS_LOG_INFO("Authority:");
    KMS_LOG_INFO("  THIS INSTANCE");
    KMS_LOG_INFO("Storage Backend:");
    KMS_LOG_INFO("  " + m_config.database.storageBackend + (m_config.database.storageBackend == "postgres" ? " [PostgreSQL Authoritative]" : " [JSON Offline/Dev]"));
    KMS_LOG_INFO("Database:");
    KMS_LOG_INFO("  " + (m_config.database.storageBackend == "postgres" ? (m_config.database.host + ":" + std::to_string(m_config.database.port) + "/" + m_config.database.dbName) : dbPath));
    KMS_LOG_INFO("API:");
    KMS_LOG_INFO("  " + apiEndpoint);
    KMS_LOG_INFO("UDP Beacon " + std::to_string(core::constants::getUdpBeaconPort()) + ":");
    KMS_LOG_INFO("  ACTIVE");
    KMS_LOG_INFO("=================================================");

    // 2. Server Authority Lock Acquisition (Primary only)
    if (!acquireAuthorityLock()) {
        m_lastError = "Another KMS Server instance is already running (authority lock held at " + m_authorityLockPath + "). Close the existing server first.";
        KMS_LOG_ERROR("KMS Server Authority lock acquisition failed. Aborting startup.");
        return false;
    }

    // 3. DatabaseManager initialization (Single Authoritative Database)
    db::DatabaseConfig dbCfg;
    dbCfg.storageBackend = m_config.database.storageBackend;
    dbCfg.host = m_config.database.host;
    dbCfg.port = m_config.database.port;
    dbCfg.dbName = m_config.database.dbName;
    dbCfg.user = m_config.database.user;
    dbCfg.password = m_config.database.password;
    dbCfg.connectTimeoutSeconds = m_config.database.connectTimeoutSeconds;
    dbCfg.sslMode = m_config.database.sslMode;
    dbCfg.sslRootCert = m_config.database.sslRootCert;
    dbCfg.filePath = dbPath;
    db::DatabaseManager::instance().setDatabaseConfig(dbCfg);
    db::DatabaseManager::instance().setStorageBackend(m_config.database.storageBackend);
    auto initRes = db::DatabaseManager::instance().initialize(dbPath);
    if (!initRes.isOk()) {
        m_lastError = "KMS Database initialization failed for " + dbPath + ": " + initRes.error();
        KMS_LOG_ERROR(m_lastError);
        shutdown();
        return false;
    }


    // 4. Embedded Authoritative HTTP REST API Server
    uint16_t effectivePort = m_config.explicitPort != 0
        ? m_config.explicitPort
        : (m_config.network.enableTls ? m_config.network.httpsPort : m_config.network.httpPort);
    m_httpServer = std::make_unique<http::HttpServer>(
        m_config.network.bindAddress,
        effectivePort,
        m_config.network.enableTls,
        m_config.network.tlsCertPath,
        m_config.network.tlsKeyPath,
        m_config.network.tlsCaPath
    );
    api::ApiController::registerRoutes(m_httpServer->router());
    auto startRes = m_httpServer->start();
    if (!startRes.isOk()) {
        m_lastError = "KMS API failed to start on port " + std::to_string(effectivePort) + ": " + startRes.error();
        KMS_LOG_ERROR(m_lastError);
        shutdown();
        return false;
    }
    KMS_LOG_INFO("REST API Server successfully listening on " + m_config.network.bindAddress + ":" + std::to_string(effectivePort) + (m_config.network.enableTls ? " (HTTPS/TLS)" : " (HTTP)"));
    if (m_config.network.enableTls && m_config.explicitPort != 0) {
        KMS_LOG_INFO("Explicit port override active: TLS listener is bound on port " + std::to_string(effectivePort) + " (configured httpsPort " + std::to_string(m_config.network.httpsPort) + " not used)");
    }
    if (m_config.network.enableTls) {
        KMS_LOG_INFO("TLS active: HTTPS=" + std::to_string(m_config.network.httpsPort) + " HTTP=" + std::to_string(m_config.network.httpPort) + " WSS=" + std::to_string(m_config.network.wssPort) + " UDP-Beacon=" + std::to_string(core::constants::getUdpBeaconPort()));
    } else if (m_config.network.bindAddress == "0.0.0.0" || (m_config.network.bindAddress != "127.0.0.1" && m_config.network.bindAddress != "::1" && m_config.network.bindAddress != "localhost")) {
        // Phase 2 (KMS-D-020): plaintext on a LAN-wide bind used to start with
        // only an HttpServer NOTICE. Escalate: LAN pilots must see that
        // passwords, session tokens and screen frames traverse the network
        // unencrypted until TLS is enabled (kms-certgen + KMS_SERVER_TLS=1).
        KMS_LOG_ERROR("SECURITY: serving PLAINTEXT HTTP on LAN-visible " + m_config.network.bindAddress + ":" + std::to_string(effectivePort) + ". Credentials and screen frames traverse the LAN unencrypted. Enable TLS for any pilot: run kms-certgen, then set KMS_SERVER_TLS=1 (or KMS_TLS_ENABLED=1) with KMS_SERVER_TLS_CERT/KEY.");
    }

    // 5. Start UDP Beacon on port 34567 broadcasting server info and dbVersion
    startBeacon();

    // 5b. Start focus view reaper (stops expired / idle focus streams)
    startFocusReaper();

    // 6. Workstation agent is for student PCs. Do NOT auto-launch on server PC unless explicitly requested
    const char* envAutoAgent = std::getenv("KMS_AUTO_LAUNCH_AGENT");
    bool shouldAutoLaunchAgent = (envAutoAgent && (std::string(envAutoAgent) == "1" || std::string(envAutoAgent) == "true"));
    if (shouldAutoLaunchAgent) {
        std::string agentExe = core::PathManager::instance().getAgentExecutablePath();
        if (fs::exists(agentExe)) {
            std::string agentHost = m_config.network.bindAddress;
            if (agentHost == "0.0.0.0" || agentHost.empty()) agentHost = "127.0.0.1";
            std::string agentPort = std::to_string(effectivePort);
#ifdef _WIN32
            _putenv(("KMS_SERVER_HOST=" + agentHost).c_str());
            _putenv(("KMS_SERVER_PORT=" + agentPort).c_str());
            std::string agentDir = fs::path(agentExe).parent_path().string();
            std::string quotedExe = "\"" + agentExe + "\"";
            ShellExecuteA(nullptr, "open", quotedExe.c_str(), "--background", agentDir.c_str(), SW_HIDE);
            KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#else
            setenv("KMS_SERVER_HOST", agentHost.c_str(), 1);
            setenv("KMS_SERVER_PORT", agentPort.c_str(), 1);
            std::string agentCmd = "\"" + agentExe + "\" --background &";
            (void)std::system(agentCmd.c_str());
            KMS_LOG_INFO("Auto-started background Workstation Agent: " + agentExe);
#endif
        }
    }

    // 7. Start periodic background offline sweep
    services::DeviceRegistryService::instance().startPeriodicSweep(std::chrono::seconds(10));

    m_running = true;

    KMS_LOG_INFO("KMS Server is now running in headless mode. Use kms-console to connect.");
    return true;
}

int ServerApplication::run(int argc, char* argv[]) {
    bool headless = false;
    core::PathManager::instance().initializeEnvironment();
    config::ServerConfig cfg = config::ServerConfig::loadFromFileOrDefault(core::PathManager::instance().getServerConfigFilePath());

    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--headless" || arg == "--no-gui") {
            headless = true;
        } else if (arg == "--production" || arg == "--prod") {
#ifdef _WIN32
            _putenv("KMS_ENV=production");
#else
            setenv("KMS_ENV", "production", 1);
#endif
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
            std::string portStr(argv[++i]);
            try {
                int rawPort = std::stoi(portStr);
                if (rawPort < 1 || rawPort > 65535) {
                    KMS_LOG_WARN("Invalid --port value '" + portStr + "'; keeping default " + std::to_string(cfg.network.httpPort));
                } else {
                    cfg.network.httpPort = static_cast<uint16_t>(rawPort);
                    cfg.explicitPort = static_cast<uint16_t>(rawPort);
                }
            } catch (...) {
                KMS_LOG_WARN("Invalid --port value '" + portStr + "'; keeping default " + std::to_string(cfg.network.httpPort));
            }
        } else if (arg == "--bind" && i + 1 < argc) {
            cfg.network.bindAddress = argv[++i];
        }
    }

    if (!start(&cfg)) {
#ifdef _WIN32
        if (!headless) {
            std::wstring wErr(m_lastError.begin(), m_lastError.end());
            if (wErr.empty()) wErr = L"KMS Server failed to start. See the server log for details.";
            std::wstring wLog(core::PathManager::instance().getServerLogFilePath().begin(),
                              core::PathManager::instance().getServerLogFilePath().end());
            MessageBoxW(nullptr, (wErr + L"\n\nLog: " + wLog).c_str(), L"KMS Server failed to start", MB_OK | MB_ICONERROR);
        }
#endif
        return 1;
    }

    if (!headless) {
        std::string consoleExe = core::PathManager::instance().getConsoleExecutablePath();
        if (fs::exists(consoleExe)) {
#ifdef _WIN32
            std::string consoleDir = fs::path(consoleExe).parent_path().string();
            std::string quotedExe = "\"" + consoleExe + "\"";
            HINSTANCE hInst = ShellExecuteA(nullptr, "open", quotedExe.c_str(), nullptr, consoleDir.c_str(), SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(hInst) <= 32) {
                KMS_LOG_WARN("Could not auto-start Native Desktop GUI Console (ShellExecute error " + std::to_string(reinterpret_cast<INT_PTR>(hInst)) + "). Please run kms-console.exe directly.");
            } else {
                KMS_LOG_INFO("Auto-started Native Desktop GUI Console: " + consoleExe);
            }
#endif
        } else {
            KMS_LOG_INFO("Console executable not found at " + consoleExe + "; running server in headless mode.");
        }
    }

    KMS_LOG_INFO("KMS Server running in background service mode.");
    s_signalStop.store(false);
    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);
#ifdef _WIN32
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#endif
    while (m_running && !s_signalStop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
#ifdef _WIN32
    SetConsoleCtrlHandler(consoleCtrlHandler, FALSE);
#endif
    shutdown();
    return 0;
}

void ServerApplication::shutdown() {
    stopFocusReaper();
    stopBeacon();
    services::DeviceRegistryService::instance().stopPeriodicSweep();
    if (!m_running && !m_authorityLockHeld) return;

    m_running = false;
    if (m_httpServer && m_httpServer->isRunning()) {
        m_httpServer->stop();
    }
    db::DatabaseManager::instance().disconnect();
    releaseAuthorityLock();
    KMS_LOG_INFO("KMS Server shutting down gracefully.");
}


} // namespace kms::server
