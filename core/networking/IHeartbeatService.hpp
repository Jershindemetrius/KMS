#pragma once

#include "core/common/Result.hpp"

namespace kms::core {

class IHeartbeatService {
public:
    virtual ~IHeartbeatService() = default;

    virtual void start(int intervalSeconds = 5) = 0;
    virtual void stop() = 0;
    virtual void recordHeartbeatResponse() = 0;
    [[nodiscard]] virtual bool isAlive() const noexcept = 0;
};

} // namespace kms::core
