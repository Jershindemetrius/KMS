#pragma once

#include "core/common/Types.hpp"
#include "core/serialization/JsonSerializer.hpp"
#include <string>
#include <cstdint>
#include <vector>

namespace kms::core::monitoring {

enum class StreamQualityMode {
    GridThumbnail, // 1-2 FPS, low resolution (e.g. 320x180), high compression
    FocusView      // 15-30 FPS, high resolution (e.g. 1280x720 or native), crisp quality
};

enum class FrameCompressionFormat {
    RawBgra,
    Jpeg,
    WebP
};

struct StreamQualityConfig {
    StreamQualityMode mode{StreamQualityMode::GridThumbnail};
    int targetFps{2};
    int targetWidth{320};
    int targetHeight{180};
    int compressionQuality{50}; // 1-100
    FrameCompressionFormat format{FrameCompressionFormat::Jpeg};

    [[nodiscard]] json::Value toJson() const {
        json::Value obj(json::Object{});
        obj["mode"] = (mode == StreamQualityMode::GridThumbnail) ? "GRID" : "FOCUS";
        obj["fps"] = targetFps;
        obj["width"] = targetWidth;
        obj["height"] = targetHeight;
        obj["quality"] = compressionQuality;
        obj["format"] = (format == FrameCompressionFormat::Jpeg) ? "JPEG" : "WEBP";
        return obj;
    }
};

struct ScreenFrameHeader {
    uint32_t magic{0x4B4D5346}; // "KMSF"
    uint32_t sequenceNumber{0};
    uint64_t timestampMs{0};
    uint16_t width{0};
    uint16_t height{0};
    uint8_t format{1}; // 1 = JPEG, 2 = WebP
    uint8_t isKeyFrame{1};
    uint32_t payloadSizeBytes{0};
};

} // namespace kms::core::monitoring
