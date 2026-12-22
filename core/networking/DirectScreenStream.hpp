#pragma once

// ============================================================================
// KMS Direct Screen Streaming (LAN peer-to-peer, Veyon-style)
//
// Screen frames are sent directly from the student agent (server) to the
// faculty console (client) over a TCP connection on the local network. The
// central KMS server is never in the frame path. The agent advertises its
// MAC address during the handshake so the console can verify it reached the
// intended physical workstation.
//
// Wire protocol (all integers little-endian):
//   Handshake: "KMSSTREAM/1 <mac>\n"  (sent by agent -> console)
//   Frame header (40 bytes):
//     0..3   magic "KMSF"
//     4..7   width  (uint32)
//     8..11  height (uint32)
//     12..15 stride (uint32)
//     16..19 codec  (uint32, 1 = QOI)
//     20..23 payloadSize (uint32)
//     24..31 timestampMs (uint64)
//     32..39 sequence (uint64)
//   Followed by payloadSize bytes.
// ============================================================================

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kms::core::networking {

inline constexpr uint32_t DIRECT_STREAM_MAGIC = 0x46534D4Bu; // "KMSF" little-endian
inline constexpr uint8_t DIRECT_STREAM_CODEC_QOI = 1;
inline constexpr size_t DIRECT_STREAM_HEADER_SIZE = 40;
inline constexpr size_t DIRECT_STREAM_MAX_PAYLOAD = 64u * 1024u * 1024u;

struct DirectScreenFrame {
    int width{0};
    int height{0};
    int stride{0};
    uint8_t codec{DIRECT_STREAM_CODEC_QOI};
    uint64_t timestampMs{0};
    uint64_t sequence{0};
    std::vector<uint8_t> payload;
};

class DirectScreenStreamServer {
public:
    DirectScreenStreamServer();
    ~DirectScreenStreamServer();

    DirectScreenStreamServer(const DirectScreenStreamServer&) = delete;
    DirectScreenStreamServer& operator=(const DirectScreenStreamServer&) = delete;

    // Start listening on bindPort (0 -> constants::getDirectStreamPort()).
    bool start(const std::string& macAddress, uint16_t bindPort = 0);
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] uint16_t port() const noexcept;
    [[nodiscard]] size_t clientCount() const noexcept;

    // Called from the capture callback. Encodes BGRA -> QOI once and wakes
    // all connected console clients. Never blocks on slow clients.
    void submitFrame(const uint8_t* pixels, int width, int height, int stride,
                     uint64_t timestampMs, uint64_t sequence);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

class DirectScreenStreamClient {
public:
    DirectScreenStreamClient();
    ~DirectScreenStreamClient();

    DirectScreenStreamClient(const DirectScreenStreamClient&) = delete;
    DirectScreenStreamClient& operator=(const DirectScreenStreamClient&) = delete;

    // Connect to an agent at host:port. If expectedMac is non-empty the
    // agent's handshake MAC must match (normalised comparison).
    void start(const std::string& host, uint16_t port, const std::string& expectedMac = "");
    void stop();

    [[nodiscard]] bool isActive() const noexcept;
    [[nodiscard]] bool isConnected() const noexcept;
    [[nodiscard]] bool getLatestFrame(DirectScreenFrame& out, uint64_t& outSequence) const;
    [[nodiscard]] std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace kms::core::networking
