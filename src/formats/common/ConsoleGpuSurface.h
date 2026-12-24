#pragma once
// ConsoleGpuSurface.h — Console GPU surfaces: block layouts, Tegra and Morton deswizzling, DXGI formats
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace ConsoleTexDetail {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64BE;

enum class GpuSurfaceCodec {
    None,
    RGBA8,
    BGRA8,
    ARGB8,
    ABGR8,
    RGB565,
    R8,
    RG8,
    RGBA16F,
    BC1,
    BC2,
    BC3,
    BC4_U,
    BC4_S,
    BC5_U,
    BC5_S,
    BC6H_U,
    BC6H_S,
    BC7,
    ETC2_RGB,
    ETC2_RGBA,
    ASTC_4x4
};

inline bool GetCodecBlockLayout(GpuSurfaceCodec c, uint32_t& outBlockW, uint32_t& outBlockH, uint32_t& outBytesPerBlock) {
    outBlockW = 1u; outBlockH = 1u; outBytesPerBlock = 4u;
    switch (c) {
        case GpuSurfaceCodec::RGBA8:
        case GpuSurfaceCodec::BGRA8:
        case GpuSurfaceCodec::ARGB8:
        case GpuSurfaceCodec::ABGR8:
            outBlockW = 1u; outBlockH = 1u; outBytesPerBlock = 4u; return true;
        case GpuSurfaceCodec::RGB565:
        case GpuSurfaceCodec::RG8:
            outBlockW = 1u; outBlockH = 1u; outBytesPerBlock = 2u; return true;
        case GpuSurfaceCodec::R8:
            outBlockW = 1u; outBlockH = 1u; outBytesPerBlock = 1u; return true;
        case GpuSurfaceCodec::RGBA16F:
            outBlockW = 1u; outBlockH = 1u; outBytesPerBlock = 8u; return true;
        case GpuSurfaceCodec::BC1:
        case GpuSurfaceCodec::BC4_U:
        case GpuSurfaceCodec::BC4_S:
        case GpuSurfaceCodec::ETC2_RGB:
            outBlockW = 4u; outBlockH = 4u; outBytesPerBlock = 8u; return true;
        case GpuSurfaceCodec::BC2:
        case GpuSurfaceCodec::BC3:
        case GpuSurfaceCodec::BC5_U:
        case GpuSurfaceCodec::BC5_S:
        case GpuSurfaceCodec::BC6H_U:
        case GpuSurfaceCodec::BC6H_S:
        case GpuSurfaceCodec::BC7:
        case GpuSurfaceCodec::ETC2_RGBA:
        case GpuSurfaceCodec::ASTC_4x4:
            outBlockW = 4u; outBlockH = 4u; outBytesPerBlock = 16u; return true;
        default:
            return false;
    }
}

// Decode linear surface of blocks/texels into premultiplied BGRA8
inline bool DecodeLinearGpuSurface(
    const uint8_t* src,
    size_t srcLen,
    uint32_t w,
    uint32_t h,
    GpuSurfaceCodec codec,
    std::vector<uint8_t>& outBgra)
{
    uint32_t blkW = 1, blkH = 1, bpb = 4;
    if (!GetCodecBlockLayout(codec, blkW, blkH, bpb) || w == 0 || h == 0 || w > 8192 || h > 8192) return false;
    uint32_t gridW = (w + blkW - 1u) / blkW;
    uint32_t gridH = (h + blkH - 1u) / blkH;
    uint64_t needBytes = static_cast<uint64_t>(gridW) * gridH * bpb;
    if (needBytes > srcLen) return false;

    if (codec == GpuSurfaceCodec::ASTC_4x4) {
        return DecodeAstcSurface(src, srcLen, w, h, 4, 4, outBgra);
    }

    size_t pxTotal = static_cast<size_t>(w) * h;
    if (codec == GpuSurfaceCodec::RGBA16F) {
        std::vector<float> flt(pxTotal * 4u, 0.0f);
        for (size_t i = 0; i < pxTotal; ++i) {
            const uint8_t* sp = src + i * 8u;
            flt[i * 4 + 0] = GpuTex::HalfToFloat(RdU16LE(sp + 0));
            flt[i * 4 + 1] = GpuTex::HalfToFloat(RdU16LE(sp + 2));
            flt[i * 4 + 2] = GpuTex::HalfToFloat(RdU16LE(sp + 4));
            flt[i * 4 + 3] = GpuTex::HalfToFloat(RdU16LE(sp + 6));
        }
        GpuTex::ConvertFloatRgbaToBgra(flt.data(), w, h, false, outBgra);
        return true;
    }
    if (codec == GpuSurfaceCodec::BC6H_U || codec == GpuSurfaceCodec::BC6H_S) {
        std::vector<float> flt(pxTotal * 4u, 0.0f);
        float blkF[64];
        for (uint32_t by = 0; by < gridH; ++by) {
            for (uint32_t bx = 0; bx < gridW; ++bx) {
                GpuTex::DecodeBC6HBlock(src + (static_cast<size_t>(by) * gridW + bx) * 16u, blkF, codec == GpuSurfaceCodec::BC6H_S);
                for (uint32_t py = 0; py < 4u; ++py) {
                    uint32_t dy = by * 4u + py;
                    if (dy >= h) continue;
                    for (uint32_t px = 0; px < 4u; ++px) {
                        uint32_t dx = bx * 4u + px;
                        if (dx >= w) continue;
                        std::memcpy(&flt[(static_cast<size_t>(dy) * w + dx) * 4u], &blkF[(py * 4u + px) * 4u], 16u);
                    }
                }
            }
        }
        GpuTex::ConvertFloatRgbaToBgra(flt.data(), w, h, true, outBgra);
        return true;
    }

    outBgra.assign(pxTotal * 4u, 0u);
    if (blkW == 1u && blkH == 1u) {
        for (size_t i = 0; i < pxTotal; ++i) {
            const uint8_t* sp = src + i * bpb;
            uint8_t r = 0, g = 0, b = 0, a = 255u;
            switch (codec) {
                case GpuSurfaceCodec::RGBA8: r = sp[0]; g = sp[1]; b = sp[2]; a = sp[3]; break;
                case GpuSurfaceCodec::BGRA8: b = sp[0]; g = sp[1]; r = sp[2]; a = sp[3]; break;
                case GpuSurfaceCodec::ARGB8: a = sp[0]; r = sp[1]; g = sp[2]; b = sp[3]; break;
                case GpuSurfaceCodec::ABGR8: a = sp[0]; b = sp[1]; g = sp[2]; r = sp[3]; break;
                case GpuSurfaceCodec::RGB565: {
                    uint16_t v = RdU16LE(sp);
                    r = static_cast<uint8_t>(((v >> 11) & 31u) * 255u / 31u);
                    g = static_cast<uint8_t>(((v >> 5)  & 63u) * 255u / 63u);
                    b = static_cast<uint8_t>((v & 31u) * 255u / 31u);
                    break;
                }
                case GpuSurfaceCodec::R8: r = g = b = sp[0]; break;
                case GpuSurfaceCodec::RG8: r = sp[0]; g = sp[1]; b = 0u; break;
                default: return false;
            }
            WritePremulBGRA(&outBgra[i * 4u], r, g, b, a);
        }
        return true;
    }

    uint8_t blkRgba[64];
    for (uint32_t by = 0; by < gridH; ++by) {
        for (uint32_t bx = 0; bx < gridW; ++bx) {
            const uint8_t* bp = src + (static_cast<size_t>(by) * gridW + bx) * bpb;
            switch (codec) {
                case GpuSurfaceCodec::BC1:       GpuTex::DecodeBC1Block(bp, blkRgba, true); break;
                case GpuSurfaceCodec::BC2:       GpuTex::DecodeBC2Block(bp, blkRgba); break;
                case GpuSurfaceCodec::BC3:       GpuTex::DecodeBC3Block(bp, blkRgba); break;
                case GpuSurfaceCodec::BC4_U:     GpuTex::DecodeBC4Block(bp, blkRgba, false); break;
                case GpuSurfaceCodec::BC4_S:     GpuTex::DecodeBC4Block(bp, blkRgba, true); break;
                case GpuSurfaceCodec::BC5_U:     GpuTex::DecodeBC5Block(bp, blkRgba, false); break;
                case GpuSurfaceCodec::BC5_S:     GpuTex::DecodeBC5Block(bp, blkRgba, true); break;
                case GpuSurfaceCodec::BC7:       GpuTex::DecodeBC7Block(bp, blkRgba); break;
                case GpuSurfaceCodec::ETC2_RGB:  GpuTex::DecodeETC2RgbBlock(bp, blkRgba, true); break;
                case GpuSurfaceCodec::ETC2_RGBA: GpuTex::DecodeETC2Block(bp, blkRgba, true); break;
                default: return false;
            }
            GpuTex::BlitBlock4x4RgbaToPremulBgra(blkRgba, bx, by, w, h, outBgra);
        }
    }
    return true;
}

// NVIDIA Tegra X1 Block-Linear GOB (64B x 8 rows = 512B) deswizzler for Nintendo Switch .bntx
inline bool DeswizzleTegraBlockLinear(
    const uint8_t* swizzled,
    size_t swizzledLen,
    uint32_t gridW,
    uint32_t gridH,
    uint32_t bpb,
    uint32_t blockHeightLog2,
    std::vector<uint8_t>& outLinear)
{
    uint64_t linearBytes = static_cast<uint64_t>(gridW) * gridH * bpb;
    if (linearBytes == 0 || linearBytes > 256ULL * 1024 * 1024) return false;
    outLinear.assign(static_cast<size_t>(linearBytes), 0u);

    uint32_t bhGobs = 1u << std::min<uint32_t>(blockHeightLog2, 5u);
    while (bhGobs > 1u && gridH <= (bhGobs >> 1u) * 8u) {
        bhGobs >>= 1u;
    }

    const uint32_t rowBytes = gridW * bpb;
    const uint32_t widthInGobs = (rowBytes + 63u) / 64u;
    const uint32_t blockRows = bhGobs * 8u;

    for (uint32_t by = 0; by < gridH; ++by) {
        uint32_t gobBlockY = by / blockRows;
        uint32_t remY      = by % blockRows;
        uint32_t gobInBlkY = remY / 8u;
        uint32_t yInGob    = remY & 7u;

        for (uint32_t bx = 0; bx < gridW; ++bx) {
            uint32_t byteX  = bx * bpb;
            uint32_t gobX   = byteX / 64u;
            uint32_t xInGob = byteX & 63u;

            // Intra-GOB 9-bit Tegra X1 Sector-Z swizzle
            uint32_t intraGob = ((xInGob & 32u) << 3) |
                                ((yInGob & 6u)  << 5) |
                                ((xInGob & 16u) << 1) |
                                ((yInGob & 1u)  << 4) |
                                 (xInGob & 15u);

            uint64_t gobIndex = (static_cast<uint64_t>(gobBlockY) * widthInGobs + gobX) * bhGobs + gobInBlkY;
            uint64_t srcOff   = gobIndex * 512ull + intraGob;
            if (srcOff + bpb > swizzledLen) return false;

            size_t dstOff = (static_cast<size_t>(by) * gridW + bx) * bpb;
            std::memcpy(&outLinear[dstOff], swizzled + static_cast<size_t>(srcOff), bpb);
        }
    }
    return true;
}

// General 2D Morton (Z-order) index for power-of-2 & rectangular grids (PS Vita SceGxm / PS3 CellGcm SZ)
inline uint32_t CalcMorton2D(uint32_t x, uint32_t y, uint32_t gridW, uint32_t gridH, bool vitaOrder) {
    // Vita SceGxm interleaves Y in bit 0, X in bit 1: (x0<<1)|y0!
    // PS3 CellGcm SZ interleaves X in bit 0, Y in bit 1: (y0<<1)|x0!
    uint32_t minDim = std::min(gridW, gridH);
    uint32_t logMin = 0;
    while ((1u << (logMin + 1u)) <= minDim) ++logMin;
    if ((1u << logMin) < minDim) ++logMin; // round up if non-pow2

    uint32_t idx = 0;
    uint32_t bitOut = 0;
    for (uint32_t b = 0; b < logMin; ++b) {
        uint32_t xb = (x >> b) & 1u;
        uint32_t yb = (y >> b) & 1u;
        if (vitaOrder) {
            idx |= (yb << bitOut);
            idx |= (xb << (bitOut + 1u));
        } else {
            idx |= (xb << bitOut);
            idx |= (yb << (bitOut + 1u));
        }
        bitOut += 2u;
    }
    if (gridW >= gridH) {
        idx |= ((x >> logMin) << bitOut);
    } else {
        idx |= ((y >> logMin) << bitOut);
    }
    return idx;
}

inline bool DeswizzleMortonSurface(
    const uint8_t* swizzled,
    size_t swizzledLen,
    uint32_t gridW,
    uint32_t gridH,
    uint32_t bpb,
    bool vitaOrder,
    std::vector<uint8_t>& outLinear)
{
    uint64_t totalBytes = static_cast<uint64_t>(gridW) * gridH * bpb;
    if (totalBytes == 0 || totalBytes > 256ULL * 1024 * 1024) return false;
    outLinear.assign(static_cast<size_t>(totalBytes), 0u);

    for (uint32_t by = 0; by < gridH; ++by) {
        for (uint32_t bx = 0; bx < gridW; ++bx) {
            uint32_t mIdx = CalcMorton2D(bx, by, gridW, gridH, vitaOrder);
            uint64_t srcOff = static_cast<uint64_t>(mIdx) * bpb;
            if (srcOff + bpb > swizzledLen) return false;
            std::memcpy(&outLinear[(static_cast<size_t>(by) * gridW + bx) * bpb],
                        swizzled + static_cast<size_t>(srcOff), bpb);
        }
    }
    return true;
}

inline GpuSurfaceCodec MapDxgiToSurfaceCodec(uint32_t dxgi) {
    switch (dxgi) {
        case 9: case 10:               return GpuSurfaceCodec::RGBA16F;
        case 27: case 28: case 29:     return GpuSurfaceCodec::RGBA8;
        case 60: case 61:              return GpuSurfaceCodec::R8;
        case 70: case 71: case 72:     return GpuSurfaceCodec::BC1;
        case 73: case 74: case 75:     return GpuSurfaceCodec::BC2;
        case 76: case 77: case 78:     return GpuSurfaceCodec::BC3;
        case 79: case 80:              return GpuSurfaceCodec::BC4_U;
        case 81:                       return GpuSurfaceCodec::BC4_S;
        case 82: case 83:              return GpuSurfaceCodec::BC5_U;
        case 84:                       return GpuSurfaceCodec::BC5_S;
        case 85:                       return GpuSurfaceCodec::RGB565;
        case 87: case 88: case 90: case 91: return GpuSurfaceCodec::BGRA8;
        case 94: case 95:              return GpuSurfaceCodec::BC6H_U;
        case 96:                       return GpuSurfaceCodec::BC6H_S;
        case 97: case 98: case 99:     return GpuSurfaceCodec::BC7;
        default:                       return GpuSurfaceCodec::None;
    }
}

} // namespace ConsoleTexDetail

} // namespace Formats
