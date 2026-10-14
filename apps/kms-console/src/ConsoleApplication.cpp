#define _CRT_SECURE_NO_WARNINGS
#include "ConsoleApplication.hpp"
#include "api/KmsApiClient.hpp"
#include "api/FrameRefreshManager.hpp"
#include "core/common/PathManager.hpp"
#include "core/logging/Logger.hpp"
#include <iostream>
#include <string_view>
#include <filesystem>
#include <thread>
#include <chrono>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#ifndef KMS_TEST_NO_GUI
#if defined(_WIN32) || defined(__APPLE__)
#include "apps/kms-console/gui/NativeDesktopApp.hpp"
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
#include "apps/kms-console/gui/LinuxNativeApp.hpp"
#endif
#endif

namespace kms::console {
using kms::console::api::KmsApiClient;
#if defined(_WIN32) || defined(__APPLE__)
using kms::console::gui::NativeDesktopApp;
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
using kms::console::gui::LinuxNativeApp;
#endif

ConsoleApplication::ConsoleApplication() = default;

ConsoleApplication::~ConsoleApplication() {
    shutdown();
}

void ConsoleApplication::parseArguments(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);

        if (arg == "--help" || arg == "-h") {
            std::cout << "KMS Console - Karunya Monitoring System Client\n\n"
                      << "Usage: kms-console [options]\n\n"
                      << "Options:\n"
                      << "  --server <host:port>    Connect to specific server (default: 127.0.0.1:8080)\n"
                      << "  --host <host>           Server host (default: 127.0.0.1)\n"
                      << "  --port <port>           Server port (default: 8080)\n"
                      << "  --help, -h              Show this help message\n\n"
                      << "Environment Variables:\n"
                      << "  KMS_SERVER_HOST         Override server host\n"
                      << "  KMS_SERVER_PORT         Override server port\n";
            shutdown();
            exit(0);

        } else if (arg == "--server" && i + 1 < argc) {
            std::string serverStr(argv[++i]);
            size_t colonPos = serverStr.find(':');
            if (colonPos != std::string::npos) {
                m_config.network.serverHost = serverStr.substr(0, colonPos);
                try {
                    int rawPort = std::stoi(serverStr.substr(colonPos + 1));
                    if (rawPort < 1 || rawPort > 65535) {
                        KMS_LOG_WARN("Invalid port number: " + serverStr.substr(colonPos + 1) + "; resetting to default 8080");
                        m_config.network.serverPort = 8080;
                    } else {
                        m_config.network.serverPort = static_cast<uint16_t>(rawPort);
                    }
                } catch (...) {
                    KMS_LOG_WARN("Invalid port number: " + serverStr.substr(colonPos + 1) + "; resetting to default 8080");
                    m_config.network.serverPort = 8080;
                }
            } else {
                m_config.network.serverHost = serverStr;
            }

        } else if (arg == "--host" && i + 1 < argc) {
            m_config.network.serverHost = argv[++i];

        } else if (arg == "--port" && i + 1 < argc) {
            std::string portStr(argv[++i]);
            try {
                int rawPort = std::stoi(portStr);
                if (rawPort < 1 || rawPort > 65535) {
                    KMS_LOG_WARN("Invalid port number '" + portStr + "'; resetting to default 8080");
                    m_config.network.serverPort = 8080;
                } else {
                    m_config.network.serverPort = static_cast<uint16_t>(rawPort);
                }
            } catch (...) {
                KMS_LOG_WARN("Invalid port number '" + portStr + "'; resetting to default 8080");
                m_config.network.serverPort = 8080;
            }
        }
    }
}

