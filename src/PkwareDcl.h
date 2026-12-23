#pragma once
// PkwareDcl.h - "explode" of the PKWARE Data Compression Library: sectors of older Blizzard MPQ archives and ZIP
// method 10. The code lengths below are those of zlib's contrib/blast (Mark Adler), whose published example is a
// self-test (Stage15.Archives.BlizzardMpq...).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Explorer2::PkwareDcl {

namespace Detail {

struct Bits {
    const uint8_t* p;
    size_t n;
    size_t pos = 0; // in bits, least significant first
    bool over = false;
    uint32_t One() {
        if ((pos >> 3) >= n) { over = true; return 0u; }
        const uint32_t b = (p[pos >> 3] >> (pos & 7u)) & 1u;
        ++pos;
        return b;
    }
    uint32_t Take(uint32_t count) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < count; ++i) v |= One() << i;
        return v;
    }
};

// A canonical code whose bits are stored inverted. packed: a code length in the low four bits, how many further symbols
// have the same one in the high four.
struct Code {
    uint16_t count[16] = {};
    uint8_t symbol[256] = {};

    template <size_t N>
    explicit Code(const uint8_t (&packed)[N]) {
        uint8_t length[256] = {};
        size_t total = 0;
        for (uint8_t b : packed) {
            for (int k = 0; k <= (b >> 4) && total < 256u; ++k) length[total++] = b & 15u;
        }
        size_t at = 0;
        for (uint8_t len = 1; len < 16u; ++len) {
            for (size_t s = 0; s < total; ++s) {
                if (length[s] != len) continue;
                symbol[at++] = static_cast<uint8_t>(s);
                ++count[len];
            }
        }
    }
    int Decode(Bits& in) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= static_cast<int>(in.One() ^ 1u);
            if (in.over) return -1;
            if (code < first + count[len]) return symbol[index + code - first];
            index += count[len];
            first = (first + count[len]) << 1;
            code <<= 1;
        }
        return -1;
    }
};

} // namespace Detail

// Unpacks src up to its end mark, or up to maxOut bytes. False for damaged or cut off data.
inline bool Explode(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOut) {
    static constexpr uint8_t kLiteral[] = {
        11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7,
        9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12, 8, 12, 5, 38, 5, 38, 5,
        11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45,
        44, 173 };
    static constexpr uint8_t kLength[] = { 2, 35, 36, 53, 38, 23 };
    static constexpr uint8_t kDistance[] = { 2, 20, 53, 230, 247, 151, 248 };
    static const Detail::Code literals(kLiteral), lengths(kLength), distances(kDistance);
    static constexpr uint16_t kBase[16] = { 3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264 };
    static constexpr uint8_t kExtra[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 };

    out.clear();
    if (!src || srcLen < 3u || src[0] > 1u || src[1] < 4u || src[1] > 6u) return false;
    const bool codedLiterals = src[0] == 1u;
    const uint32_t lowBits = src[1];
    Detail::Bits in{ src + 2, srcLen - 2u };
    out.reserve(std::min<size_t>(maxOut, srcLen * 4u));
    while (out.size() < maxOut) {
        if (in.One() == 0u) {
            const int lit = codedLiterals ? literals.Decode(in) : static_cast<int>(in.Take(8u));
            if (in.over || lit < 0) return false;
            out.push_back(static_cast<uint8_t>(lit));
            continue;
        }
        const int ls = lengths.Decode(in);
        if (ls < 0 || ls > 15) return false;
        const uint32_t len = kBase[ls] + in.Take(kExtra[ls]);
        if (in.over) return false;
        if (len == 519u) return true;
        const uint32_t low = (len == 2u) ? 2u : lowBits;
        const int ds = distances.Decode(in);
        if (ds < 0) return false;
        const size_t dist = (static_cast<size_t>(ds) << low) + in.Take(low) + 1u;
        if (in.over || dist > out.size()) return false;
        for (uint32_t k = 0; k < len && out.size() < maxOut; ++k) out.push_back(out[out.size() - dist]);
    }
    return true;
}

} // namespace Explorer2::PkwareDcl
