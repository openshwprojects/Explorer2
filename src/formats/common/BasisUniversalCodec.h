#pragma once
// BasisUniversalCodec.h — Basis Universal: UASTC 4x4 blocks and the ETC1S codebooks, tables and slices
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailBasis {

inline uint16_t BasisCrc16(const void* r, size_t sz, uint16_t crc = 0) {
    static constexpr std::array<uint16_t, 256> kTable = []() constexpr {
        std::array<uint16_t, 256> t{};
        for (uint32_t i = 0; i < 256u; ++i) {
            uint16_t v = static_cast<uint16_t>(i << 8);
            for (int b = 0; b < 8; ++b) {
                v = (v & 0x8000u) ? static_cast<uint16_t>((v << 1) ^ 0x1021u) : static_cast<uint16_t>(v << 1);
            }
            t[i] = v;
        }
        return t;
    }();
    crc = static_cast<uint16_t>(~crc);
    const uint8_t* p = static_cast<const uint8_t*>(r);
    for (size_t i = 0; i < sz; ++i) {
        crc = static_cast<uint16_t>((crc << 8) ^ kTable[((crc >> 8) ^ p[i]) & 0xFFu]);
    }
    return static_cast<uint16_t>(~crc);
}

inline bool DecodeUastcBlock4x4(const uint8_t blk[16], uint8_t outRgba[64]) {
    uint32_t bitPos = 0;
    auto rdBits = [&](uint32_t n) -> uint32_t {
        uint32_t v = 0;
        for (uint32_t i = 0; i < n; ++i) {
            if (bitPos >= 128u) return 0u;
            uint32_t b = (blk[bitPos >> 3] >> (bitPos & 7u)) & 1u;
            v |= (b << i);
            ++bitPos;
        }
        return v;
    };

    const uint8_t b0 = static_cast<uint8_t>(blk[0] & 0x7Fu);
    int mode = -1;
    uint32_t modeLen = 0;
    if ((b0 & 0x03u) == 0x00u)      { mode = 11; modeLen = 2; }
    else if ((b0 & 0x07u) == 0x02u) { mode = 10; modeLen = 3; }
    else if ((b0 & 0x07u) == 0x06u) { mode = 12; modeLen = 3; }
    else if ((b0 & 0x0Fu) == 0x01u) { mode = 0;  modeLen = 4; }
    else if ((b0 & 0x0Fu) == 0x09u) { mode = 18; modeLen = 4; }
    else if ((b0 & 0x1Fu) == 0x1Du) { mode = 2;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x03u) { mode = 3;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x13u) { mode = 4;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x0Bu) { mode = 5;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x1Bu) { mode = 6;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x07u) { mode = 7;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x17u) { mode = 8;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x0Fu) { mode = 9;  modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x1Fu) { mode = 13; modeLen = 5; }
    else if ((b0 & 0x1Fu) == 0x0Du) { mode = 14; modeLen = 5; }
    else if ((b0 & 0x3Fu) == 0x35u) { mode = 1;  modeLen = 6; }
    else if ((b0 & 0x3Fu) == 0x15u) { mode = 16; modeLen = 6; }
    else if ((b0 & 0x3Fu) == 0x25u) { mode = 17; modeLen = 6; }
    else if (b0 == 0x05u)           { mode = 15; modeLen = 7; }
    else                            { return false; } // Mode 19 (0x45) reserved

    bitPos = modeLen;

    // Mode 8: Void-Extent Solid Color RGBA32
    if (mode == 8) {
        uint8_t r = static_cast<uint8_t>(rdBits(8));
        uint8_t g = static_cast<uint8_t>(rdBits(8));
        uint8_t b = static_cast<uint8_t>(rdBits(8));
        uint8_t a = static_cast<uint8_t>(rdBits(8));
        for (int i = 0; i < 16; ++i) {
            outRgba[i * 4 + 0] = r;
            outRgba[i * 4 + 1] = g;
            outRgba[i * 4 + 2] = b;
            outRgba[i * 4 + 3] = a;
        }
        return true;
    }

    static constexpr uint8_t kWtRange[19]  = { 8, 2, 5, 2, 2, 5, 2, 2, 0, 2, 8, 2, 5, 0, 2, 8, 2, 2, 11 };
    static constexpr uint8_t kEpRange[19]  = { 19, 20, 8, 7, 12, 20, 18, 12, 0, 8, 13, 13, 19, 20, 20, 20, 20, 20, 11 };
    static constexpr uint8_t kSubsets[19]  = { 1, 1, 2, 3, 2, 1, 1, 2, 0, 2, 1, 1, 1, 1, 1, 1, 2, 1, 1 };
    static constexpr uint8_t kPlanes[19]   = { 1, 1, 1, 1, 1, 1, 2, 1, 0, 1, 1, 2, 1, 2, 1, 1, 1, 2, 1 };
    static constexpr uint8_t kComps[19]    = { 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 2, 2, 2, 3 };
    static constexpr uint8_t kBc1H1[19]    = { 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1 };
    static constexpr uint8_t kEtcBias[19]  = { 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1 };
    static constexpr uint8_t kHasAlpha[19] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0 };

    // Skip transcoding acceleration hint fields (BC1H0/1, ETC1F/D/I0/I1/BIAS, ETC2TM)
    uint32_t hintBits = 1u + kBc1H1[mode] + 1u + 1u + 3u + 3u + 5u * kEtcBias[mode] + 8u * kHasAlpha[mode];
    bitPos += hintBits;

    const int subsets = kSubsets[mode];
    const int planes  = kPlanes[mode];
    const int comps   = kComps[mode];
    const int epRange = kEpRange[mode];
    const int wtRange = kWtRange[mode];

    int ccs = 0;
    if (planes == 2) {
        if (mode == 17) {
            ccs = 3; // LA dual-plane fixes second weight plane to Alpha
        } else {
            ccs = static_cast<int>(rdBits(2));
            if (comps == 3 && ccs >= 3) return false;
        }
    }

    uint8_t subsetOf[16] = {};
    int anchors[3] = { 0, -1, -1 };
    if (subsets > 1) {
        static constexpr uint16_t kSeeds2[30] = {
            28, 20, 16, 29, 91, 9, 107, 72, 149, 204, 50, 114, 496, 17, 78,
            39, 252, 828, 43, 156, 116, 210, 476, 273, 684, 359, 246, 195, 694, 524
        };
        static constexpr uint16_t kSeeds3[11] = {
            260, 74, 32, 156, 183, 15, 745, 0, 335, 902, 254
        };
        static constexpr uint16_t kSeeds7[19] = {
            36, 48, 61, 137, 161, 183, 226, 281, 302, 307, 479, 495, 593, 594, 605, 799, 812, 988, 993
        };

        uint32_t pat = rdBits(subsets == 3 ? 4u : 5u);
        int astcSeed = 0;
        if (mode == 3) {
            if (pat >= 11u) return false;
            astcSeed = kSeeds3[pat];
        } else if (mode == 7) {
            if (pat >= 19u) return false;
            astcSeed = kSeeds7[pat];
        } else {
            if (pat >= 30u) return false;
            astcSeed = kSeeds2[pat];
        }

        bool seen[3] = { false, false, false };
        for (int py = 0; py < 4; ++py) {
            for (int px = 0; px < 4; ++px) {
                int idx = py * 4 + px;
                int s = DetailAstc::SelectPartition(astcSeed, px, py, subsets, true);
                if (s < 0 || s >= subsets) return false;
                subsetOf[idx] = static_cast<uint8_t>(s);
                if (!seen[s]) {
                    seen[s] = true;
                    anchors[s] = idx;
                }
            }
        }
    }

    // Unpack UASTC BISE endpoints: ETQ (all trits/quints contiguous) followed by EBITS (all low bits contiguous)
    const int epValCount = subsets * comps * 2;
    const DetailAstc::BiseDesc& ed = DetailAstc::kBiseRanges[epRange];
    uint8_t tqVals[24] = {};
    if (ed.trits) {
        static constexpr uint8_t kTritBits[5] = { 2, 2, 1, 2, 1 };
        static constexpr uint8_t kTritShift[5] = { 0, 2, 4, 5, 7 };
        for (int base = 0; base < epValCount; base += 5) {
            int groupCnt = std::min(5, epValCount - base);
            uint32_t T = 0;
            for (int i = 0; i < groupCnt; ++i) {
                T |= (rdBits(kTritBits[i]) << kTritShift[i]);
            }
            uint32_t C = 0;
            uint8_t t[5] = {};
            if ((T & 0x1Cu) == 0x1Cu) {
                C = ((T >> 5) << 2) | (T & 3u);
                t[4] = t[3] = 2;
            } else {
                C = T & 0x1Fu;
                if ((T & 0x60u) == 0x60u) {
                    t[4] = 2;
                    t[3] = static_cast<uint8_t>((T >> 7) & 1u);
                } else {
                    t[4] = static_cast<uint8_t>((T >> 7) & 1u);
                    t[3] = static_cast<uint8_t>((T >> 5) & 3u);
                }
            }
            if ((C & 3u) == 3u) {
                t[2] = 2;
                t[1] = static_cast<uint8_t>((C >> 4) & 1u);
                uint32_t c3 = (C >> 3) & 1u;
                uint32_t c2 = (C >> 2) & 1u;
                t[0] = static_cast<uint8_t>((c3 << 1) | (c2 & (1u - c3)));
            } else if (((C >> 2) & 3u) == 3u) {
                t[2] = 2;
                t[1] = 2;
                t[0] = static_cast<uint8_t>(C & 3u);
            } else {
                t[2] = static_cast<uint8_t>((C >> 4) & 1u);
                t[1] = static_cast<uint8_t>((C >> 2) & 3u);
                t[0] = static_cast<uint8_t>(C & 3u);
            }
            for (int i = 0; i < groupCnt; ++i) tqVals[base + i] = t[i];
        }
    } else if (ed.quints) {
        static constexpr uint8_t kQuintBits[3] = { 3, 2, 2 };
        static constexpr uint8_t kQuintShift[3] = { 0, 3, 5 };
        for (int base = 0; base < epValCount; base += 3) {
            int groupCnt = std::min(3, epValCount - base);
            uint32_t Q = 0;
            for (int i = 0; i < groupCnt; ++i) {
                Q |= (rdBits(kQuintBits[i]) << kQuintShift[i]);
            }
            uint32_t C = 0;
            uint8_t q[3] = {};
            if (((Q >> 1) & 3u) == 3u && ((Q >> 5) & 3u) == 0u) {
                uint32_t q4 = (Q >> 4) & 1u;
                uint32_t q3 = (Q >> 3) & 1u;
                q[2] = static_cast<uint8_t>(((Q & 1u) << 2) | ((q4 & (1u - q3)) << 1) | (q3 & (1u - q4)));
                q[1] = q[0] = 4;
            } else {
                if (((Q >> 1) & 3u) == 3u) {
                    q[2] = 4;
                    C = (((Q >> 3) & 3u) << 3) | ((~(Q >> 5) & 3u) << 1) | (Q & 1u);
                } else {
                    q[2] = static_cast<uint8_t>((Q >> 5) & 3u);
                    C = Q & 0x1Fu;
                }
                if ((C & 7u) == 5u) {
                    q[1] = 4;
                    q[0] = static_cast<uint8_t>((C >> 3) & 3u);
                } else {
                    q[1] = static_cast<uint8_t>((C >> 3) & 3u);
                    q[0] = static_cast<uint8_t>(C & 7u);
                }
            }
            for (int i = 0; i < groupCnt; ++i) tqVals[base + i] = q[i];
        }
    }

    uint8_t epUnquant[24] = {};
    for (int i = 0; i < epValCount; ++i) {
        uint32_t mBits = ed.bits ? rdBits(ed.bits) : 0u;
        uint8_t qv = static_cast<uint8_t>((static_cast<uint32_t>(tqVals[i]) << ed.bits) | mBits);
        epUnquant[i] = DetailAstc::UnquantizeEndpoint(epRange, qv);
    }

    uint8_t e0[3][4] = {}, e1[3][4] = {};
    for (int s = 0; s < subsets; ++s) {
        const uint8_t* sv = epUnquant + s * comps * 2;
        if (comps == 2) { // LA Direct
            e0[s][0] = e0[s][1] = e0[s][2] = sv[0];
            e1[s][0] = e1[s][1] = e1[s][2] = sv[1];
            e0[s][3] = sv[2];
            e1[s][3] = sv[3];
        } else if (comps == 3) { // RGB Direct
            e0[s][0] = sv[0]; e1[s][0] = sv[1];
            e0[s][1] = sv[2]; e1[s][1] = sv[3];
            e0[s][2] = sv[4]; e1[s][2] = sv[5];
            e0[s][3] = 255;   e1[s][3] = 255;
        } else { // RGBA Direct
            e0[s][0] = sv[0]; e1[s][0] = sv[1];
            e0[s][1] = sv[2]; e1[s][1] = sv[3];
            e0[s][2] = sv[4]; e1[s][2] = sv[5];
            e0[s][3] = sv[6]; e1[s][3] = sv[7];
        }
    }

    // Unpack LSB-first weights (anchors omit MSB)
    const uint32_t wtBits = DetailAstc::kBiseRanges[wtRange].bits;
    uint8_t wPlane0[16] = {}, wPlane1[16] = {};
    if (planes == 1) {
        for (int i = 0; i < 16; ++i) {
            bool isAnc = (i == anchors[0] || i == anchors[1] || i == anchors[2]);
            uint32_t nb = isAnc ? (wtBits - 1u) : wtBits;
            uint8_t qIdx = static_cast<uint8_t>(nb ? rdBits(nb) : 0u);
            wPlane0[i] = DetailAstc::UnquantizeWeight(wtRange, qIdx);
        }
    } else {
        for (int i = 0; i < 16; ++i) {
            uint32_t nb = (i == 0) ? (wtBits - 1u) : wtBits;
            uint8_t q0 = static_cast<uint8_t>(nb ? rdBits(nb) : 0u);
            uint8_t q1 = static_cast<uint8_t>(nb ? rdBits(nb) : 0u);
            wPlane0[i] = DetailAstc::UnquantizeWeight(wtRange, q0);
            wPlane1[i] = DetailAstc::UnquantizeWeight(wtRange, q1);
        }
    }

    if (bitPos > 128u) return false;

    for (int i = 0; i < 16; ++i) {
        int s = subsetOf[i];
        for (int c = 0; c < 4; ++c) {
            uint32_t w = (planes == 2 && c == ccs) ? wPlane1[i] : wPlane0[i];
            uint32_t c0 = e0[s][c];
            uint32_t c1 = e1[s][c];
            outRgba[i * 4 + c] = static_cast<uint8_t>(((64u - w) * c0 + w * c1 + 32u) >> 6);
        }
    }
    return true;
}

