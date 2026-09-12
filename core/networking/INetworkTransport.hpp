#pragma once

#include "core/common/Result.hpp"
#include <string>
#include <vector>
#include <cstdint>
#include <functional>
#include <span>

namespace kms::core {

enum class TransportState {
    Disconnected,
    Connecting,
    Connected,
    Reconnecting,
    Error
};

using DataReceivedCallback = std::function<void(std::span<const uint8_t>)>;
using StateChangedCallback = std::function<void(TransportState)>;

class INetworkTransport {
public:
    virtual ~INetworkTransport() = default;

    [[nodiscard]] virtual Result<void> connect(const std::string& host, uint16_t port, bool useTls = true) = 0;
    virtual void disconnect() = 0;
    [[nodiscard]] virtual Result<void> send(std::span<const uint8_t> data) = 0;
    [[nodiscard]] virtual Result<void> sendText(std::string_view message) = 0;

    [[nodiscard]] virtual TransportState state() const noexcept = 0;
    [[nodiscard]] virtual bool isConnected() const noexcept = 0;

    virtual void onDataReceived(DataReceivedCallback callback) = 0;
    virtual void onStateChanged(StateChangedCallback callback) = 0;
};

class IConnectionManager {
public:
    virtual ~IConnectionManager() = default;

    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void triggerReconnect() = 0;
    [[nodiscard]] virtual bool isHealthy() const noexcept = 0;
};

} // namespace kms::core
