#pragma once
// NikonNef.h - Nikon sensor data: lossless, both lossy kinds, and the plain packings (.nef, .nrw)

namespace Formats {

namespace DetailVectorAndRawImg {

// The maker note holds what the samples need: predictors and value table (0x96), levels, gains and the picture's place
inline void ParseNikonMakerNote(const uint8_t* mn, size_t mnLen, NikonMetaParams& out) {
    if (!mn || mnLen < 18) return;
    const size_t base = std::memcmp(mn, "Nikon\0", 6) == 0 ? 10u : 0u; // a TIFF header of its own
    if (base + 8 > mnLen) return;
    const uint8_t* const tiff = mn + base;
    const size_t tiffLen = mnLen - base;
    const bool be = tiff[0] == 'M' && tiff[1] == 'M';
    if ((!be && (tiff[0] != 'I' || tiff[1] != 'I')) || Rd16(tiff + 2, be) != 42u) return;
    const uint32_t ifdOff = Rd32(tiff + 4, be);
    if (static_cast<uint64_t>(ifdOff) + 2u > tiffLen) return;
    const uint16_t entries = Rd16(tiff + ifdOff, be);
    if (static_cast<uint64_t>(ifdOff) + 2u + static_cast<uint64_t>(entries) * 12u > tiffLen) return;

    for (uint16_t i = 0; i < entries; ++i) {
        const uint8_t* const ent = tiff + ifdOff + 2u + static_cast<size_t>(i) * 12u;
        const uint16_t tag = Rd16(ent, be);
        uint16_t type = 0;
        uint32_t count = 0;
        const uint8_t* p = GetTiffTagPayload(tiff, tiffLen, ent, be, type, count);
        if (!p) continue;
        if (tag == 0x000C && type == 5 && count >= 3) { // gains of red, blue, green
            float v[3] = {};
            for (int k = 0; k < 3; ++k) {
                const uint32_t den = Rd32(p + k * 8 + 4, be);
                v[k] = den ? static_cast<float>(Rd32(p + k * 8, be)) / static_cast<float>(den) : 0.0f;
            }
            if (v[0] > 0.0f && v[1] > 0.0f && v[2] > 0.0f) {
                out.wb[0] = v[0];
                out.wb[1] = v[2];
                out.wb[2] = v[1];
            }
        } else if (tag == 0x003D && type == 3 && count >= 4) {
            for (int k = 0; k < 4; ++k) out.black[k] = Rd16(p + k * 2, be);
        } else if (tag == 0x0045 && type == 3 && count == 4) { // left, top, width, height
            for (int k = 0; k < 4; ++k) out.crop[k] = Rd16(p + k * 2, be);
        } else if (tag == 0x0093 && type == 3) {
            out.nefComp = Rd16(p, be);
        } else if (tag == 0x0096 && (type == 1 || type == 7)) {
            out.linearization.assign(p, p + std::min<size_t>(count, 1u << 17));
            out.be = be;
        }
    }
}

// Where nothing is compressed, the size tells the packing. Returns -1 when it is none of them. In files of the cameras
// whose model is "NIKON ..." (all but the first Coolpix) packed samples begin at the lowest bit
inline int UnpackNikonPlain(const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height, uint16_t bps, bool named, std::vector<uint16_t>& out)
{
    const size_t count = static_cast<size_t>(width) * height;
    if (count == 0) return -1;
    if (srcLen == count * 3u) return 0; // the small size: brightness and colour, not sensor data
    if (srcLen == count * 2u) {
        out.resize(count);
        for (size_t i = 0; i < count; ++i) out[i] = static_cast<uint16_t>(Rd16(src + i * 2u, true) >> (bps == 12 ? 4 : 0));
        return 1;
    }
    const size_t tens = (static_cast<size_t>(width) + 9u) / 10u * 16u;
    if (bps == 12 && srcLen == tens * height) { // each ten samples are followed by an empty byte
        out.assign(count, 0);
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* const row = src + tens * y;
            for (uint32_t x = 0; x < width; ++x) {
                const uint8_t* const q = row + x / 10u * 16u + x % 10u / 2u * 3u;
                out[static_cast<size_t>(y) * width + x] = static_cast<uint16_t>(x % 10u & 1u ? (q[1] & 15) << 8 | q[2] : q[0] << 4 | q[1] >> 4);
            }
        }
        return 1;
    }
    if (srcLen * 2u == count * 3u && !named) return UnpackRawSamplesFromBytes(src, srcLen, width, height, 1, 12, true, 1, out) ? 1 : 0;
    const size_t row14 = (static_cast<size_t>(width) * 7u / 4u + 15u) / 16u * 16u;
    const bool twelve = srcLen * 2u == count * 3u && (width & 1u) == 0;
    if (twelve || (bps == 14 && srcLen >= row14 * height && srcLen < row14 * height + 4096u)) {
        const size_t rowBytes = twelve ? static_cast<size_t>(width) * 3u / 2u : row14;
        const int bits = twelve ? 12 : 14;
        out.assign(count, 0);
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* q = src + rowBytes * y;
            uint32_t acc = 0;
            int have = 0;
            for (uint32_t x = 0; x < width; ++x) {
                for (; have < bits; have += 8) acc |= static_cast<uint32_t>(*q++) << have;
                out[static_cast<size_t>(y) * width + x] = static_cast<uint16_t>(acc & ((1u << bits) - 1u));
                acc >>= bits;
                have -= bits;
            }
        }
        return 1;
    }
    return -1;
}