struct BasisBitReader {
    const uint8_t* data = nullptr;
    size_t totalBits = 0;
    size_t bitPos = 0;
    bool eof = false;

    BasisBitReader(const uint8_t* p, size_t byteLen) : data(p), totalBits(byteLen * 8u) {}

    uint32_t GetBits(uint32_t n) {
        if (n == 0) return 0u;
        if (bitPos + n > totalBits) {
            eof = true;
            bitPos = totalBits;
            return 0u;
        }
        uint32_t v = 0;
        for (uint32_t i = 0; i < n; ++i) {
            size_t bp = bitPos + i;
            v |= (static_cast<uint32_t>((data[bp >> 3] >> (bp & 7u)) & 1u) << i);
        }
        bitPos += n;
        return v;
    }

    uint32_t Peek16() const {
        uint32_t v = 0;
        size_t avail = (bitPos < totalBits) ? std::min<size_t>(16u, totalBits - bitPos) : 0u;
        for (size_t i = 0; i < avail; ++i) {
            size_t bp = bitPos + i;
            v |= (static_cast<uint32_t>((data[bp >> 3] >> (bp & 7u)) & 1u) << i);
        }
        return v;
    }

    bool Advance(uint32_t n) {
        if (bitPos + n > totalBits) {
            eof = true;
            return false;
        }
        bitPos += n;
        return true;
    }

