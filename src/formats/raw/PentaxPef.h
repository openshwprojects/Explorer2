#pragma once
// PentaxPef.h — Pentax PEF Lossless Huffman & MakerNote CFA RAW Decoder (.pef)

namespace Formats {

namespace DetailVectorAndRawImg {

// ============================================================================
// 6. Pentax PEF Lossless Huffman Sensor Unpacker (Compression == 65535)
// ============================================================================
inline void ParsePentaxMakerNote(
    const uint8_t* tiffData, size_t tiffSize,
    const uint8_t* mn, size_t mnLen,
    bool parentBe, PentaxMetaParams& out)
{
    if (!mn || mnLen < 10) return;
    size_t ifdOff = 0;
    bool be = parentBe;
    if (mnLen >= 8 && std::memcmp(mn, "AOC\0", 4) == 0) {
        if (mn[4] == 'M' && mn[5] == 'M') be = true;
        else if (mn[4] == 'I' && mn[5] == 'I') be = false;
        ifdOff = 6;
    } else if (mnLen >= 12 && std::memcmp(mn, "PENTAX \0", 8) == 0) {
        if (mn[8] == 'M' && mn[9] == 'M') be = true;
        else if (mn[8] == 'I' && mn[9] == 'I') be = false;
        ifdOff = 10;
    } else {
        return;
    }
    if (ifdOff + 2u > mnLen) return;
    uint16_t nEnt = Rd16(mn + ifdOff, be);
    if (nEnt == 0 || nEnt > 512 || ifdOff + 2u + static_cast<size_t>(nEnt) * 12u > mnLen) return;

    for (uint16_t e = 0; e < nEnt; ++e) {
        const uint8_t* ent = mn + ifdOff + 2u + static_cast<size_t>(e) * 12u;
        uint16_t tag = Rd16(ent, be);
        if (tag == 0x0038u || tag == 0x0039u || tag == 0x0200u || tag == 0x0201u) {
            // Where the picture lies on the sensor, its size, black levels, gains of red, green, green, blue
            const uint32_t n = tag < 0x0200u ? 2u : 4u;
            const uint32_t at = Rd32(ent + 8, be);
            const uint8_t* p = n == 2u ? ent + 8 : nullptr;
            if (n == 4u && tiffData && at >= 8u && static_cast<uint64_t>(at) + 8u <= tiffSize) p = tiffData + at;
            if (!p || Rd16(ent + 2, be) != 3 || Rd32(ent + 4, be) != n) continue;
            uint16_t v[4] = {};
            for (uint32_t k = 0; k < n; ++k) v[k] = Rd16(p + k * 2u, be);
            if (tag == 0x0038u) { out.crop[0] = v[0]; out.crop[1] = v[1]; }
            if (tag == 0x0039u) { out.crop[2] = v[0]; out.crop[3] = v[1]; }
            if (tag == 0x0200u) for (int k = 0; k < 4; ++k) out.black[k] = v[k];
            if (tag == 0x0201u) { out.wb[0] = v[0]; out.wb[1] = v[1]; out.wb[2] = v[3]; }
            continue;
        }
        if (tag != 0x0220u || !out.codes.empty()) continue; // Pentax Huffman Table tag

        uint16_t ftype = Rd16(ent + 2, be);
        uint32_t fcnt  = Rd32(ent + 4, be);
        uint32_t elemSz = TiffTypeElemSize(ftype);
        if (elemSz == 0 || fcnt == 0) continue;
        uint64_t totalBytes = static_cast<uint64_t>(fcnt) * elemSz;
        if (totalBytes < 16 || totalBytes > 4096) continue;

        const uint8_t* hp = nullptr;
        uint32_t rawOff = Rd32(ent + 8, be);
        if (tiffData && rawOff >= 8u && static_cast<uint64_t>(rawOff) + totalBytes <= tiffSize) {
            hp = tiffData + rawOff;
        } else if (static_cast<uint64_t>(rawOff) + totalBytes <= mnLen) {
            hp = mn + rawOff;
        }
        if (!hp) continue;

        // Each code stands in the upper of 12 bits, its length in a list behind; its place in the list is its meaning
        const uint32_t depth = (Rd16(hp, be) + 12u) & 15u;
        if (14u + depth * 3u > totalBytes) continue;
        std::vector<uint16_t> codes(4096, 0);
        bool ok = depth > 0u;
        for (uint32_t i = 0; i < depth && ok; ++i) {
            const uint32_t first = Rd16(hp + 14u + i * 2u, be), len = hp[14u + depth * 2u + i];
            ok = len >= 1u && len <= 12u && first < 4096u;
            for (uint32_t k = 0; ok && k < (4096u >> len) && first + k < 4096u; ++k) codes[first + k] = static_cast<uint16_t>(len | i << 8);
        }
        if (ok) out.codes = std::move(codes);
    }
}

inline bool UnpackPentaxPefHuffmanSensor(
    const uint8_t* src, size_t srcLen,
    uint32_t width, uint32_t height, uint16_t bps,
    const PentaxMetaParams& pm,
    std::vector<uint16_t>& outSamples)
{
    if (!src || srcLen < 4 || width < 2 || (width & 1u) != 0u || height == 0 || bps < 8 || bps > 16) return false;

    std::vector<uint16_t> codes = pm.codes; // for the next 12 bits: the length of the code, then the bits of the difference
    if (codes.empty()) {                    // the first cameras do not say their codes
        static constexpr uint8_t kLengths[13] = { 2, 2, 3, 3, 3, 4, 5, 6, 7, 8, 9, 10, 10 }, kOrder[13] = { 3, 4, 2, 5, 1, 6, 0, 7, 8, 9, 10, 11, 12 };
        for (int k = 0; k < 13; ++k) codes.insert(codes.end(), 4096u >> kLengths[k], static_cast<uint16_t>(kLengths[k] | kOrder[k] << 8));
        codes.resize(4096, 0);
    }

    const uint8_t* q = src;
    const uint8_t* const end = src + srcLen;
    uint64_t acc = 0;
    int have = 0, borrowed = 0;
    const int32_t maxVal = (1 << bps) - 1;
    outSamples.assign(static_cast<size_t>(width) * height, 0u);

    for (uint32_t row = 0; row < height; ++row) {
        uint16_t* const to = &outSamples[static_cast<size_t>(row) * width];
        int32_t pred[2] = { 0, 0 }; // the row begins with the values two rows above
        if (row >= 2u) {
            pred[0] = (to - static_cast<size_t>(width) * 2u)[0];
            pred[1] = (to - static_cast<size_t>(width) * 2u)[1];
        }
        for (uint32_t col = 0; col < width; ++col) {
            if (have < 32) {
                if (end - q >= 4) {
                    acc = acc << 32 | Rd32(q, true);
                    q += 4;
                } else {
                    for (int k = 0; k < 4; ++k) {
                        acc = acc << 8 | (q < end ? *q : 0u);
                        if (q < end) ++q; else borrowed += 8;
                    }
                }
                have += 32;
            }
            const uint32_t code = codes[acc >> (have - 12) & 0xFFFu];
            if (code == 0) return false;
            have -= static_cast<int>(code & 0xFFu);
            const int n = static_cast<int>(code >> 8);
            int32_t diff = 0;
            if (n > 0) {
                have -= n;
                diff = static_cast<int32_t>(acc >> have & ((1u << n) - 1u));
                if (diff >> (n - 1) == 0) diff -= (1 << n) - 1;
            }
            int32_t& v = pred[col & 1u];
            v += diff;
            if (v < 0 || v > 65535) return false;
            to[col] = static_cast<uint16_t>(std::min(v, maxVal));
        }
        if (borrowed > have) return false;
    }
    return true;
}

} // namespace DetailVectorAndRawImg

inline bool DecodePentaxPef(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    return DetailVectorAndRawImg::ParseTiffRawIfds(data, size, L"Pentax PEF RAW (.pef)", outInfo);
}

} // namespace Formats
