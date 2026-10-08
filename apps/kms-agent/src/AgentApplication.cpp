#include "AgentApplication.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/Constants.hpp"
#include <iostream>
#include <thread>
#include <chrono>



#include "core/networking/WinsockGuard.hpp"
#ifdef OPENSSL_FOUND
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif
#include <mutex>

namespace kms::agent {

AgentApplication::AgentApplication() = default;

AgentApplication::~AgentApplication() {
    shutdown();
}

int AgentApplication::run(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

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

    // PHASE 5 FIX: Require explicit server configuration (no automatic discovery in production)
    const char* envHost = std::getenv("KMS_SERVER_HOST");
    const char* envPort = std::getenv("KMS_SERVER_PORT");
    
    if (!envHost || !envPort) {
        KMS_LOG_ERROR("FATAL: Agent requires explicit server configuration.");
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
        return 1;
    }

    std::string serverHost = envHost;
    uint16_t serverPort = 0;
    try {
        int rawPort = std::stoi(envPort);
        if (rawPort < 1 || rawPort > 65535) {
            KMS_LOG_ERROR("FATAL: KMS_SERVER_PORT must be between 1 and 65535");
            std::cerr << "\nERROR: Invalid KMS_SERVER_PORT value: " << envPort << "\n";
            return 1;
        }
        serverPort = static_cast<uint16_t>(rawPort);
    } catch (...) {
        KMS_LOG_ERROR("FATAL: KMS_SERVER_PORT must be a valid port number (1-65535)");
        std::cerr << "\nERROR: Invalid KMS_SERVER_PORT value: " << envPort << "\n";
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
