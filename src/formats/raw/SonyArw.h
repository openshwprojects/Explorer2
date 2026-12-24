#pragma once
// SonyArw.h — Sony Alpha camera raw files (.arw): ARW 1 and 2, packed 12 bit; the levels, gains and colours of the camera
// A file is a TIFF. Its samples come compressed with a loss (ARW 2: a byte each, brought to 14 bits by a tone curve),
// without (ARW 1, or lossless JPEG in tiles), or plain in 16 bits. What the numbers mean stands in the raw IFD of newer
// cameras, and in the SR2 data, an encrypted IFD, of all.

namespace Formats {

namespace DetailVectorAndRawImg {

inline void ReadSonyTag(uint16_t tag, uint16_t type, uint32_t count, const uint8_t* p, size_t avail, bool be, SonyMetaParams& out) {
    const uint32_t unit = (type == 3 || type == 8) ? 2u : (type == 4 || type == 9) ? 4u : 0u;
    if (unit == 0u || count == 0u || count > 64u || static_cast<size_t>(count) * unit > avail) return;
    auto at = [&](uint32_t i) -> int32_t {
        if (unit == 4u) return static_cast<int32_t>(Rd32(p + i * 4u, be));
        return type == 8 ? static_cast<int16_t>(Rd16(p + i * 2u, be)) : static_cast<int32_t>(Rd16(p + i * 2u, be));
    };
    switch (tag) {
    case 0x7010: { // four points of the tone curve; between them each step adds 1, 2, 4, 8, 16
        if (count < 4u) return;
        uint32_t pts[6] = { 0, 0, 0, 0, 0, 4095 };
        for (uint32_t i = 0; i < 4u; ++i) pts[i + 1u] = (static_cast<uint32_t>(at(i)) >> 2) & 0xFFFu;
        std::vector<uint16_t> lut(4096);
        for (uint32_t i = 0; i < 4096u; ++i) lut[i] = static_cast<uint16_t>(i);
        for (uint32_t i = 0; i < 5u; ++i)
            for (uint32_t j = pts[i] + 1u; j <= pts[i + 1u]; ++j) lut[j] = static_cast<uint16_t>(lut[j - 1u] + (1u << i));
        out.curveLut = std::move(lut);
        break;
    }
    case 0x7038: if (count >= 2u && at(0) > 0 && at(1) > 0) { out.cropW = static_cast<uint32_t>(at(0)); out.cropH = static_cast<uint32_t>(at(1)); } break;
    case 0x7310: if (count >= 4u) for (uint32_t i = 0; i < 4u; ++i) out.black[i] = static_cast<float>(std::max(0, at(i))); break;
    case 0x787F: if (at(0) > 0) out.white = static_cast<float>(at(0)); break;
    case 0x7303: // G R B G
    case 0x7313: // R G G B
        if (count >= 4u && at(0) > 0 && at(1) > 0 && at(2) > 0 && at(3) > 0) {
            const bool grbg = (tag == 0x7303);
            out.wb[0] = static_cast<float>(at(grbg ? 1u : 0u));
            out.wb[1] = static_cast<float>(at(grbg ? 0u : 1u));
            out.wb[2] = static_cast<float>(at(grbg ? 2u : 3u));
        }
        break;
    case 0x7800: { // colours of the sensor to sRGB
        if (count < 9u) return;
        float m[9];
        for (uint32_t r = 0; r < 3u; ++r) {
            const int32_t sum = at(r * 3u) + at(r * 3u + 1u) + at(r * 3u + 2u);
            // such a matrix makes colours stronger: a diagonal above the sum of its row, else it is not one
            if (sum <= 0 || at(r * 4u) < sum || at(r * 4u) > sum * 4) return;
            for (uint32_t c = 0; c < 3u; ++c) m[r * 3u + c] = static_cast<float>(at(r * 3u + c)) / static_cast<float>(sum);
        }
        std::copy(m, m + 9, out.camToSrgb);
        out.hasMatrix = true;
        break;
    }
    default: break;
    }
}

// The SR2 data: a small IFD that says where the encrypted one is, how long, and with which key
inline void ReadSonySr2Private(const uint8_t* data, size_t size, uint32_t ifdOff, bool be, SonyMetaParams& out) {
    if (ifdOff < 8u || static_cast<uint64_t>(ifdOff) + 2u > size) return;
    const uint32_t entries = Rd16(data + ifdOff, be);
    if (entries == 0u || entries > 256u || static_cast<uint64_t>(ifdOff) + 2u + entries * 12u > size) return;
    uint32_t off = 0, len = 0, key = 0;
    bool hasKey = false;
    for (uint32_t i = 0; i < entries; ++i) {
        const uint8_t* e = data + ifdOff + 2u + i * 12u;
        const uint16_t tag = Rd16(e, be);
        if (tag == 0x7200) off = Rd32(e + 8, be);
        else if (tag == 0x7201) len = Rd32(e + 8, be);
        else if (tag == 0x7221) { key = Rd32(e + 8, false); hasKey = true; }
    }
    len &= ~3u;
    if (!hasKey || off < 8u || len < 16u || len > 4u * 1024u * 1024u || static_cast<uint64_t>(off) + len > size) return;

    std::vector<uint8_t> plain(data + off, data + off + len);
    uint32_t pad[128] = {};
    for (int p = 0; p < 4; ++p) pad[p] = key = key * 48828125u + 1u;
    pad[3] = (pad[3] << 1) | ((pad[0] ^ pad[2]) >> 31);
    for (int p = 4; p < 127; ++p) pad[p] = ((pad[p - 4] ^ pad[p - 2]) << 1) | ((pad[p - 3] ^ pad[p - 1]) >> 31);
    for (uint32_t i = 0, p = 127u; i + 4u <= len; i += 4u, ++p) {
        pad[p & 127u] = pad[(p + 1u) & 127u] ^ pad[(p + 65u) & 127u];
        for (uint32_t k = 0; k < 4u; ++k) plain[i + k] ^= static_cast<uint8_t>(pad[p & 127u] >> (24u - 8u * k));
    }

    const uint32_t n = Rd16(plain.data(), be);
    if (n == 0u || n > 1024u || 2u + static_cast<size_t>(n) * 12u > len) return;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* e = plain.data() + 2u + i * 12u;
        const uint16_t tag = Rd16(e, be), type = Rd16(e + 2, be);
        const uint32_t count = Rd32(e + 4, be), value = Rd32(e + 8, be);
        const uint32_t unit = (type == 3 || type == 8) ? 2u : 4u;
        if (count > 64u) continue;
        if (count * unit <= 4u) ReadSonyTag(tag, type, count, e + 8, 4u, be, out);
        else if (value >= off && value - off < len) ReadSonyTag(tag, type, count, plain.data() + (value - off), len - (value - off), be, out); // offsets count from the start of the file
    }
}

// ARW 1: column by column from the right, the even rows before the odd ones, as 12-bit differences in one fixed Huffman code
inline bool UnpackSonyArw1Sensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    std::vector<uint16_t>& outSamples)
{
    static constexpr uint16_t kCodes[18] = { // length, bits of the difference
        0xF11, 0xF10, 0xE0F, 0xD0E, 0xC0D, 0xB0C, 0xA0B, 0x90A, 0x809, 0x708, 0x607, 0x506, 0x405, 0x304, 0x303, 0x300, 0x202, 0x201 };
    if (!src || srcLen < 16 || width == 0 || height == 0) return false;
    std::vector<uint16_t> table(32768);
    size_t n = 0;
    for (const uint16_t c : kCodes) for (uint32_t i = 32768u >> (c >> 8); i > 0u && n < table.size(); --i) table[n++] = c;
    outSamples.assign(static_cast<size_t>(width) * height, 0);
    const uint32_t coded = height + 8u; // more rows than the file says
    uint64_t acc = 0;
    int bits = 0;
    size_t pos = 0;
    auto fill = [&](int need) { while (bits < need) { acc = (acc << 8) | (pos < srcLen ? src[pos] : 0u); ++pos; bits += 8; } };
    int32_t sum = 0;
    for (uint32_t col = width; col-- > 0u;) {
        for (uint32_t pass = 0; pass < 2u; ++pass) for (uint32_t row = pass; row < coded; row += 2u) {
            fill(15);
            const uint16_t c = table[(acc >> (bits - 15)) & 0x7FFFu];
            bits -= c >> 8;
            const int len = c & 0xFF;
            if (len > 0) {
                fill(len);
                bits -= len;
                int32_t d = static_cast<int32_t>((acc >> bits) & ((1u << len) - 1u));
                if (!(d >> (len - 1))) d -= (1 << len) - 1;
                sum += d;
            }
            if (sum < 0 || sum > 4095) return false;
            if (row < height) outSamples[static_cast<size_t>(row) * width + col] = static_cast<uint16_t>(sum);
        }
        if (pos > srcLen + 8u) return false; // the data ended before the picture
    }
    return true;
}

