#pragma once

#include <vector>
#include <cstdint>
#include <cstring>
#include <string>
#include <climits>

namespace kms::core::media {

inline constexpr uint8_t QOI_OP_INDEX = 0x00; // 00xxxxxx
inline constexpr uint8_t QOI_OP_DIFF  = 0x40; // 01xxxxxx
inline constexpr uint8_t QOI_OP_LUMA  = 0x80; // 10xxxxxx
inline constexpr uint8_t QOI_OP_RUN   = 0xc0; // 11xxxxxx
inline constexpr uint8_t QOI_OP_RGB   = 0xfe; // 11111110
inline constexpr uint8_t QOI_OP_RGBA  = 0xff; // 11111111

inline constexpr uint8_t QOI_MASK_2   = 0xc0;

struct QoiRgba {
    uint8_t r{0};
    uint8_t g{0};
    uint8_t b{0};
    uint8_t a{255};
};

[[nodiscard]] inline constexpr uint8_t qoiColorHash(const QoiRgba& c) noexcept {
    return static_cast<uint8_t>((c.r * 3 + c.g * 5 + c.b * 7 + c.a * 11) % 64);
}

[[nodiscard]] inline bool isQoi(const uint8_t* data, size_t size) noexcept {
    return data && size >= 14 && data[0] == 'q' && data[1] == 'o' && data[2] == 'i' && data[3] == 'f';
}

[[nodiscard]] inline bool isBmp(const uint8_t* data, size_t size) noexcept {
    return data && size >= 54 && data[0] == 'B' && data[1] == 'M';
}

inline std::vector<uint8_t> downsampleBgra4x(const uint8_t* src, int srcW, int srcH) {
    int dstW = srcW / 4;
    int dstH = srcH / 4;
    std::vector<uint8_t> dst(static_cast<size_t>(dstW * dstH * 4));
    for (int y = 0; y < dstH; ++y) {
        int srcY = y * 4;
        for (int x = 0; x < dstW; ++x) {
            int srcX = x * 4;
            uint32_t bSum = 0, gSum = 0, rSum = 0, aSum = 0;
            for (int dy = 0; dy < 4; ++dy) {
                const uint8_t* row = src + ((srcY + dy) * srcW + srcX) * 4;
                for (int dx = 0; dx < 4; ++dx) {
                    bSum += row[dx * 4 + 0];
                    gSum += row[dx * 4 + 1];
                    rSum += row[dx * 4 + 2];
                    aSum += row[dx * 4 + 3];
                }
            }
            size_t dstIdx = static_cast<size_t>((y * dstW + x) * 4);
            dst[dstIdx + 0] = static_cast<uint8_t>(bSum >> 4);
            dst[dstIdx + 1] = static_cast<uint8_t>(gSum >> 4);
            dst[dstIdx + 2] = static_cast<uint8_t>(rSum >> 4);
            dst[dstIdx + 3] = static_cast<uint8_t>(aSum >> 4);
        }
    }
    return dst;
}

inline std::vector<uint8_t> encodeQoi(const uint8_t* pixels, int width, int height, bool isBgra = true) {
    if (!pixels || width <= 0 || height <= 0) return {};
    constexpr int MAX_QOI_DIM = 16384;
    if (width > MAX_QOI_DIM || height > MAX_QOI_DIM) return {};
    if (static_cast<size_t>(width) > SIZE_MAX / 4 / static_cast<size_t>(height)) return {};
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (pixelCount == 0 || pixelCount > SIZE_MAX / 4) return {};

    std::vector<uint8_t> out;
    out.reserve(pixelCount + 1024);

    out.push_back('q');
    out.push_back('o');
    out.push_back('i');
    out.push_back('f');
    out.push_back(static_cast<uint8_t>((width >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((width >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((width >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(width & 0xff));
    out.push_back(static_cast<uint8_t>((height >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((height >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((height >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(height & 0xff));
    out.push_back(4);
    out.push_back(0);

    QoiRgba index[64] = {};
    QoiRgba pxPrev = {0, 0, 0, 255};
    int run = 0;
    size_t totalPixels = pixelCount;

    for (int i = 0; i < totalPixels; ++i) {
        QoiRgba px;
        if (isBgra) {
            px.b = pixels[i * 4 + 0];
            px.g = pixels[i * 4 + 1];
            px.r = pixels[i * 4 + 2];
            px.a = pixels[i * 4 + 3];
        } else {
            px.r = pixels[i * 4 + 0];
            px.g = pixels[i * 4 + 1];
            px.b = pixels[i * 4 + 2];
            px.a = pixels[i * 4 + 3];
        }

        if (px.r == pxPrev.r && px.g == pxPrev.g && px.b == pxPrev.b && px.a == pxPrev.a) {
            run++;
            if (run == 62 || i == totalPixels - 1) {
                out.push_back(static_cast<uint8_t>(QOI_OP_RUN | (run - 1)));
                run = 0;
            }
        } else {
            if (run > 0) {
                out.push_back(static_cast<uint8_t>(QOI_OP_RUN | (run - 1)));
                run = 0;
            }

            uint8_t idx = qoiColorHash(px);
            if (index[idx].r == px.r && index[idx].g == px.g && index[idx].b == px.b && index[idx].a == px.a) {
                out.push_back(static_cast<uint8_t>(QOI_OP_INDEX | idx));
            } else {
                index[idx] = px;

                if (px.a == pxPrev.a) {
                    int8_t vr = static_cast<int8_t>(px.r - pxPrev.r);
                    int8_t vg = static_cast<int8_t>(px.g - pxPrev.g);
                    int8_t vb = static_cast<int8_t>(px.b - pxPrev.b);

                    int8_t vg_r = static_cast<int8_t>(vr - vg);
                    int8_t vg_b = static_cast<int8_t>(vb - vg);

                    if (vr > -3 && vr < 2 && vg > -3 && vg < 2 && vb > -3 && vb < 2) {
                        out.push_back(static_cast<uint8_t>(QOI_OP_DIFF | ((vr + 2) << 4) | ((vg + 2) << 2) | (vb + 2)));
                    } else if (vg_r > -9 && vg_r < 8 && vg > -33 && vg < 32 && vg_b > -9 && vg_b < 8) {
                        out.push_back(static_cast<uint8_t>(QOI_OP_LUMA | (vg + 32)));
                        out.push_back(static_cast<uint8_t>(((vg_r + 8) << 4) | (vg_b + 8)));
                    } else {
                        out.push_back(QOI_OP_RGB);
                        out.push_back(px.r);
                        out.push_back(px.g);
                        out.push_back(px.b);
                    }
                } else {
                    out.push_back(QOI_OP_RGBA);
                    out.push_back(px.r);
                    out.push_back(px.g);
                    out.push_back(px.b);
                    out.push_back(px.a);
                }
            }
        }
        pxPrev = px;
    }

    for (int p = 0; p < 7; ++p) out.push_back(0x00);
    out.push_back(0x01);

    return out;
}

inline std::vector<uint8_t> decodeQoi(const uint8_t* data, size_t size, int& outW, int& outH, bool toBgra = true) {
    outW = 0;
    outH = 0;
    if (!isQoi(data, size)) return {};

    // Read dimensions from header (bytes 4-11)
    if (size < 14) return {};  // QOI header is 14 bytes minimum
    outW = (static_cast<int>(data[4]) << 24) | (static_cast<int>(data[5]) << 16) | (static_cast<int>(data[6]) << 8) | static_cast<int>(data[7]);
    outH = (static_cast<int>(data[8]) << 24) | (static_cast<int>(data[9]) << 16) | (static_cast<int>(data[10]) << 8) | static_cast<int>(data[11]);

    // Reject invalid dimensions:
    // - Max per-dimension: 16384 (allows up to 3 x 4K width)
    // - Max total pixels: 35,389,440 (8192 x 4320 = ~35 MP, ~135 MB decoded)
    // - Prevent size_t overflow in pixelCount * 4 (allocation size)
    constexpr int MAX_DIM = 16384;
    constexpr size_t MAX_PIXELS = 35389440;  // 8192 x 4320 = 35,389,440 pixels (~135 MB decoded)
    if (outW <= 0 || outH <= 0 || outW > MAX_DIM || outH > MAX_DIM) return {};

    // Check for size_t overflow in pixelCount * 4 (allocation size)
    if (static_cast<size_t>(outW) > SIZE_MAX / 4 / static_cast<size_t>(outH)) return {};
    size_t pixelCount = static_cast<size_t>(outW) * static_cast<size_t>(outH);
    if (pixelCount > MAX_PIXELS || pixelCount > SIZE_MAX / 4) return {};

    std::vector<uint8_t> pixels(pixelCount * 4);

    QoiRgba index[64] = {};
    QoiRgba px = {0, 0, 0, 255};
    size_t p = 14;  // Start after 14-byte header
    size_t pxPos = 0;
    bool truncated = false;

    while (pxPos < pixelCount && p < size) {
        if (p >= size) { truncated = true; break; }
        uint8_t b1 = data[p++];
        
        if (b1 == QOI_OP_RGB) {
            if (p + 3 > size) { truncated = true; break; }
            px.r = data[p++];
            px.g = data[p++];
            px.b = data[p++];
        } else if (b1 == QOI_OP_RGBA) {
            if (p + 4 > size) { truncated = true; break; }
            px.r = data[p++];
            px.g = data[p++];
            px.b = data[p++];
            px.a = data[p++];
        } else if ((b1 & QOI_MASK_2) == QOI_OP_INDEX) {
            px = index[b1 & 0x3f];
        } else if ((b1 & QOI_MASK_2) == QOI_OP_DIFF) {
            px.r = static_cast<uint8_t>(px.r + ((b1 >> 4) & 0x03) - 2);
            px.g = static_cast<uint8_t>(px.g + ((b1 >> 2) & 0x03) - 2);
            px.b = static_cast<uint8_t>(px.b + (b1 & 0x03) - 2);
        } else if ((b1 & QOI_MASK_2) == QOI_OP_LUMA) {
            if (p >= size) { truncated = true; break; }
            uint8_t b2 = data[p++];
            int vg = (b1 & 0x3f) - 32;
            px.r = static_cast<uint8_t>(px.r + vg - 8 + ((b2 >> 4) & 0x0f));
            px.g = static_cast<uint8_t>(px.g + vg);
            px.b = static_cast<uint8_t>(px.b + vg - 8 + (b2 & 0x0f));
        } else if ((b1 & QOI_MASK_2) == QOI_OP_RUN) {
            int run = (b1 & 0x3f);
            if (pxPos + run + 1 > pixelCount) { truncated = true; break; }
            for (int r = 0; r <= run && pxPos < pixelCount; ++r) {
                if (toBgra) {
                    pixels[pxPos * 4 + 0] = px.b;
                    pixels[pxPos * 4 + 1] = px.g;
                    pixels[pxPos * 4 + 2] = px.r;
                    pixels[pxPos * 4 + 3] = px.a;
                } else {
                    pixels[pxPos * 4 + 0] = px.r;
                    pixels[pxPos * 4 + 1] = px.g;
                    pixels[pxPos * 4 + 2] = px.b;
                    pixels[pxPos * 4 + 3] = px.a;
                }
                pxPos++;
            }
            continue;
        }

        index[qoiColorHash(px)] = px;
        if (toBgra) {
            pixels[pxPos * 4 + 0] = px.b;
            pixels[pxPos * 4 + 1] = px.g;
            pixels[pxPos * 4 + 2] = px.r;
            pixels[pxPos * 4 + 3] = px.a;
        } else {
            pixels[pxPos * 4 + 0] = px.r;
            pixels[pxPos * 4 + 1] = px.g;
            pixels[pxPos * 4 + 2] = px.b;
            pixels[pxPos * 4 + 3] = px.a;
        }
        pxPos++;
    }

    // Verify end marker: 7 zero bytes + 0x01 (8 bytes total) at the end.
    // QOI spec mandates this terminator; truncated/corrupt payloads must be
    // rejected rather than silently accepted.
    if (pxPos == pixelCount && p + 8 <= size) {
        for (int i = 0; i < 7; ++i) {
            if (data[p + i] != 0x00) {
                return {};
            }
        }
        if (data[p + 7] != 0x01) {
            return {};
        }
    } else {
        return {};
    }

    // Verify end marker: 7 zero bytes + 0x01 (8 bytes total) at the end
    // This is mandatory per QOI spec
    if (!truncated && pxPos == pixelCount) {
        // Check that we have at least 8 bytes remaining for the end marker
        if (p + 8 > size) { truncated = true; }
        else {
            // Verify the 7 zero bytes + 0x01 end marker
            for (int i = 0; i < 7; ++i) {
                if (data[p + i] != 0x00) { truncated = true; break; }
            }
            if (!truncated && data[p + 7] != 0x01) { truncated = true; }
        }
    }

    // Truncated/corrupt payloads must fail loudly so callers can return 400
    // instead of rendering a half-black frame (zero-filled tail).
    if (truncated || pxPos < pixelCount) {
        outW = 0;
        outH = 0;
        return {};
    }
    return pixels;
}

inline std::vector<uint8_t> wrapBmp(const uint8_t* bgra, int width, int height) {
    if (!bgra || width <= 0 || height <= 0) return {};

    // Dimension bounds and overflow-safe multiplication.
    constexpr int MAX_DIM = 8192;
    if (width > MAX_DIM || height > MAX_DIM) return {};
    if (static_cast<size_t>(width) > SIZE_MAX / static_cast<size_t>(height) / 4) return {};
    uint32_t imageSize = static_cast<uint32_t>(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    uint32_t fileSize = 54 + imageSize;
    std::vector<uint8_t> bmp(fileSize);
    uint8_t* p = bmp.data();

    // BITMAPFILEHEADER
    p[0] = 'B'; p[1] = 'M';
    p[2] = static_cast<uint8_t>(fileSize & 0xFF);
    p[3] = static_cast<uint8_t>((fileSize >> 8) & 0xFF);
    p[4] = static_cast<uint8_t>((fileSize >> 16) & 0xFF);
    p[5] = static_cast<uint8_t>((fileSize >> 24) & 0xFF);
    p[10] = 54;

    // BITMAPINFOHEADER (Top-down)
    p[14] = 40;
    p[18] = static_cast<uint8_t>(width & 0xFF);
    p[19] = static_cast<uint8_t>((width >> 8) & 0xFF);
    p[20] = static_cast<uint8_t>((width >> 16) & 0xFF);
    p[21] = static_cast<uint8_t>((width >> 24) & 0xFF);
    int32_t negH = -height;
    p[22] = static_cast<uint8_t>(negH & 0xFF);
    p[23] = static_cast<uint8_t>((negH >> 8) & 0xFF);
    p[24] = static_cast<uint8_t>((negH >> 16) & 0xFF);
    p[25] = static_cast<uint8_t>((negH >> 24) & 0xFF);
    p[26] = 1;
    p[28] = 32;
    p[34] = static_cast<uint8_t>(imageSize & 0xFF);
    p[35] = static_cast<uint8_t>((imageSize >> 8) & 0xFF);
    p[36] = static_cast<uint8_t>((imageSize >> 16) & 0xFF);
    p[37] = static_cast<uint8_t>((imageSize >> 24) & 0xFF);

    std::memcpy(p + 54, bgra, imageSize);
    return bmp;
}

} // namespace kms::core::media