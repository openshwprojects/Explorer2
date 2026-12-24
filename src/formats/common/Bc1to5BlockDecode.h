#pragma once
// Bc1to5BlockDecode.h — BC1 to BC5 (DXT1, DXT3, DXT5, RGTC) 4x4 block decoders
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

inline void UnpackRgb565(uint16_t c, uint8_t& r, uint8_t& g, uint8_t& b) {
    r = static_cast<uint8_t>(((c >> 11) & 31u) * 255u / 31u);
    g = static_cast<uint8_t>(((c >> 5)  & 63u) * 255u / 63u);
    b = static_cast<uint8_t>((c         & 31u) * 255u / 31u);
}

// Decodes an 8-byte BC1 / DXT1 block into 16 RGBA8 pixels (row-major 4x4).
// If allowDegenerate3Color is true (standard BC1/DXT1), c0 <= c1 uses 3-color + transparent/black mode;
// if opaqueAlpha is true (RGB DXT1), alpha is forced to 255 even in c0 <= c1 mode.
inline void DecodeBC1Block(const uint8_t* block, uint8_t outRgba[64], bool allowDegenerate3Color = true, bool opaqueAlpha = false) {
    uint16_t c0 = ReadU16LE(block);
    uint16_t c1 = ReadU16LE(block + 2);
    uint32_t bits = ReadU32LE(block + 4);

    uint8_t r[4], g[4], b[4], a[4] = { 255, 255, 255, 255 };
    UnpackRgb565(c0, r[0], g[0], b[0]);
    UnpackRgb565(c1, r[1], g[1], b[1]);
    if (c0 > c1 || !allowDegenerate3Color) {
        r[2] = static_cast<uint8_t>((2u * r[0] + r[1] + 1u) / 3u);
        g[2] = static_cast<uint8_t>((2u * g[0] + g[1] + 1u) / 3u);
        b[2] = static_cast<uint8_t>((2u * b[0] + b[1] + 1u) / 3u);
        r[3] = static_cast<uint8_t>((r[0] + 2u * r[1] + 1u) / 3u);
        g[3] = static_cast<uint8_t>((g[0] + 2u * g[1] + 1u) / 3u);
        b[3] = static_cast<uint8_t>((b[0] + 2u * b[1] + 1u) / 3u);
    } else {
        r[2] = static_cast<uint8_t>((static_cast<uint32_t>(r[0]) + r[1]) / 2u);
        g[2] = static_cast<uint8_t>((static_cast<uint32_t>(g[0]) + g[1]) / 2u);
        b[2] = static_cast<uint8_t>((static_cast<uint32_t>(b[0]) + b[1]) / 2u);
        r[3] = g[3] = b[3] = 0;
        a[3] = opaqueAlpha ? 255 : 0;
    }

    for (int i = 0; i < 16; ++i) {
        uint32_t code = (bits >> (2 * i)) & 3u;
        outRgba[i * 4 + 0] = r[code];
        outRgba[i * 4 + 1] = g[code];
        outRgba[i * 4 + 2] = b[code];
        outRgba[i * 4 + 3] = a[code];
    }
}

// Decodes an 8-byte BC4 (RGTC1) single-channel block into 16 8-bit values.
inline void DecodeBC4ChannelBlock(const uint8_t* block, uint8_t outCh[16], bool isSNorm = false) {
    uint8_t lut[8] = {};
    if (!isSNorm) {
        uint8_t e0 = block[0];
        uint8_t e1 = block[1];
        lut[0] = e0;
        lut[1] = e1;
        if (e0 > e1) {
            for (int i = 1; i <= 6; ++i) {
                lut[i + 1] = static_cast<uint8_t>(((7 - i) * e0 + i * e1 + 3) / 7);
            }
        } else {
            for (int i = 1; i <= 4; ++i) {
                lut[i + 1] = static_cast<uint8_t>(((5 - i) * e0 + i * e1 + 2) / 5);
            }
            lut[6] = 0;
            lut[7] = 255;
        }
    } else {
        int e0 = static_cast<int8_t>(block[0]);
        int e1 = static_cast<int8_t>(block[1]);
        auto toU8 = [](int s) -> uint8_t {
            int clamped = std::clamp(s, -127, 127);
            return static_cast<uint8_t>(((clamped + 127) * 255 + 127) / 254);
        };
        lut[0] = toU8(e0);
        lut[1] = toU8(e1);
        if (e0 > e1) {
            for (int i = 1; i <= 6; ++i) {
                lut[i + 1] = toU8(((7 - i) * e0 + i * e1) / 7);
            }
        } else {
            for (int i = 1; i <= 4; ++i) {
                lut[i + 1] = toU8(((5 - i) * e0 + i * e1) / 5);
            }
            lut[6] = 0;
            lut[7] = 255;
        }
    }

    uint64_t idxBits = 0;
    for (int i = 0; i < 6; ++i) {
        idxBits |= (static_cast<uint64_t>(block[2 + i]) << (8 * i));
    }
    for (int i = 0; i < 16; ++i) {
        outCh[i] = lut[(idxBits >> (3 * i)) & 7u];
    }
}

inline void DecodeBC2Block(const uint8_t* block, uint8_t outRgba[64]) {
    DecodeBC1Block(block + 8, outRgba, false, false);
    for (int i = 0; i < 8; ++i) {
        uint8_t v = block[i];
        outRgba[(i * 2 + 0) * 4 + 3] = static_cast<uint8_t>((v & 0x0Fu) * 17u);
        outRgba[(i * 2 + 1) * 4 + 3] = static_cast<uint8_t>((v >> 4) * 17u);
    }
}

inline void DecodeBC3Block(const uint8_t* block, uint8_t outRgba[64]) {
    uint8_t alphas[16];
    DecodeBC4ChannelBlock(block, alphas, false);
    DecodeBC1Block(block + 8, outRgba, false, false);
    for (int i = 0; i < 16; ++i) {
        outRgba[i * 4 + 3] = alphas[i];
    }
}

inline void DecodeBC4Block(const uint8_t* block, uint8_t outRgba[64], bool isSNorm = false) {
    uint8_t ch[16];
    DecodeBC4ChannelBlock(block, ch, isSNorm);
    for (int i = 0; i < 16; ++i) {
        outRgba[i * 4 + 0] = ch[i];
        outRgba[i * 4 + 1] = ch[i];
        outRgba[i * 4 + 2] = ch[i];
        outRgba[i * 4 + 3] = 255;
    }
}

inline void DecodeBC5Block(const uint8_t* block, uint8_t outRgba[64], bool isSNorm = false) {
    uint8_t rCh[16], gCh[16];
    DecodeBC4ChannelBlock(block, rCh, isSNorm);
    DecodeBC4ChannelBlock(block + 8, gCh, isSNorm);
    for (int i = 0; i < 16; ++i) {
        float nx = (static_cast<float>(rCh[i]) / 255.0f) * 2.0f - 1.0f;
        float ny = (static_cast<float>(gCh[i]) / 255.0f) * 2.0f - 1.0f;
        float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
        uint8_t b = static_cast<uint8_t>(std::clamp((nz * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
        outRgba[i * 4 + 0] = rCh[i];
        outRgba[i * 4 + 1] = gCh[i];
        outRgba[i * 4 + 2] = b;
        outRgba[i * 4 + 3] = 255;
    }
}

} // namespace GpuTex
