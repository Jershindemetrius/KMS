#include "ConsoleConfig.hpp"
#include "core/logging/Logger.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace kms::console::config {

ConsoleConfig ConsoleConfig::loadFromFileOrDefault(const std::string& configPath) {
    ConsoleConfig cfg;

    // Attempt to load config file (console_config.json)
    if (!configPath.empty() && std::filesystem::exists(configPath)) {
        try {
            std::ifstream file(configPath);
            if (file.is_open()) {
                std::stringstream buffer;
                buffer << file.rdbuf();
                auto jsonVal = core::json::Value::parse(buffer.str());
                if (jsonVal.hasKey("serverHost") && jsonVal["serverHost"].isString()) {
                    cfg.network.serverHost = jsonVal["serverHost"].asString();
                }
                if (jsonVal.hasKey("serverPort") && jsonVal["serverPort"].isInteger()) {
                    cfg.network.serverPort = static_cast<uint16_t>(jsonVal["serverPort"].asInt());
                }
                if (jsonVal.hasKey("enableTls") && jsonVal["enableTls"].isBool()) {
                    cfg.network.enableTls = jsonVal["enableTls"].asBool();
                }
                KMS_LOG_INFO("Console config file loaded: " + configPath);
            }
        } catch (const std::exception& e) {
            KMS_LOG_WARN("Failed to load console config: " + std::string(e.what()));
        }
    }

    // Environment variables override configuration file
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

    if (!cfg.network.serverHost.empty()) {
        KMS_LOG_INFO("Console configured to connect to: " + cfg.network.serverHost + ":" + 
                     std::to_string(cfg.network.serverPort));
    }

    return cfg;
}

}  // namespace kms::console::config
