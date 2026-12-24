#pragma once
// EdaVarintArcCommon.h — LEB128 numbers, outlines, tessellated arcs and ASCII helpers of the chip and bus readers
// Part of EdaFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailSiliconAndBusEda {

using ::Explorer2::ByteIO::RdU16LE;
using ::Explorer2::ByteIO::RdU16BE;
using ::Explorer2::ByteIO::RdU32LE;
using ::Explorer2::ByteIO::RdI32LE;
using ::Explorer2::ByteIO::RdU32BE;
using ::Explorer2::ByteIO::RdU64LE;
using ::Explorer2::ByteIO::RdU64BE;

inline uint64_t ReadULeb128(const uint8_t* data, size_t size, size_t& pos) {
    uint64_t result = 0;
    int shift = 0;
    while (pos < size) {
        uint8_t b = data[pos++];
        if (shift < 64) {
            result |= static_cast<uint64_t>(b & 0x7Fu) << shift;
        }
        if ((b & 0x80u) == 0) break;
        shift += 7;
        if (shift > 70) break;
    }
    return result;
}

inline int64_t ReadSLeb128(const uint8_t* data, size_t size, size_t& pos) {
    int64_t result = 0;
    int shift = 0;
    uint8_t b = 0;
    while (pos < size) {
        b = data[pos++];
        if (shift < 64) {
            result |= static_cast<int64_t>(static_cast<uint64_t>(b & 0x7Fu) << shift);
        }
        shift += 7;
        if ((b & 0x80u) == 0) break;
        if (shift > 70) break;
    }
    if (shift < 64 && (b & 0x40u) != 0) {
        result |= -(static_cast<int64_t>(1) << shift);
    }
    return result;
}

inline void AddRectOutline(ParsedEdaBoard& out, float cx, float cy, float w, float h, EdaLayerId layer, float stroke = 0.28f) {
    float x0 = cx - w * 0.5f, x1 = cx + w * 0.5f;
    float y0 = cy - h * 0.5f, y1 = cy + h * 0.5f;
    out.traces.push_back({ x0, y0, x1, y0, stroke, layer, 0 });
    out.traces.push_back({ x1, y0, x1, y1, stroke, layer, 0 });
    out.traces.push_back({ x1, y1, x0, y1, stroke, layer, 0 });
    out.traces.push_back({ x0, y1, x0, y0, stroke, layer, 0 });
}

inline void AddTessellatedArc(
    ParsedEdaBoard& out,
    float xs, float ys, float xe, float ye, float xc, float yc,
    bool clockwise, float width, EdaLayerId layer, int netId = 0)
{
    float r = std::hypot(xs - xc, ys - yc);
    if (r < 1e-4f) {
        out.traces.push_back({ xs, ys, xe, ye, width, layer, netId });
        return;
    }
    float a0 = std::atan2(ys - yc, xs - xc);
    float a1 = std::atan2(ye - yc, xe - xc);
    constexpr float kTwoPi = 6.283185307f;
    float sweep = 0.0f;
    if (clockwise) {
        sweep = a0 - a1;
        while (sweep <= 1e-4f) sweep += kTwoPi;
        sweep = -sweep;
    } else {
        sweep = a1 - a0;
        while (sweep <= 1e-4f) sweep += kTwoPi;
    }
    if (std::hypot(xe - xs, ye - ys) < 1e-3f && std::fabs(std::fabs(sweep) - kTwoPi) < 0.05f) {
        out.circles.push_back({ xc, yc, r, width, false, layer });
        return;
    }
    int steps = std::clamp(static_cast<int>(std::ceil(std::fabs(sweep) * 8.0f)), 4, 32);
    float px = xs, py = ys;
    for (int i = 1; i <= steps; ++i) {
        float ang = a0 + sweep * (static_cast<float>(i) / static_cast<float>(steps));
        float nx = (i == steps) ? xe : (xc + r * std::cos(ang));
        float ny = (i == steps) ? ye : (yc + r * std::sin(ang));
        out.traces.push_back({ px, py, nx, ny, width, layer, netId });
        px = nx;
        py = ny;
    }
}

inline std::string TrimAsciiView(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n' || sv.back() == '\0')) sv.remove_suffix(1);
    return std::string(sv);
}

inline bool ContainsAsciiI(std::string_view hay, std::string_view needle) {
    if (needle.empty() || hay.size() < needle.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) { match = false; break; }
        }
        if (match) return true;
    }
    return false;
}

} // namespace DetailSiliconAndBusEda
} // namespace Formats