inline bool UnpackNikonNefHuffmanSensor(
    const uint8_t* src, size_t srcLen,
    uint32_t width, uint32_t height, uint16_t bps,
    const NikonMetaParams& nm,
    std::vector<uint16_t>& outSamples)
{
    if (!src || srcLen < 4 || width < 2 || height == 0 || (bps != 12 && bps != 14)) return false;
    if (nm.nefComp == 8 || nm.nefComp > 10) return false; // the small size, "high efficiency"

    // How many codes have 1, 2, ... bits; then what each means: the bits of the difference (low digit) and
    // how many of them, from the lowest, are left out (high digit)
    static constexpr uint8_t kTrees[6][32] = {
        { 0,1,5,1,1,1,1,1,1,2,0,0,0,0,0,0, 5,4,3,6,2,7,1,0,8,9,11,10,12 },                          // 12 bits, lossy
        { 0,1,5,1,1,1,1,1,1,2,0,0,0,0,0,0, 0x39,0x5A,0x38,0x27,0x16,5,4,3,2,1,0,11,12,12 },         // its lower rows
        { 0,1,4,2,3,1,2,0,0,0,0,0,0,0,0,0, 5,4,6,3,7,2,8,1,9,0,10,11,12 },                          // 12 bits, lossless
        { 0,1,4,3,1,1,1,1,1,2,0,0,0,0,0,0, 5,6,4,7,8,3,9,2,1,0,10,11,12,13,14 },                    // 14 bits, lossy
        { 0,1,5,1,1,1,1,1,1,1,2,0,0,0,0,0, 8,0x5C,0x4B,0x3A,0x29,7,6,5,4,3,2,1,0,13,14 },           // its lower rows
        { 0,1,4,2,2,3,1,2,0,0,0,0,0,0,0,0, 7,6,8,5,9,4,10,3,11,12,2,0,1,13,14 }                     // 14 bits, lossless
    };

    // Predictors, then a table of values: whole, or as points of a curve together with the row where the codes change
    const std::vector<uint8_t>& t = nm.linearization;
    int tree = bps == 14 ? 3 : 0;
    int32_t before[2][2] = {};
    for (auto& r : before) r[0] = r[1] = 1 << (bps - 1);
    std::vector<uint16_t> values;
    uint32_t splitRow = 0;
    int32_t limit = 1 << bps;
    if (t.size() >= 10) {
        const uint8_t v0 = t[0], v1 = t[1];
        size_t at = v0 == 0x49 || v1 == 0x58 ? 2112u : 2u;
        if (at + 8u > t.size()) return false;
        if (v0 == 0x46) tree += 2;
        for (int k = 0; k < 4; ++k) before[k >> 1][k & 1] = Rd16(&t[at + static_cast<size_t>(k) * 2u], nm.be);
        at += 8u;
        const uint32_t points = at + 2u <= t.size() ? Rd16(&t[at], nm.be) : 0u;
        at += 2u;
        uint32_t step = points > 1 ? static_cast<uint32_t>(limit) / (points - 1u) : 0u;
        const bool curve = v0 == 0x44 && step > 0 && (v1 == 0x20 || (v1 == 0x40 && step > 3));
        if (curve || (v0 != 0x46 && points > 0 && points <= 0x4001u)) {
            if (at + static_cast<size_t>(points) * 2u > t.size()) return false;
            if (!curve) {
                values.resize(points);
                for (uint32_t i = 0; i < points; ++i) values[i] = Rd16(&t[at + i * 2u], nm.be);
            } else {
                if (v1 == 0x40) { step /= 4u; limit /= 4; }
                values.resize(static_cast<size_t>(limit));
                for (uint32_t i = 0; i < values.size(); ++i) {
                    const uint32_t k = std::min(i / step, points - 1u), part = i % step;
                    const uint32_t a = Rd16(&t[at + k * 2u], nm.be), b = Rd16(&t[at + std::min(k + 1u, points - 1u) * 2u], nm.be);
                    values[i] = static_cast<uint16_t>((a * (step - part) + b * part) / step);
                }
                if (t.size() >= 564u) splitRow = Rd16(&t[562], nm.be);
            }
            limit = static_cast<int32_t>(values.size());
        }
    } else if (nm.nefComp != 1 && nm.nefComp != 4) {
        tree += 2;
    }

    std::vector<uint16_t> lookup(65536); // length of the code, its meaning
    auto useTree = [&](int which) {
        std::fill(lookup.begin(), lookup.end(), static_cast<uint16_t>(0));
        size_t code = 0, k = 16;
        for (size_t len = 1; len <= 16; ++len) {
            for (int n = kTrees[which][len - 1]; n > 0 && k < 32 && code < 65536; --n, ++k) {
                const size_t span = static_cast<size_t>(1) << (16 - len);
                std::fill_n(lookup.begin() + code, span, static_cast<uint16_t>(len | static_cast<size_t>(kTrees[which][k]) << 8));
                code += span;
            }
        }
    };
    useTree(tree);

    const uint8_t* q = src;
    const uint8_t* const end = src + srcLen;
    uint64_t acc = 0;
    int have = 0, borrowed = 0;
    size_t wrong = 0;
    const size_t count = static_cast<size_t>(width) * height;
    outSamples.assign(count, 0);
    for (uint32_t y = 0; y < height; ++y) {
        if (splitRow && y == splitRow) useTree(tree + 1);
        uint16_t* const row = &outSamples[static_cast<size_t>(y) * width];
        int32_t* const first = before[y & 1u];
        int32_t pred[2] = {};
        for (uint32_t x = 0; x < width; ++x) {
            while (have < 32) {
                acc = acc << 8 | (q < end ? *q : 0u);
                if (q < end) ++q; else borrowed += 8;
                have += 8;
            }
            const uint16_t code = lookup[acc >> (have - 16) & 0xFFFFu];
            if (code == 0) return false;
            have -= code & 0xFF;
            const int len = code >> 8 & 15, cut = code >> 12;
            int32_t diff = 0;
            if (len) {
                have -= len - cut;
                const int32_t bits = static_cast<int32_t>(acc >> have & ((1u << (len - cut)) - 1u));
                diff = ((bits << 1) + 1) << cut >> 1;
                if ((diff & (1 << (len - 1))) == 0) diff -= (1 << len) - (cut ? 0 : 1);
            }
            int32_t& p = pred[x & 1u];
            if (x < 2u) p = first[x] += diff;
            else p += diff;
            if (p < 0 || p >= limit) ++wrong;
            const int32_t v = std::clamp(p, 0, limit - 1);
            row[x] = values.empty() ? static_cast<uint16_t>(v) : values[static_cast<size_t>(v)];
        }
        if (borrowed > have || wrong > count / 1000u + 64u) return false; // cut, or no such data at all
    }
    return true;
}

} // namespace DetailVectorAndRawImg

inline bool DecodeNikonNef(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    return DetailVectorAndRawImg::ParseTiffRawIfds(data, size, L"Nikon NEF RAW (.nef)", outInfo);
}

} // namespace Formats
