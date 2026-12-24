#pragma once
// DpxCineonCommon.h — Image elements of DPX and Cineon files unpacked and shown
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailDpxCin {

    struct DpxElemSpec {
        uint32_t dataSign = 0;
        uint8_t descriptor = 50; // 50 = RGB
        uint8_t transfer = 2;    // 1 = Printing Density (Cineon Log), 2 = Linear
        uint8_t bitSize = 10;
        uint16_t packing = 1;    // 0 = Packed, 1 = Method A, 2 = Method B
        uint16_t encoding = 0;   // 0 = None, 1 = RLE
        uint32_t elemOff = 0;
    };

inline bool RenderDpxOrCineonElements(
    const uint8_t* data, size_t size,
    bool isLittle, bool isCin,
    uint32_t w, uint32_t h, uint16_t orientation,
    const std::vector<DpxElemSpec>& elems,
    ExtendedImageInfo& outInfo)
{
    auto rd16 = [&](size_t off) -> uint16_t {
        if (off + 2 > size) return 0;
        return isLittle ? DetailLayeredAndHdrImg::RdU16LE(data + off) : DetailLayeredAndHdrImg::RdU16BE(data + off);
    };
    auto rd32 = [&](size_t off) -> uint32_t {
        if (off + 4 > size) return 0;
        return isLittle ? DetailLayeredAndHdrImg::RdU32LE(data + off) : DetailLayeredAndHdrImg::RdU32BE(data + off);
    };
    auto rd64 = [&](size_t off) -> uint64_t {
        if (off + 8 > size) return 0;
        if (isLittle) {
            return static_cast<uint64_t>(DetailLayeredAndHdrImg::RdU32LE(data + off)) |
                   (static_cast<uint64_t>(DetailLayeredAndHdrImg::RdU32LE(data + off + 4)) << 32);
        }
        return (static_cast<uint64_t>(DetailLayeredAndHdrImg::RdU32BE(data + off)) << 32) |
               static_cast<uint64_t>(DetailLayeredAndHdrImg::RdU32BE(data + off + 4));
    };

    // Build Kodak Cineon 10-bit Printing-Density Log -> sRGB 8-bit LUT (black=95, white=685, gamma=0.6)
    uint8_t cineonLut[1024];
    {
        const double step = 0.002 / 0.6;
        const double gain = 1.0 / (1.0 - std::pow(10.0, (95.0 - 685.0) * step));
        const double offset = gain - 1.0;
        for (int code = 0; code < 1024; ++code) {
            double lin = std::pow(10.0, (static_cast<double>(code) - 685.0) * step) * gain - offset;
            lin = std::clamp(lin, 0.0, 1.0);
            double srgb = std::pow(lin, 1.0 / 2.2) * 255.0;
            cineonLut[code] = static_cast<uint8_t>(std::clamp(srgb + 0.5, 0.0, 255.0));
        }
    }

    auto ycbcr709ToRgb = [](int y8, int cb8, int cr8, uint8_t& r, uint8_t& g, uint8_t& b) {
        double y  = (static_cast<double>(y8) - 16.0) * (255.0 / 219.0);
        double cb = static_cast<double>(cb8) - 128.0;
        double cr = static_cast<double>(cr8) - 128.0;
        r = static_cast<uint8_t>(std::clamp(y + 1.5748 * cr + 0.5, 0.0, 255.0));
        g = static_cast<uint8_t>(std::clamp(y - 0.1873 * cb - 0.4681 * cr + 0.5, 0.0, 255.0));
        b = static_cast<uint8_t>(std::clamp(y + 1.8556 * cb + 0.5, 0.0, 255.0));
    };

    const size_t numPixels = static_cast<size_t>(w) * h;
    if (numPixels == 0 || numPixels > 64ull * 1024ull * 1024ull) return false;

    auto descComponents = [](uint8_t desc) -> uint32_t {
        switch (desc) {
            case 1: case 2: case 3: case 4: case 6: return 1;
            case 100: return 2; // CbYCrY 4:2:2
            case 0: case 50: case 102: return 3;
            case 51: case 52: case 103: return 4;
            default: return 0;
        }
    };

    // Decode a single DPX/Cineon element into `elemSamples` (numPixels * comps normalized 0..1023 integers, plus float/u8 fast paths)
    auto decodeElement = [&](const DpxElemSpec& el, uint32_t comps, std::vector<uint16_t>& out10) -> bool {
        const size_t totalSamples = numPixels * comps;
        out10.assign(totalSamples, 0);
        const size_t baseOff = el.elemOff;
        if (baseOff >= size) return false;
        const size_t avail = size - baseOff;

        // Handle SMPTE 268M §5.4 RLE (encoding == 1) by expanding datums first
        if (el.encoding == 1) {
            if (el.bitSize == 10 && comps == 3 && (el.packing == 1 || el.packing == 2)) {
                size_t p = baseOff;
                size_t px = 0;
                while (px < numPixels) {
                    if (p + 4 > size) return false;
                    uint32_t ctrl = rd32(p); p += 4;
                    uint32_t flag = ctrl & 1u;
                    size_t count  = ctrl >> 1u;
                    if (count == 0 || px + count > numPixels) return false;
                    if (flag == 1u) {
                        if (p + count * 4 > size) return false;
                        for (size_t k = 0; k < count; ++k, ++px, p += 4) {
                            uint32_t w32 = rd32(p);
                            if (el.packing == 1) {
                                out10[px * 3 + 0] = static_cast<uint16_t>((w32 >> 22) & 0x3FFu);
                                out10[px * 3 + 1] = static_cast<uint16_t>((w32 >> 12) & 0x3FFu);
                                out10[px * 3 + 2] = static_cast<uint16_t>((w32 >> 2)  & 0x3FFu);
                            } else {
                                out10[px * 3 + 0] = static_cast<uint16_t>((w32 >> 20) & 0x3FFu);
                                out10[px * 3 + 1] = static_cast<uint16_t>((w32 >> 10) & 0x3FFu);
                                out10[px * 3 + 2] = static_cast<uint16_t>(w32 & 0x3FFu);
                            }
                        }
                    } else {
                        if (p + 4 > size) return false;
                        uint32_t w32 = rd32(p); p += 4;
                        uint16_t c0 = static_cast<uint16_t>((el.packing == 1) ? ((w32 >> 22) & 0x3FFu) : ((w32 >> 20) & 0x3FFu));
                        uint16_t c1 = static_cast<uint16_t>((el.packing == 1) ? ((w32 >> 12) & 0x3FFu) : ((w32 >> 10) & 0x3FFu));
                        uint16_t c2 = static_cast<uint16_t>((el.packing == 1) ? ((w32 >> 2)  & 0x3FFu) : (w32 & 0x3FFu));
                        for (size_t k = 0; k < count; ++k, ++px) {
                            out10[px * 3 + 0] = c0;
                            out10[px * 3 + 1] = c1;
                            out10[px * 3 + 2] = c2;
                        }
                    }
                }
                return true;
            }
            if (el.bitSize == 8) {
                size_t p = baseOff;
                size_t si = 0;
                while (si < totalSamples) {
                    if (p >= size) return false;
                    uint8_t ctrl = data[p++];
                    uint8_t flag = ctrl & 1u;
                    size_t count = static_cast<size_t>(ctrl >> 1u) * comps;
                    if (count == 0 || si + count > totalSamples) return false;
                    if (flag == 1u) {
                        if (p + count > size) return false;
                        for (size_t k = 0; k < count; ++k) {
                            out10[si++] = static_cast<uint16_t>((static_cast<uint32_t>(data[p++]) * 1023u + 127u) / 255u);
                        }
                    } else {
                        if (p + comps > size) return false;
                        uint16_t vals[4] = {};
                        for (uint32_t c = 0; c < comps; ++c) {
                            vals[c] = static_cast<uint16_t>((static_cast<uint32_t>(data[p++]) * 1023u + 127u) / 255u);
                        }
                        size_t pxCnt = count / comps;
                        for (size_t k = 0; k < pxCnt; ++k) {
                            for (uint32_t c = 0; c < comps; ++c) out10[si++] = vals[c];
                        }
                    }
                }
                return true;
            }
            if (el.bitSize == 12 || el.bitSize == 16) {
                size_t p = baseOff;
                size_t si = 0;
                while (si < totalSamples) {
                    if (p + 2 > size) return false;
                    uint16_t ctrl = rd16(p); p += 2;
                    uint16_t flag = ctrl & 1u;
                    size_t count  = static_cast<size_t>(ctrl >> 1u);
                    if (count == 0 || si + count > totalSamples) return false;
                    auto conv16 = [&](uint16_t raw) -> uint16_t {
                        if (el.bitSize == 12) {
                            uint16_t v12 = (el.packing == 2) ? (raw & 0xFFFu) : ((raw >> 4) & 0xFFFu);
                            return static_cast<uint16_t>((static_cast<uint32_t>(v12) * 1023u + 2047u) / 4095u);
                        }
                        uint32_t u = (el.dataSign == 1)
                            ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw)) + 32768)
                            : static_cast<uint32_t>(raw);
                        return static_cast<uint16_t>((u * 1023u + 32767u) / 65535u);
                    };
                    if (flag == 1u) {
                        if (p + count * 2 > size) return false;
                        for (size_t k = 0; k < count; ++k, p += 2) out10[si++] = conv16(rd16(p));
                    } else {
                        if (p + 2 > size) return false;
                        uint16_t v = conv16(rd16(p)); p += 2;
                        for (size_t k = 0; k < count; ++k) out10[si++] = v;
                    }
                }
                return true;
            }
            return false;
        }

        // Uncompressed (encoding == 0)
        if (el.bitSize == 8) {
            size_t rawRow = static_cast<size_t>(w) * comps;
            size_t padRow = (rawRow + 3u) & ~size_t(3u);
            size_t stride = (avail >= padRow * h) ? padRow : rawRow;
            if (avail < stride * h) return false;
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* sp = data + baseOff + static_cast<size_t>(y) * stride;
                size_t dstIdx = static_cast<size_t>(y) * w * comps;
                for (size_t k = 0; k < rawRow; ++k) {
                    // Store exact u8 in bits 0..7 with marker or scale cleanly to 0..1023
                    out10[dstIdx + k] = static_cast<uint16_t>((static_cast<uint32_t>(sp[k]) * 1023u + 127u) / 255u);
                }
            }
            return true;
        }

        if (el.bitSize == 10) {
            if (el.packing == 1 || el.packing == 2) {
                if (comps == 3) {
                    if (avail < numPixels * 4u) return false;
                    for (size_t i = 0; i < numPixels; ++i) {
                        uint32_t w32 = rd32(baseOff + i * 4u);
                        if (el.packing == 1) {
                            out10[i * 3 + 0] = static_cast<uint16_t>((w32 >> 22) & 0x3FFu);
                            out10[i * 3 + 1] = static_cast<uint16_t>((w32 >> 12) & 0x3FFu);
                            out10[i * 3 + 2] = static_cast<uint16_t>((w32 >> 2)  & 0x3FFu);
                        } else {
                            out10[i * 3 + 0] = static_cast<uint16_t>((w32 >> 20) & 0x3FFu);
                            out10[i * 3 + 1] = static_cast<uint16_t>((w32 >> 10) & 0x3FFu);
                            out10[i * 3 + 2] = static_cast<uint16_t>(w32 & 0x3FFu);
                        }
                    }
                    return true;
                }
                // 3 datums per 32-bit word per scanline
                size_t rowSamples = static_cast<size_t>(w) * comps;
                size_t wordsPerRow = (rowSamples + 2u) / 3u;
                if (avail < wordsPerRow * 4u * h) return false;
                for (uint32_t y = 0; y < h; ++y) {
                    size_t rowOff = baseOff + static_cast<size_t>(y) * wordsPerRow * 4u;
                    size_t dstBase = static_cast<size_t>(y) * rowSamples;
                    for (size_t s = 0; s < rowSamples; ++s) {
                        uint32_t w32 = rd32(rowOff + (s / 3u) * 4u);
                        size_t slot = s % 3u;
                        uint32_t shift = (el.packing == 1) ? (22u - static_cast<uint32_t>(slot) * 10u)
                                                           : (20u - static_cast<uint32_t>(slot) * 10u);
                        out10[dstBase + s] = static_cast<uint16_t>((w32 >> shift) & 0x3FFu);
                    }
                }
                return true;
            }
            // packing == 0: tightly bit-packed 10-bit stream across 32-bit words per scanline
            size_t rowSamples = static_cast<size_t>(w) * comps;
            size_t wordsPerRow = (rowSamples * 10u + 31u) / 32u;
            if (avail < wordsPerRow * 4u * h) return false;
            for (uint32_t y = 0; y < h; ++y) {
                size_t rowOff = baseOff + static_cast<size_t>(y) * wordsPerRow * 4u;
                size_t dstBase = static_cast<size_t>(y) * rowSamples;
                for (size_t s = 0; s < rowSamples; ++s) {
                    size_t bitPos = s * 10u;
                    size_t wIdx = bitPos / 32u;
                    uint32_t bOff = static_cast<uint32_t>(bitPos % 32u);
                    uint32_t w0 = rd32(rowOff + wIdx * 4u);
                    uint32_t val = 0;
                    if (bOff <= 22u) {
                        val = (w0 >> bOff) & 0x3FFu;
                    } else {
                        uint32_t w1 = rd32(rowOff + (wIdx + 1u) * 4u);
                        uint32_t loBits = 32u - bOff;
                        val = ((w0 >> bOff) | (w1 << loBits)) & 0x3FFu;
                    }
                    out10[dstBase + s] = static_cast<uint16_t>(val);
                }
            }
            return true;
        }

        if (el.bitSize == 12) {
            size_t rowSamples = static_cast<size_t>(w) * comps;
            if (el.packing == 0) {
                size_t rawRow = (rowSamples * 12u + 7u) / 8u;
                size_t padRow = (rawRow + 3u) & ~size_t(3u);
                size_t stride = (avail >= padRow * h) ? padRow : rawRow;
                if (avail < stride * h) return false;
                for (uint32_t y = 0; y < h; ++y) {
                    const uint8_t* rp = data + baseOff + static_cast<size_t>(y) * stride;
                    size_t dstBase = static_cast<size_t>(y) * rowSamples;
                    for (size_t s = 0; s + 1 < rowSamples; s += 2) {
                        size_t bo = (s / 2u) * 3u;
                        uint16_t v0 = static_cast<uint16_t>((static_cast<uint16_t>(rp[bo]) << 4) | (rp[bo + 1] >> 4));
                        uint16_t v1 = static_cast<uint16_t>(((rp[bo + 1] & 0x0Fu) << 8) | rp[bo + 2]);
                        out10[dstBase + s]     = static_cast<uint16_t>((static_cast<uint32_t>(v0) * 1023u + 2047u) / 4095u);
                        out10[dstBase + s + 1] = static_cast<uint16_t>((static_cast<uint32_t>(v1) * 1023u + 2047u) / 4095u);
                    }
                    if (rowSamples & 1u) {
                        size_t bo = (rowSamples / 2u) * 3u;
                        uint16_t v0 = static_cast<uint16_t>((static_cast<uint16_t>(rp[bo]) << 4) | (rp[bo + 1] >> 4));
                        out10[dstBase + rowSamples - 1] = static_cast<uint16_t>((static_cast<uint32_t>(v0) * 1023u + 2047u) / 4095u);
                    }
                }
                return true;
            }
            size_t rawRow = rowSamples * 2u;
            size_t padRow = (rawRow + 3u) & ~size_t(3u);
            size_t stride = (avail >= padRow * h) ? padRow : rawRow;
            if (avail < stride * h) return false;
            for (uint32_t y = 0; y < h; ++y) {
                size_t rowOff = baseOff + static_cast<size_t>(y) * stride;
                size_t dstBase = static_cast<size_t>(y) * rowSamples;
                for (size_t s = 0; s < rowSamples; ++s) {
                    uint16_t w16 = rd16(rowOff + s * 2u);
                    uint16_t v12 = (el.packing == 2) ? (w16 & 0xFFFu) : ((w16 >> 4) & 0xFFFu);
                    out10[dstBase + s] = static_cast<uint16_t>((static_cast<uint32_t>(v12) * 1023u + 2047u) / 4095u);
                }
            }
            return true;
        }

        if (el.bitSize == 16) {
            size_t rowSamples = static_cast<size_t>(w) * comps;
            size_t rawRow = rowSamples * 2u;
            size_t padRow = (rawRow + 3u) & ~size_t(3u);
            size_t stride = (avail >= padRow * h) ? padRow : rawRow;
            if (avail < stride * h) return false;
            for (uint32_t y = 0; y < h; ++y) {
                size_t rowOff = baseOff + static_cast<size_t>(y) * stride;
                size_t dstBase = static_cast<size_t>(y) * rowSamples;
                for (size_t s = 0; s < rowSamples; ++s) {
                    uint16_t raw = rd16(rowOff + s * 2u);
                    uint32_t u = (el.dataSign == 1)
                        ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(raw)) + 32768)
                        : static_cast<uint32_t>(raw);
                    out10[dstBase + s] = static_cast<uint16_t>((u * 1023u + 32767u) / 65535u);
                }
            }
            return true;
        }

        if (el.bitSize == 32) {
            if (avail < totalSamples * 4u) return false;
            for (size_t s = 0; s < totalSamples; ++s) {
                uint32_t u32 = rd32(baseOff + s * 4u);
                float f = 0.0f;
                std::memcpy(&f, &u32, 4);
                if (!std::isfinite(f)) f = 0.0f;
                f = std::clamp(f, 0.0f, 1.0f);
                out10[s] = static_cast<uint16_t>(f * 1023.0f + 0.5f);
            }
            return true;
        }

        if (el.bitSize == 64) {
            if (avail < totalSamples * 8u) return false;
            for (size_t s = 0; s < totalSamples; ++s) {
                uint64_t u64 = rd64(baseOff + s * 8u);
                double d = 0.0;
                std::memcpy(&d, &u64, 8);
                if (!std::isfinite(d)) d = 0.0;
                d = std::clamp(d, 0.0, 1.0);
                out10[s] = static_cast<uint16_t>(d * 1023.0 + 0.5);
            }
            return true;
        }

        return false;
    };

    auto mapCode10ToU8 = [&](uint16_t c10, uint8_t transfer, bool isAlpha) -> uint8_t {
        c10 = std::min<uint16_t>(c10, 1023u);
        if (!isAlpha && (isCin || transfer == 1)) {
            return cineonLut[c10];
        }
        return static_cast<uint8_t>((static_cast<uint32_t>(c10) * 255u + 511u) / 1023u);
    };

    std::vector<uint8_t> rgba(numPixels * 4, 255);
    uint32_t outChannels = 3;

    // Multi-element planar RGB/RGBA DPX (e.g. elements 0,1,2 with descriptors 1=R, 2=G, 3=B, optional 4=A)
    if (elems.size() >= 3 && descComponents(elems[0].descriptor) == 1 &&
        descComponents(elems[1].descriptor) == 1 && descComponents(elems[2].descriptor) == 1)
    {
        size_t planeLimit = std::min<size_t>(elems.size(), 4u);
        std::vector<uint16_t> plane10;
        for (size_t e = 0; e < planeLimit; ++e) {
            if (!decodeElement(elems[e], 1, plane10)) return false;
            int chIdx = -1;
            if (elems[e].descriptor == 1) chIdx = 0;      // Red
            else if (elems[e].descriptor == 2) chIdx = 1; // Green
            else if (elems[e].descriptor == 3) chIdx = 2; // Blue
            else if (elems[e].descriptor == 4) { chIdx = 3; outChannels = 4; } // Alpha
            else chIdx = static_cast<int>(e);
            if (chIdx >= 0 && chIdx < 4) {
                for (size_t i = 0; i < numPixels; ++i) {
                    rgba[i * 4 + chIdx] = mapCode10ToU8(plane10[i], elems[e].transfer, chIdx == 3);
                }
            }
        }
    } else {
        const DpxElemSpec& el0 = elems[0];
        uint32_t comps = descComponents(el0.descriptor);
        if (comps == 0) return false;
        outChannels = (comps == 4 || el0.descriptor == 51 || el0.descriptor == 52 || el0.descriptor == 103) ? 4 : ((comps == 1) ? 1 : 3);

        // Exact 8-bit uncompressed fast path so 8-bit values are bit-exact without 10-bit intermediate rounding
        if (el0.bitSize == 8 && el0.encoding == 0 && !isCin && el0.transfer != 1) {
            size_t rawRow = static_cast<size_t>(w) * comps;
            size_t padRow = (rawRow + 3u) & ~size_t(3u);
            size_t avail = (el0.elemOff < size) ? (size - el0.elemOff) : 0;
            size_t stride = (avail >= padRow * h) ? padRow : rawRow;
            if (avail < stride * h) return false;

            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* sp = data + el0.elemOff + static_cast<size_t>(y) * stride;
                uint8_t* dstRow = rgba.data() + static_cast<size_t>(y) * w * 4u;
                if (el0.descriptor == 100) { // CbYCrY 4:2:2
                    for (uint32_t x = 0; x < w; x += 2) {
                        uint8_t cb = sp[x * 2 + 0];
                        uint8_t y0 = sp[x * 2 + 1];
                        uint8_t cr = (x + 1 < w) ? sp[x * 2 + 2] : 128;
                        uint8_t y1 = (x + 1 < w) ? sp[x * 2 + 3] : y0;
                        ycbcr709ToRgb(y0, cb, cr, dstRow[x * 4 + 0], dstRow[x * 4 + 1], dstRow[x * 4 + 2]);
                        dstRow[x * 4 + 3] = 255;
                        if (x + 1 < w) {
                            ycbcr709ToRgb(y1, cb, cr, dstRow[(x + 1) * 4 + 0], dstRow[(x + 1) * 4 + 1], dstRow[(x + 1) * 4 + 2]);
                            dstRow[(x + 1) * 4 + 3] = 255;
                        }
                    }
                } else {
                    for (uint32_t x = 0; x < w; ++x) {
                        const uint8_t* p = sp + static_cast<size_t>(x) * comps;
                        uint8_t* d = dstRow + static_cast<size_t>(x) * 4u;
                        if (comps == 1) {
                            d[0] = d[1] = d[2] = p[0]; d[3] = 255;
                        } else if (el0.descriptor == 102) {
                            ycbcr709ToRgb(p[1], p[0], p[2], d[0], d[1], d[2]); d[3] = 255;
                        } else if (el0.descriptor == 103) {
                            ycbcr709ToRgb(p[1], p[0], p[2], d[0], d[1], d[2]); d[3] = p[3];
                        } else if (el0.descriptor == 52) { // ABGR
                            d[3] = p[0]; d[2] = p[1]; d[1] = p[2]; d[0] = p[3];
                        } else if (comps == 4) { // RGBA
                            d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = p[3];
                        } else { // RGB
                            d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; d[3] = 255;
                        }
                    }
                }
            }
        } else {
            std::vector<uint16_t> s10;
            if (!decodeElement(el0, comps, s10)) return false;

            if (el0.descriptor == 100) { // CbYCrY 4:2:2
                for (uint32_t y = 0; y < h; ++y) {
                    const uint16_t* sr = s10.data() + static_cast<size_t>(y) * w * 2u;
                    uint8_t* dr = rgba.data() + static_cast<size_t>(y) * w * 4u;
                    for (uint32_t x = 0; x < w; x += 2) {
                        uint8_t cb = mapCode10ToU8(sr[x * 2 + 0], 2, true);
                        uint8_t y0 = mapCode10ToU8(sr[x * 2 + 1], 2, true);
                        uint8_t cr = (x + 1 < w) ? mapCode10ToU8(sr[x * 2 + 2], 2, true) : 128;
                        uint8_t y1 = (x + 1 < w) ? mapCode10ToU8(sr[x * 2 + 3], 2, true) : y0;
                        ycbcr709ToRgb(y0, cb, cr, dr[x * 4 + 0], dr[x * 4 + 1], dr[x * 4 + 2]);
                        dr[x * 4 + 3] = 255;
                        if (x + 1 < w) {
                            ycbcr709ToRgb(y1, cb, cr, dr[(x + 1) * 4 + 0], dr[(x + 1) * 4 + 1], dr[(x + 1) * 4 + 2]);
                            dr[(x + 1) * 4 + 3] = 255;
                        }
                    }
                }
            } else {
                for (size_t i = 0; i < numPixels; ++i) {
                    const uint16_t* p = s10.data() + i * comps;
                    uint8_t* d = rgba.data() + i * 4u;
                    if (comps == 1) {
                        uint8_t v = mapCode10ToU8(p[0], el0.transfer, false);
                        d[0] = d[1] = d[2] = v; d[3] = 255;
                    } else if (el0.descriptor == 102 || el0.descriptor == 103) {
                        uint8_t cb = mapCode10ToU8(p[0], 2, true);
                        uint8_t yv = mapCode10ToU8(p[1], 2, true);
                        uint8_t cr = mapCode10ToU8(p[2], 2, true);
                        ycbcr709ToRgb(yv, cb, cr, d[0], d[1], d[2]);
                        d[3] = (el0.descriptor == 103) ? mapCode10ToU8(p[3], 2, true) : 255;
                    } else if (el0.descriptor == 52) { // ABGR
                        d[3] = mapCode10ToU8(p[0], el0.transfer, true);
                        d[2] = mapCode10ToU8(p[1], el0.transfer, false);
                        d[1] = mapCode10ToU8(p[2], el0.transfer, false);
                        d[0] = mapCode10ToU8(p[3], el0.transfer, false);
                    } else if (comps == 4) { // RGBA
                        d[0] = mapCode10ToU8(p[0], el0.transfer, false);
                        d[1] = mapCode10ToU8(p[1], el0.transfer, false);
                        d[2] = mapCode10ToU8(p[2], el0.transfer, false);
                        d[3] = mapCode10ToU8(p[3], el0.transfer, true);
                    } else { // RGB
                        d[0] = mapCode10ToU8(p[0], el0.transfer, false);
                        d[1] = mapCode10ToU8(p[1], el0.transfer, false);
                        d[2] = mapCode10ToU8(p[2], el0.transfer, false);
                        d[3] = 255;
                    }
                }
            }
        }
    }

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = outChannels;
    outInfo.bitsPerChannel = elems[0].bitSize;
    outInfo.formatName = isCin
        ? L"Kodak Cineon Film Scan (.cin)"
        : L"SMPTE 268M DPX Cinema Frame (.dpx)";
    outInfo.bgraPixels.resize(numPixels * 4u);

    const bool flipX = (orientation == 1 || orientation == 3);
    const bool flipY = (orientation == 2 || orientation == 3);
    for (uint32_t y = 0; y < h; ++y) {
        uint32_t sy = flipY ? (h - 1u - y) : y;
        for (uint32_t x = 0; x < w; ++x) {
            uint32_t sx = flipX ? (w - 1u - x) : x;
            const uint8_t* sp = rgba.data() + (static_cast<size_t>(sy) * w + sx) * 4u;
            uint8_t* dp = outInfo.bgraPixels.data() + (static_cast<size_t>(y) * w + x) * 4u;
            WritePremulBGRA(dp, sp[0], sp[1], sp[2], sp[3]);
        }
    }

    outInfo.valid = true;
    return true;
}

} // namespace DetailDpxCin

} // namespace Formats
