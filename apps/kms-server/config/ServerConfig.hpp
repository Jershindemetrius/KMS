#pragma once

#include "core/common/Constants.hpp"
#include "core/common/Result.hpp"
#include <string>
#include <cstdint>

#include <cstdlib>
#include <cstring>

namespace kms::server::config {

struct DatabaseSettings {
    std::string storageBackend{"postgres"}; // "postgres" or "json"
    std::string host{"127.0.0.1"};
    uint16_t port{5432};
    std::string dbName{"kms_db"};
    std::string user{"postgres"};
    std::string password{""};
    int maxPoolSize{20};
    int connectTimeoutSeconds{5};
    std::string sslMode{"prefer"};
    std::string sslRootCert{""}; // PEM CA bundle for verify-ca / verify-full (KMS_DB_SSLROOTCERT)

    DatabaseSettings() {
        if (const char* env = std::getenv("KMS_STORAGE_BACKEND")) {
            if (env && std::strlen(env) > 0) {
                storageBackend = env;
            }
        }
        if (const char* envPass = std::getenv("KMS_DB_PASSWORD")) {
            if (envPass && std::strlen(envPass) > 0) {
                password = envPass;
            }
        }
        if (const char* envHost = std::getenv("KMS_DB_HOST")) {
            if (envHost && std::strlen(envHost) > 0) {
                host = envHost;
            }
        }
        if (const char* envPort = std::getenv("KMS_DB_PORT")) {
            if (envPort && std::strlen(envPort) > 0) {
                try { port = static_cast<uint16_t>(std::stoi(envPort)); } catch (...) {}
            }
        }
        if (const char* envName = std::getenv("KMS_DB_NAME")) {
            if (envName && std::strlen(envName) > 0) {
                dbName = envName;
            }
        }
        if (const char* envUser = std::getenv("KMS_DB_USER")) {
            if (envUser && std::strlen(envUser) > 0) {
                user = envUser;
            }
        }
        if (const char* envSsl = std::getenv("KMS_DB_SSLMODE")) {
            if (envSsl && std::strlen(envSsl) > 0) {
                sslMode = envSsl;
            }
        }
        if (const char* envCa = std::getenv("KMS_DB_SSLROOTCERT")) {
            if (envCa && std::strlen(envCa) > 0) {
                sslRootCert = envCa;
            }
        }
    }
};


struct NetworkSettings {
    std::string bindAddress{"0.0.0.0"};
    uint16_t httpPort{core::constants::DEFAULT_HTTP_PORT};
    uint16_t httpsPort{core::constants::DEFAULT_HTTPS_PORT};
    uint16_t wssPort{core::constants::DEFAULT_WSS_PORT};
    bool enableTls{false};
    std::string tlsCertPath{"configs/server.crt"};
    std::string tlsKeyPath{"configs/server.key"};
    std::string tlsCaPath{""}; // optional mTLS client-CA bundle (KMS_TLS_CA)
};

struct MonitoringSettings {
    int maxGridFps{core::constants::GRID_FPS_DEFAULT};
    int maxFocusFps{core::constants::FOCUS_FPS_DEFAULT};
    int heartbeatTimeoutSeconds{core::constants::HEARTBEAT_TIMEOUT_SECONDS};
    int heartbeatIntervalSeconds{core::constants::HEARTBEAT_INTERVAL_SECONDS};
    int maxConcurrentDevices{core::constants::MAX_CONCURRENT_LAB_PCS};
};

struct ServerConfig {
    std::string role{"primary"}; // "primary" or "viewer"
    std::string primaryHost{"127.0.0.1"};
    uint16_t primaryPort{core::constants::DEFAULT_HTTP_PORT};

    DatabaseSettings database;
    NetworkSettings network;
    MonitoringSettings monitoring;
    uint16_t explicitPort{0}; // CLI --port override (0 = use http/https port by TLS state)

    [[nodiscard]] bool isViewer() const noexcept { return role == "viewer"; }
    // Production iff KMS_ENV=production (or KMS_PRODUCTION=1). Explicit so that
    // fail-closed validation cannot be skipped by forgetting a flag.
    [[nodiscard]] bool isProductionMode() const noexcept {
        if (const char* e = std::getenv("KMS_ENV")) {
            if (e && (std::strcmp(e, "production") == 0 || std::strcmp(e, "PRODUCTION") == 0)) return true;
        }
        if (const char* p = std::getenv("KMS_PRODUCTION")) {
            if (p && (std::strcmp(p, "1") == 0 || std::strcmp(p, "true") == 0)) return true;
        }
        return false;
    }
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] static ServerConfig deserialize(std::string_view jsonStr);
    [[nodiscard]] static ServerConfig loadFromFileOrDefault(const std::string& filePath = "configs/server_config.json");
    [[nodiscard]] core::Result<void> validate(bool isProduction = false) const;
};

} // namespace kms::server::config
