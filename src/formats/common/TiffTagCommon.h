#pragma once
// TiffTagCommon.h — TIFF tag payloads, raw sample unpacking, EXIF orientation and the sRGB gamma table
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline uint32_t TiffTypeElemSize(uint16_t type) {
    switch (type) {
        case 1: case 2: case 6: case 7: return 1;
        case 3: case 8:                 return 2;
        case 4: case 9: case 11: case 13: return 4;
        case 5: case 10: case 12:       return 8;
        default: return 0;
    }
}

inline const uint8_t* GetTiffTagPayload(
    const uint8_t* data, size_t size, const uint8_t* ent, bool be,
    uint16_t& outType, uint32_t& outCount)
{
    outType  = Rd16(ent + 2, be);
    outCount = Rd32(ent + 4, be);
    uint32_t elemSz = TiffTypeElemSize(outType);
    if (elemSz == 0 || outCount == 0) return nullptr;
    uint64_t totalBytes = static_cast<uint64_t>(outCount) * elemSz;
    if (totalBytes <= 4) return ent + 8;
    uint32_t off = Rd32(ent + 8, be);
    if (static_cast<uint64_t>(off) + totalBytes > size) return nullptr;
    return data + off;
}

inline bool ReadTiffU32Values(
    const uint8_t* data, size_t size, const uint8_t* ent, bool be,
    std::vector<uint32_t>& outVals, uint32_t maxItems = 65536)
{
    uint16_t type = 0;
    uint32_t count = 0;
    const uint8_t* p = GetTiffTagPayload(data, size, ent, be, type, count);
    if (!p) return false;
    count = std::min(count, maxItems);
    outVals.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (type == 1 || type == 7)      outVals[i] = p[i];
        else if (type == 6)              outVals[i] = static_cast<uint32_t>(std::max<int>(0, static_cast<int8_t>(p[i])));
        else if (type == 3)              outVals[i] = Rd16(p + i * 2, be);
        else if (type == 8)              outVals[i] = static_cast<uint32_t>(std::max<int>(0, RdS16(p + i * 2, be)));
        else if (type == 4 || type == 13) outVals[i] = Rd32(p + i * 4, be);
        else if (type == 9)              outVals[i] = static_cast<uint32_t>(std::max<int32_t>(0, RdS32(p + i * 4, be)));
        else return false;
    }
    return !outVals.empty();
}

inline bool ReadTiffFloatValues(
    const uint8_t* data, size_t size, const uint8_t* ent, bool be,
    std::vector<float>& outVals, uint32_t maxItems = 64)
{
    uint16_t type = 0;
    uint32_t count = 0;
    const uint8_t* p = GetTiffTagPayload(data, size, ent, be, type, count);
    if (!p) return false;
    count = std::min(count, maxItems);
    outVals.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (type == 1 || type == 7)       outVals[i] = static_cast<float>(p[i]);
        else if (type == 6)               outVals[i] = static_cast<float>(static_cast<int8_t>(p[i]));
        else if (type == 3)               outVals[i] = static_cast<float>(Rd16(p + i * 2, be));
        else if (type == 8)               outVals[i] = static_cast<float>(RdS16(p + i * 2, be));
        else if (type == 4 || type == 13) outVals[i] = static_cast<float>(Rd32(p + i * 4, be));
        else if (type == 9)               outVals[i] = static_cast<float>(RdS32(p + i * 4, be));
        else if (type == 5) {
            uint32_t num = Rd32(p + i * 8 + 0, be);
            uint32_t den = Rd32(p + i * 8 + 4, be);
            outVals[i] = (den != 0) ? (static_cast<float>(num) / static_cast<float>(den)) : 0.0f;
        } else if (type == 10) {
            int32_t num = RdS32(p + i * 8 + 0, be);
            int32_t den = RdS32(p + i * 8 + 4, be);
            outVals[i] = (den != 0) ? (static_cast<float>(num) / static_cast<float>(den)) : 0.0f;
        } else if (type == 11) {
            uint32_t u = Rd32(p + i * 4, be);
            float f = 0.0f;
            std::memcpy(&f, &u, 4);
            outVals[i] = f;
        } else if (type == 12) {
            uint64_t hi = Rd32(p + i * 8 + (be ? 0 : 4), be);
            uint64_t lo = Rd32(p + i * 8 + (be ? 4 : 0), be);
            uint64_t u = (hi << 32) | lo;
            double d = 0.0;
            std::memcpy(&d, &u, 8);
            outVals[i] = static_cast<float>(d);
        } else {
            return false;
        }
    }
    return !outVals.empty();
}

