#include "AgentApplication.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <atomic>
#include <string_view>



#include "core/networking/WinsockGuard.hpp"
#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif
#include "core/common/PathManager.hpp"
#include "core/common/Types.hpp"
#include "apps/kms-agent/services/AgentPolicyWatchdog.hpp"
#include <filesystem>
#include <fstream>
#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#endif
#include <mutex>

namespace kms::agent {

namespace {
std::atomic<bool> s_agentSignalStop{false};
void agentSignalHandler(int) { s_agentSignalStop.store(true); }
} // namespace

AgentApplication::AgentApplication() = default;

AgentApplication::~AgentApplication() {
    shutdown();
}

bool AgentApplication::acquireInstanceLock() {
    namespace fs = std::filesystem;
    std::string dataDir = core::PathManager::instance().getDataDirectory();
    m_instanceLockPath = (fs::path(dataDir) / "kms-agent.instance.lock").string();
    fs::path lockDir(m_instanceLockPath);
    fs::path pidPath = lockDir / "owner.pid";

    std::error_code error;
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
        }

        bool ownerAlive = false;
        bool livenessIndeterminate = false;
        if (pidParseOk) {
            if (ownerPid == static_cast<unsigned long long>(core::getCurrentProcessId())) {
                ownerAlive = true;
            } else {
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
        }

        if (livenessIndeterminate) {
            KMS_LOG_WARN("Agent instance lock liveness indeterminate for PID " + std::to_string(ownerPid) + "; refusing to reclaim lock.");
            return false;
        }

        if (ownerAlive) {
            KMS_LOG_ERROR("Another active KMS Student Agent instance is already running (PID " + std::to_string(ownerPid) + ", lock: " + m_instanceLockPath + "). Aborting startup.");
            std::cerr << "\nERROR: Another KMS Student Agent instance is already running (PID " << ownerPid << "). Duplicate agents are prohibited.\n\n";
            return false;
        }
    }

    fs::create_directories(lockDir, error);
    if (error && !fs::exists(lockDir)) {
        KMS_LOG_ERROR("Unable to create KMS agent lock directory " + m_instanceLockPath + ": " + error.message());
        return false;
    }

    {
        std::ofstream ownerFile(pidPath, std::ios::trunc);
        if (!ownerFile.is_open()) {
            KMS_LOG_ERROR("Unable to write KMS agent lock owner.pid at " + pidPath.string());
            return false;
        }
        ownerFile << static_cast<unsigned long long>(core::getCurrentProcessId());
    }

    m_instanceLockHeld = true;
    return true;
}

void AgentApplication::releaseInstanceLock() {
    if (!m_instanceLockHeld) return;
    std::error_code error;
    std::filesystem::remove_all(m_instanceLockPath, error);
    if (error) {
        KMS_LOG_WARN("Unable to release KMS agent instance lock: " + error.message());
    }
    m_instanceLockHeld = false;
}

int AgentApplication::run(int argc, char* argv[]) {
    // 1. Enforce single-instance role lifecycle: acquire lock before resource initialization
    if (!acquireInstanceLock()) {
        return 1;
    }

    std::string cliHost;
    int cliPort = -1;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if ((arg == "--server" || arg == "--host") && i + 1 < argc) {
            std::string val(argv[++i]);
            size_t colon = val.find(':');
            if (arg == "--server" && colon != std::string::npos) {
                cliHost = val.substr(0, colon);
                try { cliPort = std::stoi(val.substr(colon + 1)); } catch (...) {}
            } else {
                cliHost = val;
            }
        } else if (arg == "--port" && i + 1 < argc) {
            try { cliPort = std::stoi(argv[++i]); } catch (...) {}
        } else if (arg.rfind("--server=", 0) == 0) {
            std::string val(arg.substr(9));
            size_t colon = val.find(':');
            if (colon != std::string::npos) {
                cliHost = val.substr(0, colon);
                try { cliPort = std::stoi(val.substr(colon + 1)); } catch (...) {}
            } else {
                cliHost = val;
            }
        }
    }

    core::networking::WinsockGuard::ensureInitialized();
#ifdef OPENSSL_FOUND
    static std::once_flag s_sslInitOnce;
    std::call_once(s_sslInitOnce, []() {
        SSL_library_init();
        OpenSSL_add_all_algorithms();
        SSL_load_error_strings();
    });
