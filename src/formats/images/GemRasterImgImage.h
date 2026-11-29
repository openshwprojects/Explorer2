#pragma once
// GemRasterImgImage.h — Digital Research GEM VDI Bit-Image (.gem) Decoder

namespace Formats {

inline bool DecodeGemRasterImgImage(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    if (!data || size < 17u) return false;

    const uint16_t version  = ByteIO::RdU16BE(data + 0u);
    const uint16_t hdrWords = ByteIO::RdU16BE(data + 2u);
    const uint16_t planes   = ByteIO::RdU16BE(data + 4u);
    const uint16_t patLen   = ByteIO::RdU16BE(data + 6u);
    const uint16_t width    = ByteIO::RdU16BE(data + 12u);
    const uint16_t height   = ByteIO::RdU16BE(data + 14u);

    if (version != 1u || hdrWords < 8u || hdrWords > 1024u) return false;
    if (!(planes == 1u || planes == 2u || planes == 3u || planes == 4u || planes == 8u || planes == 24u)) return false;
    if (patLen == 0u || patLen > 16u) return false;
    if (width == 0u || height == 0u || width > kMaxRasterDimension || height > kMaxRasterDimension) return false;
    if (static_cast<uint64_t>(width) * height > 64ULL * 1024ULL * 1024ULL) return false;

    const size_t hdrBytes = static_cast<size_t>(hdrWords) * 2u;
    if (hdrBytes >= size) return false;

    // Default GEM VDI palette (up to 256 entries); overridden if XIMG header is present
    uint8_t pal[256][3]{};
    static constexpr uint8_t kGem16[16][3] = {
        { 255, 255, 255 }, {   0,   0,   0 }, { 255,   0,   0 }, {   0, 255,   0 },
        {   0,   0, 255 }, {   0, 255, 255 }, { 255, 255,   0 }, { 255,   0, 255 },
        { 192, 192, 192 }, { 128, 128, 128 }, { 128,   0,   0 }, {   0, 128,   0 },
        {   0,   0, 128 }, {   0, 128, 128 }, { 128, 128,   0 }, { 128,   0, 128 },
    };
    for (size_t i = 0; i < 256u; ++i) {
        if (i < 16u) {
            pal[i][0] = kGem16[i][0]; pal[i][1] = kGem16[i][1]; pal[i][2] = kGem16[i][2];
        } else {
            const uint8_t g = static_cast<uint8_t>(i);
            pal[i][0] = g; pal[i][1] = g; pal[i][2] = g;
        }
    }

    bool hasXimg = false;
    if (hdrBytes >= 22u && std::memcmp(data + 16u, "XIMG", 4) == 0) {
        hasXimg = true;
        const uint16_t colModel = ByteIO::RdU16BE(data + 20u);
        if (colModel == 0u && planes <= 8u) { // RGB 0..1000 words per palette entry
            const size_t nCols = size_t(1) << planes;
            if (22u + nCols * 6u <= hdrBytes) {
                for (size_t i = 0; i < nCols; ++i) {
                    const uint16_t r1000 = std::min<uint16_t>(1000u, ByteIO::RdU16BE(data + 22u + i * 6u + 0u));
                    const uint16_t g1000 = std::min<uint16_t>(1000u, ByteIO::RdU16BE(data + 22u + i * 6u + 2u));
                    const uint16_t b1000 = std::min<uint16_t>(1000u, ByteIO::RdU16BE(data + 22u + i * 6u + 4u));
                    pal[i][0] = static_cast<uint8_t>((r1000 * 255u + 500u) / 1000u);
                    pal[i][1] = static_cast<uint8_t>((g1000 * 255u + 500u) / 1000u);
                    pal[i][2] = static_cast<uint8_t>((b1000 * 255u + 500u) / 1000u);
                }
            }
        }
    }

    const size_t planeRowBytes = (static_cast<size_t>(width) + 7u) / 8u;
    const size_t fullScanBytes = planeRowBytes * planes;
    std::vector<uint8_t> scanBuf(fullScanBytes, 0u);
    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);

