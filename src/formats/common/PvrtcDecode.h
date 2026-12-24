#pragma once
// PvrtcDecode.h — PowerVR PVRTC 2 and 4 bits a pixel
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// ============================================================================
// PowerVR PVRTC 2bpp & 4bpp Shared Surface Decoder (used by Pvr.h & VitaGxt.h)
// ============================================================================
inline uint32_t PvrtcTwiddleIndex(uint32_t x, uint32_t y, uint32_t wordsX, uint32_t wordsY) {
    bool pow2 = ((wordsX & (wordsX - 1u)) == 0) && ((wordsY & (wordsY - 1u)) == 0);
    if (!pow2) return y * wordsX + x;

    uint32_t minDim = std::min(wordsX, wordsY);
    uint32_t idx = 0;
    uint32_t shift = 0;
    for (uint32_t bit = 1; bit < minDim; bit <<= 1) {
        if (y & bit) idx |= (1u << shift);
        ++shift;
        if (x & bit) idx |= (1u << shift);
        ++shift;
    }
    if (wordsX > wordsY) {
        idx |= ((x / minDim) << shift);
    } else if (wordsY > wordsX) {
        idx |= ((y / minDim) << shift);
    }
    return idx;
}

inline bool DecodePvrtcSurface(
    const uint8_t* src,
    size_t availBytes,
    uint32_t w,
    uint32_t h,
    bool is2bpp,
    bool opaqueOnly,
    std::vector<uint8_t>& outBgra)
{
    if (!src || w == 0 || h == 0 || w > 16384u || h > 16384u) return false;
    uint32_t blockW = is2bpp ? 8u : 4u;
    uint32_t blockH = 4u;
    uint32_t rawWordsX = (w + blockW - 1u) / blockW;
    uint32_t rawWordsY = (h + blockH - 1u) / blockH;
    uint32_t stdWordsX = std::max(2u, rawWordsX);
    uint32_t stdWordsY = std::max(2u, rawWordsY);

    uint32_t wordsX = stdWordsX;
    uint32_t wordsY = stdWordsY;
    if (availBytes < static_cast<size_t>(stdWordsX) * stdWordsY * 8u) {
        if (availBytes >= static_cast<size_t>(rawWordsX) * rawWordsY * 8u) {
            wordsX = rawWordsX;
            wordsY = rawWordsY;
        } else {
            return false;
        }
    }

    struct WordInfo {
        uint32_t modData;
        bool modMode;
        int a[4];
        int b[4];
    };

    size_t numWords = static_cast<size_t>(wordsX) * wordsY;
    std::vector<WordInfo> grid(numWords);
    auto exp3 = [](uint32_t v) { v &= 7u;  return static_cast<int>((v << 5) | (v << 2) | (v >> 1)); };
    auto exp4 = [](uint32_t v) { v &= 15u; return static_cast<int>((v << 4) | v); };
    auto exp5 = [](uint32_t v) { v &= 31u; return static_cast<int>((v << 3) | (v >> 2)); };

    for (uint32_t wy = 0; wy < wordsY; ++wy) {
        for (uint32_t wx = 0; wx < wordsX; ++wx) {
            uint32_t tidx = PvrtcTwiddleIndex(wx, wy, wordsX, wordsY);
            if (tidx >= numWords) tidx = wy * wordsX + wx;
            const uint8_t* wp = src + static_cast<size_t>(tidx) * 8u;
            uint32_t mod = ::Explorer2::ByteIO::RdU32LE(wp);
            uint32_t col = ::Explorer2::ByteIO::RdU32LE(wp + 4);

            WordInfo wi = {};
            wi.modData = mod;
            wi.modMode = (col & 1u) != 0;

            if ((col >> 15) & 1u) {
                wi.a[0] = exp5(col >> 10);
                wi.a[1] = exp5(col >> 5);
                wi.a[2] = exp4(col >> 1);
                wi.a[3] = 255;
            } else {
                wi.a[3] = exp3(col >> 12);
                wi.a[0] = exp4(col >> 8);
                wi.a[1] = exp4(col >> 4);
                wi.a[2] = exp3(col >> 1);
            }

            if ((col >> 31) & 1u) {
                wi.b[0] = exp5(col >> 26);
                wi.b[1] = exp5(col >> 21);
                wi.b[2] = exp5(col >> 16);
                wi.b[3] = 255;
            } else {
                wi.b[3] = exp3(col >> 28);
                wi.b[0] = exp4(col >> 24);
                wi.b[1] = exp4(col >> 20);
                wi.b[2] = exp4(col >> 16);
            }

            if (opaqueOnly) {
                wi.a[3] = 255;
                wi.b[3] = 255;
            }
            grid[static_cast<size_t>(wy) * wordsX + wx] = wi;
        }
    }

    uint32_t wrapW = wordsX * blockW;
    uint32_t wrapH = wordsY * blockH;
    outBgra.resize(static_cast<size_t>(w) * h * 4u);

    auto modWeight2bpp = [&](uint32_t px, uint32_t py) -> int {
        uint32_t wx = (px / 8u) % wordsX;
        uint32_t wy = (py / 4u) % wordsY;
        uint32_t lx = px % 8u;
        uint32_t ly = py % 4u;
        const WordInfo& wi = grid[static_cast<size_t>(wy) * wordsX + wx];
        if (!wi.modMode) {
            return ((wi.modData >> (ly * 8u + lx)) & 1u) ? 8 : 0;
        }
        static const int kLut[4] = { 0, 3, 5, 8 };
        auto directAt = [&](uint32_t sx, uint32_t sy) -> int {
            uint32_t swx = (sx / 8u) % wordsX;
            uint32_t swy = (sy / 4u) % wordsY;
            uint32_t slx = sx % 8u;
            uint32_t sly = sy % 4u;
            const WordInfo& swi = grid[static_cast<size_t>(swy) * wordsX + swx];
            if (!swi.modMode) return ((swi.modData >> (sly * 8u + slx)) & 1u) ? 8 : 0;
            uint32_t bitPos = (sly * 4u + (slx >> 1)) * 2u;
            return kLut[(swi.modData >> bitPos) & 3u];
        };
        if (((lx ^ ly) & 1u) == 0) return directAt(px, py);
        uint32_t xm = (px + wrapW - 1u) % wrapW;
        uint32_t xp = (px + 1u) % wrapW;
        uint32_t ym = (py + wrapH - 1u) % wrapH;
        uint32_t yp = (py + 1u) % wrapH;
        return (directAt(xm, py) + directAt(xp, py) + directAt(px, ym) + directAt(px, yp) + 2) / 4;
    };

    for (uint32_t y = 0; y < h; ++y) {
        uint32_t sy = (y + wrapH - blockH / 2u) % wrapH;
        uint32_t by0 = (sy / blockH) % wordsY;
        uint32_t by1 = (by0 + 1u) % wordsY;
        int fy = static_cast<int>(sy % blockH);
        int wy1 = fy, wy0 = static_cast<int>(blockH) - fy;

        for (uint32_t x = 0; x < w; ++x) {
            uint32_t sx = (x + wrapW - blockW / 2u) % wrapW;
            uint32_t bx0 = (sx / blockW) % wordsX;
            uint32_t bx1 = (bx0 + 1u) % wordsX;
            int fx = static_cast<int>(sx % blockW);
            int wx1 = fx, wx0 = static_cast<int>(blockW) - fx;

            const WordInfo& w00 = grid[static_cast<size_t>(by0) * wordsX + bx0];
            const WordInfo& w10 = grid[static_cast<size_t>(by0) * wordsX + bx1];
            const WordInfo& w01 = grid[static_cast<size_t>(by1) * wordsX + bx0];
            const WordInfo& w11 = grid[static_cast<size_t>(by1) * wordsX + bx1];

            int denom = static_cast<int>(blockW * blockH);
            int ca[4], cb[4];
            for (int c = 0; c < 4; ++c) {
                ca[c] = (w00.a[c] * wx0 * wy0 + w10.a[c] * wx1 * wy0 + w01.a[c] * wx0 * wy1 + w11.a[c] * wx1 * wy1 + denom / 2) / denom;
                cb[c] = (w00.b[c] * wx0 * wy0 + w10.b[c] * wx1 * wy0 + w01.b[c] * wx0 * wy1 + w11.b[c] * wx1 * wy1 + denom / 2) / denom;
            }

            int mw = 0;
            bool punchZeroAlpha = false;
            if (!is2bpp) {
                const WordInfo& cur = grid[static_cast<size_t>((y / 4u) % wordsY) * wordsX + ((x / 4u) % wordsX)];
                uint32_t code = (cur.modData >> (2u * ((y % 4u) * 4u + (x % 4u)))) & 3u;
                if (!cur.modMode) {
                    static const int kLut0[4] = { 0, 3, 5, 8 };
                    mw = kLut0[code];
                } else {
                    static const int kLut1[4] = { 0, 4, 4, 8 };
                    mw = kLut1[code];
                    if (code == 2 && !opaqueOnly) punchZeroAlpha = true;
                }
            } else {
                mw = modWeight2bpp(x, y);
            }

            uint8_t r = static_cast<uint8_t>(std::clamp((ca[0] * (8 - mw) + cb[0] * mw + 4) / 8, 0, 255));
            uint8_t g = static_cast<uint8_t>(std::clamp((ca[1] * (8 - mw) + cb[1] * mw + 4) / 8, 0, 255));
            uint8_t b = static_cast<uint8_t>(std::clamp((ca[2] * (8 - mw) + cb[2] * mw + 4) / 8, 0, 255));
            uint8_t a = punchZeroAlpha ? 0 : static_cast<uint8_t>(std::clamp((ca[3] * (8 - mw) + cb[3] * mw + 4) / 8, 0, 255));
            WritePremulBGRA(&outBgra[(static_cast<size_t>(y) * w + x) * 4], r, g, b, a);
        }
    }
    return true;
}

} // namespace GpuTex
