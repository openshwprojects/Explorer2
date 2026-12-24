#pragma once
// HdrFloatPixels.h — Float reads and the conversion of HDR float pixels to BGRA
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

using ::Explorer2::ByteIO::HalfToFloat;

inline float ReadF32LE(const uint8_t* p) {
    uint32_t u = ReadU32LE(p);
    float f = 0.0f;
    std::memcpy(&f, &u, 4);
    return f;
}

inline void ConvertFloatRgbaToBgra(
    const float* rgba,
    uint32_t w,
    uint32_t h,
    bool forceHdrToneMap,
    std::vector<uint8_t>& outBgra)
{
    size_t count = static_cast<size_t>(w) * h;
    outBgra.resize(count * 4);
    bool isHdr = forceHdrToneMap;
    if (!isHdr) {
        for (size_t i = 0; i < count; ++i) {
            for (int c = 0; c < 3; ++c) {
                float v = rgba[i * 4 + c];
                if (std::isfinite(v) && v > 1.02f) {
                    isHdr = true;
                    break;
                }
            }
            if (isHdr) break;
        }
    }

    auto mapCh = [isHdr](float v) -> uint8_t {
        if (!std::isfinite(v)) return (v > 0.0f) ? 255 : 0;
        if (v <= 0.0f) return 0;
        if (isHdr) {
            float mapped = v / (1.0f + v);
            return static_cast<uint8_t>(std::clamp(std::pow(mapped, 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f));
        }
        return static_cast<uint8_t>(std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f));
    };

    for (size_t i = 0; i < count; ++i) {
        uint8_t r = mapCh(rgba[i * 4 + 0]);
        uint8_t g = mapCh(rgba[i * 4 + 1]);
        uint8_t b = mapCh(rgba[i * 4 + 2]);
        float af = rgba[i * 4 + 3];
        uint8_t a = (!std::isfinite(af)) ? 255 : static_cast<uint8_t>(std::clamp(af * 255.0f + 0.5f, 0.0f, 255.0f));
        WritePremulBGRA(&outBgra[i * 4], r, g, b, a);
    }
}

} // namespace GpuTex
