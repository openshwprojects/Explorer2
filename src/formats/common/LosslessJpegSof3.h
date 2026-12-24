#pragma once
// LosslessJpegSof3.h — Lossless JPEG (ITU-T T.81 Annex H, SOF3), as camera raw files and DNG use it
// Part of ImageFormatCommon.h, which includes it in order; not included on its own.

namespace Formats {
namespace DetailVectorAndRawImg {

// ITU-T T.81 Annex H Lossless JPEG (SOF3 = 0xFFC3) Decoder
struct LosslessJpegResult {
    uint32_t width = 0;      // SOF3 X
    uint32_t height = 0;     // SOF3 Y
    uint32_t components = 0; // SOF3 Nf (1..4)
    uint16_t precision = 0;  // SOF3 P (2..16)
    bool isLossyJpeg = false;
    std::vector<uint16_t> samples; // Interleaved [Y][X][Nf]
};

inline bool DecodeLosslessJpegSOF3(const uint8_t* data, size_t size, LosslessJpegResult& out) {
    out = LosslessJpegResult{};
    if (size < 16 || data[0] != 0xFF || data[1] != 0xD8) return false;

    struct HuffTable {
        bool valid = false;
        int32_t minCode[17] = {};
        int32_t maxCode[17] = {};
        int32_t valPtr[17]  = {};
        uint8_t syms[256]   = {};
    };
    HuffTable huff[4];

    struct CompInfo {
        uint8_t id = 0;
        uint8_t hSamp = 1;
        uint8_t vSamp = 1;
        uint8_t td = 0;
    };
    CompInfo comps[4] = {};

    bool hasSof3 = false;
    uint16_t restartInterval = 0;
    uint8_t predictor = 1;
    uint8_t pointTransform = 0;
    size_t scanPos = 0;

    size_t p = 2;
    while (p + 2 <= size) {
        if (data[p] != 0xFF) { ++p; continue; }
        while (p < size && data[p] == 0xFF) ++p;
        if (p >= size) break;
        uint8_t marker = data[p++];
        if (marker == 0xD8 || marker == 0x00 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (marker == 0xD9) break;
        if (marker == 0xC0 || marker == 0xC1 || marker == 0xC2 || marker == 0xC9 || marker == 0xCA) {
            out.isLossyJpeg = true;
            return false;
        }
        if (p + 2 > size) return false;
        uint16_t segLen = DetailLayeredAndHdrImg::RdU16BE(data + p);
        if (segLen < 2 || p + segLen > size) return false;
        const uint8_t* seg = data + p + 2;
        size_t payloadLen = segLen - 2;

        if (marker == 0xC4) { // DHT
            size_t q = 0;
            while (q + 17 <= payloadLen) {
                uint8_t tcTh = seg[q++];
                uint8_t th = tcTh & 0x0Fu;
                if (th >= 4) return false;
                uint32_t totalSyms = 0;
                uint8_t counts[16];
                for (int i = 0; i < 16; ++i) {
                    counts[i] = seg[q + i];
                    totalSyms += counts[i];
                }
                q += 16;
                if (totalSyms > 256 || q + totalSyms > payloadLen) return false;

                HuffTable& ht = huff[th];
                ht = HuffTable{};
                std::memcpy(ht.syms, seg + q, totalSyms);
                q += totalSyms;

                int32_t code = 0;
                int32_t symIdx = 0;
                for (int len = 1; len <= 16; ++len) {
                    if (counts[len - 1] == 0) {
                        ht.maxCode[len] = -1;
                    } else {
                        ht.valPtr[len] = symIdx;
                        ht.minCode[len] = code;
                        code += static_cast<int32_t>(counts[len - 1]) - 1;
                        ht.maxCode[len] = code;
                        symIdx += counts[len - 1];
                        ++code;
                    }
                    code <<= 1;
                }
                ht.valid = true;
            }
        } else if (marker == 0xDD && payloadLen >= 2) { // DRI
            restartInterval = DetailLayeredAndHdrImg::RdU16BE(seg);
        } else if (marker == 0xC3) { // SOF3 — Lossless JPEG
            if (payloadLen < 6) return false;
            uint8_t prec = seg[0];
            uint16_t h = DetailLayeredAndHdrImg::RdU16BE(seg + 1);
            uint16_t w = DetailLayeredAndHdrImg::RdU16BE(seg + 3);
            uint8_t nf = seg[5];
            if (prec < 2 || prec > 16 || w == 0 || h == 0 || nf < 1 || nf > 4) return false;
            if (payloadLen < 6u + static_cast<size_t>(nf) * 3u) return false;
            if (static_cast<uint64_t>(w) * h * nf > 64ull * 1024ull * 1024ull) return false;

            out.precision = prec;
            out.height = h;
            out.width = w;
            out.components = nf;
            for (uint8_t c = 0; c < nf; ++c) {
                comps[c].id    = seg[6 + c * 3 + 0];
                uint8_t hv     = seg[6 + c * 3 + 1];
                comps[c].hSamp = std::max<uint8_t>(1, static_cast<uint8_t>((hv >> 4) & 0x0Fu));
                comps[c].vSamp = std::max<uint8_t>(1, static_cast<uint8_t>(hv & 0x0Fu));
                if (comps[c].hSamp > 4 || comps[c].vSamp > 4) return false;
            }
            hasSof3 = true;
        } else if (marker == 0xDA) { // SOS
            if (!hasSof3 || payloadLen < 4) return false;
            uint8_t ns = seg[0];
            if (ns != out.components || payloadLen < 1u + static_cast<size_t>(ns) * 2u + 3u) return false;
            for (uint8_t c = 0; c < ns; ++c) {
                uint8_t cs = seg[1 + c * 2 + 0];
                uint8_t td = static_cast<uint8_t>((seg[1 + c * 2 + 1] >> 4) & 0x0Fu);
                if (td >= 4 || !huff[td].valid) return false;
                bool matched = false;
                for (uint8_t k = 0; k < ns; ++k) {
                    if (comps[k].id == cs) { comps[k].td = td; matched = true; break; }
                }
                if (!matched) comps[c].td = td;
            }
            predictor = seg[1 + ns * 2 + 0];
            pointTransform = static_cast<uint8_t>(seg[1 + ns * 2 + 2] & 0x0Fu);
            if (predictor > 7 || pointTransform >= out.precision) return false;
            scanPos = p + segLen;
            break;
        }
        p += segLen;
    }

    if (!hasSof3 || scanPos == 0 || scanPos >= size) return false;

    uint32_t bitBuf = 0;
    int bitCount = 0;
    size_t sp = scanPos;
    bool hitMarker = false;

    auto refillBits = [&]() {
        while (bitCount <= 24) {
            if (hitMarker || sp >= size) {
                bitBuf <<= 8;
                bitCount += 8;
                continue;
            }
            uint8_t b = data[sp++];
            if (b == 0xFF) {
                if (sp >= size) {
                    hitMarker = true;
                    bitBuf <<= 8;
                    bitCount += 8;
                    continue;
                }
                uint8_t nx = data[sp];
                if (nx == 0x00) {
                    ++sp; // Stuffed 0xFF00 -> literal 0xFF byte
                } else {
                    --sp; // Rewind onto 0xFF marker for restart/EOI handling
                    hitMarker = true;
                    bitBuf <<= 8;
                    bitCount += 8;
                    continue;
                }
            }
            bitBuf = (bitBuf << 8) | b;
            bitCount += 8;
        }
    };

    auto getBits = [&](int n) -> uint32_t {
        if (n <= 0) return 0;
        if (bitCount < n) refillBits();
        bitCount -= n;
        return (bitBuf >> bitCount) & ((1u << n) - 1u);
    };

    auto decodeDiff = [&](const HuffTable& ht) -> int32_t {
        int32_t code = 0;
        int ssss = -1;
        for (int len = 1; len <= 16; ++len) {
            if (bitCount < 1) refillBits();
            --bitCount;
            code = (code << 1) | static_cast<int32_t>((bitBuf >> bitCount) & 1u);
            if (code <= ht.maxCode[len]) {
                int idx = ht.valPtr[len] + (code - ht.minCode[len]);
                if (idx >= 0 && idx < 256) ssss = ht.syms[idx];
                break;
            }
        }
        if (ssss < 0) return 0;
        if (ssss == 0) return 0;
        if (ssss == 16) return 32768; // ITU-T T.81 Table H.2: SSSS=16 uses 0 extra bits
        if (ssss > 16) return 0;
        uint32_t v = getBits(ssss);
        if ((v & (1u << (ssss - 1))) == 0) {
            return static_cast<int32_t>(v) - static_cast<int32_t>((1u << ssss) - 1u);
        }
        return static_cast<int32_t>(v);
    };

    uint8_t maxH = 1, maxV = 1;
    for (uint32_t c = 0; c < out.components; ++c) {
        maxH = std::max(maxH, comps[c].hSamp);
        maxV = std::max(maxV, comps[c].vSamp);
    }

    uint32_t mcuCols = (out.width + maxH - 1u) / maxH;
    uint32_t mcuRows = (out.height + maxV - 1u) / maxV;
    std::vector<uint16_t> planes[4];
    uint32_t planeW[4] = {}, planeH[4] = {};
    for (uint32_t c = 0; c < out.components; ++c) {
        planeW[c] = mcuCols * comps[c].hSamp;
        planeH[c] = mcuRows * comps[c].vSamp;
        planes[c].assign(static_cast<size_t>(planeW[c]) * planeH[c], 0);
    }

    const int32_t initPred = 1 << (out.precision - pointTransform - 1);
    uint32_t mcusSinceRestart = 0;
    uint32_t restartStartPx[4] = { 0, 0, 0, 0 };
    uint32_t restartStartPy[4] = { 0, 0, 0, 0 };

    for (uint32_t my = 0; my < mcuRows; ++my) {
        for (uint32_t mx = 0; mx < mcuCols; ++mx) {
            if (restartInterval > 0 && mcusSinceRestart == restartInterval) {
                bitBuf = 0;
                bitCount = 0;
                hitMarker = false;
                while (sp + 1 < size && !(data[sp] == 0xFF && data[sp + 1] >= 0xD0 && data[sp + 1] <= 0xD7)) {
                    if (data[sp] == 0xFF && data[sp + 1] == 0xD9) break;
                    ++sp;
                }
                if (sp + 1 < size && data[sp] == 0xFF && data[sp + 1] >= 0xD0 && data[sp + 1] <= 0xD7) {
                    sp += 2;
                }
                mcusSinceRestart = 0;
                for (uint32_t c = 0; c < out.components; ++c) {
                    restartStartPx[c] = mx * comps[c].hSamp;
                    restartStartPy[c] = my * comps[c].vSamp;
                }
            }

            for (uint32_t c = 0; c < out.components; ++c) {
                const HuffTable& ht = huff[comps[c].td];
                uint32_t pw = planeW[c];
                for (uint8_t vy = 0; vy < comps[c].vSamp; ++vy) {
                    uint32_t py = my * comps[c].vSamp + vy;
                    for (uint8_t hx = 0; hx < comps[c].hSamp; ++hx) {
                        uint32_t px = mx * comps[c].hSamp + hx;
                        int32_t pred = 0;
                        if (mcusSinceRestart == 0 && vy == 0 && hx == 0) {
                            pred = initPred;
                        } else if (py == restartStartPy[c] && px > restartStartPx[c]) {
                            pred = planes[c][static_cast<size_t>(py) * pw + (px - 1u)];
                        } else if (px == 0) {
                            pred = planes[c][static_cast<size_t>(py - 1u) * pw + 0u];
                        } else {
                            int32_t ra = planes[c][static_cast<size_t>(py) * pw + (px - 1u)];
                            int32_t rb = planes[c][static_cast<size_t>(py - 1u) * pw + px];
                            int32_t rc = planes[c][static_cast<size_t>(py - 1u) * pw + (px - 1u)];
                            switch (predictor) {
                                case 0: pred = 0; break;
                                case 1: pred = ra; break;
                                case 2: pred = rb; break;
                                case 3: pred = rc; break;
                                case 4: pred = ra + rb - rc; break;
                                case 5: pred = ra + ((rb - rc) >> 1); break;
                                case 6: pred = rb + ((ra - rc) >> 1); break;
                                case 7: pred = (ra + rb) >> 1; break;
                                default: pred = ra; break;
                            }
                        }
                        int32_t diff = decodeDiff(ht);
                        planes[c][static_cast<size_t>(py) * pw + px] = static_cast<uint16_t>((pred + diff) & 0xFFFF);
                    }
                }
            }
            ++mcusSinceRestart;
        }
    }

    out.samples.resize(static_cast<size_t>(out.width) * out.height * out.components);
    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            size_t dstBase = (static_cast<size_t>(y) * out.width + x) * out.components;
            for (uint32_t c = 0; c < out.components; ++c) {
                uint32_t sx = (x * comps[c].hSamp) / maxH;
                uint32_t sy = (y * comps[c].vSamp) / maxV;
                uint16_t rawVal = planes[c][static_cast<size_t>(sy) * planeW[c] + sx];
                out.samples[dstBase + c] = static_cast<uint16_t>(rawVal << pointTransform);
            }
        }
    }
    return true;
}

} // namespace DetailVectorAndRawImg
} // namespace Formats
