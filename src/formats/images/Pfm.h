#pragma once
// Pfm.h — Portable FloatMap HDR (.pfm — PF RGB, Pf Gray, PF4 RGBA) Decoder

namespace Formats {

inline bool DecodePFM(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 14 || data[0] != 'P' || (data[1] != 'F' && data[1] != 'f')) return false;

    uint32_t channels = 0;
    size_t pos = 2;
    if (data[1] == 'F' && size >= 15 && data[2] == '4' &&
        (data[3] == ' ' || data[3] == '\t' || data[3] == '\r' || data[3] == '\n'))
    {
        channels = 4; // PF4 4-channel RGBA FloatMap
        pos = 3;
    } else if (data[2] == ' ' || data[2] == '\t' || data[2] == '\r' || data[2] == '\n') {
        channels = (data[1] == 'F') ? 3u : 1u;
        pos = 2;
    } else {
        return false;
    }

    auto skipWsAndComments = [&]() {
        while (pos < size) {
            if (data[pos] == '#') {
                while (pos < size && data[pos] != '\n') ++pos;
            } else if (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\r' || data[pos] == '\n') {
                ++pos;
            } else {
                break;
            }
        }
    };
    auto readTokenBuf = [&](char (&buf)[64]) -> bool {
        skipWsAndComments();
        size_t len = 0;
        while (pos < size && data[pos] > ' ' && data[pos] != '#') {
            if (len >= 63u) return false;
            buf[len++] = static_cast<char>(data[pos++]);
        }
        buf[len] = '\0';
        return len > 0;
    };

    char tokW[64] = {}, tokH[64] = {}, tokS[64] = {};
    if (!readTokenBuf(tokW) || !readTokenBuf(tokH) || !readTokenBuf(tokS)) return false;

    char* endW = nullptr;
    char* endH = nullptr;
    char* endS = nullptr;
    const unsigned long wUl = std::strtoul(tokW, &endW, 10);
    const unsigned long hUl = std::strtoul(tokH, &endH, 10);
    const float scale = std::strtof(tokS, &endS);
    if (*endW != '\0' || *endH != '\0' || *endS != '\0') return false;
    if (wUl == 0 || hUl == 0 || wUl > kMaxRasterDimension || hUl > kMaxRasterDimension) return false;
    if (!std::isfinite(scale) || std::fabs(scale) < 1e-9f) return false;

    // Single delimiter whitespace (\n, \r\n, or space) separates scale from binary float raster
    if (pos >= size) return false;
    if (data[pos] == '\r' && pos + 1 < size && data[pos + 1] == '\n') pos += 2;
    else if (data[pos] == '\n' || data[pos] == '\r' || data[pos] == ' ' || data[pos] == '\t') ++pos;
    else return false;

    const uint32_t w = static_cast<uint32_t>(wUl);
    const uint32_t h = static_cast<uint32_t>(hUl);
    const uint64_t totalPixels64 = static_cast<uint64_t>(w) * h;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;
    const uint64_t byteCount = totalPixels64 * channels * 4ULL;
    if (byteCount > size - pos) return false;

    const bool bigEndian = (scale > 0.0f);
    const float exposure = std::fabs(scale);

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = channels;
    outInfo.bitsPerChannel = 32;
    outInfo.formatName = (channels == 4u) ? L"Portable FloatMap RGBA (.pfm)" :
                         (channels == 3u) ? L"Portable FloatMap RGB (.pfm)"  :
                                            L"Portable FloatMap Gray (.pfm)";
    outInfo.bgraPixels.resize(static_cast<size_t>(totalPixels64) * 4u);

    auto readSample = [&](const uint8_t* p) -> float {
        const float f = ByteIO::RdF32(p, bigEndian) * exposure;
        return std::isfinite(f) ? std::max(0.0f, f) : 0.0f;
    };
    auto toneMap = [](float v) -> uint8_t {
        const float m = v / (1.0f + v);
        const float g = std::pow(std::clamp(m, 0.0f, 1.0f), 1.0f / 2.2f);
        return static_cast<uint8_t>(std::clamp(g * 255.0f + 0.5f, 0.0f, 255.0f));
    };

    const uint8_t* src = data + pos;
    const size_t pxStride = static_cast<size_t>(channels) * 4u;
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t dstY = h - 1u - y; // PFM rows are stored bottom-to-top
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* px = src + (static_cast<size_t>(y) * w + x) * pxStride;
            const uint8_t r = toneMap(readSample(px));
            const uint8_t g = (channels >= 3u) ? toneMap(readSample(px + 4u)) : r;
            const uint8_t b = (channels >= 3u) ? toneMap(readSample(px + 8u)) : r;
            uint8_t a = 255u;
            if (channels == 4u) {
                const float af = ByteIO::RdF32(px + 12u, bigEndian);
                a = std::isfinite(af) ? static_cast<uint8_t>(std::clamp(af * 255.0f + 0.5f, 0.0f, 255.0f)) : 255u;
            }
            WritePremulBGRA(&outInfo.bgraPixels[(static_cast<size_t>(dstY) * w + x) * 4u], r, g, b, a);
        }
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
