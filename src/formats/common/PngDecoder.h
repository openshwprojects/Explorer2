#pragma once
// PngDecoder.h — PNG decoder: every colour type and bit depth, interlaced files too
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// ============================================================================
// Pure-C++ PNG Decoder (1/2/4/8/16-bit Gray, RGB, Indexed+PLTE+tRNS, GA, RGBA; non-interlaced & Adam7)
// ============================================================================
inline uint8_t PngPaethPredictor(int a, int b, int c) {
    int p = a + b - c;
    int pa = std::abs(p - a);
    int pb = std::abs(p - b);
    int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
    if (pb <= pc) return static_cast<uint8_t>(b);
    return static_cast<uint8_t>(c);
}

inline bool DecodePng(
    const uint8_t* data,
    size_t size,
    uint32_t& outW,
    uint32_t& outH,
    std::vector<uint8_t>& outStraightRgba,
    uint32_t* outOrigChannels = nullptr,
    uint32_t* outOrigBitDepth = nullptr)
{
    static constexpr uint8_t kPngSig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (!data || size < 33 || std::memcmp(data, kPngSig, 8) != 0) return false;

    uint32_t w = 0, h = 0;
    uint8_t bitDepth = 0, colorType = 0, compMethod = 0, filterMethod = 0, interlace = 0;
    bool hasIhdr = false;
    uint8_t palette[256][4] = {};
    uint32_t palCount = 0;
    bool hasTrnsKey = false;
    uint16_t trnsGray = 0, trnsR = 0, trnsG = 0, trnsB = 0;
    std::vector<uint8_t> idatCompressed;

    size_t pos = 8;
    while (pos + 12 <= size) {
        uint32_t cLen = ::Explorer2::ByteIO::RdU32BE(data + pos);
        const uint8_t* cType = data + pos + 4;
        if (cLen > size - (pos + 12)) break;
        const uint8_t* cData = data + pos + 8;

        if (std::memcmp(cType, "IHDR", 4) == 0) {
            if (cLen < 13) return false;
            w = ::Explorer2::ByteIO::RdU32BE(cData);
            h = ::Explorer2::ByteIO::RdU32BE(cData + 4);
            bitDepth = cData[8];
            colorType = cData[9];
            compMethod = cData[10];
            filterMethod = cData[11];
            interlace = cData[12];
            if (w == 0 || h == 0 || w > 16384 || h > 16384) return false;
            if (compMethod != 0 || filterMethod != 0 || interlace > 1) return false;
            if (static_cast<uint64_t>(w) * h > 64ull * 1024ull * 1024ull) return false;
            hasIhdr = true;
        } else if (std::memcmp(cType, "PLTE", 4) == 0) {
            palCount = std::min<uint32_t>(256u, cLen / 3u);
            for (uint32_t i = 0; i < palCount; ++i) {
                palette[i][0] = cData[i * 3 + 0];
                palette[i][1] = cData[i * 3 + 1];
                palette[i][2] = cData[i * 3 + 2];
                palette[i][3] = 255;
            }
        } else if (std::memcmp(cType, "tRNS", 4) == 0 && hasIhdr) {
            if (colorType == 3) {
                uint32_t n = std::min<uint32_t>(256u, cLen);
                for (uint32_t i = 0; i < n; ++i) {
                    palette[i][3] = cData[i];
                    if (cData[i] < 255) hasTrnsKey = true;
                }
            } else if (colorType == 0 && cLen >= 2) {
                trnsGray = ::Explorer2::ByteIO::RdU16BE(cData);
                hasTrnsKey = true;
            } else if (colorType == 2 && cLen >= 6) {
                trnsR = ::Explorer2::ByteIO::RdU16BE(cData);
                trnsG = ::Explorer2::ByteIO::RdU16BE(cData + 2);
                trnsB = ::Explorer2::ByteIO::RdU16BE(cData + 4);
                hasTrnsKey = true;
            }
        } else if (std::memcmp(cType, "IDAT", 4) == 0) {
            if (idatCompressed.size() + cLen > 128ull * 1024ull * 1024ull) return false;
            idatCompressed.insert(idatCompressed.end(), cData, cData + cLen);
        } else if (std::memcmp(cType, "IEND", 4) == 0) {
            break;
        }
        pos += 12ull + cLen;
    }

    if (!hasIhdr || idatCompressed.empty()) return false;
    uint32_t channels = 0;
    if (colorType == 0) channels = 1;
    else if (colorType == 2) channels = 3;
    else if (colorType == 3) channels = 1;
    else if (colorType == 4) channels = 2;
    else if (colorType == 6) channels = 4;
    else return false;

    if (colorType == 3 && (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8)) return false;
    if (colorType == 0 && (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8 && bitDepth != 16)) return false;
    if ((colorType == 2 || colorType == 4 || colorType == 6) && (bitDepth != 8 && bitDepth != 16)) return false;
    if (colorType == 3 && palCount == 0) return false;

    const uint32_t bitsPerPixel = channels * bitDepth;
    const size_t filterBpp = std::max<size_t>(1u, (bitsPerPixel + 7u) / 8u);

    std::vector<uint8_t> inflated;
    size_t maxInflated = static_cast<size_t>(h) * (static_cast<size_t>(w) * 8u + 16u) + 4096u;
    if (!::Explorer2::ZipDeflate::InflateZlib(idatCompressed.data(), idatCompressed.size(), inflated, maxInflated)) {
        return false;
    }

    outW = w;
    outH = h;
    if (outOrigChannels) {
        *outOrigChannels = (colorType == 3) ? (hasTrnsKey ? 4u : 3u)
                         : ((hasTrnsKey && (colorType == 0 || colorType == 2)) ? 4u : channels);
    }
    if (outOrigBitDepth) *outOrigBitDepth = bitDepth;
    outStraightRgba.assign(static_cast<size_t>(w) * h * 4u, 0u);

    auto unpackPixelRun = [&](const uint8_t* rowBytes, uint32_t passW, uint32_t x0, uint32_t dx, uint32_t dstY) {
        for (uint32_t px = 0; px < passW; ++px) {
            uint32_t dstX = x0 + px * dx;
            if (dstX >= w || dstY >= h) continue;
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bitDepth < 8) {
                uint32_t bitIdx = px * bitDepth;
                uint8_t byte = rowBytes[bitIdx >> 3];
                uint32_t shift = 8u - bitDepth - (bitIdx & 7u);
                uint8_t val = static_cast<uint8_t>((byte >> shift) & ((1u << bitDepth) - 1u));
                if (colorType == 3) {
                    r = palette[val][0]; g = palette[val][1]; b = palette[val][2]; a = palette[val][3];
                } else {
                    uint8_t maxV = static_cast<uint8_t>((1u << bitDepth) - 1u);
                    r = g = b = static_cast<uint8_t>((val * 255u + (maxV >> 1)) / maxV);
                    if (hasTrnsKey && val == trnsGray) a = 0;
                }
            } else if (bitDepth == 8) {
                const uint8_t* p = rowBytes + static_cast<size_t>(px) * channels;
                if (colorType == 0) {
                    r = g = b = p[0];
                    if (hasTrnsKey && p[0] == (trnsGray & 0xFFu)) a = 0;
                } else if (colorType == 2) {
                    r = p[0]; g = p[1]; b = p[2];
                    if (hasTrnsKey && p[0] == (trnsR & 0xFFu) && p[1] == (trnsG & 0xFFu) && p[2] == (trnsB & 0xFFu)) a = 0;
                } else if (colorType == 3) {
                    uint8_t idx = p[0];
                    r = palette[idx][0]; g = palette[idx][1]; b = palette[idx][2]; a = palette[idx][3];
                } else if (colorType == 4) {
                    r = g = b = p[0]; a = p[1];
                } else {
                    r = p[0]; g = p[1]; b = p[2]; a = p[3];
                }
            } else {
                const uint8_t* p = rowBytes + static_cast<size_t>(px) * channels * 2u;
                if (colorType == 0) {
                    uint16_t v16 = ::Explorer2::ByteIO::RdU16BE(p);
                    r = g = b = static_cast<uint8_t>((static_cast<uint32_t>(v16) * 255u + 32767u) / 65535u);
                    if (hasTrnsKey && v16 == trnsGray) a = 0;
                } else if (colorType == 2) {
                    uint16_t r16 = ::Explorer2::ByteIO::RdU16BE(p);
                    uint16_t g16 = ::Explorer2::ByteIO::RdU16BE(p + 2);
                    uint16_t b16 = ::Explorer2::ByteIO::RdU16BE(p + 4);
                    r = static_cast<uint8_t>((static_cast<uint32_t>(r16) * 255u + 32767u) / 65535u);
                    g = static_cast<uint8_t>((static_cast<uint32_t>(g16) * 255u + 32767u) / 65535u);
                    b = static_cast<uint8_t>((static_cast<uint32_t>(b16) * 255u + 32767u) / 65535u);
                    if (hasTrnsKey && r16 == trnsR && g16 == trnsG && b16 == trnsB) a = 0;
                } else if (colorType == 4) {
                    uint16_t v16 = ::Explorer2::ByteIO::RdU16BE(p);
                    uint16_t a16 = ::Explorer2::ByteIO::RdU16BE(p + 2);
                    r = g = b = static_cast<uint8_t>((static_cast<uint32_t>(v16) * 255u + 32767u) / 65535u);
                    a = static_cast<uint8_t>((static_cast<uint32_t>(a16) * 255u + 32767u) / 65535u);
                } else {
                    uint16_t r16 = ::Explorer2::ByteIO::RdU16BE(p);
                    uint16_t g16 = ::Explorer2::ByteIO::RdU16BE(p + 2);
                    uint16_t b16 = ::Explorer2::ByteIO::RdU16BE(p + 4);
                    uint16_t a16 = ::Explorer2::ByteIO::RdU16BE(p + 6);
                    r = static_cast<uint8_t>((static_cast<uint32_t>(r16) * 255u + 32767u) / 65535u);
                    g = static_cast<uint8_t>((static_cast<uint32_t>(g16) * 255u + 32767u) / 65535u);
                    b = static_cast<uint8_t>((static_cast<uint32_t>(b16) * 255u + 32767u) / 65535u);
                    a = static_cast<uint8_t>((static_cast<uint32_t>(a16) * 255u + 32767u) / 65535u);
                }
            }
            size_t di = (static_cast<size_t>(dstY) * w + dstX) * 4u;
            outStraightRgba[di + 0] = r;
            outStraightRgba[di + 1] = g;
            outStraightRgba[di + 2] = b;
            outStraightRgba[di + 3] = a;
        }
    };

    size_t srcOff = 0;
    auto decodePass = [&](uint32_t x0, uint32_t dx, uint32_t y0, uint32_t dy) -> bool {
        if (x0 >= w || y0 >= h) return true;
        uint32_t passW = (w - x0 + dx - 1u) / dx;
        uint32_t passH = (h - y0 + dy - 1u) / dy;
        size_t rowBytes = (static_cast<size_t>(passW) * bitsPerPixel + 7u) / 8u;
        if (srcOff + static_cast<size_t>(passH) * (1u + rowBytes) > inflated.size()) return false;

        std::vector<uint8_t> prevRow(rowBytes, 0u);
        std::vector<uint8_t> curRow(rowBytes, 0u);
        for (uint32_t py = 0; py < passH; ++py) {
            uint8_t filt = inflated[srcOff++];
            const uint8_t* raw = inflated.data() + srcOff;
            srcOff += rowBytes;
            for (size_t i = 0; i < rowBytes; ++i) {
                int left = (i >= filterBpp) ? curRow[i - filterBpp] : 0;
                int up = prevRow[i];
                int upLeft = (i >= filterBpp) ? prevRow[i - filterBpp] : 0;
                uint8_t v = raw[i];
                switch (filt) {
                    case 0: curRow[i] = v; break;
                    case 1: curRow[i] = static_cast<uint8_t>(v + left); break;
                    case 2: curRow[i] = static_cast<uint8_t>(v + up); break;
                    case 3: curRow[i] = static_cast<uint8_t>(v + ((left + up) >> 1)); break;
                    case 4: curRow[i] = static_cast<uint8_t>(v + PngPaethPredictor(left, up, upLeft)); break;
                    default: return false;
                }
            }
            unpackPixelRun(curRow.data(), passW, x0, dx, y0 + py * dy);
            prevRow.swap(curRow);
        }
        return true;
    };

    if (interlace == 0) {
        return decodePass(0, 1, 0, 1);
    }
    static constexpr uint32_t kAdam7[7][4] = {
        {0, 8, 0, 8}, {4, 8, 0, 8}, {0, 4, 4, 8}, {2, 4, 0, 4},
        {0, 2, 2, 4}, {1, 2, 0, 2}, {0, 1, 1, 2}
    };
    for (int p = 0; p < 7; ++p) {
        if (!decodePass(kAdam7[p][0], kAdam7[p][1], kAdam7[p][2], kAdam7[p][3])) return false;
    }
    return true;
}

inline bool DecodePngToImageInfo(
    const uint8_t* data,
    size_t size,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo)
{
    uint32_t w = 0, h = 0, ch = 4, bpc = 8;
    std::vector<uint8_t> rgba;
    if (!DecodePng(data, size, w, h, rgba, &ch, &bpc)) return false;
    size_t n = static_cast<size_t>(w) * h;
    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = ch;
    outInfo.bitsPerChannel = std::clamp(bpc, 8u, 16u);
    outInfo.formatName = fmtLabel;
    outInfo.bgraPixels.resize(n * 4u);
    for (size_t i = 0; i < n; ++i) {
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u],
            rgba[i * 4u + 0], rgba[i * 4u + 1], rgba[i * 4u + 2], rgba[i * 4u + 3]);
    }
    outInfo.valid = true;
    return true;
}

} // namespace GpuTex
