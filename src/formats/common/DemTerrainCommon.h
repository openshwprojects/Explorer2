#pragma once
// DemTerrainCommon.h — Elevation grids: hypsometric colours, USGS DEM tokens and the terrain mesh
// Part of MeshFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailDem {

inline uint32_t ComputeHypsometricRgb(float normH) {
    float t = std::clamp(normH, 0.0f, 1.0f);
    // Clean hypsometric ramp: lowland green -> foothill gold -> alpine brown -> snow peak white
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (t < 0.33f) {
        float u = t / 0.33f;
        r = 0.22f + 0.50f * u;
        g = 0.56f + 0.22f * u;
        b = 0.24f - 0.06f * u;
    } else if (t < 0.70f) {
        float u = (t - 0.33f) / 0.37f;
        r = 0.72f - 0.14f * u;
        g = 0.78f - 0.34f * u;
        b = 0.18f + 0.08f * u;
    } else {
        float u = (t - 0.70f) / 0.30f;
        r = 0.58f + 0.38f * u;
        g = 0.44f + 0.52f * u;
        b = 0.26f + 0.70f * u;
    }
    return (static_cast<uint32_t>(r * 255.0f) << 16) |
           (static_cast<uint32_t>(g * 255.0f) << 8)  |
            static_cast<uint32_t>(b * 255.0f);
}

inline bool EqualsIgnoreCaseDem(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

// Parses Fortran 'D'/'E' double from fixed-width or token string_view
inline bool ParseFortranDouble(std::string_view sv, double& out) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) sv.remove_suffix(1);
    if (sv.empty() || sv.size() >= 64) return false;
    char buf[64];
    for (size_t i = 0; i < sv.size(); ++i) {
        char c = sv[i];
        if (c == 'D' || c == 'd') c = 'E';
        buf[i] = c;
    }
    buf[sv.size()] = '\0';
    char* next = nullptr;
    out = std::strtod(buf, &next);
    if (next == buf || !std::isfinite(out)) return false;
    while (*next == ' ') ++next;
    return *next == '\0';
}

inline bool ParseFixedInt(std::string_view sv, int64_t& out) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) sv.remove_suffix(1);
    if (sv.empty()) return false;
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc{} && ptr == sv.data() + sv.size();
}

// Streams next Fortran number token (splitting concatenated signs like "120-32767")
inline bool NextUsgsToken(const char*& cur, const char* end, std::string_view& outTok) {
    while (cur < end && (*cur == ' ' || *cur == '\t' || *cur == '\r' || *cur == '\n')) ++cur;
    if (cur >= end) return false;
    const char* s = cur;
    ++cur;
    while (cur < end) {
        char c = *cur;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') break;
        if ((c == '+' || c == '-') && cur > s) {
            char prev = *(cur - 1);
            if (prev != 'E' && prev != 'e' && prev != 'D' && prev != 'd') {
                break;
            }
        }
        ++cur;
    }
    outTok = std::string_view(s, static_cast<size_t>(cur - s));
    return true;
}

inline bool EmitTerrainGrid(
    size_t rows, size_t cols,
    const std::vector<float>& elevGrid,
    const std::vector<uint8_t>& validMask,
    double dx, double dy,
    LoadedMesh3D& mesh)
{
    if (rows < 2 || cols < 2 || elevGrid.size() < rows * cols || validMask.size() < rows * cols) {
        return false;
    }

    float minE = 1e30f, maxE = -1e30f;
    for (size_t i = 0; i < rows * cols; ++i) {
        if (validMask[i]) {
            minE = std::min(minE, elevGrid[i]);
            maxE = std::max(maxE, elevGrid[i]);
        }
    }
    if (minE > maxE) return false;
    float invSpan = (maxE > minE + 1e-5f) ? (1.0f / (maxE - minE)) : 0.0f;

    std::vector<uint32_t> vertRemap(rows * cols, 0xFFFFFFFFu);
    auto getOrEmitVert = [&](size_t r, size_t c) -> uint32_t {
        size_t idx = r * cols + c;
        if (vertRemap[idx] != 0xFFFFFFFFu) return vertRemap[idx];
        uint32_t vId = static_cast<uint32_t>(mesh.vertices.size());
        float h = elevGrid[idx];
        (void)ComputeHypsometricRgb((h - minE) * invSpan);
        mesh.vertices.push_back({
            static_cast<float>(static_cast<double>(c) * dx),
            h,
            static_cast<float>(static_cast<double>(r) * dy)
        });
        vertRemap[idx] = vId;
        return vId;
    };

    for (size_t r = 0; r + 1 < rows; ++r) {
        for (size_t c = 0; c + 1 < cols; ++c) {
            const uint8_t v00 = validMask[r * cols + c];
            const uint8_t v10 = validMask[r * cols + (c + 1)];
            const uint8_t v01 = validMask[(r + 1) * cols + c];
            const uint8_t v11 = validMask[(r + 1) * cols + (c + 1)];

            if (v00 && v01 && v10) {
                uint32_t i00 = getOrEmitVert(r, c);
                uint32_t i01 = getOrEmitVert(r + 1, c);
                uint32_t i10 = getOrEmitVert(r, c + 1);
                mesh.tris.push_back({ i00, i01, i10, {} });
            }
            if (v10 && v01 && v11) {
                uint32_t i10 = getOrEmitVert(r, c + 1);
                uint32_t i01 = getOrEmitVert(r + 1, c);
                uint32_t i11 = getOrEmitVert(r + 1, c + 1);
                mesh.tris.push_back({ i10, i01, i11, {} });
            }
        }
    }
    return !mesh.vertices.empty() && !mesh.tris.empty();
}

} // namespace DetailDem

} // namespace Formats
