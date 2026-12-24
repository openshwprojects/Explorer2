#pragma once
// EmbeddedRasterScan.h — Finds and decodes the largest PNG or JPEG embedded in a file
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// Scans a memory buffer for the largest valid embedded PNG (89 50 4E 47 ... IEND) or JPEG (FF D8 FF ... SOF ... FF D9)
// Every candidate is strictly validated via WIC so random FF D8 FF bytes inside compressed data never false-match.
inline bool FindAndDecodeBestEmbeddedRaster(
    const uint8_t* data, size_t size,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo,
    size_t startOffset = 0)
{
    ExtendedImageInfo bestCandidate;
    uint64_t bestArea = 0;
    size_t bestByteLen = 0;

    // 1. Scan for PNG signatures
    for (size_t i = startOffset; i + 24 < size; ++i) {
        if (data[i] == 0x89 && data[i + 1] == 'P' && data[i + 2] == 'N' && data[i + 3] == 'G' &&
            data[i + 4] == 0x0D && data[i + 5] == 0x0A && data[i + 6] == 0x1A && data[i + 7] == 0x0A)
        {
            size_t p = i + 8;
            bool validChunks = false;
            while (p + 12 <= size) {
                uint32_t cLen = DetailLayeredAndHdrImg::RdU32BE(data + p);
                if (cLen > size - p - 12) break;
                bool isIend = (std::memcmp(data + p + 4, "IEND", 4) == 0);
                p += 12 + static_cast<size_t>(cLen);
                if (isIend) { validChunks = true; break; }
            }
            if (validChunks && (p - i) >= 32) {
                ExtendedImageInfo cand;
                if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + i, p - i, fmtLabel, cand) &&
                    cand.valid && cand.width > 0 && cand.height > 0 && !cand.bgraPixels.empty())
                {
                    uint64_t area = static_cast<uint64_t>(cand.width) * cand.height;
                    if (area > bestArea || (area == bestArea && (p - i) > bestByteLen)) {
                        bestArea = area;
                        bestByteLen = p - i;
                        bestCandidate = std::move(cand);
                    }
                }
            }
            if (p > i + 8) i = p - 1;
        }
    }

    // 2. Scan for JPEG streams (require valid SOF0/SOF1/SOF2 + SOS + EOI + WIC decode!)
    for (size_t i = startOffset; i + 16 < size; ++i) {
        if (data[i] == 0xFF && data[i + 1] == 0xD8 && data[i + 2] == 0xFF &&
            (data[i + 3] == 0xE0 || data[i + 3] == 0xE1 || data[i + 3] == 0xE2 || data[i + 3] == 0xDB ||
             data[i + 3] == 0xC0 || data[i + 3] == 0xC1 || data[i + 3] == 0xC2 || data[i + 3] == 0xC4 ||
             data[i + 3] == 0xEE || data[i + 3] == 0xFE))
        {
            size_t p = i + 2;
            size_t endJpg = 0;
            bool sawSof = false;
            while (p + 2 <= size) {
                if (data[p] != 0xFF) { ++p; continue; }
                while (p < size && data[p] == 0xFF) ++p;
                if (p >= size) break;
                uint8_t marker = data[p++];
                if (marker == 0xD9) { endJpg = p; break; }
                if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD8)) continue;
                if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2 || marker == 0xC9 || marker == 0xCA) {
                    sawSof = true;
                }
                if (p + 2 > size) break;
                uint16_t segLen = DetailLayeredAndHdrImg::RdU16BE(data + p);
                if (segLen < 2 || p + segLen > size) break;
                p += segLen;
                if (marker == 0xDA) {
                    if (!sawSof) break;
                    while (p + 1 < size) {
                        if (data[p] == 0xFF) {
                            uint8_t nx = data[p + 1];
                            if (nx == 0xD9) { endJpg = p + 2; break; }
                            if (nx != 0x00 && !(nx >= 0xD0 && nx <= 0xD7) && nx != 0xFF) {
                                break;
                            }
                            p += 2;
                        } else {
                            ++p;
                        }
                    }
                    if (endJpg != 0) break;
                }
            }
            if (sawSof && endJpg > i + 32) {
                size_t jpgLen = endJpg - i;
                ExtendedImageInfo cand;
                if (DetailLayeredAndHdrImg::DecodeEmbeddedWicBuffer(data + i, jpgLen, fmtLabel, cand) &&
                    cand.valid && cand.width > 0 && cand.height > 0 && !cand.bgraPixels.empty())
                {
                    uint64_t area = static_cast<uint64_t>(cand.width) * cand.height;
                    if (area > bestArea || (area == bestArea && jpgLen > bestByteLen)) {
                        bestArea = area;
                        bestByteLen = jpgLen;
                        bestCandidate = std::move(cand);
                    }
                }
                i = endJpg - 1;
            }
        }
    }

    if (bestCandidate.valid) {
        outInfo = std::move(bestCandidate);
        return true;
    }
    return false;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
