#pragma once
// PlayStation4GnfImage.h — Sony PlayStation 4 Gnm Texture (.gnf — "GNF ") Decoder

namespace Formats {

namespace DetailPs4Gnf {

// PS4 Gnm 8x8 micro-tile pixel/block index (1DThinDisplay / 1DThin)
inline uint32_t GnmMicroTile8x8Index(uint32_t x, uint32_t y) noexcept {
    // Bit layout inside 8x8 tile: [y2][x2][y1][x1][y0][x0] -> standard 3-bit Morton Z-order
    const uint32_t b0 = (x >> 0) & 1u;
    const uint32_t b1 = (x >> 1) & 1u;
    const uint32_t b2 = (y >> 0) & 1u;
    const uint32_t b3 = (x >> 2) & 1u;
    const uint32_t b4 = (y >> 1) & 1u;
    const uint32_t b5 = (y >> 2) & 1u;
    return (b0 << 0) | (b1 << 1) | (b2 << 2) | (b3 << 3) | (b4 << 4) | (b5 << 5);
}

} // namespace DetailPs4Gnf

inline bool DecodePlayStation4GnfImage(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // 8B GNF magic+contentsSize + >=40B GnfContents (version, count, 32B T# sharp) = 48B minimum
    if (!data || size < 48u || std::memcmp(data, "GNF ", 4) != 0) return false;

    const uint32_t contentsSize = ByteIO::RdU32LE(data + 4u);
    if (contentsSize < 40u || contentsSize > 65536u || 8ULL + contentsSize > size) return false;

    const uint8_t version     = data[8u];
    const uint8_t numTextures = data[9u];
    if ((version != 1u && version != 2u) || numTextures == 0u || numTextures > 64u) return false;

    // First 32-byte Gnm T# descriptor @ +16 (version 1 & 2 place userData/T# at +16)
    const uint64_t w0 = ByteIO::RdU64LE(data + 16u);
    const uint64_t w1 = ByteIO::RdU64LE(data + 24u);
    const uint64_t w2 = ByteIO::RdU64LE(data + 32u);

    const uint32_t dataFmt   = static_cast<uint32_t>((w0 >> 38) & 0x3Fu);
    const uint32_t width     = static_cast<uint32_t>((w1 & 0x3FFFu) + 1u);
    const uint32_t height    = static_cast<uint32_t>(((w1 >> 14) & 0x3FFFu) + 1u);
    const uint32_t tilingIdx = static_cast<uint32_t>((w1 >> 56) & 0x1Fu);
    const uint32_t pitchField = static_cast<uint32_t>(((w2 >> 0) & 0x3FFFu) + 1u);

    if (width == 0u || height == 0u || width > kMaxRasterDimension || height > kMaxRasterDimension) return false;
    if (static_cast<uint64_t>(width) * height > 64ULL * 1024ULL * 1024ULL) return false;

    const size_t surfStart = 8u + static_cast<size_t>(contentsSize);
    const uint8_t* surf = data + surfStart;
    const size_t surfBytes = size - surfStart;

    const bool isTiled = (tilingIdx != 8u); // 8 = kTileModeDisplay_LinearAligned; 13/14 = 1DThin 8x8 tiled
    const uint32_t effPitch = (pitchField >= width && pitchField <= kMaxRasterDimension) ? pitchField : width;

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);
    const wchar_t* fmtLabel = L"RGBA8";