    size_t pos = hdrBytes;
    uint32_t y = 0u;
    while (y < height) {
        if (pos >= size) return false;
        uint32_t vrep = 1u;
        if (size - pos >= 4u && data[pos] == 0x00u && data[pos + 1u] == 0x00u && data[pos + 2u] == 0xFFu) {
            vrep = std::max<uint32_t>(1u, data[pos + 3u]);
            pos += 4u;
        }

        size_t outOff = 0u;
        while (outOff < fullScanBytes) {
            if (pos >= size) return false;
            const uint8_t code = data[pos++];
            if (code == 0x00u) {
                // Pattern run: 0x00 <count> <patLen bytes>
                if (pos >= size) return false;
                const size_t cnt = data[pos++];
                if (cnt == 0u || size - pos < patLen) return false;
                const uint8_t* pat = data + pos;
                pos += patLen;
                for (size_t r = 0; r < cnt; ++r) {
                    for (size_t k = 0; k < patLen && outOff < fullScanBytes; ++k) {
                        scanBuf[outOff++] = pat[k];
                    }
                }
            } else if (code == 0x80u) {
                // Uncompressed bit-string: 0x80 <count> <count bytes>
                if (pos >= size) return false;
                const size_t cnt = data[pos++];
                if (cnt == 0u || size - pos < cnt) return false;
                const size_t take = std::min(cnt, fullScanBytes - outOff);
                std::memcpy(&scanBuf[outOff], data + pos, take);
                outOff += take;
                pos += cnt;
            } else {
                // Solid run: bit 7 = fill bit (1 -> 0xFF, 0 -> 0x00), bits 6..0 = byte count
                const uint8_t fill = (code & 0x80u) ? 0xFFu : 0x00u;
                const size_t cnt = code & 0x7Fu;
                if (cnt == 0u) return false;
                const size_t take = std::min(cnt, fullScanBytes - outOff);
                std::memset(&scanBuf[outOff], fill, take);
                outOff += take;
            }
        }

        const uint32_t rowsToEmit = std::min<uint32_t>(vrep, height - y);
        for (uint32_t x = 0u; x < width; ++x) {
            const size_t byteIdx = x >> 3;
            const uint8_t bitMask = static_cast<uint8_t>(0x80u >> (x & 7u));
            uint8_t r = 0u, g = 0u, b = 0u;
            if (planes == 1u && !hasXimg) {
                const bool setBit = (scanBuf[byteIdx] & bitMask) != 0u;
                r = g = b = setBit ? 0u : 255u; // GEM 1-bit: 0 = white paper, 1 = black ink
            } else if (planes == 24u) {
                uint32_t rv = 0u, gv = 0u, bv = 0u;
                for (uint32_t p = 0u; p < 8u; ++p) {
                    if (scanBuf[(p +  0u) * planeRowBytes + byteIdx] & bitMask) rv |= (1u << p);
                    if (scanBuf[(p +  8u) * planeRowBytes + byteIdx] & bitMask) gv |= (1u << p);
                    if (scanBuf[(p + 16u) * planeRowBytes + byteIdx] & bitMask) bv |= (1u << p);
                }
                r = static_cast<uint8_t>(rv); g = static_cast<uint8_t>(gv); b = static_cast<uint8_t>(bv);
            } else {
                uint32_t ci = 0u;
                for (uint32_t p = 0u; p < planes; ++p) {
                    if (scanBuf[p * planeRowBytes + byteIdx] & bitMask) ci |= (1u << p);
                }
                r = pal[ci & 0xFFu][0]; g = pal[ci & 0xFFu][1]; b = pal[ci & 0xFFu][2];
            }
            WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], r, g, b, 255u);
        }
        for (uint32_t rep = 1u; rep < rowsToEmit; ++rep) {
            std::memcpy(&bgra[static_cast<size_t>(y + rep) * width * 4u],
                        &bgra[static_cast<size_t>(y) * width * 4u],
                        static_cast<size_t>(width) * 4u);
        }
        y += rowsToEmit;
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        hasXimg ? L"GEM XIMG Color Raster (.gem)" : L"GEM VDI Bit-Image (.gem)",
        maxDimension);
}

} // namespace Formats
