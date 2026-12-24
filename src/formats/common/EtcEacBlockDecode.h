#pragma once
// EtcEacBlockDecode.h — ETC1, ETC2 (with punch-through alpha) and EAC block decoders
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// Decodes an 8-byte ETC1 or ETC2 RGB8 block into 16 RGBA8 pixels (row-major 4x4).
inline void DecodeETC2RgbBlock(const uint8_t* ptr, uint8_t outRgba[64], bool allowEtc2Modes) {
    static const int kEtcMod[8][4] = {
        { 2, 8, -2, -8 }, { 5, 17, -5, -17 }, { 9, 29, -9, -29 }, { 13, 42, -13, -42 },
        { 18, 60, -18, -60 }, { 24, 80, -24, -80 }, { 33, 106, -33, -106 }, { 47, 183, -47, -183 }
    };
    static const int kEtc2Dist[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };

    bool diffBit = (ptr[3] & 2) != 0;
    bool flipBit = (ptr[3] & 1) != 0;
    uint16_t msb = ReadU16BE(ptr + 4);
    uint16_t lsb = ReadU16BE(ptr + 6);

    if (diffBit && allowEtc2Modes) {
        auto s3 = [](int v) { return (v >= 4) ? (v - 8) : v; };
        int sumR = ((ptr[0] >> 3) & 31) + s3(ptr[0] & 7);
        int sumG = ((ptr[1] >> 3) & 31) + s3(ptr[1] & 7);
        int sumB = ((ptr[2] >> 3) & 31) + s3(ptr[2] & 7);

        if (sumR < 0 || sumR > 31) {
            // ETC2 T-mode
            int r1 = (((ptr[0] >> 1) & 0xC) | (ptr[0] & 0x3)) * 17;
            int g1 = ((ptr[1] >> 4) & 0xF) * 17;
            int b1 = (ptr[1] & 0xF) * 17;
            int r2 = ((ptr[2] >> 4) & 0xF) * 17;
            int g2 = (ptr[2] & 0xF) * 17;
            int b2 = ((ptr[3] >> 4) & 0xF) * 17;
            int d  = kEtc2Dist[((ptr[3] >> 1) & 0x6) | (ptr[3] & 0x1)];
            int pr[4] = { r1, std::clamp(r2 + d, 0, 255), r2, std::clamp(r2 - d, 0, 255) };
            int pg[4] = { g1, std::clamp(g2 + d, 0, 255), g2, std::clamp(g2 - d, 0, 255) };
            int pb[4] = { b1, std::clamp(b2 + d, 0, 255), b2, std::clamp(b2 - d, 0, 255) };
            for (int py = 0; py < 4; ++py) {
                for (int px = 0; px < 4; ++px) {
                    int bitIdx = px * 4 + py;
                    int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
                    int di = (py * 4 + px) * 4;
                    outRgba[di + 0] = static_cast<uint8_t>(pr[idx]);
                    outRgba[di + 1] = static_cast<uint8_t>(pg[idx]);
                    outRgba[di + 2] = static_cast<uint8_t>(pb[idx]);
                    outRgba[di + 3] = 255;
                }
            }
            return;
        }
        if (sumG < 0 || sumG > 31) {
            // ETC2 H-mode
            int r1 = ((ptr[0] >> 3) & 0xF) * 17;
            int g1 = (((ptr[0] & 0x7) << 1) | ((ptr[1] >> 4) & 1)) * 17;
            int b1 = ((ptr[1] & 0x8) | ((ptr[1] & 0x3) << 1) | ((ptr[2] >> 7) & 1)) * 17;
            int r2 = ((ptr[2] >> 3) & 0xF) * 17;
            int g2 = (((ptr[2] & 0x7) << 1) | ((ptr[3] >> 7) & 1)) * 17;
            int b2 = ((ptr[3] >> 3) & 0xF) * 17;
            uint32_t v1 = (static_cast<uint32_t>(r1) << 16) | (static_cast<uint32_t>(g1) << 8) | static_cast<uint32_t>(b1);
            uint32_t v2 = (static_cast<uint32_t>(r2) << 16) | (static_cast<uint32_t>(g2) << 8) | static_cast<uint32_t>(b2);
            int d = kEtc2Dist[(ptr[3] & 4) | ((ptr[3] & 1) << 1) | (v1 >= v2 ? 1 : 0)];
            int pr[4] = { std::clamp(r1 + d, 0, 255), std::clamp(r1 - d, 0, 255), std::clamp(r2 + d, 0, 255), std::clamp(r2 - d, 0, 255) };
            int pg[4] = { std::clamp(g1 + d, 0, 255), std::clamp(g1 - d, 0, 255), std::clamp(g2 + d, 0, 255), std::clamp(g2 - d, 0, 255) };
            int pb[4] = { std::clamp(b1 + d, 0, 255), std::clamp(b1 - d, 0, 255), std::clamp(b2 + d, 0, 255), std::clamp(b2 - d, 0, 255) };
            for (int py = 0; py < 4; ++py) {
                for (int px = 0; px < 4; ++px) {
                    int bitIdx = px * 4 + py;
                    int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
                    int di = (py * 4 + px) * 4;
                    outRgba[di + 0] = static_cast<uint8_t>(pr[idx]);
                    outRgba[di + 1] = static_cast<uint8_t>(pg[idx]);
                    outRgba[di + 2] = static_cast<uint8_t>(pb[idx]);
                    outRgba[di + 3] = 255;
                }
            }
            return;
        }
        if (sumB < 0 || sumB > 31) {
            // ETC2 Planar mode
            uint64_t u = ReadU64BE(ptr);
            auto exp6 = [](uint64_t v) { int x = static_cast<int>(v & 0x3Fu); return (x << 2) | (x >> 4); };
            auto exp7 = [](uint64_t v) { int x = static_cast<int>(v & 0x7Fu); return (x << 1) | (x >> 6); };
            int ro = exp6(u >> 57);
            int go = exp7((((u >> 56) & 1u) << 6) | ((u >> 49) & 0x3Fu));
            int bo = exp6((((u >> 48) & 1u) << 5) | (((u >> 43) & 3u) << 3) | ((u >> 39) & 7u));
            int rh = exp6((((u >> 34) & 0x1Fu) << 1) | ((u >> 32) & 1u));
            int gh = exp7(u >> 25);
            int bh = exp6(u >> 19);
            int rv = exp6(u >> 13);
            int gv = exp7(u >> 6);
            int bv = exp6(u);
            for (int py = 0; py < 4; ++py) {
                for (int px = 0; px < 4; ++px) {
                    int di = (py * 4 + px) * 4;
                    outRgba[di + 0] = static_cast<uint8_t>(std::clamp((px * (rh - ro) + py * (rv - ro) + 4 * ro + 2) >> 2, 0, 255));
                    outRgba[di + 1] = static_cast<uint8_t>(std::clamp((px * (gh - go) + py * (gv - go) + 4 * go + 2) >> 2, 0, 255));
                    outRgba[di + 2] = static_cast<uint8_t>(std::clamp((px * (bh - bo) + py * (bv - bo) + 4 * bo + 2) >> 2, 0, 255));
                    outRgba[di + 3] = 255;
                }
            }
            return;
        }
    }

    int r1, g1, b1, r2, g2, b2;
    if (diffBit) {
        auto s3 = [](int v) { return (v >= 4) ? (v - 8) : v; };
        int br1 = (ptr[0] >> 3) & 31, bg1 = (ptr[1] >> 3) & 31, bb1 = (ptr[2] >> 3) & 31;
        int br2 = std::clamp(br1 + s3(ptr[0] & 7), 0, 31);
        int bg2 = std::clamp(bg1 + s3(ptr[1] & 7), 0, 31);
        int bb2 = std::clamp(bb1 + s3(ptr[2] & 7), 0, 31);
        r1 = (br1 << 3) | (br1 >> 2); g1 = (bg1 << 3) | (bg1 >> 2); b1 = (bb1 << 3) | (bb1 >> 2);
        r2 = (br2 << 3) | (br2 >> 2); g2 = (bg2 << 3) | (bg2 >> 2); b2 = (bb2 << 3) | (bb2 >> 2);
    } else {
        r1 = ((ptr[0] & 0xF0) | (ptr[0] >> 4)); r2 = ((ptr[0] & 0x0F) | ((ptr[0] & 0x0F) << 4));
        g1 = ((ptr[1] & 0xF0) | (ptr[1] >> 4)); g2 = ((ptr[1] & 0x0F) | ((ptr[1] & 0x0F) << 4));
        b1 = ((ptr[2] & 0xF0) | (ptr[2] >> 4)); b2 = ((ptr[2] & 0x0F) | ((ptr[2] & 0x0F) << 4));
    }
    int cw1 = (ptr[3] >> 5) & 7, cw2 = (ptr[3] >> 2) & 7;
    for (int py = 0; py < 4; ++py) {
        for (int px = 0; px < 4; ++px) {
            int bitIdx = px * 4 + py;
            int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
            bool sub2 = flipBit ? (py >= 2) : (px >= 2);
            int mod = kEtcMod[sub2 ? cw2 : cw1][idx];
            int di = (py * 4 + px) * 4;
            outRgba[di + 0] = static_cast<uint8_t>(std::clamp((sub2 ? r2 : r1) + mod, 0, 255));
            outRgba[di + 1] = static_cast<uint8_t>(std::clamp((sub2 ? g2 : g1) + mod, 0, 255));
            outRgba[di + 2] = static_cast<uint8_t>(std::clamp((sub2 ? b2 : b1) + mod, 0, 255));
            outRgba[di + 3] = 255;
        }
    }
}

