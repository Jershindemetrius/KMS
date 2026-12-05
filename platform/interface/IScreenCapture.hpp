#pragma once

#include "core/common/Result.hpp"
#include <cstdint>
#include <vector>
#include <functional>

namespace kms::platform {

struct ScreenResolution {
    int width{0};
    int height{0};
    int refreshRate{60};
};

struct CapturedFrame {
    std::vector<uint8_t> buffer;
    int width{0};
    int height{0};
    int stride{0};
    uint64_t timestampMs{0};
    uint64_t sequenceNumber{0};  // BUG-014: For disambiguating frames at same millisecond
    bool isKeyFrame{false};
};

using FrameCallback = std::function<void(const CapturedFrame&)>;

class IScreenCapture {
public:
    virtual ~IScreenCapture() = default;

    [[nodiscard]] virtual core::Result<void> initialize() = 0;
    [[nodiscard]] virtual core::Result<void> startCapture(int targetFps, int targetWidth, int targetHeight) = 0;
    virtual void stopCapture() = 0;
    [[nodiscard]] virtual bool isCapturing() const noexcept = 0;
    [[nodiscard]] virtual std::vector<ScreenResolution> getAvailableDisplays() const = 0;
    virtual void onFrameAvailable(FrameCallback callback) = 0;
};

} // namespace kms::platform
