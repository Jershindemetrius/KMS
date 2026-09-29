#pragma once

#include "core/common/Result.hpp"
#include "core/common/Constants.hpp"
#include <string>
#include <cstdint>
#include <functional>
#include <vector>

namespace kms::core {

struct DiscoveredServer {
    std::string hostname;
    std::string ipAddress;
    uint16_t port{constants::DEFAULT_HTTP_PORT};
    std::string serverVersion;
    bool isSecure{true};
};

using ServerFoundCallback = std::function<void(const DiscoveredServer&)>;

class IServerDiscovery {
public:
    virtual ~IServerDiscovery() = default;

    virtual void startDiscovery() = 0;
    virtual void stopDiscovery() = 0;
    [[nodiscard]] virtual bool isDiscovering() const noexcept = 0;
    [[nodiscard]] virtual std::vector<DiscoveredServer> getDiscoveredServers() const = 0;

    virtual void onServerFound(ServerFoundCallback callback) = 0;
};

} // namespace kms::core
