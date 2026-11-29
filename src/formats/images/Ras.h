#pragma once
// Ras.h — Sun Rasterfile (.ras / .sun, magic 0x59A66A95) Decoder

namespace Formats {

inline bool DecodeSunRaster(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 32 || ByteIO::RdU32BE(data) != 0x59A66A95u) return false;

    const uint32_t w       = ByteIO::RdU32BE(data + 4);
    const uint32_t h       = ByteIO::RdU32BE(data + 8);
    const uint32_t depth   = ByteIO::RdU32BE(data + 12);
    const uint32_t rasType = ByteIO::RdU32BE(data + 20); // 0=Old, 1=Standard, 2=ByteEncoded RLE, 3=RGB, 4=TIFF, 5=IFF
    const uint32_t mapType = ByteIO::RdU32BE(data + 24); // 0=None, 1=EqualRGB planar, 2=Raw RGB
    const uint32_t mapLen  = ByteIO::RdU32BE(data + 28);

    if (w == 0 || h == 0 || w > kMaxRasterDimension || h > kMaxRasterDimension) return false;
    if (depth != 1 && depth != 4 && depth != 8 && depth != 24 && depth != 32) return false;
    if (rasType > 5u || mapType > 2u) return false;
    if (mapLen > size - 32u) return false; // 32-bit overflow-safe
    if (mapType == 0u && mapLen != 0u) return false;

    const uint8_t* cmap = data + 32;
    const size_t pixelOff = 32u + static_cast<size_t>(mapLen);
    if (pixelOff >= size) return false;

    const uint64_t rowBytes64 = ((static_cast<uint64_t>(w) * depth + 15ULL) / 16ULL) * 2ULL; // 16-bit padded scanlines
    const uint64_t rawSize64  = rowBytes64 * h;
    if (rawSize64 == 0 || rawSize64 > 256ULL * 1024ULL * 1024ULL) return false;
    const size_t rowBytes = static_cast<size_t>(rowBytes64);
    const size_t rawSize  = static_cast<size_t>(rawSize64);

    std::vector<uint8_t> rawBuf;
    const uint8_t* srcRows = nullptr;
    if (rasType == 2u) { // RT_BYTE_ENCODED RLE (0x80 escape)
        rawBuf.assign(rawSize, 0);
        size_t dstIdx = 0;
        const uint8_t* p = data + pixelOff;
        const uint8_t* pEnd = data + size;
        while (p < pEnd && dstIdx < rawSize) {
            const uint8_t b = *p++;
            if (b == 0x80u) {
                if (p >= pEnd) return false;
                const uint8_t count = *p++;
                if (count == 0u) {
                    rawBuf[dstIdx++] = 0x80u;
                } else {
                    if (p >= pEnd) return false;
                    const uint8_t val = *p++;
                    uint32_t run = static_cast<uint32_t>(count) + 1u;
                    while (run-- && dstIdx < rawSize) rawBuf[dstIdx++] = val;
                }
            } else {
                rawBuf[dstIdx++] = b;
            }
        }
        if (dstIdx < rawSize) return false; // Reject truncated RLE payload
        srcRows = rawBuf.data();
    } else {
        if (rawSize > size - pixelOff) return false;
        srcRows = data + pixelOff;
    }

    const bool isRgbOrder = (rasType == 3u);
    const uint32_t cmapColors = ((mapType == 1u || mapType == 2u) && mapLen >= 3u) ? (mapLen / 3u) : 0u;

    // Detect if 32-bit Sun Raster carries an active alpha byte at px[0] (non-zero anywhere) vs XBGR/XRGB pad
    bool hasRealAlpha32 = false;
    if (depth == 32u) {
        for (uint32_t y = 0; y < h && !hasRealAlpha32; ++y) {
            const uint8_t* row = srcRows + static_cast<size_t>(y) * rowBytes;
            for (uint32_t x = 0; x < w; ++x) {
                if (row[x * 4u] != 0u) { hasRealAlpha32 = true; break; }
            }
        }
    }

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = (depth >= 24u) ? (depth / 8u) : ((cmapColors > 0u) ? 3u : 1u);
    outInfo.bitsPerChannel = (depth < 8u) ? depth : 8u;
    outInfo.formatName = L"Sun Rasterfile (.ras)";
    outInfo.bgraPixels.resize(static_cast<size_t>(w) * h * 4u);

    auto lookupCmap = [&](uint8_t idx, uint8_t& r, uint8_t& g, uint8_t& b) {
        if (cmapColors > 0u && idx < cmapColors) {
            if (mapType == 1u) {
                r = cmap[idx];
                g = cmap[cmapColors + idx];
                b = cmap[cmapColors * 2u + idx];
            } else {
                r = cmap[idx * 3u + 0u];
                g = cmap[idx * 3u + 1u];
                b = cmap[idx * 3u + 2u];
            }
        } else if (depth == 4u) {
            r = g = b = static_cast<uint8_t>(idx * 17u);
        } else {
            r = g = b = idx;
        }
    };

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = srcRows + static_cast<size_t>(y) * rowBytes;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255u;
            if (depth == 1u) {
                const uint8_t bit = static_cast<uint8_t>((row[x >> 3] >> (7u - (x & 7u))) & 1u);
                if (cmapColors >= 2u) {
                    lookupCmap(bit, r, g, b);
                } else {
                    r = g = b = bit ? 0u : 255u;
                }
            } else if (depth == 4u) {
                const uint8_t nib = ((x & 1u) == 0u) ? static_cast<uint8_t>(row[x >> 1] >> 4)
                                                     : static_cast<uint8_t>(row[x >> 1] & 0x0Fu);
                lookupCmap(nib, r, g, b);
            } else if (depth == 8u) {
                lookupCmap(row[x], r, g, b);
            } else if (depth == 24u) {
                const uint8_t* px = row + static_cast<size_t>(x) * 3u;
                b = isRgbOrder ? px[2] : px[0];
                g = px[1];
                r = isRgbOrder ? px[0] : px[2];
            } else {
                const uint8_t* px = row + static_cast<size_t>(x) * 4u;
                a = hasRealAlpha32 ? px[0] : 255u;
                b = isRgbOrder ? px[3] : px[1];
                g = px[2];
                r = isRgbOrder ? px[1] : px[3];
            }
            WritePremulBGRA(&outInfo.bgraPixels[(static_cast<size_t>(y) * w + x) * 4u], r, g, b, a);
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
