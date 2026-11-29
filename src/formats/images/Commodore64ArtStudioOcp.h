#pragma once
// Commodore64ArtStudioOcp.h — Commodore 64 OCP Advanced Art Studio Hires & Multicolor (.ocp) Decoder

namespace Formats {

inline bool DecodeCommodore64ArtStudioOcp(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // C64 Art Studio PRG load address = 0x2000:
    //  - Hires Art Studio:      2B addr + 8000B bitmap + 1000B screen RAM [+ 1..8B border/magic] -> 9002..9012 bytes
    //  - Multicolor Art Studio: 2B addr + 8000B bitmap + 1000B screen RAM + border + bg + 1000B color RAM [+ pad] -> 10004..10026 bytes
    if (!data || size < 9002u || size > 10026u) return false;
    const uint16_t loadAddr = ByteIO::RdU16LE(data);
    if (loadAddr != 0x2000u) return false;

    const bool isHires = (size >= 9002u && size <= 9012u);
    const bool isMulti = (size >= 10004u && size <= 10026u);
    if (!isHires && !isMulti) return false;

    // Authentic C64 VIC-II Pepto 16-color RGB palette
    static constexpr uint8_t kC64Pal[16][3] = {
        {   0,   0,   0 }, //  0 Black
        { 255, 255, 255 }, //  1 White
        { 104,  55,  43 }, //  2 Red
        { 112, 164, 178 }, //  3 Cyan
        { 111,  61, 134 }, //  4 Purple
        {  88, 141,  67 }, //  5 Green
        {  53,  40, 121 }, //  6 Blue
        { 184, 199, 111 }, //  7 Yellow
        { 111,  79,  37 }, //  8 Orange
        {  67,  57,   0 }, //  9 Brown
        { 154, 103,  89 }, // 10 Light Red
        {  68,  68,  68 }, // 11 Dark Grey
        { 108, 108, 108 }, // 12 Grey
        { 154, 210, 132 }, // 13 Light Green
        { 108,  94, 181 }, // 14 Light Blue
        { 149, 149, 149 }, // 15 Light Grey
    };

    constexpr uint32_t kW = 320u;
    constexpr uint32_t kH = 200u;
    std::vector<uint8_t> bgra(static_cast<size_t>(kW) * kH * 4u, 0u);

    const uint8_t* bmp    = data + 2u;
    const uint8_t* scrRam = data + 8002u;

    if (isHires) {
        for (uint32_t y = 0u; y < kH; ++y) {
            const uint32_t cy = y / 8u;
            const uint32_t ry = y & 7u;
            for (uint32_t cx = 0u; cx < 40u; ++cx) {
                const uint8_t bits = bmp[(cy * 40u + cx) * 8u + ry];
                const uint8_t cols = scrRam[cy * 40u + cx];
                const uint8_t fg = (cols >> 4) & 0x0Fu;
                const uint8_t bg = cols & 0x0Fu;
                for (uint32_t px = 0u; px < 8u; ++px) {
                    const uint8_t ci = ((bits >> (7u - px)) & 1u) ? fg : bg;
                    WritePremulBGRA(&bgra[(static_cast<size_t>(y) * kW + cx * 8u + px) * 4u],
                                    kC64Pal[ci][0], kC64Pal[ci][1], kC64Pal[ci][2], 255u);
                }
            }
        }
    } else {
        // OCP Advanced Art Studio multicolor: [8000B bmp][1000B scr][border][bg][14B pad or 0B][1000B colRam]
        const uint8_t bgCol = data[9003u] & 0x0Fu;
        const size_t colRamOff = (size >= 10018u) ? 9018u : 9004u;
        if (colRamOff + 1000u > size) return false;
        const uint8_t* colRam = data + colRamOff;

        for (uint32_t y = 0u; y < kH; ++y) {
            const uint32_t cy = y / 8u;
            const uint32_t ry = y & 7u;
            for (uint32_t cx = 0u; cx < 40u; ++cx) {
                const uint8_t bits = bmp[(cy * 40u + cx) * 8u + ry];
                const uint8_t sc   = scrRam[cy * 40u + cx];
                const uint8_t cr   = colRam[cy * 40u + cx] & 0x0Fu;
                for (uint32_t pair = 0u; pair < 4u; ++pair) {
                    const uint8_t two = (bits >> (6u - pair * 2u)) & 0x03u;
                    const uint8_t ci = (two == 0u) ? bgCol
                                     : (two == 1u) ? ((sc >> 4) & 0x0Fu)
                                     : (two == 2u) ? (sc & 0x0Fu)
                                                   : cr;
                    const size_t d0 = (static_cast<size_t>(y) * kW + cx * 8u + pair * 2u) * 4u;
                    WritePremulBGRA(&bgra[d0],      kC64Pal[ci][0], kC64Pal[ci][1], kC64Pal[ci][2], 255u);
                    WritePremulBGRA(&bgra[d0 + 4u], kC64Pal[ci][0], kC64Pal[ci][1], kC64Pal[ci][2], 255u);
                }
            }
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, kW, kH, std::move(bgra),
        isHires ? L"C64 OCP Art Studio Hires (.ocp)" : L"C64 OCP Art Studio Multicolor (.ocp)",
        maxDimension);
}

} // namespace Formats