inline void DecodeETC1Block(const uint8_t* block, uint8_t outRgba[64]) {
    DecodeETC2RgbBlock(block, outRgba, false);
}

inline void DecodeETC2Block(const uint8_t* block, uint8_t outRgba[64], bool hasEacAlpha) {
    if (!hasEacAlpha) {
        DecodeETC2RgbBlock(block, outRgba, true);
        return;
    }
    static const int kEacMod[16][8] = {
        {-3,-6,-9,-15,2,5,8,14}, {-3,-7,-10,-13,2,6,9,12}, {-2,-5,-8,-13,1,4,7,12}, {-2,-4,-6,-13,1,3,5,12},
        {-3,-6,-8,-12,2,5,7,11}, {-3,-7,-9,-11,2,6,8,10}, {-4,-7,-8,-11,3,6,7,10}, {-3,-5,-8,-11,2,4,7,10},
        {-2,-6,-8,-10,1,5,7,9},  {-2,-5,-8,-10,1,4,7,9},  {-2,-4,-8,-10,1,3,7,9},  {-2,-5,-7,-10,1,4,6,9},
        {-3,-4,-7,-10,2,3,6,9},  {-1,-2,-3,-10,0,1,2,9},  {-4,-6,-8,-9,3,5,7,8},   {-3,-5,-7,-9,2,4,6,8}
    };
    DecodeETC2RgbBlock(block + 8, outRgba, true);
    int base = block[0];
    int mult = (block[1] >> 4) & 0xF;
    int tbl  = block[1] & 0xF;
    uint64_t bits48 = 0;
    for (int i = 0; i < 6; ++i) bits48 = (bits48 << 8) | block[2 + i];
    for (int py = 0; py < 4; ++py) {
        for (int px = 0; px < 4; ++px) {
            int pixIdx = px * 4 + py;
            int code = static_cast<int>((bits48 >> (45 - 3 * pixIdx)) & 7u);
            int a = std::clamp(base + kEacMod[tbl][code] * mult, 0, 255);
            outRgba[(py * 4 + px) * 4 + 3] = static_cast<uint8_t>(a);
        }
    }
}