// Packed 12 bit samples, two in three bytes, the low bits first
inline bool UnpackSony12BitSensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    std::vector<uint16_t>& outSamples)
{
    const size_t row = (static_cast<size_t>(width) * 12u + 7u) / 8u;
    if (!src || width == 0 || srcLen / row < height) return false;
    outSamples.assign(static_cast<size_t>(width) * height, 0);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* p = src + row * y;
        uint16_t* d = &outSamples[static_cast<size_t>(y) * width];
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* q = p + x / 2u * 3u;
            d[x] = static_cast<uint16_t>((x & 1u) ? ((q[1] >> 4) | (q[2] << 4)) : (q[0] | ((q[1] & 15) << 8)));
        }
    }
    return true;
}

// ============================================================================
// 2. Sony Alpha ARW2 Delta-Compressed Raw Unpacker (Compression == 32767)
// ============================================================================
inline bool UnpackSonyArw2Sensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    const uint16_t* optCurveLut4096,
    std::vector<uint16_t>& outSamples)
{
    // Two blocks of 16 bytes hold the even and the odd ones of 32 pixels: the highest and the lowest value in 11 bits, where
    // they stand, and the other 14 as 7 bit steps from the lowest. A width that is no multiple of 32 leaves columns without data.
    if (!src || width < 32 || height == 0) return false;
    size_t neededBytes = static_cast<size_t>(width) * height;
    if (srcLen < neededBytes) return false;

    uint16_t level[2048];
    for (uint32_t i = 0; i < 2048u; ++i) level[i] = optCurveLut4096 ? optCurveLut4096[i * 2u] : static_cast<uint16_t>(i * 2u);
    outSamples.assign(neededBytes, 0u);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* rowSrc = src + static_cast<size_t>(y) * width;
        uint16_t* rowDst = &outSamples[static_cast<size_t>(y) * width];
        uint32_t x0 = 0;
        for (; x0 + 32u <= width; x0 += 32u) {
            for (uint32_t parity = 0; parity < 2u; ++parity) {
                const uint8_t* blk = rowSrc + x0 + parity * 16u;
                uint8_t bytes[18] = {}; // two more: a damaged block has 15 steps
                std::memcpy(bytes, blk, 16);
                const uint32_t head = Rd32(bytes, false);
                const uint32_t maxV = head & 0x7FFu;
                const uint32_t minV = (head >> 11) & 0x7FFu;
                const uint32_t imax = (head >> 22) & 15u;
                const uint32_t imin = (head >> 26) & 15u;
                uint32_t bit = 30;
                int sh = 0;
                while (sh < 4 && static_cast<int32_t>(0x80u << sh) <= static_cast<int32_t>(maxV) - static_cast<int32_t>(minV)) ++sh;

                for (uint32_t i = 0; i < 16u; ++i) {
                    uint32_t pix11 = 0u;
                    if (i == imax) pix11 = maxV;
                    else if (i == imin) pix11 = minV;
                    else {
                        const uint32_t step = ((bytes[bit >> 3] | (static_cast<uint32_t>(bytes[(bit >> 3) + 1u]) << 8)) >> (bit & 7u)) & 0x7Fu;
                        pix11 = std::min<uint32_t>(2047u, (step << sh) + minV);
                        bit += 7u;
                    }

                    rowDst[x0 + i * 2u + parity] = level[pix11];
                }
            }
        }
        for (; x0 < width; ++x0) rowDst[x0] = rowDst[x0 - 2u];
    }
    return true;
}

} // namespace DetailVectorAndRawImg

inline bool DecodeSonyArw(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    return DetailVectorAndRawImg::ParseTiffRawIfds(data, size, L"Sony Alpha ARW RAW (.arw)", outInfo);
}

} // namespace Formats
