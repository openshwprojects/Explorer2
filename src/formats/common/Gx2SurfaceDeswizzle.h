#pragma once
// Gx2SurfaceDeswizzle.h — Wii U GX2 surfaces: the tile modes untangled
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// ============================================================================
// Wii U Latte / AMD R600 GX2 Surface Deswizzler (tileMode 0..7, uncompressed & BCn)
// Shared by NintendoWiiUBflim.h (.bflim) and NamcoNut.h (NTWU .nut).
// ============================================================================
inline uint32_t ComputeGx2MicroTilePixelIndex(uint32_t x, uint32_t y, uint32_t bppBits, uint32_t thickness) {
    const uint32_t x0 = x & 1u, x1 = (x >> 1) & 1u, x2 = (x >> 2) & 1u;
    const uint32_t y0 = y & 1u, y1 = (y >> 1) & 1u, y2 = (y >> 2) & 1u;
    uint32_t b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0, b7 = 0;
    if (bppBits == 8u) {
        b0 = x0; b1 = x1; b2 = x2; b3 = y1; b4 = y0; b5 = y2;
    } else if (bppBits == 16u) {
        b0 = x0; b1 = x1; b2 = x2; b3 = y0; b4 = y1; b5 = y2;
    } else if (bppBits == 32u || bppBits == 96u) {
        if (thickness == 4u) {
            b0 = x0; b1 = y0; b3 = x1; b4 = y1; b6 = x2; b7 = y2;
        } else {
            b0 = x0; b1 = x1; b2 = y0; b3 = x2; b4 = y1; b5 = y2;
        }
    } else if (bppBits == 64u) {
        if (thickness == 4u) {
            b0 = x0; b1 = y0; b3 = x1; b4 = x2; b5 = y1; b7 = y2;
        } else {
            b0 = x0; b1 = y0; b2 = x1; b3 = x2; b4 = y1; b5 = y2;
        }
    } else { // 128-bit (RGBA32F, BC2/BC3/BC5/BC6H/BC7 4x4 blocks)
        if (thickness == 4u) {
            b0 = y0; b2 = x0; b3 = x1; b4 = x2; b5 = y1; b7 = y2;
        } else {
            b0 = y0; b1 = x0; b2 = x1; b3 = x2; b4 = y1; b5 = y2;
        }
    }
    return b0 | (b1 << 1) | (b2 << 2) | (b3 << 3) | (b4 << 4) | (b5 << 5) | (b6 << 6) | (b7 << 7);
}