// Decodes an 8-byte ETC2 RGB8_PUNCHTHROUGH_ALPHA1 block (OpenGL ES 3.0 Appendix C.2.3).
inline void DecodeETC2RgbA1Block(const uint8_t* ptr, uint8_t outRgba[64]) {
    static const int kEtcMod[8][4] = {
        { 2, 8, -2, -8 }, { 5, 17, -5, -17 }, { 9, 29, -9, -29 }, { 13, 42, -13, -42 },
        { 18, 60, -18, -60 }, { 24, 80, -24, -80 }, { 33, 106, -33, -106 }, { 47, 183, -47, -183 }
    };
    static const int kEtc2Dist[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };

    const bool opaque  = (ptr[3] & 2) != 0;
    const bool flipBit = (ptr[3] & 1) != 0;
    const uint16_t msb = ReadU16BE(ptr + 4);
    const uint16_t lsb = ReadU16BE(ptr + 6);

    auto s3 = [](int v) { return (v >= 4) ? (v - 8) : v; };
    const int sumR = ((ptr[0] >> 3) & 31) + s3(ptr[0] & 7);
    const int sumG = ((ptr[1] >> 3) & 31) + s3(ptr[1] & 7);
    const int sumB = ((ptr[2] >> 3) & 31) + s3(ptr[2] & 7);

    if (sumR < 0 || sumR > 31) {
        // T-mode with punchthrough alpha
        int r1 = (((ptr[0] >> 1) & 0xC) | (ptr[0] & 0x3)) * 17;
        int g1 = ((ptr[1] >> 4) & 0xF) * 17;
        int b1 = (ptr[1] & 0xF) * 17;
        int r2 = ((ptr[2] >> 4) & 0xF) * 17;
        int g2 = (ptr[2] & 0xF) * 17;
        int b2 = ((ptr[3] >> 4) & 0xF) * 17;
        int d  = kEtc2Dist[((ptr[3] >> 1) & 0x6) | (ptr[3] & 0x1)];
        int pr[4] = { r1, std::clamp(r2 + d, 0, 255), r2, std::clamp(r2 - d, 0, 255) };
        int pg[4] = { g1, std::clamp(g2 + d, 0, 255), g2, std::clamp(g2 - d, 0, 255) };
        int pb[4] = { b1, std::clamp(b2 + d, 0, 255), b2, std::clamp(b2 - d, 0, 255) };
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int bitIdx = px * 4 + py;
                int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
                int di = (py * 4 + px) * 4;
                if (!opaque && idx == 2) {
                    outRgba[di + 0] = outRgba[di + 1] = outRgba[di + 2] = outRgba[di + 3] = 0;
                } else {
                    outRgba[di + 0] = static_cast<uint8_t>(pr[idx]);
                    outRgba[di + 1] = static_cast<uint8_t>(pg[idx]);
                    outRgba[di + 2] = static_cast<uint8_t>(pb[idx]);
                    outRgba[di + 3] = 255;
                }
            }
        }
        return;
    }
    if (sumG < 0 || sumG > 31) {
        // H-mode with punchthrough alpha
        int r1 = ((ptr[0] >> 3) & 0xF) * 17;
        int g1 = (((ptr[0] & 0x7) << 1) | ((ptr[1] >> 4) & 1)) * 17;
        int b1 = ((ptr[1] & 0x8) | ((ptr[1] & 0x3) << 1) | ((ptr[2] >> 7) & 1)) * 17;
        int r2 = ((ptr[2] >> 3) & 0xF) * 17;
        int g2 = (((ptr[2] & 0x7) << 1) | ((ptr[3] >> 7) & 1)) * 17;
        int b2 = ((ptr[3] >> 3) & 0xF) * 17;
        uint32_t v1 = (static_cast<uint32_t>(r1) << 16) | (static_cast<uint32_t>(g1) << 8) | static_cast<uint32_t>(b1);
        uint32_t v2 = (static_cast<uint32_t>(r2) << 16) | (static_cast<uint32_t>(g2) << 8) | static_cast<uint32_t>(b2);
        int d = kEtc2Dist[(ptr[3] & 4) | ((ptr[3] & 1) << 1) | (v1 >= v2 ? 1 : 0)];
        int pr[4] = { std::clamp(r1 + d, 0, 255), std::clamp(r1 - d, 0, 255), std::clamp(r2 + d, 0, 255), std::clamp(r2 - d, 0, 255) };
        int pg[4] = { std::clamp(g1 + d, 0, 255), std::clamp(g1 - d, 0, 255), std::clamp(g2 + d, 0, 255), std::clamp(g2 - d, 0, 255) };
        int pb[4] = { std::clamp(b1 + d, 0, 255), std::clamp(b1 - d, 0, 255), std::clamp(b2 + d, 0, 255), std::clamp(b2 - d, 0, 255) };
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int bitIdx = px * 4 + py;
                int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
                int di = (py * 4 + px) * 4;
                if (!opaque && idx == 2) {
                    outRgba[di + 0] = outRgba[di + 1] = outRgba[di + 2] = outRgba[di + 3] = 0;
                } else {
                    outRgba[di + 0] = static_cast<uint8_t>(pr[idx]);
                    outRgba[di + 1] = static_cast<uint8_t>(pg[idx]);
                    outRgba[di + 2] = static_cast<uint8_t>(pb[idx]);
                    outRgba[di + 3] = 255;
                }
            }
        }
        return;
    }
    if (sumB < 0 || sumB > 31) {
        // Planar mode (always opaque per OpenGL ES 3.0 Appendix C.2.3)
        uint64_t u = ReadU64BE(ptr);
        auto exp6 = [](uint64_t v) { int x = static_cast<int>(v & 0x3Fu); return (x << 2) | (x >> 4); };
        auto exp7 = [](uint64_t v) { int x = static_cast<int>(v & 0x7Fu); return (x << 1) | (x >> 6); };
        int ro = exp6(u >> 57);
        int go = exp7((((u >> 56) & 1u) << 6) | ((u >> 49) & 0x3Fu));
        int bo = exp6((((u >> 48) & 1u) << 5) | (((u >> 43) & 3u) << 3) | ((u >> 39) & 7u));
        int rh = exp6((((u >> 34) & 0x1Fu) << 1) | ((u >> 32) & 1u));
        int gh = exp7(u >> 25);
        int bh = exp6(u >> 19);
        int rv = exp6(u >> 13);
        int gv = exp7(u >> 6);
        int bv = exp6(u);
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int di = (py * 4 + px) * 4;
                outRgba[di + 0] = static_cast<uint8_t>(std::clamp((px * (rh - ro) + py * (rv - ro) + 4 * ro + 2) >> 2, 0, 255));
                outRgba[di + 1] = static_cast<uint8_t>(std::clamp((px * (gh - go) + py * (gv - go) + 4 * go + 2) >> 2, 0, 255));
                outRgba[di + 2] = static_cast<uint8_t>(std::clamp((px * (bh - bo) + py * (bv - bo) + 4 * bo + 2) >> 2, 0, 255));
                outRgba[di + 3] = 255;
            }
        }
        return;
    }

    int br1 = (ptr[0] >> 3) & 31, bg1 = (ptr[1] >> 3) & 31, bb1 = (ptr[2] >> 3) & 31;
    int br2 = std::clamp(br1 + s3(ptr[0] & 7), 0, 31);
    int bg2 = std::clamp(bg1 + s3(ptr[1] & 7), 0, 31);
    int bb2 = std::clamp(bb1 + s3(ptr[2] & 7), 0, 31);
    int r1 = (br1 << 3) | (br1 >> 2), g1 = (bg1 << 3) | (bg1 >> 2), b1 = (bb1 << 3) | (bb1 >> 2);
    int r2 = (br2 << 3) | (br2 >> 2), g2 = (bg2 << 3) | (bg2 >> 2), b2 = (bb2 << 3) | (bb2 >> 2);
    int cw1 = (ptr[3] >> 5) & 7, cw2 = (ptr[3] >> 2) & 7;
    for (int py = 0; py < 4; ++py) {
        for (int px = 0; px < 4; ++px) {
            int bitIdx = px * 4 + py;
            int idx = (((msb >> bitIdx) & 1) << 1) | ((lsb >> bitIdx) & 1);
            bool sub2 = flipBit ? (py >= 2) : (px >= 2);
            int cw = sub2 ? cw2 : cw1;
            int di = (py * 4 + px) * 4;
            if (!opaque && idx == 2) {
                outRgba[di + 0] = outRgba[di + 1] = outRgba[di + 2] = outRgba[di + 3] = 0;
            } else {
                int mod = (!opaque && idx == 0) ? 0 : kEtcMod[cw][idx];
                outRgba[di + 0] = static_cast<uint8_t>(std::clamp((sub2 ? r2 : r1) + mod, 0, 255));
                outRgba[di + 1] = static_cast<uint8_t>(std::clamp((sub2 ? g2 : g1) + mod, 0, 255));
                outRgba[di + 2] = static_cast<uint8_t>(std::clamp((sub2 ? b2 : b1) + mod, 0, 255));
                outRgba[di + 3] = 255;
            }
        }
    }
}

