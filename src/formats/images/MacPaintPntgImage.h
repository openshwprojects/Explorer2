#pragma once
// MacPaintPntgImage.h — Apple MacPaint 576x720 1-bit PackBits Document (.pntg) Decoder

namespace Formats {

inline bool DecodeMacPaintPntgImage(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    if (!data || size < 512u + 720u) return false;

    size_t hdrOff = 0u;
    size_t dataLimit = size;
    // Optional 128-byte MacBinary II header ("PNTG" fileType @ +65..+68)
    if (size >= 128u + 512u + 720u && data[0] == 0u && data[1] >= 1u && data[1] <= 63u && data[74] == 0u &&
        std::memcmp(data + 65u, "PNTG", 4) == 0)
    {
        const uint32_t dfLen = ByteIO::RdU32BE(data + 83u);
        if (dfLen < 512u + 720u || 128ULL + dfLen > size) return false;
        hdrOff = 128u;
        dataLimit = 128u + static_cast<size_t>(dfLen);
    } else {
        // Raw MacPaint 512-byte header: version 0..4 @ +0, and reserved bytes +308..+511 must be 0
        const uint32_t ver = ByteIO::RdU32BE(data);
        if (ver > 4u) return false;
        for (size_t i = 308u; i < 512u; ++i) {
            if (data[i] != 0u) return false;
        }
    }

    constexpr uint32_t kW = 576u;
    constexpr uint32_t kH = 720u;
    constexpr size_t kRowBytes = 72u; // 576 / 8 = 72 bytes per scanline
    constexpr size_t kTotalBitsBytes = kRowBytes * kH; // 51,840 bytes

    std::vector<uint8_t> rawBits;
    const size_t rleOff = hdrOff + 512u;
    if (!StreamCodecs::DecompressPackBits(data + rleOff, dataLimit - rleOff, rawBits, kTotalBitsBytes)) {
        return false;
    }

    std::vector<uint8_t> bgra(static_cast<size_t>(kW) * kH * 4u, 0u);
    for (uint32_t y = 0u; y < kH; ++y) {
        const uint8_t* row = rawBits.data() + static_cast<size_t>(y) * kRowBytes;
        for (uint32_t x = 0u; x < kW; ++x) {
            const bool ink = ((row[x >> 3] >> (7u - (x & 7u))) & 1u) != 0u;
            const uint8_t v = ink ? 0u : 255u; // Classic MacPaint: 0 = white paper, 1 = black ink
            WritePremulBGRA(&bgra[(static_cast<size_t>(y) * kW + x) * 4u], v, v, v, 255u);
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, kW, kH, std::move(bgra),
        L"Apple MacPaint Document (.pntg)",
        maxDimension);
}

} // namespace Formats
