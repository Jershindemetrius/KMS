#include "WebSocketServer.hpp"
#include "apps/kms-server/services/DeviceRegistryService.hpp"
#include "core/security/CryptoUtils.hpp"
#include "core/logging/Logger.hpp"
#include <algorithm>

namespace kms::server::http {

static constexpr std::string_view WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

WebSocketServer& WebSocketServer::instance() {
    static WebSocketServer s_instance;
    return s_instance;
}

bool WebSocketServer::isUpgradeRequest(const HttpRequest& req) noexcept {
    auto itUpgrade = req.headers.find("upgrade");
    auto itConn = req.headers.find("connection");
    if (itUpgrade == req.headers.end() || itConn == req.headers.end()) {
        return false;
    }
    std::string up = itUpgrade->second;
    std::string conn = itConn->second;
    std::transform(up.begin(), up.end(), up.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(conn.begin(), conn.end(), conn.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return (up.find("websocket") != std::string::npos && conn.find("upgrade") != std::string::npos);
}

std::string WebSocketServer::computeAcceptKey(std::string_view clientKey) {
    std::string combined = std::string(clientKey) + std::string(WS_GUID);
    auto rawSha1 = core::security::CryptoUtils::sha1Raw(reinterpret_cast<const uint8_t*>(combined.data()), combined.size());
    return core::security::CryptoUtils::base64Encode(rawSha1.data(), rawSha1.size());
}

HttpResponse WebSocketServer::createUpgradeResponse(const HttpRequest& req) {
    std::string clientKey;
    auto itKey = req.headers.find("sec-websocket-key");
    if (itKey != req.headers.end()) {
        clientKey = itKey->second;
    }

    if (clientKey.empty()) {
        return HttpResponse::error(400, "Missing Sec-WebSocket-Key in WebSocket upgrade request");
    }

    std::string acceptKey = computeAcceptKey(clientKey);

    HttpResponse resp;
    resp.statusCode = 101;
    resp.statusText = "Switching Protocols";
    resp.headers["Upgrade"] = "websocket";
    resp.headers["Connection"] = "Upgrade";
    resp.headers["Sec-WebSocket-Accept"] = acceptKey;
    return resp;
}

std::vector<uint8_t> WebSocketServer::encodeFrame(std::string_view text, WsOpcode opcode) {
    return encodeFrame(reinterpret_cast<const uint8_t*>(text.data()), text.size(), opcode);
}

std::vector<uint8_t> WebSocketServer::encodeFrame(const uint8_t* data, size_t length, WsOpcode opcode) {
    std::vector<uint8_t> frame;
    uint8_t firstByte = 0x80 | (static_cast<uint8_t>(opcode) & 0x0F);
    frame.push_back(firstByte);

    if (length <= 125) {
        frame.push_back(static_cast<uint8_t>(length));
    } else if (length <= 65535) {
        frame.push_back(126);
        frame.push_back(static_cast<uint8_t>((length >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(length & 0xFF));
    } else {
        frame.push_back(127);
        for (int i = 7; i >= 0; --i) {
            frame.push_back(static_cast<uint8_t>((length >> (i * 8)) & 0xFF));
        }
    }

    if (data && length > 0) {
        frame.insert(frame.end(), data, data + length);
    }
    return frame;
}

core::Result<WsFrame> WebSocketServer::decodeFrame(const uint8_t* data, size_t length, size_t& bytesConsumed) {
    bytesConsumed = 0;
    if (length < 2) {
        return core::Result<WsFrame>::err("Incomplete WebSocket frame header");
    }

    uint8_t b0 = data[0];
    uint8_t b1 = data[1];

    bool fin = (b0 & 0x80) != 0;
    auto opcode = static_cast<WsOpcode>(b0 & 0x0F);
    bool masked = (b1 & 0x80) != 0;
    uint64_t payloadLen = b1 & 0x7F;

    size_t headerSize = 2;
    if (payloadLen == 126) {
        if (length < 4) return core::Result<WsFrame>::err("Incomplete 16-bit length frame");
        payloadLen = (static_cast<uint64_t>(data[2]) << 8) | static_cast<uint64_t>(data[3]);
        headerSize = 4;
    } else if (payloadLen == 127) {
        if (length < 10) return core::Result<WsFrame>::err("Incomplete 64-bit length frame");
        payloadLen = 0;
        for (int i = 0; i < 8; ++i) {
            payloadLen = (payloadLen << 8) | static_cast<uint64_t>(data[2 + i]);
        }
        headerSize = 10;
    }

    uint8_t maskKey[4] = {0};
    if (masked) {
        if (length < headerSize + 4) return core::Result<WsFrame>::err("Incomplete mask key");
        maskKey[0] = data[headerSize + 0];
        maskKey[1] = data[headerSize + 1];
        maskKey[2] = data[headerSize + 2];
        maskKey[3] = data[headerSize + 3];
        headerSize += 4;
    }

    if (length < headerSize + payloadLen) {
        return core::Result<WsFrame>::err("Incomplete frame payload");
    }

    WsFrame f;
    f.fin = fin;
    f.opcode = opcode;
    f.payload.resize(static_cast<size_t>(payloadLen));

    for (size_t i = 0; i < payloadLen; ++i) {
        uint8_t b = data[headerSize + i];
        if (masked) {
            b ^= maskKey[i % 4];
        }
        f.payload[i] = b;
    }

    bytesConsumed = headerSize + static_cast<size_t>(payloadLen);
    return core::Result<WsFrame>::ok(std::move(f));
}

void WebSocketServer::registerClient(const std::string& clientId, const std::string& token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clientTokens[clientId] = token;
    KMS_LOG_INFO("WebSocket client registered: " + clientId);
}

void WebSocketServer::unregisterClient(const std::string& clientId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_clientTokens.erase(clientId);
    KMS_LOG_INFO("WebSocket client disconnected: " + clientId);
}

bool WebSocketServer::hasClient(const std::string& clientId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_clientTokens.find(clientId) != m_clientTokens.end();
}

void WebSocketServer::pushCommand(const std::string& clientId, const std::string& action, const std::string& payload) {
    // Deliver instantly to device registry queue
    services::DeviceRegistryService::instance().queueCommand(clientId, action, payload);
    KMS_LOG_INFO("WebSocket push dispatched command '" + action + "' to device " + clientId);
}

void WebSocketServer::broadcastCommand(const std::string& action, const std::string& payload) {
    services::DeviceRegistryService::instance().queueBroadcastCommand(action, payload);
    KMS_LOG_INFO("WebSocket broadcast dispatched command '" + action + "' to all connected devices");
}

} // namespace kms::server::http
