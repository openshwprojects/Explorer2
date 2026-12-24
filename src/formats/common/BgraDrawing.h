#pragma once
// BgraDrawing.h — Lines, rectangles and polygon fill on a BGRA canvas
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// Anti-aliased / thick Bresenham line helper on BGRA canvas
inline void DrawLineBGRA(
    std::vector<uint8_t>& bgra, uint32_t w, uint32_t h,
    int x0, int y0, int x1, int y1,
    uint8_t r, uint8_t g, uint8_t b, int thickness = 1)
{
    int dx = std::abs(x1 - x0), sx = (x0 < x1) ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = (y0 < y1) ? 1 : -1;
    int err = dx + dy;
    int rad = std::max(0, (thickness - 1) / 2);
    int steps = 0;
    const int maxSteps = static_cast<int>(w + h) * 4 + 64;
    while (steps++ < maxSteps) {
        for (int oy = -rad; oy <= rad; ++oy) {
            int py = y0 + oy;
            if (py < 0 || py >= static_cast<int>(h)) continue;
            for (int ox = -rad; ox <= rad; ++ox) {
                int px = x0 + ox;
                if (px < 0 || px >= static_cast<int>(w)) continue;
                uint8_t* dst = &bgra[(static_cast<size_t>(py) * w + static_cast<size_t>(px)) * 4];
                dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
            }
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

inline void FillRectBGRA(
    std::vector<uint8_t>& bgra, uint32_t w, uint32_t h,
    int x0, int y0, int x1, int y1,
    uint8_t r, uint8_t g, uint8_t b)
{
    if (x0 > x1) std::swap(x0, x1);
    if (y0 > y1) std::swap(y0, y1);
    x0 = std::clamp(x0, 0, static_cast<int>(w));
    x1 = std::clamp(x1, 0, static_cast<int>(w));
    y0 = std::clamp(y0, 0, static_cast<int>(h));
    y1 = std::clamp(y1, 0, static_cast<int>(h));
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            uint8_t* dst = &bgra[(static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4];
            dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
        }
    }
}

struct Pt2f {
    float x = 0.0f;
    float y = 0.0f;
};

// Scanline polygon fill supporting both Even-Odd and Non-Zero Winding rules
inline bool FillPolygonRingsBGRA(
    std::vector<uint8_t>& bgra, uint32_t w, uint32_t h,
    const std::vector<std::vector<Pt2f>>& rings,
    bool evenOdd,
    uint8_t r, uint8_t g, uint8_t b)
{
    float minYf = 1e30f, maxYf = -1e30f;
    size_t validRings = 0;
    for (const auto& ring : rings) {
        if (ring.size() < 3) continue;
        ++validRings;
        for (const auto& p : ring) {
            minYf = std::min(minYf, p.y);
            maxYf = std::max(maxYf, p.y);
        }
    }
    if (validRings == 0 || minYf > maxYf) return false;

    int yStart = std::clamp(static_cast<int>(std::floor(minYf)), 0, static_cast<int>(h) - 1);
    int yEnd   = std::clamp(static_cast<int>(std::ceil(maxYf)),  0, static_cast<int>(h) - 1);

    struct EdgeHit {
        float x = 0.0f;
        int dir = 0;
    };
    std::vector<EdgeHit> hits;
    bool painted = false;

    for (int y = yStart; y <= yEnd; ++y) {
        float sy = static_cast<float>(y) + 0.5f;
        hits.clear();
        for (const auto& ring : rings) {
            if (ring.size() < 3) continue;
            size_t n = ring.size();
            for (size_t i = 0; i < n; ++i) {
                const Pt2f& a = ring[i];
                const Pt2f& c = ring[(i + 1) % n];
                if ((a.y <= sy && c.y > sy) || (c.y <= sy && a.y > sy)) {
                    float dy = c.y - a.y;
                    if (std::abs(dy) < 1e-9f) continue;
                    float t = (sy - a.y) / dy;
                    float ix = a.x + t * (c.x - a.x);
                    hits.push_back({ ix, (c.y > a.y) ? 1 : -1 });
                }
            }
        }
        if (hits.size() < 2) continue;
        std::sort(hits.begin(), hits.end(), [](const EdgeHit& a, const EdgeHit& c) { return a.x < c.x; });

        if (evenOdd) {
            for (size_t i = 0; i + 1 < hits.size(); i += 2) {
                int x0 = std::clamp(static_cast<int>(std::round(hits[i].x)),     0, static_cast<int>(w));
                int x1 = std::clamp(static_cast<int>(std::round(hits[i + 1].x)), 0, static_cast<int>(w));
                for (int x = x0; x < x1; ++x) {
                    uint8_t* dst = &bgra[(static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4];
                    dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
                    painted = true;
                }
            }
        } else {
            int winding = 0;
            float spanStart = 0.0f;
            for (const auto& hit : hits) {
                int prev = winding;
                winding += hit.dir;
                if (prev == 0 && winding != 0) {
                    spanStart = hit.x;
                } else if (prev != 0 && winding == 0) {
                    int x0 = std::clamp(static_cast<int>(std::round(spanStart)), 0, static_cast<int>(w));
                    int x1 = std::clamp(static_cast<int>(std::round(hit.x)),     0, static_cast<int>(w));
                    for (int x = x0; x < x1; ++x) {
                        uint8_t* dst = &bgra[(static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4];
                        dst[0] = b; dst[1] = g; dst[2] = r; dst[3] = 255;
                        painted = true;
                    }
                }
            }
        }
    }
    return painted;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