inline bool DeswizzleWiiUGx2Surface(
    const uint8_t* src,
    size_t srcLen,
    uint32_t elemW,
    uint32_t elemH,
    uint32_t bytesPerElem,
    uint32_t tileMode,
    uint32_t pipeSwizzle,
    uint32_t bankSwizzle,
    std::vector<uint8_t>& outLinear)
{
    if (!src || elemW == 0 || elemH == 0 || elemW > 16384u || elemH > 16384u) return false;
    if (bytesPerElem != 1u && bytesPerElem != 2u && bytesPerElem != 4u && bytesPerElem != 8u && bytesPerElem != 16u) {
        return false;
    }
    const uint64_t linearBytes = static_cast<uint64_t>(elemW) * elemH * bytesPerElem;
    if (linearBytes == 0 || linearBytes > 256ull * 1024ull * 1024ull) return false;

    const uint32_t tm = tileMode & 0x1Fu;
    if (tm == 0u) {
        if (srcLen < linearBytes) return false;
        outLinear.assign(src, src + static_cast<size_t>(linearBytes));
        return true;
    }

    if (tm == 1u) { // GX2_TILE_MODE_LINEAR_ALIGNED
        const uint32_t pitchAlign = std::max<uint32_t>(8u, 64u / bytesPerElem);
        const uint32_t alignedPitch = (elemW + pitchAlign - 1u) & ~(pitchAlign - 1u);
        const uint64_t alignedBytes = static_cast<uint64_t>(alignedPitch) * elemH * bytesPerElem;
        const uint32_t rowStrideElems = (srcLen >= alignedBytes) ? alignedPitch : elemW;
        if (srcLen < static_cast<uint64_t>(rowStrideElems) * elemH * bytesPerElem) return false;
        outLinear.resize(static_cast<size_t>(linearBytes));
        for (uint32_t y = 0; y < elemH; ++y) {
            std::memcpy(
                outLinear.data() + static_cast<size_t>(y) * elemW * bytesPerElem,
                src + static_cast<size_t>(y) * rowStrideElems * bytesPerElem,
                static_cast<size_t>(elemW) * bytesPerElem);
        }
        return true;
    }

    const uint32_t bppBits = bytesPerElem * 8u;

    // 1D Micro-Tiled modes: 2 = 1D_TILED_THIN1 (thickness=1), 3 = 1D_TILED_THICK (thickness=4)
    if (tm == 2u || tm == 3u) {
        const uint32_t thickness = (tm == 3u) ? 4u : 1u;
        const uint32_t pitchAlign = std::max<uint32_t>(8u, 64u / (bytesPerElem * thickness));
        uint32_t alignedPitch = (elemW + pitchAlign - 1u) & ~(pitchAlign - 1u);
        const uint32_t alignedH = (elemH + 7u) & ~7u;
        const uint32_t microTileBytes = 64u * bytesPerElem * thickness;
        uint32_t tilesPerRow = alignedPitch / 8u;
        // Support tight-8-aligned buffers if full GPU pitch padding was stripped
        if (static_cast<uint64_t>(tilesPerRow) * (alignedH / 8u) * microTileBytes > srcLen) {
            alignedPitch = (elemW + 7u) & ~7u;
            tilesPerRow = alignedPitch / 8u;
        }
        outLinear.assign(static_cast<size_t>(linearBytes), 0u);
        for (uint32_t y = 0; y < elemH; ++y) {
            for (uint32_t x = 0; x < elemW; ++x) {
                const uint32_t tx = x >> 3;
                const uint32_t ty = y >> 3;
                const uint32_t pxIdx = ComputeGx2MicroTilePixelIndex(x & 7u, y & 7u, bppBits, thickness);
                const uint64_t srcOff = (static_cast<uint64_t>(ty) * tilesPerRow + tx) * microTileBytes +
                                        static_cast<uint64_t>(pxIdx) * bytesPerElem;
                if (srcOff + bytesPerElem > srcLen) return false;
                std::memcpy(
                    outLinear.data() + (static_cast<size_t>(y) * elemW + x) * bytesPerElem,
                    src + static_cast<size_t>(srcOff),
                    bytesPerElem);
            }
        }
        return true;
    }

    // 2D Macro-Tiled modes: 4 = 2D_TILED_THIN1, 5 = 2D_TILED_THIN2, 6 = 2D_TILED_THIN4, 7 = 2D_TILED_THICK
    if (tm >= 4u && tm <= 15u) {
        const uint32_t thickness = (tm == 7u || tm == 11u || tm == 13u || tm == 15u) ? 4u : 1u;
        uint32_t macroAspect = 1u;
        if (tm == 5u || tm == 9u) macroAspect = 2u;
        else if (tm == 6u || tm == 10u) macroAspect = 4u;

        // Wii U Latte constants: numPipes = 2, numBanks = 4, pipeInterleaveBytes = 256
        const uint32_t macroTilePitch = 32u / macroAspect;
        const uint32_t macroTileHeight = 16u * macroAspect;
        const uint32_t alignedPitch = (elemW + macroTilePitch - 1u) & ~(macroTilePitch - 1u);
        const uint32_t macroTilesPerRow = alignedPitch / macroTilePitch;
        const uint32_t microTileBytes = 64u * bytesPerElem * thickness;
        const uint32_t macroTileBytes = 8u * microTileBytes; // numPipes(2) * numBanks(4) = 8 micro-tiles

        static constexpr uint8_t kBankSwapOrder[4] = { 0, 1, 3, 2 };
        const bool swapBanks = (tm >= 8u && tm <= 11u) || (tm >= 14u && tm <= 15u);
        const uint32_t swapWidth = std::max<uint32_t>(1u, (256u * 2u * 8u) / bppBits);

        outLinear.assign(static_cast<size_t>(linearBytes), 0u);
        for (uint32_t y = 0; y < elemH; ++y) {
            for (uint32_t x = 0; x < elemW; ++x) {
                const uint32_t pxIdx = ComputeGx2MicroTilePixelIndex(x & 7u, y & 7u, bppBits, thickness);
                const uint64_t elemOffBytes = static_cast<uint64_t>(pxIdx) * bytesPerElem;
                const uint64_t macroIdx = static_cast<uint64_t>(y / macroTileHeight) * macroTilesPerRow + (x / macroTilePitch);
                const uint64_t macroOff = macroIdx * macroTileBytes;
                const uint64_t totalOff = elemOffBytes + (macroOff >> 3);

                uint32_t pipe = (((y >> 3) ^ (x >> 3)) & 1u) ^ (pipeSwizzle & 1u);
                uint32_t bank = ((((y >> 5) ^ (x >> 3)) & 1u) | ((((y >> 4) ^ (x >> 4)) & 1u) << 1)) ^ (bankSwizzle & 3u);
                if (swapBanks) {
                    bank ^= kBankSwapOrder[(x / swapWidth) & 3u];
                }

                const uint64_t srcOff = ((totalOff >> 8) << 11) |
                                        (static_cast<uint64_t>(bank & 3u) << 9) |
                                        (static_cast<uint64_t>(pipe & 1u) << 8) |
                                        (totalOff & 0xFFull);
                if (srcOff + bytesPerElem > srcLen) return false;
                std::memcpy(
                    outLinear.data() + (static_cast<size_t>(y) * elemW + x) * bytesPerElem,
                    src + static_cast<size_t>(srcOff),
                    bytesPerElem);
            }
        }
        return true;
    }

    return false;
}

} // namespace GpuTex
