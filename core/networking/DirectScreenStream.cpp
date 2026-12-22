#include "DirectScreenStream.hpp"
#include "SocketCompat.hpp"
#include "WinsockGuard.hpp"
#include "core/common/Constants.hpp"
#include "core/logging/Logger.hpp"
#include "core/media/QoiCodec.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/select.h>
#endif

namespace kms::core::networking {

namespace {

constexpr int kConnectTimeoutMs = 2000;
constexpr int kReadSliceMs = 500;
constexpr int kSendTimeoutMs = 3000;

void writeU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

void writeU64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
}

uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t readU64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (8 * i);
    return v;
}

std::string normalizeMac(const std::string& raw) {
    std::string out;
    out.reserve(12);
    for (unsigned char c : raw) {
        if (std::isxdigit(c)) out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

void setBlocking(socket_t s, bool blocking) {
#ifdef _WIN32
    u_long mode = blocking ? 0 : 1;
    ioctlsocket(s, FIONBIO, &mode);
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) fcntl(s, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK));
#endif
}

void setSendTimeout(socket_t s, int ms) {
#ifdef _WIN32
    DWORD t = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
#else
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

bool sendAll(socket_t s, const uint8_t* data, size_t len) {
    size_t sentTotal = 0;
    while (sentTotal < len) {
        int chunk = static_cast<int>(std::min<size_t>(len - sentTotal, 1u << 20));
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags |= MSG_NOSIGNAL;
#endif
        auto n = send(s, reinterpret_cast<const char*>(data + sentTotal), chunk, flags);
        if (n <= 0) return false;
        sentTotal += static_cast<size_t>(n);
    }
    return true;
}

bool sendLine(socket_t s, const std::string& line) {
    return sendAll(s, reinterpret_cast<const uint8_t*>(line.data()), line.size());
}

// Waits up to timeoutMs for readability. Returns false on timeout/stop.
bool waitReadable(socket_t s, int timeoutMs, const std::atomic<bool>& running) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (running.load()) {
        int remaining = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count());
        if (remaining <= 0) return false;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv{};
        tv.tv_sec = remaining / 1000;
        tv.tv_usec = (remaining % 1000) * 1000;
#ifdef _WIN32
        int r = select(0, &rfds, nullptr, nullptr, &tv);
#else
        int r = select(s + 1, &rfds, nullptr, nullptr, &tv);
#endif
        if (r > 0) return FD_ISSET(s, &rfds) != 0;
        if (r == 0) return false;
#ifndef _WIN32
        if (errno == EINTR) continue;
#endif
        return false;
    }
    return false;
}

enum class ReadResult { Ok, Closed, Timeout };

// Reads exactly len bytes, checking the running flag while waiting.
ReadResult readExact(socket_t s, uint8_t* buf, size_t len, const std::atomic<bool>& running) {
    size_t got = 0;
    while (got < len) {
        if (!running.load()) return ReadResult::Timeout;
        if (!waitReadable(s, kReadSliceMs, running)) {
            if (!running.load()) return ReadResult::Timeout;
            continue;
        }
        auto n = recv(s, reinterpret_cast<char*>(buf + got),
                      static_cast<int>(std::min<size_t>(len - got, 1u << 20)), 0);
        if (n == 0) return ReadResult::Closed;
        if (n < 0) {
#ifndef _WIN32
            if (errno == EINTR) continue;
#endif
            return ReadResult::Closed;
        }
        got += static_cast<size_t>(n);
    }
    return ReadResult::Ok;
}

socket_t connectWithTimeout(const std::string& host, uint16_t port, int timeoutMs,
                            const std::atomic<bool>& running, std::string& outError) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        outError = "resolve failed";
        return INVALID_SOCK;
    }

    socket_t result = INVALID_SOCK;
    for (addrinfo* ai = res; ai && result == INVALID_SOCK; ai = ai->ai_next) {
        socket_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCK) continue;

        setBlocking(s, false);
        int rc = connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        if (rc == SOCK_ERR) {
#ifdef _WIN32
            int err = WSAGetLastError();
            bool inProgress = (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS);
#else
            bool inProgress = (errno == EINPROGRESS || errno == EWOULDBLOCK);
#endif
            if (!inProgress) {
                CLOSE_SOCK(s);
                continue;
            }
            // Wait for writability
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            timeval tv{};
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
#ifdef _WIN32
            int sel = select(0, nullptr, &wfds, nullptr, &tv);
#else
            int sel = select(s + 1, nullptr, &wfds, nullptr, &tv);
#endif
            if (sel <= 0 || !running.load()) {
                CLOSE_SOCK(s);
                continue;
            }
            int soErr = 0;
#ifdef _WIN32
            int optLen = sizeof(soErr);
#else
            socklen_t optLen = sizeof(soErr);
#endif
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &optLen) != 0 || soErr != 0) {
                CLOSE_SOCK(s);
                continue;
            }
        } else if (!running.load()) {
            CLOSE_SOCK(s);
            break;
        }

        setBlocking(s, true);
        setSendTimeout(s, kSendTimeoutMs);
        result = s;
    }
    freeaddrinfo(res);
    if (result == INVALID_SOCK) outError = "connect failed";
    return result;
}

} // namespace

