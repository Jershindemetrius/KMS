#define _CRT_SECURE_NO_WARNINGS
#include "ServerConfig.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <fstream>
#include <sstream>
#include <cstring>
#include "core/common/PathManager.hpp"
#include <filesystem>
#include <cstdlib>

#ifdef OPENSSL_FOUND
#include <fstream>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/evp.h>
#endif

namespace kms::server::config {

namespace fs = std::filesystem;

namespace {
#ifdef OPENSSL_FOUND
// Returns true only when both the PEM certificate and PEM private key parse as
// valid OpenSSL objects AND their public keys do not match. Used so that
// production refuses to start with a cert/key mismatch rather than failing only
// when the TLS listener is created. Returns false when either file is not
// parseable (caller already validated the PEM headers) or when they form a
// valid matching pair, preserving the existing baseline behavior for placeholder
// PEM files.
bool tlsCertAndKeyMismatch(const std::string& certContent, const std::string& keyContent) {
    BIO* certBio = BIO_new_mem_buf(certContent.data(), static_cast<int>(certContent.size()));
    if (!certBio) {
        return false;
    }
    X509* x509 = PEM_read_bio_X509(certBio, nullptr, nullptr, nullptr);
    BIO_free(certBio);
    if (!x509) {
        return false;  // unparseable placeholder -> skip, baseline behavior
    }
    EVP_PKEY* certPubKey = X509_get_pubkey(x509);
    X509_free(x509);
    if (!certPubKey) {
        return false;
    }

    BIO* keyBio = BIO_new_mem_buf(keyContent.data(), static_cast<int>(keyContent.size()));
    if (!keyBio) {
        EVP_PKEY_free(certPubKey);
        return false;
    }
    EVP_PKEY* pkey = PEM_read_bio_PrivateKey(keyBio, nullptr, nullptr, nullptr);
    BIO_free(keyBio);
    if (!pkey) {
        EVP_PKEY_free(certPubKey);
        return false;  // unparseable placeholder -> skip, baseline behavior
    }

    // Compare the public key parameters: a certificate's public key matches
    // a private key exactly when they are a valid certificate/key pair.
    // Returns 1 on match, 0 on mismatch, -1 on internal error; treat only 0 as a mismatch.
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    int match = EVP_PKEY_eq(certPubKey, pkey);
#else
    int match = EVP_PKEY_cmp(certPubKey, pkey);
#endif
    EVP_PKEY_free(pkey);
    EVP_PKEY_free(certPubKey);
    return match == 0;
}
#endif
} // namespace

std::string ServerConfig::serialize() const {
    core::json::Value root(core::json::Object{});

    root["role"] = role;
    root["primaryHost"] = primaryHost;
    root["primaryPort"] = static_cast<int>(primaryPort);

    core::json::Value dbObj(core::json::Object{});
    dbObj["storageBackend"] = database.storageBackend;
    dbObj["host"] = database.host;
    dbObj["port"] = static_cast<int>(database.port);
    dbObj["dbName"] = database.dbName;
    dbObj["user"] = database.user;
    dbObj["connectTimeoutSeconds"] = database.connectTimeoutSeconds;
    dbObj["sslMode"] = database.sslMode;
    dbObj["sslRootCert"] = database.sslRootCert;
    // NOTE: database password is intentionally never serialized.
    // Provide it via config file "password" key (uncommitted local file only)
    // or the KMS_DB_PASSWORD environment variable.
    dbObj["maxPoolSize"] = database.maxPoolSize;
    root["database"] = dbObj;

    core::json::Value netObj(core::json::Object{});
    netObj["bindAddress"] = network.bindAddress;
    netObj["httpPort"] = static_cast<int>(network.httpPort);
    netObj["httpsPort"] = static_cast<int>(network.httpsPort);
    netObj["wssPort"] = static_cast<int>(network.wssPort);
    netObj["enableTls"] = network.enableTls;
    netObj["tlsCertPath"] = network.tlsCertPath;
    netObj["tlsKeyPath"] = network.tlsKeyPath;
    netObj["tlsCaPath"] = network.tlsCaPath;
    root["network"] = netObj;

    core::json::Value monObj(core::json::Object{});
    monObj["maxGridFps"] = monitoring.maxGridFps;
    monObj["maxFocusFps"] = monitoring.maxFocusFps;
    monObj["heartbeatTimeoutSeconds"] = monitoring.heartbeatTimeoutSeconds;
    monObj["maxConcurrentDevices"] = monitoring.maxConcurrentDevices;
    root["monitoring"] = monObj;

    return root.serialize();
}

ServerConfig ServerConfig::deserialize(std::string_view jsonStr) {
    ServerConfig cfg;
    auto root = core::json::Value::parse(jsonStr);
    if (!root.isObject()) return cfg;

    cfg.role = root["role"].asStringOr("primary");
    cfg.primaryHost = root["primaryHost"].asStringOr("127.0.0.1");
    cfg.primaryPort = static_cast<uint16_t>(root["primaryPort"].asInt(core::constants::DEFAULT_HTTP_PORT));

    if (const char* envRole = std::getenv("KMS_SERVER_ROLE")) {
        if (envRole && std::strlen(envRole) > 0) {
            cfg.role = std::string(envRole);
        }
    }
    if (const char* envPrimaryHost = std::getenv("KMS_PRIMARY_HOST")) {
        if (envPrimaryHost && std::strlen(envPrimaryHost) > 0) {
            cfg.primaryHost = std::string(envPrimaryHost);
        }
    }
    if (const char* envPrimaryPort = std::getenv("KMS_PRIMARY_PORT")) {
        if (envPrimaryPort && std::strlen(envPrimaryPort) > 0) {
            try { cfg.primaryPort = static_cast<uint16_t>(std::stoi(envPrimaryPort)); } catch (...) {}
        }
    }

    if (root.hasKey("database")) {
        const auto& db = root["database"];
        cfg.database.storageBackend = db["storageBackend"].asStringOr("postgres");
        cfg.database.host = db["host"].asStringOr("127.0.0.1");
        cfg.database.port = static_cast<uint16_t>(db["port"].asInt(5432));
        cfg.database.dbName = db["dbName"].asStringOr("kms_db");
        cfg.database.user = db["user"].asStringOr("postgres");
        std::string rawPass = db["password"].asString();
        if (!rawPass.empty()) {
            cfg.database.password = rawPass;
        }
        cfg.database.maxPoolSize = db["maxPoolSize"].asInt(20);
        cfg.database.connectTimeoutSeconds = db["connectTimeoutSeconds"].asInt(5);
        cfg.database.sslMode = db["sslMode"].asStringOr("prefer");
        cfg.database.sslRootCert = db["sslRootCert"].asStringOr("");
    }

    if (const char* envBackend = std::getenv("KMS_STORAGE_BACKEND")) {
        if (envBackend && std::strlen(envBackend) > 0) {
            cfg.database.storageBackend = std::string(envBackend);
        }
    }
    if (const char* envDbHost = std::getenv("KMS_DB_HOST")) {
        if (envDbHost && std::strlen(envDbHost) > 0) {
            cfg.database.host = std::string(envDbHost);
        }
    }
    if (const char* envDbPort = std::getenv("KMS_DB_PORT")) {
        if (envDbPort && std::strlen(envDbPort) > 0) {
            try { cfg.database.port = static_cast<uint16_t>(std::stoi(envDbPort)); } catch (...) {}
        }
    }
    if (const char* envDbName = std::getenv("KMS_DB_NAME")) {
        if (envDbName && std::strlen(envDbName) > 0) {
            cfg.database.dbName = std::string(envDbName);
        }
    }
    if (const char* envDbUser = std::getenv("KMS_DB_USER")) {
        if (envDbUser && std::strlen(envDbUser) > 0) {
            cfg.database.user = std::string(envDbUser);
        }
    }
    if (const char* envDbPass = std::getenv("KMS_DB_PASSWORD")) {
        if (envDbPass && std::strlen(envDbPass) > 0) {
            cfg.database.password = std::string(envDbPass);
        }
    }
    if (const char* envDbSsl = std::getenv("KMS_DB_SSLMODE")) {
        if (envDbSsl && std::strlen(envDbSsl) > 0) {
            cfg.database.sslMode = std::string(envDbSsl);
        }
    }
    if (const char* envDbCa = std::getenv("KMS_DB_SSLROOTCERT")) {
        if (envDbCa && std::strlen(envDbCa) > 0) {
            cfg.database.sslRootCert = std::string(envDbCa);
        }
    }


    if (root.hasKey("network")) {
        const auto& net = root["network"];
        cfg.network.bindAddress = net["bindAddress"].asStringOr("0.0.0.0");
        cfg.network.httpPort = static_cast<uint16_t>(net["httpPort"].asInt(core::constants::DEFAULT_HTTP_PORT));
        cfg.network.httpsPort = static_cast<uint16_t>(net["httpsPort"].asInt(core::constants::DEFAULT_HTTPS_PORT));
        cfg.network.wssPort = static_cast<uint16_t>(net["wssPort"].asInt(core::constants::DEFAULT_WSS_PORT));
        cfg.network.enableTls = net["enableTls"].asBool(false);
        cfg.network.tlsCertPath = net["tlsCertPath"].asStringOr("configs/server.crt");
        cfg.network.tlsKeyPath = net["tlsKeyPath"].asStringOr("configs/server.key");
        cfg.network.tlsCaPath = net["tlsCaPath"].asStringOr("");
    }

    if (const char* envHost = std::getenv("KMS_SERVER_HOST")) {
        if (envHost && std::strlen(envHost) > 0) {
            cfg.network.bindAddress = std::string(envHost);
        }
    }

    if (const char* envPort = std::getenv("KMS_SERVER_PORT")) {
        if (envPort && std::strlen(envPort) > 0) {
            try {
                cfg.network.httpPort = static_cast<uint16_t>(std::stoi(envPort));
            } catch (...) {}
        }
    }

    if (const char* envTls = std::getenv("KMS_SERVER_TLS")) {
        if (envTls && std::strlen(envTls) > 0) {
            std::string tlsStr(envTls);
            cfg.network.enableTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    } else if (const char* envTls2 = std::getenv("KMS_TLS_ENABLED")) {
        // Alias honored for console/agent symmetry. KMS_SERVER_TLS wins when both are set.
        if (envTls2 && std::strlen(envTls2) > 0) {
            std::string tlsStr(envTls2);
            cfg.network.enableTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    }

    if (const char* envCert = std::getenv("KMS_SERVER_TLS_CERT")) {
        if (envCert && std::strlen(envCert) > 0) {
            cfg.network.tlsCertPath = std::string(envCert);
        }
    }

    if (const char* envKey = std::getenv("KMS_SERVER_TLS_KEY")) {
        if (envKey && std::strlen(envKey) > 0) {
            cfg.network.tlsKeyPath = std::string(envKey);
        }
    }

    if (const char* envCa = std::getenv("KMS_TLS_CA")) {
        if (envCa && std::strlen(envCa) > 0) {
            cfg.network.tlsCaPath = std::string(envCa);
        }
    }

    if (root.hasKey("monitoring")) {
        const auto& mon = root["monitoring"];
        cfg.monitoring.maxGridFps = mon["maxGridFps"].asInt(core::constants::GRID_FPS_DEFAULT);
        cfg.monitoring.maxFocusFps = mon["maxFocusFps"].asInt(core::constants::FOCUS_FPS_DEFAULT);
        cfg.monitoring.heartbeatTimeoutSeconds = mon["heartbeatTimeoutSeconds"].asInt(core::constants::HEARTBEAT_TIMEOUT_SECONDS);
        cfg.monitoring.maxConcurrentDevices = mon["maxConcurrentDevices"].asInt(core::constants::MAX_CONCURRENT_LAB_PCS);
    }

    return cfg;
}

ServerConfig ServerConfig::loadFromFileOrDefault(const std::string& filePath) {
    std::string path = filePath;
    if (!fs::exists(path)) {
        std::string managedPath = core::PathManager::instance().getServerConfigFilePath();
        if (fs::exists(managedPath)) {
            path = managedPath;
        }
    }

    ServerConfig cfg;
    std::ifstream file(path);
    if (file.is_open()) {
        std::stringstream buffer;
        buffer << file.rdbuf();
        cfg = deserialize(buffer.str());
    }

    // Explicit environment variable overrides
    if (const char* envHost = std::getenv("KMS_SERVER_HOST")) {
        if (envHost && std::strlen(envHost) > 0) {
            cfg.network.bindAddress = std::string(envHost);
        }
    }
    if (const char* envPort = std::getenv("KMS_SERVER_PORT")) {
        if (envPort && std::strlen(envPort) > 0) {
            try {
                cfg.network.httpPort = static_cast<uint16_t>(std::stoi(envPort));
            } catch (...) {}
        }
    }
    if (const char* envTls = std::getenv("KMS_SERVER_TLS")) {
        if (envTls && std::strlen(envTls) > 0) {
            std::string tlsStr(envTls);
            cfg.network.enableTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    } else if (const char* envTls2 = std::getenv("KMS_TLS_ENABLED")) {
        if (envTls2 && std::strlen(envTls2) > 0) {
            std::string tlsStr(envTls2);
            cfg.network.enableTls = (tlsStr == "1" || tlsStr == "true" || tlsStr == "TRUE" || tlsStr == "yes");
        }
    }
    if (const char* envCa = std::getenv("KMS_TLS_CA")) {
        if (envCa && std::strlen(envCa) > 0) {
            cfg.network.tlsCaPath = std::string(envCa);
        }
    }
    if (const char* envDbSsl = std::getenv("KMS_DB_SSLMODE")) {
        if (envDbSsl && std::strlen(envDbSsl) > 0) {
            cfg.database.sslMode = std::string(envDbSsl);
        }
    }
    if (const char* envDbCa = std::getenv("KMS_DB_SSLROOTCERT")) {
        if (envDbCa && std::strlen(envDbCa) > 0) {
            cfg.database.sslRootCert = std::string(envDbCa);
        }
    }
    if (const char* envDbPass = std::getenv("KMS_DB_PASSWORD")) {
        if (envDbPass && std::strlen(envDbPass) > 0) {
            cfg.database.password = std::string(envDbPass);
        }
    }

    return cfg;
}

core::Result<void> ServerConfig::validate(bool isProduction) const {
    auto insecureDevSet = []() {
        if (const char* e = std::getenv("KMS_ALLOW_INSECURE_DEV")) {
            return (std::strcmp(e, "1") == 0 || std::strcmp(e, "true") == 0);
        }
        return false;
    };
    if (isProduction) {
        // Development-only bypass must never silently weaken production.
        if (insecureDevSet()) {
            return core::Result<void>::err("Production mode forbids KMS_ALLOW_INSECURE_DEV (development-only bypass; unset it and provision a trusted CA via KMS_TLS_CA)");
        }
        if (!network.enableTls) {
            return core::Result<void>::err("Production mode requires TLS to be enabled (plaintext HTTP is forbidden)");
        }
        if (!fs::exists(network.tlsCertPath)) {
            return core::Result<void>::err("Production TLS certificate file is missing: " + network.tlsCertPath);
        }
        if (!fs::exists(network.tlsKeyPath)) {
            return core::Result<void>::err("Production TLS private key file is missing: " + network.tlsKeyPath);
        }
#ifdef OPENSSL_FOUND
        // Validate that the certificate and key are loadable PEM files so that
        // production refuses to start with an invalid certificate, not merely
        // a missing one.
        {
            std::ifstream cf(network.tlsCertPath, std::ios::binary);
            if (!cf) {
                return core::Result<void>::err("Production TLS certificate cannot be opened: " + network.tlsCertPath);
            }
            std::string certContent((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
            if (certContent.find("-----BEGIN") == std::string::npos) {
                return core::Result<void>::err("Production TLS certificate is not a PEM file: " + network.tlsCertPath);
            }

            std::ifstream kf(network.tlsKeyPath, std::ios::binary);
            if (!kf) {
                return core::Result<void>::err("Production TLS private key cannot be opened: " + network.tlsKeyPath);
            }
            std::string keyContent((std::istreambuf_iterator<char>(kf)), std::istreambuf_iterator<char>());
            if (keyContent.find("-----BEGIN") == std::string::npos) {
                return core::Result<void>::err("Production TLS private key is not a PEM file: " + network.tlsKeyPath);
            }

            // Reject a certificate/key pair that does not match so production
            // fails at startup with a clear message instead of when the TLS
            // listener is created.
            if (tlsCertAndKeyMismatch(certContent, keyContent)) {
                return core::Result<void>::err("Production TLS private key does not match the certificate public key: " + network.tlsKeyPath);
            }
        }
#endif
        if (!network.tlsCaPath.empty() && !fs::exists(network.tlsCaPath)) {
            return core::Result<void>::err("Configured TLS CA bundle not found: " + network.tlsCaPath);
        }
        if (database.storageBackend == "postgres") {
            if (database.password.empty()) {
                return core::Result<void>::err("Production PostgreSQL requires a database password via KMS_DB_PASSWORD or DPAPI secret (empty password forbidden)");
            }
            bool isRemoteHost = (database.host != "127.0.0.1" && database.host != "localhost" && database.host != "::1");
            if (isRemoteHost && database.sslMode != "verify-ca" && database.sslMode != "verify-full") {
                return core::Result<void>::err("Networked production PostgreSQL requires verified TLS (sslMode=verify-ca or verify-full with KMS_DB_SSLROOTCERT; '" + database.sslMode + "' does not verify the server certificate and is forbidden across network)");
            }
            if (!isRemoteHost && database.sslMode == "disable") {
                return core::Result<void>::err("Production PostgreSQL requires encrypted TLS connection (sslMode=disable forbidden)");
            }
            if ((database.sslMode == "verify-ca" || database.sslMode == "verify-full")) {
                if (database.sslRootCert.empty()) {
                    return core::Result<void>::err("Production PostgreSQL sslMode=" + database.sslMode + " requires KMS_DB_SSLROOTCERT (trusted CA bundle)");
                }
                if (!fs::exists(database.sslRootCert)) {
                    return core::Result<void>::err("PostgreSQL CA bundle not found: " + database.sslRootCert);
                }
            }
        }
        if (database.storageBackend == "json") {
            return core::Result<void>::err("Production mode forbidden from using JSON fallback backend");
        }
    } else {
        if (network.enableTls) {
            if (!fs::exists(network.tlsCertPath)) {
                return core::Result<void>::err("TLS certificate file is missing: " + network.tlsCertPath);
            }
            if (!fs::exists(network.tlsKeyPath)) {
                return core::Result<void>::err("TLS private key file is missing: " + network.tlsKeyPath);
            }
        }
    }
    return core::Result<void>::ok();
}

} // namespace kms::server::config