    if (dataFmt == 0x0Au || dataFmt == 0x01u) {
        // 0x0A = kDataFormatR8G8B8A8Unorm, 0x01 = kDataFormatR8Unorm
        const size_t bpp = (dataFmt == 0x0Au) ? 4u : 1u;
        fmtLabel = (dataFmt == 0x0Au) ? L"RGBA8" : L"R8";
        const uint32_t alignedW = isTiled ? ((effPitch + 7u) & ~7u) : effPitch;
        const uint32_t alignedH = isTiled ? ((height + 7u) & ~7u)   : height;
        const uint64_t need = static_cast<uint64_t>(alignedW) * alignedH * bpp;
        const uint64_t minLinear = static_cast<uint64_t>(width) * height * bpp;
        if (surfBytes < (isTiled ? need : minLinear)) return false;
        const uint32_t rowPixels = (surfBytes >= need) ? alignedW : width;

        for (uint32_t y = 0u; y < height; ++y) {
            for (uint32_t x = 0u; x < width; ++x) {
                size_t pixIdx = 0u;
                if (isTiled) {
                    const uint32_t tilesX = rowPixels / 8u;
                    const uint32_t tileIdx = (y / 8u) * tilesX + (x / 8u);
                    pixIdx = static_cast<size_t>(tileIdx) * 64u + DetailPs4Gnf::GnmMicroTile8x8Index(x & 7u, y & 7u);
                } else {
                    pixIdx = static_cast<size_t>(y) * rowPixels + x;
                }
                if ((pixIdx + 1u) * bpp > surfBytes) return false;
                const uint8_t* p = surf + pixIdx * bpp;
                if (bpp == 4u) {
                    WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], p[0], p[1], p[2], p[3]);
                } else {
                    WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], p[0], p[0], p[0], 255u);
                }
            }
        }
    } else if (dataFmt == 0x23u || dataFmt == 0x24u || dataFmt == 0x25u || dataFmt == 0x29u) {
        // 0x23=BC1, 0x24=BC2, 0x25=BC3, 0x29=BC7
        const size_t blkBytes = (dataFmt == 0x23u) ? 8u : 16u;
        fmtLabel = (dataFmt == 0x23u) ? L"BC1" : (dataFmt == 0x24u ? L"BC2" : (dataFmt == 0x25u ? L"BC3" : L"BC7"));
        const uint32_t bxCount = (width  + 3u) / 4u;
        const uint32_t byCount = (height + 3u) / 4u;
        const uint32_t alignedBx = isTiled ? ((bxCount + 7u) & ~7u) : bxCount;
        const uint32_t alignedBy = isTiled ? ((byCount + 7u) & ~7u) : byCount;
        const uint64_t minNeed = static_cast<uint64_t>(bxCount) * byCount * blkBytes;
        const uint64_t tiledNeed = static_cast<uint64_t>(alignedBx) * alignedBy * blkBytes;
        if (surfBytes < (isTiled ? tiledNeed : minNeed)) return false;

        uint8_t blkRgba[64]{};
        for (uint32_t by = 0u; by < byCount; ++by) {
            for (uint32_t bx = 0u; bx < bxCount; ++bx) {
                size_t blkIdx = 0u;
                if (isTiled) {
                    const uint32_t tilesX = alignedBx / 8u;
                    blkIdx = static_cast<size_t>((by / 8u) * tilesX + (bx / 8u)) * 64u +
                             DetailPs4Gnf::GnmMicroTile8x8Index(bx & 7u, by & 7u);
                } else {
                    blkIdx = static_cast<size_t>(by) * bxCount + bx;
                }
                const size_t byteOff = blkIdx * blkBytes;
                if (byteOff + blkBytes > surfBytes) return false;
                if      (dataFmt == 0x23u) GpuTex::DecodeBC1Block(surf + byteOff, blkRgba, true, false);
                else if (dataFmt == 0x24u) GpuTex::DecodeBC2Block(surf + byteOff, blkRgba);
                else if (dataFmt == 0x25u) GpuTex::DecodeBC3Block(surf + byteOff, blkRgba);
                else                       GpuTex::DecodeBC7Block(surf + byteOff, blkRgba);

                for (uint32_t py = 0u; py < 4u; ++py) {
                    const uint32_t dy = by * 4u + py;
                    if (dy >= height) continue;
                    for (uint32_t px = 0u; px < 4u; ++px) {
                        const uint32_t dx = bx * 4u + px;
                        if (dx >= width) continue;
                        const uint8_t* s = &blkRgba[(py * 4u + px) * 4u];
                        WritePremulBGRA(&bgra[(static_cast<size_t>(dy) * width + dx) * 4u], s[0], s[1], s[2], s[3]);
                    }
                }
            }
        }
    } else {
        return false;
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        std::wstring(L"PlayStation 4 GNF Texture (.gnf ") + fmtLabel + L")",
        maxDimension);
}

} // namespace Formats
