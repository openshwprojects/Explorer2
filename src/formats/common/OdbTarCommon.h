#pragma once
// OdbTarCommon.h — Polygon hatching, and ODB++ jobs packed in TAR
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailBoardFabEda {

inline void HatchPolygonHorizontal(
    const std::vector<std::pair<float, float>>& pts,
    EdaLayerId layer,
    int netId,
    ParsedEdaBoard& out,
    float pitchDiv = 20.0f,
    float minPitch = 0.28f,
    float maxPitch = 1.25f,
    float strokeFrac = 0.65f)
{
    if (pts.size() < 3 || out.traces.size() > 55000) return;
    float minY = pts[0].second, maxY = pts[0].second;
    float minX = pts[0].first,  maxX = pts[0].first;
    for (const auto& p : pts) {
        minX = std::min(minX, p.first);  maxX = std::max(maxX, p.first);
        minY = std::min(minY, p.second); maxY = std::max(maxY, p.second);
    }
    const float spanY = maxY - minY;
    if (!(spanY >= 0.05f) || !((maxX - minX) >= 0.05f)) return;

    // counted lines: at a far (damaged) coordinate a step no longer changes a float, and an area of kilometres needs no millimetres
    constexpr int kMaxLines = 4000;
    const float pitch = std::max(std::clamp(spanY / pitchDiv, minPitch, maxPitch), spanY / static_cast<float>(kMaxLines));
    const float strokeW = pitch * strokeFrac;
    std::vector<float> xs;
    xs.reserve(16);
    for (int line = 0; line < kMaxLines && out.traces.size() < 58000; ++line) {
        const float y = minY + pitch * (static_cast<float>(line) + 0.5f);
        if (!(y < maxY - 1e-4f)) break;
        xs.clear();
        for (size_t i = 0; i < pts.size(); ++i) {
            const auto& a = pts[i];
            const auto& b = pts[(i + 1) % pts.size()];
            if ((a.second <= y && b.second > y) || (b.second <= y && a.second > y)) {
                float t = (y - a.second) / (b.second - a.second);
                xs.push_back(a.first + t * (b.first - a.first));
            }
        }
        std::sort(xs.begin(), xs.end());
        for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            if (xs[k + 1] - xs[k] > 0.02f) {
                out.traces.push_back({ xs[k], y, xs[k + 1], y, strokeW, layer, netId });
            }
        }
    }
}

inline bool HasOdbPathSignature(std::string_view lowPath) {
    return lowPath.find("matrix/matrix") != std::string_view::npos ||
           (lowPath.find("steps/") != std::string_view::npos &&
            (lowPath.find("/layers/") != std::string_view::npos ||
             lowPath.find("/profile") != std::string_view::npos ||
             lowPath.find("/eda/data") != std::string_view::npos));
}

inline bool TarBufferHasOdbSignature(const uint8_t* tarData, size_t tarSize) {
    if (!DetailSiliconAndBusEda::LooksLikeTarBlock(tarData, tarSize)) return false;
    size_t pos = 0;
    std::string gnuLong;
    int entriesChecked = 0;
    while (pos + 512 <= tarSize && entriesChecked < 512) {
        const uint8_t* hdr = tarData + pos;
        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != 0) { allZero = false; break; }
        }
        if (allZero) break;
        uint64_t fsize = 0;
        for (size_t i = 124; i < 136; ++i) {
            if (hdr[i] >= '0' && hdr[i] <= '7') fsize = (fsize << 3) | static_cast<uint64_t>(hdr[i] - '0');
        }
        char tf = static_cast<char>(hdr[156]);
        std::string name;
        if (!gnuLong.empty()) {
            name = std::move(gnuLong);
            gnuLong.clear();
        } else {
            size_t nl = 0;
            while (nl < 100 && hdr[nl] != 0) ++nl;
            name.assign(reinterpret_cast<const char*>(hdr), nl);
            if (std::memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345] != 0) {
                size_t pl = 0;
                while (pl < 155 && hdr[345 + pl] != 0) ++pl;
                name = std::string(reinterpret_cast<const char*>(hdr + 345), pl) + "/" + name;
            }
        }
        pos += 512;
        if (fsize > tarSize - pos) break;
        if (tf == 'L' && fsize > 0 && fsize < 4096) {
            gnuLong.assign(reinterpret_cast<const char*>(tarData + pos), static_cast<size_t>(fsize));
            while (!gnuLong.empty() && gnuLong.back() == '\0') gnuLong.pop_back();
        } else {
            std::string low = PathUtils::ToLowerAscii(name);
            for (char& ch : low) if (ch == '\\') ch = '/';
            if (HasOdbPathSignature(low)) return true;
        }
        size_t padded = static_cast<size_t>((fsize + 511ULL) & ~511ULL);
        if (padded > tarSize - pos) break;
        pos += padded;
        ++entriesChecked;
    }
    return false;
}

inline void ExtractOdbTarEntriesFull(
    const uint8_t* tarData,
    size_t tarSize,
    std::vector<std::pair<std::string, std::string>>& outFiles)
{
    size_t pos = 0;
    std::string gnuLongName;
    while (pos + 512 <= tarSize && outFiles.size() < 1500) {
        const uint8_t* hdr = tarData + pos;
        bool allZero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (hdr[i] != 0) { allZero = false; break; }
        }
        if (allZero) break;

        uint64_t fsize = 0;
        for (size_t i = 124; i < 136; ++i) {
            if (hdr[i] >= '0' && hdr[i] <= '7') fsize = (fsize << 3) | static_cast<uint64_t>(hdr[i] - '0');
        }
        char typeflag = static_cast<char>(hdr[156]);
        std::string name;
        if (!gnuLongName.empty()) {
            name = std::move(gnuLongName);
            gnuLongName.clear();
        } else {
            size_t nlen = 0;
            while (nlen < 100 && hdr[nlen] != 0) ++nlen;
            name.assign(reinterpret_cast<const char*>(hdr), nlen);
            if (std::memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345] != 0) {
                size_t plen = 0;
                while (plen < 155 && hdr[345 + plen] != 0) ++plen;
                name = std::string(reinterpret_cast<const char*>(hdr + 345), plen) + "/" + name;
            }
        }
        pos += 512;
        if (fsize > tarSize - pos) break;

        if (typeflag == 'L' && fsize > 0 && fsize < 4096) {
            gnuLongName.assign(reinterpret_cast<const char*>(tarData + pos), static_cast<size_t>(fsize));
            while (!gnuLongName.empty() && gnuLongName.back() == '\0') gnuLongName.pop_back();
        } else if ((typeflag == '0' || typeflag == '\0') && fsize > 0 && fsize <= 32 * 1024 * 1024) {
            std::string low = PathUtils::ToLowerAscii(name);
            for (char& ch : low) if (ch == '\\') ch = '/';
            if (low.find("matrix") != std::string::npos ||
                low.find("profile") != std::string::npos ||
                low.find("features") != std::string::npos ||
                low.find("components") != std::string::npos ||
                low.find("eda/data") != std::string::npos ||
                low.find("misc/info") != std::string::npos)
            {
                outFiles.push_back({ low, DetailSiliconAndBusEda::UnpackMaybeCompressedText(tarData + pos, static_cast<size_t>(fsize)) });
            }
        }
        size_t padded = static_cast<size_t>((fsize + 511ULL) & ~511ULL);
        if (padded > tarSize - pos) break;
        pos += padded;
    }
}

} // namespace DetailBoardFabEda

} // namespace Formats
