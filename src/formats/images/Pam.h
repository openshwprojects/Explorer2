#pragma once
// Pam.h — Netpbm Portable Arbitrary Map (.pam, P7) Decoder (BW, Gray, RGB, RGBA, CMYK, CMYK_ALPHA)

namespace Formats {

inline bool DecodePAM(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    if (!data || size < 16 || data[0] != 'P' || data[1] != '7' ||
        (data[2] != '\n' && data[2] != '\r' && data[2] != ' ' && data[2] != '\t')) {
        return false;
    }

    const std::string_view sv(reinterpret_cast<const char*>(data), std::min<size_t>(size, 16384u));
    auto parseU32 = [](std::string_view s, uint32_t& outVal) -> bool {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        if (s.empty()) return false;
        uint64_t v = 0;
        size_t digits = 0;
        for (char ch : s) {
            if (ch < '0' || ch > '9') break;
            v = v * 10u + static_cast<uint64_t>(ch - '0');
            if (v > 0xFFFFFFFFull) return false;
            ++digits;
        }
        if (digits == 0) return false;
        outVal = static_cast<uint32_t>(v);
        return true;
    };

    uint32_t w = 0, h = 0, depth = 0, maxval = 0;
    std::string tuplType;
    size_t pos = 2;
    bool foundEndHdr = false;

    while (pos < sv.size()) {
        size_t eol = sv.find('\n', pos);
        if (eol == std::string_view::npos) break;
        std::string_view ln = sv.substr(pos, eol - pos);
        pos = eol + 1;

        while (!ln.empty() && (ln.front() == ' ' || ln.front() == '\t' || ln.front() == '\r')) ln.remove_prefix(1);
        if (ln.empty() || ln.front() == '#') continue; // PAM comment line
        const size_t hashPos = ln.find('#');
        if (hashPos != std::string_view::npos) ln = ln.substr(0, hashPos);
        while (!ln.empty() && (ln.back() == ' ' || ln.back() == '\t' || ln.back() == '\r')) ln.remove_suffix(1);
        if (ln.empty()) continue;

        if (ln == "ENDHDR") {
            foundEndHdr = true;
            break;
        }
        if (ln.rfind("WIDTH", 0) == 0 && ln.size() > 5 && (ln[5] == ' ' || ln[5] == '\t')) {
            if (!parseU32(ln.substr(6), w)) return false;
        } else if (ln.rfind("HEIGHT", 0) == 0 && ln.size() > 6 && (ln[6] == ' ' || ln[6] == '\t')) {
            if (!parseU32(ln.substr(7), h)) return false;
        } else if (ln.rfind("DEPTH", 0) == 0 && ln.size() > 5 && (ln[5] == ' ' || ln[5] == '\t')) {
            if (!parseU32(ln.substr(6), depth)) return false;
        } else if (ln.rfind("MAXVAL", 0) == 0 && ln.size() > 6 && (ln[6] == ' ' || ln[6] == '\t')) {
            if (!parseU32(ln.substr(7), maxval)) return false;
        } else if (ln.rfind("TUPLTYPE", 0) == 0 && ln.size() > 8 && (ln[8] == ' ' || ln[8] == '\t')) {
            std::string_view tv = ln.substr(9);
            while (!tv.empty() && (tv.front() == ' ' || tv.front() == '\t')) tv.remove_prefix(1);
            if (!tv.empty()) {
                if (!tuplType.empty()) tuplType.push_back('_');
                for (char ch : tv) {
                    tuplType.push_back((ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch);
                }
            }
        }
    }

    if (!foundEndHdr) return false;
    if (w == 0 || h == 0 || w > kMaxRasterDimension || h > kMaxRasterDimension) return false;
    if (depth == 0 || depth > 5 || maxval == 0 || maxval > 65535u) return false;

    const uint32_t bps = (maxval > 255u) ? 2u : 1u;
    const uint64_t totalPixels64 = static_cast<uint64_t>(w) * h;
    if (totalPixels64 > 64ULL * 1024ULL * 1024ULL) return false;
    const uint64_t needed = totalPixels64 * depth * bps;
    if (needed > size - pos) return false;

    const bool isCmyk = (tuplType.find("CMYK") != std::string::npos) && (depth == 4u || depth == 5u);

    const size_t totalPixels = static_cast<size_t>(totalPixels64);
    outInfo.width = w;
    outInfo.height = h;
    outInfo.origWidth = w;
    outInfo.origHeight = h;
    outInfo.channels = (depth > 4u) ? 4u : depth;
    outInfo.bitsPerChannel = (maxval == 1u) ? 1u : (bps * 8u);
    outInfo.formatName = isCmyk ? L"Netpbm PAM CMYK (P7)" : L"Netpbm PAM (P7)";
    outInfo.bgraPixels.resize(totalPixels * 4u);

    const uint8_t* p = data + pos;
    for (size_t i = 0; i < totalPixels; ++i) {
        uint8_t c[5] = { 0, 0, 0, 255, 255 };
        for (uint32_t d = 0; d < depth; ++d) {
            const uint32_t v = (bps == 2u) ? ByteIO::RdU16BE(p) : p[0];
            p += bps;
            const uint32_t clamped = std::min<uint32_t>(v, maxval);
            c[d] = static_cast<uint8_t>((clamped * 255u + (maxval >> 1)) / maxval);
        }

        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (isCmyk) {
            const uint32_t invC = 255u - c[0];
            const uint32_t invM = 255u - c[1];
            const uint32_t invY = 255u - c[2];
            const uint32_t invK = 255u - c[3];
            r = static_cast<uint8_t>((invC * invK + 127u) / 255u);
            g = static_cast<uint8_t>((invM * invK + 127u) / 255u);
            b = static_cast<uint8_t>((invY * invK + 127u) / 255u);
            a = (depth == 5u) ? c[4] : 255u;
        } else if (depth == 1u) {
            r = g = b = c[0];
        } else if (depth == 2u) {
            r = g = b = c[0];
            a = c[1];
        } else if (depth == 3u) {
            r = c[0]; g = c[1]; b = c[2];
        } else {
            r = c[0]; g = c[1]; b = c[2]; a = c[3];
        }
        WritePremulBGRA(&outInfo.bgraPixels[i * 4u], r, g, b, a);
    }
    outInfo.valid = true;
    return true;
}

} // namespace Formats
