#pragma once
// Bc7BlockDecode.h — BC7 (BPTC) block decoder, all eight modes
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// Khronos / Direct3D BC7 (BPTC UNORM) 16-byte block decoder supporting all 8 modes (0..7).
inline void DecodeBC7Block(const uint8_t* block, uint8_t outRgba[64]) {
    if (block[0] == 0) {
        std::memset(outRgba, 0, 64);
        return;
    }
    int mode = 0;
    while (mode < 8 && ((block[0] >> mode) & 1) == 0) ++mode;
    if (mode >= 8) {
        std::memset(outRgba, 0, 64);
        return;
    }

    struct ModeDesc {
        uint8_t subsets;
        uint8_t partBits;
        uint8_t rotBits;
        uint8_t idxModeBits;
        uint8_t colorBits;
        uint8_t alphaBits;
        uint8_t epPbits;     // 1 = per-endpoint P-bit, 2 = per-subset shared P-bit
        uint8_t idxBits0;
        uint8_t idxBits1;
    };
    static const ModeDesc kModes[8] = {
        { 3, 4, 0, 0, 4, 0, 1, 3, 0 }, // Mode 0
        { 2, 6, 0, 0, 6, 0, 2, 3, 0 }, // Mode 1
        { 3, 6, 0, 0, 5, 0, 0, 2, 0 }, // Mode 2
        { 2, 6, 0, 0, 7, 0, 1, 2, 0 }, // Mode 3
        { 1, 0, 2, 1, 5, 6, 0, 2, 3 }, // Mode 4
        { 1, 0, 2, 0, 7, 8, 0, 2, 2 }, // Mode 5
        { 1, 0, 0, 0, 7, 7, 1, 4, 0 }, // Mode 6
        { 2, 6, 0, 0, 5, 5, 1, 2, 0 }  // Mode 7
    };
    static const uint16_t kPart2[64] = {
        0xCCCC,0x8888,0xEEEE,0xECC8,0xC880,0xFEEC,0xFEC8,0xEC80,
        0xC800,0xFFEC,0xFE80,0xE800,0xFFE8,0xFF00,0xFFF0,0xF000,
        0xF710,0x008E,0x7100,0x08CE,0x008C,0x7310,0x3100,0x8CCE,
        0x088C,0x3110,0x6666,0x366C,0x17E8,0x0FF0,0x718E,0x399C,
        0xAAAA,0xF0F0,0x5A5A,0x33CC,0x3C3C,0x55AA,0x9696,0xA55A,
        0x73CE,0x13C8,0x324C,0x3BDC,0x6996,0xC33C,0x9966,0x0660,
        0x0272,0x04E4,0x4E40,0x2720,0xC936,0x936C,0x39C6,0x639C,
        0x9336,0x9CC6,0x817E,0xE718,0xCCF0,0x0FCC,0x7744,0xEE22
    };
    static const uint8_t kAnc2[64] = {
        15,15,15,15,15,15,15,15, 15,15,15,15,15,15,15,15,
        15, 2, 8, 2, 2, 8, 8,15,  2, 8, 2, 2, 8, 8, 2, 2,
        15,15, 6, 8, 2, 8,15,15,  2, 8, 2, 2, 2,15,15, 6,
         6, 2, 6, 8,15,15, 2, 2, 15,15,15,15,15, 2, 2,15
    };
    static const uint32_t kPart3[64] = {
        0xAA685050,0x6A5A5040,0x5A5A4200,0x5450A0A8,0xA5A50000,0xA0A05050,0x5555A0A0,0x5A5A5050,
        0xAA550000,0xAA555500,0xAAAA5500,0x90909090,0x94949494,0xA4A4A4A4,0xA9A59450,0x2A0A4250,
        0xA5945040,0x0A425054,0xA5A5A500,0x55A0A0A0,0xA8A85454,0x6A6A4040,0xA4A45000,0x1A1A0500,
        0x0050A4A4,0xAAA59090,0x14696914,0x69691400,0xA08585A0,0xAA821414,0x50A4A450,0x6A5A0200,
        0xA9A58000,0x5090A0A8,0xA8A09050,0x24242424,0x00AA5500,0x24924924,0x24499224,0x50A50A50,
        0x500AA550,0xAAAA4444,0x66660000,0xA5A0A5A0,0x50A050A0,0x69286928,0x44AAAA44,0x66666600,
        0xAA444444,0x54A854A8,0x95809580,0x96969600,0xA85454A8,0x80959580,0xAA141414,0x96960000,
        0xAAAA1414,0xA05050A0,0xA0A5A5A0,0x96000000,0x40804080,0xA9A8A9A8,0xAAAAAA44,0x2A4A5254
    };
    static const uint8_t kAnc3a[64] = {
         3, 3,15,15, 8, 3,15,15,  8, 8, 6, 6, 6, 5, 3, 3,
         3, 3, 8,15, 3, 3, 6,10,  5, 8, 8, 6, 8, 5,15,15,
         8,15, 3, 5, 6,10, 8,15, 15, 3,15, 5,15,15,15,15,
         3,15, 5, 5, 5, 8, 5,10,  5,10, 8,13,15,12, 3, 3
    };
    static const uint8_t kAnc3b[64] = {
        15, 8, 8, 3,15,15, 3, 8, 15,15,15,15,15,15,15, 8,
        15, 8,15, 3,15, 8,15, 8,  3,15, 6,10,15,15,10, 8,
        15, 3,15,10,10, 8, 9,10,  6,15, 8,15, 3, 6, 6, 8,
        15, 3,15,15,15,15,15,15, 15,15,15,15, 3,15,15, 8
    };
    static const uint8_t kW2[4]  = { 0, 21, 43, 64 };
    static const uint8_t kW3[8]  = { 0, 9, 18, 27, 37, 46, 55, 64 };
    static const uint8_t kW4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

    uint64_t lo = ReadU64LE(block);
    uint64_t hi = ReadU64LE(block + 8);
    int bitPos = mode + 1;
    auto rdBits = [&](int n) -> uint32_t {
        if (n <= 0 || bitPos >= 128) return 0;
        uint32_t out = 0;
        for (int i = 0; i < n && bitPos < 128; ++i, ++bitPos) {
            uint32_t bit = (bitPos < 64) ? static_cast<uint32_t>((lo >> bitPos) & 1u)
                                         : static_cast<uint32_t>((hi >> (bitPos - 64)) & 1u);
            out |= (bit << i);
        }
        return out;
    };

    const ModeDesc& md = kModes[mode];
    uint32_t part = rdBits(md.partBits);
    uint32_t rot  = rdBits(md.rotBits);
    uint32_t idxMode = rdBits(md.idxModeBits);

    int numEp = md.subsets * 2;
    uint8_t ep[6][4] = {};
    for (int c = 0; c < 3; ++c) {
        for (int e = 0; e < numEp; ++e) ep[e][c] = static_cast<uint8_t>(rdBits(md.colorBits));
    }
    if (md.alphaBits > 0) {
        for (int e = 0; e < numEp; ++e) ep[e][3] = static_cast<uint8_t>(rdBits(md.alphaBits));
    }
    uint8_t pbits[6] = {};
    if (md.epPbits == 1) {
        for (int e = 0; e < numEp; ++e) pbits[e] = static_cast<uint8_t>(rdBits(1));
    } else if (md.epPbits == 2) {
        for (int s = 0; s < md.subsets; ++s) {
            uint8_t pb = static_cast<uint8_t>(rdBits(1));
            pbits[s * 2 + 0] = pb;
            pbits[s * 2 + 1] = pb;
        }
    }

    int cPrec = md.colorBits + (md.epPbits ? 1 : 0);
    int aPrec = md.alphaBits + ((md.alphaBits > 0 && md.epPbits) ? 1 : 0);
    auto expandBits = [](uint32_t v, int prec) -> uint8_t {
        v <<= (8 - prec);
        return static_cast<uint8_t>(v | (v >> prec));
    };
    for (int e = 0; e < numEp; ++e) {
        for (int c = 0; c < 3; ++c) {
            uint32_t v = md.epPbits ? ((static_cast<uint32_t>(ep[e][c]) << 1) | pbits[e]) : ep[e][c];
            ep[e][c] = expandBits(v, cPrec);
        }
        if (md.alphaBits > 0) {
            uint32_t v = md.epPbits ? ((static_cast<uint32_t>(ep[e][3]) << 1) | pbits[e]) : ep[e][3];
            ep[e][3] = expandBits(v, aPrec);
        } else {
            ep[e][3] = 255;
        }
    }

    uint8_t subsetOf[16] = {};
    int anc1 = -1, anc2 = -1;
    if (md.subsets == 2) {
        for (int i = 0; i < 16; ++i) subsetOf[i] = static_cast<uint8_t>((kPart2[part & 63] >> i) & 1u);
        anc1 = kAnc2[part & 63];
    } else if (md.subsets == 3) {
        for (int i = 0; i < 16; ++i) subsetOf[i] = static_cast<uint8_t>((kPart3[part & 63] >> (2 * i)) & 3u);
        anc1 = kAnc3a[part & 63];
        anc2 = kAnc3b[part & 63];
    }

    uint8_t idx0[16] = {}, idx1[16] = {};
    for (int i = 0; i < 16; ++i) {
        bool isAnchor = (i == 0 || i == anc1 || i == anc2);
        idx0[i] = static_cast<uint8_t>(rdBits(md.idxBits0 - (isAnchor ? 1 : 0)));
    }
    if (md.idxBits1 > 0) {
        for (int i = 0; i < 16; ++i) {
            idx1[i] = static_cast<uint8_t>(rdBits(md.idxBits1 - (i == 0 ? 1 : 0)));
        }
    }

    auto weightOf = [&](uint8_t idx, uint8_t bits) -> uint8_t {
        if (bits == 2) return kW2[idx & 3];
        if (bits == 3) return kW3[idx & 7];
        return kW4[idx & 15];
    };

    for (int i = 0; i < 16; ++i) {
        int s = subsetOf[i];
        const uint8_t* e0 = ep[s * 2 + 0];
        const uint8_t* e1 = ep[s * 2 + 1];
        uint8_t wc = 0, wa = 0;
        if (md.idxBits1 == 0) {
            wc = wa = weightOf(idx0[i], md.idxBits0);
        } else if (idxMode == 0) {
            wc = weightOf(idx0[i], md.idxBits0);
            wa = weightOf(idx1[i], md.idxBits1);
        } else {
            wc = weightOf(idx1[i], md.idxBits1);
            wa = weightOf(idx0[i], md.idxBits0);
        }
        uint8_t ch[4];
        for (int c = 0; c < 3; ++c) {
            ch[c] = static_cast<uint8_t>(((64 - wc) * e0[c] + wc * e1[c] + 32) >> 6);
        }
        ch[3] = static_cast<uint8_t>(((64 - wa) * e0[3] + wa * e1[3] + 32) >> 6);
        if (rot == 1) std::swap(ch[3], ch[0]);
        else if (rot == 2) std::swap(ch[3], ch[1]);
        else if (rot == 3) std::swap(ch[3], ch[2]);
        outRgba[i * 4 + 0] = ch[0];
        outRgba[i * 4 + 1] = ch[1];
        outRgba[i * 4 + 2] = ch[2];
        outRgba[i * 4 + 3] = ch[3];
    }
}