    uint32_t DecodeVlc(uint32_t chunkBits) {
        const uint32_t chunkSize = 1u << chunkBits;
        const uint32_t chunkMask = chunkSize - 1u;
        uint32_t v = 0;
        uint32_t ofs = 0;
        for (;;) {
            uint32_t s = GetBits(chunkBits + 1u);
            if (eof) return 0u;
            v |= ((s & chunkMask) << ofs);
            ofs += chunkBits;
            if ((s & chunkSize) == 0u) break;
            if (ofs >= 32u) {
                eof = true;
                return 0u;
            }
        }
        return v;
    }
};

struct BasisHuffTable {
    static constexpr uint32_t kFastBits = 10;
    static constexpr uint32_t kFastSize = 1u << kFastBits;
    // Packed (len << 16) | sym; len == 0 means invalid or slow path
    std::array<uint32_t, kFastSize> fast{};
    struct LongSym { uint16_t codeRev; uint16_t mask; uint16_t sym; uint8_t len; };
    std::vector<LongSym> slow;
    bool valid = false;

    static uint16_t BitRev16(uint16_t v, uint32_t len) {
        uint16_t r = 0;
        for (uint32_t i = 0; i < len; ++i) {
            r = static_cast<uint16_t>((r << 1) | ((v >> i) & 1u));
        }
        return r;
    }

