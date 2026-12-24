#pragma once
// OlympusOrf.h - Olympus / OM System sensor data: the adaptive code of 12 and 14 bits and the plain packings (.orf)

namespace Formats {

namespace DetailVectorAndRawImg {

// The maker note holds the gains, levels, the picture's place and the constants of the packing
inline void ParseOlympusMakerNote(const uint8_t* data, size_t size, const uint8_t* mn, size_t mnLen, bool fileBe, OlympusMetaParams& out) {
    if (!mn || mnLen < 20) return;
    const uint8_t* base = mn;          // offsets count from the note, in old files from the start of the file
    size_t baseLen = mnLen, at = 0;
    bool be = fileBe;
    if (std::memcmp(mn, "OLYMPUS\0", 8) == 0) {
        be = mn[8] == 'M';
        at = 12;
    } else if (std::memcmp(mn, "OM SYSTEM\0", 10) == 0) {
        be = mn[12] == 'M';
        at = 16;
    } else if (std::memcmp(mn, "OLYMP\0", 6) == 0) {
        base = data;
        baseLen = size;
        at = static_cast<size_t>(mn - data) + 8u;
    } else {
        return;
    }
    auto gains = [&](float red, float blue) {
        if (red <= 0.0f || blue <= 0.0f) return;
        out.wb[0] = red / 256.0f;
        out.wb[1] = 1.0f;
        out.wb[2] = blue / 256.0f;
    };
    size_t processing = 0;
    for (int part = 0; part < 2; ++part) {
        if (part == 1) {
            if (processing == 0) return;
            at = processing;
        }
        if (at + 2u > baseLen) return;
        const uint16_t entries = Rd16(base + at, be);
        if (at + 2u + static_cast<size_t>(entries) * 12u > baseLen) return;
        float red = 0.0f, blue = 0.0f;
        for (uint16_t i = 0; i < entries; ++i) {
            const uint8_t* const ent = base + at + 2u + static_cast<size_t>(i) * 12u;
            const uint16_t tag = Rd16(ent, be);
            uint16_t type = 0;
            uint32_t count = 0;
            const uint8_t* p = GetTiffTagPayload(base, baseLen, ent, be, type, count);
            if (!p) continue;
            const uint32_t v = type == 4 || type == 13 ? Rd32(p, be) : type == 3 || type == 8 ? Rd16(p, be) : p[0];
            if (part == 0) {
                if (tag == 0x2040) processing = type == 7 ? static_cast<size_t>(p - base) : v;
                else if (tag == 0x1017 && type == 3) red = static_cast<float>(v);
                else if (tag == 0x1018 && type == 3) blue = static_cast<float>(v);
                else if (tag == 0x102C && v >= 10 && v <= 14) out.bits = static_cast<uint16_t>(v);
                else if (tag == 0x1012 && type == 3 && count >= 4) for (int k = 0; k < 4; ++k) out.black[k] = Rd16(p + k * 2, be);
            } else if (tag == 0x0100 && type == 3 && count >= 2) {
                gains(Rd16(p, be), Rd16(p + 2, be));
            } else if (tag == 0x0600 && type == 3 && count >= 4) {
                for (int k = 0; k < 4; ++k) out.black[k] = Rd16(p + k * 2, be);
            } else if (tag == 0x0611 && v >= 10 && v <= 16) {
                out.bits = static_cast<uint16_t>(v);
            } else if (tag >= 0x0612 && tag <= 0x0615) { // left, top, width, height
                out.crop[tag - 0x0612] = v;
            } else if (tag >= 0x0640 && tag <= 0x0653 && type == 3) {
                out.code[tag - 0x0640] = static_cast<int32_t>(v);
            }
        }
        if (part == 0) gains(red, blue);
    }
}

// 12 bits a sample: words of four bytes, read from their top, or ten samples from the lowest bit up and an empty byte
inline bool UnpackOlympusPlain(const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height, std::vector<uint16_t>& out)
{
    const size_t count = static_cast<size_t>(width) * height;
    if (srcLen * 2u == count * 3u && (srcLen & 3u) == 0) {
        out.assign(count, 0);
        uint64_t acc = 0;
        int have = 0;
        for (size_t i = 0, at = 0; i < count; ++i) {
            if (have < 12) {
                acc = acc << 32 | Rd32(src + at, false);
                at += 4;
                have += 32;
            }
            have -= 12;
            out[i] = static_cast<uint16_t>(acc >> have & 0xFFFu);
        }
        return true;
    }
    if (srcLen * 5u == count * 8u && width % 10u == 0) {
        out.assign(count, 0);
        for (size_t i = 0; i < count; ++i) {
            const uint8_t* const q = src + i / 10u * 16u + i % 10u / 2u * 3u;
            out[i] = static_cast<uint16_t>(i & 1u ? q[1] >> 4 | q[2] << 4 : q[0] | (q[1] & 15) << 8);
        }
        return true;
    }
    return false;
}

// Each sample is guessed from its neighbours of the same colour; the length of the code for the rest follows the size of
// the one before. The constants of that rule stand in the maker note, else those of all 12 bit files count
inline bool UnpackOlympusOrfSensor(
    const uint8_t* src, size_t srcLen, uint32_t width, uint32_t height,
    const OlympusMetaParams& m, std::vector<uint16_t>& outSamples)
{
    if (!src || width < 2 || (width & 1u) != 0u || height < 2) return false;
    auto constant = [&](uint32_t tag) { return m.code[tag - 0x640u]; };
    const int cut = constant(0x640), nearBits = constant(0x641), lowBits = constant(0x643), slow = constant(0x644), spread = constant(0x645) & 31;
    const int32_t start = constant(0x642), calm = constant(0x646), zeros = constant(0x652);
    const int most = constant(0x651);
    const size_t skip = static_cast<size_t>(std::max(0, constant(0x653))) + 2u;
    if (cut > 8 || nearBits > 16 || lowBits > 2 || slow > 15 || zeros < 1 || zeros > 16 || skip > 64 || srcLen <= skip + 4u) return false;

    const uint8_t* q = src + skip;
    const uint8_t* const end = src + srcLen;
    uint64_t acc = 0;
    int have = 0, borrowed = 0;
    size_t wrong = 0;
    const size_t count = static_cast<size_t>(width) * height;
    const int32_t limit = 1 << std::clamp<int>(m.bits, 10, 16);
    outSamples.assign(count, 0u);

    for (uint32_t y = 0; y < height; ++y) {
        struct { int32_t size = 0, mean = 0, run = 0; } state[2];
        uint16_t* const row = &outSamples[static_cast<size_t>(y) * width];
        const uint16_t* const above = y < 2u ? nullptr : row - static_cast<size_t>(width) * 2u;
        for (uint32_t x = 0; x < width; ++x) {
            while (have <= 56) {
                acc = acc << 8 | (q < end ? *q : 0u);
                if (q < end) ++q; else borrowed += 8;
                have += 8;
            }
            auto take = [&](int n) -> int32_t {
                have -= n;
                return static_cast<int32_t>(acc >> have & ((1ull << n) - 1ull));
            };
            auto& s = state[x & 1u];
            const bool quiet = s.run >= calm;
            const int from = quiet ? constant(0x648) : constant(0x650), least = quiet ? constant(0x647) : constant(0x649);
            const int bits = std::min(most, least + 1 + std::max(static_cast<int>(std::bit_width(static_cast<uint32_t>(s.size))) - from, -1));
            if (bits < 0 || bits > 15) return false;

            const int32_t sign = -take(1), low = take(lowBits), rest = take(cut);
            int32_t high = 0;
            while (high < zeros && (acc >> (have - 1 - high) & 1u) == 0) ++high;
            if (high < zeros) {
                have -= high + 1;
            } else {
                have -= zeros;
                high = take(15 - bits);
                --have;
            }
            s.size = high << bits | take(bits);
            int32_t diff = s.size ^ sign;
            if (lowBits) {
                diff += s.mean;
                s.mean = slow == 15 ? 0 : (lowBits == 2 ? diff * 3 + s.mean : diff + s.mean) >> slow;
            }
            s.run = s.size > (1 << spread) ? 0 : s.run + 1;

            int32_t guess = start;
            if (above && x >= 2u) {
                const int32_t w = row[x - 2u] >> cut, n = above[x] >> cut, nw = above[x - 2u] >> cut;
                if ((w < nw && nw < n) || (n < nw && nw < w)) {
                    guess = std::abs(w - nw) > (1 << nearBits) || std::abs(n - nw) > (1 << nearBits) ? w + n - nw : (w + n) >> 1;
                } else {
                    guess = std::abs(w - nw) > std::abs(n - nw) ? w : n;
                }
            } else if (above) {
                guess = above[x] >> cut;
            } else if (x >= 2u) {
                guess = row[x - 2u] >> cut;
            }
            const int32_t v = (guess + ((diff * (1 << lowBits)) | low)) * (1 << cut) + rest;
            if (v < 0 || v >= limit) ++wrong;
            row[x] = static_cast<uint16_t>(std::clamp(v, 0, limit - 1));
        }
        if (borrowed > have || wrong > count / 1000u + 64u) return false;
    }
    return true;
}

} // namespace DetailVectorAndRawImg

inline bool DecodeOlympusOrf(const uint8_t* data, size_t size, ExtendedImageInfo& outInfo) {
    return DetailVectorAndRawImg::ParseTiffRawIfds(data, size, L"Olympus ORF RAW (.orf)", outInfo);
}

} // namespace Formats