// ============================================================================
// DirectScreenStreamServer
// ============================================================================

struct DirectScreenStreamServer::Impl {
    std::string mac;
    uint16_t port{0};
    socket_t listenSock{INVALID_SOCK};
    std::atomic<bool> running{false};
    std::thread acceptThread;

    mutable std::mutex frameMutex;
    std::condition_variable frameCv;
    std::shared_ptr<const DirectScreenFrame> latestFrame;
    uint64_t latestSeq{0};

    mutable std::mutex clientsMutex;
    std::vector<socket_t> clientSockets;
    std::vector<std::thread> clientThreads;
    std::atomic<size_t> clientCount{0};

    void clientLoop(socket_t sock) {
        std::string handshake = "KMSSTREAM/1 " + (mac.empty() ? std::string("-") : mac) + "\n";
        if (!sendLine(sock, handshake)) {
            removeAndClose(sock);
            return;
        }

        // Read the console's matching handshake line so it knows the protocol
        // version (and so we don't stream before it is ready). Bounded wait.
        {
            std::string line;
            while (running.load() && line.size() < 256) {
                if (!waitReadable(sock, 500, running)) {
                    if (!running.load()) break;
                    continue;
                }
                uint8_t ch = 0;
                auto n = recv(sock, reinterpret_cast<char*>(&ch), 1, 0);
                if (n <= 0) break;
                if (ch == '\n') break;
                if (ch != '\r') line.push_back(static_cast<char>(ch));
            }
            if (!running.load()) {
                removeAndClose(sock);
                return;
            }
        }

        uint64_t lastSeq = 0;
        while (running.load()) {
            std::shared_ptr<const DirectScreenFrame> frame;
            {
                std::unique_lock<std::mutex> lock(frameMutex);
                frameCv.wait_for(lock, std::chrono::milliseconds(500), [this, lastSeq] {
                    return !running.load() || (latestFrame && latestSeq != lastSeq);
                });
                if (!running.load()) break;
                if (!latestFrame || latestSeq == lastSeq) continue;
                frame = latestFrame;
                lastSeq = latestSeq;
            }
            if (!frame) continue;

            uint8_t header[DIRECT_STREAM_HEADER_SIZE] = {};
            header[0] = 'K'; header[1] = 'M'; header[2] = 'S'; header[3] = 'F';
            writeU32(header + 4, static_cast<uint32_t>(frame->width));
            writeU32(header + 8, static_cast<uint32_t>(frame->height));
            writeU32(header + 12, static_cast<uint32_t>(frame->stride));
            writeU32(header + 16, static_cast<uint32_t>(frame->codec));
            writeU32(header + 20, static_cast<uint32_t>(frame->payload.size()));
            writeU64(header + 24, frame->timestampMs);
            writeU64(header + 32, frame->sequence);

            if (!sendAll(sock, header, sizeof(header)) ||
                !sendAll(sock, frame->payload.data(), frame->payload.size())) {
                break;
            }
        }
        removeAndClose(sock);
    }

    void removeAndClose(socket_t sock) {
        bool shouldClose = false;
        {
            std::lock_guard<std::mutex> lock(clientsMutex);
            auto it = std::find(clientSockets.begin(), clientSockets.end(), sock);
            if (it != clientSockets.end()) {
                clientSockets.erase(it);
                shouldClose = true;
            }
        }
        if (shouldClose) {
            CLOSE_SOCK(sock);
            if (clientCount.load() > 0) clientCount.fetch_sub(1);
        }
    }

    void acceptLoop() {
        while (running.load()) {
            if (!waitReadable(listenSock, 200, running)) continue;
            sockaddr_in addr{};
            socklen_t addrLen = sizeof(addr);
            socket_t client = accept(listenSock, reinterpret_cast<sockaddr*>(&addr), &addrLen);
            if (client == INVALID_SOCK) {
                if (!running.load()) break;
                continue;
            }
            setSendTimeout(client, kSendTimeoutMs);
            {
                std::lock_guard<std::mutex> lock(clientsMutex);
                clientSockets.push_back(client);
                clientCount.fetch_add(1);
                clientThreads.emplace_back(&Impl::clientLoop, this, client);
            }
        }
    }
};

DirectScreenStreamServer::DirectScreenStreamServer() : m_impl(std::make_unique<Impl>()) {}
DirectScreenStreamServer::~DirectScreenStreamServer() { stop(); }

