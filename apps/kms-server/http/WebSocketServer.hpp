#pragma once

#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "core/common/Result.hpp"
#include <string>
#include <vector>
#include <map>
#include <mutex>
#include <functional>
#include <cstdint>

namespace kms::server::http {

enum class WsOpcode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA
};

struct WsFrame {
    bool fin{true};
    WsOpcode opcode{WsOpcode::Text};
    std::vector<uint8_t> payload;
};

class WebSocketServer {
public:
    static WebSocketServer& instance();

    // Check if request is an RFC 6455 WebSocket upgrade request
    [[nodiscard]] static bool isUpgradeRequest(const HttpRequest& req) noexcept;

    // Handle WebSocket upgrade handshake (returns HTTP 101 response)
    [[nodiscard]] static HttpResponse createUpgradeResponse(const HttpRequest& req);

    // Compute Sec-WebSocket-Accept token according to RFC 6455
    [[nodiscard]] static std::string computeAcceptKey(std::string_view clientKey);

    // Encode a WebSocket frame for transmission
    [[nodiscard]] static std::vector<uint8_t> encodeFrame(std::string_view text, WsOpcode opcode = WsOpcode::Text);
    [[nodiscard]] static std::vector<uint8_t> encodeFrame(const uint8_t* data, size_t length, WsOpcode opcode = WsOpcode::Binary);

    // Decode a WebSocket frame from buffer
    [[nodiscard]] static core::Result<WsFrame> decodeFrame(const uint8_t* data, size_t length, size_t& bytesConsumed);

    // Register active agent/client WebSocket connection channel
    void registerClient(const std::string& clientId, const std::string& token);
    void unregisterClient(const std::string& clientId);
    [[nodiscard]] bool hasClient(const std::string& clientId) const;

    // Broadcast or push command to connected WebSocket agent
    void pushCommand(const std::string& clientId, const std::string& action, const std::string& payload);
    void broadcastCommand(const std::string& action, const std::string& payload);

private:
    WebSocketServer() = default;

    mutable std::mutex m_mutex;
    std::map<std::string, std::string> m_clientTokens; // clientId -> authToken
};

} // namespace kms::server::http
