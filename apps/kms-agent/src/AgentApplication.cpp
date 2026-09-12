#include "AgentApplication.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <iostream>
#include <thread>
#include <chrono>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace kms::agent {

AgentApplication::AgentApplication() = default;

AgentApplication::~AgentApplication() {
    shutdown();
}

int AgentApplication::run(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    KMS_LOG_INFO("=================================================");
    KMS_LOG_INFO(std::string(core::constants::APP_LONG_NAME) + " - Native Agent v" + std::string(core::constants::APP_VERSION));
    KMS_LOG_INFO("Operating Mode: Offline-First IP Transport (Ethernet / Wi-Fi)");
    KMS_LOG_INFO("=================================================");

    m_connManager = std::make_unique<services::AgentConnectionManager>();
    m_connManager->start();

    m_running = true;
    KMS_LOG_INFO("KMS Native Agent core initialized and active.");

    std::cout << "\n=======================================================\n";
    std::cout << "  KMS Native Student Agent is ACTIVE\n";
    std::cout << "  Connecting to KMS Lab Server on LAN / Wi-Fi...\n";
    std::cout << "-------------------------------------------------------\n";
    std::cout << "  Student Portal Console: http://localhost:8080/student/\n";
    std::cout << "=======================================================\n\n";

#ifdef _WIN32
    // Open Student Portal in browser
    ShellExecuteA(nullptr, "open", "http://localhost:8080/student/", nullptr, nullptr, SW_SHOWNORMAL);
#endif

    // Keep agent running
    while (m_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    return 0;
}

void AgentApplication::shutdown() {
    if (!m_running) return;

    m_running = false;
    if (m_connManager) {
        m_connManager->stop();
    }
    KMS_LOG_INFO("KMS Native Agent shutting down gracefully.");
}

} // namespace kms::agent
