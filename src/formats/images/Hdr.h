#pragma once
// ============================================================================
// 4. RADIANCE HDR (.hdr, .pic) — RGBE & XYZE Scanline Decoder + Reinhard Tone-Mapping
// ============================================================================
bool DecodeHDR(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 16) return false;
    if ((size < 10 || std::memcmp(data, "#?RADIANCE", 10) != 0) &&
        std::memcmp(data, "#?RGBE", 6) != 0 &&
        (size < 22 || (std::memcmp(data, "FORMAT=32-bit_rle_rgbe", 22) != 0 &&
                       std::memcmp(data, "FORMAT=32-bit_rle_xyze", 22) != 0))) {
        return false;
    }

    size_t pos = 0;
    bool sawBlankSeparator = false;
    bool isXyze = false;
    bool sawFormat = false;
    float exposure = 1.0f;

    while (pos < size) {
        const size_t lineStart = pos;
        while (pos < size && data[pos] != '\n') ++pos;
        size_t lineLen = pos - lineStart;
        if (lineLen > 0 && data[lineStart + lineLen - 1] == '\r') --lineLen;
        if (pos < size) ++pos; // skip '\n'
        if (lineLen == 0) {
            sawBlankSeparator = true;
            break;
        }
        std::string_view ln(reinterpret_cast<const char*>(data + lineStart), lineLen);
        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t')) ln.remove_prefix(1);
        while (!ln.empty() && (ln.back() == ' ' || ln.back() == '\t')) ln.remove_suffix(1);
        if (ln.rfind("FORMAT=", 0) == 0) {
            std::string_view fmt = ln.substr(7);
            while (!fmt.empty() && (fmt.front() == ' ' || fmt.front() == '\t')) fmt.remove_prefix(1);
            if (fmt == "32-bit_rle_rgbe") { isXyze = false; sawFormat = true; }
            else if (fmt == "32-bit_rle_xyze") { isXyze = true; sawFormat = true; }
            else return false; // Unsupported Radiance format
        } else if (ln.rfind("EXPOSURE=", 0) == 0) {
            char fbuf[64] = {};
            const std::string_view ev = ln.substr(9);
            std::memcpy(fbuf, ev.data(), std::min<size_t>(ev.size(), 63u));
            char* ep = nullptr;
            const float eVal = std::strtof(fbuf, &ep);
            if (ep != fbuf && std::isfinite(eVal) && eVal > 1e-12f && eVal < 1e12f) {
                exposure *= eVal; // Radiance EXPOSURE lines are cumulative
            }
        }
    }
    if (!sawBlankSeparator || pos >= size) return false;
    (void)sawFormat;

    // Parse Radiance resolution line: `[+-][XY] <N1> [+-][XY] <N2>`
    const size_t resStart = pos;
    while (pos < size && data[pos] != '\n') ++pos;
    size_t resLen = pos - resStart;
    if (resLen > 0 && data[resStart + resLen - 1] == '\r') --resLen;
    if (pos >= size) return false;
    ++pos; // skip '\n' before binary scanlines

    std::string_view resSv(reinterpret_cast<const char*>(data + resStart), resLen);
    auto nextTok = [&](std::string_view& outTok) -> bool {
        while (!resSv.empty() && (resSv.front() == ' ' || resSv.front() == '\t')) resSv.remove_prefix(1);
        if (resSv.empty()) return false;
        size_t k = 0;
        while (k < resSv.size() && resSv[k] != ' ' && resSv[k] != '\t') ++k;
        outTok = resSv.substr(0, k);
        resSv.remove_prefix(k);
        return true;
    };
    auto parseDim = [](std::string_view t, uint32_t& outV) -> bool {
        if (t.empty()) return false;
        uint64_t v = 0;
        for (char c : t) {
            if (c < '0' || c > '9') return false;
            v = v * 10u + static_cast<uint64_t>(c - '0');
            if (v > kMaxRasterDimension) return false;
        }
        if (v == 0) return false;
        outV = static_cast<uint32_t>(v);
        return true;
    };

    std::string_view ax1, n1Sv, ax2, n2Sv;
    uint32_t dim1 = 0, dim2 = 0;
    if (!nextTok(ax1) || !nextTok(n1Sv) || !nextTok(ax2) || !nextTok(n2Sv)) return false;
    if (ax1.size() != 2 || ax2.size() != 2) return false;
    if ((ax1[0] != '+' && ax1[0] != '-') || (ax2[0] != '+' && ax2[0] != '-')) return false;
    const char a1 = (ax1[1] >= 'a' && ax1[1] <= 'z') ? static_cast<char>(ax1[1] - 'a' + 'A') : ax1[1];
    const char a2 = (ax2[1] >= 'a' && ax2[1] <= 'z') ? static_cast<char>(ax2[1] - 'a' + 'A') : ax2[1];
    if (!((a1 == 'Y' && a2 == 'X') || (a1 == 'X' && a2 == 'Y'))) return false;
    if (!parseDim(n1Sv, dim1) || !parseDim(n2Sv, dim2)) return false;

    // Scanline count is always `dim1`, scanline length is always `dim2`
    const uint32_t numScanlines = dim1;
    const uint32_t scanlineLen  = dim2;
    const bool transposed = (a1 == 'X'); // X-major scanlines
    const uint32_t outW = transposed ? numScanlines : scanlineLen;
    const uint32_t outH = transposed ? scanlineLen  : numScanlines;
    const bool flipMajor = transposed ? (ax1[0] == '-') : (ax1[0] == '+'); // Standard is -Y (top-down) and +X (left-right)
    const bool flipMinor = transposed ? (ax2[0] == '+') : (ax2[0] == '-');

    const uint64_t totalPixels64 = static_cast<uint64_t>(outW) * outH;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;
    const size_t totalPixels = static_cast<size_t>(totalPixels64);

    std::vector<uint8_t> scanBuf(static_cast<size_t>(scanlineLen) * 4u, 0);
    std::vector<uint8_t> rgbe(totalPixels * 4u, 0);

    for (uint32_t s = 0; s < numScanlines; ++s) {
        if (pos + 4u > size) return false;
        if (scanlineLen >= 8u && scanlineLen <= 0x7FFFu &&
            data[pos] == 2u && data[pos + 1u] == 2u &&
            ((static_cast<uint32_t>(data[pos + 2u]) << 8) | data[pos + 3u]) == scanlineLen)
        {
            // Adaptive per-channel RLE scanline
            pos += 4u;
            for (int ch = 0; ch < 4; ++ch) {
                uint32_t x = 0;
                while (x < scanlineLen) {
                    if (pos >= size) return false;
                    const uint8_t code = data[pos++];
                    if (code > 128u) {
                        const uint32_t run = static_cast<uint32_t>(code) - 128u;
                        if (pos >= size || run > scanlineLen - x) return false;
                        const uint8_t val = data[pos++];
                        for (uint32_t k = 0; k < run; ++k, ++x) {
                            scanBuf[x * 4u + static_cast<size_t>(ch)] = val;
                        }
                    } else {
                        const uint32_t lit = code;
                        if (lit == 0u || lit > scanlineLen - x || lit > size - pos) return false;
                        for (uint32_t k = 0; k < lit; ++k, ++x, ++pos) {
                            scanBuf[x * 4u + static_cast<size_t>(ch)] = data[pos];
                        }
                    }
                }
            }
        } else {
            // Uncompressed RGBE / old-style RLE (1, 1, 1, count) scanline
            uint32_t x = 0;
            int rShift = 0;
            while (x < scanlineLen) {
                if (pos + 4u > size) return false;
                const uint8_t p0 = data[pos + 0u], p1 = data[pos + 1u], p2 = data[pos + 2u], p3 = data[pos + 3u];
                pos += 4u;
                if (p0 == 1u && p1 == 1u && p2 == 1u && x > 0u && rShift < 24) {
                    const uint32_t run = static_cast<uint32_t>(p3) << rShift;
                    if (run > scanlineLen - x) return false;
                    const uint8_t* prev = &scanBuf[(x - 1u) * 4u];
                    for (uint32_t k = 0; k < run; ++k, ++x) {
                        std::memcpy(&scanBuf[x * 4u], prev, 4u);
                    }
                    rShift += 8;
                } else {
                    scanBuf[x * 4u + 0u] = p0;
                    scanBuf[x * 4u + 1u] = p1;
                    scanBuf[x * 4u + 2u] = p2;
                    scanBuf[x * 4u + 3u] = p3;
                    ++x;
                    rShift = 0;
                }
            }
        }

        // Map oriented scanline into canonical top-down, left-to-right image grid
        const uint32_t majIdx = flipMajor ? (numScanlines - 1u - s) : s;
        for (uint32_t i = 0; i < scanlineLen; ++i) {
            const uint32_t minIdx = flipMinor ? (scanlineLen - 1u - i) : i;
            const uint32_t dx = transposed ? majIdx : minIdx;
            const uint32_t dy = transposed ? minIdx : majIdx;
            std::memcpy(&rgbe[(static_cast<size_t>(dy) * outW + dx) * 4u], &scanBuf[i * 4u], 4u);
        }
    }

    outInfo.width = outW;
    outInfo.height = outH;
    outInfo.origWidth = outW;
    outInfo.origHeight = outH;
    outInfo.channels = 3;
    outInfo.bitsPerChannel = 32;
    outInfo.formatName = isXyze ? L"Radiance HDR (XYZE)" : L"Radiance HDR (RGBE)";
    outInfo.bgraPixels.resize(totalPixels * 4u);

    const float invExp = (exposure > 1e-12f) ? (1.0f / exposure) : 1.0f;
    auto toneMapChannel = [](float v) -> uint8_t {
        if (!std::isfinite(v) || v <= 0.0f) return 0u;
        const float mapped = v / (1.0f + v);
        const float srgb = std::pow(mapped, 1.0f / 2.2f);
        const int iv = static_cast<int>(srgb * 255.0f + 0.5f);
        return static_cast<uint8_t>(std::clamp(iv, 0, 255));
    };

    for (size_t i = 0; i < totalPixels; ++i) {
        const uint8_t* sp = rgbe.data() + i * 4u;
        const uint8_t e = sp[3];
        uint8_t r = 0, g = 0, b = 0;
        if (e != 0u) {
            const float sc = std::ldexp(1.0f, static_cast<int>(e) - (128 + 8)) * invExp;
            float c0 = (static_cast<float>(sp[0]) + 0.5f) * sc;
            float c1 = (static_cast<float>(sp[1]) + 0.5f) * sc;
            float c2 = (static_cast<float>(sp[2]) + 0.5f) * sc;
            if (isXyze) {
                // Radiance CIE XYZ -> linear RGB (Ward 1991 primaries)
                const float lr =  2.5651f * c0 - 1.1665f * c1 - 0.3986f * c2;
                const float lg = -1.0217f * c0 + 1.9777f * c1 + 0.0439f * c2;
                const float lb =  0.0753f * c0 - 0.2543f * c1 + 1.1892f * c2;
                c0 = lr; c1 = lg; c2 = lb;
            }
            r = toneMapChannel(c0);
            g = toneMapChannel(c1);
            b = toneMapChannel(c2);
        }
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u], r, g, b, 255u);
    }

    outInfo.valid = true;
    return true;
}

