#pragma once
// Bc6hBlockDecode.h — BC6H (BPTC float, signed and unsigned) block decoder, all fourteen modes
// Part of GpuTextureCodecs.h, which includes it in order; not included on its own.

namespace GpuTex {

// Khronos / Direct3D 11 BC6H (BPTC_FLOAT UF16 & SF16) 16-byte block decoder supporting all 14 modes.
inline void DecodeBC6HBlock(const uint8_t* block, float outRgbaFloat[64], bool isSigned) {
    auto getBit = [&](int bitIdx) -> uint32_t {
        return (block[bitIdx >> 3] >> (bitIdx & 7)) & 1u;
    };
    auto getBits = [&](int startBit, int count) -> uint32_t {
        uint32_t v = 0;
        for (int i = 0; i < count; ++i) v |= (getBit(startBit + i) << i);
        return v;
    };
    auto setBit = [](int& dst, int bitPos, uint32_t bitVal) {
        dst |= (static_cast<int>(bitVal & 1u) << bitPos);
    };
    auto setRange = [&](int& dst, int dstLo, int srcBit, int count) {
        for (int i = 0; i < count; ++i) setBit(dst, dstLo + i, getBit(srcBit + i));
    };
    auto signExtend = [](int v, int bits) -> int {
        int mask = 1 << (bits - 1);
        return ((v & ((1 << bits) - 1)) ^ mask) - mask;
    };

    uint32_t modeId = ((block[0] & 0x02u) == 0) ? (block[0] & 0x03u) : (block[0] & 0x1Fu);
    int rw = 0, gw = 0, bw = 0, rx = 0, gx = 0, bx = 0;
    int ry = 0, gy = 0, by = 0, rz = 0, gz = 0, bz = 0;
    int subsets = 2;
    bool transformed = true;
    int baseBitsR = 10, baseBitsG = 10, baseBitsB = 10;
    int dBitsR = 5, dBitsG = 5, dBitsB = 5;

    switch (modeId) {
        case 0x00: // Mode 1 (2-subset): 10 base + 5,5,5 delta
            baseBitsR = baseBitsG = baseBitsB = 10; dBitsR = dBitsG = dBitsB = 5;
            setBit(gy, 4, getBit(2)); setBit(by, 4, getBit(3)); setBit(bz, 4, getBit(4));
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 5); setBit(gz, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 5); setBit(bz, 0, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 5); setBit(bz, 1, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 5); setBit(bz, 2, getBit(70)); setRange(rz, 0, 71, 5); setBit(bz, 3, getBit(76));
            break;
        case 0x01: // Mode 2 (2-subset): 7 base + 6,6,6 delta
            baseBitsR = baseBitsG = baseBitsB = 7; dBitsR = dBitsG = dBitsB = 6;
            setBit(gy, 5, getBit(2)); setBit(gz, 4, getBit(3)); setBit(gz, 5, getBit(4));
            setRange(rw, 0, 5, 7); setBit(bz, 0, getBit(12)); setBit(bz, 1, getBit(13)); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 7); setBit(by, 5, getBit(22)); setBit(bz, 2, getBit(23)); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 7); setBit(bz, 3, getBit(32)); setBit(bz, 5, getBit(33)); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 6); setRange(gy, 0, 41, 4); setRange(gx, 0, 45, 6); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 6); setRange(by, 0, 61, 4); setRange(ry, 0, 65, 6); setRange(rz, 0, 71, 6);
            break;
        case 0x02: // Mode 3 (2-subset): 11 base + 5,4,4 delta
            baseBitsR = baseBitsG = baseBitsB = 11; dBitsR = 5; dBitsG = 4; dBitsB = 4;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 5); setBit(rw, 10, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 4); setBit(gw, 10, getBit(49)); setBit(bz, 0, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 4); setBit(bw, 10, getBit(59)); setBit(bz, 1, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 5); setBit(bz, 2, getBit(70)); setRange(rz, 0, 71, 5); setBit(bz, 3, getBit(76));
            break;
        case 0x06: // Mode 4 (2-subset): 11 base + 4,5,4 delta
            baseBitsR = baseBitsG = baseBitsB = 11; dBitsR = 4; dBitsG = 5; dBitsB = 4;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 4); setBit(rw, 10, getBit(39)); setBit(gz, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 5); setBit(gw, 10, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 4); setBit(bw, 10, getBit(59)); setBit(bz, 1, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 4); setBit(bz, 0, getBit(69)); setBit(bz, 2, getBit(70));
            setRange(rz, 0, 71, 4); setBit(gy, 4, getBit(75)); setBit(bz, 3, getBit(76));
            break;
        case 0x0A: // Mode 5 (2-subset): 11 base + 4,4,5 delta
            baseBitsR = baseBitsG = baseBitsB = 11; dBitsR = 4; dBitsG = 4; dBitsB = 5;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 4); setBit(rw, 10, getBit(39)); setBit(by, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 4); setBit(gw, 10, getBit(49)); setBit(bz, 0, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 5); setBit(bw, 10, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 4); setBit(bz, 1, getBit(69)); setBit(bz, 2, getBit(70));
            setRange(rz, 0, 71, 4); setBit(bz, 4, getBit(75)); setBit(bz, 3, getBit(76));
            break;
        case 0x0E: // Mode 6 (2-subset): 9 base + 5,5,5 delta
            baseBitsR = baseBitsG = baseBitsB = 9; dBitsR = dBitsG = dBitsB = 5;
            setRange(rw, 0, 5, 9); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 9); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 9); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 5); setBit(gz, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 5); setBit(bz, 0, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 5); setBit(bz, 1, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 5); setBit(bz, 2, getBit(70)); setRange(rz, 0, 71, 5); setBit(bz, 3, getBit(76));
            break;
        case 0x12: // Mode 7 (2-subset): 8 base + 6,5,5 delta
            baseBitsR = baseBitsG = baseBitsB = 8; dBitsR = 6; dBitsG = 5; dBitsB = 5;
            setRange(rw, 0, 5, 8); setBit(gz, 4, getBit(13)); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 8); setBit(bz, 2, getBit(23)); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 8); setBit(bz, 3, getBit(33)); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 6); setRange(gy, 0, 41, 4); setRange(gx, 0, 45, 5); setBit(bz, 0, getBit(50));
            setRange(gz, 0, 51, 4); setRange(bx, 0, 55, 5); setBit(bz, 1, getBit(60)); setRange(by, 0, 61, 4);
            setRange(ry, 0, 65, 6); setRange(rz, 0, 71, 6);
            break;
        case 0x16: // Mode 8 (2-subset): 8 base + 5,6,5 delta
            baseBitsR = baseBitsG = baseBitsB = 8; dBitsR = 5; dBitsG = 6; dBitsB = 5;
            setRange(rw, 0, 5, 8); setBit(bz, 0, getBit(13)); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 8); setBit(gy, 5, getBit(23)); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 8); setBit(gz, 5, getBit(33)); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 5); setBit(gz, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 6); setRange(gz, 0, 51, 4); setRange(bx, 0, 55, 5); setBit(bz, 1, getBit(60));
            setRange(by, 0, 61, 4); setRange(ry, 0, 65, 5); setBit(bz, 2, getBit(70)); setRange(rz, 0, 71, 5); setBit(bz, 3, getBit(76));
            break;
        case 0x1A: // Mode 9 (2-subset): 8 base + 5,5,6 delta
            baseBitsR = baseBitsG = baseBitsB = 8; dBitsR = 5; dBitsG = 5; dBitsB = 6;
            setRange(rw, 0, 5, 8); setBit(bz, 1, getBit(13)); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 8); setBit(by, 5, getBit(23)); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 8); setBit(bz, 5, getBit(33)); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 5); setBit(gz, 4, getBit(40)); setRange(gy, 0, 41, 4);
            setRange(gx, 0, 45, 5); setBit(bz, 0, getBit(50)); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 6); setRange(by, 0, 61, 4); setRange(ry, 0, 65, 5); setBit(bz, 2, getBit(70)); setRange(rz, 0, 71, 5); setBit(bz, 3, getBit(76));
            break;
        case 0x1E: // Mode 10 (2-subset): 6,6,6 untransformed
            baseBitsR = baseBitsG = baseBitsB = 6; transformed = false;
            setRange(rw, 0, 5, 6); setBit(gz, 4, getBit(11)); setBit(bz, 0, getBit(12)); setBit(bz, 1, getBit(13)); setBit(by, 4, getBit(14));
            setRange(gw, 0, 15, 6); setBit(gy, 5, getBit(21)); setBit(by, 5, getBit(22)); setBit(bz, 2, getBit(23)); setBit(gy, 4, getBit(24));
            setRange(bw, 0, 25, 6); setBit(gz, 5, getBit(31)); setBit(bz, 3, getBit(32)); setBit(bz, 5, getBit(33)); setBit(bz, 4, getBit(34));
            setRange(rx, 0, 35, 6); setRange(gy, 0, 41, 4); setRange(gx, 0, 45, 6); setRange(gz, 0, 51, 4);
            setRange(bx, 0, 55, 6); setRange(by, 0, 61, 4); setRange(ry, 0, 65, 6); setRange(rz, 0, 71, 6);
            break;
        case 0x03: // Mode 11 (1-subset): 10,10,10 untransformed
            subsets = 1; baseBitsR = baseBitsG = baseBitsB = 10; transformed = false;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 10); setRange(gx, 0, 45, 10); setRange(bx, 0, 55, 10);
            break;
        case 0x07: // Mode 12 (1-subset): 11 base + 9,9,9 delta
            subsets = 1; baseBitsR = baseBitsG = baseBitsB = 11; dBitsR = dBitsG = dBitsB = 9;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 9); setBit(rw, 10, getBit(44));
            setRange(gx, 0, 45, 9); setBit(gw, 10, getBit(54));
            setRange(bx, 0, 55, 9); setBit(bw, 10, getBit(64));
            break;
        case 0x0B: // Mode 13 (1-subset): 12 base + 8,8,8 delta
            subsets = 1; baseBitsR = baseBitsG = baseBitsB = 12; dBitsR = dBitsG = dBitsB = 8;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 8); setBit(rw, 11, getBit(43)); setBit(rw, 10, getBit(44));
            setRange(gx, 0, 45, 8); setBit(gw, 11, getBit(53)); setBit(gw, 10, getBit(54));
            setRange(bx, 0, 55, 8); setBit(bw, 11, getBit(63)); setBit(bw, 10, getBit(64));
            break;
        case 0x0F: // Mode 14 (1-subset): 16 base + 4,4,4 delta
            subsets = 1; baseBitsR = baseBitsG = baseBitsB = 16; dBitsR = dBitsG = dBitsB = 4;
            setRange(rw, 0, 5, 10); setRange(gw, 0, 15, 10); setRange(bw, 0, 25, 10);
            setRange(rx, 0, 35, 4); for (int k = 0; k < 6; ++k) setBit(rw, 15 - k, getBit(39 + k));
            setRange(gx, 0, 45, 4); for (int k = 0; k < 6; ++k) setBit(gw, 15 - k, getBit(49 + k));
            setRange(bx, 0, 55, 4); for (int k = 0; k < 6; ++k) setBit(bw, 15 - k, getBit(59 + k));
            break;
        default: // Reserved BC6H mode (0x13, 0x17, 0x1B, 0x1F)
            for (int i = 0; i < 16; ++i) {
                outRgbaFloat[i * 4 + 0] = 0.0f;
                outRgbaFloat[i * 4 + 1] = 0.0f;
                outRgbaFloat[i * 4 + 2] = 0.0f;
                outRgbaFloat[i * 4 + 3] = 1.0f;
            }
            return;
    }

    if (isSigned) {
        rw = signExtend(rw, baseBitsR); gw = signExtend(gw, baseBitsG); bw = signExtend(bw, baseBitsB);
    }
    if (transformed) {
        rx = signExtend(rx, dBitsR); gx = signExtend(gx, dBitsG); bx = signExtend(bx, dBitsB);
        int mR = (1 << baseBitsR) - 1, mG = (1 << baseBitsG) - 1, mB = (1 << baseBitsB) - 1;
        rx = (rw + rx) & mR; gx = (gw + gx) & mG; bx = (bw + bx) & mB;
        if (isSigned) { rx = signExtend(rx, baseBitsR); gx = signExtend(gx, baseBitsG); bx = signExtend(bx, baseBitsB); }
        if (subsets == 2) {
            ry = signExtend(ry, dBitsR); gy = signExtend(gy, dBitsG); by = signExtend(by, dBitsB);
            rz = signExtend(rz, dBitsR); gz = signExtend(gz, dBitsG); bz = signExtend(bz, dBitsB);
            ry = (rw + ry) & mR; gy = (gw + gy) & mG; by = (bw + by) & mB;
            rz = (rw + rz) & mR; gz = (gw + gz) & mG; bz = (bw + bz) & mB;
            if (isSigned) {
                ry = signExtend(ry, baseBitsR); gy = signExtend(gy, baseBitsG); by = signExtend(by, baseBitsB);
                rz = signExtend(rz, baseBitsR); gz = signExtend(gz, baseBitsG); bz = signExtend(bz, baseBitsB);
            }
        }
    } else if (isSigned) {
        rx = signExtend(rx, baseBitsR); gx = signExtend(gx, baseBitsG); bx = signExtend(bx, baseBitsB);
        if (subsets == 2) {
            ry = signExtend(ry, baseBitsR); gy = signExtend(gy, baseBitsG); by = signExtend(by, baseBitsB);
            rz = signExtend(rz, baseBitsR); gz = signExtend(gz, baseBitsG); bz = signExtend(bz, baseBitsB);
        }
    }

    auto unquant = [&](int val, int bits) -> int {
        if (!isSigned) {
            if (bits >= 15) return val;
            if (val <= 0) return 0;
            if (val >= ((1 << bits) - 1)) return 0xFFFF;
            return ((val << 16) + 0x8000) >> bits;
        } else {
            if (bits >= 16) return val;
            bool neg = (val < 0);
            int av = neg ? -val : val;
            int u = (av == 0) ? 0 : (av >= ((1 << (bits - 1)) - 1)) ? 0x7FFF : (((av << 15) + 0x4000) >> (bits - 1));
            return neg ? -u : u;
        }
    };

    int ep[4][3] = {
        { unquant(rw, baseBitsR), unquant(gw, baseBitsG), unquant(bw, baseBitsB) },
        { unquant(rx, baseBitsR), unquant(gx, baseBitsG), unquant(bx, baseBitsB) },
        { unquant(ry, baseBitsR), unquant(gy, baseBitsG), unquant(by, baseBitsB) },
        { unquant(rz, baseBitsR), unquant(gz, baseBitsG), unquant(bz, baseBitsB) }
    };

    static const uint16_t kPart2[32] = {
        0xCCCC,0x8888,0xEEEE,0xECC8,0xC880,0xFEEC,0xFEC8,0xEC80,
        0xC800,0xFFEC,0xFE80,0xE800,0xFFE8,0xFF00,0xFFF0,0xF000,
        0xF710,0x008E,0x7100,0x08CE,0x008C,0x7310,0x3100,0x8CCE,
        0x088C,0x3110,0x6666,0x366C,0x17E8,0x0FF0,0x718E,0x399C
    };
    static const uint8_t kAnc2[32] = {
        15,15,15,15,15,15,15,15, 15,15,15,15,15,15,15,15,
        15, 2, 8, 2, 2, 8, 8,15,  2, 8, 2, 2, 8, 8, 2, 2
    };
    static const int kW3[8]  = { 0, 9, 18, 27, 37, 46, 55, 64 };
    static const int kW4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

    uint32_t part = (subsets == 2) ? (getBits(77, 5) & 31u) : 0u;
    int idxCursor = (subsets == 2) ? 82 : 65;
    int anc1 = (subsets == 2) ? kAnc2[part] : -1;

    for (int i = 0; i < 16; ++i) {
        int sub = (subsets == 2) ? static_cast<int>((kPart2[part] >> i) & 1u) : 0;
        bool isAnc = (i == 0 || i == anc1);
        int ibits = ((subsets == 2) ? 3 : 4) - (isAnc ? 1 : 0);
        uint32_t idx = getBits(idxCursor, ibits);
        idxCursor += ibits;
        int w = (subsets == 2) ? kW3[idx & 7u] : kW4[idx & 15u];

        for (int c = 0; c < 3; ++c) {
            int comp = ((64 - w) * ep[sub * 2 + 0][c] + w * ep[sub * 2 + 1][c] + 32) >> 6;
            uint16_t h16 = 0;
            if (!isSigned) {
                uint32_t u = static_cast<uint32_t>(std::max(0, comp));
                h16 = static_cast<uint16_t>(std::min<uint32_t>(0x7BFFu, (u * 31u) >> 6));
            } else {
                bool neg = (comp < 0);
                uint32_t u = static_cast<uint32_t>(neg ? -comp : comp);
                uint32_t mag = std::min<uint32_t>(0x7BFFu, (u * 31u) >> 5);
                h16 = static_cast<uint16_t>((neg ? 0x8000u : 0u) | mag);
            }
            outRgbaFloat[i * 4 + c] = HalfToFloat(h16);
        }
        outRgbaFloat[i * 4 + 3] = 1.0f;
    }
}

} // namespace GpuTex
