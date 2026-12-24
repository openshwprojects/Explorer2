#pragma once
// EmbroideryStitches.h — Embroidery stitch paths (DST, PES) drawn as a picture
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

struct StitchPt { float x, y; int colorIdx; bool jump; };

inline bool RenderEmbroideryStitches(
    const std::vector<StitchPt>& pts,
    const std::wstring& label,
    ExtendedImageInfo& outInfo,
    const uint8_t (*customPalette)[3] = nullptr,
    int customPaletteCount = 0)
{
    if (pts.empty()) return false;
    bool hasNonJumpStitch = false;
    for (size_t i = 1; i < pts.size(); ++i) {
        if (!pts[i].jump) { hasNonJumpStitch = true; break; }
    }
    if (!hasNonJumpStitch) return false;

    static const uint8_t kThreadColors[12][3] = {
        {239, 68, 68},   {59, 130, 246},  {34, 197, 94},  {250, 204, 21},
        {168, 85, 247},  {249, 115, 22},  {20, 184, 166}, {236, 72, 153},
        {248, 250, 252}, {132, 204, 22},  {56, 189, 248}, {251, 191, 36}
    };

    const uint32_t W = 440, H = 440;
    outInfo.width = W; outInfo.height = H;
    outInfo.origWidth = W; outInfo.origHeight = H;
    outInfo.channels = 4; outInfo.bitsPerChannel = 8;
    outInfo.formatName = label;
    outInfo.bgraPixels.resize(W * H * 4);

    // Woven dark linen hoop background
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint8_t weave = (((x + y) & 3) == 0) ? 34 : 26;
            uint8_t* dst = &outInfo.bgraPixels[(y * W + x) * 4];
            dst[0] = weave + 8; dst[1] = weave + 2; dst[2] = weave; dst[3] = 255;
        }
    }

    float minX = pts[0].x, maxX = pts[0].x, minY = pts[0].y, maxY = pts[0].y;
    for (const auto& p : pts) {
        minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
        minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    float span = std::max({ maxX - minX, maxY - minY, 1.0f });
    float scale = (W - 64.0f) / span;
    float midX = (minX + maxX) * 0.5f, midY = (minY + maxY) * 0.5f;

    for (size_t i = 1; i < pts.size(); ++i) {
        if (pts[i].jump) continue;
        int x0 = static_cast<int>(W * 0.5f + (pts[i - 1].x - midX) * scale);
        int y0 = static_cast<int>(H * 0.5f + (pts[i - 1].y - midY) * scale);
        int x1 = static_cast<int>(W * 0.5f + (pts[i].x - midX) * scale);
        int y1 = static_cast<int>(H * 0.5f + (pts[i].y - midY) * scale);
        uint8_t tr = 248, tg = 250, tb = 252;
        if (customPalette && customPaletteCount > 0) {
            const int ci = std::clamp(pts[i].colorIdx, 0, customPaletteCount - 1);
            tr = customPalette[ci][0];
            tg = customPalette[ci][1];
            tb = customPalette[ci][2];
        } else {
            const int ci = ((pts[i].colorIdx % 12) + 12) % 12;
            tr = kThreadColors[ci][0];
            tg = kThreadColors[ci][1];
            tb = kThreadColors[ci][2];
        }
        DetailVectorAndRawImg::DrawLineBGRA(outInfo.bgraPixels, W, H, x0, y0, x1, y1, tr, tg, tb, 2);
    }
    outInfo.valid = true;
    return true;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
