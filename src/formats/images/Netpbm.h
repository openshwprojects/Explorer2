#pragma once
// ============================================================================
// 5. NETPBM (.ppm, .pgm, .pbm, .pnm) — P1/P2/P3 ASCII & P4/P5/P6 Binary
// ============================================================================
bool DecodeNetpbm(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 7 || data[0] != 'P' || data[1] < '1' || data[1] > '6') return false;
    if (data[2] != ' ' && data[2] != '\t' && data[2] != '\r' && data[2] != '\n' && data[2] != '#') return false;

    const int magic = data[1] - '0';
    size_t pos = 2;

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

    auto nextUintToken = [&](uint32_t& outVal) -> bool {
        skipWsAndComments();
        if (pos >= size) return false;
        uint64_t v = 0;
        size_t digits = 0;
        while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
            v = v * 10u + static_cast<uint64_t>(data[pos] - '0');
            if (v > 0x7FFFFFFFull) return false;
            ++pos;
            ++digits;
        }
        if (digits == 0) return false;
        // Must end on whitespace, '#', or EOF
        if (pos < size && data[pos] > ' ' && data[pos] != '#') return false;
        outVal = static_cast<uint32_t>(v);
        return true;
    };

    uint32_t uW = 0, uH = 0, maxVal = 1u;
    if (!nextUintToken(uW) || !nextUintToken(uH)) return false;
    if (magic != 1 && magic != 4) {
        if (!nextUintToken(maxVal)) return false;
    }
    if (uW == 0 || uH == 0 || uW > kMaxRasterDimension || uH > kMaxRasterDimension ||
        maxVal == 0 || maxVal > 65535u) {
        return false;
    }

    const uint64_t totalPixels64 = static_cast<uint64_t>(uW) * uH;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;
    const size_t totalPixels = static_cast<size_t>(totalPixels64);

    if (magic >= 4) {
        // Binary P4/P5/P6: skip comments if any precede the single raster delimiter whitespace
        while (pos < size && data[pos] == '#') {
            while (pos < size && data[pos] != '\n') ++pos;
        }
        if (pos >= size) return false;
        if (data[pos] == '\r' && pos + 1 < size && data[pos + 1] == '\n') pos += 2;
        else if (data[pos] == ' ' || data[pos] == '\t' || data[pos] == '\r' || data[pos] == '\n') ++pos;
        else return false;

        if (magic == 4) {
            const uint64_t rowBytes = (static_cast<uint64_t>(uW) + 7ULL) / 8ULL;
            if (rowBytes * uH > size - pos) return false;
        } else {
            const uint64_t bps = (maxVal > 255u) ? 2ULL : 1ULL;
            const uint64_t ch  = (magic == 6) ? 3ULL : 1ULL;
            if (totalPixels64 * ch * bps > size - pos) return false;
        }
    }

    outInfo.width = uW;
    outInfo.height = uH;
    outInfo.origWidth = uW;
    outInfo.origHeight = uH;
    outInfo.channels = (magic == 3 || magic == 6) ? 3u : 1u;
    outInfo.bitsPerChannel = (magic == 1 || magic == 4) ? 1u : ((maxVal > 255u) ? 16u : 8u);
    outInfo.formatName = L"Netpbm P" + std::to_wstring(magic);
    outInfo.bgraPixels.resize(totalPixels * 4u);

    auto scaleSample = [maxVal](uint32_t v) -> uint8_t {
        const uint32_t clamped = std::min<uint32_t>(v, maxVal);
        return static_cast<uint8_t>((clamped * 255u + (maxVal >> 1)) / maxVal);
    };

    if (magic == 1) {
        // Per PBM P1 spec, whitespace between '0'/'1' bit digits is optional ("01010101" is 8 pixels)
        for (size_t i = 0; i < totalPixels; ++i) {
            skipWsAndComments();
            if (pos >= size || (data[pos] != '0' && data[pos] != '1')) return false;
            const uint8_t c = (data[pos++] == '1') ? 0u : 255u;
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], c, c, c, 255u);
        }
    } else if (magic == 2) {
        for (size_t i = 0; i < totalPixels; ++i) {
            uint32_t raw = 0;
            if (!nextUintToken(raw)) return false;
            const uint8_t c = scaleSample(raw);
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], c, c, c, 255u);
        }
    } else if (magic == 3) {
        for (size_t i = 0; i < totalPixels; ++i) {
            uint32_t rr = 0, gg = 0, bb = 0;
            if (!nextUintToken(rr) || !nextUintToken(gg) || !nextUintToken(bb)) return false;
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], scaleSample(rr), scaleSample(gg), scaleSample(bb), 255u);
        }
    } else if (magic == 4) {
        const size_t rowBytes = (static_cast<size_t>(uW) + 7u) / 8u;
        for (uint32_t y = 0; y < uH; ++y) {
            for (uint32_t x = 0; x < uW; ++x) {
                const bool bit = (data[pos + (x >> 3)] & (0x80u >> (x & 7u))) != 0u;
                const uint8_t c = bit ? 0u : 255u;
                WritePremulBGRA(&outInfo.bgraPixels[(static_cast<size_t>(y) * uW + x) * 4u], c, c, c, 255u);
            }
            pos += rowBytes;
        }
    } else if (magic == 5) {
        const size_t bps = (maxVal > 255u) ? 2u : 1u;
        for (size_t i = 0; i < totalPixels; ++i, pos += bps) {
            const uint32_t raw = (bps == 2u) ? ReadU16BE(data + pos) : data[pos];
            const uint8_t c = scaleSample(raw);
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], c, c, c, 255u);
        }
    } else if (magic == 6) {
        const size_t bps = (maxVal > 255u) ? 2u : 1u;
        for (size_t i = 0; i < totalPixels; ++i, pos += bps * 3u) {
            const uint8_t r = scaleSample((bps == 2u) ? ReadU16BE(data + pos) : data[pos]);
            const uint8_t g = scaleSample((bps == 2u) ? ReadU16BE(data + pos + bps) : data[pos + 1u]);
            const uint8_t b = scaleSample((bps == 2u) ? ReadU16BE(data + pos + bps * 2u) : data[pos + 2u]);
            WritePremulBGRA(&outInfo.bgraPixels[i * 4u], r, g, b, 255u);
        }
    }

    outInfo.valid = true;
    return true;
}