    bool BuildFromLengths(const uint8_t* codeSizes, uint32_t numSyms, uint32_t maxCodeLen = 16u) {
        fast.fill(0u);
        slow.clear();
        valid = false;
        if (numSyms == 0) return false;

        uint32_t blCount[17] = {};
        uint32_t usedCount = 0;
        for (uint32_t i = 0; i < numSyms; ++i) {
            uint8_t cl = codeSizes[i];
            if (cl > maxCodeLen || cl > 16u) return false;
            if (cl > 0) {
                ++blCount[cl];
                ++usedCount;
            }
        }
        if (usedCount == 0) return false;

        uint32_t nextCode[17] = {};
        uint32_t code = 0;
        for (uint32_t bits = 1; bits <= 16; ++bits) {
            code = (code + blCount[bits - 1]) << 1;
            if (code + blCount[bits] > (1u << bits)) return false; // Over-subscribed tree
            nextCode[bits] = code;
        }

        for (uint32_t sym = 0; sym < numSyms; ++sym) {
            uint8_t len = codeSizes[sym];
            if (len == 0) continue;
            uint16_t cw = static_cast<uint16_t>(nextCode[len]++);
            uint16_t rev = BitRev16(cw, len);
            if (len <= kFastBits) {
                uint32_t entry = (static_cast<uint32_t>(len) << 16) | sym;
                uint32_t step = 1u << len;
                for (uint32_t idx = rev; idx < kFastSize; idx += step) {
                    fast[idx] = entry;
                }
            } else {
                slow.push_back({ rev, static_cast<uint16_t>((1u << len) - 1u), static_cast<uint16_t>(sym), len });
            }
        }
        valid = true;
        return true;
    }