bool DirectScreenStreamServer::start(const std::string& macAddress, uint16_t bindPort) {
    if (m_impl->running.load()) return true;
    core::networking::WinsockGuard::ensureInitialized();

    uint16_t port = bindPort ? bindPort : core::constants::getDirectStreamPort();

    socket_t sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCK) return false;

    int opt = 1;
#ifdef _WIN32
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCK_ERR) {
        CLOSE_SOCK(sock);
        core::Logger::instance().warn("DirectScreenStreamServer: failed to bind TCP port " + std::to_string(port));
        return false;
    }
    if (listen(sock, SOMAXCONN) == SOCK_ERR) {
        CLOSE_SOCK(sock);
        return false;
    }

    m_impl->listenSock = sock;
    m_impl->port = port;
    m_impl->mac = macAddress;
    m_impl->running.store(true);
    m_impl->acceptThread = std::thread(&Impl::acceptLoop, m_impl.get());
    core::Logger::instance().info("Direct screen stream server listening on TCP " + std::to_string(port) + " (MAC: " + macAddress + ")");
    return true;
}

void DirectScreenStreamServer::stop() {
    if (!m_impl || !m_impl->running.exchange(false)) return;
    core::networking::WinsockGuard::ensureInitialized();

    if (m_impl->listenSock != INVALID_SOCK) {
        CLOSE_SOCK(m_impl->listenSock);
        m_impl->listenSock = INVALID_SOCK;
    }
    if (m_impl->acceptThread.joinable()) m_impl->acceptThread.join();

    {
        std::lock_guard<std::mutex> lock(m_impl->clientsMutex);
        for (socket_t s : m_impl->clientSockets) CLOSE_SOCK(s);
        m_impl->clientSockets.clear();
    }
    for (auto& t : m_impl->clientThreads) {
        if (t.joinable()) t.join();
    }
    m_impl->clientThreads.clear();
    m_impl->clientCount.store(0);

    {
        std::lock_guard<std::mutex> lock(m_impl->frameMutex);
        m_impl->latestFrame.reset();
        m_impl->latestSeq = 0;
    }
}

bool DirectScreenStreamServer::isRunning() const noexcept { return m_impl && m_impl->running.load(); }
uint16_t DirectScreenStreamServer::port() const noexcept { return m_impl ? m_impl->port : 0; }
size_t DirectScreenStreamServer::clientCount() const noexcept { return m_impl ? m_impl->clientCount.load() : 0; }

void DirectScreenStreamServer::submitFrame(const uint8_t* pixels, int width, int height, int stride,
                                           uint64_t timestampMs, uint64_t sequence) {
    if (!m_impl || !m_impl->running.load() || !pixels || width <= 0 || height <= 0) return;
    if (width > 7680 || height > 4320) return;
    if (static_cast<size_t>(width) > SIZE_MAX / 4 / static_cast<size_t>(height)) return;

    // Encode once for all connected consoles (QOI = good LAN compression).
    std::vector<uint8_t> qoi = core::media::encodeQoi(pixels, width, height, true);
    if (qoi.empty()) return;

    auto frame = std::make_shared<DirectScreenFrame>();
    frame->width = width;
    frame->height = height;
    frame->stride = (stride > 0) ? stride : width * 4;
    frame->codec = DIRECT_STREAM_CODEC_QOI;
    frame->timestampMs = timestampMs;
    frame->sequence = sequence ? sequence : timestampMs;
    frame->payload = std::move(qoi);

    {
        std::lock_guard<std::mutex> lock(m_impl->frameMutex);
        m_impl->latestFrame = frame;
        m_impl->latestSeq = frame->sequence;
    }
    m_impl->frameCv.notify_all();
}

// ============================================================================
// DirectScreenStreamClient
// ============================================================================

struct DirectScreenStreamClient::Impl {
    std::string host;
    uint16_t port{0};
    std::string expectedMac;
    std::atomic<bool> running{false};
    std::atomic<bool> connected{false};
    std::thread worker;

    mutable std::mutex frameMutex;
    DirectScreenFrame latest;
    uint64_t latestSeq{0};
    bool hasFrame{false};
    mutable std::mutex errorMutex;
    std::string error;

    void setError(const std::string& e) {
        std::lock_guard<std::mutex> lock(errorMutex);
        error = e;
    }

