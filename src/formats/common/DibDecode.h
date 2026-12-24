#pragma once
// DibDecode.h — Windows DIB (BITMAPINFOHEADER) pixels to BGRA
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

inline bool DecodeDibBufferToInfo(
    const uint8_t* dib, size_t dibLen,
    const std::wstring& label,
    ExtendedImageInfo& outInfo)
{
    if (dibLen < 40) return false;
    uint32_t biSize = DetailLayeredAndHdrImg::RdU32LE(dib + 0);
    if (biSize != 40 && biSize != 108 && biSize != 124) return false;
    if (biSize > dibLen) return false;

    int32_t  biWidth  = RdS32(dib + 4, false);
    int32_t  biHeight = RdS32(dib + 8, false);
    uint16_t biPlanes = DetailLayeredAndHdrImg::RdU16LE(dib + 12);
    uint16_t biBits   = DetailLayeredAndHdrImg::RdU16LE(dib + 14);
    uint32_t biComp   = DetailLayeredAndHdrImg::RdU32LE(dib + 16);
    uint32_t biClr    = DetailLayeredAndHdrImg::RdU32LE(dib + 32);

    if (biWidth <= 0 || biWidth > 16384 || biHeight == 0 || std::abs(biHeight) > 16384 || biPlanes != 1) return false;
    if (biBits != 1 && biBits != 4 && biBits != 8 && biBits != 16 && biBits != 24 && biBits != 32) return false;

    uint32_t maxPal = (biBits <= 8) ? (1u << biBits) : 0u;
    uint32_t palEntries = (biBits <= 8)
        ? ((biClr > 0 && biClr <= maxPal) ? biClr : maxPal)
        : ((biComp == 3u && biSize == 40u) ? 3u : 0u);
    uint32_t bfOffBits = 14u + biSize + palEntries * 4u;
    if (bfOffBits - 14u > dibLen) return false;

    // 1. Prepend valid 14-byte 'BM' BITMAPFILEHEADER and try WIC
    std::vector<uint8_t> bmp(14u + dibLen, 0);
    bmp[0] = 'B';
    bmp[1] = 'M';
    uint32_t fileSz = static_cast<uint32_t>(bmp.size());
    std::memcpy(bmp.data() + 2, &fileSz, 4);
    std::memcpy(bmp.data() + 10, &bfOffBits, 4);
    std::memcpy(bmp.data() + 14, dib, dibLen);
    if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(bmp.data(), bmp.size(), label, outInfo) &&
        outInfo.valid && outInfo.width > 0 && outInfo.height > 0)
    {
        return true;
    }

    // 2. Direct pure-C++ DIB unpacker fallback (handles BI_RGB=0 & BI_BITFIELDS=3)
    if (biComp != 0u && biComp != 3u) return false;
    const bool topDown = (biHeight < 0);
    const uint32_t w = static_cast<uint32_t>(biWidth);
    const uint32_t h = static_cast<uint32_t>(std::abs(biHeight));
    const size_t stride = ((static_cast<size_t>(w) * biBits + 31u) / 32u) * 4u;
    const size_t pixOffset = biSize + palEntries * 4u;
    if (pixOffset + stride * h > dibLen) return false;

    const uint8_t* pal = dib + biSize;
    const uint8_t* pixBase = dib + pixOffset;

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = label;
    outInfo.bgraPixels.resize(static_cast<size_t>(w) * h * 4u);

    for (uint32_t y = 0; y < h; ++y) {
        uint32_t sy = topDown ? y : (h - 1u - y);
        const uint8_t* row = pixBase + static_cast<size_t>(sy) * stride;
        uint8_t* dstRow = &outInfo.bgraPixels[static_cast<size_t>(y) * w * 4u];
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (biBits == 1) {
                uint8_t idx = (row[x >> 3] >> (7u - (x & 7u))) & 1u;
                if (idx < palEntries) { b = pal[idx * 4 + 0]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2]; }
            } else if (biBits == 4) {
                uint8_t idx = (x & 1u) ? (row[x >> 1] & 0x0Fu) : ((row[x >> 1] >> 4) & 0x0Fu);
                if (idx < palEntries) { b = pal[idx * 4 + 0]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2]; }
            } else if (biBits == 8) {
                uint8_t idx = row[x];
                if (idx < palEntries) { b = pal[idx * 4 + 0]; g = pal[idx * 4 + 1]; r = pal[idx * 4 + 2]; }
            } else if (biBits == 16) {
                uint16_t v = DetailLayeredAndHdrImg::RdU16LE(row + x * 2u);
                if (biComp == 3u && palEntries >= 3 && DetailLayeredAndHdrImg::RdU32LE(pal + 4) == 0x07E0u) {
                    r = static_cast<uint8_t>(((v >> 11) & 0x1Fu) * 255u / 31u);
                    g = static_cast<uint8_t>(((v >> 5)  & 0x3Fu) * 255u / 63u);
                    b = static_cast<uint8_t>((v & 0x1Fu) * 255u / 31u);
                } else {
                    r = static_cast<uint8_t>(((v >> 10) & 0x1Fu) * 255u / 31u);
                    g = static_cast<uint8_t>(((v >> 5)  & 0x1Fu) * 255u / 31u);
                    b = static_cast<uint8_t>((v & 0x1Fu) * 255u / 31u);
                }
            } else if (biBits == 24) {
                b = row[x * 3u + 0];
                g = row[x * 3u + 1];
                r = row[x * 3u + 2];
            } else {
                b = row[x * 4u + 0];
                g = row[x * 4u + 1];
                r = row[x * 4u + 2];
                a = 255;
            }
            dstRow[x * 4u + 0] = b;
            dstRow[x * 4u + 1] = g;
            dstRow[x * 4u + 2] = r;
            dstRow[x * 4u + 3] = a;
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
