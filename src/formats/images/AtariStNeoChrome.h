#pragma once
// AtariStNeoChrome.h — Atari ST NEOchrome Bitplane Picture (.neo) Decoder

namespace Formats {

inline bool DecodeAtariStNeoChrome(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // Exact NEOchrome file size: 128-byte big-endian header + 32,000-byte Atari ST screen RAM = 32,128 bytes
    if (!data || size != 32128u) return false;

    const uint16_t flag = ByteIO::RdU16BE(data + 0u);
    const uint16_t res  = ByteIO::RdU16BE(data + 2u);
    if (flag != 0u || res > 2u) return false;

    // Validate header xOff/yOff/width/height fields (0 or screen dimensions)
    const uint16_t hdrW = ByteIO::RdU16BE(data + 52u);
    const uint16_t hdrH = ByteIO::RdU16BE(data + 54u);
    if (hdrW > 640u || hdrH > 400u) return false;

    // Decode 16 Atari ST / STe 9-bit / 12-bit palette entries at +4..+35
    // STe twisted 4-bit nibble: bit 3 of nibble is stored in bit 0, bits 2..0 in bits 3..1 -> ((n & 7) << 1) | ((n >> 3) & 1)
    bool usesSteLowBit = false;
    for (int i = 0; i < 16; ++i) {
        const uint16_t w = ByteIO::RdU16BE(data + 4u + static_cast<size_t>(i) * 2u);
        if ((w & 0xF000u) != 0u) return false; // upper 4 bits of Atari ST palette word must be 0
        if ((w & 0x0888u) != 0u) usesSteLowBit = true;
    }

    uint8_t palR[16]{}, palG[16]{}, palB[16]{};
    auto decodeChan = [usesSteLowBit](uint16_t nib) -> uint8_t {
        if (usesSteLowBit) {
            const uint32_t ste4 = ((nib & 0x7u) << 1) | ((nib >> 3) & 0x1u);
            return static_cast<uint8_t>(ste4 * 17u);
        }
        return static_cast<uint8_t>((nib & 0x7u) * 255u / 7u);
    };
    for (int i = 0; i < 16; ++i) {
        const uint16_t w = ByteIO::RdU16BE(data + 4u + static_cast<size_t>(i) * 2u);
        palR[i] = decodeChan((w >> 8) & 0xFu);
        palG[i] = decodeChan((w >> 4) & 0xFu);
        palB[i] = decodeChan((w >> 0) & 0xFu);
    }

    const uint32_t width  = (res == 0u) ? 320u : 640u;
    const uint32_t height = (res == 2u) ? 400u : 200u;
    const uint32_t planes = (res == 0u) ? 4u   : (res == 1u ? 2u : 1u);

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);
    const uint8_t* vram = data + 128u;
    const size_t groupsPerRow = width / 16u;
    const size_t rowBytes = groupsPerRow * planes * 2u; // always 160 bytes (res 0 & 1) or 80 bytes (res 2)

    for (uint32_t y = 0u; y < height; ++y) {
        const uint8_t* row = vram + static_cast<size_t>(y) * rowBytes;
        for (size_t g = 0u; g < groupsPerRow; ++g) {
            uint16_t pw[4] = { 0u, 0u, 0u, 0u };
            for (uint32_t p = 0u; p < planes; ++p) {
                pw[p] = ByteIO::RdU16BE(row + (g * planes + p) * 2u);
            }
            for (uint32_t bit = 0u; bit < 16u; ++bit) {
                const uint32_t shift = 15u - bit;
                uint32_t idx = 0u;
                for (uint32_t p = 0u; p < planes; ++p) {
                    idx |= (((pw[p] >> shift) & 1u) << p);
                }
                const size_t dstOff = (static_cast<size_t>(y) * width + g * 16u + bit) * 4u;
                if (planes == 1u) {
                    const uint8_t v = (idx == 0u) ? 255u : 0u; // Atari ST high-res monochrome: 0 = white, 1 = black
                    WritePremulBGRA(&bgra[dstOff], v, v, v, 255u);
                } else {
                    WritePremulBGRA(&bgra[dstOff], palR[idx], palG[idx], palB[idx], 255u);
                }
            }
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        L"Atari ST NEOchrome (.neo)",
        maxDimension);
}

} // namespace Formats