#endif

    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO(std::string(core::constants::APP_LONG_NAME) + " - Native Agent v" + std::string(core::constants::APP_VERSION));
    KMS_LOG_INFO("Operating Mode: Offline-First IP Transport (Ethernet / Wi-Fi)");
    KMS_LOG_INFO("=================================================");

    // Server endpoint: CLI overrides env (mirror ConsoleApplication::parseArguments minimal).
    const char* envHost = std::getenv("KMS_SERVER_HOST");
    const char* envPort = std::getenv("KMS_SERVER_PORT");

    std::string serverHost = !cliHost.empty() ? cliHost : (envHost ? std::string(envHost) : "");
    std::string portStr = (cliPort > 0) ? std::to_string(cliPort) : (envPort ? std::string(envPort) : "");
    if (serverHost.empty() || portStr.empty()) {
        KMS_LOG_ERROR("FATAL: Agent requires explicit server configuration. Expected KMS_SERVER_HOST and KMS_SERVER_PORT (or --server/--host/--port).");
        KMS_LOG_ERROR("Set environment variables: KMS_SERVER_HOST=<server_ip> KMS_SERVER_PORT=<port>");
        KMS_LOG_ERROR("Example: KMS_SERVER_HOST=192.168.1.100 KMS_SERVER_PORT=8080");
        std::cerr << "\n";
        std::cerr << "ERROR: KMS Agent requires explicit server endpoint configuration.\n";
        std::cerr << "  Automatic discovery (UDP 8081) is DISABLED in production.\n";
        std::cerr << "  Set environment variables:\n";
        std::cerr << "    KMS_SERVER_HOST=<server_ip_or_hostname>\n";
        std::cerr << "    KMS_SERVER_PORT=<port_number>\n";
        std::cerr << "  Example: KMS_SERVER_HOST=kms-lab.example.com KMS_SERVER_PORT=8080\n";
        std::cerr << "\n";
        releaseInstanceLock();
        return 1;
    }
    uint16_t serverPort = 0;
    try {
        int rawPort = std::stoi(portStr);
        if (rawPort < 1 || rawPort > 65535) {
            KMS_LOG_ERROR("FATAL: KMS_SERVER_PORT must be between 1 and 65535");
            std::cerr << "\nERROR: Invalid KMS_SERVER_PORT value: " << portStr << "\n";
            releaseInstanceLock();
            return 1;
        }
        serverPort = static_cast<uint16_t>(rawPort);
    } catch (...) {
        KMS_LOG_ERROR("FATAL: KMS_SERVER_PORT must be a valid port number (1-65535)");
        std::cerr << "\nERROR: Invalid KMS_SERVER_PORT value: " << portStr << "\n";
        releaseInstanceLock();
        return 1;
    }

    m_connManager = std::make_unique<services::AgentConnectionManager>();
    m_connManager->setServerEndpoint(serverHost, serverPort);
    m_connManager->start();

    m_running = true;
    KMS_LOG_INFO("KMS Native Agent core initialized and active.");
    KMS_LOG_INFO("Connecting to KMS Server at " + serverHost + ":" + std::to_string(serverPort));

    std::cout << "\n=======================================================\n";
    std::cout << "  KMS Native Student Agent is ACTIVE\n";
    std::cout << "  Connecting to KMS Lab Server at " << serverHost << ":" << serverPort << "\n";
    std::cout << "=======================================================\n\n";

    // Keep agent running (SIGINT/SIGTERM set stop flag so heartbeat/registration/watchdog clean up)
    s_agentSignalStop.store(false);
    std::signal(SIGINT, agentSignalHandler);
    std::signal(SIGTERM, agentSignalHandler);
    while (m_running && !s_agentSignalStop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    shutdown();

    return 0;
}

void AgentApplication::shutdown() {
    m_running = false;
    if (m_connManager) {
        m_connManager->stop();
    }
    // Stop fail-safe policy watchdog and capture streams cleanly
    services::AgentPolicyWatchdog::instance().stop();
    releaseInstanceLock();
    KMS_LOG_INFO("KMS Native Agent shutting down gracefully.");
}

} // namespace kms::agent
