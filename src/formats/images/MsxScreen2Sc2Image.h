#pragma once
// MsxScreen2Sc2Image.h — MSX / MSX2 V9918/V9938 Graphic 2 Screen (.sc2) Decoder

namespace Formats {

inline bool DecodeMsxScreen2Sc2Image(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // MSX BSAVE binary header (7 bytes): [0xFE][startAddr:u16le][endAddr:u16le][execAddr:u16le]
    // SCREEN 2 VRAM covers 0x0000..0x37FF (14,336 bytes + 7B header = 14,343B; up to 0x3FFF = 16,391B)
    if (!data || size < 14343u || size > 16391u || data[0] != 0xFEu) return false;

    const uint16_t startAddr = ByteIO::RdU16LE(data + 1u);
    const uint16_t endAddr   = ByteIO::RdU16LE(data + 3u);
    if (startAddr != 0x0000u || endAddr < 0x37FFu || endAddr > 0x3FFFu) return false;
    const size_t vramLen = size - 7u;
    if (vramLen < 0x3800u) return false;

    const uint8_t* vram = data + 7u;

    // Authentic TMS9918A / V9938 16-color RGB palette
    uint8_t pal[16][3] = {
        {   0,   0,   0 }, // 0 Transparent / Backdrop Black
        {   0,   0,   0 }, // 1 Black
        {  33, 200,  66 }, // 2 Medium Green
        {  94, 220, 120 }, // 3 Light Green
        {  84,  85, 237 }, // 4 Dark Blue
        { 125, 118, 252 }, // 5 Light Blue
        { 212,  82,  77 }, // 6 Dark Red
        {  66, 235, 245 }, // 7 Cyan
        { 252,  85,  84 }, // 8 Medium Red
        { 255, 121, 120 }, // 9 Light Red
        { 212, 193,  84 }, // 10 Dark Yellow
        { 230, 206, 128 }, // 11 Light Yellow
        {  33, 176,  59 }, // 12 Dark Green
        { 201,  91, 186 }, // 13 Magenta
        { 204, 204, 204 }, // 14 Gray
        { 255, 255, 255 }, // 15 White
    };

    // Optional MSX2 V9938 custom 9-bit palette at VRAM 0x1B80 (32 bytes: [0x0R<<4 | 0x0B, 0x0G])
    if (vramLen >= 0x1BA0u) {
        bool validV9938Pal = false;
        bool cleanMask = true;
        for (size_t i = 0; i < 16u; ++i) {
            const uint8_t b0 = vram[0x1B80u + i * 2u + 0u];
            const uint8_t b1 = vram[0x1B80u + i * 2u + 1u];
            if ((b0 & 0x88u) != 0u || (b1 & 0xF8u) != 0u) { cleanMask = false; break; }
            if (b0 != 0u || b1 != 0u) validV9938Pal = true;
        }
        if (cleanMask && validV9938Pal) {
            for (size_t i = 0; i < 16u; ++i) {
                const uint8_t b0 = vram[0x1B80u + i * 2u + 0u];
                const uint8_t b1 = vram[0x1B80u + i * 2u + 1u];
                pal[i][0] = static_cast<uint8_t>(((b0 >> 4) & 7u) * 255u / 7u);
                pal[i][2] = static_cast<uint8_t>((b0 & 7u) * 255u / 7u);
                pal[i][1] = static_cast<uint8_t>((b1 & 7u) * 255u / 7u);
            }
        }
    }

    constexpr uint32_t kW = 256u;
    constexpr uint32_t kH = 192u;
    std::vector<uint8_t> bgra(static_cast<size_t>(kW) * kH * 4u, 0u);

    // 32x24 tiles across 3 horizontal thirds (banks 0, 1, 2 of 8 tile rows each)
    for (uint32_t ty = 0u; ty < 24u; ++ty) {
        const size_t bank = ty / 8u;
        const size_t bankOff = bank * 0x0800u;
        for (uint32_t tx = 0u; tx < 32u; ++tx) {
            const uint8_t tileCode = vram[0x1800u + ty * 32u + tx];
            const size_t patBase = bankOff + static_cast<size_t>(tileCode) * 8u;
            const size_t colBase = 0x2000u + bankOff + static_cast<size_t>(tileCode) * 8u;
            for (uint32_t row = 0u; row < 8u; ++row) {
                const uint8_t bits = vram[patBase + row];
                const uint8_t cols = vram[colBase + row];
                const uint8_t fg = (cols >> 4) & 0x0Fu;
                const uint8_t bg = cols & 0x0Fu;
                const uint32_t py = ty * 8u + row;
                for (uint32_t px = 0u; px < 8u; ++px) {
                    const uint8_t ci = ((bits >> (7u - px)) & 1u) ? fg : bg;
                    const uint32_t dx = tx * 8u + px;
                    WritePremulBGRA(&bgra[(static_cast<size_t>(py) * kW + dx) * 4u],
                                    pal[ci][0], pal[ci][1], pal[ci][2], 255u);
                }
            }
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, kW, kH, std::move(bgra),
        L"MSX Graphic 2 Screen (.sc2)",
        maxDimension);
}

} // namespace Formats