bool ConsoleApplication::initialize() {
    // 1. Configure KmsApiClient with configured server endpoint.
    // Phase 10: propagate the configured TLS state to the real transport.
    // Previously only host/port were applied, so enableTls/KMS_TLS_CA were
    // silently dropped and the client fell back to plaintext HTTP.
    KmsApiClient::instance().setServerEndpoint(
        m_config.network.serverHost,
        m_config.network.serverPort
    );
    if (m_config.network.enableTls) {
        KmsApiClient::instance().setTlsEnabled(true);
    }
    if (!m_config.network.tlsCaPath.empty()) {
        KmsApiClient::instance().setTlsCaPath(m_config.network.tlsCaPath);
    }

    // 2. If endpoint is local, verify if kms-server is already running; if not, auto-launch it in background
    if (m_config.network.serverHost == "127.0.0.1" || m_config.network.serverHost == "localhost" || m_config.network.serverHost.empty()) {
        auto healthRes = KmsApiClient::instance().checkHealth();
        if (!healthRes.isOk()) {
            std::string serverExe = core::PathManager::instance().getServerExecutablePath();
            if (std::filesystem::exists(serverExe)) {
#ifdef _WIN32
                std::string serverDir = std::filesystem::path(serverExe).parent_path().string();
                std::string quotedExe = "\"" + serverExe + "\"";
                ShellExecuteA(nullptr, "open", quotedExe.c_str(), "--headless", serverDir.c_str(), SW_HIDE);
                KMS_LOG_INFO("Auto-launched local KMS Server daemon: " + serverExe);
                for (int i = 0; i < 25; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if (KmsApiClient::instance().checkHealth().isOk()) {
                        KMS_LOG_INFO("Local KMS Server daemon is healthy and connected.");
                        break;
                    }
                }
#else
                std::string daemonCmd = "\"" + serverExe + "\" --headless &";
                (void)std::system(daemonCmd.c_str());
                KMS_LOG_INFO("Auto-launched local KMS Server daemon: " + serverExe);
                for (int i = 0; i < 25; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    if (KmsApiClient::instance().checkHealth().isOk()) {
                        KMS_LOG_INFO("Local KMS Server daemon is healthy and connected.");
                        break;
                    }
                }
#endif
            }
        }
    }

    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO("KMS CONSOLE STARTING");
    KMS_LOG_INFO("Server Endpoint:");
    KMS_LOG_INFO("  " + m_config.network.serverHost + ":" + std::to_string(m_config.network.serverPort));
    KMS_LOG_INFO("Mode:");
    KMS_LOG_INFO("  API Client (No local database, no authority lock)");
    KMS_LOG_INFO("=================================================");

    kms::console::api::FrameRefreshManager::instance().start();

    m_running = true;
    return true;
}

void ConsoleApplication::shutdown() {
    kms::console::api::FrameRefreshManager::instance().stop();
    m_running = false;
    (void)KmsApiClient::instance().logout();
}

bool ConsoleApplication::launchGui() {
    // Export endpoint via env so Mac/Linux GUI inits that read KmsApiClient/env pick up host+port+TLS.
    // Phase 10: TLS state must travel with the endpoint; otherwise the GUI
    // layer silently reconnects over plaintext HTTP.
    // BUG-006 FIX: Use _putenv_s() on Windows (safe, copies string)
#ifdef _WIN32
    _putenv_s("KMS_SERVER_HOST", m_config.network.serverHost.c_str());
    _putenv_s("KMS_SERVER_PORT", std::to_string(m_config.network.serverPort).c_str());
    _putenv_s("KMS_SERVER_TLS", m_config.network.enableTls ? "1" : "0");
    if (!m_config.network.tlsCaPath.empty()) {
        _putenv_s("KMS_TLS_CA", m_config.network.tlsCaPath.c_str());
    }
#else
    setenv("KMS_SERVER_HOST", m_config.network.serverHost.c_str(), 1);
    setenv("KMS_SERVER_PORT", std::to_string(m_config.network.serverPort).c_str(), 1);
    setenv("KMS_SERVER_TLS", m_config.network.enableTls ? "1" : "0", 1);
    if (!m_config.network.tlsCaPath.empty()) {
        setenv("KMS_TLS_CA", m_config.network.tlsCaPath.c_str(), 1);
    }
#endif
#ifndef KMS_TEST_NO_GUI
#if defined(_WIN32) || defined(__APPLE__)
    int exitCode = NativeDesktopApp::run(m_config.network.serverPort);
    (void)exitCode;
#elif defined(__linux__) || (defined(__unix__) && !defined(__APPLE__))
    int exitCode = LinuxNativeApp::run(m_config.network.serverPort);
    (void)exitCode;
#endif
#endif
    return true;
}

int ConsoleApplication::run(int argc, char* argv[]) {
    // 1. Load configuration (environment variables + config file)
    m_config = config::ConsoleConfig::loadFromFileOrDefault(
        core::PathManager::instance().getConsoleConfigFilePath()
    );

    // 2. Parse CLI arguments (overrides config file and environment)
    parseArguments(argc, argv);

    // 3. Initialize console with final configuration
    if (!initialize()) {
        KMS_LOG_ERROR("Console initialization failed");
        return 1;
    }

    // 4. Launch native GUI
    // GUI connects to server at m_config.network.serverHost:m_config.network.serverPort
    // If server is offline, GUI displays "Server Offline" state
    if (!launchGui()) {
        KMS_LOG_ERROR("GUI launch failed");
        shutdown();
        return 1;
    }

    shutdown();
    return 0;
}

}  // namespace kms::console
