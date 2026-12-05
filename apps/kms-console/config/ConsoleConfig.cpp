#include "ConsoleConfig.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include "core/logging/Logger.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <cstring>

namespace kms::console::config {

ConsoleConfig ConsoleConfig::loadFromFileOrDefault(const std::string& configPath) {
    ConsoleConfig cfg;

    // 1. Load config file (console_config.json) if present
    if (!configPath.empty() && std::filesystem::exists(configPath)) {
        try {
            std::ifstream file(configPath);
            if (file.is_open()) {
                std::stringstream buffer;
                buffer << file.rdbuf();
                auto root = core::json::Value::parse(buffer.str());
                if (root.isObject()) {
                    if (root.hasKey("network") && root["network"].isObject()) {
                        const auto& net = root["network"];
                        cfg.network.serverHost = net["serverHost"].asStringOr(cfg.network.serverHost);
                        cfg.network.serverPort = static_cast<uint16_t>(net["serverPort"].asInt(cfg.network.serverPort));
                        cfg.network.enableTls = net["enableTls"].asBool(cfg.network.enableTls);
                        cfg.network.tlsCertPath = net["tlsCertPath"].asStringOr(cfg.network.tlsCertPath);
                        cfg.network.tlsKeyPath = net["tlsKeyPath"].asStringOr(cfg.network.tlsKeyPath);
                        cfg.network.tlsCaPath = net["tlsCaPath"].asStringOr(cfg.network.tlsCaPath);
                    }
                    if (root.hasKey("serverHost")) {
                        cfg.network.serverHost = root["serverHost"].asStringOr(cfg.network.serverHost);
                    }
                    if (root.hasKey("serverPort")) {
                        cfg.network.serverPort = static_cast<uint16_t>(root["serverPort"].asInt(cfg.network.serverPort));
                    }
                    if (root.hasKey("enableTls")) {
                        cfg.network.enableTls = root["enableTls"].asBool(cfg.network.enableTls);
                    }
                    if (root.hasKey("windowTitle")) {
                        cfg.windowTitle = root["windowTitle"].asStringOr(cfg.windowTitle);
                    }
                    if (root.hasKey("windowWidth")) {
                        cfg.windowWidth = static_cast<uint32_t>(root["windowWidth"].asInt(static_cast<int>(cfg.windowWidth)));
                    }
                    if (root.hasKey("windowHeight")) {
                        cfg.windowHeight = static_cast<uint32_t>(root["windowHeight"].asInt(static_cast<int>(cfg.windowHeight)));
                    }
                    if (root.hasKey("autoConnect")) {
                        cfg.autoConnect = root["autoConnect"].asBool(cfg.autoConnect);
                    }
                    KMS_LOG_INFO("Console config file loaded: " + configPath);
                }
            }
        } catch (const std::exception& e) {
            KMS_LOG_WARN("Failed to load console config from file: " + std::string(e.what()));
        }
    }

    // 2. Environment variables override config file (CLI arguments override both at run)
    if (const char* host = std::getenv("KMS_SERVER_HOST")) {
        if (host && std::strlen(host) > 0) {
            cfg.network.serverHost = host;
        }
    }
    if (const char* port = std::getenv("KMS_SERVER_PORT")) {
        if (port && std::strlen(port) > 0) {
            try {
                int p = std::stoi(port);
                if (p >= 1 && p <= 65535) {
                    cfg.network.serverPort = static_cast<uint16_t>(p);
                }
            } catch (...) {
                KMS_LOG_WARN("Invalid KMS_SERVER_PORT: " + std::string(port));
            }
        }
    }
    if (const char* envTls = std::getenv("KMS_SERVER_TLS")) {
        if (envTls && std::strlen(envTls) > 0) {
            std::string s(envTls);
            cfg.network.enableTls = (s == "1" || s == "true" || s == "TRUE" || s == "yes");
        }
    } else if (const char* envTls2 = std::getenv("KMS_TLS_ENABLED")) {
        if (envTls2 && std::strlen(envTls2) > 0) {
            std::string s(envTls2);
            cfg.network.enableTls = (s == "1" || s == "true" || s == "TRUE" || s == "yes");
        }
    }

    if (const char* envCa = std::getenv("KMS_TLS_CA")) {
        if (envCa && std::strlen(envCa) > 0) {
            cfg.network.tlsCaPath = envCa;
        }
    }

    if (!cfg.network.serverHost.empty()) {
        KMS_LOG_INFO("Console configured to connect to: " + cfg.network.serverHost + ":" + 
                     std::to_string(cfg.network.serverPort) + " (TLS=" + (cfg.network.enableTls ? "true" : "false") + ")");
    }

    return cfg;
}

}  // namespace kms::console::config
