#pragma once
// KonamiCtxrImage.h — Konami Metal Gear Solid 2/3 HD & Master Collection Texture (.ctxr — "TXRC")
// Supports uncompressed 32-bit ARGB8888 as well as BC1/DXT1, BC2/DXT3, and BC3/DXT5 compressed mip0 payloads.

namespace Formats {

inline bool DecodeKonamiCtxr(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    if (!data || size < 0x88u || size > (128u << 20)) return false;
    if (std::memcmp(data, "TXRC", 4) != 0) return false;

    const uint32_t version  = ByteIO::RdU32BE(data + 0x04u);
    const uint16_t width    = ByteIO::RdU16BE(data + 0x08u);
    const uint16_t height   = ByteIO::RdU16BE(data + 0x0Au);
    const uint16_t depth    = ByteIO::RdU16BE(data + 0x0Cu);
    const uint16_t pixFmt   = ByteIO::RdU16BE(data + 0x0Eu);
    const uint8_t  mipCount = data[0x26u];
    const uint32_t mip0Len  = ByteIO::RdU32BE(data + 0x80u);

    if (version != 7u && version != 8u) return false;
    if (width == 0u || height == 0u || width > 8192u || height > 8192u || depth == 0u || depth > 64u) return false;
    if (mipCount == 0u || mipCount > 16u) return false;

    int bcMode = 0; // 0 = ARGB8888, 1 = BC1/DXT1, 2 = BC2/DXT3, 3 = BC3/DXT5
    if (pixFmt == 1u || pixFmt == 6u || std::memcmp(data + 0x10u, "DXT1", 4) == 0) bcMode = 1;
    else if (pixFmt == 2u || pixFmt == 7u || std::memcmp(data + 0x10u, "DXT3", 4) == 0) bcMode = 2;
    else if (pixFmt == 3u || pixFmt == 8u || std::memcmp(data + 0x10u, "DXT5", 4) == 0) bcMode = 3;
    else if (pixFmt != 0u) return false;

    const size_t nPx = static_cast<size_t>(width) * height;
    const uint8_t* src = data + 0x84u;
    std::vector<uint8_t> bgra(nPx * 4u, 0u);

    if (bcMode == 0) {
        const uint64_t expectedBytes = static_cast<uint64_t>(width) * height * 4ULL;
        if (mip0Len < expectedBytes || expectedBytes > size - 0x84u) return false;

        // CTXR stores big-endian 32-bit ARGB `[A, R, G, B]` pixels at 0x84
        for (size_t i = 0u; i < nPx; ++i) {
            const uint8_t a = src[i * 4u + 0u];
            const uint8_t r = src[i * 4u + 1u];
            const uint8_t g = src[i * 4u + 2u];
            const uint8_t b = src[i * 4u + 3u];
            WritePremulBGRA(&bgra[i * 4u], r, g, b, a);
        }
    } else {
        const uint32_t blocksX = (static_cast<uint32_t>(width) + 3u) / 4u;
        const uint32_t blocksY = (static_cast<uint32_t>(height) + 3u) / 4u;
        const size_t blockBytes = (bcMode == 1) ? 8u : 16u;
        const uint64_t expectedBytes = static_cast<uint64_t>(blocksX) * blocksY * blockBytes;
        if (mip0Len < expectedBytes || expectedBytes > size - 0x84u) return false;

        uint8_t tileRgba[64];
        size_t bOff = 0u;
        for (uint32_t by = 0; by < blocksY; ++by) {
            for (uint32_t bx = 0; bx < blocksX; ++bx, bOff += blockBytes) {
                if (bcMode == 1) GpuTex::DecodeBC1Block(src + bOff, tileRgba, true, false);
                else if (bcMode == 2) GpuTex::DecodeBC2Block(src + bOff, tileRgba);
                else GpuTex::DecodeBC3Block(src + bOff, tileRgba);

                for (uint32_t py = 0; py < 4u; ++py) {
                    const uint32_t dy = by * 4u + py;
                    if (dy >= height) continue;
                    for (uint32_t px = 0; px < 4u; ++px) {
                        const uint32_t dx = bx * 4u + px;
                        if (dx >= width) continue;
                        const uint8_t* sp = &tileRgba[(py * 4u + px) * 4u];
                        WritePremulBGRA(&bgra[(static_cast<size_t>(dy) * width + dx) * 4u], sp[0], sp[1], sp[2], sp[3]);
                    }
                }
            }
        }
    }

    const wchar_t* label = (bcMode == 1) ? L"Konami MGS HD Texture (.ctxr DXT1)" :
                           (bcMode == 2) ? L"Konami MGS HD Texture (.ctxr DXT3)" :
                           (bcMode == 3) ? L"Konami MGS HD Texture (.ctxr DXT5)" :
                                           L"Konami MGS HD Texture (.ctxr TXRC)";
    return ConsolePx::FinalizeConsoleImageInfo(outInfo, width, height, std::move(bgra), label, maxDimension);
}

} // namespace Formats
