#pragma once
// BaselineJpegRawChannels.h — Baseline JPEG decoded to its raw channels (Blizzard BLP keeps BGRA in them)
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {

namespace DetailBlpJpeg {

struct RawJpegDecoded {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t components = 0;
    bool hasJfif = false;
    bool hasAdobe = false;
    uint8_t adobeTransform = 0;
    std::vector<uint8_t> pixels; // Interleaved [Y][X][components] raw IDCT+128 samples (before color transform)
};

inline bool DecodeBaselineJpegRawChannels(const uint8_t* data, size_t size, RawJpegDecoded& out) {
    out = RawJpegDecoded{};
    if (!data || size < 16 || data[0] != 0xFFu || data[1] != 0xD8u) return false;

    static constexpr uint8_t kZigZag8[64] = {
         0,  1,  8, 16,  9,  2,  3, 10,
        17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };

    uint16_t qt[4][64] = {};
    bool qtValid[4] = {};

    struct HuffTbl {
        bool valid = false;
        int32_t minCode[17] = {};
        int32_t maxCode[17] = {};
        int32_t valPtr[17]  = {};
        uint8_t syms[256]   = {};
    };
    HuffTbl dcHuff[4], acHuff[4];

    auto buildHuff = [](HuffTbl& ht, const uint8_t counts[16], const uint8_t* syms, uint32_t totalSyms) {
        ht = HuffTbl{};
        std::memcpy(ht.syms, syms, totalSyms);
        int32_t code = 0, symIdx = 0;
        for (int len = 1; len <= 16; ++len) {
            if (counts[len - 1] == 0) {
                ht.maxCode[len] = -1;
            } else {
                ht.valPtr[len]  = symIdx;
                ht.minCode[len] = code;
                code += static_cast<int32_t>(counts[len - 1]) - 1;
                ht.maxCode[len] = code;
                symIdx += counts[len - 1];
                ++code;
            }
            code <<= 1;
        }
        ht.valid = true;
    };

    // Preload ITU-T T.81 Annex K standard default Huffman tables in case DHT is omitted
    {
        static constexpr uint8_t kDcLumBits[16] = { 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0 };
        static constexpr uint8_t kDcLumVal[12]  = { 0,1,2,3,4,5,6,7,8,9,10,11 };
        static constexpr uint8_t kDcChrBits[16] = { 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0 };
        static constexpr uint8_t kDcChrVal[12]  = { 0,1,2,3,4,5,6,7,8,9,10,11 };
        static constexpr uint8_t kAcLumBits[16] = { 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125 };
        static constexpr uint8_t kAcLumVal[162] = {
            0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
            0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
            0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
            0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
            0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
            0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
            0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
            0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
            0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
            0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa
        };
        static constexpr uint8_t kAcChrBits[16] = { 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119 };
        static constexpr uint8_t kAcChrVal[162] = {
            0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
            0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
            0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
            0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
            0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
            0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
            0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
            0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
            0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
            0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa
        };
        buildHuff(dcHuff[0], kDcLumBits, kDcLumVal, 12);
        buildHuff(dcHuff[1], kDcChrBits, kDcChrVal, 12);
        buildHuff(acHuff[0], kAcLumBits, kAcLumVal, 162);
        buildHuff(acHuff[1], kAcChrBits, kAcChrVal, 162);
    }

    struct CompSpec {
        uint8_t id = 0, hSamp = 1, vSamp = 1, tq = 0, td = 0, ta = 0;
    };
    CompSpec comps[4] = {};
    bool hasSof = false;
    uint16_t restartInterval = 0;
    size_t scanPos = 0;

    size_t p = 2;
    while (p + 2 <= size) {
        if (data[p] != 0xFFu) { ++p; continue; }
        while (p < size && data[p] == 0xFFu) ++p;
        if (p >= size) break;
        uint8_t marker = data[p++];
        if (marker == 0xD8u || marker == 0x00u || (marker >= 0xD0u && marker <= 0xD7u)) continue;
        if (marker == 0xD9u) break;
        if (p + 2 > size) return false;
        uint16_t segLen = DetailLayeredAndHdrImg::RdU16BE(data + p);
        if (segLen < 2u || p + segLen > size) return false;
        const uint8_t* seg = data + p + 2u;
        size_t payLen = segLen - 2u;

        if (marker == 0xE0u && payLen >= 5u && std::memcmp(seg, "JFIF\0", 5) == 0) {
            out.hasJfif = true;
        } else if (marker == 0xEEu && payLen >= 12u && std::memcmp(seg, "Adobe", 5) == 0) {
            out.hasAdobe = true;
            out.adobeTransform = seg[11];
        } else if (marker == 0xDBu) { // DQT
            size_t q = 0;
            while (q < payLen) {
                uint8_t pqTq = seg[q++];
                uint8_t pq = (pqTq >> 4u) & 0x0Fu;
                uint8_t tq = pqTq & 0x0Fu;
                if (tq >= 4u || pq > 1u) return false;
                size_t need = (pq == 0u) ? 64u : 128u;
                if (q + need > payLen) return false;
                for (int i = 0; i < 64; ++i) {
                    qt[tq][kZigZag8[i]] = (pq == 0u) ? seg[q + i] : DetailLayeredAndHdrImg::RdU16BE(seg + q + i * 2);
                }
                qtValid[tq] = true;
                q += need;
            }
        } else if (marker == 0xC4u) { // DHT
            size_t q = 0;
            while (q + 17u <= payLen) {
                uint8_t tcTh = seg[q++];
                uint8_t tc = (tcTh >> 4u) & 0x0Fu;
                uint8_t th = tcTh & 0x0Fu;
                if (tc > 1u || th >= 4u) return false;
                uint32_t totalSyms = 0;
                uint8_t counts[16];
                for (int i = 0; i < 16; ++i) { counts[i] = seg[q + i]; totalSyms += counts[i]; }
                q += 16u;
                if (totalSyms > 256u || q + totalSyms > payLen) return false;
                buildHuff((tc == 0u) ? dcHuff[th] : acHuff[th], counts, seg + q, totalSyms);
                q += totalSyms;
            }
        } else if (marker == 0xDDu && payLen >= 2u) { // DRI
            restartInterval = DetailLayeredAndHdrImg::RdU16BE(seg);
        } else if (marker == 0xC0u || marker == 0xC1u) { // SOF0 / SOF1
            if (payLen < 6u || seg[0] != 8u) return false;
            uint16_t h = DetailLayeredAndHdrImg::RdU16BE(seg + 1);
            uint16_t w = DetailLayeredAndHdrImg::RdU16BE(seg + 3);
            uint8_t nf = seg[5];
            if (w == 0 || h == 0 || w > 16384 || h > 16384 || (nf != 1u && nf != 3u && nf != 4u)) return false;
            if (payLen < 6u + static_cast<size_t>(nf) * 3u) return false;
            out.width = w;
            out.height = h;
            out.components = nf;
            for (uint8_t c = 0; c < nf; ++c) {
                comps[c].id    = seg[6u + c * 3u + 0u];
                uint8_t hv     = seg[6u + c * 3u + 1u];
                comps[c].hSamp = static_cast<uint8_t>((hv >> 4u) & 0x0Fu);
                comps[c].vSamp = static_cast<uint8_t>(hv & 0x0Fu);
                comps[c].tq    = seg[6u + c * 3u + 2u];
                if (comps[c].hSamp == 0u || comps[c].hSamp > 4u || comps[c].vSamp == 0u || comps[c].vSamp > 4u || comps[c].tq >= 4u) return false;
            }
            hasSof = true;
        } else if (marker >= 0xC2u && marker <= 0xCFu && marker != 0xC4u && marker != 0xC8u && marker != 0xCCu) {
            return false; // Progressive/Arithmetic SOF -> let caller fall back to WIC if needed
        } else if (marker == 0xDAu) { // SOS
            if (!hasSof || payLen < 4u) return false;
            uint8_t ns = seg[0];
            if (ns != out.components || payLen < 1u + static_cast<size_t>(ns) * 2u + 3u) return false;
            for (uint8_t s = 0; s < ns; ++s) {
                uint8_t cs = seg[1u + s * 2u + 0u];
                uint8_t tdTa = seg[1u + s * 2u + 1u];
                uint8_t td = (tdTa >> 4u) & 0x0Fu;
                uint8_t ta = tdTa & 0x0Fu;
                if (td >= 4u || ta >= 4u) return false;
                int matchIdx = s;
                for (uint8_t k = 0; k < ns; ++k) { if (comps[k].id == cs) { matchIdx = k; break; } }
                comps[matchIdx].td = td;
                comps[matchIdx].ta = ta;
            }
            scanPos = p + segLen;
            break;
        }
        p += segLen;
    }

    if (!hasSof || scanPos == 0 || scanPos >= size) return false;
    for (uint32_t c = 0; c < out.components; ++c) {
        if (!qtValid[comps[c].tq] || !dcHuff[comps[c].td].valid || !acHuff[comps[c].ta].valid) return false;
    }

    uint8_t maxH = 1, maxV = 1;
    for (uint32_t c = 0; c < out.components; ++c) {
        maxH = std::max(maxH, comps[c].hSamp);
        maxV = std::max(maxV, comps[c].vSamp);
    }
    const uint32_t mcuW = maxH * 8u;
    const uint32_t mcuH = maxV * 8u;
    const uint32_t mcuCols = (out.width  + mcuW - 1u) / mcuW;
    const uint32_t mcuRows = (out.height + mcuH - 1u) / mcuH;

    std::vector<uint8_t> planes[4];
    uint32_t planeStride[4] = {};
    for (uint32_t c = 0; c < out.components; ++c) {
        planeStride[c] = mcuCols * comps[c].hSamp * 8u;
        planes[c].assign(static_cast<size_t>(planeStride[c]) * (mcuRows * comps[c].vSamp * 8u), 128u);
    }

    uint32_t bitBuf = 0;
    int bitCnt = 0;
    size_t sp = scanPos;
    bool hitMarker = false;

    auto refill = [&]() {
        while (bitCnt <= 24) {
            if (hitMarker || sp >= size) {
                bitBuf <<= 8u;
                bitCnt += 8;
                continue;
            }
            uint8_t b = data[sp++];
            if (b == 0xFFu) {
                while (sp < size && data[sp] == 0xFFu) ++sp;
                if (sp >= size) { hitMarker = true; continue; }
                uint8_t nx = data[sp++];
                if (nx != 0x00u) {
                    sp -= 2u; // Rewind onto 0xFF marker
                    hitMarker = true;
                    continue;
                }
            }
            bitBuf = (bitBuf << 8u) | b;
            bitCnt += 8;
        }
    };

    auto getBits = [&](int n) -> int32_t {
        if (n <= 0) return 0;
        if (bitCnt < n) refill();
        bitCnt -= n;
        return static_cast<int32_t>((bitBuf >> bitCnt) & ((1u << n) - 1u));
    };

    auto decodeHuff = [&](const HuffTbl& ht) -> int {
        int32_t code = 0;
        for (int len = 1; len <= 16; ++len) {
            if (bitCnt < 1) refill();
            --bitCnt;
            code = (code << 1) | static_cast<int32_t>((bitBuf >> bitCnt) & 1u);
            if (code <= ht.maxCode[len]) {
                int idx = ht.valPtr[len] + (code - ht.minCode[len]);
                return (idx >= 0 && idx < 256) ? ht.syms[idx] : -1;
            }
        }
        return -1;
    };

    auto extendDiff = [&](int ssss) -> int32_t {
        if (ssss == 0) return 0;
        int32_t v = getBits(ssss);
        if ((v & (1 << (ssss - 1))) == 0) v -= (1 << ssss) - 1;
        return v;
    };

    auto idct8x8 = [](const int32_t blk[64], uint8_t* dst, uint32_t stride) {
        static constexpr float kC1 = 0.98078528f, kS1 = 0.19509032f;
        static constexpr float kC2 = 0.92387953f, kS2 = 0.38268343f;
        static constexpr float kC3 = 0.83146961f, kS3 = 0.55557023f;
        static constexpr float kInvSqrt2 = 0.70710678f;

        float tmp[64];
        for (int r = 0; r < 8; ++r) {
            const int32_t* s = &blk[r * 8];
            float p0 = static_cast<float>(s[0]) * kInvSqrt2;
            float p4 = static_cast<float>(s[4]) * kInvSqrt2;
            float e0 = p0 + p4, e1 = p0 - p4;
            float e2 = static_cast<float>(s[2]) * kS2 - static_cast<float>(s[6]) * kC2;
            float e3 = static_cast<float>(s[2]) * kC2 + static_cast<float>(s[6]) * kS2;
            float a0 = e0 + e3, a1 = e1 + e2, a2 = e1 - e2, a3 = e0 - e3;

            float o0 = static_cast<float>(s[1]) * kC1 + static_cast<float>(s[7]) * kS1;
            float o3 = static_cast<float>(s[1]) * kS1 - static_cast<float>(s[7]) * kC1;
            float o1 = static_cast<float>(s[5]) * kS3 + static_cast<float>(s[3]) * kC3;
            float o2 = static_cast<float>(s[5]) * kC3 - static_cast<float>(s[3]) * kS3;
            float b0 = o0 + o1, b1 = o0 - o1, b2 = o3 + o2, b3 = o3 - o2;
            float d1 = (b3 - b1) * kInvSqrt2;
            float d2 = (b3 + b1) * kInvSqrt2;

            float* t = &tmp[r * 8];
            t[0] = a0 + b0; t[7] = a0 - b0;
            t[1] = a1 + d2; t[6] = a1 - d2;
            t[2] = a2 + d1; t[5] = a2 - d1;
            t[3] = a3 - b2; t[4] = a3 + b2;
        }
        for (int c = 0; c < 8; ++c) {
            float p0 = tmp[0 * 8 + c] * kInvSqrt2;
            float p4 = tmp[4 * 8 + c] * kInvSqrt2;
            float e0 = p0 + p4, e1 = p0 - p4;
            float e2 = tmp[2 * 8 + c] * kS2 - tmp[6 * 8 + c] * kC2;
            float e3 = tmp[2 * 8 + c] * kC2 + tmp[6 * 8 + c] * kS2;
            float a0 = e0 + e3, a1 = e1 + e2, a2 = e1 - e2, a3 = e0 - e3;

            float o0 = tmp[1 * 8 + c] * kC1 + tmp[7 * 8 + c] * kS1;
            float o3 = tmp[1 * 8 + c] * kS1 - tmp[7 * 8 + c] * kC1;
            float o1 = tmp[5 * 8 + c] * kS3 + tmp[3 * 8 + c] * kC3;
            float o2 = tmp[5 * 8 + c] * kC3 - tmp[3 * 8 + c] * kS3;
            float b0 = o0 + o1, b1 = o0 - o1, b2 = o3 + o2, b3 = o3 - o2;
            float d1 = (b3 - b1) * kInvSqrt2;
            float d2 = (b3 + b1) * kInvSqrt2;

            const float outCol[8] = {
                a0 + b0, a1 + d2, a2 + d1, a3 - b2,
                a3 + b2, a2 - d1, a1 - d2, a0 - b0
            };
            for (int r = 0; r < 8; ++r) {
                int v = static_cast<int>(std::lround(outCol[r] * 0.25f)) + 128;
                dst[r * stride + c] = static_cast<uint8_t>(std::clamp(v, 0, 255));
            }
        }
    };

    int32_t dcPred[4] = {};
    uint32_t mcusSinceRestart = 0;
    for (uint32_t my = 0; my < mcuRows; ++my) {
        for (uint32_t mx = 0; mx < mcuCols; ++mx) {
            if (restartInterval > 0u && mcusSinceRestart == restartInterval) {
                bitBuf = 0; bitCnt = 0; hitMarker = false;
                while (sp + 1u < size && !(data[sp] == 0xFFu && data[sp + 1u] >= 0xD0u && data[sp + 1u] <= 0xD7u)) {
                    if (data[sp] == 0xFFu && data[sp + 1u] == 0xD9u) break;
                    ++sp;
                }
                if (sp + 1u < size && data[sp] == 0xFFu && data[sp + 1u] >= 0xD0u && data[sp + 1u] <= 0xD7u) sp += 2u;
                std::memset(dcPred, 0, sizeof(dcPred));
                mcusSinceRestart = 0;
            }
            for (uint32_t c = 0; c < out.components; ++c) {
                const uint16_t* qtbl = qt[comps[c].tq];
                for (uint8_t vy = 0; vy < comps[c].vSamp; ++vy) {
                    for (uint8_t hx = 0; hx < comps[c].hSamp; ++hx) {
                        int32_t blk[64] = {};
                        int dcSym = decodeHuff(dcHuff[comps[c].td]);
                        if (dcSym < 0 || dcSym > 11) return false;
                        dcPred[c] += extendDiff(dcSym);
                        blk[0] = dcPred[c] * static_cast<int32_t>(qtbl[0]);
                        int k = 1;
                        while (k < 64) {
                            int rs = decodeHuff(acHuff[comps[c].ta]);
                            if (rs < 0) return false;
                            if (rs == 0x00) break; // EOB
                            if (rs == 0xF0) { k += 16; continue; } // ZRL
                            k += (rs >> 4) & 0x0F;
                            int ssss = rs & 0x0F;
                            if (k >= 64 || ssss == 0 || ssss > 10) return false;
                            int pos = kZigZag8[k];
                            blk[pos] = extendDiff(ssss) * static_cast<int32_t>(qtbl[pos]);
                            ++k;
                        }
                        uint32_t bx = (mx * comps[c].hSamp + hx) * 8u;
                        uint32_t by = (my * comps[c].vSamp + vy) * 8u;
                        idct8x8(blk, &planes[c][static_cast<size_t>(by) * planeStride[c] + bx], planeStride[c]);
                    }
                }
            }
            ++mcusSinceRestart;
        }
    }

    out.pixels.resize(static_cast<size_t>(out.width) * out.height * out.components);
    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            uint8_t* dst = &out.pixels[(static_cast<size_t>(y) * out.width + x) * out.components];
            for (uint32_t c = 0; c < out.components; ++c) {
                uint32_t sx = (x * comps[c].hSamp) / maxH;
                uint32_t sy = (y * comps[c].vSamp) / maxV;
                dst[c] = planes[c][static_cast<size_t>(sy) * planeStride[c] + sx];
            }
        }
    }
    return true;
}

} // namespace DetailBlpJpeg

} // namespace Formats
