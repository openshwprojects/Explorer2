#pragma once
// ============================================================================
// 8. X11 / X10 Bitmap (.xbm) — C-Source Header Bitmap Decoder
// ============================================================================
bool DecodeXBM(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 24) return false;
    const size_t scanLen = std::min<size_t>(size, 8u * 1024u * 1024u);

    // Strip C /*...*/ and //... comments while rejecting binary NULs
    std::string clean;
    clean.reserve(scanLen);
    for (size_t i = 0; i < scanLen; ++i) {
        const uint8_t b = data[i];
        if (b == 0u) return false;
        if (b == '/' && i + 1 < scanLen && data[i + 1] == '*') {
            i += 2;
            while (i + 1 < scanLen && !(data[i] == '*' && data[i + 1] == '/')) {
                if (data[i] == 0u) return false;
                if (data[i] == '\n') clean.push_back('\n');
                ++i;
            }
            if (i + 1 >= scanLen) return false; // Unterminated block comment
            ++i;
            clean.push_back(' ');
            continue;
        }
        if (b == '/' && i + 1 < scanLen && data[i + 1] == '/') {
            i += 2;
            while (i < scanLen && data[i] != '\n') {
                if (data[i] == 0u) return false;
                ++i;
            }
            clean.push_back('\n');
            continue;
        }
        clean.push_back(static_cast<char>(b));
    }

    const std::string_view sv(clean);
    auto parseBoundedUint = [](std::string_view s, size_t& idx, uint32_t& outVal) -> bool {
        while (idx < s.size() && (s[idx] == ' ' || s[idx] == '\t' || s[idx] == '\r')) ++idx;
        if (idx >= s.size()) return false;
        uint32_t base = 10u;
        if (s[idx] == '0' && idx + 1 < s.size() && (s[idx + 1] == 'x' || s[idx + 1] == 'X')) {
            base = 16u;
            idx += 2;
        }
        uint64_t v = 0;
        size_t digits = 0;
        while (idx < s.size()) {
            const char c = s[idx];
            uint32_t d = 99u;
            if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
            else if (base == 16u && c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
            else if (base == 16u && c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
            else break;
            v = v * base + d;
            if (v > 0xFFFFFFFFull) return false;
            ++idx;
            ++digits;
        }
        if (digits == 0) return false;
        outVal = static_cast<uint32_t>(v);
        return true;
    };

    uint32_t w = 0, h = 0;
    size_t pos = 0;
    size_t lastDefineEnd = 0;
    while (pos < sv.size()) {
        const size_t defPos = sv.find("#define", pos);
        if (defPos == std::string_view::npos) break;
        size_t eol = sv.find('\n', defPos);
        if (eol == std::string_view::npos) eol = sv.size();
        const std::string_view line = sv.substr(defPos + 7, eol - (defPos + 7));
        const size_t wp = line.find("_width");
        const size_t hp = line.find("_height");
        if (wp != std::string_view::npos && wp + 6 < line.size() && (line[wp + 6] == ' ' || line[wp + 6] == '\t')) {
            size_t k = wp + 6;
            parseBoundedUint(line, k, w);
        } else if (hp != std::string_view::npos && hp + 7 < line.size() && (line[hp + 7] == ' ' || line[hp + 7] == '\t')) {
            size_t k = hp + 7;
            parseBoundedUint(line, k, h);
        }
        pos = eol + 1;
        lastDefineEnd = pos;
    }

    if (w == 0 || h == 0 || w > 4096u || h > 4096u) return false;
    const size_t brace = sv.find('{', lastDefineEnd);
    if (brace == std::string_view::npos) return false;

    // Detect legacy X10 `short` / `unsigned short` bit arrays vs X11 `char` / `unsigned char`
    const std::string_view decl = sv.substr(lastDefineEnd, brace - lastDefineEnd);
    const bool isX10Short = (decl.find("short") != std::string_view::npos) &&
                            (decl.find("char") == std::string_view::npos);

    const uint32_t rowBytes = isX10Short ? (((w + 15u) / 16u) * 2u) : ((w + 7u) / 8u);
    const size_t expectedBytes = static_cast<size_t>(rowBytes) * h;

    std::vector<uint8_t> bitBytes;
    bitBytes.reserve(expectedBytes);

    size_t cur = brace + 1;
    bool sawCloseBrace = false;
    while (cur < sv.size() && bitBytes.size() < expectedBytes) {
        while (cur < sv.size() && (sv[cur] == ' ' || sv[cur] == '\t' || sv[cur] == '\r' || sv[cur] == '\n' || sv[cur] == ',')) {
            ++cur;
        }
        if (cur >= sv.size()) break;
        if (sv[cur] == '}') { sawCloseBrace = true; break; }
        uint32_t val = 0;
        if (!parseBoundedUint(sv, cur, val)) return false;
        if (isX10Short) {
            bitBytes.push_back(static_cast<uint8_t>(val & 0xFFu));
            if (bitBytes.size() < expectedBytes) {
                bitBytes.push_back(static_cast<uint8_t>((val >> 8) & 0xFFu));
            }
        } else {
            bitBytes.push_back(static_cast<uint8_t>(val & 0xFFu));
        }
    }

    if (bitBytes.size() < expectedBytes) return false;
    if (!sawCloseBrace) {
        while (cur < sv.size() && (sv[cur] == ' ' || sv[cur] == '\t' || sv[cur] == '\r' || sv[cur] == '\n' || sv[cur] == ',')) ++cur;
        // Allow extra padding elements inside `{ ... }`, but require a closing `}`
        if (sv.find('}', cur) == std::string_view::npos) return false;
    }

    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = 1;
    outInfo.bitsPerChannel = 1;
    outInfo.formatName = isX10Short ? L"X10 Bitmap (.xbm)" : L"X11 Bitmap (.xbm)";
    outInfo.bgraPixels.resize(static_cast<size_t>(w) * h * 4u);

    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const size_t byteIdx = static_cast<size_t>(y) * rowBytes + (x >> 3);
            const bool bitOn = ((bitBytes[byteIdx] >> (x & 7u)) & 1u) != 0u;
            const uint8_t c = bitOn ? 20u : 248u;
            WritePremulBGRA(&outInfo.bgraPixels[(static_cast<size_t>(y) * w + x) * 4u], c, c, c, 255u);
        }
    }
    outInfo.valid = true;
    return true;
}