    bool Decode(BasisBitReader& br, uint32_t& outSym) const {
        if (!valid || br.eof) return false;
        uint32_t peek = br.Peek16();
        uint32_t f = fast[peek & (kFastSize - 1u)];
        if (f != 0u) {
            uint32_t len = f >> 16;
            if (!br.Advance(len)) return false;
            outSym = f & 0xFFFFu;
            return true;
        }
        for (const auto& ls : slow) {
            if ((peek & ls.mask) == ls.codeRev) {
                if (!br.Advance(ls.len)) return false;
                outSym = ls.sym;
                return true;
            }
        }
        return false;
    }
};

inline bool ReadBasisHuffTable(BasisBitReader& br, BasisHuffTable& outTable, bool allowEmpty = false) {
    outTable = BasisHuffTable{};
    uint32_t totalUsedSyms = br.GetBits(14);
    if (br.eof) return false;
    if (totalUsedSyms == 0) return allowEmpty;
    if (totalUsedSyms > 8192u) return false;

    uint32_t numClCodes = br.GetBits(5);
    if (br.eof || numClCodes == 0 || numClCodes > 21u) return false;

    static constexpr uint8_t kClOrder[21] = {
        17, 18, 19, 20, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15, 16
    };
    uint8_t clSizes[21] = {};
    for (uint32_t i = 0; i < numClCodes; ++i) {
        clSizes[kClOrder[i]] = static_cast<uint8_t>(br.GetBits(3));
    }
    if (br.eof) return false;

    BasisHuffTable clTable;
    if (!clTable.BuildFromLengths(clSizes, 21u, 7u)) return false;

    std::vector<uint8_t> codeSizes(totalUsedSyms, 0);
    uint32_t cur = 0;
    uint8_t prevCodeSize = 0;
    while (cur < totalUsedSyms) {
        uint32_t sym = 0;
        if (!clTable.Decode(br, sym)) return false;
        if (sym <= 16u) {
            codeSizes[cur++] = static_cast<uint8_t>(sym);
            if (sym != 0u) prevCodeSize = static_cast<uint8_t>(sym);
        } else if (sym == 17u) {
            uint32_t run = 3u + br.GetBits(3);
            if (br.eof || cur + run > totalUsedSyms) return false;
            cur += run;
        } else if (sym == 18u) {
            uint32_t run = 11u + br.GetBits(7);
            if (br.eof || cur + run > totalUsedSyms) return false;
            cur += run;
        } else if (sym == 19u || sym == 20u) {
            if (prevCodeSize == 0u) return false;
            uint32_t run = (sym == 19u) ? (3u + br.GetBits(2)) : (7u + br.GetBits(7));
            if (br.eof || cur + run > totalUsedSyms) return false;
            for (uint32_t k = 0; k < run; ++k) codeSizes[cur++] = prevCodeSize;
        } else {
            return false;
        }
    }

    return outTable.BuildFromLengths(codeSizes.data(), totalUsedSyms, 16u);
}