inline bool UnpackRawSamplesFromBytes(
    const uint8_t* src, size_t srcLen,
    uint32_t blockW, uint32_t blockH, uint32_t blockSpp,
    uint16_t bps, bool be, uint16_t predictorTag,
    std::vector<uint16_t>& outSamples)
{
    const size_t rowSamples = static_cast<size_t>(blockW) * blockSpp;
    const size_t totalSamples = rowSamples * blockH;
    if (totalSamples == 0 || bps == 0 || bps > 16) return false;
    outSamples.assign(totalSamples, 0);

    if (bps == 8) {
        if (srcLen < totalSamples) return false;
        for (size_t i = 0; i < totalSamples; ++i) outSamples[i] = src[i];
    } else if (bps == 16) {
        if (srcLen < totalSamples * 2u) return false;
        for (size_t i = 0; i < totalSamples; ++i) outSamples[i] = Rd16(src + i * 2u, be);
    } else {
        // Check if stored unpacked inside 16-bit words vs packed MSB-first big-endian bitstream (DNG spec)
        const size_t rowBytesPadded = (rowSamples * bps + 7u) / 8u;
        const size_t totalBytesPadded = rowBytesPadded * blockH;
        const size_t totalBytesContig = (totalSamples * bps + 7u) / 8u;

        if (srcLen == totalSamples * 2u && totalSamples * 2u > totalBytesPadded + blockH) {
            uint16_t mask = static_cast<uint16_t>((1u << bps) - 1u);
            for (size_t i = 0; i < totalSamples; ++i) {
                outSamples[i] = static_cast<uint16_t>(Rd16(src + i * 2u, be) & mask);
            }
        } else if (srcLen == totalBytesPadded && totalBytesPadded > totalBytesContig) {
            const uint32_t mask = (1u << bps) - 1u;
            for (uint32_t y = 0; y < blockH; ++y) {
                const uint8_t* rp = src + static_cast<size_t>(y) * rowBytesPadded;
                uint32_t bitBuf = 0;
                int bits = 0;
                size_t bi = 0;
                for (size_t x = 0; x < rowSamples; ++x) {
                    while (bits < static_cast<int>(bps)) {
                        bitBuf = (bitBuf << 8) | ((bi < rowBytesPadded) ? rp[bi++] : 0u);
                        bits += 8;
                    }
                    bits -= static_cast<int>(bps);
                    outSamples[static_cast<size_t>(y) * rowSamples + x] = static_cast<uint16_t>((bitBuf >> bits) & mask);
                }
            }
        } else {
            if (srcLen < totalBytesContig) return false;
            const uint32_t mask = (1u << bps) - 1u;
            uint32_t bitBuf = 0;
            int bits = 0;
            size_t bi = 0;
            for (size_t i = 0; i < totalSamples; ++i) {
                while (bits < static_cast<int>(bps)) {
                    bitBuf = (bitBuf << 8) | ((bi < srcLen) ? src[bi++] : 0u);
                    bits += 8;
                }
                bits -= static_cast<int>(bps);
                outSamples[i] = static_cast<uint16_t>((bitBuf >> bits) & mask);
            }
        }
    }

    if (predictorTag == 2 && blockW > 1) {
        uint32_t modMask = (bps == 16) ? 0xFFFFu : ((1u << bps) - 1u);
        for (uint32_t y = 0; y < blockH; ++y) {
            uint16_t* row = &outSamples[static_cast<size_t>(y) * rowSamples];
            for (size_t x = blockSpp; x < rowSamples; ++x) {
                row[x] = static_cast<uint16_t>((row[x] + row[x - blockSpp]) & modMask);
            }
        }
    }
    return true;
}

inline bool DecodePackBitsBuffer(const uint8_t* src, size_t srcLen, size_t expectedBytes, std::vector<uint8_t>& out) {
    return ::Explorer2::StreamCodecs::DecompressPackBits(src, srcLen, out, expectedBytes);
}

inline void ApplyExifOrientationBGRA(uint16_t orientation, uint32_t& w, uint32_t& h, std::vector<uint8_t>& bgra) {
    if (orientation <= 1 || orientation > 8 || w == 0 || h == 0) return;
    const uint32_t srcW = w, srcH = h;
    const bool swapDims = (orientation >= 5 && orientation <= 8);
    const uint32_t dstW = swapDims ? srcH : srcW;
    const uint32_t dstH = swapDims ? srcW : srcH;
    std::vector<uint8_t> rotated(static_cast<size_t>(dstW) * dstH * 4);

    for (uint32_t y = 0; y < srcH; ++y) {
        for (uint32_t x = 0; x < srcW; ++x) {
            uint32_t dx = x, dy = y;
            switch (orientation) {
                case 2: dx = srcW - 1u - x; dy = y;              break;
                case 3: dx = srcW - 1u - x; dy = srcH - 1u - y;  break;
                case 4: dx = x;             dy = srcH - 1u - y;  break;
                case 5: dx = y;             dy = x;              break;
                case 6: dx = srcH - 1u - y; dy = x;              break;
                case 7: dx = srcH - 1u - y; dy = srcW - 1u - x;  break;
                case 8: dx = y;             dy = srcW - 1u - x;  break;
                default: break;
            }
            std::memcpy(&rotated[(static_cast<size_t>(dy) * dstW + dx) * 4],
                        &bgra[(static_cast<size_t>(y) * srcW + x) * 4], 4);
        }
    }
    w = dstW;
    h = dstH;
    bgra = std::move(rotated);
}

inline const uint8_t* GetSrgbGammaLut16384() {
    static uint8_t lut[16385] = {};
    static bool initialized = false;
    if (!initialized) {
        for (int i = 0; i <= 16384; ++i) {
            float lin = static_cast<float>(i) / 16384.0f;
            float srgb = (lin <= 0.0031308f)
                ? (12.92f * lin)
                : (1.055f * std::pow(lin, 1.0f / 2.4f) - 0.055f);
            lut[i] = static_cast<uint8_t>(std::clamp(std::round(srgb * 255.0f), 0.0f, 255.0f));
        }
        initialized = true;
    }
    return lut;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
