#pragma once
// SymbianEpocMbmImage.h — Psion / Symbian OS EPOC32 Multi-Bitmap (.mbm) Decoder

namespace Formats {

inline bool DecodeSymbianEpocMbmImage(
    const uint8_t* data,
    size_t size,
    uint32_t maxDimension,
    ExtendedImageInfo& outInfo)
{
    // 20-byte DirectFileStore header: UID1=0x10000037, UID2=0x10000042, UID3, Checksum, TrailerOffset
    if (!data || size < 68u) return false;
    const uint32_t uid1 = ByteIO::RdU32LE(data + 0u);
    const uint32_t uid2 = ByteIO::RdU32LE(data + 4u);
    if (uid1 != 0x10000037u || uid2 != 0x10000042u) return false;

    const uint32_t trailerOff = ByteIO::RdU32LE(data + 16u);
    if (trailerOff < 60u || trailerOff > size - 8u) return false;

    const int32_t bmpCount = ByteIO::RdI32LE(data + trailerOff);
    if (bmpCount <= 0 || bmpCount > 4096 || static_cast<uint64_t>(bmpCount) * 4ULL > size - trailerOff - 4u) {
        return false;
    }

    const uint32_t bmpOff = ByteIO::RdU32LE(data + trailerOff + 4u);
    if (bmpOff < 20u || bmpOff > size - 40u) return false;

    // SEpocBitmapHeader (40 bytes)
    const uint8_t* bh        = data + bmpOff;
    const uint32_t bmpTotal  = ByteIO::RdU32LE(bh + 0u);
    const uint32_t hdrSz     = ByteIO::RdU32LE(bh + 4u);
    const int32_t  wSigned   = ByteIO::RdI32LE(bh + 8u);
    const int32_t  hSigned   = ByteIO::RdI32LE(bh + 12u);
    const uint32_t bpp       = ByteIO::RdU32LE(bh + 24u);
    const uint32_t isColor   = ByteIO::RdU32LE(bh + 28u);
    const uint32_t compType  = ByteIO::RdU32LE(bh + 36u);

    if (hdrSz < 40u || bmpTotal < hdrSz || bmpTotal > size - bmpOff) return false;
    if (wSigned <= 0 || hSigned <= 0 || wSigned > static_cast<int32_t>(kMaxRasterDimension) ||
        hSigned > static_cast<int32_t>(kMaxRasterDimension)) return false;
    if (!(bpp == 1u || bpp == 2u || bpp == 4u || bpp == 8u || bpp == 16u || bpp == 24u || bpp == 32u)) return false;
    if (compType > 4u) return false;

    const uint32_t width  = static_cast<uint32_t>(wSigned);
    const uint32_t height = static_cast<uint32_t>(hSigned);
    if (static_cast<uint64_t>(width) * height > 64ULL * 1024ULL * 1024ULL) return false;

    // Symbian scanlines are 32-bit (4-byte) aligned!
    const size_t strideBytes = ((static_cast<size_t>(width) * bpp + 31u) / 32u) * 4u;
    const size_t expectedRaw = strideBytes * height;
    if (expectedRaw > 128u * 1024u * 1024u) return false;

    const uint8_t* src = bh + hdrSz;
    const size_t srcLen = bmpTotal - hdrSz;
    std::vector<uint8_t> rawBuf;

    if (compType == 0u) {
        if (srcLen < expectedRaw) return false;
        rawBuf.assign(src, src + expectedRaw);
    } else if (compType == 1u) {
        // Symbian ByteRLE: int8 n >= 0 -> repeat next byte (n+1) times; n < 0 -> copy (-n) literal bytes
        rawBuf.reserve(expectedRaw);
        size_t p = 0u;
        while (p < srcLen && rawBuf.size() < expectedRaw) {
            const int8_t code = static_cast<int8_t>(src[p++]);
            if (code >= 0) {
                if (p >= srcLen) return false;
                const uint8_t val = src[p++];
                const size_t cnt = std::min<size_t>(static_cast<size_t>(code) + 1u, expectedRaw - rawBuf.size());
                rawBuf.insert(rawBuf.end(), cnt, val);
            } else {
                const size_t cnt = static_cast<size_t>(-static_cast<int>(code));
                if (cnt > srcLen - p) return false;
                const size_t take = std::min<size_t>(cnt, expectedRaw - rawBuf.size());
                rawBuf.insert(rawBuf.end(), src + p, src + p + take);
                p += cnt;
            }
        }
        if (rawBuf.size() != expectedRaw) return false;
    } else if (compType == 3u && bpp == 16u) {
        // Symbian 16-bit RLE
        rawBuf.reserve(expectedRaw);
        size_t p = 0u;
        while (p < srcLen && rawBuf.size() < expectedRaw) {
            const int8_t code = static_cast<int8_t>(src[p++]);
            if (code >= 0) {
                if (size_t(2) > srcLen - p) return false;
                const uint8_t b0 = src[p++], b1 = src[p++];
                const size_t cnt = static_cast<size_t>(code) + 1u;
                for (size_t k = 0; k < cnt && rawBuf.size() + 2u <= expectedRaw; ++k) {
                    rawBuf.push_back(b0); rawBuf.push_back(b1);
                }
            } else {
                const size_t bytesCnt = static_cast<size_t>(-static_cast<int>(code)) * 2u;
                if (bytesCnt > srcLen - p) return false;
                const size_t take = std::min<size_t>(bytesCnt, expectedRaw - rawBuf.size());
                rawBuf.insert(rawBuf.end(), src + p, src + p + take);
                p += bytesCnt;
            }
        }
        if (rawBuf.size() != expectedRaw) return false;
    } else if (compType == 4u && bpp == 24u) {
        // Symbian 24-bit RLE
        rawBuf.reserve(expectedRaw);
        size_t p = 0u;
        while (p < srcLen && rawBuf.size() < expectedRaw) {
            const int8_t code = static_cast<int8_t>(src[p++]);
            if (code >= 0) {
                if (size_t(3) > srcLen - p) return false;
                const uint8_t b0 = src[p++], b1 = src[p++], b2 = src[p++];
                const size_t cnt = static_cast<size_t>(code) + 1u;
                for (size_t k = 0; k < cnt && rawBuf.size() + 3u <= expectedRaw; ++k) {
                    rawBuf.push_back(b0); rawBuf.push_back(b1); rawBuf.push_back(b2);
                }
            } else {
                const size_t bytesCnt = static_cast<size_t>(-static_cast<int>(code)) * 3u;
                if (bytesCnt > srcLen - p) return false;
                const size_t take = std::min<size_t>(bytesCnt, expectedRaw - rawBuf.size());
                rawBuf.insert(rawBuf.end(), src + p, src + p + take);
                p += bytesCnt;
            }
        }
        if (rawBuf.size() != expectedRaw) return false;
    } else {
        return false;
    }

    std::vector<uint8_t> bgra(static_cast<size_t>(width) * height * 4u, 0u);
    for (uint32_t y = 0u; y < height; ++y) {
        const uint8_t* row = rawBuf.data() + static_cast<size_t>(y) * strideBytes;
        for (uint32_t x = 0u; x < width; ++x) {
            uint8_t r = 0u, g = 0u, b = 0u, a = 255u;
            if (bpp == 1u) {
                const uint8_t bit = (row[x >> 3] >> (x & 7u)) & 1u; // Symbian 1bpp is LSB-first!
                r = g = b = bit ? 255u : 0u;
            } else if (bpp == 2u) {
                const uint8_t v2 = (row[x >> 2] >> ((x & 3u) * 2u)) & 3u;
                r = g = b = static_cast<uint8_t>(v2 * 85u);
            } else if (bpp == 4u) {
                const uint8_t v4 = (row[x >> 1] >> ((x & 1u) * 4u)) & 0x0Fu;
                r = g = b = static_cast<uint8_t>(v4 * 17u);
            } else if (bpp == 8u) {
                const uint8_t c = row[x];
                if (isColor && c < 216u) {
                    // Symbian EColor256 standard 6x6x6 Netscape color cube
                    b = static_cast<uint8_t>((c % 6u) * 51u);
                    g = static_cast<uint8_t>(((c / 6u) % 6u) * 51u);
                    r = static_cast<uint8_t>(((c / 36u) % 6u) * 51u);
                } else {
                    r = g = b = c;
                }
            } else if (bpp == 16u) {
                const uint16_t px = ByteIO::RdU16LE(row + x * 2u);
                r = static_cast<uint8_t>(((px >> 11) & 0x1Fu) * 255u / 31u);
                g = static_cast<uint8_t>(((px >>  5) & 0x3Fu) * 255u / 63u);
                b = static_cast<uint8_t>(((px >>  0) & 0x1Fu) * 255u / 31u);
            } else if (bpp == 24u) {
                b = row[x * 3u + 0u]; g = row[x * 3u + 1u]; r = row[x * 3u + 2u];
            } else {
                b = row[x * 4u + 0u]; g = row[x * 4u + 1u]; r = row[x * 4u + 2u]; a = row[x * 4u + 3u];
            }
            WritePremulBGRA(&bgra[(static_cast<size_t>(y) * width + x) * 4u], r, g, b, a);
        }
    }

    return ConsolePx::FinalizeConsoleImageInfo(
        outInfo, width, height, std::move(bgra),
        L"Symbian EPOC32 Multi-Bitmap (.mbm, " + std::to_wstring(bmpCount) + L" bmp)",
        maxDimension);
}

} // namespace Formats