// Decodes an 8-byte 11-bit EAC single-channel block (OpenGL ES 3.0 Appendix C.2.4 / C.2.5) into 16 8-bit values.
inline void DecodeEacChannel11(const uint8_t* block, bool isSigned, uint8_t outCh8[16]) {
    static const int kEacMod[16][8] = {
        {-3,-6,-9,-15,2,5,8,14}, {-3,-7,-10,-13,2,6,9,12}, {-2,-5,-8,-13,1,4,7,12}, {-2,-4,-6,-13,1,3,5,12},
        {-3,-6,-8,-12,2,5,7,11}, {-3,-7,-9,-11,2,6,8,10}, {-4,-7,-8,-11,3,6,7,10}, {-3,-5,-8,-11,2,4,7,10},
        {-2,-6,-8,-10,1,5,7,9},  {-2,-5,-8,-10,1,4,7,9},  {-2,-4,-8,-10,1,3,7,9},  {-2,-5,-7,-10,1,4,6,9},
        {-3,-4,-7,-10,2,3,6,9},  {-1,-2,-3,-10,0,1,2,9},  {-4,-6,-8,-9,3,5,7,8},   {-3,-5,-7,-9,2,4,6,8}
    };
    const int mult = (block[1] >> 4) & 0xF;
    const int tbl  = block[1] & 0xF;
    uint64_t bits48 = 0;
    for (int i = 0; i < 6; ++i) bits48 = (bits48 << 8) | block[2 + i];

    if (!isSigned) {
        const int base = block[0];
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int pixIdx = px * 4 + py;
                int code = static_cast<int>((bits48 >> (45 - 3 * pixIdx)) & 7u);
                int mod = kEacMod[tbl][code];
                int val11 = (mult == 0)
                    ? std::clamp(base * 8 + 4 + mod, 0, 2047)
                    : std::clamp(base * 8 + 4 + mod * mult * 8, 0, 2047);
                outCh8[py * 4 + px] = static_cast<uint8_t>((val11 * 255 + 1023) / 2047);
            }
        }
    } else {
        int base = static_cast<int>(static_cast<int8_t>(block[0]));
        if (base == -128) base = -127;
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int pixIdx = px * 4 + py;
                int code = static_cast<int>((bits48 >> (45 - 3 * pixIdx)) & 7u);
                int mod = kEacMod[tbl][code];
                int val11 = (mult == 0)
                    ? std::clamp(base * 8 + mod, -1023, 1023)
                    : std::clamp(base * 8 + mod * mult * 8, -1023, 1023);
                outCh8[py * 4 + px] = static_cast<uint8_t>(((val11 + 1023) * 255 + 1023) / 2046);
            }
        }
    }
}

