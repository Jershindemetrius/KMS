#include "ConsoleConfig.hpp"
#include "core/logging/Logger.hpp"
#include "core/common/JsonUtil.hpp"
#include <filesystem>
#include <fstream>
#include <cstdlib>

namespace kms::console::config {

ConsoleConfig ConsoleConfig::loadFromFileOrDefault(const std::string& configPath) {
    ConsoleConfig cfg;

    // Environment variables override all configuration
    if (const char* host = std::getenv("KMS_SERVER_HOST")) {
        if (host && std::strlen(host) > 0) {
            cfg.network.serverHost = host;
        }
    }
    if (const char* port = std::getenv("KMS_SERVER_PORT")) {
        if (port && std::strlen(port) > 0) {
            try {
                cfg.network.serverPort = static_cast<uint16_t>(std::stoi(port));
            } catch (...) {
                KMS_LOG_WARN("Invalid KMS_SERVER_PORT: " + std::string(port));
            }
        }
    }

    // Attempt to load config file (console_config.json)
    if (!configPath.empty() && std::filesystem::exists(configPath)) {
        try {
            std::ifstream file(configPath);
            if (file.is_open()) {
                // TODO: Parse JSON config if nlohmann/json or similar is added
                // For now, environment variables are sufficient for Phase 0
                KMS_LOG_INFO("Console config file loaded: " + configPath);
            }
        } catch (const std::exception& e) {
            KMS_LOG_WARN("Failed to load console config: " + std::string(e.what()));
        }
    }

    KMS_LOG_INFO("Console configured to connect to: " + cfg.network.serverHost + ":" + 
                 std::to_string(cfg.network.serverPort));

    return cfg;
}

}  // namespace kms::console::config
