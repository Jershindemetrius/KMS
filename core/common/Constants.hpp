#pragma once

#include <cstdint>
#include <string_view>
#include <string>
#include <cstdlib>

namespace kms::core::constants {

inline constexpr std::string_view APP_NAME = "KMS";
inline constexpr std::string_view APP_LONG_NAME = "Karunya Monitoring System";
inline constexpr std::string_view APP_VERSION = "1.0.0";

// Networking Defaults
inline constexpr uint16_t DEFAULT_HTTP_PORT = 8080;
inline constexpr uint16_t DEFAULT_HTTPS_PORT = 8443;
inline constexpr uint16_t DEFAULT_WSS_PORT = 8444;
inline constexpr uint16_t MDNS_DISCOVERY_PORT = 5353;
inline constexpr uint16_t UDP_BEACON_PORT = 34567;
inline constexpr uint16_t UDP_BEACON_PORT_MIN = 34000;
inline constexpr uint16_t UDP_BEACON_PORT_MAX = 35000;
inline constexpr std::string_view MDNS_SERVICE_TYPE = "_kms._tcp.local";
inline constexpr std::string_view UDP_BEACON_PORT_ENV = "KMS_UDP_BEACON_PORT";

// Returns the UDP beacon port, allowing override via KMS_UDP_BEACON_PORT environment variable.
// Validates that the port is within the safe range [34000, 35000] to avoid well-known ports.
inline uint16_t getUdpBeaconPort() {
    if (const char* envPort = std::getenv(UDP_BEACON_PORT_ENV.data())) {
        try {
            int port = std::stoi(envPort);
            if (port >= UDP_BEACON_PORT_MIN && port <= UDP_BEACON_PORT_MAX) {
                return static_cast<uint16_t>(port);
            }
        } catch (...) {
            // Fall through to default
        }
    }
    return UDP_BEACON_PORT;
}

// Timeouts and Intervals (seconds)
inline constexpr int HEARTBEAT_INTERVAL_SECONDS = 5;
inline constexpr int HEARTBEAT_TIMEOUT_SECONDS = 15;
inline constexpr int RECONNECT_INITIAL_DELAY_MS = 1000;
inline constexpr int RECONNECT_MAX_DELAY_MS = 10000;

// Restriction release timeout when server is unreachable (seconds).
// Default 60s. Override via KMS_RESTRICTION_RELEASE_TIMEOUT_SEC environment variable.
inline constexpr int RESTRICTION_RELEASE_TIMEOUT_SECONDS = 60;
inline constexpr std::string_view RESTRICTION_RELEASE_TIMEOUT_ENV = "KMS_RESTRICTION_RELEASE_TIMEOUT_SEC";

// Returns the restriction release timeout, allowing override via KMS_RESTRICTION_RELEASE_TIMEOUT_SEC.
inline int getRestrictionReleaseTimeoutSec() {
    if (const char* envSec = std::getenv(RESTRICTION_RELEASE_TIMEOUT_ENV.data())) {
        try {
            int sec = std::stoi(envSec);
            if (sec >= 1 && sec <= 3600) {
                return sec;
            }
        } catch (...) {
            // Fall through to default
        }
    }
    return RESTRICTION_RELEASE_TIMEOUT_SECONDS;
}

// Streaming Targets
inline constexpr int GRID_FPS_DEFAULT = 3;
inline constexpr int FOCUS_FPS_DEFAULT = 10;
inline constexpr int GRID_THUMBNAIL_WIDTH = 640;
inline constexpr int GRID_THUMBNAIL_HEIGHT = 360;
inline constexpr int FOCUS_WIDTH_DEFAULT = 1920;
inline constexpr int FOCUS_HEIGHT_DEFAULT = 1080;
inline constexpr int FOCUS_WIDTH_MAX = 3840;
inline constexpr int FOCUS_HEIGHT_MAX = 2160;
inline constexpr int FOCUS_FPS_MIN = 5;
inline constexpr int FOCUS_FPS_MAX = 30;
inline constexpr int FOCUS_MAX_DURATION_MIN = 30;
inline constexpr int FOCUS_CONSOLE_IDLE_STOP_SEC = 15;
inline constexpr int FOCUS_MAX_PER_FACULTY = 1;
inline constexpr int FOCUS_GLOBAL_MAX_DEFAULT = 4;

// Direct LAN screen-streaming port. Screen frames travel directly from the
// student agent to the faculty console (Veyon-style peer-to-peer), never via
// the central server. Overridable with KMS_DIRECT_STREAM_PORT.
inline constexpr uint16_t DIRECT_STREAM_PORT = 8555;
inline constexpr std::string_view DIRECT_STREAM_PORT_ENV = "KMS_DIRECT_STREAM_PORT";

inline uint16_t getDirectStreamPort() {
    if (const char* envPort = std::getenv(DIRECT_STREAM_PORT_ENV.data())) {
        try {
            int port = std::stoi(envPort);
            if (port >= 1024 && port <= 65535) {
                return static_cast<uint16_t>(port);
            }
        } catch (...) {}
    }
    return DIRECT_STREAM_PORT;
}

// Max Lab Scalability Target
inline constexpr int MAX_CONCURRENT_LAB_PCS = 60;
inline constexpr size_t MAX_CONCURRENT_HTTP_CLIENTS = 256;

// Size limits (bytes)
inline constexpr size_t MAX_REQUEST_BODY_BYTES = 16 * 1024 * 1024; // 16 MB max HTTP body
inline constexpr size_t MAX_AGENT_RESPONSE_BYTES = 4 * 1024 * 1024; // 4 MB max agent response body

} // namespace kms::core::constants