struct Etc1sEndpoint {
    uint8_t color5[3];
    uint8_t inten;
};

struct Etc1sSelector {
    uint8_t bytes[4]; // 4 rows, 2 bits per column (col 0 at bits 0..1)
};

struct ApproxMoveToFront {
    std::vector<uint32_t> values;
    uint32_t rover = 0;

    void Init(uint32_t n) {
        values.assign(n, 0u);
        rover = n / 2u;
    }

    void Add(uint32_t newVal) {
        if (values.empty()) return;
        values[rover++] = newVal;
        if (rover == values.size()) rover = static_cast<uint32_t>(values.size() / 2u);
    }

    void Use(uint32_t idx) {
        if (idx > 0 && idx < values.size()) {
            std::swap(values[idx / 2u], values[idx]);
        }
    }
};

inline bool DecodeEtc1sEndpoints(
    const uint8_t* data, size_t size, uint32_t numEndpoints, std::vector<Etc1sEndpoint>& outEndpoints)
{
    if (!data || size == 0 || numEndpoints == 0 || numEndpoints > 65536u) return false;
    BasisBitReader br(data, size);
    BasisHuffTable colorDelta0, colorDelta1, colorDelta2, intenDelta;
    if (!ReadBasisHuffTable(br, colorDelta0, true) ||
        !ReadBasisHuffTable(br, colorDelta1, true) ||
        !ReadBasisHuffTable(br, colorDelta2, true) ||
        !ReadBasisHuffTable(br, intenDelta, false)) {
        return false;
    }
    bool grayscale = br.GetBits(1) != 0u;
    if (br.eof) return false;

    outEndpoints.resize(numEndpoints);
    uint32_t prevColor5[3] = { 16u, 16u, 16u };
    uint32_t prevInten = 0u;

    for (uint32_t i = 0; i < numEndpoints; ++i) {
        uint32_t dInten = 0;
        if (!intenDelta.Decode(br, dInten)) return false;
        uint32_t inten = (prevInten + dInten) & 7u;
        prevInten = inten;

        const uint32_t chLimit = grayscale ? 1u : 3u;
        for (uint32_t c = 0; c < chLimit; ++c) {
            const BasisHuffTable* mdl = (prevColor5[c] <= 9u) ? &colorDelta0 :
                                        ((prevColor5[c] <= 21u) ? &colorDelta1 : &colorDelta2);
            uint32_t dCol = 0;
            if (!mdl->Decode(br, dCol)) return false;
            prevColor5[c] = (prevColor5[c] + dCol) & 31u;
        }
        if (grayscale) {
            prevColor5[1] = prevColor5[0];
            prevColor5[2] = prevColor5[0];
        }
        outEndpoints[i].color5[0] = static_cast<uint8_t>(prevColor5[0]);
        outEndpoints[i].color5[1] = static_cast<uint8_t>(prevColor5[1]);
        outEndpoints[i].color5[2] = static_cast<uint8_t>(prevColor5[2]);
        outEndpoints[i].inten = static_cast<uint8_t>(inten);
    }
    return true;
}

inline bool DecodeEtc1sSelectors(
    const uint8_t* data, size_t size, uint32_t numSelectors, std::vector<Etc1sSelector>& outSelectors)
{
    if (!data || size == 0 || numSelectors == 0 || numSelectors > 65536u) return false;
    BasisBitReader br(data, size);
    bool globalPal = br.GetBits(1) != 0u;
    bool hybridPal = br.GetBits(1) != 0u;
    bool rawPal    = br.GetBits(1) != 0u;
    if (br.eof || globalPal || hybridPal) return false;

    outSelectors.resize(numSelectors);
    if (rawPal) {
        for (uint32_t i = 0; i < numSelectors; ++i) {
            for (uint32_t j = 0; j < 4u; ++j) {
                outSelectors[i].bytes[j] = static_cast<uint8_t>(br.GetBits(8));
            }
            if (br.eof) return false;
        }
        return true;
    }

    BasisHuffTable deltaSelModel;
    if (numSelectors > 1u && !ReadBasisHuffTable(br, deltaSelModel, false)) {
        return false;
    }

    uint8_t prevBytes[4] = { 0, 0, 0, 0 };
    for (uint32_t i = 0; i < numSelectors; ++i) {
        if (i == 0) {
            for (uint32_t j = 0; j < 4u; ++j) {
                prevBytes[j] = static_cast<uint8_t>(br.GetBits(8));
                outSelectors[i].bytes[j] = prevBytes[j];
            }
            if (br.eof) return false;
        } else {
            for (uint32_t j = 0; j < 4u; ++j) {
                uint32_t dByte = 0;
                if (!deltaSelModel.Decode(br, dByte) || dByte > 255u) return false;
                prevBytes[j] = static_cast<uint8_t>(prevBytes[j] ^ static_cast<uint8_t>(dByte));
                outSelectors[i].bytes[j] = prevBytes[j];
            }
        }
    }
    return true;
}

