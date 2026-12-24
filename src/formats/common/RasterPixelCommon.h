#pragma once
// RasterPixelCommon.h — The size limit of a picture, byte loads, premultiplied BGRA writes and the downscaler of every image reader
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

constexpr uint32_t kMaxRasterDimension = 16384;

// Byte loads under this file's names (ByteIO holds the one implementation)
inline uint16_t ReadU16LE(const uint8_t* p) { return ByteIO::RdU16LE(p); }
inline uint32_t ReadU32LE(const uint8_t* p) { return ByteIO::RdU32LE(p); }
inline uint64_t ReadU64LE(const uint8_t* p) { return ByteIO::RdU64LE(p); }
inline uint16_t ReadU16BE(const uint8_t* p) { return ByteIO::RdU16BE(p); }
inline int16_t ReadI16BE(const uint8_t* p) { return ByteIO::RdI16BE(p); }
inline uint32_t ReadU32BE(const uint8_t* p) { return ByteIO::RdU32BE(p); }
inline int32_t ReadI32BE(const uint8_t* p) { return ByteIO::RdI32BE(p); }
inline uint64_t ReadU64BE(const uint8_t* p) { return ByteIO::RdU64BE(p); }

inline void WritePremulBGRA(uint8_t* dst, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 255) {
        dst[0] = b;
        dst[1] = g;
        dst[2] = r;
        dst[3] = 255;
    } else if (a == 0) {
        dst[0] = dst[1] = dst[2] = dst[3] = 0;
    } else {
        dst[0] = static_cast<uint8_t>((static_cast<uint32_t>(b) * a + 127) / 255);
        dst[1] = static_cast<uint8_t>((static_cast<uint32_t>(g) * a + 127) / 255);
        dst[2] = static_cast<uint8_t>((static_cast<uint32_t>(r) * a + 127) / 255);
        dst[3] = a;
    }
}

// Makes the picture fit into a square of `maxDimension` pixels. Each new pixel is the mean of those it stands for, so
// thin lines grow pale but do not vanish.
inline void DownscaleIfRequested(uint32_t maxDimension, ExtendedImageInfo& info) {
    if (info.origWidth == 0) info.origWidth = info.width;
    if (info.origHeight == 0) info.origHeight = info.height;
    if (maxDimension == 0 || (info.width <= maxDimension && info.height <= maxDimension)) {
        return;
    }
    if (info.width == 0 || info.height == 0 || info.bgraPixels.size() < static_cast<size_t>(info.width) * info.height * 4) {
        return;
    }

    maxDimension = std::max(maxDimension, 16u);         // keeps the sums below within 31 bits
    uint32_t dstW = info.width;
    uint32_t dstH = info.height;
    if (info.width <= maxDimension && info.height <= maxDimension) return;
    if (info.width >= info.height) {
        dstW = maxDimension;
        dstH = std::max(1u, static_cast<uint32_t>((static_cast<uint64_t>(info.height) * maxDimension) / info.width));
    } else {
        dstH = maxDimension;
        dstW = std::max(1u, static_cast<uint32_t>((static_cast<uint64_t>(info.width) * maxDimension) / info.height));
    }

    std::vector<uint8_t> scaled(static_cast<size_t>(dstW) * dstH * 4);
    std::vector<uint32_t> firstX(static_cast<size_t>(dstW) + 1);
    for (uint32_t x = 0; x <= dstW; ++x) firstX[x] = static_cast<uint32_t>((static_cast<uint64_t>(x) * info.width) / dstW);
    std::vector<int32_t> sums(static_cast<size_t>(dstW) * 4);
    for (uint32_t y = 0; y < dstH; ++y) {
        const uint32_t y0 = static_cast<uint32_t>((static_cast<uint64_t>(y) * info.height) / dstH);
        const uint32_t y1 = static_cast<uint32_t>((static_cast<uint64_t>(y + 1) * info.height) / dstH);
        std::fill(sums.begin(), sums.end(), 0);
        for (uint32_t sy = y0; sy < y1; ++sy) {
            const uint8_t* sp = info.bgraPixels.data() + static_cast<size_t>(sy) * info.width * 4;
            int32_t* sum = sums.data();
            for (uint32_t x = 0; x < dstW; ++x, sum += 4) {
                int32_t b = 0, g = 0, r = 0, a = 0;
                for (uint32_t n = firstX[x + 1] - firstX[x]; n > 0; --n, sp += 4) {
                    b += sp[0];
                    g += sp[1];
                    r += sp[2];
                    a += sp[3];
                }
                sum[0] += b;
                sum[1] += g;
                sum[2] += r;
                sum[3] += a;
            }
        }
        uint8_t* dp = scaled.data() + static_cast<size_t>(y) * dstW * 4;
        const int32_t* sum = sums.data();
        uint32_t across = 0;
        float share = 0.0f;
        for (uint32_t x = 0; x < dstW; ++x, dp += 4, sum += 4) {
            if (firstX[x + 1] - firstX[x] != across) {
                across = firstX[x + 1] - firstX[x];
                share = 1.0f / (static_cast<float>(y1 - y0) * static_cast<float>(across));
            }
            for (int c = 0; c < 4; ++c) dp[c] = static_cast<uint8_t>(static_cast<int>(static_cast<float>(sum[c]) * share + 0.5f));
        }
    }
    info.width = dstW;
    info.height = dstH;
    info.bgraPixels = std::move(scaled);
}
