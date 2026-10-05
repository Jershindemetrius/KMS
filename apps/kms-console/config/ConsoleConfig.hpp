#pragma once

#include <string>
#include <cstdint>

namespace kms::console::config {

struct NetworkConfig {
    std::string serverHost = "127.0.0.1";
    uint16_t serverPort = 8080;
    bool enableTls = false;
    std::string tlsCertPath;
    std::string tlsKeyPath;
};

class ConsoleConfig {
public:
    static ConsoleConfig loadFromFileOrDefault(const std::string& configPath);

    NetworkConfig network;
    std::string windowTitle = "Karunya Monitoring System Console";
    uint32_t windowWidth = 1024;
    uint32_t windowHeight = 768;
    bool autoConnect = true;

    // User can configure server endpoint via environment or config file
    // KMS_SERVER_HOST environment variable overrides config
    // KMS_SERVER_PORT environment variable overrides config

private:
    ConsoleConfig() = default;
};

}  // namespace kms::console::config
