#pragma once
// RawSensorDevelop.h — Raw sensor data to a picture: camera colour matrix, demosaic and tone mapping
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// ============================================================================
// 1. DNG / Camera Color Science: ColorMatrix1 (XYZ D50 -> Cam) -> Linear sRGB
// ============================================================================
inline bool BuildCameraToSrgbMatrix(
    const float colorMatrix1[9],
    bool hasCamCal, const float camCal1[9],
    const float wb[3],
    float outCamToSrgb[9])
{
    // Bradford-adapted sRGB (D65) -> CIE XYZ (D50) matrix (Adobe DNG 1.7 Spec)
    static constexpr double kSrgbToXyzD50[9] = {
        0.4360747, 0.3850649, 0.1430804,
        0.2225045, 0.7168786, 0.0606169,
        0.0139322, 0.0971045, 0.7141733
    };

    // cm = (hasCamCal ? camCal1 * colorMatrix1 : colorMatrix1)
    double cm[9];
    if (hasCamCal) {
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                cm[r * 3 + c] = static_cast<double>(camCal1[r * 3 + 0]) * colorMatrix1[0 * 3 + c] +
                                static_cast<double>(camCal1[r * 3 + 1]) * colorMatrix1[1 * 3 + c] +
                                static_cast<double>(camCal1[r * 3 + 2]) * colorMatrix1[2 * 3 + c];
            }
        }
    } else {
        for (int i = 0; i < 9; ++i) cm[i] = colorMatrix1[i];
    }

    // srgbToCam = cm * kSrgbToXyzD50 (maps linear sRGB -> un-white-balanced Camera RGB)
    // Since input to our matrix is ALREADY white-balanced by wb[0..2] (or we normalize each row so sRGB [1,1,1] -> [1,1,1]!),
    // normalizing each row of srgbToCam to sum to 1.0 ensures neutral gray [v, v, v] after WB stays exact neutral [v, v, v]!
    double srgbToCam[9];
    for (int r = 0; r < 3; ++r) {
        double rowSum = 0.0;
        for (int c = 0; c < 3; ++c) {
            srgbToCam[r * 3 + c] = cm[r * 3 + 0] * kSrgbToXyzD50[0 * 3 + c] +
                                   cm[r * 3 + 1] * kSrgbToXyzD50[1 * 3 + c] +
                                   cm[r * 3 + 2] * kSrgbToXyzD50[2 * 3 + c];
            rowSum += srgbToCam[r * 3 + c];
        }
        if (std::abs(rowSum) < 1e-7) return false;
        for (int c = 0; c < 3; ++c) srgbToCam[r * 3 + c] /= rowSum;
    }
    (void)wb;

    double det =
        srgbToCam[0] * (srgbToCam[4] * srgbToCam[8] - srgbToCam[5] * srgbToCam[7]) -
        srgbToCam[1] * (srgbToCam[3] * srgbToCam[8] - srgbToCam[5] * srgbToCam[6]) +
        srgbToCam[2] * (srgbToCam[3] * srgbToCam[7] - srgbToCam[4] * srgbToCam[6]);
    if (std::abs(det) < 1e-7) return false;

    double invDet = 1.0 / det;
    outCamToSrgb[0] = static_cast<float>( (srgbToCam[4] * srgbToCam[8] - srgbToCam[5] * srgbToCam[7]) * invDet);
    outCamToSrgb[1] = static_cast<float>(-(srgbToCam[1] * srgbToCam[8] - srgbToCam[2] * srgbToCam[7]) * invDet);
    outCamToSrgb[2] = static_cast<float>( (srgbToCam[1] * srgbToCam[5] - srgbToCam[2] * srgbToCam[4]) * invDet);
    outCamToSrgb[3] = static_cast<float>(-(srgbToCam[3] * srgbToCam[8] - srgbToCam[5] * srgbToCam[6]) * invDet);
    outCamToSrgb[4] = static_cast<float>( (srgbToCam[0] * srgbToCam[8] - srgbToCam[2] * srgbToCam[6]) * invDet);
    outCamToSrgb[5] = static_cast<float>(-(srgbToCam[0] * srgbToCam[5] - srgbToCam[2] * srgbToCam[3]) * invDet);
    outCamToSrgb[6] = static_cast<float>( (srgbToCam[3] * srgbToCam[7] - srgbToCam[4] * srgbToCam[6]) * invDet);
    outCamToSrgb[7] = static_cast<float>(-(srgbToCam[0] * srgbToCam[7] - srgbToCam[1] * srgbToCam[6]) * invDet);
    outCamToSrgb[8] = static_cast<float>( (srgbToCam[0] * srgbToCam[4] - srgbToCam[1] * srgbToCam[3]) * invDet);
    return true;
}

