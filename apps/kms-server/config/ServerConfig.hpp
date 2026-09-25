#pragma once

#include "core/common/Constants.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>
#include <cstdint>

namespace kms::server::config {

struct DatabaseSettings {
    std::string host{"127.0.0.1"};
    uint16_t port{5432};
    std::string dbName{"kms_db"};
    std::string user{"postgres"};
    std::string password{"postgres"};
    int maxPoolSize{20};
};

struct NetworkSettings {
    std::string bindAddress{"0.0.0.0"};
    uint16_t httpPort{core::constants::DEFAULT_HTTP_PORT};
    uint16_t httpsPort{core::constants::DEFAULT_HTTPS_PORT};
    uint16_t wssPort{core::constants::DEFAULT_WSS_PORT};
    bool enableTls{false};
    std::string tlsCertPath{"configs/server.crt"};
    std::string tlsKeyPath{"configs/server.key"};
    bool enableMdnsDiscovery{true};
    uint16_t discoveryPort{8081};
    std::string syncToken{"karunya-kms-campus-sync-token-2026"};
};

struct MonitoringSettings {
    int maxGridFps{core::constants::GRID_FPS_DEFAULT};
    int maxFocusFps{core::constants::FOCUS_FPS_DEFAULT};
    int heartbeatTimeoutSeconds{core::constants::HEARTBEAT_TIMEOUT_SECONDS};
    int heartbeatIntervalSeconds{core::constants::HEARTBEAT_INTERVAL_SECONDS};
    int maxConcurrentDevices{core::constants::MAX_CONCURRENT_LAB_PCS};
};

struct PortalSettings {
    std::string staticAssetsPath{"ui/portals"};
    bool enableCors{true};
    int sessionTokenExpiryMinutes{60};
};

struct ServerConfig {
    DatabaseSettings database;
    NetworkSettings network;
    MonitoringSettings monitoring;
    PortalSettings portal;

    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] static ServerConfig deserialize(std::string_view jsonStr);
    [[nodiscard]] static ServerConfig loadFromFileOrDefault(const std::string& filePath = "configs/server_config.json");
};

} // namespace kms::server::config
