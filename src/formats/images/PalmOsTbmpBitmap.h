#pragma once
// PalmOsTbmpBitmap.h — PalmOS Native BitmapType v0/v1/v2/v3 (.tbmp) Decoder

namespace Formats {

inline bool DecodePalmOsTbmpBitmap(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    if (!data || size < 16u) return false;

    const uint16_t width    = ByteIO::RdU16BE(data + 0u);
    const uint16_t height   = ByteIO::RdU16BE(data + 2u);
    const uint16_t rowBytes = ByteIO::RdU16BE(data + 4u);
    const uint16_t flags    = ByteIO::RdU16BE(data + 6u);
    uint8_t pixelSize       = data[8u];
    const uint8_t version   = data[9u];

    if (version > 3u) return false;
    if (version == 0u && pixelSize == 0u) pixelSize = 1u; // PalmOS v0 monochrome bitmaps have pixelSize == 0
    if (!(pixelSize == 1u || pixelSize == 2u || pixelSize == 4u || pixelSize == 8u || pixelSize == 16u)) return false;
    if (width == 0u || height == 0u || width > 4096u || height > 4096u) return false;

    const size_t minRowBytes = (static_cast<size_t>(width) * pixelSize + 7u) / 8u;
    if (rowBytes < minRowBytes || (rowBytes & 1u) != 0u || rowBytes > 16384u) return false;

    const bool isCompressed    = (flags & 0x8000u) != 0u;
    const bool hasColorTable   = (flags & 0x4000u) != 0u;
    const bool hasTransparency = (flags & 0x2000u) != 0u;
    const bool indirectBits    = (flags & 0x1000u) != 0u;
    if (indirectBits) return false;

    size_t pos = 16u;
    uint8_t compType = data[13u];
    uint8_t transpIdx = data[12u];
    if (version == 3u) {
        if (size < 24u) return false;
        const uint8_t hdrSz = data[8u]; // Wait: in BitmapTypeV3, byte 8 is size (0x18), byte 9 is version (3)?
        // Standard PalmOS BitmapTypeV3: [w:2][h:2][rowBytes:2][flags:2][pixelSize:1][version=3:1][size=24:1][pixelFormat:1][unused:1][compType:1][density:2][transpVal:4][nextOff:4]
        (void)hdrSz;
        compType = data[13u];
        transpIdx = static_cast<uint8_t>(ByteIO::RdU32BE(data + 16u) & 0xFFu);
        pos = 24u;
    } else if (version < 2u) {
        compType = 0u; // v0/v1 compressed bitmaps always use ScanLine compression
    }

    // Default PalmOS 256-color system palette (6x6x6 color cube + grayscale ramp)
    uint8_t pal[256][3]{};
    if (pixelSize <= 4u) {
        const uint32_t maxIdx = (1u << pixelSize) - 1u;
        for (uint32_t i = 0u; i <= maxIdx; ++i) {
            const uint8_t v = static_cast<uint8_t>(255u - (i * 255u / maxIdx)); // 0 = white, max = black on Palm LCD
            pal[i][0] = v; pal[i][1] = v; pal[i][2] = v;
        }
    } else {
        for (uint32_t i = 0u; i < 256u; ++i) {
            if (i < 216u) {
                pal[i][0] = static_cast<uint8_t>((5u - (i / 36u) % 6u) * 51u);
                pal[i][1] = static_cast<uint8_t>((5u - (i / 6u)  % 6u) * 51u);
                pal[i][2] = static_cast<uint8_t>((5u - (i % 6u)) * 51u);
            } else {
                const uint8_t g = static_cast<uint8_t>(255u - ((i - 216u) * 255u / 39u));
                pal[i][0] = g; pal[i][1] = g; pal[i][2] = g;
            }
        }
        pal[255][0] = 0u; pal[255][1] = 0u; pal[255][2] = 0u;
    }

    if (hasColorTable) {
        if (size - pos < 2u) return false;
        const uint16_t numEntries = ByteIO::RdU16BE(data + pos) & 0x0FFFu;
        pos += 2u;
        if (numEntries > 256u || static_cast<size_t>(numEntries) * 4u > size - pos) return false;
        for (uint16_t i = 0u; i < numEntries; ++i) {
            const uint8_t idx = (data[pos + 0u] < 256u) ? data[pos + 0u] : static_cast<uint8_t>(i);
            pal[idx][0] = data[pos + 1u];
            pal[idx][1] = data[pos + 2u];
            pal[idx][2] = data[pos + 3u];
            pos += 4u;
        }
    }

    // DirectColorInfo (8 bytes) when flags & 0x0400 on <= v2 16bpp with no explicit color table
    if (version <= 2u && (flags & 0x0400u) != 0u && pixelSize == 16u && pos + 8u <= size) {
        // Only present if remaining size matches 8 + raw/comp data; check compressed header prefix
        if (!isCompressed && size - pos == 8u + static_cast<size_t>(rowBytes) * height) {
            pos += 8u;
        }
    }

    const size_t totalRaw = static_cast<size_t>(rowBytes) * height;
    std::vector<uint8_t> raw(totalRaw, 0u);

    if (!isCompressed) {
        if (size - pos < totalRaw) return false;
        std::memcpy(raw.data(), data + pos, totalRaw);
    } else {
        // Compressed data starts with 2-byte (v0..v2) or 4-byte (v3) compressed size field
        const size_t lenHdr = (version == 3u) ? 4u : 2u;
        if (size - pos < lenHdr) return false;
        pos += lenHdr;
        if (compType == 1u) {
            // BitmapCompressionTypeRLE: pairs of [count:u8, value:u8]
            size_t outOff = 0u;
            while (outOff < totalRaw) {
                if (size - pos < 2u) return false;
                const uint8_t cnt = data[pos++];
                const uint8_t val = data[pos++];
                if (cnt == 0u) return false;
                const size_t take = std::min<size_t>(cnt, totalRaw - outOff);
                std::memset(&raw[outOff], val, take);
                outOff += take;
            }
        } else if (compType == 2u) {
            // BitmapCompressionTypePackBits (8-bit or 16-bit; 8-bit standard for <=8bpp)
            if (!StreamCodecs::DecompressPackBits(data + pos, size - pos, raw, totalRaw)) return false;
        } else if (compType == 0u) {
            // BitmapCompressionTypeScanLine: every 8 bytes preceded by 1 flag byte (bit=1 -> new byte from stream, bit=0 -> copy from previous scanline)
            for (uint16_t y = 0u; y < height; ++y) {
                uint8_t* dstRow = raw.data() + static_cast<size_t>(y) * rowBytes;
                const uint8_t* prevRow = (y > 0u) ? (dstRow - rowBytes) : nullptr;
                for (uint16_t xByte = 0u; xByte < rowBytes; xByte += 8u) {
                    if (pos >= size) return false;
                    const uint8_t diffMask = data[pos++];
                    const uint16_t chunk = std::min<uint16_t>(8u, static_cast<uint16_t>(rowBytes - xByte));
                    for (uint16_t b = 0u; b < chunk; ++b) {
                        if ((diffMask & (0x80u >> b)) != 0u) {
                            if (pos >= size) return false;
                            dstRow[xByte + b] = data[pos++];
                        } else {
                            dstRow[xByte + b] = prevRow ? prevRow[xByte + b] : 0u;
                        }
                    }
                }
            }
        } else {
            return false;
        }
    }

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);
    for (uint16_t y = 0u; y < height; ++y) {
        const uint8_t* row = raw.data() + static_cast<size_t>(y) * rowBytes;
        for (uint16_t x = 0u; x < width; ++x) {
            uint8_t r = 0u, g = 0u, b = 0u, a = 255u;
            if (pixelSize == 16u) {
                const uint16_t px = ByteIO::RdU16BE(row + x * 2u);
                r = static_cast<uint8_t>(((px >> 11) & 0x1Fu) * 255u / 31u);
                g = static_cast<uint8_t>(((px >>  5) & 0x3Fu) * 255u / 63u);
                b = static_cast<uint8_t>(((px >>  0) & 0x1Fu) * 255u / 31u);
            } else {
                uint8_t ci = 0u;
                if (pixelSize == 1u)      ci = (row[x >> 3] >> (7u - (x & 7u))) & 1u;
                else if (pixelSize == 2u) ci = (row[x >> 2] >> (6u - (x & 3u) * 2u)) & 3u;
                else if (pixelSize == 4u) ci = (row[x >> 1] >> (4u - (x & 1u) * 4u)) & 0x0Fu;
                else                      ci = row[x];
                if (hasTransparency && ci == transpIdx) {
                    a = 0u;
                } else {
                    r = pal[ci][0]; g = pal[ci][1]; b = pal[ci][2];
                }
            }
            WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], r, g, b, a);
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        L"PalmOS Native Bitmap (.tbmp v" + std::to_wstring(version) + L")",
        maxDimension);
}

} // namespace Formats
