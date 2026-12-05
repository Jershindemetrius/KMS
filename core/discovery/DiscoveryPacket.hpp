#pragma once

#include "core/common/Constants.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>
#include <cstdint>

namespace kms::core::discovery {

struct DiscoveryBroadcastPayload {
    std::string serviceType{std::string(constants::MDNS_SERVICE_TYPE)};
    std::string serverHostname;
    std::string ipAddress;
    uint16_t httpPort{constants::DEFAULT_HTTP_PORT};
    uint16_t httpsPort{constants::DEFAULT_HTTPS_PORT};
    uint16_t wssPort{constants::DEFAULT_WSS_PORT};
    uint16_t port{constants::DEFAULT_HTTP_PORT};
    bool enableTls{false};
    std::string serverVersion{std::string(constants::APP_VERSION)};
    uint64_t timestampEpochMs{0};
    uint64_t dbVersion{1};

    [[nodiscard]] std::string serialize() const {
        json::Value obj(json::Object{});
        obj["service"] = serviceType;
        obj["hostname"] = serverHostname;
        obj["ip"] = ipAddress;
        uint16_t effectivePort = (port != 0) ? port : (enableTls ? httpsPort : httpPort);
        obj["port"] = static_cast<int>(effectivePort);
        obj["httpPort"] = static_cast<int>(httpPort);
        obj["httpsPort"] = static_cast<int>(httpsPort);
        obj["wssPort"] = static_cast<int>(wssPort);
        obj["enableTls"] = enableTls;
        obj["version"] = serverVersion;
        obj["timestamp"] = static_cast<int64_t>(timestampEpochMs);
        obj["dbVersion"] = static_cast<int64_t>(dbVersion);
        return obj.serialize();
    }

    [[nodiscard]] static DiscoveryBroadcastPayload deserialize(std::string_view jsonStr) {
        DiscoveryBroadcastPayload p;
        auto val = json::Value::parse(jsonStr);
        if (val.isObject()) {
            p.serviceType = val["service"].asStringOr(std::string(constants::MDNS_SERVICE_TYPE));
            p.serverHostname = val["hostname"].asString();
            p.ipAddress = val["ip"].asString();
            p.httpPort = static_cast<uint16_t>(val["httpPort"].asInt(constants::DEFAULT_HTTP_PORT));
            p.httpsPort = static_cast<uint16_t>(val["httpsPort"].asInt(constants::DEFAULT_HTTPS_PORT));
            p.wssPort = static_cast<uint16_t>(val["wssPort"].asInt(constants::DEFAULT_WSS_PORT));
            p.enableTls = val["enableTls"].asBool(false);
            if (val.hasKey("port")) {
                p.port = static_cast<uint16_t>(val["port"].asInt(p.enableTls ? p.httpsPort : p.httpPort));
            } else {
                p.port = p.enableTls ? p.httpsPort : p.httpPort;
            }
            p.serverVersion = val["version"].asStringOr(std::string(constants::APP_VERSION));
            p.timestampEpochMs = static_cast<uint64_t>(val["timestamp"].asInt64(0));
            p.dbVersion = static_cast<uint64_t>(val["dbVersion"].asInt64(1));
        }
        return p;
    }
};

} // namespace kms::core::discovery
