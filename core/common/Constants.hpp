#pragma once

#include <cstdint>
#include <string_view>

namespace kms::core::constants {

inline constexpr std::string_view APP_NAME = "KMS";
inline constexpr std::string_view APP_LONG_NAME = "Karunya Monitoring System";
inline constexpr std::string_view APP_VERSION = "1.0.0";

// Networking Defaults
inline constexpr uint16_t DEFAULT_HTTP_PORT = 8080;
inline constexpr uint16_t DEFAULT_HTTPS_PORT = 8443;
inline constexpr uint16_t DEFAULT_WSS_PORT = 8444;
inline constexpr uint16_t MDNS_DISCOVERY_PORT = 5353;
inline constexpr uint16_t UDP_BEACON_PORT = 5353;
inline constexpr std::string_view MDNS_SERVICE_TYPE = "_kms._tcp.local";

// Timeouts and Intervals (seconds)
inline constexpr int HEARTBEAT_INTERVAL_SECONDS = 5;
inline constexpr int HEARTBEAT_TIMEOUT_SECONDS = 15;
inline constexpr int RECONNECT_INITIAL_DELAY_MS = 1000;
inline constexpr int RECONNECT_MAX_DELAY_MS = 10000;

// Streaming Targets
inline constexpr int GRID_FPS_DEFAULT = 2;
inline constexpr int FOCUS_FPS_DEFAULT = 10;
inline constexpr int GRID_THUMBNAIL_WIDTH = 320;
inline constexpr int GRID_THUMBNAIL_HEIGHT = 180;

// Max Lab Scalability Target
inline constexpr int MAX_CONCURRENT_LAB_PCS = 60;
inline constexpr size_t MAX_CONCURRENT_HTTP_CLIENTS = 256;

// Size limits (bytes)
inline constexpr size_t MAX_REQUEST_BODY_BYTES = 16 * 1024 * 1024; // 16 MB max HTTP body
inline constexpr size_t MAX_AGENT_RESPONSE_BYTES = 4 * 1024 * 1024; // 4 MB max agent response body

} // namespace kms::core::constants
