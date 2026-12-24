#pragma once
// ColorLutCommon.h — The test card a colour look-up table is shown on
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailColorLut {

    struct Rgb { float r, g, b; };

inline bool RenderColorLutTestCard(
    const std::vector<Rgb>& table,
    bool use3d, int size3d, bool use1d, int size1d, bool is3dl,
    const float dmin[3], const float dmax[3],
    const std::wstring& name,
    ExtendedImageInfo& outInfo)
{
    auto at3 = [&](int r, int g, int b) -> const Rgb& {
        size_t n = static_cast<size_t>(size3d);
        size_t idx = is3dl ? ((static_cast<size_t>(r) * n + g) * n + b)   // blue fastest
                           : ((static_cast<size_t>(b) * n + g) * n + r);  // red fastest
        return table[idx];
    };
    auto lerp = [](const Rgb& a, const Rgb& b, float t) {
        return Rgb{ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
    };
    // Input colour (0..1) -> output colour, trilinear (3D) or per-channel linear (1D)
    auto apply = [&](float r, float g, float b) -> Rgb {
        float in[3] = { r, g, b };
        float t[3];
        int n = use3d ? size3d : size1d;
        for (int k = 0; k < 3; ++k) {
            float span = (dmax[k] - dmin[k]);
            float u = span > 1e-12f ? (in[k] - dmin[k]) / span : in[k];
            t[k] = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(n - 1);
        }
        if (use1d) {
            Rgb outc{};
            float* dst[3] = { &outc.r, &outc.g, &outc.b };
            for (int k = 0; k < 3; ++k) {
                int i0 = std::min(static_cast<int>(t[k]), n - 2);
                float f = t[k] - static_cast<float>(i0);
                const Rgb& a = table[static_cast<size_t>(i0)];
                const Rgb& bb = table[static_cast<size_t>(i0 + 1)];
                float av = (k == 0) ? a.r : (k == 1) ? a.g : a.b;
                float bv = (k == 0) ? bb.r : (k == 1) ? bb.g : bb.b;
                *dst[k] = av + (bv - av) * f;
            }
            return outc;
        }
        int i[3];
        float f[3];
        for (int k = 0; k < 3; ++k) {
            i[k] = std::min(static_cast<int>(t[k]), n - 2);
            f[k] = t[k] - static_cast<float>(i[k]);
        }
        Rgb c00 = lerp(at3(i[0], i[1], i[2]), at3(i[0] + 1, i[1], i[2]), f[0]);
        Rgb c10 = lerp(at3(i[0], i[1] + 1, i[2]), at3(i[0] + 1, i[1] + 1, i[2]), f[0]);
        Rgb c01 = lerp(at3(i[0], i[1], i[2] + 1), at3(i[0] + 1, i[1], i[2] + 1), f[0]);
        Rgb c11 = lerp(at3(i[0], i[1] + 1, i[2] + 1), at3(i[0] + 1, i[1] + 1, i[2] + 1), f[0]);
        return lerp(lerp(c00, c10, f[1]), lerp(c01, c11, f[1]), f[2]);
    };

    // Before | after: the same test card (hue sweep, falling brightness, grey ramp at the bottom) on both halves
    const uint32_t w = 256, h = 160, half = w / 2;
    outInfo.width = w;
    outInfo.height = h;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = 8;
    outInfo.formatName = name;
    outInfo.bgraPixels.assign(static_cast<size_t>(w) * h * 4, 0);
    for (uint32_t y = 0; y < h; ++y) {
        float v = static_cast<float>(y) / static_cast<float>(h - 1);
        for (uint32_t x = 0; x < w; ++x) {
            float u = static_cast<float>(x % half) / static_cast<float>(half - 1);
            float r, g, b;
            if (v < 0.8f) {
                // HSV with s = 1, value falling from 1 to 0.3 down the card
                float hh = u * 6.0f, val = 1.0f - (v / 0.8f) * 0.7f;
                float xx = 1.0f - std::fabs(std::fmod(hh, 2.0f) - 1.0f);
                float rr = 0, gg = 0, bb = 0;
                if (hh < 1) { rr = 1; gg = xx; } else if (hh < 2) { rr = xx; gg = 1; } else if (hh < 3) { gg = 1; bb = xx; }
                else if (hh < 4) { gg = xx; bb = 1; } else if (hh < 5) { rr = xx; bb = 1; } else { rr = 1; bb = xx; }
                r = rr * val; g = gg * val; b = bb * val;
            } else {
                r = g = b = u; // grey ramp
            }
            if (x >= half) {
                Rgb o = apply(r, g, b);
                r = o.r; g = o.g; b = o.b;
            }
            uint8_t* dst = &outInfo.bgraPixels[(static_cast<size_t>(y) * w + x) * 4];
            dst[0] = static_cast<uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f + 0.5f);
            dst[1] = static_cast<uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f + 0.5f);
            dst[2] = static_cast<uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f + 0.5f);
            dst[3] = 255;
        }
    }
    DetailLayeredAndHdrImg::DrawBitmapText5x7(outInfo.bgraPixels, w, h, 6, 6, "ORIGINAL", 1, 255, 255, 255);
    DetailLayeredAndHdrImg::DrawBitmapText5x7(outInfo.bgraPixels, w, h, half + 6, 6, "LUT APPLIED", 1, 255, 255, 120);
    outInfo.valid = true;
    return true;
}

} // namespace DetailColorLut

} // namespace Formats