struct Etc1sTables {
    BasisHuffTable endpointPred;
    BasisHuffTable deltaEndpoint;
    BasisHuffTable selector;
    BasisHuffTable selectorHistoryRle;
    uint32_t selectorHistoryBufSize = 0;
};

inline bool DecodeEtc1sTables(const uint8_t* data, size_t size, Etc1sTables& outTables) {
    if (!data || size == 0) return false;
    BasisBitReader br(data, size);
    if (!ReadBasisHuffTable(br, outTables.endpointPred, false) ||
        !ReadBasisHuffTable(br, outTables.deltaEndpoint, true) ||
        !ReadBasisHuffTable(br, outTables.selector, false) ||
        !ReadBasisHuffTable(br, outTables.selectorHistoryRle, true)) {
        return false;
    }
    outTables.selectorHistoryBufSize = br.GetBits(13);
    return !br.eof;
}

inline bool DecodeEtc1sSliceToRgba(
    const uint8_t* sliceData, size_t sliceSize,
    uint32_t blocksX, uint32_t blocksY,
    uint32_t origW, uint32_t origH,
    bool isVideo,
    const std::vector<Etc1sEndpoint>& endpoints,
    const std::vector<Etc1sSelector>& selectors,
    const Etc1sTables& tables,
    std::vector<uint8_t>& outRgba)
{
    if (!sliceData || sliceSize == 0 || endpoints.empty() || selectors.empty()) return false;
    BasisBitReader br(sliceData, sliceSize);

    const uint32_t numEndpoints = static_cast<uint32_t>(endpoints.size());
    const uint32_t numSelectors = static_cast<uint32_t>(selectors.size());
    const uint32_t histSize = tables.selectorHistoryBufSize;
    const uint32_t rleSymIndex = numSelectors + histSize;

    ApproxMoveToFront selHist;
    selHist.Init(histSize);

    struct BlockPredPair { uint8_t pred[2]; }; // [0] = current even row, [1] = next odd row
    std::vector<BlockPredPair> rowPreds(blocksX + 2u);
    std::vector<uint32_t> upperEndpoints(blocksX, 0u);
    std::vector<uint32_t> curRowEndpoints(blocksX, 0u);

    uint32_t predRepeatCount = 0;
    uint32_t prevPredSym = 0;
    uint32_t prevEndpointIdx = 0;
    uint32_t curSelectorRleCount = 0;

    static constexpr int kEtc1sMod[8][4] = {
        { -8,   -2,   2,   8 },
        { -17,  -5,   5,  17 },
        { -29,  -9,   9,  29 },
        { -42, -13,  13,  42 },
        { -60, -18,  18,  60 },
        { -80, -24,  24,  80 },
        { -106,-33,  33, 106 },
        { -183,-47,  47, 183 }
    };

    outRgba.assign(static_cast<size_t>(origW) * origH * 4u, 255u);

    for (uint32_t by = 0; by < blocksY; ++by) {
        uint32_t leftEndpointIdx = 0;
        for (uint32_t bx = 0; bx < blocksX; ++bx) {
            if ((by & 1u) == 0u && (bx & 1u) == 0u) {
                uint32_t predBits = 0;
                if (predRepeatCount > 0u) {
                    --predRepeatCount;
                    predBits = prevPredSym;
                } else {
                    if (!tables.endpointPred.Decode(br, predBits)) return false;
                    if (predBits == 256u) {
                        predRepeatCount = br.DecodeVlc(4u) + 3u - 1u;
                        if (br.eof) return false;
                        predBits = prevPredSym;
                    } else if (predBits > 256u) {
                        return false;
                    } else {
                        prevPredSym = predBits;
                    }
                }
                rowPreds[bx].pred[0]      = static_cast<uint8_t>(predBits & 3u);
                rowPreds[bx + 1u].pred[0] = static_cast<uint8_t>((predBits >> 2) & 3u);
                rowPreds[bx].pred[1]      = static_cast<uint8_t>((predBits >> 4) & 3u);
                rowPreds[bx + 1u].pred[1] = static_cast<uint8_t>((predBits >> 6) & 3u);
            }

            const uint8_t pred = rowPreds[bx].pred[by & 1u];
            uint32_t epIdx = 0;
            bool isCrBlock = false;
            if (pred == 0u) {
                epIdx = (bx > 0u) ? leftEndpointIdx : 0u;
            } else if (pred == 1u) {
                epIdx = (by > 0u) ? upperEndpoints[bx] : 0u;
            } else if (pred == 2u) {
                if (isVideo) {
                    epIdx = 0u;
                    isCrBlock = true;
                } else {
                    epIdx = (bx > 0u && by > 0u) ? upperEndpoints[bx - 1u] : 0u;
                }
            } else {
                uint32_t deltaSym = 0;
                if (!tables.deltaEndpoint.Decode(br, deltaSym)) return false;
                epIdx = (deltaSym + prevEndpointIdx) % numEndpoints;
            }
            prevEndpointIdx = epIdx;
            leftEndpointIdx = epIdx;
            curRowEndpoints[bx] = epIdx;

            uint32_t selIdx = 0;
            if (!isCrBlock) {
                if (curSelectorRleCount > 0u) {
                    --curSelectorRleCount;
                    if (histSize == 0u) return false;
                    selIdx = selHist.values[0];
                } else {
                    uint32_t selSym = 0;
                    if (!tables.selector.Decode(br, selSym)) return false;
                    if (selSym == rleSymIndex) {
                        if (histSize == 0u) return false;
                        uint32_t runSym = 0;
                        if (!tables.selectorHistoryRle.Decode(br, runSym)) return false;
                        uint32_t runLen = (runSym == 63u) ? (br.DecodeVlc(7u) + 64u) : (runSym + 1u);
                        if (br.eof || runLen == 0u) return false;
                        selIdx = selHist.values[0];
                        curSelectorRleCount = runLen - 1u;
                    } else if (selSym < numSelectors) {
                        selIdx = selSym;
                        if (histSize > 0u) selHist.Add(selIdx);
                    } else if (selSym < rleSymIndex) {
                        uint32_t hIdx = selSym - numSelectors;
                        selIdx = selHist.values[hIdx];
                        selHist.Use(hIdx);
                    } else {
                        return false;
                    }
                }
            }

            if (epIdx >= numEndpoints || selIdx >= numSelectors) return false;
            const Etc1sEndpoint& ep = endpoints[epIdx];
            const Etc1sSelector& sel = selectors[selIdx];

            int baseR = (static_cast<int>(ep.color5[0]) << 3) | (static_cast<int>(ep.color5[0]) >> 2);
            int baseG = (static_cast<int>(ep.color5[1]) << 3) | (static_cast<int>(ep.color5[1]) >> 2);
            int baseB = (static_cast<int>(ep.color5[2]) << 3) | (static_cast<int>(ep.color5[2]) >> 2);
            const int* modRow = kEtc1sMod[ep.inten & 7u];

            for (uint32_t py = 0; py < 4u; ++py) {
                uint32_t dy = by * 4u + py;
                if (dy >= origH) continue;
                uint8_t sByte = sel.bytes[py];
                for (uint32_t px = 0; px < 4u; ++px) {
                    uint32_t dx = bx * 4u + px;
                    if (dx >= origW) continue;
                    int m = modRow[(sByte >> (px * 2u)) & 3u];
                    size_t dst = (static_cast<size_t>(dy) * origW + dx) * 4u;
                    outRgba[dst + 0] = static_cast<uint8_t>(std::clamp(baseR + m, 0, 255));
                    outRgba[dst + 1] = static_cast<uint8_t>(std::clamp(baseG + m, 0, 255));
                    outRgba[dst + 2] = static_cast<uint8_t>(std::clamp(baseB + m, 0, 255));
                    outRgba[dst + 3] = 255u;
                }
            }
        }
        upperEndpoints.swap(curRowEndpoints);
    }
    return true;
}

} // namespace DetailBasis

} // namespace Formats