inline void DemosaicAndToneMapSensor(
    const std::vector<uint16_t>& fullSamples,
    uint32_t fullW, uint32_t fullH, uint16_t spp,
    uint16_t photometric, uint16_t nominalBps,
    uint16_t cfaRows, uint16_t cfaCols, const std::vector<uint8_t>& cfaPat,
    uint16_t blRows, uint16_t blCols, const std::vector<float>& blackLevels,
    float explicitWhiteLevel,
    bool hasNeutral, const float neutral[3],
    bool hasActiveArea, const uint32_t activeRect[4],
    uint16_t orientation,
    uint32_t origSensorW, uint32_t origSensorH,
    const std::wstring& fmtLabel,
    ExtendedImageInfo& outInfo,
    const float* optCamToSrgb = nullptr)
{
    uint32_t aTop = 0, aLeft = 0, aBot = fullH, aRight = fullW;
    if (hasActiveArea && activeRect[0] < activeRect[2] && activeRect[1] < activeRect[3] &&
        activeRect[2] <= fullH && activeRect[3] <= fullW)
    {
        aTop = activeRect[0]; aLeft = activeRect[1];
        aBot = activeRect[2]; aRight = activeRect[3];
    }
    uint32_t W = aRight - aLeft;
    uint32_t H = aBot - aTop;

    float whiteLevel = explicitWhiteLevel;
    if (whiteLevel <= 0.0f) {
        uint16_t maxSamp = 0;
        for (uint16_t v : fullSamples) maxSamp = std::max(maxSamp, v);
        if (nominalBps == 16 && maxSamp > 0 && maxSamp <= 16383) {
            if (maxSamp >= 512 && maxSamp <= 4095)       whiteLevel = 4095.0f;
            else if (maxSamp >= 2048 && maxSamp <= 16383) whiteLevel = 16383.0f;
            else                                         whiteLevel = 65535.0f;
        } else {
            whiteLevel = static_cast<float>((1u << std::clamp<uint16_t>(nominalBps, 1, 16)) - 1u);
        }
    }

    float wb[3] = { 1.0f, 1.0f, 1.0f };
    if (hasNeutral && neutral[0] > 1e-5f && neutral[1] > 1e-5f && neutral[2] > 1e-5f) {
        wb[0] = std::clamp(neutral[1] / neutral[0], 0.1f, 8.0f);
        wb[1] = 1.0f;
        wb[2] = std::clamp(neutral[1] / neutral[2], 0.1f, 8.0f);
    }

    const bool applySrgbCurve = (photometric == 32803 || photometric == 34892 || hasNeutral || !blackLevels.empty());
    const uint8_t* srgbLut = GetSrgbGammaLut16384();
    auto toOutByte = [&](float v) -> uint8_t {
        v = std::clamp(v, 0.0f, 1.0f);
        if (!applySrgbCurve) {
            return static_cast<uint8_t>(static_cast<int>(v * 255.0f + 0.5f));
        }
        return srgbLut[static_cast<int>(v * 16384.0f + 0.5f)];
    };

    std::vector<uint8_t> bgra(static_cast<size_t>(W) * H * 4);

    if (photometric == 32803 && spp == 1 && W >= 2 && H >= 2) {
        uint16_t pr = (cfaRows >= 1) ? cfaRows : 2;
        uint16_t pc = (cfaCols >= 1) ? cfaCols : 2;
        std::vector<uint8_t> pat = cfaPat;
        if (pat.size() < static_cast<size_t>(pr) * pc) {
            pr = 2; pc = 2;
            pat = { 0, 1, 1, 2 }; // Default RGGB
        }
        auto colorAt = [&](uint32_t x, uint32_t y) -> int {
            uint8_t c = pat[(y % pr) * pc + (x % pc)];
            if (c <= 2) return static_cast<int>(c);
            return static_cast<int>(c % 3u);
        };

        uint16_t br = (blRows >= 1) ? blRows : ((blackLevels.size() >= 4) ? 2 : 1);
        uint16_t bc = (blCols >= 1) ? blCols : ((blackLevels.size() >= 4) ? 2 : 1);
        auto blackAt = [&](uint32_t x, uint32_t y) -> float {
            if (blackLevels.empty()) return 0.0f;
            size_t idx = (y % br) * bc + (x % bc);
            return blackLevels[idx % blackLevels.size()];
        };

        // The levels and gains repeat every few rows: worked out once for each kind of row, not for each of the many millions of pixels
        struct RowLevels { std::vector<float> black, range, gain; };
        const uint32_t kinds = static_cast<uint32_t>(br) * pr;
        std::vector<RowLevels> rowKinds(kinds <= 64u ? kinds : 1u);
        std::vector<float> plane(static_cast<size_t>(W) * H);
        for (uint32_t y = 0; y < H; ++y) {
            RowLevels& levels = rowKinds[kinds <= 64u ? y % kinds : 0u];
            if (levels.black.empty() || kinds > 64u) {
                levels.black.resize(W);
                levels.range.resize(W);
                levels.gain.resize(W);
                for (uint32_t x = 0; x < W; ++x) {
                    levels.black[x] = blackAt(x, y);
                    levels.range[x] = std::max(1.0f, whiteLevel - levels.black[x]);
                    levels.gain[x] = wb[colorAt(x, y)];
                }
            }
            const uint16_t* raw = &fullSamples[static_cast<size_t>(aTop + y) * fullW + aLeft];
            const float* black = levels.black.data();
            const float* range = levels.range.data();
            const float* gain = levels.gain.data();
            float* to = &plane[static_cast<size_t>(y) * W];
            for (uint32_t x = 0; x < W; ++x) {
                to[x] = std::clamp(((static_cast<float>(raw[x]) - black[x]) / range[x]) * gain[x], 0.0f, 1.0f);
            }
        }

        bool isBayer2x2 = (pr == 2 && pc == 2);
        if (isBayer2x2) {
            int cnt[3] = {};
            for (int k = 0; k < 4; ++k) if (pat[k] <= 2) ++cnt[pat[k]];
            if (cnt[0] != 1 || cnt[1] != 2 || cnt[2] != 1) isBayer2x2 = false;
        }

        auto developRow = [&](uint32_t y) {
            const uint32_t y0 = (y > 0) ? (y - 1u) : (y + 1u < H ? 1u : 0u);
            const uint32_t y1 = (y + 1u < H) ? (y + 1u) : (y > 0 ? y - 1u : 0u);
            const float* up = &plane[static_cast<size_t>(y0) * W];
            const float* mid = &plane[static_cast<size_t>(y) * W];
            const float* down = &plane[static_cast<size_t>(y1) * W];
            uint8_t* out = &bgra[static_cast<size_t>(y) * W * 4];
            auto put = [&](uint32_t x, float r, float g, float b) {
                if (optCamToSrgb) {
                    const float sr = optCamToSrgb[0] * r + optCamToSrgb[1] * g + optCamToSrgb[2] * b;
                    const float sg = optCamToSrgb[3] * r + optCamToSrgb[4] * g + optCamToSrgb[5] * b;
                    const float sb = optCamToSrgb[6] * r + optCamToSrgb[7] * g + optCamToSrgb[8] * b;
                    r = sr; g = sg; b = sb;
                }
                uint8_t* px = out + static_cast<size_t>(x) * 4;
                px[0] = toOutByte(b);
                px[1] = toOutByte(g);
                px[2] = toOutByte(r);
                px[3] = 255;
            };
            if (isBayer2x2) {
                for (uint32_t first = 0; first < 2u; ++first) { // the two colours of the row, one after the other
                    const int c = colorAt(first, y);
                    if (c == 1) {
                        const bool redBeside = colorAt(first ^ 1u, y) == 0;
                        for (uint32_t x = first; x < W; x += 2u) {
                            const uint32_t x0 = x > 0 ? x - 1u : 1u, x1 = x + 1u < W ? x + 1u : x - 1u;
                            const float h = 0.5f * (mid[x0] + mid[x1]);
                            const float v = 0.5f * (up[x] + down[x]);
                            put(x, redBeside ? h : v, mid[x], redBeside ? v : h);
                        }
                    } else {
                        for (uint32_t x = first; x < W; x += 2u) {
                            const uint32_t x0 = x > 0 ? x - 1u : 1u, x1 = x + 1u < W ? x + 1u : x - 1u;
                            const float gL = mid[x0], gR = mid[x1], gU = up[x], gD = down[x];
                            const float gradH = std::abs(gL - gR), gradV = std::abs(gU - gD);
                            float g = 0.25f * (gL + gR + gU + gD);
                            if (gradH * 1.5f < gradV)      g = 0.5f * (gL + gR);
                            else if (gradV * 1.5f < gradH) g = 0.5f * (gU + gD);
                            const float diag = 0.25f * (up[x0] + up[x1] + down[x0] + down[x1]);
                            put(x, c == 0 ? mid[x] : diag, g, c == 0 ? diag : mid[x]);
                        }
                    }
                }
                return;
            }
            // Every other pattern (the 6x6 of Fujifilm): the 25 pixels around, near ones for more
            const float* rows[5];
            uint32_t rowOf[5];
            for (int dy = -2; dy <= 2; ++dy) {
                rowOf[dy + 2] = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(y) + dy, 0, static_cast<int>(H) - 1));
                rows[dy + 2] = &plane[static_cast<size_t>(rowOf[dy + 2]) * W];
            }
            struct Near { uint8_t colour[25]; };
            std::vector<Near> kindsOfColumn(pc);
            for (uint32_t k = 0; k < pc; ++k)
                for (int i = 0; i < 25; ++i)
                    kindsOfColumn[k].colour[i] = static_cast<uint8_t>(colorAt(k + pc * 2u + static_cast<uint32_t>(i % 5) - 2u, rowOf[i / 5]));
            for (uint32_t x = 0; x < W; ++x) {
                const bool edge = x < 2u || x + 2u >= W;
                const Near& near5 = kindsOfColumn[x % pc];
                float sum[3] = {}, wt[3] = {};
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const uint32_t nx = edge ? static_cast<uint32_t>(std::clamp<int>(static_cast<int>(x) + dx, 0, static_cast<int>(W) - 1)) : x + static_cast<uint32_t>(dx);
                        const int nc = edge ? colorAt(nx, rowOf[dy + 2]) : near5.colour[(dy + 2) * 5 + dx + 2];
                        static constexpr float kWeight[5] = { 4.0f, 1.0f, 1.0f / 2.0f, 1.0f / 3.0f, 1.0f / 4.0f };
                        const float wgt = kWeight[std::abs(dx) + std::abs(dy)];
                        sum[nc] += rows[dy + 2][nx] * wgt;
                        wt[nc] += wgt;
                    }
                }
                const float r = (wt[0] > 0.0f) ? (sum[0] / wt[0]) : 0.0f;
                const float g = (wt[1] > 0.0f) ? (sum[1] / wt[1]) : r;
                const float b = (wt[2] > 0.0f) ? (sum[2] / wt[2]) : r;
                put(x, r, g, b);
            }
        };
        for (uint32_t y = 0; y < H; ++y) developRow(y);
    } else if (spp >= 3) {
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                size_t si = (static_cast<size_t>(aTop + y) * fullW + (aLeft + x)) * spp;
                float bl0 = (blackLevels.size() >= 1) ? blackLevels[0] : 0.0f;
                float bl1 = (blackLevels.size() >= 2) ? blackLevels[1] : bl0;
                float bl2 = (blackLevels.size() >= 3) ? blackLevels[2] : bl0;
                float r = ((static_cast<float>(fullSamples[si + 0]) - bl0) / std::max(1.0f, whiteLevel - bl0)) * wb[0];
                float g = ((static_cast<float>(fullSamples[si + 1]) - bl1) / std::max(1.0f, whiteLevel - bl1)) * wb[1];
                float b = ((static_cast<float>(fullSamples[si + 2]) - bl2) / std::max(1.0f, whiteLevel - bl2)) * wb[2];
                if (optCamToSrgb) {
                    float sr = optCamToSrgb[0] * r + optCamToSrgb[1] * g + optCamToSrgb[2] * b;
                    float sg = optCamToSrgb[3] * r + optCamToSrgb[4] * g + optCamToSrgb[5] * b;
                    float sb = optCamToSrgb[6] * r + optCamToSrgb[7] * g + optCamToSrgb[8] * b;
                    r = sr; g = sg; b = sb;
                }
                size_t di = (static_cast<size_t>(y) * W + x) * 4;
                bgra[di + 0] = toOutByte(b);
                bgra[di + 1] = toOutByte(g);
                bgra[di + 2] = toOutByte(r);
                bgra[di + 3] = 255;
            }
        }
    } else {
        float bl = blackLevels.empty() ? 0.0f : blackLevels[0];
        float denom = std::max(1.0f, whiteLevel - bl);
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                size_t si = (static_cast<size_t>(aTop + y) * fullW + (aLeft + x)) * std::max<uint16_t>(1, spp);
                float v = (static_cast<float>(fullSamples[si]) - bl) / denom;
                if (photometric == 0) v = 1.0f - v; // WhiteIsZero
                uint8_t outV = toOutByte(v);
                size_t di = (static_cast<size_t>(y) * W + x) * 4;
                bgra[di + 0] = outV;
                bgra[di + 1] = outV;
                bgra[di + 2] = outV;
                bgra[di + 3] = 255;
            }
        }
    }

    ApplyExifOrientationBGRA(orientation, W, H, bgra);

    outInfo.width = W;
    outInfo.height = H;
    uint32_t ow = (origSensorW > 0) ? origSensorW : W;
    uint32_t oh = (origSensorH > 0) ? origSensorH : H;
    if (orientation >= 5 && orientation <= 8) std::swap(ow, oh);
    outInfo.origWidth = ow;
    outInfo.origHeight = oh;
    outInfo.channels = 4;
    outInfo.bitsPerChannel = std::clamp<uint32_t>(nominalBps, 8u, 16u);
    outInfo.formatName = fmtLabel;
    outInfo.bgraPixels = std::move(bgra);
    outInfo.valid = true;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