inline void UnpackR11G11B10Float(uint32_t packed, float& r, float& g, float& b) {
    auto decFloat = [](uint32_t exp, uint32_t mant, int mantBits) -> float {
        if (exp == 0) {
            if (mant == 0) return 0.0f;
            return std::ldexp(static_cast<float>(mant) / static_cast<float>(1u << mantBits), -14);
        }
        if (exp == 31) {
            return (mant == 0) ? std::numeric_limits<float>::infinity() : 0.0f;
        }
        return std::ldexp(1.0f + static_cast<float>(mant) / static_cast<float>(1u << mantBits), static_cast<int>(exp) - 15);
    };
    r = decFloat((packed >> 6)  & 0x1Fu, packed & 0x3Fu, 6);
    g = decFloat((packed >> 17) & 0x1Fu, (packed >> 11) & 0x3Fu, 6);
    b = decFloat((packed >> 27) & 0x1Fu, (packed >> 22) & 0x1Fu, 5);
}

inline void UnpackRgb9E5(uint32_t packed, float& r, float& g, float& b) {
    int exp = static_cast<int>((packed >> 27) & 0x1Fu) - 15 - 9;
    float scale = std::ldexp(1.0f, exp);
    r = static_cast<float>(packed & 0x1FFu) * scale;
    g = static_cast<float>((packed >> 9) & 0x1FFu) * scale;
    b = static_cast<float>((packed >> 18) & 0x1FFu) * scale;
}

} // namespace GpuTex
