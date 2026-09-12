#pragma once

#include "core/common/Result.hpp"
#include "core/devices/DeviceInfo.hpp"
#include <string>
#include <vector>
#include <cstdint>

namespace kms::core {

struct DeviceAuthToken {
    std::string token;
    Timestamp expiresAt;
    std::string issuedDeviceId;
};

class IDeviceAuthenticator {
public:
    virtual ~IDeviceAuthenticator() = default;

    [[nodiscard]] virtual Result<DeviceAuthToken> authenticateDevice(
        const DeviceInfo& device,
        const std::vector<uint8_t>& signature
    ) = 0;

    [[nodiscard]] virtual Result<bool> verifyToken(const std::string& token) = 0;
    virtual void revokeToken(const std::string& token) = 0;
};

} // namespace kms::core