inline void DecodeEacR11Block(const uint8_t* block, bool isSigned, uint8_t outRgba[64]) {
    uint8_t r8[16];
    DecodeEacChannel11(block, isSigned, r8);
    for (int i = 0; i < 16; ++i) {
        outRgba[i * 4 + 0] = r8[i];
        outRgba[i * 4 + 1] = r8[i];
        outRgba[i * 4 + 2] = r8[i];
        outRgba[i * 4 + 3] = 255;
    }
}

inline void DecodeEacRG11Block(const uint8_t* block, bool isSigned, uint8_t outRgba[64]) {
    uint8_t r8[16], g8[16];
    DecodeEacChannel11(block, isSigned, r8);
    DecodeEacChannel11(block + 8, isSigned, g8);
    for (int i = 0; i < 16; ++i) {
        outRgba[i * 4 + 0] = r8[i];
        outRgba[i * 4 + 1] = g8[i];
        outRgba[i * 4 + 2] = 0;
        outRgba[i * 4 + 3] = 255;
    }
}

inline void BlitBlock4x4RgbaToPremulBgra(
    const uint8_t blockRgba[64],
    uint32_t bx,
    uint32_t by,
    uint32_t imgW,
    uint32_t imgH,
    std::vector<uint8_t>& dstBgra)
{
    for (uint32_t py = 0; py < 4; ++py) {
        uint32_t dy = by * 4 + py;
        if (dy >= imgH) continue;
        for (uint32_t px = 0; px < 4; ++px) {
            uint32_t dx = bx * 4 + px;
            if (dx >= imgW) continue;
            const uint8_t* s = &blockRgba[(py * 4 + px) * 4];
            WritePremulBGRA(&dstBgra[(static_cast<size_t>(dy) * imgW + dx) * 4], s[0], s[1], s[2], s[3]);
        }
    }
}

} // namespace GpuTex