    void workerLoop() {
        while (running.load()) {
            std::string err;
            socket_t sock = connectWithTimeout(host, port, kConnectTimeoutMs, running, err);
            if (sock == INVALID_SOCK) {
                setError(err);
                // Back off briefly before retrying.
                for (int i = 0; i < 10 && running.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }

            // Read server handshake line: "KMSSTREAM/1 <mac>\n"
            std::string line;
            bool handshakeOk = true;
            while (running.load()) {
                uint8_t ch = 0;
                ReadResult rr = readExact(sock, &ch, 1, running);
                if (rr != ReadResult::Ok) { handshakeOk = false; break; }
                if (ch == '\n') break;
                if (ch != '\r') line.push_back(static_cast<char>(ch));
                if (line.size() > 256) { handshakeOk = false; break; }
            }
            if (!handshakeOk || line.rfind("KMSSTREAM/1", 0) != 0) {
                setError("handshake failed");
                CLOSE_SOCK(sock);
                continue;
            }
            // Verify MAC identity advertised by the agent.
            std::string serverMac;
            size_t sp = line.find(' ');
            if (sp != std::string::npos) serverMac = line.substr(sp + 1);
            const std::string expectedNorm = normalizeMac(expectedMac);
            const std::string serverNorm = normalizeMac(serverMac);
            if (!expectedNorm.empty() && !serverNorm.empty() && expectedNorm != serverNorm) {
                setError("MAC identity mismatch");
                CLOSE_SOCK(sock);
                for (int i = 0; i < 10 && running.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }

            // Send our handshake (identifies protocol version to the agent).
            sendLine(sock, "KMSSTREAM/1\n");

            connected.store(true);
            setError("");

            while (running.load()) {
                uint8_t header[DIRECT_STREAM_HEADER_SIZE] = {};
                ReadResult rr = readExact(sock, header, sizeof(header), running);
                if (rr != ReadResult::Ok) break;
                if (header[0] != 'K' || header[1] != 'M' || header[2] != 'S' || header[3] != 'F') break;

                uint32_t w = readU32(header + 4);
                uint32_t h = readU32(header + 8);
                uint32_t stride = readU32(header + 12);
                uint32_t codec = readU32(header + 16);
                uint32_t payloadSize = readU32(header + 20);
                uint64_t timestampMs = readU64(header + 24);
                uint64_t sequence = readU64(header + 32);

                if (w == 0 || h == 0 || w > 7680 || h > 4320 ||
                    payloadSize == 0 || payloadSize > DIRECT_STREAM_MAX_PAYLOAD) {
                    break;
                }

                std::vector<uint8_t> payload(payloadSize);
                rr = readExact(sock, payload.data(), payload.size(), running);
                if (rr != ReadResult::Ok) break;

                DirectScreenFrame frame;
                frame.width = static_cast<int>(w);
                frame.height = static_cast<int>(h);
                frame.stride = static_cast<int>(stride);
                frame.codec = static_cast<uint8_t>(codec);
                frame.timestampMs = timestampMs;
                frame.sequence = sequence;
                frame.payload = std::move(payload);

                {
                    std::lock_guard<std::mutex> lock(frameMutex);
                    latest = std::move(frame);
                    latestSeq = sequence;
                    hasFrame = true;
                }
            }

            connected.store(false);
            CLOSE_SOCK(sock);
            if (running.load()) {
                setError("stream disconnected");
                for (int i = 0; i < 5 && running.load(); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        }
        connected.store(false);
    }
};

DirectScreenStreamClient::DirectScreenStreamClient() : m_impl(std::make_unique<Impl>()) {}
DirectScreenStreamClient::~DirectScreenStreamClient() { stop(); }

void DirectScreenStreamClient::start(const std::string& host, uint16_t port, const std::string& expectedMac) {
    if (!m_impl || m_impl->running.load()) return;
    core::networking::WinsockGuard::ensureInitialized();
    m_impl->host = host;
    m_impl->port = port;
    m_impl->expectedMac = expectedMac;
    m_impl->running.store(true);
    m_impl->worker = std::thread(&Impl::workerLoop, m_impl.get());
}

void DirectScreenStreamClient::stop() {
    if (!m_impl || !m_impl->running.exchange(false)) return;
    if (m_impl->worker.joinable()) m_impl->worker.join();
    m_impl->connected.store(false);
    std::lock_guard<std::mutex> lock(m_impl->frameMutex);
    m_impl->latest = DirectScreenFrame{};
    m_impl->latestSeq = 0;
    m_impl->hasFrame = false;
}

bool DirectScreenStreamClient::isActive() const noexcept { return m_impl && m_impl->running.load(); }
bool DirectScreenStreamClient::isConnected() const noexcept { return m_impl && m_impl->connected.load(); }

bool DirectScreenStreamClient::getLatestFrame(DirectScreenFrame& out, uint64_t& outSequence) const {
    if (!m_impl) return false;
    std::lock_guard<std::mutex> lock(m_impl->frameMutex);
    if (!m_impl->hasFrame) return false;
    out = m_impl->latest;
    outSequence = m_impl->latestSeq;
    return true;
}

std::string DirectScreenStreamClient::lastError() const {
    if (!m_impl) return {};
    std::lock_guard<std::mutex> lock(m_impl->errorMutex);
    return m_impl->error;
}

} // namespace kms::core::networking
